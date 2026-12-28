package io.github.victoria4dx.tsremote.ui.pages

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.paneTitle
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.ui.parts.Symbol

/** A page over everything else: the whole window on a phone, a sheet in the middle of a bigger one. */
@Composable
fun PageFrame(
    title: String,
    onBack: (() -> Unit)?,
    wide: Boolean,
    actions: (@Composable RowScope.() -> Unit)? = null,
    content: @Composable ColumnScope.() -> Unit,
) {
    val column: @Composable () -> Unit = {
        Column(Modifier.fillMaxSize().semantics { paneTitle = title }) {
            Row(Modifier.fillMaxWidth().heightIn(min = 64.dp).padding(horizontal = 4.dp), verticalAlignment = Alignment.CenterVertically) {
                if (onBack != null) {
                    IconButton(onBack, Modifier.size(56.dp)) { Symbol(R.drawable.ic_arrow_back, stringResource(R.string.back)) }
                }
                Text(
                    title, Modifier.weight(1f).padding(start = if (onBack == null) 16.dp else 4.dp).semantics { heading() },
                    style = MaterialTheme.typography.titleLarge, maxLines = 1, overflow = TextOverflow.Ellipsis,
                )
                actions?.invoke(this)
            }
            content()
        }
    }
    Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.surface) {
        if (!wide) {
            Box(Modifier.fillMaxSize().safeDrawingPadding()) { column() }
        } else {
            Box(Modifier.fillMaxSize().safeDrawingPadding().padding(24.dp), Alignment.TopCenter) {
                Surface(Modifier.widthIn(max = 760.dp).fillMaxSize(), shape = RoundedCornerShape(28.dp), color = MaterialTheme.colorScheme.surfaceContainerLowest) {
                    Box(Modifier.padding(horizontal = 12.dp, vertical = 8.dp)) { column() }
                }
            }
        }
    }
}
