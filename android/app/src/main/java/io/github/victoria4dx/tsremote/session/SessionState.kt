package io.github.victoria4dx.tsremote.session

import androidx.compose.runtime.Immutable
import io.github.victoria4dx.tsremote.net.Arc
import io.github.victoria4dx.tsremote.net.ArcIgnored
import io.github.victoria4dx.tsremote.net.ArcInfo
import io.github.victoria4dx.tsremote.net.Instance
import io.github.victoria4dx.tsremote.net.PositionerInfo
import io.github.victoria4dx.tsremote.net.Profile
import io.github.victoria4dx.tsremote.net.Program
import io.github.victoria4dx.tsremote.net.Satellite
import io.github.victoria4dx.tsremote.net.Scan
import io.github.victoria4dx.tsremote.net.ScanItem
import io.github.victoria4dx.tsremote.net.Status
import io.github.victoria4dx.tsremote.net.Transponder

enum class LinkProblem { UNREACHABLE, OTHER_PC, NO_ANSWER, PROTOCOL, LOST }

/** The state of the connection to the PC, as the user sees it. */
@Immutable
sealed interface LinkState {
    data object Off : LinkState

    data class Connecting(val attempt: Int, val problem: LinkProblem? = null) : LinkState

    data class Online(val address: String, val home: Boolean) : LinkState

    /** [retryAt] is a time of the monotonic clock in milliseconds. */
    data class Waiting(val attempt: Int, val retryAt: Long, val problem: LinkProblem) : LinkState

    /** The PC doesn't know this device any more: only pairing again helps. */
    data object Refused : LinkState
}

/** One second of the signal. [snr] is null when the source didn't tell, and [rough] when it's an estimate. */
@Immutable
data class Sample(val time: Long, val snr: Float?, val lock: Boolean?, val tuning: Int, val rough: Boolean = false)

/** The last minutes of the signal, also from the time without a lock: that is what counts while a dish is aligned. */
@Immutable
class SignalHistory(val samples: List<Sample> = emptyList()) {
    val best: Float? = samples.mapNotNull { it.snr }.maxOrNull()

    fun plus(sample: Sample): SignalHistory {
        val start = (samples.size + 1 - MAX_SAMPLES).coerceAtLeast(0)
        return SignalHistory(ArrayList<Sample>(samples.size + 1 - start).apply {
            addAll(samples.subList(start, samples.size))
            add(sample)
        })
    }

    companion object {
        const val MAX_SAMPLES = 900
    }
}

@Immutable
data class SessionState(
    val link: LinkState = LinkState.Off,
    val pcVersion: String = "",
    val profiles: List<Profile> = emptyList(),
    val profilesLoaded: Boolean = false,
    val instances: List<Instance> = emptyList(),
    /** Number of the TSReader all commands go to, 0 for none. */
    val attached: Int = 0,
    val attachedProfile: String? = null,
    /**
     * The PC knows on this connection that the commands go to [attached]. After a new login that takes a moment, while the
     * last values of the TSReader are still on the screen.
     */
    val attachedNow: Boolean = false,
    /** The profile that is being started or attached. */
    val opening: String? = null,
    val status: Status? = null,
    val history: SignalHistory = SignalHistory(),
    val programs: List<Program> = emptyList(),
    val programsVersion: Long = -1,
    val scan: Scan = Scan(),
    val satellites: List<Satellite>? = null,
    val transponders: Map<Int, List<Transponder>> = emptyMap(),
    /** This device may move the dish. */
    val mayMoveDish: Boolean = false,
    val positioner: PositionerInfo? = null,
    val arc: Arc = Arc(),
    /** The transponders, by the number of the satellite in [arc]. */
    val arcItems: Map<Int, List<ScanItem>> = emptyMap(),
    val arcInfo: ArcInfo? = null,
    val arcIgnored: List<ArcIgnored> = emptyList(),
) {
    val online: Boolean get() = link is LinkState.Online

    /** Commands reach the TSReader that is on the screen, and its values are new. */
    val ready: Boolean get() = online && attached != 0 && attachedNow

    val instance: Instance? get() = instances.firstOrNull { it.instance == attached }

    val selectedProgram: Program? get() = status?.program?.takeIf { it != 0 }?.let { n -> programs.firstOrNull { it.program == n } }

    /** Changes when another transponder is tuned. */
    val tuned: Any? get() = status?.tuning?.let { Triple(it.frequency, it.polarity, it.input) }

    val canMoveDish: Boolean get() = mayMoveDish && status?.can?.positioner == true
}
