package io.github.victoria4dx.tsremote.live

import android.net.Uri
import androidx.annotation.OptIn
import androidx.media3.common.C
import androidx.media3.common.util.UnstableApi
import androidx.media3.datasource.BaseDataSource
import androidx.media3.datasource.DataSource
import androidx.media3.datasource.DataSpec
import java.io.IOException

/**
 * Feeds the player from a [StreamPipe]. Neither the length nor another position than the running one exists, so the player
 * never seeks. A pipe can be read once: a second attempt of the player gets an error instead of the middle of a stream.
 */
@OptIn(UnstableApi::class)
class StreamDataSource(private val pipe: StreamPipe) : BaseDataSource(/* isNetwork = */ true) {
    private var uri: Uri? = null

    override fun open(dataSpec: DataSpec): Long {
        if (pipe.isClosed || dataSpec.position != 0L) throw IOException("The stream has gone on")
        transferInitializing(dataSpec)
        uri = dataSpec.uri
        transferStarted(dataSpec)
        return C.LENGTH_UNSET.toLong()
    }

    override fun read(buffer: ByteArray, offset: Int, length: Int): Int {
        val count = pipe.read(buffer, offset, length)
        if (count < 0) return C.RESULT_END_OF_INPUT
        bytesTransferred(count)
        return count
    }

    override fun getUri(): Uri? = uri

    override fun close() {
        if (uri == null) return
        uri = null
        transferEnded()
    }

    class Factory(private val pipe: StreamPipe) : DataSource.Factory {
        override fun createDataSource(): DataSource = StreamDataSource(pipe)
    }

    companion object {
        val STREAM_URI: Uri = Uri.parse("tsreader-live://stream")
    }
}
