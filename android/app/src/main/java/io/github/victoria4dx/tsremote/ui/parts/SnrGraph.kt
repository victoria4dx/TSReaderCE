package io.github.victoria4dx.tsremote.ui.parts

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextMeasurer
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.session.Sample
import io.github.victoria4dx.tsremote.session.SignalHistory
import io.github.victoria4dx.tsremote.ui.Format
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.floor

/** The scale of the graph: whole decibels, at least 4 of them, and always with the threshold in it. */
internal fun snrScale(values: List<Float>, threshold: Float?): ClosedFloatingPointRange<Float> {
    val all = if (threshold != null) values + threshold else values
    if (all.isEmpty()) return 0f..10f
    var low = floor(all.min() - 0.5f).coerceAtLeast(0f)
    var high = ceil(all.max() + 0.5f)
    if (high - low < 4) {
        low = (low - 1).coerceAtLeast(0f)
        high = low + 4 + (high - low - 2).coerceAtLeast(0f)
    }
    return low..high
}

/** Steps between the lines, so that three to six of them fit. */
internal fun scaleStep(range: Float): Float = floatArrayOf(1f, 2f, 5f, 10f).first { range / it <= 5f || it == 10f }

/**
 * The SNR of the last [seconds]. The line stays when the lock is lost, in another colour: while a dish is aligned this is
 * what shows the way. A finger on the graph reads single values.
 */
@Composable
fun SnrGraph(history: SignalHistory, threshold: Double?, modifier: Modifier = Modifier, seconds: Int = 180, legend: Boolean = true) {
    val colors = MaterialTheme.colorScheme
    val label = MaterialTheme.typography.labelSmall.copy(color = colors.onSurfaceVariant)
    val measurer = rememberTextMeasurer()
    var finger by remember { mutableFloatStateOf(-1f) }
    val now = history.samples.lastOrNull()?.time ?: 0L
    val shown = remember(history, seconds) { history.samples.filter { now - it.time <= seconds * 1000L } }
    val scale = remember(shown, threshold) { snrScale(shown.mapNotNull { it.snr }, threshold?.toFloat()) }
    val known = shown.filter { it.snr != null }
    val description = stringResource(
        R.string.graph_description,
        seconds / 60,
        spoken(shown.lastOrNull()),
        spoken(known.minByOrNull { it.snr!! }),
        spoken(known.maxByOrNull { it.snr!! }),
    )
    val thresholdText = threshold?.let { stringResource(R.string.graph_threshold, Format.decimal(it)) }
    val nowText = stringResource(R.string.graph_now)
    val pastText = stringResource(R.string.graph_past, seconds / 60)
    val touchText = stringResource(R.string.graph_touch)
    val noLock = stringResource(R.string.graph_no_lock)
    Column(modifier, verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Canvas(
            Modifier
                .fillMaxWidth()
                .weight(1f)
                .semantics { contentDescription = description }
                .pointerInput(Unit) {
                    awaitEachGesture {
                        finger = awaitFirstDown(requireUnconsumed = false).position.x
                        while (true) {
                            val change = awaitPointerEvent().changes.first()
                            if (!change.pressed) break
                            finger = change.position.x
                        }
                        finger = -1f
                    }
                },
        ) {
            drawGraph(shown, now, seconds, scale, threshold?.toFloat(), GraphColors(colors.primary, colors.onSurfaceVariant, colors.outlineVariant, colors.surfaceContainerLow), label, measurer, thresholdText, nowText, pastText)
            if (finger >= 0) drawReading(finger, shown, now, seconds, scale, colors.onSurface, colors.surfaceContainerHighest, label, measurer, touchText, noLock)
        }
        if (legend && shown.any { it.lock == false } && shown.any { it.lock == true }) {
            Row(horizontalArrangement = Arrangement.spacedBy(16.dp), verticalAlignment = Alignment.CenterVertically) {
                LegendLine(colors.primary, stringResource(R.string.graph_with_lock))
                LegendLine(colors.onSurfaceVariant, stringResource(R.string.graph_without_lock))
            }
        }
    }
}

