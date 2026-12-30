package io.github.victoria4dx.tsremote.ui

import android.content.pm.PackageManager
import androidx.activity.ComponentActivity
import androidx.compose.foundation.Image
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.unit.Density
import com.github.takahirom.roborazzi.ExperimentalRoborazziApi
import com.github.takahirom.roborazzi.captureRoboImage
import io.github.victoria4dx.tsremote.data.ThemeChoice
import io.github.victoria4dx.tsremote.live.LivePhase
import io.github.victoria4dx.tsremote.live.LiveProblem
import io.github.victoria4dx.tsremote.live.LiveState
import io.github.victoria4dx.tsremote.live.Quality
import io.github.victoria4dx.tsremote.net.Folder
import io.github.victoria4dx.tsremote.net.Folders
import io.github.victoria4dx.tsremote.net.PairingLink
import io.github.victoria4dx.tsremote.net.Recording
import io.github.victoria4dx.tsremote.session.Direction
import io.github.victoria4dx.tsremote.session.LinkProblem
import io.github.victoria4dx.tsremote.session.LinkState
import io.github.victoria4dx.tsremote.session.SessionState
import io.github.victoria4dx.tsremote.session.SignalHistory
import io.github.victoria4dx.tsremote.ui.panes.LocalClock
import io.github.victoria4dx.tsremote.ui.parts.LocalPictureInPicture
import io.github.victoria4dx.tsremote.ui.parts.LocalVideoSurface
import io.github.victoria4dx.tsremote.ui.theme.RemoteTheme
import java.io.File
import java.util.Locale
import java.util.TimeZone
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.ParameterizedRobolectricTestRunner
import org.robolectric.ParameterizedRobolectricTestRunner.Parameters
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.GraphicsMode

/** A device: size of the window in dp and density in dpi. */
enum class Device(val width: Int, val height: Int, val dpi: Int, val folds: List<Fold> = emptyList()) {
    PHONE(411, 923, 420),
    LONG_PHONE(411, 1700, 280),
    PHONE_LANDSCAPE(923, 411, 420),
    SMALL_PHONE(360, 800, 320),
    COVER(411, 960, 420),
    TRIFOLD(1080, 792, 320),
    TRIFOLD_UPRIGHT(792, 1080, 320),
    BOOK(1080, 792, 320, listOf(Fold(vertical = true, halfOpened = true, separating = true, left = 540f, top = 0f, right = 540f, bottom = 792f))),
    TABLETOP(841, 701, 420, listOf(Fold(vertical = false, halfOpened = true, separating = true, left = 0f, top = 350.5f, right = 841f, bottom = 350.5f))),
    TABLET(1691, 1056, 280),
    TABLET_UPRIGHT(1056, 1691, 280),
}

/** One picture: which device, which state, which look. */
data class Shot(val name: String, val device: Device, val state: UiState, val dark: Boolean = true, val fontScale: Float = 1f, val pip: Boolean = false, val drafts: Map<String, Any> = emptyMap())

/**
 * Draws the screens with the real Android graphics and stores them as pictures: build/screens, or the folder in the
 * property tsremote.shots. Nothing is compared; a screen that can't be laid out fails.
 */
