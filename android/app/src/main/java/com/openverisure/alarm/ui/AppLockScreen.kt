package com.openverisure.alarm.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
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
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Backspace
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Fingerprint
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.openverisure.alarm.ui.components.OpenShieldEmblem
import com.openverisure.alarm.ui.theme.NordicColors

/**
 * Full-screen Nordic Shield app lock overlay supporting BiometricPrompt and/or 4–8 digit App PIN.
 */
@Composable
fun AppLockScreen(
    hasPin: Boolean,
    biometricEnabled: Boolean,
    errorMessage: String?,
    onRequestBiometric: () -> Unit,
    onSubmitPin: (String) -> Unit
) {
    var pin by remember { mutableStateOf("") }

    LaunchedEffect(biometricEnabled) {
        if (biometricEnabled) {
            onRequestBiometric()
        }
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(NordicColors.MidnightBg)
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 24.dp, vertical = 32.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center
    ) {
        OpenShieldEmblem(
            accentColor = NordicColors.TealBright,
            pulsing = false,
            size = 96.dp
        )
        Spacer(Modifier.height(16.dp))
        Text(
            "OpenVerisure Locked",
            style = MaterialTheme.typography.headlineSmall,
            fontWeight = FontWeight.Bold,
            color = NordicColors.TextPrimary
        )
        Spacer(Modifier.height(4.dp))
        Text(
            text = when {
                biometricEnabled && hasPin -> "Unlock with biometrics or your App PIN"
                biometricEnabled -> "Unlock with biometrics or device screen lock"
                else -> "Enter your App PIN to continue"
            },
            style = MaterialTheme.typography.bodySmall,
            color = NordicColors.TextMuted,
            textAlign = TextAlign.Center
        )

        if (!errorMessage.isNullOrEmpty()) {
            Spacer(Modifier.height(12.dp))
            Text(
                text = errorMessage,
                color = Color(0xFFFCA5A5),
                style = MaterialTheme.typography.bodyMedium,
                textAlign = TextAlign.Center
            )
        }

        if (biometricEnabled) {
            Spacer(Modifier.height(20.dp))
            Button(
                onClick = onRequestBiometric,
                shape = RoundedCornerShape(16.dp),
                colors = ButtonDefaults.buttonColors(
                    containerColor = NordicColors.TealPrimary,
                    contentColor = NordicColors.MidnightBg
                ),
                modifier = Modifier
                    .fillMaxWidth()
                    .height(54.dp)
            ) {
                Icon(Icons.Default.Fingerprint, contentDescription = null)
                Spacer(Modifier.width(10.dp))
                Text("Unlock with Biometrics", fontWeight = FontWeight.Bold)
            }
        }

        if (hasPin) {
            Spacer(Modifier.height(24.dp))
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

            Spacer(Modifier.height(22.dp))
            val rows = listOf(
                listOf("1", "2", "3"),
                listOf("4", "5", "6"),
                listOf("7", "8", "9")
            )
            Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                rows.forEach { row ->
                    Row(horizontalArrangement = Arrangement.spacedBy(20.dp)) {
                        row.forEach { digit ->
                            LockKeyButton(label = digit) {
                                if (pin.length < 8) pin += digit
                            }
                        }
                    }
                }
                Row(horizontalArrangement = Arrangement.spacedBy(20.dp)) {
                    LockIconButton(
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
                    LockKeyButton(label = "0") {
                        if (pin.length < 8) pin += "0"
                    }
                    LockIconButton(
                        enabled = pin.length >= 4,
                        containerColor = NordicColors.TealPrimary,
                        onClick = {
                            val candidate = pin
                            pin = ""
                            onSubmitPin(candidate)
                        }
                    ) {
                        Icon(
                            Icons.Default.Check,
                            contentDescription = "Unlock",
                            tint = NordicColors.MidnightBg
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun LockKeyButton(label: String, onClick: () -> Unit) {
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
private fun LockIconButton(
    enabled: Boolean,
    containerColor: Color,
    onClick: () -> Unit,
    content: @Composable () -> Unit
) {
    Box(
        modifier = Modifier
            .size(72.dp)
            .clip(CircleShape)
            .background(if (enabled) containerColor else containerColor.copy(alpha = 0.35f))
            .clickable(enabled = enabled, onClick = onClick),
        contentAlignment = Alignment.Center
    ) {
        content()
    }
}
