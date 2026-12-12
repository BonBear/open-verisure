package com.openverisure.alarm.ui

import android.Manifest
import android.app.NotificationManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.PowerManager
import android.provider.Settings
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalLifecycleOwner
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver

/**
 * Guided permission checklist ensuring critical alarm notifications break through
 * Doze mode, Do Not Disturb, and silent/vibrate profiles on Android 13–15.
 */
@Composable
fun OnboardingPermissionsScreen(
    onRequestPostNotifications: () -> Unit,
    onTestAlarmSound: () -> Unit
) {
    val ctx = LocalContext.current
    val lifecycleOwner = LocalLifecycleOwner.current
    var resumeTick by remember { mutableIntStateOf(0) }
    DisposableEffect(lifecycleOwner) {
        val obs = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_RESUME) resumeTick++
        }
        lifecycleOwner.lifecycle.addObserver(obs)
        onDispose { lifecycleOwner.lifecycle.removeObserver(obs) }
    }
    // Read resumeTick so permission checks re-evaluate immediately when returning from Settings
    val nm = remember(resumeTick) { ctx.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager }
    val pm = remember(resumeTick) { ctx.getSystemService(Context.POWER_SERVICE) as PowerManager }

    val hasPostNotif = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
        ContextCompat.checkSelfPermission(ctx, Manifest.permission.POST_NOTIFICATIONS) ==
            PackageManager.PERMISSION_GRANTED
    } else true

    val hasFullScreen = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
        nm.canUseFullScreenIntent()
    } else true

    val hasBypassDnd = nm.isNotificationPolicyAccessGranted
    val hasBatteryExempt = pm.isIgnoringBatteryOptimizations(ctx.packageName)

    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        Text(
            "Critical Alarm Permissions",
            style = MaterialTheme.typography.headlineSmall,
            fontWeight = FontWeight.Bold
        )
        Text(
            "Grant these permissions so intrusion and fire alarms wake the screen and sound immediately even in Doze or Silent mode.",
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant
        )

        PermissionRow(
            title = "Notifications (POST_NOTIFICATIONS)",
            granted = hasPostNotif,
            onAction = onRequestPostNotifications
        )
        PermissionRow(
            title = "Full-Screen Lock-Screen Alert",
            granted = hasFullScreen,
            onAction = {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                    ctx.startActivity(
                        Intent(
                            Settings.ACTION_MANAGE_APP_USE_FULL_SCREEN_INTENT,
                            Uri.parse("package:${ctx.packageName}")
                        )
                    )
                }
            }
        )
        PermissionRow(
            title = "Bypass Do Not Disturb",
            granted = hasBypassDnd,
            onAction = {
                ctx.startActivity(Intent(Settings.ACTION_NOTIFICATION_POLICY_ACCESS_SETTINGS))
            }
        )
        PermissionRow(
            title = "Unrestricted Battery (No Doze Delay)",
            granted = hasBatteryExempt,
            onAction = {
                ctx.startActivity(
                    Intent(
                        Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                        Uri.parse("package:${ctx.packageName}")
                    )
                )
            }
        )

        Spacer(Modifier.height(8.dp))
        Button(
            onClick = onTestAlarmSound,
            modifier = Modifier.fillMaxWidth()
        ) {
            Text("Test Breakthrough Alarm Sound (USAGE_ALARM)")
        }
    }
}

@Composable
private fun PermissionRow(title: String, granted: Boolean, onAction: () -> Unit) {
    Card(modifier = Modifier.fillMaxWidth()) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(14.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Text(title, fontWeight = FontWeight.SemiBold)
                Text(
                    if (granted) "Granted" else "Action needed",
                    color = if (granted) Color(0xFF4ADE80) else Color(0xFFFBBF24),
                    style = MaterialTheme.typography.bodySmall
                )
            }
            if (!granted) {
                OutlinedButton(onClick = onAction) { Text("Grant") }
            }
        }
    }
}
