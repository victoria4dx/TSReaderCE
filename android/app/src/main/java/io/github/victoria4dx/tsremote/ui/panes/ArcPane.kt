package io.github.victoria4dx.tsremote.ui.panes

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Checkbox
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilterChip
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.net.Arc
import io.github.victoria4dx.tsremote.net.ArcIgnored
import io.github.victoria4dx.tsremote.net.ArcInfo
import io.github.victoria4dx.tsremote.net.ArcPlace
import io.github.victoria4dx.tsremote.net.ArcSatellite
import io.github.victoria4dx.tsremote.net.ArcTuner
import io.github.victoria4dx.tsremote.net.ScanItem
import io.github.victoria4dx.tsremote.ui.Format
import io.github.victoria4dx.tsremote.ui.LocalDrafts
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.Thumbnails
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.arcKey
import io.github.victoria4dx.tsremote.ui.parts.ActionButton
import io.github.victoria4dx.tsremote.ui.parts.ButtonKind
import io.github.victoria4dx.tsremote.ui.parts.Hint
import io.github.victoria4dx.tsremote.ui.parts.Panel
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import io.github.victoria4dx.tsremote.ui.rememberDraft
import io.github.victoria4dx.tsremote.ui.theme.digits

/** Blindscan the Belt: what is to be scanned, how it goes on, and what was found satellite by satellite. */
@Composable
fun ArcPane(state: UiState, actions: RemoteActions, thumbnails: Thumbnails, modifier: Modifier = Modifier, padding: PaddingValues = PaddingValues(12.dp)) {
    val session = state.session
    if (session.status != null && !session.status.can.arc) {
        return Hint(R.drawable.ic_radar, stringResource(R.string.arc_not_possible), stringResource(R.string.arc_not_possible_hint), modifier)
    }
    DisposableEffect(actions) {
        actions.showsArc(true)
        onDispose { actions.showsArc(false) }
    }
    LoadMissing(state, session.arcInfo == null) { actions.loadArcInfo() }
    // It may have been changed on the PC since
    LaunchedEffect(session.attached, session.arc.active) { if (session.ready) actions.loadArcInfo() }
    var satellites by rememberDraft("arc.satellites") { false }
    var ignored by rememberDraft("arc.ignored") { false }
    var open by rememberDraft("arc.open") { -1 }
    val info = session.arcInfo
    LazyColumn(modifier.fillMaxSize(), LocalDrafts.current.list("arc"), padding, verticalArrangement = Arrangement.spacedBy(8.dp)) {
        item(key = "form") {
            when {
                session.arc.active -> ArcProgress(session.arc, session.mayMoveDish, actions)
                info == null -> Loading()
                else -> ArcForm(state, info, actions)
            }
        }
        if (info != null && !session.arc.active) {
            item(key = "places") {
                Folded(stringResource(R.string.arc_satellites), stringResource(R.string.arc_satellites_count, info.satellites.count { it.wanted }, info.satellites.size), satellites) { satellites = !satellites }
            }
            if (satellites) places(info, session.ready && session.mayMoveDish, actions)
            if (session.arcIgnored.isNotEmpty()) {
                item(key = "ignored") { Folded(stringResource(R.string.arc_ignored), session.arcIgnored.size.toString(), ignored) { ignored = !ignored } }
                if (ignored) items(session.arcIgnored) { IgnoredRow(it, session.mayMoveDish) { actions.dontIgnoreArc(it) } }
            }
        }
        session.arc.satellites.forEachIndexed { i, satellite ->
            item(key = "s$i") { SatelliteHead(satellite) }
            items(session.arcItems[i].orEmpty(), key = { "i${it.index}" }) { item ->
                ScanRow(
                    item, open == item.index, { open = if (open == item.index) -1 else item.index }, { program, pid -> actions.tuneToArc(item, program, pid) },
                    more = if (!session.mayMoveDish || session.arc.active) null else ({ TextButton({ actions.ignoreArc(item) }, Modifier.heightIn(min = 48.dp)) { Text(stringResource(R.string.arc_ignore)) } }),
                    pictures = if (item.pictures.none { it.state != "none" }) null else ({ Pictures(session.arc.run, item, thumbnails, actions) }),
                ) { actions.tuneToArc(item) }
            }
        }
    }
}

