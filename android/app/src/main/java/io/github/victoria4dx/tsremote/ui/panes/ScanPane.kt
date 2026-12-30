package io.github.victoria4dx.tsremote.ui.panes

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.net.Scan
import io.github.victoria4dx.tsremote.net.ScanItem
import io.github.victoria4dx.tsremote.net.ScanService
import io.github.victoria4dx.tsremote.ui.Format
import io.github.victoria4dx.tsremote.ui.LocalDrafts
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.parts.ActionButton
import io.github.victoria4dx.tsremote.ui.parts.ButtonKind
import io.github.victoria4dx.tsremote.ui.parts.ChoiceItem
import io.github.victoria4dx.tsremote.ui.parts.Hint
import io.github.victoria4dx.tsremote.ui.parts.Panel
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import io.github.victoria4dx.tsremote.ui.rememberDraft
import io.github.victoria4dx.tsremote.ui.theme.digits

enum class ScanOrder { FREQUENCY, SNR }

fun sortedScan(items: List<ScanItem>, order: ScanOrder): List<ScanItem> = when (order) {
    ScanOrder.FREQUENCY -> items.sortedWith(compareBy({ it.frequency }, { it.polarity }))
    ScanOrder.SNR -> items.sortedWith(compareByDescending<ScanItem> { it.snr ?: -100.0 }.thenBy { it.frequency })
}

/** The blindscan as a pane of its own. */
@Composable
fun ScanPane(state: UiState, actions: RemoteActions, modifier: Modifier = Modifier, padding: PaddingValues = PaddingValues(12.dp)) {
    val status = state.session.status
    if (status != null && !status.can.scan) {
        return Hint(R.drawable.ic_radar, stringResource(R.string.scan_not_possible), stringResource(R.string.scan_not_possible_hint), modifier)
    }
    val results = rememberScanResults(state)
    LazyColumn(modifier.fillMaxSize(), LocalDrafts.current.list("scan"), padding, verticalArrangement = Arrangement.spacedBy(8.dp)) {
        item(key = "form") { ScanForm(state, actions) }
        scanResults(state, actions, results)
    }
}

class ScanResults(val order: ScanOrder, val setOrder: (ScanOrder) -> Unit, val open: Int, val setOpen: (Int) -> Unit, val items: List<ScanItem>)

@Composable
fun rememberScanResults(state: UiState): ScanResults {
    var order by rememberDraft("scan.order") { ScanOrder.FREQUENCY }
    var open by rememberDraft("scan.open") { -1 }
    val items = remember(state.session.scan.items, order) { sortedScan(state.session.scan.items, order) }
    return ScanResults(order, { order = it }, open, { open = it }, items)
}

/** The found carriers as items of a list, so that they can stand below other things in the same list. */
fun LazyListScope.scanResults(state: UiState, actions: RemoteActions, results: ScanResults) {
    val scan = state.session.scan
    if (scan.items.isEmpty()) {
        if (!scan.active && scan.phase == "done") item(key = "none") { Hint(R.drawable.ic_radar, stringResource(R.string.scan_nothing)) }
        return
    }
    item(key = "head") { ResultsHead(scan, results) }
    items(results.items, key = { "s${it.index}" }) { item ->
        ScanRow(item, results.open == item.index, { results.setOpen(if (results.open == item.index) -1 else item.index) }, { program, pid -> actions.tuneToScanned(item.index, program, pid) }) { actions.tuneToScanned(item.index) }
    }
}

