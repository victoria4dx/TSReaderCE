package io.github.victoria4dx.tsremote.net

import java.net.Inet6Address
import java.net.InetAddress

const val DEFAULT_PORT = 14390

/** An address of the PC as the user writes it: a name or a number, with or without a port. */
data class HostAddress(val host: String, val port: Int = DEFAULT_PORT) {
    override fun toString(): String = when {
        host.contains(':') -> "[$host]:$port"
        else -> "$host:$port"
    }

    /** Without the port when it is the usual one. */
    fun display(): String = if (port == DEFAULT_PORT) host else toString()

    companion object {
        private val name = Regex("[A-Za-z0-9_]([A-Za-z0-9_.-]{0,252}[A-Za-z0-9_.])?")
        private val ipv6 = Regex("[0-9A-Fa-f:.]{2,45}(%[A-Za-z0-9_.-]{1,20})?")

        /** Null if [text] is not an address. Accepts `host`, `host:port`, `[ipv6]:port` and a bare IPv6 address. */
        fun parse(text: String, defaultPort: Int = DEFAULT_PORT): HostAddress? {
            val s = text.trim()
            val host: String
            val port: String?
            when {
                s.startsWith("[") -> {
                    val end = s.indexOf(']')
                    if (end < 0) return null
                    host = s.substring(1, end)
                    val rest = s.substring(end + 1)
                    port = if (rest.isEmpty()) null else if (rest.startsWith(":")) rest.drop(1) else return null
                }
                s.count { it == ':' } > 1 -> { host = s; port = null }
                else -> { host = s.substringBefore(':'); port = if (':' in s) s.substringAfter(':') else null }
            }
            if (!(if (':' in host) ipv6.matches(host) else name.matches(host))) return null
            val number = if (port == null) defaultPort else port.toIntOrNull() ?: return null
            if (number !in 1..65535) return null
            return HostAddress(host, number)
        }
    }
}

/** True for an address in the home network. Decides about buffers, quality and what the app shows as "Home". */
fun InetAddress.isHome(): Boolean =
    isSiteLocalAddress || isLinkLocalAddress || isLoopbackAddress ||
        // fc00::/7, the private addresses of IPv6
        (this is Inet6Address && (address[0].toInt() and 0xfe) == 0xfc)
