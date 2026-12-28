package io.github.victoria4dx.tsremote.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.produceState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.session.LinkProblem
import io.github.victoria4dx.tsremote.session.LinkState
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import kotlinx.coroutines.delay

/** The state of the connection in one line. */
@Composable
fun linkText(link: LinkState): String = when (link) {
    LinkState.Off -> stringResource(R.string.link_off)
    LinkState.Refused -> stringResource(R.string.link_refused)
    is LinkState.Online -> stringResource(if (link.home) R.string.link_home else R.string.link_internet, link.address)
    is LinkState.Connecting -> stringResource(if (link.attempt == 0 && link.problem == null) R.string.link_connecting else R.string.link_again)
    is LinkState.Waiting -> problemText(link.problem)
}

@Composable
private fun problemText(problem: LinkProblem): String = stringResource(
    when (problem) {
        LinkProblem.UNREACHABLE -> R.string.link_unreachable
        LinkProblem.OTHER_PC -> R.string.link_other_pc
        LinkProblem.NO_ANSWER -> R.string.link_no_answer
        LinkProblem.PROTOCOL -> R.string.link_protocol
        LinkProblem.LOST -> R.string.link_lost
    },
)

/** What the user should know before trying anything else: no connection, or a window on the PC that waits. */
@Composable
fun StateBanner(state: UiState, actions: RemoteActions, modifier: Modifier = Modifier) {
    val colors = MaterialTheme.colorScheme
    val link = state.session.link
    val dialog = state.session.status?.dialog.orEmpty()
    val problem = state.session.status?.takeIf { it.state == "stopped" }?.message.orEmpty()
    when {
        state.host == null || link == LinkState.Off -> Unit
        state.homeNetworkBlocked && link !is LinkState.Online ->
            Banner(R.drawable.ic_wifi, stringResource(R.string.home_network_blocked), colors.errorContainer, colors.onErrorContainer, stringResource(R.string.allow), actions::allowHomeNetwork, modifier)
        link == LinkState.Refused ->
            Banner(R.drawable.ic_key, stringResource(R.string.link_refused), colors.errorContainer, colors.onErrorContainer, stringResource(R.string.pair_again), { actions.openPage(Page(PageKind.PAIR)) }, modifier)
        link is LinkState.Waiting -> {
            val seconds by produceState(secondsUntil(link.retryAt), link) {
                while (value > 0) { delay(500); value = secondsUntil(link.retryAt) }
            }
            Banner(
                R.drawable.ic_cloud_off, problemText(link.problem) + " " + stringResource(R.string.link_retry_in, seconds),
                colors.errorContainer, colors.onErrorContainer, stringResource(R.string.try_now), actions::retryNow, modifier,
            )
        }
        link is LinkState.Connecting -> Banner(null, linkText(link), colors.surfaceContainerHigh, colors.onSurface, null, {}, modifier)
        state.session.opening != null -> {
            val title = state.session.profiles.firstOrNull { it.name == state.session.opening }?.title.orEmpty()
            Banner(null, stringResource(R.string.opening, title), colors.surfaceContainerHigh, colors.onSurface, null, {}, modifier)
        }
        dialog.isNotBlank() ->
            Banner(R.drawable.ic_computer, stringResource(R.string.dialog_on_pc, dialog), colors.tertiaryContainer, colors.onTertiaryContainer, null, {}, modifier)
        problem.isNotBlank() ->
            Banner(R.drawable.ic_warning, problem, colors.errorContainer, colors.onErrorContainer, stringResource(R.string.try_again), actions::tuneAgain, modifier)
    }
}

private fun secondsUntil(time: Long): Long = ((time - System.nanoTime() / 1_000_000 + 999) / 1000).coerceIn(0, 60)

