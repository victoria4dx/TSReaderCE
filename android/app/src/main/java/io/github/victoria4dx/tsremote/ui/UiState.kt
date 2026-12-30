package io.github.victoria4dx.tsremote.ui

import androidx.annotation.StringRes
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.Stable
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.ui.graphics.ImageBitmap
import io.github.victoria4dx.tsremote.data.PairedHost
import io.github.victoria4dx.tsremote.data.RecentTuning
import io.github.victoria4dx.tsremote.data.Settings
import io.github.victoria4dx.tsremote.data.ThemeChoice
import io.github.victoria4dx.tsremote.live.LiveState
import io.github.victoria4dx.tsremote.live.Quality
import io.github.victoria4dx.tsremote.net.ArcIgnored
import io.github.victoria4dx.tsremote.net.ArcPlace
import io.github.victoria4dx.tsremote.net.Event
import io.github.victoria4dx.tsremote.net.Folders
import io.github.victoria4dx.tsremote.net.Instance
import io.github.victoria4dx.tsremote.net.PairingLink
import io.github.victoria4dx.tsremote.net.Profile
import io.github.victoria4dx.tsremote.net.Program
import io.github.victoria4dx.tsremote.net.Satellite
import io.github.victoria4dx.tsremote.net.ScanItem
import io.github.victoria4dx.tsremote.session.Direction
import io.github.victoria4dx.tsremote.session.SessionState
import kotlinx.serialization.Serializable

enum class Section { LIVE, PROGRAMS, TUNE, DISH, MORE }

enum class TunePart { SATELLITES, SCAN, ARC, MANUAL, RECENT }

enum class PageKind { PROFILES, RECORD, GUIDE, ALIGN, PCS, PAIR, SETTINGS, ABOUT, LICENSE }

@Immutable
@Serializable
data class Page(val kind: PageKind, val arg: Int = 0)

/** Where the user is. Survives the end of the process. */
@Immutable
@Serializable
data class Nav(
    val section: Section = Section.LIVE,
    val tunePart: TunePart = TunePart.SATELLITES,
    val pages: List<Page> = emptyList(),
    val fullscreen: Boolean = false,
) {
    val page: Page? get() = pages.lastOrNull()
}

@Immutable
data class GuideState(
    val program: Int = 0,
    val name: String = "",
    val loading: Boolean = false,
    val events: List<Event> = emptyList(),
    val problem: String? = null,
)

enum class PairProblem { NOT_A_LINK, OTHER_VERSION, DAMAGED, BAD_ADDRESS, BAD_CODE, UNREACHABLE, OTHER_PC, WRONG_CODE, NOT_PAIRING, NOT_GENUINE, FAILED }

/** [link]: from a QR code or a link, waits for the confirmation of the user. */
@Immutable
data class PairingState(
    val link: PairingLink? = null,
    val working: Boolean = false,
    val problem: PairProblem? = null,
    val detail: String = "",
)

/** Something the user has to decide before it happens. */
@Immutable
class Question(val about: About, val confirm: () -> Unit) {
    @Immutable
    sealed interface About {
        data class TunerInUse(val profile: Profile, val holders: List<Instance>) : About
        data class CloseInstance(val title: String, val recording: Boolean) : About
        data class RecordingRuns(val file: String) : About
        /** Something else on the PC would be lost, [text] of the PC says what. */
        data class LosesOnPc(val text: String) : About
        data class StopRecording(val name: String) : About
        data class StorePosition(val position: Int) : About
        data class SetLimit(val limit: String) : About
        data class RemovePc(val name: String) : About
    }
}

/** A short message at the bottom of the screen: text of the PC, or one of the app. */
@Immutable
data class Message(val text: String? = null, @StringRes val resource: Int = 0, val argument: String? = null)

/** A key is being entered for a program. [sent]: the last one, [checksumWrong] and [problem] are about that. */
@Immutable
class KeyEntry(val program: Int, val name: String, val working: Boolean = false, val sent: String = "", val checksumWrong: Boolean = false, val problem: String? = null)

/** The folders of the PC are on the screen. */
@Immutable
data class FolderChoice(val folders: Folders? = null, val loading: Boolean = true, val problem: String? = null)

fun arcKey(run: Int, item: ScanItem, picture: Int) = "$run ${item.index} ${item.grab} $picture"

/** Preview pictures by program number. */
@Stable
class Thumbnails {
    val pictures = mutableStateMapOf<Int, ImageBitmap>()

    /** The ones of Blindscan the Belt, see [arcKey]. */
    val arc = mutableStateMapOf<String, ImageBitmap>()
}

