package com.openverisure.alarm.network

import android.util.Base64
import com.openverisure.alarm.crypto.E2eCrypto
import com.openverisure.alarm.crypto.KeyStoreManager
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.json.JSONObject
import java.io.IOException
import java.util.concurrent.TimeUnit

/**
 * HTTPS client for the zero-knowledge Cloudflare Worker (`cloud/worker/`).
 *
 * Every command sent to `/cmd` is sealed with the phone's per-slot `clientKey` via
 * `E2eCrypto.seal()` before transmission, and every reply / camera image is decrypted
 * locally with `groupKey`. Cloudflare never sees plaintext commands, PINs, or JPEGs.
 */
class CloudRelayClient(baseUrl: String) {
    private val normalizedBase = baseUrl.trim().trimEnd('/')
    private val client = OkHttpClient.Builder()
        .connectTimeout(10, TimeUnit.SECONDS)
        .readTimeout(15, TimeUnit.SECONDS)
        .writeTimeout(10, TimeUnit.SECONDS)
        .build()

    init {
        require(normalizedBase.startsWith("https://")) {
            "Cloud relay URL must use https://"
        }
    }

    @Throws(IOException::class)
    fun completePairing(
        payload: E2eCrypto.PairingPayload,
        clientSecret: String,
        fcmToken: String
    ) {
        val body = JSONObject()
            .put("slot", payload.slot)
            .put("pairing_token", payload.pairingTokenHex)
            .put("client_secret", clientSecret)
            .put("fcm_token", fcmToken)
            .toString()

        val req = Request.Builder()
            .url("$normalizedBase/api/gw/${payload.gatewayIdHex}/pair")
            .post(body.toRequestBody(JSON_MEDIA))
            .build()

        client.newCall(req).execute().use { resp ->
            if (!resp.isSuccessful) {
                throw IOException("Pairing failed: HTTP ${resp.code}")
            }
        }
    }

    @Throws(IOException::class)
    fun updateFcmToken(paired: KeyStoreManager.PairedGateway, fcmToken: String) {
        val body = JSONObject().put("fcm_token", fcmToken).toString()
        val req = Request.Builder()
            .url("$normalizedBase/api/gw/${paired.gatewayIdHex}/fcm-token")
            .header("X-Client-Slot", paired.slot.toString())
            .header("Authorization", "Bearer ${paired.clientSecret}")
            .post(body.toRequestBody(JSON_MEDIA))
            .build()

        client.newCall(req).execute().use { resp ->
            if (!resp.isSuccessful) {
                throw IOException("FCM token refresh failed: HTTP ${resp.code}")
            }
        }
    }

    @Throws(IOException::class)
    fun sendEncryptedCommand(
        ks: KeyStoreManager,
        paired: KeyStoreManager.PairedGateway,
        commandJson: JSONObject,
        decryptWithClientKey: Boolean = false
    ): JSONObject {
        val gwIdBytes = E2eCrypto.hexToBytes(paired.gatewayIdHex)
        val seq = ks.nextTxSeq()
        val sealed = E2eCrypto.seal(
            key = paired.clientKey,
            gatewayId = gwIdBytes,
            direction = E2eCrypto.DIR_APP_TO_GW,
            senderSlot = paired.slot,
            seq = seq,
            plaintext = commandJson.toString().toByteArray(Charsets.UTF_8)
        )
        val body = JSONObject()
            .put("payload_b64", Base64.encodeToString(sealed, Base64.NO_WRAP))
            .toString()

        val req = Request.Builder()
            .url("$normalizedBase/api/gw/${paired.gatewayIdHex}/cmd")
            .header("X-Client-Slot", paired.slot.toString())
            .header("Authorization", "Bearer ${paired.clientSecret}")
            .post(body.toRequestBody(JSON_MEDIA))
            .build()

        client.newCall(req).execute().use { resp ->
            if (!resp.isSuccessful) {
                throw IOException("Relay command failed: HTTP ${resp.code}")
            }
            val respJson = JSONObject(resp.body?.string() ?: "{}")
            val replyB64 = respJson.getString("payload_b64")
            val replyRaw = Base64.decode(replyB64, Base64.DEFAULT)
            val opened = E2eCrypto.open(
                key = if (decryptWithClientKey) paired.clientKey else paired.groupKey,
                gatewayId = gwIdBytes,
                expectedDirection = E2eCrypto.DIR_GW_TO_APP,
                packet = replyRaw
            )
            try {
                if (!ks.acceptGwRxSeq(opened.seq)) {
                    throw SecurityException("Replayed gateway reply")
                }
                return JSONObject(String(opened.plaintext, Charsets.UTF_8))
            } finally {
                opened.plaintext.fill(0)
            }
        }
    }

    @Throws(IOException::class)
    fun fetchDecryptedImage(
        paired: KeyStoreManager.PairedGateway,
        imageId: String
    ): ByteArray {
        require(IMAGE_ID_REGEX.matches(imageId)) { "Invalid imageId format" }
        val url = normalizedBase.toHttpUrl().newBuilder()
            .addPathSegment("api")
            .addPathSegment("gw")
            .addPathSegment(paired.gatewayIdHex)
            .addPathSegment("image")
            .addPathSegment(imageId)
            .build()

        val req = Request.Builder()
            .url(url)
            .header("X-Client-Slot", paired.slot.toString())
            .header("Authorization", "Bearer ${paired.clientSecret}")
            .get()
            .build()

        client.newCall(req).execute().use { resp ->
            if (!resp.isSuccessful) {
                throw IOException("Image fetch failed: HTTP ${resp.code}")
            }
            val respJson = JSONObject(resp.body?.string() ?: "{}")
            val raw = Base64.decode(respJson.getString("payload_b64"), Base64.DEFAULT)
            // Cached images may be sealed before the alert push or viewed multiple times,
            // so authenticate with AEAD (and senderSlot == 0) without consuming last_gw_rx_seq.
            val opened = E2eCrypto.open(
                key = paired.groupKey,
                gatewayId = E2eCrypto.hexToBytes(paired.gatewayIdHex),
                expectedDirection = E2eCrypto.DIR_GW_TO_APP,
                packet = raw
            )
            return opened.plaintext
        }
    }

    companion object {
        private val JSON_MEDIA = "application/json; charset=utf-8".toMediaType()
        private val IMAGE_ID_REGEX = Regex("^[A-Za-z0-9_-]{8,48}$")
    }
}
