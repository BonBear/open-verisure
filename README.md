# Verisure Sub-1GHz Sensors & Home Assistant Gateway

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![PlatformIO](https://img.shields.io/badge/PlatformIO-ESP32--S2-orange.svg)](https://platformio.org/)
[![SDCC](https://img.shields.io/badge/Compiler-SDCC%208051-blue.svg)](https://sdcc.sourceforge.net/)
[![Home Assistant](https://img.shields.io/badge/Home%20Assistant-MQTT%20Discovery-41BDF5.svg)](https://www.home-assistant.io/)
[![Sub-1GHz](https://img.shields.io/badge/RF-868.950%20MHz-green.svg)](https://www.ti.com/product/CC1101)

Repurpose **Verisure Sub-1GHz (868.950 MHz) alarm hardware** with open-source firmware and bridge
it into **Home Assistant** through an **ESP32-S2 + CC1101 gateway**: local, no cloud, no subscription.

> [!NOTE]
> **Reducing e-waste:** the project started as a way to give leftover alarm
> hardware a second life instead of throwing it away. The devices become reliable, local and
> subscription-free parts of the smart home.

---

## Components

| Component | Folder | Hardware | Status |
| :--- | :--- | :--- | :--- |
| **Gateway** | [`868Receiver/`](868Receiver/README.md) | LOLIN S2 Mini (ESP32-S2) or ESP32-S3 + CC1101 868 MHz | ✅ Working: decrypts sensors, standalone `AlarmEngine`, MQTT/HA `alarm_control_panel` & auto-discovery, 4-tab web portal, camera/siren/smoke downlink, cross-room alarm, picture reassembly, E2E AES-256-GCM crypto |
| **Door / window sensor** | [`VerisureDoorSensor/`](VerisureDoorSensor/README.md) | Verisure `GW-MC-SHOCK`, TI CC1110F32 | ✅ Working: contact, shock, tamper, battery; PM2 sleep (HS RC 0.5 s tick), events verified |
| **Motion camera** | [`MD_CAM/`](MD_CAM/README.md) | Verisure `GW MD CAM2`: CC1110F32 + Blackfin BF512 + OV7955 + IR flash + PIR | ✅ Working: alarm pictures, deltas, IR flash in the dark, PM2 sleep; e2e verified |
| **Siren** | [`SIREN/`](SIREN/README.md) | Verisure `GW-SI`: TI MSP430F149 + CC1101 (26 MHz) + OKI L22901-707 | ✅ Working: RF telemetry, downlink `0xA0`/`0xA1`, 6 HA tones (`alarm`, `ding_dong`, `chime`, `double_beep`, `beep`, `tone`), optional CC1101 WOR ~1 s "Fast Wake (Doorbell)" mode (`~21 µA` WOR / `7.6 µA` SPWD), full-volume `CN2` piezo horn + `P1.7` HV boost bench-verified |
| **Smoke detector** | [`SMOKE_DETECTOR/`](SMOKE_DETECTOR/README.md) | Verisure `GW-SD3`: Silicon Labs EFR32FG14P231 (RAIL) + W25Q16JL + `IC301`/`IC81` optical chamber + `CE82` RH + `IC44` Hall tamper | 🚧 In progress: heartbeats (1 h), test-button events, `IC44` Hall-effect tamper, `CE82` relative humidity (`0x5F`), EFR32FG14 die temperature (`0x5E`), battery, watchdog, two-way WOR + encrypted downlink playback (selectable `IC301` voice language 0–15) + cross-room alarm, EM2 sleep (`5.7 µA` / `13.3 µA` with `fast_wake` ON, `1.7 µA` floor); automatic optical smoke trigger remaining |
| **Siren Voice Keypad** | [`SirenVoiceKeypad/`](SirenVoiceKeypad/README.md) | Verisure `GW-SVK`: Silicon Labs EFR32BG13P532 + Si4463 (26 MHz) + MSP430FR2675 CapTIvate + 2× IS31FL3235A + NXP NFC + GD25Q128EWIG | 🔬 Research: Phase 1 & 2 read-only complete — 868.950 MHz 2-FSK (`D3 91`) confirmed, `Si4463` SPI decoded, `MSP430FR2675` keypad I2C (`0x0A`) cracked, `EFR32BG13` SWD verified (`DPIDR 0x2BA01477`, AAP `0x26E60011`) |
| **Voicebox** | [`VOICEBOX/`](VOICEBOX/README.md) | Verisure `GW-AUD-VB`: MSP430 + Si4460 | 🔬 Research: photo-based hardware survey, bench measurements pending |

---

## System architecture

```mermaid
flowchart LR
    subgraph DOOR["Door sensor (CC1110)"]
        D["Reed / shock / tamper\nbattery ADC"] --> DA["AES-128\n(device key)"]
    end
    subgraph CAM["Motion camera"]
        PIR["PIR"] --> CC["CC1110\n(radio, power, alarm logic)"]
        BF["Blackfin BF512\nOV7955 sensor, JPEG,\ndeltas, IR flash"] <-->|"software SPI"| CC
    end
    subgraph SIREN["Siren (MSP430F149 + CC1101)"]
        SR["Tamper / battery\nOKI L22901-707 audio"] --> SA["AES-128\n(device key)"]
    end
    subgraph SMOKE["Smoke detector (EFR32FG14)"]
        SM["Test / tamper / RH / temp\nIC301 voice & alarm"] --> SMA["AES-128\n(device key)"]
    end
    subgraph GW["Gateway (ESP32-S2 + CC1101)"]
        RX["58-byte RX frames\nsoftware CRC"] --> DEC["AES-128, replay filter"]
        DEC --> IMG["Picture reassembly\n(deltas spliced)"]
        DEC --> MQ["MQTT + HA discovery"]
        IMG --> MQ
        MQ --> DL["Downlink:\nalarm, picture, siren & smoke"]
    end
    DA -.->|"24-byte packets"| RX
    CC -.->|"24-byte telemetry/poll\n56-byte picture packets"| RX
    SA -.->|"24-byte telemetry/poll"| RX
    SMA -.->|"24-byte telemetry/poll"| RX
    DL -.->|"24-byte answer to each poll"| CC
    DL -.->|"24-byte answer / WOR wake"| SA
    DL -.->|"24-byte answer / WOR wake"| SMA
    MQ <-->|"MQTT"| HA["Home Assistant"]
```

All devices send on **868.950 MHz, 38.4 kBaud 2-FSK**. Every packet starts with the device ID in
plain text, followed by AES-128 with a per-device key derived from one master key.

---

## Repository structure

```text
├── 868Receiver/          Gateway firmware (PlatformIO, ESP32-S2 / ESP32-S3) → 868Receiver/README.md
├── cloud/worker/         Zero-knowledge Cloudflare Worker + Durable Object
│                         E2E relay and FCM v1 push bridge                 → cloud/worker/README.md
├── android/              Native Android / Kotlin + Jetpack Compose alarm
│                         app (E2E AES-256-GCM, USAGE_ALARM breakthrough)  → android/README.md
├── VerisureDoorSensor/   Door/window sensor firmware (SDCC, CC1110),
│                         build_and_flash.py, docs                         → VerisureDoorSensor/README.md
├── MD_CAM/               Motion camera: CC1110 firmware, Blackfin program,
│                         JTAG tools, e2e test, docs                       → MD_CAM/README.md
├── cc1110_common/        CC1110 code shared by both firmwares (AES, clocks, sleep timer, counter log)
├── common/               Code shared by every device firmware (uplink packet plaintext)
├── SIREN/                Siren firmware (PlatformIO, MSP430F149),
│                         hardware docs, photos                            → SIREN/README.md
├── SMOKE_DETECTOR/       Smoke detector: EFR32FG14 firmware (make + RAIL),
│                         hardware docs, photos                            → SMOKE_DETECTOR/README.md
├── SirenVoiceKeypad/     Siren Voice Keypad research: hardware survey,
│                         bench worksheet, photos                          → SirenVoiceKeypad/README.md
├── VOICEBOX/             Voicebox research: hardware survey, RE worksheet → VOICEBOX/README.md
├── tools/                Host & bench tools (CC1101 SPI decoder,
│                         ESP32-C3 MSP430 ROM BSL flasher, photo prep)     → tools/esp32_msp430_bsl/README.md
│                         Otii Arc power on/off from a script              → tools/otii/README.md
├── documentation/        Shared docs: protocol & crypto, CC flasher, gateway hardware, HA/MQTT
├── derive_key.py         Master key generation and per-device key derivation (KDF)
├── cc1110_tools.py       Shared by the CC1110 flash scripts: config.h, counter seed, serial flashing
├── monitor.py            Gateway serial monitor
├── port_selector.py      Serial port discovery used by the scripts (COMx / /dev/tty*)
├── requirements.txt      Python packages for the scripts
└── AGENTS.md             Roles and quality gates for the AI agents working on the project
```

---

## What you need

| Part | Used for | Notes |
| :--- | :--- | :--- |
| WEMOS LOLIN S2 Mini (ESP32-S2) | Gateway | USB-C, native USB serial |
| CC1101 868 MHz module | Gateway radio | Wired to GPIO 3/5/7/9 ([868Receiver/README.md](868Receiver/README.md)); a straight ~8 cm wire antenna works much better than the helical spring |
| ESP32 DevKit (or ESP32-C3 Super Mini) | ESP_CC_Flasher (CC1110 sensors) or `tools/esp32_msp430_bsl/` (MSP430F149 siren) | Needed once per sensor; jumper wires or pogo pins for the debug header / BSL pads |
| FT232H USB board | Camera only: the Blackfin's boot flash over JTAG (header J5) | Needed once per camera |
| Home Assistant with an MQTT broker (Mosquitto) | Entities, automations | MQTT discovery, no YAML |
| Verisure GW-MC-SHOCK / GW MD CAM2 / GW-SI / GW-SD3 | The devices | Their 8-character ID is on the label |

Software: Python 3.10+ (CI tests 3.12; `pip install -r requirements.txt`, which includes
[PlatformIO](https://platformio.org/)), [SDCC](https://sdcc.sourceforge.net/) 4.5 or newer for the
CC1110, and for the camera the ADI Blackfin GCC toolchain. The scripts run on Windows and Linux
([Linux setup](#linux-setup)).

## Setup, step by step

1. **Master key.** One 128-bit key ties the gateway to every device (each device key is derived
   from it and the device's ID). Generate it and keep it secret:
   ```bash
   python derive_key.py --generate-master
   cp 868Receiver/src/secrets.h.example 868Receiver/src/secrets.h
   ```
   Put the key in `868Receiver/src/secrets.h` as `MASTER_KEY_HEX` (git-ignored). That is all the
   file needs: Wi-Fi, MQTT and the web portal password are optional there and can be set on the
   gateway's page instead. Never keep the example key of `secrets.h.example`: it is public.
2. **Gateway.** Wire the CC1101 to the S2 Mini ([868Receiver/README.md](868Receiver/README.md)) and
   flash it:
   ```bash
   pio run -d 868Receiver -t upload
   ```
   Without Wi-Fi settings it opens the access point `Verisure-Gateway`; its password is unique per
   gateway and shown on the serial console (at boot, every minute, and with `appass`). Set
   Wi-Fi and MQTT on its page, `http://192.168.4.1`. The first save also needs a web portal
   password (8-64 characters). Afterwards the page is at `http://verisure-gateway.local` and the
   browser asks for that password (any user name). For a gateway that is already on Wi-Fi without
   one, set it on the serial console: `portalpass <password>`. The serial console (`help`) also
   shows the status and the key's check value.
3. **Flasher.** Build [BonBear/ESP_CC_Flasher](https://github.com/BonBear/ESP_CC_Flasher) (fork
   of `atc1441/ESP_CC_Flasher`) for the ESP32 and wire it to the device's debug header
   ([documentation/hardware_cc_flasher.md](documentation/hardware_cc_flasher.md)). The scripts use
   it over Wi-Fi (`http://cc.local`, default) or over its USB serial port (`--serial`, using
   `serial_cmd.cpp`).
   **Never power the camera from the flasher's 3V3.**
4. **First door sensor.** With the ID from its label (the key comes from `secrets.h`):
   ```bash
   python VerisureDoorSensor/build_and_flash.py --id "2JHL 2MVN"                 # over Wi-Fi
   python VerisureDoorSensor/build_and_flash.py --id "2JHL 2MVN" --serial COM12  # over USB serial
   ```
   A factory sensor's CC1110 is debug-locked, so its first flash needs `--erase`: the chip erase
   wipes the factory firmware for good (it cannot be read back). The script asks the gateway for
   the sensor's last packet counter before flashing; if `verisure-gateway.local` does not
   resolve, add `--gateway http://<gateway-ip>`.
   Details: [VerisureDoorSensor/README.md](VerisureDoorSensor/README.md).
5. **Camera (optional).** A factory camera needs its CC1110 flashed first, like the door sensor
   and also with `--erase` (`MD_CAM/build_and_flash_md_cam.py --id ... --erase`), and then its
   Blackfin boot flash written once over JTAG: [MD_CAM/README.md](MD_CAM/README.md).
6. **Home Assistant.** Each device appears under *Settings → Devices & services → MQTT* with its
   first packet (a door sensor: open/close it or press the tamper switch; the camera polls every
   ~2 minutes). Arm and disarm with the alarm panel (`verisure/alarm/panel/set`);
   in `external` alarm mode with `verisure/alarm/set` (`ON`/`OFF`):
   [documentation/homeassistant_mqtt.md](documentation/homeassistant_mqtt.md).

---

## Linux setup

The scripts and builds work on Linux as well as Windows (verified in WSL2 Ubuntu 26.04 with SDCC
4.5 and PlatformIO 6.2 on 2026-11-18; a native Linux machine has not been tested yet):

```bash
sudo apt install sdcc python3-venv
python3 -m venv ~/vs-venv && ~/vs-venv/bin/pip install -r requirements.txt
source ~/vs-venv/bin/activate
sudo usermod -aG dialout $USER     # serial port access; log out and in again
```

* SDCC must be 4.5 or newer (`sdcc --version`). Ubuntu 26.04 packages 4.5, but Ubuntu 24.04's
  `apt install sdcc` gives 4.2: there, install the Linux binary from
  [sdcc.sourceforge.net](https://sdcc.sourceforge.net/) instead.
* Serial ports are `/dev/ttyACM0` (the gateway, ESP32-S2 native USB) and `/dev/ttyUSB0` (the
  CP210x on the flasher) instead of `COM9`/`COM12`. The camera tests find the gateway by its USB
  ID; the other scripts take `--port`/`--serial` or show a port list.
* In WSL2, attach the boards from Windows with
  [usbipd-win](https://github.com/dorssel/usbipd-win): `usbipd attach --wsl --busid <id> --auto-attach`.
  An attached board is not available to Windows at the same time.
* The Blackfin tools (`MD_CAM/blackfin/`) are needed once to convert a factory camera and then
  only to change the camera's image program.
  `build_ldr.py` finds `bfin-elf-gcc` through `BFIN_TOOLCHAIN` or `PATH`; the JTAG scripts are
  written for Git Bash on Windows with the JTAG proxy in WSL.

---

## Flasher wiring

Both CC1110 boards use TI's 2-wire debug interface (`DD`, `DC`, `RESET_N`). The GPIOs are those
set in `ESP_CC_Flasher/src/main.h` for an ESP32 DevKit (ESP32-C3: DC = GPIO 3, DD = GPIO 4,
RESET = GPIO 1).

| ESP32 flasher | Door sensor `J2` | Camera `J6` | Signal |
| :--- | :--- | :--- | :--- |
| GND | `J2-7` | `J6-5` | Ground |
| GPIO 23 | `J2-4` | `J6-2` | `DD` (debug data, `P2_1`) |
| GPIO 19 | `J2-5` | `J6-3` | `DC` (debug clock, `P2_2`) |
| GPIO 33 | `J2-6` | `J6-4` | `RESET_N` |
| 3V3 | `J2-3` (only if no battery) | **do not connect** | Target power |

Pin 1 of `J2` is the square pad with a white dot. Rules:

* **Camera power:** use its batteries or a bench supply/Otii at 3.0 V on the `VBAT` pad, never the
  flasher's 3V3. The camera's inrush (~0.9 A for ~1 ms) drops the flasher's USB connection, and the
  Blackfin draws 170-190 mA with peaks above 0.5 A. `J6-1` sits behind 1 kOhm and is not a supply pin.
* **Power the flasher over USB first,** then connect it: an unpowered flasher holds `RESET_N` low.
* One target at a time. Details:
  [documentation/hardware_cc_flasher.md](documentation/hardware_cc_flasher.md).

---

## Security

* **AES-128** on every packet, hardware AES on the CC1110 and mbedTLS on the gateway.
* **Per-device keys:** `DeviceKey = AES(MasterKey, Pad16(DeviceID))`; one compromised device does
  not expose the others.
* **Authentication:** decrypted packets must contain the magic bytes `VS` and echo the device ID.
  Camera picture chunks are AES-CBC without a MAC: someone in radio range cannot read the
  pictures, but can corrupt them, because a modified copy of a real chunk still passes the
  gateway's checks.
* **Replay protection:** every device sends a 32-bit packet counter that
  survives resets (its upper part is logged in flash; the gateway keeps the last value in NVS),
  so the gateway accepts only newer packets. Downlink answers echo the poll's counter, so
  a recorded answer never fits again.
* **No secrets in git:** `secrets.h` and `config.h` are git-ignored. See [SECURITY.md](SECURITY.md).

---

## Documentation

* [Protocol, RF & cryptography](documentation/cryptography_and_protocol.md)
* [Gateway hardware & wiring](documentation/hardware_gateway_esp32s2.md)
* [CC-Flasher wiring (door sensor J2, camera J6)](documentation/hardware_cc_flasher.md)
* [Home Assistant & MQTT](documentation/homeassistant_mqtt.md)
* [Door sensor hardware](documentation/verisure_sensor_hardware.md)
* [Camera protocol as implemented](MD_CAM/docs/Camera_protocol.md)
* [Master key rotation](documentation/master_key_rotation.md)

---

## Contributing

Contributions are welcome, especially support for more Verisure Sub-1GHz devices (smoke
detectors, keypads, sirens, water leak sensors). See [CONTRIBUTING.md](CONTRIBUTING.md).

## License & disclaimer

[MIT License](LICENSE). Independent research and reverse-engineering project, not affiliated with,
authorised or endorsed by Verisure, Securitas Direct or their affiliates. Product names and
trademarks belong to their owners.
