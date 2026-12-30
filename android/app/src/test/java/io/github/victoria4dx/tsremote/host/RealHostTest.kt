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
import io.github.victoria4dx.tsremote.live.Quality
import io.github.victoria4dx.tsremote.net.parseObject
import io.github.victoria4dx.tsremote.net.text
import io.github.victoria4dx.tsremote.session.Direction
import io.github.victoria4dx.tsremote.session.LinkState
import io.github.victoria4dx.tsremote.ui.Message
import io.github.victoria4dx.tsremote.ui.Question
import io.github.victoria4dx.tsremote.ui.RemoteViewModel
import io.github.victoria4dx.tsremote.ui.TunePart
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.arcKey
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
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import org.junit.rules.Timeout
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

/**
 * The app without its screens against the real TSReaderRemote.exe and TSReaderPro.exe with a simulated tuner. A script on the PC
 * starts them and gives a file with `-Ptsremote.real=`: address, code, the profiles (two with the same tuner and a file) and a
 * folder for signs between the two.
 */
@OptIn(ExperimentalCoroutinesApi::class)
@RunWith(RobolectricTestRunner::class)
class RealHostTest {
    @get:Rule
    val limit: Timeout = Timeout.seconds(420)

    @get:Rule
    val folder = TemporaryFolder()

    private val main = Executors.newSingleThreadExecutor().asCoroutineDispatcher()
    private lateinit var model: RemoteViewModel
    private lateinit var engine: ReadingEngine
    private var saved = SavedStateHandle()
    private var store = ViewModelStore()
    private val messages = CopyOnWriteArrayList<Message>()
    private val listening = CoroutineScope(Dispatchers.Default)
    private val begin = System.nanoTime()

    private val state: UiState get() = model.state.value
    private val status get() = state.session.status

    private fun ui(action: () -> Unit) = runBlocking { withContext(main) { action() } }

    private fun step(what: String, seconds: Int = 15, condition: () -> Boolean) {
        val start = System.nanoTime()
        try {
            await(what, seconds, condition)
        } catch (e: AssertionError) {
            throw AssertionError("${e.message}; ${state.session.copy(programs = emptyList())}; ${state.live}; $messages", e)
        }
        println("REAL %6.1f s  %s (%.1f s)".format((System.nanoTime() - begin) / 1e9, what, (System.nanoTime() - start) / 1e9))
    }

    private fun createModel() {
        val context = ApplicationProvider.getApplicationContext<Context>()
        engine = ReadingEngine()
        val container = AppContainer(
            HostStore(File(folder.root, "pcs.json"), TestCipher()),
            SettingsStore(context.getSharedPreferences("real", Context.MODE_PRIVATE)), "1.0", "Test phone \u00e4",
        ) { engine }
        ui {
            model = RemoteViewModel(container, saved)
            store.put("model", model)
        }
        val current = model
        listening.launch { current.messages.collect { messages += it } }
    }

    private fun playing(program: Int? = null, height: Int? = null, plays: Int = 0) = state.live.phase == LivePhase.PLAYING &&
        (program == null || state.live.program == program) && engine.plays.get() > plays && engine.samples.get() > 40 &&
        (height == null || engine.formats.any { it.height == height })

