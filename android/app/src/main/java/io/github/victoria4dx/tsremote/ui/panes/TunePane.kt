package io.github.victoria4dx.tsremote.ui.panes

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.PrimaryScrollableTabRow
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Surface
import androidx.compose.material3.Tab
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.data.RecentTuning
import io.github.victoria4dx.tsremote.net.Satellite
import io.github.victoria4dx.tsremote.net.Transponder
import io.github.victoria4dx.tsremote.net.inOrder
import io.github.victoria4dx.tsremote.ui.Format
import io.github.victoria4dx.tsremote.ui.LocalDrafts
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.Thumbnails
import io.github.victoria4dx.tsremote.ui.TunePart
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.parts.ActionButton
import io.github.victoria4dx.tsremote.ui.parts.ButtonKind
import io.github.victoria4dx.tsremote.ui.parts.Hint
import io.github.victoria4dx.tsremote.ui.parts.Panel
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import io.github.victoria4dx.tsremote.ui.rememberDraft
import io.github.victoria4dx.tsremote.ui.theme.digits
import kotlinx.coroutines.delay

/** Tuning: the lists of the PC, by hand, what was tuned before, and the blindscan. */
@Composable
fun TunePane(
    state: UiState,
    actions: RemoteActions,
    thumbnails: Thumbnails,
    modifier: Modifier = Modifier,
    parts: List<TunePart> = TunePart.entries,
    padding: PaddingValues = PaddingValues(12.dp),
) {
    // Without a motor it would only be in the way. While it's on the screen it stays there, also when the connection is lost
    val shown = parts.filter { it != TunePart.ARC || state.session.status?.can?.arc == true || state.nav.tunePart == TunePart.ARC }
    val part = state.nav.tunePart.takeIf { it in shown } ?: shown.first()
    Column(modifier.fillMaxSize()) {
        PrimaryScrollableTabRow(shown.indexOf(part), containerColor = Color.Transparent, edgePadding = 4.dp, minTabWidth = 72.dp) {
            for (p in shown) {
                Tab(p == part, { actions.openTunePart(p) }, Modifier.heightIn(min = 48.dp), text = {
                    Text(
                        stringResource(
                            when (p) {
                                TunePart.SATELLITES -> R.string.tune_satellites
                                TunePart.MANUAL -> R.string.tune_manual
                                TunePart.RECENT -> R.string.tune_recent
                                TunePart.SCAN -> R.string.scan
                                TunePart.ARC -> R.string.arc
                            },
                        ),
                        maxLines = 1,
                    )
                })
            }
        }
        val status = state.session.status
        when {
            state.session.attached == 0 -> NoInstance(state, actions)
            part == TunePart.SCAN -> ScanPane(state, actions, padding = padding)
            part == TunePart.ARC -> ArcPane(state, actions, thumbnails, padding = padding)
            status != null && !status.can.satellite -> Hint(R.drawable.ic_block, stringResource(R.string.tune_not_possible), stringResource(R.string.tune_not_possible_hint)) {
                ActionButton(stringResource(R.string.tune_again), actions::tuneAgain, icon = R.drawable.ic_refresh, kind = ButtonKind.TONAL)
            }
            part == TunePart.SATELLITES -> SatelliteLists(state, actions, padding)
            part == TunePart.MANUAL -> ManualTuning(state, actions, padding)
            else -> RecentTunings(state, actions, padding)
        }
    }
}

@Composable
private fun SatelliteLists(state: UiState, actions: RemoteActions, padding: PaddingValues) {
    val satellites = state.session.satellites
    var open by rememberDraft("satellites.open ${state.session.attached}") { -1 }
    LoadMissing(state, satellites == null) { actions.loadSatellites() }
    // The lists may have been changed on the PC since
    LaunchedEffect(state.session.attached) { actions.loadSatellites() }
    val satellite = satellites?.firstOrNull { it.index == open }
    when {
        satellites == null -> Loading()
        satellites.isEmpty() -> Hint(R.drawable.ic_satellite_alt, stringResource(R.string.satellites_none), stringResource(R.string.satellites_none_hint))
        satellite != null -> {
            BackHandler { open = -1 }
            TransponderList(state, actions, satellite, padding) { open = -1 }
        }
        else -> LazyColumn(Modifier.fillMaxSize(), LocalDrafts.current.list("satellites ${state.session.attached}"), padding, verticalArrangement = Arrangement.spacedBy(6.dp)) {
            items(satellites.inOrder(), key = { it.index }) { s ->
                ListRow(
                    s.name, listOf(Format.orbital(s.orbital, s.west), pluralStringResource(R.plurals.transponders, s.count, s.count)).joinToString(" · "),
                    icon = R.drawable.ic_satellite_alt, trailing = R.drawable.ic_keyboard_arrow_right,
                ) { open = s.index }
            }
        }
    }
}

