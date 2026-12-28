package io.github.victoria4dx.tsremote.ui.pages

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.net.Event
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.panes.LocalClock
import io.github.victoria4dx.tsremote.ui.panes.Loading
import io.github.victoria4dx.tsremote.ui.panes.NoInstance
import io.github.victoria4dx.tsremote.ui.panes.clock
import io.github.victoria4dx.tsremote.ui.panes.progress
import io.github.victoria4dx.tsremote.ui.parts.ActionButton
import io.github.victoria4dx.tsremote.ui.parts.Hint
import io.github.victoria4dx.tsremote.ui.theme.digits
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle

/** The events of one program, by day. */
@Composable
fun GuidePage(program: Int, state: UiState, actions: RemoteActions, wide: Boolean) {
    val guide = state.guide
    val session = state.session
    // After the end of the process or of the TSReader the page is still there, but not what was on it
    LaunchedEffect(program, guide.program, session.ready, session.attached) {
        // Not by itself again and again: what goes wrong while the TSReader is there is shown with a button
        if (session.ready && (guide.program != program || guide.problem != null)) actions.loadGuide(program)
    }
    PageFrame(guide.name.ifBlank { stringResource(R.string.guide) }, actions::back, wide) {
        when {
            guide.program != program && session.attached == 0 -> NoInstance(state, actions)
            guide.loading || guide.program != program -> Loading()
            guide.problem != null -> Hint(R.drawable.ic_error, stringResource(R.string.guide_failed), guide.problem) {
                ActionButton(stringResource(R.string.try_again), { actions.loadGuide(guide.program) }, icon = R.drawable.ic_refresh)
            }
            guide.events.isEmpty() -> Hint(R.drawable.ic_event_note, stringResource(R.string.guide_empty), stringResource(R.string.guide_empty_hint))
            else -> {
                val now = LocalClock.current() / 1000
                val events = guide.events.filter { it.start + it.duration >= now }.ifEmpty { guide.events }
                LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    for ((day, ofDay) in events.groupBy { dayOf(it.start) }) {
                        item(key = day.toString()) { Text(day.format(dayFormat), Modifier.padding(start = 4.dp, top = 8.dp), style = MaterialTheme.typography.titleMedium) }
                        items(ofDay) { EventRow(it) }
                    }
                }
            }
        }
    }
}

private val dayFormat = DateTimeFormatter.ofLocalizedDate(FormatStyle.FULL)

private fun dayOf(seconds: Long): LocalDate = Instant.ofEpochSecond(seconds).atZone(ZoneId.systemDefault()).toLocalDate()

@Composable
private fun EventRow(event: Event) {
    var open by rememberSaveable(event.start) { mutableStateOf(false) }
    val part = progress(event)
    val colors = MaterialTheme.colorScheme
    Surface(
        Modifier.fillMaxWidth(), shape = RoundedCornerShape(14.dp),
        color = if (part != null) colors.secondaryContainer else colors.surfaceContainerLow,
        contentColor = if (part != null) colors.onSecondaryContainer else colors.onSurface,
    ) {
        Row(
            Modifier.clickable(event.text.isNotBlank()) { open = !open }.heightIn(min = 56.dp).padding(horizontal = 16.dp, vertical = 10.dp),
            horizontalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            Text(clock(event.start), Modifier.widthIn(min = 64.dp), style = MaterialTheme.typography.titleMedium.digits, maxLines = 1)
            Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text(event.title, style = MaterialTheme.typography.titleMedium)
                if (part != null) LinearProgressIndicator({ part }, Modifier.fillMaxWidth(), drawStopIndicator = {}, gapSize = 0.dp)
                if (event.text.isNotBlank()) {
                    Text(event.text, style = MaterialTheme.typography.bodyMedium, color = colors.onSurfaceVariant, maxLines = if (open) Int.MAX_VALUE else 2, overflow = TextOverflow.Ellipsis)
                }
            }
            Text(stringResource(R.string.minutes, (event.duration / 60).toInt()), style = MaterialTheme.typography.bodyMedium.digits, color = colors.onSurfaceVariant, maxLines = 1)
        }
    }
}
