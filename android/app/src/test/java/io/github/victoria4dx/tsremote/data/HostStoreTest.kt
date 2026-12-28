package io.github.victoria4dx.tsremote.data

import io.github.victoria4dx.tsremote.net.Credentials
import io.github.victoria4dx.tsremote.net.HostAddress
import io.github.victoria4dx.tsremote.net.PairedWith
import java.io.File
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/** Stands in for the Keystore: the JVM doesn't have one. */
class TestCipher : TokenCipher {
    var lost = false
    override fun encrypt(plain: ByteArray, context: ByteArray) = ByteArray(plain.size) { (plain[it].toInt() xor 0x5a).toByte() } + context
    override fun decrypt(sealed: ByteArray, context: ByteArray): ByteArray? {
        val size = sealed.size - context.size
        if (lost || size < 0 || !sealed.copyOfRange(size, sealed.size).contentEquals(context)) return null
        return ByteArray(size) { (sealed[it].toInt() xor 0x5a).toByte() }
    }
}

class HostStoreTest {
    @get:Rule
    val folder = TemporaryFolder()

    private val cipher = TestCipher()
    private lateinit var file: File
    private lateinit var store: HostStore
    private val token = ByteArray(32) { (it + 1).toByte() }

    @Before
    fun setUp() {
        file = File(folder.root, "pcs.json")
        store = HostStore(file, cipher)
    }

    private fun paired(id: String, certificate: Int = 1, name: String = "PC", vararg addresses: String) =
        PairedWith(Credentials(ByteArray(32) { certificate.toByte() }, id, token), name, addresses.toList())

    @Test
    fun `finds everything again after a restart, and no token in the file`() {
        store.add(paired("a", addresses = arrayOf("192.168.1.2:14390")), HostAddress("home.example.org"))
        val again = HostStore(file, cipher)
        assertEquals(listOf(HostAddress("192.168.1.2"), HostAddress("home.example.org")), again.hosts.value.single().allAddresses)
        assertArrayEquals(token, again.credentials("a")!!.token)
        assertFalse(file.readText().contains(java.util.Base64.getEncoder().encodeToString(token)))
    }

    @Test
    fun `the same PC paired again replaces the old entry and keeps the own address`() {
        store.add(paired("a"), HostAddress("home.example.org"))
        store.add(paired("b", addresses = arrayOf("10.0.0.1:14390")), null)
        val host = store.hosts.value.single()
        assertEquals("b", host.id)
        assertEquals("home.example.org:14390", host.ownAddress)
        store.add(paired("c", certificate = 2), null)
        assertEquals(2, store.hosts.value.size)
        store.remove("b")
        assertEquals(listOf("c"), HostStore(file, cipher).hosts.value.map { it.id })
    }

    @Test
    fun `damaged files and lost keys don't stop the app`() {
        store.add(paired("a"), null)
        cipher.lost = true
        assertNull(store.credentials("a"))
        assertNull(store.credentials("unknown"))
        file.writeText("{\"hosts\":[{")
        assertTrue(HostStore(file, cipher).hosts.value.isEmpty())
    }
}
