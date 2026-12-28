package io.github.victoria4dx.tsremote.ui

import androidx.activity.ComponentActivity
import androidx.compose.foundation.layout.Box
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.hasAnyDescendant
import androidx.compose.ui.test.hasScrollToNodeAction
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.StateRestorationTester
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTextReplacement
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.data.ThemeChoice
import io.github.victoria4dx.tsremote.net.Recording
import io.github.victoria4dx.tsremote.ui.panes.LocalClock
import io.github.victoria4dx.tsremote.ui.parts.LocalPictureInPicture
import io.github.victoria4dx.tsremote.ui.parts.LocalVideoSurface
import io.github.victoria4dx.tsremote.ui.theme.RemoteTheme
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** Folding, unfolding and turning the device while something is typed and the picture runs. */
@RunWith(RobolectricTestRunner::class)
@Config(qualifiers = "w1300dp-h1000dp-160dpi")
class LayoutSwitchTest {
    @get:Rule
    val compose = createAndroidComposeRule<ComponentActivity>()
    private val restoration by lazy { StateRestorationTester(compose) }

    private var layout by mutableStateOf(LayoutChoice(LayoutMode.COMPACT))
    private var state by mutableStateOf(Samples.state)
    private var surfaces = 0

    private fun text(id: Int) = compose.activity.getString(id)
    private fun field(text: String) = compose.onNode(hasSetTextAction() and hasText(text))

    private fun show(section: Section, part: TunePart = TunePart.SATELLITES) {
        state = state.copy(nav = Nav(section, part))
        compose.waitForIdle()
    }

    private fun change(mode: LayoutMode) {
        layout = if (mode == LayoutMode.TABLETOP) LayoutChoice(mode, splitStart = 500f, splitEnd = 500f) else LayoutChoice(mode)
        compose.waitForIdle()
    }

    private fun start() = restoration.setContent {
        CompositionLocalProvider(
            LocalClock provides { Samples.NOW }, LocalPictureInPicture provides {},
            LocalVideoSurface provides { modifier -> remember { surfaces++ }; Box(modifier) },
        ) {
            RemoteTheme(ThemeChoice.SYSTEM, false) { RemoteApp(state, object : RemoteActions {}, Samples.thumbnails, layout) }
        }
    }

    @Test
    fun `the video surface moves and is never made again`() {
        start()
        for (mode in LayoutMode.entries + LayoutMode.entries.reversed()) change(mode)
        state = state.copy(nav = Nav(fullscreen = true))
        compose.waitForIdle()
        state = state.copy(nav = Nav())
        compose.waitForIdle()
        assertEquals(1, surfaces)
    }

    @Test
    fun `typed text and the place in the list stay in every layout`() {
        start()
        show(Section.PROGRAMS)
        field(text(R.string.programs_search)).performTextInput("PBS")
        for (mode in LayoutMode.entries) {
            change(mode)
            field("PBS").assertExists("No search text in $mode")
        }
        show(Section.TUNE, TunePart.MANUAL)
        field("12140").performTextReplacement("11987.5")
        for (mode in LayoutMode.entries) {
            change(mode)
            field("11987.5").assertExists("No frequency in $mode")
        }
        // Another section and back
        show(Section.DISH)
        show(Section.TUNE, TunePart.MANUAL)
        field("11987.5").assertExists()
    }

    @Test
    fun `the choices for a recording move with the card, also out of a list`() {
        state = state.copy(session = state.session.copy(status = Samples.status.copy(recording = Recording())))
        start()
        val all = text(R.string.record_kind_all)
        compose.onNodeWithText(all).performScrollTo().performClick()
        for (mode in listOf(LayoutMode.DASHBOARD, LayoutMode.TWO_PANE, LayoutMode.DASHBOARD, LayoutMode.COMPACT)) {
            change(mode)
            compose.onNodeWithText(all).performScrollTo().assertIsSelected()
        }
    }

    @Test
    fun `everything typed comes back after the end of the process`() {
        start()
        show(Section.TUNE, TunePart.MANUAL)
        field("12140").performTextReplacement("11987.5")
        show(Section.PROGRAMS)
        change(LayoutMode.TWO_PANE)
        val last = state.session.programs.last().name
        compose.onNode(hasScrollToNodeAction() and hasAnyDescendant(hasText("PBS HD"))).performScrollToNode(hasText(last))
        val search = compose.onNodeWithText(text(R.string.programs_search))
        search.assertDoesNotExist()
        restoration.emulateSavedInstanceStateRestore()
        search.assertDoesNotExist()
        compose.onNodeWithText(last).assertIsDisplayed()
        change(LayoutMode.DASHBOARD)
        compose.onNodeWithText(last).assertIsDisplayed()
        show(Section.TUNE, TunePart.MANUAL)
        field("11987.5").assertExists()
    }
}
