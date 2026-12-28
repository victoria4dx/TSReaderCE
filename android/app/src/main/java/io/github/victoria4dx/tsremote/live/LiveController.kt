package io.github.victoria4dx.tsremote.live

import androidx.compose.runtime.Immutable
import io.github.victoria4dx.tsremote.net.AudioTrack
import io.github.victoria4dx.tsremote.net.HostLink
import io.github.victoria4dx.tsremote.net.LinkListener
import io.github.victoria4dx.tsremote.net.RemoteException
import io.github.victoria4dx.tsremote.net.StreamEvent
import io.github.victoria4dx.tsremote.net.decode
import java.io.IOException
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.atomic.AtomicReference
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonObjectBuilder
import kotlinx.serialization.json.add
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonArray

/** In the order of their data rate. [word] is the one of the protocol, [kilobits] the rate, 0 for the one of the program. */
enum class Quality(val word: String, val kilobits: Int) {
    ORIGINAL("original", 0),
    P1080("1080p", 6_000),
    P720("720p", 3_000),
    P480("480p", 1_200),
    P360("360p", 600),
    AUDIO("audio", 128),
}

enum class LivePhase { OFF, CONNECTING, WAITING, PLAYING, FAILED }

enum class LiveProblem { NO_CONNECTION, TOO_MANY, REFUSED, PLAYER }

@Immutable
data class LiveState(
    val phase: LivePhase = LivePhase.OFF,
    val instance: Int = 0,
    val quality: Quality = Quality.P720,
    val muted: Boolean = false,
    /** What the PC says while there is nothing to see. */
    val message: String = "",
    val problem: LiveProblem? = null,
    val program: Int = 0,
    val name: String = "",
    /** Width divided by height of the picture as it is meant to be seen. */
    val aspect: Float = 16f / 9f,
    val audio: Int = 0,
    val tracks: List<AudioTrack> = emptyList(),
    val delay: Long = 0,
) {
    val running: Boolean get() = phase != LivePhase.OFF && phase != LivePhase.FAILED
    val hasPicture: Boolean get() = quality != Quality.AUDIO
}

private const val TICK = 500L
private const val MAX_PLAYER_ERRORS = 3
private val STREAM_RETRY = longArrayOf(500, 1_000, 2_000, 4_000, 8_000)

/** So long the PC may still count a connection of this phone that was cut, in milliseconds. */
private const val OLD_STREAM_COUNTS = 60_000L

/**
 * Keeps the live picture running: a connection of its own to the PC, a new source for the player whenever the stream
 * begins again, and a delay that stays small. Belongs to the view model, so that rotating or folding the phone doesn't
 * touch it. Runs on the thread of [scope]; only the data takes the short way from the network thread into the pipe.
 */
