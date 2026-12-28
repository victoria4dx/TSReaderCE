package io.github.victoria4dx.tsremote.live

import java.io.InterruptedIOException
import java.util.ArrayDeque
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock

/**
 * Carries one stream from the network to the player. Holds a limited amount: when it is full the network has to wait,
 * and the PC leaves out pictures instead of letting the delay grow.
 */
class StreamPipe(private val capacity: Int = CAPACITY) {
    private val lock = ReentrantLock()
    private val changed = lock.newCondition()
    private val blocks = ArrayDeque<ByteArray>()
    private var offset = 0
    private var queued = 0
    private var closed = false

    /** Bytes that wait for the player. */
    val size: Int get() = lock.withLock { queued }

    val isClosed: Boolean get() = lock.withLock { closed }

    /** Waits while the pipe is full. False when nobody wants the data any more. */
    fun write(data: ByteArray): Boolean = lock.withLock {
        while (!closed && queued >= capacity) changed.await()
        if (closed) return false
        if (data.isNotEmpty()) {
            blocks.add(data)
            queued += data.size
            changed.signalAll()
        }
        true
    }

    /** Waits for data; -1 at the end of the stream. */
    fun read(buffer: ByteArray, position: Int, length: Int): Int = lock.withLock {
        if (length == 0) return 0
        try {
            while (blocks.isEmpty() && !closed) changed.await()
        } catch (_: InterruptedException) {
            Thread.currentThread().interrupt()
            throw InterruptedIOException()
        }
        val block = blocks.peek() ?: return -1
        val count = minOf(length, block.size - offset)
        block.copyInto(buffer, position, offset, offset + count)
        offset += count
        queued -= count
        if (offset == block.size) {
            blocks.remove()
            offset = 0
        }
        changed.signalAll()
        count
    }

    fun close() = lock.withLock {
        closed = true
        blocks.clear()
        offset = 0
        queued = 0
        changed.signalAll()
    }

    companion object {
        /** Two seconds of the best quality. */
        const val CAPACITY = 1_500_000

        /** The same for the original quality of programs with up to 30 Mbit/s. */
        const val CAPACITY_ORIGINAL = 8_000_000
    }
}

/**
 * Finds a place in a running stream where a player can begin: the tables, which the encoder repeats several times a
 * second. The player itself waits for the next complete picture.
 */
class StreamGate {
    private var open = false

    /** The part of [data] from the tables on, empty while they haven't come. */
    fun pass(data: ByteArray): ByteArray {
        if (open) return data
        if (data.size % PACKET != 0 || data.isEmpty() || data[0] != SYNC) {
            // Not cut into packets: the player finds the beginning by itself
            open = true
            return data
        }
        for (start in data.indices step PACKET) {
            val pid = (data[start + 1].toInt() and 0x1f shl 8) or (data[start + 2].toInt() and 0xff)
            val begins = data[start + 1].toInt() and 0x40 != 0
            if (data[start] == SYNC && pid == 0 && begins) {
                open = true
                return if (start == 0) data else data.copyOfRange(start, data.size)
            }
        }
        return ByteArray(0)
    }

    private companion object {
        const val PACKET = 188
        const val SYNC: Byte = 0x47
    }
}
