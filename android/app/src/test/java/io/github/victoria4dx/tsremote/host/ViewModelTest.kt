package io.github.victoria4dx.tsremote.host

import android.content.Context
import androidx.lifecycle.SavedStateHandle
import androidx.lifecycle.ViewModelStore
import androidx.test.core.app.ApplicationProvider
import io.github.victoria4dx.tsremote.AppContainer
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.data.HostStore
import io.github.victoria4dx.tsremote.data.RecentTuning
import io.github.victoria4dx.tsremote.data.SettingsStore
import io.github.victoria4dx.tsremote.data.TestCipher
import io.github.victoria4dx.tsremote.live.LivePhase
import io.github.victoria4dx.tsremote.net.text
import io.github.victoria4dx.tsremote.session.Direction
import io.github.victoria4dx.tsremote.session.LinkState
import io.github.victoria4dx.tsremote.ui.Message
import io.github.victoria4dx.tsremote.ui.GuideState
import io.github.victoria4dx.tsremote.ui.Page
import io.github.victoria4dx.tsremote.ui.PageKind
import io.github.victoria4dx.tsremote.ui.PairProblem
import io.github.victoria4dx.tsremote.ui.Question
import io.github.victoria4dx.tsremote.ui.RemoteViewModel
import io.github.victoria4dx.tsremote.ui.Section
import io.github.victoria4dx.tsremote.ui.TunePart
import io.github.victoria4dx.tsremote.ui.arcKey
import io.github.victoria4dx.tsremote.ui.UiState
import java.io.File
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.Executors
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.test.resetMain
import kotlinx.coroutines.test.setMain
import kotlinx.coroutines.withContext
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.Timeout
import org.junit.rules.TemporaryFolder
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

private const val KU_V = "1.8m Ku-V (99W)"

/** The whole app without its screens: the view model with the real network code and the mock host. */
@OptIn(ExperimentalCoroutinesApi::class)
@RunWith(RobolectricTestRunner::class)
class ViewModelTest {
    @get:Rule
    val limit: Timeout = Timeout.seconds(90)

    @get:Rule
    val folder = TemporaryFolder()

    private val main = Executors.newSingleThreadExecutor().asCoroutineDispatcher()
    private lateinit var host: MockHost
    private lateinit var model: RemoteViewModel
    private lateinit var engine: ReadingEngine
    private var saved = SavedStateHandle()
    private var store = ViewModelStore()
    private val messages = CopyOnWriteArrayList<Message>()
    private val listening = CoroutineScope(Dispatchers.Default)

    private val state: UiState get() = model.state.value

    @Before
    fun setUp() {
        MockHost.assumePossible()
        Dispatchers.setMain(main)
        host = MockHost(KU_V)
        createModel()
    }

    @After
    fun tearDown() {
        listening.cancel()
        if (::model.isInitialized) ui { store.clear() }
        if (::host.isInitialized) host.close()
        Dispatchers.resetMain()
        main.close()
    }

    private fun ui(action: () -> Unit) = runBlocking { withContext(main) { action() } }

    /** Reads files and settings again, as a new process does. */
    private fun createModel() {
        val context = ApplicationProvider.getApplicationContext<Context>()
        engine = ReadingEngine().apply { extract = false }
        val container = AppContainer(
            HostStore(File(folder.root, "pcs.json"), TestCipher()),
            SettingsStore(context.getSharedPreferences("test", Context.MODE_PRIVATE)), "1.0", "Test phone",
        ) { engine }
        ui {
            model = RemoteViewModel(container, saved)
            store.put("model", model)
        }
        val current = model
        listening.launch { current.messages.collect { messages += it } }
    }

    private fun pairAndPlay() {
        ui { model.onVisible(); model.pairWithCode(host.address, "abcd efgh jkmn") }
        await("paired and attached") { state.host != null && state.session.status?.lock == true && state.session.programs.isNotEmpty() }
        await("the live picture runs by itself") { state.live.phase == LivePhase.PLAYING && engine.bytes.get() > 50_000 }
    }

    @Test
    fun `pairs with the typed code and shows the live picture`() {
        ui { model.onVisible(); model.pairWithCode("no address!", TEST_CODE) }
        assertEquals(PairProblem.BAD_ADDRESS, state.pairing.problem)
        ui { model.pairWithCode(host.address, "ABC") }
        assertEquals(PairProblem.BAD_CODE, state.pairing.problem)
        ui { model.pairWithCode(host.address, "000000000000") }
        await("refused") { state.pairing.problem == PairProblem.WRONG_CODE }
        assertNull(state.host)
        pairAndPlay()
        assertEquals("Test PC", state.host?.name)
        assertTrue(messages.any { it.resource == R.string.message_paired })
    }

