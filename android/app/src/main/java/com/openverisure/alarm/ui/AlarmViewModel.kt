package com.openverisure.alarm.ui

import android.app.Application
import android.graphics.Bitmap
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.google.firebase.messaging.FirebaseMessaging
import com.openverisure.alarm.alarm.AlarmForegroundService
import com.openverisure.alarm.crypto.E2eCrypto
import com.openverisure.alarm.crypto.KeyStoreManager
import com.openverisure.alarm.model.AlarmEventItem
import com.openverisure.alarm.model.AlarmModels
import com.openverisure.alarm.model.AlarmModels.optNonNullString
import com.openverisure.alarm.model.PairedClientItem
import com.openverisure.alarm.model.SensorDeviceItem
import com.openverisure.alarm.network.CloudRelayClient
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import org.json.JSONObject
import java.util.concurrent.atomic.AtomicBoolean

data class AlarmUiState(
    val isPaired: Boolean = false,
    val gatewayIdShort: String = "",
    val clientSlot: Int = 0,
    val alarmState: String = "disarmed",
    val remainingSec: Int = 0,
    val statusMessage: String = "Ready",
    val lanHost: String? = null,
    val events: List<AlarmEventItem> = emptyList(),
    val devices: List<SensorDeviceItem> = emptyList(),
    val decryptedImages: Map<String, Bitmap> = emptyMap(),
    val appLockPinSet: Boolean = false,
    val appLockBiometric: Boolean = false,
    val alarmSoundName: String = "Built-in Security Siren",
    val alarmVolumePct: Int = 100,
    val exitDelaySec: Int = 30,
    val entryDelaySec: Int = 20,
    val sirenDurationSec: Int = 180,
    val isAdmin: Boolean = false,
    val pairedClients: List<PairedClientItem> = emptyList(),
    val inviteQrJson: String? = null,
    val inviteSlot: Int = 0,
    val inviteRole: String = "member",
    val busy: Boolean = false,
    val error: String? = null
)

class AlarmViewModel(application: Application) : AndroidViewModel(application) {
    private val keyStore = KeyStoreManager.getInstance(application)
    private val syncInFlight = AtomicBoolean(false)
    private val _ui = MutableStateFlow(loadInitialState())
    val ui: StateFlow<AlarmUiState> = _ui.asStateFlow()

    private fun loadInitialState(): AlarmUiState {
        val paired = keyStore.loadPairing()
        val hasPin = keyStore.hasAppLockPin()
        val hasBio = keyStore.isBiometricLockEnabled()
        val soundName = keyStore.getAlarmSoundName()
        val volumePct = keyStore.getAlarmVolumePct()
        return if (paired != null) {
            AlarmUiState(
                isPaired = true,
                gatewayIdShort = paired.gatewayIdHex.take(8),
                clientSlot = paired.slot,
                isAdmin = paired.slot == 1,
                lanHost = keyStore.getLocalLanHost(),
                appLockPinSet = hasPin,
                appLockBiometric = hasBio,
                alarmSoundName = soundName,
                alarmVolumePct = volumePct
            )
        } else {
            AlarmUiState(
                isPaired = false,
                statusMessage = "Pair with your gateway to begin",
                appLockPinSet = hasPin,
                appLockBiometric = hasBio,
                alarmSoundName = soundName,
                alarmVolumePct = volumePct
            )
        }
    }

    fun setAlarmSound(uri: String?, name: String) {
        keyStore.setAlarmSound(uri, name)
        _ui.update { it.copy(alarmSoundName = name, statusMessage = "Alarm sound: $name") }
    }

    fun setAlarmVolumePct(pct: Int) {
        val clamped = pct.coerceIn(10, 100)
        keyStore.setAlarmVolumePct(clamped)
        _ui.update { it.copy(alarmVolumePct = clamped) }
    }

    fun setAppLockPin(pin: String) {
        if (!keyStore.setAppLockPin(pin)) {
            _ui.update { it.copy(error = "App PIN must be 4–8 digits") }
            return
        }
        _ui.update { it.copy(appLockPinSet = true, error = null, statusMessage = "App PIN saved") }
    }

    fun setAppLockBiometric(enabled: Boolean) {
        if (!keyStore.setBiometricLockEnabled(enabled)) {
            _ui.update { it.copy(error = "Set an App PIN before enabling biometric unlock") }
            return
        }
        _ui.update {
            it.copy(
                appLockBiometric = enabled,
                error = null,
                statusMessage = if (enabled) "Biometric lock enabled" else "Biometric lock disabled"
            )
        }
    }

