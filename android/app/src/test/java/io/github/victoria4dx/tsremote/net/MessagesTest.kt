package io.github.victoria4dx.tsremote.net

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class MessagesTest {
    private fun status(json: String) = parseObject(json.toByteArray()).decode(Status.serializer())

    @Test
    fun `reads a status with unknown, missing and empty fields`() {
        val s = status("""{"instance":7,"lock":null,"snr":4.2,"rf":null,"future":{"a":[1]},"tuning":{"kind":"satellite","frequency":12140.5,"symbol_rate":29994},"can":{"scan":true},"program":null}""")
        assertEquals(7, s.instance)
        assertNull(s.lock)
        assertEquals(4.2, s.snr!!, 0.0)
        assertNull(s.rf)
        assertFalse(s.rough)
        assertTrue(status("""{"rf":-42,"snr":12.0,"rough":true}""").rough)
        assertEquals(12140.5, s.tuning.frequency, 0.0)
        assertTrue(s.can.scan)
        assertEquals(0, s.program)
    }

    @Test
    fun `an answer that can't be understood is an error of the PC, not a crash`() {
        val e = assertThrows(RemoteException::class.java) { status("""{"instance":"seven"}""") }
        assertEquals("bad_answer", e.code)
        assertThrows(RemoteException::class.java) { null.decode(Status.serializer()) }
        assertThrows(ProtocolException::class.java) { parseObject("[1]".toByteArray()) }
        assertThrows(ProtocolException::class.java) { parseObject("{".toByteArray()) }
    }

    @Test
    fun `takes the holders of a tuner as numbers and as objects`() {
        fun holders(json: String) = RemoteException("tuner_in_use", "", parseObject(json.toByteArray())).instances
        assertEquals(listOf(1, 2), holders("""{"instances":[1,2]}"""))
        assertEquals(listOf(3), holders("""{"instances":[{"instance":3,"title":"x"}]}"""))
        assertEquals(emptyList<Int>(), holders("""{"instances":7}"""))
        assertEquals(emptyList<Int>(), holders("""{}"""))
    }

    @Test
    fun `adds up the rates of a program`() {
        assertEquals(5L, Program(pids = listOf(Pid(rate = 2), Pid(), Pid(rate = 3))).rate)
        assertNull(Program(pids = listOf(Pid())).rate)
    }

    @Test
    fun `satellites go up in both directions`() {
        val list = listOf(Satellite(0, "a", 131.0, true), Satellite(1, "b", 58.0, true), Satellite(2, "c", 97.0, true), Satellite(3, "d", 19.2, false), Satellite(4, "e", 5.0, false))
        assertEquals(listOf("e", "d", "b", "c", "a"), list.inOrder().map { it.name })
    }
}
