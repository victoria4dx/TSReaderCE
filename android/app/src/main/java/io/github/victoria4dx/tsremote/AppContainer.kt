package io.github.victoria4dx.tsremote

import android.content.Context
import android.os.Build
import android.provider.Settings
import io.github.victoria4dx.tsremote.data.HostStore
import io.github.victoria4dx.tsremote.data.KeystoreCipher
import io.github.victoria4dx.tsremote.data.PairedHost
import io.github.victoria4dx.tsremote.data.SettingsStore
import io.github.victoria4dx.tsremote.live.ExoEngine
import io.github.victoria4dx.tsremote.live.PlayerEngine
import io.github.victoria4dx.tsremote.net.HostAddress
import io.github.victoria4dx.tsremote.net.HostLink
import io.github.victoria4dx.tsremote.net.LinkListener
import io.github.victoria4dx.tsremote.net.RemoteException
import io.github.victoria4dx.tsremote.net.cleanName
import io.github.victoria4dx.tsremote.net.connectFirst
import java.io.File
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** What the view model needs from outside. Tests put their own parts in. */
class AppContainer(
    val hosts: HostStore,
    val settings: SettingsStore,
    val appVersion: String,
    val deviceName: String,
    val createEngine: () -> PlayerEngine,
) {
    /** Connects to a paired PC and logs in. [first] is tried before the other addresses. */
    suspend fun connect(host: PairedHost, listener: LinkListener, first: HostAddress? = null): HostLink {
        val credentials = withContext(Dispatchers.IO) { hosts.credentials(host.id) }
            ?: throw RemoteException("auth", "")
        val addresses = (listOfNotNull(first) + host.allAddresses).distinct()
        return connectFirst(addresses) { HostLink.open(it, credentials, appVersion, listener) }
    }

    companion object {
        fun create(context: Context): AppContainer {
            val app = context.applicationContext
            val own = Settings.Global.getString(app.contentResolver, Settings.Global.DEVICE_NAME).orEmpty()
            return AppContainer(
                hosts = HostStore(File(app.noBackupFilesDir, "pcs.json"), KeystoreCipher()),
                settings = SettingsStore(app.getSharedPreferences("settings", Context.MODE_PRIVATE)),
                appVersion = BuildConfig.VERSION_NAME,
                deviceName = cleanName(own.ifBlank { Build.MODEL }),
                createEngine = { ExoEngine(app) },
            )
        }
    }
}
