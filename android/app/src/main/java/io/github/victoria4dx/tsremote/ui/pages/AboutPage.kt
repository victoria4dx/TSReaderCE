package io.github.victoria4dx.tsremote.ui.pages

import androidx.annotation.RawRes
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.produceState
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalResources
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.ui.Page
import io.github.victoria4dx.tsremote.ui.PageKind
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.panes.ListRow
import io.github.victoria4dx.tsremote.ui.panes.Loading
import io.github.victoria4dx.tsremote.ui.parts.Panel
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

enum class License(val title: String, @param:RawRes val text: Int) {
    GPL3("GNU General Public License 3.0", R.raw.license_gpl3),
    APACHE2("Apache License 2.0", R.raw.license_apache2),
}

private class Library(val name: String, val owner: String, val license: License = License.APACHE2)

/** What is inside of the app. Keep it in step with build.gradle.kts and README.md. */
private val libraries = listOf(
    Library("Jetpack Compose, Material 3, Activity, Lifecycle, Core, Window", "The Android Open Source Project"),
    Library("Media3 ExoPlayer", "The Android Open Source Project"),
    Library("CameraX", "The Android Open Source Project"),
    Library("Material Icons", "Google"),
    Library("Kotlin, kotlinx.coroutines, kotlinx.serialization", "JetBrains s.r.o. and contributors"),
    Library("ZXing core", "ZXing authors"),
    Library("Guava (parts of it)", "The Guava Authors"),
)

@Composable
fun AboutPage(state: UiState, actions: RemoteActions, wide: Boolean) {
    PageFrame(stringResource(R.string.about), actions::back, wide) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Panel(stringResource(R.string.app_name)) {
                Text(stringResource(R.string.version, state.appVersion))
                if (state.session.pcVersion.isNotBlank()) Text(stringResource(R.string.version_pc, state.session.pcVersion))
                Text(stringResource(R.string.about_app), style = MaterialTheme.typography.bodyMedium)
            }
            ListRow(License.GPL3.title, stringResource(R.string.about_license), R.drawable.ic_article) { actions.openPage(Page(PageKind.LICENSE, License.GPL3.ordinal)) }
            Text(stringResource(R.string.libraries), Modifier.padding(start = 4.dp, top = 12.dp), style = MaterialTheme.typography.titleMedium)
            for (library in libraries) {
                ListRow(library.name, "${library.owner} · ${library.license.title}", null) { actions.openPage(Page(PageKind.LICENSE, library.license.ordinal)) }
            }
        }
    }
}

@Composable
fun LicensePage(number: Int, actions: RemoteActions, wide: Boolean) {
    val license = License.entries.getOrElse(number) { License.GPL3 }
    val resources = LocalResources.current
    val paragraphs by produceState<List<String>?>(null, license) {
        value = withContext(Dispatchers.IO) {
            resources.openRawResource(license.text).bufferedReader().use { it.readText() }.replace("\r", "").split(Regex("\n[ \t]*\n"))
        }
    }
    PageFrame(license.title, actions::back, wide) {
        val text = paragraphs ?: return@PageFrame Loading()
        SelectionContainer {
            LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                items(text) { Text(it.trimIndent().replace(Regex("\n\\s*"), " "), style = MaterialTheme.typography.bodyMedium) }
            }
        }
    }
}
