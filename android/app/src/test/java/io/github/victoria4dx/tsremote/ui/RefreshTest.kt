package io.github.victoria4dx.tsremote.ui

import androidx.activity.ComponentActivity
import androidx.compose.foundation.layout.Box
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.onAllNodesWithContentDescription
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextReplacement
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.data.ThemeChoice
import io.github.victoria4dx.tsremote.live.LivePhase
import io.github.victoria4dx.tsremote.net.Program
import io.github.victoria4dx.tsremote.session.SessionState
import io.github.victoria4dx.tsremote.ui.panes.LocalClock
import io.github.victoria4dx.tsremote.ui.panes.NumberField
import io.github.victoria4dx.tsremote.ui.parts.LocalVideoSurface
import io.github.victoria4dx.tsremote.ui.theme.RemoteTheme
import kotlinx.coroutines.flow.MutableSharedFlow
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** What the screens ask for by themselves when something has changed or was lost. */
@RunWith(RobolectricTestRunner::class)
@Config(qualifiers = "w411dp-h891dp-160dpi")
class RefreshTest {
    @get:Rule
    val compose = createAndroidComposeRule<ComponentActivity>()

    private var state by mutableStateOf(Samples.state)
    private val guides = ArrayList<Int>()
    private val thumbnails = ArrayList<Pair<Int, Int?>>()
    private var satellites = 0
    private val messages = MutableSharedFlow<Message>(extraBufferCapacity = 8)
    private val actions = object : RemoteActions {
        override fun loadGuide(program: Int) { guides += program }
        override fun wantThumbnail(program: Program) { thumbnails += program.program to program.videoPid?.pid }
        override fun loadSatellites() { satellites++ }
    }

    private fun text(id: Int) = compose.activity.getString(id)

    private fun change(change: (UiState) -> UiState) {
        state = change(state)
        compose.waitForIdle()
    }

    private fun session(change: (SessionState) -> SessionState) = change { it.copy(session = change(it.session)) }

    private fun start() = compose.setContent {
        CompositionLocalProvider(LocalClock provides { Samples.NOW }, LocalVideoSurface provides { modifier -> Box(modifier) }) {
            RemoteTheme(ThemeChoice.SYSTEM, false) { RemoteApp(state, actions, Samples.thumbnails, LayoutChoice(LayoutMode.COMPACT), messages) }
        }
    }

    @Test
    fun `the guide is loaded again after the end of the process`() {
        // Only the page has come back, there is no connection yet
        state = state.copy(nav = Nav(pages = listOf(Page(PageKind.GUIDE, 3))), guide = GuideState(), session = SessionState())
        start()
        compose.waitForIdle()
        assertEquals(emptyList<Int>(), guides)
        compose.onNodeWithText(text(R.string.guide_empty)).assertDoesNotExist()
        change { it.copy(session = Samples.state.session) }
        assertEquals(listOf(3), guides)
        compose.onNodeWithText(text(R.string.guide_empty)).assertDoesNotExist()
        change { it.copy(guide = GuideState(3, "HD01")) }
        compose.onNodeWithText(text(R.string.guide_empty)).assertExists()
        assertEquals(listOf(3), guides)
        // The connection broke while it was loaded
        change { it.copy(guide = GuideState(3, "HD01", problem = "")) }
        assertEquals("not by itself again and again", listOf(3), guides)
        session { it.copy(attachedNow = false) }
        assertEquals(listOf(3), guides)
        session { it.copy(attachedNow = true) }
        assertEquals(listOf(3, 3), guides)
    }

    @Test
    fun `the dish can't be moved while another TSReader is being opened, but stopped`() {
        state = state.copy(nav = Nav(Section.DISH), session = state.session.copy(attachedNow = false, opening = "Other"))
        start()
        compose.waitForIdle()
        for (id in listOf(R.string.move_east, R.string.move_west)) compose.onAllNodesWithContentDescription(text(id)).onFirst().assertIsNotEnabled()
        compose.onAllNodesWithText(text(R.string.go)).onFirst().assertIsNotEnabled()
        compose.onAllNodesWithText(text(R.string.dish_stop)).onFirst().assertIsEnabled()
        session { it.copy(attachedNow = true, opening = null) }
        compose.onAllNodesWithContentDescription(text(R.string.move_east)).onFirst().assertIsEnabled()
    }

