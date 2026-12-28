package io.github.victoria4dx.tsremote.ui

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class LayoutChoiceTest {
    private fun mode(width: Int, height: Int, vararg folds: Fold) = chooseLayout(width.toFloat(), height.toFloat(), folds.toList()).mode

    private fun hinge(vertical: Boolean, at: Float, size: Float, half: Boolean, thickness: Float = 0f) =
        if (vertical) Fold(true, half, half, at, 0f, at + thickness, size) else Fold(false, half, half, 0f, at, size, at + thickness)

    @Test
    fun `phones and covers`() {
        assertEquals(LayoutMode.COMPACT, mode(411, 923))
        assertEquals(LayoutMode.COMPACT, mode(360, 640))
        assertEquals(LayoutMode.COMPACT, mode(411, 960))
        assertEquals(LayoutMode.COMPACT_LANDSCAPE, mode(923, 411))
        // A narrow window beside another app
        assertEquals(LayoutMode.COMPACT, mode(420, 792))
    }

    @Test
    fun `unfolded phones`() {
        // 2160 x 1584 at 320 dpi and upright
        assertEquals(LayoutMode.TWO_PANE, mode(1080, 792))
        assertFalse(chooseLayout(792f, 1080f).mode == LayoutMode.COMPACT)
        assertTrue(chooseLayout(792f, 1080f).tall)
        assertEquals(LayoutMode.STACKED, mode(792, 1080))
        assertEquals(LayoutMode.STACKED, mode(718, 830))
        assertFalse(chooseLayout(718f, 830f).tall)
    }

    @Test
    fun `tablets`() {
        // 2960 x 1848 at 280 dpi
        assertEquals(LayoutMode.DASHBOARD, mode(1691, 1056))
        assertEquals(LayoutMode.STACKED, mode(1056, 1691))
        assertEquals(LayoutMode.TWO_PANE, mode(1280, 600))
    }

    @Test
    fun `standing on a table`() {
        val choice = chooseLayout(841f, 701f, listOf(hinge(false, 350f, 841f, half = true)))
        assertEquals(LayoutMode.TABLETOP, choice.mode)
        assertEquals(350f, choice.splitStart!!, 0f)
        // Flat again, or a window that has the hinge at its edge
        assertEquals(LayoutMode.TWO_PANE, mode(841, 701, hinge(false, 350f, 841f, half = false)))
        assertEquals(LayoutMode.TWO_PANE, mode(841, 701, hinge(false, 100f, 841f, half = true)))
    }

    @Test
    fun `held like a book`() {
        val choice = chooseLayout(1080f, 792f, listOf(hinge(true, 360f, 792f, half = true), hinge(true, 700f, 792f, half = true, thickness = 10f)))
        assertEquals(LayoutMode.TWO_PANE, choice.mode)
        assertEquals(700f, choice.splitStart!!, 0f)
        assertEquals(710f, choice.splitEnd!!, 0f)
        assertNull(chooseLayout(1080f, 792f, listOf(hinge(true, 540f, 792f, half = false))).splitStart)
    }
}
