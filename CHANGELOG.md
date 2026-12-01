# Changelog

All notable changes to this project. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versions follow
[Semantic Versioning](https://semver.org/). A tag `v*` builds the setup package
(`release/make_release.py`) and attaches it to a GitHub release (`.github/workflows/release.yml`).

## [Unreleased]

### CI

- Smoke detector firmware host tests (`tests/test_smoke_firmware.c`: packet layout, CRC-16,
  `battery_pct`, counter log on an emulated NOR flash with failure injection) run in the pytest
  job with ASan/UBSan. (#89)
- New job "Smoke detector (EFR32FG14, arm-none-eabi-gcc)": builds `SMOKE_DETECTOR/firmware`
  (normal and carrier-test build, warnings are errors) against a cached sparse Gecko SDK v4.4.6
  (including `pa-conversions/` for calibrated RAIL TX power); the RAIL library is cut out of the
  1.3 GB release zip with HTTP range requests (`.github/scripts/fetch_zip_member.py`) and checked by
  SHA-256. cppcheck also covers the smoke detector sources; Ubuntu `apt-get` retries transient
  mirror errors (`Acquire::Retries=3`). (#111, #122)

### Firmware (all devices)

- The 16-byte uplink plaintext of the door sensor, camera, siren and smoke detector comes from one
  macro, `UPLINK_PLAIN_FILL` in `common/uplink_plain.h`, checked against the gateway parser by a
  host test; `ctr_boot()` moved from both CC1110 `main.c` files into `cc1110_common/ctr_log.c`. No
  packet byte changes. The camera alarm loop is split into step functions (#102).
- Audit hardening across all devices: siren WOR IRQ race and 1 s alarm handling, CC1110
  `ctr_log`/sleep/held-state guards, Blackfin guards, and smoke `ctr_log` Berger-code check +
  full-page scan (#112).

### Gateway

- Host tests for the radio task (`test_radio_task.cpp`, 37: frame assembly, FIFO overflow, RSSI,
  self-heal, poll-answer TX deadline, wake bursts) and the web portal (`test_web_portal.cpp`, 33:
  auth and lock-out, host/CSRF checks, input validation, OTA) on simulated CC1101 chips, SPI and
  FreeRTOS stubs; 270 gateway host tests in all.
- The receive path's CRC check, RSSI/FREQEST conversion, CAL time window and frame routing moved
  from `main.cpp` into the header `rx_frame.h` (no behavior change) with host tests
  (`test_rx_frame.cpp`, 11: CRC-16/CMS check value, single-bit errors, routing table); 281 gateway
  host tests in all.
- Host tests for the rest of the receive path, `handleRadioFrame()` in `main.cpp` compiled unchanged
  (`test_rx_dispatch.cpp`, 11: radio events and bad-CRC frames never reach crypto, replayed and
  forged packets are not published, camera/siren poll answers decrypt to the echoed counter and are
  handed to the radio task before the picture publish, late polls and a full command queue are
  skipped, picture token GRANT/HOLD/release, siren temperature carry-over, CAL pairing in both
  orders), for CLI `testspi` (2) and for the streamed MQTT picture publish incl. `/api/camera_test`
  success (2); 296 gateway host tests in all.
- Fix: a 24-byte sensor packet whose 32-byte tail also made the 56-byte CRC valid (the CC1101
  CRC has no reflection or final XOR, so e.g. an all-zero tail does) was routed as a picture
  chunk and lost. When both CRCs pass on module #1 the frame is now tried as a 24-byte packet
  first (48-bit AES check, no replay state touched on failure; a replayed packet stays rejected),
  then as a picture chunk
  (`RX_ROUTE_SMALL_OR_BIG` in `rx_frame.h`); 299 gateway host tests in all.
- Audit hardening: chunk replay window, legacy sequence wrap, `authOk` counting, reboot timer wrap,
  `setmqtt` port validation, and partial MQTT stream handling; added `test_serial_cli.cpp` and
  expanded gateway host tests to **330** unit tests + **28** fuzz tests under ASan/LSan/UBSan.
  (#110, #112)
- Web portal redesigned into a **four-tab layout** (Devices, Radio & Duty, Settings, System) with
  dedicated GW-SD3 smoke detector controls (`POST /api/smoke`: play/chirp/stop, selectable voice
  language 0–15, `fast_wake` toggle) and `diag.max_alloc_heap` (largest contiguous free heap block)
  reported in `status`, `/api/status`, MQTT gateway state, and the portal diagnostics card.
  (#120, #121)
- Smoke detector class: full two-way GW-SD3 support with 16 Home Assistant entities (smoke,
  chamber fault/dirty, test, hushed, playing, tamper, battery, signal, temperature `0x5E`,
  humidity `0x5F`, `fast_wake` switch, voice language select `0–15`, play/stop/chirp controls)
  and cross-room alarm orchestration with hush mute. (#114, #115, #116, #119)

### Smoke detector

- Bench probe `-DCHAMBER_SCAN` and corrected chamber mapping: `IC301` sequences `IC81`/`LED81`, `PC6` is a battery load test, the test button is `PA0` (active low).
- Packets carry the smoke poll/status types `0x5C`/`0x5D` (`PKT_TYPE_SMOKE_POLL`/`STATUS`,
  `PKT_SMOKE_*`), die temperature `0x5E`, and relative humidity `0x5F`. An older gateway
  shows the detector as a door sensor.
- HFXO `CTUNE` trimmed to `0x100` (`HFXO_CTUNE`): carrier error at the gateway went from −28.6 kHz
  to 0.0 kHz on the bench unit.
- Calibrated RAIL TX power via `RAIL_InitTxPowerCurvesAlt(&RAIL_TxPowerCurvesDcdc)` +
  `RAIL_TX_POWER_MODE_SUBGIG_HP` (1800 mV) + `RAIL_SetTxPowerDbm` (default `+14.0 dBm`, EU 25 mW
  ERP cap; bench-verified `-44 dBm` RSSI at gateway, `37–51 mA` TX peaks, `161–210 µC`/packet).
  (#122)
- Test button (`PA0`) wakes the detector from EM2: a press or release sends an event of three
  packets (new counter each) with the test bit set or cleared, plus a short chirp on press
  (hushing playback and muting cross-room repeats when pressed while playing).
  Heartbeat every 3600 s in production (`HEARTBEAT_PERIOD_S`, 10 s in bench builds). (#87, #114)
- Two-way WOR wake (`869.525 MHz` ch 34, `935–966 ms` LFSR jitter, `543 µs` RSSI-gated sniff) +
  encrypted `0xA3` `PLAY` / `0xA2` `STOP` downlink playback over `IC301` (`PB12` 115200 8O1) with
  selectable voice language `0–15` (default `1` Swedish) and cross-room alarm. (#113, #114, #119)
- `IC44` Hall-effect ceiling-bracket tamper sensor (`PD11` active-low load switch, `PD12` push-pull
  OUT, 5 s poll, 30 ms debounce, exponential backoff `2 -> 300 s`, reported via `PKT_FLAG_TAMPER`).
  (#115)
- `CE82` (prev. `CP92`) confirmed as an analog ratiometric RH sensor (`PF2`/`PF3`), transmitted as
  `0..100 %` RH in `0x5F`; EFR32FG14 factory-calibrated internal die temperature (`ADC0` +
  `DEVINFO`, read first on EM2 wake) transmitted in `0x5E` (`0.5 °C` steps). (#89, #90, #115, #116)
- Watchdog (`WDOG0` on the ULFRCO, ~256 s, armed at boot, fed at least every 60 s, also in EM2). (#88)
- Low-battery flag below 2750 mV and 0 % at 2650 mV: a board-side supervisor pulls `RESETn` low
  below ~2.65 V (1 ms pulses) and holds it low below ~2.3 V. Production keeps the pin reset; the
  DC-DC bypass below 2500 mV is implemented but not reached with it. (#87, #88)
- Bench builds: `PB11_TEST` counts external `PB11` edges, `BENCH_NO_EM2`, `BENCH_PIN_RESET_OFF`,
  `CP92_PROBE`; `make variants` builds all of them. `tools/flash.py` resets and halts before
  programming so the watchdog cannot interrupt it; expanded host tests (`test_smoke_firmware.c`) to
  36 ASan/UBSan cases. (#87-#90, #122)
- Bench numbers on `3EA8W6D6` (`3.0 V`, no probes): steady-state EM2 with 5 s `IC44` tamper poll +
  `0x5E`/`0x5F` telemetry measures **`5.72 µA` mean** (`fast_wake` OFF) and **`13.29 µA` mean**
  (`fast_wake` ON), both with `1.7 µA` floor. (#87, #88, #117, #118)

### Tools

- `tools/si446x_spi_decode.py`: decodes a Saleae SPI capture of a Si4460/Si446x radio (voicebox)
  into the command log, property image, TX/RX payloads and derived RF settings.
- Hardened Python CLI tools to fail closed on missing `--port` and handle bare `--out` paths (#112).

### Voicebox

- Corrected MSP430F5435A PN pin references (XT1 pins 13/14, BSL `P1.1`/`P1.2`), added the verified
  PN pin table, extended the bench worksheet, added front/back photo overlays, and added the
  preliminary `VOICEBOX/docs/architecture_spec.md` (MSP430F5435A + Si4460 26/30 MHz tables, 1.8 V
  W25Q16DW warning, DCX81 isolation, and Del A/B/C open-questions matrix). (#122)

## [1.0.0] - 2026-11-22

The first release. Everything below is new.

### Gateway (`868Receiver/`, ESP32-S2 + CC1101)

- Receives and authenticates AES-128 packets from Verisure door/window sensors and the GW MD CAM2
  motion camera at 868.950 MHz; per-device keys derived from one master key
  (`DeviceKey = AES(MasterKey, Pad16(DeviceID))`), only check values are ever printed.
- Replay protection: a 32-bit packet counter per device that survives resets on both sides (the
  device logs it in flash, the gateway keeps the last accepted value in NVS); `replay reset <ID>
  [block]` for an unseeded reflash.
- Home Assistant MQTT discovery: door sensor (contact, vibration, tamper, battery, voltage, low
  battery, signal) and camera (motion, tamper, battery incl. under load, low battery, camera
  picture, picture buttons), `expire_after` and availability.
- Camera support: pictures in 56-byte chunks with resend requests, block deltas spliced into the
  last picture, 640x480 and flash pictures, alarm state and picture requests over an RF downlink
  answering the camera's polls, and per-camera picture slots in PSRAM (with a 16-bit MQTT camera
  image length guard).
- Dual-CC1101 869.525 MHz picture channel (Phases A–E): optional second receive-only CC1101 on
  `CS2 = GPIO 2` (`pch cal` / `freqoffset2`), `DL_FLAG_PCH` advertisement with a per-camera miss
  detector, `0xBB`/`0xB1` picture token arbitration, rolling 7x10-min duty-cycle and band-50
  fallback tracking, `duty` / `pch` CLI commands, and Radio #2 / token / duty / fallback web portal
  tiles.
- Web portal and serial console: status, Wi-Fi/MQTT/master key settings, Wi-Fi scan, camera card;
  protected by a portal password (HTTP Basic, per-client lockout), CSRF and Host checks; a setup
  access point whose password is unique per gateway.
- Reliability: dedicated CC1101 FreeRTOS radio task (only SPI owner, PSRAM frame queue),
  `GuardedWebServer` with bounded request/write times, and a 5 s loop watchdog.
- Firmware update over Wi-Fi: `POST /api/ota` (portal password, optional MD5) or
  `868Receiver/ota_upload.py`; refused in setup-AP mode, and a new image that does not reach
  Wi-Fi within 5 min rolls back to the previous one.
- Diagnostics in Home Assistant: uptime, reset reason, free heap, and counters of received,
  authenticated, rejected and replayed packets, stale picture chunks and the last rejected ID.
- Frequency offset setting for CC1101 modules with an off crystal (`freqoffset` / `freqoffset2`).
- Built with espressif32 8.0.0 (Arduino core 3.3, ESP-IDF 5) and our own minimal static CC1101
  SPI driver (replacing `SmartRC-CC1101 3.0.2`).

### Door sensor (`VerisureDoorSensor/`, CC1110)

- Event-driven firmware: PM2 sleep, port interrupts for reed, shock and tamper, a 0.5 s tick
  (calibrated for the 36 kHz sleep clock), hourly heartbeat, watchdog, boot battery guard,
  rattling-reed exponential backoff (`2 s -> 5 min`, 10 min calm reset), and Listen-Before-Talk
  CCA (`cc1110_common/radio_cca.c`, Phase F).
- The 0.5 s tick runs on the internal RC oscillator and starts the crystal only before a packet:
  its share of the idle current fell from ~21 uA to ~4.7 uA (3.0 V, measured over 9 h; heartbeat
  drift ~+0.1 %).
- Persistent packet counter in flash; the build script seeds a reflash from the gateway's counter
  and, when flashing over USB serial, also from the device's own flash log (`0x7800-0x7FFF`, read
  with the flasher's `READ` command): the seed is `max(gateway seed, logged block + 3)`.

### Door sensor and camera (counter log)

- The flash log of the packet counter never reuses a counter value, also after a power cut during
  a flash write, a failed erase, worn cells or a missing crystal: each entry carries a 0-bit
  count check, a packet goes out only if its block is logged, and a camera picture starts only
  if its start packet is sent (emulated-flash tests in CI, bench-tested on both devices).

### Camera (`MD_CAM/`, CC1110 + Blackfin)

- New Blackfin program (`snap_link`): capture from the OV7955, JPEG encoding, colour and
  grayscale, IR flash in the dark, SDRAM full frames, block deltas.
- CC1110 alarm logic: PIR and tamper events, alarm pictures while armed, polls every 30 s armed
  and 120 s disarmed, ACK recheck poll, battery under load, Blackfin powered only for pictures.
- RF coordination and duty cycle: 869.525 MHz picture-channel switching, `0xBB`/`0xB1` picture
  token handshake, 7x10-min per-band duty-cycle self-accounting, and shared Listen-Before-Talk CCA
  (`cc1110_common/radio_cca.c`, Phase F).
- JTAG scripts to back up and write the Blackfin boot flash (converting a factory camera).

### Tools

- `build_and_flash.py` (door sensor) and `build_and_flash_md_cam.py` (camera): config.h from the
  master key, counter seed from the gateway, flashing over Wi-Fi or USB serial, `--erase` for
  debug-locked factory chips, and a check that the gateway accepts the new firmware's counter.
- `derive_key.py`: master key generation, device keys, check values.
- `release/make_release.py`: the setup package (no secrets; `--check` builds everything from it).
- Two CC flashers on one bench using the published
  [BonBear/ESP_CC_Flasher](https://github.com/BonBear/ESP_CC_Flasher) fork: an ESP32 DevKit for
  the door sensor and an ESP32-C3 Super Mini for the camera (`documentation/hardware_cc_flasher.md`),
  each with its own mDNS name.
- Windows and Linux.

### Quality

- CI on every push and pull request: gateway and both CC1110 builds (no SDCC warnings allowed),
  a key guard against real keys in the repository, `cppcheck`, `gitleaks`, the KDF test vector,
  host unit and fuzz tests of the gateway's crypto, replay filter, portal, downlink, picture
  receiver, `picture_token`, and `duty_cycle`, emulated-flash tests of the CC1110 counter log,
  pytest tests of the Python scripts, Python lint (`ruff`), a release package check, and CodeQL. `main` is protected: changes land through pull
  requests with these checks green. Dependabot for actions and Python packages.

### Known issues

- Once, after a 90 s power cut, the camera stayed awake without sending until it was reset
  (1 of 6 power cuts on 2026-11-19); since pull request #22 the watchdog starts before the start-up,
  so such a hang resets the chip.
- More in `TODO.md`, including the master key that was public in the history (change it before
  use).