/** Range and polarity, or the progress while a scan runs. */
@Composable
fun ScanForm(state: UiState, actions: RemoteActions, modifier: Modifier = Modifier, title: String? = null) {
    val scan = state.session.scan
    Panel(title, modifier) {
        if (scan.active) {
            ScanProgress(scan, actions)
            return@Panel
        }
        var from by rememberDraft("scan.from") { scan.from.takeIf { it > 0 }?.let(Format::frequency).orEmpty() }
        var to by rememberDraft("scan.to") { scan.to.takeIf { it > 0 }?.let(Format::frequency).orEmpty() }
        var polarity by rememberDraft("scan.polarity") { scan.polarity.ifEmpty { "both" } }
        val low = Format.parse(from)
        val high = Format.parse(to)
        // Both empty: the PC takes the range of its last scan
        val empty = from.isBlank() && to.isBlank()
        val valid = empty || low != null && high != null && low < high && low >= 100 && high <= 50_000
        Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            NumberField(from, { from = it }, stringResource(R.string.scan_from), Modifier.weight(1f), !valid && from.isNotBlank() && to.isNotBlank(), decimal = true)
            NumberField(to, { to = it }, stringResource(R.string.scan_to), Modifier.weight(1f), !valid && from.isNotBlank() && to.isNotBlank(), decimal = true)
        }
        Segments(listOf("H", "V", "both"), polarity, { polarity = it }) {
            when (it) { "H" -> stringResource(R.string.polarity_h); "V" -> stringResource(R.string.polarity_v); else -> stringResource(R.string.polarity_both) }
        }
        if (empty) Text(stringResource(R.string.scan_last_range), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        val end = when (scan.phase) {
            "failed" -> scan.message.ifBlank { stringResource(R.string.scan_failed) }
            "stopped" -> stringResource(R.string.scan_stopped)
            else -> null
        }
        if (end != null) Text(end, style = MaterialTheme.typography.bodyMedium)
        ActionButton(
            stringResource(R.string.scan_start), { actions.startScan(low, high, polarity) }, Modifier.fillMaxWidth(),
            icon = R.drawable.ic_radar, enabled = valid && state.session.ready && state.session.status != null,
        )
    }
}

