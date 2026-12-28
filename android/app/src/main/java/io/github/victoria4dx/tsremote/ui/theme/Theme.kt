package io.github.victoria4dx.tsremote.ui.theme

import android.os.Build
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.dynamicLightColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import io.github.victoria4dx.tsremote.data.ThemeChoice

private val dark = darkColorScheme(
    primary = Color(0xFF6FD6DC),
    onPrimary = Color(0xFF00363A),
    primaryContainer = Color(0xFF0E4C51),
    onPrimaryContainer = Color(0xFFA6F1F6),
    secondary = Color(0xFFB3CACC),
    onSecondary = Color(0xFF1E3436),
    secondaryContainer = Color(0xFF2B4346),
    onSecondaryContainer = Color(0xFFCFE6E8),
    tertiary = Color(0xFFF2BE6E),
    onTertiary = Color(0xFF432C00),
    tertiaryContainer = Color(0xFF5C4310),
    onTertiaryContainer = Color(0xFFFFDDAC),
    error = Color(0xFFFFB4AB),
    onError = Color(0xFF690005),
    errorContainer = Color(0xFF7E1F1A),
    onErrorContainer = Color(0xFFFFDAD6),
    background = Color(0xFF0D1314),
    onBackground = Color(0xFFDEE4E4),
    surface = Color(0xFF0D1314),
    onSurface = Color(0xFFDEE4E4),
    surfaceVariant = Color(0xFF3A4748),
    onSurfaceVariant = Color(0xFFB4C2C3),
    surfaceTint = Color(0xFF6FD6DC),
    outline = Color(0xFF849393),
    outlineVariant = Color(0xFF354142),
    surfaceContainerLowest = Color(0xFF080D0E),
    surfaceContainerLow = Color(0xFF141B1C),
    surfaceContainer = Color(0xFF182122),
    surfaceContainerHigh = Color(0xFF222C2D),
    surfaceContainerHighest = Color(0xFF2D3839),
    surfaceBright = Color(0xFF333C3D),
    surfaceDim = Color(0xFF0D1314),
    inverseSurface = Color(0xFFDEE4E4),
    inverseOnSurface = Color(0xFF2B3232),
    inversePrimary = Color(0xFF00696F),
)

private val light = lightColorScheme(
    primary = Color(0xFF00696F),
    onPrimary = Color.White,
    primaryContainer = Color(0xFFB4EDF1),
    onPrimaryContainer = Color(0xFF00363A),
    secondary = Color(0xFF4A6365),
    onSecondary = Color.White,
    secondaryContainer = Color(0xFFCFE6E8),
    onSecondaryContainer = Color(0xFF1E3436),
    tertiary = Color(0xFF7A5710),
    onTertiary = Color.White,
    tertiaryContainer = Color(0xFFFFDDAC),
    onTertiaryContainer = Color(0xFF432C00),
    error = Color(0xFFB3261E),
    onError = Color.White,
    errorContainer = Color(0xFFFFDAD6),
    onErrorContainer = Color(0xFF7E1F1A),
    background = Color(0xFFF3F7F7),
    onBackground = Color(0xFF171D1D),
    surface = Color(0xFFF3F7F7),
    onSurface = Color(0xFF171D1D),
    surfaceVariant = Color(0xFFD9E4E5),
    onSurfaceVariant = Color(0xFF445152),
    surfaceTint = Color(0xFF00696F),
    outline = Color(0xFF6F7D7D),
    outlineVariant = Color(0xFFC5D1D2),
    surfaceContainerLowest = Color.White,
    surfaceContainerLow = Color(0xFFFFFFFF),
    surfaceContainer = Color(0xFFE9EFEF),
    surfaceContainerHigh = Color(0xFFE2E9E9),
    surfaceContainerHighest = Color(0xFFDBE3E3),
    surfaceBright = Color(0xFFF3F7F7),
    surfaceDim = Color(0xFFD3DBDB),
    inverseSurface = Color(0xFF2B3232),
    inverseOnSurface = Color(0xFFECF2F2),
    inversePrimary = Color(0xFF6FD6DC),
)

/** Colours with a fixed meaning. They never stand alone: a word or an icon says the same. */
@Immutable
data class SignalColors(val good: Color, val weak: Color, val none: Color, val recording: Color, val onRecording: Color)

private val darkSignal = SignalColors(
    good = Color(0xFF3CCB5A),
    weak = Color(0xFFFBB315),
    none = Color(0xFFFF7A70),
    recording = Color(0xFFD9363E),
    onRecording = Color.White,
)
private val lightSignal = SignalColors(
    good = Color(0xFF0B7A22),
    weak = Color(0xFF8A5A00),
    none = Color(0xFFB3261E),
    recording = Color(0xFFC62828),
    onRecording = Color.White,
)

val LocalSignalColors = staticCompositionLocalOf { darkSignal }

/** Digits of the same width, so that changing numbers don't jump. */
val TextStyle.digits: TextStyle get() = copy(fontFeatureSettings = "tnum", fontWeight = fontWeight ?: FontWeight.Normal)

@Composable
fun isDark(choice: ThemeChoice): Boolean = when (choice) {
    ThemeChoice.SYSTEM -> isSystemInDarkTheme()
    ThemeChoice.DARK -> true
    ThemeChoice.LIGHT -> false
}

@Composable
fun RemoteTheme(choice: ThemeChoice, systemColors: Boolean, content: @Composable () -> Unit) {
    val isDark = isDark(choice)
    val colors: ColorScheme = when {
        systemColors && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S -> {
            val context = LocalContext.current
            if (isDark) dynamicDarkColorScheme(context) else dynamicLightColorScheme(context)
        }
        isDark -> dark
        else -> light
    }
    CompositionLocalProvider(LocalSignalColors provides if (isDark) darkSignal else lightSignal) {
        MaterialTheme(colorScheme = colors, content = content)
    }
}
