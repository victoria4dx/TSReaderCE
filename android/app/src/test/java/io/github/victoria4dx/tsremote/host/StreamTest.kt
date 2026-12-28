package io.github.victoria4dx.tsremote.host

import android.net.Uri
import androidx.media3.common.C
import androidx.media3.common.DataReader
import androidx.media3.common.Format
import androidx.media3.common.util.ParsableByteArray
import androidx.media3.datasource.DataSpec
import androidx.media3.extractor.DefaultExtractorInput
import androidx.media3.extractor.Extractor
import androidx.media3.extractor.ExtractorOutput
import androidx.media3.extractor.PositionHolder
import androidx.media3.extractor.SeekMap
import androidx.media3.extractor.TrackOutput
import io.github.victoria4dx.tsremote.live.Buffers
import io.github.victoria4dx.tsremote.live.LiveController
import io.github.victoria4dx.tsremote.live.LivePhase
import io.github.victoria4dx.tsremote.live.LiveProblem
import io.github.victoria4dx.tsremote.live.PlayerEngine
import io.github.victoria4dx.tsremote.live.Quality
import io.github.victoria4dx.tsremote.live.StreamDataSource
import io.github.victoria4dx.tsremote.live.StreamPipe
import io.github.victoria4dx.tsremote.live.streamExtractors
import io.github.victoria4dx.tsremote.net.HostAddress
import io.github.victoria4dx.tsremote.net.HostLink
import io.github.victoria4dx.tsremote.net.LinkListener
import io.github.victoria4dx.tsremote.net.PairedWith
import io.github.victoria4dx.tsremote.net.text
import java.io.EOFException
import java.io.IOException
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import kotlin.concurrent.thread
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.cancel
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.put
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.Timeout
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

/** Reads like the player: through the data source and the real extractor, but without decoding anything. */
class ReadingEngine : PlayerEngine {
    override var listener: PlayerEngine.Listener? = null
    override var buffered = 500L
    val plays = AtomicInteger()
    val stops = AtomicInteger()
    val samples = AtomicLong()
    val bytes = AtomicLong()
    @Volatile var formats = emptyList<Format>()
    @Volatile var playSpeed = 1f
    @Volatile var released = false

    /** False for a stream that consists of empty packets: then only the bytes count. */
    var extract = true

    override fun play(pipe: StreamPipe, buffers: Buffers) {
        plays.incrementAndGet()
        formats = emptyList()
        samples.set(0)
        bytes.set(0)
        thread(isDaemon = true) { try { read(pipe) } catch (_: IOException) { } }
    }

    private fun read(pipe: StreamPipe) {
        val source = StreamDataSource(pipe)
        source.open(DataSpec(StreamDataSource.STREAM_URI))
        val counting = DataReader { buffer, offset, length -> source.read(buffer, offset, length).also { if (it > 0) bytes.addAndGet(it.toLong()) } }
        if (!extract) {
            val buffer = ByteArray(8_192)
            while (counting.read(buffer, 0, buffer.size) >= 0) Unit
            return
        }
        val extractor = streamExtractors().createExtractors().single()
        val found = java.util.TreeMap<Int, Format>()
        extractor.init(object : ExtractorOutput {
            override fun track(id: Int, type: Int): TrackOutput = object : TrackOutput {
                private val scratch = ByteArray(4_096)
                override fun format(format: Format) { found[id] = format; formats = found.values.toList() }
                override fun sampleData(input: DataReader, length: Int, allowEndOfInput: Boolean, sampleDataPart: Int): Int {
                    val n = input.read(scratch, 0, minOf(length, scratch.size))
                    if (n == C.RESULT_END_OF_INPUT && !allowEndOfInput) throw EOFException()
                    return n
                }
                override fun sampleData(data: ParsableByteArray, length: Int, sampleDataPart: Int) = data.skipBytes(length)
                override fun sampleMetadata(timeUs: Long, flags: Int, size: Int, offset: Int, cryptoData: TrackOutput.CryptoData?) { samples.incrementAndGet() }
            }
            override fun endTracks() = Unit
            override fun seekMap(seekMap: SeekMap) = Unit
        })
        val input = DefaultExtractorInput(counting, 0, C.LENGTH_UNSET.toLong())
        val seek = PositionHolder()
        while (true) {
            val result = extractor.read(input, seek)
            check(result != Extractor.RESULT_SEEK) { "A live stream can't be sought in" }
            if (result == Extractor.RESULT_END_OF_INPUT) return
        }
    }

