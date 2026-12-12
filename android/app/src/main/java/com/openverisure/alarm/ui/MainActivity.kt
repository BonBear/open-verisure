package com.openverisure.alarm.ui

import android.Manifest
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.NotificationsActive
import androidx.compose.material.icons.filled.QrCode2
import androidx.compose.material.icons.filled.Shield
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import com.openverisure.alarm.network.LocalLanDiscovery

class MainActivity : ComponentActivity() {
    private val vm: AlarmViewModel by viewModels()
    private var lanDiscovery: LocalLanDiscovery? = null

    private val notifPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { /* UI refreshes automatically on resume */ }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        lanDiscovery = LocalLanDiscovery(this) { host, _ ->
            vm.onLanDiscovered(host)
        }

        setContent {
            MaterialTheme(colorScheme = darkColorScheme()) {
                val state by vm.ui.collectAsState()
                AppScaffold(
                    state = state,
                    onArmHome = { vm.sendCommand("arm_home") },
                    onArmAway = { vm.sendCommand("arm_away") },
                    onDisarm = { pin -> vm.sendCommand("disarm", pin) },
                    onSilence = { pin -> vm.sendCommand("silence", pin) },
                    onImportPairing = { vm.importPairingJson(it) },
                    onUnpair = { vm.unpair() },
                    onRequestPostNotifications = {
                        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                            notifPermissionLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
                        }
                    },
                    onTestAlarmSound = { vm.triggerLocalAlarmTest() }
                )
            }
        }
    }

    override fun onStart() {
        super.onStart()
        lanDiscovery?.start()
    }

    override fun onStop() {
        lanDiscovery?.stop()
        super.onStop()
    }
}

@Composable
private fun AppScaffold(
    state: AlarmUiState,
    onArmHome: () -> Unit,
    onArmAway: () -> Unit,
    onDisarm: (String) -> Unit,
    onSilence: (String) -> Unit,
    onImportPairing: (String) -> Unit,
    onUnpair: () -> Unit,
    onRequestPostNotifications: () -> Unit,
    onTestAlarmSound: () -> Unit
) {
    var tab by remember { mutableIntStateOf(0) }

    Scaffold(
        bottomBar = {
            NavigationBar {
                NavigationBarItem(
                    selected = tab == 0,
                    onClick = { tab = 0 },
                    icon = { Icon(Icons.Default.Shield, contentDescription = "Alarm") },
                    label = { Text("Alarm") }
                )
                NavigationBarItem(
                    selected = tab == 1,
                    onClick = { tab = 1 },
                    icon = { Icon(Icons.Default.NotificationsActive, contentDescription = "Alerts") },
                    label = { Text("Alerts") }
                )
                NavigationBarItem(
                    selected = tab == 2,
                    onClick = { tab = 2 },
                    icon = { Icon(Icons.Default.QrCode2, contentDescription = "Pair") },
                    label = { Text("Pairing") }
                )
            }
        }
    ) { innerPadding ->
        Column(modifier = Modifier.padding(innerPadding)) {
            when (tab) {
                0 -> AlarmPanelTab(state, onArmHome, onArmAway, onDisarm, onSilence)
                1 -> OnboardingPermissionsScreen(onRequestPostNotifications, onTestAlarmSound)
                2 -> PairingTab(state, onImportPairing, onUnpair)
            }
        }
    }
}

@Composable
private fun AlarmPanelTab(
    state: AlarmUiState,
    onArmHome: () -> Unit,
    onArmAway: () -> Unit,
    onDisarm: (String) -> Unit,
    onSilence: (String) -> Unit
) {
    var pin by remember { mutableStateOf("") }
    val badgeColor = when (state.alarmState) {
        "triggered" -> Color(0xFFEF4444)
        "armed_away", "armed_home" -> Color(0xFFF59E0B)
        "arming", "pending" -> Color(0xFF38BDF8)
        else -> Color(0xFF22C55E)
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp)
    ) {
        Text("OpenVerisure Alarm", style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.Bold)

        Card(modifier = Modifier.fillMaxWidth()) {
            Column(modifier = Modifier.padding(18.dp)) {
                Text(
                    text = state.alarmState.uppercase(),
                    color = badgeColor,
                    style = MaterialTheme.typography.headlineMedium,
                    fontWeight = FontWeight.Black
                )
                Spacer(Modifier.height(4.dp))
                Text(
                    text = if (state.isPaired) {
                        "Gateway ${state.gatewayIdShort}… (Slot ${state.clientSlot})"
                    } else {
                        "Not paired — open Pairing tab"
                    },
                    style = MaterialTheme.typography.bodySmall
                )
                state.lanHost?.let {
                    Text("Local LAN detected: $it", style = MaterialTheme.typography.bodySmall, color = Color(0xFF4ADE80))
                }
            }
        }

        OutlinedTextField(
            value = pin,
            onValueChange = { if (it.length <= 8 && it.all(Char::isDigit)) pin = it },
            label = { Text("User PIN (for Disarm / Silence)") },
            visualTransformation = PasswordVisualTransformation(),
            singleLine = true,
            modifier = Modifier.fillMaxWidth()
        )

        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            Button(
                onClick = onArmHome,
                enabled = state.isPaired && !state.busy,
                modifier = Modifier.weight(1f)
            ) { Text("Arm Home") }

            Button(
                onClick = onArmAway,
                enabled = state.isPaired && !state.busy,
                modifier = Modifier.weight(1f)
            ) { Text("Arm Away") }
        }

        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            Button(
                onClick = { onDisarm(pin); pin = "" },
                enabled = state.isPaired && !state.busy,
                colors = ButtonDefaults.buttonColors(containerColor = Color(0xFF16A34A)),
                modifier = Modifier.weight(1f)
            ) { Text("Disarm") }

            OutlinedButton(
                onClick = { onSilence(pin); pin = "" },
                enabled = state.isPaired && !state.busy,
                modifier = Modifier.weight(1f)
            ) { Text("Silence Siren") }
        }

        Text(state.statusMessage, style = MaterialTheme.typography.bodyMedium)
        state.error?.let {
            Text(it, color = Color(0xFFF87171), style = MaterialTheme.typography.bodyMedium)
        }
    }
}

@Composable
private fun PairingTab(
    state: AlarmUiState,
    onImportPairing: (String) -> Unit,
    onUnpair: () -> Unit
) {
    var rawJson by remember { mutableStateOf("") }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        Text("Gateway Pairing", style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.Bold)
        Text(
            "Open your gateway web portal on home Wi-Fi, generate a 2-minute pairing payload (POST /api/e2e/pair), and paste it below.",
            style = MaterialTheme.typography.bodyMedium
        )
        OutlinedTextField(
            value = rawJson,
            onValueChange = { rawJson = it },
            label = { Text("Pairing JSON payload") },
            minLines = 4,
            modifier = Modifier.fillMaxWidth()
        )
        Button(
            onClick = { onImportPairing(rawJson); rawJson = "" },
            enabled = rawJson.isNotBlank() && !state.busy,
            modifier = Modifier.fillMaxWidth()
        ) { Text("Pair & Save Keys in Android Keystore") }

        if (state.isPaired) {
            OutlinedButton(
                onClick = onUnpair,
                modifier = Modifier.fillMaxWidth()
            ) { Text("Unpair This Phone") }
        }
        state.error?.let {
            Text(it, color = Color(0xFFF87171), style = MaterialTheme.typography.bodyMedium)
        }
    }
}
