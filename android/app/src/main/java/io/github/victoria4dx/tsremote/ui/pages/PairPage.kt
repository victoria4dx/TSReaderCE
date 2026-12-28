package io.github.victoria4dx.tsremote.ui.pages

import android.Manifest
import android.content.pm.PackageManager
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.OffsetMapping
import androidx.compose.ui.text.input.TransformedText
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.ContextCompat
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.net.PAIRING_CODE_LENGTH
import io.github.victoria4dx.tsremote.net.formatPairingCode
import io.github.victoria4dx.tsremote.net.isPairingCode
import io.github.victoria4dx.tsremote.net.normalizePairingCode
import io.github.victoria4dx.tsremote.ui.PairProblem
import io.github.victoria4dx.tsremote.ui.PairingState
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.UiState
import io.github.victoria4dx.tsremote.ui.parts.ActionButton
import io.github.victoria4dx.tsremote.ui.parts.ButtonKind
import io.github.victoria4dx.tsremote.ui.parts.Panel
import io.github.victoria4dx.tsremote.ui.parts.Symbol

/** Connects the phone with a PC: by QR code, by a link, or with address and code typed in. */
@Composable
fun PairPage(state: UiState, actions: RemoteActions, wide: Boolean) {
    val pairing = state.pairing
    var scanning by rememberSaveable { mutableStateOf(false) }
    // The first page of a new installation has nothing to go back to
    val back = if (state.hosts.isEmpty() && !scanning && pairing.link == null) null else { { if (scanning) scanning = false else if (pairing.link != null) actions.forgetPairing() else actions.back() } }
    if (scanning || pairing.link != null) BackHandler { back?.invoke() }
    PageFrame(stringResource(if (scanning) R.string.pair_scan else R.string.pair), back, wide) {
        when {
            pairing.link != null -> ConfirmLink(pairing, state.homeNetworkBlocked, actions)
            scanning -> QrScanner(Modifier.fillMaxSize()) { text -> scanning = false; actions.offerLink(text) }
            else -> Column(
                Modifier.fillMaxSize().imePadding().verticalScroll(rememberScrollState()).padding(12.dp), verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Text(stringResource(R.string.pair_intro), Modifier.padding(horizontal = 4.dp), style = MaterialTheme.typography.bodyLarge)
                if (state.homeNetworkBlocked) HomeNetworkPanel(actions)
                ScanPanel { scanning = true }
                TypedCode(pairing, actions)
            }
        }
    }
}

@Composable
private fun ScanPanel(onScan: () -> Unit) {
    val context = LocalContext.current
    val hasCamera = remember { context.packageManager.hasSystemFeature(PackageManager.FEATURE_CAMERA_ANY) }
    if (!hasCamera) return
    var denied by rememberSaveable { mutableStateOf(false) }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { granted -> if (granted) onScan() else denied = true }
    Panel(stringResource(R.string.pair_with_qr)) {
        Text(stringResource(R.string.pair_qr_hint), style = MaterialTheme.typography.bodyMedium)
        ActionButton(
            stringResource(R.string.pair_scan),
            {
                val granted = ContextCompat.checkSelfPermission(context, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED
                if (granted) onScan() else ask.launch(Manifest.permission.CAMERA)
            },
            Modifier.fillMaxWidth(), icon = R.drawable.ic_qr_code_scanner, minHeight = 56.dp,
        )
        if (denied) Text(stringResource(R.string.pair_no_camera), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.error)
    }
}

@Composable
private fun TypedCode(pairing: PairingState, actions: RemoteActions) {
    var address by rememberSaveable { mutableStateOf("") }
    // The code is a secret for five minutes: it isn't saved with the state of the screen
    var code by remember { mutableStateOf("") }
    fun send() = actions.pairWithCode(address, code)
    Panel(stringResource(R.string.pair_with_code)) {
        OutlinedTextField(
            address, { address = it.take(260) }, Modifier.fillMaxWidth(), label = { Text(stringResource(R.string.pair_address)) },
            placeholder = { Text("192.168.1.20") }, singleLine = true, isError = pairing.problem == PairProblem.BAD_ADDRESS,
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri, imeAction = ImeAction.Next, autoCorrectEnabled = false),
        )
        OutlinedTextField(
            code, { code = normalizePairingCode(it).take(PAIRING_CODE_LENGTH) }, Modifier.fillMaxWidth(), label = { Text(stringResource(R.string.pair_code)) },
            placeholder = { Text("ABCD-EFGH-JKMN", fontFamily = FontFamily.Monospace, letterSpacing = 1.sp) },
            singleLine = true, isError = pairing.problem == PairProblem.BAD_CODE,
            textStyle = MaterialTheme.typography.titleLarge.copy(fontFamily = FontFamily.Monospace, letterSpacing = 1.sp),
            visualTransformation = CodeDashes,
            keyboardOptions = KeyboardOptions(KeyboardCapitalization.Characters, autoCorrectEnabled = false, keyboardType = KeyboardType.Password, imeAction = ImeAction.Done),
            keyboardActions = KeyboardActions(onDone = { if (isPairingCode(code)) send() }),
        )
        Problem(pairing)
        PairButton(pairing, enabled = address.isNotBlank() && code.length == PAIRING_CODE_LENGTH, onClick = ::send)
    }
}

