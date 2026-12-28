package io.github.victoria4dx.tsremote.ui

import io.github.victoria4dx.tsremote.net.Status
import java.text.NumberFormat
import java.util.Locale
import kotlin.math.abs

/** Numbers as the user reads them, with the decimal sign of the language. */
object Format {
    /** What may stand before the decimal places. The last one belongs to the Arabic digits. */
    const val SEPARATORS = ".,\u066B"

    fun decimal(value: Double, digits: Int = 1): String = String.format(Locale.getDefault(), "%.${digits}f", value)

    fun signed(value: Double, digits: Int = 1): String = String.format(Locale.getDefault(), "%+.${digits}f", value)

    /** A level or an SNR. An estimate says so, and has no decimal places. */
    fun level(value: Double, rough: Boolean, digits: Int = 1): String = if (rough) "~${decimal(value, 0)}" else decimal(value, digits)

    fun margin(value: Double, rough: Boolean): String = if (rough) "~${signed(value, 0)}" else signed(value)

    /** Without a decimal place when there is nothing behind it. */
    fun frequency(value: Double): String =
        if (abs(value - Math.rint(value)) < 0.05) Math.rint(value).toLong().toString() else decimal(value)

    fun number(value: Long): String = NumberFormat.getIntegerInstance().format(value)

    fun rate(bitsPerSecond: Long): String = when {
        bitsPerSecond >= 100_000_000 -> "${decimal(bitsPerSecond / 1e6, 0)} Mbit/s"
        bitsPerSecond >= 1_000_000 -> "${decimal(bitsPerSecond / 1e6)} Mbit/s"
        else -> "${(bitsPerSecond + 500) / 1000} kbit/s"
    }

    fun size(bytes: Long): String = when {
        bytes >= 1_000_000_000_000 -> "${decimal(bytes / 1e12, 2)} TB"
        bytes >= 1_000_000_000 -> "${decimal(bytes / 1e9, 2)} GB"
        bytes >= 1_000_000 -> "${decimal(bytes / 1e6, 0)} MB"
        else -> "${bytes / 1000} kB"
    }

    fun duration(seconds: Long): String {
        val h = seconds / 3600
        val m = seconds % 3600 / 60
        val s = seconds % 60
        return if (h > 0) "%d:%02d:%02d".format(Locale.ROOT, h, m, s) else "%d:%02d".format(Locale.ROOT, m, s)
    }

    fun orbital(degrees: Double, west: Boolean): String = "${decimal(degrees)}° ${if (west) "W" else "E"}"

    fun pid(pid: Int): String = "%d · 0x%04X".format(Locale.ROOT, pid, pid)

    fun ber(value: Double): String = if (value == 0.0) "0" else "%.1E".format(Locale.ROOT, value)

    /** Reads what the user typed or [decimal] wrote: with a point or a comma, and with the digits of every language. */
    fun parse(text: String): Double? = text.trim().map { c ->
        when {
            c in SEPARATORS -> '.'
            c.isDigit() -> '0' + c.digitToInt()
            else -> c
        }
    }.joinToString("").toDoubleOrNull()?.takeIf { it.isFinite() }
}

enum class SignalLevel { UNKNOWN, NONE, WEAK, GOOD }

/** With less than a decibel to spare the picture can break up at any moment. */
private const val WEAK_MARGIN = 1.0

val Status?.signalLevel: SignalLevel
    get() = when (this?.lock) {
        null -> SignalLevel.UNKNOWN
        false -> SignalLevel.NONE
        true -> if ((margin ?: Double.MAX_VALUE) < WEAK_MARGIN) SignalLevel.WEAK else SignalLevel.GOOD
    }
