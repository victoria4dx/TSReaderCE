package io.github.victoria4dx.tsremote.net

import android.annotation.SuppressLint
import java.io.Closeable
import java.io.IOException
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Socket
import java.security.MessageDigest
import java.security.SecureRandom
import java.security.cert.CertificateException
import java.security.cert.X509Certificate
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLException
import javax.net.ssl.SSLSocket
import javax.net.ssl.X509TrustManager
import kotlin.coroutines.resumeWithException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.asExecutor
import kotlinx.coroutines.suspendCancellableCoroutine

private const val CONNECT_TIMEOUT = 4_000
private const val HANDSHAKE_TIMEOUT = 8_000
private const val MAX_TRIED = 4

/** Somebody else answers at this address: the certificate is not the one learned when the PC was paired. */
class OtherCertificateException : IOException("The certificate is not the one of the paired PC")

/**
 * Trusts exactly one certificate, whoever signed it. Authorities, names and dates don't matter: the hash was handed over
 * when the PC was paired. Without a [pin] (a code that was typed in) any certificate passes, but its hash goes into the
 * proof of the pairing, and nothing is stored before the PC has proved that it saw the same one.
 */
@SuppressLint("CustomX509TrustManager")
internal class PinnedTrustManager(private val pin: ByteArray?) : X509TrustManager {
    @Volatile
    var refused = false
        private set

    override fun checkServerTrusted(chain: Array<out X509Certificate>?, authType: String?) {
        val certificate = chain?.firstOrNull() ?: throw CertificateException("No certificate")
        if (pin != null && !MessageDigest.isEqual(sha256(certificate.encoded), pin)) {
            refused = true
            throw CertificateException("Not the certificate of the paired PC")
        }
    }

    override fun checkClientTrusted(chain: Array<out X509Certificate>?, authType: String?) =
        throw CertificateException("The app is never a server")

    override fun getAcceptedIssuers(): Array<X509Certificate> = emptyArray()
}

/** An encrypted connection to the PC. */
class TlsConnection(private val socket: SSLSocket, val certificateHash: ByteArray, val home: Boolean) : Closeable {
    val input get() = socket.inputStream
    val output get() = socket.outputStream
    val remote: InetAddress get() = socket.inetAddress

    fun setReadTimeout(milliseconds: Int) { socket.soTimeout = milliseconds }

    /** Doesn't wait. TLS says goodbye to the PC, and Android refuses to send anything in the main thread. */
    override fun close() = Dispatchers.IO.asExecutor().execute { socket.closeQuietly() }
}

/** Connects to [address]. Cancelling closes the socket at once, also in the middle of the handshake. */
suspend fun connectTls(address: HostAddress, pin: ByteArray?): TlsConnection {
    val current = arrayOfNulls<Socket>(1)
    return suspendCancellableCoroutine { continuation ->
        continuation.invokeOnCancellation { synchronized(current) { current[0]?.closeQuietly() } }
        Dispatchers.IO.asExecutor().execute {
            val result = runCatching {
                connectBlocking(address, pin) { socket ->
                    synchronized(current) {
                        current[0] = socket
                        if (!continuation.isActive) socket.closeQuietly()
                    }
                }
            }
            result.onSuccess { connection -> continuation.resume(connection) { _, late, _ -> late.close() } }
                .onFailure { continuation.resumeWithException(it) }
        }
    }
}

private fun connectBlocking(address: HostAddress, pin: ByteArray?, opened: (Socket) -> Unit): TlsConnection {
    var problem: IOException? = null
    for (ip in InetAddress.getAllByName(address.host).take(MAX_TRIED)) {
        val plain = Socket()
        opened(plain)
        try {
            plain.tcpNoDelay = true
            plain.connect(InetSocketAddress(ip, address.port), CONNECT_TIMEOUT)
            return handshake(plain, address, pin, ip.isHome())
        } catch (e: OtherCertificateException) {
            plain.closeQuietly()
            throw e
        } catch (e: IOException) {
            plain.closeQuietly()
            problem = e
        }
    }
    throw problem ?: IOException("No address for ${address.host}")
}

private fun handshake(plain: Socket, address: HostAddress, pin: ByteArray?, home: Boolean): TlsConnection {
    val trust = PinnedTrustManager(pin)
    val context = SSLContext.getInstance("TLS")
    context.init(null, arrayOf(trust), SecureRandom())
    val socket = context.socketFactory.createSocket(plain, address.host, address.port, true) as SSLSocket
    socket.enabledProtocols = socket.supportedProtocols.filter { it == "TLSv1.3" || it == "TLSv1.2" }.toTypedArray()
    socket.soTimeout = HANDSHAKE_TIMEOUT
    try {
        socket.startHandshake()
        val certificate = socket.session.peerCertificates.firstOrNull() ?: throw SSLException("No certificate")
        val hash = sha256(certificate.encoded)
        if (pin != null && !MessageDigest.isEqual(hash, pin)) throw OtherCertificateException()
        return TlsConnection(socket, hash, home)
    } catch (e: IOException) {
        socket.closeQuietly()
        throw if (trust.refused) OtherCertificateException() else e
    }
}

internal fun Socket.closeQuietly() {
    try { close() } catch (_: IOException) { }
}
