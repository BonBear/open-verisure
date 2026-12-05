# Verisure Siren Voice Keypad GW-SVK (research)

Photo-based hardware survey and reverse-engineering plan for the Verisure Siren Voice Keypad
**GW-SVK** (before DMM/bench measurements). Bench measurements go in
[docs/re_worksheet.md](docs/re_worksheet.md); the cross-device overview is in
[documentation/device_survey.md](../documentation/device_survey.md).

Everything below comes from the photos in [docs/images/](docs/images/) and visual PCB inspection. "Confirmed" means
the marking, silkscreen, or physical part can be read directly; everything else is marked as an
assumption to verify on the bench.

## Unit data (from the label)

| Field | Value |
| :--- | :--- |
| Model | `GW-SVK` (Siren Voice Keypad) |
| Serial (device ID) | `2F48 ZCN4` |
| Part No / Date | `131179 5B 01` / `240106` |
| Certifications | EN 50131-3 / EN 50131-4 Class II, Grade 2; EN 50131-6 PS Type C; SSF 1014 Larmklass R |
| Maker | Telecom Design (Canéjan, France), Manufactured in China |
| Power | `4.5 V` DC (3× 1.5 V batteries) |
| PCB | `SVK_V13L 20210625`, date code `4823` (week 48, 2023) |

## Main parts

| Ref | Marking | Identification | Status |
| :--- | :--- | :--- | :--- |
| Main MCU | `EFR32 BG13P532HG 2337D010JN` (QFN-48) | **Silicon Labs EFR32BG13P532F512GM48** (Blue Gecko Series 1, ARM Cortex-M4F, 512 KB flash, 64 KB RAM, 2.4 GHz BLE). Same Series 1 family & Gecko SDK 4.4.6 / SWD toolchain as `GW-SD3`. | Confirmed |
| Sub-GHz radio | `44632A C023WG 2342` (QFN-20) | **Silicon Labs Si4463** rev C2A EZRadioPRO sub-GHz transceiver (868 MHz, up to +20 dBm, SPI). Same family as `GW-AUD-VB` (`Si4460`). | Confirmed |
| Si4463 crystal | `5RAB CMT 346` (4-pad metal can) | **26 MHz** crystal routed to Si4463 pins 16–17 (`XOUT`/`XIN`), confirmed from `FREQ_CONTROL INTE = 0x41` in SPI capture. | Confirmed (26 MHz) |
| Touch MCU | `MSP430 FR2675 TI 398A AXVT G4` (VQFN-32 RHB) | **TI MSP430FR2675** FRAM MCU with CapTIvate™ capacitive touch sensing on `I2C1` (`PC10`/`PC11`, 7-bit `0x0A`, CRC-32/MPEG-2 low-16 LE). Stock firmware reused untouched. | Confirmed |
| LED drivers (×2) | `Y3709 3235A` (QFN-36) | **2× ISSI IS31FL3235A** 28-channel I2C PWM LED drivers on `I2C0` (`PF4`/`PF5`, 7-bit `0x3C` & `0x3F`). | Confirmed |
| NFC / RFID reader | `NXP 96403 04 06 ZSD252` (HVQFN-32) | **NXP CLRC66303 / MFRC63003** 13.56 MHz ISO 14443A NFC/RFID frontend (silicon version `0x1A`, `27.12 MHz` crystal + front PCB loop antenna) on shared `I2C0` (`PF4`/`PF5`, 7-bit `0x28`, shares `PB13`/`PC9`/`PB15` rail with LED drivers). Live 7-byte UID read verified (`MIFARE DESFire EV1`). | Confirmed (`I2C0 0x28`) |
| External flash #1 | `GigaDevice PM2332 25Q128EWIG C060652` (WSON-8) | **GigaDevice GD25Q128EWIG**, 128 Mbit (**16 MB**), **2.7–3.6 V** SPI NOR flash (shared `USART0` SPI, `PD15` `CS#`). | Confirmed |
| External flash #2 | `MX25 ...163...` (WSON-8, next to RF shield) | **Macronix MX25** 16 Mbit (2 MB) 1.8 V SPI NOR flash (belongs to the module under the metal RF shield). | Confirmed (1.8 V) |
| RF switch | `S54` (DFN-6/8, next to `EFR32BG13`) | 2.4 GHz RF switch / antenna switch on coplanar waveguide trace. | Visually traced |
| Metal RF shield | Unlabelled shield can (bottom-left) | DECT/ULE voice/audio module with dedicated wire antenna and `MX25` 1.8 V flash; feeds differential audio (`IN+`/`IN-`) into `PAM8945`. | Confirmed |
| Audio amplifier | `P8945 CUA3q` (W-QFN2030-12) + `2R2` boost inductor | **Diodes Inc. PAM8945** 4 W Class-G mono audio amplifier into `4 Ω` speaker (`OUT-` pin 2 black, `OUT+` pin 3 red, `EN` pin 8 → `EFR32BG13` pin 8 `PF7`). | Confirmed |
| Speaker | Large round `4 Ω` speaker in front housing, 2-pin top-entry JST | Siren / voice / keypad chime speaker (plug lifts straight up). | Confirmed (`4 Ω`) |
| Microphone | MEMS mic on front edge + foam acoustic gasket on back (near `Si4463`) | Voice microphone. | Confirmed |
| Tamper switch | Edge-mounted plunger switch (bottom-left of back side) | Wall / housing tamper switch. | Confirmed |
| Debug footprints | 2× 10-pin **Tag-Connect TC2050** footprints (`TC-Left` mid-left edge, `TC-Top` upper-left) + 6-pad test row next to `MX25` | Standard factory programming/debug pads (`EFR32BG13` SWD, `MSP430FR2675` SBW, and shield module). | Map by continuity |