    override val decoders = listOf("h264", "aac")
    override fun stop() { stops.incrementAndGet() }
    override fun setMuted(muted: Boolean) = Unit
    override fun setSpeed(speed: Float) { playSpeed = speed }
    override fun release() { released = true }
}

@RunWith(RobolectricTestRunner::class)
class StreamTest {
    @get:Rule
    val limit: Timeout = Timeout.seconds(90)

    private var host: MockHost? = null
    private lateinit var paired: PairedWith
    private lateinit var live: LiveController
    private val engine = ReadingEngine()
    private val thread = Executors.newSingleThreadExecutor().asCoroutineDispatcher()
    private val scope = CoroutineScope(SupervisorJob() + thread)
    private var instance = 0
    private var home = true
    private val stored = CopyOnWriteArrayList<Pair<Boolean, Quality>>()

    private val state get() = live.state.value

    @Before
    fun setUp() = MockHost.assumePossible()

    private fun start(mpv: Boolean) {
        val host = MockHost("1.8m Ku-V (99W)", mpv = mpv).also { host = it }
        val address = HostAddress("127.0.0.1", host.port)
        paired = runBlocking { HostLink.pair(address, null, TEST_CODE, "Test phone", "1.0") }
        instance = instance()
        engine.extract = mpv
        live = LiveController(scope, engine, { home }, { home, quality -> stored += home to quality }) { HostLink.open(address, paired.credentials, "1.0", it) }
    }

    private fun instance() = host!!.tell("state")["instances"].toString().substringAfter("\"instance\":").substringBefore(",").toInt()

    private fun run(action: suspend () -> Unit) = runBlocking { withContext(thread) { action() } }

    /** A connection beside the live picture, for commands. */
    private fun other(action: suspend (HostLink) -> Unit) = runBlocking {
        HostLink.open(HostAddress("127.0.0.1", host!!.port), paired.credentials, "1.0", object : LinkListener {}).use {
            it.request("attach") { put("instance", instance) }
            action(it)
        }
    }

    @After
    fun tearDown() {
        if (::live.isInitialized) run { live.stop() }
        scope.cancel()
        thread.close()
        host?.close()
    }

    /** The real way of a picture: mpv, network, data source, extractor of the player. */
    @Test
    fun `the extractor of the player understands the stream of mpv`() {
        start(mpv = true)
        assumeTrue("mpv was not found", host!!.tell("state")["mpv"].toString() == "true")
        run { live.start(instance, Quality.P480) }
        await("pictures and sound", 20) { engine.samples.get() > 100 && engine.formats.size == 2 }
        assertEquals(setOf("video/avc", "audio/mp4a-latm"), engine.formats.map { it.sampleMimeType }.toSet())
        assertEquals(480, engine.formats.first { it.height > 0 }.height)
        assertEquals(LivePhase.PLAYING, state.phase)
        assertEquals("PBS HD", state.name)
        assertEquals(listOf("eng", "spa"), state.tracks.map { it.language })

        run { live.setQuality(Quality.AUDIO) }
        await("only sound", 20) { engine.plays.get() >= 2 && engine.formats.size == 1 && engine.samples.get() > 50 }
        assertEquals("audio/mp4a-latm", engine.formats.single().sampleMimeType)
    }

    @Test
    fun `lets the PC convert the original when the player can't show it`() {
        start(mpv = false)
        run { live.start(instance, Quality.ORIGINAL) }
        await("data") { engine.bytes.get() > 100_000 }
        assertEquals("[\"h264\",\"aac\"]", host!!.log("stream").last().first["decoders"].toString())
        run { live.onError() }
        await("a second try") { engine.plays.get() == 2 }
        assertEquals(0, host!!.log("stream_set").size)
        run { live.onError() }
        await("the PC converts") { host!!.log("stream_set").lastOrNull()?.first?.get("decoders").toString() == "[]" }
        assertEquals(Quality.ORIGINAL, state.quality)
        other { it.request("select") { put("program", 3); put("pid", 0) } }
        await("another program, tried as it is") { host!!.log("stream_set").last().first["decoders"].toString() == "[\"h264\",\"aac\"]" }
    }

