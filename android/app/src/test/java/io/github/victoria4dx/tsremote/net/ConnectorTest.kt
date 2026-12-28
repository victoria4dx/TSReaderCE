package io.github.victoria4dx.tsremote.net

import java.io.Closeable
import java.io.IOException
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.delay
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withContext
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ConnectorTest {
    private class Link(val name: String) : Closeable {
        var closed = false
        override fun close() { closed = true }
    }

    @Test
    fun `takes the next address at once when one fails`() = runTest {
        val link = connectFirst(listOf("a", "b")) { if (it == "a") throw IOException("no") else Link(it) }
        assertEquals("b", link.name)
        assertEquals(0, currentTime)
    }

    @Test
    fun `doesn't wait long for an address that is silent`() = runTest {
        val link = connectFirst(listOf("away", "here")) { if (it == "away") awaitCancellation() else Link(it) }
        assertEquals("here", link.name)
        assertEquals(NEXT_ADDRESS_AFTER, currentTime)
    }

    @Test
    fun `closes a connection that comes too late`() = runTest {
        val late = Link("a")
        val link = connectFirst(listOf("a", "b"), stagger = 100) {
            if (it == "a") withContext(NonCancellable) { delay(150); late } else { delay(20); Link(it) }
        }
        assertEquals("b", link.name)
        assertFalse(link.closed)
        assertTrue(late.closed)
    }

    @Test
    fun `believes the paired PC when it refuses the login`() = runTest {
        val tried = ArrayList<String>()
        try {
            connectFirst<String, Link>(listOf("a", "b")) { tried += it; throw RemoteException("auth", "") }
            fail()
        } catch (e: RemoteException) {
            assertEquals("auth", e.code)
        }
        assertEquals(listOf("a"), tried)
    }

    @Test
    fun `reports the failure that says most`() = runTest {
        try {
            connectFirst<String, Link>(listOf("a", "b", "c")) { throw if (it == "b") OtherCertificateException() else IOException(it) }
            fail()
        } catch (_: OtherCertificateException) {
        }
    }

    @Test
    fun `cancelling ends all attempts`() = runTest {
        var ended = 0
        val job = async {
            connectFirst<String, Link>(listOf("a", "b"), stagger = 10) { try { awaitCancellation() } finally { ended++ } }
        }
        delay(50)
        job.cancel()
        runCurrent()
        assertEquals(2, ended)
    }
}