/** Shows the code like the PC does, `ABCD-EFGH-JKMN`, without having the dashes in the text. */
private object CodeDashes : VisualTransformation {
    override fun filter(text: AnnotatedString): TransformedText {
        val shown = formatPairingCode(text.text)
        return TransformedText(
            AnnotatedString(shown),
            object : OffsetMapping {
                override fun originalToTransformed(offset: Int) = (offset + (offset - 1).coerceAtLeast(0) / 4).coerceAtMost(shown.length)
                override fun transformedToOriginal(offset: Int) = (offset - offset / 5).coerceIn(0, text.length)
            },
        )
    }
}

@Composable
private fun PairButton(pairing: PairingState, enabled: Boolean, onClick: () -> Unit) {
    if (pairing.working) {
        Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), Arrangement.spacedBy(16.dp, Alignment.CenterHorizontally), Alignment.CenterVertically) {
            CircularProgressIndicator(Modifier.size(28.dp), strokeWidth = 3.dp)
            Text(stringResource(R.string.pair_working))
        }
    } else {
        ActionButton(stringResource(R.string.pair_start), onClick, Modifier.fillMaxWidth(), icon = R.drawable.ic_link, enabled = enabled, minHeight = 56.dp)
    }
}

@Composable
private fun Problem(pairing: PairingState) {
    val problem = pairing.problem ?: return
    val text = stringResource(
        when (problem) {
            PairProblem.NOT_A_LINK -> R.string.pair_not_a_link
            PairProblem.OTHER_VERSION -> R.string.pair_other_version
            PairProblem.DAMAGED -> R.string.pair_damaged
            PairProblem.BAD_ADDRESS -> R.string.pair_bad_address
            PairProblem.BAD_CODE -> R.string.pair_bad_code
            PairProblem.UNREACHABLE -> R.string.pair_unreachable
            PairProblem.OTHER_PC -> R.string.pair_other_pc
            PairProblem.WRONG_CODE -> R.string.pair_wrong_code
            PairProblem.NOT_PAIRING -> R.string.pair_not_pairing
            PairProblem.NOT_GENUINE -> R.string.pair_not_genuine
            PairProblem.FAILED -> R.string.pair_failed
        },
    )
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Symbol(R.drawable.ic_error, null, tint = MaterialTheme.colorScheme.error)
        Text(text, color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodyMedium)
    }
}

/** Nothing is sent before the user has agreed: anybody can make a link. */
@Composable
private fun ConfirmLink(pairing: PairingState, homeNetworkBlocked: Boolean, actions: RemoteActions) {
    val link = pairing.link ?: return
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(12.dp), verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        if (homeNetworkBlocked) HomeNetworkPanel(actions)
        Panel(stringResource(R.string.pair_confirm)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(16.dp)) {
                Symbol(R.drawable.ic_computer, null, Modifier.size(40.dp), MaterialTheme.colorScheme.primary)
                Column {
                    Text(link.name.ifBlank { stringResource(R.string.pair_unnamed) }, style = MaterialTheme.typography.titleLarge)
                    Text(link.addresses.joinToString("\n") { it.display() }, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
            }
            Text(stringResource(R.string.pair_confirm_hint, formatPairingCode(link.code)), style = MaterialTheme.typography.bodyMedium)
            Problem(pairing)
            PairButton(pairing, enabled = true, onClick = actions::pairWithLink)
            if (!pairing.working) ActionButton(stringResource(R.string.cancel), { actions.forgetPairing() }, Modifier.fillMaxWidth(), kind = ButtonKind.OUTLINED)
        }
    }
}

/** From Android 17 on the app may only talk to the home network after the user has allowed it. */
@Composable
fun HomeNetworkPanel(actions: RemoteActions) {
    Panel(stringResource(R.string.home_network_blocked)) {
        Text(stringResource(R.string.home_network_hint), style = MaterialTheme.typography.bodyMedium)
        ActionButton(stringResource(R.string.home_network_allow), actions::allowHomeNetwork, Modifier.fillMaxWidth(), icon = R.drawable.ic_wifi)
    }
}