    @Test
    fun `starts a new source for every new program, and waits without a signal`() {
        start(mpv = false)
        run { live.start(instance, Quality.P720) }
        await("data") { engine.bytes.get() > 100_000 }
        assertEquals(1, engine.plays.get())
        other { it.request("select") { put("program", 3); put("pid", 0) } }
        await("the other program") { state.name == "HD01" && engine.plays.get() == 2 && engine.bytes.get() > 10_000 }
        run { live.setAudio(51) }
        await("the other language") { state.audio == 51 && engine.plays.get() == 3 }
        other { it.request("select") { put("program", 6); put("pid", 0) } }
        await("scrambled") { state.phase == LivePhase.WAITING && state.message.contains("scrambled") }
        other { it.request("select") { put("program", 1); put("pid", 0) } }
        await("back again") { state.phase == LivePhase.PLAYING && state.name == "PBS HD" }
    }

    @Test
    fun `goes on by itself after the connection was lost`() {
        start(mpv = false)
        run { live.start(instance, Quality.P720) }
        await("data") { engine.bytes.get() > 100_000 }
        host!!.tell("listen", "on" to false)
        await("the user sees that") { state.phase == LivePhase.CONNECTING && state.problem == LiveProblem.NO_CONNECTION }
        host!!.tell("listen", "on" to true)
        await("data again") { state.phase == LivePhase.PLAYING && engine.plays.get() == 2 && engine.bytes.get() > 100_000 }
        assertEquals(1, host!!.streams)
        run { live.stop() }
        await("the PC sends nothing any more") { host!!.streams == 0 }
        assertEquals(LivePhase.OFF, state.phase)
    }

    @Test
    fun `keeps the delay small`() {
        start(mpv = false)
        run { live.start(instance, Quality.P720) }
        await("data") { engine.bytes.get() > 100_000 }
        engine.buffered = 2_000
        await("a little faster") { engine.playSpeed == 1.05f }
        engine.buffered = 800
        await("normal again") { engine.playSpeed == 1f }
        engine.buffered = 4_500
        await("starts again at the newest picture") { engine.plays.get() == 2 }
        engine.buffered = 500
        await("and goes on") { engine.bytes.get() > 100_000 }
        assertEquals(LivePhase.PLAYING, state.phase)
    }

    @Test
    fun `tries again when the player fails, but not for ever`() {
        start(mpv = false)
        run { live.start(instance, Quality.P720) }
        await("data") { engine.bytes.get() > 0 }
        repeat(3) { n ->
            run { live.onError() }
            await("another try") { engine.plays.get() == n + 2 }
        }
        run { live.onError() }
        assertEquals(LivePhase.FAILED, state.phase)
        assertEquals(LiveProblem.PLAYER, state.problem)
        assertEquals("the app says it in its own words", "", state.message)
    }

    @Test
    fun `tells that there are too many live pictures`() {
        start(mpv = false)
        host!!.tell("fail", "cmd" to "stream", "error" to "too_many")
        run { live.start(instance, Quality.P720) }
        await("refused") { state.phase == LivePhase.FAILED }
        assertEquals(LiveProblem.TOO_MANY, state.problem)
        run { live.start(instance, Quality.P720) }
        await("the next try works") { state.phase == LivePhase.PLAYING }
    }

    @Test
    fun `waits until the PC has forgotten its old connection`() {
        start(mpv = false)
        run { live.start(instance, Quality.P720) }
        await("data") { engine.bytes.get() > 100_000 }
        // Another device watches as well, and the PC still counts the connection that was just cut
        host!!.tell("fail", "cmd" to "stream", "error" to "too_many", "count" to 3)
        host!!.tell("drop")
        await("it goes on by itself", 20) { state.phase == LivePhase.PLAYING && engine.plays.get() == 2 && engine.bytes.get() > 100_000 }
    }

