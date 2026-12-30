package io.github.victoria4dx.tsremote.ui

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.util.Log
import androidx.compose.ui.graphics.asImageBitmap
import androidx.lifecycle.SavedStateHandle
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import io.github.victoria4dx.tsremote.AppContainer
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.data.PairedHost
import io.github.victoria4dx.tsremote.data.RecentTuning
import io.github.victoria4dx.tsremote.data.ThemeChoice
import io.github.victoria4dx.tsremote.live.LiveController
import io.github.victoria4dx.tsremote.live.PlayerEngine
import io.github.victoria4dx.tsremote.live.Quality
import io.github.victoria4dx.tsremote.net.ArcIgnored
import io.github.victoria4dx.tsremote.net.ArcPlace
import io.github.victoria4dx.tsremote.net.HostAddress
import io.github.victoria4dx.tsremote.net.HostLink
import io.github.victoria4dx.tsremote.net.OtherCertificateException
import io.github.victoria4dx.tsremote.net.PairedWith
import io.github.victoria4dx.tsremote.net.PairingLink
import io.github.victoria4dx.tsremote.net.Profile
import io.github.victoria4dx.tsremote.net.Program
import io.github.victoria4dx.tsremote.net.RemoteException
import io.github.victoria4dx.tsremote.net.Satellite
import io.github.victoria4dx.tsremote.net.ScanItem
import io.github.victoria4dx.tsremote.net.isPairingCode
import io.github.victoria4dx.tsremote.net.normalizePairingCode
import io.github.victoria4dx.tsremote.net.protocolJson
import io.github.victoria4dx.tsremote.net.text
import io.github.victoria4dx.tsremote.session.Direction
import io.github.victoria4dx.tsremote.session.DishHold
import io.github.victoria4dx.tsremote.session.LinkState
import io.github.victoria4dx.tsremote.session.RemoteSession
import io.github.victoria4dx.tsremote.session.SessionState
import io.github.victoria4dx.tsremote.session.TuneRequest
import io.github.victoria4dx.tsremote.session.Wanted
import java.io.IOException
import java.util.Base64
import kotlin.coroutines.cancellation.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.serialization.json.put

/** The connection stays for a while when the app goes to the background, for a quick look at something else. */
private const val STAY_CONNECTED = 60_000L
private const val THUMBNAIL_WIDTH = 320
/** Milliseconds until a preview picture is asked for again, and after an answer without one. */
private const val THUMBNAIL_AGE = 18_000L
private const val THUMBNAIL_RETRY = 4_000L

/** So many pictures of Blindscan the Belt are kept, the others are loaded again when they are needed. */
private const val ARC_PICTURES = 150
/** Until another TSReader has started and shows what the dish was moved for, and until it knows its programs. */
private const val OTHER_TIME = 60_000L

private const val KEY_HOST = "host"
private const val KEY_PROFILE = "profile"
private const val KEY_INSTANCE = "instance"
private const val KEY_LIVE = "live"
private const val KEY_NAV = "nav"

/**
 * Holds the connection, the live picture and the place in the app. All of it outlives changes of the window: turning,
 * folding and resizing only choose another layout for the same state.
 */
