# Verisure smoke detector GW-SD3 (research)

Hardware survey, bench measurements, and reverse-engineering plan for the Verisure smoke alarm
**GW-SD3**. Detailed bench logs live in [docs/re_worksheet.md](docs/re_worksheet.md); the
cross-device overview is in [documentation/device_survey.md](../documentation/device_survey.md).

## Unit data (from the labels)

Correction 2026-11-27: Unit 1 (first unlocked unit, now parked after its TX series inductor was
knocked off) is `3EB7KFZQ`; Unit 3 (`3EA8W6D6`) is the active bench unit running OpenVerisure
firmware, and Unit 2 (`3EA8VKXK`) stays untouched as the stock reference.

| Field | Unit 1 (unlocked, parked) | Unit 2 (stock reference) | Unit 3 (bench, custom firmware) |
| :--- | :--- | :--- | :--- |
| Model | GW-SD3 "Smoke alarm device" | GW-SD3 | GW-SD3 |
| Part No | 121467 | 121467 | 121467 |
| HW / SW | 5.0 / 7.00 | 5.0 / 7.00 | not read |
| Date (YYMMDD) | 240219 | 240301 | not read |
| Serial (device ID) | 3EB7KFZQ | 3EA8VKXK | 3EA8W6D6 |
| Origin | Verisure Sàrl, Made in Japan | same | same |
| Detection | Optical, EN 14604:2005, CE 2797 | same | same |
| Battery | 1× `CR-2/3AZ` (3.0 V Li-MnO2), built-in / "replace by 2034" | same | same |

Power-off procedure printed on the label: remove the detector from the bracket and hold the front
button until the LED flashes red fast.

## Main parts

