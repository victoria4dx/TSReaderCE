package io.github.victoria4dx.tsremote.ui.parts

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.net.Status
import io.github.victoria4dx.tsremote.session.SessionState
import io.github.victoria4dx.tsremote.ui.Format
import io.github.victoria4dx.tsremote.ui.SignalLevel
import io.github.victoria4dx.tsremote.ui.signalLevel
import io.github.victoria4dx.tsremote.ui.theme.LocalSignalColors
import io.github.victoria4dx.tsremote.ui.theme.digits

@Composable
fun levelColor(level: SignalLevel): Color = when (level) {
    SignalLevel.GOOD -> LocalSignalColors.current.good
    SignalLevel.WEAK -> LocalSignalColors.current.weak
    SignalLevel.NONE -> LocalSignalColors.current.none
    SignalLevel.UNKNOWN -> MaterialTheme.colorScheme.onSurfaceVariant
}

private const val STALE = "stale"

/** The status to show. Without a connection, and until the TSReader answers on a new one, the last numbers stay readable, but nothing claims that there is a lock. */
val SessionState.shownStatus: Status? get() = if (ready) status else status?.copy(lock = null, state = STALE)

/** Faded as long as the numbers are old. */
fun Modifier.fadedWhenStale(session: SessionState): Modifier = if (session.ready || session.status == null) this else alpha(0.55f)

@Composable
fun levelText(status: Status?): String = stringResource(
    when {
        status == null -> R.string.signal_unknown
        status.state == STALE -> R.string.not_connected
        status.state == "tuning" || status.state == "starting" -> R.string.signal_tuning
        status.state == "scanning" -> R.string.signal_scanning
        status.state == "stopped" -> R.string.signal_stopped
        else -> when (status.signalLevel) {
            SignalLevel.GOOD -> R.string.signal_lock
            SignalLevel.WEAK -> R.string.signal_weak
            SignalLevel.NONE -> R.string.signal_no_lock
            SignalLevel.UNKNOWN -> R.string.signal_unknown
        }
    },
)

private fun levelIcon(level: SignalLevel) = when (level) {
    SignalLevel.GOOD -> R.drawable.ic_check_circle
    SignalLevel.WEAK -> R.drawable.ic_warning
    SignalLevel.NONE -> R.drawable.ic_block
    SignalLevel.UNKNOWN -> R.drawable.ic_help_outline
}

