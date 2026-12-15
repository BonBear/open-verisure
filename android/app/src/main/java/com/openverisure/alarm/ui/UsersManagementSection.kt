package com.openverisure.alarm.ui

import android.graphics.Bitmap
import android.graphics.Color as AndroidColor
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.DeleteOutline
import androidx.compose.material.icons.rounded.Group
import androidx.compose.material.icons.rounded.PersonAdd
import androidx.compose.material.icons.rounded.Refresh
import androidx.compose.material.icons.rounded.Timer
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.google.zxing.BarcodeFormat
import com.google.zxing.EncodeHintType
import com.google.zxing.qrcode.QRCodeWriter
import com.openverisure.alarm.model.PairedClientItem
import com.openverisure.alarm.ui.theme.NordicColors
import kotlinx.coroutines.delay

/**
 * Generates a crisp square QR code [Bitmap] using ZXing core (pure local rendering, no network).
 */
fun generateQrBitmap(content: String, sizePx: Int = 512): Bitmap? = runCatching {
    val hints = mapOf(EncodeHintType.MARGIN to 1)
    val matrix = QRCodeWriter().encode(content, BarcodeFormat.QR_CODE, sizePx, sizePx, hints)
    val pixels = IntArray(sizePx * sizePx)
    for (y in 0 until sizePx) {
        val rowOffset = y * sizePx
        for (x in 0 until sizePx) {
            pixels[rowOffset + x] = if (matrix.get(x, y)) AndroidColor.BLACK else AndroidColor.WHITE
        }
    }
    Bitmap.createBitmap(sizePx, sizePx, Bitmap.Config.RGB_565).apply {
        setPixels(pixels, 0, sizePx, 0, 0, sizePx, sizePx)
    }
}.getOrNull()

/**
 * Admin-only Users & Paired Phones management card in the Setup tab.
 * Supports listing paired phones, mobile-to-mobile QR invitations, and seamless revocation.
 */
