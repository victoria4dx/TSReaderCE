package io.github.victoria4dx.tsremote.ui.panes

import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.isOutOfBounds
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.LocalWindowInfo
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.disabled
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.net.LastPosition
import io.github.victoria4dx.tsremote.net.inOrder
import io.github.victoria4dx.tsremote.session.Direction
import io.github.victoria4dx.tsremote.ui.Format
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.parts.ActionButton
import io.github.victoria4dx.tsremote.ui.parts.ButtonKind
import io.github.victoria4dx.tsremote.ui.parts.Hint
import io.github.victoria4dx.tsremote.ui.parts.LockState
import io.github.victoria4dx.tsremote.ui.parts.Panel
import io.github.victoria4dx.tsremote.ui.parts.SnrGraph
import io.github.victoria4dx.tsremote.ui.parts.SnrNumber
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import io.github.victoria4dx.tsremote.ui.parts.shownStatus
import io.github.victoria4dx.tsremote.ui.rememberDraft

/** Moving the dish. The level stays in view, because that is what the hands wait for. */
@Composable
fun DishPane(
    state: UiState,
    actions: RemoteActions,
    onAlign: () -> Unit,
    modifier: Modifier = Modifier,
    padding: PaddingValues = PaddingValues(12.dp),
    showLevel: Boolean = true,
) {
    if (state.session.attached == 0) return Column(modifier.fillMaxSize(), Arrangement.Center) { NoInstance(state, actions) }
    Column(
        modifier.fillMaxSize().imePadding().verticalScroll(rememberScrollState()).padding(padding),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        if (state.session.canMoveDish) {
            if (showLevel) LevelPanel(state, onAlign)
            DishCard(state, actions)
        } else {
            DishNotPossible(state, actions)
        }
    }
}

@Composable
fun DishNotPossible(state: UiState, actions: RemoteActions) {
    val byPc = state.session.status?.can?.positioner == true
    Hint(
        R.drawable.ic_satellite_alt,
        stringResource(if (byPc) R.string.dish_not_allowed else R.string.dish_not_possible),
        stringResource(if (byPc) R.string.dish_not_allowed_hint else R.string.dish_not_possible_hint),
    ) {
        // Stopping is allowed for everybody
        if (byPc) StopButton(actions, Modifier.fillMaxWidth())
    }
}

@Composable
private fun LevelPanel(state: UiState, onAlign: () -> Unit) {
    val status = state.session.shownStatus
    Panel(null) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                SnrNumber(status, MaterialTheme.typography.displaySmall)
                LockState(status)
            }
            TextButton(onAlign, Modifier.heightIn(min = 48.dp)) {
                Symbol(R.drawable.ic_center_focus_strong, null, Modifier.size(20.dp))
                Text(stringResource(R.string.align), Modifier.padding(start = 8.dp))
            }
        }
        SnrGraph(state.session.history, status?.minSnr, Modifier.fillMaxWidth().height(96.dp), seconds = 60, legend = false)
    }
}

/** All controls of the positioner. */
@Composable
fun DishCard(state: UiState, actions: RemoteActions, modifier: Modifier = Modifier, title: String? = null) {
    val info = state.session.positioner
    val enabled = state.session.ready
    Panel(title, modifier) {
        lastText(info?.last)?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant) }
        MoveButtons(state, actions, enabled)
        HorizontalDivider()
        GoToPosition(state, actions, info?.maxPosition ?: 255, enabled)
        HorizontalDivider()
        GoToOrbital(state, actions, enabled)
        HorizontalDivider()
        DishSetup(actions, info?.maxPosition ?: 255, info?.last, enabled)
    }
}

@Composable
private fun lastText(last: LastPosition?): String? = when {
    last == null -> null
    last.kind == "position" && last.position != null -> stringResource(R.string.dish_last_position, last.position)
    last.kind == "usals" && last.orbital != null -> stringResource(R.string.dish_last_orbital, Format.orbital(last.orbital, last.west))
    else -> null
}

/** Hold to move, tap the small ones for single steps, stop in any case. Also used by the alignment screen. */
@Composable
fun MoveButtons(state: UiState, actions: RemoteActions, enabled: Boolean, height: Dp = 96.dp) {
    var steps by rememberDraft("dish.steps") { 1 }
    ReleaseWhenLeft(actions)
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        HoldButton(Direction.WEST, state.moving, enabled, actions, Modifier.weight(1f).heightIn(min = height))
        HoldButton(Direction.EAST, state.moving, enabled, actions, Modifier.weight(1f).heightIn(min = height))
    }
    StopButton(actions, Modifier.fillMaxWidth())
    Labeled(stringResource(R.string.dish_steps)) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            StepButton(Direction.WEST, steps, enabled, actions)
            Segments(listOf(1, 2, 5, 10, 20), steps, { steps = it }, Modifier.weight(1f)) { it.toString() }
            StepButton(Direction.EAST, steps, enabled, actions)
        }
    }
}

