package com.example.robotcontroller.ui.theme

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.sp

/**
 * Deliberately not using Material You dynamic colour.
 *
 * This is an instrument for driving a machine: the drive stick should be the
 * same cyan and the turn stick the same amber on every tablet it is installed
 * on, so muscle memory transfers and a screenshot from one device means the
 * same thing on another. Dynamic colour would reassign both from the user's
 * wallpaper.
 */
private val Cyan = Color(0xFF3DD6D0)
private val Amber = Color(0xFFFFB74D)
private val Slate = Color(0xFF0E1418)
private val SlateRaised = Color(0xFF18222A)
private val Danger = Color(0xFFE5534B)

val DriveAccent = Cyan
val RotateAccent = Amber

/**
 * One colour per TMC2209 temperature band, cool to hot. Five, because the
 * driver reports four thresholds and nothing in between -- the palette matches
 * the resolution of the sensor rather than implying a continuum.
 */
val TemperatureColors = listOf(
    Color(0xFF3DDC84), // < 120 C
    Color(0xFFB6E13B), // >= 120 C
    Color(0xFFFFC107), // >= 143 C
    Color(0xFFFF8A3D), // >= 150 C
    Color(0xFFE5534B), // >= 157 C
)

private val DarkScheme = darkColorScheme(
    primary = Cyan,
    onPrimary = Color(0xFF00201F),
    secondary = Amber,
    onSecondary = Color(0xFF2A1800),
    background = Slate,
    onBackground = Color(0xFFDDE4E8),
    surface = Slate,
    onSurface = Color(0xFFDDE4E8),
    surfaceVariant = SlateRaised,
    onSurfaceVariant = Color(0xFF9FB0BA),
    outline = Color(0xFF35434D),
    error = Danger,
)

private val LightScheme = lightColorScheme(
    primary = Color(0xFF006966),
    onPrimary = Color.White,
    secondary = Color(0xFF8A5100),
    onSecondary = Color.White,
    background = Color(0xFFF5F7F8),
    onBackground = Color(0xFF171D20),
    surface = Color(0xFFF5F7F8),
    onSurface = Color(0xFF171D20),
    surfaceVariant = Color(0xFFE2E8EB),
    onSurfaceVariant = Color(0xFF48545B),
    outline = Color(0xFFB4C0C6),
    error = Color(0xFFB3261E),
)

/** Numeric readouts use tabular-ish monospace so digits stop jittering at 10 Hz. */
private val AppTypography = Typography().let { base ->
    base.copy(
        headlineSmall = base.headlineSmall.copy(fontWeight = FontWeight.Medium),
        labelSmall = base.labelSmall.copy(letterSpacing = 0.8.sp),
    )
}

val ReadoutTextStyle = TextStyle(
    fontFamily = FontFamily.Monospace,
    fontWeight = FontWeight.Medium,
    fontSize = 22.sp,
)

@Composable
fun RobotControllerTheme(
    darkTheme: Boolean = isSystemInDarkTheme(),
    content: @Composable () -> Unit,
) {
    MaterialTheme(
        colorScheme = if (darkTheme) DarkScheme else LightScheme,
        typography = AppTypography,
        content = content,
    )
}
