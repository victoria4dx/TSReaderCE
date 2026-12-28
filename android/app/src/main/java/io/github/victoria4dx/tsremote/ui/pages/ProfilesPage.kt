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
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.net.Instance
import io.github.victoria4dx.tsremote.net.Profile
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.panes.Loading
import io.github.victoria4dx.tsremote.ui.parts.Hint
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import io.github.victoria4dx.tsremote.ui.theme.LocalSignalColors

/** The tuner profiles of the PC: a tap starts one, or goes to it when it is running. */
@Composable
fun ProfilesPage(state: UiState, actions: RemoteActions, wide: Boolean) {
    PageFrame(stringResource(R.string.profiles), actions::back, wide, actions = {
        IconButton(actions::reloadProfiles, Modifier.size(56.dp), enabled = state.session.online) {
            Symbol(R.drawable.ic_refresh, stringResource(R.string.reload))
        }
    }) { ProfileList(state, actions) }
}

@Composable
fun ProfileList(state: UiState, actions: RemoteActions, modifier: Modifier = Modifier, padding: PaddingValues = PaddingValues(12.dp)) {
    val session = state.session
    when {
        !session.profilesLoaded && session.online -> Loading()
        !session.profilesLoaded -> Hint(R.drawable.ic_cloud_off, stringResource(R.string.offline), stringResource(R.string.offline_hint))
        session.profiles.isEmpty() -> Hint(R.drawable.ic_satellite_alt, stringResource(R.string.profiles_none))
        else -> LazyColumn(modifier.fillMaxSize(), contentPadding = padding, verticalArrangement = Arrangement.spacedBy(8.dp)) {
            items(session.profiles, key = { "p" + it.name }) { profile ->
                ProfileRow(
                    profile, session.instances.firstOrNull { it.instance == profile.instance && profile.running },
                    attached = session.attached != 0 && session.attached == profile.instance, opening = session.opening == profile.name,
                    enabled = session.online && session.opening == null, actions = actions,
                )
            }
        }
    }
}

@Composable
private fun ProfileRow(profile: Profile, instance: Instance?, attached: Boolean, opening: Boolean, enabled: Boolean, actions: RemoteActions) {
    val colors = MaterialTheme.colorScheme
    Surface(
        Modifier.fillMaxWidth(), shape = RoundedCornerShape(16.dp),
        color = if (attached) colors.secondaryContainer else colors.surfaceContainerLow,
        contentColor = if (attached) colors.onSecondaryContainer else colors.onSurface,
    ) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Row(
                Modifier.weight(1f)
                    .clickable(enabled, onClickLabel = stringResource(if (profile.running) R.string.profile_show else R.string.profile_start)) { actions.openProfile(profile) }
                    .heightIn(min = 72.dp).padding(horizontal = 16.dp, vertical = 10.dp),
                verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(16.dp),
            ) {
                if (opening) CircularProgressIndicator(Modifier.size(24.dp), strokeWidth = 3.dp)
                else Symbol(if (profile.running) R.drawable.ic_sensors else R.drawable.ic_play_arrow, null, tint = if (profile.running) LocalSignalColors.current.good else colors.onSurfaceVariant)
                Column(Modifier.weight(1f)) {
                    Text(profile.title.ifBlank { stringResource(R.string.profile_default) }, style = MaterialTheme.typography.titleMedium, maxLines = 2, overflow = TextOverflow.Ellipsis)
                    val status = when {
                        opening -> stringResource(R.string.profile_starting)
                        instance == null -> null
                        else -> listOfNotNull(
                            stringResource(if (attached) R.string.profile_attached else R.string.profile_running),
                            if (instance.recording) stringResource(R.string.profile_recording) else null,
                        ).joinToString(" · ")
                    }
                    if (status != null) Text(status, style = MaterialTheme.typography.bodyMedium)
                    val source = profile.source + if (profile.index > 0) " · ${stringResource(R.string.tuner_number, profile.index)}" else ""
                    if (source.isNotBlank()) Text(source, style = MaterialTheme.typography.bodySmall, color = colors.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
            }
            if (profile.running) {
                IconButton({ actions.closeProfile(profile) }, Modifier.size(56.dp), enabled = enabled) {
                    Symbol(R.drawable.ic_power_settings_new, stringResource(R.string.profile_close, profile.title))
                }
            }
        }
    }
}
