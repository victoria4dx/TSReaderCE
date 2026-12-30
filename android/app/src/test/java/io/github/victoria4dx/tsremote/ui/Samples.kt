package io.github.victoria4dx.tsremote.ui

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Shader
import androidx.compose.ui.graphics.asImageBitmap
import io.github.victoria4dx.tsremote.data.PairedHost
import io.github.victoria4dx.tsremote.data.RecentTuning
import io.github.victoria4dx.tsremote.live.LivePhase
import io.github.victoria4dx.tsremote.live.LiveState
import io.github.victoria4dx.tsremote.live.Quality
import io.github.victoria4dx.tsremote.net.Abilities
import io.github.victoria4dx.tsremote.net.AudioTrack
import io.github.victoria4dx.tsremote.net.Event
import io.github.victoria4dx.tsremote.net.Instance
import io.github.victoria4dx.tsremote.net.LastPosition
import io.github.victoria4dx.tsremote.net.Pid
import io.github.victoria4dx.tsremote.net.PositionerInfo
import io.github.victoria4dx.tsremote.net.Profile
import io.github.victoria4dx.tsremote.net.Program
import io.github.victoria4dx.tsremote.net.Recording
import io.github.victoria4dx.tsremote.net.Satellite
import io.github.victoria4dx.tsremote.net.Scan
import io.github.victoria4dx.tsremote.net.ScanItem
import io.github.victoria4dx.tsremote.net.ScanService
import io.github.victoria4dx.tsremote.net.Status
import io.github.victoria4dx.tsremote.net.Transponder
import io.github.victoria4dx.tsremote.net.Arc
import io.github.victoria4dx.tsremote.net.ArcIgnored
import io.github.victoria4dx.tsremote.net.ArcInfo
import io.github.victoria4dx.tsremote.net.ArcPicture
import io.github.victoria4dx.tsremote.net.ArcPlace
import io.github.victoria4dx.tsremote.net.ArcSatellite
import io.github.victoria4dx.tsremote.net.ArcTuner
import io.github.victoria4dx.tsremote.net.Tuning
import io.github.victoria4dx.tsremote.session.LinkState
import io.github.victoria4dx.tsremote.session.Sample
import io.github.victoria4dx.tsremote.session.SessionState
import io.github.victoria4dx.tsremote.session.SignalHistory
import kotlin.math.sin

/** Invented but realistic data for the pictures of the screens. */
object Samples {
    /** 2026-12-24 20:12 UTC. */
    const val NOW = 1_798_143_120_000L
    private const val HALF_HOUR = 1_798_142_400L

    private fun pids(base: Int, video: String?, codec: String = "H.264 Video", rate: Long = 9_300_000, vararg audio: String, scrambled: Boolean = false) = buildList {
        if (video != null) add(Pid(base + 1, 27, codec, "video", video, rate, scrambled = scrambled))
        audio.forEachIndexed { i, language -> add(Pid(base + 2 + i, 129, if (i == 0) "AC-3 Audio" else "MPEG-1 Audio", "audio", if (i == 0) "5.1" else "2.0", if (i == 0) 384_000 else 192_000, language, scrambled)) }
        add(Pid(base + 9, 6, "DVB Subtitles", "other", "", 24_000, audio.firstOrNull().orEmpty()))
    }

    private fun program(number: Int, name: String, provider: String, pids: List<Pid>, now: String? = null, next: String? = null, scrambled: Boolean = false, radio: Boolean = false) =
        Program(
            number, name, provider, number * 16, number * 16 + 1, scrambled, if (radio) 2 else 1,
            now?.let { Event(it, HALF_HOUR, 3600, "An invented event.") }, next?.let { Event(it, HALF_HOUR + 3600, 1800) }, pids,
        )

    val programs = listOf(
        program(1, "PBS HD", "PBS", pids(16, "1920x1080", audio = arrayOf("eng", "spa")), "Nature: The Great River", "News at the full hour"),
        program(2, "PBS Kids", "PBS", pids(32, "1280x720", "MPEG-2 Video", 4_200_000, "eng"), "The little lighthouse", "Science tonight"),
        program(3, "HD01", "PBS", pids(48, "1920x1080", rate = 14_200_000, audio = arrayOf("eng", "spa", "mul")), "A very long title of a documentary about antennas, dishes and the people who align them", "Late movie"),
        program(4, "Create", "PBS", pids(64, "720x480", "MPEG-2 Video", 3_100_000, "eng"), "The kitchen garden", "Antiques on the road"),
        program(5, "World", "PBS", pids(80, "720x480", "MPEG-2 Video", 2_800_000, "eng")),
        program(6, "Backhaul feed with a rather long name 6", "", pids(96, "1920x1080", audio = arrayOf("und"), scrambled = true), scrambled = true),
        program(7, "Classical 24", "MPR", pids(112, null, audio = arrayOf("eng")), "Concert hall", "Morning music", radio = true),
        program(8, "Jazz at night", "WBGO", pids(128, null, audio = arrayOf("eng")), radio = true),
    )