## Why start with `GW-SVK` before `GW-AUD-VB`

1. **High system value:** Adds a physical wall keypad with PIN entry, RFID/NFC tag reader, status
   LEDs, and indoor siren/chimes to OpenVerisure.
2. **Existing toolchain:** `EFR32BG13` uses the same ARM Cortex-M4F Gecko SDK 4.4.6 + Raspberry Pi
   Debug Probe SWD setup already working for the `GW-SD3` smoke detector.
3. **Shared radio driver:** Writing the `Si446x` 868.950 MHz 2-FSK (`D3 91`) driver for `Si4463`
   also covers the `Si4460` in `GW-AUD-VB`.
4. **3.3 V external flash & standard debug pads:** `GD25Q128EWIG` is 2.7–3.6 V (unlike Voicebox's
   1.8 V-only `W25Q16DW`), and the board has standard Tag-Connect TC2050 footprints.

## Reverse-engineering plan

> **Important:** Do **not** erase or unlock `EFR32BG13` (or touch `MSP430FR2675`) until Phase 1
> bus captures are complete! Sniffing the stock firmware gives us the exact `Si4463` RF init
> sequence and the `MSP430FR2675` ↔ `EFR32BG13` keypad protocol so we can reuse the stock
> CapTIvate touch firmware untouched.

1. **Phase 0 (Passive DMM, power disconnected):**
   - Check battery input polarity and rail continuity (`4.5 V` input → `3.3 V` / `3.0 V` / `1.8 V`
     regulators).
   - Map `TC-Left` and `TC-Top` (Tag-Connect TC2050 10-pin pads) to `EFR32BG13` SWD (`PF0` pin 1,
     `PF1` pin 2, `PF2` pin 3, `RESETn` pin 12) and `MSP430FR2675` SBW (`RST/SBWTDIO` pin 1,
     `TEST/SBWTCK` pin 2).
   - Map `Si4463` SPI (`nIRQ` pin 11, `SCLK` pin 12, `SDO` pin 13, `SDI` pin 14, `nSEL` pin 15,
     `SDN` pin 1) to `EFR32BG13` / test vias.
2. **Phase 1 (Active read-only at 4.5 V via PS3005D / Otii Arc, current limit 200 mA):**
   - Measure rail voltages (`EFR32BG13` VDD, `Si4463` VDD, `MSP430FR2675` VDD, `GD25Q128E` VCC,
     `MX25` VCC) and idle / touch / TX current.
   - Sniff `Si4463` SPI at power-up with Saleae and decode with
     `python tools/si446x_spi_decode.py capture.csv` (confirms crystal frequency and 868.950 MHz
     register config).
   - Sniff `MSP430FR2675` ↔ `EFR32BG13` (I2C/UART/SPI) while pressing keys on the front panel.
   - Listen on 868.950 MHz with the gateway (`sniff`) when pressing keys / presenting an RFID tag.
