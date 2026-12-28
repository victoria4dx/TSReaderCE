package io.github.victoria4dx.tsremote.net

import java.io.Closeable
import java.io.IOException
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

/** How long an address may take before the next one is tried as well. */
const val NEXT_ADDRESS_AFTER = 1_200L

/**
 * Tries the addresses in their order, the next one as soon as one has failed or takes longer than [stagger]. The first
 * connection wins, the others are closed. An answer of the paired PC itself ("this device is unknown") ends it at once.
 */
suspend fun <A, T : Closeable> connectFirst(
    addresses: List<A>,
    stagger: Long = NEXT_ADDRESS_AFTER,
    open: suspend (A) -> T,
): T {
    if (addresses.isEmpty()) throw IOException("No address")
    val results = Channel<Result<T>>(Channel.UNLIMITED)
    var winner: T? = null
    try {
        coroutineScope {
            val attempts = ArrayList<Job>()
            var next = 0
            var running = 0
            var problem: Throwable? = null
            fun startNext() {
                val address = addresses[next++]
                running++
                attempts += launch {
                    val result = try {
                        Result.success(open(address))
                    } catch (e: CancellationException) {
                        throw e
                    } catch (e: Exception) {
                        Result.failure(e)
                    }
                    results.trySend(result)
                }
            }
            startNext()
            while (winner == null) {
                val result = if (next < addresses.size) withTimeoutOrNull(stagger) { results.receive() } else results.receive()
                if (result == null) {
                    startNext()
                    continue
                }
                running--
                result.onSuccess { winner = it }.onFailure { e ->
                    if (e is RemoteException && e.code == "auth") throw e
                    problem = moreTelling(problem, e)
                    if (next < addresses.size) startNext() else if (running == 0) throw problem
                }
            }
            attempts.forEach { it.cancel() }
        }
    } finally {
        // An attempt that finished after the winner has left its connection here
        while (true) results.tryReceive().getOrNull()?.onSuccess { if (it !== winner) it.close() } ?: break
        results.close()
    }
    return winner!!
}

/** Of several failures the one that tells the user most: "somebody else answers" is better than "no route". */
private fun moreTelling(first: Throwable?, second: Throwable): Throwable {
    fun weight(e: Throwable?) = when (e) {
        null -> 0
        is RemoteException -> 3
        is OtherCertificateException, is ProtocolException -> 2
        else -> 1
    }
    return if (weight(second) > weight(first)) second else first!!
}
