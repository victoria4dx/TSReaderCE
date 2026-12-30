package io.github.victoria4dx.tsremote.host

import io.github.victoria4dx.tsremote.net.Credentials
import io.github.victoria4dx.tsremote.net.HostAddress
import io.github.victoria4dx.tsremote.net.HostLink
import io.github.victoria4dx.tsremote.net.LinkListener
import io.github.victoria4dx.tsremote.net.OtherCertificateException
import io.github.victoria4dx.tsremote.net.PairedWith
import io.github.victoria4dx.tsremote.net.RemoteException
import java.io.IOException
import java.util.concurrent.CopyOnWriteArrayList
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.put
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.Timeout

/** The network code against the mock host: TLS with the pinned certificate, pairing, login, requests, events. */
class HostLinkTest {
    @get:Rule
    val limit: Timeout = Timeout.seconds(90)

    private lateinit var host: MockHost
    private lateinit var address: HostAddress

    @Before
    fun setUp() {
        MockHost.assumePossible()
        host = MockHost("1.8m Ku-V (99W)")
        address = HostAddress("127.0.0.1", host.port)
    }

    @After
    fun tearDown() { if (::host.isInitialized) host.close() }

    private suspend fun pair(code: String = TEST_CODE, pin: ByteArray? = null) = HostLink.pair(address, pin, code, "Test phone", "1.0")

    private suspend fun open(paired: PairedWith, listener: LinkListener = object : LinkListener {}, credentials: Credentials = paired.credentials) =
        HostLink.open(address, credentials, "1.0", listener)

    private suspend fun refusal(action: suspend () -> Unit): String = try {
        action()
        "nothing"
    } catch (e: RemoteException) {
        e.code
    }

    @Test
    fun `pairs with a typed code and with a QR code, and logs in`() = runBlocking {
        val typed = pair()
        assertEquals("Test PC", typed.name)
        assertEquals(listOf(host.address), typed.addresses)
        assertArrayEquals(host.link.certificateHash, typed.credentials.certificateHash)
        val scanned = pair(pin = host.link.certificateHash)
        for (paired in listOf(typed, scanned)) open(paired).use {
            assertTrue(it.home)
            assertTrue(it.login.positioner)
            assertEquals("2.9.1", it.login.version)
        }
    }

    @Test
    fun `another certificate gets neither proof nor token`() = runBlocking {
        val paired = pair()
        val other = ByteArray(32) { 1 }
        host.tell("clear_log")
        try { pair(pin = other); fail() } catch (_: OtherCertificateException) { }
        try { open(paired, credentials = Credentials(other, paired.credentials.deviceId, paired.credentials.token)); fail() } catch (_: OtherCertificateException) { }
        assertEquals(emptyList<Any>(), host.log("hello", "pair", "auth"))
    }

    @Test
    fun `stores nothing when the host doesn't know the code itself`() = runBlocking {
        host.tell("false_proof", "on" to true)
        assertEquals("wrong_proof", refusal { pair() })
    }

    @Test
    fun `wrong codes are refused and block the pairing after five times`() = runBlocking {
        repeat(5) { assertEquals("wrong_code", refusal { pair(code = "000000000000") }) }
        assertEquals("pairing_off", refusal { pair() })
    }

    @Test
    fun `a device that was removed on the PC is told so`() = runBlocking {
        val paired = pair()
        host.tell("forget")
        assertEquals("auth", refusal { open(paired).close() })
    }

    @Test
    fun `answers find their questions, whatever order they come in`() = runBlocking {
        host.tell("delay", "cmd" to "profiles", "seconds" to 0.4)
        val events = CopyOnWriteArrayList<String>()
        val listener = object : LinkListener { override fun onEvent(name: String, event: JsonObject) { events += name } }
        open(pair(), listener).use { link ->
            val order = CopyOnWriteArrayList<String>()
            val slow = async { link.request("profiles").also { order += "profiles" } }
            delay(50)
            awaitAll(*Array(20) { async { link.request("instances") } })
            order += "instances"
            assertTrue(slow.await().containsKey("profiles"))
            assertEquals(listOf("instances", "profiles"), order)
            assertEquals("unknown_command", refusal { link.request("attach") { put("instance", 0) }; host.tell("start", "profile" to "Antenna"); link.request("nonsense") }.replace("not_attached", "unknown_command"))
        }
        await("an event about the new instance") { "instances" in events }
    }

    @Test
    fun `a late answer is a timeout, and doesn't disturb the next one`() = runBlocking {
        host.tell("delay", "cmd" to "profiles", "seconds" to 0.5)
        open(pair()).use { link ->
            assertEquals("timeout", refusal { link.request("profiles", timeout = 100) })
            assertTrue(link.request("instances").containsKey("instances"))
            delay(600)
            assertTrue(link.request("instances").containsKey("instances"))
        }
    }

    @Test
    fun `everybody who waits hears about the end of the connection`() = runBlocking {
        host.tell("delay", "cmd" to "profiles", "seconds" to 5)
        val link = open(pair())
        launch { delay(200); host.tell("drop") }
        withTimeout(3_000) {
            try { link.request("profiles"); fail() } catch (_: IOException) { }
            link.closed.await()
            try { link.request("ping"); fail() } catch (_: IOException) { }
        }
    }
}
