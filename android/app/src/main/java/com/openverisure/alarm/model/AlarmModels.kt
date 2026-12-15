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

data class PairedClientItem(
    val slot: Int,
    val name: String,
    val role: String
)

data class AlarmSnapshot(
    val state: String,
    val mode: String,
    val remainingSec: Int,
    val triggerKind: String,
    val triggerDevice: String,
    val changedBy: String,
    val sirenActive: Boolean,
    val selfRole: String = "member",
    val exitDelaySec: Int = 30,
    val entryDelaySec: Int = 20,
    val sirenDurationSec: Int = 180,
    val events: List<AlarmEventItem>,
    val devices: List<SensorDeviceItem>
)

object AlarmModels {

    /**
     * AOSP `org.json.JSONObject.optString(key, fallback)` returns the literal string `"null"`
     * when the JSON value is explicit `null`. Always check `isNull(key)` first.
     */
    fun JSONObject.optNonNullString(key: String, fallback: String = ""): String {
        if (!has(key) || isNull(key)) return fallback
        val v = optString(key, fallback)
        return if (v.isEmpty()) fallback else v
    }

    /**
     * Parses a gateway `/api/alarm` or E2E `get_status` JSON response into a typed snapshot.
     */
    fun parseSnapshot(root: JSONObject): AlarmSnapshot {
        val status = root.optJSONObject("status") ?: root
        val config = root.optJSONObject("config")

        val state = status.optNonNullString("state", "disarmed").lowercase()
        val mode = config?.optNonNullString("mode", status.optNonNullString("mode", "gateway"))
            ?: status.optNonNullString("mode", "gateway")
        val remainingSec = status.optInt("remaining_sec", 0).coerceAtLeast(0)
        val triggerKind = status.optNonNullString("trigger_kind", "none")
        val triggerDevice = status.optNonNullString("trigger_device", "")
        val changedBy = status.optNonNullString("changed_by", "")
        val sirenActive = status.optBoolean("siren_active", false)

        val events = mutableListOf<AlarmEventItem>()
        val eventsArr = root.optJSONArray("events")
        if (eventsArr != null) {
            for (i in 0 until eventsArr.length()) {
                val e = eventsArr.optJSONObject(i) ?: continue
                val img = e.optNonNullString("image_id", "").ifEmpty { null }
                events.add(
                    AlarmEventItem(
                        seq = e.optLong("seq", i.toLong()),
                        uptimeSec = e.optLong("uptime_sec", 0L),
                        type = e.optNonNullString("type", "unknown"),
                        deviceId = e.optNonNullString("device_id", ""),
                        detail = e.optNonNullString("detail", ""),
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
                val id = z.optNonNullString("id", "")
                if (id.isEmpty()) continue
                val explicitKind = z.optNonNullString("type", "").ifEmpty { z.optNonNullString("kind", "") }
                val kind = inferKind(id, explicitKind)
                val zone = z.optNonNullString("effective_zone", "")
                    .ifEmpty { z.optNonNullString("zone", "perimeter") }
                devices.add(
                    SensorDeviceItem(
                        id = id,
                        name = z.optNonNullString("name", id),
                        zone = zone,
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
            selfRole = root.optNonNullString("self_role", "member").lowercase(),
            exitDelaySec = config?.optInt("exit_delay", 30)?.coerceIn(0, 180) ?: 30,
            entryDelaySec = config?.optInt("entry_delay", 20)?.coerceIn(0, 180) ?: 20,
            sirenDurationSec = config?.optInt("siren_duration", 180)?.coerceIn(10, 180) ?: 180,
            events = events,
            devices = devices
        )
    }

    fun parseClientsList(root: JSONObject): List<PairedClientItem> {
        val arr = root.optJSONArray("clients") ?: return emptyList()
        val out = mutableListOf<PairedClientItem>()
        for (i in 0 until arr.length()) {
            val obj = arr.optJSONObject(i) ?: continue
            val slot = obj.optInt("slot", 0)
            if (slot !in 1..8) continue
            out.add(
                PairedClientItem(
                    slot = slot,
                    name = obj.optNonNullString("name", "Phone #$slot"),
                    role = obj.optNonNullString("role", "member").lowercase()
                )
            )
        }
        return out
    }

    fun inferKind(deviceId: String, explicitKind: String): String {
        if (explicitKind.isNotEmpty()) return explicitKind.lowercase()
        return when {
            deviceId.startsWith("2NCE", ignoreCase = true) -> "camera"
            deviceId.startsWith("2S5F", ignoreCase = true) -> "siren"
            deviceId.startsWith("3E", ignoreCase = true) -> "smoke"
            deviceId.startsWith("2F48", ignoreCase = true) -> "keypad"
            else -> "door"
        }
    }
}
