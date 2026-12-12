package com.openverisure.alarm.ui

import android.Manifest
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Devices
import androidx.compose.material.icons.filled.History
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.LockOpen
import androidx.compose.material.icons.filled.NotificationsOff
import androidx.compose.material.icons.filled.QrCodeScanner
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Shield
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.NavigationBarItemDefaults
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import com.openverisure.alarm.network.LocalLanDiscovery
import com.openverisure.alarm.ui.components.OpenShieldEmblem
import com.openverisure.alarm.ui.components.PinPadBottomSheet
import com.openverisure.alarm.ui.components.StatusPill
import com.openverisure.alarm.ui.theme.NordicColors
import com.openverisure.alarm.ui.theme.NordicShieldTheme
import com.openverisure.alarm.ui.theme.alarmAccentColor
import com.openverisure.alarm.ui.theme.alarmHeadline
import com.openverisure.alarm.ui.theme.alarmSubtitle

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
            NordicShieldTheme {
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
        containerColor = NordicColors.MidnightBg,
        bottomBar = {
            NavigationBar(
                containerColor = NordicColors.SurfaceCard,
                contentColor = NordicColors.TextPrimary
            ) {
                val navColors = NavigationBarItemDefaults.colors(
                    selectedIconColor = NordicColors.MidnightBg,
                    selectedTextColor = NordicColors.TealBright,
                    indicatorColor = NordicColors.TealPrimary,
                    unselectedIconColor = NordicColors.TextMuted,
                    unselectedTextColor = NordicColors.TextMuted
                )
                NavigationBarItem(
                    selected = tab == 0,
                    onClick = { tab = 0 },
                    colors = navColors,
                    icon = { Icon(Icons.Default.Shield, contentDescription = "Alarm") },
                    label = { Text("Alarm") }
                )
                NavigationBarItem(
                    selected = tab == 1,
                    onClick = { tab = 1 },
                    colors = navColors,
                    icon = { Icon(Icons.Default.History, contentDescription = "Events") },
                    label = { Text("Events") }
                )
                NavigationBarItem(
                    selected = tab == 2,
                    onClick = { tab = 2 },
                    colors = navColors,
                    icon = { Icon(Icons.Default.Devices, contentDescription = "Devices") },
                    label = { Text("Devices") }
                )
                NavigationBarItem(
                    selected = tab == 3,
                    onClick = { tab = 3 },
                    colors = navColors,
                    icon = { Icon(Icons.Default.Settings, contentDescription = "Setup") },
                    label = { Text("Setup") }
                )
            }
        }
    ) { innerPadding ->
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(innerPadding)
        ) {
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
    var pendingPinAction by remember { mutableStateOf<String?>(null) }

    pendingPinAction?.let { action ->
        PinPadBottomSheet(
            title = if (action == "disarm") "Disarm System" else "Silence Siren",
            subtitle = "Enter your 4–8 digit user PIN (or confirm if no PIN is set)",
            onSubmit = { pin ->
                pendingPinAction = null
                if (action == "disarm") onDisarm(pin) else onSilence(pin)
            },
            onDismiss = { pendingPinAction = null }
        )
    }

    val targetAccent = alarmAccentColor(state.alarmState)
    val accent by animateColorAsState(
        targetValue = targetAccent,
        animationSpec = tween(durationMillis = 400),
        label = "alarm_accent"
    )
    val isPulsing = state.alarmState in setOf("arming", "pending", "triggered")

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 16.dp, vertical = 14.dp),
        verticalArrangement = Arrangement.spacedBy(16.dp)
    ) {
        // Header row: Brand + Sync
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Column {
                Text(
                    "OpenVerisure",
                    style = MaterialTheme.typography.titleLarge,
                    fontWeight = FontWeight.ExtraBold,
                    color = NordicColors.TextPrimary
                )
                Text(
                    "Local-First E2E Alarm",
                    style = MaterialTheme.typography.labelSmall,
                    color = NordicColors.TealBright
                )
            }
            IconButton(
                onClick = onRefresh,
                enabled = state.isPaired && !state.busy
            ) {
                Icon(
                    Icons.Default.Refresh,
                    contentDescription = "Sync status",
                    tint = if (state.isPaired) NordicColors.TealBright else NordicColors.TextMuted
                )
            }
        }

        // Connection status pills
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            if (state.isPaired) {
                StatusPill(
                    label = "GW ${state.gatewayIdShort}… · Slot ${state.clientSlot}",
                    dotColor = NordicColors.TealBright
                )
            } else {
                StatusPill(
                    label = "Not paired — open Setup",
                    dotColor = NordicColors.StatusAway
                )
            }
            state.lanHost?.let { host ->
                StatusPill(label = "LAN $host", dotColor = NordicColors.StatusSafe)
            }
        }

        // Animated Hero Status Card
        Surface(
            modifier = Modifier.fillMaxWidth(),
            shape = RoundedCornerShape(24.dp),
            color = NordicColors.SurfaceCard,
            border = BorderStroke(1.dp, accent.copy(alpha = 0.45f))
        ) {
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .background(
                        Brush.verticalGradient(
                            colors = listOf(
                                accent.copy(alpha = 0.22f),
                                NordicColors.SurfaceCard
                            )
                        )
                    )
                    .padding(vertical = 26.dp, horizontal = 20.dp),
                contentAlignment = Alignment.Center
            ) {
                Column(horizontalAlignment = Alignment.CenterHorizontally) {
                    OpenShieldEmblem(
                        accentColor = accent,
                        pulsing = isPulsing,
                        size = 108.dp
                    )
                    Spacer(Modifier.height(14.dp))
                    Text(
                        text = alarmHeadline(state.alarmState),
                        style = MaterialTheme.typography.headlineMedium,
                        fontWeight = FontWeight.Black,
                        color = NordicColors.TextPrimary,
                        textAlign = TextAlign.Center
                    )
                    Spacer(Modifier.height(4.dp))
                    Text(
                        text = alarmSubtitle(state.alarmState, state.remainingSec),
                        style = MaterialTheme.typography.bodyMedium,
                        color = NordicColors.TextSecondary,
                        textAlign = TextAlign.Center
                    )
                }
            }
        }

        // Tactile Arming Mode Cards
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            ModeActionCard(
                title = "Arm Home",
                subtitle = "Perimeter only",
                icon = Icons.Default.Home,
                accent = NordicColors.StatusHome,
                enabled = state.isPaired && !state.busy,
                modifier = Modifier.weight(1f),
                onClick = onArmHome
            )
            ModeActionCard(
                title = "Arm Away",
                subtitle = "Full protection",
                icon = Icons.Default.Lock,
                accent = NordicColors.StatusAway,
                enabled = state.isPaired && !state.busy,
                modifier = Modifier.weight(1f),
                onClick = onArmAway
            )
        }

        // Primary Disarm Button (opens PIN keypad sheet)
        Button(
            onClick = { pendingPinAction = "disarm" },
            enabled = state.isPaired && !state.busy,
            shape = RoundedCornerShape(18.dp),
            colors = ButtonDefaults.buttonColors(
                containerColor = NordicColors.StatusSafe,
                contentColor = NordicColors.MidnightBg
            ),
            modifier = Modifier
                .fillMaxWidth()
                .height(58.dp)
        ) {
            Icon(Icons.Default.LockOpen, contentDescription = null)
            Spacer(Modifier.width(10.dp))
            Text(
                "Disarm with PIN",
                style = MaterialTheme.typography.titleMedium,
                fontWeight = FontWeight.Bold
            )
        }

        // Secondary Silence Siren action
        OutlinedButton(
            onClick = { pendingPinAction = "silence" },
            enabled = state.isPaired && !state.busy,
            shape = RoundedCornerShape(16.dp),
            border = BorderStroke(1.dp, NordicColors.BorderSubtle),
            modifier = Modifier
                .fillMaxWidth()
                .height(48.dp)
        ) {
            Icon(
                Icons.Default.NotificationsOff,
                contentDescription = null,
                tint = NordicColors.TextSecondary,
                modifier = Modifier.size(18.dp)
            )
            Spacer(Modifier.width(8.dp))
            Text("Silence Siren", color = NordicColors.TextSecondary)
        }

        if (state.statusMessage.isNotEmpty()) {
            Text(
                state.statusMessage,
                style = MaterialTheme.typography.bodySmall,
                color = NordicColors.TextMuted,
                modifier = Modifier.fillMaxWidth(),
                textAlign = TextAlign.Center
            )
        }
        state.error?.let {
            Surface(
                shape = RoundedCornerShape(12.dp),
                color = NordicColors.StatusAlarm.copy(alpha = 0.16f),
                border = BorderStroke(1.dp, NordicColors.StatusAlarm.copy(alpha = 0.45f)),
                modifier = Modifier.fillMaxWidth()
            ) {
                Text(
                    it,
                    color = Color(0xFFFCA5A5),
                    style = MaterialTheme.typography.bodyMedium,
                    modifier = Modifier.padding(12.dp)
                )
            }
        }
    }
}