/** The dish stops when this part of the screen goes away, when the app loses the window, and when it goes to sleep. */
@Composable
private fun ReleaseWhenLeft(actions: RemoteActions) {
    val current by rememberUpdatedState(actions)
    val focused = LocalWindowInfo.current.isWindowFocused
    LaunchedEffect(focused) { if (!focused) current.releaseDish() }
    LifecycleEventEffect(Lifecycle.Event.ON_PAUSE) { current.releaseDish() }
    DisposableEffect(Unit) { onDispose { current.releaseDish() } }
}

@Composable
fun StopButton(actions: RemoteActions, modifier: Modifier = Modifier) {
    ActionButton(
        stringResource(R.string.dish_stop), actions::stopDish, modifier, icon = R.drawable.ic_stop_circle, minHeight = 56.dp,
        colors = ButtonDefaults.buttonColors(MaterialTheme.colorScheme.errorContainer, MaterialTheme.colorScheme.onErrorContainer),
    )
}

@Composable
private fun HoldButton(direction: Direction, moving: Direction?, enabled: Boolean, actions: RemoteActions, modifier: Modifier) {
    val colors = MaterialTheme.colorScheme
    val current by rememberUpdatedState(actions)
    val haptics = LocalHapticFeedback.current
    val east = direction == Direction.EAST
    val active = moving == direction
    val name = stringResource(if (east) R.string.east else R.string.west)
    val spoken = stringResource(if (east) R.string.move_east else R.string.move_west)
    val step = stringResource(R.string.one_step)
    val movingText = stringResource(R.string.moving)
    Column(
        modifier
            .clip(RoundedCornerShape(24.dp))
            .background(if (active) colors.primary else colors.primaryContainer.copy(alpha = if (enabled) 1f else 0.4f))
            .pointerInput(enabled) {
                if (!enabled) return@pointerInput
                awaitEachGesture {
                    awaitFirstDown(requireUnconsumed = false).consume()
                    haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                    current.holdDish(direction)
                    try {
                        // A finger that slips off the button counts as let go
                        while (true) {
                            val event = awaitPointerEvent()
                            if (event.changes.none { it.pressed && !it.isOutOfBounds(size, extendedTouchPadding) }) break
                            event.changes.forEach { it.consume() }
                        }
                    } finally {
                        current.releaseDish()
                    }
                }
            }
            // Holding isn't possible with a screen reader: there the button makes one step
            .clearAndSetSemantics {
                role = Role.Button
                contentDescription = spoken
                if (active) stateDescription = movingText
                if (!enabled) disabled()
                onClick(step) { if (enabled) current.stepDish(direction, 1); enabled }
            }
            .padding(12.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center,
    ) {
        val on = if (active) colors.onPrimary else colors.onPrimaryContainer
        Symbol(if (east) R.drawable.ic_keyboard_double_arrow_right else R.drawable.ic_keyboard_double_arrow_left, null, Modifier.size(40.dp), on)
        Text(name, color = on, style = MaterialTheme.typography.titleLarge)
        Text(if (active) movingText else stringResource(R.string.hold_to_move), color = on, style = MaterialTheme.typography.bodySmall, textAlign = TextAlign.Center)
    }
}

@Composable
private fun StepButton(direction: Direction, steps: Int, enabled: Boolean, actions: RemoteActions) {
    val east = direction == Direction.EAST
    FilledTonalIconButton({ actions.stepDish(direction, steps) }, Modifier.size(56.dp), enabled) {
        Symbol(
            if (east) R.drawable.ic_chevron_right else R.drawable.ic_chevron_left,
            pluralStringResource(if (east) R.plurals.steps_east else R.plurals.steps_west, steps, steps), Modifier.size(28.dp),
        )
    }
}

@Composable
private fun GoToPosition(state: UiState, actions: RemoteActions, max: Int, enabled: Boolean) {
    var text by rememberDraft("dish.position") { "" }
    val position = text.toIntOrNull()?.takeIf { it in 0..max }
    Labeled(stringResource(R.string.dish_position)) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            NumberField(text, { text = it.take(3) }, stringResource(R.string.dish_position_range, max), Modifier.weight(1f), text.isNotEmpty() && position == null)
            ActionButton(stringResource(R.string.go), { actions.goToPosition(position!!) }, enabled = enabled && position != null, minHeight = 56.dp)
        }
        if (state.session.status?.can?.positions == true) StoredSatellites(state, actions, text, position, enabled) { text = it }
    }
}