    private val profiles = listOf(
        Profile("", "Default", source = "TBS6904SEA", index = 1),
        Profile("KuV", "1.8m Ku-V (99W)", source = "TBS6904SEA", index = 1, running = true, instance = 4016),
        Profile("KuH", "1.8m Ku-H (99W)", source = "TBS6904SEB", index = 2, running = true, instance = 5128),
        Profile("CV", "3.1m C-V (103W)", source = "TBS6904SEC", index = 3),
        Profile("Multi", "90cm Ku multi switch, a profile with quite a long name", source = "TBS6904SED", index = 4),
        Profile("Antenna", "Antenna", source = "HDHomeRun"),
    )

    private val instances = listOf(
        Instance(4016, "KuV", "1.8m Ku-V (99W)", "running", recording = true),
        Instance(5128, "KuH", "1.8m Ku-H (99W)", "running"),
    )

    val status = Status(
        instance = 4016, profile = "KuV", version = "2.9.1", state = "running", source = "TBS6904SEA",
        tuning = Tuning("satellite", 12140.0, "V", 29994, 1, 10750.0, true, "12140 MHz V 29994"),
        lock = true, rf = -23.4, snr = 16.2, minSnr = 7.9, margin = 8.3, ber = 0.0, quality = 81, strength = 87, type = "DVB-S2 8PSK 3/4", network = "DVB",
        rate = 59_412_000, runTime = 9_312, program = 3, tables = true, tablesVersion = 1,
        can = Abilities(satellite = true, scan = true, positioner = true, video = true, original = true, folders = true, positions = true, keys = true, arc = true),
        recording = Recording(true, "program", 3, "HD01", "HD01 2026-12-24 1945.ts", 2_871_000_000, 1_634),
    )

    /** Three minutes: a dish that is being moved until the signal locks, then steady. */
    private fun history(minutes: Int = 4, lockAt: Int = 70): SignalHistory {
        var history = SignalHistory()
        for (i in 0 until minutes * 60) {
            val rise = if (i < lockAt) 1.5f + 14f * i / lockAt * (0.7f + 0.3f * sin(i / 5f)) else 16.1f
            val snr = rise + 0.25f * sin(i / 2.3f) + 0.15f * sin(i * 1.7f)
            history = history.plus(Sample(i * 1000L, snr.coerceAtLeast(0f), snr >= 7.9f, 0))
        }
        return history
    }

    private val satellites = listOf(
        Satellite(0, "Galaxy 16", 99.0, true, 24, 12), Satellite(1, "SES-3", 103.0, true, 31, 70), Satellite(2, "Galaxy 19", 97.0, true, 46),
        Satellite(3, "AMC-11", 131.0, true, 24), Satellite(4, "Hispasat 30W-5", 30.0, true, 58), Satellite(5, "Astra 19.2", 19.2, false, 97),
    )

    private val transponders = listOf(
        Transponder(11720.0, "H", 30000), Transponder(11740.0, "V", 30000), Transponder(11780.0, "H", 30000, "Agency"), Transponder(11930.0, "H", 20000, "Sport TV"),
        Transponder(12060.0, "V", 5000, "Studio B"), Transponder(12140.0, "V", 29994, "PBS"), Transponder(12180.0, "V", 30000),
    )

    private fun service(p: Program) = ScanService(p.program, p.name, p.provider, if (p.serviceType == 2) "radio" else "tv", p.scrambled, p.pids)

    val scan = Scan(
        active = true, phase = "check", percent = 62, message = "Reading 4 of 6", from = 11700.0, to = 12200.0, polarity = "both", version = 4,
        items = listOf(
            ScanItem(0, 11779.7, "H", 30000, "DVB-S2 QPSK 3/4", "done", true, -21.0, 12.4, 4.5, 44_000_000, "DVB", 1, listOf(service(programs[4]), service(programs[0]))),
            ScanItem(1, 11929.7, "H", 20000, "DVB-S QPSK 5/6", "done", true, -24.0, 10.1, 2.2, 30_000_000, "DVB", 2, listOf(service(programs[3]))),
            ScanItem(2, 12059.7, "V", 5000, "DVB-S2 8PSK 2/3", "done", true, -30.0, 9.0, 0.4, 9_000_000, "DVB", 3, listOf(service(programs[5]))),
            ScanItem(3, 12139.7, "V", 29994, "DVB-S2 8PSK 3/4", "done", true, -23.4, 16.2, 8.3, 59_400_000, "DVB", 4, programs.map(::service)),
            ScanItem(4, 12157.1, "V", 1200, "", "checking"),
            ScanItem(5, 12192.6, "V", 1200, "", "found"),
        ),
    )

