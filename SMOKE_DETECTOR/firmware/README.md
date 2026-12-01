# GW-SD3 firmware (EFR32FG14P231F256GM48)

Bare-metal OpenVerisure firmware for the Verisure GW-SD3 smoke detector, built with plain
`arm-none-eabi-gcc` + GNU make against the Silicon Labs Gecko SDK (device files, emlib and the
precompiled RAIL radio library; no Simplicity Studio).

**Current state: heartbeat, test-button events, Hall-effect tamper (`IC44`), relative humidity (`CE82`), internal die temperature (`0x5E`), and two-way WOR/downlink playback.** At boot and then every `HEARTBEAT_PERIOD_S`
(production 3600 s, bench probes 10 s) the detector reads the EFR32FG14 factory-calibrated internal die temperature (`ADC0` `adcPosSelTEMP` + `DEVINFO`, read first while coldest after EM2 wake) and `CE82` relative humidity (`PF2`/`PF3`), sends an authenticated `0x5C` poll (`PKT_TYPE_SMOKE_POLL`) and listens `120 ms` on `868.950 MHz` for an encrypted gateway downlink (`0xA3` `PLAY(sound, repeats, interval, lang)` with `plain[12] = 0x80 | lang` for `IC6` languages `0..15`, default `1` = Swedish; `0xA2` `STOP`; and `fast_wake` on/off), then after a `30 ms` EM2 pause sends `0x5F` humidity (`0..100 %` RH), and after another `30 ms` EM2 pause sends `0x5E` temperature (`(T + 40) * 2`, `0.5 °C` steps, `-40.0..+87.0 °C`). Every test-button press
and release sends an event (three packets; pressing while playing hushes playback and mutes cross-room repeats), and `IC44` (`PD11` active-low load switch, `PD12` push-pull OUT) is polled every `TAMPER_POLL_MS` (`5 s`) with `30 ms` debounce and exponential anti-flood backoff (`2 -> 300 s`, calm reset `600 s`), reporting tamper transitions immediately via `PKT_FLAG_TAMPER` (`0x04` in `plain[2]`, also carried in every `0x5C`/`0x5D`/`0x5E`/`0x5F` packet). When `fast_wake` is enabled from the gateway/Home Assistant, the detector wakes every `935–966 ms` (off-harmonic LFSR jitter) for a `543 µs` RSSI-gated (`-88 dBm`) RX sniff on `869.525 MHz` (`ch 34`, sync `0x2BB42BB4`; bench-measured `~10.1 µA` mean at `1 s` on Otii) and answers matching gateway wake bursts with an authenticated `0x5C` poll on `868.950 MHz` (with anti-DoS backoff `5 -> 10 -> 20 -> 40 -> 300 s`). Every packet is an authenticated OpenVerisure uplink packet in the door-sensor format (8-byte
plaintext ID + one AES-128-ECB block with the persistent 32-bit counter, magic `VS` and ID echo;
see [documentation/cryptography_and_protocol.md](../../documentation/cryptography_and_protocol.md)).
The gateway decrypts it with the KDF device key and publishes it on MQTT
(`verisure/<ID>/state`) with Home Assistant discovery. Status/poll packets use `plain[12]` = `0x5C` (poll, listening for downlink) or `0x5D` (TX-only status) and status bits in `plain[13]` (heartbeat `0x08`, test `0x04`, hushed `0x10`, ack `0x20`, playing `0x40`, fast-wake `0x80`); temperature packets use `plain[12]` = `0x5E` with `plain[13]` = `0..254` (`0.5 °C` steps from `-40.0 °C`, `0xFF` = invalid); humidity packets use `plain[12]` = `0x5F` with `plain[13]` = `0..100` (`% RH`, `0xFF` = invalid). A gateway with smoke support
(`868Receiver/src/smoke_packet.h`) publishes it as a smoke detector, an older gateway shows it as a
door sensor (alarm = contact OPEN).
Each packet carries the battery voltage (ADC0 on AVDD, 5 V reference, read at boot and after each TX
for the next packet, since a read right after EM2 wake is up to ~120 mV low;
low-battery flag below 2750 mV, battery percentage 0 % at 2650 mV, see "Low battery" below). Between packets the MCU sleeps in EM2: the RTCC on the
32.768 kHz LFXO (LFRCO fallback) wakes it and RAIL is put to sleep around it. The first 5 s after
reset stay in EM0 so SWD can attach (flashing also worked while asleep on the bench).
Not done yet: automatic smoke chamber trigger/result (`PB11` / `IC301 -> EFR32` result path). The firmware starts the DC-DC (`EMU_DCDCInit`, 1.8 V) before the HFXO: DVDD, RFVDD and the TX balun feed sit on the DC-DC output (4.7 µH inductor `4R7` between VREGSW pin 38 and DVDD pin 40), and the HFXO never became ready on a board where the reset-default path left that rail at 0 V. Measured on the bench board at 3.0 V (2026-11-29): EM0 debug window ~4.8 mA, EM2 between packets ~2.0–2.4 µA, TX peaks ~25–36 mA (stock firmware: ~2–3 µA floor, 5–16 µA average). EM2 A/B in one recording (2026-11-29, `3EA8W6D6`, 3.0 V, before tamper polling): the floor is 7.6 µA with the Saleae Logic 4 clipped on and **1.6 µA** after the clips were removed (the ~1 MΩ inputs on the high `PB12`/`PA4` lines drew 6.0 µA), 2.9 µA mean between packets. With `IC44` 5 s tamper polling + `0x5E` die temp enabled (2026-12-01, `3EA8W6D6`, 3.0 V, no probes, 70 s Otii Arc recordings at 4 kHz): steady-state (`30–69 s`) is **`5.72 µA` mean**, **`1.74 µA` p50 floor** (`0.88 µA` p10) with `fast_wake` OFF (`5.5–5.75 ms` / `4.74–4.85 mA` `IC44` wake pulses every `5.0 s`, `16.97 µC`/poll = `3.39 µA` mean overhead), and **`13.29 µA` mean**, **`1.71 µA` p50 floor** (`0.85 µA` p10) with `fast_wake` ON (~0.95 s WOR RX sniffs + 5 s `IC44` poll; ~12.9 years theoretical on 1500 mAh `CR-2/3AZ`, zero extra EM2 leakage). Short ~0.27 mA, ~3.5 ms pulses about every 360 ms (in pairs 2 ms apart) are the DC-DC's low-power refresh in EM2: an A/B build that toggled LN and bypass every 20 s in one recording (3.0 V, probes on) showed them only in DC-DC mode, and DC-DC still averaged ~0.6 µA less than bypass (8.85 vs 9.45 µA mean). The EM2 settings are already at emlib's lowest-power choice: every `em234LoadCurrent_uA` below 75 µA selects the same (lowest) LP comparator bias, `LPVREFDUTYEN` is on and the hysteresis comes from DEVINFO; only a lower EM2 DVDD would save more, at the risk of a DVDD brown-out, so it is left at 1.8 V. A sticky high-current state (EM0 ~23 mA, DECOUPLE at 2.67 V) was seen once; it persisted across short Otii power cycles and cleared after the board was left unpowered (cause not proven, latch-up suspected).
At every boot, after the battery read, the green (`PD13`) and red (`PD15`) LEDs blink together twice (150 ms on / 150 ms off) as a battery and boot check; `PF2` is held low only during the blink because the LEDs sit on its switched rail.
`pins_init()` holds PC6 low: PC6 high switches the battery load-test MOSFET on (~220 mA through R1/R56). It also holds `PB11` (IC301 pin 21) as an input with a weak pull-down, so a floating line does not start chamber cycles (all builds except `CHAMBER_SCAN`, which samples it as a plain input). `IC301`/`IC81` sequence the chamber measurement, but the EFR32 sets the cadence with a `PB11` pulse (see "PB11 chamber trigger" below): without it the chamber is never measured, so the default build does not measure smoke yet.

