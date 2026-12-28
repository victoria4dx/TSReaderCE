package io.github.victoria4dx.tsremote.session

import io.github.victoria4dx.tsremote.net.RemoteException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.Job
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withContext
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class DishHoldTest {
    private val sent = ArrayList<String>()
    private val errors = ArrayList<Exception>()

    private fun TestScope.dish(scope: CoroutineScope = this, hold: suspend (Direction) -> Unit = {}) = DishHold(
        scope, { sent += "${it.word} $currentTime"; hold(it) }, { own -> sent += (if (own) "stop" else "STOP") + " $currentTime" }, { errors += it },
    )

    @Test
    fun `sends every half second and one stop at the end`() = runTest {
        val dish = dish()
        dish.press(Direction.EAST)
        dish.press(Direction.EAST)
        advanceTimeBy(1_200)
        dish.release()
        dish.release()
        advanceTimeBy(5_000)
        assertEquals(listOf("east 0", "east 500", "east 1000", "stop 1200"), sent)
        assertNull(dish.moving.value)
    }

    @Test
    fun `stops before it moves the other way`() = runTest {
        val dish = dish()
        dish.press(Direction.EAST)
        advanceTimeBy(100)
        dish.press(Direction.WEST)
        advanceTimeBy(100)
        dish.release()
        runCurrent()
        assertEquals(listOf("east 0", "stop 100", "west 100", "stop 200"), sent)
    }

    @Test
    fun `sends nothing more while answers stay away`() = runTest {
        val dish = dish { awaitCancellation() }
        dish.press(Direction.WEST)
        advanceTimeBy(10_000)
        assertEquals(listOf("west 0", "west 500"), sent)
        dish.release()
        runCurrent()
        assertEquals("stop 10000", sent.last())
    }

    @Test
    fun `stops when the PC refuses`() = runTest {
        val dish = dish { throw RemoteException("not_allowed", "") }
        dish.press(Direction.WEST)
        advanceTimeBy(3_000)
        assertEquals(listOf("west 0", "stop 0"), sent)
        assertEquals(1, errors.size)
        assertNull(dish.moving.value)
    }

    @Test
    fun `gives up after a minute`() = runTest {
        val dish = dish()
        dish.press(Direction.EAST)
        advanceTimeBy(70_000)
        assertEquals(120, sent.count { it.startsWith("east") })
        assertEquals("stop 60000", sent.last())
        assertNull(dish.moving.value)
    }

    @Test
    fun `the stop doesn't overtake a command that is just being sent`() = runTest {
        val dish = dish { withContext(NonCancellable) { delay(80); sent += "written $currentTime" } }
        dish.press(Direction.EAST)
        advanceTimeBy(10)
        dish.release()
        advanceTimeBy(1_000)
        assertEquals(listOf("east 0", "written 80", "stop 80"), sent)
    }

    @Test
    fun `the stop goes out even when the app goes away`() = runTest {
        val screen = CoroutineScope(coroutineContext + Job())
        val dish = dish(screen)
        dish.press(Direction.EAST)
        advanceTimeBy(10)
        dish.release()
        screen.cancel()
        runCurrent()
        assertEquals(listOf("east 0", "stop 10"), sent)
    }

    @Test
    fun `the stop button always sends`() = runTest {
        val dish = dish()
        dish.stopNow()
        runCurrent()
        assertEquals(listOf("STOP 0"), sent)
        // Also while a button is held: that stop is for every movement
        dish.press(Direction.WEST)
        advanceTimeBy(100)
        dish.stopNow()
        dish.release()
        runCurrent()
        assertEquals(listOf("STOP 0", "west 0", "STOP 100"), sent)
        assertNull(dish.moving.value)
    }
}
