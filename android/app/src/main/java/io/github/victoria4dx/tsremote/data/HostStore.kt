package io.github.victoria4dx.tsremote.data

import androidx.compose.runtime.Immutable
import io.github.victoria4dx.tsremote.net.Credentials
import io.github.victoria4dx.tsremote.net.HostAddress
import io.github.victoria4dx.tsremote.net.PairedWith
import io.github.victoria4dx.tsremote.net.protocolJson
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.util.Base64
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.serialization.Serializable

/** Encrypts the tokens. In the app the key stays in the Android Keystore. */
interface TokenCipher {
    /** [context] is bound to the result: a token doesn't open with the data of another PC. */
    fun encrypt(plain: ByteArray, context: ByteArray): ByteArray

    /** Null if the key is gone, for example after the app's data came from another phone. */
    fun decrypt(sealed: ByteArray, context: ByteArray): ByteArray?
}

/** A paired PC, without its secrets. */
@Immutable
@Serializable
data class PairedHost(
    /** The id this device got from the PC. */
    val id: String,
    val name: String,
    /** The addresses the PC told, in the order in which they are tried: at home first. */
    val addresses: List<String>,
    /** An address the user added or typed when pairing. The PC doesn't know it, so it isn't overwritten. */
    val ownAddress: String = "",
) {
    val allAddresses: List<HostAddress>
        get() = (addresses + ownAddress).filter { it.isNotEmpty() }.mapNotNull { HostAddress.parse(it) }.distinct()
}

@Serializable
private data class StoredHost(val host: PairedHost, val certificate: String, val token: String)

@Serializable
private data class StoredHosts(val version: Int = 1, val hosts: List<StoredHost> = emptyList())

/** The paired PCs, in a file that is not part of any backup. */
class HostStore(private val file: File, private val cipher: TokenCipher) {
    private var stored = load()
    private val _hosts = MutableStateFlow(stored.map { it.host })
    val hosts: StateFlow<List<PairedHost>> = _hosts.asStateFlow()

    @Synchronized
    fun credentials(id: String): Credentials? {
        val entry = stored.firstOrNull { it.host.id == id } ?: return null
        return try {
            val certificate = Base64.getDecoder().decode(entry.certificate)
            val token = cipher.decrypt(Base64.getDecoder().decode(entry.token), context(id, certificate)) ?: return null
            Credentials(certificate, id, token)
        } catch (_: IllegalArgumentException) {
            null
        }
    }

    /** Stores a PC. One with the same certificate is the same PC, paired again. */
    @Synchronized
    fun add(pairing: PairedWith, typedAddress: HostAddress?): PairedHost {
        val credentials = pairing.credentials
        val certificate = Base64.getEncoder().encodeToString(credentials.certificateHash)
        val old = stored.firstOrNull { it.certificate == certificate }?.host
        val own = typedAddress?.toString()?.takeIf { it !in pairing.addresses } ?: old?.ownAddress.orEmpty()
        val host = PairedHost(credentials.deviceId, pairing.name.ifEmpty { typedAddress?.host ?: "PC" }, pairing.addresses, own)
        val sealed = cipher.encrypt(credentials.token, context(host.id, credentials.certificateHash))
        val entry = StoredHost(host, certificate, Base64.getEncoder().encodeToString(sealed))
        save(stored.filterNot { it.certificate == certificate || it.host.id == host.id } + entry)
        return host
    }

    @Synchronized
    fun update(id: String, change: (PairedHost) -> PairedHost) {
        val changed = stored.map { if (it.host.id == id) it.copy(host = change(it.host).copy(id = id)) else it }
        if (changed != stored) save(changed)
    }

    @Synchronized
    fun remove(id: String) = save(stored.filterNot { it.host.id == id })

    private fun context(id: String, certificate: ByteArray) = id.toByteArray() + certificate

    private fun load(): List<StoredHost> = try {
        if (file.exists()) protocolJson.decodeFromString(StoredHosts.serializer(), file.readText()).hosts else emptyList()
    } catch (_: IOException) {
        emptyList()
    } catch (_: IllegalArgumentException) {
        emptyList()
    }

    private fun save(hosts: List<StoredHost>) {
        // A new file replaces the old one, so a crash in between can't damage the list
        val fresh = File(file.path + ".new")
        FileOutputStream(fresh).use {
            it.write(protocolJson.encodeToString(StoredHosts.serializer(), StoredHosts(hosts = hosts)).toByteArray())
            it.fd.sync()
        }
        if (!fresh.renameTo(file)) {
            file.delete()
            if (!fresh.renameTo(file)) throw IOException("Can't write ${file.name}")
        }
        stored = hosts
        _hosts.value = hosts.map { it.host }
    }
}
