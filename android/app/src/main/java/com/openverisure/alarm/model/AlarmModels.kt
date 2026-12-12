package com.openverisure.alarm.model

import org.json.JSONObject

data class AlarmEventItem(
    val seq: Long,
    val uptimeSec: Long,
    val type: String,
    val deviceId: String,
    val detail: String,
    val imageId: String? = null
)

data class SensorDeviceItem(
    val id: String,
    val name: String,
    val zone: String,
    val kind: String,
    val active: Boolean,
    val batteryPct: Int?,
    val rssiDbm: Int?
)

data class AlarmSnapshot(
    val state: String,
    val mode: String,
    val remainingSec: Int,
    val triggerKind: String,
    val triggerDevice: String,
    val changedBy: String,
    val sirenActive: Boolean,
    val events: List<AlarmEventItem>,
    val devices: List<SensorDeviceItem>
)

object AlarmModels {

    /**
     * Parses a gateway `/api/alarm` or E2E `get_status` JSON response into a typed snapshot.
     */
    fun parseSnapshot(root: JSONObject): AlarmSnapshot {
        val status = root.optJSONObject("status") ?: root
        val config = root.optJSONObject("config")

        val state = status.optString("state", "disarmed").lowercase()
        val mode = config?.optString("mode", status.optString("mode", "gateway"))
            ?: status.optString("mode", "gateway")
        val remainingSec = status.optInt("remaining_sec", 0).coerceAtLeast(0)
        val triggerKind = status.optString("trigger_kind", "none")
        val triggerDevice = status.optString("trigger_device", "")
        val changedBy = status.optString("changed_by", "")
        val sirenActive = status.optBoolean("siren_active", false)

        val events = mutableListOf<AlarmEventItem>()
        val eventsArr = root.optJSONArray("events")
        if (eventsArr != null) {
            for (i in 0 until eventsArr.length()) {
                val e = eventsArr.optJSONObject(i) ?: continue
                val img = e.optString("image_id", "").ifEmpty { null }
                events.add(
                    AlarmEventItem(
                        seq = e.optLong("seq", i.toLong()),
                        uptimeSec = e.optLong("uptime_sec", 0L),
                        type = e.optString("type", "unknown"),
                        deviceId = e.optString("device_id", ""),
                        detail = e.optString("detail", ""),
                        imageId = img
                    )
                )
            }
        }

        val devices = mutableListOf<SensorDeviceItem>()
        val zonesArr = root.optJSONArray("zones")
        if (zonesArr != null) {
            for (i in 0 until zonesArr.length()) {
                val z = zonesArr.optJSONObject(i) ?: continue
                val id = z.optString("id", "")
                if (id.isEmpty()) continue
                val kind = inferKind(id, z.optString("kind", ""))
                devices.add(
                    SensorDeviceItem(
                        id = id,
                        name = z.optString("name", "").ifEmpty { id },
                        zone = z.optString("effective_zone", z.optString("zone", "perimeter")),
                        kind = kind,
                        active = z.optBoolean("open", false) || z.optBoolean("smoke", false),
                        batteryPct = if (z.has("battery_pct") && !z.isNull("battery_pct")) {
                            z.optInt("battery_pct")
                        } else null,
                        rssiDbm = if (z.has("rssi") && !z.isNull("rssi")) {
                            z.optInt("rssi")
                        } else null
                    )
                )
            }
        }

        return AlarmSnapshot(
            state = state,
            mode = mode,
            remainingSec = remainingSec,
            triggerKind = triggerKind,
            triggerDevice = triggerDevice,
            changedBy = changedBy,
            sirenActive = sirenActive,
            events = events,
            devices = devices
        )
    }

    fun inferKind(deviceId: String, explicitKind: String): String {
        if (explicitKind.isNotEmpty()) return explicitKind
        return when {
            deviceId.startsWith("2NCE", ignoreCase = true) -> "camera"
            deviceId.startsWith("2S5F", ignoreCase = true) -> "siren"
            deviceId.startsWith("3E", ignoreCase = true) -> "smoke"
            deviceId.startsWith("2F48", ignoreCase = true) -> "keypad"
            else -> "door"
        }
    }
}
