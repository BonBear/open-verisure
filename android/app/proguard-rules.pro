# Keep OpenVerisure E2E / Firebase / OkHttp entrypoints intact in release APKs
-keep class com.openverisure.alarm.alarm.AlarmFirebaseMessagingService { *; }
-keep class com.openverisure.alarm.alarm.AlarmForegroundService { *; }
-keep class com.openverisure.alarm.alarm.AlarmFullScreenActivity { *; }
