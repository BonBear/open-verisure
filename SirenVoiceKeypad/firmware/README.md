# GW-SVK Siren Voice Keypad Firmware (`EFR32BG13P532F512GM48`)

Bare-metal C99 bring-up firmware skeleton for the Verisure **GW-SVK** Siren Voice Keypad.

## Hardware Architecture
- **MCU:** `EFR32BG13P532F512GM48` (QFN-48, 512 KB flash / 64 KB RAM, internal `38 MHz HFRCO`, external 3.3 V supply — DC-DC bypassed).
- **Power / Sleep:** RTCC-timed `EM2` deep sleep (`power.c`, `LFRCO 1024 Hz`, `500 ms` touch poll interval, `3 s` post-reset EM0 SWD debug window). Fixed `si4463_sleep()` (no trailing `READ_CMD_BUFF` CTS poll after `CHANGE_STATE(SLEEP)`, saving `1.35 mA`), `GD25Q128EWIG` Deep Power-Down (`ext_flash_sleep()`/`ext_flash_wake()`), and `PC9`/`PB15` latched LED-rail gating (`is31_set_rail()`, saving `723 µA`). Bench-verified at `4.5 V` on Otii Arc: `6.27 mA` EM0 → `1.59 mA` median EM2 with `MSP430` awake (`240 µA` total floor when `PC6 = LOW` also holds the unpaired 1.8 V DECT/ULE module in reset; note `PC6 = LOW` currently resets `MSP430FR2675` as well, so software DECT sleep without touching `PC6` remains an open power task).
- **Sub-GHz RF:** External `Si4463` rev C2A (`26 MHz` XTAL, `GLOBAL_XO_TUNE = 0x6C`, `AS179` RF switch `GPIO0 = RX_STATE 0x21` / `GPIO1 = TX_STATE 0x20`) on shared `USART0` SPI (`PA0..PA2` LOC0, `PA3` `nSEL`, `PA4` `nIRQ`, `PA5` `SDN`; `GD25Q128EWIG` `CS#` parked HIGH on `PD15`, verified JEDEC `0xC84018`). Configured for OpenVerisure `868.950 MHz` 2-FSK, `38.4 kbps`, `±21.4 kHz`, `0xD391D391` sync word (bit-reversed `0xCB 0x89 0xCB 0x89`), 26-byte fixed frames. Bidirectional RF bench-verified live against gateway `COM9`: TX `[AUTHENTICATED]` (`-40` to `-56 dBm`, `LQI 0–1`, `+1.6 kHz` freq error) and encrypted `SVK_TYPE_POLL` (`0x54`) downlink received & decrypted with **`g_rx_ok = 1`, `g_rx_crc_err = 0`, `g_dl_ok = 1`** (`DECIMATION_CFG1 = 0x06`, `RXOSR = 11`, `NCOFF = 0x018328`, Gecko SDK inverse AES-128 decrypt schedule, RTCC-timed RX window).
- **External Flash:** `GD25Q128EWIG` (`ext_flash.c`, `PD15` `CS#`, JEDEC `0xC84018`, 16 MB; `0xB9` Deep Power-Down / `0xAB` Release). Partition table at `0x000000` decoded: `GATO` (4 KB), `FOTA` (1.75 MB), `BEFR` (512 KB), `BNRF` (256 KB), `BDEC` (1 MB), `FSP0` (12.4 MB voice/audio filesystem), `REC0` (128 KB).
- **Touch Keypad:** Stock `MSP430FR2675` CapTIvate controller reused untouched over `I2C1` (`PC10`/`PC11` LOC19, 7-bit `0x0A`, CRC-32/MPEG-2 low-16 LE). `msp430_keypad_init()` replays the stock boot sequence, waits 3 s without polls and starts sensing (`15 01`, `17 02 00 00`, one `18` sweep; ~3.5 s busy at boot, retried once per heartbeat if it fails). After every successful init `keypad_deep_idle_entry()` polls with the scan stream left on for 60 s, stops it, does no I2C for 25 s and reads the pending event once: this drops the idle current from 1.44 mA to 0.38–0.41 mA (12/12 cold boots, bench 2026-12-05; keys are not reported during these ~85 s, and keys in the deep state are not yet bench-verified). The main loop polls the `02` event register every 500 ms; when it sees the `0020` scan-ready stream (the MSP430 enters active scanning by itself ~29 s after the init) it sends `05 02 00 00`, because every unread MSP430 event keeps a ~25 mA load on (bench 2026-12-05, see below). `0020` is masked from the reported key mask. A touch (`0008`) or wake (`0040`) starts the 5 s NFC session and lights the numeric key backlight (`IS31FL3235A` `0x3F`, `SVK_BACKLIGHT_PWM`) until the session ends 5 s after the last event; repeated identical events are reported at most once per 2 s (`SVK_REPEAT_POLLS`). Backlight and repeat reporting are built but not yet bench-verified.
- **LED Drivers & NFC Reader:** 2× `IS31FL3235A` (`0x3C` & `0x3F`) and `NXP 96403` (`CLRC66303` / `MFRC63003`, version `0x1A`, `0x28`, `nfc.c`) share `I2C0` (`PF4`/`PF5` LOC28), `PB13` `SDB`, and latched rail OFF/ON pulses on **`PC9`** (20 ms LOW) / **`PB15`** (20 ms HIGH). `is31_set_rail(false)` resets `I2C0` and puts `PF4`/`PF5` in Hi-Z before rail shutdown so `I2C0` never latches `BUSY` across rail cycles. `nfc_poll_tag()` implements ISO 14443-3A `WUPA` + CL1/CL2 anticollision & `SELECT` with CRC-A (`4-byte` and `7-byte` UIDs, event-driven 5 s poll session on keypad touch or SWD `g_nfc_poll_req`, bench-verified live on `2F48 ZCN4` with a `MIFARE DESFire EV1` 7-byte UID + encrypted RF uplink `[AUTHENTICATED]` on `COM9`; host unit tests in `test_host/test_nfc.c`).
- **Battery Voltage:** Real `VBAT+ / 2` divider on **`PD13`** (`ADC0` `APORT4XCH5`, `batt.c`), averaged over 8 samples (`3300–4500 mV` 3S2P AAA percentage curve, `PKT_FLAG_LOW_BATT` below `3600 mV`). Bench-verified `4500–4510 mV` live on gateway `COM9`; `PD13` only reads valid during the first ~0.9 s after a cold power-on (afterwards ~15–35 mV regardless of the `PC9`/`PB15` rail, `PC6` or `PF6`; bench stage test 2026-12-04), so `main.c` measures in the boot uplink and reuses that value; after a warm reset the value is unknown (`0 mV`) and never sets `PKT_FLAG_LOW_BATT`. Periodic battery monitoring needs the real divider enable (open).
- **Audio Amp:** `PAM8945` (`PF7` `EN`) and auxiliary rail (`PF6`) held `LOW` to keep the 4 Ω speaker silent and idle current low.
- **Anti-Replay:** Persistent 32-bit Berger-code counter log in the last two 2 KB flash pages (`0x7F000`, `0x7F800`).

