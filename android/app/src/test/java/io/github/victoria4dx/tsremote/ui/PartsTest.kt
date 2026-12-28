package io.github.victoria4dx.tsremote.ui

import com.google.zxing.BarcodeFormat
import com.google.zxing.qrcode.QRCodeWriter
import io.github.victoria4dx.tsremote.net.ScanItem
import io.github.victoria4dx.tsremote.net.Status
import io.github.victoria4dx.tsremote.session.Sample
import io.github.victoria4dx.tsremote.session.SignalHistory
import io.github.victoria4dx.tsremote.ui.pages.decodeQrCode
import io.github.victoria4dx.tsremote.ui.panes.ScanOrder
import io.github.victoria4dx.tsremote.ui.panes.sortedScan
import io.github.victoria4dx.tsremote.ui.parts.scaleStep
import io.github.victoria4dx.tsremote.ui.parts.snrScale
import io.github.victoria4dx.tsremote.ui.parts.spoken
import java.util.Locale
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

class PartsTest {
    private val before = Locale.getDefault()

    @Before
    fun english() = Locale.setDefault(Locale.US)

    @After
    fun back() = Locale.setDefault(before)

    @Test
    fun `writes numbers the way they are read`() {
        assertEquals("12140", Format.frequency(12140.0))
        assertEquals("12139.7", Format.frequency(12139.7))
        assertEquals("59.4 Mbit/s", Format.rate(59_400_000))
        assertEquals("384 kbit/s", Format.rate(383_900))
        assertEquals("1.25 GB", Format.size(1_250_000_000))
        assertEquals("1:02:03", Format.duration(3_723))
        assertEquals("0:09", Format.duration(9))
        assertEquals("99.0° W", Format.orbital(99.0, true))
        assertEquals(12.5, Format.parse(" 12,5 ")!!, 0.0)
        for (bad in listOf("", "x", "NaN", "1e999")) assertNull(bad, Format.parse(bad))
        Locale.setDefault(Locale.GERMANY)
        assertEquals("16,2", Format.decimal(16.2))
        for (language in listOf("de", "ar-EG", "fa", "hi-u-nu-deva", "en")) {
            Locale.setDefault(Locale.forLanguageTag(language))
            assertEquals(language, 119.5, Format.parse(Format.decimal(119.5))!!, 0.0)
        }
    }

    @Test
    fun `an estimate says so and has no decimal places`() {
        assertEquals("~12", Format.level(12.0, true))
        assertEquals("~-42", Format.level(-42.0, true, 0))
        assertEquals("12.3", Format.level(12.3, false))
        assertEquals("-32", Format.level(-32.0, false, 0))
        assertEquals("~+10", Format.margin(10.0, true))
        assertEquals("+4.2", Format.margin(4.2, false))
    }

    @Test
    fun `knows a signal that is about to break up`() {
        assertEquals(SignalLevel.UNKNOWN, null.signalLevel)
        assertEquals(SignalLevel.NONE, Status(lock = false, margin = 5.0).signalLevel)
        assertEquals(SignalLevel.WEAK, Status(lock = true, margin = 0.4).signalLevel)
        assertEquals(SignalLevel.GOOD, Status(lock = true).signalLevel)
    }

    @Test
    fun `the scale of the graph holds all values and is never too narrow`() {
        for (values in listOf(listOf(0f), listOf(16.2f, 16.3f), listOf(0.2f, 22f), listOf(7.9f, 8.1f))) {
            for (threshold in listOf(null, 7.9f)) {
                val scale = snrScale(values, threshold)
                assertTrue("$values $threshold $scale", values.all { it in scale } && (threshold == null || threshold in scale))
                assertTrue(scale.endInclusive - scale.start >= 4)
                val lines = (scale.endInclusive - scale.start) / scaleStep(scale.endInclusive - scale.start)
                assertTrue("$lines lines", lines in 2f..6f)
            }
        }
        assertEquals(0f..10f, snrScale(emptyList(), null))
    }

    @Test
    fun `the history keeps a limited time and the best value`() {
        var history = SignalHistory()
        repeat(1_000) { history = history.plus(Sample(it * 1000L, it / 100f, true, 0)) }
        assertEquals(SignalHistory.MAX_SAMPLES, history.samples.size)
        assertEquals(9.99f, history.best!!, 0.001f)
        assertEquals(100_000L, history.samples.first().time)
    }

    @Test
    fun `an estimate has no decimal places in the graph`() {
        assertEquals("12", spoken(Sample(0, 12.4f, true, 0, rough = true)))
        assertEquals(Format.decimal(12.4), spoken(Sample(0, 12.4f, true, 0)))
        assertEquals("–", spoken(Sample(0, null, true, 0)))
        assertEquals("–", spoken(null))
    }

    @Test
    fun `sorts the results of a scan`() {
        val items = listOf(ScanItem(0, 12140.0, "V", snr = 9.0), ScanItem(1, 11780.0, "H", snr = null), ScanItem(2, 12000.0, "H", snr = 15.0))
        assertEquals(listOf(1, 2, 0), sortedScan(items, ScanOrder.FREQUENCY).map { it.index })
        assertEquals(listOf(2, 0, 1), sortedScan(items, ScanOrder.SNR).map { it.index })
    }

    @Test
    fun `reads a QR code from the brightness of a camera picture`() {
        val text = "tsreader://pair?v=1&c=ABCDEFGHJKMN&f=lz908JZz19wFb0xOQH-NUeN6lj_SuV60rqIUettk2iY&p=14390&a=192.168.1.20&n=PC"
        val size = 400
        val stride = 448
        val code = QRCodeWriter().encode(text, BarcodeFormat.QR_CODE, size, size)
        for (inverted in listOf(false, true)) {
            // The last line without its padding, as cameras deliver it
            val picture = ByteArray(stride * (size - 1) + size)
            for (y in 0 until size) for (x in 0 until size) picture[y * stride + x] = if (code[x, y] != inverted) 20 else (-30).toByte()
            assertEquals(text, decodeQrCode(picture, stride, size, size))
        }
        assertNull(decodeQrCode(ByteArray(stride * size), stride, size, size))
        assertNull(decodeQrCode(ByteArray(10), stride, size, size))
    }
}
