package io.github.victoria4dx.tsremote.host

import io.github.victoria4dx.tsremote.net.HostAddress
import io.github.victoria4dx.tsremote.net.HostLink
import io.github.victoria4dx.tsremote.net.connectFirst
import io.github.victoria4dx.tsremote.session.Direction
import io.github.victoria4dx.tsremote.session.LinkProblem
import io.github.victoria4dx.tsremote.session.LinkState
import io.github.victoria4dx.tsremote.session.RemoteSession
import io.github.victoria4dx.tsremote.session.SessionState
import io.github.victoria4dx.tsremote.session.TuneRequest
import io.github.victoria4dx.tsremote.net.PairedWith
import io.github.victoria4dx.tsremote.net.RemoteException
import io.github.victoria4dx.tsremote.net.text
import java.util.concurrent.Executors
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.async
import kotlinx.coroutines.cancel
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.put
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.Timeout

private const val KU_V = "1.8m Ku-V (99W)"
private const val KU_H = "1.8m Ku-H (99W)"

/** The session keeps itself alive and follows what happens on the PC. */
class SessionTest {
    @get:Rule
    val limit: Timeout = Timeout.seconds(90)

    private lateinit var host: MockHost
    private lateinit var paired: PairedWith
    private lateinit var session: RemoteSession
    private val thread = Executors.newSingleThreadExecutor().asCoroutineDispatcher()
    private val scope = CoroutineScope(SupervisorJob() + thread)
    private var addresses = emptyList<HostAddress>()
    private var detached = 0

    private val state: SessionState get() = session.state.value

    @Before
    fun setUp() {
        MockHost.assumePossible()
        host = MockHost(KU_V)
        addresses = listOf(HostAddress("127.0.0.1", host.port))
        paired = runBlocking { HostLink.pair(addresses[0], null, TEST_CODE, "Test phone", "1.0") }
        session = RemoteSession(
            scope, { listener -> connectFirst(addresses) { HostLink.open(it, paired.credentials, "1.0", listener) } }, onDetached = { detached++ },
        )
    }

    @After
    fun tearDown() {
        if (::session.isInitialized) run { session.stop() }
        scope.cancel()
        thread.close()
        if (::host.isInitialized) host.close()
    }

    /** Commands belong on the thread of the session. */
    private fun <T> run(action: suspend () -> T): T = runBlocking { withTimeout(20_000) { withContext(thread) { action() } } }

    private fun refusal(action: suspend () -> Unit): String = run { try { action(); "nothing" } catch (e: RemoteException) { e.code } }

    private fun startAndAttach() {
        run { session.start() }
        await("the only TSReader is taken") { state.attached != 0 && state.status?.lock == true && state.programs.isNotEmpty() }
    }

    @Test
    fun `goes to the only TSReader and follows it`() {
        startAndAttach()
        assertTrue(state.link is LinkState.Online && (state.link as LinkState.Online).home)
        assertEquals(KU_V, state.attachedProfile)
        assertEquals("PBS HD", state.programs.first().name)
        assertEquals(7, state.profiles.size)
        await("the graph grows every second") { state.history.samples.size >= 3 }
        await("the satellite tuner tells about the motor") { state.positioner?.maxPosition == 255 }
    }

    @Test
    fun `comes back by itself, with the graph, after the PC was gone`() {
        startAndAttach()
        await("samples") { state.history.samples.size >= 2 }
        val before = state.history.samples.first()
        host.tell("listen", "on" to false)
        await("the user sees that") { state.link is LinkState.Waiting }
        assertEquals(LinkProblem.UNREACHABLE, (state.link as LinkState.Waiting).problem)
        assertTrue("the last values stay on the screen", state.status != null && state.programs.isNotEmpty())
        host.tell("listen", "on" to true)
        await("connected again") { state.online && state.opening == null && state.history.samples.size >= 4 }
        assertEquals(before, state.history.samples.first())
        assertEquals(0, detached)
    }

    @Test
    fun `uses the second address when the first is dead`() {
        addresses = listOf(HostAddress("127.0.0.1", 9)) + addresses
        startAndAttach()
        assertEquals(host.address, (state.link as LinkState.Online).address)
    }