@Composable
fun UsersManagementCard(
    clients: List<PairedClientItem>,
    selfSlot: Int,
    busy: Boolean,
    inviteQrJson: String?,
    inviteSlot: Int,
    inviteRole: String,
    onRefreshClients: () -> Unit,
    onInviteClient: (name: String, asAdmin: Boolean) -> Unit,
    onRevokeClient: (slot: Int) -> Unit,
    onDismissInviteQr: () -> Unit
) {
    var showInvitePrompt by remember { mutableStateOf(false) }
    var revokeTarget by remember { mutableStateOf<PairedClientItem?>(null) }

    Surface(
        modifier = Modifier
            .fillMaxWidth()
            .border(1.dp, NordicColors.BorderSubtle, RoundedCornerShape(16.dp)),
        shape = RoundedCornerShape(16.dp),
        color = NordicColors.SurfaceCard
    ) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Row(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Icon(Icons.Rounded.Group, contentDescription = null, tint = NordicColors.TealPrimary)
                    Column {
                        Text(
                            text = "Users & Paired Phones",
                            style = MaterialTheme.typography.titleMedium,
                            fontWeight = FontWeight.SemiBold,
                            color = NordicColors.TextPrimary
                        )
                        Text(
                            text = "Admin access — invite family via QR or revoke lost phones",
                            style = MaterialTheme.typography.bodySmall,
                            color = NordicColors.TextSecondary
                        )
                    }
                }
                IconButton(onClick = onRefreshClients, enabled = !busy) {
                    Icon(Icons.Rounded.Refresh, contentDescription = "Refresh users", tint = NordicColors.TextSecondary)
                }
            }

            if (clients.isEmpty()) {
                Text(
                    text = "Tap Refresh to load paired phones from your gateway.",
                    style = MaterialTheme.typography.bodySmall,
                    color = NordicColors.TextMuted
                )
            } else {
                clients.forEachIndexed { idx, client ->
                    if (idx > 0) {
                        HorizontalDivider(color = NordicColors.BorderSubtle.copy(alpha = 0.5f))
                    }
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(vertical = 4.dp),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Row(
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                Text(
                                    text = client.name,
                                    style = MaterialTheme.typography.bodyMedium,
                                    fontWeight = FontWeight.Medium,
                                    color = NordicColors.TextPrimary
                                )
                                val isRoleAdmin = client.role == "admin"
                                Box(
                                    modifier = Modifier
                                        .clip(RoundedCornerShape(6.dp))
                                        .background(
                                            if (isRoleAdmin) NordicColors.TealPrimary.copy(alpha = 0.2f)
                                            else NordicColors.SurfaceElevated
                                        )
                                        .padding(horizontal = 6.dp, vertical = 2.dp)
                                ) {
                                    Text(
                                        text = if (isRoleAdmin) "ADMIN" else "MEMBER",
                                        style = MaterialTheme.typography.labelSmall,
                                        color = if (isRoleAdmin) NordicColors.TealBright else NordicColors.TextSecondary
                                    )
                                }
                                if (client.slot == selfSlot) {
                                    Text(
                                        text = "(this phone)",
                                        style = MaterialTheme.typography.labelSmall,
                                        color = NordicColors.StatusSafe
                                    )
                                }
                            }
                            Text(
                                text = "Slot #${client.slot}",
                                style = MaterialTheme.typography.labelSmall,
                                color = NordicColors.TextMuted
                            )
                        }
                        if (client.slot != selfSlot) {
                            IconButton(
                                onClick = { revokeTarget = client },
                                enabled = !busy
                            ) {
                                Icon(
                                    Icons.Rounded.DeleteOutline,
                                    contentDescription = "Remove ${client.name}",
                                    tint = NordicColors.StatusAlarm
                                )
                            }
                        }
                    }
                }
            }

            Button(
                onClick = { showInvitePrompt = true },
                enabled = !busy,
                modifier = Modifier.fillMaxWidth(),
                shape = RoundedCornerShape(12.dp),
                colors = ButtonDefaults.buttonColors(containerColor = NordicColors.TealPrimary)
            ) {
                Icon(Icons.Rounded.PersonAdd, contentDescription = null, modifier = Modifier.size(18.dp))
                Spacer(Modifier.size(8.dp))
                Text("Invite User (QR Code)")
            }
        }
    }

    if (showInvitePrompt) {
        var nameInput by remember { mutableStateOf("") }
        var grantAdmin by remember { mutableStateOf(false) }
        AlertDialog(
            onDismissRequest = { showInvitePrompt = false },
            containerColor = NordicColors.SurfaceCard,
            title = { Text("Invite New Phone", color = NordicColors.TextPrimary) },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    Text(
                        text = "The gateway will create a unique key and a 2-minute QR code to scan directly on the new phone.",
                        style = MaterialTheme.typography.bodySmall,
                        color = NordicColors.TextSecondary
                    )
                    OutlinedTextField(
                        value = nameInput,
                        onValueChange = { if (it.length <= 24) nameInput = it },
                        label = { Text("Name (e.g. Anna's Phone)") },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth()
                    )
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Checkbox(checked = grantAdmin, onCheckedChange = { grantAdmin = it })
                        Text(
                            text = "Grant Admin role (can invite/remove users)",
                            style = MaterialTheme.typography.bodySmall,
                            color = NordicColors.TextPrimary
                        )
                    }
                }
            },
            confirmButton = {
                Button(
                    onClick = {
                        showInvitePrompt = false
                        onInviteClient(nameInput.trim(), grantAdmin)
                    },
                    enabled = nameInput.trim().isNotEmpty()
                ) {
                    Text("Generate QR")
                }
            },
            dismissButton = {
                TextButton(onClick = { showInvitePrompt = false }) {
                    Text("Cancel")
                }
            }
        )
    }

    if (inviteQrJson != null) {
        val qrBitmap = remember(inviteQrJson) { generateQrBitmap(inviteQrJson, 512) }
        var secondsLeft by remember(inviteQrJson) { mutableIntStateOf(120) }
        LaunchedEffect(inviteQrJson) {
            while (secondsLeft > 0) {
                delay(1000L)
                secondsLeft--
            }
            onDismissInviteQr()
        }
        AlertDialog(
            onDismissRequest = onDismissInviteQr,
            containerColor = NordicColors.SurfaceCard,
            title = {
                Text(
                    "Scan on New Phone (Slot #$inviteSlot)",
                    color = NordicColors.TextPrimary
                )
            },
            text = {
                Column(
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                    modifier = Modifier.fillMaxWidth()
                ) {
                    if (qrBitmap != null) {
                        Box(
                            modifier = Modifier
                                .clip(RoundedCornerShape(12.dp))
                                .background(Color.White)
                                .padding(12.dp)
                        ) {
                            Image(
                                bitmap = qrBitmap.asImageBitmap(),
                                contentDescription = "Pairing QR code",
                                modifier = Modifier.size(220.dp)
                            )
                        }
                    }
                    Text(
                        text = "Role: ${inviteRole.uppercase()} • Expires in ${secondsLeft}s",
                        style = MaterialTheme.typography.labelMedium,
                        color = NordicColors.StatusAway
                    )
                    Text(
                        text = "Open OpenVerisure Alarm on the new phone → Setup → Scan QR Code. Keys never leave your devices.",
                        style = MaterialTheme.typography.bodySmall,
                        color = NordicColors.TextSecondary
                    )
                }
            },
            confirmButton = {
                OutlinedButton(onClick = onDismissInviteQr) {
                    Text("Done")
                }
            }
        )
    }

    revokeTarget?.let { target ->
        AlertDialog(
            onDismissRequest = { revokeTarget = null },
            containerColor = NordicColors.SurfaceCard,
            title = { Text("Remove ${target.name}?", color = NordicColors.TextPrimary) },
            text = {
                Text(
                    text = "Slot #${target.slot} will lose access immediately and your gateway will automatically rotate the shared encryption key for all remaining phones.",
                    style = MaterialTheme.typography.bodySmall,
                    color = NordicColors.TextSecondary
                )
            },
            confirmButton = {
                Button(
                    onClick = {
                        val s = target.slot
                        revokeTarget = null
                        onRevokeClient(s)
                    },
                    colors = ButtonDefaults.buttonColors(containerColor = NordicColors.StatusAlarm)
                ) {
                    Text("Remove & Rotate Key")
                }
            },
            dismissButton = {
                TextButton(onClick = { revokeTarget = null }) {
                    Text("Cancel")
                }
            }
        )
    }
}

