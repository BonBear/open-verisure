# Home Assistant & MQTT Integration

This document details how the gateway integrates the Verisure Sub-1GHz door/window sensors, motion cameras, sirens (`GW-SI`), and smoke detectors (`GW-SD3`) into **Home Assistant** via MQTT Auto-Discovery, as well as the Gateway Web Dashboard's REST API.

---

## 📡 MQTT Topic Architecture

`verisure` is the default topic prefix (set in the gateway's web portal).

```mermaid
flowchart LR
    subgraph GW["Gateway"]
        PUB["Publishes"]
        SUB["Subscribes"]
    end
    PUB --> ST["verisure/status
LWT: online / offline"]
    PUB --> DS["verisure/{id}/state
JSON telemetry (door sensor and camera)"]
    PUB --> IM["verisure/{id}/image
JPEG picture (camera)"]
    PUB --> AS["verisure/alarm/state
alarm state sent to the cameras"]
    PUB --> GS["verisure/gateway/state
gateway diagnostics"]
    PUB --> DISC["homeassistant/{component}/verisure_{id}_{key}/config
auto-discovery (retained)"]
    AL["verisure/alarm/set
ON / OFF or alarm panel state"] --> SUB
    PS["verisure/{id}/picture/set
D1..D6, HOLD"] --> SUB
    SUB --> DL["Downlink: sent with the
camera's next poll"]
```

```text
verisure/
  status                     <-- LWT (birth "online", last will "offline")
  <deviceId>/
    state                    <-- JSON telemetry, published on each packet
    image                    <-- JPEG picture (camera only)
    picture/set              <-- picture command to a camera (D1..D6, HOLD)
    siren/set                <-- siren ON/OFF JSON command (siren only: state, duration, tone)
    siren/fast_wake/set      <-- siren CC1101 WOR fast-wake switch (siren only: ON / OFF)
    smoke/play/set           <-- smoke detector sound command (JSON or tone name/ID 1..14, optional language 0..15)
    smoke/stop               <-- smoke detector stop/mute command
    smoke/fast_wake/set      <-- smoke detector WOR fast-wake switch (ON / OFF)
    smoke/language/set       <-- smoke detector IC301 voice language (0..15 or name, persisted in NVS, default Swedish)
  alarm/
    set                      <-- legacy camera alarm on/off (honored in external mode only)
    state                    <-- current camera alarm state (ON / OFF, retained)
    panel/
      set                    <-- standalone alarm command (DISARM, ARM_HOME, ARM_AWAY, TRIGGER, or JSON with code)
      state                  <-- standalone alarm state (disarmed, arming, armed_home, armed_away, pending, triggered)
      attributes             <-- JSON attributes (mode, trigger_kind, trigger_device, changed_by, remaining_sec, siren_active, users_configured)
  gateway/
    state                    <-- gateway diagnostics
homeassistant/
  binary_sensor/verisure_<deviceId>_<key>/config   <-- contact, vibration, motion, button (tamper), smoke, chamber_fault, maintenance, test, playing, low_battery
  sensor/verisure_<deviceId>_<key>/config          <-- battery, voltage, rssi, temperature, humidity
  camera/verisure_<deviceId>_camera/config         <-- camera picture (camera only)
  button/verisure_<deviceId>_picture*/config       <-- picture buttons (camera only)
  siren/verisure_<deviceId>_siren/config           <-- HA siren entity with duration & available_tones (siren only)
  switch/verisure_<deviceId>_fast_wake/config      <-- "Fast Wake (Doorbell)" CC1101 WOR switch (siren only)
  switch/verisure_<deviceId>_smoke_fast_wake/config <-- "Fast Wake" WOR switch (smoke detector only)
  button/verisure_<deviceId>_smoke_stop/config     <-- "Stop / Mute" button (smoke detector only)
  button/verisure_<deviceId>_smoke_chirp/config    <-- "Chirp Test" button (smoke detector only)
  select/verisure_<deviceId>_smoke_language/config <-- "Voice Language" select 0..15 (smoke detector only)
  alarm_control_panel/verisure_gateway_alarm_panel/config <-- "Verisure Alarm" panel (gateway mode)
  switch/verisure_gateway_alarm/config             <-- "Alarm (cameras)" switch (external mode only; cleared in gateway mode)
  sensor/verisure_gateway_<key>/config             <-- gateway diagnostics
```

---

## 🎯 Entity Configuration in Home Assistant

The gateway picks the entity set from the device ID and packet type: IDs starting with `2NCE` are
motion cameras, IDs starting with `2S5F` are sirens (`GW-SI`), packets with smoke type bytes
`0x5C`–`0x5F` are smoke detectors (`GW-SD3`: smoke, chamber fault/dirty, test, hushed, playing,
tamper, low battery, battery %, voltage, signal, temperature, humidity, plus `fast_wake`, `Voice Language`
`select` `0..15` defaulting to `Swedish` on `smoke/language/set`, and sound downlink controls with
optional `"language"` override on `smoke/play/set`), and all others are door/window sensors.

### Door/window sensor (7 entities)

| Entity | Platform | Device Class (`device_class`) | Unit | Payload / Template | Description |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **Contact** | `binary_sensor` | `door` | – | `{{ value_json.contact }}`<br>(`OPEN` / `CLOSED`) | Door/window contact (renders door icon with Open/Closed state) |
| **Vibration** | `binary_sensor` | `vibration` | – | `{{ value_json.vibration }}`<br>(`ON` / `OFF`) | Shock and vibration detection |
| **Tamper** | `binary_sensor` | `tamper` | – | `{{ value_json.button }}`<br>(`ON` / `OFF`) | Tamper switch (reports Tamper/Open if cover is removed) |
| **Battery** | `sensor` | `battery` | `%` | `{{ value_json.battery_pct }}` | Battery percentage (0–100%) |
| **Battery Voltage** | `sensor` | `voltage` | `mV` | `{{ value_json.battery_mv }}` | Accurate battery terminal voltage in millivolts |
| **Low Battery** | `binary_sensor` | `battery` | – | `{{ value_json.low_battery }}`<br>(`ON` / `OFF`) | Low-battery flag of the sensor (below 2.4 V) |
| **Signal Strength** | `sensor` | `signal_strength` | `dBm` | `{{ value_json.rssi }}` | RF reception signal strength from sensor to gateway |

### Motion camera (10 entities)

| Entity | Platform | Device Class / Topic | Description |
| :--- | :---: | :---: | :--- |
| **Motion** | `binary_sensor` | `motion` | PIR motion (`contact` field: `OPEN` = motion) |
| **Tamper** | `binary_sensor` | `tamper` | Tamper switch SW3 (`button` field: `ON` = camera off the wall) |
| **Battery**, **Battery Voltage**, **Signal Strength** | `sensor` | as for the door sensor | Battery % also takes the voltage under load into account |
| **Battery Voltage Under Load** | `sensor` | `voltage` (mV) | Lowest VBAT while the Blackfin was last on (`battery_load_mv`, only in camera states once known) |
| **Low Battery** | `binary_sensor` | `battery` | Low-battery flag (`low_battery`): idle < 2.7 V or under load < 2.6 V |
| **Camera** | `camera` | `verisure/<id>/image` | Latest picture (alarm picture or on request) |
| **Take 640x480 picture** | `button` | `picture/set` = `D2` | Picture on request, sent with the camera's next poll |
| **Take flash picture** | `button` | `picture/set` = `D4` | Grayscale picture lit by the IR flash |

The camera's sensor entities have `expire_after` 600 s: without a packet for 10 minutes (it polls
every ~30 s, every ~2 minutes when disarmed) they turn unavailable instead of keeping old values.
The door sensor's entities have `expire_after` 9000 s (2.5 h; it sends a heartbeat about every hour).

