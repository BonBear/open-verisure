package com.openverisure.alarm.ui.theme

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

/**
 * "Nordic Shield" design palette:
 * Midnight Navy + Nordic Teal for stability, calm, and open-source craft.
 * Signal Red is strictly reserved for active intrusion/fire emergencies.
 */
object NordicColors {
    val MidnightBg = Color(0xFF0B1220)
    val SurfaceCard = Color(0xFF131F33)
    val SurfaceElevated = Color(0xFF1A2942)
    val BorderSubtle = Color(0xFF1E304D)

    val TealPrimary = Color(0xFF14B8A6)
    val TealBright = Color(0xFF2DD4BF)
    val TealMuted = Color(0xFF0F3D3E)

    val StatusSafe = Color(0xFF22C55E)    // Disarmed / Secure
    val StatusHome = Color(0xFF38BDF8)    // Armed Home (perimeter)
    val StatusAway = Color(0xFFF59E0B)    // Armed Away (full)
    val StatusDelay = Color(0xFF2DD4BF)   // Arming / Pending countdown
    val StatusAlarm = Color(0xFFEF4444)   // Triggered / Fire emergency

    val TextPrimary = Color(0xFFF1F5F9)
    val TextSecondary = Color(0xFFCBD5E1)
    val TextMuted = Color(0xFF94A3B8)
}

private val NordicColorScheme = darkColorScheme(
    primary = NordicColors.TealPrimary,
    onPrimary = NordicColors.MidnightBg,
    primaryContainer = NordicColors.TealMuted,
    onPrimaryContainer = NordicColors.TealBright,
    secondary = NordicColors.StatusHome,
    onSecondary = NordicColors.MidnightBg,
    background = NordicColors.MidnightBg,
    onBackground = NordicColors.TextPrimary,
    surface = NordicColors.MidnightBg,
    onSurface = NordicColors.TextPrimary,
    surfaceVariant = NordicColors.SurfaceCard,
    onSurfaceVariant = NordicColors.TextMuted,
    outline = NordicColors.BorderSubtle,
    error = NordicColors.StatusAlarm,
    onError = Color.White
)

@Composable
fun NordicShieldTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = NordicColorScheme,
        content = content
    )
}

fun alarmAccentColor(state: String): Color = when (state.lowercase()) {
    "triggered", "fire" -> NordicColors.StatusAlarm
    "armed_away" -> NordicColors.StatusAway
    "armed_home" -> NordicColors.StatusHome
    "arming", "pending" -> NordicColors.StatusDelay
    else -> NordicColors.StatusSafe
}

fun alarmHeadline(state: String): String = when (state.lowercase()) {
    "triggered" -> "ALARM TRIGGERED"
    "armed_away" -> "ARMED AWAY"
    "armed_home" -> "ARMED HOME"
    "arming" -> "EXIT DELAY"
    "pending" -> "ENTRY DELAY"
    else -> "DISARMED"
}

fun alarmSubtitle(state: String, remainingSec: Int): String = when (state.lowercase()) {
    "triggered" -> "Siren active — disarm with PIN immediately"
    "armed_away" -> "All perimeter and interior sensors active"
    "armed_home" -> "Perimeter doors & windows protected"
    "arming" -> if (remainingSec > 0) "Arming in ${remainingSec}s…" else "Arming…"
    "pending" -> if (remainingSec > 0) "Disarm within ${remainingSec}s" else "Disarm now"
    else -> "System ready — all zones standing by"
}
