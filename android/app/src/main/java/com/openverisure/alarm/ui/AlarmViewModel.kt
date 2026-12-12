package com.openverisure.alarm.ui

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.google.firebase.messaging.FirebaseMessaging
import com.openverisure.alarm.alarm.AlarmForegroundService
import com.openverisure.alarm.crypto.E2eCrypto
import com.openverisure.alarm.crypto.KeyStoreManager
import com.openverisure.alarm.network.CloudRelayClient
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import org.json.JSONObject

data class AlarmUiState(
    val isPaired: Boolean = false,
    val gatewayIdShort: String = "",
    val clientSlot: Int = 0,
    val alarmState: String = "disarmed",
    val statusMessage: String = "Ready",
    val lanHost: String? = null,
    val busy: Boolean = false,
    val error: String? = null
)

class AlarmViewModel(application: Application) : AndroidViewModel(application) {
    private val keyStore = KeyStoreManager.getInstance(application)
    private val _ui = MutableStateFlow(loadInitialState())
    val ui: StateFlow<AlarmUiState> = _ui.asStateFlow()

    private fun loadInitialState(): AlarmUiState {
        val paired = keyStore.loadPairing()
        return if (paired != null) {
            AlarmUiState(
                isPaired = true,
                gatewayIdShort = paired.gatewayIdHex.take(8),
                clientSlot = paired.slot,
                lanHost = keyStore.getLocalLanHost()
            )
        } else {
            AlarmUiState(isPaired = false, statusMessage = "Pair with your gateway to begin")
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
                        busy = false,
                        statusMessage = "Paired on slot ${payload.slot}"
                    )
                }
            } catch (e: Exception) {
                _ui.update { it.copy(busy = false, error = e.message ?: "Pairing failed") }
            }
        }
    }

    fun sendCommand(action: String, pin: String = "") {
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
                val reply = CloudRelayClient(paired.cloudUrl).sendEncryptedCommand(keyStore, paired, cmd)
                val newState = reply.optString("state", _ui.value.alarmState)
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
        _ui.value = AlarmUiState(isPaired = false, statusMessage = "Unpaired")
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
