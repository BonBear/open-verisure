package com.openverisure.alarm

import android.app.Application
import com.openverisure.alarm.alarm.AlarmNotificationChannels

class OpenVerisureApp : Application() {
    override fun onCreate() {
        super.onCreate()
        AlarmNotificationChannels.ensureCreated(this)
    }
}
