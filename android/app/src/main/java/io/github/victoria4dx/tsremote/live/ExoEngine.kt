package io.github.victoria4dx.tsremote.live

import android.content.Context
import android.media.MediaCodecInfo.CodecProfileLevel
import android.os.SystemClock
import android.util.Log
import android.view.SurfaceView
import androidx.annotation.OptIn
import androidx.media3.common.AudioAttributes
import androidx.media3.common.C
import androidx.media3.common.MediaItem
import androidx.media3.common.MimeTypes
import androidx.media3.common.PlaybackException
import androidx.media3.common.PlaybackParameters
import androidx.media3.common.Player
import androidx.media3.common.VideoSize
import androidx.media3.common.util.TimestampAdjuster
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.DefaultLoadControl
import androidx.media3.exoplayer.DefaultRenderersFactory
import androidx.media3.exoplayer.ExoPlaybackException
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.mediacodec.MediaCodecDecoderException
import androidx.media3.exoplayer.mediacodec.MediaCodecInfo
import androidx.media3.exoplayer.mediacodec.MediaCodecSelector
import androidx.media3.exoplayer.source.ProgressiveMediaSource
import androidx.media3.exoplayer.upstream.DefaultLoadErrorHandlingPolicy
import androidx.media3.extractor.Extractor
import androidx.media3.extractor.ExtractorsFactory
import androidx.media3.extractor.text.SubtitleParser
import androidx.media3.extractor.ts.DefaultTsPayloadReaderFactory
import androidx.media3.extractor.ts.TsExtractor
import java.util.concurrent.ConcurrentHashMap

/** One extractor and nothing to choose from: the player doesn't have to guess what kind of file it is. */
@OptIn(UnstableApi::class)
internal fun streamExtractors() = ExtractorsFactory {
    arrayOf<Extractor>(
        TsExtractor(
            TsExtractor.MODE_SINGLE_PMT,
            /* extractorFlags = */ 0,
            SubtitleParser.Factory.UNSUPPORTED,
            TimestampAdjuster(0),
            // Broadcasters often begin a group with a picture that isn't an IDR one
            DefaultTsPayloadReaderFactory(DefaultTsPayloadReaderFactory.FLAG_ALLOW_NON_IDR_KEYFRAMES),
            TsExtractor.DEFAULT_TIMESTAMP_SEARCH_BYTES,
        ),
    )
}

/** A decoder that shows pictures, but fails twice within this time, isn't a good one either. */
private const val DECODER_PATIENCE = 30_000L

/**
 * Remembers decoders that failed: the next try takes another one, usually the software decoder of Android. The decoders of
 * some devices refuse certain streams, although Android lists them as able to play these.
 */
@OptIn(UnstableApi::class)
internal class DecoderChoice(
    private val all: MediaCodecSelector = MediaCodecSelector.DEFAULT,
    private val now: () -> Long = SystemClock::elapsedRealtime,
) : MediaCodecSelector {
    private val avoided: MutableSet<String> = ConcurrentHashMap.newKeySet()
    private val lastFailure = HashMap<String, Long>()

    override fun getDecoderInfos(mimeType: String, secure: Boolean, tunneling: Boolean): List<MediaCodecInfo> =
        all.getDecoderInfos(mimeType, secure, tunneling).sortedBy { it.name in avoided }

    /** [shown]: there was a picture before, so the stream may be the reason, too. */
    fun failed(name: String, shown: Boolean) {
        val before = lastFailure.put(name, now())
        if (!shown || before != null && now() - before < DECODER_PATIENCE) avoided += name
    }
}

/** What the decoders of the device can play, see `decoders` in the protocol. */
@OptIn(UnstableApi::class)
internal fun knownDecoders(all: MediaCodecSelector = MediaCodecSelector.DEFAULT): List<String> {
    fun infos(mimeType: String) = try { all.getDecoderInfos(mimeType, false, false) } catch (_: Exception) { emptyList() }
    fun has(mimeType: String, vararg profiles: Int) = infos(mimeType).any { info -> info.profileLevels.any { it.profile in profiles } }
    return buildList {
        if (infos(MimeTypes.VIDEO_H264).isNotEmpty()) add("h264")
        if (has(MimeTypes.VIDEO_H264, CodecProfileLevel.AVCProfileHigh10, CodecProfileLevel.AVCProfileHigh422, CodecProfileLevel.AVCProfileHigh444)) add("h264-10")
        if (has(MimeTypes.VIDEO_H264, CodecProfileLevel.AVCProfileHigh422, CodecProfileLevel.AVCProfileHigh444)) add("h264-422")
        if (infos(MimeTypes.VIDEO_H265).isNotEmpty()) add("hevc")
        if (has(MimeTypes.VIDEO_H265, CodecProfileLevel.HEVCProfileMain10, CodecProfileLevel.HEVCProfileMain10HDR10, CodecProfileLevel.HEVCProfileMain10HDR10Plus)) add("hevc-10")
        if (infos(MimeTypes.VIDEO_MPEG2).isNotEmpty()) add("mpeg2")
        if (infos(MimeTypes.AUDIO_AAC).isNotEmpty()) add("aac")
        if (infos(MimeTypes.AUDIO_AC3).isNotEmpty()) add("ac3")
        if (infos(MimeTypes.AUDIO_E_AC3).isNotEmpty()) add("eac3")
        if (infos(MimeTypes.AUDIO_MPEG_L2).isNotEmpty()) add("mp2")
    }
}