@Composable
private fun ScanProgress(scan: Scan, actions: RemoteActions) {
    val phase = stringResource(if (scan.phase == "check") R.string.scan_checking else R.string.scan_searching)
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(phase, Modifier.weight(1f), style = MaterialTheme.typography.titleMedium)
        Text("${scan.percent.coerceIn(0, 100)} %", style = MaterialTheme.typography.titleMedium.digits)
    }
    LinearProgressIndicator({ scan.percent.coerceIn(0, 100) / 100f }, Modifier.fillMaxWidth())
    if (scan.message.isNotBlank()) {
        Text(scan.message, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
    ActionButton(stringResource(R.string.scan_stop), actions::stopScan, Modifier.fillMaxWidth(), icon = R.drawable.ic_stop, kind = ButtonKind.TONAL)
}

@Composable
private fun ResultsHead(scan: Scan, results: ScanResults) {
    var menu by remember { mutableStateOf(false) }
    Row(Modifier.fillMaxWidth().padding(start = 4.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(pluralStringResource(R.plurals.scan_found, scan.items.size, scan.items.size), Modifier.weight(1f), style = MaterialTheme.typography.titleMedium)
        Box {
            TextButton({ menu = true }, Modifier.heightIn(min = 48.dp)) {
                Symbol(R.drawable.ic_sort, stringResource(R.string.sort_by), Modifier.size(20.dp))
                Text(stringResource(if (results.order == ScanOrder.SNR) R.string.sort_snr else R.string.sort_frequency), Modifier.padding(start = 8.dp), maxLines = 1)
            }
            DropdownMenu(menu, { menu = false }) {
                ChoiceItem(stringResource(R.string.sort_frequency), results.order == ScanOrder.FREQUENCY) { results.setOrder(ScanOrder.FREQUENCY); menu = false }
                ChoiceItem(stringResource(R.string.sort_snr), results.order == ScanOrder.SNR) { results.setOrder(ScanOrder.SNR); menu = false }
            }
        }
    }
}

@Composable
internal fun ScanRow(
    item: ScanItem,
    open: Boolean,
    onOpen: () -> Unit,
    onWatch: (Int, Int) -> Unit,
    more: (@Composable () -> Unit)? = null,
    pictures: (@Composable () -> Unit)? = null,
    onTune: () -> Unit,
) {
    val quiet = MaterialTheme.colorScheme.onSurfaceVariant
    Surface(Modifier.fillMaxWidth(), shape = RoundedCornerShape(14.dp), color = MaterialTheme.colorScheme.surfaceContainerLow) {
        Column {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Row(
                    Modifier.weight(1f).clickable(onClickLabel = stringResource(R.string.tune), onClick = onTune).heightIn(min = 64.dp).padding(start = 16.dp, top = 8.dp, bottom = 8.dp),
                    verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    Column(Modifier.weight(1f)) {
                        Text(stringResource(R.string.tuning_satellite, Format.frequency(item.frequency), item.polarity, item.symbolRate), style = MaterialTheme.typography.titleMedium.digits, maxLines = 1, overflow = TextOverflow.Ellipsis)
                        val names = item.services.joinToString { it.name.ifBlank { it.program.toString() } }
                        val text = listOf(names.ifEmpty { item.network }, item.type).filter { it.isNotBlank() }.joinToString(" · ")
                        Text(text.ifEmpty { stringResource(R.string.scan_found_only) }, style = MaterialTheme.typography.bodyMedium, color = quiet, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                    if (item.state == "checking") CircularProgressIndicator(Modifier.size(20.dp), strokeWidth = 2.dp)
                    else ScanLevel(item)
                }
                IconButton(onOpen, Modifier.size(56.dp), enabled = item.services.isNotEmpty() || more != null) {
                    if (item.services.isNotEmpty() || more != null) {
                        Symbol(if (open) R.drawable.ic_expand_less else R.drawable.ic_expand_more, stringResource(if (open) R.string.hide_services else R.string.show_services))
                    }
                }
            }
            pictures?.invoke()
            if (open) {
                Column(Modifier.padding(start = 8.dp, end = 8.dp, bottom = 12.dp), verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    val facts = listOfNotNull(
                        item.margin?.let { stringResource(R.string.strip_margin, Format.margin(it, item.rough)) },
                        item.rf?.let { "${Format.level(it, item.rough, 0)} dBm" },
                        item.rate.takeIf { it > 0 }?.let { Format.rate(it) },
                        item.network.takeIf { it.isNotBlank() },
                        item.tsid.takeIf { it > 0 }?.let { "TSID $it" },
                        item.tuner.takeIf { it.isNotBlank() },
                    )
                    if (facts.isNotEmpty()) Text(facts.joinToString(" · "), Modifier.padding(horizontal = 8.dp), style = MaterialTheme.typography.bodySmall.digits, color = quiet)
                    for (service in item.services) ServiceRow(service) { pid -> onWatch(service.program, pid) }
                    more?.invoke()
                }
            }
        }
    }
}

@Composable
private fun ScanLevel(item: ScanItem) {
    val snr = item.snr ?: return
    val spoken = stringResource(if (item.lock) R.string.signal_lock else R.string.signal_no_lock)
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Text("${Format.level(snr, item.rough)} dB", style = MaterialTheme.typography.titleMedium.digits, maxLines = 1)
        if (!item.lock) Symbol(R.drawable.ic_block, spoken, Modifier.size(16.dp), MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

/** A tap on the program or on one of its PIDs tunes to it and shows it. 0 stands for the whole program. */
@Composable
private fun ServiceRow(service: ScanService, onWatch: (Int) -> Unit) {
    val quiet = MaterialTheme.colorScheme.onSurfaceVariant
    val label = stringResource(R.string.scan_watch)
    Column(Modifier.fillMaxWidth()) {
        Row(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).clickable(onClickLabel = label) { onWatch(0) }.heightIn(min = 48.dp).padding(horizontal = 8.dp),
            verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Symbol(when (service.kind) { "tv" -> R.drawable.ic_tv; "radio" -> R.drawable.ic_radio; else -> R.drawable.ic_data_object }, null, Modifier.size(20.dp), quiet)
            Text(
                listOf(service.program.toString(), service.name).filter { it.isNotBlank() }.joinToString(" · "), Modifier.weight(1f),
                style = MaterialTheme.typography.bodyLarge, maxLines = 1, overflow = TextOverflow.Ellipsis,
            )
            if (service.scrambled) Symbol(R.drawable.ic_lock, stringResource(R.string.scrambled), Modifier.size(16.dp), quiet)
            Symbol(R.drawable.ic_play_arrow, null, Modifier.size(24.dp), MaterialTheme.colorScheme.primary)
        }
        for (pid in service.pids) {
            Row(
                Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).clickable(onClickLabel = label) { onWatch(pid.pid) }.heightIn(min = 48.dp).padding(start = 40.dp, end = 8.dp),
                verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Symbol(pidIcon(pid.kind), null, Modifier.size(18.dp), quiet)
                Text(listOf(pid.name, pid.language).filter { it.isNotBlank() }.joinToString(" · "), Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
                Text(pid.pid.toString(), style = MaterialTheme.typography.bodyMedium.digits, color = quiet)
            }
        }
    }
}