@Composable
private fun TransponderList(state: UiState, actions: RemoteActions, satellite: Satellite, padding: PaddingValues, onBack: () -> Unit) {
    val list = state.session.transponders[satellite.index]
    LoadMissing(state, list == null, satellite.index) { actions.loadTransponders(satellite.index) }
    LaunchedEffect(satellite.index) { actions.loadTransponders(satellite.index) }
    Column(Modifier.fillMaxSize()) {
        Row(Modifier.fillMaxWidth().padding(end = 16.dp), verticalAlignment = Alignment.CenterVertically) {
            IconButton(onBack, Modifier.size(56.dp)) { Symbol(R.drawable.ic_arrow_back, stringResource(R.string.back)) }
            Text(satellite.name, Modifier.weight(1f), style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Text(Format.orbital(satellite.orbital, satellite.west), style = MaterialTheme.typography.titleMedium.digits, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        if (list == null) return@Column Loading()
        val tuned = state.session.status?.tuning
        val place = LocalDrafts.current.list("satellites ${state.session.attached} ${satellite.index}")
        LazyColumn(Modifier.fillMaxSize(), place, padding, verticalArrangement = Arrangement.spacedBy(6.dp)) {
            items(list) { t ->
                val active = tuned != null && kotlin.math.abs(tuned.frequency - t.frequency) < 1 && tuned.polarity == t.polarity
                TuningRow(t.frequency, t.polarity, t.symbolRate, t.name, active) { actions.tune(t.toTuning(satellite)) }
            }
        }
    }
}

private fun Transponder.toTuning(satellite: Satellite) =
    RecentTuning(frequency, polarity, symbolRate, label = listOf(satellite.name, name).filter { it.isNotBlank() }.joinToString(" · "), standard = standard)

@Composable
private fun RecentTunings(state: UiState, actions: RemoteActions, padding: PaddingValues) {
    if (state.recent.isEmpty()) return Hint(R.drawable.ic_history, stringResource(R.string.recent_none), stringResource(R.string.recent_none_hint))
    val tuned = state.session.status?.tuning
    LazyColumn(Modifier.fillMaxSize(), contentPadding = padding, verticalArrangement = Arrangement.spacedBy(6.dp)) {
        items(state.recent) { t ->
            val active = tuned != null && kotlin.math.abs(tuned.frequency - t.frequency) < 1 && tuned.polarity == t.polarity
            val more = listOfNotNull(t.label.takeIf { it.isNotBlank() }, t.input?.let { stringResource(R.string.input_number, it) })
            TuningRow(t.frequency, t.polarity, t.symbolRate, more.joinToString(" · "), active) { actions.tune(t) }
        }
    }
}

/** Frequency, polarity and symbol rate; one tap tunes. */
@Composable
fun TuningRow(frequency: Double, polarity: String, symbolRate: Int, more: String, active: Boolean, onClick: () -> Unit) {
    val colors = MaterialTheme.colorScheme
    Surface(
        Modifier.fillMaxWidth(), shape = RoundedCornerShape(14.dp),
        color = if (active) colors.secondaryContainer else colors.surfaceContainerLow,
        contentColor = if (active) colors.onSecondaryContainer else colors.onSurface,
    ) {
        Row(
            Modifier.clickable(onClickLabel = stringResource(R.string.tune), onClick = onClick).heightIn(min = 56.dp).padding(horizontal = 16.dp, vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Column(Modifier.weight(1f)) {
                Text(stringResource(R.string.tuning_satellite, Format.frequency(frequency), polarity, symbolRate), style = MaterialTheme.typography.titleMedium.digits, maxLines = 1, overflow = TextOverflow.Ellipsis)
                if (more.isNotBlank()) Text(more, style = MaterialTheme.typography.bodyMedium, color = colors.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            if (active) Symbol(R.drawable.ic_check, stringResource(R.string.tuned_now), tint = colors.primary)
        }
    }
}

@Composable
private fun ManualTuning(state: UiState, actions: RemoteActions, padding: PaddingValues) {
    val tuning = state.session.status?.tuning?.takeIf { it.kind == "satellite" }
    val attached = state.session.attached
    var frequency by rememberDraft("manual.frequency $attached") { tuning?.frequency?.takeIf { it > 0 }?.let(Format::frequency).orEmpty() }
    var polarity by rememberDraft("manual.polarity $attached") { tuning?.polarity?.takeIf { it.isNotEmpty() } ?: "H" }
    var rate by rememberDraft("manual.rate $attached") { tuning?.symbolRate?.takeIf { it > 0 }?.toString().orEmpty() }
    // 0 leaves the switch as it is
    var input by rememberDraft("manual.input $attached") { 0 }
    val mhz = Format.parse(frequency)?.takeIf { it in 100.0..50_000.0 }
    val symbols = rate.toIntOrNull()?.takeIf { it in 100..100_000 }
    Column(
        Modifier.fillMaxSize().imePadding().verticalScroll(rememberScrollState()).padding(padding),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Panel(null) {
            Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                NumberField(frequency, { frequency = it }, stringResource(R.string.frequency_mhz), Modifier.weight(1f), frequency.isNotEmpty() && mhz == null, decimal = true)
                NumberField(rate, { rate = it }, stringResource(R.string.symbol_rate), Modifier.weight(1f), rate.isNotEmpty() && symbols == null)
            }
            Labeled(stringResource(R.string.polarity)) {
                Segments(listOf("H", "V"), polarity, { polarity = it }) { stringResource(if (it == "H") R.string.polarity_h else R.string.polarity_v) }
            }
            Labeled(stringResource(R.string.switch_input)) {
                Segments(listOf(0, 1, 2, 3, 4), input, { input = it }) { if (it == 0) stringResource(R.string.input_keep) else it.toString() }
            }
            ActionButton(
                stringResource(R.string.tune), { actions.tune(RecentTuning(mhz!!, polarity, symbols!!, input.takeIf { it > 0 })) },
                Modifier.fillMaxWidth(), icon = R.drawable.ic_check, enabled = mhz != null && symbols != null && state.session.ready, minHeight = 56.dp,
            )
        }
        if (state.session.status?.can?.positioner == true) {
            Text(stringResource(R.string.tune_dish_hint), Modifier.padding(horizontal = 4.dp), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

/** Asks for a list as long as it is missing on the screen: the PC can be busy, or the connection has just been made again. */
@Composable
fun LoadMissing(state: UiState, missing: Boolean, which: Any? = null, load: () -> Unit) {
    val current by rememberUpdatedState(load)
    LaunchedEffect(missing, state.session.ready, state.session.attached, which) {
        while (missing && state.session.ready) {
            current()
            delay(5_000)
        }
    }
}

@Composable
fun NumberField(value: String, onChange: (String) -> Unit, label: String, modifier: Modifier = Modifier, isError: Boolean = false, decimal: Boolean = false) {
    OutlinedTextField(
        value, { text -> onChange(text.filter { it.isDigit() || decimal && it in Format.SEPARATORS }.take(9)) }, modifier,
        label = { Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis) }, singleLine = true, isError = isError,
        textStyle = MaterialTheme.typography.titleMedium.digits, shape = RoundedCornerShape(12.dp),
        keyboardOptions = KeyboardOptions(keyboardType = if (decimal) KeyboardType.Decimal else KeyboardType.Number, imeAction = ImeAction.Next),
    )
}

@Composable
fun Labeled(label: String, content: @Composable ColumnScope.() -> Unit) {
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Text(label, style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.onSurfaceVariant)
        content()
    }
}

/** A few choices of which one counts, all of them visible. */
@Composable
fun <T> Segments(choices: List<T>, chosen: T, onChoose: (T) -> Unit, modifier: Modifier = Modifier, text: @Composable (T) -> String) {
    SingleChoiceSegmentedButtonRow(modifier.fillMaxWidth()) {
        choices.forEachIndexed { i, choice ->
            SegmentedButton(
                choice == chosen, { onChoose(choice) }, SegmentedButtonDefaults.itemShape(i, choices.size), Modifier.heightIn(min = 48.dp),
                contentPadding = PaddingValues(horizontal = 4.dp), icon = {},
            ) {
                Text(text(choice), maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
    }
}

/** A line of a list with an icon and a second line. */
@Composable
fun ListRow(title: String, text: String?, icon: Int?, modifier: Modifier = Modifier, trailing: Int? = null, onClick: () -> Unit) {
    Surface(modifier.fillMaxWidth(), shape = RoundedCornerShape(14.dp), color = MaterialTheme.colorScheme.surfaceContainerLow) {
        Row(
            Modifier.clickable(onClick = onClick).heightIn(min = 60.dp).padding(horizontal = 16.dp, vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            if (icon != null) Symbol(icon, null, tint = MaterialTheme.colorScheme.primary)
            Column(Modifier.weight(1f)) {
                Text(title, style = MaterialTheme.typography.titleMedium, maxLines = 2, overflow = TextOverflow.Ellipsis)
                if (!text.isNullOrBlank()) Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 2, overflow = TextOverflow.Ellipsis)
            }
            if (trailing != null) Symbol(trailing, null, tint = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

@Composable
fun Loading(modifier: Modifier = Modifier) {
    Column(modifier.fillMaxWidth().padding(32.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        CircularProgressIndicator()
    }
}