### Siren (`2S5F*`, 7 entities)

| Entity | Platform | Device Class / Topic | Description |
| :--- | :---: | :---: | :--- |
| **Siren** | `siren` | `verisure/<id>/siren/set` | Supports `duration` (1–180 s, default 60 s for `alarm`) and `available_tones`: `alarm`, `ding_dong`, `chime`, `double_beep`, `beep`, `tone`. State read from `{{ value_json.siren }}` (`ON` / `OFF`). |
| **Fast Wake (Doorbell)** | `switch` | `verisure/<id>/siren/fast_wake/set` | Optional CC1101 Wake-on-Radio (`869.525 MHz`, ~1–2 s response for doorbell chimes and alarms; `OFF` = 7.6 µA LPM3 sleep with 120 s / 30 s polls). State read from `{{ value_json.fast_wake }}` (`ON` / `OFF`). |
| **Tamper** | `binary_sensor` | `tamper` | Cover tamper switch `SW1` (`button` field: `ON` = cover removed) |
| **Temperature** | `sensor` | `temperature` (`°C`) | On-board NTC thermistor `TH1` (`temperature_c`) |
| **Battery**, **Battery Voltage**, **Signal Strength** | `sensor` | as for the door sensor | Battery `%`, `mV`, and RF `rssi` (`expire_after` 600 s) |

