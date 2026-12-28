package io.github.victoria4dx.tsremote.net

import java.io.Closeable
import java.io.IOException
import java.net.SocketTimeoutException
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.Base64
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonObjectBuilder
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.put

const val PROTOCOL_VERSION = 1

/** The host sends something every 5 s: after three missed ones the connection counts as dead. */
private const val SILENCE_TIMEOUT = 15_000
private const val PING_INTERVAL = 10_000L
private const val LOGIN_TIMEOUT = 8_000L
const val REQUEST_TIMEOUT = 12_000L

/** What a paired device needs to log in. */
class Credentials(val certificateHash: ByteArray, val deviceId: String, val token: ByteArray)

/** What the PC says after the login. */
data class Login(val name: String, val version: String, val addresses: List<String>, val positioner: Boolean)

/** What a successful pairing brings. [reached] is the address that worked: the PC doesn't know the one of a router in between. */
class PairedWith(val credentials: Credentials, val name: String, val addresses: List<String>, val reached: HostAddress? = null)

/** Gets what comes without having been asked for. Both are called by the reading thread, in the order of the connection. */
interface LinkListener {
    fun onEvent(name: String, event: JsonObject) {}

    /** May block: that holds up the PC, which then leaves out pictures. */
    fun onData(data: ByteArray) {}
}