/** The lock as a word with an icon; the colour only repeats it. */
@Composable
fun LockState(status: Status?, modifier: Modifier = Modifier, style: TextStyle = MaterialTheme.typography.titleMedium) {
    val level = status.signalLevel
    Row(modifier, verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Symbol(levelIcon(level), null, Modifier.size(20.dp), levelColor(level))
        Text(levelText(status), style = style, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** What a screen reader says instead of the big number. */
@Composable
internal fun snrSpoken(status: Status?): String {
    val snr = status?.snr ?: return stringResource(R.string.snr_unknown)
    return stringResource(if (status.rough) R.string.snr_spoken_rough else R.string.snr_spoken, Format.decimal(snr, if (status.rough) 0 else 1), levelText(status))
}

/** The number everybody looks at. Shown without a lock too, then less bright. */
@Composable
fun SnrNumber(status: Status?, style: TextStyle, modifier: Modifier = Modifier) {
    val snr = status?.snr
    val text = snr?.let { Format.level(it, status.rough) } ?: "–"
    val spoken = snrSpoken(status)
    Row(modifier.clearAndSetSemantics { contentDescription = spoken }, verticalAlignment = Alignment.Bottom) {
        Text(
            text,
            Modifier.alignByBaseline(),
            style = style.digits.copy(fontWeight = FontWeight.Medium),
            color = if (status?.lock == false || status?.state == STALE || snr == null) MaterialTheme.colorScheme.onSurfaceVariant else MaterialTheme.colorScheme.onSurface,
            maxLines = 1,
            softWrap = false,
        )
        Text(
            " dB",
            Modifier.alignByBaseline(),
            style = MaterialTheme.typography.titleMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            maxLines = 1,
            softWrap = false,
        )
    }
}

/** One line under the picture of a phone. */
@Composable
fun SignalStrip(session: SessionState, onClick: () -> Unit, modifier: Modifier = Modifier) {
    val status = session.shownStatus
    val level = status.signalLevel
    Surface(modifier.fillMaxWidth(), color = MaterialTheme.colorScheme.surfaceContainer) {
        Row(
            Modifier.clickable(onClickLabel = stringResource(R.string.align_open), onClick = onClick).heightIn(min = 60.dp).padding(horizontal = 16.dp, vertical = 6.dp).fadedWhenStale(session),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Box(Modifier.size(10.dp).clip(CircleShape).background(levelColor(level)))
            SnrNumber(status, MaterialTheme.typography.headlineMedium)
            Column(Modifier.weight(1f)) {
                Text(levelText(status), style = MaterialTheme.typography.labelLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
                val more = listOfNotNull(
                    status?.margin?.let { stringResource(R.string.strip_margin, Format.margin(it, status.rough)) },
                    // Beside the mark of a recording there is room for one of them
                    status?.takeIf { !it.recording.active }?.rf?.let { stringResource(R.string.strip_rf, Format.level(it, status.rough, 0)) },
                )
                if (more.isNotEmpty()) {
                    Text(
                        more.joinToString(" · "), style = MaterialTheme.typography.bodySmall.digits,
                        color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    )
                }
            }
            RecordingMark(status)
        }
    }
}

/** A red mark as long as the PC records. */
@Composable
fun RecordingMark(status: Status?, modifier: Modifier = Modifier) {
    val recording = status?.recording ?: return
    if (!recording.active) return
    val colors = LocalSignalColors.current
    val spoken = stringResource(R.string.recording_since, Format.duration(recording.seconds))
    Pill(
        Format.duration(recording.seconds),
        modifier.clearAndSetSemantics { contentDescription = spoken },
        icon = R.drawable.ic_fiber_manual_record, color = colors.recording, on = colors.onRecording,
    )
}

/** Level, lock and the graph. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun SignalCard(session: SessionState, onAlign: () -> Unit, modifier: Modifier = Modifier, graphHeight: Dp = 150.dp) {
    val status = session.shownStatus
    Panel(null, modifier.fadedWhenStale(session)) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            FlowRow(Modifier.weight(1f), horizontalArrangement = Arrangement.spacedBy(16.dp), itemVerticalAlignment = Alignment.CenterVertically) {
                SnrNumber(status, MaterialTheme.typography.displayMedium)
                LockState(status)
            }
            TextButton(onAlign, Modifier.heightIn(min = 48.dp)) {
                Symbol(R.drawable.ic_center_focus_strong, null, Modifier.size(20.dp))
                Text(stringResource(R.string.align), Modifier.padding(start = 8.dp), maxLines = 1)
            }
        }
        SnrGraph(session.history, status?.minSnr, Modifier.fillMaxWidth().height(graphHeight))
        val facts = signalFacts(status)
        if (facts.isNotEmpty()) Facts(facts, minWidth = 76.dp)
    }
}

@Composable
private fun signalFacts(status: Status?): List<Pair<String, String>> = listOfNotNull(
    status?.margin?.let { stringResource(R.string.margin) to "${Format.margin(it, status.rough)} dB" },
    status?.minSnr?.let { stringResource(R.string.min_snr) to "${Format.decimal(it)} dB" },
    status?.rf?.let { stringResource(R.string.rf_level) to "${Format.level(it, status.rough)} dBm" },
    status?.ber?.let { stringResource(R.string.ber) to Format.ber(it) },
    status?.quality?.let { stringResource(R.string.quality) to "$it %" },
    status?.strength?.let { stringResource(R.string.strength) to "$it %" },
)

/** What the PC is tuned to. */
@Composable
fun TuningCard(session: SessionState, onTuneAgain: () -> Unit, modifier: Modifier = Modifier) {
    val status = session.status
    val tuning = status?.tuning
    Panel(
        stringResource(R.string.tuning),
        modifier.fadedWhenStale(session),
        action = {
            if (status != null) {
                TextButton(onTuneAgain, Modifier.heightIn(min = 48.dp)) {
                    Symbol(R.drawable.ic_refresh, null, Modifier.size(20.dp))
                    Text(stringResource(R.string.tune_again), Modifier.padding(start = 8.dp), maxLines = 1)
                }
            }
        },
    ) {
        if (status == null || tuning == null) {
            Text(stringResource(R.string.no_tuning), color = MaterialTheme.colorScheme.onSurfaceVariant)
            return@Panel
        }
        Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Text(tuningText(status), style = MaterialTheme.typography.titleLarge.digits)
            // Without a name of its own the network is described by its type: that is already there then
            val second = if (status.network.startsWith(status.type)) status.network
            else listOf(status.type, status.network).filter { it.isNotBlank() }.joinToString(" · ")
            if (second.isNotEmpty()) Text(second, style = MaterialTheme.typography.bodyLarge)
            if (status.source.isNotBlank()) {
                Text(status.source, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
        val facts = listOfNotNull(
            stringResource(R.string.data_rate) to Format.rate(status.rate),
            if (tuning.kind == "satellite" && tuning.lnb > 0) stringResource(R.string.lnb) to "${Format.frequency(tuning.lnb)} MHz" else null,
            if (tuning.kind == "satellite") stringResource(R.string.tone_22k) to stringResource(if (tuning.tone) R.string.on else R.string.off) else null,
            if (tuning.kind == "satellite" && tuning.input > 0) stringResource(R.string.switch_input) to tuning.input.toString() else null,
            stringResource(R.string.errors) to "${Format.number(status.tei)} / ${Format.number(status.continuity)}",
            stringResource(R.string.running) to Format.duration(status.runTime),
        )
        Facts(facts)
    }
}

/** `12140 V 29994` for satellites, otherwise what the PC calls it. */
@Composable
fun tuningText(status: Status): String {
    val t = status.tuning
    return when {
        t.kind == "satellite" && t.frequency > 0 -> stringResource(R.string.tuning_satellite, Format.frequency(t.frequency), t.polarity, t.symbolRate)
        t.kind == "terrestrial" && t.frequency > 0 -> "${Format.decimal(t.frequency / 1000)} MHz"
        t.text.isNotBlank() -> t.text
        else -> status.source
    }
}