Example `verisure/2S5F554X/siren/set` payloads:
```json
{"state":"ON","tone":"alarm","duration":30}
{"state":"ON","tone":"ding_dong"}
{"state":"OFF"}
```

### Smoke detector (`GW-SD3`, 16 entities)

| Entity | Platform | Device Class / Topic | Description |
| :--- | :---: | :---: | :--- |
| **Smoke** | `binary_sensor` | `smoke` | Active smoke alarm (`smoke`: `ON` / `OFF`) |
| **Chamber Fault** | `binary_sensor` | `problem` | Optical chamber fault diagnostic (`chamber_fault`) |
| **Chamber Dirty** | `binary_sensor` | `problem` | Chamber maintenance / dirty diagnostic (`maintenance`) |
| **Test Button** | `binary_sensor` | – | Front test button press (`test`: `ON` / `OFF`) |
| **Sound Playing** | `binary_sensor` | `sound` | `IC301` speaker currently active (`playing`: `ON` / `OFF`) |
| **Tamper** | `binary_sensor` | `tamper` | `IC44` Hall-effect ceiling bracket tamper (`button`: `ON` = unmounted) |
| **Temperature** | `sensor` | `temperature` (`°C`) | EFR32FG14 die temperature from `0x5E` (`temperature_c`, optional until received) |
| **Humidity** | `sensor` | `humidity` (`%`) | `CE82` analog ratiometric relative humidity from `0x5F` (`humidity_pct`, optional until received) |
| **Battery**, **Battery Voltage**, **Low Battery**, **Signal Strength** | `sensor` / `binary_sensor` | as for the door sensor | Battery `%`, `mV`, low-battery flag (< 2.75 V), and RF `rssi` (`expire_after` 9000 s) |
| **Fast Wake** | `switch` | `verisure/<id>/smoke/fast_wake/set` | Optional ~1 s WOR listening on `869.525 MHz` for near-instant downlink & cross-room alarm (`ON` / `OFF`) |
| **Stop / Mute** | `button` | `verisure/<id>/smoke/stop` | Stops active playback / mutes sound |
| **Chirp Test** | `button` | `verisure/<id>/smoke/play/set` | Triggers a short audible chirp test |
| **Voice Language** | `select` | `verisure/<id>/smoke/language/set` | Selects `IC301` voice prompt language (`0..15`, persisted per detector in NVS, default `Swedish`) |

Example `verisure/3EA8W6D6/smoke/play/set` payloads:
```json
{"sound":"chirp"}
{"sound":2,"repeats":3,"interval":10,"language":"English"}
```

