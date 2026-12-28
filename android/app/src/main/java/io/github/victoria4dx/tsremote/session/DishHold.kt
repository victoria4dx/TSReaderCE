package io.github.victoria4dx.tsremote.session

import io.github.victoria4dx.tsremote.net.RemoteException
import java.io.IOException
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

enum class Direction(val word: String) { EAST("east"), WEST("west") }

/** The PC wants to hear every 500 ms that the button is still pressed. */
const val HOLD_INTERVAL = 500L

/** The PC stops by itself after 60 s. */
private const val HOLD_MAX = 60_000L
private const val MAX_UNANSWERED = 2

/**
 * Moves the dish as long as a button is held. Whatever ends the holding (the finger, another screen, another window, an
 * error) ends in one `positioner_stop`. When answers stay away nothing more is sent: commands that wait in the network
 * must not move the dish later, and the PC stops the motor by itself after 1.5 s of silence.
 */
class DishHold(
    private val scope: CoroutineScope,
    private val hold: suspend (Direction) -> Unit,
    /** The parameter: only the own movement, not the one another device is holding. */
    private val stop: suspend (Boolean) -> Unit,
    private val onError: (Exception) -> Unit,
) {
    private val _moving = MutableStateFlow<Direction?>(null)
    val moving: StateFlow<Direction?> = _moving.asStateFlow()

    /** Not a child of [scope]: a stop goes out even when the screen it came from is gone. */
    private val stops = CoroutineScope(scope.coroutineContext.minusKey(Job))
    private var holding: Job? = null
    private var stopping: Job? = null

    fun press(direction: Direction) {
        if (_moving.value == direction) return
        if (_moving.value != null) release()
        _moving.value = direction
        val before = stopping
        holding = scope.launch {
            // The stop of the movement before goes out first
            withTimeoutOrNull(HOLD_INTERVAL) { before?.join() }
            val unanswered = AtomicInteger(0)
            repeat((HOLD_MAX / HOLD_INTERVAL).toInt()) {
                if (unanswered.get() < MAX_UNANSWERED) {
                    unanswered.incrementAndGet()
                    launch {
                        try {
                            hold(direction)
                        } catch (e: IOException) {
                            fail(e)
                        } catch (e: RemoteException) {
                            fail(e)
                        } finally {
                            unanswered.decrementAndGet()
                        }
                    }
                }
                delay(HOLD_INTERVAL)
            }
            release()
        }
    }

    private fun fail(e: Exception) {
        if (_moving.value == null) return
        onError(e)
        release()
    }

    /** Ends the movement. Does nothing if no button is held. */
    fun release() {
        if (_moving.value == null) return
        _moving.value = null
        holding?.cancel()
        sendStop(holding, own = true)
        holding = null
    }

    /** The stop button: sent in any case, whoever moves the dish. */
    fun stopNow() {
        _moving.value = null
        holding?.cancel()
        sendStop(holding, own = false)
        holding = null
    }

    private fun sendStop(after: Job?, own: Boolean) {
        stopping = stops.launch {
            try {
                // A command that is just being written must not overtake the stop
                after?.join()
                stop(own)
            } catch (e: Exception) {
                onError(e)
            }
        }
    }
}