@Composable
private fun LegendLine(color: Color, text: String) {
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Canvas(Modifier.size(16.dp, 8.dp)) { drawLine(color, Offset(0f, center.y), Offset(size.width, center.y), 2.dp.toPx(), StrokeCap.Round) }
        Text(text, Modifier.padding(end = 4.dp), style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

private class GraphColors(val line: Color, val unlocked: Color, val grid: Color, val ground: Color)

private fun DrawScope.plot(label: TextStyle, measurer: TextMeasurer): Pair<Offset, Size> {
    val text = measurer.measure("00", label).size
    val left = text.width + 8.dp.toPx()
    val bottom = text.height + 4.dp.toPx()
    val top = text.height / 2f
    return Offset(left, top) to Size(size.width - left - 6.dp.toPx(), size.height - bottom - top)
}

private fun DrawScope.drawGraph(
    samples: List<Sample>, now: Long, seconds: Int, scale: ClosedFloatingPointRange<Float>, threshold: Float?,
    colors: GraphColors, label: TextStyle, measurer: TextMeasurer, thresholdText: String?, nowText: String, pastText: String,
) {
    val (origin, area) = plot(label, measurer)
    if (area.width <= 0 || area.height <= 0) return
    val range = scale.endInclusive - scale.start
    fun x(sample: Sample) = origin.x + area.width * (1 - (now - sample.time) / (seconds * 1000f))
    fun y(snr: Float) = origin.y + area.height * (1 - (snr - scale.start) / range)

    val step = scaleStep(range)
    var value = ceil(scale.start / step) * step
    while (value <= scale.endInclusive + 0.01f) {
        drawLine(colors.grid, Offset(origin.x, y(value)), Offset(origin.x + area.width, y(value)), 1f)
        val text = measurer.measure(value.toInt().toString(), label)
        drawText(text, topLeft = Offset(origin.x - text.size.width - 6.dp.toPx(), y(value) - text.size.height / 2f))
        value += step
    }
    val past = measurer.measure(pastText, label)
    val present = measurer.measure(nowText, label)
    val textTop = origin.y + area.height + 4.dp.toPx()
    drawText(past, topLeft = Offset(origin.x, textTop))
    drawText(present, topLeft = Offset(origin.x + area.width - present.size.width, textTop))

    // The name of the threshold goes on top of everything, on a ground of its own: the curve may run through there
    var nameThreshold = {}
    if (threshold != null && threshold in scale) {
        drawLine(
            colors.unlocked, Offset(origin.x, y(threshold)), Offset(origin.x + area.width, y(threshold)), 1.5.dp.toPx(),
            pathEffect = PathEffect.dashPathEffect(floatArrayOf(6.dp.toPx(), 4.dp.toPx())),
        )
        if (thresholdText != null) {
            val text = measurer.measure(thresholdText, label)
            // Above the line, or below when there is no room
            val above = y(threshold) - text.size.height - 2.dp.toPx()
            val place = Offset(origin.x + 10.dp.toPx(), if (above >= 0) above else y(threshold) + 2.dp.toPx())
            nameThreshold = {
                val border = 3.dp.toPx()
                drawRoundRect(
                    colors.ground.copy(alpha = 0.85f), place - Offset(border, 0f), Size(text.size.width + 2 * border, text.size.height.toFloat()),
                    CornerRadius(border),
                )
                drawText(text, topLeft = place)
            }
        }
    }

    // One path for every stretch with the same lock state. The next one begins where this one ends.
    val stroke = Stroke(2.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round)
    var i = 0
    while (i < samples.size) {
        val first = samples[i]
        if (first.snr == null) { i++; continue }
        val locked = first.lock != false
        val path = Path().apply { moveTo(x(first), y(first.snr)) }
        var j = i + 1
        var endX = x(first)
        while (j < samples.size) {
            val next = samples[j]
            if (next.snr == null || next.tuning != first.tuning || next.time - samples[j - 1].time > 5_000) break
            endX = x(next)
            path.lineTo(endX, y(next.snr))
            if ((next.lock != false) != locked) break
            j++
        }
        if (locked) {
            val wash = Path().apply {
                addPath(path)
                lineTo(endX, origin.y + area.height)
                lineTo(x(first), origin.y + area.height)
                close()
            }
            drawPath(wash, colors.line, alpha = 0.10f)
        }
        drawPath(path, if (locked) colors.line else colors.unlocked, style = stroke)
        if (j == i + 1 && j < samples.size && samples[j].snr == null) drawCircle(colors.line, 1.5.dp.toPx(), Offset(x(first), y(first.snr)))
        i = j.coerceAtLeast(i + 1)
    }
    nameThreshold()
    samples.lastOrNull()?.let { sample ->
        if (sample.snr != null) drawCircle(if (sample.lock != false) colors.line else colors.unlocked, 4.dp.toPx(), Offset(x(sample), y(sample.snr)))
    }
}

/** For the screen reader, without decimal places that an estimate doesn't have. */
internal fun spoken(sample: Sample?): String =
    sample?.snr?.let { Format.decimal(it.toDouble(), if (sample.rough) 0 else 1) } ?: "–"

private fun DrawScope.drawReading(
    finger: Float, samples: List<Sample>, now: Long, seconds: Int, scale: ClosedFloatingPointRange<Float>,
    line: Color, box: Color, label: TextStyle, measurer: TextMeasurer, format: String, noLock: String,
) {
    val (origin, area) = plot(label, measurer)
    if (area.width <= 0) return
    val time = now - ((1 - (finger - origin.x) / area.width) * seconds * 1000).toLong()
    val sample = samples.filter { it.snr != null }.minByOrNull { abs(it.time - time) } ?: return
    val x = origin.x + area.width * (1 - (now - sample.time) / (seconds * 1000f))
    drawLine(line, Offset(x, origin.y), Offset(x, origin.y + area.height), 1.dp.toPx(), alpha = 0.6f)
    var text = format.format(Format.level(sample.snr!!.toDouble(), sample.rough), (now - sample.time) / 1000)
    if (sample.lock == false) text += " · $noLock"
    val measured = measurer.measure(text, label.copy(color = line))
    val padding = 8.dp.toPx()
    val left = (x - measured.size.width / 2f - padding).coerceIn(origin.x, (origin.x + area.width - measured.size.width - 2 * padding).coerceAtLeast(origin.x))
    drawRoundRect(
        box, Offset(left, origin.y), Size(measured.size.width + 2 * padding, measured.size.height + padding),
        CornerRadius(8.dp.toPx()),
    )
    drawText(measured, topLeft = Offset(left + padding, origin.y + padding / 2))
}
