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
  - Built-in **Setup** tab (`OnboardingPermissionsScreen`) guides the user through granting
    `POST_NOTIFICATIONS`, `USE_FULL_SCREEN_INTENT`, `Bypass Do Not Disturb`, and `Ignore Battery
    Optimizations`, plus a **Test Breakthrough Alarm Sound** button.
- **4-Tab Material 3 Dark UI (`ui/`):**
  - **Alarm:** Arm Home / Arm Away / Disarm / Silence Siren with PIN input, countdown, and LAN status.
  - **Events:** Chronological event timeline with on-demand decryption and display of `MD_CAM` JPEGs (also displayed directly on `AlarmFullScreenActivity` when triggered).
  - **Devices:** Discovered sensors (`GW-MC-SHOCK`, `MD_CAM`, `GW-SI`, `GW-SD3`, `GW-SVK`) with battery %, RSSI, zone badge, and quick **Request Picture** / **Chirp Test** actions.
  - **Setup:** Guided critical-permission checklist (`POST_NOTIFICATIONS`, `USE_FULL_SCREEN_INTENT`, `Bypass DND`, `Ignore Battery Optimizations`), **Users & Paired Phones** (Admin-only: list paired phones, mobile-to-mobile QR invitations protected by `FLAG_SECURE`, and one-tap revocation with automatic `groupKey` rotation), **App Lock** (PIN + Biometric), **Alarm Sound & Volume**, **Test Breakthrough Alarm Sound**, and CameraX + ML Kit **QR Code Scanner** (with manual JSON paste fallback).
  - **Seamless `groupKey` Rekey:** When an Admin revokes a lost phone, the gateway seals the new `groupKey` individually with each remaining phone's `clientKey` (delivered silently via `e2e_rekey` FCM push or unicast reply) so family members never need to re-pair.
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
