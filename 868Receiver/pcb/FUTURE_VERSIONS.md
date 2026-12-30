# Gateway PCB: ideas for future versions

Features that were considered for version 1 and postponed on purpose. Add new ideas at the end of the table.

| Feature | Postponed | Why it waits | What it needs |
| :--- | :--- | :--- | :--- |
| **DECT** (voice to SVK and Voicebox) | 2026-12-30 | Price, availability and pairing with Verisure units are unconfirmed | A DECT module, for example the DCX81-based DHAN-M (27.2 x 15.2 x 3.3 mm), one UART, an antenna |
| **Mobile modem** (4G/5G) | 2026-12-30 | Larger, more expensive and harder to solder by hand | An LTE Cat 1 module, for example A7670E (24 x 24 mm), its own 3.4-4.2 V supply for current peaks, SIM holder, antenna, subscription, a stronger USB supply, firmware for network failover |
| **PoE** | 2026-12-30 | Version 1 is powered by USB-C 5 V only | An RJ45 jack with PoE taps, a PoE controller and an isolated converter. Until then: an external PoE splitter with 5 V USB-C |

## What version 1 keeps open

- GPIO17 and GPIO18 are unused, so a DECT or mobile module can get a UART. Only one of them fits without moving other signals.

## Benefits to remember

- **Mobile modem:** the router often dies in a power cut. With a modem and the battery, the gateway can still send alarms.