    @Test
    fun `finds the TSReader again when it has another number`() {
        startAndAttach()
        val before = state.attached
        host.tell("listen", "on" to false)
        host.tell("close", "instance" to before)
        val now = host.tell("start", "profile" to KU_V)["instance"].toString().toInt()
        host.tell("start", "profile" to "Antenna")
        host.tell("listen", "on" to true)
        await("attached to the new one") { state.attached == now }
    }

    @Test
    fun `tells when TSReader is closed on the PC`() {
        startAndAttach()
        host.tell("close", "instance" to state.attached)
        await("detached") { detached == 1 }
        assertEquals(0, state.attached)
        assertTrue(state.status == null && state.programs.isEmpty())
        await("the list knows it too") { state.instances.isEmpty() && state.profiles.none { it.running } }
    }

    @Test
    fun `a device that was removed doesn't try again`() {
        host.tell("forget")
        run { session.start() }
        await("refused") { state.link == LinkState.Refused }
        Thread.sleep(700)
        assertEquals(LinkState.Refused, state.link)
    }

    @Test
    fun `a silent connection is noticed after a change of the network`() {
        startAndAttach()
        host.tell("silence", "seconds" to 5)
        run { session.networkChanged() }
        await("the connection is given up", 5) { !state.online }
        await("and comes back", 20) { state.online }
    }

    @Test
    fun `switches the profile and asks about the tuner and the recording`() {
        startAndAttach()
        val first = state.attached
        run { session.startProfile(KU_H) }
        assertEquals(KU_H, state.attachedProfile)
        assertEquals(2, state.instances.size)
        val refused = run { try { session.startProfile(""); null } catch (e: RemoteException) { e } }!!
        assertEquals("tuner_in_use", refused.code)
        assertEquals(listOf(first), refused.instances)
        assertEquals("a refused start leaves everything as it is", KU_H, state.attachedProfile)

        run { session.attach(first) }
        assertTrue(run { session.record("program", 1, emptyList(), 5) }.startsWith("PBS HD"))
        assertEquals("recording", refusal { session.startProfile("", close = listOf(first)) })
        assertEquals("recording", refusal { session.closeInstance(first, false) })
        assertEquals("recording", refusal { session.tune(TuneRequest(11780.0, "H", 30000, null), false) })
        run { session.startProfile("", close = listOf(first), force = true) }
        assertEquals("", state.attachedProfile)
        assertFalse(state.instances.any { it.instance == first })
    }

    @Test
    fun `stays at the TSReader before when another one can't be attached`() {
        startAndAttach()
        val first = state.attached
        val other = host.tell("start", "profile" to KU_H)["instance"].toString().toInt()
        host.tell("fail", "cmd" to "attach", "error" to "not_supported")
        assertEquals("not_supported", refusal { session.attach(other) })
        assertEquals(first, state.attached)
        assertEquals(KU_V, state.attachedProfile)
        run { session.select(3, 49) }
        assertEquals(0, detached)

        // Not even the one before can be had any more
        host.tell("fail", "cmd" to "attach", "error" to "busy", "count" to 2)
        assertEquals("busy", refusal { session.attach(other) })
        assertEquals("no old values as if they were new", 0, state.attached)
        assertTrue(state.status == null && detached == 1)
    }

    @Test
    fun `after a lost connection it tries more than once to attach`() {
        startAndAttach()
        host.tell("fail", "cmd" to "attach", "error" to "busy", "count" to 2)
        host.tell("drop")
        await("attached again") { host.log("attach").size == 4 && state.online && state.opening == null }
        run { session.select(3, 49) }
        assertEquals(0, detached)
        host.tell("fail", "cmd" to "attach", "error" to "busy", "count" to 4)
        host.tell("drop")
        await("given up", 20) { detached == 1 && state.attached == 0 }
        assertTrue(state.online)
    }

