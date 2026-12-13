package com.openverisure.alarm.alarm

import android.app.NotificationManager
import android.content.Context
import android.util.Base64
import androidx.core.app.NotificationCompat
import com.google.firebase.messaging.FirebaseMessagingService
import com.google.firebase.messaging.RemoteMessage
import com.openverisure.alarm.crypto.E2eCrypto
import com.openverisure.alarm.crypto.KeyStoreManager
import com.openverisure.alarm.network.CloudRelayClient
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import org.json.JSONObject

/**
 * Receives high-priority `data`-only FCM pushes from the zero-knowledge Cloudflare Worker.
 *
 * Every alarm payload is AES-256-GCM encrypted by the gateway and decrypted locally on the phone
 * using `groupKey` from `KeyStoreManager` with strict monotonic replay protection.
 */
class AlarmFirebaseMessagingService : FirebaseMessagingService() {

    override fun onNewToken(token: String) {
        val ks = KeyStoreManager.getInstance(applicationContext)
        val paired = ks.loadPairing() ?: return
        if (paired.cloudUrl.isEmpty()) return
        CoroutineScope(Dispatchers.IO).launch {
            runCatching {
                CloudRelayClient(paired.cloudUrl).updateFcmToken(paired, token)
            }
        }
    }

    override fun onMessageReceived(message: RemoteMessage) {
        val data = message.data
        if (data.isEmpty()) return
        val ks = KeyStoreManager.getInstance(applicationContext)
        if (!ks.isPaired()) return

        when (data["kind"]) {
            "gateway_offline" -> {
                AlarmForegroundService.trigger(
                    context = applicationContext,
                    title = "GATEWAY OFFLINE",
                    message = "Home alarm gateway lost connection (possible power or internet cut)",
                    kind = "offline"
                )
            }

            "gateway_online" -> {
                postInfoNotification(
                    title = "Gateway Online",
                    body = "Connection to your home alarm gateway has been restored."
                )
            }

            "e2e_event" -> handleEncryptedEvent(ks, data)
            "e2e_rekey" -> handleEncryptedRekey(ks, data)
        }
    }

    /**
     * Handles a targeted seamless `groupKey` rotation sent by the gateway after another
     * client slot was revoked. The payload is sealed with this phone's individual `clientKey`.
     */
    private fun handleEncryptedRekey(ks: KeyStoreManager, data: Map<String, String>) {
        val payloadB64 = data["payload_b64"] ?: return
        val paired = ks.loadPairing() ?: return
        val opened = try {
            val raw = Base64.decode(payloadB64, Base64.DEFAULT)
            E2eCrypto.open(
                key = paired.clientKey,
                gatewayId = E2eCrypto.hexToBytes(paired.gatewayIdHex),
                expectedDirection = E2eCrypto.DIR_GW_TO_APP,
                packet = raw
            )
        } catch (_: Exception) {
            return // tampered, wrong clientKey, or corrupted
        }
        try {
            if (opened.senderSlot != 0 || !ks.acceptGwRxSeq(opened.seq)) {
                return // non-gateway sender or replayed rekey
            }
            val json = runCatching { JSONObject(String(opened.plaintext, Charsets.UTF_8)) }.getOrNull() ?: return
            if (json.optString("type", "") != "rekey") return
            val newKeyHex = json.optString("group_key", "").trim()
            if (newKeyHex.length != 64) return
            val newKeyBytes = runCatching { E2eCrypto.hexToBytes(newKeyHex) }.getOrNull() ?: return
            try {
                if (newKeyBytes.size == 32) {
                    ks.updateGroupKey(newKeyBytes)
                }
            } finally {
                newKeyBytes.fill(0)
            }
        } finally {
            opened.plaintext.fill(0)
        }
    }

    private fun handleEncryptedEvent(ks: KeyStoreManager, data: Map<String, String>) {
        val payloadB64 = data["payload_b64"] ?: return
        val urgency = data["urgency"] ?: "info"
        val imageId = data["image_id"]

        val paired = ks.loadPairing() ?: return

        val opened = try {
            val raw = Base64.decode(payloadB64, Base64.DEFAULT)
            E2eCrypto.open(
                key = paired.groupKey,
                gatewayId = E2eCrypto.hexToBytes(paired.gatewayIdHex),
                expectedDirection = E2eCrypto.DIR_GW_TO_APP,
                packet = raw
            )
        } catch (_: Exception) {
            return // tampered, wrong key, or corrupted — drop silently
        }

        if (!ks.acceptGwRxSeq(opened.seq)) {
            return // replayed push — drop silently
        }

        val json = runCatching { JSONObject(String(opened.plaintext, Charsets.UTF_8)) }.getOrNull()
        val state = json?.optString("state", "triggered") ?: "triggered"
        val triggerKind = json?.optString("trigger_kind", "intrusion") ?: "intrusion"
        val zone = json?.optString("zone", "") ?: ""
        val detail = json?.optString("detail", "") ?: ""

        val summary = buildString {
            append(state.uppercase())
            if (zone.isNotEmpty()) append(" — $zone")
            if (detail.isNotEmpty()) append(" ($detail)")
        }

        if (urgency == "alarm" || state == "triggered") {
            AlarmForegroundService.trigger(
                context = applicationContext,
                title = if (triggerKind == "fire") "FIRE ALARM" else "INTRUSION ALARM",
                message = summary,
                kind = triggerKind,
                imageId = imageId
            )
        } else {
            postInfoNotification(title = "OpenVerisure Alarm", body = summary)
        }
    }

    private fun postInfoNotification(title: String, body: String) {
        AlarmNotificationChannels.ensureCreated(applicationContext)
        val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        val notif = NotificationCompat.Builder(this, AlarmNotificationChannels.CHANNEL_INFO)
            .setSmallIcon(android.R.drawable.ic_dialog_info)
            .setContentTitle(title)
            .setContentText(body)
            .setAutoCancel(true)
            .build()
        nm.notify((System.currentTimeMillis() and 0x7FFF).toInt() + 2000, notif)
    }
}
