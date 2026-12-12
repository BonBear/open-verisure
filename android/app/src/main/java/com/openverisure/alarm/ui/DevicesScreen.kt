package com.openverisure.alarm.ui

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
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Campaign
import androidx.compose.material.icons.filled.Dialpad
import androidx.compose.material.icons.filled.DoorFront
import androidx.compose.material.icons.filled.LocalFireDepartment
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Videocam
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.openverisure.alarm.model.SensorDeviceItem
import com.openverisure.alarm.ui.theme.NordicColors

@Composable
fun DevicesScreen(
    devices: List<SensorDeviceItem>,
    busy: Boolean,
    statusMessage: String,
    error: String?,
    onRefresh: () -> Unit,
    onTakePicture: (String) -> Unit,
    onChirpSiren: (String) -> Unit
) {
    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(
                "Devices & Zones",
                style = MaterialTheme.typography.titleLarge,
                fontWeight = FontWeight.Bold
            )
            IconButton(onClick = onRefresh, enabled = !busy) {
                Icon(Icons.Default.Refresh, contentDescription = "Refresh", tint = NordicColors.TealBright)
            }
        }

        if (statusMessage.isNotEmpty()) {
            Text(statusMessage, style = MaterialTheme.typography.bodySmall, color = NordicColors.TextMuted)
        }
        error?.let {
            Text(it, color = Color(0xFFFCA5A5), style = MaterialTheme.typography.bodyMedium)
        }

        if (devices.isEmpty()) {
            Surface(
                shape = RoundedCornerShape(16.dp),
                color = NordicColors.SurfaceCard,
                border = BorderStroke(1.dp, NordicColors.BorderSubtle),
                modifier = Modifier.fillMaxWidth()
            ) {
                Text(
                    "No sensors reported yet. Tap Refresh once paired with your gateway.",
                    style = MaterialTheme.typography.bodyMedium,
                    color = NordicColors.TextMuted,
                    modifier = Modifier.padding(18.dp)
                )
            }
        } else {
            LazyColumn(
                modifier = Modifier.fillMaxSize(),
                verticalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                itemsIndexed(devices, key = { idx, dev -> "${idx}_${dev.id}" }) { _, dev ->
                    DeviceCard(
                        device = dev,
                        busy = busy,
                        onTakePicture = onTakePicture,
                        onChirpSiren = onChirpSiren
                    )
                }
            }
        }
    }
}

@Composable
private fun DeviceCard(
    device: SensorDeviceItem,
    busy: Boolean,
    onTakePicture: (String) -> Unit,
    onChirpSiren: (String) -> Unit
) {
    val icon = when (device.kind) {
        "camera" -> Icons.Default.Videocam
        "siren" -> Icons.Default.Campaign
        "smoke" -> Icons.Default.LocalFireDepartment
        "keypad" -> Icons.Default.Dialpad
        else -> Icons.Default.DoorFront
    }
    val statusColor = if (device.active) NordicColors.StatusAlarm else NordicColors.StatusSafe

    Surface(
        modifier = Modifier.fillMaxWidth(),
        shape = RoundedCornerShape(16.dp),
        color = NordicColors.SurfaceCard,
        border = BorderStroke(
            1.dp,
            if (device.active) NordicColors.StatusAlarm.copy(alpha = 0.5f) else NordicColors.BorderSubtle
        )
    ) {
        Column(modifier = Modifier.padding(14.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Box(
                    modifier = Modifier
                        .size(40.dp)
                        .clip(RoundedCornerShape(12.dp))
                        .background(NordicColors.SurfaceElevated),
                    contentAlignment = Alignment.Center
                ) {
                    Icon(icon, contentDescription = null, tint = NordicColors.TealBright)
                }
                Spacer(Modifier.width(12.dp))
                Column(modifier = Modifier.weight(1f)) {
                    Text(device.name, fontWeight = FontWeight.Bold, color = NordicColors.TextPrimary)
                    Text(
                        "${device.id} · ${device.zone}",
                        style = MaterialTheme.typography.bodySmall,
                        color = NordicColors.TextMuted
                    )
                }
                Surface(
                    shape = RoundedCornerShape(50),
                    color = statusColor.copy(alpha = 0.16f)
                ) {
                    Text(
                        text = if (device.active) "ACTIVE" else "OK",
                        color = statusColor,
                        fontWeight = FontWeight.Bold,
                        style = MaterialTheme.typography.labelSmall,
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 4.dp)
                    )
                }
            }

            val meta = buildList {
                device.batteryPct?.let { add("Battery $it%") }
                device.rssiDbm?.let { add("$it dBm") }
            }.joinToString(" · ")
            if (meta.isNotEmpty()) {
                Spacer(Modifier.height(8.dp))
                Text(meta, style = MaterialTheme.typography.bodySmall, color = NordicColors.TextSecondary)
            }

            if (device.kind == "camera") {
                Spacer(Modifier.height(10.dp))
                OutlinedButton(
                    onClick = { onTakePicture(device.id) },
                    enabled = !busy,
                    shape = RoundedCornerShape(12.dp)
                ) { Text("Request Picture", color = NordicColors.TealBright) }
            } else if (device.kind == "siren") {
                Spacer(Modifier.height(10.dp))
                OutlinedButton(
                    onClick = { onChirpSiren(device.id) },
                    enabled = !busy,
                    shape = RoundedCornerShape(12.dp)
                ) { Text("Chirp Test", color = NordicColors.TealBright) }
            }
        }
    }
}
