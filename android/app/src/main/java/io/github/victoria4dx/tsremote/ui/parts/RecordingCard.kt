package io.github.victoria4dx.tsremote.ui.parts

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.FilterChip
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.IconButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.TextButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.net.Program
import io.github.victoria4dx.tsremote.net.Recording
import io.github.victoria4dx.tsremote.ui.Format
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.panes.Segments
import io.github.victoria4dx.tsremote.ui.rememberDraft
import io.github.victoria4dx.tsremote.ui.theme.LocalSignalColors
import io.github.victoria4dx.tsremote.ui.theme.digits

private val KINDS = listOf("program", "all", "pids")
private val MINUTES = listOf(0, 30, 60, 90, 120)
private const val MAX_MINUTES = 24 * 60

/** Starts a recording on the PC, or shows the running one. */
@Composable
fun RecordingCard(state: UiState, actions: RemoteActions, modifier: Modifier = Modifier, title: String? = stringResource(R.string.recording)) {
    val status = state.session.status
    Panel(title, modifier.fadedWhenStale(state.session)) {
        when {
            status == null -> Text(stringResource(R.string.no_instance), color = MaterialTheme.colorScheme.onSurfaceVariant)
            status.recording.active -> RunningRecording(status.recording, actions)
            else -> {
                if (status.recording.error.isNotBlank()) RecordingError(status.recording.error)
                NewRecording(state, actions)
            }
        }
    }
}

@Composable
private fun RecordingError(text: String) {
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        Symbol(R.drawable.ic_error, null, tint = MaterialTheme.colorScheme.error)
        Text(text, color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodyMedium)
    }
}