    @Test
    fun `a preview picture is asked for as soon as the PID is known, and again for another transponder`() {
        val programs = state.session.programs
        val first = programs.first()
        state = state.copy(nav = Nav(Section.PROGRAMS), session = state.session.copy(programs = programs.map { it.copy(pids = emptyList()) }))
        start()
        compose.waitForIdle()
        assertTrue("$thumbnails", thumbnails.all { it.second == null })
        session { it.copy(programs = programs) }
        assertEquals(1, thumbnails.count { it == first.program to first.videoPid!!.pid })
        // The other transponder has the same numbers
        session { it.copy(status = it.status!!.copy(tuning = it.status!!.tuning.copy(frequency = 11780.0))) }
        assertEquals(2, thumbnails.count { it == first.program to first.videoPid!!.pid })
    }

    @Test
    fun `the open list of satellites is loaded when it is missing`() {
        state = state.copy(nav = Nav(Section.DISH), session = state.session.copy(satellites = null))
        start()
        compose.waitForIdle()
        assertEquals(0, satellites)
        compose.onNodeWithText(text(R.string.dish_from_list)).performScrollTo().performClick()
        compose.waitForIdle()
        assertEquals(1, satellites)
        session { it.copy(satellites = Samples.state.session.satellites) }
        // Another TSReader
        session { it.copy(satellites = null, attached = 5) }
        assertEquals(2, satellites)
        // A new connection: only when the PC knows again who is meant
        session { it.copy(attachedNow = false) }
        val before = satellites
        compose.mainClock.advanceTimeBy(12_000)
        assertEquals(before, satellites)
        session { it.copy(attachedNow = true) }
        assertEquals(before + 1, satellites)
        // The PC was busy
        compose.mainClock.advanceTimeBy(5_100)
        assertEquals(before + 2, satellites)
    }

    @Test
    fun `the decimal sign of Arabic digits can be typed`() {
        var text by mutableStateOf("\u0669\u066B\u0665")
        compose.setContent { RemoteTheme(ThemeChoice.SYSTEM, false) { NumberField(text, { text = it }, "Position", decimal = true) } }
        compose.onNodeWithText("Position").performTextReplacement("\u0668\u066B\u0665")
        assertEquals("\u0668\u066B\u0665", text)
        assertEquals(8.5, Format.parse(text)!!, 0.0)
        compose.onNodeWithText("Position").performTextReplacement("8x,5")
        assertEquals("8,5", text)
    }

    @Test
    fun `the controls go away when an open menu vanishes`() {
        start()
        compose.mainClock.autoAdvance = false
        compose.mainClock.advanceTimeBy(500)
        compose.onNodeWithContentDescription(text(R.string.audio_track)).performClick()
        compose.mainClock.advanceTimeBy(10_000)
        compose.onNodeWithContentDescription(text(R.string.audio_track)).assertExists("The controls stay under an open menu")
        state = state.copy(live = state.live.copy(tracks = emptyList()))
        compose.mainClock.advanceTimeBy(1_000)
        compose.onNodeWithContentDescription(text(R.string.sound_off)).assertExists()
        compose.mainClock.advanceTimeBy(6_000)
        assertEquals(LivePhase.PLAYING, state.live.phase)
        compose.onNodeWithContentDescription(text(R.string.sound_off)).assertDoesNotExist()
    }

    @Test
    fun `a new message takes the place of the old one`() {
        start()
        compose.waitForIdle()
        for (word in listOf("first", "second", "third")) messages.tryEmit(Message(text = word))
        compose.mainClock.autoAdvance = false
        compose.mainClock.advanceTimeBy(1_000)
        compose.onNodeWithText("third").assertExists()
        compose.onNodeWithText("first").assertDoesNotExist()
    }
}
