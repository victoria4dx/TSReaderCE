package io.github.victoria4dx.tsremote.ui.parts

import androidx.annotation.DrawableRes
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonColors
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.ui.theme.digits

/** An icon. Without a [description] it only decorates what stands beside it. */
@Composable
fun Symbol(@DrawableRes icon: Int, description: String? = null, modifier: Modifier = Modifier, tint: Color = LocalContentColor.current) {
    Icon(painterResource(icon), description, modifier, tint)
}

/** A group of things that belong together. */
@Composable
fun Panel(
    title: String?,
    modifier: Modifier = Modifier,
    action: (@Composable RowScope.() -> Unit)? = null,
    padding: Dp = 16.dp,
    content: @Composable ColumnScope.() -> Unit,
) {
    Surface(modifier.fillMaxWidth(), shape = RoundedCornerShape(20.dp), color = MaterialTheme.colorScheme.surfaceContainerLow) {
        Column(Modifier.padding(padding), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            if (title != null || action != null) {
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text(
                        title.orEmpty(),
                        Modifier.weight(1f).semantics { heading() },
                        style = MaterialTheme.typography.titleMedium,
                        maxLines = 2,
                        overflow = TextOverflow.Ellipsis,
                    )
                    action?.invoke(this)
                }
            }
            content()
        }
    }
}

/** A small label with its value below. */
@Composable
fun Fact(label: String, value: String, modifier: Modifier = Modifier, color: Color = MaterialTheme.colorScheme.onSurface) {
    Column(modifier.semantics(mergeDescendants = true) {}) {
        Text(label, style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text(value, style = MaterialTheme.typography.titleMedium.digits, color = color, maxLines = 2, overflow = TextOverflow.Ellipsis)
    }
}

/** Facts beside each other, as many as fit into a line. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun Facts(facts: List<Pair<String, String>>, modifier: Modifier = Modifier, minWidth: Dp = 96.dp) {
    FlowRow(
        modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.spacedBy(16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        for ((label, value) in facts) Fact(label, value, Modifier.widthIn(min = minWidth))
    }
}

@Composable
fun Pill(text: String, modifier: Modifier = Modifier, @DrawableRes icon: Int? = null, color: Color, on: Color) {
    Row(
        modifier.clip(RoundedCornerShape(50)).background(color).padding(horizontal = 10.dp, vertical = 5.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        if (icon != null) Symbol(icon, null, Modifier.size(16.dp), on)
        Text(text, color = on, style = MaterialTheme.typography.labelLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** Shown where a list is empty: what is missing and what helps. */
@Composable
fun Hint(@DrawableRes icon: Int, title: String, text: String? = null, modifier: Modifier = Modifier, action: (@Composable () -> Unit)? = null) {
    Column(
        modifier.fillMaxWidth().padding(24.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Box(Modifier.size(64.dp).clip(RoundedCornerShape(20.dp)).background(MaterialTheme.colorScheme.secondaryContainer), Alignment.Center) {
            Symbol(icon, null, Modifier.size(32.dp), MaterialTheme.colorScheme.onSecondaryContainer)
        }
        Text(title, style = MaterialTheme.typography.titleMedium, textAlign = TextAlign.Center)
        if (!text.isNullOrBlank()) {
            Text(text, Modifier.widthIn(max = 480.dp), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, textAlign = TextAlign.Center)
        }
        action?.invoke()
    }
}

enum class ButtonKind { FILLED, TONAL, OUTLINED }

/** A button with an icon, high enough for a thumb. */
@Composable
fun ActionButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    @DrawableRes icon: Int? = null,
    enabled: Boolean = true,
    kind: ButtonKind = ButtonKind.FILLED,
    colors: ButtonColors? = null,
    minHeight: Dp = 52.dp,
) {
    val content: @Composable RowScope.() -> Unit = {
        if (icon != null) {
            Symbol(icon, null, Modifier.size(20.dp))
            Box(Modifier.width(8.dp))
        }
        Text(text, textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis)
    }
    val size = modifier.heightIn(min = minHeight)
    when (kind) {
        ButtonKind.FILLED -> Button(onClick, size, enabled, colors = colors ?: ButtonDefaults.buttonColors(), content = content)
        ButtonKind.TONAL -> FilledTonalButton(onClick, size, enabled, colors = colors ?: ButtonDefaults.filledTonalButtonColors(), content = content)
        ButtonKind.OUTLINED -> OutlinedButton(onClick, size, enabled, colors = colors ?: ButtonDefaults.outlinedButtonColors(), content = content)
    }
}