class RemoteViewModel(
    private val container: AppContainer,
    private val saved: SavedStateHandle,
) : ViewModel(), RemoteActions {
    private val _state = MutableStateFlow(
        UiState(settings = container.settings.settings.value, nav = savedNav(), appVersion = container.appVersion),
    )
    val state: StateFlow<UiState> = _state.asStateFlow()

    private val _messages = MutableSharedFlow<Message>(extraBufferCapacity = 8, onBufferOverflow = BufferOverflow.DROP_OLDEST)
    val messages: SharedFlow<Message> = _messages.asSharedFlow()

    val thumbnails = Thumbnails()
    val engine: PlayerEngine = container.createEngine()

    private var session: RemoteSession? = null
    private var sessionJob: Job? = null
    private var pairJob: Job? = null
    private var link: HostLink? = null
    private var visible = false
    private var hideJob: Job? = null
    private var networkBlocked = false

    /** The user wants to see the live picture, also when there is none at the moment. */
    private var liveWanted: Boolean
        get() = saved[KEY_LIVE] ?: container.settings.settings.value.autoPlay
        set(value) { saved[KEY_LIVE] = value }

    private val live = LiveController(viewModelScope, engine, onQuality = ::storeQuality, hasOriginal = { _state.value.session.status?.can?.original == true }) { listener ->
        val host = _state.value.host ?: throw IOException("No PC")
        container.connect(host, listener, first = link?.address)
    }

    private val dish = DishHold(
        scope = viewModelScope,
        hold = { direction -> require().holdDish(direction) },
        stop = { own -> require().stopDish(own) },
        onError = ::report,
    )

    private val thumbnailTurns = Semaphore(2)

    /** The last question for a picture of a program. */
    private class Preview(val pid: Int, val time: Long, before: Int) {
        var waiting = true

        /** Answers without a picture, one after the other. */
        var failures = before + 1
        val pause: Long get() = if (failures == 0) THUMBNAIL_AGE else minOf(THUMBNAIL_RETRY shl (failures - 1).coerceAtMost(4), THUMBNAIL_AGE)
    }

    private val previews = HashMap<Int, Preview>()

    private var arcVisible = false
    private val arcAsked = HashSet<String>()
    private val arcOrder = ArrayDeque<String>()
    private var followJob: Job? = null

    /** What is being loaded for the screen, and what the user has already been told about. */
    private val loading = HashSet<String>()
    private val complained = HashSet<String>()

    init {
        viewModelScope.launch { live.state.collect { s -> _state.update { it.copy(live = s) } } }
        viewModelScope.launch { dish.moving.collect { d -> _state.update { it.copy(moving = d) } } }
        viewModelScope.launch { container.settings.settings.collect { s -> _state.update { it.copy(settings = s) } } }
        viewModelScope.launch { container.hosts.hosts.collect(::takeHosts) }
    }

    private fun savedNav(): Nav = try {
        saved.get<String>(KEY_NAV)?.let { protocolJson.decodeFromString(Nav.serializer(), it) } ?: Nav()
    } catch (_: IllegalArgumentException) {
        Nav()
    }

    private fun navigate(change: (Nav) -> Nav) {
        _state.update { it.copy(nav = change(it.nav)) }
        saved[KEY_NAV] = protocolJson.encodeToString(Nav.serializer(), _state.value.nav)
    }

    // The PC and the connection to it

    private fun takeHosts(hosts: List<PairedHost>) {
        _state.update { it.copy(hosts = hosts, host = hosts.firstOrNull { h -> h.id == it.host?.id }) }
        if (_state.value.host != null) return
        closeSession()
        val next = hosts.firstOrNull { it.id == saved.get<String>(KEY_HOST) } ?: hosts.firstOrNull() ?: return
        useHost(next)
    }

    private fun useHost(host: PairedHost) {
        closeSession()
        if (saved.get<String>(KEY_HOST) != host.id) {
            saved[KEY_HOST] = host.id
            saved.remove<String>(KEY_PROFILE)
            saved.remove<Int>(KEY_INSTANCE)
        }
        _state.update { it.copy(host = host, session = SessionState(), key = null, folders = null, recordFolder = container.settings.recordFolder(host.id)) }
        val wanted = saved.get<String>(KEY_PROFILE)?.let { Wanted(it, saved[KEY_INSTANCE] ?: 0) }
        val new = RemoteSession(
            scope = viewModelScope,
            open = { listener ->
                val current = _state.value.host ?: throw IOException("No PC")
                container.connect(current, listener)
            },
            wanted = wanted,
            onLogin = { login, link ->
                this.link = link
                viewModelScope.launch(Dispatchers.IO) {
                    container.hosts.update(host.id) {
                        it.copy(
                            name = login.name.ifEmpty { it.name },
                            addresses = login.addresses.ifEmpty { it.addresses },
                        )
                    }
                }
            },
            onDetached = { say(R.string.message_detached) },
        )
        session = new
        sessionJob = viewModelScope.launch {
            launch { new.state.collect { s -> _state.update { it.copy(session = s) } } }
            launch {
                new.state.map { Attached(it.attached, it.attachedProfile, it.status?.can?.video == true) }
                    .distinctUntilChanged().collect(::takeAttached)
            }
            // Other transponders often have the same program numbers
            launch { new.state.map { it.arc.run }.distinctUntilChanged().collect { arcAsked.clear(); arcOrder.clear(); thumbnails.arc.clear() } }
            launch { new.state.map { it.tuned }.distinctUntilChanged().collect { forgetThumbnails() } }
        }
        if (visible) new.start()
    }

    private data class Attached(val instance: Int, val profile: String?, val video: Boolean)

    private fun forgetThumbnails() {
        thumbnails.pictures.clear()
        previews.clear()
    }

    private fun forgetArc() {
        followJob?.cancel()
        thumbnails.arc.clear()
        arcOrder.clear()
        arcAsked.clear()
    }

    private fun takeAttached(now: Attached) {
        forgetThumbnails()
        forgetArc()
        session?.arcVisible = arcVisible
        if (now.instance == 0) {
            live.stop()
            _state.update { it.copy(recent = emptyList(), guide = GuideState(), key = null, folders = null) }
            return
        }
        val profile = now.profile.orEmpty()
        saved[KEY_PROFILE] = profile
        saved[KEY_INSTANCE] = now.instance
        val host = _state.value.host ?: return
        _state.update { it.copy(recent = container.settings.recent(host.id, profile)) }
        if (now.video && liveWanted && visible) playLive()
    }

    private fun closeSession() {
        dish.release()
        live.stop()
        sessionJob?.cancel()
        sessionJob = null
        session?.stop()
        session = null
        link = null
    }

    private fun require(): RemoteSession = session ?: throw IOException("Not connected")

    /** The app is on the screen, or in its small window. */
    fun onVisible() {
        if (visible) return
        visible = true
        hideJob?.cancel()
        session?.let {
            it.start()
            // Something may have cut the connection while nobody looked
            if (it.state.value.online) it.networkChanged()
        }
        if (liveWanted && _state.value.session.attached != 0 && _state.value.session.status?.can?.video == true) playLive()
    }

    fun onHidden() {
        if (!visible) return
        visible = false
        dish.release()
        live.stop()
        hideJob = viewModelScope.launch {
            delay(STAY_CONNECTED)
            session?.stop()
        }
    }

    /** The phone went into another network. */
    fun onNetworkChanged() {
        if (visible) session?.networkChanged()
    }

    /** Leaving the window for a moment is enough to end a movement of the dish. */
    fun onFocusLost() = dish.release()

    /** The buttons lie somewhere else now, so nobody holds one of them. */
    fun onWindowChanged() = dish.release()

    fun setHomeNetworkBlocked(blocked: Boolean) {
        _state.update { it.copy(homeNetworkBlocked = blocked) }
        if (networkBlocked && !blocked) session?.retryNow()
        networkBlocked = blocked
    }

    override fun onCleared() {
        closeSession()
        engine.release()
    }

    override fun selectHost(id: String) {
        val host = _state.value.hosts.firstOrNull { it.id == id } ?: return
        if (host.id != _state.value.host?.id) useHost(host)
        navigate { it.copy(pages = emptyList()) }
    }

    override fun removeHost(id: String) {
        val host = _state.value.hosts.firstOrNull { it.id == id } ?: return
        ask(Question.About.RemovePc(host.name)) {
            container.settings.forgetHost(id)
            container.hosts.remove(id)
        }
    }

    override fun setOwnAddress(id: String, address: String): Boolean {
        val parsed = if (address.isBlank()) null else HostAddress.parse(address) ?: return false
        container.hosts.update(id) { it.copy(ownAddress = parsed?.toString().orEmpty()) }
        session?.retryNow()
        return true
    }

    override fun retryNow() { session?.retryNow() }

    // Pairing

    override fun offerLink(text: String) {
        val result = PairingLink.parse(text)
        val problem = when (result.problem) {
            null -> null
            PairingLink.Problem.NOT_A_LINK -> PairProblem.NOT_A_LINK
            PairingLink.Problem.OTHER_VERSION -> PairProblem.OTHER_VERSION
            PairingLink.Problem.DAMAGED -> PairProblem.DAMAGED
        }
        pairJob?.cancel()
        _state.update { it.copy(pairing = PairingState(link = result.link, problem = problem)) }
        setFullscreen(false)
        if (_state.value.nav.page?.kind != PageKind.PAIR) openPage(Page(PageKind.PAIR))
    }

    override fun forgetPairing() {
        pairJob?.cancel()
        _state.update { it.copy(pairing = PairingState()) }
    }

    override fun pairWithLink() {
        val link = _state.value.pairing.link ?: return
        pair(typed = null) {
            // One after the other: the code works only once
            var last: Exception? = null
            for (address in link.addresses) {
                try {
                    return@pair HostLink.pair(address, link.certificateHash, link.code, container.deviceName, container.appVersion)
                } catch (e: RemoteException) {
                    throw e
                } catch (e: IOException) {
                    if (last !is OtherCertificateException) last = e
                }
            }
            throw last ?: IOException()
        }
    }

    override fun pairWithCode(address: String, code: String) {
        val target = HostAddress.parse(address)
        val normalized = normalizePairingCode(code)
        val problem = when {
            target == null -> PairProblem.BAD_ADDRESS
            !isPairingCode(normalized) -> PairProblem.BAD_CODE
            else -> null
        }
        if (target == null || problem != null) {
            _state.update { it.copy(pairing = PairingState(problem = problem)) }
            return
        }
        pair(typed = target) {
            HostLink.pair(target, null, normalized, container.deviceName, container.appVersion)
        }
    }

    private fun pair(typed: HostAddress?, action: suspend () -> PairedWith) {
        if (_state.value.pairing.working) return
        _state.update { it.copy(pairing = it.pairing.copy(working = true, problem = null, detail = "")) }
        pairJob = viewModelScope.launch {
            try {
                val paired = action()
                val host = withContext(Dispatchers.IO) { container.hosts.add(paired, typed ?: paired.reached) }
                _state.update { it.copy(pairing = PairingState()) }
                takeHosts(container.hosts.hosts.value)
                if (_state.value.host?.id != host.id) useHost(host)
                navigate { Nav() }
                _messages.tryEmit(Message(resource = R.string.message_paired, argument = host.name))
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                val problem = pairProblem(e)
                if (problem == PairProblem.FAILED) Log.w("TSRemote", "Pairing", e)
                _state.update {
                    it.copy(pairing = it.pairing.copy(working = false, problem = problem, detail = e.message.orEmpty()))
                }
            }
        }
    }

    private fun pairProblem(e: Exception): PairProblem = when (e) {
        is OtherCertificateException -> PairProblem.OTHER_PC
        is RemoteException -> when (e.code) {
            "wrong_code" -> PairProblem.WRONG_CODE
            "pairing_off" -> PairProblem.NOT_PAIRING
            "wrong_proof" -> PairProblem.NOT_GENUINE
            else -> PairProblem.FAILED
        }
        is IOException -> PairProblem.UNREACHABLE
        else -> PairProblem.FAILED
    }

    // Moving around

    override fun openSection(section: Section) {
        if (section != Section.DISH) dish.release()
        navigate { it.copy(section = section, pages = emptyList()) }
    }

    override fun openTunePart(part: TunePart) = navigate { it.copy(section = Section.TUNE, tunePart = part) }

    override fun openPage(page: Page) {
        dish.release()
        navigate { it.copy(pages = it.pages.filterNot { p -> p.kind == page.kind } + page) }
        // Without the TSReader the page loads it as soon as that is there again
        if (page.kind == PageKind.GUIDE) if (_state.value.session.ready) loadGuide(page.arg) else _state.update { it.copy(guide = GuideState()) }
        if (page.kind == PageKind.PROFILES) reloadProfiles()
    }

    override fun back() {
        val nav = _state.value.nav
        if (!nav.fullscreen && nav.page?.kind == PageKind.PAIR) forgetPairing()
        when {
            nav.fullscreen -> navigate { it.copy(fullscreen = false) }
            nav.pages.isNotEmpty() -> navigate { it.copy(pages = it.pages.dropLast(1)) }
            else -> openSection(Section.LIVE)
        }
    }

    override fun setFullscreen(on: Boolean) = navigate { it.copy(fullscreen = on) }

    private fun ask(about: Question.About, confirm: () -> Unit) =
        _state.update { it.copy(question = Question(about, confirm)) }

    override fun answer(yes: Boolean) {
        val question = _state.value.question ?: return
        _state.update { it.copy(question = null) }
        if (yes) question.confirm()
    }

    // Commands

    private fun say(resource: Int) { _messages.tryEmit(Message(resource = resource)) }

    private fun report(e: Exception) {
        val message = when {
            e is RemoteException && !e.message.isNullOrBlank() && e.message != e.code -> Message(text = e.message)
            e is RemoteException -> Message(
                resource = when (e.code) {
                    "busy" -> R.string.error_busy
                    "recording" -> R.string.error_recording
                    "not_allowed" -> R.string.error_not_allowed
                    "not_attached", "not_running" -> R.string.error_not_running
                    "not_supported" -> R.string.error_not_supported
                    "timeout" -> R.string.error_timeout
                    "below_horizon" -> R.string.error_below_horizon
                    "no_location" -> R.string.error_no_location
                    else -> R.string.error_failed
                },
            )
            else -> Message(resource = R.string.error_not_connected)
        }
        _messages.tryEmit(message)
    }

    private fun command(action: suspend CoroutineScope.(RemoteSession) -> Unit) {
        viewModelScope.launch {
            try {
                action(require())
            } catch (e: RemoteException) {
                report(e)
            } catch (e: IOException) {
                report(e)
            }
        }
    }

    /** Runs [action]; when it would destroy a recording the user is asked and it runs again with force. */
    private fun commandWithForce(action: suspend (RemoteSession, Boolean) -> Unit) = command { session ->
        try {
            action(session, false)
        } catch (e: RemoteException) {
            if (e.code != "recording") throw e
            val recording = session.state.value.status?.recording
            ask(if (recording?.active == true) Question.About.RecordingRuns(recording.file) else losesOnPc(e)) {
                command { action(it, true) }
            }
        }
    }

    /** The PC says `recording` for everything that would be lost, for example channels that were entered by hand. */
    private fun losesOnPc(e: RemoteException) =
        Question.About.LosesOnPc(if (e.message == e.code) "" else e.message.orEmpty())

    override fun reloadProfiles() = command { it.loadProfiles() }

    override fun openProfile(profile: Profile) {
        if (_state.value.session.opening != null) return
        dish.release()
        navigate { it.copy(pages = emptyList(), section = if (it.section == Section.MORE) Section.LIVE else it.section) }
        if (profile.running && profile.instance != 0) command { it.attach(profile.instance) } else start(profile, emptyList(), false)
    }

    private fun start(profile: Profile, close: List<Int>, force: Boolean): Unit = command { session ->
        try {
            session.startProfile(profile.name, close, force)
        } catch (e: RemoteException) {
            when (e.code) {
                "tuner_in_use" -> {
                    val holders = e.instances
                    if (holders.isEmpty()) throw e
                    val known = session.state.value.instances.filter { it.instance in holders }
                    ask(Question.About.TunerInUse(profile, known)) { start(profile, close + holders, force) }
                }
                "recording" -> {
                    val titles = recordingTitles(session, close)
                    ask(if (titles.isEmpty()) losesOnPc(e) else Question.About.RecordingRuns(titles)) { start(profile, close, true) }
                }
                else -> throw e
            }
        }
    }

    private fun recordingTitles(session: RemoteSession, instances: List<Int>) =
        session.state.value.instances.filter { it.instance in instances && it.recording }.joinToString { it.title }

    override fun closeProfile(profile: Profile) {
        val instance = _state.value.session.instances.firstOrNull { it.instance == profile.instance }
        ask(Question.About.CloseInstance(profile.title, instance?.recording == true)) {
            close(profile, instance?.recording == true)
        }
    }

    private fun close(profile: Profile, force: Boolean): Unit = command { session ->
        try {
            session.closeInstance(profile.instance, force)
        } catch (e: RemoteException) {
            if (e.code != "recording" || force) throw e
            // The recording has begun since the question was shown, or something else would be lost
            val records = session.state.value.instances.any { it.instance == profile.instance && it.recording }
            ask(if (records) Question.About.CloseInstance(profile.title, true) else losesOnPc(e)) { close(profile, true) }
        }
    }

    // Live picture

    private fun playLive() {
        val settings = container.settings.settings.value
        live.start(_state.value.session.attached, settings.qualityHome, settings.qualityInternet)
    }

    override fun startLive() {
        liveWanted = true
        if (_state.value.session.attached != 0) playLive()
    }

    override fun stopLive() {
        liveWanted = false
        live.stop()
        navigate { it.copy(fullscreen = false) }
    }

    override fun setQuality(quality: Quality) = live.setQuality(quality)

    override fun setAudio(pid: Int) = live.setAudio(pid)

    override fun setMuted(muted: Boolean) = live.setMuted(muted)

    // Programs

    override fun showsPrograms(visible: Boolean) { session?.programsVisible = visible }

    override fun select(program: Program, pid: Int) = command { it.select(program.program, pid) }

    override fun wantThumbnail(program: Program) {
        val pid = program.videoPid ?: return
        val session = session ?: return
        if (program.scrambled || pid.scrambled || !session.state.value.ready) return
        val now = System.nanoTime() / 1_000_000
        // Another transponder can have the same number for another program
        val last = previews[program.program]?.takeIf { it.pid == pid.pid }
        if (last != null && (last.waiting || now - last.time < last.pause)) return
        val mine = Preview(pid.pid, now, last?.failures ?: 0)
        previews[program.program] = mine
        viewModelScope.launch {
            val picture = try {
                thumbnailTurns.withPermit {
                    val answer = session.request("thumbnail") {
                        put("program", program.program)
                        put("pid", pid.pid)
                        put("width", THUMBNAIL_WIDTH)
                    }
                    withContext(Dispatchers.Default) { decodePicture(answer.text("jpeg")) }
                }
            } catch (_: RemoteException) {
                null
            } catch (_: IOException) {
                null
            }
            mine.waiting = false
            if (picture != null && previews[program.program] === mine) {
                mine.failures = 0
                thumbnails.pictures[program.program] = picture.asImageBitmap()
            }
        }
    }

    /** The size is looked at first, so that a wrong picture can't fill the memory. */
    private fun decodePicture(base64: String): Bitmap? = try {
        val data = Base64.getDecoder().decode(base64)
        val options = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(data, 0, data.size, options)
        if (options.outWidth !in 1..2048 || options.outHeight !in 1..2048) null
        else BitmapFactory.decodeByteArray(data, 0, data.size)
    } catch (_: IllegalArgumentException) {
        null
    }

    override fun loadGuide(program: Int) {
        val name = _state.value.session.programs.firstOrNull { it.program == program }?.name.orEmpty()
        _state.update { it.copy(guide = GuideState(program, name, loading = true)) }
        viewModelScope.launch {
            val result = try {
                GuideState(program, name, events = require().epg(program))
            } catch (e: RemoteException) {
                GuideState(program, name, problem = e.message.orEmpty())
            } catch (_: IOException) {
                GuideState(program, name, problem = "")
            }
            _state.update { if (it.guide.program == program) it.copy(guide = result) else it }
        }
    }

    override fun askKey(program: Program) = _state.update { it.copy(key = KeyEntry(program.program, program.name.ifBlank { program.program.toString() })) }

    override fun closeKey() = _state.update { it.copy(key = null) }

    /** The key must not get into a log or a message. */
    override fun sendKey(key: String, force: Boolean) {
        val entry = _state.value.key?.takeIf { !it.working } ?: return
        fun show(new: KeyEntry?) = _state.update { if (it.key?.program == entry.program) it.copy(key = new) else it }
        show(KeyEntry(entry.program, entry.name, working = true, sent = key))
        viewModelScope.launch {
            try {
                require().setKey(entry.program, key, force)
                show(null)
                say(R.string.message_key)
            } catch (e: RemoteException) {
                show(KeyEntry(entry.program, entry.name, sent = key, checksumWrong = e.code == "wrong_checksum", problem = e.message))
            } catch (e: IOException) {
                show(KeyEntry(entry.program, entry.name))
                report(e)
            }
        }
    }

    // Recording

    override fun openFolder(path: String?) {
        _state.update { it.copy(folders = (it.folders ?: FolderChoice()).copy(loading = true, problem = null)) }
        viewModelScope.launch {
            val new: (FolderChoice) -> FolderChoice = try {
                val folders = require().folders(path)
                ({ FolderChoice(folders, false) })
            } catch (e: RemoteException) {
                // The folder from last time may be gone: then it begins with the drives
                if (path != null && _state.value.folders?.folders == null) return@launch openFolder("")
                ({ it.copy(loading = false, problem = e.message.orEmpty()) })
            } catch (e: IOException) {
                report(e)
                ({ it.copy(loading = false) })
            }
            _state.update { it.copy(folders = it.folders?.let(new)) }
        }
    }

    override fun chooseFolder(path: String?) {
        _state.update { it.copy(folders = null, recordFolder = path) }
        _state.value.host?.let { container.settings.setRecordFolder(it.id, path) }
    }

    override fun closeFolders() = _state.update { it.copy(folders = null) }

    override fun record(kind: String, program: Int, pids: List<Int>, minutes: Int?, name: String) = command {
        val possible = it.state.value.status?.can?.folders == true
        val file = it.record(kind, program, pids, minutes, _state.value.recordFolder.takeIf { possible }, if (possible) name.trim() else "")
        _messages.tryEmit(Message(resource = R.string.message_recording, argument = file))
    }

    override fun stopRecording() {
        val recording = _state.value.session.status?.recording ?: return
        ask(Question.About.StopRecording(recording.name.ifEmpty { recording.file })) { command { it.stopRecording() } }
    }

    // Tuning

    /** The screen asks as long as the list is missing. The user hears only once why it doesn't come. */
    private fun load(what: String, action: suspend (RemoteSession) -> Unit) {
        if (!loading.add(what)) return
        viewModelScope.launch {
            try {
                action(require())
                complained -= what
            } catch (e: RemoteException) {
                if (complained.add(what)) report(e)
            } catch (_: IOException) {
                // The state of the connection is on the screen
            } finally {
                loading -= what
            }
        }
    }

    override fun loadSatellites() = load("satellites") { it.loadSatellites() }

    override fun loadTransponders(satellite: Int) = load("transponders $satellite") { it.loadTransponders(satellite) }

    override fun tune(tuning: RecentTuning) = commandWithForce { session, force ->
        session.tune(TuneRequest(tuning.frequency, tuning.polarity, tuning.symbolRate, tuning.input, tuning.standard), force)
        val host = _state.value.host
        val profile = session.state.value.attachedProfile
        if (host != null && profile != null) {
            val recent = container.settings.addRecent(host.id, profile, tuning)
            _state.update { it.copy(recent = recent) }
        }
    }

    override fun tuneAgain() = commandWithForce { session, force -> session.restart(force) }

    override fun startScan(from: Double?, to: Double?, polarity: String?) =
        commandWithForce { session, force -> session.startScan(from, to, polarity, force) }

    override fun stopScan() = command { it.stopScan() }

    override fun tuneToScanned(index: Int, program: Int, pid: Int) = commandWithForce { session, force ->
        val now = session.state.value
        val item = now.scan.items.firstOrNull { it.index == index }
        val tuning = now.status?.tuning
        // On this transponder already: no need to wait until it's tuned again
        val here = item != null && tuning != null && now.status.lock != false && kotlin.math.abs(tuning.frequency - item.frequency) < 1 && tuning.polarity == item.polarity
        if (program != 0 && here && !now.scan.active && now.programs.any { it.program == program }) session.select(program, pid)
        else session.tuneToScanned(index, force, program, pid)
        if (program != 0) {
            openSection(Section.LIVE)
            if (session.state.value.status?.can?.video == true) startLive()
        }
    }

    // Blindscan the Belt

    override fun showsArc(visible: Boolean) {
        arcVisible = visible
        session?.arcVisible = visible
    }

    override fun loadArcInfo() = load("arc") { it.loadArcInfo() }

    override fun setArcPlaces(places: List<ArcPlace>) = command { it.setArc(places = places) }

    override fun startArc(from: Double?, to: Double?, polarity: String?, peak: Boolean, speed: Double?) = commandWithForce { session, force ->
        session.setArc(from, to, polarity, peak, speed)
        session.startArc(force)
    }

    override fun stopArc() = command { it.stopArc() }

    override fun dishIsThere() = command { it.dishIsThere() }

    override fun tuneToArc(item: ScanItem, program: Int, pid: Int) = commandWithForce { session, force ->
        val run = session.state.value.arc.run
        val attached = session.state.value.attached
        val (profile, way) = session.tuneToArc(run, item.index, program, pid, force)
        if (way > 0) _messages.tryEmit(Message(resource = R.string.arc_moves, argument = way.toString()))
        if (program != 0) openSection(Section.LIVE)
        if (profile != null) follow(session, attached, profile, item, way, program, pid)
        else if (program != 0 && session.state.value.status?.can?.video == true) startLive()
    }

    /** The other tuner of the dish has a TSReader of its own. The app goes there when it shows the transponder. */
    private fun follow(session: RemoteSession, attached: Int, profile: String, item: ScanItem, way: Int, program: Int, pid: Int) {
        followJob?.cancel()
        // Going to the other one ends what belongs to this one, but not this
        val job = viewModelScope.launch(start = kotlinx.coroutines.CoroutineStart.LAZY) {
            try {
                delay(way * 1_000L)
                val other = withTimeoutOrNull(OTHER_TIME) {
                    session.state.map { s -> s.profiles.firstOrNull { it.running && it.instance != 0 && (it.name == profile || it.title == profile) } }.first { it != null }
                } ?: return@launch
                if (session.state.value.attached != attached) return@launch
                followJob = null
                session.attach(other.instance)
                if (program == 0) return@launch
                startLive()
                withTimeoutOrNull(OTHER_TIME) {
                    session.state.first { s ->
                        s.attached != other.instance || s.status?.lock == true && kotlin.math.abs(s.status.tuning.frequency - item.frequency) < 1.5 && s.programs.any { it.program == program }
                    }
                } ?: return@launch
                if (session.state.value.attached == other.instance) session.select(program, pid)
            } catch (e: RemoteException) {
                report(e)
            } catch (e: IOException) {
                report(e)
            }
        }
        followJob = job
        job.start()
    }

    override fun wantArcPicture(item: ScanItem, picture: Int) {
        val session = session ?: return
        val run = session.state.value.arc.run
        val key = arcKey(run, item, picture)
        if (!session.state.value.ready || key in thumbnails.arc || !arcAsked.add(key)) return
        viewModelScope.launch {
            try {
                val bitmap = thumbnailTurns.withPermit {
                    val answer = session.request("arc_picture") { put("run", run); put("item", item.index); put("picture", picture) }
                    withContext(Dispatchers.Default) { decodePicture(answer.text("jpeg")) }
                }
                if (bitmap == null || key !in arcAsked) return@launch
                thumbnails.arc[key] = bitmap.asImageBitmap()
                arcOrder.addLast(key)
                if (arcOrder.size > ARC_PICTURES) arcOrder.removeFirst().let { thumbnails.arc.remove(it); arcAsked.remove(it) }
            } catch (_: RemoteException) {
                // It isn't there any more
            } catch (_: IOException) {
                arcAsked.remove(key)
            }
        }
    }

    override fun ignoreArc(item: ScanItem) = command { it.ignoreArc(it.state.value.arc.run, item.index) }

    override fun dontIgnoreArc(one: ArcIgnored) = command { it.dontIgnoreArc(one) }

    // Dish

    override fun holdDish(direction: Direction) = dish.press(direction)

    override fun releaseDish() = dish.release()

    override fun stopDish() = dish.stopNow()

    override fun stepDish(direction: Direction, steps: Int) = command {
        it.positioner("step") { put("direction", direction.word); put("steps", steps) }
    }

    override fun goToPosition(position: Int) = command {
        it.positioner("goto") { put("position", position) }
        _messages.tryEmit(Message(resource = R.string.message_goto, argument = position.toString()))
    }

    override fun goToOrbital(orbital: Double, west: Boolean) = command {
        val answer = it.positioner("usals") { put("orbital", orbital); put("west", west) }
        _messages.tryEmit(Message(resource = R.string.message_usals, argument = answer.text("angle").ifEmpty { "?" }))
    }

    override fun storePosition(position: Int) = ask(Question.About.StorePosition(position)) {
        command { it.positioner("store") { put("position", position); put("confirm", true) } }
    }

    override fun assignPosition(satellite: Satellite, position: Int?) = command { it.assignPosition(satellite, position) }

    override fun setLimit(limit: String) = ask(Question.About.SetLimit(limit)) {
        command { it.positioner("limit") { put("limit", limit); put("confirm", true) } }
    }

    // Settings

    override fun setAlignTone(on: Boolean) = container.settings.update { it.copy(alignTone = on) }
    override fun setTheme(theme: ThemeChoice) = container.settings.update { it.copy(theme = theme) }
    override fun setSystemColors(on: Boolean) = container.settings.update { it.copy(systemColors = on) }

    private fun storeQuality(home: Boolean, quality: Quality) =
        container.settings.update { if (home) it.copy(qualityHome = quality) else it.copy(qualityInternet = quality) }

    private fun chooseQuality(home: Boolean, quality: Quality) {
        storeQuality(home, quality)
        container.settings.settings.value.let { live.setQualities(it.qualityHome, it.qualityInternet) }
    }

    override fun setQualityHome(quality: Quality) = chooseQuality(true, quality)
    override fun setQualityInternet(quality: Quality) = chooseQuality(false, quality)

    override fun setAutoPlay(on: Boolean) = container.settings.update { it.copy(autoPlay = on) }
    override fun setKeepScreenOn(on: Boolean) = container.settings.update { it.copy(keepScreenOn = on) }
}
