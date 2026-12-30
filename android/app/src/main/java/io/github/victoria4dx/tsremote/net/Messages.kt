package io.github.victoria4dx.tsremote.net

import androidx.compose.runtime.Immutable
import kotlinx.serialization.DeserializationStrategy
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.SerializationException
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive

/** Unknown fields are ignored and missing ones get their default, so that older and newer versions work together. */
val protocolJson = Json {
    ignoreUnknownKeys = true
    coerceInputValues = true
    explicitNulls = false
}

@Immutable
@Serializable
data class Profile(
    val name: String = "",
    val title: String = "",
    val module: String = "",
    val source: String = "",
    val index: Int = 0,
    val running: Boolean = false,
    val instance: Int = 0,
)

@Immutable
@Serializable
data class Instance(
    val instance: Int = 0,
    val profile: String = "",
    val title: String = "",
    val state: String = "",
    val recording: Boolean = false,
)

@Immutable
@Serializable
data class Tuning(
    val kind: String = "other",
    val frequency: Double = 0.0,
    val polarity: String = "",
    @SerialName("symbol_rate") val symbolRate: Int = 0,
    val input: Int = 0,
    val lnb: Double = 0.0,
    val tone: Boolean = false,
    val text: String = "",
)

@Immutable
@Serializable
data class Abilities(
    val satellite: Boolean = false,
    val scan: Boolean = false,
    val positioner: Boolean = false,
    val video: Boolean = false,
    /** What came with later versions of the PC: false for an older one. */
    val original: Boolean = false,
    val folders: Boolean = false,
    val positions: Boolean = false,
    val keys: Boolean = false,
    /** Blindscan the Belt: a motor and a tuner that can scan. */
    val arc: Boolean = false,
)

@Immutable
@Serializable
data class Recording(
    val active: Boolean = false,
    val kind: String = "",
    val program: Int = 0,
    val name: String = "",
    val file: String = "",
    val bytes: Long = 0,
    val seconds: Long = 0,
    val error: String = "",
)

/** Levels are null when the source doesn't know them; they also come without a lock. */
@Immutable
@Serializable
data class Status(
    val instance: Int = 0,
    val profile: String = "",
    val version: String = "",
    val state: String = "",
    /** Why the last tuning failed, only when [state] is `stopped`. */
    val message: String = "",
    val dialog: String = "",
    val source: String = "",
    val tuning: Tuning = Tuning(),
    val lock: Boolean? = null,
    val rf: Double? = null,
    val snr: Double? = null,
    @SerialName("min_snr") val minSnr: Double? = null,
    val margin: Double? = null,
    /** The tuner only gives estimates: whole decibels, the level in steps of up to 5. */
    val rough: Boolean = false,
    val ber: Double? = null,
    val quality: Int? = null,
    val strength: Int? = null,
    val type: String = "",
    val network: String = "",
    val rate: Long = 0,
    val tei: Long = 0,
    val continuity: Long = 0,
    @SerialName("run_time") val runTime: Long = 0,
    val program: Int = 0,
    val pid: Int = 0,
    val tables: Boolean = false,
    @SerialName("tables_version") val tablesVersion: Long = 0,
    val can: Abilities = Abilities(),
    val recording: Recording = Recording(),
    val streams: Int = 0,
)

@Immutable
@Serializable
data class Event(
    val title: String = "",
    val start: Long = 0,
    val duration: Long = 0,
    val text: String = "",
)

@Immutable
@Serializable
data class Pid(
    val pid: Int = 0,
    val type: Int = 0,
    val name: String = "",
    val kind: String = "other",
    val detail: String = "",
    val rate: Long? = null,
    val language: String = "",
    val scrambled: Boolean = false,
)