| File | Content |
| :--- | :--- |
| `src/main.c` | DC-DC start, clocks (38.4 MHz HFXO), reset cause, packet loop, SWD diagnostics |
| `src/packet.c` | Plaintext block, frame and CC1101 CRC-16 (poly `0x8005`, init `0xFFFF`) |
| `src/ctr_log.c` | Persistent counter: upper 24 bits logged in the last two flash pages |
| `src/radio.c` | RAIL init, fixed-length TX, RAIL sleep/wake (`RADIO_TEST_CW` adds a carrier test) |
| `src/chamber_scan.c` | Bench probe (`-DCHAMBER_SCAN` only): pulses PC6 and samples 24 GPIOs with the ADC, results in `g_scan` over SWD |
| `src/battery.c` | AVDD measurement and battery percentage |
| `src/power.c` | LFXO/RTCC setup, EM2 sleep until an RTCC deadline, early wake on request (button) |
| `src/bench.c` | All bench-only code (PB11_TEST, IC301_TEST, probes, BENCH_* flags) behind hooks that are empty inline functions in the production build |
| `src/policy.c` | Hardware-free main-loop decisions (DC-DC bypass hysteresis, low-battery/tamper flags, tamper & WOR backoff, `CE82` RH & EFR32 temp conversion, RTCC deadlines), host-tested |
| `src/tamper.c` | `IC44` Hall-effect tamper sensor (`PD11` active-low load switch, `PD12` push-pull OUT, `2.2 ms` settle) |
| `src/temp.c` | EFR32FG14 factory-calibrated internal die temperature (`ADC0` `adcPosSelTEMP`, `1.25 V` ref, `DEVINFO`), read first at heartbeat wake and sent in `0x5E` |
| `src/cp92.c` | `CE82` (prev. read `CP92`) RH read before every heartbeat: `PF2` on, ~15 ms settle, 8 ADC samples of `PF3` (VDD reference), converted and sent in `0x5F` |
| `src/button.c` | Test button on `PA0` (active low): both-edge GPIO interrupt that wakes the sleep |
| `radio/openverisure_868.radioconf` | PHY input for the Silicon Labs radio configurator |
| `src/autogen/rail_config.{c,h}` | Generated PHY (committed, so builds need no configurator) |
| `src/config.h` | Device ID + key from `derive_key.py` (**git-ignored**) |

