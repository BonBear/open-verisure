package com.openverisure.alarm.ui

import android.graphics.Bitmap
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Image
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
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.PhotoCamera
import androidx.compose.material.icons.filled.Refresh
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
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.openverisure.alarm.model.AlarmEventItem
import com.openverisure.alarm.ui.theme.NordicColors
import com.openverisure.alarm.ui.theme.alarmAccentColor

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
                style = MaterialTheme.typography.titleLarge,
                fontWeight = FontWeight.Bold
            )
            IconButton(onClick = onRefresh, enabled = !busy) {
                Icon(Icons.Default.Refresh, contentDescription = "Refresh", tint = NordicColors.TealBright)
            }
        }

        error?.let {
            Text(it, color = Color(0xFFFCA5A5), style = MaterialTheme.typography.bodyMedium)
        }

        if (events.isEmpty()) {
            Surface(
                shape = RoundedCornerShape(16.dp),
                color = NordicColors.SurfaceCard,
                border = BorderStroke(1.dp, NordicColors.BorderSubtle),
                modifier = Modifier.fillMaxWidth()
            ) {
                Text(
                    "No alarm events loaded yet. Tap Refresh once paired with your gateway.",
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
    val badgeColor = alarmAccentColor(event.type)

    Surface(
        modifier = Modifier.fillMaxWidth(),
        shape = RoundedCornerShape(16.dp),
        color = NordicColors.SurfaceCard,
        border = BorderStroke(1.dp, NordicColors.BorderSubtle)
    ) {
        Column(modifier = Modifier.padding(14.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Box(
                        modifier = Modifier
                            .size(9.dp)
                            .clip(CircleShape)
                            .background(badgeColor)
                    )
                    Spacer(Modifier.width(8.dp))
                    Text(
                        text = event.type.uppercase(),
                        color = badgeColor,
                        fontWeight = FontWeight.Bold,
                        style = MaterialTheme.typography.titleSmall
                    )
                }
                Text(
                    text = "#${event.seq}",
                    style = MaterialTheme.typography.labelSmall,
                    color = NordicColors.TextMuted
                )
            }
            if (event.detail.isNotEmpty() || event.deviceId.isNotEmpty()) {
                Spacer(Modifier.height(6.dp))
                Text(
                    text = listOf(event.detail, event.deviceId).filter { it.isNotEmpty() }.joinToString(" · "),
                    style = MaterialTheme.typography.bodyMedium,
                    color = NordicColors.TextSecondary
                )
            }
            event.imageId?.let { imgId ->
                Spacer(Modifier.height(10.dp))
                if (bitmap != null) {
                    Image(
                        bitmap = bitmap.asImageBitmap(),
                        contentDescription = "Decrypted camera snapshot",
                        contentScale = ContentScale.Fit,
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(200.dp)
                            .clip(RoundedCornerShape(12.dp))
                            .clipToBounds()
                            .background(NordicColors.MidnightBg)
                    )
                } else {
                    OutlinedButton(
                        onClick = { onLoadImage(imgId) },
                        enabled = !busy,
                        shape = RoundedCornerShape(12.dp),
                        border = BorderStroke(1.dp, NordicColors.TealPrimary.copy(alpha = 0.5f))
                    ) {
                        Icon(
                            Icons.Default.PhotoCamera,
                            contentDescription = null,
                            tint = NordicColors.TealBright,
                            modifier = Modifier.size(16.dp)
                        )
                        Spacer(Modifier.width(8.dp))
                        Text("Decrypt & View Camera Picture", color = NordicColors.TealBright)
                    }
                }
            }
        }
    }
}
