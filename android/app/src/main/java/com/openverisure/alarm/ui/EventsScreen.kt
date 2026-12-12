package com.openverisure.alarm.ui

import android.graphics.Bitmap
import androidx.compose.foundation.Image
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
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.openverisure.alarm.model.AlarmEventItem

@Composable
fun EventsScreen(
    events: List<AlarmEventItem>,
    decryptedImages: Map<String, Bitmap>,
    busy: Boolean,
    error: String?,
    onRefresh: () -> Unit,
    onLoadImage: (String) -> Unit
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
                "Event Timeline",
                style = MaterialTheme.typography.headlineSmall,
                fontWeight = FontWeight.Bold
            )
            OutlinedButton(onClick = onRefresh, enabled = !busy) {
                Text("Refresh")
            }
        }

        error?.let {
            Text(it, color = Color(0xFFF87171), style = MaterialTheme.typography.bodyMedium)
        }

        if (events.isEmpty()) {
            Text(
                "No alarm events loaded yet. Tap Refresh once paired with your gateway.",
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant
            )
        } else {
            LazyColumn(
                modifier = Modifier.fillMaxSize(),
                verticalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                itemsIndexed(events, key = { idx, ev -> "${idx}_${ev.seq}" }) { _, ev ->
                    EventCard(
                        event = ev,
                        bitmap = ev.imageId?.let { decryptedImages[it] },
                        busy = busy,
                        onLoadImage = onLoadImage
                    )
                }
            }
        }
    }
}

@Composable
private fun EventCard(
    event: AlarmEventItem,
    bitmap: Bitmap?,
    busy: Boolean,
    onLoadImage: (String) -> Unit
) {
    val badgeColor = when (event.type.lowercase()) {
        "triggered", "fire" -> Color(0xFFEF4444)
        "pending", "arming" -> Color(0xFF38BDF8)
        "armed_away", "armed_home" -> Color(0xFFF59E0B)
        "disarmed" -> Color(0xFF22C55E)
        else -> Color(0xFF94A3B8)
    }

    Card(modifier = Modifier.fillMaxWidth()) {
        Column(modifier = Modifier.padding(14.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Text(
                    text = event.type.uppercase(),
                    color = badgeColor,
                    fontWeight = FontWeight.Bold
                )
                Text(
                    text = "#${event.seq}",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant
                )
            }
            if (event.detail.isNotEmpty() || event.deviceId.isNotEmpty()) {
                Spacer(Modifier.height(4.dp))
                Text(
                    text = listOf(event.detail, event.deviceId).filter { it.isNotEmpty() }.joinToString(" · "),
                    style = MaterialTheme.typography.bodyMedium
                )
            }
            event.imageId?.let { imgId ->
                Spacer(Modifier.height(8.dp))
                if (bitmap != null) {
                    Image(
                        bitmap = bitmap.asImageBitmap(),
                        contentDescription = "Decrypted camera snapshot",
                        contentScale = ContentScale.Fit,
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(200.dp)
                            .clipToBounds()
                    )
                } else {
                    OutlinedButton(onClick = { onLoadImage(imgId) }, enabled = !busy) {
                        Text("Decrypt & View Camera Picture")
                    }
                }
            }
        }
    }
}