## PHY

2-FSK, ±21.4 kHz, 38.4 kbps, MSB first, 32-bit `0xAA` preamble, 32-bit sync `D391D391` (the
CC11xx `SYNC_MODE` 30/32 sends its 16-bit word twice), no whitening, fixed 26 bytes
(24 payload + CRC-16 appended in software). Channel 0 = 868.950 MHz; channels 1–33 are a bench
sweep 868.750 + (n − 1) × 12.5 kHz used only by the carrier test; channel 34 = 869.525 MHz (Band 54 WOR wake channel, sync `0x2BB42BB4` / CC1101 `0x2DD42DD4`, 8-byte wake frames).

To regenerate `src/autogen/` after changing the `.radioconf`, run the configurator from the
Gecko SDK (`platform/radio/efr32_multiphy_configurator`, part family `nixi` = xG14) with
Python 3.10 (it still needs `imp`/`distutils`) plus `numpy<1.24`, `scipy<1.11`, `lxml`, `jinja2`,
`pyyaml`:

```bash
python Efr32RadioConfiguratorUcAdapter.py <repo>/SMOKE_DETECTOR/firmware/radio/openverisure_868.radioconf \
    -o <repo>/SMOKE_DETECTOR/firmware/src/autogen
```

## Prerequisites

- Arm GNU Toolchain (`arm-none-eabi-gcc`, tested with 14.2.rel1) and GNU make
  (Windows: e.g. GnuWin32 make 3.81 from Git Bash; Linux: `make`).
