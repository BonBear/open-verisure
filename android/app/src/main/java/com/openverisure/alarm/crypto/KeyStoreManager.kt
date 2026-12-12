package com.openverisure.alarm.crypto

import android.content.Context
import android.content.SharedPreferences
import androidx.security.crypto.EncryptedSharedPreferences
import androidx.security.crypto.MasterKey
import java.security.SecureRandom

/**
 * Hardware-backed encrypted credential & E2E sequence storage using Android Keystore.
 *
 * Keeps `groupKey` (GW -> App), `clientKey` (App -> GW), `clientSecret` (Cloudflare auth),
 * and monotonic anti-replay counters (`txSeq`, `lastGwRxSeq`) encrypted at rest.
 */
class KeyStoreManager private constructor(context: Context) {
    private val prefs: SharedPreferences

    init {
        val appCtx = context.applicationContext
        val masterKey = MasterKey.Builder(appCtx)
            .setKeyScheme(MasterKey.KeyScheme.AES256_GCM)
            .build()
        prefs = EncryptedSharedPreferences.create(
            appCtx,
            PREFS_NAME,
            masterKey,
            EncryptedSharedPreferences.PrefKeyEncryptionScheme.AES256_SIV,
            EncryptedSharedPreferences.PrefValueEncryptionScheme.AES256_GCM
        )
    }

    data class PairedGateway(
        val gatewayIdHex: String,
        val cloudUrl: String,
        val slot: Int,
        val groupKey: ByteArray,
        val clientKey: ByteArray,
        val clientSecret: String
    )

    fun isPaired(): Boolean =
        !prefs.getString(KEY_GW_ID, null).isNullOrEmpty() &&
            !prefs.getString(KEY_CLIENT_KEY, null).isNullOrEmpty()

    fun savePairing(payload: E2eCrypto.PairingPayload, clientSecret: String) = synchronized(seqLock) {
        prefs.edit()
            .putString(KEY_GW_ID, payload.gatewayIdHex)
            .putString(KEY_CLOUD_URL, payload.cloudUrl)
            .putInt(KEY_SLOT, payload.slot)
            .putString(KEY_GROUP_KEY, payload.groupKeyHex)
            .putString(KEY_CLIENT_KEY, payload.clientKeyHex)
            .putString(KEY_CLIENT_SECRET, clientSecret)
            .putLong(KEY_TX_SEQ, 0L)
            .putLong(KEY_LAST_GW_RX_SEQ, 0L)
            .commit()
    }

    fun loadPairing(): PairedGateway? {
        val gwId = prefs.getString(KEY_GW_ID, null) ?: return null
        val cloudUrl = prefs.getString(KEY_CLOUD_URL, "") ?: ""
        val slot = prefs.getInt(KEY_SLOT, 0)
        val gkHex = prefs.getString(KEY_GROUP_KEY, null) ?: return null
        val ckHex = prefs.getString(KEY_CLIENT_KEY, null) ?: return null
        val secret = prefs.getString(KEY_CLIENT_SECRET, null) ?: return null
        if (slot !in 1..8) return null
        return PairedGateway(
            gatewayIdHex = gwId,
            cloudUrl = cloudUrl,
            slot = slot,
            groupKey = E2eCrypto.hexToBytes(gkHex),
            clientKey = E2eCrypto.hexToBytes(ckHex),
            clientSecret = secret
        )
    }

    fun nextTxSeq(): Long = synchronized(seqLock) {
        val next = prefs.getLong(KEY_TX_SEQ, 0L) + 1L
        prefs.edit().putLong(KEY_TX_SEQ, next).commit()
        next
    }

    fun acceptGwRxSeq(seq: Long): Boolean = synchronized(seqLock) {
        val last = prefs.getLong(KEY_LAST_GW_RX_SEQ, 0L)
        if (seq <= last) return@synchronized false
        prefs.edit().putLong(KEY_LAST_GW_RX_SEQ, seq).commit()
        true
    }

    fun saveLocalLanHost(host: String) {
        prefs.edit().putString(KEY_LAN_HOST, host).apply()
    }

    fun getLocalLanHost(): String? = prefs.getString(KEY_LAN_HOST, null)

    fun clearPairing() = synchronized(seqLock) {
        prefs.edit().clear().commit()
    }

    companion object {
        private val seqLock = Any()
        @Volatile private var instance: KeyStoreManager? = null

        fun getInstance(context: Context): KeyStoreManager =
            instance ?: synchronized(seqLock) {
                instance ?: KeyStoreManager(context.applicationContext).also { instance = it }
            }
        private const val PREFS_NAME = "openverisure_e2e_secure"
        private const val KEY_GW_ID = "gw_id"
        private const val KEY_CLOUD_URL = "cloud_url"
        private const val KEY_SLOT = "slot"
        private const val KEY_GROUP_KEY = "group_key"
        private const val KEY_CLIENT_KEY = "client_key"
        private const val KEY_CLIENT_SECRET = "client_secret"
        private const val KEY_TX_SEQ = "tx_seq"
        private const val KEY_LAST_GW_RX_SEQ = "last_gw_rx_seq"
        private const val KEY_LAN_HOST = "lan_host"

        fun generateClientSecretHex(): String {
            val bytes = ByteArray(32)
            SecureRandom().nextBytes(bytes)
            return E2eCrypto.bytesToHex(bytes)
        }
    }
}
