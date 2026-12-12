package com.openverisure.alarm.ui.components

import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Backspace
import androidx.compose.material.icons.filled.Check
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.openverisure.alarm.ui.theme.NordicColors

/**
 * OpenVerisure "Open Shield + RF Waves" brand mark drawn in Compose Canvas,
 * with an optional animated pulsing halo during delays and active alarms.
 */
@Composable
fun OpenShieldEmblem(
    accentColor: Color,
    pulsing: Boolean,
    size: Dp = 96.dp,
    modifier: Modifier = Modifier
) {
    val infinite = rememberInfiniteTransition(label = "shield_pulse")
    val pulseScale by infinite.animateFloat(
        initialValue = 0.88f,
        targetValue = 1.12f,
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = 1100, easing = FastOutSlowInEasing),
            repeatMode = RepeatMode.Reverse
        ),
        label = "pulse_scale"
    )
    val pulseAlpha by infinite.animateFloat(
        initialValue = 0.36f,
        targetValue = 0.08f,
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = 1100, easing = FastOutSlowInEasing),
            repeatMode = RepeatMode.Reverse
        ),
        label = "pulse_alpha"
    )

    Box(modifier = modifier.size(size), contentAlignment = Alignment.Center) {
        Canvas(modifier = Modifier.size(size)) {
            val w = this.size.width
            val h = this.size.height
            val cx = w / 2f
            val cy = h / 2f
            val baseR = w * 0.44f

            // Ambient radial halo
            drawCircle(
                color = accentColor.copy(alpha = if (pulsing) pulseAlpha else 0.14f),
                radius = baseR * (if (pulsing) pulseScale else 1.0f),
                center = Offset(cx, cy)
            )
            drawCircle(
                color = accentColor.copy(alpha = 0.22f),
                radius = baseR * 0.86f,
                center = Offset(cx, cy),
                style = Stroke(width = w * 0.015f)
            )

            // Scale factor relative to 108dp icon coordinates
            val s = w / 108f

            // Open-bottom shield
            val shield = Path().apply {
                moveTo(43f * s, 81f * s)
                cubicTo(33f * s, 75f * s, 26f * s, 65f * s, 26f * s, 52f * s)
                lineTo(26f * s, 35f * s)
                lineTo(54f * s, 25f * s)
                lineTo(82f * s, 35f * s)
                lineTo(82f * s, 52f * s)
                cubicTo(82f * s, 65f * s, 75f * s, 75f * s, 65f * s, 81f * s)
            }
            drawPath(
                path = shield,
                color = accentColor,
                style = Stroke(width = 4.6f * s, cap = StrokeCap.Round, join = StrokeJoin.Round)
            )

            // RF wave arcs
            drawArc(
                color = accentColor.copy(alpha = 0.85f),
                startAngle = -138f,
                sweepAngle = 96f,
                useCenter = false,
                topLeft = Offset(37f * s, 35f * s),
                size = Size(34f * s, 22f * s),
                style = Stroke(width = 2.8f * s, cap = StrokeCap.Round)
            )
            drawArc(
                color = accentColor.copy(alpha = 0.65f),
                startAngle = -135f,
                sweepAngle = 90f,
                useCenter = false,
                topLeft = Offset(43f * s, 41f * s),
                size = Size(22f * s, 14f * s),
                style = Stroke(width = 2.6f * s, cap = StrokeCap.Round)
            )

            // Minimalist house inside shield
            val house = Path().apply {
                moveTo(41f * s, 59f * s)
                lineTo(54f * s, 49f * s)
                lineTo(67f * s, 59f * s)
                moveTo(44.5f * s, 56.5f * s)
                lineTo(44.5f * s, 70f * s)
                lineTo(63.5f * s, 70f * s)
                lineTo(63.5f * s, 56.5f * s)
            }
            drawPath(
                path = house,
                color = NordicColors.TextPrimary,
                style = Stroke(width = 3.5f * s, cap = StrokeCap.Round, join = StrokeJoin.Round)
            )

            // Center core dot
            drawCircle(
                color = accentColor,
                radius = 2.8f * s,
                center = Offset(54f * s, 62f * s)
            )
        }
    }
}