    fun disableAppLock() {
        keyStore.disableAppLock()
        _ui.update {
            it.copy(
                appLockPinSet = false,
                appLockBiometric = false,
                error = null,
                statusMessage = "App lock disabled"
            )
        }
    }

    fun onLanDiscovered(host: String) {
        keyStore.saveLocalLanHost(host)
        _ui.update { it.copy(lanHost = host) }
    }

    fun importPairingJson(rawJson: String) {
        viewModelScope.launch(Dispatchers.IO) {
            _ui.update { it.copy(busy = true, error = null) }
            try {
                val payload = E2eCrypto.parsePairingJson(rawJson.trim())
                val clientSecret = KeyStoreManager.generateClientSecretHex()
                val fcmToken = fetchFcmTokenOrPlaceholder()

                if (payload.cloudUrl.isNotEmpty()) {
                    CloudRelayClient(payload.cloudUrl).completePairing(payload, clientSecret, fcmToken)
                }
                keyStore.savePairing(payload, clientSecret)
                _ui.update {
                    it.copy(
                        isPaired = true,
                        gatewayIdShort = payload.gatewayIdHex.take(8),
                        clientSlot = payload.slot,
                        isAdmin = payload.slot == 1,
                        busy = false,
                        statusMessage = "Paired on slot ${payload.slot}"
                    )
                }
                // Immediately send an encrypted get_status so the gateway confirms the pending
                // pairing slot via zero-trust clientKey authentication within the 2-min window.
                if (payload.cloudUrl.isNotEmpty()) {
                    refreshSnapshot()
                }
            } catch (e: Exception) {
                _ui.update { it.copy(busy = false, error = e.message ?: "Pairing failed") }
            }
        }
    }

    fun refreshSnapshot(silent: Boolean = false) {
        val paired = keyStore.loadPairing()
        if (paired == null || paired.cloudUrl.isEmpty()) {
            if (!silent) {
                _ui.update { it.copy(error = "Gateway not paired with a cloud relay URL") }
            }
            return
        }
        if (!syncInFlight.compareAndSet(false, true)) return
        viewModelScope.launch(Dispatchers.IO) {
            if (!silent) {
                _ui.update { it.copy(busy = true, error = null) }
            }
            try {
                val reply = CloudRelayClient(paired.cloudUrl).sendEncryptedCommand(
                    keyStore,
                    paired,
                    JSONObject().put("action", "get_status")
                )
                if (!reply.optBoolean("ok", true) || (reply.has("error") && !reply.isNull("error"))) {
                    if (!silent) {
                        val errMsg = reply.optNonNullString("message")
                            .ifEmpty { reply.optNonNullString("error", "Sync rejected") }
                        _ui.update { it.copy(busy = false, error = errMsg) }
                    }
                    return@launch
                }
                val snap = AlarmModels.parseSnapshot(reply)
                _ui.update {
                    it.copy(
                        busy = if (silent) it.busy else false,
                        alarmState = snap.state,
                        remainingSec = snap.remainingSec,
                        isAdmin = snap.selfRole == "admin",
                        exitDelaySec = snap.exitDelaySec,
                        entryDelaySec = snap.entryDelaySec,
                        sirenDurationSec = snap.sirenDurationSec,
                        events = snap.events,
                        devices = snap.devices,
                        statusMessage = if (silent) it.statusMessage else "Synced (${snap.mode} mode)"
                    )
                }
            } catch (e: Exception) {
                if (!silent) {
                    _ui.update { it.copy(busy = false, error = e.message ?: "Sync failed") }
                }
            } finally {
                syncInFlight.set(false)
            }
        }
    }

    fun sendCommand(action: String, pin: String = "", deviceId: String? = null) {
        val paired = keyStore.loadPairing()
        if (paired == null || paired.cloudUrl.isEmpty()) {
            _ui.update { it.copy(error = "Gateway not paired with a cloud relay URL") }
            return
        }
        viewModelScope.launch(Dispatchers.IO) {
            _ui.update { it.copy(busy = true, error = null) }
            try {
                val cmd = JSONObject().put("action", action)
                if (pin.isNotEmpty()) cmd.put("pin", pin)
                if (!deviceId.isNullOrEmpty()) cmd.put("device_id", deviceId)
                val reply = CloudRelayClient(paired.cloudUrl).sendEncryptedCommand(keyStore, paired, cmd)
                if (!reply.optBoolean("ok", true) || (reply.has("error") && !reply.isNull("error"))) {
                    val errMsg = reply.optNonNullString("message")
                        .ifEmpty { reply.optNonNullString("error", "Command '$action' rejected") }
                    _ui.update { it.copy(busy = false, error = errMsg) }
                    return@launch
                }
                val newState = reply.optNonNullString("state", _ui.value.alarmState)
                _ui.update {
                    it.copy(
                        busy = false,
                        alarmState = newState,
                        statusMessage = "Command '$action' applied"
                    )
                }
            } catch (e: Exception) {
                _ui.update { it.copy(busy = false, error = e.message ?: "Command failed") }
            }
        }
    }

