package io.github.victoria4dx.tsremote.ui.parts

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.IconButton
import androidx.compose.material3.IconButtonDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.live.LivePhase
import io.github.victoria4dx.tsremote.live.LiveProblem
import io.github.victoria4dx.tsremote.live.LiveState
import io.github.victoria4dx.tsremote.live.Quality
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.liveName
import kotlinx.coroutines.delay

/** The surface the player draws on. The activity provides it. */
val LocalVideoSurface = staticCompositionLocalOf<@Composable (Modifier) -> Unit> { { Box(it) } }

/** Starts picture-in-picture, null where the device doesn't have it. */
val LocalPictureInPicture = staticCompositionLocalOf<(() -> Unit)?> { null }

@Composable
fun qualityText(quality: Quality): String = stringResource(
    when (quality) {
        Quality.ORIGINAL -> R.string.quality_original
        Quality.P1080 -> R.string.quality_1080
        Quality.P720 -> R.string.quality_720
        Quality.P480 -> R.string.quality_480
        Quality.P360 -> R.string.quality_360
        Quality.AUDIO -> R.string.quality_audio
    },
)

/** The picture alone, in its own shape, black around it. [video] is the surface: it moves between the layouts. */
@Composable
fun Picture(live: LiveState, modifier: Modifier = Modifier, video: @Composable (Modifier) -> Unit) {
    BoxWithConstraints(modifier.background(Color.Black), Alignment.Center) {
        val widerThanPicture = maxWidth > maxHeight * live.aspect
        if (live.hasPicture) video(Modifier.aspectRatio(live.aspect, matchHeightConstraintsFirst = widerThanPicture))
    }
}

/** The live picture with everything one needs while watching. */
@Composable
fun LiveBox(state: UiState, actions: RemoteActions, video: @Composable (Modifier) -> Unit, modifier: Modifier = Modifier) {
    val live = state.live
    var touched by remember { mutableIntStateOf(0) }
    var controls by remember { mutableStateOf(true) }
    var menu by remember { mutableStateOf(false) }
    // The controls go away by themselves, but not under an open menu
    LaunchedEffect(touched, live.phase, menu) {
        if (live.phase == LivePhase.PLAYING && !menu) {
            delay(4_000)
            controls = false
        } else {
            controls = true
        }
    }
    val label = stringResource(if (controls) R.string.video_hide_controls else R.string.video_show_controls)
    Box(
        modifier.background(Color.Black).clickable(
            interactionSource = remember { MutableInteractionSource() }, indication = null, onClickLabel = label,
        ) { controls = !controls; touched++ },
        Alignment.Center,
    ) {
        Picture(live, Modifier.fillMaxSize(), video)
        when (live.phase) {
            LivePhase.OFF -> StartLive(state, actions)
            LivePhase.FAILED -> LiveFailed(live, actions)
            LivePhase.CONNECTING, LivePhase.WAITING -> {
                // The last picture stays; without this the text can't be read on it
                if (live.hasPicture) Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha = 0.65f)))
                LiveWaiting(live, state, actions)
            }
            LivePhase.PLAYING -> if (!live.hasPicture) SoundOnly(state.liveName)
        }
        if (live.running) {
            AnimatedVisibility(controls, Modifier.fillMaxSize(), enter = fadeIn(), exit = fadeOut()) {
                LiveControls(state, actions, onUse = { touched++; controls = true }, onMenu = { menu = it })
            }
        }
    }
}