@Composable
private fun ModeActionCard(
    title: String,
    subtitle: String,
    icon: ImageVector,
    accent: Color,
    enabled: Boolean,
    modifier: Modifier = Modifier,
    onClick: () -> Unit
) {
    Surface(
        onClick = onClick,
        enabled = enabled,
        modifier = modifier,
        shape = RoundedCornerShape(20.dp),
        color = NordicColors.SurfaceCard,
        border = BorderStroke(
            1.dp,
            if (enabled) accent.copy(alpha = 0.4f) else NordicColors.BorderSubtle
        )
    ) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            Box(
                modifier = Modifier
                    .size(40.dp)
                    .clip(RoundedCornerShape(12.dp))
                    .background(accent.copy(alpha = 0.16f)),
                contentAlignment = Alignment.Center
            ) {
                Icon(
                    imageVector = icon,
                    contentDescription = null,
                    tint = if (enabled) accent else NordicColors.TextMuted
                )
            }
            Text(
                title,
                style = MaterialTheme.typography.titleMedium,
                fontWeight = FontWeight.Bold,
                color = if (enabled) NordicColors.TextPrimary else NordicColors.TextMuted
            )
            Text(
                subtitle,
                style = MaterialTheme.typography.bodySmall,
                color = NordicColors.TextMuted
            )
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
            .padding(bottom = 28.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        OnboardingPermissionsScreen(onRequestPostNotifications, onTestAlarmSound)
        HorizontalDivider(
            modifier = Modifier.padding(horizontal = 16.dp),
            color = NordicColors.BorderSubtle
        )

        Column(
            modifier = Modifier.padding(horizontal = 16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Text(
                "Gateway Pairing",
                style = MaterialTheme.typography.titleLarge,
                fontWeight = FontWeight.Bold
            )
            Button(
                onClick = onScanQr,
                enabled = !state.busy,
                shape = RoundedCornerShape(14.dp),
                colors = ButtonDefaults.buttonColors(
                    containerColor = NordicColors.TealPrimary,
                    contentColor = NordicColors.MidnightBg
                ),
                modifier = Modifier
                    .fillMaxWidth()
                    .height(52.dp)
            ) {
                Icon(Icons.Default.QrCodeScanner, contentDescription = null)
                Spacer(Modifier.width(8.dp))
                Text("Scan Gateway QR Code", fontWeight = FontWeight.Bold)
            }

            OutlinedTextField(
                value = rawJson,
                onValueChange = { rawJson = it },
                label = { Text("Or paste pairing JSON payload") },
                minLines = 3,
                shape = RoundedCornerShape(14.dp),
                modifier = Modifier.fillMaxWidth()
            )
            OutlinedButton(
                onClick = { onImportPairing(rawJson); rawJson = "" },
                enabled = rawJson.isNotBlank() && !state.busy,
                shape = RoundedCornerShape(14.dp),
                modifier = Modifier.fillMaxWidth()
            ) { Text("Import JSON & Save Keys") }

            if (state.isPaired) {
                OutlinedButton(
                    onClick = onUnpair,
                    shape = RoundedCornerShape(14.dp),
                    border = BorderStroke(1.dp, NordicColors.StatusAlarm.copy(alpha = 0.5f)),
                    modifier = Modifier.fillMaxWidth()
                ) { Text("Unpair This Phone", color = Color(0xFFFCA5A5)) }
            }
            state.error?.let {
                Text(it, color = Color(0xFFFCA5A5), style = MaterialTheme.typography.bodyMedium)
            }
        }
    }
}