    @Test
    fun `what the user opens between two tries to attach stays`() {
        startAndAttach()
        val first = state.attached
        val other = host.tell("start", "profile" to KU_H)["instance"].toString().toInt()
        await("the other one is known") { state.instances.size == 2 }
        host.tell("fail", "cmd" to "attach", "error" to "busy", "count" to 1)
        host.tell("drop")
        await("refused once") { host.log("attach").size == 2 && state.online && state.opening == null && !state.attachedNow }
        assertFalse("the last values stand there, but questions have to wait", state.ready)
        assertEquals(first, state.attached)
        run { session.attach(other) }
        assertTrue(state.ready)
        Thread.sleep(2_500)
        assertEquals("it doesn't go back by itself", other, state.attached)
        assertEquals(3, host.log("attach").size)
        assertEquals(0, detached)

        // The user's choice fails too: then it is the one before again, and nothing else is tried
        host.tell("fail", "cmd" to "attach", "error" to "busy", "count" to 2)
        host.tell("drop")
        await("refused once more") { host.log("attach").size == 4 && state.online && state.opening == null }
        assertEquals("busy", refusal { session.attach(first) })
        assertEquals(other, state.attached)
        assertTrue(state.ready)
        Thread.sleep(2_500)
        assertEquals(6, host.log("attach").size)
        assertEquals(0, detached)
    }

    @Test
    fun `it is attached again when the list of the profiles doesn't come`() {
        startAndAttach()
        val before = state.attached
        host.tell("fail", "cmd" to "profiles", "error" to "timeout", "count" to 2)
        host.tell("drop")
        await("attached with the list from before") { host.log("attach").size == 2 && state.ready }
        assertEquals(before, state.attached)
        await("the list was asked for again", 12) { host.log("profiles").size == 4 }
        assertEquals("but nothing was attached twice", 2, host.log("attach").size)
        // A TSReader that has gone in the meantime
        host.tell("listen", "on" to false)
        host.tell("close", "instance" to before)
        host.tell("fail", "cmd" to "profiles", "error" to "timeout", "count" to 9)
        host.tell("listen", "on" to true)
        await("the old values go", 20) { state.attached == 0 && state.status == null && state.online }
        assertEquals(1, detached)
    }

    @Test
    fun `nothing for the TSReader on the screen reaches the one that is being opened`() {
        startAndAttach()
        val first = state.attached
        val other = host.tell("start", "profile" to KU_H)["instance"].toString().toInt()
        await("the other one is known") { state.instances.size == 2 }
        host.tell("delay", "cmd" to "attach", "seconds" to 2)
        host.tell("clear_log")
        val change = scope.async { session.attach(other) }
        await("it is being opened") { state.opening != null }
        assertTrue("the old one is still on the screen", state.attached == first && !state.ready && state.status != null)
        val refused = listOf<suspend () -> Any?>(
            { session.select(1, 0x31) }, { session.tune(TuneRequest(11780.0, "H", 30000, null), true) }, { session.restart(true) },
            { session.record("all", 0, emptyList(), null) }, { session.stopRecording() }, { session.startScan(null, null, null, true) },
            { session.stopScan() }, { session.tuneToScanned(0, true) }, { session.holdDish(Direction.EAST) },
            { session.positioner("goto") { put("position", 3) } }, { session.positioner("step") { put("direction", "east"); put("steps", 1) } },
            { session.positioner("usals") { put("orbital", 99.0); put("west", true) } }, { session.positioner("store") { put("position", 3); put("confirm", true) } },
        )
        for ((n, action) in refused.withIndex()) assertEquals("command $n", "busy", refusal { action() })
        // Only this one goes out whatever happens
        val reading = listOf("attach", "programs", "scan_results", "positioner_info", "ping")
        refusal { session.stopDish(false) }
        run { change.await() }
        assertTrue(state.ready && state.attached == other)
        assertEquals(listOf("positioner_stop"), host.tell("log")["log"]!!.jsonArray.map { it.jsonObject.text("cmd") }.filter { it !in reading })
        run { session.select(1, 0x31) }
    }

    @Test
    fun `the same TSReader that can't be attached any more isn't shown as if it were`() {
        startAndAttach()
        host.tell("fail", "cmd" to "attach", "error" to "busy")
        assertEquals("busy", refusal { session.attach(state.attached) })
        assertTrue(state.attached == 0 && !state.ready && detached == 1)
    }

    @Test
    fun `a program that comes twice is shown once`() {
        startAndAttach()
        val programs = state.programs.map { it.program }
        host.tell("double", "on" to true)
        run { session.tune(TuneRequest(11780.0, "H", 30000, null), false) }
        await("the other list") { state.programs.isNotEmpty() && state.programs.map { it.program } != programs }
        assertEquals(state.programs.map { it.program }.distinct(), state.programs.map { it.program })
    }