    @Test
    fun `a link is shown first, nothing is sent before the user agrees`() {
        val link = host.tell("code").text("link")
        ui { model.onVisible(); model.offerLink(link) }
        assertEquals(PageKind.PAIR, state.nav.page?.kind)
        assertNotNull(state.pairing.link)
        Thread.sleep(300)
        assertEquals(emptyList<Any>(), host.log("hello", "pair"))
        ui { model.pairWithLink() }
        await("paired") { state.host != null && state.session.online }
        assertNull(state.nav.page)
    }

    @Test
    fun `remembers the address of the link when the PC doesn't know it itself`() {
        val link = host.tell("code").text("link")
        host.tell("addresses", "list" to "127.0.0.1:9")
        ui { model.onVisible(); model.offerLink(link); model.pairWithLink() }
        await("paired and connected") { state.host != null && state.session.online }
        assertEquals(host.address, state.host?.ownAddress)
    }

    @Test
    fun `the end of the process loses nothing`() {
        pairAndPlay()
        ui {
            model.openSection(Section.TUNE)
            model.openTunePart(TunePart.MANUAL)
            model.openPage(Page(PageKind.GUIDE, 3))
            model.tune(RecentTuning(12140.0, "V", 29994, label = "PBS"))
        }
        await("remembered") { state.recent.isNotEmpty() }
        // Only what goes through a Bundle comes back
        val kept = saved.keys().associateWith { saved.get<Any>(it) }
        assertTrue(kept.toString(), kept.values.all { it is String || it is Int || it is Boolean })
        ui { store.clear() }
        assertTrue(engine.released)
        await("the PC sees nobody any more") { host.connections == 0 }

        saved = SavedStateHandle(kept)
        store = ViewModelStore()
        createModel()
        assertEquals(Section.TUNE, state.nav.section)
        assertEquals(TunePart.MANUAL, state.nav.tunePart)
        assertEquals(PageKind.GUIDE, state.nav.page?.kind)
        ui { model.onVisible() }
        await("back at the same TSReader with its picture") { state.session.attachedProfile == KU_V && state.live.phase == LivePhase.PLAYING }
        assertEquals("PBS", state.recent.single().label)
    }

    @Test
    fun `a link that comes during full screen is seen`() {
        pairAndPlay()
        ui { model.setFullscreen(true); model.offerLink(host.tell("code").text("link")) }
        assertFalse(state.nav.fullscreen)
        assertEquals(PageKind.PAIR, state.nav.page?.kind)
        ui { model.setFullscreen(true); model.back() }
        assertNotNull("back leaves only the full screen", state.pairing.link)
        ui { model.back() }
        assertNull(state.pairing.link)
        assertNull(state.nav.page)
    }

    @Test
    fun `leaving the page ends the pairing`() {
        host.tell("delay", "cmd" to "pair", "seconds" to 1)
        ui { model.onVisible(); model.pairWithCode(host.address, TEST_CODE) }
        assertTrue(state.pairing.working)
        await("it is under way") { host.log("pair").size == 1 }
        ui { model.forgetPairing() }
        Thread.sleep(1_800)
        assertNull("the PC must not appear behind the back of the user", state.host)
        assertFalse(state.pairing.working)
        assertNull(state.pairing.problem)
    }

    @Test
    fun `the preview pictures belong to the transponder`() {
        pairAndPlay()
        val program = state.session.programs.first()
        ui { model.wantThumbnail(program) }
        await("a picture") { model.thumbnails.pictures[program.program] != null }
        ui { model.tune(RecentTuning(11780.0, "H", 30000)) }
        await("forgotten") { state.session.status?.tuning?.frequency == 11780.0 && model.thumbnails.pictures.isEmpty() }
    }