| Ref | Marking | Identification | Status |
| :--- | :--- | :--- | :--- |
| MCU/radio | `EFR32 FG14P231GG 2313B0269N` | **Silicon Labs EFR32FG14P231** Flex Gecko SoC (Cortex-M4, Sub-GHz), QFN48 | **SWD verified** (`DPIDR 0x2BA01477`, Series 1 AAP `0x26E60011` = debug-locked, unlockable) |
| HFXO crystal | `3840T` (4-pad metal can) | 38.400 MHz HFXO routed to EFR32 pins 10–11 (`HFXTAL_N`/`_P`) | Visually traced |
| LFXO crystal | `A320L` (2-pad brown) | 32.768 kHz LFXO routed to EFR32 pins 35–36 (`PB14`/`PB15`) | Visually traced |
| `IC6` | `winbond 25Q16JLNIG 2323` (SOIC-8) | Winbond **W25Q16JL**, 16 Mbit (2 MiB) SPI NOR flash (2.3–3.6 V, power-gated 0 V in idle) | **DMM mapped** to back pads `51` (`DO`), `52` (`CLK`), `53` (`DI`), `54` (`/CS`), `60` (`VCC`/`/WP`/`/HOLD`) |
| `IC81` | `C4660 224KU` (16-pin) | **Optical chamber front end**: drives `LED81` (pin 16) and reads `PD81` (pins 9–11); pins 6/7/8/12/13/14 go to `IC301` (12/13 = `IC301` 27/28, 14 = `IC301` 19/20/29), pin 14 to EFR32 `PB13` | **DMM mapped**, stock sequence captured (see `docs/re_worksheet.md` section 7a) |
| `IC301` | `304A 029J 363` (QFN-32) | **Smoke controller + BTL speaker driver**: sequences the chamber through `IC81` when the EFR32 pulses `PB11` (window after every second 4 s pulse, after every pulse while smoke is present) and drives `CN301` (pins 13–14 → pad `43`, pins 15–16 → pad `42`); pins 21/22/30/31 ↔ EFR32 `PB11`/`PA4`/`PB12`/`PB13`, pin 25 = `AVDD`; pin 12 → diode (anode) → EFR32 `RESETn` (most likely the source of the low-voltage reset pulses, see firmware README); pins 5/6/10/11 are the SPI master to `IC6` (sound clips) | **DMM confirmed**; `PB12` = EFR32 -> `IC301` command UART (115200 8O1, `0x81` = play sound), `PA4` = likely busy (`docs/re_worksheet.md` section 7b); smoke report path still open |
| `CE82` | `CE82` (prev. read `CP92`, DFN-8 w/ window) | **Analog ratiometric RH sensor** (SHT3x-ARP family, open rectangular sensing die window); power-gated via `PF2` (active low), analog output on `PF3` (`RH% = -12.5 + 125 * code / 4095`, bench breath-test confirmed 2026-12-01) | **Microscope + bench confirmed** |
| `IC44` | 4-pin Hall sensor | **Ceiling-bracket tamper sensor**: `AVDD` -> `YK` load switch (`PD11`, pin 20, active low) -> `TPR` pad -> `IC44` VDD; `IC44` OUT -> `TP77` -> `PD12` (pin 21, push-pull: `1` = mounted/OK, `0` = tamper, settles `< 1.9 ms`) | **DMM + SWD confirmed** (2026-12-01) |
| 6-pin near `IC81` | `PC41 351 APBP` | Likely boost converter or LDO feeding the 100 µF `107 6.38` rail | Assumption |
| 6-pad metal lid | `341 ZF` | **EPCOS/TDK 868 MHz SAW bandpass filter** between EFR32 `SUBGRF` (pins 13–16) and U.FL / wire antenna | Visually traced |
| Speaker & `CN301` | `M36BN20-A 8Ω 0.5W` | 36 mm 8 Ω dynamic speaker plugged into 3-pin JST `CN301` (outer 2 pins used) | **Confirmed** (`CN301` → `IC301`) |
| Optical chamber | black disc (`LED81`, `PD81`) | Photoelectric smoke chamber; **`LED81`** anode via a diode to `BAT+`, cathode → `IC81` pin 16; **`PD81` → `IC81`** pins 9–11 | **DMM confirmed** |
| Power pads | `01`/`03`/`29`, `02`/`04`/`27`, `VCC`, `VCA` | `01`/`03`/`29` = `BAT+`, `02`/`04`/`27` = `GND`, `VCC` = 3.0 V always-on, `VCA` = 0 V in idle | **DMM & voltage confirmed** |
| `LED41` / `LED42` / `LED43` | under curved reflector mask | `LED41` and `LED42` populated with SOT-23 drivers (`44`/`YK`); `LED43` unpopulated. Green = EFR32 `PD13`, red = `PD15` (active high); they light only while `PF2` is low (the `PF2` load switch feeds their rail, see `CP92`). Which of the two is green is not mapped yet | **Bench confirmed** (2026-11-29) |
| `R1` + `R56` | `270` 2512 (27 Ω) ×2 | 27 Ω ∥ 27 Ω = 13.5 Ω (measured 14 Ω) to `BAT+`; switched to GND by a 3-pin SOT-23 MOSFET whose gate is EFR32 `PC6` via 9 kΩ = **~222 mA battery load test** (not the IR LED) | **DMM confirmed** |
| Test button | — | GND ↔ EFR32 pin 25 (`PA0`, back pad `SW`) via 22 Ω, external pull-up = active low; stock firmware needs a ~10 s hold | **DMM confirmed** |
| PCB | `K2226`, UL `94V-0` | 4-layer board | Confirmed |

## Radio & custom firmware readiness

**Bench-confirmed 868.950 MHz compatibility (2026-11-26):** powering the stock GW-SD3 at 3.0 V
produced **3 boot frames** received directly by the OpenVerisure gateway (`CC1101#1`,
**868.950 MHz, 2-FSK, 38.4 kBaud, sync `D3 91`**) at **-55 dBm** (LQI 51–57):

```
EC F1 {0D,19,05} 91 FF DD 84 DB 15 85 2D B0 B1 DB BF F4 4C 62 28 DF
```

Silicon Labs' public `SiliconLabs/gecko_sdk` (`v4.4.6` LTS) provides both the exact CMSIS device
headers (`efr32fg14p231f128gm48.h` / `efr32fg14p231f256gm48.h`) and the precompiled GCC RAIL
library (`librail_efr32xg14_gcc_release.a`), enabling clean bare-metal + RAIL builds with
`arm-none-eabi-gcc` both locally and in CI.

## Debug / programming header & SWD status

A staggered 2×4 group of round pogo pads on the back matches 8 holes in the plastic base (and pads
`01`/`02` match the 2 power holes next to the battery bay):

