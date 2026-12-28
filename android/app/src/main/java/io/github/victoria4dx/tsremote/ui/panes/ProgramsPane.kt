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
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.net.Event
import io.github.victoria4dx.tsremote.net.Pid
import io.github.victoria4dx.tsremote.net.Program
import io.github.victoria4dx.tsremote.session.LinkState
import io.github.victoria4dx.tsremote.ui.Format
import io.github.victoria4dx.tsremote.ui.LocalDrafts
import io.github.victoria4dx.tsremote.ui.Page
import io.github.victoria4dx.tsremote.ui.PageKind
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.Thumbnails
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.parts.ActionButton
import io.github.victoria4dx.tsremote.ui.parts.ButtonKind
import io.github.victoria4dx.tsremote.ui.parts.Hint
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import io.github.victoria4dx.tsremote.ui.rememberDraft
import io.github.victoria4dx.tsremote.ui.theme.digits
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle
import kotlinx.coroutines.delay

/** From this many programs on there is a field to search in them. */
private const val SEARCH_FROM = 8

/** The programs of the multiplex, each with its PIDs. */
@Composable
fun ProgramsPane(
    state: UiState,
    actions: RemoteActions,
    thumbnails: Thumbnails,
    modifier: Modifier = Modifier,
    padding: PaddingValues = PaddingValues(12.dp),
) {
    val session = state.session
    DisposableEffect(actions) {
        actions.showsPrograms(true)
        onDispose { actions.showsPrograms(false) }
    }
    if (session.attached == 0 || session.programs.isEmpty()) {
        Box(modifier.fillMaxSize(), Alignment.Center) { NoPrograms(state, actions) }
        return
    }
    var search by rememberDraft("programs.search ${session.attached}") { "" }
    // The selected program is open from the beginning; 0 closes all
    var open by rememberDraft("programs.open ${session.attached}") { -1 }
    val selected = session.status?.program ?: 0
    val opened = if (open == -1) selected else open
    val shown = remember(session.programs, search) {
        val text = search.trim()
        if (text.isEmpty()) session.programs
        else session.programs.filter { p -> p.name.contains(text, true) || p.provider.contains(text, true) || p.program.toString().startsWith(text) }
    }
    LazyColumn(modifier.fillMaxSize(), LocalDrafts.current.list("programs ${session.attached}"), padding, verticalArrangement = Arrangement.spacedBy(8.dp)) {
        if (session.programs.size >= SEARCH_FROM) {
            item(key = "search") {
                OutlinedTextField(
                    search, { search = it }, Modifier.fillMaxWidth(),
                    placeholder = { Text(stringResource(R.string.programs_search)) },
                    leadingIcon = { Symbol(R.drawable.ic_search) },
                    trailingIcon = {
                        if (search.isNotEmpty()) IconButton({ search = "" }) { Symbol(R.drawable.ic_close, stringResource(R.string.clear)) }
                    },
                    singleLine = true, shape = RoundedCornerShape(16.dp),
                    keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                )
            }
        }
        items(shown, key = { it.program }) { program ->
            ProgramRow(
                program, thumbnails.pictures[program.program], session.tuned,
                selected = program.program == selected, selectedPid = session.status?.pid ?: 0, open = program.program == opened,
                onOpen = { open = if (opened == program.program) 0 else program.program }, actions = actions, keys = session.status?.can?.keys == true,
            )
        }
        if (shown.isEmpty()) item { Hint(R.drawable.ic_search, stringResource(R.string.programs_none_found)) }
    }
}

@Composable
private fun NoPrograms(state: UiState, actions: RemoteActions) {
    val session = state.session
    when {
        session.attached == 0 -> NoInstance(state, actions)
        session.status?.lock == false -> Hint(R.drawable.ic_block, stringResource(R.string.programs_no_lock), stringResource(R.string.programs_no_lock_hint))
        else -> Hint(R.drawable.ic_list, stringResource(R.string.programs_loading), stringResource(R.string.programs_loading_hint))
    }
}