3. **Phase 2 (SWD check & flash dump):**
   - Connect Pi Debug Probe to `EFR32BG13` SWD (`read-only` probe first — check `DPIDR` and AAP
     lock state, do not mass-erase yet).
   - Optionally dump `GD25Q128EWIG` (3.3 V) to inspect stored voice prompts.
4. **Phase 3 (OpenVerisure firmware — incremental, see [firmware/README.md](firmware/README.md)):**
   - **Bench-verified bring-up (2026-12-03 on `2F48 ZCN4`):** Unlocked `EFR32BG13` via `AAP DEVICE_ERASE` (`MSP430FR2675` untouched), flashed `SirenVoiceKeypad/firmware/` (`38 MHz HFRCO`, DC-DC bypassed, `PF7` amp `EN` LOW):
     - **868.950 MHz RF (`Si4463` + `AS179` SPDT switch):** `GPIO0 = RX_STATE (0x21)`, `GPIO1 = TX_STATE (0x20)`, `SYNC_BITS = 0xCB 0x89 0xCB 0x89`, `GLOBAL_XO_TUNE = 0x6C` → **`[AUTHENTICATED]`** on gateway (`-40` to `-50 dBm`, `LQI 0`, `+1.6 kHz` freq error, `CRC: OK`).
     - **`MSP430FR2675` keypad (`I2C1` `0x0A`):** Live touch polling & authenticated key packets verified.
     - **`2× IS31FL3235A` LEDs (`I2C0` `0x3C`/`0x3F`):** Shared `SDB` / rail enable confirmed on **`PB13`** (active HIGH, ~35 ms startup settle).
     - **`GD25Q128EWIG` flash (`PD15` `CS#`):** JEDEC `0xC84018` verified on shared `USART0` SPI; 7-entry big-endian partition table decoded at `0x000000` (`GATO`, `FOTA`, `BEFR`, `BNRF`, `BDEC`, `FSP0` 12.4 MB audio FS, `REC0`).
     - **EM2 Sleep & Live Bidirectional Downlink:** RTCC `EM2` sleep with fixed `si4463_sleep()` (`-1.35 mA`), `GD25Q128EWIG` `0xB9` Deep Power-Down, and `PC9`/`PB15` latched LED-rail gating (`-723 µA`): `1.59 mA` median EM2 with `MSP430` keypad awake (`240 µA` total floor with `PC6 = LOW`). Live AES-128 encrypted downlink (`SVK_TYPE_POLL` `0x54` → gateway `answerSvkPoll` → `Si4463` `RXOSR=11, NCOFF=0x018328` + `CRYPTO_AES_DecryptKey128`) bench-verified **`g_tx_ok=1, g_rx_ok=1, g_rx_crc_err=0, g_dl_ok=1`**!
     - **Battery ADC & NFC (`CLRC66303`):** Real `VBAT+ / 2` battery measurement on **`PD13`** (`ADC0 APORT4XCH5`, `batt.{h,c}`, bench-verified `4500–4510 mV` live on gateway `COM9`; only valid in the first ~0.9 s after a cold power-on — not gated by the `PC9`/`PB15` rail as first assumed — so firmware measures in the boot uplink, caches the value and reports 0 = unknown after a warm reset; periodic battery monitoring needs the real divider enable, still to be found) and **`NXP 96403` (`CLRC66303`, version `0x1A`)** full ISO 14443A 4-byte & 7-byte UID driver (`nfc.{h,c}`) on shared `I2C0` (`PF4`/`PF5`, 7-bit `0x28`) — **live tag read bench-verified** (`MIFARE DESFire EV1` 7-byte UID `ATQA=44 03`, `SAK=0x20`, `polls=1`, `err=0x00`, encrypted `SVK_TYPE_STATUS` RF uplink `[AUTHENTICATED]` on gateway `COM9`). All 6 on-board subsystems (`RF`, `GD25Q128`, `IS31FL3235A`, `CLRC66303`, `PD13 ADC`, `MSP430`) verified green!
   - `MSP430FR2675` opcode scan (2026-12-04, `firmware/tools/msp430_scan.py`): all opcodes `00..1F` (hex) mapped (table in [`docs/re_worksheet.md`](docs/re_worksheet.md)); opcode `0E` silences the `MSP430` until a power cycle and is never sent; at rest no events arrive and all stock `18 02 x y` raw counts are `0`.
   - `GD25Q128EWIG` read-only dump (2026-12-04, `firmware/tools/ext_flash_dump.py`): `BNRF`/`BDEC` look like encrypted images, `FOTA`/`BEFR`/`REC0` are erased, and `FSP0` is a plain `ffs_v001` file system with 42 numbered files (probably voice/chime clips, not decoded yet). The `PAM8945` input appears to come from the DECT/ULE module (PCB trace), so speaker tests probably need the module awake (test plan in the worksheet, section 6).
   - SPI flash `FSP0` audio decoded (2026-12-04): 41 clips of uncompressed 16-bit LE PCM at 24 kHz — 12 tones/chimes and 29 Swedish voice prompts (arming, wrong code, alarms, faults/restores); catalogue in [`docs/re_worksheet.md`](docs/re_worksheet.md) section 6.2. Files are chained 4 KB sectors with 16-byte headers; `firmware/tools/fsp0_extract.py` extracts clean WAVs. Offline tests on `BNRF`/`BDEC` (2026-12-04) found no plaintext header or trailer and no CTR keystream reuse: consistent with a chained cipher mode such as AES-CBC with a fixed IV (worksheet section 6.1).
   - `MX25` 1.8 V flash (DECT/ULE firmware): read-only dump plan in worksheet 6.3.1 (FT232H + `SN74LVC1T45` translators referenced to the board 1.8 V, `PC6` LOW; parts to buy first).
   - **Otii soaks and the MSP430 event load (2026-12-04/05):** with the old production keypad init the board idles at 1.34–1.43 mA, but on some boots a ~20 mA load stays on for hours (5.75 h in one run, 19.97 mA mean) and on others it is gone after 8 s to 5 min. `probes/msp_irq.c` showed that this load follows **unread `MSP430FR2675` events**: after `05 02 00 00` (scan stream off) the board sat at a flat 26.5 mA until one `02` read, then dropped to 0.90 mA within 100 ms; with sensing on and 500 ms polls the ~0.36 s `0020` scan-ready stream keeps an event pending most of the time (13–21 mA). None of the free EFR32 GPIOs or `PC10`/`PC11` changed level while the load was on, so the MSP430 attention line goes elsewhere (working hypothesis: it wakes the DECT/ULE module). `probes/msp_sleep.c` showed that touches are still latched with sensing off (`0058` = wake + touch + release) and that the `02` poll interval (330 ms / 500 ms / 1 s) changes the idle current by < 10 µA. Production firmware runs the full stock keypad init with sensing started and stops the scan stream when it sees `0020`. **Deep idle (2026-12-05):** the long run with the stream stopped at `0020` averaged 1.48 mA (1.43 mA median, 2.75 h) with a 19.25 ms current pattern between −0.2 and 2.8 mA. Replaying the probe timeline once after the keypad init (500 ms polls with the scan stream left on for 60 s, `05 02 00 00`, 25 s without I2C while the ~26 mA load is on, one `02` read) puts the board into a flat state at **0.38–0.41 mA mean / 0.33 mA median** (12/12 cold boots, stable for 38 min; floor 334 µA, 60 s heartbeat 44 µA, polls 34 µA). At 0.39 mA mean the 6×AAA 3S2P pack (1800–2400 mAh) lasts ~190–260 days in idle, against ~51–68 days at 1.48 mA. Stopping the stream at the first `0020`, or reacting to events during that minute, leaves it at 1.44 mA. Production firmware does this at every boot (~85 s at 17–26 mA, keys not reported meanwhile); keys in the deep state are not yet verified. Details in [`docs/re_worksheet.md`](docs/re_worksheet.md) 6.3.
   - Next on bench: pad + tamper mapping (`firmware/tools/keypad_map.py`; sensing now starts: 3 s without `02` polls after the stock init, then `15 01` and `17 02 00 00` before the `18` raw-data reads, found unattended with `firmware/tools/msp430_start_test.py` on 2026-12-04; the touch mapping itself still needs an operator, and `PB11` is still the prime MSP430 IRQ candidate), speaker chimes/siren (`PAM8945` on `PF7`), and software-only DECT/ULE sleep. Dedicated GW-SVK Home Assistant Discovery (`last_event`, `keypad_status`, tamper, battery, RSSI) and `/api/status` `"svk"` flag are implemented in `868Receiver`.

