package io.github.victoria4dx.tsremote.data

import android.content.SharedPreferences
import androidx.compose.runtime.Immutable
import androidx.core.content.edit
import io.github.victoria4dx.tsremote.live.Quality
import io.github.victoria4dx.tsremote.net.protocolJson
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.serialization.Serializable
import kotlinx.serialization.builtins.ListSerializer

enum class ThemeChoice { SYSTEM, DARK, LIGHT }

@Immutable
data class Settings(
    val theme: ThemeChoice = ThemeChoice.SYSTEM,
    /** Colours of the wallpaper, Android 12 and later. */
    val systemColors: Boolean = false,
    val qualityHome: Quality = Quality.P720,
    val qualityInternet: Quality = Quality.P480,
    /** Starts the live picture as soon as a TSReader is chosen. */
    val autoPlay: Boolean = true,
    val keepScreenOn: Boolean = true,
    val alignTone: Boolean = false,
)

/** A transponder that was tuned from the app. */
@Immutable
@Serializable
data class RecentTuning(
    val frequency: Double,
    val polarity: String,
    val symbolRate: Int,
    val input: Int? = null,
    val label: String = "",
    /** `DVB-S` or `DVB-S2` as the list of the PC says. Without it the PC looks it up itself. */
    val standard: String = "",
)

private const val MAX_RECENT = 20

class SettingsStore(private val preferences: SharedPreferences) {
    private val _settings = MutableStateFlow(load())
    val settings: StateFlow<Settings> = _settings.asStateFlow()

    fun update(change: (Settings) -> Settings) {
        val new = change(_settings.value)
        if (new == _settings.value) return
        _settings.value = new
        preferences.edit {
            putString("theme", new.theme.name)
            putBoolean("systemColors", new.systemColors)
            putString("qualityHome", new.qualityHome.name)
            putString("qualityInternet", new.qualityInternet.name)
            putBoolean("autoPlay", new.autoPlay)
            putBoolean("keepScreenOn", new.keepScreenOn)
            putBoolean("alignTone", new.alignTone)
        }
    }

    private fun load(): Settings {
        val default = Settings()
        return Settings(
            theme = choice("theme", default.theme),
            systemColors = preferences.getBoolean("systemColors", default.systemColors),
            qualityHome = choice("qualityHome", default.qualityHome),
            qualityInternet = choice("qualityInternet", default.qualityInternet),
            autoPlay = preferences.getBoolean("autoPlay", default.autoPlay),
            keepScreenOn = preferences.getBoolean("keepScreenOn", default.keepScreenOn),
            alignTone = preferences.getBoolean("alignTone", default.alignTone),
        )
    }

    private inline fun <reified T : Enum<T>> choice(name: String, default: T): T =
        enumValues<T>().firstOrNull { it.name == preferences.getString(name, null) } ?: default

    /** The last tunings, separately for every PC and profile: another dish has other satellites. */
    fun recent(host: String, profile: String): List<RecentTuning> = try {
        preferences.getString(recentKey(host, profile), null)
            ?.let { protocolJson.decodeFromString(ListSerializer(RecentTuning.serializer()), it) }.orEmpty()
    } catch (_: IllegalArgumentException) {
        emptyList()
    }

    fun addRecent(host: String, profile: String, tuning: RecentTuning): List<RecentTuning> {
        val list = (listOf(tuning) + recent(host, profile).filterNot { it.sameAs(tuning) }).take(MAX_RECENT)
        preferences.edit { putString(recentKey(host, profile), protocolJson.encodeToString(ListSerializer(RecentTuning.serializer()), list)) }
        return list
    }

    /** Where recordings are stored on this PC, null for the folder the PC chooses. */
    fun recordFolder(host: String): String? = preferences.getString("folder/$host", null)

    fun setRecordFolder(host: String, folder: String?) = preferences.edit { putString("folder/$host", folder) }

    fun forgetHost(host: String) = preferences.edit {
        preferences.all.keys.filter { it.startsWith("recent/$host/") || it == "folder/$host" }.forEach { remove(it) }
    }

    private fun recentKey(host: String, profile: String) = "recent/$host/$profile"

    private fun RecentTuning.sameAs(other: RecentTuning) =
        frequency == other.frequency && polarity == other.polarity && input == other.input
}