/** No TSReader is chosen: leads to the profiles. */
@Composable
fun NoInstance(state: UiState, actions: RemoteActions, modifier: Modifier = Modifier) {
    val link = state.session.link
    when {
        state.session.online -> Hint(R.drawable.ic_satellite_alt, stringResource(R.string.no_instance), stringResource(R.string.no_instance_hint), modifier) {
            ActionButton(stringResource(R.string.choose_profile), { actions.openPage(Page(PageKind.PROFILES)) }, icon = R.drawable.ic_satellite_alt)
        }
        link == LinkState.Refused -> Hint(R.drawable.ic_key, stringResource(R.string.link_refused), stringResource(R.string.refused_hint), modifier) {
            ActionButton(stringResource(R.string.pair_again), { actions.openPage(Page(PageKind.PAIR)) }, icon = R.drawable.ic_link)
        }
        link is LinkState.Connecting && link.problem == null -> Loading()
        else -> Hint(R.drawable.ic_cloud_off, stringResource(R.string.offline), stringResource(R.string.offline_hint), modifier) {
            ActionButton(stringResource(R.string.try_now), actions::retryNow, icon = R.drawable.ic_refresh)
        }
    }
}

@Composable
private fun ProgramRow(
    program: Program, picture: ImageBitmap?, tuned: Any?, selected: Boolean, selectedPid: Int, open: Boolean, onOpen: () -> Unit, actions: RemoteActions, keys: Boolean,
) {
    val colors = MaterialTheme.colorScheme
    // The list often comes before it is known which PIDs a program has
    val current by rememberUpdatedState(program)
    LaunchedEffect(program.program, program.videoPid?.pid, program.scrambled, tuned) {
        while (true) {
            // Asked often, but only sent when it is time for another picture or when there was none
            actions.wantThumbnail(current)
            delay(2_000)
        }
    }
    Surface(
        Modifier.fillMaxWidth(), shape = RoundedCornerShape(16.dp),
        color = if (selected) colors.secondaryContainer else colors.surfaceContainerLow,
        contentColor = if (selected) colors.onSecondaryContainer else colors.onSurface,
    ) {
        Column {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Row(
                    Modifier.weight(1f)
                        .selectable(selected && selectedPid == 0, role = Role.RadioButton) { actions.select(program) }
                        .heightIn(min = 72.dp).padding(start = 10.dp, top = 8.dp, bottom = 8.dp),
                    verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    Thumbnail(program, picture)
                    ProgramText(program, Modifier.weight(1f))
                }
                val text = stringResource(if (open) R.string.hide_pids else R.string.show_pids, program.name)
                IconButton(onOpen, Modifier.size(56.dp)) {
                    Symbol(if (open) R.drawable.ic_expand_less else R.drawable.ic_expand_more, text)
                }
            }
            if (open) {
                Pids(program, selected, selectedPid, actions)
                ProgramButtons(program, actions, keys)
            }
        }
    }
}