### Gateway

| Entity | Platform | Description |
| :--- | :---: | :--- |
| **Verisure Alarm** | `alarm_control_panel` | Standalone gateway alarm engine (`alarm/panel/state`, `alarm/panel/set`, `alarm/panel/attributes`); supports `arm_home`, `arm_away`, `disarm`, `trigger` and optional user PIN codes (`REMOTE_CODE`) |
| **Alarm (cameras)** | `switch` | Legacy camera alarm switch (`alarm/set`, `alarm/state`); advertised and honored only when `alarm_mode` is set to `external` |
| **Radio Noise Floor**, **Packets Received**, **Active Sensors** | `sensor` | Diagnostics from `verisure/gateway/state` |

#### Gateway diagnostics

These `sensor` entities (all `entity_category: diagnostic`) make attacks and faults visible. They
come from the same `verisure/gateway/state` message, published every 30 s while MQTT is connected
(no extra traffic per packet). **The counters count since the last boot: a reboot (or power loss)
resets them to 0.** With `state_class: total_increasing` Home Assistant treats that drop as a
counter reset, so its long-term statistics stay correct; compare *Uptime* and *Last Reset Reason*
to tell a reboot from a quiet period.

| Entity | JSON key | Unit | Device / state class | Meaning |
| :--- | :--- | :---: | :--- | :--- |
| **Uptime** | `uptime` | `s` | `duration` / `total_increasing` | Seconds since the gateway booted |
| **Last Reset Reason** | `reset_reason` | – | – | Cause of the last boot: `poweron`, `external`, `software` (reboot from the portal/CLI/update), `panic` (crash), `int_wdt`, `task_wdt`, `wdt` (watchdogs), `brownout` (supply dropped), `deepsleep`, `sdio`, `unknown`, `other` |
| **Free Heap** | `free_heap` | `B` | `data_size` / `measurement` | Free heap now |
| **Minimum Free Heap** | `min_free_heap` | `B` | `data_size` / `measurement` | Lowest free heap since boot (a slow leak shows as a falling value) |
| **Packets CRC OK** | `rx_crc_ok` | `pkts` | – / `total_increasing` | Radio frames with a good CRC (24-byte sensor packets and 56-byte picture chunks) |
| **Packets Authenticated** | `auth_ok` | `pkts` | – / `total_increasing` | Packets that decrypted with the right key (`VS` + device ID echo; picture chunks: valid type and length), before the replay filter |
| **Packets Rejected (Authentication)** | `auth_fail` | `pkts` | – / `total_increasing` | Packets with a good CRC that failed authentication: invalid device ID, wrong key, ID echo or `VS` mismatch. Rising: a device with another master key, or someone sending forged packets |
| **Packets Dropped (Replay)** | `replay_drop` | `pkts` | – / `total_increasing` | Authentic packets dropped by the replay filter (old counter, old packet format, waiting for a boot packet after `replay reset`). Rising: recorded packets played back, or a reflashed sensor that needs a counter seed |
| **Picture Chunks Dropped (Stale)** | `pic_stale` | `chunks` | – / `total_increasing` | Camera picture chunks outside the replay window (an older picture, or recorded chunks) |
| **Session Table Full** | `session_full` | `events` | – / `total_increasing` | A new device could not get a replay session (32 devices tracked): its packets are dropped |
| **Last Rejected Device** | `last_rejected_id` | – | – | ID of the last device rejected by authentication or the replay filter (only an 8-character alphanumeric ID, never packet contents); unknown until one is rejected |

Roughly, `rx_crc_ok` ≈ `auth_ok` + `auth_fail`, and `auth_ok` − `replay_drop` − `pic_stale` −
`session_full` ≈ `packets` + accepted picture chunks (`packets` counts sensor packets only). The
same values are in the `diag` object of `GET /api/status` and in the serial `status` command.

