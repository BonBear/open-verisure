package com.openverisure.alarm.model

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class AlarmModelsTest {

    @Test
    fun parseSnapshotParsesStatusEventsAndDevices() {
        val raw = """
            {
              "status": {
                "state": "triggered",
                "remaining_sec": 0,
                "trigger_kind": "intrusion",
                "trigger_device": "2JHL2KMX",
                "changed_by": "Front Door",
                "siren_active": true
              },
              "config": { "mode": "gateway" },
              "zones": [
                { "id": "2JHL2KMX", "name": "Front Door", "effective_zone": "entry", "open": true, "battery_pct": 94, "rssi": -52 },
                { "id": "2NCEKS3T", "name": "Hallway Cam", "effective_zone": "interior", "battery_pct": 88, "rssi": -58 },
                { "id": "2S5F554X", "name": "Hallway Siren", "effective_zone": "disabled" }
              ],
              "events": [
                { "seq": 12, "uptime_sec": 3600, "type": "triggered", "device_id": "2JHL2KMX", "detail": "Front Door", "image_id": "cam_2NCE_0012" },
                { "seq": 11, "uptime_sec": 3580, "type": "armed_away", "device_id": "", "detail": "Alice" }
              ]
            }
        """.trimIndent()

        val snap = AlarmModels.parseSnapshot(JSONObject(raw))
        assertEquals("triggered", snap.state)
        assertEquals("gateway", snap.mode)
        assertEquals("intrusion", snap.triggerKind)
        assertTrue(snap.sirenActive)
        assertEquals(2, snap.events.size)
        assertEquals("cam_2NCE_0012", snap.events[0].imageId)
        assertNull(snap.events[1].imageId)

        assertEquals(3, snap.devices.size)
        assertEquals("door", snap.devices[0].kind)
        assertTrue(snap.devices[0].active)
        assertEquals(94, snap.devices[0].batteryPct)
        assertEquals("camera", snap.devices[1].kind)
        assertEquals("siren", snap.devices[2].kind)
        assertFalse(snap.devices[2].active)
    }

    @Test
    fun parseSnapshotHandlesEmptyJsonSafely() {
        val snap = AlarmModels.parseSnapshot(JSONObject("{}"))
        assertEquals("disarmed", snap.state)
        assertEquals("gateway", snap.mode)
        assertEquals(0, snap.events.size)
        assertEquals(0, snap.devices.size)
    }
}
