package io.github.victoria4dx.tsremote.net

import java.io.EOFException
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream

const val FRAME_JSON = 'J'.code
const val FRAME_DATA = 'D'.code

private const val HEADER_SIZE = 5
private const val MAX_DATA = 64 * 1024
private const val MAX_JSON = 2 * 1024 * 1024
private const val MAX_JSON_BEFORE_LOGIN = 64 * 1024
private const val MAX_SENT = 64 * 1024

/** The other side broke the rules of the protocol. The connection cannot be used any further. */
class ProtocolException(message: String) : IOException(message)

class Frame(val type: Int, val data: ByteArray)

/** Reads the frames of one connection. The sizes are checked before any memory is allocated. */
class FrameReader(private val input: InputStream) {
    private val header = ByteArray(HEADER_SIZE)

    /** Before the login only small answers are expected, so an unknown computer cannot make the app allocate much. */
    @Volatile
    var loggedIn = false

    fun read(): Frame {
        readFully(header, HEADER_SIZE)
        val length = (header[0].toLong() and 0xff) or
            ((header[1].toLong() and 0xff) shl 8) or
            ((header[2].toLong() and 0xff) shl 16) or
            ((header[3].toLong() and 0xff) shl 24)
        val type = header[4].toInt() and 0xff
        val limit = when (type) {
            FRAME_JSON -> if (loggedIn) MAX_JSON else MAX_JSON_BEFORE_LOGIN
            FRAME_DATA -> if (loggedIn) MAX_DATA else 0
            else -> throw ProtocolException("Unknown frame type $type")
        }
        if (length > limit) throw ProtocolException("Frame of $length bytes is too long")
        val data = ByteArray(length.toInt())
        readFully(data, data.size)
        return Frame(type, data)
    }

    private fun readFully(buffer: ByteArray, size: Int) {
        var done = 0
        while (done < size) {
            val n = input.read(buffer, done, size - done)
            if (n < 0) throw EOFException("Connection closed")
            done += n
        }
    }
}

/** Writes whole frames; may be used from several threads. */
class FrameWriter(private val output: OutputStream) {
    @Synchronized
    fun writeJson(json: String) {
        val data = json.toByteArray(Charsets.UTF_8)
        if (data.size > MAX_SENT) throw ProtocolException("Request of ${data.size} bytes is too long")
        // One write for header and payload: otherwise the five bytes would travel in a TLS record of their own
        output.write(encodeFrame(FRAME_JSON, data))
        output.flush()
    }
}

internal fun encodeFrame(type: Int, data: ByteArray): ByteArray {
    val frame = ByteArray(HEADER_SIZE + data.size)
    frame[0] = data.size.toByte()
    frame[1] = (data.size ushr 8).toByte()
    frame[2] = (data.size ushr 16).toByte()
    frame[3] = (data.size ushr 24).toByte()
    frame[4] = type.toByte()
    data.copyInto(frame, HEADER_SIZE)
    return frame
}
