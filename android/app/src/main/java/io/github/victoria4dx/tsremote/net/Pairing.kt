package io.github.victoria4dx.tsremote.net

import java.net.URLDecoder
import java.security.MessageDigest
import java.util.Base64
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

const val PAIRING_CODE_LENGTH = 12
private const val CODE_LETTERS = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
private const val LINK_START = "tsreader://pair?"
private const val MAX_LINK = 2048
private const val MAX_ADDRESSES = 8
private const val MAX_NAME = 64

/** The code as it goes into the proof: capitals without separators, with the letters that look like digits replaced. */
fun normalizePairingCode(text: String): String = buildString {
    for (c in text) when (val u = c.uppercaseChar()) {
        ' ', '-', '\u00a0', '\u2010', '\u2011', '\u2013', '\t', '\n', '\r' -> Unit
        'O' -> append('0')
        'I', 'L' -> append('1')
        else -> append(u)
    }
}

fun isPairingCode(normalized: String): Boolean =
    normalized.length == PAIRING_CODE_LENGTH && normalized.all { it in CODE_LETTERS }

/** `ABCD-EFGH-JKMN`, also for a code that isn't complete yet. */
fun formatPairingCode(normalized: String): String = normalized.chunked(4).joinToString("-")

enum class PairingSide(internal val label: String) {
    CLIENT("TSReaderRemote pair client v1"),
    SERVER("TSReaderRemote pair server v1"),
}

/** Binds the code to the certificate this side sees, so nobody in between can pass it on. */
fun pairingProof(side: PairingSide, code: String, certificateHash: ByteArray, hostNonce: ByteArray, appNonce: ByteArray): ByteArray {
    val mac = Mac.getInstance("HmacSHA256")
    mac.init(SecretKeySpec(code.toByteArray(Charsets.US_ASCII), "HmacSHA256"))
    mac.update(side.label.toByteArray(Charsets.US_ASCII))
    mac.update(0)
    mac.update(certificateHash)
    mac.update(hostNonce)
    mac.update(appNonce)
    return mac.doFinal()
}

fun sha256(data: ByteArray): ByteArray = MessageDigest.getInstance("SHA-256").digest(data)

/** What the QR code of the PC says. */
class PairingLink(
    val code: String,
    val certificateHash: ByteArray,
    val addresses: List<HostAddress>,
    val name: String,
) {
    enum class Problem { NOT_A_LINK, OTHER_VERSION, DAMAGED }

    class Result(val link: PairingLink?, val problem: Problem?)

    companion object {
        fun parse(text: String): Result {
            fun failed(problem: Problem) = Result(null, problem)
            val s = text.trim()
            if (s.length > MAX_LINK || !s.startsWith(LINK_START, ignoreCase = true)) return failed(Problem.NOT_A_LINK)
            val values = HashMap<String, String>()
            for (part in s.substring(LINK_START.length).split('&')) {
                val key = part.substringBefore('=', "")
                if (key.isEmpty()) continue
                // A plus is a plus here, not a space
                values[key] = try {
                    URLDecoder.decode(part.substringAfter('=').replace("+", "%2B"), "UTF-8")
                } catch (_: IllegalArgumentException) {
                    return failed(Problem.DAMAGED)
                }
            }
            if (values["v"] != "1") return failed(Problem.OTHER_VERSION)
            val code = normalizePairingCode(values["c"].orEmpty())
            val hash = try {
                Base64.getUrlDecoder().decode(values["f"].orEmpty())
            } catch (_: IllegalArgumentException) {
                return failed(Problem.DAMAGED)
            }
            val port = values["p"]?.toIntOrNull() ?: DEFAULT_PORT
            if (!isPairingCode(code) || hash.size != 32 || port !in 1..65535) return failed(Problem.DAMAGED)
            val addresses = values["a"].orEmpty().split(',').filter { it.isNotBlank() }.take(MAX_ADDRESSES)
                .map { HostAddress.parse(it, port) ?: return failed(Problem.DAMAGED) }
            if (addresses.isEmpty()) return failed(Problem.DAMAGED)
            return Result(PairingLink(code, hash, addresses, cleanName(values["n"].orEmpty())), null)
        }
    }
}

/** Names come from outside: no control characters or direction marks, and not endless. */
fun cleanName(name: String): String =
    name.filterNot { it.isISOControl() || it.category == CharCategory.FORMAT }.trim().take(MAX_NAME)
