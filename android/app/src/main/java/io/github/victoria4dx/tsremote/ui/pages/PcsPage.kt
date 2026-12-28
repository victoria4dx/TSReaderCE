package io.github.victoria4dx.tsremote.ui.pages

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.data.PairedHost
import io.github.victoria4dx.tsremote.session.LinkState
import io.github.victoria4dx.tsremote.ui.Page
import io.github.victoria4dx.tsremote.ui.PageKind
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.linkText
import io.github.victoria4dx.tsremote.ui.parts.ActionButton
import io.github.victoria4dx.tsremote.ui.parts.ButtonKind
import io.github.victoria4dx.tsremote.ui.parts.Panel
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import io.github.victoria4dx.tsremote.ui.theme.LocalSignalColors

/** The paired PCs. */
@Composable
fun PcsPage(state: UiState, actions: RemoteActions, wide: Boolean) {
    PageFrame(stringResource(R.string.pcs), actions::back, wide) {
        Column(
            Modifier.fillMaxSize().imePadding().verticalScroll(rememberScrollState()).padding(12.dp), verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            for (host in state.hosts) Pc(state, host, actions)
            ActionButton(stringResource(R.string.pc_add), { actions.openPage(Page(PageKind.PAIR)) }, Modifier.fillMaxWidth(), icon = R.drawable.ic_add)
        }
    }
}

@Composable
private fun Pc(state: UiState, host: PairedHost, actions: RemoteActions) {
    val current = host.id == state.host?.id
    var editing by rememberSaveable(host.id) { mutableStateOf(false) }
    Panel(host.name, action = { if (current) Text(stringResource(R.string.pc_current), style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.primary) }) {
        if (current) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                val online = state.session.link is LinkState.Online
                Symbol(
                    if (online) R.drawable.ic_check_circle else R.drawable.ic_cloud_off, null, Modifier.size(20.dp),
                    if (online) LocalSignalColors.current.good else MaterialTheme.colorScheme.onSurfaceVariant,
                )
                Text(linkText(state.session.link), style = MaterialTheme.typography.bodyMedium)
            }
        }
        Text(
            host.allAddresses.joinToString("\n") { it.display() }, style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        if (editing) OwnAddress(host, actions) { editing = false }
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            if (!current) ActionButton(stringResource(R.string.pc_use), { actions.selectHost(host.id) }, kind = ButtonKind.TONAL, minHeight = 48.dp)
            if (!editing) {
                TextButton({ editing = true }, Modifier.heightIn(min = 48.dp)) {
                    Symbol(R.drawable.ic_edit, null, Modifier.size(20.dp))
                    Text(stringResource(R.string.pc_address), Modifier.padding(start = 8.dp))
                }
            }
            TextButton({ actions.removeHost(host.id) }, Modifier.heightIn(min = 48.dp)) {
                Symbol(R.drawable.ic_delete, null, Modifier.size(20.dp))
                Text(stringResource(R.string.remove), Modifier.padding(start = 8.dp))
            }
        }
    }
}

@Composable
private fun OwnAddress(host: PairedHost, actions: RemoteActions, onDone: () -> Unit) {
    var text by rememberSaveable { mutableStateOf(host.ownAddress) }
    var wrong by rememberSaveable { mutableStateOf(false) }
    OutlinedTextField(
        text, { text = it.take(260); wrong = false }, Modifier.fillMaxWidth(), label = { Text(stringResource(R.string.pc_own_address)) },
        supportingText = { Text(stringResource(if (wrong) R.string.pair_bad_address else R.string.pc_own_address_hint)) },
        singleLine = true, isError = wrong, keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri),
    )
    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        ActionButton(stringResource(R.string.save), { if (actions.setOwnAddress(host.id, text)) onDone() else wrong = true }, minHeight = 48.dp)
        TextButton(onDone, Modifier.heightIn(min = 48.dp)) { Text(stringResource(R.string.cancel)) }
    }
}
