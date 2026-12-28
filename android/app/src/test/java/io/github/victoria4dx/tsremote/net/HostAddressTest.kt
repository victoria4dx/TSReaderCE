package io.github.victoria4dx.tsremote.net

import java.net.InetAddress
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class HostAddressTest {
    @Test
    fun `reads all ways to write an address`() {
        assertEquals(HostAddress("192.168.1.20", 14390), HostAddress.parse(" 192.168.1.20 "))
        assertEquals(HostAddress("home.example.org", 443), HostAddress.parse("home.example.org:443"))
        assertEquals(HostAddress("fe80::1%wlan0", 14390), HostAddress.parse("fe80::1%wlan0"))
        assertEquals(HostAddress("2001:db8::2", 5), HostAddress.parse("[2001:db8::2]:5"))
        assertEquals("[2001:db8::2]:5", HostAddress("2001:db8::2", 5).toString())
        assertEquals("pc", HostAddress("pc").display())
    }

    @Test
    fun `refuses what is no address`() {
        for (text in listOf("", " ", "a b", "http://pc", "pc:", "pc:0", "pc:70000", "pc:x", "[::1", "[::1]x", "-pc", "pc/", ":14390", "user@pc")) assertNull(text, HostAddress.parse(text))
    }

    @Test
    fun `knows the home network`() {
        for (ip in listOf("192.168.1.2", "10.0.2.2", "172.20.0.1", "169.254.3.4", "127.0.0.1", "::1", "fe80::1", "fd12::1")) assertTrue(ip, InetAddress.getByName(ip).isHome())
        for (ip in listOf("8.8.8.8", "172.32.0.1", "2001:db8::1")) assertFalse(ip, InetAddress.getByName(ip).isHome())
    }
}
