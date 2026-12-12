package com.openverisure.alarm.ui

import android.Manifest
import android.content.pm.PackageManager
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
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Devices
import androidx.compose.material.icons.filled.History
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Shield
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.HorizontalDivider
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
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import com.openverisure.alarm.network.LocalLanDiscovery

class MainActivity : ComponentActivity() {
    private val vm: AlarmViewModel by viewModels()
    private var lanDiscovery: LocalLanDiscovery? = null
    private var showQrScanner by mutableStateOf(false)

    private val notifPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { /* OnboardingPermissionsScreen refreshes on ON_RESUME */ }

    private val cameraPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { granted ->
        if (granted) showQrScanner = true
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        lanDiscovery = LocalLanDiscovery(this) { host, _ ->
            vm.onLanDiscovered(host)
        }

        setContent {
            MaterialTheme(colorScheme = darkColorScheme()) {
                val state by vm.ui.collectAsState()
                if (showQrScanner) {
                    QrScannerDialog(
                        onQrScanned = { raw ->
                            showQrScanner = false
                            vm.importPairingJson(raw)
                        },
                        onDismiss = { showQrScanner = false }
                    )
                }
                AppScaffold(
                    state = state,
                    onRefresh = { vm.refreshSnapshot() },
                    onArmHome = { vm.sendCommand("arm_home") },
                    onArmAway = { vm.sendCommand("arm_away") },
                    onDisarm = { pin -> vm.sendCommand("disarm", pin) },
                    onSilence = { pin -> vm.sendCommand("silence", pin) },
                    onLoadImage = { imgId -> vm.loadEncryptedImage(imgId) },
                    onTakePicture = { devId -> vm.sendCommand("take_picture", deviceId = devId) },
                    onChirpSiren = { devId -> vm.sendCommand("siren_chirp", deviceId = devId) },
                    onImportPairing = { vm.importPairingJson(it) },
                    onScanQr = { launchQrScanner() },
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

    private fun launchQrScanner() {
        val granted = ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) ==
            PackageManager.PERMISSION_GRANTED
        if (granted) {
            showQrScanner = true
        } else {
            cameraPermissionLauncher.launch(Manifest.permission.CAMERA)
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
    onRefresh: () -> Unit,
    onArmHome: () -> Unit,
    onArmAway: () -> Unit,
    onDisarm: (String) -> Unit,
    onSilence: (String) -> Unit,
    onLoadImage: (String) -> Unit,
    onTakePicture: (String) -> Unit,
    onChirpSiren: (String) -> Unit,
    onImportPairing: (String) -> Unit,
    onScanQr: () -> Unit,
    onUnpair: () -> Unit,
    onRequestPostNotifications: () -> Unit,
    onTestAlarmSound: () -> Unit
) {
    var tab by rememberSaveable { mutableIntStateOf(0) }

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
                    icon = { Icon(Icons.Default.History, contentDescription = "Events") },
                    label = { Text("Events") }
                )
                NavigationBarItem(
                    selected = tab == 2,
                    onClick = { tab = 2 },
                    icon = { Icon(Icons.Default.Devices, contentDescription = "Devices") },
                    label = { Text("Devices") }
                )
                NavigationBarItem(
                    selected = tab == 3,
                    onClick = { tab = 3 },
                    icon = { Icon(Icons.Default.Settings, contentDescription = "Setup") },
                    label = { Text("Setup") }
                )
            }
        }
    ) { innerPadding ->
        Column(modifier = Modifier.padding(innerPadding)) {
            when (tab) {
                0 -> AlarmPanelTab(state, onRefresh, onArmHome, onArmAway, onDisarm, onSilence)
                1 -> EventsScreen(state.events, state.decryptedImages, state.busy, state.error, onRefresh, onLoadImage)
                2 -> DevicesScreen(state.devices, state.busy, state.statusMessage, state.error, onRefresh, onTakePicture, onChirpSiren)
                3 -> SetupTab(
                    state = state,
                    onImportPairing = onImportPairing,
                    onScanQr = onScanQr,
                    onUnpair = onUnpair,
                    onRequestPostNotifications = onRequestPostNotifications,
                    onTestAlarmSound = onTestAlarmSound
                )
            }
        }
    }
}

@Composable
private fun AlarmPanelTab(
    state: AlarmUiState,
    onRefresh: () -> Unit,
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
        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text("OpenVerisure Alarm", style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.Bold)
            OutlinedButton(onClick = onRefresh, enabled = state.isPaired && !state.busy) { Text("Sync") }
        }

        Card(modifier = Modifier.fillMaxWidth()) {
            Column(modifier = Modifier.padding(18.dp)) {
                Text(
                    text = state.alarmState.uppercase() +
                        if (state.remainingSec > 0) " (${state.remainingSec}s)" else "",
                    color = badgeColor,
                    style = MaterialTheme.typography.headlineMedium,
                    fontWeight = FontWeight.Black
                )
                Spacer(Modifier.height(4.dp))
                Text(
                    text = if (state.isPaired) {
                        "Gateway ${state.gatewayIdShort}… (Slot ${state.clientSlot})"
                    } else {
                        "Not paired — open Setup tab"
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
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.NumberPassword),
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
private fun SetupTab(
    state: AlarmUiState,
    onImportPairing: (String) -> Unit,
    onScanQr: () -> Unit,
    onUnpair: () -> Unit,
    onRequestPostNotifications: () -> Unit,
    onTestAlarmSound: () -> Unit
) {
    var rawJson by remember { mutableStateOf("") }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(bottom = 24.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        OnboardingPermissionsScreen(onRequestPostNotifications, onTestAlarmSound)
        HorizontalDivider(modifier = Modifier.padding(horizontal = 16.dp))

        Column(
            modifier = Modifier.padding(horizontal = 16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Text("Gateway Pairing", style = MaterialTheme.typography.headlineSmall, fontWeight = FontWeight.Bold)
            Button(
                onClick = onScanQr,
                enabled = !state.busy,
                modifier = Modifier.fillMaxWidth()
            ) { Text("Scan Gateway QR Code") }

            OutlinedTextField(
                value = rawJson,
                onValueChange = { rawJson = it },
                label = { Text("Or paste pairing JSON payload") },
                minLines = 3,
                modifier = Modifier.fillMaxWidth()
            )
            OutlinedButton(
                onClick = { onImportPairing(rawJson); rawJson = "" },
                enabled = rawJson.isNotBlank() && !state.busy,
                modifier = Modifier.fillMaxWidth()
            ) { Text("Import JSON & Save Keys") }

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
}
