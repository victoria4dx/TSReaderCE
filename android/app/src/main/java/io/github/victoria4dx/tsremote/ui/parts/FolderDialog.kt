package io.github.victoria4dx.tsremote.ui.parts

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.ui.FolderChoice
import io.github.victoria4dx.tsremote.ui.Format
import io.github.victoria4dx.tsremote.ui.RemoteActions

/** Goes through the folders of the PC to choose where recordings are stored. */
@Composable
fun FolderDialog(choice: FolderChoice, actions: RemoteActions) {
    val folders = choice.folders
    val quiet = MaterialTheme.colorScheme.onSurfaceVariant
    AlertDialog(
        onDismissRequest = actions::closeFolders,
        title = { Text(stringResource(R.string.folder_title)) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                if (folders != null) {
                    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text(folders.path.ifEmpty { stringResource(R.string.folder_drives) }, Modifier.weight(1f), style = MaterialTheme.typography.titleSmall)
                        if (choice.loading) CircularProgressIndicator(Modifier.size(20.dp), strokeWidth = 2.dp)
                    }
                    folders.free?.let { Text(stringResource(R.string.folder_free, Format.size(it)), style = MaterialTheme.typography.bodySmall, color = quiet) }
                } else if (choice.loading) {
                    CircularProgressIndicator()
                }
                if (choice.problem != null) Text(choice.problem.ifEmpty { stringResource(R.string.error_failed) }, color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodyMedium)
                HorizontalDivider()
                LazyColumn(Modifier.fillMaxWidth().heightIn(max = 360.dp)) {
                    if (folders == null) return@LazyColumn
                    if (folders.path.isNotEmpty()) item(key = "up") {
                        FolderRow(R.drawable.ic_arrow_back, stringResource(R.string.folder_up), "", !choice.loading) { actions.openFolder(folders.parent) }
                    }
                    items(folders.folders) { f ->
                        FolderRow(R.drawable.ic_keyboard_arrow_right, f.name, f.label, !choice.loading) { actions.openFolder(folders.child(f.name)) }
                    }
                    if (folders.folders.isEmpty()) item { Text(stringResource(R.string.folder_empty), Modifier.padding(12.dp), style = MaterialTheme.typography.bodyMedium, color = quiet) }
                }
            }
        },
        confirmButton = {
            TextButton({ actions.chooseFolder(folders!!.path) }, enabled = !folders?.path.isNullOrEmpty() && !choice.loading) { Text(stringResource(R.string.folder_choose)) }
        },
        dismissButton = { TextButton(actions::closeFolders) { Text(stringResource(R.string.cancel)) } },
    )
}

@Composable
private fun FolderRow(icon: Int, name: String, label: String, enabled: Boolean, onClick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().clickable(enabled, onClick = onClick).heightIn(min = 48.dp).padding(horizontal = 4.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Symbol(icon, null, Modifier.size(20.dp), MaterialTheme.colorScheme.onSurfaceVariant)
        Text(listOf(name, label).filter { it.isNotBlank() }.joinToString("  "), Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}
