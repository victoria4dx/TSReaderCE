package io.github.victoria4dx.tsremote.live

import androidx.annotation.OptIn
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.mediacodec.MediaCodecInfo
import androidx.media3.exoplayer.mediacodec.MediaCodecSelector
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@OptIn(UnstableApi::class)
@RunWith(RobolectricTestRunner::class)
class DecoderChoiceTest {
    private var time = 1_000L
    private val choice = DecoderChoice(
        MediaCodecSelector { mime, _, _ ->
            listOf("hardware", "software").map { MediaCodecInfo.newInstance(it, mime, mime, null, it == "hardware", it == "software", false, false, false) }
        },
    ) { time }

    private val names get() = choice.getDecoderInfos("video/avc", false, false).map { it.name }

    @Test
    fun `a decoder that shows nothing goes to the end of the list`() {
        assertEquals(listOf("hardware", "software"), names)
        choice.failed("hardware", shown = false)
        assertEquals(listOf("software", "hardware"), names)
        choice.failed("software", shown = false)
        assertEquals("both failed: the usual order again", listOf("hardware", "software"), names)
    }

    @Test
    fun `one that has shown pictures gets a second try, but not one failure after the other`() {
        choice.failed("hardware", shown = true)
        assertEquals(listOf("hardware", "software"), names)
        time += 60_000
        choice.failed("hardware", shown = true)
        assertEquals("a disturbed stream now and then is no reason", listOf("hardware", "software"), names)
        time += 5_000
        choice.failed("hardware", shown = true)
        assertEquals(listOf("software", "hardware"), names)
    }
}