| Pad | Confirmed EFR32 pin | Function |
| :--- | :--- | :--- |
| `CLK` | **Pin 1 (`PF0`)** | **Confirmed `SWCLK`** |
| `DIO` | **Pin 2 (`PF1`)** | **Confirmed `SWDIO`** |
| `RES` | **Pin 12 (`RESETn`)** | **Confirmed `RESETn`** |
| `SW` | **Pin 25 (`PA0`)** | GPIO input (not `SWO`): **test button**, active low (DMM confirmed) |
| `TPR` | **Pin 20 (`PD11`, via `YK` switch)** | `IC44` Hall-effect tamper VDD (`PD11` active-low load switch; `IC44` OUT -> `TP77` -> `PD12` pin 21) |
| `TXD` / `RXD` / `FIRE` | TBD | UART / fire interconnect |
| `01` / `03` / `29` | — | **`BAT+`** (3.0 V) |
| `02` / `04` / `27` | — | **`GND`** |

**SWD probe result (2026-11-26, read-only):** Raspberry Pi Debug Probe (CMSIS-DAP v2, `D` port:
Orange=`CLK`, Yellow=`DIO`, Black=`GND`) + `pyOCD 0.46.1` connected cleanly at 200 kHz with 3.0 V
supply:
- `DPIDR = 0x2BA01477` (ARM Cortex-M4 SW-DP)
- `AP 0 IDR = 0x26E60011` (Silicon Labs Series 1 **AAP** — **debug-locked**)
- Unlike the SIREN's blown MSP430 JTAG fuse, Series 1 EFR32 debug lock is **recoverable via
  `AAP DEVICE_ERASE`** using the same Raspberry Pi Debug Probe (erases stock flash and unlocks SWD
  for custom OpenVerisure firmware). `IC6` (`W25Q16JL`) has been dumped (Phase 1): it holds only
  sound data, **no firmware**, so the stock application lives only in the locked EFR32 flash and is
  lost on unlock. Keep Unit 2 (`3EA8VKXK`) untouched as a stock reference (Unit 3 `3EA8W6D6` was
  unlocked on 2026-11-29 as the active bench unit after Unit 1's TX series inductor was knocked off).
- **2026-11-26: Unit 1 (`3EB7KFZQ`) unlocked** with `AAP DEVICE_ERASE` (`AAP_CMDKEY = 0xCFACC118`,
  `AAP_CMD` bit 0, then bit 1 `SYSRESETREQ`). AP0 now reads AHB-AP `0x24770011`. DEVINFO:
  `MSIZE 0x00200100` (256 kB flash, 32 kB SRAM), `PART 0x1D3D00E7` → **`EFR32FG14P231F256GM48`**.
  The stock application on Unit 1 is gone.

## Reverse-engineering plan

1. **Phase 0 (Passive DMM & 3.0 V sniff) — DONE:** Confirmed power rails, SWD pins, `IC6` back-pad
   pinout (`51–54`/`60`), `IC301` speaker driver, `IC81`/`LED81`/`PD81` smoke chamber, `CP92`
   temp/humidity sensor, 868.950 MHz RF link, and SWD AAP status.
2. **Phase 1 (External flash & bus sniff) — `IC6` DUMP DONE:** Unit 1 `IC6` dumped in circuit
   (JEDEC `EF 40 15`, 3 identical reads). Contents: a 16-entry sound sequence table at `0x000000`
   pointing to 19 audio clips plus a repeated tone/silence pattern; `0x184000`–`0x1FFFFF` erased. No
   GBL image, no Cortex-M vector table, no text. The table holds 14 sounds (smoke alarm, gas alarm, check
   detector, test OK, chirps) in 16 languages (record 01 = Swedish) as small play/pause scripts;
   tones are 8-bit PCM at 16 kHz, voice is IMA-like 4-bit ADPCM (`docs/re_worksheet.md` section 4).
   Proposal for playing "in another room" alarms through the gateway:
   [docs/cross_room_alarm.md](docs/cross_room_alarm.md).
   Saleae sniff of the stock firmware done: `PB11` is the EFR32's chamber trigger to `IC301` (10.6 µs pulse
   every 4 s, ~1.1 s high on a test press), the test sound does not read `IC6`, and `CP92` is
   power-gated with its output on `PF3`, later found to be analog and ratiometric (see [docs/re_worksheet.md](docs/re_worksheet.md) section 7).
   On the stock unit the test sounds are commanded over a 115200 baud 8O1 UART from EFR32 `PB12`
   to `IC301` (`FF` wake, `FE` sync, `81 0B 0C` chirp / `81 0C 0C` tone), with `PA4` low while the
   sound plays (section 7b).
