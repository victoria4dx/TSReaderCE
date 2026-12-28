package io.github.victoria4dx.tsremote.ui.panes

import androidx.compose.runtime.staticCompositionLocalOf

/** The time of day in milliseconds. Tests set a fixed one. */
val LocalClock = staticCompositionLocalOf<() -> Long> { System::currentTimeMillis }
