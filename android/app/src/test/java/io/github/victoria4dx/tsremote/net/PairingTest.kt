package io.github.victoria4dx.tsremote.net

import java.util.Base64
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class PairingTest {
    private val hash = ByteArray(32) { it.toByte() }
    private val fingerprint = Base64.getUrlEncoder().withoutPadding().encodeToString(hash)

    private fun hex(data: ByteArray) = data.joinToString("") { "%02x".format(it) }

    /** The expected values come from another implementation (hmac of Python). */
    @Test
    fun `makes the proofs of the protocol`() {
        val host = ByteArray(32) { (100 + it).toByte() }
        val app = ByteArray(32) { (200 + it).toByte() }
        assertEquals(CLIENT_PROOF, hex(pairingProof(PairingSide.CLIENT, "ABCDEFGHJKMN", hash, host, app)))
        assertEquals(SERVER_PROOF, hex(pairingProof(PairingSide.SERVER, "ABCDEFGHJKMN", hash, host, app)))
    }

    @Test
    fun `reads a code however it is typed`() {
        assertEquals("ABCDEFGH1K0N", normalizePairingCode(" abcd-efgh lkon\n"))
        assertEquals("111000", normalizePairingCode("iIl-oO0"))
        assertTrue(isPairingCode("ABCDEFGHJKMN"))
        assertFalse(isPairingCode("ABCDEFGHJKM"))
        assertFalse(isPairingCode("ABCDEFGHJKMU"))
        assertEquals("ABCD-EF", formatPairingCode("ABCDEF"))
        assertEquals("ABCD-EFGH-JKMN", formatPairingCode("ABCDEFGHJKMN"))
    }

    @Test
    fun `reads the link of the QR code`() {
        val link = PairingLink.parse("tsreader://pair?v=1&c=ABCD-EFGH-JKMN&f=$fingerprint&p=15000&a=192.168.1.20,home.example.org:14390,[fd00::1]:1&n=Living%20room+1&x=new").link!!
        assertEquals("ABCDEFGHJKMN", link.code)
        assertArrayEquals(hash, link.certificateHash)
        assertEquals(listOf(HostAddress("192.168.1.20", 15000), HostAddress("home.example.org"), HostAddress("fd00::1", 1)), link.addresses)
        assertEquals("Living room+1", link.name)
    }

    @Test
    fun `tells what is wrong with a link`() {
        fun problem(text: String) = PairingLink.parse(text).also { assertNull(it.link) }.problem
        assertEquals(PairingLink.Problem.NOT_A_LINK, problem("https://example.org/?v=1"))
        assertEquals(PairingLink.Problem.NOT_A_LINK, problem("tsreader://pair?v=1&n=" + "a".repeat(3000)))
        assertEquals(PairingLink.Problem.OTHER_VERSION, problem("tsreader://pair?v=2&c=1"))
        val good = "tsreader://pair?v=1&c=ABCDEFGHJKMN&f=$fingerprint&a=10.0.0.1"
        assertNull(PairingLink.parse(good).problem)
        for (bad in listOf(good.replace("JKMN", "JKM"), good.replace("&f=", "&f=AAAA"), good.replace("&f=", "&f=%"), good.replace("10.0.0.1", ""), good.replace("10.0.0.1", "a b"), "$good&p=0", "$good&n=%zz")) {
            assertEquals(bad, PairingLink.Problem.DAMAGED, problem(bad))
        }
    }

    @Test
    fun `cleans names that come from outside`() {
        assertEquals("PC name", cleanName(" PC\u0000 na\u202Eme\n"))
        assertEquals(64, cleanName("x".repeat(500)).length)
    }

    private companion object {
        const val CLIENT_PROOF = "77b12dc8976ace4c729e6bddae036687b3a7b89b1045ccdb4267763a5e500992"
        const val SERVER_PROOF = "2a9c2b1d0a57ce18bc420d6e6d50f7dd1571fbba815698cd1c3b5a1787b079f9"
    }
}
