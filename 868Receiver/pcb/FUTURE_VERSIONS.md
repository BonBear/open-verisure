# Gateway PCB: ideas for future versions

Features that were considered for version 1 and postponed on purpose. Add new ideas at the end of the table.

| Feature | Postponed | Why it waits | What it needs |
| :--- | :--- | :--- | :--- |
| **DECT** (voice to SVK and Voicebox) | 2026-12-30 | Price, availability and pairing with Verisure units are unconfirmed | A DECT module, for example the DCX81-based DHAN-M (27.2 x 15.2 x 3.3 mm), one UART, an antenna |
| **Mobile modem** (4G/5G) | 2026-12-30 | Larger, more expensive and harder to solder by hand | An LTE Cat 1 module, for example A7670E (24 x 24 mm), its own 3.4-4.2 V supply for current peaks, SIM holder, antenna, subscription, a stronger USB supply, firmware for network failover |
| **PoE** | 2026-12-30 | Version 1 is powered by USB-C 5 V only | An RJ45 jack with PoE taps, a PoE controller and an isolated converter. Until then: an external PoE splitter with 5 V USB-C |
| **microSD** | 2026-12-30, removed in 1.1 | The firmware does not use it, and the flash has about 3.4 MB free for logs | A card socket and four pins (GPIO4, 5, 17 and 18 are free) |
| **Temperature and humidity sensor** | 2026-12-30, removed in 1.1 | Not needed in the gateway, and it had to be placed away from the heat of the board | SHT41 or AHT20 on I2C (GPIO43/44 are free) |

## What version 1 keeps open

- GPIO4, 5, 17, 18, 43 and 44 are unused, so a DECT and a mobile module can each get a UART.

## Benefits to remember

- **Mobile modem:** the router often dies in a power cut. With a modem and the battery, the gateway can still send alarms.
