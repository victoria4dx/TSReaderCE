package io.github.victoria4dx.tsremote.ui

import androidx.compose.runtime.Immutable

enum class LayoutMode {
    /** Phones: picture on top, sections below, navigation at the bottom. */
    COMPACT,

    /** A phone on its side: picture on the left, section on the right. */
    COMPACT_LANDSCAPE,

    /** Half folded and put on a table: picture on the upper half, everything else on the lower one. */
    TABLETOP,

    /** Unfolded phones that are about square, and tablets held upright. */
    STACKED,

    /** Wide unfolded phones and small tablets: picture and signal beside the section. */
    TWO_PANE,

    /** Big tablets: three panes, nothing is hidden. */
    DASHBOARD,
}

/** A hinge in the window, all numbers in dp. */
@Immutable
data class Fold(
    val vertical: Boolean,
    val halfOpened: Boolean,
    val separating: Boolean,
    val left: Float,
    val top: Float,
    val right: Float,
    val bottom: Float,
)

/** [splitStart] and [splitEnd]: the hinge nothing should lie on, for the two halves of a folded window. */
@Immutable
data class LayoutChoice(
    val mode: LayoutMode,
    val splitStart: Float? = null,
    val splitEnd: Float? = null,
    /** Taller than wide by so much that the picture gets the whole width. */
    val tall: Boolean = false,
)

private const val MIN_HALF = 200f

/** Decides by the size of the window and the posture of the phone, never by the kind of device. */
fun chooseLayout(width: Float, height: Float, folds: List<Fold> = emptyList()): LayoutChoice {
    val tabletop = folds.firstOrNull { !it.vertical && (it.halfOpened || it.separating) && it.top >= MIN_HALF && height - it.bottom >= MIN_HALF }
    if (tabletop != null) return LayoutChoice(LayoutMode.TABLETOP, tabletop.top, tabletop.bottom)
    if (width < 600) return LayoutChoice(LayoutMode.COMPACT)

    // Held like a book. With two hinges the one closer to the middle divides the window.
    val book = folds.filter { it.vertical && (it.halfOpened || it.separating) && it.left >= MIN_HALF && width - it.right >= MIN_HALF }
        .minByOrNull { kotlin.math.abs((it.left + it.right) / 2 - width / 2) }
    val tall = height > width * 1.3f
    val mode = when {
        height < 480 -> LayoutMode.COMPACT_LANDSCAPE
        book != null -> LayoutMode.TWO_PANE
        width >= 1200 && height >= 700 -> LayoutMode.DASHBOARD
        width < 840 || tall -> LayoutMode.STACKED
        else -> LayoutMode.TWO_PANE
    }
    return LayoutChoice(mode, book?.left, book?.right, tall)
}
