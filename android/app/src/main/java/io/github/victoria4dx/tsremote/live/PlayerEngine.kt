package io.github.victoria4dx.tsremote.live

/** How much the player keeps, in milliseconds. */
data class Buffers(
    val min: Int,
    val max: Int,
    val start: Int,
    val afterRebuffer: Int,
    /** The delay the app aims at: above it the player runs a little faster. */
    val target: Int,
    /** More delay than this is not worth catching up: the player starts again at the newest picture. */
    val skip: Int,
) {
    companion object {
        val HOME = Buffers(min = 1_500, max = 5_000, start = 300, afterRebuffer = 600, target = 1_000, skip = 4_000)
        val INTERNET = Buffers(min = 3_000, max = 8_000, start = 1_000, afterRebuffer = 1_500, target = 2_500, skip = 7_000)
    }
}

/** Shows a stream. Used on the main thread only. */
interface PlayerEngine {
    interface Listener {
        /** Pictures or sound are running, or the player waits for more data. */
        fun onPlaying(playing: Boolean)

        fun onVideoSize(width: Int, height: Int, pixelRatio: Float)

        /** The reason is in the log of the device: nobody could do anything with it on the screen. */
        fun onError()

        /** Another app took over the sound, or the headphones were pulled out. */
        fun onSoundTaken()
    }

    var listener: Listener?

    /** Milliseconds between what is shown now and the end of what the player has loaded. */
    val buffered: Long

    /** What this device can play without the help of the PC, in the words of the protocol. */
    val decoders: List<String> get() = emptyList()

    /** Plays [pipe] from its beginning instead of what was there before. */
    fun play(pipe: StreamPipe, buffers: Buffers)

    fun stop()

    fun setMuted(muted: Boolean)

    fun setSpeed(speed: Float)

    fun release()
}
