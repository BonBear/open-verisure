package com.openverisure.alarm.ui

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.media.RingtoneManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.SystemClock
import android.view.WindowManager
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.biometric.BiometricManager
import androidx.biometric.BiometricPrompt
import androidx.fragment.app.FragmentActivity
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
import androidx.compose.material.icons.filled.Fingerprint
import androidx.compose.material.icons.filled.History
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.LockOpen
import androidx.compose.material.icons.filled.MusicNote
import androidx.compose.material.icons.filled.NotificationsOff
import androidx.compose.material.icons.filled.QrCodeScanner
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Shield
import androidx.compose.material.icons.filled.VolumeUp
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
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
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
import com.openverisure.alarm.crypto.KeyStoreManager
import com.openverisure.alarm.network.LocalLanDiscovery
import com.openverisure.alarm.ui.components.OpenShieldEmblem
import com.openverisure.alarm.ui.components.PinPadBottomSheet
import com.openverisure.alarm.ui.components.StatusPill
import com.openverisure.alarm.ui.theme.NordicColors
import com.openverisure.alarm.ui.theme.NordicShieldTheme
import com.openverisure.alarm.ui.theme.alarmAccentColor
import com.openverisure.alarm.ui.theme.alarmHeadline
import com.openverisure.alarm.ui.theme.alarmSubtitle
import kotlinx.coroutines.delay

class MainActivity : FragmentActivity() {
    private val vm: AlarmViewModel by viewModels()
    private var lanDiscovery: LocalLanDiscovery? = null
    private var showQrScanner by mutableStateOf(false)
    private var isAppLocked by mutableStateOf(false)
    private var isForeground by mutableStateOf(false)
    private var biometricAvailable by mutableStateOf(false)
    private var lockError by mutableStateOf<String?>(null)
    private var backgroundedAtMs: Long = 0L
    private var skipAutoLockUntilMs: Long = 0L

    private val notifPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { skipAutoLockUntilMs = 0L }

    private val cameraPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { granted ->
        skipAutoLockUntilMs = 0L
        if (granted) showQrScanner = true
    }

    private val ringtonePickerLauncher = registerForActivityResult(
        ActivityResultContracts.StartActivityForResult()
    ) { result ->
        skipAutoLockUntilMs = 0L
        if (result.resultCode == RESULT_OK) {
            val data = result.data
            val pickedUri: Uri? = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                data?.getParcelableExtra(RingtoneManager.EXTRA_RINGTONE_PICKED_URI, Uri::class.java)
            } else {
                @Suppress("DEPRECATION")
                data?.getParcelableExtra(RingtoneManager.EXTRA_RINGTONE_PICKED_URI)
            }
            if (pickedUri != null && pickedUri.scheme in setOf("content", "android.resource", "file")) {
                val title = runCatching {
                    RingtoneManager.getRingtone(this, pickedUri)?.getTitle(this)
                }.getOrNull().orEmpty().ifEmpty { "Custom alarm sound" }
                vm.setAlarmSound(pickedUri.toString(), title)
            } else {
                vm.setAlarmSound(null, "Default alarm sound")
            }
        }
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putLong(STATE_PROCESS_TOKEN, PROCESS_TOKEN)
        outState.putBoolean(STATE_APP_LOCKED, isAppLocked)
        outState.putLong(STATE_BACKGROUNDED_AT, backgroundedAtMs)
        outState.putLong(STATE_SKIP_LOCK_UNTIL, skipAutoLockUntilMs)
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val ks = KeyStoreManager.getInstance(applicationContext)
        val sameProcess = savedInstanceState != null &&
            savedInstanceState.getLong(STATE_PROCESS_TOKEN, 0L) == PROCESS_TOKEN
        if (sameProcess) {
            isAppLocked = savedInstanceState!!.getBoolean(STATE_APP_LOCKED, ks.isAppLockEnabled())
            backgroundedAtMs = savedInstanceState.getLong(STATE_BACKGROUNDED_AT, 0L)
            skipAutoLockUntilMs = savedInstanceState.getLong(STATE_SKIP_LOCK_UNTIL, 0L)
        } else {
            isAppLocked = ks.isAppLockEnabled()
        }
        biometricAvailable = canUseBiometrics()
        applySecureWindowFlag(ks.isAppLockEnabled())

        lanDiscovery = LocalLanDiscovery(this) { host, _ ->
            vm.onLanDiscovered(host)
        }