/** Without an [icon] something is going on, shown by a turning circle. */
@Composable
private fun Banner(icon: Int?, text: String, color: Color, on: Color, action: String?, onAction: () -> Unit, modifier: Modifier) {
    Surface(modifier.fillMaxWidth().semantics { liveRegion = LiveRegionMode.Polite }, color = color, contentColor = on) {
        Row(Modifier.heightIn(min = 48.dp).padding(start = 16.dp, end = 8.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            if (icon != null) Symbol(icon, null, Modifier.size(20.dp)) else CircularProgressIndicator(Modifier.size(18.dp), color = on, strokeWidth = 2.dp)
            Text(text, Modifier.weight(1f).padding(vertical = 8.dp), style = MaterialTheme.typography.bodyMedium, maxLines = 3, overflow = TextOverflow.Ellipsis)
            if (action != null) TextButton(onAction, Modifier.heightIn(min = 48.dp)) { Text(action, color = on, maxLines = 1) }
        }
    }
}

/** The profile in use, with the way to the others. Under it the PC and how it is connected. */
@Composable
fun ProfileHeader(state: UiState, actions: RemoteActions, modifier: Modifier = Modifier) {
    val session = state.session
    val title = when {
        session.instance != null -> session.instance!!.title
        session.attachedProfile != null -> session.profiles.firstOrNull { it.name == session.attachedProfile }?.title ?: session.attachedProfile
        else -> stringResource(R.string.choose_profile)
    }
    Row(
        modifier.clickable(onClickLabel = stringResource(R.string.profile_change)) { actions.openPage(Page(PageKind.PROFILES)) }
            .heightIn(min = 56.dp).padding(horizontal = 16.dp, vertical = 4.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Symbol(R.drawable.ic_satellite_alt, null, tint = MaterialTheme.colorScheme.primary)
        Column(Modifier.weight(1f, fill = false)) {
            Text(title.orEmpty().ifBlank { stringResource(R.string.profile_default) }, style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
            val where = when (val link = session.link) {
                is LinkState.Online -> stringResource(if (link.home) R.string.at_home else R.string.on_internet)
                else -> stringResource(R.string.not_connected)
            }
            Text(
                listOfNotNull(state.host?.name, where).joinToString(" · "), style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis,
            )
        }
        Symbol(R.drawable.ic_keyboard_arrow_down)
    }
}

@Composable
fun QuestionDialog(question: Question, actions: RemoteActions) {
    val about = question.about
    val (title, text, yes) = when (about) {
        is Question.About.TunerInUse -> Triple(
            stringResource(R.string.ask_tuner_title),
            stringResource(R.string.ask_tuner, about.holders.joinToString { it.title }.ifBlank { "TSReader" }, about.profile.title) +
                if (about.holders.any { it.recording }) "\n\n" + stringResource(R.string.ask_tuner_recording) else "",
            stringResource(R.string.ask_tuner_yes),
        )
        is Question.About.CloseInstance -> Triple(
            stringResource(R.string.ask_close_title, about.title),
            stringResource(if (about.recording) R.string.ask_close_recording else R.string.ask_close),
            stringResource(R.string.close),
        )
        is Question.About.RecordingRuns -> Triple(
            stringResource(R.string.ask_recording_title), stringResource(R.string.ask_recording, about.file), stringResource(R.string.ask_recording_yes),
        )
        is Question.About.LosesOnPc -> Triple(stringResource(R.string.ask_loses_title), about.text, stringResource(R.string.ask_loses_yes))
        is Question.About.StopRecording -> Triple(stringResource(R.string.ask_stop_title), about.name, stringResource(R.string.record_stop))
        is Question.About.StorePosition -> Triple(
            stringResource(R.string.ask_store_title, about.position), stringResource(R.string.ask_store), stringResource(R.string.store),
        )
        is Question.About.SetLimit -> when (about.limit) {
            "off" -> Triple(stringResource(R.string.ask_limit_off_title), stringResource(R.string.ask_limit_off), stringResource(R.string.limits_off))
            else -> Triple(
                stringResource(if (about.limit == "east") R.string.ask_limit_east_title else R.string.ask_limit_west_title),
                stringResource(R.string.ask_limit), stringResource(R.string.ask_limit_yes),
            )
        }
        is Question.About.RemovePc -> Triple(stringResource(R.string.ask_remove_title, about.name), stringResource(R.string.ask_remove), stringResource(R.string.remove))
    }
    AlertDialog(
        onDismissRequest = { actions.answer(false) },
        title = { Text(title) },
        text = { if (text.isNotBlank()) Text(text) },
        confirmButton = { TextButton({ actions.answer(true) }, Modifier.heightIn(min = 48.dp)) { Text(yes) } },
        dismissButton = { TextButton({ actions.answer(false) }, Modifier.heightIn(min = 48.dp)) { Text(stringResource(R.string.cancel)) } },
    )
}