Example `verisure/gateway/state`:
```json
{
  "radio_rssi": -98, "marcstate": 13, "packets": 412, "sensors": 2,
  "uptime": 86400, "reset_reason": "poweron", "free_heap": 151320, "min_free_heap": 139872,
  "rx_crc_ok": 3150, "auth_ok": 3148, "auth_fail": 2, "replay_drop": 0, "pic_stale": 3,
  "session_full": 0, "last_rejected_id": "2JHL2MVX"
}
```

#### UPS (Waveshare ESP32-S3-ETH)

When the gateway finds a UPS ([wiring](../868Receiver/README.md)) it announces these entities. They
use the same `verisure/gateway/state` message, which is also sent at once when one of them changes
between mains and battery or the battery gets low.

| Entity | JSON key | Component | Meaning |
| :--- | :--- | :--- | :--- |
| **Mains Power** | `mains_power` | `binary_sensor` (`power`) | `ON`: the UPS has 5 V on its input; `OFF`: running on battery |
| **UPS Battery** | `ups_battery` | `sensor` (%) | Estimate from the cell voltage; reads high while charging |
| **UPS Battery Voltage** | `ups_battery_mv` | `sensor` (mV) | Cell voltage |
| **UPS Low Battery** | `ups_low_battery` | `binary_sensor` (`battery`) | `ON`: on battery and at or below 3.6 V |

The values are `null` on that board while no UPS is found, and missing on other boards.

#### Tamper switches (OpenVerisure gateway board)

Sent in the same message, at once when a switch changes. Other boards do not have them.

| Entity | JSON key | Component | Meaning |
| :--- | :--- | :--- | :--- |
| **Cover** | `cover_tamper` | `binary_sensor` (`tamper`) | `ON`: the gateway's cover is open |
| **Wall Mount** | `wall_tamper` | `binary_sensor` (`tamper`) | `ON`: the gateway is off the wall; `null` until the switch is turned on with `walltamper on` |

The picture commands and the camera protocol are described in
[MD_CAM/README.md](../MD_CAM/README.md) and [MD_CAM/docs/Camera_protocol.md](../MD_CAM/docs/Camera_protocol.md).

### Example Telemetry JSON (`verisure/2JHL2MVN/state`)
```json
{
  "contact": "CLOSED",
  "motion": "OFF",
  "vibration": "OFF",
  "button": "OFF",
  "power_on": "OFF",
  "battery_pct": 100,
  "battery_mv": 3370,
  "low_battery": "OFF",
  "rssi": -49,
  "lqi": 127,
  "seq": 1792
}
```

`seq` is the full 32-bit persistent packet counter (door sensor and camera). `motion`
mirrors `contact` and is what the camera's Motion entity uses.

---

## 🌐 Gateway Web Dashboard & REST API

The gateway hosts an embedded web server on port 80 (`http://verisure-gateway.local` or `http://<gateway-ip>`). It provides a dark-mode responsive interface organised into four tabs (**Overview**, **Devices**, **Radio**, **Settings**) for monitoring sensor telemetry, controlling cameras/sirens/smoke detectors, inspecting radio health, and configuring network parameters.

Access: every endpoint except `GET /api/replay` needs the web portal password (HTTP Basic auth, any user name; set in the setup access point on the first save, with the serial command `portalpass <password>`, or with `DEFAULT_PORTAL_PASS` in `secrets.h`). Without a password the API only answers in the setup access point. Every `POST` needs the header `X-Gateway: 1` and no foreign `Origin` (CSRF protection), every request a `Host` that names the gateway (its IP or `verisure-gateway[.local]`), and 5 wrong passwords from one client within 10 minutes lock that client out for 30 s. Basic auth over plain HTTP can be read by anyone on the same network (see `SECURITY.md`).