## Building

Requires `arm-none-eabi-gcc`, GNU `make`, and Silicon Labs `gecko_sdk` v4.4.6 with `/platform/Device/SiliconLabs/EFR32BG13P/`, `CMSIS`, and `emlib` (no `librail` required):

```bash
cp src/config.h.example src/config.h
make GECKO_SDK=/path/to/gecko_sdk_4.4.6
```

For production, generate `src/config.h` with `derive_key.py`:

```bash
python ../../derive_key.py --id 2F48ZCN4 -w -o src/config.h
```

## Flashing (only after unlocking `EFR32BG13` via AAP device erase)

> **Warning:** `TC-Left` Pad 1 (`4.49 V`) and Pad 10 (`4.24 V` `RESETn`) exceed `3.3 V` — connect only `SWCLK` (Pad 3), `SWDIO` (Pad 7), and `GND` (Pad 5 / `BAT-`) to a `3.3 V` CMSIS-DAP probe.

```bash
pyocd pack install EFR32BG13P532F512GM48
make flash
```

## Host Tests

Pure protocol helpers (`msp430_keypad.c` frame CRC/builder/event parser against real captured frames, `nfc.c` UID parser) run on the host with sanitizers; CI runs the same target:

```bash
make -C test_host
```

## Keypad Bench Tools (`probes/` + `tools/`)

`probes/msp430_probe.c` is an EM0 bench image (never sleeps, radio off) that replays the stock `MSP430FR2675` boot command sequence (`01` polls, `03`, `04`, `09`, `0C`, `01`, `07`, `05`, `02`, `1B`, `1A`), then polls the `02` event register, snapshots the `11` reply and sweeps the stock raw-count read `18 02 <x> <y>` (192 entries, min/max tracked). Build it with `make PROBE=<name>` (output in `build_<name>/`):

```bash
make PROBE=msp430_probe                                                        # keypad-map image
make PROBE=msp430_probe BUILD=build_msp430_scan EXTRA_CFLAGS=-DMSP430_SCAN_OPCODES  # + opcode scan
make PROBE=msp430_probe BUILD=build_gpio_watch1 EXTRA_CFLAGS=-DMSP430_GPIO_WATCH=1   # + pin watch (=2 pull-down, =3 pull-up)
make                                                                           # production image to restore
```