@Composable
private fun ArcProgress(arc: Arc, mayMove: Boolean, actions: RemoteActions) = Panel(stringResource(R.string.arc_title)) {
    LinearProgressIndicator({ arc.percent.coerceIn(0, 100) / 100f }, Modifier.fillMaxWidth())
    if (arc.message.isNotBlank()) Text(arc.message, style = MaterialTheme.typography.bodyMedium)
    if (arc.waiting > 0) Text(stringResource(R.string.arc_pictures, arc.waiting), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
    if (arc.moving && mayMove) ActionButton(stringResource(R.string.arc_there), actions::dishIsThere, Modifier.fillMaxWidth(), icon = R.drawable.ic_check, kind = ButtonKind.OUTLINED)
    ActionButton(stringResource(R.string.scan_stop), actions::stopArc, Modifier.fillMaxWidth(), icon = R.drawable.ic_stop, kind = ButtonKind.TONAL)
}

@Composable
private fun ArcForm(state: UiState, info: ArcInfo, actions: RemoteActions) = Panel(stringResource(R.string.arc_title)) {
    val session = state.session
    val quiet = MaterialTheme.colorScheme.onSurfaceVariant
    val single = info.tuners.size <= 1
    var from by rememberDraft("arc.from ${session.attached}") { Format.frequency(info.from) }
    var to by rememberDraft("arc.to ${session.attached}") { Format.frequency(info.to) }
    var polarity by rememberDraft("arc.polarity ${session.attached}") { info.polarity }
    var speed by rememberDraft("arc.speed ${session.attached}") { Format.decimal(info.speed) }
    var peak by rememberDraft("arc.peak ${session.attached}") { info.peak }
    val low = Format.parse(from)
    val high = Format.parse(to)
    val range = !single || low != null && high != null && low < high && low >= 100 && high <= 50_000
    val degrees = Format.parse(speed)?.takeIf { it in 0.1..20.0 }
    if (session.arc.message.isNotBlank()) Text(session.arc.message, style = MaterialTheme.typography.bodyMedium)
    if (single) {
        Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            NumberField(from, { from = it }, stringResource(R.string.scan_from), Modifier.weight(1f), !range, decimal = true)
            NumberField(to, { to = it }, stringResource(R.string.scan_to), Modifier.weight(1f), !range, decimal = true)
        }
        Segments(listOf("H", "V", "both"), polarity, { polarity = it }) {
            when (it) { "H" -> stringResource(R.string.polarity_h); "V" -> stringResource(R.string.polarity_v); else -> stringResource(R.string.polarity_both) }
        }
    } else {
        // Which tuner has which part is set up on the PC
        for (tuner in info.tuners) Text(tunerText(tuner), style = MaterialTheme.typography.bodyMedium, color = quiet)
    }
    NumberField(speed, { speed = it }, stringResource(R.string.arc_speed), Modifier.fillMaxWidth(), degrees == null, decimal = true)
    Row(
        Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).toggleable(peak, role = Role.Switch) { peak = it }.heightIn(min = 48.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Text(stringResource(R.string.arc_peak), Modifier.weight(1f), style = MaterialTheme.typography.bodyLarge)
        Switch(peak, null)
    }
    if (!session.mayMoveDish) Text(stringResource(R.string.dish_not_allowed) + ". " + stringResource(R.string.dish_not_allowed_hint), style = MaterialTheme.typography.bodyMedium, color = quiet)
    ActionButton(
        stringResource(R.string.arc_start), { actions.startArc(low.takeIf { single }, high.takeIf { single }, polarity.takeIf { single }, peak, degrees) }, Modifier.fillMaxWidth(), icon = R.drawable.ic_radar,
        enabled = session.ready && session.mayMoveDish && range && degrees != null && info.satellites.any { it.wanted && it.scanned(info) },
    )
}

private fun ArcPlace.scanned(info: ArcInfo) = info.tuners.indices.any { it !in skip && info.tuners[it].polarity != "none" }

@Composable
private fun tunerText(tuner: ArcTuner): String {
    val name = if (tuner.motor) stringResource(R.string.arc_tuner_motor, tuner.name) else tuner.name
    return if (tuner.polarity == "none") name
    else "$name: ${if (tuner.polarity == "both") stringResource(R.string.polarity_both) else tuner.polarity} · ${Format.frequency(tuner.from)} – ${Format.frequency(tuner.to)} MHz"
}

/** A headline with something below it that can be hidden. */
@Composable
private fun Folded(title: String, text: String, open: Boolean, onClick: () -> Unit) =
    ListRow(title, text, null, trailing = if (open) R.drawable.ic_expand_less else R.drawable.ic_expand_more, onClick = onClick)

