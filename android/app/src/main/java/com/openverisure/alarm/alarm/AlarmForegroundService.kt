package com.openverisure.alarm.alarm

import android.app.Notification
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.media.AudioAttributes
import android.media.AudioManager
import android.media.MediaPlayer
import android.media.RingtoneManager
import android.net.Uri
import android.os.Build
import android.os.IBinder
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import androidx.core.app.NotificationCompat
import com.openverisure.alarm.crypto.KeyStoreManager
import kotlin.math.roundToInt

/**
 * Foreground service that guarantees an immediate, unmissable alarm on Android:
 * - Plays looping alarm audio on `AudioAttributes.USAGE_ALARM` (the alarm-clock audio stream),
 *   which remains audible even when the phone ringer is set to silent or vibrate.
 * - Runs a pulsing vibration waveform.
 * - Posts a high-priority foreground notification with `FullScreenIntent` to wake the lock screen.
 */
class AlarmForegroundService : Service() {

    private var mediaPlayer: MediaPlayer? = null
    private var vibrator: Vibrator? = null
    private var previousAlarmStreamVolume: Int? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_SILENCE) {
            stopAlarmPlayback()
            stopForeground(STOP_FOREGROUND_REMOVE)
            val nm = getSystemService(Context.NOTIFICATION_SERVICE) as android.app.NotificationManager
            nm.cancel(NOTIFICATION_ID)
            stopSelf()
            return START_NOT_STICKY
        }

        val title = intent?.getStringExtra(EXTRA_TITLE) ?: "SECURITY ALARM"
        val message = intent?.getStringExtra(EXTRA_MESSAGE) ?: "Alarm triggered"
        val kind = intent?.getStringExtra(EXTRA_KIND) ?: "intrusion"
        val imageId = intent?.getStringExtra(EXTRA_IMAGE_ID)

        AlarmNotificationChannels.ensureCreated(this)
        val notification = buildAlarmNotification(this, title, message, kind, imageId, silentChannel = true)

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            startForeground(
                NOTIFICATION_ID,
                notification,
                ServiceInfo.FOREGROUND_SERVICE_TYPE_SHORT_SERVICE
            )
        } else {
            startForeground(NOTIFICATION_ID, notification)
        }

        startAlarmPlayback()
        return START_STICKY
    }

    override fun onTimeout(startId: Int, fgsType: Int) {
        stopAlarmPlayback()
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf(startId)
    }

    override fun onDestroy() {
        stopAlarmPlayback()
        super.onDestroy()
    }

    private fun startAlarmPlayback() {
        stopAlarmPlayback()

        val ks = KeyStoreManager.getInstance(applicationContext)
        val volumePct = ks.getAlarmVolumePct()
        val customUriStr = ks.getAlarmSoundUri()

        // Apply configured alarm volume on STREAM_ALARM and remember previous level to restore on stop.
        runCatching {
            val am = getSystemService(Context.AUDIO_SERVICE) as AudioManager
            val maxVol = am.getStreamMaxVolume(AudioManager.STREAM_ALARM)
            if (maxVol > 0) {
                previousAlarmStreamVolume = am.getStreamVolume(AudioManager.STREAM_ALARM)
                val targetVol = ((maxVol * volumePct) / 100.0).roundToInt().coerceIn(1, maxVol)
                am.setStreamVolume(AudioManager.STREAM_ALARM, targetVol, 0)
            }
        }

        val customUri = customUriStr
            ?.let { runCatching { Uri.parse(it) }.getOrNull() }
            ?.takeIf { it.scheme in ALLOWED_SOUND_SCHEMES }

        val candidateUris = listOfNotNull(
            customUri,
            AlarmNotificationChannels.builtInSirenUri(this),
            RingtoneManager.getDefaultUri(RingtoneManager.TYPE_ALARM),
            RingtoneManager.getDefaultUri(RingtoneManager.TYPE_RINGTONE)
        )

        for (uri in candidateUris) {
            var mp: MediaPlayer? = null
            val started = try {
                mp = MediaPlayer().apply {
                    setAudioAttributes(
                        AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_ALARM)
                            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                            .build()
                    )
                    setDataSource(this@AlarmForegroundService, uri)
                    setVolume(1.0f, 1.0f)
                    isLooping = true
                    prepare()
                    start()
                }
                mediaPlayer = mp
                true
            } catch (_: Exception) {
                runCatching { mp?.release() }
                false
            }
            if (started) break
        }

        val vib = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            (getSystemService(Context.VIBRATOR_MANAGER_SERVICE) as VibratorManager).defaultVibrator
        } else {
            @Suppress("DEPRECATION")
            getSystemService(Context.VIBRATOR_SERVICE) as Vibrator
        }
        vibrator = vib
        val pattern = longArrayOf(0, 600, 300, 600, 300)
        vib.vibrate(VibrationEffect.createWaveform(pattern, 0))
    }

    private fun stopAlarmPlayback() {
        try {
            mediaPlayer?.stop()
            mediaPlayer?.release()
        } catch (_: Exception) {
            // ignore
        }
        mediaPlayer = null
        previousAlarmStreamVolume?.let { prevVol ->
            runCatching {
                val am = getSystemService(Context.AUDIO_SERVICE) as AudioManager
                am.setStreamVolume(AudioManager.STREAM_ALARM, prevVol, 0)
            }
        }
        previousAlarmStreamVolume = null
        try {
            vibrator?.cancel()
        } catch (_: Exception) {
            // ignore
        }
        vibrator = null
    }

    companion object {
        private val ALLOWED_SOUND_SCHEMES = setOf("content", "android.resource", "file")
        const val NOTIFICATION_ID = 9001
        const val ACTION_TRIGGER = "com.openverisure.alarm.ACTION_TRIGGER"
        const val ACTION_SILENCE = "com.openverisure.alarm.ACTION_SILENCE"
        const val EXTRA_TITLE = "title"
        const val EXTRA_MESSAGE = "message"
        const val EXTRA_KIND = "kind"
        const val EXTRA_IMAGE_ID = "image_id"

        private fun buildAlarmNotification(
            context: Context,
            title: String,
            message: String,
            kind: String,
            imageId: String?,
            silentChannel: Boolean
        ): Notification {
            val fullScreenIntent = Intent(context, AlarmFullScreenActivity::class.java).apply {
                flags = Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP
                putExtra(EXTRA_TITLE, title)
                putExtra(EXTRA_MESSAGE, message)
                putExtra(EXTRA_KIND, kind)
                if (imageId != null) putExtra(EXTRA_IMAGE_ID, imageId)
            }
            val fullScreenPi = PendingIntent.getActivity(
                context,
                1001,
                fullScreenIntent,
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
            )

            val silenceIntent = Intent(context, AlarmForegroundService::class.java).apply {
                action = ACTION_SILENCE
            }
            val silencePi = PendingIntent.getService(
                context,
                1002,
                silenceIntent,
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
            )

            val builder = NotificationCompat.Builder(context, AlarmNotificationChannels.CHANNEL_CRITICAL)
                .setSmallIcon(android.R.drawable.ic_lock_idle_alarm)
                .setContentTitle(title)
                .setContentText(message)
                .setPriority(NotificationCompat.PRIORITY_MAX)
                .setCategory(NotificationCompat.CATEGORY_ALARM)
                .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
                .setOngoing(true)
                .setAutoCancel(false)
                .setFullScreenIntent(fullScreenPi, true)
                .setContentIntent(fullScreenPi)
                .addAction(android.R.drawable.ic_lock_silent_mode, "Silence Phone", silencePi)
            if (silentChannel) {
                builder.setSilent(true)
            }
            val notif = builder.build()
            notif.flags = notif.flags or Notification.FLAG_NO_CLEAR or
                (if (!silentChannel) Notification.FLAG_INSISTENT else 0)
            return notif
        }

        fun trigger(
            context: Context,
            title: String,
            message: String,
            kind: String = "intrusion",
            imageId: String? = null
        ) {
            val intent = Intent(context, AlarmForegroundService::class.java).apply {
                action = ACTION_TRIGGER
                putExtra(EXTRA_TITLE, title)
                putExtra(EXTRA_MESSAGE, message)
                putExtra(EXTRA_KIND, kind)
                if (imageId != null) putExtra(EXTRA_IMAGE_ID, imageId)
            }
            try {
                context.startForegroundService(intent)
            } catch (_: Exception) {
                // Fallback if Android restricts background FGS start: post a sticky, insistent
                // notification on CHANNEL_CRITICAL (which carries the built-in USAGE_ALARM siren).
                AlarmNotificationChannels.ensureCreated(context)
                val nm = context.getSystemService(Context.NOTIFICATION_SERVICE) as android.app.NotificationManager
                val fallback = buildAlarmNotification(
                    context,
                    title,
                    message,
                    kind,
                    imageId,
                    silentChannel = false
                )
                nm.notify(NOTIFICATION_ID, fallback)
            }
        }

        fun silence(context: Context) {
            val nm = context.getSystemService(Context.NOTIFICATION_SERVICE) as android.app.NotificationManager
            nm.cancel(NOTIFICATION_ID)
            val intent = Intent(context, AlarmForegroundService::class.java).apply {
                action = ACTION_SILENCE
            }
            runCatching { context.startService(intent) }
        }
    }
}
