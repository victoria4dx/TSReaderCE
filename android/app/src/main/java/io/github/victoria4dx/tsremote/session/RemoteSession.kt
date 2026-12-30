package io.github.victoria4dx.tsremote.session

import io.github.victoria4dx.tsremote.net.Arc
import io.github.victoria4dx.tsremote.net.ArcIgnored
import io.github.victoria4dx.tsremote.net.ArcInfo
import io.github.victoria4dx.tsremote.net.ArcPlace
import io.github.victoria4dx.tsremote.net.HostLink
import io.github.victoria4dx.tsremote.net.Event
import io.github.victoria4dx.tsremote.net.Folders
import io.github.victoria4dx.tsremote.net.Instance
import io.github.victoria4dx.tsremote.net.LinkListener
import io.github.victoria4dx.tsremote.net.Login
import io.github.victoria4dx.tsremote.net.OtherCertificateException
import io.github.victoria4dx.tsremote.net.PositionerInfo
import io.github.victoria4dx.tsremote.net.Profile
import io.github.victoria4dx.tsremote.net.Programs
import io.github.victoria4dx.tsremote.net.ProtocolException
import io.github.victoria4dx.tsremote.net.REQUEST_TIMEOUT
import io.github.victoria4dx.tsremote.net.RemoteException
import io.github.victoria4dx.tsremote.net.Satellite
import io.github.victoria4dx.tsremote.net.Scan
import io.github.victoria4dx.tsremote.net.ScanItem
import io.github.victoria4dx.tsremote.net.Status
import io.github.victoria4dx.tsremote.net.Transponder
import io.github.victoria4dx.tsremote.net.decode
import io.github.victoria4dx.tsremote.net.number
import java.io.IOException
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.serialization.builtins.ListSerializer
import kotlinx.serialization.builtins.serializer
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonObjectBuilder
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.add
import kotlinx.serialization.json.addJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonArray

private val RETRY_DELAYS = longArrayOf(500, 1_000, 2_000, 4_000, 8_000, 15_000)
/** The PC may have to end recordings and close other ones first. */
private const val START_TIMEOUT = 150_000L
private const val ATTACH_TIMEOUT = 20_000L
private const val LIST_TRIES = 4
private const val ATTACH_TRIES = 4
/** Between two times the results are loaded: with pictures they change many times a second. */
private const val ARC_PAUSE = 1_200L
private const val PROBE_TIMEOUT = 3_000L
private const val RATES_HOME = 3_000L
private const val RATES_INTERNET = 10_000L

/** The instance to attach to after the login: the number may have changed when the PC was started again. */
data class Wanted(val profile: String, val instance: Int = 0)

/**
 * The connection to one PC and all that is known about it. It keeps itself connected until [stop] and attaches again to
 * the TSReader that was used before. Everything runs in [scope], which has a single thread (the main thread in the app).
 */
