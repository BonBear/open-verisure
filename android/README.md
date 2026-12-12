# OpenVerisure Native Android App (Kotlin + Jetpack Compose)

Native Android client for the OpenVerisure standalone gateway (`868Receiver` + `cloud/worker/`).

## Highlights

- **Zero-Knowledge E2E Encryption (`crypto/E2eCrypto.kt`):** AES-256-GCM using `javax.crypto`
  matching `868Receiver/src/e2e_crypto.cpp` (mbedTLS) and `cloud/worker/` byte-for-byte, with
  per-slot `clientKey`, `groupKey`, and monotonic anti-replay counters stored in
  `EncryptedSharedPreferences` (Android Keystore).
- **Breakthrough Alarm Notifications (`alarm/`):**
  - High-priority `data`-only FCM receiver (`AlarmFirebaseMessagingService`) wakes the app out
    of Doze mode and decrypts the alarm payload locally.
  - `AlarmForegroundService` loops alarm audio on **`AudioAttributes.USAGE_ALARM`** (audible even
    when the phone is set to silent/vibrate) with pulsing vibration and `FullScreenIntent`.
  - `AlarmFullScreenActivity` wakes the lock screen with immediate **Silence Phone** and **Open
    Alarm Panel / Disarm** buttons.
  - Built-in **Alerts** tab (`OnboardingPermissionsScreen`) guides the user through granting
    `POST_NOTIFICATIONS`, `USE_FULL_SCREEN_INTENT`, `Bypass Do Not Disturb`, and `Ignore Battery
    Optimizations`, plus a **Test Breakthrough Alarm Sound** button.
- **Local LAN Discovery (`network/LocalLanDiscovery.kt`):** Discovers `verisure-gateway.local`
  via Android NSD (mDNS).

## Building & Firebase Setup

1. Open `android/` in **Android Studio** (or build via Gradle with JDK 17+ and Android SDK 35).
2. *(Optional for push notifications)* Place your Firebase `google-services.json` in
   `android/app/google-services.json` (git-ignored — never commit it!). The Gradle build applies
   the `google-services` plugin automatically only when that file is present, so unit tests and
   local debug builds work without Firebase credentials.
3. Run JVM unit tests (verifies the shared AES-256-GCM golden vector without an emulator):
   ```bash
   ./gradlew testDebugUnitTest
   ```
4. Build a sideloadable APK:
   ```bash
   ./gradlew assembleDebug
   ```