/** The satellites with the positions the motor has stored for them. Choosing one only fills in its number: the dish moves after a tap on "Go". */
@Composable
private fun StoredSatellites(state: UiState, actions: RemoteActions, text: String, position: Int?, enabled: Boolean, onText: (String) -> Unit) {
    var list by rememberDraft("dish.stored") { false }
    var chosen by rememberDraft("dish.satellite ${state.session.attached}") { -1 }
    val satellites = state.session.satellites
    val satellite = satellites?.firstOrNull { it.index == chosen }
    LoadMissing(state, (list || chosen != -1) && satellites == null) { actions.loadSatellites() }
    LaunchedEffect(list) { if (list) actions.loadSatellites() }
    if (satellite != null) {
        val name = "${Format.orbital(satellite.orbital, satellite.west)} ${satellite.name}"
        Text(name, style = MaterialTheme.typography.titleMedium)
        when {
            position != null && position != satellite.position ->
                ActionButton(stringResource(R.string.dish_assign, position), { actions.assignPosition(satellite, position) }, Modifier.fillMaxWidth(), R.drawable.ic_save, enabled, ButtonKind.TONAL)
            text.isEmpty() && satellite.position != null ->
                ActionButton(stringResource(R.string.dish_unassign, satellite.position), { actions.assignPosition(satellite, null) }, Modifier.fillMaxWidth(), R.drawable.ic_delete, enabled, ButtonKind.OUTLINED)
            satellite.position == null -> Text(stringResource(R.string.dish_assign_hint), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
    TextButton({ list = !list }, Modifier.heightIn(min = 48.dp)) {
        Symbol(if (list) R.drawable.ic_expand_less else R.drawable.ic_expand_more)
        Text(stringResource(R.string.dish_choose_satellite), Modifier.padding(start = 8.dp))
    }
    if (!list) return
    if (satellites == null) return Loading()
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        // Those with a position first: they are what one looks for
        for (s in satellites.inOrder().sortedBy { it.position == null }) {
            ListRow(s.name, listOfNotNull(Format.orbital(s.orbital, s.west), s.position?.let { stringResource(R.string.dish_position_number, it) }).joinToString(" · "), null) {
                chosen = s.index
                onText(s.position?.toString().orEmpty())
                list = false
            }
        }
    }
}

@Composable
private fun GoToOrbital(state: UiState, actions: RemoteActions, enabled: Boolean) {
    val info = state.session.positioner
    var text by rememberDraft("dish.orbital") { "" }
    var west by rememberDraft("dish.west") { true }
    var list by rememberDraft("dish.list") { false }
    val degrees = Format.parse(text)?.takeIf { it in 0.0..180.0 }
    Labeled(stringResource(R.string.dish_orbital)) {
        if (info != null && info.latitude == null) {
            Text(stringResource(R.string.dish_no_location), style = MaterialTheme.typography.bodyMedium)
            return@Labeled
        }
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            NumberField(text, { text = it }, stringResource(R.string.degrees), Modifier.weight(1f), text.isNotEmpty() && degrees == null, decimal = true)
            Segments(listOf(true, false), west, { west = it }, Modifier.weight(1f)) { stringResource(if (it) R.string.west_short else R.string.east_short) }
            ActionButton(stringResource(R.string.go), { actions.goToOrbital(degrees!!, west) }, enabled = enabled && degrees != null, minHeight = 56.dp)
        }
        LoadMissing(state, list && state.session.satellites == null) { actions.loadSatellites() }
        TextButton({ list = !list }, Modifier.heightIn(min = 48.dp)) {
            Symbol(if (list) R.drawable.ic_expand_less else R.drawable.ic_expand_more)
            Text(stringResource(R.string.dish_from_list), Modifier.padding(start = 8.dp))
        }
        if (list) {
            val satellites = state.session.satellites
            if (satellites == null) Loading()
            // Fills the fields above: the dish moves only after a second tap on "Go"
            else Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                for (s in satellites.inOrder()) {
                    ListRow(s.name, Format.orbital(s.orbital, s.west), null) {
                        text = Format.decimal(s.orbital)
                        west = s.west
                        list = false
                    }
                }
            }
        }
    }
}

/** What can spoil the positions of the dish: folded away, and every step asks again. */
@Composable
private fun DishSetup(actions: RemoteActions, max: Int, last: LastPosition?, enabled: Boolean) {
    var open by rememberDraft("dish.setup") { false }
    TextButton({ open = !open }, Modifier.fillMaxWidth().heightIn(min = 48.dp)) {
        Symbol(R.drawable.ic_settings, null, Modifier.size(20.dp))
        Text(stringResource(R.string.dish_setup), Modifier.weight(1f).padding(start = 8.dp))
        Symbol(if (open) R.drawable.ic_expand_less else R.drawable.ic_expand_more, stringResource(if (open) R.string.close else R.string.open))
    }
    if (!open) return
    var text by rememberDraft("dish.store") { last?.position?.toString().orEmpty() }
    val position = text.toIntOrNull()?.takeIf { it in 1..max }
    Labeled(stringResource(R.string.dish_store)) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            NumberField(text, { text = it.take(3) }, stringResource(R.string.dish_position), Modifier.weight(1f), text.isNotEmpty() && position == null)
            ActionButton(stringResource(R.string.store), { actions.storePosition(position!!) }, icon = R.drawable.ic_save, enabled = enabled && position != null, kind = ButtonKind.TONAL, minHeight = 56.dp)
        }
    }
    Labeled(stringResource(R.string.dish_limits)) {
        Text(stringResource(R.string.dish_limits_hint), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            for ((limit, name) in listOf("west" to R.string.west, "east" to R.string.east, "off" to R.string.limits_off)) {
                ActionButton(stringResource(name), { actions.setLimit(limit) }, Modifier.weight(1f), enabled = enabled, kind = ButtonKind.OUTLINED)
            }
        }
    }
}