    fun loadEncryptedImage(imageId: String) {
        val paired = keyStore.loadPairing() ?: return
        if (paired.cloudUrl.isEmpty()) return
        viewModelScope.launch(Dispatchers.IO) {
            _ui.update { it.copy(busy = true, error = null) }
            try {
                val jpegBytes = CloudRelayClient(paired.cloudUrl).fetchDecryptedImage(paired, imageId)
                val bmp = SafeBitmapDecoder.decodeBounded(jpegBytes)
                    ?: throw IllegalStateException("Invalid or oversized JPEG image")
                _ui.update { state ->
                    val updated = LinkedHashMap<String, Bitmap>(state.decryptedImages)
                    updated.remove(imageId)
                    updated[imageId] = bmp
                    while (updated.size > MAX_CACHED_BITMAPS) {
                        val oldestKey = updated.keys.firstOrNull() ?: break
                        updated.remove(oldestKey)
                    }
                    state.copy(busy = false, decryptedImages = updated)
                }
            } catch (e: Exception) {
                _ui.update { it.copy(busy = false, error = e.message ?: "Image decrypt failed") }
            }
        }
    }

    companion object {
        private const val MAX_CACHED_BITMAPS = 8
    }

    fun loadPairedClients() {
        val paired = keyStore.loadPairing() ?: return
        if (paired.cloudUrl.isEmpty()) return
        viewModelScope.launch(Dispatchers.IO) {
            _ui.update { it.copy(busy = true, error = null) }
            try {
                val reply = CloudRelayClient(paired.cloudUrl).sendEncryptedCommand(
                    keyStore,
                    paired,
                    JSONObject().put("action", "list_clients")
                )
                if (!reply.optBoolean("ok", true)) {
                    val errMsg = reply.optNonNullString("error", "Failed to load users")
                    _ui.update { it.copy(busy = false, error = errMsg) }
                    return@launch
                }
                val clients = AlarmModels.parseClientsList(reply)
                _ui.update {
                    it.copy(
                        busy = false,
                        pairedClients = clients,
                        isAdmin = reply.optNonNullString("self_role", "admin") == "admin",
                        statusMessage = "Loaded ${clients.size} paired user(s)"
                    )
                }
            } catch (e: Exception) {
                _ui.update { it.copy(busy = false, error = e.message ?: "Failed to load users") }
            }
        }
    }

    fun inviteClient(name: String, asAdmin: Boolean) {
        val cleanName = name.trim()
        if (cleanName.isEmpty() || cleanName.length > 24) {
            _ui.update { it.copy(error = "User name must be 1–24 characters") }
            return
        }
        val paired = keyStore.loadPairing() ?: return
        if (paired.cloudUrl.isEmpty()) return
        viewModelScope.launch(Dispatchers.IO) {
            _ui.update { it.copy(busy = true, error = null) }
            try {
                val roleStr = if (asAdmin) "admin" else "member"
                val cmd = JSONObject()
                    .put("action", "invite_client")
                    .put("name", cleanName)
                    .put("role", roleStr)
                val reply = CloudRelayClient(paired.cloudUrl).sendEncryptedCommand(keyStore, paired, cmd)
                if (!reply.optBoolean("ok", false)) {
                    val errMsg = reply.optNonNullString("error", "Invite rejected")
                    _ui.update { it.copy(busy = false, error = errMsg) }
                    return@launch
                }
                val qrObj = reply.optJSONObject("qr_payload")
                val qrStr = qrObj?.toString()
                    ?: throw IllegalStateException("Gateway did not return qr_payload")
                val slot = reply.optInt("slot", 0)
                _ui.update {
                    it.copy(
                        busy = false,
                        inviteQrJson = qrStr,
                        inviteSlot = slot,
                        inviteRole = reply.optNonNullString("role", roleStr),
                        statusMessage = "Invite QR ready for slot $slot (valid 2 min)"
                    )
                }
            } catch (e: Exception) {
                _ui.update { it.copy(busy = false, error = e.message ?: "Invite failed") }
            }
        }
    }

