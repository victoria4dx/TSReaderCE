package io.github.victoria4dx.tsremote.ui.parts

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.ui.KeyEntry
import io.github.victoria4dx.tsremote.ui.RemoteActions

/** 12 characters, 16 with the checksum bytes, or 32 for an even and an odd key. */
fun isKeyLength(digits: String) = digits.length == 12 || digits.length == 16 || digits.length == 32

fun keyDigits(text: String) = text.filter { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }.uppercase()

/** The key of a program that is scrambled with constant code words. It isn't kept in the app, only the PC stores it. */
@Composable
fun KeyDialog(entry: KeyEntry, actions: RemoteActions) {
    // Not in the drafts: the key must not get into the saved state of the app
    var text by remember(entry.program) { mutableStateOf("") }
    val digits = keyDigits(text)
    val wrong = entry.checksumWrong && digits == entry.sent
    AlertDialog(
        onDismissRequest = actions::closeKey,
        title = { Text(stringResource(R.string.key_title, entry.name)) },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                OutlinedTextField(
                    text, { new -> text = new.filter { it.isLetterOrDigit() || it == ' ' || it == '-' || it == ':' }.take(80) }, Modifier.fillMaxWidth(),
                    label = { Text(stringResource(R.string.key_label)) }, enabled = !entry.working,
                    supportingText = { Text(if (digits.isEmpty()) stringResource(R.string.key_hint) else stringResource(R.string.key_count, digits.length)) },
                    isError = wrong || entry.problem != null && digits == entry.sent,
                    textStyle = MaterialTheme.typography.titleMedium.copy(fontFamily = FontFamily.Monospace),
                    keyboardOptions = KeyboardOptions(KeyboardCapitalization.Characters, autoCorrectEnabled = false, KeyboardType.Password, ImeAction.Done),
                )
                if (wrong) Text(stringResource(R.string.key_checksum), color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodyMedium)
                else if (entry.problem != null && digits == entry.sent) Text(entry.problem, color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodyMedium)
                Text(stringResource(R.string.key_stored), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        },
        confirmButton = {
            TextButton({ actions.sendKey(digits, wrong) }, enabled = isKeyLength(digits) && !entry.working) {
                Text(stringResource(if (wrong) R.string.key_use_anyway else R.string.key_use))
            }
        },
        dismissButton = { TextButton(actions::closeKey) { Text(stringResource(R.string.cancel)) } },
    )
}
