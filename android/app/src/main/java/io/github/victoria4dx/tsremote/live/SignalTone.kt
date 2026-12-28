package io.github.victoria4dx.tsremote.live

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import kotlin.math.PI
import kotlin.math.pow
import kotlin.math.sin

/** The pitch for a signal: almost three octaves between 0 and 20 dB, so that a tenth of a decibel can still be heard. */
fun tonePitch(snr: Float): Double = 220.0 * 2.0.pow(snr.coerceIn(0f, 24f) / 7.0)

/**
 * A tone that follows the SNR while a dish is aligned and nobody looks at the phone. Steady with a lock, beeping without
 * one, silent without a level.
 */
class SignalTone {
    @Volatile
    private var target = 0.0

    @Volatile
    private var beeping = false

    @Volatile
    private var running = false

    fun set(snr: Float?, lock: Boolean) {
        target = if (snr == null || snr <= 0f) 0.0 else tonePitch(snr)
        beeping = !lock
    }

    fun start() {
        if (running) return
        running = true
        Thread({ play() }, "tsremote-tone").apply { isDaemon = true }.start()
    }

    fun stop() {
        running = false
    }

    private fun play() {
        val track = try {
            create().apply { play() }
        } catch (_: RuntimeException) {
            // No sound output available: the numbers on the screen are still there
            running = false
            return
        }
        val block = ShortArray(RATE / 50)
        val shape = ToneShape(RATE)
        try {
            while (running) {
                shape.fill(block, target, beeping)
                if (track.write(block, 0, block.size) < 0) break
            }
        } finally {
            running = false
            track.release()
        }
    }

    private fun create(): AudioTrack {
        val format = AudioFormat.Builder().setSampleRate(RATE).setEncoding(AudioFormat.ENCODING_PCM_16BIT)
            .setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build()
        val size = AudioTrack.getMinBufferSize(RATE, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT)
        return AudioTrack.Builder()
            .setAudioAttributes(
                AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build(),
            )
            .setAudioFormat(format)
            .setBufferSizeInBytes(maxOf(size, RATE / 5))
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build()
    }

    private companion object {
        const val RATE = 48_000
    }
}

/** Makes the samples. Pitch and loudness glide, because every jump would crackle. */
internal class ToneShape(private val rate: Int) {
    private var phase = 0.0
    private var pitch = 0.0
    private var loudness = 0.0
    private var position = 0L

    fun fill(block: ShortArray, target: Double, beeping: Boolean) {
        for (i in block.indices) {
            val pause = beeping && position % (rate / 3) >= rate / 6
            val wanted = if (target <= 0.0 || pause) 0.0 else VOLUME
            loudness += (wanted - loudness) / (rate * 0.005)
            if (target > 0) pitch = if (pitch == 0.0) target else pitch + (target - pitch) / (rate * 0.05)
            phase = (phase + 2 * PI * pitch / rate) % (2 * PI)
            block[i] = (sin(phase) * loudness * Short.MAX_VALUE).toInt().toShort()
            position++
        }
    }

    private companion object {
        const val VOLUME = 0.35
    }
}
