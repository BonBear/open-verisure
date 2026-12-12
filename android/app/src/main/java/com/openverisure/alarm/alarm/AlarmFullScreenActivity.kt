package com.openverisure.alarm.alarm

import android.app.KeyguardManager
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.os.Build
import android.os.Bundle
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.OutlinedButton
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
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.openverisure.alarm.crypto.KeyStoreManager
import com.openverisure.alarm.network.CloudRelayClient
import com.openverisure.alarm.ui.MainActivity
import com.openverisure.alarm.ui.SafeBitmapDecoder
import com.openverisure.alarm.ui.components.OpenShieldEmblem
import com.openverisure.alarm.ui.theme.NordicColors
import com.openverisure.alarm.ui.theme.NordicShieldTheme
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * Lock-screen-breaking full-screen alert launched by `AlarmForegroundService` on critical alarms.
 * Handles `onNewIntent()` so follow-up pushes carrying a newly captured `image_id` update live.
 */
class AlarmFullScreenActivity : ComponentActivity() {

    private data class AlertArgs(
        val title: String,
        val message: String,
        val kind: String,
        val imageId: String?
    )

    private var alertArgs by mutableStateOf(AlertArgs("SECURITY ALARM", "Alarm triggered", "intrusion", null))

    private fun updateFromIntent(src: Intent?) {
        if (src == null) return
        alertArgs = AlertArgs(
            title = src.getStringExtra(AlarmForegroundService.EXTRA_TITLE) ?: "SECURITY ALARM",
            message = src.getStringExtra(AlarmForegroundService.EXTRA_MESSAGE) ?: "Alarm triggered",
            kind = src.getStringExtra(AlarmForegroundService.EXTRA_KIND) ?: "intrusion",
            imageId = src.getStringExtra(AlarmForegroundService.EXTRA_IMAGE_ID)
        )
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        updateFromIntent(intent)
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O_MR1) {
            setShowWhenLocked(true)
            setTurnScreenOn(true)
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        } else {
            @Suppress("DEPRECATION")
            window.addFlags(
                WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED or
                    WindowManager.LayoutParams.FLAG_TURN_SCREEN_ON or
                    WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
            )
        }

        updateFromIntent(intent)

        setContent {
            val current = alertArgs
            var snapshot by remember { mutableStateOf<Bitmap?>(null) }
            LaunchedEffect(current.imageId) {
                val imgId = current.imageId
                snapshot = if (!imgId.isNullOrEmpty()) {
                    withContext(Dispatchers.IO) {
                        val paired = KeyStoreManager.getInstance(applicationContext).loadPairing()
                        if (paired != null && paired.cloudUrl.isNotEmpty()) {
                            runCatching {
                                val bytes = CloudRelayClient(paired.cloudUrl)
                                    .fetchDecryptedImage(paired, imgId)
                                SafeBitmapDecoder.decodeBounded(bytes)
                            }.getOrNull()
                        } else null
                    }
                } else null
            }
            NordicShieldTheme {
                FullScreenAlertContent(
                    title = current.title,
                    message = current.message,
                    isFire = current.kind.equals("fire", ignoreCase = true),
                    snapshot = snapshot,
                    onSilencePhone = {
                        AlarmForegroundService.silence(this)
                        finish()
                    },
                    onOpenPanel = {
                        AlarmForegroundService.silence(this)
                        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                            val km = getSystemService(Context.KEYGUARD_SERVICE) as KeyguardManager
                            km.requestDismissKeyguard(this, null)
                        }
                        startActivity(
                            Intent(this, MainActivity::class.java).apply {
                                flags = Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP
                            }
                        )
                        finish()
                    }
                )
            }
        }
    }
}

@Composable
private fun FullScreenAlertContent(
    title: String,
    message: String,
    isFire: Boolean,
    snapshot: Bitmap?,
    onSilencePhone: () -> Unit,
    onOpenPanel: () -> Unit
) {
    val bgTop = if (isFire) Color(0xFF991B1B) else Color(0xFF7F1D1D)
    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(Brush.verticalGradient(listOf(bgTop, NordicColors.MidnightBg)))
            .verticalScroll(rememberScrollState())
            .padding(28.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center
    ) {
        OpenShieldEmblem(accentColor = NordicColors.StatusAlarm, pulsing = true, size = 104.dp)
        Spacer(Modifier.height(18.dp))
        Text(
            text = if (isFire) "FIRE ALARM" else title.uppercase(),
            color = Color.White,
            fontSize = 30.sp,
            fontWeight = FontWeight.Black,
            textAlign = TextAlign.Center
        )
        Spacer(Modifier.height(12.dp))
        Text(
            text = message,
            color = Color(0xFFFEE2E2),
            fontSize = 18.sp,
            textAlign = TextAlign.Center
        )
        if (snapshot != null) {
            Spacer(Modifier.height(20.dp))
            Image(
                bitmap = snapshot.asImageBitmap(),
                contentDescription = "Decrypted alarm camera picture",
                contentScale = ContentScale.Fit,
                modifier = Modifier
                    .fillMaxWidth()
                    .height(200.dp)
                    .clip(RoundedCornerShape(14.dp))
                    .clipToBounds()
            )
        }
        Spacer(Modifier.height(32.dp))
        Button(
            onClick = onSilencePhone,
            shape = RoundedCornerShape(16.dp),
            modifier = Modifier
                .fillMaxWidth()
                .height(60.dp),
            colors = ButtonDefaults.buttonColors(containerColor = Color.White, contentColor = bgTop)
        ) {
            Text("SILENCE PHONE", fontSize = 18.sp, fontWeight = FontWeight.Bold)
        }
        Spacer(Modifier.height(14.dp))
        OutlinedButton(
            onClick = onOpenPanel,
            shape = RoundedCornerShape(16.dp),
            modifier = Modifier
                .fillMaxWidth()
                .height(54.dp),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = Color.White)
        ) {
            Text("OPEN ALARM PANEL / DISARM", fontSize = 16.sp, fontWeight = FontWeight.SemiBold)
        }
    }
}
