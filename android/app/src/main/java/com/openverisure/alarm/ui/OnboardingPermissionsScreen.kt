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
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.NotificationsActive
import androidx.compose.material.icons.filled.WarningAmber
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.openverisure.alarm.ui.theme.NordicColors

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
            .fillMaxWidth()
            .padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp)
    ) {
        Text(
            "Critical Alarm Permissions",
            style = MaterialTheme.typography.titleLarge,
            fontWeight = FontWeight.Bold
        )
        Text(
            "Grant these permissions so intrusion and fire alarms wake the screen and sound immediately even in Doze or Silent mode.",
            style = MaterialTheme.typography.bodySmall,
            color = NordicColors.TextMuted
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

        Spacer(Modifier.height(4.dp))
        Button(
            onClick = onTestAlarmSound,
            shape = RoundedCornerShape(14.dp),
            colors = ButtonDefaults.buttonColors(
                containerColor = NordicColors.TealPrimary,
                contentColor = NordicColors.MidnightBg
            ),
            modifier = Modifier
                .fillMaxWidth()
                .height(50.dp)
        ) {
            Icon(Icons.Default.NotificationsActive, contentDescription = null)
            Spacer(Modifier.width(8.dp))
            Text("Test Breakthrough Alarm Sound", fontWeight = FontWeight.Bold)
        }
    }
}

@Composable
private fun PermissionRow(title: String, granted: Boolean, onAction: () -> Unit) {
    Surface(
        modifier = Modifier.fillMaxWidth(),
        shape = RoundedCornerShape(14.dp),
        color = NordicColors.SurfaceCard,
        border = BorderStroke(1.dp, NordicColors.BorderSubtle)
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(14.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Icon(
                imageVector = if (granted) Icons.Default.CheckCircle else Icons.Default.WarningAmber,
                contentDescription = null,
                tint = if (granted) NordicColors.StatusSafe else NordicColors.StatusAway
            )
            Spacer(Modifier.width(12.dp))
            Column(modifier = Modifier.weight(1f)) {
                Text(title, fontWeight = FontWeight.SemiBold, style = MaterialTheme.typography.bodyMedium)
                Text(
                    if (granted) "Granted" else "Action needed",
                    color = if (granted) NordicColors.StatusSafe else NordicColors.StatusAway,
                    style = MaterialTheme.typography.labelSmall
                )
            }
            if (!granted) {
                OutlinedButton(
                    onClick = onAction,
                    shape = RoundedCornerShape(10.dp)
                ) { Text("Grant", color = NordicColors.TealBright) }
            }
        }
    }
}