@Immutable
data class UiState(
    val hosts: List<PairedHost> = emptyList(),
    val host: PairedHost? = null,
    val session: SessionState = SessionState(),
    val live: LiveState = LiveState(),
    val settings: Settings = Settings(),
    val nav: Nav = Nav(),
    val moving: Direction? = null,
    val recent: List<RecentTuning> = emptyList(),
    val guide: GuideState = GuideState(),
    val pairing: PairingState = PairingState(),
    val question: Question? = null,
    val key: KeyEntry? = null,
    val folders: FolderChoice? = null,
    /** Where recordings go, null for the folder the PC chooses. */
    val recordFolder: String? = null,
    /** Android doesn't let the app into the home network yet. */
    val homeNetworkBlocked: Boolean = false,
    val appVersion: String = "",
)

/** The PC may not know the name yet when the stream begins; the list of the programs gets it a moment later. */
val UiState.liveName: String
    get() = live.name.ifBlank { session.programs.firstOrNull { it.program == live.program }?.name.orEmpty() }

/** Everything the user can do. The screens know only this, so they can be shown without a PC. */
@Suppress("TooManyFunctions")
interface RemoteActions {
    // Moving around
    fun openSection(section: Section) {}
    fun openTunePart(part: TunePart) {}
    fun openPage(page: Page) {}
    fun back() {}
    fun setFullscreen(on: Boolean) {}
    fun answer(yes: Boolean) {}

    // PCs
    fun selectHost(id: String) {}
    fun removeHost(id: String) {}
    fun setOwnAddress(id: String, address: String): Boolean = true
    fun retryNow() {}
    fun allowHomeNetwork() {}
    fun offerLink(text: String) {}
    fun pairWithLink() {}
    fun pairWithCode(address: String, code: String) {}
    fun forgetPairing() {}

    // Profiles
    fun reloadProfiles() {}
    fun openProfile(profile: Profile) {}
    fun closeProfile(profile: Profile) {}

    // Live picture
    fun startLive() {}
    fun stopLive() {}
    fun setQuality(quality: Quality) {}
    fun setAudio(pid: Int) {}
    fun setMuted(muted: Boolean) {}

    // Programs
    fun showsPrograms(visible: Boolean) {}
    fun select(program: Program, pid: Int = 0) {}
    fun wantThumbnail(program: Program) {}
    fun loadGuide(program: Int) {}
    fun askKey(program: Program) {}
    fun sendKey(key: String, force: Boolean) {}
    fun closeKey() {}

    // Recording: kind is program, all or pids
    fun record(kind: String, program: Int = 0, pids: List<Int> = emptyList(), minutes: Int? = null, name: String = "") {}
    fun stopRecording() {}
    /** null: where recordings go now, empty: the drives of the PC. */
    fun openFolder(path: String?) {}
    fun chooseFolder(path: String?) {}
    fun closeFolders() {}

    // Tuning
    fun loadSatellites() {}
    fun loadTransponders(satellite: Int) {}
    fun tune(tuning: RecentTuning) {}
    fun tuneAgain() {}
    fun startScan(from: Double?, to: Double?, polarity: String?) {}
    fun stopScan() {}
    fun tuneToScanned(index: Int, program: Int = 0, pid: Int = 0) {}

    // Blindscan the Belt
    fun showsArc(visible: Boolean) {}
    fun loadArcInfo() {}
    fun setArcPlaces(places: List<ArcPlace>) {}
    /** null: stays as it is on the PC. */
    fun startArc(from: Double?, to: Double?, polarity: String?, peak: Boolean, speed: Double?) {}
    fun stopArc() {}
    fun dishIsThere() {}
    fun tuneToArc(item: ScanItem, program: Int = 0, pid: Int = 0) {}
    fun wantArcPicture(item: ScanItem, picture: Int) {}
    fun ignoreArc(item: ScanItem) {}
    fun dontIgnoreArc(one: ArcIgnored) {}

    // Dish
    fun holdDish(direction: Direction) {}
    fun releaseDish() {}
    fun stopDish() {}
    fun stepDish(direction: Direction, steps: Int) {}
    fun goToPosition(position: Int) {}
    fun goToOrbital(orbital: Double, west: Boolean) {}
    fun goToSatellite(satellite: Satellite) = goToOrbital(satellite.orbital, satellite.west)
    fun storePosition(position: Int) {}
    fun assignPosition(satellite: Satellite, position: Int?) {}
    fun setLimit(limit: String) {}
    fun setAlignTone(on: Boolean) {}

    // Settings
    fun setTheme(theme: ThemeChoice) {}
    fun setSystemColors(on: Boolean) {}
    fun setQualityHome(quality: Quality) {}
    fun setQualityInternet(quality: Quality) {}
    fun setAutoPlay(on: Boolean) {}
    fun setKeepScreenOn(on: Boolean) {}
}