@OptIn(ExperimentalRoborazziApi::class)
@RunWith(ParameterizedRobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
class ScreensTest(name: String) {
    private val shot = shots.first { it.name == name }

    @get:Rule
    val compose = createAndroidComposeRule<ComponentActivity>()

    @Test
    fun draw() {
        Locale.setDefault(Locale.US)
        TimeZone.setDefault(TimeZone.getTimeZone("UTC"))
        val device = shot.device
        val night = if (shot.dark) "night" else "notnight"
        RuntimeEnvironment.setQualifiers("w${device.width}dp-h${device.height}dp-$night-${device.dpi}dpi")
        compose.activityRule.scenario.recreate()
        // The test device has no camera by itself
        shadowOf(RuntimeEnvironment.getApplication().packageManager).setSystemFeature(PackageManager.FEATURE_CAMERA_ANY, true)
        compose.mainClock.autoAdvance = false
        val link = shot.state.session.link
        val state = if (link !is LinkState.Waiting) shot.state
        else shot.state.copy(session = shot.state.session.copy(link = link.copy(retryAt = System.nanoTime() / 1_000_000 + 7_000)))
        val picture = Samples.picture(960, 540).asImageBitmap()
        val drafts = Drafts(mutableStateMapOf<String, Any?>().apply { putAll(shot.drafts) })
        compose.setContent {
            val density = LocalDensity.current
            CompositionLocalProvider(
                LocalClock provides { Samples.NOW },
                LocalDensity provides Density(density.density, shot.fontScale),
                LocalPictureInPicture provides {},
                LocalVideoSurface provides { modifier -> if (shot.state.live.phase == LivePhase.PLAYING) Image(picture, null, modifier, contentScale = ContentScale.FillBounds) },
            ) {
                RemoteTheme(ThemeChoice.SYSTEM, false) {
                    RemoteApp(
                        state, object : RemoteActions {}, Samples.thumbnails,
                        chooseLayout(device.width.toFloat(), device.height.toFloat(), device.folds), inPictureInPicture = shot.pip,
                        drafts = drafts,
                    )
                }
            }
        }
        // Long enough for the menus and rings to have settled, too short for the video controls to vanish
        compose.mainClock.advanceTimeBy(1_500)
        val folder = File(System.getProperty("tsremote.shots") ?: "build/screens").apply { mkdirs() }
        compose.onRoot().captureRoboImage(File(folder, "${shot.name}.png"))
    }

    companion object {
        private val base = Samples.state

        private fun at(section: Section, part: TunePart = TunePart.SATELLITES) = base.copy(nav = Nav(section, part))
        private fun page(kind: PageKind, arg: Int = 0, from: UiState = base) = from.copy(nav = Nav(Section.MORE, pages = listOf(Page(kind, arg))))

        private val off = base.copy(live = LiveState(), session = base.session.copy(status = Samples.status.copy(recording = Recording())))
        private fun arc(active: Boolean) = off.copy(
            nav = Nav(Section.TUNE, TunePart.ARC),
            session = off.session.copy(arc = Samples.arc.copy(active = active, moving = active), arcItems = Samples.arcItems, arcInfo = Samples.arcInfo, arcIgnored = Samples.arcIgnored),
        )
        private val lost = base.copy(
            session = base.session.copy(link = LinkState.Waiting(3, 0, LinkProblem.UNREACHABLE)),
            live = base.live.copy(phase = LivePhase.CONNECTING, problem = LiveProblem.NO_CONNECTION),
        )
        private val first = UiState(appVersion = "1.1")
        private val link = PairingLink.parse("tsreader://pair?v=1&c=ABCDEFGHJKMN&f=lz908JZz19wFb0xOQH-NUeN6lj_SuV60rqIUettk2iY&a=192.168.1.20&n=Living%20room%20PC").link
        private val fresh = base.copy(session = SessionState(LinkState.Online("tv.example.org", false), profiles = base.session.profiles, profilesLoaded = true), live = LiveState())

        private val shots = buildList {
            // The phone, screen by screen
            add(Shot("phone_live", Device.PHONE, at(Section.LIVE)))
            add(Shot("phone_live_light", Device.PHONE, at(Section.LIVE), dark = false))
            add(Shot("phone_programs", Device.PHONE, at(Section.PROGRAMS)))
            add(Shot("phone_programs_light", Device.PHONE, at(Section.PROGRAMS), dark = false))
            add(Shot("phone_tune_satellites", Device.PHONE, at(Section.TUNE)))
            add(Shot("phone_tune_manual", Device.PHONE, off.copy(nav = Nav(Section.TUNE, TunePart.MANUAL))))
            add(Shot("phone_tune_recent", Device.PHONE, at(Section.TUNE, TunePart.RECENT), dark = false))
            add(Shot("phone_scan", Device.PHONE, off.copy(nav = Nav(Section.TUNE, TunePart.SCAN))))
            add(Shot("phone_dish", Device.PHONE, off.copy(nav = Nav(Section.DISH))))
            add(Shot("phone_dish_moving_light", Device.PHONE, off.copy(nav = Nav(Section.DISH), moving = Direction.EAST), dark = false))
            add(Shot("phone_more", Device.PHONE, at(Section.MORE)))
            add(Shot("phone_align", Device.PHONE, page(PageKind.ALIGN, from = Samples.aligning)))
            add(Shot("phone_align_lock_light", Device.PHONE, page(PageKind.ALIGN), dark = false))
            add(Shot("phone_no_lock", Device.PHONE, Samples.aligning))
            add(Shot("phone_lost", Device.PHONE, lost))
            add(Shot("phone_refused_light", Device.PHONE, base.copy(session = base.session.copy(link = LinkState.Refused, status = null, attached = 0), live = LiveState()), dark = false))
            add(Shot("phone_choose_profile", Device.PHONE, fresh))
            add(Shot("phone_profiles", Device.PHONE, page(PageKind.PROFILES)))
            add(Shot("phone_record", Device.PHONE, page(PageKind.RECORD, from = off)))
            add(Shot("phone_record_folder", Device.PHONE, page(PageKind.RECORD, from = off.copy(recordFolder = "D:\\Recordings\\News", folders = FolderChoice(Folders("D:\\Recordings", "D:\\", 1_830_000_000_000, listOf(Folder("Films"), Folder("News"), Folder("Sport"))), false)))))
            // Not the dialog for the key: a text field inside a dialog never gets idle in Robolectric. remote_emulator_test.py shows it
            add(Shot("phone_scrambled", Device.PHONE, off.copy(session = off.session.copy(status = off.session.status!!.copy(program = 6)), live = LiveState(LivePhase.WAITING, 4016, Quality.ORIGINAL, message = "This program is scrambled"))))
            add(Shot("phone_scan_open", Device.PHONE, off.copy(session = off.session.copy(scan = Samples.scan.copy(active = false, phase = "done")), nav = Nav(Section.TUNE, TunePart.SCAN)), drafts = mapOf("scan.open" to 0)))
            add(Shot("phone_arc", Device.LONG_PHONE, arc(true)))
            add(Shot("phone_arc_running", Device.PHONE, arc(true)))
            add(Shot("phone_arc_setup", Device.LONG_PHONE, arc(false), drafts = mapOf("arc.satellites" to true, "arc.ignored" to true)))
            add(Shot("phone_arc_setup_light", Device.PHONE, arc(false).let { it.copy(session = it.session.copy(mayMoveDish = false, arcInfo = Samples.arcInfo.copy(tuners = Samples.arcInfo.tuners.take(1)))) }, dark = false))
            add(Shot("phone_dish_list", Device.LONG_PHONE, off.copy(nav = Nav(Section.DISH), session = off.session.copy(history = SignalHistory())), drafts = mapOf("dish.stored" to true, "dish.satellite 4016" to 3, "dish.position" to "44")))
            add(Shot("phone_guide", Device.PHONE, page(PageKind.GUIDE, 3)))
            add(Shot("phone_pcs", Device.PHONE, page(PageKind.PCS)))
            add(Shot("phone_settings", Device.PHONE, page(PageKind.SETTINGS)))
            add(Shot("phone_about", Device.PHONE, page(PageKind.ABOUT), dark = false))
            add(Shot("phone_license", Device.PHONE, page(PageKind.LICENSE)))
            add(Shot("phone_first_start", Device.PHONE, first))
            add(Shot("phone_first_start_light", Device.PHONE, first, dark = false))
            add(Shot("phone_pair_confirm", Device.PHONE, first.copy(pairing = PairingState(link = link), nav = Nav(pages = listOf(Page(PageKind.PAIR))))))
            add(Shot("phone_pair_problem", Device.PHONE, first.copy(pairing = PairingState(problem = PairProblem.WRONG_CODE), homeNetworkBlocked = true)))
            add(Shot("phone_question", Device.PHONE, base.copy(question = Question(Question.About.TunerInUse(base.session.profiles[0], base.session.instances.take(1))) {})))
            add(Shot("phone_landscape_programs", Device.PHONE_LANDSCAPE, at(Section.PROGRAMS)))
            add(Shot("phone_landscape_dish", Device.PHONE_LANDSCAPE, at(Section.DISH)))
            add(Shot("phone_fullscreen", Device.PHONE_LANDSCAPE, base.copy(nav = Nav(fullscreen = true))))
            add(Shot("phone_align_landscape", Device.PHONE_LANDSCAPE, page(PageKind.ALIGN, from = Samples.aligning)))
            add(Shot("phone_pip", Device.PHONE_LANDSCAPE, base, pip = true))

            // Narrow, and with large letters
            add(Shot("small_live", Device.SMALL_PHONE, at(Section.LIVE)))
            add(Shot("small_programs", Device.SMALL_PHONE, at(Section.PROGRAMS), dark = false))
            add(Shot("small_dish", Device.SMALL_PHONE, at(Section.DISH)))
            add(Shot("large_font_live", Device.PHONE, off.copy(nav = Nav(Section.LIVE)), fontScale = 1.5f))
            add(Shot("large_font_programs", Device.PHONE, at(Section.PROGRAMS), fontScale = 1.5f, dark = false))
            add(Shot("large_font_scan", Device.PHONE, off.copy(nav = Nav(Section.TUNE, TunePart.SCAN)), fontScale = 1.5f))
            add(Shot("large_font_dish", Device.PHONE, off.copy(nav = Nav(Section.DISH)), fontScale = 1.5f))
            add(Shot("large_font_align", Device.PHONE, page(PageKind.ALIGN), fontScale = 1.5f))

            // Folded and unfolded
            add(Shot("cover_live", Device.COVER, at(Section.LIVE)))
            add(Shot("cover_tune", Device.COVER, at(Section.TUNE), dark = false))
            add(Shot("trifold_programs", Device.TRIFOLD, at(Section.LIVE)))
            add(Shot("trifold_programs_light", Device.TRIFOLD, at(Section.LIVE), dark = false))
            add(Shot("trifold_scan", Device.TRIFOLD, at(Section.TUNE, TunePart.SCAN)))
            add(Shot("trifold_arc", Device.TRIFOLD, arc(true), dark = false))
            add(Shot("trifold_dish", Device.TRIFOLD, at(Section.DISH)))
            add(Shot("trifold_align", Device.TRIFOLD, page(PageKind.ALIGN)))
            add(Shot("trifold_large_font", Device.TRIFOLD, at(Section.LIVE), fontScale = 1.5f))
            add(Shot("trifold_upright", Device.TRIFOLD_UPRIGHT, at(Section.LIVE)))
            add(Shot("trifold_pairing", Device.TRIFOLD, first))
            add(Shot("book_programs", Device.BOOK, at(Section.LIVE)))
            add(Shot("tabletop_programs", Device.TABLETOP, at(Section.LIVE)))
            add(Shot("tabletop_dish_light", Device.TABLETOP, at(Section.DISH), dark = false))

            // The big tablet
            add(Shot("tablet_dashboard", Device.TABLET, at(Section.LIVE)))
            add(Shot("tablet_dashboard_light", Device.TABLET, at(Section.LIVE), dark = false))
            add(Shot("tablet_tune", Device.TABLET, off.copy(nav = Nav(Section.TUNE))))
            add(Shot("tablet_arc", Device.TABLET, arc(true)))
            add(Shot("tablet_aligning", Device.TABLET, Samples.aligning))
            add(Shot("tablet_large_font", Device.TABLET, at(Section.LIVE), fontScale = 1.5f))
            add(Shot("tablet_profiles", Device.TABLET, page(PageKind.PROFILES)))
            add(Shot("tablet_upright", Device.TABLET_UPRIGHT, at(Section.LIVE)))
        }

        /** The names only: Robolectric loads the classes again for every version of Android. */
        @JvmStatic
        @Parameters(name = "{0}")
        fun shots(): List<Array<Any>> = shots.map { arrayOf(it.name) }
    }
}