        setContent {
            NordicShieldTheme {
                val state by vm.ui.collectAsState()
                LaunchedEffect(state.appLockPinSet, state.appLockBiometric, state.inviteQrJson) {
                    val keepSecure = state.appLockPinSet || state.appLockBiometric || state.inviteQrJson != null
                    applySecureWindowFlag(keepSecure)
                }
                LaunchedEffect(isForeground, isAppLocked, state.isPaired) {
                    if (!isForeground || isAppLocked || !state.isPaired) return@LaunchedEffect
                    while (true) {
                        vm.refreshSnapshot(silent = true)
                        delay(FOREGROUND_SYNC_INTERVAL_MS)
                    }
                }
                if (isAppLocked) {
                    AppLockScreen(
                        hasPin = state.appLockPinSet,
                        biometricEnabled = state.appLockBiometric && biometricAvailable,
                        errorMessage = lockError,
                        onRequestBiometric = { promptBiometricUnlock() },
                        onSubmitPin = { candidate -> handleAppLockPin(candidate) }
                    )
                } else {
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
                        biometricAvailable = biometricAvailable,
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
                        onSetAppLockPin = { pin ->
                            vm.setAppLockPin(pin)
                            applySecureWindowFlag(ks.isAppLockEnabled())
                        },
                        onToggleBiometricLock = { enabled ->
                            vm.setAppLockBiometric(enabled)
                            applySecureWindowFlag(ks.isAppLockEnabled())
                        },
                        onDisableAppLock = {
                            vm.disableAppLock()
                            applySecureWindowFlag(false)
                        },
                        onLockNow = {
                            if (ks.isAppLockEnabled()) {
                                lockError = null
                                isAppLocked = true
                            }
                        },
                        onPickAlarmSound = { launchAlarmSoundPicker() },
                        onSetAlarmVolume = { pct -> vm.setAlarmVolumePct(pct) },
                        onRequestPostNotifications = {
                            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                                skipAutoLockUntilMs = SystemClock.elapsedRealtime() + SYSTEM_DIALOG_GRACE_MS
                                notifPermissionLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
                            }
                        },
                        onTestAlarmSound = { vm.triggerLocalAlarmTest() },
                        onRefreshClients = { vm.loadPairedClients() },
                        onInviteClient = { name, asAdmin -> vm.inviteClient(name, asAdmin) },
                        onRevokeClient = { slot -> vm.revokeClient(slot) },
                        onDismissInviteQr = { vm.clearInviteQr() },
                        onSaveAlarmTimers = { ex, en, si -> vm.saveAlarmTimers(ex, en, si) }
                    )
                }
            }
        }
    }

    private fun applySecureWindowFlag(secure: Boolean) {
        if (secure) {
            window.addFlags(WindowManager.LayoutParams.FLAG_SECURE)
        } else {
            window.clearFlags(WindowManager.LayoutParams.FLAG_SECURE)
        }
    }

    private fun canUseBiometrics(): Boolean {
        val bm = BiometricManager.from(this)
        val authenticators = BiometricManager.Authenticators.BIOMETRIC_STRONG or
            BiometricManager.Authenticators.BIOMETRIC_WEAK
        return bm.canAuthenticate(authenticators) == BiometricManager.BIOMETRIC_SUCCESS
    }

    private fun promptBiometricUnlock() {
        val executor = ContextCompat.getMainExecutor(this)
        val callback = object : BiometricPrompt.AuthenticationCallback() {
            override fun onAuthenticationSucceeded(result: BiometricPrompt.AuthenticationResult) {
                lockError = null
                isAppLocked = false
            }

            override fun onAuthenticationError(errorCode: Int, errString: CharSequence) {
                if (errorCode != BiometricPrompt.ERROR_NEGATIVE_BUTTON &&
                    errorCode != BiometricPrompt.ERROR_USER_CANCELED
                ) {
                    lockError = errString.toString()
                }
            }
        }
        val prompt = BiometricPrompt(this, executor, callback)
        val info = BiometricPrompt.PromptInfo.Builder()
            .setTitle("Unlock OpenVerisure")
            .setSubtitle("Verify your identity to access alarm controls")
            .setAllowedAuthenticators(
                BiometricManager.Authenticators.BIOMETRIC_STRONG or
                    BiometricManager.Authenticators.BIOMETRIC_WEAK
            )
            .setNegativeButtonText("Use App PIN")
            .build()
        runCatching { prompt.authenticate(info) }
            .onFailure { lockError = it.message ?: "Biometric prompt unavailable" }
    }

    private fun handleAppLockPin(candidate: String) {
        val ks = KeyStoreManager.getInstance(applicationContext)
        when (val res = ks.verifyAppLockPin(candidate)) {
            is KeyStoreManager.PinVerifyResult.Ok -> {
                lockError = null
                isAppLocked = false
            }
            is KeyStoreManager.PinVerifyResult.Wrong -> {
                lockError = "Wrong PIN (${res.attemptsLeft} attempts left)"
            }
            is KeyStoreManager.PinVerifyResult.Locked -> {
                lockError = "Too many attempts — wait ${res.remainingSec} s"
            }
        }
    }

    private fun launchAlarmSoundPicker() {
        val ks = KeyStoreManager.getInstance(applicationContext)
        val existingUri = ks.getAlarmSoundUri()?.let { runCatching { Uri.parse(it) }.getOrNull() }
            ?: RingtoneManager.getDefaultUri(RingtoneManager.TYPE_ALARM)
        val intent = Intent(RingtoneManager.ACTION_RINGTONE_PICKER).apply {
            putExtra(RingtoneManager.EXTRA_RINGTONE_TYPE, RingtoneManager.TYPE_ALARM)
            putExtra(RingtoneManager.EXTRA_RINGTONE_TITLE, "Select Alarm Sound")
            putExtra(RingtoneManager.EXTRA_RINGTONE_SHOW_DEFAULT, true)
            putExtra(RingtoneManager.EXTRA_RINGTONE_SHOW_SILENT, false)
            putExtra(RingtoneManager.EXTRA_RINGTONE_EXISTING_URI, existingUri)
        }
        skipAutoLockUntilMs = SystemClock.elapsedRealtime() + SYSTEM_DIALOG_GRACE_MS
        runCatching { ringtonePickerLauncher.launch(intent) }
            .onFailure { skipAutoLockUntilMs = 0L }
    }

    private fun launchQrScanner() {
        val granted = ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) ==
            PackageManager.PERMISSION_GRANTED
        if (granted) {
            showQrScanner = true
        } else {
            skipAutoLockUntilMs = SystemClock.elapsedRealtime() + SYSTEM_DIALOG_GRACE_MS
            cameraPermissionLauncher.launch(Manifest.permission.CAMERA)
        }
    }

    override fun onStart() {
        super.onStart()
        biometricAvailable = canUseBiometrics()
        val ks = KeyStoreManager.getInstance(applicationContext)
        val now = SystemClock.elapsedRealtime()
        val withinDialogGrace = skipAutoLockUntilMs > now
        if (ks.isAppLockEnabled() && backgroundedAtMs > 0L) {
            val awayMs = now - backgroundedAtMs
            if (!withinDialogGrace && awayMs > AUTO_LOCK_GRACE_MS) {
                lockError = null
                isAppLocked = true
            }
        }
        skipAutoLockUntilMs = 0L
        backgroundedAtMs = 0L
        isForeground = true
        lanDiscovery?.start()
    }

    override fun onStop() {
        isForeground = false
        if (!isChangingConfigurations) {
            backgroundedAtMs = SystemClock.elapsedRealtime()
        }
        lanDiscovery?.stop()
        super.onStop()
    }

    companion object {
        private val PROCESS_TOKEN: Long = java.security.SecureRandom().nextLong().let { if (it == 0L) 1L else it }
        private const val AUTO_LOCK_GRACE_MS = 5_000L
        private const val FOREGROUND_SYNC_INTERVAL_MS = 5_000L
        private const val SYSTEM_DIALOG_GRACE_MS = 30_000L
        private const val STATE_PROCESS_TOKEN = "state_process_token"
        private const val STATE_APP_LOCKED = "state_app_locked"
        private const val STATE_BACKGROUNDED_AT = "state_backgrounded_at"
        private const val STATE_SKIP_LOCK_UNTIL = "state_skip_lock_until"
    }
}