    @Test
    fun `a program without a preview picture is asked for again soon`() {
        pairAndPlay()
        val program = state.session.programs.first()
        val before = host.log("thumbnail").size
        host.tell("fail", "cmd" to "thumbnail", "error" to "not_available")
        ui { model.wantThumbnail(program); model.wantThumbnail(program) }
        await("answered") { host.log("thumbnail").size == before + 1 }
        Thread.sleep(500)
        ui { model.wantThumbnail(program) }
        assertEquals("not at once", before + 1, host.log("thumbnail").size)
        // The list of the next transponder has the same number for another program
        val other = program.copy(pids = program.pids.map { it.copy(pid = it.pid + 1000) })
        ui { model.wantThumbnail(other) }
        await("another program at once") { host.log("thumbnail").size == before + 2 }
        host.tell("fail", "cmd" to "thumbnail", "error" to "not_available")
        ui { model.wantThumbnail(program) }
        await("asked") { host.log("thumbnail").size == before + 3 }
        val time = System.nanoTime()
        await("after a few seconds", 8) { ui { model.wantThumbnail(program) }; model.thumbnails.pictures[program.program] != null && host.log("thumbnail").size == before + 4 }
        assertTrue((System.nanoTime() - time) / 1_000_000 > 3_000)
    }

    @Test
    fun `a list that can't be loaded is asked for again, the user hears it once`() {
        pairAndPlay()
        host.tell("fail", "cmd" to "satellites", "error" to "busy", "count" to 2)
        val before = messages.count { it.resource == R.string.error_busy }
        repeat(3) { n ->
            ui { model.loadSatellites(); model.loadSatellites() }
            await("answer $n") { host.log("satellites").size == n + 1 && (n < 2 || state.session.satellites != null) }
            Thread.sleep(300)
        }
        assertEquals(before + 1, messages.count { it.resource == R.string.error_busy })
    }

    @Test
    fun `a guide that is opened without a connection isn't an error`() {
        pairAndPlay()
        host.tell("listen", "on" to false)
        host.tell("drop")
        await("offline") { !state.session.online }
        ui { model.openPage(Page(PageKind.GUIDE, 1)) }
        Thread.sleep(300)
        assertEquals("the page asks when the TSReader is there", GuideState(), state.guide)
        host.tell("listen", "on" to true)
        await("back", 20) { state.session.ready }
        ui { model.back(); model.openPage(Page(PageKind.GUIDE, 1)) }
        await("loaded") { state.guide.events.isNotEmpty() }
    }

    @Test
    fun `the standard of the list goes to the PC`() {
        pairAndPlay()
        ui { model.tune(RecentTuning(11780.0, "H", 30000, standard = "DVB-S2")) }
        await("tuned") { state.session.status?.tuning?.frequency == 11780.0 }
        assertEquals("DVB-S2", host.log("tune").last().first.text("standard"))
        ui { model.tune(RecentTuning(12140.0, "V", 29994)) }
        await("tuned") { state.session.status?.tuning?.frequency == 12140.0 }
        assertNull("nothing when it isn't known", host.log("tune").last().first["standard"])
    }

    @Test
    fun `turning and folding doesn't touch the stream`() {
        pairAndPlay()
        val connections = host.connections
        val plays = engine.plays.get()
        // What the activity calls when the window changes: only this
        ui { model.onWindowChanged(); model.onFocusLost() }
        val before = engine.bytes.get()
        await("the data goes on") { engine.bytes.get() > before + 100_000 }
        assertEquals(plays, engine.plays.get())
        assertEquals(connections, host.connections)
    }

    @Test
    fun `everything comes back when the PC was switched off and on`() {
        pairAndPlay()
        host.tell("listen", "on" to false)
        await("the user sees that") { state.session.link is LinkState.Waiting && state.live.phase == LivePhase.CONNECTING }
        host.tell("listen", "on" to true)
        await("connected, with picture") { state.session.online && state.live.phase == LivePhase.PLAYING && engine.bytes.get() > 50_000 }
    }

    @Test
    fun `stops the picture in the background and starts it again`() {
        pairAndPlay()
        ui { model.onHidden() }
        await("no stream any more") { host.streams == 0 }
        assertTrue("the other connection stays for a while", state.session.online)
        ui { model.onVisible() }
        await("the picture is back") { state.live.phase == LivePhase.PLAYING }
        ui { model.stopLive(); model.onHidden(); model.onVisible() }
        Thread.sleep(500)
        assertEquals("a picture that was stopped stays off", LivePhase.OFF, state.live.phase)
    }

