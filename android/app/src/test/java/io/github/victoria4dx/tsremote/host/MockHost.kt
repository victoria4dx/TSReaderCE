package io.github.victoria4dx.tsremote.host

import io.github.victoria4dx.tsremote.net.PairingLink
import io.github.victoria4dx.tsremote.net.parseObject
import io.github.victoria4dx.tsremote.net.text
import java.io.BufferedReader
import java.io.Closeable
import java.io.File
import java.io.IOException
import java.net.InetAddress
import java.net.Socket
import java.nio.file.Files
import java.util.concurrent.TimeUnit
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.boolean
import kotlinx.serialization.json.double
import kotlinx.serialization.json.int
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assume.assumeTrue

const val TEST_CODE = "ABCDEFGHJKMN"

/** Runs tools/mock_host.py for a test, on free ports of this computer only. */
class MockHost(vararg running: String, mpv: Boolean = false, positioner: Boolean = true) : Closeable {
    private val folder: File = Files.createTempDirectory("tsremote-test").toFile()
    private val process: Process
    private val output: BufferedReader
    val port: Int
    private val control: Socket
    private val answers: BufferedReader

    init {
        val command = mutableListOf(
            python!!, "-I", File(System.getProperty("tsremote.tools"), "mock_host.py").path,
            "--quiet", "--port", "0", "--control-port", "0", "--code", TEST_CODE, "--state", folder.path, "--name", "Test PC",
        )
        // Without the property the script looks for mpv itself
        val player = if (mpv) System.getProperty("tsremote.mpv") else "off"
        if (player != null) command += listOf("--mpv", player)
        if (!positioner) command += "--no-positioner"
        for (profile in running) command += listOf("--running", profile)
        process = ProcessBuilder(command).redirectErrorStream(true).start()
        output = process.inputStream.bufferedReader()
        val ready = output.readLine()?.takeIf { it.startsWith("{") }
            ?: throw IOException("The mock host didn't start: " + output.readText())
        val ports = parseObject(ready.toByteArray())
        port = ports["port"]!!.jsonPrimitive.int
        control = Socket(InetAddress.getLoopbackAddress(), ports["control"]!!.jsonPrimitive.int)
        control.soTimeout = 10_000
        answers = control.getInputStream().bufferedReader()
    }

    /** One line for the control port, see the class Control of the script. */
    fun tell(op: String, vararg values: Pair<String, Any?>): JsonObject {
        val line = JsonObject(
            mapOf("op" to JsonPrimitive(op)) + values.associate { (name, value) ->
                name to when (value) {
                    is Number -> JsonPrimitive(value)
                    is Boolean -> JsonPrimitive(value)
                    else -> JsonPrimitive(value as String?)
                }
            },
        )
        control.getOutputStream().write("$line\n".toByteArray())
        val answer = parseObject(answers.readLine().toByteArray())
        check(answer["ok"]!!.jsonPrimitive.boolean) { answer }
        return answer
    }

    val link: PairingLink get() = PairingLink.parse(tell("code").text("link")).link!!
    val address: String get() = "127.0.0.1:$port"
    val connections: Int get() = tell("state")["connections"]!!.jsonPrimitive.int
    val streams: Int get() = tell("state")["streams"]!!.jsonPrimitive.int

    /** The commands that came in, with their times in seconds. */
    fun log(vararg names: String): List<Pair<JsonObject, Double>> = tell("log")["log"]!!.jsonArray.map { it.jsonObject }
        .filter { it.text("cmd") in names }.map { it to it["time"]!!.jsonPrimitive.double }

    override fun close() {
        try { tell("quit") } catch (_: IOException) { } catch (_: NullPointerException) { }
        control.close()
        if (!process.waitFor(5, TimeUnit.SECONDS)) process.destroyForcibly()
        folder.deleteRecursively()
    }

    companion object {
        private val python: String? by lazy {
            listOfNotNull(System.getProperty("tsremote.python"), "python", "python3").firstOrNull {
                try {
                    ProcessBuilder(it, "-I", "-c", "import ssl").redirectErrorStream(true).start().waitFor() == 0
                } catch (_: IOException) {
                    false
                }
            }
        }

        /** Tests that need the mock host are left out on a computer without Python. */
        fun assumePossible() = assumeTrue("Python 3 was not found", python != null)
    }
}

/** Waits until [condition] is true, at most [seconds]. */
fun await(what: String, seconds: Int = 15, condition: () -> Boolean) {
    val end = System.nanoTime() + seconds * 1_000_000_000L
    while (!condition()) {
        if (System.nanoTime() > end) throw AssertionError("Waited $seconds s in vain: $what")
        Thread.sleep(20)
    }
}
