package io.github.victoria4dx.tsremote.ui.panes

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.ui.Page
import io.github.victoria4dx.tsremote.ui.PageKind
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState

/** The ways to everything that isn't needed every minute. */
@Composable
fun MorePane(state: UiState, actions: RemoteActions, modifier: Modifier = Modifier, padding: PaddingValues = PaddingValues(12.dp)) {
    val session = state.session
    Column(
        modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(padding), verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        val next = R.drawable.ic_keyboard_arrow_right
        ListRow(stringResource(R.string.profiles), session.instance?.title ?: stringResource(R.string.profiles_text), R.drawable.ic_satellite_alt, trailing = next) {
            actions.openPage(Page(PageKind.PROFILES))
        }
        if (session.attached != 0) {
            val recording = session.status?.recording
            ListRow(
                stringResource(R.string.recording),
                if (recording?.active == true) recording.name.ifEmpty { recording.file } else stringResource(R.string.recording_text),
                R.drawable.ic_fiber_manual_record, trailing = next,
            ) { actions.openPage(Page(PageKind.RECORD)) }
            session.selectedProgram?.let { program ->
                ListRow(stringResource(R.string.guide), program.name, R.drawable.ic_event_note, trailing = next) {
                    actions.openPage(Page(PageKind.GUIDE, program.program))
                }
            }
            ListRow(stringResource(R.string.align_title), stringResource(R.string.align_text), R.drawable.ic_center_focus_strong, trailing = next) {
                actions.openPage(Page(PageKind.ALIGN))
            }
        }
        ListRow(stringResource(R.string.pcs), state.host?.name, R.drawable.ic_computer, trailing = next) { actions.openPage(Page(PageKind.PCS)) }
        ListRow(stringResource(R.string.settings), stringResource(R.string.settings_text), R.drawable.ic_settings, trailing = next) { actions.openPage(Page(PageKind.SETTINGS)) }
        ListRow(stringResource(R.string.about), stringResource(R.string.about_text), R.drawable.ic_info, trailing = next) { actions.openPage(Page(PageKind.ABOUT)) }
    }
}
