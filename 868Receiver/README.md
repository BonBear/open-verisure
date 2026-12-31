# Gateway (ESP32-S2 + CC1101)

PlatformIO firmware for a **WEMOS LOLIN S2 Mini** with a **CC1101 868 MHz** module. It receives
and decrypts the Verisure devices' packets (door/window sensors, motion cameras, `2S5F` sirens,
`GW-SD3` smoke detectors, and `GW-SVK` Siren Voice Keypads), publishes them to Home Assistant over
MQTT with auto-discovery (including the HA `siren` entity, smoke sound/fast-wake controls,
cross-room smoke alarm, and dedicated `GW-SVK` keypad entities), answers camera, siren, smoke, and
`GW-SVK` polls with downlink commands, and reassembles camera pictures.

## Hardware

| ESP32-S2 pin | CC1101 pin | Signal |
| :---: | :---: | :--- |
| 3V3 | VCC | 3.3 V (shared) |
| GND | GND | Ground (shared) |
| GPIO 3 | CSN (#1) | SPI chip select, main CC1101 (868.950 MHz) |
| GPIO 2 | CSN (#2) | SPI chip select, optional CC1101 #2 (869.525 MHz RX-only, picture channel) |
| GPIO 5 | MOSI | SPI data out (shared) |
| GPIO 7 | SCK | SPI clock (shared) |
| GPIO 9 | MISO / GDO1 | SPI data in (shared) |

> [!IMPORTANT]
> On ESP32-S2, use these ADC1-domain pins. The default FSPI pins (GPIO 11/12) put SPI noise into
> the ESP32-S2's Wi-Fi receiver. Background: [gateway hardware](../documentation/hardware_gateway_esp32s2.md).
>
> **ESP32-S3 target (`-e esp32_s3` / `-e esp32_s3_eval`):** Recommended for standalone alarm +
> Cloudflare TLS relay (dual-core with `radio_task` pinned to Core 1, 16 MB Flash / 6.25 MB OTA
> slots, 8 MB OPI PSRAM). Pin mapping (`hardware_pins.h`): `CSN #1 = GPIO 10`, `CSN #2 = GPIO 4`,
> `MOSI = GPIO 5`, `SCK = GPIO 7`, `MISO = GPIO 9` (avoids S3 strapping pins 0/3/45/46, USB 19/20,
> and Flash/OPI PSRAM pins 26–37).
>
> **Waveshare ESP32-S3-ETH (`-e esp32_s3_waveshare_eth`):** the onboard W5500 (GPIO 9–14) and microSD
> slot (GPIO 4–7) occupy the pins above, so this board uses `MOSI = GPIO 42` (header pin 9),
> `SCK = GPIO 41` (10), `MISO = GPIO 40` (11), `CSN #1 = GPIO 39` (12) and `CSN #2 = GPIO 38` (14), with
> `VCC` on `3V3` (36) and `GND` on header pin 8. These pins are shared with the camera connector, which
> must stay empty. The microSD slot is not used.
>
> On this board Ethernet is the primary link and Wi-Fi the fallback. Once the Ethernet port has held
> an address (DHCP) for 3 s, the Wi-Fi station is put on standby and the gateway, MQTT and the cloud
> relay reconnect over Ethernet; when the cable, the link or the address is lost, Wi-Fi takes over at
> once. Both are never kept up together. Limits: only the loss of the Ethernet link or address
> switches over, not a router without internet. The DHCP DNS servers of the link in use are
> kept in place (saved when the lease arrives; servers that a later lease renewal changes are only
> taken over after that link has reconnected). The setup access point is off while Ethernet is
> up (without a password it is only trusted for requests that arrive on it, and never while
> Ethernet has an address), so without a portal password set one with `portalpass <password>` on
> the serial console. Without a Wi-Fi network configured, losing Ethernet starts the setup access
> point again.
>
> **UPS (optional, same board):** an LX-2BUPS module (5 V version, two parallel 18650 cells, USB-C in)
> can power the board and report power cuts. Check with a multimeter that its output is 5 V: 9 V and
> 12 V versions look the same. Solder with the cells out and all USB unplugged.
>
> | UPS | Gateway |
> | :--- | :--- |
> | `UPS+` | `VSYS` (header pin 39; not `VBUS`, pin 40) |
> | `UPS-` | `GND` (38); the only ground to use, the cells' minus sits behind the battery protection |
> | `5V+` input, through 100 kΩ at the UPS | GPIO 1 (25), with 100 kΩ and 100 nF to `GND` (28) |
> | cells' plus, through 100 kΩ at the UPS | GPIO 2 (26), with 100 kΩ and 100 nF to `GND` (28) |
>
> The gateway finds the UPS by itself. A power cut or its end counts after 2 s, low battery at 3.6 V
> per cell for 10 s while on battery (limits in `ups_policy.h`). Each is written to the alarm event log
> (`mains_lost`, `mains_restored`, `battery_low`), sent to MQTT at once and to paired phones as an
> information message (not while an alarm is sounding); it never sets off the alarm. The board's own
> USB can be plugged in at the same time, for example to flash: a diode sits between `VBUS` and `VSYS`
> (0.36 V drop measured). If the router loses power too, nothing reaches the
> phone from the gateway; the cloud relay then reports the gateway as offline.

![Gateway wiring](../documentation/images/wiring_gateway_s2mini_cc1101.jpg)

### OpenVerisure gateway board

A custom PCB with everything on one board is designed but not built yet: see [pcb/README.md](pcb/README.md). Its firmware is `-e esp32_s3_openverisure_gw`: the Waveshare build above plus a status LED and tamper switches. Do not flash it on a Waveshare board, where those pins belong to the microSD slot and the LED.

**Tamper switches.** A switch counts as open or closed after 50 ms.

| Alarm | What happens when a switch opens |
| :--- | :--- |
| Disarmed | Event `tamper_info` in the log, and an information message to paired phones |
| Arming, armed or entry delay | Alarm at once, with sirens |
| Already triggered, even if the sirens are silent | Event only |
| External mode | Event, MQTT and an information message; the external system decides |

- Turn the alarm off before you open the cover for service.
- A cover that is already open at boot counts as opened then. Sirens only sound for this alarm if they have been heard since the boot, so an alarm right after a restart can be silent. Until that alarm ends, other sensors do not start the sirens either. Close the cover before you restart an armed gateway.
- Arming with the cover open is allowed and gives no alarm. The LED and MQTT show that it is open.
- The wall switch (J7) is ignored until you type `walltamper on` on the serial console.

**Status LED.** The first line that applies is shown. The LED does not show that the alarm is armed or that an entry delay is running.

| Light | Meaning |
| :--- | :--- |
| White, steady | Starting |
| Red, 4 blinks per second | Alarm |
| Yellow, 1 blink per second | Exit delay |
| Purple, 1 blink per second | The receiver (CC1101 #1) does not answer |
| Red, 1 blink per second | A tamper switch is open |
| Red flash every 3 s | Battery low |
| Blue, 1 blink per second | Setup access point is on |
| Blue flash every 3 s | No network |
| Yellow flash every 3 s | Mains lost, running on battery |
| Green, steady and dim | All well |

## Build and flash

```bash
cp 868Receiver/src/secrets.h.example 868Receiver/src/secrets.h   # your master key (git-ignored)
pio run -d 868Receiver -t upload --upload-port <gateway port>
```

`secrets.h` only needs `MASTER_KEY_HEX`; Wi-Fi, MQTT and the web portal password are optional
there. Without Wi-Fi the gateway opens the setup access point `Verisure-Gateway` (its password is
unique per gateway: the serial console shows it at boot, every minute and with `appass`; or
set `DEFAULT_AP_PASS` in `secrets.h`; page `http://192.168.4.1`). Settings can be changed later in the web portal (stored
in NVS).

### Update over Wi-Fi (OTA)

Once the gateway runs a firmware with OTA and is on Wi-Fi, later builds can be installed without
USB:

```bash
pio run -d 868Receiver
GATEWAY_PASS='<portal password>' python 868Receiver/ota_upload.py --host verisure-gateway.local
# or: --password-file <file> (first line), --bin <other image>, --wait-valid
```

The script checks the image, uploads `.pio/build/lolin_s2_mini/firmware.bin` with its MD5,
waits for the reboot and checks in `/api/status` that the gateway runs exactly this image. The
password is taken only from `--password-file` or `GATEWAY_PASS`, never from the command line.
The web page has the same upload (Firmware Update card).

* The 4 MB flash has two 1.25 MB app slots (`app0`, `app1`, default partition table); the image
  goes into the slot that is not running. Nothing is written before the access check (portal
  password, `X-Gateway: 1`, Host/Origin) and the image header (an ESP32-S2 application image)
  have passed. The whole image (checksum, SHA-256, the MD5 if given) is verified before the
  gateway boots it; a wrong password, a truncated or foreign file, a wrong MD5 or a dropped
  connection leave the running firmware in place.
* **Rollback:** a new firmware first runs "pending verify". It confirms itself once it has run
  30 s and has a network link (Ethernet or Wi-Fi) at that moment; if it restarts or crashes before
  that, or has no network within 5 minutes, the gateway goes back to the previous firmware. A firmware that hangs
  before that check stays "pending" until the next power cycle, which then rolls it back. This
  only works if the NEW firmware contains this OTA code: an older build (before OTA) marks itself
  valid at boot, so after updating to one, USB is the only way back. `/api/status` shows
  `firmware.partition`, `.state` and `.md5`.
* Refused: a new update while the running firmware is not confirmed yet, while the gateway is
  rebooting into a just-written update, and in the setup access point (there it could not be
  confirmed, and the portal may have no password yet). A refused request is answered at once and
  its connection closed, so a stalled upload cannot hold the gateway.
* The upload (~1 MB, ~10 s) blocks the main loop: the MQTT client, the CLI and the handling of
  received frames wait (the radio task keeps reading the FIFO and queues up to 256 frames; they are
  handled after a failed upload, a successful one reboots), and flash writes and erases pause every
  task (a packet can be lost then). Nothing publishes to MQTT or prints during the upload, so a
  slow broker or USB host cannot stall it. If OTA ever leaves the gateway unreachable, flash it over USB as above.
* **Loop watchdog:** `loopTask` (setup/loop) is subscribed to the 5 s task watchdog (from the end
  of `setup()`), so a hung `loop()` reboots the gateway; the reason shows as `task_wdt` at boot, in
  the CLI `status` and as `reset_reason` in `/api/status`. What keeps it from firing wrongly
  (each blocking path is bounded below 5 s or feeds the watchdog only while it makes progress):
  * **Web server** (`lib/GuardedWebServer`, a trimmed copy of the Arduino-ESP32 3.3.12 WebServer; the
    core one blocks loop() for 10+ s before any password check and is not used): request line,
    headers and body must be complete within 3 s of the first byte, else the client is dropped
    (408); plain bodies are at most 2 kB (413); multipart bodies are not read. Every response is
    written in 1.4 kB pieces, the client is dropped after 3 s without progress or 10 s in total.
  * **OTA upload** (`/api/ota`, the only route exempt from the 3 s limit): refused at once without a
    valid login; each ~1.4 kB piece must arrive complete within 3 s, else the update is aborted and
    the running firmware stays. A client that keeps sending can take as long as it likes (only after
    a valid login); the watchdog is fed per piece and around the final verification.
  * **MQTT:** the broker host name is resolved in a helper task (a DNS outage cannot stall loop());
    the last good address is cached and used for the connect. Writes to the broker are bounded: a
    broker that accepts no byte for 2 s is dropped and the reconnect back-off takes over. The connect,
    the discovery publishes and the picture publish feed the watchdog while they progress.
  * **USB serial:** a write waits at most 20 ms for a host that holds the port without reading
    (output is lost meanwhile, the gateway is not held up); the radio queue handling feeds the
    watchdog per item; the CLI `scan`/`connect` feed it and the CLI reads at most 256 bytes per pass.
  * **Left as "reboot is the recovery":** a broker that sends a message byte by byte (each byte
    within 2 s) and a `loop()` that is stuck elsewhere (a bug, a stuck flash operation).

## What it does

* **Radio:** 868.950 MHz, 38.4 kBaud 2-FSK. The CC1101 receives fixed 58-byte frames with the
  CRC checked in software: a CRC after 56 bytes is a camera picture packet (type 0x82, 40 bytes of
  JPEG), after 24 bytes a normal device packet. The FIFO is read in pieces while a frame comes in,
  and RX is not flushed between packets, so back-to-back picture packets are not lost.
* **Security:** per-device key derived from the master key, AES-128 decryption, `VS` magic and
  device ID echo, and a replay filter: the door sensor and the camera send a 32-bit counter that
  never goes back (kept in their flash), which must increase with no exception for resets or
  tamper; its last value is kept in NVS (`replay`) across gateway restarts. Details:
  [cryptography & protocol](../documentation/cryptography_and_protocol.md).
* **Smoke detector (GW-SD3):** recognised by packet type `plain[12]` = `0x5C`/`0x5D`/`0x5E`/`0x5F` (not by
  ID prefix) when the ID is not a camera or siren (`0x5C` is a two-way poll answered with an encrypted downlink). Entities: Smoke, Chamber Fault, Chamber Dirty,
  Test Button, Playing, Tamper, Battery, Battery Voltage, Low Battery, Signal Strength, Temperature and
  Humidity (the last two once the detector reports them), plus a `Fast Wake` switch and `Stop`/`Chirp` buttons; the state JSON also has `hushed`, `playing`, and `fast_wake`.
  When any smoke detector reports a smoke alarm, the gateway autonomously queues sound 2 (*"in another room"*) and wakes all other registered smoke detectors (refreshed every 20 s, muted individually on `smoke/stop` or physical hush, and stopped automatically when all smoke alarms clear). The
  status, temperature and humidity of the latest packets are kept between packet types, the test
  button only for its own packet. A detector that was first seen as a door sensor is announced again
  and its retained `_contact`/`_vibration` topics are cleared. The portal's sensor JSON has `"smoke"` and, for smoke
  detectors, `"smoke_status"` (bit mask 0x01 fault, 0x02 dirty, 0x04 test, 0x10 hushed, 0x40 playing, 0x80 fast-wake),
  `"smoke_fast_wake"`, and `"smoke_language"`; the portal
  table and the CLI `status` show Smoke and Chamber instead of Contact and Shock for them.
* **Home Assistant:** MQTT auto-discovery per device (door sensor entities; camera entity, motion
  and buttons "Take 640x480 picture" and "Take flash picture" for the camera; siren entity, fast-wake
  switch and thermistor for the siren; smoke, chamber fault/dirty, test, tamper, battery and climate
  entities for the smoke detector; `last_event`, `keypad_status`, tamper, battery and RSSI entities
  for `GW-SVK` Siren Voice Keypads), an alarm switch, and availability (LWT). The `GW-SVK` battery
  is measured once at a cold power-on (not live); after a warm reset the keypad sends 0 mV, which the
  gateway publishes as `null` (HA "unknown", portal "unknown", CLI `Batt: unknown`) without low battery.
* **Camera downlink:** answers each camera poll within ~0.1 s with the alarm state and a queued
  picture command (one per camera); the answer echoes the poll's 32-bit counter.
* **Pictures:** chunks are placed by number; a picture ends with its last chunk, the next
  picture's first chunk or 5 s of silence. Full 320x240 pictures are the base that deltas are
  spliced into; if a delta has no base the gateway asks the camera for a full picture. Grayscale
  flash pictures and 640x480 pictures are kept apart. Every picture is published on MQTT.
* **Resend:** a full picture with missing chunks is stored and the gateway asks the camera (with
  the answer to the poll that follows the picture) for the missing chunks among the 32 from the
  first missing one (a bitmap), repeatedly, until it is complete (tested with every 7th chunk
  dropped: a 640x480 picture complete after 14 rounds in 2.2 s). A picture is published on MQTT
  (a blocking call) only after the poll answer, never before it, so the publish does not make the
  camera's next poll miss its answer deadline; with no poll, after 300 ms. A picture with holes is
  held while its resend runs: the complete picture replaces it and is published after the answer
  to the final poll (one publish); if the resend gives up, the picture with holes is published then.

## MQTT topics (base topic `verisure`)

| Topic | Direction | Payload |
| :--- | :--- | :--- |
| `verisure/<id>/state` | out | device telemetry (JSON) |
| `verisure/<id>/image` | out | latest camera picture (JPEG) |
| `verisure/<id>/picture/set` | in | `D1`..`D6` picture command for a camera; `HOLD` keeps its Blackfin on 10 min (service) |
| `verisure/<id>/siren/set` | in | `ON`/`OFF` or JSON `{"state":"ON","tone":"alarm","duration":30}` for a siren |
| `verisure/<id>/siren/fast_wake/set` | in | `ON` / `OFF` to enable/disable CC1101 WOR fast wake on a siren |
| `verisure/<id>/smoke/play/set` | in | sound `1`..`14`, tone name (`smoke_other_room`, `chirp_3x`, `gas_alarm`, `chirp`, ...), or JSON `{"sound":2,"repeats":4,"interval":2}` |
| `verisure/<id>/smoke/stop` | in | `STOP` / `OFF` to stop playback and mute an active cross-room episode on that detector |
| `verisure/<id>/smoke/fast_wake/set` | in | `ON` / `OFF` to enable/disable 869.525 MHz WOR fast wake on a smoke detector |
| `verisure/alarm/set` | in | `ON` / `OFF` (or alarm_control_panel states; active in `external` alarm mode only) |
| `verisure/alarm/state` | out | current camera alarm state (`ON` / `OFF`, retained) |
| `verisure/alarm/panel/set` | in | `DISARM`, `ARM_HOME`, `ARM_AWAY`, `TRIGGER`, `SILENCE`, or JSON `{"command":"DISARM","code":"1234"}` |
| `verisure/alarm/panel/state` | out | standalone alarm state (`disarmed`, `arming`, `armed_home`, `armed_away`, `pending`, `triggered`, retained) |
| `verisure/alarm/panel/attributes` | out | alarm attributes JSON (`mode`, `trigger_kind`, `trigger_device`, `changed_by`, `remaining_sec`, `siren_active`, `users_configured`, retained) |
| `verisure/gateway/state` | out | gateway diagnostics JSON (uptime, reset reason, heap, RX/auth/replay counters, UPS on the Waveshare board) |
| `verisure/status` | out | `online` / `offline` (LWT) |

More: [Home Assistant & MQTT](../documentation/homeassistant_mqtt.md).

## Web portal and serial console

* **Web portal** (port 80, captive portal on first start): organized into four tabs — **Overview** (KPI summary, standalone **Alarm Panel** card with state/countdown/PIN/events, and filterable sensor table), **Devices** (camera, siren, and smoke detector controls), **Radio & Health** (CC1101 #1/#2 stats, picture token, rolling 1 h Band 50/54 duty cycle, and gateway health/security counters), and **Settings** (Wi-Fi/MQTT/security configuration, **Alarm Engine** mode/delays/users/zones, OTA firmware update, reboot, and NVS reset). API: `/api/status`, `/api/replay?id=<ID>` (a sensor's last accepted counter), `/api/radio`, `/api/scan`, `/api/save`, `/api/reboot`, `/api/reset`,
  `/api/alarm` (GET: full alarm status/config/zones/users/events; POST: `{"action":"arm_home"|"arm_away"|"disarm"|"silence"|"trigger","pin":"..."}`),
  `/api/alarm/config` (POST: mode `gateway`|`external`, delays, siren duration, auto-rearm, delay beeps),
  `/api/alarm/zone` (POST: per-sensor name & zone `perimeter`|`entry`|`interior`|`24h`|`disabled`),
  `/api/alarm/user` (POST: add/update/delete up to 8 named 4–8 digit PIN users; salted SHA-256 in NVS, never exposed),
  `/api/e2e/status` (GET: anonymous 32-hex `gateway_id`, paired client slots, pairing window status — never exposes keys/secrets),
  `/api/e2e/pair` (POST: opens 2-min local QR pairing window with per-slot AES-256-GCM `clientKey` and `groupKey`, and syncs `pairing_open` over WSS when cloud relay is active),
  `/api/e2e/revoke` (POST: revokes a paired client slot, destroys its `clientKey`, rotates `groupKey`, and notifies cloud relay),
  `/api/cloud` (GET: Cloudflare WSS relay status, URL, counters, and last error — never exposes secrets; POST: configure `url`, optional `provision_secret`, and `enabled` in NVS namespace `"cloud"`),
  `/api/camera.jpg` (newest 320x240 picture, colour or flash), `/api/camera_large.jpg` (640x480; both take `?id=<camera ID>`, default the camera with the newest picture),
  `/api/camera_test?id=<ID>` (POST: publishes a small test JPEG to MQTT), `/api/picture?id=<ID>&cmd=D1`
  (POST: picture request), `/api/siren?id=<ID>&state=ON|OFF[&tone=...][&duration=0..180]` (POST: siren control),
  `/api/smoke?id=<ID>&action=play|chirp|stop|language|fast_wake[&sound=...][&repeats=1..60][&interval=1..60][&language=...][&state=ON|OFF]` (POST: GW-SD3 smoke detector control — play sound, chirp, stop/mute, voice language, fast wake),
  `/api/ota` (POST: firmware update, the image as the raw body,
  optional header `X-OTA-MD5`; see above). With a camera, siren, or smoke detector heard, its control card appears under the **Devices** tab.
* **Portal password and access rules:** the page and every API call except `/api/replay` need
  the web portal password (8-64 characters; the browser asks for it, HTTP Basic auth, any user
  name). It is chosen on the first save in the setup access point (required there), set with
  the serial command `portalpass <password>`, or taken from `DEFAULT_PORTAL_PASS` in `secrets.h`
  while none is stored; only a salted hash is kept in NVS. Without one the API only answers in
  the setup access point. Five wrong passwords from one client within 10 minutes lock that client out for 30 s. `/api/save`,
  `/api/reboot`, `/api/reset`, `/api/camera_test`, `/api/picture`, `/api/siren`, `/api/smoke` and `/api/ota` must be POSTs with the header
  `X-Gateway: 1` and no foreign `Origin`, and every request needs a `Host` that names the gateway
  (its IP or `verisure-gateway[.local]`). The password crosses the network as plain HTTP: see
  [SECURITY.md](../SECURITY.md).
* **Serial console** (USB, 115200): `help`, `status`, `testspi [1|2]`, `scan`,
  `connect <ssid> [password]` (join Wi-Fi and save it), `setkey <32 hex characters>` (master key),
  `setmqtt <host> <port> [user] [pass] [topic]`, `alarm [on|off|home|away|disarm|silence|trigger|mode gateway|external]`,
  `cloud [status|url <https://...>|secret <val>|on|off|clear]` (configure the ESP32-S3 outbound Cloudflare WSS relay; secrets are never printed),
  `drop <n>` (test: drop every n-th picture chunk to exercise the resend),
  `replay reset <ID> [block]` (forget a device's counter after it was flashed without the
  gateway; then only its boot packet of counter blocks 1..block, default 8, is taken; the waiting
  state survives a gateway restart),
  `freqoffset [n]` / `freqoffset2 [n]` (CC1101 #1 / #2 frequency correction in 1.587 kHz steps, default 0; see
  [hardware_gateway_esp32s2.md](../documentation/hardware_gateway_esp32s2.md)),
  `pch [on|off|cal|status]` (enable/disable the 869.525 MHz picture channel, switch module #2 to 868.950 MHz calibration mode, or inspect PCH/token/duty status),
  `walltamper [on|off]` (OpenVerisure gateway board only: whether a wall switch is fitted on J7),
  `duty` (show rolling 1 h band-50 / band-54 duty-cycle and 868.95 MHz fallback counters),
  `portalpass [<password>|clear]` (show, set or clear the web portal password), `appass` (show the
  unique setup access point password), `reset` (erase `"gateway"` NVS settings; replay counters stay), `reboot`. The master key is never printed, only its check value.
  `radio` shows the radio task's counters and `radio reset` clears them. Only in the
  evaluation env `lolin_s2_mini_eval` (`-D RADIO_EVAL=1`): `loopblock <ms>` (block loop() once, max 4 s: below the loop watchdog),
  `wdttest` (block loop() without feeding the watchdog: the gateway must reboot with reset reason
  `task_wdt`), `radiostall <ms>` (the radio task skips FIFO servicing once) and `polldelay <ms>` (delay the
  camera poll answers) and `sniff [on|off|all|unknown]` (print the raw bytes of frames as
  `[Sniff#<module>] ch=<ch> len=<n> crc56=<ok|bad> crc24=<ok|bad> rssi=<dBm> lqi=<n> fe=<kHz> <hex>`: `on`/`unknown` only
  frames that were rejected or had a CRC error, `all` every frame of the main/PCH channel, `off` (default at boot, not
  stored) stops; at most 20 lines per second). The CC1101 only delivers frames with sync word D3 91 and its fixed
  packet length (58 B), so a device with another sync word, bit rate or packet format never shows up there: use an SDR.
  `crc56` and `crc24` are the gateway's software CRC-16 checked after the first 56 bytes (camera image packet) and
  after the first 24 bytes (normal sensor packet) of the frame; `ok` means that CRC matches the two bytes that follow.
* **`/api/status` diagnostics & picture-channel fields:**
  * `net`: the link in use (`link` `"ethernet"`/`"wifi"`/`"ap"`/`"none"`) and its `ip`; `wifi` describes the Wi-Fi side only.
  * `ups`: only when a UPS is wired: `input_mv`, `mains_power` and `ups_low_battery` (`"ON"`/`"OFF"`), `ups_battery` (%), `ups_battery_mv`.
  * `radio_diag` / `radio_diag2` (radio task counters since boot for CC1101 #1 and #2): `frames`, `fifo_overflows`,
    `partial_drops`, `queue_drops`, `queue_high_water` (of 256), `max_gap_us` and `gap_gt_5ms/10ms/20ms`
    (time between FIFO reads), `tx_done`, `tx_late`, `tx_timeouts`, `tx_aborted_rx`,
    `max_tx_latency_us`, `slow_status_reads` (status reads > 5 ms), `status_unstable`, `rx_restarts`,
    `rx_reinits`, `stack_free` (bytes), and from loop(): `poll_answers`, `poll_late`,
    `max_poll_answer_age_us`, `max_drain_gap_ms`. `poll_answers` counts answers queued, `tx_done`
    those the radio finished sending.
  * `pch`: picture channel state (`enabled`, `online`, `mode` `"pch"`/`"cal"`, `freq_offset2`, `rssi`, `marcstate`, `pch_chunks`, `main_chunks`, and per-camera `cameras[]` with suppression state).
  * `token`: picture-burst serialization token (`state` `"idle"`/`"held"`/`"reserved"`, `holder`, `legacy`, `hold_ms`, `lease_rem_ms`, `queue`, plus `grants`, `holds`, `releases`, `expiries`, `legacy_claims`).
  * `duty`: rolling 1 h duty-cycle and fallback accounting (`gw_tx_1h_ms`, `gw_tx_pct_tenths`, `gw_tx_peak_1h_ms`, `gw_tx_over_count`, `gw_tx_over_budget`, `gw_tx_packets`, `gw_tx_total_ms`, `gw_b54_1h_ms`, `gw_b54_pct_tenths`, `gw_b54_packets`, `fallback_pictures`, `fallback_chunks`, `fallback_airtime_ms`, `cam_b50_over_count`, `any_b50_over_budget`, `cur_bucket_age_ms`, and per-camera `cameras[]` band 50/54 stats).

## Source files

| File | Content |
| :--- | :--- |
| `main.cpp` | Frame handling in loop() (software CRC, crypto, poll answers), drains the radio task's queue |
| `radio_task.h/.cpp` | CC1101 owner (minimal built-in CC1101 SPI driver, no SmartRC library): FreeRTOS task that polls the RX FIFO on #1 and optional #2, queues frames, sends the poll answers (design at the top of the header) |
| `crypto.cpp/h` | Key derivation, AES, packet parsing, replay filter |
| `downlink.cpp/h` | Alarm state and queued picture commands for the cameras |
| `alarm_engine.cpp/h` | Standalone intrusion/fire alarm state machine, NVS zones/users (salted SHA-256 PINs + lockout), and event log (heap-allocated, 4 B `.dram0.bss`) |
| `e2e_crypto.cpp/h` | Zero-knowledge AES-256-GCM E2E v1 envelope (`mbedtls_gcm`), per-slot `clientKey`, `groupKey` rotation on revoke, monotonic NVS replay protection, and 2-min local QR pairing (auto-confirms on first `pairingClientKey`-authenticated command) |
| `cloud_protocol.cpp/h` | Pure C++17 RFC 6455 WebSocket frame encoder/decoder, URL/Base64/SHA-1 helpers, and Cloudflare Worker JSON envelope builders/parsers (host-tested) |
| `cloud_client.cpp/h` | Outbound verified-TLS (`esp_tls` + `esp_crt_bundle_attach`) Cloudflare WSS client on Core 0 (`ENABLE_CLOUD_WSS` on `esp32_s3`), bridging `AlarmEngine`, `e2e_crypto`, and encrypted `MD_CAM` JPEG uploads |
| `picture_token.h/.cpp` | Serializes multi-camera picture bursts (`0xBB` token request / `0xB1` release) |
| `duty_cycle.h/.cpp` | Rolling 1 h band-50 / band-54 airtime and fallback accounting |
| `image_receiver.cpp/h`, `jpeg_splice.cpp/h` | Per-camera picture reassembly and delta splicing |
| `mqtt_manager.cpp/h`, `ha_discovery.cpp/h` | MQTT client, discovery, commands |
| `web_portal.cpp/h`, `serial_cli.cpp/h` | Web portal and serial console |
| `web/index.html`, `web/gen_index_html.py` | The portal page (HTML, CSS and JS inline, as served) and the PlatformIO pre-build script that turns it into the git-ignored `src/generated/index_html.h` (`INDEX_HTML`, PROGMEM); `tests/test_portal_html.py` checks the result |
| `net_link.cpp/h`, `net_policy.h` | Ethernet (W5500) with Wi-Fi fallback on the Waveshare ESP32-S3-ETH; the switching state machine is host-tested |
| `tamper_monitor.cpp/h`, `tamper_policy.h` | Tamper switches of the OpenVerisure gateway board; the debounce is host-tested |
| `status_led.cpp/h`, `status_led_policy.h` | RGB status LED of the same board; what it shows is host-tested |
| `ups_monitor.cpp/h`, `ups_policy.h` | Mains and battery supervision of the UPS on the Waveshare ESP32-S3-ETH; the decision logic is host-tested |
| `config_manager.cpp/h`, `sensor_registry.cpp/h` | NVS settings, device cache |
| `ota_update.cpp/h`, `ota_image.h` | Firmware update over Wi-Fi, image check, rollback |
| `hardware_pins.h` | CC1101 SPI pins (`CC1101_PIN_CS` + optional `CC1101_PIN_CS2`), W5500 and UPS sense pins of the Waveshare board |
| `gateway_diag.cpp/h` | Diagnostic counters that make attacks and faults visible (HA, portal, CLI) |
| `poll_answer.h` | Shared deadline check and packet sealing of every downlink answer (camera/token/siren), host-tested |
| `rx_frame.h` | Receive path helpers of `handleRadioFrame()`: software CRC-16 check, RSSI/FREQEST conversion, CAL pairing window and frame routing (CAL / 56-byte / 24-byte / both CRCs valid: 24-byte first, then 56-byte / dropped), header-only, host-tested |
| `portal_util.h` | Pure web-portal helpers (JSON field readers for `/api/save`), host-tested |
| `smoke_packet.h` | Smoke detector packet types (`0x5D`..`0x5F`) and the cache of its last values |
| `sniff_format.h` | Evaluation-only packet sniffer formatting (`lolin_s2_mini_eval`), header-only |
| `secrets.h.example` | Template for the git-ignored `secrets.h` (master key, Wi-Fi, MQTT, portal password) |
| `lib/GuardedWebServer/` | Web server and socket wrapper with write timeouts below the loop watchdog |
| `ota_upload.py` | Uploads `firmware.bin` over Wi-Fi (`POST /api/ota`) and checks the reported image MD5 |