@Composable
private fun Thumbnail(program: Program, picture: ImageBitmap?) {
    val icon = when {
        program.scrambled -> R.drawable.ic_lock
        program.videoPid != null -> R.drawable.ic_tv
        program.hasAudio -> R.drawable.ic_radio
        else -> R.drawable.ic_data_object
    }
    Box(
        Modifier.size(96.dp, 54.dp).clip(RoundedCornerShape(8.dp)).background(MaterialTheme.colorScheme.surfaceContainerHighest),
        Alignment.Center,
    ) {
        if (picture != null) Image(picture, null, Modifier.fillMaxSize(), contentScale = ContentScale.Fit)
        else Symbol(icon, null, Modifier.size(24.dp), MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

@Composable
private fun ProgramText(program: Program, modifier: Modifier) {
    val quiet = MaterialTheme.colorScheme.onSurfaceVariant
    Column(modifier, verticalArrangement = Arrangement.spacedBy(2.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(
                program.name.ifBlank { stringResource(R.string.program_number, program.program) }, Modifier.weight(1f, fill = false),
                style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis,
            )
            if (program.scrambled) Symbol(R.drawable.ic_lock, stringResource(R.string.scrambled), Modifier.size(16.dp), quiet)
        }
        val now = program.now
        if (now != null) {
            Text(now.title, style = MaterialTheme.typography.bodyMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
            val part = progress(now)
            if (part != null) LinearProgressIndicator({ part }, Modifier.fillMaxWidth(), drawStopIndicator = {}, gapSize = 0.dp)
        }
        val details = listOfNotNull(
            program.program.toString(),
            program.provider.takeIf { it.isNotBlank() && now == null },
            program.rate?.let { Format.rate(it) },
            program.next?.let { stringResource(R.string.next_program, clock(it.start), it.title) },
        )
        Text(details.joinToString(" · "), style = MaterialTheme.typography.bodySmall.digits, color = quiet, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** How much of the event has gone, null when the times don't fit the clock of the phone. */
@Composable
fun progress(event: Event): Float? {
    if (event.duration <= 0) return null
    val now = LocalClock.current() / 1000
    return ((now - event.start).toFloat() / event.duration).takeIf { it in 0f..1f }
}

private val time = DateTimeFormatter.ofLocalizedTime(FormatStyle.SHORT)

fun clock(seconds: Long): String = Instant.ofEpochSecond(seconds).atZone(ZoneId.systemDefault()).format(time)

@Composable
private fun Pids(program: Program, selected: Boolean, selectedPid: Int, actions: RemoteActions) {
    Column(Modifier.padding(horizontal = 8.dp)) {
        for (pid in program.pids) PidRow(pid, selected && pid.pid == selectedPid) { actions.select(program, pid.pid) }
        Text(
            stringResource(R.string.pmt_and_pcr, Format.pid(program.pmtPid), Format.pid(program.pcrPid)),
            Modifier.padding(horizontal = 12.dp, vertical = 6.dp),
            style = MaterialTheme.typography.bodySmall.digits, color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

fun pidIcon(kind: String): Int = when (kind) {
    "video" -> R.drawable.ic_videocam
    "audio" -> R.drawable.ic_music_note
    else -> R.drawable.ic_data_object
}

@Composable
private fun PidRow(pid: Pid, selected: Boolean, onClick: () -> Unit) {
    val colors = MaterialTheme.colorScheme
    Row(
        Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp))
            .background(if (selected) colors.primaryContainer else androidx.compose.ui.graphics.Color.Transparent)
            .selectable(selected, role = Role.RadioButton, onClick = onClick)
            .heightIn(min = 52.dp).padding(horizontal = 12.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Symbol(pidIcon(pid.kind), null, Modifier.size(20.dp), if (selected) colors.onPrimaryContainer else colors.onSurfaceVariant)
        Column(Modifier.weight(1f)) {
            Text(
                listOf(pid.name, pid.language).filter { it.isNotBlank() }.joinToString(" · "),
                style = MaterialTheme.typography.bodyLarge, maxLines = 1, overflow = TextOverflow.Ellipsis,
            )
            Text(
                listOf(Format.pid(pid.pid), pid.detail).filter { it.isNotBlank() }.joinToString(" · "),
                style = MaterialTheme.typography.bodySmall.digits, color = colors.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis,
            )
        }
        if (pid.scrambled) Symbol(R.drawable.ic_lock, stringResource(R.string.scrambled), Modifier.size(16.dp), colors.onSurfaceVariant)
        pid.rate?.let { Text(Format.rate(it), style = MaterialTheme.typography.bodyMedium.digits, maxLines = 1) }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ProgramButtons(program: Program, actions: RemoteActions, keys: Boolean) {
    FlowRow(
        Modifier.padding(start = 12.dp, end = 12.dp, bottom = 10.dp), horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        ActionButton(stringResource(R.string.record_program), { actions.record("program", program.program) }, icon = R.drawable.ic_fiber_manual_record, kind = ButtonKind.TONAL, minHeight = 48.dp)
        if (keys && (program.key || program.scrambled || program.pids.any { it.scrambled })) {
            ActionButton(stringResource(if (program.key) R.string.key_change else R.string.key_enter), { actions.askKey(program) }, icon = R.drawable.ic_key, kind = ButtonKind.TONAL, minHeight = 48.dp)
        }
        TextButton({ actions.openPage(Page(PageKind.GUIDE, program.program)) }, Modifier.heightIn(min = 48.dp)) {
            Symbol(R.drawable.ic_event_note, null, Modifier.size(20.dp))
            Text(stringResource(R.string.guide), Modifier.padding(start = 8.dp))
        }
    }
}