### REST API Endpoints:
* **`GET /api/status`:** Returns real-time JSON status for Wi-Fi, radio noise floor, MQTT broker link, and all registered sensors, plus a `diag` object with the gateway diagnostics (the keys of `verisure/gateway/state` from `uptime` to `last_rejected_id`, see [Gateway diagnostics](#gateway-diagnostics)).
* **`GET /api/replay?id=<ID>`:** (no password) The last accepted persistent packet counter of a device (`{"id","known","counter"}`); the build scripts start a reflashed device above it and check afterwards that the gateway accepts its new counter.
* **`GET /api/radio`:** CC1101 chip version, part number and MARCSTATE (radio check).
* **`GET /api/camera.jpg`, `GET /api/camera_large.jpg`:** The last camera picture (320x240) and the last 640x480 picture; 404 until one has arrived. Optional `?id=<camera ID>` (8 alphanumeric characters, else 400) selects a camera; without it the camera with the newest picture is served.
* **`POST /api/camera_test?id=<ID>`:** (`id` required) Publishes a tiny test JPEG on the camera's MQTT image topic (checks the Home Assistant camera entity without the camera).
* **`GET /api/scan`:** Wi-Fi scan in the background: answers `202 {"scanning":true}` until it is done, then the networks with RSSI and encryption flags (ask again until a list comes back).
* **`POST /api/picture?id=<ID>&cmd=D1..D6`:** Queues a picture request for a camera, like `picture/set` over MQTT (the camera's card on the web page uses it).
* **`POST /api/siren?id=<ID>&state=ON|OFF[&tone=...][&duration=0..180]`:** Queues a siren command (and triggers a WOR wake burst when Fast Wake is enabled).
* **`POST /api/smoke?id=<ID>&action=play|chirp|stop|language|fast_wake[&sound=...][&repeats=1..60][&interval=1..60][&language=...][&state=ON|OFF]`:** Controls a `GW-SD3` smoke detector (play tone/voice, chirp, stop/mute, set persistent voice language `0..15`, or toggle WOR Fast Wake).
* **`GET /api/alarm`:** Returns the standalone alarm engine status, configuration (`mode`, `exit_delay`, `entry_delay`, `siren_duration`, `auto_rearm`, `beep_home`, `beep_away`), sensor zones, configured user names/slots (never PIN salts or hashes), and the 32-entry recent event ring buffer.
* **`POST /api/alarm`:** Executes an alarm command (`{"action":"arm_home"|"arm_away"|"disarm"|"silence"|"trigger","pin":"..."}`). Enforces user PINs (4–8 digits, salted SHA-256, 5-fail / 30 s lockout) on `disarm` and `silence` once at least one user is configured.
* **`POST /api/alarm/config`:** Updates alarm engine mode (`gateway` or `external`; switching to `external` returns `409` unless disarmed) and timer/siren/beep settings.
* **`POST /api/alarm/zone`:** Sets a sensor's friendly name and zone type (`perimeter`, `entry`, `interior`, `24h`, `disabled`).
* **`POST /api/alarm/user`:** Adds/updates (`{"slot":0..7,"name":"...","pin":"1234"}`) or removes (`{"slot":0..7,"delete":1}`) a named user PIN slot.
* **`POST /api/ota`:** Firmware update over HTTP (raw `.bin` body, optional `X-OTA-MD5` header).
* **`POST /api/save`:** Persists Wi-Fi SSID, password, MQTT broker host, port, credentials, topic prefix, and Master Key into ESP32-S2 NVS (Non-Volatile Storage). An empty password or key field keeps the saved value (they are never sent to the browser), except that a new MQTT host with an empty MQTT password drops the stored one (it is never sent to another broker); a new SSID with an empty password is an open network. `portal_pass` (8-64 characters) sets the web portal password; it is required on the first save in the setup access point.
* **`POST /api/reboot`:** Triggers a software restart of the gateway.
* **`POST /api/reset`:** Resets NVS parameters to compiled defaults (Wi-Fi, MQTT, master key and the portal password; the replay counters stay).