class RemoteSession(
    private val scope: CoroutineScope,
    private val open: suspend (LinkListener) -> HostLink,
    wanted: Wanted? = null,
    private val clock: () -> Long = { System.nanoTime() / 1_000_000 },
    private val onLogin: (Login, HostLink) -> Unit = { _, _ -> },
    private val onDetached: () -> Unit = {},
) {
    private val _state = MutableStateFlow(SessionState(opening = null))
    val state: StateFlow<SessionState> = _state.asStateFlow()

    var wanted: Wanted? = wanted
        private set

    /** The program list is on the screen: its rates and titles are kept up to date. */
    var programsVisible = false
        set(value) {
            field = value
            if (value) wakeRates.trySend(Unit)
        }

    /** The results of Blindscan the Belt are on the screen. Hours of them needn't cross the Internet for nobody. */
    var arcVisible = false
        set(value) {
            field = value
            if (value) refreshArc()
        }

    private val wakeUp = Channel<Unit>(Channel.CONFLATED)
    private val wakeRates = Channel<Unit>(Channel.CONFLATED)
    private var connection: Job? = null
    private var link: HostLink? = null
    private var programsJob: Job? = null
    private var scanJob: Job? = null
    private var arcJob: Job? = null
    private var arcLoaded: Pair<Int, Long>? = null
    private var arcVersions = emptyMap<Int, Long>()
    private var tunings = 0

    /** The newest state of the scan the PC has told about. The list that was loaded can be older. */
    private var announcedScan = -1L

    fun start() {
        if (connection?.isActive == true) return
        connection = scope.launch { keepConnected() }
    }

    fun stop() {
        connection?.cancel()
        connection = null
        link?.close()
        link = null
        _state.update { it.copy(link = LinkState.Off, opening = null) }
    }

    /** Doesn't wait for the next try. */
    fun retryNow() {
        if (_state.value.link == LinkState.Refused) return start()
        wakeUp.trySend(Unit)
    }

    /** The phone is in another network now. Finds out quickly whether the connection has survived that. */
    fun networkChanged() {
        retryNow()
        val current = link ?: return
        scope.launch {
            try {
                current.request("ping", PROBE_TIMEOUT)
            } catch (_: Exception) {
                current.close()
            }
        }
    }

    private suspend fun keepConnected() {
        var failures = 0
        var problem: LinkProblem? = null
        while (true) {
            _state.update { it.copy(link = LinkState.Connecting(failures, problem)) }
            val events = Channel<Pair<String, JsonObject>>(Channel.UNLIMITED)
            val listener = object : LinkListener {
                override fun onEvent(name: String, event: JsonObject) { events.trySend(name to event) }
            }
            val opened = try {
                open(listener)
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                if (e is RemoteException && e.code == "auth") {
                    _state.update { it.copy(link = LinkState.Refused, status = null, attached = 0) }
                    return
                }
                problem = problemOf(e)
                val wait = RETRY_DELAYS[failures.coerceAtMost(RETRY_DELAYS.lastIndex)]
                failures++
                while (wakeUp.tryReceive().isSuccess) { /* an old one must not count */ }
                _state.update { it.copy(link = LinkState.Waiting(failures, clock() + wait, problem)) }
                withTimeoutOrNull(wait) { wakeUp.receive() }
                continue
            }
            failures = 0
            problem = LinkProblem.LOST
            try {
                link = opened
                useLink(opened, events)
            } finally {
                opened.close()
                if (link === opened) link = null
            }
        }
    }

    private suspend fun useLink(opened: HostLink, events: Channel<Pair<String, JsonObject>>) = coroutineScope {
        val login = opened.login
        _state.update {
            it.copy(
                link = LinkState.Online(opened.address.display(), opened.home),
                pcVersion = login.version,
                mayMoveDish = login.positioner,
                attachedNow = false,
            )
        }
        onLogin(login, opened)
        val work = launch {
            launch { for ((name, event) in events) handleEvent(name, event) }
            launch { restore() }
            launch { keepRates(opened.home) }
        }
        opened.closed.await()
        work.cancel()
    }

    private fun problemOf(e: Exception): LinkProblem = when (e) {
        is OtherCertificateException -> LinkProblem.OTHER_PC
        is ProtocolException -> LinkProblem.PROTOCOL
        is RemoteException -> if (e.code == "timeout") LinkProblem.NO_ANSWER else LinkProblem.PROTOCOL
        else -> LinkProblem.UNREACHABLE
    }

    /** Loads the lists after the login and goes back to the TSReader that was used before. */
    private suspend fun restore() {
        var tries = 0
        try {
            while (true) {
                val loaded = try {
                    loadProfiles()
                    true
                } catch (_: RemoteException) {
                    false
                }
                // Also with the list from before the connection was lost: without it the old values would stay there as if they were new
                attachAgain()
                // After that the screen offers to load the list again
                if (loaded || ++tries >= LIST_TRIES) return
                delay(tries * 1_000L)
            }
        } catch (_: IOException) {
            // The connection has ended, the next one tries again
        }
    }

    /** The TSReader that was used before, also when it has another number now, or the only one there is. */
    private fun lastUsed(): Instance? {
        val instances = _state.value.instances
        val before = wanted ?: return instances.singleOrNull()
        return instances.firstOrNull { it.instance == before.instance && it.profile == before.profile }
            ?: instances.firstOrNull { it.profile == before.profile }
    }

    /** The PC doesn't know after a new login what this device was attached to. */
    private suspend fun attachAgain() {
        var tries = 0
        while (true) {
            // The user may open another one between two tries. That one stays
            _state.first { it.opening == null }
            if (_state.value.attachedNow) return
            val target = if (tries < ATTACH_TRIES) lastUsed() else null
            // The old values must not stand there as if they were new
            if (target == null) return letGo()
            try {
                return change(target.instance)
            } catch (e: RemoteException) {
                // The PC can be busy just after the start
                if (e.code == "not_running" || e.code == "not_supported") tries = ATTACH_TRIES
                else if (++tries < ATTACH_TRIES) delay(tries * 1_000L)
            }
        }
    }

    private fun letGo() {
        if (_state.value.attached == 0) return
        forgetInstance()
        onDetached()
    }

    private fun handleEvent(name: String, event: JsonObject) {
        try {
            when (name) {
                "status" -> takeStatus(event["status"].decode(Status.serializer()))
                "instances" -> takeInstances(event["instances"].decode(ListSerializer(Instance.serializer())))
                "arc" -> takeArc(event["arc"].decode(Arc.serializer()))
                "scan" -> takeScan(event["scan"].decode(Scan.serializer()))
                "detached" -> if (event.number("instance") == _state.value.attached) letGo()
                "device" -> takePermission(event["positioner"].decode(Boolean.serializer()))
            }
        } catch (_: RemoteException) {
            // An event that can't be understood is no reason to give up the connection
        }
    }

    private fun takeStatus(status: Status) {
        val before = _state.value
        if (before.attached == 0 || (status.instance != 0 && status.instance != before.attached)) return
        val old = before.status?.tuning
        val new = status.tuning
        if (old != null && (old.frequency != new.frequency || old.polarity != new.polarity || old.input != new.input)) tunings++
        val sample = Sample(clock(), status.snr?.toFloat(), status.lock, tunings, status.rough)
        _state.update { it.copy(status = status, history = it.history.plus(sample)) }
        if (status.tablesVersion != before.programsVersion) refreshPrograms()
    }

    private fun takeInstances(instances: List<Instance>) {
        _state.update { state ->
            val running = instances.associateBy { it.profile }
            state.copy(
                instances = instances,
                profiles = state.profiles.map { p ->
                    p.copy(running = running[p.name] != null, instance = running[p.name]?.instance ?: 0)
                },
            )
        }
    }

    /** Somebody has changed on the PC whether this device may move the dish. */
    private fun takePermission(positioner: Boolean) {
        _state.update { it.copy(mayMoveDish = positioner) }
        if (positioner && _state.value.status?.can?.positioner == true) scope.launch { quietly { loadPositioner() } }
    }

    private fun takeScan(scan: Scan) {
        announcedScan = scan.version
        val before = _state.value.scan
        _state.update { it.copy(scan = scan.copy(items = before.items, version = before.version)) }
        if (scan.version != before.version) refreshScan()
    }

    private fun takeArc(arc: Arc) {
        // Another run: the old transponders have other numbers
        val same = arc.run == _state.value.arc.run
        _state.update { it.copy(arc = arc.copy(satellites = if (same) it.arc.satellites else emptyList()), arcItems = if (same) it.arcItems else emptyMap()) }
        refreshArc()
    }

    private fun refreshArc() {
        val state = _state.value
        if (!arcVisible || !state.ready || arcJob?.isActive == true || arcLoaded == state.arc.run to state.arc.version) return
        arcJob = scope.launch {
            var tries = 0
            while (arcVisible && _state.value.ready && tries < 3 && arcLoaded != _state.value.arc.run to _state.value.arc.version) {
                val before = arcLoaded
                quietly { loadArc() }
                tries = if (arcLoaded == before) tries + 1 else 0
                delay(ARC_PAUSE)
            }
        }
    }

    /** The list of the satellites, and the transponders of those that have changed. */
    private suspend fun loadArc() {
        val instance = _state.value.attached
        val arc = request("arc_results")["arc"].decode(Arc.serializer())
        if (_state.value.attached != instance) return
        if (arcLoaded?.first != arc.run) arcVersions = emptyMap()
        _state.update { it.copy(arc = arc, arcItems = if (arcVersions.isEmpty()) emptyMap() else it.arcItems) }
        arc.satellites.forEachIndexed { i, satellite ->
            if (arcVersions[i] == satellite.version) return@forEachIndexed
            val items = if (satellite.count == 0) emptyList() else {
                val answer = request("arc_results") { put("satellite", i); put("run", arc.run) }
                withContext(Dispatchers.Default) { answer["items"].decode(ListSerializer(ScanItem.serializer())) }
            }
            if (_state.value.attached != instance) return
            arcVersions = arcVersions + (i to satellite.version)
            _state.update { it.copy(arcItems = it.arcItems + (i to items)) }
        }
        arcLoaded = arc.run to arc.version
    }

    private fun forgetInstance() {
        programsJob?.cancel()
        scanJob?.cancel()
        arcJob?.cancel()
        arcLoaded = null
        arcVersions = emptyMap()
        announcedScan = -1
        _state.update {
            it.copy(
                attached = 0, attachedNow = false, attachedProfile = null, status = null, history = SignalHistory(), programs = emptyList(),
                programsVersion = -1, scan = Scan(), satellites = null, transponders = emptyMap(), positioner = null,
                arc = Arc(), arcItems = emptyMap(), arcInfo = null, arcIgnored = emptyList(),
            )
        }
    }

    private fun refreshPrograms() {
        if (programsJob?.isActive == true) return
        programsJob = scope.launch {
            quietly { loadPrograms() }
            // The list may change several times a second while the tables come in
            delay(500)
        }
    }

    private suspend fun loadPrograms() {
        val instance = _state.value.attached
        val answer = request("programs")
        // Up to 2 MiB: not on the main thread
        val programs = withContext(Dispatchers.Default) { answer.decode(Programs.serializer()) }
        _state.update {
            if (it.attached != instance) it
            // A damaged table can bring a program twice. Everything on the PC works with the first one
            else it.copy(programs = programs.programs.distinctBy { p -> p.program }, programsVersion = programs.tablesVersion)
        }
    }

    private suspend fun keepRates(home: Boolean) {
        while (true) {
            if (!programsVisible) wakeRates.receive()
            delay(if (home) RATES_HOME else RATES_INTERNET)
            if (programsVisible && _state.value.ready) quietly { loadPrograms() }
        }
    }

    private fun refreshScan() {
        if (scanJob?.isActive == true) return
        scanJob = scope.launch {
            var tries = 0
            do {
                quietly { loadScan() }
                delay(700)
                // Something may have come during the pause, also the end of the scan. A refused request isn't repeated for ever
                tries = if (_state.value.scan.active) 0 else tries + 1
            } while (_state.value.scan.version < announcedScan && _state.value.online && tries < 3)
        }
    }

    private suspend fun loadScan() {
        val instance = _state.value.attached
        val answer = request("scan_results")
        val scan = withContext(Dispatchers.Default) { answer["scan"].decode(Scan.serializer()) }
        _state.update { if (it.attached != instance) it else it.copy(scan = scan) }
    }

    private inline fun quietly(action: () -> Unit) {
        try {
            action()
        } catch (_: RemoteException) {
        } catch (_: IOException) {
        }
    }

    // The commands. All of them throw RemoteException when the PC refuses, and IOException without a connection.

    suspend fun request(command: String, timeout: Long = REQUEST_TIMEOUT, build: JsonObjectBuilder.() -> Unit = {}): JsonObject {
        val current = link ?: throw IOException("Not connected")
        return current.request(command, timeout, build)
    }

    /**
     * For what changes something in the TSReader on the screen. While another one is being opened the PC would already give
     * the command to that one, and another dish would move or another recording would end.
     */
    private suspend fun command(command: String, build: JsonObjectBuilder.() -> Unit = {}): JsonObject {
        val now = _state.value
        if (now.online && !now.attachedNow && (now.attached != 0 || now.opening != null)) throw RemoteException("busy", "")
        return request(command, build = build)
    }

    suspend fun loadProfiles() {
        val profiles = request("profiles")["profiles"].decode(ListSerializer(Profile.serializer()))
        val instances = request("instances")["instances"].decode(ListSerializer(Instance.serializer()))
        _state.update { it.copy(profiles = profiles, profilesLoaded = true) }
        takeInstances(instances)
    }

    suspend fun attach(instance: Int) {
        try {
            change(instance)
        } catch (e: RemoteException) {
            // The same one as before, but now the PC doesn't know it any more
            if (!_state.value.attachedNow) letGo()
            throw e
        }
    }

    /** When the new one can't be had it stays with the one before. If that isn't possible either `attachedNow` tells it. */
    private suspend fun change(instance: Int) {
        val before = _state.value.attached
        try {
            attachTo(instance)
        } catch (e: RemoteException) {
            // The PC has already let go of the one before. Without that one its last values would stay on the screen as if they were new
            if (before != instance && _state.value.instances.any { it.instance == before }) {
                try {
                    attachTo(before)
                } catch (_: RemoteException) {
                    letGo()
                }
            }
            throw e
        } finally {
            _state.update { it.copy(opening = null) }
        }
    }

    private suspend fun attachTo(instance: Int) {
        val target = _state.value.instances.firstOrNull { it.instance == instance }
        val profile = target?.profile ?: _state.value.profiles.firstOrNull { it.instance == instance }?.name
        _state.update { it.copy(opening = profile ?: "", attachedNow = false) }
        val answer = request("attach", ATTACH_TIMEOUT) { put("instance", instance) }
        val status = answer["status"].decode(Status.serializer())
        // The same TSReader after a lost connection: the graph goes on
        if (_state.value.attached != instance) forgetInstance()
        val name = profile ?: status.profile
        wanted = Wanted(name, instance)
        _state.update { it.copy(attached = instance, attachedNow = true, attachedProfile = name, programsVersion = -1) }
        takeStatus(status.copy(instance = instance))
        scope.launch {
            quietly { if (status.can.scan) loadScan() }
            quietly { if (status.can.positioner && _state.value.mayMoveDish) loadPositioner() }
        }
    }

    /** Starts TSReader with a profile and attaches to it. [close]: the ones that hold the same tuner. */
    suspend fun startProfile(name: String, close: List<Int> = emptyList(), force: Boolean = false) {
        _state.update { it.copy(opening = name) }
        try {
            val answer = request("start", START_TIMEOUT) {
                put("profile", name)
                if (close.isNotEmpty()) putJsonArray("close") { close.forEach { add(it) } }
                if (force) put("force", true)
            }
            val instance = answer.number("instance") ?: throw RemoteException("bad_answer", "")
            wanted = Wanted(name, instance)
            attach(instance)
            quietly { loadProfiles() }
        } finally {
            _state.update { it.copy(opening = null) }
        }
    }

    suspend fun closeInstance(instance: Int, force: Boolean) {
        request("close", START_TIMEOUT) { put("instance", instance); if (force) put("force", true) }
        if (instance == wanted?.instance) wanted = null
        if (instance == _state.value.attached) forgetInstance()
        quietly { loadProfiles() }
    }

    suspend fun select(program: Int, pid: Int) {
        command("select") { put("program", program); put("pid", pid) }
        // Shown at once, the next status confirms it
        _state.update { it.copy(status = it.status?.copy(program = program, pid = pid)) }
    }

    suspend fun epg(program: Int): List<Event> =
        request("epg") { put("program", program) }["events"].decode(ListSerializer(Event.serializer()))

    suspend fun loadSatellites() {
        val list = request("satellites")["satellites"].decode(ListSerializer(Satellite.serializer()))
        _state.update { it.copy(satellites = list) }
    }

    suspend fun loadTransponders(satellite: Int) {
        val list = request("transponders") { put("satellite", satellite) }["transponders"]
            .decode(ListSerializer(Transponder.serializer()))
        _state.update { it.copy(transponders = it.transponders + (satellite to list)) }
    }

    suspend fun tune(tuning: TuneRequest, force: Boolean) {
        command("tune") {
            putFrequency("frequency", tuning.frequency)
            put("polarity", tuning.polarity)
            put("symbol_rate", tuning.symbolRate)
            tuning.input?.let { put("input", it) }
            if (tuning.standard.isNotEmpty()) put("standard", tuning.standard)
            if (force) put("force", true)
        }
    }

    suspend fun restart(force: Boolean) { command("restart") { if (force) put("force", true) } }

    suspend fun record(kind: String, program: Int, pids: List<Int>, minutes: Int?, folder: String? = null, name: String = ""): String {
        val answer = command("record") {
            put("kind", kind)
            if (kind == "program") put("program", program)
            if (kind == "pids") putJsonArray("pids") { pids.forEach { add(it) } }
            if (minutes != null) put("minutes", minutes)
            if (folder != null) put("folder", folder)
            if (name.isNotBlank()) put("name", name)
        }
        return (answer["file"] as? JsonPrimitive)?.contentOrNull.orEmpty()
    }

    suspend fun stopRecording() { command("record_stop") }

    suspend fun startScan(from: Double?, to: Double?, polarity: String?, force: Boolean) {
        command("scan") {
            from?.let { putFrequency("from", it) }
            to?.let { putFrequency("to", it) }
            polarity?.let { put("polarity", it) }
            if (force) put("force", true)
        }
        _state.update { it.copy(scan = Scan(active = true, phase = "search", from = from ?: 0.0, to = to ?: 0.0, polarity = polarity.orEmpty())) }
        scope.launch { quietly { loadScan() } }
    }

    suspend fun stopScan() {
        command("scan_stop")
        // The event with the end comes too, but it may take a while when the tuner is just being tuned
        scope.launch { quietly { loadScan() } }
    }

    private fun isOnScreen(instance: Int) = _state.value.let { it.attachedNow && it.attached == instance }

    /** [program] and [pid]: what the PC selects as soon as the transponder is there. */
    suspend fun tuneToScanned(index: Int, force: Boolean, program: Int = 0, pid: Int = 0) {
        afterScan { command("scan_tune") { put("index", index); if (program != 0) put("program", program); if (pid != 0) put("pid", pid); if (force) put("force", true) } }
    }

    private suspend fun afterScan(action: suspend () -> JsonObject): JsonObject {
        // At the end of a scan the PC first tunes back to where it was, for some seconds
        val end = System.nanoTime() + 12_000_000_000L
        val instance = _state.value.attached
        while (true) {
            try {
                return action()
            } catch (e: RemoteException) {
                if (e.code != "busy" || !isOnScreen(instance) || !_state.value.status?.dialog.isNullOrEmpty() || System.nanoTime() > end) throw e
                delay(400)
                // Another TSReader was opened meanwhile: this must not reach that one
                if (!isOnScreen(instance)) throw e
            }
        }
    }

    // Blindscan the Belt

    suspend fun loadArcInfo() {
        val info = request("arc_info").decode(ArcInfo.serializer())
        val ignored = request("arc_ignored")["ignored"].decode(ListSerializer(ArcIgnored.serializer()))
        _state.update { it.copy(arcInfo = info, arcIgnored = ignored) }
    }

    /** Only what isn't null changes. The PC answers with all of it. */
    suspend fun setArc(from: Double? = null, to: Double? = null, polarity: String? = null, peak: Boolean? = null, speed: Double? = null, places: List<ArcPlace> = emptyList()) {
        val answer = command("arc_set") {
            from?.let { putFrequency("from", it) }
            to?.let { putFrequency("to", it) }
            polarity?.let { put("polarity", it) }
            peak?.let { put("peak", it) }
            speed?.let { put("speed", it) }
            if (places.isNotEmpty()) putJsonArray("satellites") {
                for (p in places) addJsonObject {
                    put("orbital", p.orbital)
                    put("west", p.west)
                    put("wanted", p.wanted)
                    putJsonArray("skip") { p.skip.forEach { add(it) } }
                }
            }
        }
        _state.update { it.copy(arcInfo = answer.decode(ArcInfo.serializer())) }
    }

    suspend fun startArc(force: Boolean) { afterScan { command("arc_start") { if (force) put("force", true) } } }

    suspend fun stopArc() { command("arc_stop") }

    suspend fun dishIsThere() { command("arc_there") }

    /** The profile of the other TSReader that will show it, or null, and how many seconds the dish needs. */
    suspend fun tuneToArc(run: Int, item: Int, program: Int, pid: Int, force: Boolean): Pair<String?, Int> {
        val answer = afterScan {
            command("arc_tune") {
                put("run", run); put("item", item)
                if (program != 0) put("program", program)
                if (pid != 0) put("pid", pid)
                if (force) put("force", true)
            }
        }
        return (answer["profile"] as? JsonPrimitive)?.contentOrNull to (answer.number("way") ?: 0)
    }

    suspend fun ignoreArc(run: Int, item: Int) {
        command("arc_ignore") { put("run", run); put("item", item) }
        loadArcInfo()
    }

    suspend fun dontIgnoreArc(one: ArcIgnored) {
        command("arc_unignore") {
            put("orbital", one.orbital); put("west", one.west); put("frequency", one.frequency); put("polarity", one.polarity); put("symbol_rate", one.symbolRate)
        }
        loadArcInfo()
    }

    /** [path] null: where recordings go now, empty: the drives. */
    suspend fun folders(path: String?): Folders = request("folders") { if (path != null) put("path", path) }.decode(Folders.serializer())

    suspend fun setKey(program: Int, key: String, force: Boolean) {
        command("key") { put("program", program); put("key", key); if (force) put("force", true) }
    }

    /** Only the list on the PC changes, the motor hears nothing of it. */
    suspend fun assignPosition(satellite: Satellite, position: Int?) {
        command("positioner_assign") {
            put("orbital", satellite.orbital)
            put("west", satellite.west)
            if (position != null) put("position", position)
        }
        loadSatellites()
    }

    suspend fun loadPositioner() {
        val info = request("positioner_info").decode(PositionerInfo.serializer())
        _state.update { it.copy(positioner = info) }
    }

    /** One of the `positioner_` commands. Asks for the last position again afterwards. */
    suspend fun positioner(name: String, build: JsonObjectBuilder.() -> Unit): JsonObject {
        val answer = command("positioner_$name", build)
        scope.launch { quietly { loadPositioner() } }
        return answer
    }

    suspend fun holdDish(direction: Direction) {
        command("positioner_hold") { put("direction", direction.word) }
    }

    /** Goes out in any case. [own]: only what this device moves. */
    suspend fun stopDish(own: Boolean) {
        request("positioner_stop") { if (own) put("own", true) }
        scope.launch { quietly { loadPositioner() } }
    }
}

data class TuneRequest(val frequency: Double, val polarity: String, val symbolRate: Int, val input: Int?, val standard: String = "")

/** Whole megahertz go without the decimal point: that is how the protocol shows them. */
fun JsonObjectBuilder.putFrequency(name: String, value: Double) {
    if (value == Math.rint(value)) put(name, value.toLong()) else put(name, value)
}