    private val arcTuners = listOf(ArcTuner("2.8m C-H", "H", 3700.0, 4200.0, true), ArcTuner("2.8m Ku-V (linear)", "V", 11700.0, 12200.0))
    val arcInfo = ArcInfo(3700.0, 4200.0, "H", true, 1.5, arcTuners, listOf(
        ArcPlace(97.0, true, "Galaxy 19", 2, true, listOf(0)), ArcPlace(99.0, true, "Galaxy 16", 12, true), ArcPlace(103.0, true, "SES-3", 70, true, listOf(0, 1)), ArcPlace(131.0, true, "AMC-11", 5, false),
    ))
    val arc = Arc(true, true, 45, "Satellite 3 of 3, 103.0 W: the dish moves", 2, 1, 9, listOf(
        ArcSatellite(97.0, true, "Galaxy 19", "done", count = 2, locked = 2, ignored = 1), ArcSatellite(99.0, true, "Galaxy 16", "done", "2.8m Ku-V (linear): Cannot connect to the tuner", "0.4 dB better", 1, 1),
        ArcSatellite(103.0, true, "SES-3", "running"),
    ))
    private fun pictures(vararg numbers: Int) = programs.filter { it.program in numbers }.map { ArcPicture(it.program, it.pids[0].pid, it.name, if (it.program == 5) "waiting" else "there") }
    val arcItems = mapOf(
        0 to listOf(scan.items[0].copy(pictures = pictures(5, 1), grab = 1), scan.items[1].copy(pictures = pictures(4), grab = 1)),
        1 to listOf(scan.items[3].copy(tuner = "2.8m Ku-V (linear)", pictures = pictures(1, 2, 3, 4), grab = 1)),
    )
    val arcIgnored = listOf(ArcIgnored(97.0, true, 11836.0, "V", 20770, "Teleshop"))

    val session = SessionState(
        link = LinkState.Online("192.168.1.20", true), pcVersion = "2.9.1", profiles = profiles, profilesLoaded = true, instances = instances,
        attached = 4016, attachedNow = true, attachedProfile = "KuV", status = status, history = history(), programs = programs, programsVersion = 1, scan = scan,
        satellites = satellites, transponders = mapOf(0 to transponders), mayMoveDish = true,
        positioner = PositionerInfo(40.0, -100.0, 255, LastPosition("position", 3)),
    )

    private val hosts = listOf(
        PairedHost("a", "Living room PC", listOf("192.168.1.20:14390", "tv.example.org:14390")),
        PairedHost("b", "Garage", listOf("192.168.1.31:14390"), "garage.example.org:14390"),
    )

    val state = UiState(
        hosts = hosts, host = hosts[0], session = session,
        live = LiveState(LivePhase.PLAYING, 4016, Quality.P720, program = 3, name = "HD01", audio = 50, tracks = listOf(AudioTrack(50, "AC-3 Audio", "eng"), AudioTrack(51, "MPEG-1 Audio", "spa"))),
        recent = listOf(RecentTuning(12140.0, "V", 29994, 1, "PBS"), RecentTuning(4120.0, "V", 4937, null, "Weather loop"), RecentTuning(11780.0, "H", 30000)),
        guide = GuideState(3, "HD01", events = List(14) { Event(listOf("Late movie", "News at the full hour", "Science tonight: a long evening about radio telescopes and what they hear", "Weather")[it % 4], HALF_HOUR + it * 2_700L, 2_700, if (it % 3 == 2) "" else "An invented event for the picture of this screen. It has a text of two lines or a little more on a phone.") }),
        appVersion = "1.1",
    )

    /** A dish that is being aligned: a level, but no lock. */
    val aligning = state.copy(
        session = session.copy(
            status = status.copy(lock = false, snr = 5.8, margin = -2.1, rf = -34.2, quality = 29, rate = 0, type = "", network = "", tables = false, ber = null, recording = Recording(), program = 0),
            history = history(3, 400), programs = emptyList(),
        ),
        live = LiveState(LivePhase.WAITING, 4016, message = "No signal"),
    )

    /** What stands in for the live picture: a sky with a dish-like hill, clearly not a real broadcast. */
    fun picture(width: Int, height: Int, number: Int = 3): Bitmap {
        val bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap)
        val hue = (200f + number * 47) % 360
        val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        paint.shader = LinearGradient(0f, 0f, 0f, height.toFloat(), Color.HSVToColor(floatArrayOf(hue, 0.55f, 0.55f)), Color.HSVToColor(floatArrayOf((hue + 160) % 360, 0.45f, 0.9f)), Shader.TileMode.CLAMP)
        canvas.drawPaint(paint)
        paint.shader = null
        paint.color = Color.argb(200, 255, 240, 200)
        canvas.drawCircle(width * 0.72f, height * 0.38f, height * 0.12f, paint)
        paint.color = Color.argb(255, 32, 48, 60)
        canvas.drawOval(-width * 0.2f, height * 0.68f, width * 0.75f, height * 1.6f, paint)
        paint.color = Color.argb(255, 22, 34, 44)
        canvas.drawOval(width * 0.35f, height * 0.76f, width * 1.3f, height * 1.7f, paint)
        return bitmap
    }

    val thumbnails by lazy { Thumbnails().apply { for (p in listOf(1, 2, 3, 4)) pictures[p] = picture(320, 180, p).asImageBitmap()
        for (item in arcItems.values.flatten()) item.pictures.forEachIndexed { i, p -> if (p.state == "there") arc[arcKey(1, item, i)] = picture(320, 180, p.program).asImageBitmap() } } }
}
