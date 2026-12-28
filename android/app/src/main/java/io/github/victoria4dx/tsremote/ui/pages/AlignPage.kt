package io.github.victoria4dx.tsremote.ui.pages

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.IconButton
import androidx.compose.material3.IconToggleButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.min
import androidx.lifecycle.compose.LifecycleStartEffect
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.live.SignalTone
import io.github.victoria4dx.tsremote.ui.Format
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.panes.MoveButtons
import io.github.victoria4dx.tsremote.ui.parts.LockState
import io.github.victoria4dx.tsremote.ui.parts.SnrGraph
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import io.github.victoria4dx.tsremote.ui.parts.fadedWhenStale
import io.github.victoria4dx.tsremote.ui.parts.levelText
import io.github.victoria4dx.tsremote.ui.parts.shownStatus
import io.github.victoria4dx.tsremote.ui.parts.snrSpoken
import io.github.victoria4dx.tsremote.ui.parts.tuningText
import io.github.victoria4dx.tsremote.ui.theme.digits

/** For the hands on the dish: numbers to read from two metres away, and a tone for when nobody can look. */
@Composable
fun AlignPage(state: UiState, actions: RemoteActions) {
    val status = state.session.status
    if (state.settings.alignTone && state.session.ready) Tone(status?.snr?.toFloat(), status?.lock == true)
    Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.surface) {
        Column(Modifier.fillMaxSize().safeDrawingPadding()) {
            Row(Modifier.fillMaxWidth().heightIn(min = 64.dp).padding(horizontal = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                IconButton(actions::back, Modifier.size(56.dp)) { Symbol(R.drawable.ic_arrow_back, stringResource(R.string.back)) }
                Column(Modifier.weight(1f)) {
                    Text(stringResource(R.string.align_title), Modifier.semantics { heading() }, style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    if (status != null) Text(tuningText(status), style = MaterialTheme.typography.bodyMedium.digits, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
                IconToggleButton(state.settings.alignTone, actions::setAlignTone, Modifier.size(56.dp)) {
                    Symbol(if (state.settings.alignTone) R.drawable.ic_volume_up else R.drawable.ic_volume_off, stringResource(R.string.align_tone))
                }
            }
            BoxWithConstraints(Modifier.fillMaxSize().padding(horizontal = 16.dp).padding(bottom = 16.dp)) {
                val dish = state.session.canMoveDish
                val side = maxWidth > maxHeight
                if (side) {
                    Row(Modifier.fillMaxSize(), horizontalArrangement = Arrangement.spacedBy(24.dp)) {
                        Column(Modifier.weight(1.5f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                            Readings(state, Modifier.weight(1f))
                            if (dish) SnrGraph(state.session.history, status?.minSnr, Modifier.fillMaxWidth().weight(0.6f))
                        }
                        Column(Modifier.weight(1f).fillMaxHeight().verticalScroll(rememberScrollState()), Arrangement.spacedBy(12.dp, Alignment.CenterVertically)) {
                            if (dish) MoveButtons(state, actions, state.session.ready)
                            else SnrGraph(state.session.history, status?.minSnr, Modifier.fillMaxWidth().height(this@BoxWithConstraints.maxHeight * 0.8f))
                        }
                    }
                } else {
                    val small = maxHeight < 640.dp
                    Column(Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                        Readings(state, Modifier.weight(1f))
                        if (!(small && dish)) SnrGraph(state.session.history, status?.minSnr, Modifier.fillMaxWidth().weight(if (dish) 0.6f else 0.8f), seconds = 120)
                        if (dish) MoveButtons(state, actions, state.session.ready, height = 88.dp)
                    }
                }
            }
        }
    }
}

/** The SNR as big as the space allows, with the lock, the margin and the best value so far. */
@Composable
private fun Readings(state: UiState, modifier: Modifier) {
    val status = state.session.shownStatus
    val snr = status?.snr
    val best = state.session.history.best
    val rough = status?.rough == true
    val text = snr?.let { Format.level(it, rough) } ?: "–"
    val spoken = snrSpoken(status)
    BoxWithConstraints(modifier.fillMaxWidth().fadedWhenStale(state.session), Alignment.Center) {
        // "18.4" is about two and a third times as wide as its letters are high
        val letters: Dp = min(maxWidth / 2.5f, (maxHeight - 72.dp).coerceAtLeast(48.dp) / 1.05f)
        val size = with(LocalDensity.current) { letters.toSp() }
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            Box(Modifier.weight(1f, fill = false), Alignment.Center) {
                Text(
                    text, Modifier.clearAndSetSemantics { contentDescription = spoken },
                    style = TextStyle(fontSize = size, lineHeight = size, fontWeight = FontWeight.SemiBold, letterSpacing = (-0.02 * size.value).let { androidx.compose.ui.unit.TextUnit(it.toFloat(), size.type) }).digits,
                    color = if (status?.lock == false) MaterialTheme.colorScheme.onSurfaceVariant else MaterialTheme.colorScheme.onSurface,
                    maxLines = 1, softWrap = false,
                )
            }
            Row(horizontalArrangement = Arrangement.spacedBy(20.dp), verticalAlignment = Alignment.CenterVertically) {
                LockState(status, style = MaterialTheme.typography.titleLarge)
                status?.margin?.let { Text(stringResource(R.string.strip_margin, Format.margin(it, rough)), style = MaterialTheme.typography.titleLarge.digits, maxLines = 1) }
                // Without an SNR this is all there is to go by
                if (snr == null) status?.rf?.let { Text(stringResource(R.string.strip_rf, Format.level(it, rough, 0)), style = MaterialTheme.typography.titleLarge.digits, maxLines = 1) }
            }
            if (best != null) {
                Text(
                    stringResource(R.string.align_best, Format.level(best.toDouble(), rough)), style = MaterialTheme.typography.titleMedium.digits,
                    color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1,
                )
            }
        }
    }
}

@Composable
private fun Tone(snr: Float?, lock: Boolean) {
    val tone = remember { SignalTone() }
    LaunchedEffect(snr, lock) { tone.set(snr, lock) }
    LifecycleStartEffect(tone) {
        tone.start()
        onStopOrDispose { tone.stop() }
    }
}