@Immutable
@Serializable
data class Program(
    val program: Int = 0,
    val name: String = "",
    val provider: String = "",
    @SerialName("pmt_pid") val pmtPid: Int = 0,
    @SerialName("pcr_pid") val pcrPid: Int = 0,
    val scrambled: Boolean = false,
    @SerialName("service_type") val serviceType: Int = 0,
    val now: Event? = null,
    val next: Event? = null,
    val pids: List<Pid> = emptyList(),
    /** The PC has a key for it. With a wrong one it isn't [scrambled] any more either. */
    val key: Boolean = false,
) {
    val videoPid: Pid? get() = pids.firstOrNull { it.kind == "video" }
    val hasAudio: Boolean get() = pids.any { it.kind == "audio" }
    val rate: Long? get() = pids.mapNotNull { it.rate }.takeIf { it.isNotEmpty() }?.sum()
}

@Serializable
data class Programs(
    @SerialName("tables_version") val tablesVersion: Long = 0,
    val programs: List<Program> = emptyList(),
)

@Immutable
@Serializable
data class Satellite(
    val index: Int = 0,
    val name: String = "",
    val orbital: Double = 0.0,
    val west: Boolean = false,
    val count: Int = 0,
    /** Where the motor of this tuner has stored it. */
    val position: Int? = null,
)

/** East before west, and in both of them ascending. */
fun List<Satellite>.inOrder(): List<Satellite> = sortedWith(compareBy({ it.west }, { it.orbital }, { it.name.lowercase() }))

@Immutable
@Serializable
data class Folder(val name: String = "", val label: String = "")

/** Folders of the PC. An empty [path] stands for the list of the drives. */
@Immutable
@Serializable
data class Folders(
    val path: String = "",
    val parent: String = "",
    val free: Long? = null,
    val folders: List<Folder> = emptyList(),
) {
    fun child(name: String): String = if (path.isEmpty() || path.endsWith("\\")) path + name else "$path\\$name"
}

@Immutable
@Serializable
data class Transponder(
    val frequency: Double = 0.0,
    val polarity: String = "",
    @SerialName("symbol_rate") val symbolRate: Int = 0,
    val name: String = "",
    val standard: String = "",
)

@Immutable
@Serializable
data class ScanService(
    val program: Int = 0,
    val name: String = "",
    val provider: String = "",
    val kind: String = "",
    val scrambled: Boolean = false,
    val pids: List<Pid> = emptyList(),
)

@Immutable
@Serializable
data class ScanItem(
    val index: Int = 0,
    val frequency: Double = 0.0,
    val polarity: String = "",
    @SerialName("symbol_rate") val symbolRate: Int = 0,
    val type: String = "",
    val state: String = "",
    val lock: Boolean = false,
    val rf: Double? = null,
    val snr: Double? = null,
    val margin: Double? = null,
    val rate: Long = 0,
    val network: String = "",
    val tsid: Int = 0,
    val services: List<ScanService> = emptyList(),
    val rough: Boolean = false,
    /** Only from Blindscan the Belt: the profile of another tuner that has found it, and its pictures. */
    val tuner: String = "",
    val grab: Int = 0,
    val pictures: List<ArcPicture> = emptyList(),
)

@Immutable
@Serializable
data class ArcPicture(val program: Int = 0, val pid: Int = 0, val name: String = "", val state: String = "")

/** A satellite with a stored position. [skip]: the tuners that don't scan it, by their number in [ArcInfo.tuners]. */
@Immutable
@Serializable
data class ArcPlace(
    val orbital: Double = 0.0,
    val west: Boolean = false,
    val name: String = "",
    val position: Int = 0,
    val wanted: Boolean = false,
    val skip: List<Int> = emptyList(),
)

@Immutable
@Serializable
data class ArcTuner(val name: String = "", val polarity: String = "", val from: Double = 0.0, val to: Double = 0.0, val motor: Boolean = false)

/** What Blindscan the Belt will do, as it is stored in the profile. */
@Immutable
@Serializable
data class ArcInfo(
    val from: Double = 0.0,
    val to: Double = 0.0,
    val polarity: String = "",
    val peak: Boolean = false,
    val speed: Double = 1.0,
    val tuners: List<ArcTuner> = emptyList(),
    val satellites: List<ArcPlace> = emptyList(),
)

