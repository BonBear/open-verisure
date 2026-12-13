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
                { "id": "2JHL2KMX", "name": "Front Door", "type": "door", "effective_zone": "entry", "open": true, "battery_pct": 94, "rssi": -52 },
                { "id": "2NCEKS3T", "name": "Hallway Cam", "type": "CAMERA", "effective_zone": "", "zone": "interior", "battery_pct": 88, "rssi": -58 },
                { "id": "2S5F554X", "name": null, "effective_zone": null, "zone": "disabled" }
              ],
              "events": [
                { "seq": 12, "uptime_sec": 3600, "type": "triggered", "device_id": "2JHL2KMX", "detail": "Front Door", "image_id": "cam_2NCE_0012" },
                { "seq": 11, "uptime_sec": 3580, "type": "armed_away", "device_id": "", "detail": "Alice", "image_id": null }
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
        assertEquals("interior", snap.devices[1].zone)
        assertEquals("2S5F554X", snap.devices[2].name)
        assertEquals("siren", snap.devices[2].kind)
        assertEquals("disabled", snap.devices[2].zone)
        assertFalse(snap.devices[2].active)
    }

    @Test
    fun parseSnapshotHandlesEmptyJsonAndNullFieldsSafely() {
        val raw = """{"status":{"state":null},"zones":[{"id":"DEV00001","name":null,"effective_zone":null}]}"""
        val snap = AlarmModels.parseSnapshot(JSONObject(raw))
        assertEquals("disarmed", snap.state)
        assertEquals("gateway", snap.mode)
        assertEquals(1, snap.devices.size)
        assertEquals("DEV00001", snap.devices[0].name)
        assertEquals("perimeter", snap.devices[0].zone)
        assertEquals("member", snap.selfRole)
    }

    @Test
    fun parseClientsListAndSelfRole() {
        val snap = AlarmModels.parseSnapshot(JSONObject("""{"self_role":"ADMIN","status":{"state":"armed_home"}}"""))
        assertEquals("admin", snap.selfRole)

        val clientsJson = JSONObject(
            """
            {
              "ok": true,
              "clients": [
                {"slot": 1, "name": "Bjorn", "role": "ADMIN"},
                {"slot": 2, "name": "Anna", "role": "member"},
                {"slot": 0, "name": "InvalidLow", "role": "member"},
                {"slot": 9, "name": "InvalidHigh", "role": "admin"}
              ]
            }
            """.trimIndent()
        )
        val clients = AlarmModels.parseClientsList(clientsJson)
        assertEquals(2, clients.size)
        assertEquals(1, clients[0].slot)
        assertEquals("Bjorn", clients[0].name)
        assertEquals("admin", clients[0].role)
        assertEquals(2, clients[1].slot)
        assertEquals("member", clients[1].role)
    }
}