@Composable
private fun BoxScope.StartLive(state: UiState, actions: RemoteActions) {
    val possible = state.session.attached != 0 && state.session.status?.can?.video == true
    Column(
        Modifier.align(Alignment.Center).padding(16.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        if (possible) {
            Button(actions::startLive, Modifier.heightIn(min = 56.dp)) {
                Symbol(R.drawable.ic_play_arrow, null)
                Text(stringResource(R.string.live_start), Modifier.padding(start = 8.dp))
            }
        } else {
            Symbol(R.drawable.ic_live_tv, null, Modifier.size(40.dp), Color.White.copy(alpha = 0.6f))
            Text(
                stringResource(if (state.session.attached == 0) R.string.live_no_instance else R.string.live_no_video),
                color = Color.White.copy(alpha = 0.8f), textAlign = TextAlign.Center,
            )
        }
    }
}

@Composable
private fun BoxScope.LiveWaiting(live: LiveState, state: UiState, actions: RemoteActions) {
    Column(
        Modifier.align(Alignment.Center).padding(horizontal = 16.dp, vertical = 48.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        CircularProgressIndicator(Modifier.size(36.dp), color = Color.White, trackColor = Color.White.copy(alpha = 0.2f))
        val text = when {
            live.message.isNotBlank() -> live.message
            live.phase == LivePhase.CONNECTING && live.problem != null -> stringResource(R.string.live_reconnecting)
            live.phase == LivePhase.CONNECTING -> stringResource(R.string.live_connecting)
            else -> stringResource(R.string.live_waiting)
        }
        Text(text, color = Color.White, textAlign = TextAlign.Center, maxLines = 3, overflow = TextOverflow.Ellipsis)
        val program = state.session.selectedProgram
        if (program != null && (program.scrambled || program.key) && live.phase == LivePhase.WAITING && state.session.status?.can?.keys == true) {
            FilledTonalButton({ actions.askKey(program) }, Modifier.heightIn(min = 48.dp)) {
                Symbol(R.drawable.ic_key, null, Modifier.size(20.dp))
                Text(stringResource(if (program.key) R.string.key_change else R.string.key_enter), Modifier.padding(start = 8.dp))
            }
        }
    }
}

@Composable
private fun BoxScope.LiveFailed(live: LiveState, actions: RemoteActions) {
    Column(
        Modifier.align(Alignment.Center).padding(16.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Text(
            live.message.ifBlank {
                stringResource(
                    when (live.problem) {
                        LiveProblem.TOO_MANY -> R.string.live_too_many
                        LiveProblem.PLAYER -> R.string.live_player_error
                        else -> R.string.live_failed
                    },
                )
            },
            color = Color.White, textAlign = TextAlign.Center, maxLines = 3, overflow = TextOverflow.Ellipsis,
        )
        FilledTonalButton(actions::startLive, Modifier.heightIn(min = 48.dp)) { Text(stringResource(R.string.try_again)) }
    }
}

@Composable
private fun BoxScope.SoundOnly(name: String) {
    Column(
        Modifier.align(Alignment.Center).padding(16.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Symbol(R.drawable.ic_graphic_eq, null, Modifier.size(48.dp), MaterialTheme.colorScheme.inversePrimary)
        Text(name.ifBlank { stringResource(R.string.quality_audio) }, color = Color.White, style = MaterialTheme.typography.titleMedium)
    }
}

@Composable
private fun LiveControls(state: UiState, actions: RemoteActions, onUse: () -> Unit, onMenu: (Boolean) -> Unit) {
    val live = state.live
    val shade = Color.Black.copy(alpha = 0.55f)
    val insets = if (state.nav.fullscreen) WindowInsets.safeDrawing else WindowInsets(0, 0, 0, 0)
    Box(Modifier.fillMaxSize()) {
        Row(
            Modifier.align(Alignment.TopStart).fillMaxWidth().background(Brush.verticalGradient(listOf(shade, Color.Transparent)))
                .windowInsetsPadding(insets).padding(start = 16.dp, end = 4.dp, top = 4.dp, bottom = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(
                state.liveName, Modifier.weight(1f), color = Color.White, style = MaterialTheme.typography.titleMedium,
                maxLines = 1, overflow = TextOverflow.Ellipsis,
            )
            VideoButton(R.drawable.ic_stop, stringResource(R.string.live_stop)) { actions.stopLive() }
        }
        Row(
            Modifier.align(Alignment.BottomStart).fillMaxWidth().background(Brush.verticalGradient(listOf(Color.Transparent, shade)))
                .windowInsetsPadding(insets).padding(horizontal = 4.dp, vertical = 4.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            VideoButton(
                if (live.muted) R.drawable.ic_volume_off else R.drawable.ic_volume_up,
                stringResource(if (live.muted) R.string.sound_on else R.string.sound_off),
            ) { onUse(); actions.setMuted(!live.muted) }
            AudioMenu(live, actions, onMenu)
            Box(Modifier.weight(1f))
            QualityMenu(live, state.session.status?.can?.original == true, actions, onMenu)
            LocalPictureInPicture.current?.let { enter ->
                if (live.hasPicture) VideoButton(R.drawable.ic_picture_in_picture_alt, stringResource(R.string.pip)) { enter() }
            }
            VideoButton(
                if (state.nav.fullscreen) R.drawable.ic_fullscreen_exit else R.drawable.ic_fullscreen,
                stringResource(if (state.nav.fullscreen) R.string.fullscreen_exit else R.string.fullscreen),
            ) { onUse(); actions.setFullscreen(!state.nav.fullscreen) }
        }
    }
}

@Composable
private fun VideoButton(icon: Int, description: String, onClick: () -> Unit) {
    IconButton(onClick, Modifier.size(48.dp), colors = IconButtonDefaults.iconButtonColors(contentColor = Color.White)) {
        Symbol(icon, description)
    }
}

@Composable
private fun QualityMenu(live: LiveState, original: Boolean, actions: RemoteActions, onMenu: (Boolean) -> Unit) {
    var open by remember { mutableStateOf(false) }
    TellMenu(open, onMenu)
    val title = stringResource(R.string.picture_quality)
    val name = qualityText(live.quality)
    Box {
        Surface(
            onClick = { open = true },
            modifier = Modifier.heightIn(min = 48.dp).semantics { role = Role.DropdownList; stateDescription = name },
            color = Color.Transparent, contentColor = Color.White,
        ) {
            Row(Modifier.padding(horizontal = 12.dp).heightIn(min = 48.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                Symbol(R.drawable.ic_high_quality, title, Modifier.size(20.dp))
                Text(live.quality.short, style = MaterialTheme.typography.labelLarge, maxLines = 1)
            }
        }
        DropdownMenu(open, { open = false }) {
            MenuTitle(title)
            for (quality in Quality.entries.filter { it != Quality.ORIGINAL || original }) {
                ChoiceItem(qualityText(quality), quality == live.quality) { open = false; actions.setQuality(quality) }
            }
        }
    }
}

/** Also when the menu goes away by itself, for example because the live picture has ended. */
@Composable
private fun TellMenu(open: Boolean, onMenu: (Boolean) -> Unit) = DisposableEffect(open) {
    if (open) onMenu(true)
    onDispose { if (open) onMenu(false) }
}

private val Quality.short: String get() = when (this) { Quality.AUDIO -> "♪"; Quality.ORIGINAL -> "TS"; else -> word }

@Composable
private fun AudioMenu(live: LiveState, actions: RemoteActions, onMenu: (Boolean) -> Unit) {
    if (live.tracks.size < 2) return
    var open by remember { mutableStateOf(false) }
    TellMenu(open, onMenu)
    val title = stringResource(R.string.audio_track)
    Box {
        VideoButton(R.drawable.ic_music_note, title) { open = true }
        DropdownMenu(open, { open = false }) {
            MenuTitle(title)
            for (track in live.tracks) {
                val text = listOf(track.language, track.name).filter { it.isNotBlank() }.joinToString(" · ").ifEmpty { "PID ${track.pid}" }
                ChoiceItem(text, track.pid == live.audio) { open = false; actions.setAudio(track.pid) }
            }
        }
    }
}

@Composable
fun MenuTitle(text: String) {
    Text(
        text, Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
        style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.onSurfaceVariant,
    )
    HorizontalDivider(Modifier.padding(bottom = 4.dp))
}

@Composable
fun ChoiceItem(text: String, chosen: Boolean, onClick: () -> Unit) {
    val state = stringResource(if (chosen) R.string.chosen else R.string.not_chosen)
    DropdownMenuItem(
        text = { Text(text) },
        onClick = onClick,
        modifier = Modifier.widthIn(min = 200.dp).semantics { stateDescription = state },
        trailingIcon = { if (chosen) Symbol(R.drawable.ic_check, null) },
    )
}