- `tools/msp430_scan.py` — unattended: flashes the scan image, cold-boots, reads the opcode table (opcodes `00..1F`; write-style and ACK-only action opcodes and `0E` are never sent; skipped if the init gets no ready reply) and raw counts, saves JSON, restores `build/svk.hex` (also after an error or Ctrl+C) and switches the Otii OFF. Results are in [`docs/re_worksheet.md`](../docs/re_worksheet.md).
- `tools/keypad_map.py` — interactive v2 (operator touches each of the 19 pads and the tamper switch): runs the `-DMSP430_START_TEST=8 -DMSP430_EVENT_LOG` probe (`build_keymap2`), which logs every `02` event with a timestamp and a snapshot of `11 13 14 19 1C 1D`; Enter times are read from the firmware clock and events are attributed by time, typed-ahead keys are flushed, SWD transfers are retried; `--auto` runs without prompts.
- `tools/keypad_signatures.py` — offline: builds per-pad channel signatures (read `19` and the `18` touch-minus-release deltas) from one or more `keypad_map.py` JSON files and reports a leave-one-out nearest-centroid check (per pad and which pads get confused).
- `tools/msp430_gpio_watch.py` — unattended: runs one or more pin-watch builds in turn (cold boot each), reads the firmware edge log of the free pins `PB11 PB12 PB14 PC6 PC7 PC8 PD14 PF2 PF3` with stage markers (stock init, backlight, one `PC6` MSP430 reboot), restores `build/svk.hex` and switches the Otii OFF. Comparing the pull builds separates driven from floating pins.
- `tools/msp430_start_test.py` — unattended: runs `msp430_probe` builds with `-DMSP430_START_TEST=<n>` (1–5 drive `PF6`/`PC6`/`PD14`/`PF2`/`PF3` before the MSP430 boots, 6–9 change the polling) in turn, reads the `18` raw-count sweep and `02` events over SWD and reports whether CapTIvate sensing started (non-zero counts); restores `build/svk.hex` and switches the Otii OFF. Builds 8 and 9 start sensing.
- `tools/msp430_rearm_test.py` — unattended: runs the `-DMSP430_START_TEST=14` probe, which stops active scanning with `05 02 00 00` and tries 13 candidate commands to restart it, and prints the `0020` counts per candidate (only `05 02 01 00` restarts it).
- `tools/svk_bench.py` — shared helpers: Otii Arc control over the `otii_core` named pipe (`OTII_CORE` env var; 4.5 V / 0.8 A; private temporary project; output switched OFF on exit, with a loud warning if that cannot be confirmed) and pyOCD SWD access. Use `--no-otii` with a bench PSU.
- `tools/ext_flash_dump.py` + `probes/ext_flash_dump.c` (`make PROBE=ext_flash_dump`) — read-only dump of the `GD25Q128EWIG` partition table and partitions (`--parts`, or `--all` for 16 MB; about 51 KB/s). The probe only sends `9F`, `AB` and `03`; every partition is read twice and compared by SHA-256. Dumps hold vendor firmware/audio and are written outside the repository (default `~/svk_flash_dump`; inside the repository only the git-ignored `scratch/` is accepted) — never commit them. Findings: [`docs/re_worksheet.md`](../docs/re_worksheet.md) section 6.
- `tools/fsp0_extract.py` — host only: parses an `FSP0` dump (`ffs_v001` directory, 4 KB sector chain, `DOTA` header) and writes each clip as a 24 kHz 16-bit mono WAV (`python tools/fsp0_extract.py FSP0_382000.bin --out-dir DIR`). The WAVs are vendor audio: keep them in `scratch/` or outside the repository.
- `tools/msp430_sbw_dump.py` — read-only Spy-Bi-Wire dump of the `MSP430FR2675` with `mspdebug` (`tilib`, eZ-FET LaunchPad): reads the JTAG signatures first and stops if the device is locked, then reads BSL1, info FRAM, TLV, main FRAM, the CapTIvate library ROM and BSL2 twice and compares SHA-256. Every mspdebug command is checked against an allowlist (`md`/`hexout` only; no FET firmware update). `--dry-run` prints the commands. Dumps are vendor firmware and are written outside the repository (default `~/svk_msp430_dump`). Procedure: [`docs/re_worksheet.md`](../docs/re_worksheet.md) section 7.
- `tools/ghidra_msp430_svk.py` — Ghidra script: adds the regions of an `msp430_sbw_dump.py` dump (from its `manifest.json`), RAM and peripheral blocks to a program imported from `main_08000.bin`, labels the JTAG signatures and the reset vector, and disassembles from reset.
- `probes/dect_hold.c` (`make PROBE=dect_hold`) — bench image for the `MX25` dump: drives `PC6` LOW as its first action (DECT/ULE module and MSP430 held in reset), puts the Si4463 and `GD25Q128` to sleep, latches the LED/aux rail OFF (then holds `PC9` LOW, since the rail latches ON again by itself while `PC6` is LOW) and idles in EM2 at 240 µA; SWD status in `g_status`/`g_pc6_in`.
- `probes/pin_diff.c` + `tools/pin_diff.py` — unattended: two cold boots (`make PROBE=pin_diff BUILD=build_pin_diff_pd EXTRA_CFLAGS=-DPIN_DIFF_PULL=1`, and `_pu` with `=2`), every GPIO without a known function as an input with a fixed pull; compares the levels with the DECT/ULE module in reset, after the `PC6` release and at 30 s, logs every edge (38 MHz loop) with the shortest level time per pin as a UART bit-time hint, then restores `build/svk.hex` and switches the Otii OFF. Result: no module-driven line among the free pins ([`docs/re_worksheet.md`](../docs/re_worksheet.md) 6.3).
- `probes/bus_scan_awake.c` (`make PROBE=bus_scan_awake`; baseline `BUILD=build_bus_scan_reset EXTRA_CFLAGS=-DBUS_SCAN_DECT_RESET`) — at t = 12 s, with the DECT/ULE module awake: `I2C1` and `I2C0` address scans and a `USART0` SPI CS# scan over the free GPIOs (driven LOW only, `00`/`9F` reads, `GD25Q128` JEDEC positive control); results in `g_i2c0`/`g_i2c1`/`g_spi_*` over SWD. Found only the known devices.
- `probes/dect_hunt.c` (`make PROBE=dect_hunt`, about 29 min; `BUILD=build_dect_hunt_quick EXTRA_CFLAGS=-DHUNT_QUICK` for a 1-minute dry run) + `tools/dect_hunt.py` — unattended brute-force hunt for a DECT/ULE sleep control on the 14 pins with unknown destination: every pin HIGH from before the `PC6` release (HOLD) and as a 300 ms pulse with the module awake (PULSE), all 128 level combinations of the 7 floating pins as reset straps, and a cross-coupling map (each pin driven, all others read, in reset and awake). `PD14`, `PF2`, `PF3` and the LOW-driven `PB11`/`PD10`/`PD11` are only ever driven with the weak alternate drive strength (~1 mA). Record the Otii current at 4 kHz for the whole run, dump the `g_` symbols over SWD, then `python tools/dect_hunt.py --samples samples.dat --dump gdump.json` reports the wake time and module current per case.
- `probes/pd11_probe.c` (`make PROBE=pd11_probe`, ~75 s with the Otii recording) — follow-up for `PD11` (weak drive only): HIGH for 15 s with the module awake, and HIGH across the `PC6` release with an MSP430 keypad init while held; SWD `g_t_*`, `g_msp_ok`.
- `probes/msp_sleep.c` (`make PROBE=msp_sleep`, Otii-recorded, operator touches `5` on cue) — EM2 between I2C transactions, sensing started, then phases started over SWD (`g_go`): sensing on with 330 ms polls, `05 02 00 00` with no I2C for 90 s, one `02` read, then 1 s polls; logs every `02` event with time and phase. Result: touches are latched with sensing off, the poll interval does not change the idle current, and the board draws ~27.5 mA while an event is unread.
- `probes/msp_irq.c` (`make PROBE=msp_irq`, Otii-recorded, no operator) — three cycles of `05 02 00 00`, 25 s without I2C and one `02` read, while the free GPIOs (plain inputs from `g_go` on, `PC6` untouched) and `PC10`/`PC11` are sampled every 50 ms. Result: 26.5 mA until the read, 0.90 mA within 100 ms after it, and no watched pin changes level. With `EXTRA_CFLAGS=-DMSP_IRQ_POLL_SWEEP` (`BUILD=build_msp_irq_sweep`) the cycles are followed by 30 min without I2C and 5 min each of `02` polls every 5, 2, 1 and 0.5 s: 0.90 mA holds for the full 30 min and polling adds at most 18 uA (0.5 s), so `02` polling is not what keeps production at ~1.43 mA.
- `probes/rail_hold.c` (`make PROBE=rail_hold`) — `PC6` untouched, LED/aux rail held OFF with `PC9` LOW, MSP430 keypad init at about 14 s; showed that the DECT/ULE module is not fed from that rail.
- `tools/mx25_spi_dump.py` — read-only dump of the DECT/ULE module's `MX25` 1.8 V SPI flash through an FT232H (`pyftdi`) and a fixed-direction `SN74LVC1T45` translator: only `AB 9F 90 05 15 5A 03` can reach the bus; IDs/status/SFDP by default, `--full` reads the array twice at 1 MHz and once at 4 MHz and compares SHA-256. Refuses to start without `--vcc-checked` (worksheet 6.3.1 steps 1-4) and writes outside the repository (default `~/svk_mx25_dump`).
