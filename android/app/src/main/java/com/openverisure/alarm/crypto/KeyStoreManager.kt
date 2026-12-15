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

    /** Atomically replace `groupKey` after a gateway-authenticated seamless rekey. */
    fun updateGroupKey(newGroupKey: ByteArray): Boolean = synchronized(seqLock) {
        if (newGroupKey.size != 32 || !isPaired()) return@synchronized false
        prefs.edit().putString(KEY_GROUP_KEY, E2eCrypto.bytesToHex(newGroupKey)).commit()
    }

    fun saveLocalLanHost(host: String) {
        prefs.edit().putString(KEY_LAN_HOST, host).apply()
    }

    fun getLocalLanHost(): String? = prefs.getString(KEY_LAN_HOST, null)

    /* ---- Alarm Sound & Volume ---- */

    fun getAlarmSoundUri(): String? = prefs.getString(KEY_ALARM_SOUND_URI, null)

    fun getAlarmSoundName(): String = prefs.getString(KEY_ALARM_SOUND_NAME, null) ?: "Built-in Security Siren"

    fun setAlarmSound(uri: String?, name: String) = synchronized(seqLock) {
        val editor = prefs.edit().putString(KEY_ALARM_SOUND_NAME, name)
        if (uri.isNullOrEmpty()) editor.remove(KEY_ALARM_SOUND_URI) else editor.putString(KEY_ALARM_SOUND_URI, uri)
        editor.commit()
    }

    fun getAlarmVolumePct(): Int = prefs.getInt(KEY_ALARM_VOLUME_PCT, 100).coerceIn(10, 100)

    fun setAlarmVolumePct(pct: Int) = synchronized(seqLock) {
        prefs.edit().putInt(KEY_ALARM_VOLUME_PCT, pct.coerceIn(10, 100)).commit()
    }

    /* ---- App Lock (PIN + Biometric) ---- */

    sealed class PinVerifyResult {
        data object Ok : PinVerifyResult()
        data class Wrong(val attemptsLeft: Int) : PinVerifyResult()
        data class Locked(val remainingSec: Int) : PinVerifyResult()
    }

    fun hasAppLockPin(): Boolean =
        !prefs.getString(KEY_LOCK_PIN_HASH, null).isNullOrEmpty() &&
            !prefs.getString(KEY_LOCK_PIN_SALT, null).isNullOrEmpty()

    fun isBiometricLockEnabled(): Boolean = prefs.getBoolean(KEY_LOCK_BIO, false)

    fun isAppLockEnabled(): Boolean = hasAppLockPin() || isBiometricLockEnabled()

    fun setAppLockPin(pin: String): Boolean = synchronized(seqLock) {
        if (!AppLockCrypto.isValidPin(pin)) return@synchronized false
        val salt = AppLockCrypto.generateSalt()
        val hash = AppLockCrypto.hashPin(salt, pin)
        prefs.edit()
            .putString(KEY_LOCK_PIN_SALT, E2eCrypto.bytesToHex(salt))
            .putString(KEY_LOCK_PIN_HASH, E2eCrypto.bytesToHex(hash))
            .putInt(KEY_LOCK_FAILS, 0)
            .putLong(KEY_LOCK_LOCKED_UNTIL, 0L)
            .commit()
        salt.fill(0)
        hash.fill(0)
        true
    }

    fun setBiometricLockEnabled(enabled: Boolean): Boolean = synchronized(seqLock) {
        if (enabled && !hasAppLockPin()) return@synchronized false
        prefs.edit().putBoolean(KEY_LOCK_BIO, enabled).commit()
        true
    }

    fun disableAppLock() = synchronized(seqLock) {
        prefs.edit()
            .remove(KEY_LOCK_PIN_SALT)
            .remove(KEY_LOCK_PIN_HASH)
            .putBoolean(KEY_LOCK_BIO, false)
            .putInt(KEY_LOCK_FAILS, 0)
            .putLong(KEY_LOCK_LOCKED_UNTIL, 0L)
            .commit()
    }

    fun verifyAppLockPin(candidatePin: String, nowMs: Long = System.currentTimeMillis()): PinVerifyResult =
        synchronized(seqLock) {
            val rawLockedUntil = prefs.getLong(KEY_LOCK_LOCKED_UNTIL, 0L)
            if (rawLockedUntil > nowMs) {
                val boundedRemMs = (rawLockedUntil - nowMs).coerceAtMost(AppLockCrypto.LOCKOUT_MS)
                if (rawLockedUntil - nowMs > AppLockCrypto.LOCKOUT_MS) {
                    prefs.edit().putLong(KEY_LOCK_LOCKED_UNTIL, nowMs + AppLockCrypto.LOCKOUT_MS).commit()
                }
                val remSec = ((boundedRemMs + 999L) / 1000L).toInt().coerceAtLeast(1)
                return@synchronized PinVerifyResult.Locked(remSec)
            }
            val saltHex = prefs.getString(KEY_LOCK_PIN_SALT, null)
            val hashHex = prefs.getString(KEY_LOCK_PIN_HASH, null)
            if (saltHex.isNullOrEmpty() || hashHex.isNullOrEmpty()) {
                return@synchronized PinVerifyResult.Wrong(0)
            }
            val salt = E2eCrypto.hexToBytes(saltHex)
            val expected = E2eCrypto.hexToBytes(hashHex)
            val ok = AppLockCrypto.verifyPin(salt, expected, candidatePin)
            salt.fill(0)
            expected.fill(0)

            if (ok) {
                prefs.edit()
                    .putInt(KEY_LOCK_FAILS, 0)
                    .putLong(KEY_LOCK_LOCKED_UNTIL, 0L)
                    .commit()
                return@synchronized PinVerifyResult.Ok
            }

            val windowStart = prefs.getLong(KEY_LOCK_FAIL_WINDOW, 0L)
            val prevFails = if (nowMs - windowStart > AppLockCrypto.FAIL_WINDOW_MS) 0 else prefs.getInt(KEY_LOCK_FAILS, 0)
            val newFails = prevFails + 1
            if (newFails >= AppLockCrypto.MAX_FAILS) {
                val until = nowMs + AppLockCrypto.LOCKOUT_MS
                prefs.edit()
                    .putInt(KEY_LOCK_FAILS, 0)
                    .putLong(KEY_LOCK_LOCKED_UNTIL, until)
                    .commit()
                return@synchronized PinVerifyResult.Locked((AppLockCrypto.LOCKOUT_MS / 1000L).toInt())
            }
            prefs.edit()
                .putInt(KEY_LOCK_FAILS, newFails)
                .putLong(KEY_LOCK_FAIL_WINDOW, if (prevFails == 0) nowMs else windowStart)
                .commit()
            PinVerifyResult.Wrong(AppLockCrypto.MAX_FAILS - newFails)
        }

    fun clearPairing() = synchronized(seqLock) {
        prefs.edit()
            .remove(KEY_GW_ID)
            .remove(KEY_CLOUD_URL)
            .remove(KEY_SLOT)
            .remove(KEY_GROUP_KEY)
            .remove(KEY_CLIENT_KEY)
            .remove(KEY_CLIENT_SECRET)
            .remove(KEY_TX_SEQ)
            .remove(KEY_LAST_GW_RX_SEQ)
            .commit()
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
        private const val KEY_ALARM_SOUND_URI = "alarm_sound_uri"
        private const val KEY_ALARM_SOUND_NAME = "alarm_sound_name"
        private const val KEY_ALARM_VOLUME_PCT = "alarm_volume_pct"
        private const val KEY_LOCK_PIN_SALT = "lock_pin_salt"
        private const val KEY_LOCK_PIN_HASH = "lock_pin_hash"
        private const val KEY_LOCK_BIO = "lock_bio"
        private const val KEY_LOCK_FAILS = "lock_fails"
        private const val KEY_LOCK_FAIL_WINDOW = "lock_fail_win"
        private const val KEY_LOCK_LOCKED_UNTIL = "lock_locked_until"

        fun generateClientSecretHex(): String {
            val bytes = ByteArray(32)
            SecureRandom().nextBytes(bytes)
            return E2eCrypto.bytesToHex(bytes)
        }
    }
}