- Gecko SDK `v4.4.6` (sparse checkout):

  ```bash
  git clone --depth 1 --branch v4.4.6 --filter=blob:none --sparse \
      https://github.com/SiliconLabs/gecko_sdk.git gecko_sdk_4.4.6
  cd gecko_sdk_4.4.6
  GIT_LFS_SKIP_SMUDGE=1 git sparse-checkout set --no-cone /platform/Device/SiliconLabs/EFR32FG14P/ \
      /platform/CMSIS/Core/Include/ /platform/common/inc/ /platform/emlib/ \
      /platform/radio/rail_lib/common/ /platform/radio/rail_lib/chip/efr32/efr32xg1x/ \
      /platform/radio/rail_lib/plugin/pa-conversions/
  ```

  In Git Bash prefix the last command with `MSYS_NO_PATHCONV=1`, otherwise the leading `/` is
  rewritten to the Git install path.
- `librail_efr32xg14_gcc_release.a` into
  `platform/radio/rail_lib/autogen/librail_release/`. It is a Git LFS file whose object is not
  on GitHub's LFS server; take it from the release asset `gecko-sdk.zip` (v4.4.6) and check
  SHA-256 `817188456d217bcfbe939720899bb9de2c00fbf80eb349026cc1b87e1886057a`. The library uses the
  soft-float call ABI, so the firmware builds with `-mfloat-abi=softfp`.
- `src/config.h`: `python derive_key.py --id <ID> -w -o SMOKE_DETECTOR/firmware/src/config.h`
  (build outputs contain the key as raw bytes: keep them under the git-ignored `build/`). `src/config.h.example`
  shows the format.
- pyOCD with the Silicon Labs DFP pack (once): `pyocd pack install EFR32FG14P231F256GM48`.
- A CMSIS-DAP probe (Raspberry Pi Debug Probe) on the back pads `CLK`/`DIO`/`GND`; leave `RES`
  and `SW` unconnected. Supply 3.0 V on `BAT+` with a current limit of at least 0.5 A (the board
  peaks around 330 mA). The wire antenna must be screwed down at both ends (its ground side too):
  with it loose the gateway hears nothing.

## Build & flash

For a one-step build and SWD flash (generates `src/config.h` from `868Receiver/src/secrets.h`,
builds with `make`, and flashes via `tools/flash.py`):

```bash
python SMOKE_DETECTOR/build_and_flash.py --id "3EA8 W6D6"              # build & flash
python SMOKE_DETECTOR/build_and_flash.py --id 3EA8W6D6 --compile-only  # build only
```

Or invoke GNU `make` directly from `SMOKE_DETECTOR/firmware/`:

```bash
make GECKO_SDK=C:/Tools/gecko_sdk_4.4.6          # build/smoke.{elf,hex,bin}
make GECKO_SDK=C:/Tools/gecko_sdk_4.4.6 flash    # tools/flash.py via pyOCD (Linux: PYTHON=python3)
make GECKO_SDK=C:/Tools/gecko_sdk_4.4.6 variants # default + every bench variant in build/variants/ (what CI builds)
make BUILD=build/cw EXTRA_CFLAGS=-DRADIO_TEST_CW  # bench carrier test (never deploy)
make BUILD=build/chamber EXTRA_CFLAGS=-DCHAMBER_SCAN  # bench GPIO/ADC chamber probe, results in g_scan (never deploy)
```