/** [PlayerEngine] with ExoPlayer. */
@OptIn(UnstableApi::class)
class ExoEngine(private val context: Context) : PlayerEngine {
    override var listener: PlayerEngine.Listener? = null

    private var player: ExoPlayer? = null
    private var buffers: Buffers? = null
    private var surface: SurfaceView? = null
    private var muted = false
    private var speed = 1f
    private val choice = DecoderChoice()
    private var shown = false

    override val buffered: Long get() = player?.totalBufferedDuration ?: 0

    override val decoders: List<String> by lazy { knownDecoders() }

    /** The view the pictures go to. It may change while the stream runs, for example when the phone is unfolded. */
    fun showOn(view: SurfaceView) {
        if (surface === view) return
        surface = view
        player?.setVideoSurfaceView(view)
    }

    fun hideFrom(view: SurfaceView) {
        if (surface !== view) return
        surface = null
        player?.clearVideoSurfaceView(view)
    }

    override fun play(pipe: StreamPipe, buffers: Buffers) {
        // The buffer sizes are fixed when a player is made
        if (player != null && this.buffers != buffers) release()
        this.buffers = buffers
        val player = player ?: create(buffers).also { player = it }
        val source = ProgressiveMediaSource.Factory(StreamDataSource.Factory(pipe), streamExtractors())
            .setLoadErrorHandlingPolicy(DefaultLoadErrorHandlingPolicy(/* minimumLoadableRetryCount = */ 0))
            .createMediaSource(MediaItem.fromUri(StreamDataSource.STREAM_URI))
        setSpeed(1f)
        shown = false
        player.setMediaSource(source)
        player.prepare()
        player.playWhenReady = true
    }

    override fun stop() {
        player?.stop()
        player?.clearMediaItems()
    }

    override fun setMuted(muted: Boolean) {
        this.muted = muted
        player?.let(::applySound)
    }

    override fun setSpeed(speed: Float) {
        if (this.speed == speed) return
        this.speed = speed
        player?.playbackParameters = PlaybackParameters(speed)
    }

    override fun release() {
        player?.release()
        player = null
        speed = 1f
    }

    private fun create(buffers: Buffers): ExoPlayer {
        val control = DefaultLoadControl.Builder()
            .setBufferDurationsMs(buffers.min, buffers.max, buffers.start, buffers.afterRebuffer)
            .setPrioritizeTimeOverSizeThresholds(true)
            .build()
        val renderers = DefaultRenderersFactory(context).setEnableDecoderFallback(true).setMediaCodecSelector(choice)
        val player = ExoPlayer.Builder(context, renderers)
            .setLoadControl(control)
            .setHandleAudioBecomingNoisy(true)
            .build()
        applySound(player)
        surface?.let(player::setVideoSurfaceView)
        player.addListener(object : Player.Listener {
            override fun onIsPlayingChanged(isPlaying: Boolean) {
                listener?.onPlaying(isPlaying)
            }

            override fun onVideoSizeChanged(size: VideoSize) {
                if (size.width > 0 && size.height > 0) {
                    listener?.onVideoSize(size.width, size.height, size.pixelWidthHeightRatio)
                }
            }

            override fun onPlayerError(error: PlaybackException) {
                val decoder = ((error as? ExoPlaybackException)?.cause as? MediaCodecDecoderException)?.codecInfo?.name
                Log.w("TSRemote", "Player, decoder $decoder", error)
                if (decoder != null) choice.failed(decoder, shown)
                listener?.onError()
            }

            override fun onRenderedFirstFrame() { shown = true }

            override fun onPlayWhenReadyChanged(playWhenReady: Boolean, reason: Int) {
                if (playWhenReady) return
                if (reason == Player.PLAY_WHEN_READY_CHANGE_REASON_AUDIO_FOCUS_LOSS ||
                    reason == Player.PLAY_WHEN_READY_CHANGE_REASON_AUDIO_BECOMING_NOISY
                ) {
                    listener?.onSoundTaken()
                    // A live picture has no pause: it goes on without sound
                    player.play()
                }
            }
        })
        return player
    }

    /** Without sound the app doesn't take it away from others either. */
    private fun applySound(player: ExoPlayer) {
        val attributes = AudioAttributes.Builder().setUsage(C.USAGE_MEDIA).setContentType(C.AUDIO_CONTENT_TYPE_MOVIE).build()
        player.setAudioAttributes(attributes, !muted)
        player.volume = if (muted) 0f else 1f
    }
}