/**
 * Admin-only Alarm Delays & Siren Duration card in the Setup tab.
 */
@Composable
fun AlarmTimersCard(
    exitDelaySec: Int,
    entryDelaySec: Int,
    sirenDurationSec: Int,
    busy: Boolean,
    onSaveTimers: (exitSec: Int, entrySec: Int, sirenSec: Int) -> Unit
) {
    var exitVal by remember(exitDelaySec) { mutableFloatStateOf(exitDelaySec.toFloat()) }
    var entryVal by remember(entryDelaySec) { mutableFloatStateOf(entryDelaySec.toFloat()) }
    var sirenVal by remember(sirenDurationSec) { mutableFloatStateOf(sirenDurationSec.toFloat()) }

    val sliderColors = SliderDefaults.colors(
        thumbColor = NordicColors.TealBright,
        activeTrackColor = NordicColors.TealPrimary,
        inactiveTrackColor = NordicColors.SurfaceElevated
    )

    Surface(
        modifier = Modifier
            .fillMaxWidth()
            .border(1.dp, NordicColors.BorderSubtle, RoundedCornerShape(16.dp)),
        shape = RoundedCornerShape(16.dp),
        color = NordicColors.SurfaceCard
    ) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            Row(
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Icon(Icons.Rounded.Timer, contentDescription = null, tint = NordicColors.TealPrimary)
                Column {
                    Text(
                        text = "Alarm Delays & Siren",
                        style = MaterialTheme.typography.titleMedium,
                        fontWeight = FontWeight.SemiBold,
                        color = NordicColors.TextPrimary
                    )
                    Text(
                        text = "Set Exit Delay to 0s for instant Arm Away",
                        style = MaterialTheme.typography.bodySmall,
                        color = NordicColors.TextSecondary
                    )
                }
            }

            val exitInt = (exitVal / 5f).toInt() * 5
            Text(
                text = if (exitInt == 0) "Exit Delay: 0s (Instant)" else "Exit Delay: ${exitInt}s",
                style = MaterialTheme.typography.bodyMedium,
                color = NordicColors.TextPrimary
            )
            Slider(
                value = exitVal,
                onValueChange = { exitVal = it },
                valueRange = 0f..180f,
                colors = sliderColors
            )

            val entryInt = (entryVal / 5f).toInt() * 5
            Text(
                text = if (entryInt == 0) "Entry Delay: 0s (Instant)" else "Entry Delay: ${entryInt}s",
                style = MaterialTheme.typography.bodyMedium,
                color = NordicColors.TextPrimary
            )
            Slider(
                value = entryVal,
                onValueChange = { entryVal = it },
                valueRange = 0f..180f,
                colors = sliderColors
            )

            val sirenInt = ((sirenVal / 10f).toInt() * 10).coerceIn(10, 180)
            Text(
                text = "Siren Duration: ${sirenInt}s",
                style = MaterialTheme.typography.bodyMedium,
                color = NordicColors.TextPrimary
            )
            Slider(
                value = sirenVal,
                onValueChange = { sirenVal = it },
                valueRange = 10f..180f,
                colors = sliderColors
            )

            Button(
                onClick = { onSaveTimers(exitInt, entryInt, sirenInt) },
                enabled = !busy,
                modifier = Modifier.fillMaxWidth(),
                shape = RoundedCornerShape(12.dp),
                colors = ButtonDefaults.buttonColors(containerColor = NordicColors.TealPrimary)
            ) {
                Text("Save Alarm Timers")
            }
        }
    }
}