```bash
make BUILD=build/ic301 EXTRA_CFLAGS=-DIC301_TEST  # bench: chirp after every packet (never deploy)
make BUILD=build/sweep EXTRA_CFLAGS=-DSOUND_SWEEP # bench: one IC301 sound per 12 s heartbeat (never deploy)
make BUILD=build/pb11 EXTRA_CFLAGS=-DPB11_TEST    # bench: PB11 chamber trigger every 4 s (never deploy)
make BUILD=build/bench EXTRA_CFLAGS=-DHEARTBEAT_PERIOD_S=10   # production code with a 10 s heartbeat
make BUILD=build/noem2 EXTRA_CFLAGS="-DHEARTBEAT_PERIOD_S=10 -DBENCH_NO_EM2"  # EM1 instead of EM2 (never deploy)
make BUILD=build/pinoff EXTRA_CFLAGS="-DHEARTBEAT_PERIOD_S=10 -DBENCH_PIN_RESET_OFF"  # ignore RESETn (never deploy)
make BUILD=build/cp92 EXTRA_CFLAGS=-DCP92_PROBE   # bench: CP92 sensor probe, results over SWD (never deploy)
```

`-DBENCH_NO_EM2` blocks EM2 (`EMU_EM2Block`), so the MCU sleeps in EM1 with the HF bus clock on.
In EM2 SWD can read RAM but GPIO register reads return 0 and writes are dropped, so only this build
lets a bench script drive `PA0` or `PB11` over SWD (used to emulate the button and an external edge).

### Test button and event packets (`src/button.c`)

`PA0` (button to GND through 22 Ω, board pull-up) is a filtered input with a GPIO interrupt on both
edges that ends the EM2 sleep. After a 30 ms debounce the main loop reads the level; on a change
it sends an event: `EVENT_REPEATS` (3) packets, each with a new counter value (the gateway's replay
filter drops a repeated counter), 200 ms + 0-63 ms jitter apart, with `0x04` (test) set on a press
and cleared on a release. A press then plays the short IC301 chirp (after the packets, so the
post-TX battery reading is not taken during the sound). The pauses between repeats are not woken
by the button, so an edge during an event is handled right after it. Heartbeats carry the test bit
while the button is held, also when it was held at boot. SWD: `g_events`, `g_btn_presses`.

Bench result (2026-11-29, `3EA8W6D6`, 3.0 V, `-DBENCH_NO_EM2`, button emulated by driving `PA0`
low over SWD): a 1.5 s hold gave three `"test":"ON"` packets ~200-250 ms apart, then three
`"test":"OFF"` packets on release; a 0.1 s tap gave the release burst right after the press burst
(not at the next heartbeat). Heartbeats kept their 10.0 s spacing.

### CP92 sensor probe (`-DCP92_PROBE`)

`src/cp92_probe.c` power-cycles `CP92` (load switch on `PF2`, active low) and records what `PF3`
does: its idle level with no pull / pull-up / pull-down, edges after power-on and after host start
pulses (1 ms and 18 ms low, as AM2302/DHT11 single-bus sensors expect), and an ADC trace of `PF3`.
Results stay in `g_cp92_*` for SWD; the build runs without the watchdog.

Bench result (2026-11-29, `3EA8W6D6`): `PF3` is **not a digital data line**. The sensor never drives
it digitally (it follows the internal pull), the start pulses get no single-bus reply, and edges
with the weak pull-up take 2.4-3.2 ms. Read with the ADC (no pull), `PF3` rises with a ~2-3 ms RC
after power-on and settles within ~10 ms at a steady 835 ± 3 mV at 3.0 V (no drift over 2 s). The
output is **ratiometric**: 0.2783 x VDD at 3.0 V and 0.2791 x VDD at 3.2 V. A breath test on `3EA8W6D6` (2026-12-01) confirmed `CE82` (previously read `CP92`, SHT3x-ARP family) is an **analog ratiometric RH sensor** (`RH% = -12.5 + 125 * code / 4095`: `1268` = `26.2%` ambient -> `2343` = `59.0%` after breath, recovering `2126 -> 1966`). The production build reads it before every heartbeat (`src/cp92.c`: ~16 ms awake at ~5.6 mA, EM2 floor unchanged at 1.8 µA), converts it with integer math (`policy_ce82_rh_x10` / `policy_ce82_rh_pct`), and transmits it in packet `0x5F` (`0..100 %` RH) 30 ms after the `0x5C` heartbeat poll. The stock firmware's ~45 ms `PF3`
"pulse" is consistent with this power-on/settle/sample window.

