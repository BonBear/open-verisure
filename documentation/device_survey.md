# Survey of other Verisure devices

Hardware survey of four additional Verisure devices. The **Siren (`GW-SI`)** has working
OpenVerisure firmware ([SIREN/firmware/README.md](../SIREN/firmware/README.md)), the **Smoke
detector (`GW-SD3`)** has working RF firmware in progress ([SMOKE_DETECTOR/firmware/README.md](../SMOKE_DETECTOR/firmware/README.md)),
the **Siren Voice Keypad (`GW-SVK`)** has completed Phase 1 & 2 read-only reverse engineering,
and the **Voicebox (`GW-AUD-VB`)** remains research-only. Each device has a README and a bench worksheet.

| | Smoke detector GW-SD3 | Siren Voice Keypad GW-SVK | Voicebox GW-AUD-VB | Siren GW-SI |
| :--- | :--- | :--- | :--- | :--- |
| Folder | [SMOKE_DETECTOR](../SMOKE_DETECTOR/README.md) | [SirenVoiceKeypad](../SirenVoiceKeypad/README.md) | [VOICEBOX](../VOICEBOX/README.md) | [SIREN](../SIREN/README.md) |
| Worksheet / notes | [re_worksheet.md](../SMOKE_DETECTOR/docs/re_worksheet.md) | [re_worksheet.md](../SirenVoiceKeypad/docs/re_worksheet.md) | [re_worksheet.md](../VOICEBOX/docs/re_worksheet.md) | [hardware_pinout_and_measurements.md](../SIREN/docs/hardware_pinout_and_measurements.md) |
| Maker | Made in Japan (PCB K2226) | Telecom Design, France (PCB `SVK_V13L`) | Panasonic, Japan (PCB K1969-1) | Panasonic, Japan (PCB M1765-1) |
| MCU | Silicon Labs EFR32FG14P231 (Cortex-M4) | Silicon Labs EFR32BG13P532 (Cortex-M4F) + TI MSP430FR2675 (CapTIvate touch) | TI MSP430F5435A | TI MSP430F149 Rev S |
| Sub-GHz radio | integrated in EFR32 (**868.950 MHz 2-FSK 38.4 kBaud `D3 91` confirmed**) | Silicon Labs Si4463 rev C2A, 26 MHz XTAL (**868.950 MHz 2-FSK `D3 91` confirmed**) | Silicon Labs Si4460 (assumed) | TI CC1101 (26 MHz XT1) |
| Other radio | none expected (P231 = sub-GHz only) | EFR32BG13 2.4 GHz BLE + NXP 13.56 MHz NFC/RFID + shielded voice module | DSP Group DCX81 (DECT voice SoC) | none |
| External flash | Winbond W25Q16JL (16 Mbit, 2.3–3.6 V, power-gated; back pads `51–54`/`60`) | GigaDevice GD25Q128EWIG (128 Mbit, 3.3 V, shared SPI with Si4463) + MX25 (1.8 V, by shield) | Winbond W25Q16DW (16 Mbit, 1.8 V) | none |
| Audio | `M36BN20-A` 8 Ω speaker (`CN301`) driven BTL by `IC301` (`304A`) | Large front speaker (2-pin JST) + MEMS microphone | 2x 8 Ω speakers, MEMS microphone | OKI L22901-707 + IC5/IC9 H-bridge piezo horn (`CN2`) |
| Other sensors | optical smoke chamber (`LED81`/`PD81` on `IC81`, sequenced by `IC301`), `CE82` (prev. read `CP92`) analog ratiometric RH, `IC44` Hall-effect tamper, EFR32FG14 die temperature | Capacitive touch keypad (`MSP430FR2675` over I2C `0x0A`), 2× `IS31FL3235A` I2C LED drivers, NXP NFC/RFID, plunger tamper switch | PIR | thermistor (`TH1`), tamper switch (`SW1`) |
| Debug | `CLK`/`DIO`/`RES` (`PF0`/`PF1`/`RESETn`) verified: `DPIDR 0x2BA01477`, AAP `0x26E60011` (locked, unlockable via Pi Debug Probe) | `TC-Left` Pad 3/7/5 (`PF0`/`PF1`/`GND`) verified: `DPIDR 0x2BA01477`, AAP `0x26E60011` (locked, unlockable via Pi Debug Probe) | unlabelled pogo cluster (JTAG/SBW to find) | JTAG fuse blown (`TP61–64`/`TP5`); flashed via ROM BSL (`tools/esp32_msp430_bsl/`) |
| Bench recipes | [bench_recipes.md](bench_recipes.md) §1, §2 | §1, §2 | §2, §3, §4 | §3, §4 (firmware working) |
| Battery | 1× `CR-2/3AZ` 3.0 V (built in, not replaceable) | 6× AAA in 3S2P (`4.5 V` DC) | 3× `CR-2/3AZ` (`SH384552520`) 3.0 V | 3x parallel `CR-2/3AZ` 3 V (`CN5`–`CN7`) |

## What the photos already tell

- None of the three uses the CC1110 SoC of the door sensor and the camera. The siren uses the same
  CC1101 as our gateway, and both the siren and smoke detector are confirmed on 868.950 MHz. The
  voicebox uses a Silicon Labs Si4460 radio (868.950 MHz still to be confirmed on the bench).
- The smoke detector is the easiest place to start: its SWD and UART pads are labelled, and it has a
  standard Cortex-M debug port.
- The MSP430 boards (siren, voicebox) need the JTAG pads found by continuity first. The siren's
  `MSP430F149` supports **4-wire JTAG only** (no SBW, so a LaunchPad eZ-FET will not work on it —
  it needs a 4-wire JTAG probe such as TI `MSP-FET` / Olimex `MSP430-JTAG-TINY-V2`, or a custom
  ESP32 SLAU320 replicator). The voicebox's `MSP430F5435A` also supports SBW (LaunchPad eZ-FET).
  Their BSL is not a read path: a wrong password mass-erases the flash. Until JTAG access is ready,
  stick to SPI sniffing, the external flash and the radio.
- Procedures, pinouts and the list of actions that can erase a unit are in
  [bench_recipes.md](bench_recipes.md).

## Suggested bench order

1. Smoke detector: power, GND, SWD connection test, lock state. Then listen with the gateway and an
   SDR while pressing the test button.
2. Siren: crystal frequency (26 or 27 MHz), sniff the MSP430–CC1101 SPI at power-up to get the
   register setup, then capture the hub's trigger command.
3. Voicebox: find the MSP430 JTAG pads, dump the W25Q16DW (1.8 V), and check whether the DCX81 is
   used as a DECT radio.

## Photo requests

Parts that cannot be identified from the current photos are listed as a checklist in the
[voicebox README](../VOICEBOX/README.md#photo-requests) (smoke detector parts are already mapped in
[SMOKE_DETECTOR/README.md](../SMOKE_DETECTOR/README.md)).
Take the new photos, put them in the device's folder, tick the item and the survey is updated from
them.

How to get a readable chip marking:

- Shoot straight on, close, with the phone's macro mode or 2x zoom rather than digital zoom.
- Light from a low angle (a torch held to the side): laser-etched markings show up in raking light,
  while direct light or the flash only gives glare.
- One part per photo, in focus; take two or three with the light from different sides.
- Put a ruler or calliper in the picture when a size or a pitch matters.
- No need to strip metadata yourself: it is removed (and the photos downscaled) before they are
  committed.

Photos of the new devices were stripped of GPS/EXIF metadata and downscaled to 3264 px before they
were committed.