    @Test
    fun `everything against the real programs`() {
        val given = System.getProperty("tsremote.real")
        assumeTrue("The real programs aren't there", given != null)
        val real = parseObject(File(given!!).readBytes())
        val first = real.text("first")
        val second = real.text("second")
        val file = real.text("file")
        val signs = File(real.text("folder"))
        Dispatchers.setMain(main)
        try {
            createModel()
            ui { model.onVisible(); model.pairWithCode(real.text("address"), real.text("code")) }
            step("paired") { state.host != null && state.session.online && state.session.profilesLoaded }
            assertEquals(setOf(first, second, file), state.session.profiles.map { it.name }.toSet())
            assertFalse(state.session.mayMoveDish)
            ui { model.openProfile(state.session.profiles.first { it.name == first }) }
            step("started, with a lock", 40) { state.session.attachedProfile == first && status?.lock == true && state.session.programs.count { it.name.isNotEmpty() } == 3 }
            assertEquals("11780 H 30000", "${status!!.tuning.frequency.toInt()} ${status!!.tuning.polarity} ${status!!.tuning.symbolRate}")
            assertTrue("$status", status!!.snr!! > 10 && status!!.minSnr!! > 0 && status!!.margin!! > 0 && status!!.rf!! < 0 && status!!.type.startsWith("DVB-S2 8PSK"))
            step("live picture") { playing(height = 720) && engine.formats.size == 2 }
            assertEquals(setOf("video/avc", "audio/mp4a-latm"), engine.formats.map { it.sampleMimeType }.toSet())
            assertEquals(16f / 9, state.live.aspect, 0.05f)
            assertTrue("${state.live.tracks}", state.live.tracks.isNotEmpty() && state.live.audio != 0)

            // The dish may be moved after a look at the PC, and the app was away meanwhile
            File(signs, "paired").writeText("x")
            step("permission given on the PC", 30) { File(signs, "allowed").exists() }
            val kept = saved.keys().associateWith { saved.get<Any>(it) }
            ui { store.clear() }
            saved = SavedStateHandle(kept)
            store = ViewModelStore()
            createModel()
            ui { model.onVisible() }
            step("back by itself, with picture") { state.session.attachedProfile == first && state.session.canMoveDish && playing(height = 720) }

            var plays = engine.plays.get()
            val other = state.session.programs.first { it.program == 2 }
            ui { model.select(other) }
            step("another program") { status?.program == 2 && playing(program = 2, plays = plays) }
            plays = engine.plays.get()
            ui { model.setQuality(Quality.P360) }
            step("another quality") { playing(program = 2, height = 360, plays = plays) }
            plays = engine.plays.get()
            ui { model.setQuality(Quality.AUDIO) }
            step("only sound") { playing(plays = plays) && engine.formats.size == 1 }
            ui { model.setQuality(Quality.P480) }
            step("picture again") { playing(height = 480) }

            ui { state.session.programs.forEach { model.wantThumbnail(it) }; model.loadGuide(1); model.loadSatellites(); model.showsPrograms(true) }
            step("lists") { !state.guide.loading && state.session.satellites?.isNotEmpty() == true }
            assertNull(state.guide.problem)
            val list = state.session.satellites!!.first { it.count > 0 }
            ui { model.loadTransponders(list.index) }
            step("transponders") { state.session.transponders[list.index]?.size == list.count }
            // Not every picture is there at the first question
            step("previews", 40) { ui { state.session.programs.forEach { model.wantThumbnail(it) } }; model.thumbnails.pictures.isNotEmpty() }
            step("rates of the programs") { state.session.programs.any { (it.rate ?: 0) > 100_000 } }

            // Without a lock the level is still there
            ui { model.tune(RecentTuning(11980.0, "V", 30000)) }
            step("too weak for a lock", 25) { status?.state == "running" && status?.lock == false && status?.tuning?.frequency == 11980.0 && (status?.snr ?: 0.0) in 2.0..4.0 }
            step("the picture waits") { state.live.phase == LivePhase.WAITING && state.live.message.isNotEmpty() }
            assertTrue(state.session.history.samples.last().snr!! > 2f)
            plays = engine.plays.get()
            ui { model.tune(RecentTuning(11900.0, "V", 20000)) }
            step("another transponder", 25) { status?.lock == true && status?.tuning?.frequency == 11900.0 && playing(plays = plays) }
            assertEquals(2, state.recent.size)

            ui { model.startScan(11700.0, 12200.0, "V") }
            step("a scan has begun") { state.session.scan.active && state.session.scan.percent > 0 }
            ui { model.stopScan() }
            step("and was stopped") { !state.session.scan.active && state.session.scan.phase == "stopped" }
            step("the transponder from before is back", 25) { status?.state == "running" && status!!.can.scan && status?.lock == true && status?.tuning?.frequency == 11900.0 }
            ui { model.startScan(11700.0, 12200.0, "both") }
            step("the scan runs") { state.session.scan.active && status?.state == "scanning" }
            step("the scan has found everything", 90) { !state.session.scan.active && state.session.scan.phase == "done" && state.session.scan.items.size == 6 }
            val found = state.session.scan.items.first { it.services.isNotEmpty() && Math.round(it.frequency) == 11780L }
            assertTrue("$found", found.lock && found.snr!! > 10 && found.services.any { it.name == "Sim One HD" })
            step("goes back by itself", 25) { status?.state == "running" && status?.lock == true }
            ui { model.tuneToScanned(found.index) }
            step("tuned from the list", 25) { status?.lock == true && status?.tuning?.frequency == 11780.0 && state.session.programs.any { it.name == "Sim One HD" } }

            ui { model.record("program", 1, minutes = 30) }
            step("recording") { status?.recording?.active == true && status!!.recording.bytes > 100_000 && status!!.recording.program == 1 }
            assertTrue(messages.any { it.resource == R.string.message_recording && it.argument!!.endsWith(".ts") })
            ui { model.startScan(null, null, null) }
            step("asked before the recording ends") { (state.question?.about as? Question.About.RecordingRuns)?.file == status!!.recording.file }
            ui { model.answer(false); model.stopRecording(); model.answer(true) }
            step("stopped") { status?.recording?.active == false }

            ui { model.holdDish(Direction.WEST) }
            Thread.sleep(1_300)
            ui { model.releaseDish() }
            step("moved and stopped") { state.moving == null && state.session.positioner?.last?.kind == "moved" }
            ui { model.goToPosition(2) }
            step("position") { state.session.positioner?.last?.position == 2 }
            ui { model.goToOrbital(99.0, true) }
            step("orbital position") { state.session.positioner?.last?.orbital == 99.0 && messages.any { it.resource == R.string.message_usals } }
            Thread.sleep(3_000)     // the status may still be the one from before
            step("the dish is back at the satellite", 25) { status?.lock == true }
            ui { model.goToOrbital(170.0, false) }
            step("below the horizon") { messages.any { it.text?.contains("horizon") == true } }
            ui { model.storePosition(3); model.answer(true); model.stopDish() }

            // Blindscan the Belt with one satellite. Its position is in the registry of the PC
            ui { model.openTunePart(TunePart.ARC); model.showsArc(true); model.loadArcInfo() }
            step("the satellites with a position") { state.session.arcInfo?.satellites?.any { it.orbital == 99.0 && it.position == 1 } == true && status!!.can.arc }
            ui { model.setArcPlaces(state.session.arcInfo!!.satellites.map { it.copy(wanted = it.orbital == 99.0) }) }
            step("only one is wanted") { state.session.arcInfo!!.satellites.single { it.wanted }.orbital == 99.0 }
            ui { model.startArc(11700.0, 12200.0, "both", false, 3.0) }
            step("the belt scan runs") { state.session.arc.active }
            step("the belt scan has ended", 120) { !state.session.arc.active && state.session.arc.waiting == 0 && (state.session.arcItems[0]?.size ?: 0) >= 4 }
            val feed = state.session.arcItems[0]!!.first { it.pictures.any { picture -> picture.state == "there" } }
            val picture = feed.pictures.indexOfFirst { it.state == "there" }
            ui { model.wantArcPicture(feed, picture) }
            step("a picture of a feed") { arcKey(state.session.arc.run, feed, picture) in model.thumbnails.arc }
            ui { model.tuneToArc(feed, feed.pictures[picture].program, feed.pictures[picture].pid) }
            step("the feed is tuned", 40) { status?.lock == true && status?.program == feed.pictures[picture].program && kotlin.math.abs(status!!.tuning.frequency - feed.frequency) < 1.5 }
            ui { model.showsArc(false) }

            ui { model.openProfile(state.session.profiles.first { it.name == second }) }
            step("the tuner is in use") { (state.question?.about as? Question.About.TunerInUse)?.holders?.singleOrNull()?.profile == first }
            ui { model.answer(true) }
            step("the other profile", 60) { state.session.attachedProfile == second && status?.lock == true && state.session.instances.size == 1 }
            ui { model.openProfile(state.session.profiles.first { it.name == file }) }
            step("a file at the same time, with picture", 40) { state.session.attachedProfile == file && status?.tuning?.kind == "other" && state.session.instances.size == 2 && playing() }
            assertFalse(state.session.canMoveDish || status!!.can.satellite || status!!.can.scan)
            ui { model.closeProfile(state.session.profiles.first { it.name == file }); model.answer(true) }
            step("closed", 40) { state.session.attached == 0 && state.session.instances.size == 1 && state.live.phase == LivePhase.OFF }
            ui { model.openProfile(state.session.profiles.first { it.name == second }) }
            step("back at the other one") { state.session.attachedProfile == second && playing() }
            File(signs, "remove").writeText("x")
            step("removed on the PC", 40) { state.session.link == LinkState.Refused }
        } finally {
            listening.cancel()
            ui { store.clear() }
            Dispatchers.resetMain()
            main.close()
        }
    }
}