/** One connection to the PC: requests with their answers, events and data. */
class HostLink private constructor(
    private val connection: TlsConnection,
    val address: HostAddress,
    private val listener: LinkListener,
) : Closeable {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val reader = FrameReader(connection.input)
    private val writer = FrameWriter(connection.output)
    private val waiting = ConcurrentHashMap<Int, CompletableDeferred<JsonObject>>()
    private val nextId = AtomicInteger(1)
    private val ended = AtomicBoolean(false)

    @Volatile
    private var lastSent = System.nanoTime()

    /** Completes when the connection is over, with the reason. */
    val closed = CompletableDeferred<IOException>()

    /** The PC was reached in the home network. */
    val home: Boolean get() = connection.home

    lateinit var login: Login
        private set

    private fun start() {
        connection.setReadTimeout(SILENCE_TIMEOUT)
        Thread({ readAll() }, "tsremote-read").apply { isDaemon = true }.start()
    }

    private fun readAll() {
        try {
            while (true) {
                val frame = reader.read()
                if (ended.get()) return
                if (frame.type == FRAME_DATA) {
                    listener.onData(frame.data)
                    continue
                }
                val message = parseObject(frame.data)
                val id = message.number("id")
                if (id != null) waiting.remove(id)?.complete(message)
                else message.text("event").let { if (it.isNotEmpty()) listener.onEvent(it, message) }
            }
        } catch (_: SocketTimeoutException) {
            end(IOException("The PC has stopped answering"))
        } catch (e: IOException) {
            end(e)
        } catch (e: RuntimeException) {
            end(IOException(e))
        }
    }

    private fun end(reason: IOException) {
        if (!ended.compareAndSet(false, true)) return
        connection.close()
        closed.complete(reason)
        for (id in waiting.keys) waiting.remove(id)?.completeExceptionally(IOException(reason.message, reason))
        scope.cancel()
    }

    override fun close() = end(IOException("Closed"))

    /**
     * Sends a command and waits for its answer.
     * @throws RemoteException the PC refused it, or didn't answer in time
     * @throws IOException the connection is gone
     */
    suspend fun request(
        command: String,
        timeout: Long = REQUEST_TIMEOUT,
        build: JsonObjectBuilder.() -> Unit = {},
    ): JsonObject {
        val id = nextId.getAndIncrement()
        val answer = CompletableDeferred<JsonObject>()
        waiting[id] = answer
        try {
            if (ended.get()) throw IOException("Not connected")
            val text = buildJsonObject { put("id", id); put("cmd", command); build() }.toString()
            withContext(Dispatchers.IO) {
                writer.writeJson(text)
                lastSent = System.nanoTime()
            }
            val message = withTimeoutOrNull(timeout) { answer.await() }
                ?: throw RemoteException("timeout", "")
            if ((message["ok"] as? JsonPrimitive)?.booleanOrNull == true) return message
            throw RemoteException(message.text("error").ifEmpty { "failed" }, message.text("message"), message)
        } finally {
            waiting.remove(id)
        }
    }

    private suspend fun hello(appVersion: String): JsonObject =
        request("hello", LOGIN_TIMEOUT) { put("protocol", PROTOCOL_VERSION); put("app", appVersion) }

    private fun loggedIn() {
        reader.loggedIn = true
        scope.launch {
            while (true) {
                delay(PING_INTERVAL / 2)
                if (System.nanoTime() - lastSent < PING_INTERVAL * 1_000_000) continue
                // Only the sending counts here: that the PC is alive shows in its own events
                try { request("ping") } catch (_: RemoteException) { } catch (_: IOException) { }
            }
        }
    }

    companion object {
        /** Connects, checks the certificate and logs in. */
        suspend fun open(
            address: HostAddress,
            credentials: Credentials,
            appVersion: String,
            listener: LinkListener,
        ): HostLink {
            val link = connect(address, credentials.certificateHash, listener)
            try {
                link.hello(appVersion)
                val answer = link.request("auth", LOGIN_TIMEOUT) {
                    put("device_id", credentials.deviceId)
                    put("token", Base64.getEncoder().encodeToString(credentials.token))
                }
                link.login = Login(
                    name = cleanName(answer.text("name")),
                    version = answer.text("version"),
                    addresses = answer["addresses"].addressList(),
                    positioner = (answer["positioner"] as? JsonPrimitive)?.booleanOrNull == true,
                )
                link.loggedIn()
                return link
            } catch (e: Throwable) {
                link.close()
                throw e
            }
        }

        /**
         * Pairs with the PC. [certificateHash] is known from a QR code. For a code that was typed in it is null: then the
         * certificate of this connection is taken, and the proof of the PC decides whether it is the right one.
         */
        suspend fun pair(
            address: HostAddress,
            certificateHash: ByteArray?,
            code: String,
            deviceName: String,
            appVersion: String,
        ): PairedWith {
            val link = connect(address, certificateHash, object : LinkListener {})
            link.use {
                val seen = link.connection.certificateHash
                val hello = link.hello(appVersion)
                val hostNonce = hello.bytes("nonce")
                if (hostNonce.size < 16) throw ProtocolException("The nonce is too short")
                val appNonce = ByteArray(32).also { SecureRandom().nextBytes(it) }
                val proof = pairingProof(PairingSide.CLIENT, code, seen, hostNonce, appNonce)
                val answer = link.request("pair", LOGIN_TIMEOUT) {
                    put("device", deviceName)
                    put("nonce", Base64.getEncoder().encodeToString(appNonce))
                    put("proof", Base64.getEncoder().encodeToString(proof))
                }
                val expected = pairingProof(PairingSide.SERVER, code, seen, hostNonce, appNonce)
                if (!MessageDigest.isEqual(expected, answer.bytes("proof"))) {
                    throw RemoteException("wrong_proof", "")
                }
                val id = answer.text("device_id")
                val token = answer.bytes("token")
                if (id.isEmpty() || id.length > 64 || token.size < 16) throw ProtocolException("The answer is incomplete")
                return PairedWith(Credentials(seen, id, token), cleanName(answer.text("name")), answer["addresses"].addressList(), address)
            }
        }

        private suspend fun connect(address: HostAddress, pin: ByteArray?, listener: LinkListener): HostLink =
            HostLink(connectTls(address, pin), address, listener).apply { start() }

        private fun JsonObject.bytes(name: String): ByteArray = try {
            Base64.getDecoder().decode(text(name))
        } catch (_: IllegalArgumentException) {
            throw ProtocolException("$name is not Base64")
        }

        private fun JsonElement?.addressList(): List<String> = try {
            this?.jsonArray.orEmpty().mapNotNull { (it as? JsonPrimitive)?.contentOrNull }
                .mapNotNull { HostAddress.parse(it)?.toString() }.distinct().take(8)
        } catch (_: IllegalArgumentException) {
            emptyList()
        }
    }
}