    @Test
    fun `holding a dish button ends in one stop, whatever ends it`() {
        pairAndPlay()
        val ends = listOf<Pair<String, () -> Unit>>(
            "finger" to { model.releaseDish() }, "focus" to { model.onFocusLost() }, "window" to { model.onWindowChanged() },
            "section" to { model.openSection(Section.LIVE) }, "page" to { model.openPage(Page(PageKind.SETTINGS)) }, "background" to { model.onHidden() },
        )
        for ((what, end) in ends) {
            host.tell("clear_log")
            ui { model.holdDish(Direction.EAST) }
            await("two holds") { host.log("positioner_hold").size >= 2 }
            ui { end() }
            await("stopped by $what") { host.log("positioner_stop").size == 1 }
            Thread.sleep(700)
            assertNull(state.moving)
            val log = host.log("positioner_hold", "positioner_stop")
            assertEquals(what, "positioner_stop", log.last().first.text("cmd"))
            assertEquals(1, host.log("positioner_stop").size)
            val gaps = log.zipWithNext { a, b -> b.second - a.second }.dropLast(1)
            assertTrue("$gaps", gaps.all { it in 0.35..0.8 })
        }
    }

    @Test
    fun `asks before it destroys something`() {
        pairAndPlay()
        ui { model.record("all") }
        await("recording") { state.session.status?.recording?.active == true }
        ui { model.tune(RecentTuning(11780.0, "H", 30000)) }
        await("a question") { state.question?.about is Question.About.RecordingRuns }
        ui { model.answer(false) }
        Thread.sleep(300)
        assertTrue(state.session.status!!.recording.active)
        ui { model.tune(RecentTuning(11780.0, "H", 30000)) }
        await("the same question") { state.question != null }
        ui { model.answer(true) }
        await("the other transponder") { state.session.status?.tuning?.frequency == 11780.0 }

        // The same error without a recording: the text of the PC says what would be lost
        host.tell("fail", "cmd" to "scan", "error" to "recording")
        ui { model.startScan(11700.0, 12200.0, "both") }
        await("another question") { state.question?.about is Question.About.LosesOnPc }
        ui { model.answer(true) }
        await("the scan has begun") { state.session.scan.active }
        ui { model.stopScan() }
        await("and has ended") { !state.session.scan.active }

        val other = state.session.profiles.first { it.name == "" }
        ui { model.openProfile(other) }
        await("the tuner is in use") { state.question?.about is Question.About.TunerInUse }
        assertEquals(KU_V, (state.question!!.about as Question.About.TunerInUse).holders.single().title)
        ui { model.answer(true) }
        await("the other profile") { state.session.attachedProfile == "" && state.session.instances.size == 1 }

        ui { model.storePosition(4); model.answer(false); model.setLimit("east"); model.answer(false) }
        Thread.sleep(300)
        assertEquals(emptyList<Any>(), host.log("positioner_store", "positioner_limit"))
        ui { model.storePosition(4); model.answer(true) }
        await("stored") { host.log("positioner_store").size == 1 }
    }

    @Test
    fun `says what the PC refuses`() {
        pairAndPlay()
        host.tell("fail", "cmd" to "select", "error" to "busy")
        ui { model.select(state.session.programs[1]) }
        await("busy") { messages.any { it.resource == R.string.error_busy } }
        ui { model.goToOrbital(170.0, false) }
        await("the text of the PC") { messages.any { it.text?.contains("horizon") == true } }
        host.tell("forget")
        host.tell("drop")
        await("not known any more") { state.session.link == LinkState.Refused }
        assertFalse(state.session.online)
        ui { model.removeHost(state.host!!.id); model.answer(true) }
        await("removed") { state.hosts.isEmpty() && state.host == null }
    }

    @Test
    fun `tunes to a program of the scan and shows it`() {
        pairAndPlay()
        ui { model.startScan(11700.0, 12200.0, "both") }
        await("the scan has ended", 40) { !state.session.scan.active && state.session.scan.items.any { it.services.isNotEmpty() } }
        val tuned = state.session.status!!.tuning.frequency
        val item = state.session.scan.items.first { it.services.isNotEmpty() && kotlin.math.abs(it.frequency - tuned) > 1 }
        val service = item.services.last()
        val pid = service.pids.last()
        // Right after a scan the PC is still tuning back: the app waits for it
        host.tell("fail", "cmd" to "scan_tune", "error" to "busy", "count" to 3)
        ui { model.stopLive(); model.openTunePart(TunePart.SCAN); model.tuneToScanned(item.index, service.program, pid.pid) }
        await("the live picture") { state.nav.section == Section.LIVE && state.live.running }
        await("the program") { state.session.status?.let { it.program == service.program && it.pid == pid.pid } == true && state.session.programs.any { it.program == service.program } }
        // Another one of the same transponder: that needs no tuning
        val other = item.services.first()
        val before = host.log("scan_tune").size
        ui { model.tuneToScanned(item.index, other.program) }
        await("the other program") { state.session.status?.program == other.program }
        assertEquals(before, host.log("scan_tune").size)
    }