### Low battery and watchdog

The board's supervisor resets the EFR32 below ~2.65 V (see below), so the low-battery flag is set
below `LOW_BATT_MV` = 2750 mV (post-TX AVDD reading) and `battery_pct()` maps 2650 mV to 0 % and
3000 mV to 100 %. Bench check (2026-11-29, production build, Otii 2.72 V): the boot packet showed
`low_battery: ON`, 20 %, 2723 mV. The boot reading right after a debugger reset can read ~30 mV
high, so the flag may only appear from the second packet.

`WDOG0` runs from the 1 kHz ULFRCO (also in EM2) with the longest period (256k cycles, ~256 s). It is armed right after the reset-cause read, so a hang or a failed radio/counter-log init at boot also resets and retries; the `CHAMBER_SCAN`, `RADIO_TEST_CW` and `CP92_PROBE` probes never feed it and run without it.
The main loop feeds it on every pass and never sleeps longer than `WDOG_FEED_MS` (60 s), so a hang
in EM0 or a lost RTCC wake ends in a reset with cause "watchdog" in the next boot packet. Bench
checks: `-DBENCH_WDOG_HANG -DWDOG_PERIOD=wdogPeriod_8k -DWDOG_FEED_MS=2000` hangs after the third
heartbeat and resets ~8 s later (`g_rst_raw` = `0x800` WDOGRST); the production build (1 h heartbeat)
ran 5.5 min at 2.72 V with only the 60 s feed wakes (~1.3 mA peaks) and no reset.

### DC-DC bypass and the low-voltage reset

Series 1 has no automatic DC-DC bypass: below ~2.4 V input (LN up to 100 mA, LP up to 10 mA) the
buck drops out. `dcdc_policy()` switches to bypass (also for EM2, `DCDCMODEEM23`) when a post-TX
battery reading is below 2500 mV, and back to low-noise after `DCDC_RETURN_READS` (6) readings at or
above 2650 mV. It runs only in EM0 with the radio idle (after TX and once at boot). `EMU_DCDCInit`
keeps `emuDcdcLnCompCtrl_4u7F`: the xG14 reference design and SDK default use 4.7 µH / 4.7 µF,
and the board's 4.7 µH inductor matches. The DVDD capacitor itself is unmarked and unmeasured.

Bench result (2026-11-29, `3EA8W6D6`, Otii voltage steps, 10 s heartbeat): at 2.70 V the board runs
normally. From 2.65 V down to 2.55 V each packet is followed by a reset, and at 2.50 V and below no
packet goes out. `g_rst_raw` (raw `RMU_RSTCAUSE` at boot) reads `0x100` = **EXTRST**. A Saleae on the `RES`
pad (analog Ch0, 6 MS/s, triggered on the falling edge) shows a board-side supervisor driving
`RESETn` actively to 0 V: at 2.6 V a ~1 ms low pulse (below 0.5 V for 0.69 ms, then an RC rise back
to 2.48 V in ~2 ms) while the MCU sleeps in EM2, repeating about every 10 s; at 2.3 V `RESETn` is held
at 0 V permanently, and the supply current rises by 0.44 mA (pull-up of ~5 kOhm). The DMM map shows `IC301` pin 12 →
diode → `RESETn`, so `IC301` is the most likely source (not confirmed with a probe on that pin).

`-DBENCH_PIN_RESET_OFF` (bench only) disables the pin reset (`RMU_ResetControl(rmuResetPin,
rmuResetModeDisabled)`). With it the board ran without a reset from 3.0 V down to 2.2 V (every 10 s
heartbeat arrived, battery 3006 -> 2194 mV), the DC-DC switched to bypass at the 2400 mV reading,
and EM2 in bypass stayed at ~8 µA (Saleae on `RES`/`VCC`) at 2.35 V. Below ~2.3 V the held reset
line costs 0.44 mA.

