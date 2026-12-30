# Verisure Sub-1GHz & Home Assistant Gateway – Documentation

Welcome to the technical documentation for reverse-engineering and integrating **Verisure Sub-1GHz devices (868.950 MHz): door/window sensors, motion cameras (`GW MD CAM2`), sirens (`GW-SI`), and smoke detectors (`GW-SD3`)** into **Home Assistant** via a custom-built **ESP32-S2 Gateway** with MQTT Auto-Discovery.

---

## 📁 Documentation Overview

| Document | Description |
| :--- | :--- |
| [**1. Gateway Hardware & Wiring**](hardware_gateway_esp32s2.md) | LOLIN S2 Mini (ESP32-S2) to CC1101 SPI, pinout, ADC1 vs ADC2 Wi-Fi interference analysis, and wiring diagram. |
| [**2. CC-Flasher & Programming**](hardware_cc_flasher.md) | ESP32 CC-Flasher to the CC1110 debug header of the door sensor (J2) and the camera, pinout, troubleshooting, and automated flashing. |
| [**3. Verisure Sensor Hardware (CC1110F32)**](verisure_sensor_hardware.md) | Door sensor PCB mapping: Reed switch, shock sensor, tamper button (P0_1), LEDs, 27 MHz crystal, and SAW filter. The camera hardware is described in [MD_CAM/README.md](../MD_CAM/README.md). |
| [**4. Protocol, RF & Cryptography**](cryptography_and_protocol.md) | 868.950 MHz 2-FSK, register configuration (FSCAL0/PA_TABLE0), AES-128 KDF key derivation, packet format, and replay protection. |
| [**5. Home Assistant & MQTT Integration**](homeassistant_mqtt.md) | MQTT Auto-Discovery architecture, entity definitions for the door sensor, the camera and the gateway, picture and alarm topics, LWT, and Gateway Web Dashboard. |
| [**6. Master Key Rotation**](master_key_rotation.md) | Step-by-step replacement of the master key: gateway NVS key, regenerating every `config.h`, reflashing with counter seeding, clean-up. |
| [**7. Gateway PCB**](../868Receiver/pcb/README.md) | Custom single-board gateway (ESP32-S3, two CC1101, Ethernet, battery backup): design files, parts list and soldering guide. Not built yet. |

---

## Where to start

The system overview, the parts list and the setup steps are in the main
[README](../README.md#setup-step-by-step); each device has its own README
([gateway](../868Receiver/README.md), [door sensor](../VerisureDoorSensor/README.md),
[camera](../MD_CAM/README.md), [siren](../SIREN/firmware/README.md),
[smoke detector](../SMOKE_DETECTOR/firmware/README.md)). The documents above are the reference behind them.
`VOICEBOX/` and the historical logs in `MD_CAM/docs/` are device research notes, not setup instructions.
