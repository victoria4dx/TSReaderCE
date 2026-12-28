package io.github.victoria4dx.tsremote.live

import kotlin.concurrent.thread
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class StreamPipeTest {
    @Test(timeout = 20_000)
    fun `carries everything in order, also through small reads`() {
        val pipe = StreamPipe(capacity = 5_000)
        val data = ByteArray(200_000) { (it * 7).toByte() }
        val writer = thread {
            var at = 0
            while (at < data.size) { val n = minOf(1_316, data.size - at); pipe.write(data.copyOfRange(at, at + n)); at += n }
        }
        val got = ByteArray(data.size)
        var at = 0
        while (at < got.size) at += pipe.read(got, at, minOf(777, got.size - at))
        writer.join()
        assertArrayEquals(data, got)
        assertEquals(0, pipe.size)
    }

    @Test(timeout = 5_000)
    fun `holds up the writer when it is full and lets it go when it is closed`() {
        val pipe = StreamPipe(capacity = 100)
        assertTrue(pipe.write(ByteArray(100)))
        var result = true
        val writer = thread { result = pipe.write(ByteArray(10)) }
        writer.join(200)
        assertTrue(writer.isAlive)
        pipe.close()
        writer.join()
        assertFalse(result)
        assertEquals(-1, pipe.read(ByteArray(10), 0, 10))
    }

    @Test
    fun `the gate opens at the tables`() {
        fun packet(pid: Int, start: Boolean, mark: Int) = ByteArray(188).also {
            it[0] = 0x47; it[1] = ((if (start) 0x40 else 0) or (pid shr 8)).toByte(); it[2] = pid.toByte(); it[4] = mark.toByte()
        }
        val gate = StreamGate()
        assertEquals(0, gate.pass(packet(256, true, 1) + packet(0, false, 2)).size)
        val passed = gate.pass(packet(256, true, 3) + packet(0, true, 4) + packet(4096, true, 5))
        assertEquals(376, passed.size)
        assertEquals(4, passed[4].toInt())
        assertEquals(188, gate.pass(packet(256, false, 6)).size)
    }

    @Test
    fun `keeps the delay small without jumping back and forth`() {
        val home = Buffers.HOME
        fun step(delay: Long) = LiveController.nextStep(delay, home)
        assertEquals(LiveController.Step.NORMAL, step(400))
        assertEquals(LiveController.Step.NORMAL, step(home.target.toLong()))
        assertEquals(LiveController.Step.KEEP, step(home.target + 300L))
        assertEquals(LiveController.Step.FASTER, step(home.target * 2L))
        assertEquals(LiveController.Step.SKIP, step(home.skip + 1L))
        for (b in listOf(Buffers.HOME, Buffers.INTERNET)) {
            // What ExoPlayer demands of the numbers
            assertTrue(b.min >= b.start && b.min >= b.afterRebuffer && b.max >= b.min)
            assertTrue(b.skip <= b.max && b.target * 3 / 2 < b.skip)
        }
    }

    @Test
    fun `the tone rises with the signal and never crackles`() {
        assertTrue(tonePitch(8.1f) > tonePitch(8f))
        assertEquals(220.0, tonePitch(-3f), 0.001)
        assertTrue(tonePitch(99f) < 3_000)
        val shape = ToneShape(48_000)
        val block = ShortArray(48_000)
        shape.fill(block, 440.0, beeping = true)
        val jump = (1 until block.size).maxOf { kotlin.math.abs(block[it] - block[it - 1]) }
        assertTrue("jump of $jump", jump < 1_200)
        assertTrue(block.count { it.toInt() == 0 } > 10_000)
    }
}