3. **Phase 2 (OpenVerisure firmware & HA integration) — IN PROGRESS:** Unit 1 unlocked and the
   RF firmware in [firmware/](firmware/README.md) sends authenticated OpenVerisure
   packets (door-sensor format, persistent counter, smoke types `0x5C`–`0x5F`) that the gateway
   publishes on MQTT (bench-verified on `3EA8W6D6`). Working and bench-verified: 1 h heartbeat,
   test-button events (press/release, three repeats each), two-way WOR wake (`869.525 MHz`) +
   encrypted downlink `IC301` sound playback + cross-room alarm, `IC44` Hall-effect tamper
   (`PD11`/`PD12`, 5 s poll, 30 ms debounce, anti-flood backoff), `CE82` relative humidity (`0x5F`),
   and EFR32FG14 factory-calibrated die temperature (`0x5E`). Steady-state EM2 on `3EA8W6D6`
   (`3.0 V`, no probes) measures **`5.72 µA` mean** (`fast_wake` OFF) or **`13.29 µA` mean**
   (`fast_wake` ON, ~0.95 s WOR), both with `1.7 µA` floor and 5 s `IC44` tamper poll. A board-side supervisor pulls `RESETn` low below ~2.65 V (1 ms pulses)
   and holds it low below ~2.3 V. Remaining: wire the automatic optical smoke chamber result path
   (`PB11` / `IC301 -> EFR32`, paused pending test spray).

## Photos

Photos (EXIF stripped) live in [docs/images/](docs/images/):

* [docs/images/smoke_board_front.jpg](docs/images/smoke_board_front.jpg): component side, with the wire antenna.
* [docs/images/smoke_board_back.jpg](docs/images/smoke_board_back.jpg): back side with the optical chamber and the debug/test pads.
* [docs/images/smoke_board_back_in_housing.jpg](docs/images/smoke_board_back_in_housing.jpg): back side in the housing, with the 8 Ω speaker, `LED81`, `PD81`, and `R56`.
* [docs/images/smoke_closeup_efr32.jpg](docs/images/smoke_closeup_efr32.jpg): the EFR32FG14P231GG and its crystals (`3840T`, `A320L`).
* [docs/images/smoke_closeup_ic81_ic301.jpg](docs/images/smoke_closeup_ic81_ic301.jpg): `IC81` (`C4660`), `IC301` (`304A`), and `PC41`.
* [docs/images/smoke_closeup_ic6_flash.jpg](docs/images/smoke_closeup_ic6_flash.jpg): `IC6` Winbond `W25Q16JL` SPI flash.
* [docs/images/smoke_closeup_debug_header.jpg](docs/images/smoke_closeup_debug_header.jpg): the 8 debug pads (`CLK`, `SW`, `RES`, `RXD`, `TXD`, `TPR`, `DIO`, `FIRE`).
* [docs/images/smoke_base_battery_bay.jpg](docs/images/smoke_base_battery_bay.jpg): the base with the `CR-2/3AZ` battery bay and the 2 + 8 factory jig holes.
* [docs/images/smoke_micro_cp92_sensor.jpg](docs/images/smoke_micro_cp92_sensor.jpg): microscope shot of `CE82` (prev. read `CP92`, SHT3x-ARP analog ratiometric RH sensor) showing the open silicon sensing window.
* [docs/images/smoke_micro_ic81.jpg](docs/images/smoke_micro_ic81.jpg): microscope shot of `IC81` (`C4660 224KU`, optical smoke AFE).
* [docs/images/smoke_micro_ic301.jpg](docs/images/smoke_micro_ic301.jpg): microscope shot of `IC301` (`304A 029J 363`, audio/voice + BTL speaker driver).
* [docs/images/smoke_speaker_m36bn20a.jpg](docs/images/smoke_speaker_m36bn20a.jpg): 36 mm 8 Ω 0.5 W dynamic speaker `M36BN20-A` (plugs into `CN301`).