    @Test
    fun `hears when the PC changes the permission for the dish`() {
        startAndAttach()
        await("allowed") { state.canMoveDish }
        host.tell("positioner", "on" to false)
        await("not any more") { !state.canMoveDish }
        host.tell("positioner", "on" to true)
        await("allowed again") { state.canMoveDish }
    }

    @Test
    fun `the end of a scan isn't missed`() {
        startAndAttach()
        run { session.startScan(11700.0, 12200.0, "both", false) }
        await("a carrier is being checked", 40) { state.scan.items.any { it.state == "checking" } }
        run { session.stopScan() }
        await("nothing is being checked any more", 5) { !state.scan.active && state.scan.items.none { it.state == "checking" } }
    }

    @Test
    fun `tunes, selects, records and stops`() {
        startAndAttach()
        run { session.select(3, 49) }
        assertEquals("HD01", state.selectedProgram?.name)
        assertTrue(run { session.epg(3) }.size > 10)
        run { session.record("pids", 0, listOf(49, 50), null) }
        await("the recording grows") { state.status?.recording?.let { it.active && it.bytes > 0 } == true }
        run { session.stopRecording() }
        await("the recording ends") { state.status?.recording?.active == false }
        run { session.tune(TuneRequest(11780.0, "H", 30000, 2), false) }
        await("the other transponder") { state.programs.firstOrNull()?.name == "News feed 1" }
        assertEquals(2, state.status?.tuning?.input)
        val request = host.log("tune").last().first
        assertEquals("whole megahertz without a decimal point", "11780", request["frequency"].toString())
        run { session.loadSatellites(); session.loadTransponders(0) }
        assertEquals("Galaxy 16", state.satellites!!.first().name)
        assertEquals(24, state.transponders[0]!!.size)
        assertTrue("the graph marks the change", state.history.samples.map { it.tuning }.distinct().size == 2)
    }

    @Test
    fun `scans, shows the results as they come, and tunes one`() {
        startAndAttach()
        run { session.startScan(11700.0, 12200.0, "both", false) }
        await("first results during the scan") { state.scan.active && state.scan.items.isNotEmpty() }
        await("the scan is done", 40) { state.scan.phase == "done" && state.scan.items.count { it.lock } == 4 }
        val best = state.scan.items.first { it.services.any { s -> s.name == "PBS HD" } }
        run { session.tuneToScanned(best.index, false) }
        await("tuned") { state.programs.firstOrNull()?.name == "PBS HD" }
    }

    @Test
    fun `scans the arc, with the transponders of every satellite`() {
        startAndAttach()
        run { session.loadArcInfo() }
        val info = state.arcInfo!!
        assertEquals(listOf("H", "V"), info.tuners.map { it.polarity })
        run { session.setArc(places = listOf(info.satellites[3].copy(wanted = false), info.satellites[2].copy(skip = listOf(1)))) }
        assertEquals(listOf(true, true, true, false), state.arcInfo!!.satellites.map { it.wanted })
        assertEquals(listOf(1), state.arcInfo!!.satellites[2].skip)
        run { session.arcVisible = true; session.startArc(false) }
        await("first results during the scan") { state.arc.active && state.arcItems[0]?.isNotEmpty() == true }
        assertEquals("busy", refusal { session.setArc(peak = true) })
        await("the scan is done", 30) { !state.arc.active && state.arcItems.size == 3 && state.arcItems.values.all { it.size == 2 } }
        val item = state.arcItems[1]!!.first()
        run { session.ignoreArc(state.arc.run, item.index) }
        assertEquals(item.frequency, state.arcIgnored.single().frequency, 0.01)
        await("one less") { state.arcItems[1]?.size == 1 }
        run { session.dontIgnoreArc(state.arcIgnored.single()) }
        assertTrue(state.arcIgnored.isEmpty())
        assertEquals("not_available", refusal { session.tuneToArc(state.arc.run + 1, 0, 0, 0, false) })
        val run = state.arc.run
        run { session.startArc(false) }
        await("the old results are gone") { state.arc.run == run + 1 && state.arcItems.values.sumOf { it.size } < 2 }
        run { session.stopArc() }
        await("stopped", 5) { !state.arc.active }
    }

    @Test
    fun `the PC waits with a window open`() {
        startAndAttach()
        host.tell("dialog", "title" to "Record")
        await("the app shows it") { state.status?.dialog == "Record" }
        assertEquals("busy", refusal { session.restart(false) })
    }
}