> **Note (decision 2026-11-29):** production firmware keeps the pin reset enabled and follows the
> board's supervisor, so the detector stops below ~2.65 V like the original design intends.
> `-DBENCH_PIN_RESET_OFF` stays a bench flag. Revisit once the part that drives `RESETn` is known:
> ignoring it would gain ~0.4 V of battery range (and make the DC-DC bypass useful), but costs
> 0.44 mA once the line is held low below ~2.3 V and bypasses a protection the design has on purpose. A 1 h soak at 3.0 V (pre-event firmware, 10 s packets) ran without a reset:
367 packets at 10.0 s, EM2 floor steady.


### IC301 sound chip UART (`src/ic301.c`)

`ic301_init()` (called after `clocks_init`) drives `PB12` (pin 32, USART0 TX location 7) high as a
GPIO and sets `PA4` (pin 29) as an input. `PB12` goes to IC301 pin 30, `PA4` comes from IC301
pin 22. The USART route is enabled only while a frame is sent, so the GPIO holds the line high
in between (also in EM2).

Frame (stock firmware capture 2026-11-28): 115200 baud, 8 data bits, odd parity, 1 stop bit,
idle high: `0xFF` wake byte, ~6 ms gap, `0xFE` sync byte, ~0.8 ms gap, then the command bytes
back to back. `ic301_send()` blocks about 7 ms: call it from the main loop only.
`ic301_play(a, b)` sends `0x81 a b`; `0x81 0x0B 0x0C` is a short chirp, `0x81 0x0C 0x0C` a
longer tone. `0x81` = play sound and `PA4` low = busy are confirmed on the bench (below); the
meaning of the arguments is still partly a hypothesis (see `../docs/re_worksheet.md` section 7b).

With `-DIC301_TEST` the main loop plays `0x81 0x0B 0x0C` after every packet and publishes
`g_ic301_tx_ok`, `g_ic301_tx_fail` and `g_ic301_busy_ms` (ms `PA4` stayed low) for SWD. Without
it the only change is the `PB12`/`PA4` pin setup.

With `-DSOUND_SWEEP` (12 s heartbeat) heartbeat `n` plays step `(n - 1) % 30`: steps 0–13 play
sounds 1–14 with `b` = `0x01`, steps 14–29 play sound 1 ("smoke alarm") with `b` = 0–15, then the
sweep repeats. `g_sweep_step`, `g_sweep_a`, `g_sweep_b` and `g_ic301_busy_ms` are readable over SWD.
The sound list and the 16 languages decoded from `IC6` are in `../docs/re_worksheet.md` section 4;
if `b` selects the language, step 0 says "Varning! Brand!" in Swedish and steps 14–29 walk through
English, Swedish, Danish, Norwegian, Finnish, Dutch, French, German, Polish, Russian, Greek,
Spanish, Italian, Arabic, Portuguese and Chinese. Not bench-tested yet.

Bench result (2026-11-29, `3EA8W6D6`, speaker fitted, 3.0 V): the chirp is audible after every
packet, `g_ic301_tx_ok` counts with no failures, `g_ic301_busy_ms` reads 100 ms (as with the stock
firmware), and EM2 with `PB12` high stays at ~1.5–2 µA.

### PB11 chamber trigger (`-DPB11_TEST`)

With `-DPB11_TEST` the main loop sends a short high pulse (10 µs busy wait, 14–17 µs measured) on `PB11` (pin 31 → IC301 pin 21)
every 4 s, independent of the heartbeat (10 s in this build), and counts them in
`g_pb11_pulses`. Rising edges on `PB11` that our own pulse did not cause (the suspected `IC301`
result path) are counted in `g_pb11_ext_edges`, with RTCC timestamps (1024 Hz) in the ring
`g_pb11_ext_log[8]` and our last pulse in `g_pb11_last_pulse_tick`. Bench check (2026-11-29): an
external edge emulated over SWD (`-DBENCH_NO_EM2`) counts once while our own pulses do not; idle
in EM2 for 60 s gave 14 pulses and 0 external edges. `PB11` idles as an input with a weak pull-down and is driven only during the
pulse, because IC301 pin 21 may also drive the line.