@Composable
private fun AppScaffold(
    state: AlarmUiState,
    biometricAvailable: Boolean,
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
    onSetAppLockPin: (String) -> Unit,
    onToggleBiometricLock: (Boolean) -> Unit,
    onDisableAppLock: () -> Unit,
    onLockNow: () -> Unit,
    onPickAlarmSound: () -> Unit,
    onSetAlarmVolume: (Int) -> Unit,
    onRequestPostNotifications: () -> Unit,
    onTestAlarmSound: () -> Unit,
    onRefreshClients: () -> Unit,
    onInviteClient: (String, Boolean) -> Unit,
    onRevokeClient: (Int) -> Unit,
    onDismissInviteQr: () -> Unit,
    onSaveAlarmTimers: (Int, Int, Int) -> Unit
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
                    biometricAvailable = biometricAvailable,
                    onImportPairing = onImportPairing,
                    onScanQr = onScanQr,
                    onUnpair = onUnpair,
                    onSetAppLockPin = onSetAppLockPin,
                    onToggleBiometricLock = onToggleBiometricLock,
                    onDisableAppLock = onDisableAppLock,
                    onLockNow = onLockNow,
                    onPickAlarmSound = onPickAlarmSound,
                    onSetAlarmVolume = onSetAlarmVolume,
                    onRequestPostNotifications = onRequestPostNotifications,
                    onTestAlarmSound = onTestAlarmSound,
                    onRefreshClients = onRefreshClients,
                    onInviteClient = onInviteClient,
                    onRevokeClient = onRevokeClient,
                    onDismissInviteQr = onDismissInviteQr,
                    onSaveAlarmTimers = onSaveAlarmTimers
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
    var pendingPinAction by rememberSaveable { mutableStateOf<String?>(null) }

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
    biometricAvailable: Boolean,
    onImportPairing: (String) -> Unit,
    onScanQr: () -> Unit,
    onUnpair: () -> Unit,
    onSetAppLockPin: (String) -> Unit,
    onToggleBiometricLock: (Boolean) -> Unit,
    onDisableAppLock: () -> Unit,
    onLockNow: () -> Unit,
    onPickAlarmSound: () -> Unit,
    onSetAlarmVolume: (Int) -> Unit,
    onRequestPostNotifications: () -> Unit,
    onTestAlarmSound: () -> Unit,
    onRefreshClients: () -> Unit,
    onInviteClient: (String, Boolean) -> Unit,
    onRevokeClient: (Int) -> Unit,
    onDismissInviteQr: () -> Unit,
    onSaveAlarmTimers: (Int, Int, Int) -> Unit
) {
    var rawJson by remember { mutableStateOf("") }
    var showSetPinSheet by rememberSaveable { mutableStateOf(false) }
    var sliderVol by remember(state.alarmVolumePct) { mutableStateOf(state.alarmVolumePct.toFloat()) }

    if (showSetPinSheet) {
        PinPadBottomSheet(
            title = if (state.appLockPinSet) "Change App PIN" else "Set App PIN",
            subtitle = "Choose a 4–8 digit PIN to lock OpenVerisure",
            onSubmit = { newPin ->
                showSetPinSheet = false
                onSetAppLockPin(newPin)
            },
            onDismiss = { showSetPinSheet = false }
        )
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(bottom = 28.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        OnboardingPermissionsScreen(onRequestPostNotifications, onTestAlarmSound)
        if (state.isPaired && state.isAdmin) {
            UsersManagementCard(
                clients = state.pairedClients,
                selfSlot = state.clientSlot,
                busy = state.busy,
                inviteQrJson = state.inviteQrJson,
                inviteSlot = state.inviteSlot,
                inviteRole = state.inviteRole,
                onRefreshClients = onRefreshClients,
                onInviteClient = onInviteClient,
                onRevokeClient = onRevokeClient,
                onDismissInviteQr = onDismissInviteQr
            )
            AlarmTimersCard(
                exitDelaySec = state.exitDelaySec,
                entryDelaySec = state.entryDelaySec,
                sirenDurationSec = state.sirenDurationSec,
                busy = state.busy,
                onSaveTimers = onSaveAlarmTimers
            )
        }
        HorizontalDivider(
            modifier = Modifier.padding(horizontal = 16.dp),
            color = NordicColors.BorderSubtle
        )

        // Alarm Sound & Volume card
        Column(
            modifier = Modifier.padding(horizontal = 16.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            Text(
                "Alarm Sound & Volume",
                style = MaterialTheme.typography.titleLarge,
                fontWeight = FontWeight.Bold
            )
            Surface(
                shape = RoundedCornerShape(16.dp),
                color = NordicColors.SurfaceCard,
                border = BorderStroke(1.dp, NordicColors.BorderSubtle),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(
                    modifier = Modifier.padding(14.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.weight(1f)) {
                            Icon(Icons.Default.MusicNote, contentDescription = null, tint = NordicColors.TealBright)
                            Spacer(Modifier.width(10.dp))
                            Column {
                                Text("Alarm Tone", fontWeight = FontWeight.SemiBold)
                                Text(
                                    state.alarmSoundName,
                                    style = MaterialTheme.typography.labelSmall,
                                    color = NordicColors.TextMuted
                                )
                            }
                        }
                        OutlinedButton(
                            onClick = onPickAlarmSound,
                            shape = RoundedCornerShape(10.dp)
                        ) { Text("Change", color = NordicColors.TealBright) }
                    }

                    Column {
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Row(verticalAlignment = Alignment.CenterVertically) {
                                Icon(Icons.Default.VolumeUp, contentDescription = null, tint = NordicColors.TealBright)
                                Spacer(Modifier.width(8.dp))
                                Text("Alarm Volume", fontWeight = FontWeight.SemiBold)
                            }
                            Text(
                                "${sliderVol.toInt()}%",
                                fontWeight = FontWeight.Bold,
                                color = NordicColors.TealBright
                            )
                        }
                        Slider(
                            value = sliderVol,
                            onValueChange = { sliderVol = it },
                            onValueChangeFinished = { onSetAlarmVolume(sliderVol.toInt()) },
                            valueRange = 10f..100f,
                            steps = 8,
                            colors = SliderDefaults.colors(
                                thumbColor = NordicColors.TealBright,
                                activeTrackColor = NordicColors.TealPrimary,
                                inactiveTrackColor = NordicColors.BorderSubtle
                            )
                        )
                        Text(
                            "Overrides phone silent/vibrate on the alarm channel and restores your previous volume when silenced.",
                            style = MaterialTheme.typography.labelSmall,
                            color = NordicColors.TextMuted
                        )
                    }
                }
            }
        }

        HorizontalDivider(
            modifier = Modifier.padding(horizontal = 16.dp),
            color = NordicColors.BorderSubtle
        )

        // App Lock (PIN & Biometrics) card
        Column(
            modifier = Modifier.padding(horizontal = 16.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            Text(
                "App Lock (PIN & Biometrics)",
                style = MaterialTheme.typography.titleLarge,
                fontWeight = FontWeight.Bold
            )
            Surface(
                shape = RoundedCornerShape(16.dp),
                color = NordicColors.SurfaceCard,
                border = BorderStroke(1.dp, NordicColors.BorderSubtle),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(
                    modifier = Modifier.padding(14.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.weight(1f)) {
                            Icon(
                                Icons.Default.Fingerprint,
                                contentDescription = null,
                                tint = NordicColors.TealBright
                            )
                            Spacer(Modifier.width(10.dp))
                            Column {
                                Text("Biometric Unlock", fontWeight = FontWeight.SemiBold)
                                Text(
                                    when {
                                        !biometricAvailable -> "No fingerprint or face enrolled on this device"
                                        !state.appLockPinSet -> "Set an App PIN first to enable biometric unlock"
                                        else -> "Unlock quickly with fingerprint or face"
                                    },
                                    style = MaterialTheme.typography.labelSmall,
                                    color = NordicColors.TextMuted
                                )
                            }
                        }
                        Switch(
                            checked = state.appLockBiometric,
                            enabled = biometricAvailable && state.appLockPinSet,
                            onCheckedChange = onToggleBiometricLock
                        )
                    }

                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        OutlinedButton(
                            onClick = { showSetPinSheet = true },
                            shape = RoundedCornerShape(12.dp),
                            modifier = Modifier.weight(1f)
                        ) {
                            Text(
                                if (state.appLockPinSet) "Change PIN" else "Set App PIN",
                                color = NordicColors.TealBright
                            )
                        }
                        if (state.appLockPinSet || state.appLockBiometric) {
                            OutlinedButton(
                                onClick = onLockNow,
                                shape = RoundedCornerShape(12.dp),
                                modifier = Modifier.weight(1f)
                            ) { Text("Lock Now", color = NordicColors.TextSecondary) }
                        }
                    }

                    if (state.appLockPinSet || state.appLockBiometric) {
                        OutlinedButton(
                            onClick = onDisableAppLock,
                            shape = RoundedCornerShape(12.dp),
                            border = BorderStroke(1.dp, NordicColors.StatusAlarm.copy(alpha = 0.45f)),
                            modifier = Modifier.fillMaxWidth()
                        ) { Text("Disable App Lock", color = Color(0xFFFCA5A5)) }
                    }
                }
            }
        }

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