@Composable
fun StatusPill(
    label: String,
    dotColor: Color,
    modifier: Modifier = Modifier
) {
    Surface(
        modifier = modifier,
        shape = RoundedCornerShape(50),
        color = NordicColors.SurfaceCard,
        border = BorderStroke(1.dp, NordicColors.BorderSubtle)
    ) {
        Row(
            modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(
                modifier = Modifier
                    .size(7.dp)
                    .clip(CircleShape)
                    .background(dotColor)
            )
            Spacer(Modifier.width(6.dp))
            Text(
                text = label,
                style = MaterialTheme.typography.labelSmall,
                color = NordicColors.TextSecondary,
                fontWeight = FontWeight.Medium
            )
        }
    }
}

/**
 * Tactile 0–9 numeric PIN keypad presented in a dark Material 3 ModalBottomSheet.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun PinPadBottomSheet(
    title: String,
    subtitle: String,
    onSubmit: (String) -> Unit,
    onDismiss: () -> Unit
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    var pin by remember { mutableStateOf("") }

    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = sheetState,
        containerColor = NordicColors.SurfaceCard,
        contentColor = NordicColors.TextPrimary
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 24.dp)
                .padding(bottom = 32.dp),
            horizontalAlignment = Alignment.CenterHorizontally
        ) {
            Text(title, style = MaterialTheme.typography.titleLarge, fontWeight = FontWeight.Bold)
            Spacer(Modifier.height(4.dp))
            Text(
                subtitle,
                style = MaterialTheme.typography.bodySmall,
                color = NordicColors.TextMuted
            )
            Spacer(Modifier.height(20.dp))

            // PIN dot indicators (4 to 8 digits)
            val dotsCount = maxOf(4, pin.length)
            Row(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                for (i in 0 until dotsCount) {
                    val filled = i < pin.length
                    Box(
                        modifier = Modifier
                            .size(14.dp)
                            .clip(CircleShape)
                            .background(if (filled) NordicColors.TealBright else Color.Transparent)
                            .border(
                                width = 1.5.dp,
                                color = if (filled) NordicColors.TealBright else NordicColors.BorderSubtle,
                                shape = CircleShape
                            )
                    )
                }
            }

            Spacer(Modifier.height(24.dp))

            val rows = listOf(
                listOf("1", "2", "3"),
                listOf("4", "5", "6"),
                listOf("7", "8", "9")
            )
            Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                rows.forEach { row ->
                    Row(horizontalArrangement = Arrangement.spacedBy(20.dp)) {
                        row.forEach { digit ->
                            PinKeyButton(label = digit) {
                                if (pin.length < 8) pin += digit
                            }
                        }
                    }
                }
                // Bottom row: Backspace, 0, Confirm
                Row(horizontalArrangement = Arrangement.spacedBy(20.dp)) {
                    PinIconButton(
                        enabled = pin.isNotEmpty(),
                        containerColor = NordicColors.SurfaceElevated,
                        onClick = { if (pin.isNotEmpty()) pin = pin.dropLast(1) }
                    ) {
                        Icon(
                            Icons.AutoMirrored.Filled.Backspace,
                            contentDescription = "Backspace",
                            tint = NordicColors.TextSecondary
                        )
                    }

                    PinKeyButton(label = "0") {
                        if (pin.length < 8) pin += "0"
                    }

                    PinIconButton(
                        enabled = true,
                        containerColor = NordicColors.TealPrimary,
                        onClick = {
                            val submitted = pin
                            pin = ""
                            onSubmit(submitted)
                        }
                    ) {
                        Icon(
                            Icons.Default.Check,
                            contentDescription = "Confirm",
                            tint = NordicColors.MidnightBg
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun PinKeyButton(label: String, onClick: () -> Unit) {
    Box(
        modifier = Modifier
            .size(72.dp)
            .clip(CircleShape)
            .background(NordicColors.SurfaceElevated)
            .border(1.dp, NordicColors.BorderSubtle, CircleShape)
            .clickable(onClick = onClick),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            fontSize = 26.sp,
            fontWeight = FontWeight.SemiBold,
            color = NordicColors.TextPrimary
        )
    }
}

@Composable
private fun PinIconButton(
    enabled: Boolean,
    containerColor: Color,
    onClick: () -> Unit,
    content: @Composable () -> Unit
) {
    Box(
        modifier = Modifier
            .size(72.dp)
            .clip(CircleShape)
            .background(if (enabled) containerColor else containerColor.copy(alpha = 0.4f))
            .clickable(enabled = enabled, onClick = onClick),
        contentAlignment = Alignment.Center
    ) {
        content()
    }
}
