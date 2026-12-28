package io.github.victoria4dx.tsremote.ui.pages

import android.os.Build
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.data.ThemeChoice
import io.github.victoria4dx.tsremote.live.Quality
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.panes.Labeled
import io.github.victoria4dx.tsremote.ui.panes.Segments
import io.github.victoria4dx.tsremote.ui.parts.ChoiceItem
import io.github.victoria4dx.tsremote.ui.parts.Panel
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import io.github.victoria4dx.tsremote.ui.parts.qualityText

@Composable
fun SettingsPage(state: UiState, actions: RemoteActions, wide: Boolean) {
    val settings = state.settings
    PageFrame(stringResource(R.string.settings), actions::back, wide) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(12.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Panel(stringResource(R.string.live_picture)) {
                QualityChoice(stringResource(R.string.quality_at_home), settings.qualityHome, actions::setQualityHome)
                QualityChoice(stringResource(R.string.quality_on_internet), settings.qualityInternet, actions::setQualityInternet)
                Toggle(stringResource(R.string.auto_play), stringResource(R.string.auto_play_hint), settings.autoPlay, actions::setAutoPlay)
                Toggle(stringResource(R.string.keep_screen_on), stringResource(R.string.keep_screen_on_hint), settings.keepScreenOn, actions::setKeepScreenOn)
            }
            Panel(stringResource(R.string.appearance)) {
                Labeled(stringResource(R.string.theme)) {
                    Segments(ThemeChoice.entries, settings.theme, actions::setTheme) {
                        stringResource(when (it) { ThemeChoice.SYSTEM -> R.string.theme_system; ThemeChoice.DARK -> R.string.theme_dark; ThemeChoice.LIGHT -> R.string.theme_light })
                    }
                }
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                    Toggle(stringResource(R.string.system_colors), stringResource(R.string.system_colors_hint), settings.systemColors, actions::setSystemColors)
                }
            }
        }
    }
}

@Composable
private fun QualityChoice(label: String, quality: Quality, onChange: (Quality) -> Unit) {
    var open by remember { mutableStateOf(false) }
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Text(label, Modifier.weight(1f), style = MaterialTheme.typography.bodyLarge)
        Box {
            TextButton({ open = true }, Modifier.heightIn(min = 48.dp)) {
                Text(qualityText(quality))
                Symbol(R.drawable.ic_keyboard_arrow_down, label, Modifier.padding(start = 4.dp))
            }
            DropdownMenu(open, { open = false }) {
                for (q in Quality.entries) ChoiceItem(qualityText(q), q == quality) { open = false; onChange(q) }
            }
        }
    }
}

@Composable
fun Toggle(title: String, text: String?, on: Boolean, onChange: (Boolean) -> Unit) {
    Row(
        Modifier.fillMaxWidth().toggleable(on, role = Role.Switch, onValueChange = onChange).heightIn(min = 56.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(16.dp),
    ) {
        Column(Modifier.weight(1f)) {
            Text(title, style = MaterialTheme.typography.bodyLarge)
            if (text != null) Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        Switch(on, null)
    }
}