## Photos

Photos with GPS/EXIF metadata removed and downscaled to 3264 px live in [docs/images/](docs/images/):

* [docs/images/svk_board_back.jpg](docs/images/svk_board_back.jpg): back (component) side — `EFR32BG13`, `Si4463`, `MSP430FR2675`, NXP NFC, 2× `IS31FL3235A`, `GD25Q128EWIG`, `MX25`, RF shield, Tag-Connect footprints.
* [docs/images/svk_board_front.jpg](docs/images/svk_board_front.jpg): front (keypad) side — capacitive touch pads, LEDs, NFC loop antenna, PCB revision `SVK_V13L 20210625`.
* [docs/images/svk_board_front_in_housing.jpg](docs/images/svk_board_front_in_housing.jpg): front side seated in housing with speaker at top.
* [docs/images/keypad_front.jpg](docs/images/keypad_front.jpg): backlit front panel showing the 19 capacitive touch zones (4 top alarm-mode shields, 2 locks, `1–9`, `<`, `0`, triangle, mic) plus LED-only `SOS`, bottom-right status dot, and NFC flower icon.
* [docs/images/svk_housing_speaker.jpg](docs/images/svk_housing_speaker.jpg): speaker enclosure and wiring inside housing.
* [docs/images/svk_housing_label.jpg](docs/images/svk_housing_label.jpg): back cover rating label (`GW-SVK`, S/N `2F48 ZCN4`, `4.5 V`).
* [docs/images/svk_battery_holder.jpg](docs/images/svk_battery_holder.jpg): 6× AAA battery holder wired as 3S2P (two parallel 4.5 V banks).
* [docs/images/svk_closeup_efr32bg13.jpg](docs/images/svk_closeup_efr32bg13.jpg): `EFR32BG13P532HG` main MCU (Pin 1 dot top-left).
* [docs/images/svk_closeup_si4463.jpg](docs/images/svk_closeup_si4463.jpg), [docs/images/svk_closeup_si4463_mic.jpg](docs/images/svk_closeup_si4463_mic.jpg): `Si4463` (`44632A`) sub-GHz radio, `5RAB CMT 346` crystal, and microphone acoustic port.
* [docs/images/svk_closeup_msp430fr2675.jpg](docs/images/svk_closeup_msp430fr2675.jpg): `MSP430FR2675` CapTIvate capacitive touch MCU.
* [docs/images/svk_closeup_is31fl3235a_1.jpg](docs/images/svk_closeup_is31fl3235a_1.jpg), [docs/images/svk_closeup_is31fl3235a_2.jpg](docs/images/svk_closeup_is31fl3235a_2.jpg): the two `IS31FL3235A` (`Y3709 3235A`) I2C LED drivers.
* [docs/images/svk_closeup_nxp_nfc.jpg](docs/images/svk_closeup_nxp_nfc.jpg): NXP `96403 / ZSD252` NFC/RFID frontend and `5RAE CMT 346` crystal.
* [docs/images/svk_closeup_gd25q128e.jpg](docs/images/svk_closeup_gd25q128e.jpg): `GD25Q128EWIG` 16 MB (2.7–3.6 V) SPI NOR flash.
* [docs/images/svk_closeup_mx25_flash.jpg](docs/images/svk_closeup_mx25_flash.jpg): `MX25` 2 MB SPI NOR flash and 6-pad test row next to the RF shield.
* [docs/images/svk_closeup_rf_switch_s54.jpg](docs/images/svk_closeup_rf_switch_s54.jpg): `S54` RF switch and 2.4 GHz matching network next to `EFR32BG13`.
* [docs/images/svk_closeup_tamper_switch.jpg](docs/images/svk_closeup_tamper_switch.jpg): wall/housing tamper switch.
* [docs/images/svk_closeup_pam8945_amp.jpg](docs/images/svk_closeup_pam8945_amp.jpg): `PAM8945` (`P8945 CUA3q`) 4 W Class-G audio amplifier, `2R2` boost inductor, and differential AC-coupled input network into the RF shield.
* [docs/images/svk_closeup_tag_connect.jpg](docs/images/svk_closeup_tag_connect.jpg): 10-pin Tag-Connect TC2050 footprint (`TC-Left`).