    @Test
    fun `shows a feed of the arc, also from the other tuner of the dish`() {
        pairAndPlay()
        ui { model.openTunePart(TunePart.ARC); model.showsArc(true); model.loadArcInfo() }
        await("the settings") { state.session.arcInfo != null }
        ui { model.setArcPlaces(state.session.arcInfo!!.satellites.drop(1).map { it.copy(wanted = false) }) }
        await("only one") { state.session.arcInfo!!.satellites.count { it.wanted } == 1 }
        ui { model.startArc(null, null, null, true, 2.0) }
        await("the scan has ended", 30) { !state.session.arc.active && state.session.arcItems[0]?.size == 2 }
        assertTrue(state.session.arcInfo!!.peak)
        val items = state.session.arcItems[0]!!
        val own = items.first { it.tuner.isEmpty() && it.pictures.isNotEmpty() }
        ui { model.wantArcPicture(own, 0) }
        await("a picture") { arcKey(state.session.arc.run, own, 0) in model.thumbnails.arc }
        ui { model.tuneToArc(own, own.pictures[0].program, own.pictures[0].pid) }
        await("the live picture") { state.nav.section == Section.LIVE && state.live.running && state.session.status?.program == own.pictures[0].program }
        val before = state.session.attached
        val other = items.firstOrNull { it.tuner.isNotEmpty() && it.pictures.isNotEmpty() } ?: return
        ui { model.tuneToArc(other, other.pictures[0].program, other.pictures[0].pid) }
        await("the other TSReader, with the program", 30) { state.session.attached != before && state.session.status?.let { it.program == other.pictures[0].program && kotlin.math.abs(it.tuning.frequency - other.frequency) < 1.5 } == true }
    }

    @Test
    fun `records to the chosen folder with the chosen name`() {
        pairAndPlay()
        ui { model.openFolder(null) }
        await("the folder of the PC") { state.folders?.folders?.path == "D:\\Recordings" && !state.folders!!.loading }
        val folders = state.folders!!.folders!!
        ui { model.openFolder(folders.child("News")) }
        await("the folder in it") { state.folders?.folders?.path == "D:\\Recordings\\News" }
        ui { model.openFolder("") }
        await("the drives") { state.folders?.folders?.let { it.path.isEmpty() && it.folders.size == 2 } == true }
        assertEquals("C:\\", state.folders!!.folders!!.child("C:\\"))
        ui { model.chooseFolder("D:\\Films") }
        assertNull(state.folders)
        ui { model.record("all", name = "My film") }
        await("the file") { messages.any { it.argument == "D:\\Films\\My film.ts" } }
        assertEquals("D:\\Films", state.recordFolder)
        // A folder that has gone: begins with the drives
        ui { model.openFolder("E:\\Gone") }
        await("the drives again") { state.folders?.folders?.path == "" }
    }

    @Test
    fun `sends a key and asks when its checksum is wrong`() {
        pairAndPlay()
        ui { model.askKey(state.session.programs.first { it.scrambled }) }
        ui { model.sendKey("1122336644556600", false) }
        await("the question") { state.key?.checksumWrong == true && !state.key!!.working }
        ui { model.sendKey("1122336644556600", true) }
        await("sent") { state.key == null && messages.any { it.resource == R.string.message_key } }
        ui { model.askKey(state.session.programs.first { it.scrambled }); model.sendKey("112233", false) }
        await("the text of the PC") { state.key?.problem?.contains("12 characters") == true }
    }

    @Test
    fun `assigns positions of the motor to satellites`() {
        pairAndPlay()
        ui { model.loadSatellites() }
        await("the list") { state.session.satellites?.any { it.position == 70 } == true }
        val free = state.session.satellites!!.first { it.position == null }
        ui { model.assignPosition(free, 33) }
        await("assigned") { state.session.satellites!!.first { it.index == free.index }.position == 33 }
        ui { model.assignPosition(free, null) }
        await("removed") { state.session.satellites!!.first { it.index == free.index }.position == null }
        // Nothing of that moves the dish
        assertEquals(emptyList<Any>(), host.log("positioner_goto", "positioner_usals", "positioner_store", "positioner_step", "positioner_hold"))
    }
}