Bench result (2026-11-29, `3EA8W6D6`, 3.0 V, Saleae): the pulses measure 14–17 µs every ~4 s (4.000 s, plus the packet time once per loop),
and IC301 answers every second pulse (8 s period) with a 2546 µs high window on `IC81` pin 12
starting 6.45 ms after the pulse, the same timing as the stock firmware. So the EFR32 runs the
chamber cycle through `PB11` and IC301 sequences `IC81`; how the result comes back is still open.
Packets keep reaching the gateway (AUTHENTICATED).

Smoke test (same day, smoke from a blown-out match): IC301 switches from a window every 8 s to
one after every pulse (4 s) while smoke is in the chamber, and back to 8 s about 50 s later.
`PA4` and `PB12` stayed idle and no alarm sounded (below the alarm threshold).

Bench check of the default build (PB11 pull-down, no pulses) on `3EA8W6D6` for 60 s: `PB11` and
`IC81` pin 12 stay low with no chamber windows, and packets keep authenticating. A pull-down does
not block every spike: one extra window followed a sub-µs edge on pin 21 in the smoke test.

### CI and build notes

CI (job "Smoke detector" in `.github/workflows/build.yml`) runs `make variants` (the default image and every bench variant, warnings are errors) on Ubuntu with the
packaged `gcc-arm-none-eabi` and `src/config.h.example`; it takes the RAIL library out of
`gecko-sdk.zip` with `.github/scripts/fetch_zip_member.py` (HTTP range requests, no 1.3 GB download).

On Windows pass `GECKO_SDK` as a `C:/...` path (the Windows toolchain does not understand
`/c/...`). The build is warning-free (`-Wall -Wextra -Werror` for project sources).

The chip must be unlocked first. A factory GW-SD3 is debug-locked (AP0 IDR `0x26E60011`); the
Series 1 `AAP DEVICE_ERASE` unlocks it but **permanently erases the stock application** (the
external `IC6` flash holds only sound data). See [../README.md](../README.md).

The counter pages (last 4 kB of flash) are outside the image, so reflashing with
`tools/flash.py` (sector erase) keeps the counter. After a full chip erase the counter restarts:
run `replay reset <ID>` on the gateway, then power-cycle the detector.

## Verify

Watch the gateway serial log: every heartbeat (10 s in bench builds) `[AUTHENTICATED] Device: "<ID>"` with an increasing
`Seq` and `[MQTT] >> Published to verisure/<ID>/state`. Over SWD, `g_status` = 1,
`g_tx_ok` counts sent packets and `g_tx_fail` failures (attach with pyOCD
`connect_mode=attach`; the default connect resets the target).

Bench result 2026-11-26 on Unit 1 (`3EB7KFZQ`, then still built with ID `3EA8VKXK`): packets every 10.0 s, counter #2304–#2308,
all authenticated and published to MQTT, RSSI −45 dBm, frequency error −30 kHz at the gateway
(HFXO `CTUNE` not trimmed yet).

HFXO trim (2026-11-27, Unit 1): `HFXO_CTUNE` in `src/main.c` sets
`CMU_HFXOSTEADYSTATECTRL.CTUNE`. The reset default `0x168` gave −28.6 kHz at the gateway,
`0x0F0` +4.8 kHz, `0x100` 0.0 kHz and `0x110` −4.8 kHz (about 0.3 kHz per step), so the
firmware uses `0x100`. Crystals differ per board: on a new unit check `Freq. error` in the
gateway log and rebuild with `EXTRA_CFLAGS=-DHFXO_CTUNE=0x...u` if it is more than a few kHz off.