    fun revokeClient(slot: Int) {
        val paired = keyStore.loadPairing() ?: return
        if (paired.cloudUrl.isEmpty()) return
        if (slot == paired.slot) {
            _ui.update { it.copy(error = "Cannot revoke your own phone from the app") }
            return
        }
        viewModelScope.launch(Dispatchers.IO) {
            _ui.update { it.copy(busy = true, error = null) }
            try {
                val cmd = JSONObject()
                    .put("action", "revoke_client")
                    .put("slot", slot)
                // Gateway rotates groupKey before replying and seals the revoke reply
                // with this Admin phone's individual clientKey (containing the new group_key).
                val reply = CloudRelayClient(paired.cloudUrl).sendEncryptedCommand(
                    keyStore,
                    paired,
                    cmd,
                    decryptWithClientKey = true
                )
                if (!reply.optBoolean("ok", false)) {
                    val errMsg = reply.optNonNullString("error", "Revoke rejected")
                    _ui.update { it.copy(busy = false, error = errMsg) }
                    return@launch
                }
                val newKeyHex = reply.optNonNullString("group_key", "").trim()
                if (newKeyHex.length == 64) {
                    val newKeyBytes = E2eCrypto.hexToBytes(newKeyHex)
                    try {
                        if (newKeyBytes.size == 32) {
                            keyStore.updateGroupKey(newKeyBytes)
                        }
                    } finally {
                        newKeyBytes.fill(0)
                    }
                }
                _ui.update {
                    it.copy(
                        busy = false,
                        pairedClients = it.pairedClients.filterNot { c -> c.slot == slot },
                        statusMessage = "Removed phone #$slot & rotated group key"
                    )
                }
            } catch (e: Exception) {
                _ui.update { it.copy(busy = false, error = e.message ?: "Revoke failed") }
            }
        }
    }

    fun saveAlarmTimers(exitDelaySec: Int, entryDelaySec: Int, sirenDurationSec: Int) {
        val paired = keyStore.loadPairing() ?: return
        if (paired.cloudUrl.isEmpty()) return
        val exitClamped = exitDelaySec.coerceIn(0, 180)
        val entryClamped = entryDelaySec.coerceIn(0, 180)
        val sirenClamped = sirenDurationSec.coerceIn(10, 180)
        viewModelScope.launch(Dispatchers.IO) {
            _ui.update { it.copy(busy = true, error = null) }
            try {
                val cmd = JSONObject()
                    .put("action", "set_config")
                    .put("exit_delay", exitClamped)
                    .put("entry_delay", entryClamped)
                    .put("siren_duration", sirenClamped)
                val reply = CloudRelayClient(paired.cloudUrl).sendEncryptedCommand(keyStore, paired, cmd)
                if (!reply.optBoolean("ok", false)) {
                    val errMsg = reply.optNonNullString("error", "Failed to save alarm timers")
                    _ui.update { it.copy(busy = false, error = errMsg) }
                    return@launch
                }
                _ui.update {
                    it.copy(
                        busy = false,
                        exitDelaySec = reply.optInt("exit_delay", exitClamped),
                        entryDelaySec = reply.optInt("entry_delay", entryClamped),
                        sirenDurationSec = reply.optInt("siren_duration", sirenClamped),
                        statusMessage = "Saved delays (Exit ${exitClamped}s, Entry ${entryClamped}s)"
                    )
                }
            } catch (e: Exception) {
                _ui.update { it.copy(busy = false, error = e.message ?: "Failed to save alarm timers") }
            }
        }
    }

    fun clearInviteQr() {
        _ui.update { it.copy(inviteQrJson = null, inviteSlot = 0) }
    }

    fun triggerLocalAlarmTest() {
        AlarmForegroundService.trigger(
            context = getApplication(),
            title = "TEST ALARM",
            message = "Verifying USAGE_ALARM audio & FullScreenIntent",
            kind = "intrusion"
        )
    }

    fun unpair() {
        keyStore.clearPairing()
        _ui.update {
            AlarmUiState(
                isPaired = false,
                statusMessage = "Unpaired",
                appLockPinSet = it.appLockPinSet,
                appLockBiometric = it.appLockBiometric,
                alarmSoundName = it.alarmSoundName,
                alarmVolumePct = it.alarmVolumePct
            )
        }
    }

    private fun fetchFcmTokenOrPlaceholder(): String {
        return try {
            var token = ""
            val task = FirebaseMessaging.getInstance().token
            val start = System.currentTimeMillis()
            while (!task.isComplete && System.currentTimeMillis() - start < 4000) {
                Thread.sleep(50)
            }
            if (task.isSuccessful && !task.result.isNullOrEmpty()) {
                token = task.result
            }
            token.ifEmpty { "local-no-fcm-configured" }
        } catch (_: Exception) {
            "local-no-fcm-configured"
        }
    }
}