    @Test
    fun `takes the quality that belongs to the network`() {
        start(mpv = false)
        run { live.start(instance, Quality.P720, Quality.P360) }
        await("data") { engine.bytes.get() > 10_000 }
        assertEquals(Quality.P720, state.quality)
        home = false
        host!!.tell("drop")
        await("less over the Internet") { state.phase == LivePhase.PLAYING && state.quality == Quality.P360 }
        assertEquals("360p", host!!.log("stream").last().first.text("quality"))
        run { live.setQuality(Quality.P480) }
        home = true
        host!!.tell("drop")
        await("at home again") { state.phase == LivePhase.PLAYING && state.quality == Quality.P720 }
        home = false
        host!!.tell("drop")
        await("the choice of the user stays") { state.phase == LivePhase.PLAYING && state.quality == Quality.P480 }
    }

    @Test
    fun `a quality that is chosen while it connects counts for the network that is used then`() {
        start(mpv = false)
        home = false
        host!!.tell("listen", "on" to false)
        run { live.start(instance, Quality.P720, Quality.P480); live.setQuality(Quality.P360) }
        assertEquals(Quality.P360, state.quality)
        // Settings that come in the meantime don't take it away
        run { live.start(instance, Quality.P1080, Quality.P480) }
        assertEquals(Quality.P360, state.quality)
        assertTrue(stored.isEmpty())
        host!!.tell("listen", "on" to true)
        await("the picture runs") { state.phase == LivePhase.PLAYING }
        assertEquals("360p", host!!.log("stream").last().first.text("quality"))
        assertEquals(listOf(false to Quality.P360), stored.toList())
        home = true
        host!!.tell("drop")
        await("the home network keeps its own") { state.phase == LivePhase.PLAYING && state.quality == Quality.P1080 }
        run { live.setQuality(Quality.P720) }
        assertEquals(listOf(false to Quality.P360, true to Quality.P720), stored.toList())
        // A choice in the settings counts more than one that is still waiting
        host!!.tell("listen", "on" to false)
        host!!.tell("drop")
        await("connecting") { state.phase == LivePhase.CONNECTING || state.phase == LivePhase.WAITING }
        run { live.setQuality(Quality.P360); live.setQualities(Quality.P1080, Quality.P480) }
        assertEquals(Quality.P1080, state.quality)
        host!!.tell("listen", "on" to true)
        await("the picture runs", 20) { state.phase == LivePhase.PLAYING }
        assertEquals("1080p", host!!.log("stream").last().first.text("quality"))
        assertEquals(2, stored.size)
        run { live.setQualities(Quality.P720, Quality.P480) }
        await("at once") { host!!.log("stream_set").lastOrNull()?.first?.text("quality") == "720p" }
        // New settings are shown, but they are no choice for the network of this moment
        run { live.start(instance, Quality.P480, Quality.P480) }
        assertEquals(Quality.P480, state.quality)
        assertEquals(2, stored.size)
    }

    @Test
    fun `its old connection counts also after the picture was started again`() {
        start(mpv = false)
        run { live.start(instance, Quality.P720) }
        await("data") { engine.bytes.get() > 100_000 }
        host!!.tell("fail", "cmd" to "stream", "error" to "too_many", "count" to 2)
        // Screen off and on
        run { live.stop(); live.start(instance, Quality.P720) }
        await("it goes on by itself", 20) { state.phase == LivePhase.PLAYING && engine.plays.get() == 2 }
        // Another TSReader has nothing to do with that
        host!!.tell("fail", "cmd" to "stream", "error" to "too_many")
        run { live.stop(); live.start(instance + 1, Quality.P720) }
        await("refused at once") { state.phase == LivePhase.FAILED && state.problem == LiveProblem.TOO_MANY }
    }

    @Test
    fun `a pipe that has gone on can't be opened again`() {
        val pipe = StreamPipe()
        val source = StreamDataSource(pipe)
        assertEquals(C.LENGTH_UNSET.toLong(), source.open(DataSpec(Uri.parse("x:y"))))
        pipe.close()
        assertEquals(C.RESULT_END_OF_INPUT, source.read(ByteArray(10), 0, 10))
        source.close()
        try { source.open(DataSpec(Uri.parse("x:y"))); fail() } catch (_: IOException) { }
        assertTrue(pipe.isClosed)
    }
}
