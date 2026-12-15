package com.openverisure.alarm.alarm

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context
import android.media.AudioAttributes
import android.net.Uri
import com.openverisure.alarm.R

/**
 * Notification channels for OpenVerisure Alarm.
 *
 * `CHANNEL_CRITICAL` is configured with `IMPORTANCE_HIGH`, `setBypassDnd(true)`, vibration, and
 * our built-in security siren on `AudioAttributes.USAGE_ALARM` so even if Android restricts a
 * background foreground service, the notification itself still sounds and vibrates through silent/DND.
 */
object AlarmNotificationChannels {
    const val CHANNEL_CRITICAL = "openverisure_alarm_critical_v2"
    const val CHANNEL_INFO = "openverisure_alarm_info"

    fun builtInSirenUri(context: Context): Uri =
        Uri.parse("android.resource://${context.packageName}/${R.raw.openverisure_siren}")

    fun ensureCreated(context: Context) {
        val nm = context.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager

        val alarmAttrs = AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_ALARM)
            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
            .build()

        val critical = NotificationChannel(
            CHANNEL_CRITICAL,
            "Critical Security Alarms",
            NotificationManager.IMPORTANCE_HIGH
        ).apply {
            description = "Intrusion, fire, and gateway-offline alerts that bypass Do Not Disturb"
            setBypassDnd(true)
            lockscreenVisibility = Notification.VISIBILITY_PUBLIC
            enableLights(true)
            enableVibration(true)
            vibrationPattern = longArrayOf(0, 600, 300, 600, 300)
            setSound(builtInSirenUri(context), alarmAttrs)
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