private fun LazyListScope.places(info: ArcInfo, enabled: Boolean, actions: RemoteActions) {
    if (info.satellites.isEmpty()) {
        item(key = "nowhere") { Text(stringResource(R.string.arc_satellites_none), Modifier.padding(horizontal = 16.dp), style = MaterialTheme.typography.bodyMedium) }
        return
    }
    item(key = "all") {
        val all = info.satellites.all { it.wanted }
        Column {
            Place(stringResource(R.string.arc_all), null, all, enabled) { actions.setArcPlaces(info.satellites.map { it.copy(wanted = !all) }) }
            if (info.tuners.size > 1) {
                Text(stringResource(R.string.arc_tuners_hint), Modifier.padding(horizontal = 16.dp), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
    }
    items(info.satellites, key = { "p${it.orbital} ${it.west}" }) { place ->
        Column {
            Place(Format.orbital(place.orbital, place.west), place.name, place.wanted, enabled) { actions.setArcPlaces(listOf(place.copy(wanted = !place.wanted))) }
            if (info.tuners.size > 1 && place.wanted) TunerChips(info, place, enabled, actions)
        }
    }
}

@Composable
private fun Place(title: String, name: String?, on: Boolean, enabled: Boolean, onChange: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).toggleable(on, enabled, Role.Checkbox) { onChange() }.heightIn(min = 48.dp).padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Checkbox(on, null, enabled = enabled)
        Text(title, style = MaterialTheme.typography.titleMedium.digits, maxLines = 1)
        if (name != null) Text(name, Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** Which of the tuners scan this satellite. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun TunerChips(info: ArcInfo, place: ArcPlace, enabled: Boolean, actions: RemoteActions) {
    Column(Modifier.padding(start = 48.dp, end = 8.dp)) {
        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            info.tuners.forEachIndexed { i, tuner ->
                if (tuner.polarity == "none") return@forEachIndexed
                val on = i !in place.skip
                FilterChip(
                    on, { actions.setArcPlaces(listOf(place.copy(skip = if (on) place.skip + i else place.skip - i))) },
                    { Text(tuner.name, maxLines = 1, overflow = TextOverflow.Ellipsis) }, Modifier.heightIn(min = 48.dp), enabled,
                )
            }
        }
        if (!place.scanned(info)) Text(stringResource(R.string.arc_nobody), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.error)
    }
}

@Composable
private fun IgnoredRow(one: ArcIgnored, enabled: Boolean, onRemove: () -> Unit) {
    Row(Modifier.fillMaxWidth().padding(start = 16.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Text(stringResource(R.string.tuning_satellite, Format.frequency(one.frequency), one.polarity, one.symbolRate), style = MaterialTheme.typography.bodyLarge.digits, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Text(
                listOf(Format.orbital(one.orbital, one.west), one.name).filter { it.isNotBlank() }.joinToString(" · "),
                style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis,
            )
        }
        IconButton(onRemove, Modifier.size(56.dp), enabled) { Symbol(R.drawable.ic_close, stringResource(R.string.arc_unignore)) }
    }
}

@Composable
private fun SatelliteHead(satellite: ArcSatellite) {
    val quiet = MaterialTheme.colorScheme.onSurfaceVariant
    Column(Modifier.fillMaxWidth().padding(start = 4.dp, end = 4.dp, top = 12.dp, bottom = 2.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Text(Format.orbital(satellite.orbital, satellite.west), Modifier.semantics { heading() }, style = MaterialTheme.typography.titleLarge.digits, maxLines = 1)
            Text(satellite.name, Modifier.weight(1f), style = MaterialTheme.typography.titleMedium, color = quiet, maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (satellite.state == "running") CircularProgressIndicator(Modifier.size(20.dp), strokeWidth = 2.dp)
        }
        val facts = listOfNotNull(
            when (satellite.state) {
                "waiting" -> stringResource(R.string.arc_wait)
                "running" -> stringResource(R.string.arc_running)
                "stopped" -> stringResource(R.string.arc_partly)
                else -> null
            },
            if (satellite.state == "waiting" || satellite.state == "failed") null else pluralStringResource(R.plurals.transponders, satellite.count, satellite.count),
            satellite.ignored.takeIf { it > 0 }?.let { stringResource(R.string.arc_left_out, it) },
            satellite.peak.takeIf { it.isNotBlank() },
        )
        if (facts.isNotEmpty()) Text(facts.joinToString(" · "), style = MaterialTheme.typography.bodyMedium, color = quiet)
        if (satellite.error.isNotBlank()) Text(satellite.error, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.error)
    }
}

/** One picture of every program that isn't scrambled. A tap shows the program. */
@Composable
private fun Pictures(run: Int, item: ScanItem, thumbnails: Thumbnails, actions: RemoteActions) {
    val watch = stringResource(R.string.scan_watch)
    LazyRow(contentPadding = PaddingValues(start = 12.dp, end = 12.dp, bottom = 12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        items(item.pictures.indices.filter { item.pictures[it].state != "none" }) { i ->
            val picture = item.pictures[i]
            val bitmap = thumbnails.arc[arcKey(run, item, i)]
            LaunchedEffect(run, item.grab, i, picture.state, bitmap == null) { if (picture.state == "there" && bitmap == null) actions.wantArcPicture(item, i) }
            Column(Modifier.width(160.dp).clip(RoundedCornerShape(10.dp)).clickable(onClickLabel = watch) { actions.tuneToArc(item, picture.program, picture.pid) }) {
                Box(Modifier.fillMaxWidth().aspectRatio(16f / 9f).clip(RoundedCornerShape(10.dp)).background(MaterialTheme.colorScheme.surfaceContainerHighest), Alignment.Center) {
                    if (bitmap != null) Image(bitmap, null, Modifier.fillMaxSize()) else CircularProgressIndicator(Modifier.size(20.dp), strokeWidth = 2.dp)
                }
                Text(picture.name.ifBlank { picture.program.toString() }, Modifier.padding(4.dp), style = MaterialTheme.typography.labelLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
    }
}