class LiveController(
    private val scope: CoroutineScope,
    private val engine: PlayerEngine,
    private val atHome: (HostLink) -> Boolean = { it.home },
    /** The user has chosen a quality, for the home network or for the Internet. */
    private val onQuality: (Boolean, Quality) -> Unit = { _, _ -> },
    /** Older versions of the PC don't have the original quality. */
    private val hasOriginal: () -> Boolean = { true },
    private val open: suspend (LinkListener) -> HostLink,
) : PlayerEngine.Listener {
    private val _state = MutableStateFlow(LiveState())
    val state: StateFlow<LiveState> = _state.asStateFlow()

    private var runner: Job? = null
    private var link: HostLink? = null
    private var buffers = Buffers.HOME
    private var playerErrors = 0
    private var qualityHome = Quality.P720
    private var qualityInternet = Quality.P480

    /** Chosen while there was no connection. Which of the two it is turns out when the next one is open. */
    private var asked: Quality? = null

    /** A program that this device couldn't play as it is, although it should: the PC converts it. */
    private var refused = 0

    /** What came in, to know the data rate of the original. */
    private val received = AtomicLong()
    private var lastReceived = 0L
    private var lastTick = 0L
    private var measured = 0L

    /** Whether the last connection went through the home network. The quality depends on that. */
    private var home = true

    /** When the last stream has ended, and from which TSReader it came. */
    private var lastStream = 0L
    private var lastInstance = 0

    /** Stands for the connection that may use the player now. What an old one still says is ignored. */
    @Volatile
    private var turn: Any? = null

    /** Where the network thread puts the data. */
    private val sink = AtomicReference<Sink?>(null)

    private class Sink(val pipe: StreamPipe, val gate: StreamGate?)

    init {
        engine.listener = this
    }

    /** Which of the two is used turns out when the connection is open. */
    fun start(instance: Int, quality: Quality, internet: Quality = quality, audio: Int = 0) {
        val now = _state.value
        qualityHome = quality
        qualityInternet = internet
        if (now.running && now.instance == instance) {
            if (now.quality != chosen) show(chosen)
            return
        }
        halt()
        playerErrors = 0
        refused = 0
        _state.update {
            LiveState(phase = LivePhase.CONNECTING, instance = instance, quality = chosen, muted = it.muted, audio = audio)
        }
        runner = scope.launch { run(instance) }
    }

    /** The user has chosen something in the settings. That counts more than what was asked for before. */
    fun setQualities(home: Quality, internet: Quality) {
        asked = null
        qualityHome = home
        qualityInternet = internet
        if (_state.value.running && _state.value.quality != chosen) show(chosen)
    }

    private val chosen get() = asked ?: if (home) qualityHome else qualityInternet

    fun stop() {
        halt()
        _state.update { LiveState(quality = it.quality, muted = it.muted) }
    }

    private fun halt() {
        turn = null
        runner?.cancel()
        runner = null
        link?.close()
        link = null
        dropPipe()
        engine.stop()
    }

    private fun dropPipe() {
        sink.getAndSet(null)?.pipe?.close()
    }

    /** The choice of the user. It counts for the network that is used now. */
    fun setQuality(quality: Quality) {
        if (link != null) keep(quality) else asked = quality
        show(quality)
    }

    private fun keep(quality: Quality) {
        if (home) qualityHome = quality else qualityInternet = quality
        onQuality(home, quality)
    }

    private fun show(quality: Quality) {
        _state.update { it.copy(quality = quality) }
        change { putQuality(quality) }
    }

    private fun JsonObjectBuilder.putQuality(quality: Quality) {
        put("quality", if (quality == Quality.ORIGINAL && !hasOriginal()) Quality.P1080.word else quality.word)
        if (quality == Quality.ORIGINAL) putJsonArray("decoders") { if (refused == 0) engine.decoders.forEach { add(it) } }
    }

    fun setAudio(pid: Int) {
        _state.update { it.copy(audio = pid) }
        change { put("audio", pid) }
    }

    fun setMuted(muted: Boolean) {
        _state.update { it.copy(muted = muted) }
        engine.setMuted(muted)
    }

    private fun change(build: JsonObjectBuilder.() -> Unit) {
        val current = link ?: return
        scope.launch {
            try {
                current.request("stream_set", build = build)
            } catch (_: RemoteException) {
                // The stream goes on as it is
            } catch (_: IOException) {
                // The next connection asks for the new values
            }
        }
    }

    private suspend fun run(instance: Int) {
        var failures = 0
        while (true) {
            var problem = LiveProblem.NO_CONNECTION
            var text = ""
            val mine = Any()
            turn = mine
            try {
                val opened = open(object : LinkListener {
                    override fun onEvent(name: String, event: JsonObject) {
                        if (name == "stream") onStreamEvent(event, mine)
                    }

                    override fun onData(data: ByteArray) {
                        received.addAndGet(data.size.toLong())
                        val target = sink.get() ?: return
                        target.pipe.write(target.gate?.pass(data) ?: data)
                    }
                })
                link = opened
                try {
                    home = atHome(opened)
                    asked?.let { asked = null; keep(it) }
                    buffers = if (home) Buffers.HOME else Buffers.INTERNET
                    _state.update { it.copy(quality = chosen) }
                    val wanted = _state.value
                    opened.request("stream") {
                        put("instance", instance)
                        putQuality(wanted.quality)
                        put("audio", wanted.audio)
                    }
                    failures = 0
                    _state.update { if (it.phase == LivePhase.CONNECTING) it.copy(phase = LivePhase.WAITING) else it }
                    try {
                        watch(opened)
                    } finally {
                        lastStream = System.nanoTime()
                        lastInstance = instance
                    }
                } finally {
                    opened.close()
                    if (link === opened) link = null
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: RemoteException) {
                val tooMany = e.code == "too_many"
                // After a change of the network one of them is the old connection of this phone, which the PC still takes for alive
                val ownOne = tooMany && lastInstance == instance && System.nanoTime() - lastStream < OLD_STREAM_COUNTS * 1_000_000
                if (!ownOne) {
                    problem = if (tooMany) LiveProblem.TOO_MANY else LiveProblem.REFUSED
                    text = if (e.message == e.code) "" else e.message.orEmpty()
                    if (e.code != "timeout" && e.code != "busy") return fail(problem, text)
                }
            } catch (_: IOException) {
                // Tried again below
            }
            turn = null
            dropPipe()
            engine.stop()
            _state.update { it.copy(phase = LivePhase.CONNECTING, problem = problem, message = text) }
            delay(STREAM_RETRY[failures.coerceAtMost(STREAM_RETRY.lastIndex)])
            failures++
        }
    }

    /** Until the connection ends: holds the delay small. */
    private suspend fun watch(opened: HostLink) = coroutineScope {
        val ticker = launch {
            while (true) {
                delay(TICK)
                checkDelay()
            }
        }
        opened.closed.await()
        ticker.cancel()
    }

    private fun checkDelay() {
        val state = _state.value
        if (state.phase != LivePhase.PLAYING) return
        val waiting = sink.get()?.pipe?.size ?: 0
        val delay = engine.buffered + waiting * 8L / rate(state.quality)
        _state.update { it.copy(delay = delay) }
        when (nextStep(delay, buffers)) {
            Step.SKIP -> renew()
            Step.FASTER -> engine.setSpeed(CATCH_UP_SPEED)
            Step.NORMAL -> engine.setSpeed(1f)
            Step.KEEP -> Unit
        }
    }

    /** Kilobits per second. */
    private fun rate(quality: Quality): Long {
        val now = System.nanoTime() / 1_000_000
        val bytes = received.get()
        val time = now - lastTick
        if (time > 0 && lastTick != 0L) {
            val current = (bytes - lastReceived) * 8 / time
            measured = if (measured == 0L) current else (measured * 7 + current) / 8
        }
        lastReceived = bytes
        lastTick = now
        return if (quality.kilobits > 0) quality.kilobits.toLong() else measured.coerceIn(2_000, 80_000)
    }

    private fun newPipe() = StreamPipe(if (_state.value.quality == Quality.ORIGINAL) StreamPipe.CAPACITY_ORIGINAL else StreamPipe.CAPACITY)

    internal enum class Step { KEEP, NORMAL, FASTER, SKIP }

    internal companion object {
        const val CATCH_UP_SPEED = 1.05f

        fun nextStep(delay: Long, buffers: Buffers): Step = when {
            delay > buffers.skip -> Step.SKIP
            delay > buffers.target + buffers.target / 2 -> Step.FASTER
            delay <= buffers.target -> Step.NORMAL
            // In between nothing changes, otherwise the speed would jump back and forth
            else -> Step.KEEP
        }
    }

    /** Called by the network thread. The sink changes here, before the first data of the new stream comes. */
    private fun onStreamEvent(message: JsonObject, from: Any) {
        val event = try {
            message.decode(StreamEvent.serializer())
        } catch (_: RemoteException) {
            return
        }
        if (turn !== from) return
        val pipe = if (event.state == "start") newPipe() else null
        if (pipe != null) sink.getAndSet(Sink(pipe, null))?.pipe?.close()
        scope.launch {
            if (turn !== from) return@launch
            when (event.state) {
                "start" -> {
                    if (sink.get()?.pipe !== pipe) return@launch
                    if (refused != 0 && event.program != refused) {
                        // Another program: maybe this one can be played as it is
                        refused = 0
                        playerErrors = 0
                        if (_state.value.quality == Quality.ORIGINAL) change { putQuality(Quality.ORIGINAL) }
                    }
                    engine.play(pipe!!, buffers)
                    _state.update {
                        it.copy(
                            phase = LivePhase.PLAYING, problem = null, message = "", program = event.program, name = event.name,
                            aspect = when {
                                event.aspect != null -> event.aspect.toFloat().coerceIn(0.4f, 3f)
                                event.width > 0 && event.height > 0 -> event.width.toFloat() / event.height
                                else -> it.aspect
                            },
                        )
                    }
                }
                "waiting" -> if (_state.value.running) {
                    _state.update { it.copy(phase = LivePhase.WAITING, message = event.message) }
                }
                "audio" -> _state.update { it.copy(audio = event.audio, tracks = event.tracks) }
            }
        }
    }

    /** Starts the player again in the middle of the stream, at the newest picture. */
    private fun renew() {
        val pipe = newPipe()
        sink.getAndSet(Sink(pipe, StreamGate()))?.pipe?.close()
        engine.play(pipe, buffers)
    }

    private fun fail(problem: LiveProblem, text: String) {
        halt()
        _state.update { it.copy(phase = LivePhase.FAILED, problem = problem, message = text) }
    }

    override fun onPlaying(playing: Boolean) {
        if (playing) scope.launch {
            delay(10_000)
            playerErrors = 0
        }
    }

    override fun onVideoSize(width: Int, height: Int, pixelRatio: Float) {
        _state.update { it.copy(aspect = (width * pixelRatio / height).coerceIn(0.4f, 3f)) }
    }

    override fun onError() {
        if (sink.get() == null) return
        val state = _state.value
        if (state.quality == Quality.ORIGINAL && refused == 0 && playerErrors >= 1) {
            refused = state.program
            playerErrors = 0
            if (refused != 0) return change { putQuality(Quality.ORIGINAL) }
        }
        if (++playerErrors > MAX_PLAYER_ERRORS) fail(LiveProblem.PLAYER, "") else renew()
    }

    override fun onSoundTaken() = setMuted(true)
}
