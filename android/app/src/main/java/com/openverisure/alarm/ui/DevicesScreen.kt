package com.openverisure.alarm.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material3.Card
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.openverisure.alarm.model.SensorDeviceItem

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
                style = MaterialTheme.typography.headlineSmall,
                fontWeight = FontWeight.Bold
            )
            OutlinedButton(onClick = onRefresh, enabled = !busy) {
                Text("Refresh")
            }
        }

        if (statusMessage.isNotEmpty()) {
            Text(statusMessage, style = MaterialTheme.typography.bodySmall)
        }
        error?.let {
            Text(it, color = Color(0xFFF87171), style = MaterialTheme.typography.bodyMedium)
        }

        if (devices.isEmpty()) {
            Text(
                "No sensors reported yet. Tap Refresh once paired with your gateway.",
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant
            )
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
    Card(modifier = Modifier.fillMaxWidth()) {
        Column(modifier = Modifier.padding(14.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(device.name, fontWeight = FontWeight.Bold)
                    Text(
                        "${device.id} · ${device.kind.uppercase()} · zone: ${device.zone}",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant
                    )
                }
                Text(
                    text = if (device.active) "ACTIVE" else "OK",
                    color = if (device.active) Color(0xFFEF4444) else Color(0xFF4ADE80),
                    fontWeight = FontWeight.Bold
                )
            }

            val meta = buildList {
                device.batteryPct?.let { add("Battery $it%") }
                device.rssiDbm?.let { add("$it dBm") }
            }.joinToString(" · ")
            if (meta.isNotEmpty()) {
                Spacer(Modifier.height(4.dp))
                Text(meta, style = MaterialTheme.typography.bodySmall)
            }

            if (device.kind == "camera") {
                Spacer(Modifier.height(8.dp))
                OutlinedButton(onClick = { onTakePicture(device.id) }, enabled = !busy) {
                    Text("Request Picture")
                }
            } else if (device.kind == "siren") {
                Spacer(Modifier.height(8.dp))
                OutlinedButton(onClick = { onChirpSiren(device.id) }, enabled = !busy) {
                    Text("Chirp Test")
                }
            }
        }
    }
}