@Composable
private fun RunningRecording(recording: Recording, actions: RemoteActions) {
    val colors = LocalSignalColors.current
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Symbol(R.drawable.ic_fiber_manual_record, null, tint = colors.recording)
        Text(Format.duration(recording.seconds), style = MaterialTheme.typography.headlineMedium.digits)
        Text(Format.size(recording.bytes), Modifier.weight(1f), style = MaterialTheme.typography.titleMedium.digits, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
    Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
        val what = when (recording.kind) {
            "all" -> stringResource(R.string.record_all)
            "pids" -> stringResource(R.string.record_pids)
            else -> recording.name
        }
        Text(what, style = MaterialTheme.typography.titleMedium)
        Text(recording.file, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 3, overflow = TextOverflow.Ellipsis)
    }
    if (recording.error.isNotBlank()) RecordingError(recording.error)
    ActionButton(
        stringResource(R.string.record_stop), actions::stopRecording, Modifier.fillMaxWidth(), icon = R.drawable.ic_stop,
        colors = ButtonDefaults.buttonColors(colors.recording, colors.onRecording),
    )
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun NewRecording(state: UiState, actions: RemoteActions) {
    val program = state.session.selectedProgram
    var kind by rememberDraft("record.kind") { KINDS[0] }
    var minutes by rememberDraft("record.minutes") { 0 }
    var own by rememberDraft<String?>("record.own") { null }
    val frequency = state.session.status?.tuning?.frequency
    var chosen by rememberDraft("record.pids ${state.session.attached} $frequency ${program?.program}") { program?.pids.orEmpty().map { it.pid } }
    // Never one that went away in the meantime and can't be seen in the list any more
    val pids = chosen.filter { pid -> program?.pids.orEmpty().any { it.pid == pid } }
    Segments(KINDS, kind, { kind = it }) {
        stringResource(when (it) { "program" -> R.string.record_kind_program; "all" -> R.string.record_kind_all; else -> R.string.record_kind_pids })
    }
    val explanation = when (kind) {
        "all" -> stringResource(R.string.record_all_hint)
        "pids" -> if (program == null) stringResource(R.string.record_no_program) else stringResource(R.string.record_pids_hint, program.name)
        else -> program?.name ?: stringResource(R.string.record_no_program)
    }
    Text(explanation, style = if (kind == "program" && program != null) MaterialTheme.typography.titleMedium else MaterialTheme.typography.bodyMedium)
    if (kind == "pids" && program != null) PidChoice(program, pids) { chosen = it }
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        for (m in MINUTES) {
            FilterChip(
                own == null && minutes == m, { minutes = m; own = null },
                { Text(if (m == 0) stringResource(R.string.record_no_end) else stringResource(R.string.minutes, m)) }, Modifier.heightIn(min = 48.dp),
            )
        }
        FilterChip(own != null, { own = own ?: "" }, { Text(stringResource(R.string.record_own_time)) }, Modifier.heightIn(min = 48.dp))
    }
    val typed = own?.toIntOrNull()?.takeIf { it in 1..MAX_MINUTES }
    own?.let { text ->
        OutlinedTextField(
            text, { new -> own = new.filter(Char::isDigit).take(4) }, Modifier.fillMaxWidth(),
            label = { Text(stringResource(R.string.minutes_label)) }, singleLine = true, isError = text.isNotEmpty() && typed == null,
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
        )
    }
    val target = state.session.status?.can?.folders == true
    var name by rememberDraft("record.name ${state.session.attached}") { "" }
    if (target) {
        OutlinedTextField(
            name, { new -> name = new.filterNot { it in "\\/:*?\"<>|" || it < ' ' }.take(100) }, Modifier.fillMaxWidth(),
            label = { Text(stringResource(R.string.record_name)) }, placeholder = { Text(stringResource(R.string.record_name_hint)) }, singleLine = true,
            shape = RoundedCornerShape(12.dp),
        )
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Column(Modifier.weight(1f)) {
                Text(stringResource(R.string.record_folder), style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
                Text(state.recordFolder ?: stringResource(R.string.record_folder_default), style = MaterialTheme.typography.bodyMedium, maxLines = 3, overflow = TextOverflow.Ellipsis)
            }
            if (state.recordFolder != null) IconButton({ actions.chooseFolder(null) }) { Symbol(R.drawable.ic_close, stringResource(R.string.record_folder_reset)) }
            TextButton({ actions.openFolder(state.recordFolder) }, Modifier.heightIn(min = 48.dp), enabled = state.session.ready) { Text(stringResource(R.string.record_folder_change)) }
        }
    }
    val ready = when (kind) {
        "all" -> true
        "pids" -> program != null && pids.isNotEmpty()
        else -> program != null
    } && (own == null || typed != null)
    val colors = LocalSignalColors.current
    ActionButton(
        stringResource(R.string.record_start),
        {
            val time = if (own != null) typed else minutes.takeIf { it > 0 }
            when (kind) {
                "all" -> actions.record("all", minutes = time, name = name)
                "pids" -> actions.record("pids", pids = pids, minutes = time, name = name)
                else -> actions.record("program", program?.program ?: 0, minutes = time, name = name)
            }
        },
        Modifier.fillMaxWidth(), icon = R.drawable.ic_fiber_manual_record, enabled = ready && state.session.ready,
        colors = ButtonDefaults.buttonColors(colors.recording, colors.onRecording),
    )
}

@Composable
private fun PidChoice(program: Program, chosen: List<Int>, onChange: (List<Int>) -> Unit) {
    Column {
        for (pid in program.pids) {
            val on = pid.pid in chosen
            Row(
                Modifier.fillMaxWidth().toggleable(on, role = Role.Checkbox) { onChange(if (it) chosen + pid.pid else chosen - pid.pid) }
                    .heightIn(min = 48.dp).padding(horizontal = 4.dp),
                verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Checkbox(on, null)
                Text(
                    listOf(pid.name, pid.language).filter { it.isNotBlank() }.joinToString(" · "), Modifier.weight(1f),
                    maxLines = 1, overflow = TextOverflow.Ellipsis,
                )
                Text(pid.pid.toString(), style = MaterialTheme.typography.bodyMedium.digits, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
    }
}
