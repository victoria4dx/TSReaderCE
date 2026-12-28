package io.github.victoria4dx.tsremote.net

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.EOFException
import java.io.InputStream
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

class FramesTest {
    private fun header(length: Long, type: Char) =
        byteArrayOf(length.toByte(), (length shr 8).toByte(), (length shr 16).toByte(), (length shr 24).toByte(), type.code.toByte())

    private fun reader(vararg parts: ByteArray, loggedIn: Boolean = true) =
        FrameReader(ByteArrayInputStream(parts.fold(ByteArray(0)) { a, b -> a + b })).apply { this.loggedIn = loggedIn }

    @Test
    fun `writes the length in little endian and counts bytes, not letters`() {
        val out = ByteArrayOutputStream()
        FrameWriter(out).writeJson("{\"a\":\"ü\"}")
        assertArrayEquals(header(10, 'J') + "{\"a\":\"ü\"}".toByteArray(), out.toByteArray())
    }

    @Test
    fun `reads frames that arrive in small pieces`() {
        val bytes = encodeFrame(FRAME_JSON, "{}".toByteArray()) + encodeFrame(FRAME_DATA, ByteArray(65_424) { it.toByte() })
        val slow = object : InputStream() {
            private val all = ByteArrayInputStream(bytes)
            override fun read() = all.read()
            override fun read(b: ByteArray, off: Int, len: Int) = all.read(b, off, minOf(len, 7))
        }
        val reader = FrameReader(slow).apply { loggedIn = true }
        assertEquals("{}", reader.read().data.decodeToString())
        val data = reader.read()
        assertEquals(FRAME_DATA, data.type)
        assertEquals(65_424, data.data.size)
        assertThrows(EOFException::class.java) { reader.read() }
    }

    @Test
    fun `refuses frames that are too long, before their content`() {
        assertThrows(ProtocolException::class.java) { reader(header(2L * 1024 * 1024 + 1, 'J')).read() }
        assertThrows(ProtocolException::class.java) { reader(header(0xffffffffL, 'J')).read() }
        assertThrows(ProtocolException::class.java) { reader(header(64L * 1024 + 1, 'D')).read() }
    }

    @Test
    fun `allows an unknown computer only small answers`() {
        assertThrows(ProtocolException::class.java) { reader(header(64L * 1024 + 1, 'J'), loggedIn = false).read() }
        assertThrows(ProtocolException::class.java) { reader(header(188, 'D'), ByteArray(188), loggedIn = false).read() }
    }

    @Test
    fun `refuses unknown types and requests that are too long`() {
        assertThrows(ProtocolException::class.java) { reader(header(0, 'X')).read() }
        assertThrows(ProtocolException::class.java) { FrameWriter(ByteArrayOutputStream()).writeJson("x".repeat(64 * 1024 + 1)) }
    }
}
