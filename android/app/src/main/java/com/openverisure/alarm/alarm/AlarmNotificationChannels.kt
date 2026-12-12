package com.openverisure.alarm.alarm

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context

/**
 * Notification channels for OpenVerisure Alarm.
 *
 * `CHANNEL_CRITICAL` is configured with `IMPORTANCE_HIGH` and `setBypassDnd(true)` so urgent
 * intrusion/fire/offline alerts wake the lock screen via FullScreenIntent. Its channel sound is
 * intentionally silent because `AlarmForegroundService` plays the siren loop directly on
 * `AudioAttributes.USAGE_ALARM` (so it sounds even when the phone is on silent/vibrate).
 */
object AlarmNotificationChannels {
    const val CHANNEL_CRITICAL = "openverisure_alarm_critical"
    const val CHANNEL_INFO = "openverisure_alarm_info"

    fun ensureCreated(context: Context) {
        val nm = context.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager

        val critical = NotificationChannel(
            CHANNEL_CRITICAL,
            "Critical Security Alarms",
            NotificationManager.IMPORTANCE_HIGH
        ).apply {
            description = "Intrusion, fire, and gateway-offline alerts that bypass Do Not Disturb"
            setBypassDnd(true)
            lockscreenVisibility = Notification.VISIBILITY_PUBLIC
            enableLights(true)
            enableVibration(false) // handled by AlarmForegroundService waveform
            setSound(null, null)   // handled by USAGE_ALARM MediaPlayer in AlarmForegroundService
        }

        val info = NotificationChannel(
            CHANNEL_INFO,
            "Alarm Status & Diagnostics",
            NotificationManager.IMPORTANCE_DEFAULT
        ).apply {
            description = "Arm/disarm updates, low battery, and tamper info"
            lockscreenVisibility = Notification.VISIBILITY_PRIVATE
        }

        nm.createNotificationChannel(critical)
        nm.createNotificationChannel(info)
    }
}