@Immutable
@Serializable
data class ArcSatellite(
    val orbital: Double = 0.0,
    val west: Boolean = false,
    val name: String = "",
    val state: String = "",
    val error: String = "",
    val peak: String = "",
    val count: Int = 0,
    val locked: Int = 0,
    val ignored: Int = 0,
    val version: Long = 0,
)

/** Blindscan the Belt as it goes on. [run] is another number when the results have begun again. */
@Immutable
@Serializable
data class Arc(
    val active: Boolean = false,
    val moving: Boolean = false,
    val percent: Int = 0,
    val message: String = "",
    val waiting: Int = 0,
    val run: Int = 0,
    val version: Long = 0,
    val satellites: List<ArcSatellite> = emptyList(),
)

/** A transponder that Blindscan the Belt leaves out. */
@Immutable
@Serializable
data class ArcIgnored(
    val orbital: Double = 0.0,
    val west: Boolean = false,
    val frequency: Double = 0.0,
    val polarity: String = "",
    @SerialName("symbol_rate") val symbolRate: Int = 0,
    val name: String = "",
)

@Immutable
@Serializable
data class Scan(
    val active: Boolean = false,
    val phase: String = "idle",
    val percent: Int = 0,
    val message: String = "",
    val from: Double = 0.0,
    val to: Double = 0.0,
    val polarity: String = "",
    val version: Long = 0,
    val items: List<ScanItem> = emptyList(),
)

@Immutable
@Serializable
data class PositionerInfo(
    val latitude: Double? = null,
    val longitude: Double? = null,
    @SerialName("max_position") val maxPosition: Int = 255,
    val last: LastPosition? = null,
)

/** What the dish was told last: `position` with the number, or `usals` with the orbital position. */
@Immutable
@Serializable
data class LastPosition(
    val kind: String = "",
    val position: Int? = null,
    val orbital: Double? = null,
    val west: Boolean = false,
    val angle: Double? = null,
)

@Immutable
@Serializable
data class AudioTrack(
    val pid: Int = 0,
    val name: String = "",
    val language: String = "",
)

@Serializable
data class StreamEvent(
    val state: String = "",
    val program: Int = 0,
    val name: String = "",
    val width: Int = 0,
    val height: Int = 0,
    /** Width by height on the screen, null for sound only. */
    val aspect: Double? = null,
    val message: String = "",
    val audio: Int = 0,
    val tracks: List<AudioTrack> = emptyList(),
)

/** The PC refused a request. [code] is one of the protocol, [message] an English text for the user. */
class RemoteException(val code: String, message: String, val answer: JsonObject? = null) : Exception(message.ifEmpty { code }) {
    /** `instances` of the error `tuner_in_use`: numbers, or objects like in the list of the instances. */
    val instances: List<Int>
        get() = try {
            answer?.get("instances")?.jsonArray.orEmpty().mapNotNull { element ->
                val value = if (element is JsonObject) element["instance"] else element
                (value as? JsonPrimitive)?.contentOrNull?.toIntOrNull()
            }
        } catch (_: IllegalArgumentException) {
            emptyList()
        }
}

fun <T> JsonElement?.decode(serializer: DeserializationStrategy<T>): T =
    try {
        protocolJson.decodeFromJsonElement(serializer, this ?: throw SerializationException("Missing part"))
    } catch (e: IllegalArgumentException) {
        throw RemoteException("bad_answer", e.message?.lineSequence()?.firstOrNull().orEmpty())
    }

fun JsonObject.text(name: String): String = (this[name] as? JsonPrimitive)?.contentOrNull.orEmpty()

fun JsonObject.child(name: String): JsonObject? = this[name] as? JsonObject

fun parseObject(data: ByteArray): JsonObject =
    try {
        protocolJson.parseToJsonElement(data.toString(Charsets.UTF_8)).jsonObject
    } catch (_: IllegalArgumentException) {
        throw ProtocolException("Not a JSON object")
    }

fun JsonObject.number(name: String): Int? = try {
    this[name]?.jsonPrimitive?.contentOrNull?.toIntOrNull()
} catch (_: IllegalArgumentException) {
    null
}
