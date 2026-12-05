# GW-SVK Siren Voice Keypad: bench worksheet

Fill in on the bench. Leave a cell empty when it has not been measured; write `n/a` when it does
not apply. Background and part list: [README.md](../README.md).

Unit: `2F48 ZCN4`  Date: ________  Tools: ______________________

> **Safety rule:** Perform **Section 1 (Passive DMM)** with **all batteries removed and bench PSU
> disconnected**. When powering the board in **Section 2**, use **4.5 V** (matching the label)
> with a **500 mA** current limit (boot peak is ~330 mA, so 200 mA trips OCP).
> **Do not mass-erase `EFR32BG13` or `MSP430FR2675`** until Section 3 (Saleae bus captures) is done!

---

## 1. Phase 0 — Passive DMM continuity (NO POWER!)

### 1.1 Reference pinouts (verified from datasheets & microscope photos)

* **`EFR32BG13P532HG` (QFN-48)** — Pin 1 dot = **top-left** in `images/svk_closeup_efr32bg13.jpg`
  (counter-clockwise, 12 pins/side: 1–12 left edge going down, 13–24 bottom edge going right,
  25–36 right edge going up, 37–48 top edge going left):
  * Pin **1**: `PF0` / `DBG_SWCLK` (top-most pin on left edge) — **confirmed on `TC-Left` Pad 3**
  * Pin **2**: `PF1` / `DBG_SWDIO` (2nd pin down on left edge) — **confirmed on `TC-Left` Pad 7**
  * Pin **3**: `PF2` / `DBG_SWO` (3rd pin down on left edge)
  * Pin **12**: `RESETn` (bottom-most pin on left edge) — **confirmed on `TC-Left` Pad 10**
* **`MSP430FR2675` (VQFN-32 RHB)** — Pin 1 dot = **top-left** in `images/svk_closeup_msp430fr2675.jpg`
  (counter-clockwise, 8 pins/side: 1–8 left edge going down):
  * Pin **1**: `RST / NMI / SBWTDIO`
  * Pin **2**: `TEST / SBWTCK`
* **`Si4463` (`44632A`, QFN-20)** — Pin 1 dot = **bottom-left** in `images/svk_closeup_si4463.jpg`
  (counter-clockwise, 5 pins/side):
  * Pin **1**: `SDN` (bottom-left)
  * Pins **6, 7, 8**: `VDD` (right edge)
  * Pin **11**: `nIRQ` (right-most pin on top edge)
  * Pin **12**: `SCLK`
  * Pin **13**: `SDO` (MISO)
  * Pin **14**: `SDI` (MOSI)
  * Pin **15**: `nSEL` (CSn, left-most pin on top edge)
  * Pins **16, 17**: `XOUT`, `XIN` (crystal `5RAB CMT 346`)

### 1.2 Tag-Connect TC2050 footprints (`TC-Left` & `TC-Top`)

Numbering convention (looking at the gold pads with the **2 alignment holes on the left** and
**1 alignment hole on the right**, as in `images/svk_closeup_tag_connect.jpg`):
* Top row (left → right): **1, 3, 5, 7, 9**
* Bottom row (left → right): **2, 4, 6, 8, 10**

*(Note: verify GND first with beep mode against the metal RF shield or battery negative spring.)*

#### `TC-Left` (mid-left edge, `images/svk_closeup_tag_connect.jpg`)

| Pad | Continuity to GND? | Goes to (IC + pin) | Assumed / Confirmed Function |
| :--- | :--- | :--- | :--- |
| 1 | N | pin 1 on S1 under EFR32 | `VBAT+` (`4.488 V` — **do NOT connect to 3.3 V probe!**) |
| 2 | N | | |
| 3 | N | EFR32 pin 1 | **Confirmed `PF0` / `SWCLK`** |
| 4 | N | EFR32 pin 21 | GPIO / possible UART |
| 5 | Y | `GND` | **Confirmed `GND`** |
| 6 | N | | |
| 7 | N | EFR32 pin 2 | **Confirmed `PF1` / `SWDIO`** |
| 8 | N | EFR32 pin 45 | GPIO / possible UART |
| 9 | N | EFR32 pin 9 | GPIO / possible UART |
| 10 | N | EFR32 pin 12 | **Confirmed `RESETn`** |

#### `TC-Top` (upper-left, above mounting holes)

| Pad | Continuity to GND? | Goes to (IC + pin) | Assumed / Confirmed Function |
| :--- | :--- | :--- | :--- |
| 1 | N | | |
| 2 | N | EFR32 pin 39, 40 | |
| 3 | N | | |
| 4 | N | | |
| 5 | N | | |
| 6 | Y | | |
| 7 | N | | |
| 8 | N | | |
| 9 | N | | |
| 10 | N | | |

TC-Top looks like it is drawn out from a not populated pads for an IC

#### 6-pad test row (next to `MX25` flash & RF shield, `images/svk_closeup_mx25_flash.jpg`, left → right)

The photo shows **6** plated pads (earlier counted as 5); recount and redo the continuity column before using it. Each pad has a short trace to a via next to the `MX25`, which fits a factory flash header (`VCC GND CS SCLK SI SO`, unconfirmed). The `1.826 V` reading in section 2 was taken at the `MX25` VCC (pin 8 / cap), not on a pad.

| Pad | Continuity to GND? | Goes to (IC + pin / net) | Notes |
| :--- | :--- | :--- | :--- |
| 1 (left) | | | |
| 2 | N | | |
| 3 | N | | |
| 4 | N | | |
| 5 | N | | |
| 6 (right) | | | |

### 1.3 Battery terminals

| Terminal | Polarity / Continuity | Notes |
| :--- | :--- | :--- |
| Battery springs / pads | Identify `VBAT+` and `GND` (check against RF shield) | `6× AAA` in **3S2P** (`2` parallel banks of `3× 1.5 V` = `4.5 V` DC, see `images/svk_battery_holder.jpg`) |

---

## 2. Phase 1 — Active power & rail check (4.5 V, 500 mA limit)

Connect bench PSU (`4.5 V`, `500 mA` OCP — boot peak ~330 mA) to `VBAT+` and `GND`. Record voltages
with DMM (black probe on metal RF shield = `GND`). Numbers **1–7** match
`scratch/svk_rail_measure_guide.png`:

| # | Rail / Test Point | Expected | Measured (V / mA) | Notes |
| :--- | :--- | :--- | :--- | :--- |
| — | `VBAT+` input | `4.5 V` | `4.497 V` | Bench supply input |
| **1** | `TC-Top` Pad 2 (`EFR32` pins 39/40) | `1.8–3.3 V` (likely `3.0` or `3.3 V`) | `3.3 V` | Easy probe point for `EFR32` rail |
| **2** | `TC-Left` Pad 1 (`S1` pin 1) + Pads 4, 8, 9 | Pad 1 = `VBAT+`; Pads 4/8/9 = idle V | pad 1: `4.488 V`, pad 3: `3.3 V`, pad 8: `0.2–0.8 V` (fluctuating), pad 9: `3.3 V`, pad 10: `4.24 V` | **Do NOT connect Pad 1 or Pad 10 to 3.3 V probe** |
| **3** | `MSP430FR2675` VCC (brown cap above chip) | `1.8–3.6 V` | 3.3V | One end `0 V` (GND), other = `VCC` |
| **4** | `EFR32BG13` VDD (brown cap next to chip) | `1.8–3.3 V` (should match #1) | 3.3V | One end `0 V` (GND), other = `VDD` |
| **5** | `MX25...` flash VCC (pin 8 / cap by RF shield) | `1.8 V` or `3.0–3.3 V` | 1.826V | **Check voltage before clipping!** |
| **6** | `GD25Q128EWIG` flash VCC (pin 8 / cap) | `2.7–3.6 V` | 3.3V | Confirm before any SPI clip |
| **7** | `Si4463` VDD (caps left of chip / pins 6–8) | `1.8–3.6 V` | 3.3V | One end `0 V` (GND), other = `VDD` |
| — | Boot peak current (4.5 V) | ~330 mA (observed) | 379mA (max) (boot peak)  | Needed > 200 mA limit (500 mA OK) |
| — | Idle current (4.5 V, no keys pressed) | µA–low mA |6.14mA | Wait ~10–30 s after boot |
| — | Current while touching keypad / LEDs lit | mA | 437mA | Note if LEDs light up or speaker beeps |

---

## 3. Phase 1 — Live bus sniffing (Saleae, stock firmware intact!)

1. **`Si4463` SPI at power-up:**
   - **CONFIRMED (2026-12-02, Saleae Logic 4 @ 12 MS/s, Otii `4.5 V / 0.8 A`):**
     * Shared SPI bus with `GD25Q128EWIG` (`9F -> C8 40 18`, `"GATO"` read at `t=+22 ms`, `3 MHz` SCLK). Convenient test pads sit directly beside `GD25Q128EWIG`: Pin 2 = `MISO`/`SDO`, Pin 5 = `MOSI`/`SDI`, Pin 6 = `SCLK` (Pin 1 pad is Flash `CS#`, not `Si4463 nSEL`).
     * `Si4463` wakes at `t=+2.6 s` (`1,475` clean `nSEL` transactions), clocked at **`9.6 MHz`** (`38.4 MHz / 4`).
     * `PART_INFO (0x01)` confirms **`Si4463` rev C2A** (`0x22`, `ROMID 0x06`), followed by Silabs ROM patch upload (8-byte chunks + `0x44` CTS polling), `SET_PROPERTY` init (`FREQ_CONTROL INTE = 0x41` → **26 MHz crystal**), and 20-byte TX FIFO frames.
2. **`MSP430FR2675` ↔ `EFR32BG13` keypad bus:**
   - **CONFIRMED (2026-12-02, Saleae Logic 4 @ 12 MS/s, Otii `4.5 V / 0.8 A`):**
     * **I2C** on `MSP430FR2675` **Pin 9 (`P1.2 / UCB0SDA`)** and **Pin 10 (`P1.3 / UCB0SCL`)**, 7-bit slave address **`0x0A`** (`859` transactions).
     * Framing: `[CMD] [SUB/LEN] [PAYLOAD...] [CRC16_LO] [CRC16_HI]`.
     * **Checksum (verified 361/361 unique TX & RX frames, 2026-12-03):** Low 16 bits (little-endian) of **CRC-32/MPEG-2** (`poly = 0x04C11DB7`, `init = 0xFFFFFFFF`, MSB-first, `xorout = 0x00000000`) computed over all bytes before the 2-byte trailer.
     * Boot init (`t=+3.41–3.66 s`, updated 2026-12-04, exact capture order): `01 01 16 B8` polls (28 B read until `rx[11] != 0xFF`), `03 01` (30-byte CapTIvate config read), `04 10` (config write), `09 01`, `0C 01`, `01 01`, `07 02 00 00`, `05 02 01 00 1B 93` (enable sensing), `02 02 FF FF`, a 67 ms gap, then `1B 02 01 00` and `1A 02 01 00`. `probes/msp430_probe.c` replays exactly this sequence.
     * Event & data commands (2026-12-04): `02 02 FF FF D1 C8` returns a 16-bit clear-on-read event/status register (`0x0040`, `0x0200`, `0x0020`, `0x0004`, `0x0002`, `0x0001`), followed in stock firmware by `11 01` (30 B), `15 01` (26 B, byte 20 = `0xFC`), `17 02 00 00`, and `18 02 <00..17> <07..00>` (24 channels). Front PCB (`svk_board_front.jpg`, `keypad_front.jpg`) has **19** capacitive gold touch pads (4 top alarm-mode shields, 2 lock icons, `1–9`, `<`, `0`, triangle, mic; `SOS` and bottom-right dot are LED-only). Live bench test with 64-entry ring buffer + stock init through plastic (1805 polls) saw 0 events in `02 02 FF FF` (opcode scan results below).
     * **Stock raw-data sweep (decoded 2026-12-04 from capture 20261202_172631):** after an event the stock firmware reads `11 01`, `15 01`, `17 02 00 00`, then sweeps `18 02 <x> <y>` for `x = 00..17` hex (inner loop) and `y = 7..0` (outer loop), 192 reads. Each reply is `18 03 <b0> <b1> <count_lo> <count_hi> <tag> <crc>`; `x = 0..4` and `x = 10..` (hex) carry 16-bit counts around hex `2A73` / `2776`, `x = 5..9` return the constant `01 00 03 0F`. In the same capture the `11 01` reply gained non-zero bytes after events `0200` / `0020` (likely the touch/proximity state).
     * **Reply length rule:** byte 1 of a reply is the payload length in 16-bit words, rounded up (`01 0C` = 24 B, `03 0F` = 30 B, `0C 02` = 3 B, `18 03` = 5 B); the CRC follows the payload. The tools find the frame end by the CRC (`svk_bench.frame_len()`).
   - **Software-only opcode scan (2026-12-04, unit `2F48 ZCN4`, `tools/msp430_scan.py`, reproduced 3×):** each opcode `00..1F` (hex) was sent as `<op> 01 <crc>` (write-style `04 05 07 1A 1B` skipped, `02` sent as its stock `02 02 FF FF` poll; later builds also skip the ACK-only opcodes `08 0D 10 17 1E 1F`) after the stock init, with a `01 01` liveness check after every opcode.

     | Opcode | Reply (CRC-valid frame) | Notes |
     | :--- | :--- | :--- |
     | `00` | no CRC-valid frame (`00 00 55 00 25 FC …`) | unknown / not a read |
     | `01` | `01 0C` + 24 B | status block, byte 10..11 = `0E 02` once ready (`00 FF` while booting) |
     | `02` | `02 01 <evt_lo> <evt_hi>` | clear-on-read event register (`0040`, `0200`, `0020`, …) |
     | `03` | `03 0F` + 30 B | CapTIvate config read (mirror of the `04 10` write) |
     | `06` | `06 01 02 01` | new: 2-byte value |
     | `08`, `0D`, `10`, `1E`, `1F` | `<op> 00` | short ACK like the stock write commands `05`/`07`/`1A`/`1B` — treat as actions, not reads |
     | `09` | `09 02 01 01 01 01` | stock boot query |
     | `0A` | `0A 0C` + 24 B | new: `00 00 01 00 14 00 … 01 00 … 01 00` |
     | `0B` | `0B 06` + 12 B | new: `00 00 00 3F 3F FF 00 …` |
     | `0C` | `0C 02 00 01 01` | stock boot query |
     | `0E` | **no reply; MSP430 stops answering until the next power cycle** | never send (both the scan and production code skip it) |
     | `0F` | `0F 03 02 0E F9 46 00` | new: 5-byte value |
     | `11` | `11 0F` + 30 B (all zero at rest) | stock data read, likely touch/proximity state |
     | `12` | `12 0C 27 00 08 07 00 00 00 00 01 00 FF 00 FF 00 …` | new: 24-byte block |
     | `13` | `13 0F` + 30 B (zero at rest) | new: same size as `11` |
     | `14` | `14 0A` + 20 B (zero at rest) | new |
     | `15` | `15 0D` + 26 B (byte 20 = `FC`) | stock data read |
     | `16` | no CRC-valid frame | unknown |
     | `17` | `17 00` | stock |
     | `18` | `18 03 00 00 00 00 74` | stock raw-data read; the scan sent it without the `x y` arguments |
     | `19`, `1D` | `<op> 08` + 16 B (zero at rest) | new |
     | `1C` | `1C 0C` + 24 B (zero at rest) | new |

     **Raw counts at rest are zero:** with the full stock boot sequence (also without any opcode scan, keypad-map build) and nobody touching the keypad, no `02` event ever arrived and every `18 02 x y` count was `0` — first in three scan-build runs with the shorter early init (30–90 s each, 192 entries × about 80 sweeps), then re-checked with the keypad-map build and the full sequence above (one cold boot, 5 s baseline plus about 50 s of sampling, 0/192 non-zero), while the stock capture shows counts of about hex `2A73` right after event `0040`. Working hypothesis (not yet confirmed): the MSP430 stays in a low-power proximity/wake-on-touch mode and only fills the element data after a touch, which a person at the bench must trigger — `tools/keypad_map.py` records both events, `11` byte changes and channels that wake up. **Operator run 2026-12-04 (refutes the touch-wake idea for this init):** with the keypad backlight on (probe now lights both `IS31FL3235A` drivers after the boot wait), touching and holding shields 1–4 and the left lock for 3 s each gave no `02` event, no `11` byte change, no raw count above 0 and no woken channel. The replayed stock init therefore does not start sensing on its own; the stock firmware must send something else (or react to an MSP430 interrupt line) before event `0040` and the counts appear. Next: find an MSP430 -> EFR32 IRQ pin, or Saleae-capture `I2C1` on a stock unit while touching a pad.
     * **Offline re-decode of the stock capture (2026-12-04, `20261202_172631`, Saleae Ch2 = `SCL`, Ch3 = `SDA`, 859 transactions, all to `0x0A`; the operator pressed `1 2 3` from about t = 5 s):**
       - **The stock EFR32 does not poll blindly.** After the init (`1A` at 3.659 s) the bus is silent until `02` at 6.047 s (event `0040`), then silent again from 6.326 s until 11.539 s (event `0040`, then `0200`, `0020`). Only after `0020` does it poll `02` every 0.33–0.35 s, and at 13.504 s it sends `05 02 00 00` (sensing off). So an MSP430 attention line (IRQ) tells the EFR32 when to read; `PB11` is still the prime candidate.
       - **Operator-free "sensing is running" check:** byte 5 of every `18 03` reply payload is `base + x`: stock `base = 0x34` in both sweeps 5 s apart, while our probe gets `base = 0xE9` with all counts `0` (`scratch/svk_msp430_raw.log`). The base therefore looks like a pointer into an element table that is not set up in our runs. Success criterion for any experiment: base `0x34` and counts around hex `2A73` / `2776` / `13xx`, no touch needed.
       - Stock `18` table: `x = 05..0C` return the constant `01 00 03 0F` (unused slots); `x = 00, 0D..13` carry a 16-bit count (`2A73`, `1376`, `2775`, `2B76`), and `x = 01..04` / `14..17` look like derived data (bytes 1–2 track the count low byte).
       - Config: the MSP430 boots with `03` bytes 22/28 = `01`/`DE`, the EFR32 writes `02`/`FE` (as the probe does), so the config is not kept across MSP430 resets. At 12.505 s the stock firmware rewrites `04` with bytes 8–9 = `CB 03` instead of `00 04` (a tuned value, probably a threshold or conversion setting).
       - Only the keypad I2C bus was recorded, so the EFR32 GPIO states during the stock boot are unknown. Our images differ from stock outside I2C: `PF6` (aux rail) is held LOW, `PD14`/`PF2`/`PF3` are left as inputs, and nobody reacts to an IRQ.
     * **Bench candidates to start sensing (ranked; each can run unattended with the base-`0x34` check above):**
       1. `PF6` aux rail HIGH (+13.5 mA, 180 mA inrush) before the MSP430 boots, then the stock init. A rail the keypad front end needs fits "replayed I2C is right but nothing senses".
       2. `PC6` reset sequencing: hold `PC6` LOW from boot, set rails, release, wait for the first ACK (stock: about 2.4 s), then init. Matches the stock order in which the MSP430 boots after the EFR32.
       3. One at a time: `PD14` (77 mA), `PF2`, `PF3` HIGH (measured loads, external pull-downs, so stock drives them actively).
       4. Slow polling: after init, no `02` reads for 3 s (stock waits 2.4 s for the first event); fast clear-on-read polling during the MSP430 baseline calibration may keep it from finishing.
       5. Right after init, read the stock follow-up `11`, `15`, `17 02 00 00`, one `18` sweep and `03` without waiting for an event.
     * **Bench result (2026-12-04, unattended, `tools/msp430_start_test.py`, probe `-DMSP430_START_TEST=1..9`, 15–25 s cold boots, `scratch/msp430_start_test*.json`):** candidates 1–5 (`PF6`, `PC6` sequencing, `PD14`, `PF2`, `PF3` HIGH) change nothing (base `0xE9`, all counts 0, no event). Test 6 (no `02` reads for 3 s after the init) gets the stock event `0040` for the first time, but counts stay 0; test 7 (`15 01` + `17 02 00 00` before each sweep, no wait) gets nothing. **Tests 8 (= 6 + 7) and 9 (8 + `11`/`03` after the sweep and a 0.33 s pace) start sensing: all 192 raw counts non-zero, `x = 0` reads hex `2A78` (stock `2A73`), base `0x35`.** So the MSP430 needs a quiet period after the init to finish (and report `0040`), and `17 02 00 00` must precede the `18` reads. `tools/keypad_map.py` now builds the probe with `-DMSP430_START_TEST=8`; the touch mapping itself still needs an operator.
     * **Operator run with sensing started (2026-12-04, `keypad_map.py`, start test 8, `scratch/svk_keypad_map_started.json`):** 192/192 raw counts non-zero at rest, and for the first time our firmware gets touch events: `0240`, `0020`, `0200`, `0001` (shield 2 window), `0040` (left lock), `0400` (digit 4). **The tamper switch gives event `0002` on both press and release** (press also `0040`). No `11` byte changed and no EFR32 pin toggled. The raw-count deltas are not usable for mapping: the same top channels (`x = 0C`, a constant slot in the stock table) repeat over several pads and most of `x = 05..0C` move by about +4500 together, so the counts drift rather than follow a pad. The window attribution is also weak: events that land in the 1 s release window are dropped, and an early Enter shifts them to the wrong pad. Next: log each `02` event with a timestamp and a snapshot of the reads that are zero at rest (`11 13 14 19 1C 1D`), and attribute events by the operator's Enter times.
     * **`keypad_map.py` v2 and unattended checks (2026-12-04):** the probe built with `-DMSP430_EVENT_LOG` logs every `02` event with its time and a 136-byte snapshot of `11 13 14 19 1C 1D`; the tool reads the firmware clock at each Enter, flushes typed-ahead keys and attributes events by time (`--auto` runs it without prompts). Two runs with nobody touching the keypad: start test 8 reports `0040` at once, then `0240`, `0020`, `0200` about 29 s after boot and from then on `0020` every 0.36–0.40 s; start test 10 (one `15`/`17`/`18` pass, then only `02` polls at 0.33 s, closest to the stock traffic) shows the same steady `0020` stream. So `0020` is a periodic "scan data ready" report while the MSP430 is in active mode (stock also polls every 0.33 s after `0020` and ends it with `05 02 00 00`), not a touch, and the events of the first operator run were not caused by the touches. In active mode `11` byte 0 and byte 24 count up by 2 per event and `13` fills like a ring buffer of rising values; `1D` holds a constant 16-byte block from the start. Pad mapping must therefore compare the snapshot payloads (`11`/`13`/`14`/`1C`) inside each touch window with the rest period, not the event codes.
     * **v2 operator run (2026-12-04, start test 8, `scratch/svk_keymap2_operator.json`, 15 events in 5.5 min):** the `0240`/`0020`/`0200` burst at **28 708 ms** after the init is identical to the run without an operator, so it is an MSP430-internal step, not a touch; here it ended with `0001` and the `0020` stream did not start. After that the MSP430 stayed in its wake-on-touch mode: touches gave only a single `0040` (inside the windows of shield 3, digit 1 and `<`; others between steps, probably a pad touched before or after Enter), once followed by `0010` and `0400`, and most pads gave nothing. The tamper switch gave `0002` (twice, about 8 s apart, press and release). The only snapshot field that changes with touches is **`19`: 8 signed 16-bit values** (for example `-3 -19 22 0 -8 -12 117 -9` after digit 1), probably per-sensor deltas; `11`, `13` and `1C` stay fixed after the 29 s step. Conclusion: our loop leaves the MSP430 in low-power proximity mode; the stock EFR32 answers each `0040` with `11`, `15`, `17 02 00 00`, a `18` sweep, `11` and `03`, after which the stock MSP430 reports `0200` and the `0020` stream (active mode with per-pad data), and later rewrites `04` and sends `05 02 00 00`. Next: an event-driven build that answers `0040` exactly like stock and reads `19` on every event, then one pad touched several times as a first check.
     * **Start test 11 (event-driven stock wake handling, 2026-12-04, `build_keymap11`, `scratch/svk_keymap11_*.json`):** after the boot `0040` the MSP430 goes into active mode and reports `0020` every 0.36 s for about 10 minutes with nobody touching (`11` bytes 0/8/12/24 count up, `14` holds 16 small per-channel values that change slowly). The first touch (digit 5, just before its Enter) changed `14` strongly, set `11` byte 23 to `0x39`, and raised `0021`, `0408`, `0010`, `0018`; the `0020` stream then stopped (so `0001` looks like "leaving active mode") and `11` froze. Later touches of 5 and 1 gave `0040` (answered with the stock wake sequence) followed by `0008`/`0010`/`0018`, but never active mode again, and the three touches of 5 gave three different patterns. `19` changes on every such event (8 signed 16-bit values, for example `0 3 8 1 4 6 3 18` and `1 12 -12 1 -2 7 7 -13`), but not repeatably per pad. Working event-bit guess: `0001` leave active mode, `0002` tamper, `0008`/`0010` proximity or touch change, `0020` scan data ready, `0040` wake. The stock firmware sends `05 02 00 00` 2 s after a touch and `05 02 01 00` in the init, so `05` may switch between wake-on-touch and active scanning. Next: on each `0040`, send `05 02 01 00` after the stock wake sequence and check whether the `0020` stream returns with `14` / `11` byte 23 per pad.
     * **Start test 12 (= 11 + `05 02 01 00` after every wake, 2026-12-04, `scratch/svk_keymap12_operator.json`):** no idle `0020` stream after boot this time. The first touch of digit 5 gave the full stock pattern: `0260` (`0200` + `0040` + `0020`), five `0020` reports, `11` byte 23 = `0x48`, then `0001` about 1 s after the release. Every later touch (5 twice, 1 twice) gave at most one `0040`/`0008`/`0010`/`0018`/`0440` (some outside the windows) and never active mode again. The front plastic lay loose on the PCB during all runs; CapTIvate calibrates its baseline at power-up, so a loose cover with an air gap (or a cover moved after boot) gives weak, inconsistent touch deltas and may also explain the spontaneous events. Next run: cover pressed flat in its mounted position before power-on (or a gloved finger directly on the bare pads), then repeat test 12 with one pad.
     * **Start test 12 with the cover fixed flat before power-on (2026-12-04, `scratch/svk_keymap12_cover.json`): first repeatable touch signal.** The first touch of 5 (pressed hard) again gave `0260`, then `0201` (end of active mode). After that every gentle touch gave **`0008` about 1 s after the finger lands and `0010` about 1 s after it lifts** (digit 1 three times out of three, digit 5 once; harder presses worked worse than a light touch). At each `0008` read `19` (8 signed 16-bit values) shows which channel moved: digit 1 → channel 4 (`18`, `21`, `24`), digit 5 → channel 2 (`21`); channel 7 is high on every touch (`10`–`32`, probably a shared or proximity element). Working event map: `0008` touch, `0010` release, `0040` wake, `0200` first touch in active mode, `0001` leave active mode, `0002` tamper, `0020` scan data ready. Eight channels for 19 pads suggests a matrix (for example 3 columns + 4 rows for the 12 keys) or grouped pads; the full map needs one gentle touch per pad.
     * **Full map run (2026-12-04, start test 12, cover fixed, one light touch per pad, `scratch/svk_keymap12_full.json`):** 17 `0008`/`0010` pairs; the operator touched each pad 1–3 s before Enter, so `0008` is matched to the next step. The first touch (shield 1) again went into active mode (`0260`, `0020` ×7, `0001`). Dominant channel of read `19` at `0008` (value):

       | Pad | `19` channel | Pad | `19` channel | Pad | `19` channel |
       | :--- | :--- | :--- | :--- | :--- | :--- |
       | `1` | 4 (15) | `2` | – (stale) | `3` | 5 (41) |
       | `4` | 4 (30) | `5` | 2 (21) | `6` | 5 (24) |
       | `7` | 4 (23) | `8` | 2 (31) | `9` | 5 (38) |
       | `<` | 4 (20) | `0` | 1 (37) | triangle | – (stale) |
       | lock left | 4 (28) | lock right | 5 (65) | shield 4 | 5 (20) |
       | mic | 6 (45) | shield 2 | 2 (15, weak) | shields 1/3 | – |

       So `19` holds **column-like channels**: channel 4 = left column (`1 4 7 <` and the left lock), channel 5 = right column (`3 6 9`, right lock, shield 4), channels 2/1 = middle column (`5 8 0`), channel 6 = mic (also the tamper release, 93). Channel 7 rises with rows 1–2 (`1` 12, `4` 27, `5` 30) but not clearly per row; channels 0 and 3 stay near 0. `11`, `13`, `14` and `1C` did not change between touches. The pad identity within a column must come from a read the snapshot does not include: the stock firmware reads `15` (26 B) and the `18` sweep after an event, so the next build adds `15` and the `18` counts to the event snapshot.
     * **v3 run (2026-12-04, start test 12, cover fixed, snapshot + `15` + 192 `18` counts per event, `scratch/svk_keymap12_v3.json`):** 19 touches (`0008`) and 17 releases (`0010`), all pads except shields 1 and 3. **The `18` table is 8 channels × 24 entries: `y` is the channel, the same channel as in `19`** (the touch-minus-release count deltas line up along one `y` for every `x`: shield 4 / `3` / `9` → `y5`, left lock / `1` / `7` / `<` → `y4`, `5` / `4` → `y7`, `8` → `y2`, `0` → `y1`, mic → `y6`); `x` looks like 24 samples of each channel. `19` at the touch (top channels): `1` ch4 23 + ch7 8; `2` weak (ch7 8); `3` ch5 40 + ch2 17; `4` ch4 25 + ch7 25; `5` ch2 13 + ch7 13; `6` ch5 32 + ch2 11 + ch7 9; `7` ch4 25 + ch6 7; `8` weak (ch7 7); `9` ch5 30; `<` ch6 −26 + ch5 9; `0` weak (ch4 7, `18` `y1` −21); triangle ch2 21 + ch1 11; mic ch6 31; left lock ch4 24; right lock ch5 46–58 + ch2 16–18; shield 4 ch5 74 + ch2 16; tamper release ch6 128. `15` only shows counters that grow during the run (bytes 0/1, 6, 10, 11, 12), not a pad code. **So the MSP430 exposes 8 self-capacitance channels, not 19 keys:** ch4 ≈ left column, ch5 ≈ right column (with ch2 crosstalk), ch2/ch1 ≈ middle column, ch6 ≈ bottom area (mic, `<`, tamper), ch7 rises for rows 1–2. The stock EFR32 must decide the pad from these channel patterns (it reads the full `18` table after each event). A reliable map needs several touches per pad to build per-pad channel signatures.
     * **Three rounds of all pads (2026-12-04, `scratch/svk_keymap12_x3.json`; in round 2 the tamper switch was pressed instead of shield 1) + `tools/keypad_signatures.py`:** 52 touches matched to pads. Leave-one-out nearest centroid on the normalised `19` vector: **21/52 per pad, 38/49 per column group** (left `1 4 7 <` + left lock, middle `2 5 8 0` + triangle, right `3 6 9` + right lock + shield 4, mic). So `19` (and the `18` table, the same 8 channels) tells the column/area reliably but not the pad within a column; `2`, `8`, `0` and `<` stay weak and are often confused. The per-pad decision is therefore not in these reads. Best lead: in active mode (first touch after boot, event `0200`) `11` byte 23 changed per run (`0x39`, `0x48`, `0x16`→`0x39`), which may be a key index; our probes never get back into active mode after the first touch. Next: copy the stock exit (`04` rewrite with bytes 8–9 = `CB 03`, then `05 02 00 00` about 2 s after the touch) so each wake starts a fresh active session, and log `11` byte 23 per touch.
     * **Start test 13 (= 12 + stock session end: `04` rewrite with `CB 03` ~1 s and `05 02 00 00` ~2 s after each `0200`, 2026-12-04, `scratch/svk_keymap13.json`, pads `1 5 9 1 5 9 2 6 7 2 6 7 0 0`):** again only the first touch (digit 1) started an active session (`0260`, `0020` ×6, `0001`); `11` byte 23 wobbled `04`/`02` during it and ended at `1A` → `0x39`, the same `0x39` that digit 5 left in earlier runs, so **byte 23 is not a key code**. After that, the wake `0440` plus the stock wake sequence and `05 02 01 00` never brought `0200` back, but every later touch gave a clean `0008`/`0010` pair (10 touches, 9 releases). Conclusion for now: the replayed protocol gives touch/release events and 8 channel values (column/area level), not the pad. Open options: find the missing command that re-arms per-touch active sessions (stock EFR32 traffic between touches was not captured), or capture a second stock unit with Saleae while touching each pad; with only the 8 channels a pad decoder would need finer per-pad signatures than the 21/52 reached so far.
     * **Start test 14 (unattended re-arm table, 2026-12-04, `tools/msp430_rearm_test.py`, `scratch/msp430_rearm_test.json`):** after `05 02 00 00` stopped the `0020` stream, only candidates containing `05 02 01 00` restarted it (`05 on` alone 14 reports in 5 s, `04` + `05 on` 13, `07` + `05 on` 13, `1B`/`1A` + `05 on` 13, full stock init 14); `1B`/`1A`, `17`, `08`, `0D`, `10`, `1E`, `1F` alone did nothing, and the MSP430 kept answering throughout. So **`05 02 01 00` / `05 02 00 00` switch active scanning on/off**, but only after the MSP430's own step about 28 s after boot (before it, and in start test 15 below, `05 on` alone or `05 off` + `05 on` does not start the stream).
     * **Start test 15 (= 11 + `05 off` / `05 on` whenever the `0020` stream stops for 1.5 s, 2026-12-04, `scratch/svk_keymap15.json`, 40 s rest, pads `1 5 9 1 5 9 2 6 7 2 6 7 0 0`):** the stream ran from about 23 s until the first touch, which gave `0021` (touch + leave active mode) and `0400`; after that the re-arm never brought the stream back, while all 14 touches gave clean `0008`/`0010` pairs. `11` and `14` stayed frozen from the first touch on. **Status:** the replayed protocol reliably gives touch, release and tamper events plus 8 channel values (column/area level); which pad was touched is not exposed in any read tried (`11 13 14 15 18 19 1C 1D`), and active mode cannot be re-entered after a touch with the commands found so far. Further progress needs a new idea (for example decoding the MSP430 FRAM image, which the SBW interface could read if it is not locked) rather than more replay variants.
     * Note (2026-12-04): `PB12` (watched as Hi-Z input) tracks the switched LED/NFC rail active-LOW (`1 -> 0` when `is31_init()` turns the rail ON, `0 -> 1` when `is31_set_rail(false)` turns it OFF).
     * **Pin watch (2026-12-04, `-DMSP430_GPIO_WATCH`, `tools/msp430_gpio_watch.py`, no operator):** firmware edge log on the free pins `PB11 PB12 PB14 PC6 PC7 PC8 PD14 PF2 PF3` over a cold boot, the stock init, the DECT wake at ~9.25 s and one `PC6` MSP430 reboot plus second init (3 runs, 45 s each): no MSP430-driven edge on any of them. Pull test (none / internal pull-down / pull-up): `PB11` reads `1` even with the pull-down (external pull-up or driven HIGH: the only free pin that idles HIGH, so the prime candidate for an open-drain MSP430 attention line, unconfirmed); `PB14`, `PC7`, `PC8` follow the internal pull (floating, probably unconnected); `PD14`, `PF2`, `PF3` stay `0` (external pull-down); `PB12` follows the LED rail. An IRQ, if any, must therefore only assert once sensing is active, which the replayed init does not start.
3. **2× `IS31FL3235A` LED driver I2C bus:**
   - **CONFIRMED (2026-12-03, Saleae Logic 4 @ 12 MS/s, Otii `4.5 V / 0.8 A`, 10 s boot capture):**
     * `2,230` I2C transactions on `PF4` (`SDA`) / `PF5` (`SCL`), **100 % ACK (`0` NACKs)**.
     * Exact 7-bit slave addresses: **`0x3C`** (`AD = GND`, `1,467` writes) and **`0x3F`** (`AD = VCC`, `763` writes).
     * Boot init (`t=+4.018 s`): `0x00 = 0x01` (normal mode), `0x4B = 0x01` (22 kHz PWM), `0x2A..0x45 = 0x01` (enable all 28 outputs at `I_max`), PWM updates + `0x25 = 0x00` (update latch), followed by `0x4F = 0x00` (reset) at `t=+6.815 s`.
     * Active boot channels: `0x3C` drives **22 channels** (`OUT06..OUT23` in 6 RGB triplets peaking at `35/20/20`, plus 4 single-color channels `OUT02, OUT24..OUT26` peaking at `35`); `0x3F` drives **11 single-color channels** (`OUT08, OUT09, OUT11..OUT17, OUT19, OUT20`, peaking at `35`).
     * `SDB` (pin 29, shared between both chips) is **actively driven HIGH** during LED operation (`t=+4.017..6.929 s`) and pulled LOW afterwards (exact `EFR32BG13` control GPIO / switch FET still to be traced).
4. **`NXP 96403` NFC/RFID reader SPI:**
   - **CONFIRMED (2026-12-03, Saleae Logic 4 @ 12 MS/s on the 4 left-edge gold test pads, Otii `4.5 V / 0.8 A`):**
     * **SPI** bus (`~6 MHz` clock on pad #3, data on pads #2 and #4) with two boot init bursts at `t=+2.35 s` (`0.6 ms`) and `t=+6.59 s` (`4.7–5.2 ms`), after which the reader sleeps until keypad wake.
5. **Gateway 868.950 MHz `sniff`:**
   - **CONFIRMED (2026-12-01 & re-verified 2026-12-02, `COM9` `lolin_s2_mini_eval`, Otii `4.5 V / 0.8 A`, 15 s boot capture):**
     * **4 strong frames received** on `CC1101#1` (`868.950 MHz` 2-FSK 38.4 kBaud `D3 91`), `RSSI -38 to -56 dBm`, `LQI 56–62`, `fe = -41.3 kHz`!
     * Timestamps after power-on: `t=+4.0s`, `+5.6s` (`+1.65s`), `+7.6s` (`+1.99s`), `+11.6s` (`+4.01s`) (hub search / boot announcement with exponential backoff).
     * Identical 20-byte prefix (except byte 2: `29`/`35`/`21`/`2D`): `EC F1 xx 99 A9 EA 99 DB 15 85 2D B0 5E A1 99 51 4C 5A 76 DC ...`
     * Otii boot/active current at `4.5 V`: inrush peak `309.6–391.4 mA`, `t=1–2s` `~3.3–5.8 mA`, `t=3–14s` `~82–120 mA` mean (LEDs + `Si4463` TX peaks up to `220 mA`).

---

## 4. Phase 2 — SWD probe (read-only first!)

Once `EFR32BG13` SWD pads (`VDD`, `GND`, `SWCLK`, `SWDIO`, `RESETn`) are confirmed in Section 1.2:

| Check | Result |
| :--- | :--- |
| Probe (`Pi Debug Probe` / OpenOCD / pyOCD) | Raspberry Pi Debug Probe (`D` port: Orange `SWCLK` → `TC-Left` Pad 3, Yellow `SWDIO` → Pad 7, Black `GND` → `BAT-`/Pad 5; **do NOT connect Pad 1 `4.49 V` or Pad 10 `4.24 V`**), `pyOCD` `DebugPort.connect()` @ 100 kHz |
| `DPIDR` read | **`0x2BA01477`** (confirmed 2026-12-02 in `0.01 s`, read-only) |
| AAP / Debug lock state | **`AP[0] IDR = 0x26E60011`** (Silicon Labs Series 1 AAP — **debug-locked**, recoverable via `AAP DEVICE_ERASE`, **NOT erased yet**) |
| `GD25Q128EWIG` dump (optional, 3.3 V) | Pending |

---

## 5. Confirmed `EFR32BG13P532HG` peripheral pin map (2026-12-03, passive DMM)

Verified by unpowered DMM continuity against `EFR32BG13P532HG` (QFN-48, Pin 1 = top-left):

| Function | Peripheral Pin / Pad | `EFR32` Pin | `EFR32BG13` Port / Route | Notes |
| :--- | :--- | :---: | :--- | :--- |
| **SWD `SWCLK`** | `TC-Left` Pad 3 | **1** | `PF0` (`DBG_SWCLK`) | Verified `0x2BA01477` |
| **SWD `SWDIO`** | `TC-Left` Pad 7 | **2** | `PF1` (`DBG_SWDIO`) | Verified `0x2BA01477` |
| **LED drivers `SDA`** | Both `IS31FL3235A` pin 34 | **5** | `PF4` (**`I2C0_SDA` LOC28**) | Via `100 Ω`; `0x3C` & `0x3F` (`I2C1` cannot route to `PF4/PF5`) |
| **LED drivers `SCL`** | Both `IS31FL3235A` pin 35 | **6** | `PF5` (**`I2C0_SCL` LOC28**) | Via `100 Ω`; `0x3C` & `0x3F` |
| **LED drivers `SDB`** | Both `IS31FL3235A` pin 29 | **22** | **`PB13`** (GPIO out, active HIGH) | Bench-verified 2026-12-03 via I2C0 ACK + Otii (+52 mA LEDs at PWM=60; needs ~35 ms rail/chip startup settle) |
| **`PAM8945` Amp `EN`** | `PAM8945` (`P8945`) pin 8 | **8** | `PF7` (GPIO out, active HIGH) | `4 W` Class-G amp (`4 Ω` speaker on pins 2/3, `IN+`/`IN-` from RF shield via AC caps); hold LOW to keep silent |
| **`RFVDD` (`3.3 V` rail)** | `TC-Left` Pad 9 + switch supply | **9** | `RFVDD` (power, **not GPIO**) | Confirmed `0.7 Ω` to pins 18 (`AVDD`), 34 (`IOVDD`), 39/40 (`VREGVDD`/`DVDD`); scan switch sense GPIOs in FW |
| **`RESETn`** | `TC-Left` Pad 10 | **12** | `RESETn` | Measured `4.24 V` active — do NOT connect to 3.3 V probe |
| **`AVDD` / `IOVDD`** | `3.3 V` supply rail | **18, 34** | `AVDD` / `IOVDD` (`3.3 V`) | Confirmed shorted to pins 9, 39, 40 (`3.3 V` rail) |
| **`GD25Q128` `CS#`** | `GD25Q128EWIG` pin 1 gold pad | **24** | `PD15` (GPIO out) | Shared SPI flash chip select; JEDEC `0xC84018` verified in FW |
| **Shared SPI `MOSI`** | `GD25Q128` pin 5 / `Si4463` pin 14 (`SDI`) | **25** | `PA0` (`USART0_TX`, LOC0) | Shared SPI (`GD25Q128` + `Si4463`) |
| **Shared SPI `MISO`** | `GD25Q128` pin 2 / `Si4463` pin 13 (`SDO`) | **26** | `PA1` (`USART0_RX`, LOC0) | Shared SPI (`GD25Q128` + `Si4463`) |
| **Shared SPI `SCLK`** | `GD25Q128` pin 6 / `Si4463` pin 12 (`SCLK`) | **27** | `PA2` (`USART0_CLK`, LOC0) | Shared SPI (`GD25Q128` + `Si4463`) |
| **`Si4463` `nSEL`** | `Si4463` pin 15 | **28** | `PA3` (`USART0_CS`, LOC0) | `Si4463` chip select |
| **`Si4463` `nIRQ`** | `Si4463` pin 11 | **29** | `PA4` (EXTI) | `Si4463` interrupt |
| **`Si4463` `SDN`** | `Si4463` pin 1 | **30** | `PA5` (GPIO out) | `Si4463` shutdown (active high) |
| **RF / Digital `GND`** | Metal RF shield & antennas | **37** | `VREGVSS` | Not directly shorted to `BAT-` (reverse-polarity FET / shunt) |
| **`MSP430` keypad `SDA`** | `MSP430FR2675` pin 9 (`UCB0SDA`) | **47** | `PC10` (**`I2C1_SDA` LOC19**) | Via `100 Ω`; I2C slave `0x0A` (`I2C1` avoids conflict with `I2C0` on `PF4/PF5`) |
| **`MSP430` keypad `SCL`** | `MSP430FR2675` pin 10 (`UCB0SCL`) | **48** | `PC11` (**`I2C1_SCL` LOC19**) | I2C slave `0x0A` |
| **Shared `RESETn` (DECT + `MSP430`)** | DECT/ULE shield + `MSP430` reset | **43** | **`PC6`** (externally pulled HIGH) | `PC6 = LOW` shuts down the `26.5 mA` unpaired DECT/ULE wake (`240 µA` total EM2 floor), but also resets `MSP430FR2675` (~1.5 s reboot on release; `MSP430` pin 1 has continuity to `3.3 V` / pin 40) |
| **LED/aux latched rail OFF / ON** | `IS31FL3235A` + `CLRC66303` rail latch | **46 / 23** | **`PC9`** (OFF) / **`PB15`** (ON) | 20 ms LOW pulse on `PC9` latches rail OFF (`-723 µA`, `led: 1 -> 0`, `MSP430` stays alive); 20 ms HIGH pulse on `PB15` latches rail back ON (`77 mA` cap inrush, `led: 0 -> 1`) |
| **`NXP 96403` NFC I2C** | `CLRC66303` (`reg 0x7F = 0x1A`) | **5 / 6** | `PF4` / `PF5` (**`I2C0` `0x28`**) | Shares `I2C0` bus and `PB13`/`PC9`/`PB15` rail with the two `IS31FL3235A` LED drivers |
| **Battery ADC (`VBAT+ / 2`)** | `VBAT+` resistor divider | **22 (D)** | **`PD13`** (`ADC0 APORT4XCH5`) | Bench-verified `2250 mV ± 2 mV` at `4.50 V` (`batt_mv = 2 * V_PD13`, `4500–4510 mV` live on `COM9`) |

## 6. Phase 3 — External flash contents, audio path & DECT/ULE module

### 6.1 `GD25Q128EWIG` contents (read-only SWD dump, 2026-12-04, unit `2F48 ZCN4`)

Dumped with `firmware/tools/ext_flash_dump.py` (`probes/ext_flash_dump.c` sends only `9F`/`AB`/`03`; every partition read twice with identical SHA-256, about `51 KB/s` over SWD at 1 MHz). Dumps stay outside the repository (vendor firmware/audio).

| Partition | Offset | Size | Content on this unit |
| :--- | :--- | :--- | :--- |
| table | `000000` | 7 × 16 B | `<name:4> <offset:BE32> <size:BE32> <reserved:4>` |
| `GATO` | `001000` | 4 KB | 4 bytes used (`00 00 70 64`), rest erased |
| `FOTA` | `002000` | 1.75 MB | erased (no staged update) |
| `BEFR` | `1C2000` | 512 KB | erased (no EFR32 backup image) |
| `BNRF` | `242000` | 256 KB | 128 688 B used, entropy 7.999 bit/B |
| `BDEC` | `282000` | 1 MB | 385 808 B used, entropy 7.999 bit/B |
| `FSP0` | `382000` | 12.4 MB | 5.76 MB used: plain `ffs_v001` file system (not encrypted) |
| `REC0` | `FE0000` | 128 KB | erased |

`BNRF` and `BDEC` look like encrypted images (inference, not proven): entropy 7.999 bit/B, both lengths are multiples of 16, no repeated 16-byte block (which argues against AES-ECB only if the plaintext had repeats), and both start with the same 16-byte block — consistent with one key and IV over images that share a first plaintext block, or with a stored IV/plaintext header. The stock EFR32 firmware was destroyed by the AAP device erase and `BEFR` is empty, so no plaintext DECT/ULE or stock EFR32 code was identified on this board's SPI flash. The key is not known; no decryption was attempted.

Offline structure tests (2026-12-04, host analysis of the dumps):
- Both images look like uniform random data: byte χ² 244 (`BNRF`) and 301 (`BDEC`) at 255 degrees of freedom, `zlib -9` gains nothing (ratio 1.0004), and no 4 KB window drops below 7.9 bit/B. Every byte after the used length is `FF`. There is no plaintext header or trailer: no length field in the first 64 bytes (LE or BE), and the last 64 bytes are random too, so any signature or MAC is encrypted or stored elsewhere.
- No keystream reuse: `BNRF XOR BDEC` (from block 1 on) has 7.998 bit/B and 530 zero bytes in 128 672 (about 1/256, as for random data). If both were AES-CTR/OFB under one key and nonce, the XOR would equal the XOR of two plaintexts and show code structure. So the shared first block plus otherwise unrelated blocks is consistent with AES-CBC (or another chained mode) with a fixed IV over images whose first 16 plaintext bytes are equal (for example a common header), or with a 16-byte IV/header stored in front of each image. No other 16-byte block is shared between or inside the images.
- Unlike `FSP0`, neither image uses the ffs 4 KB sector chain (no sector headers at 4 KB boundaries).
- `GATO` (`00 00 70 64`) is still unexplained: it matches neither used length (`BNRF` `0x1F6B0`, `BDEC` `0x5E310`) in either byte order.

### 6.2 Speaker path (`PAM8945`)

- `PAM8945` `IN+`/`IN-` are AC-coupled from inside the DECT/ULE shield (visual PCB trace, `images/svk_closeup_pam8945_amp.jpg`; confirm with a continuity check); the EFR32 only drives `EN` (`PF7`). If that holds, the EFR32 has no audio route of its own to the amplifier, so chimes, siren and voice need the DECT/ULE module awake (`PC6` HIGH, about `26.5 mA`) and a yet unknown command on its host interface.
- **`FSP0` audio clips decoded (2026-12-04, host analysis of the dump):** header `ffs_v001`, then a directory of 16-byte records `<name:8, NUL-padded ASCII> <size:LE32> <offset:LE32>` (offsets relative to the partition): 41 numbered clips `1`..`42` (`17` is absent) plus a 4-byte `ver` file (`01 01 06 00`, probably version 1.1.6), 5.65 MB of payload. Files are stored in a **chain of 4 KB sectors**: every sector starts with a 16-byte header `FF FF FF FF <00 = in use> FF FF FF <next sector offset:LE32, FFFFFFFF = last> FF FF FF FF` and holds 4080 payload bytes; the directory `size` is the logical (payload) size, and each file takes `ceil(size / 4080)` consecutive sectors on this unit. The first extraction (before the chain was found) read each file as one contiguous block, so its WAVs had 8 garbage samples every 4080 bytes and lost the last 16 bytes per sector; `firmware/tools/fsp0_extract.py` follows the chain (synthetic host test `tests/test_svk_fsp0.py`). The file payload is a `DOTA` chunk: `'DOTA' <LE32 = clip file size> 01 01 <clip id:8> 00 14 00 <rate:LE16 = 0x5DC0 = 24000> 00 00 00 00`, then **uncompressed signed 16-bit little-endian mono PCM at 24 kHz** (no codec: adjacent-sample correlation 0.90–0.99 for LE vs about 0.05 for BE; the high entropy is just 16-bit PCM). Clips are 0.03–7.5 s. Content (Whisper large-v3 on the chain-correct WAVs: every voice clip is detected as Swedish, probability 0.96–1.00 except clip `29` at 0.66 with a correct Swedish transcript; on the tone clips Whisper only hallucinates filler text, as expected without speech). Spoken text below is the Whisper transcript with obvious mishearings corrected in brackets (the brand name, "har [löst] ut", "[återställd]"); `P(sv)` = Whisper language probability:

  | Clip | Spoken text (Swedish) | English | P(sv) |
  | :--- | :--- | :--- | :--- |
  | `1–10` | — | tones/chimes: key click (`1`, 33 ms), beeps and jingles around 1 kHz (`2`, `3`, `9`, `10`), 440 Hz (`4`), 293 Hz (`5`), 3.1 kHz (`6`), 2.5 kHz (`7`), 740 Hz (`8`) | — |
  | `11` | "Vänligen identifiera dig." | Please identify yourself. | 0.96 |
  | `12` | "Identifiera dig nu." | Identify yourself now. | 0.99 |
  | `13, 14` | "Fel kod, vänligen försök igen." | Wrong code, please try again. (identical clips) | 0.98 |
  | `15` | "Larmar på." | Arming. | 1.00 |
  | `16` | "Larmar på skalskydd." | Arming perimeter (shell protection). | 1.00 |
  | `18` | "Larmar på om 10 sekunder." | Arming in 10 seconds. | 1.00 |
  | `19` | "Systemet är avlarmat." | The system is disarmed. | 1.00 |
  | `20` | "Vattendetektor larmar." | Water detector alarm. | 1.00 |
  | `21` | "För att larma på ändå måste du välja vilket larmläge du vill fortsätta med." | To arm anyway, you must choose which alarm mode to continue with. | 1.00 |
  | `22` | "Varning! Dörr eller fönster är öppet." | Warning! Door or window is open. | 1.00 |
  | `23` | "Strömtillförseln är förlorad på någon av systemets enheter." | Mains power is lost on one of the system's devices. | 0.99 |
  | `24` | "Systemet har ett övervakningsfel." | The system has a supervision fault. | 0.98 |
  | `25` | "Systemet larmar för sabotage." | The system reports a tamper alarm. | 1.00 |
  | `26` | "Ingen kommunikation med [Verisure] larmcentral, se mina sidor för mer information." | No communication with the [Verisure] alarm receiving centre, see My Pages for more information. | 0.99 |
  | `27` | "Begränsad kommunikation med [Verisure] larmcentral, se mina sidor för mer information." | Limited communication with the [Verisure] alarm receiving centre, see My Pages for more information. | 1.00 |
  | `28` | "Lågt batteri på någon av systemets enheter." | Low battery on one of the system's devices. | 0.99 |
  | `29` | "Strömtillförseln är återställd." | Mains power is restored. | 0.66 |
  | `30` | "Övervakningsfelet är återställt." | The supervision fault is restored. | 0.97 |
  | `31` | "Sabotagelarmet är återställt." | The tamper alarm is restored. | 0.97 |
  | `32` | "Kommunikationen med [Verisure] är återställd." | Communication with [Verisure] is restored. | 0.98 |
  | `33` | "Batterivarning [återställd]." | Battery warning restored. | 0.96 |
  | `34` | "Ett inbrottslarm har [löst] ut." | An intrusion alarm has been triggered. | 0.97 |
  | `35` | "Brandlarm. Utrym den här vägen." | Fire alarm. Evacuate this way. | 0.97 |
  | `36` | "Vattenlarm bekräftat." | Water alarm confirmed. | 0.98 |
  | `37` | "Kontaktlarm skickat till [Verisure] larmcentral." | Contact alarm sent to the [Verisure] alarm receiving centre. | 0.98 |
  | `38` | "Besök [Verisure]-appen eller mina sidor för mer information." | Visit the [Verisure] app or My Pages for more information. | 1.00 |
  | `39` | "Tryck pil för att kvittera felmeddelandet och släcka den gula ljusindikationen." | Press the arrow to acknowledge the fault message and turn off the yellow indicator. | 1.00 |
  | `40, 41` | — | two-tone alarm signal (521 / 779 Hz) | — |
  | `42` | "Denna knapp har ännu inte någon funktion. Du kan läsa mer om larmpanel med röst under manualer på mina sidor." | This key has no function yet. You can read more about the voice alarm panel under manuals on My Pages. | 1.00 |

  So the unit is a Swedish-only voice panel: 41 fixed prompts, no language table (unlike the GW-SD3 smoke detector, whose `IC6` holds 16 languages of IMA-like ADPCM at 16 kHz). The clips are vendor content: decoded WAVs stay in the git-ignored `scratch/`. Because only the EFR32 can read this flash, it most likely streams the PCM to the DECT/ULE module, which drives the amplifier (hypothesis); a replacement firmware could stream the same clips if the audio path (6.2) is found.
- **Bench test plan (operator present, ear protection, speaker in housing):**
  1. Otii `4.5 V / 0.8 A`, production image with the radio idle; Saleae on `PAM8945` `IN+` (AC), `EN` (`PF7`) and the DECT host candidates listed in 6.3.
  2. Release `PC6` (DECT awake), wait for the `t = 9.25 s` wake, then pulse `PF7` HIGH for 200 ms only: record Otii current (amp quiescent) and whether `IN+` carries any signal (expect silence: nobody has told the module to play).
  3. Only once a host command that plays audio is known: repeat with `PF7` HIGH for the length of the clip; start at the lowest level the command allows. Keep `PF7` LOW otherwise (it is held LOW in all images today).

### 6.3 DECT/ULE module (next steps)

- **Otii soaks and the MSP430 event load** (bench 2026-12-04/05, 4.5 V, cold boots): with the old production keypad init the board idles at 1.34–1.43 mA, but on some boots a ~20 mA load stays on for hours (5.75 h in one run, 19.97 mA mean) and on others it is gone after 8 s to 5 min. `probes/msp_irq.c` showed that this load follows **unread `MSP430FR2675` events**: after `05 02 00 00` (scan stream off) the board sat at a flat 26.5 mA until one `02` read, then dropped to 0.90 mA within 100 ms; with sensing on and 500 ms polls the ~0.36 s `0020` scan-ready stream keeps an event pending most of the time (13–21 mA). None of the free EFR32 GPIOs or `PC10`/`PC11` changed level while the load was on, so the MSP430 attention line goes elsewhere (working hypothesis: it wakes the DECT/ULE module). `probes/msp_sleep.c` showed that touches are still latched with sensing off (`0058` = wake + touch + release) and that the `02` poll interval (330 ms / 500 ms / 1 s) changes the idle current by < 10 µA. Production firmware stops the scan stream when it sees `0020`. **Deep idle (2026-12-05):** the long run with the stream stopped at `0020` averaged 1.48 mA (1.43 mA median, 2.75 h) with a 19.25 ms current pattern between −0.2 and 2.8 mA. Replaying the probe timeline once after the keypad init (500 ms polls with the scan stream left on for 60 s, `05 02 00 00`, 25 s without I2C while the ~26 mA load is on, one `02` read) puts the board into a flat state at **0.38–0.41 mA mean / 0.33 mA median** (12/12 cold boots, stable for 38 min; floor 334 µA, 60 s heartbeat 44 µA, polls 34 µA). At 0.39 mA mean the 6×AAA 3S2P pack (1800–2400 mAh) lasts ~190–260 days in idle, against ~51–68 days at 1.48 mA. Stopping the stream at the first `0020`, or reacting to events during that minute, leaves it at 1.44 mA. Production firmware does this at every boot (~85 s at 17–26 mA, keys not reported meanwhile); keys in the deep state are not yet verified.
- Plaintext firmware needs the `MX25` 1.8 V flash next to the shield (`1.826 V` at its VCC): read it in circuit at **1.8 V** I/O while `PC6` holds the module in reset. Never connect a 3.3 V programmer to it. Full spec in 6.3.1.
- The EFR32 ↔ DECT host link has not been found by blind probing (`AT`/CMBS probes on the 10 safe pins gave nothing). With no stock EFR32 image left, the link must be traced on a second stock unit (Saleae across the shield's edge pads during boot and a keypad chime) or from the `MX25` code.
- **Module wake and rail (bench 2026-12-04, Otii 4.5 V):** the module wakes **9.25 s after `PC6` is released** (not after power-on): released at 6 s it jumps to about 30 mA at 15.25 s. With `PC6` LOW the LED/aux rail latches ON by itself about 1.6 s after power-on and again about 1.8 s after every `PC9` OFF pulse (77 mA inrush, then +0.72 mA = 0.97 mA total); holding `PB15` LOW does not stop it, holding `PC9` LOW after the OFF pulse does (240 µA steady, `dect_hold`). With `PC6` HIGH the rail does not latch ON by itself. The module is not fed from this rail: with `PC9` held LOW and `PC6` untouched (`probes/rail_hold.c`) it still wakes at 9.35 s (25.8 mA) and the MSP430 keypad init still succeeds.
- **Pin diff (bench 2026-12-04, `probes/pin_diff.c` + `tools/pin_diff.py`):** all 13 GPIOs of the package without a known function (`PB11 PB12 PB14 PC7 PC8 PD9 PD10 PD11 PD12 PD13 PD14 PF2 PF3`) were inputs with a fixed pull-down, then (second cold boot) pull-up, with the LED/aux rail held OFF. Levels at 6 s (`PC6` LOW), 8 s (released) and 30 s were identical, and the tight-loop edge log (38 MHz) saw **no edge on any of them** in the 24 s after the release, 15 s of which with the module awake (current checked on a repeat run). `PB11 PD10 PD11 PF2 PF3` read driven LOW, the others float (`PB11` reads HIGH only with the rail ON). So the module drives none of these pins: no UART TX banner, no ready/IRQ line. Its host link must be on a shared or excluded line (`I2C1` `PC10`/`PC11`, the `USART0` SPI bus, `PB13`, `PF6`) or consist only of module inputs, which a level diff cannot see. The earlier `I2C0`/`I2C1` address scan and SPI CS scan (`scratch` bus scan) ran at t = 1.6 s, before the module wakes, so they do not rule this out.
- **Bus scan with the module awake (bench 2026-12-04, `probes/bus_scan_awake.c`, Otii-confirmed 26–29 mA during the scan at t = 12 s; baseline build with `PC6` LOW):** `I2C1` ACKs only `0x0A` (MSP430; gone in the baseline, as expected), `I2C0` only `0x28` (NFC), `0x3C`, `0x3F` (LED drivers) in both. `USART0` SPI with each of the 13 free GPIOs driven LOW as CS# (`00 00 00 00` and `9F 00 00 00`): MISO `FF` everywhere, awake and in reset, while the positive control (`9F` on `PD15`, `GD25Q128`) returned `C8 40 18`. So the module is no I2C target on either bus and no SPI target selected by a free GPIO. Remaining host-link candidates: `PB13`, `PF6`, the `PB15`/`PC9` latch lines, or none at all (module stand-alone on its own flash, EFR32 only controls `PC6`); next step is the `MX25` dump (6.3.1) or tracing the shield's edge pads.
- **Brute-force pin hunt (bench 2026-12-04, `probes/dect_hunt.c` + `tools/dect_hunt.py`, 150 cases in 29 min, Otii 4.5 V, LED/aux rail held OFF):** the 14 pins with unknown destination (`PB12 PB14 PC7 PC8 PD9 PD12 PD13`, `PD14 PF6 PF2 PF3`, `PB11 PD10 PD11`) each held HIGH across the `PC6` release and pulsed HIGH for 300 ms with the module awake, plus all 128 level combinations of the 7 floating pins as reset straps. `PD14`, `PF2`, `PF3`, `PB11`, `PD10`, `PD11` were driven only with the weak alternate drive strength (~1 mA). **No pin switches the module off while it is awake, and every strap combination woke it normally** (9.25–9.30 s, 24.8–24.9 mA). The only pin that stops it is `PD11`: held HIGH across the release it keeps both the module and the MSP430 from starting (2.51 mA total, MSP430 does not answer on I2C) although `PC6` reads HIGH; released, the module wakes 9.2 s later; with the module already awake, `PD11` HIGH for 15 s does nothing (`probes/pd11_probe.c`). So `PD11` is a second reset-hold input of the same chain, not a separate DECT control.
- **Where the unknown pins go (same runs, current steps above the 3.4 mA idle level and a cross-coupling map in which each pin is driven and all others are read):** `PD14` is a transistor base (weak drive +13.4 mA; strong drive pulls the pin itself below the HIGH threshold at about +74 mA, so never drive it strong). `PF6` HIGH draws about 106–117 mA, ramping up over about 4 s (not the 13.5 mA seen earlier in another state), and `PF2`/`PF3` then read HIGH: they sit on the `PF6`-switched rail. Weak HIGH on `PF2`/`PF3` alone +5.1 mA each, `PB11` +8.4 mA, `PD10` +0.4 mA. `PD14`, `PB11`, `PD10`, `PD11` are pulled LOW on the board. The 7 floating pins follow no other pin and change no current: probably not connected.

#### 6.3.1 `MX25` 1.8 V flash read-only dump spec (2026-12-04, plan, not executed)

Tools (2026-12-04, host-tested only): `firmware/probes/dect_hold.c` (`make PROBE=dect_hold`, holds `PC6` LOW from reset) and `firmware/tools/mx25_spi_dump.py` (FT232H + translator, `pyftdi`, read-only opcode allowlist).

**Part.** Visible label: `MX25` / `?163?` / `??25` / `200???X` (partly covered by a marker arc). Best fit **`MX25U1635F`** (alternatives `MX25U1633F`/`MX25U1632F`), 1.65–2.0 V, 16 Mbit, 8-WSON; an `R` series part would read `MX25R`. Clean the ink with IPA and re-image to confirm. Expected IDs (to be checked against the datasheet / SFDP `5A`): `9F` = `C2 25 35`, `AB` = `35` (R series: `C2 28 15`). Abs max (U series): VCC 2.5 V, any pin VCC + 0.5 V (about 2.3 V here); 3.3 V on any pin exceeds it and back-feeds the 1.8 V rail.

**Allowed opcodes only:** `AB` (release from deep power-down, send first), `9F`, `90`, `05`, `15`, `5A`, `03` (24-bit address, 1–4 MHz). Never send write/erase/status-write opcodes (`06 01 02 20 52 D8 60 C7 B1 66 99`); same read-only policy as `probes/ext_flash_dump.c`. `mx25_spi_dump.py` refuses every other opcode before it reaches the bus. Expected `9F` capacity byte `35` (U series, 2 MiB) or `15` (R series); the tool takes the size from it.

**WSON-8 pinout** (pin 1 = dot, top-left): 1 `CS#`, 2 `SO`, 3 `WP#`, 4 `GND`, 5 `SI`, 6 `SCLK`, 7 `HOLD#` (`RESET#` on some codes), 8 `VCC`. The pad toes stick out past the body, so needles or 30 AWG wire can reach them.

**DECT/ULE SoC (assumption).** Most likely DSP Group/Synaptics `DHX91` (code in an external QSPI flash, built-in audio codec, own 1.8 V regulator), which fits the 1.8 V flash and the differential audio into `PAM8945`. No public data on pin states in reset, so the high-Z state of the SPI lines with `PC6` LOW must be tested. **Open question:** if the SoC's own regulator makes the 1.8 V rail, the rail may drop while `PC6` is LOW. The SOT-23 marked `KN` below the flash is unidentified (LDO, supervisor or load switch).

**Reader (recommended): bench FT232H + fixed-direction dual-supply translator.** 4× `SN74LVC1T45` (or 2× `SN74LVC2T45`): VCCA = FT232H 3.3 V, VCCB = the board's own 1.8 V from `MX25` pin 8 (µA load, no back-feed); A->B for CS/SCK/MOSI (`AD3`/`AD0`/`AD1`), B->A for MISO (`AD2`); 100 Ω series resistors; read-only `pyftdi` script. Alternative: Tigard (FT2232H + `flashrom -p ft2232_spi`) with the level switch on **VTGT** (never `1V8` with the VTGT wire connected). Avoid TXS0108E/TXB0104/BSS138 auto-direction shifters (glitches, weak drive against pull-ups, marginal 1.8 V gate drive) and CH341A "1.8 V adapters" (their LDO back-feeds VCC). Pico, RPi Debug Probe, ESP32 flashers: 3.3 V I/O only, would need the same translator.

**Shopping list:** 6× `SN74LVC1T45DBVR` + SOT-23-6 breakouts + 0.1 µF per supply (or one Tigard), 100 Ω and 10 kΩ resistors, 30 AWG Kynar or 0.1 mm magnet wire, Kapton tape; optional P75 pogo pins for a 3D-printed jig on the pad row (measure the pitch, about 2 mm).

**Power.** Board-powered (Otii 4.5 V / 0.5 A) running `build_dect_hold/svk.hex` (`probes/dect_hold.c`: `PC6` LOW as the first action after reset, Si4463 asleep, `GD25Q128` in deep power-down, LED/aux rail OFF, EM2; SWD `g_status = 1`, `g_pc6_in = 0`). Measured floor 240 µA steady from t = 3 s (bench 2026-12-04; the image pulses the LED/aux rail OFF at about 2.3 s and then holds `PC9` LOW, otherwise the rail latches ON again and the floor is 0.97 mA). The 1.8 V rail behaviour with `PC6` LOW is still to be checked with a DMM. Fallback only if the rail drops with `PC6` LOW: board otherwise unpowered, PS3005D 1.80 V / 30 mA into pin 8, abort above 10 mA (this powers the whole 1.8 V net, accepted only then).

**Procedure**
1. Unpowered: DMM continuity from each of the 6 row pads to `MX25` pins 1–8 and shield GND. If they map to CS/SCLK/SI/SO, contact the pads (PCBite or pogo jig); otherwise solder 30 AWG to the pin toes with strain relief (3 PCBite probes are not enough for 4 signals).
2. Power on with the `PC6`-LOW image: Otii shows about 240 µA; pin 8 must read 1.75–1.90 V (else abort or fallback); pins 3/7 near VCC (else 10 kΩ to pin 8); `CS#` HIGH; log the `KN` pin voltages.
3. High-Z test (`PC6` LOW): 10 kΩ from CS, SCLK, SI and SO to GND, then to VCC; each line must follow the resistor. A hard-driven line means abort (needs `CS#` lifted or the chip removed; no hot air on this bench).
4. Connect GND -> VCCB reference -> FT232H USB -> signals. Otii must rise by < 0.5 mA; a jump to about 26 mA means the module woke: disconnect the signals.
5. Optional: Saleae analog on CS/SCK, highs about 1.8 V, never 3.3 V.
6. `python tools/mx25_spi_dump.py --vcc-checked` (1 MHz): `AB`, `9F` (expect `C2 ..`), `90`, `05` (WIP = 0, note QE), `15`, `5A`. The tool aborts on `FF FF FF` / `00 00 00` (check wiring and `HOLD#`), a non-`C2` ID or WIP = 1.
7. `python tools/mx25_spi_dump.py --vcc-checked --full`: reads the whole array with `03` twice at 1 MHz and once at 4 MHz; all SHA-256 must match, and the image must not be all FF/00 or mirror its first half. Only then it writes the `.bin` (default `~/svk_mx25_dump`, vendor data); record only the hashes here.
8. Disconnect in reverse order, then power off (Otii `main off`).

**Abort if:** VCC out of range, any SPI line driven during reset, current step > 0.5 mA or module wake, ID not starting with `C2`, WIP = 1, or hashes still differ after 3 reads.

---

## 7. Phase 3 — `MSP430FR2675` read-only Spy-Bi-Wire dump (plan, not executed)

Goal: the CapTIvate keypad firmware (pad map from the CapTIvate element structures, the I2C slave handler at `0x0A` and its opcode table, the IRQ/attention pin). Tools: `firmware/tools/msp430_sbw_dump.py` (mspdebug, read-only) and `firmware/tools/ghidra_msp430_svk.py`.

**Memory map** (datasheet SLASEO5D, table 9-31; regions read by the tool):

| Region | Range | Size |
| :--- | :--- | :--- |
| `bsl1` BSL1 ROM | `01000h`–`017FFh` | 2 KB |
| `info` information FRAM | `01800h`–`019FFh` | 512 B |
| `tlv` device descriptors | `01A00h`–`01AFFh` | 256 B (listed to `1A31h`, CRC to `1AF7h`) |
| `main` main FRAM (vectors + signatures `FF80h`–`FFFFh`) | `08000h`–`0FFFFh` | 32 KB |
| `rom_lib` CapTIvate + driver library ROM | `C0000h`–`C3FFFh` | 16 KB |
| `bsl2` BSL2 ROM | `FFC00h`–`FFFFFh` | 1 KB |

RAM `02000h`–`037FFh` (6 KB) is not dumped (volatile).

**Lock check.** The tool reads only the JTAG signatures at `FF80h`/`FF82h` first. `5555h`/`5555h` = locked, `AAAAh` in signature 1 = password protected (family guide SLAU445, confirm on the bench); anything else = open. If locked or password protected, or if mspdebug cannot connect because the device is secured, **stop: the user decides**. Never accept an unlock, mass-erase or "erase and retry" prompt from mspdebug, UniFlash or CCS, and never touch the BSL (no UART BSL entry sequence on `RST`/`TEST`).

**Probe.** `MSP-EXP430FR2433` LaunchPad (eZ-FET; `MSP-EXP430FR4133` as a spare). Remove all isolation jumpers (`GND` can stay) and wire from the **eZ-FET side** of the jumper block: `GND`, `SBWTCK` -> MSP430 pin 2 `TEST/SBWTCK`, `SBWTDIO` -> pin 1 `RST/NMI/SBWTDIO` (VQFN-32 RHB, datasheet table 7-1). Never connect the eZ-FET `3V3` or `5V`: the board powers itself, and the MSP430 rail is `3.3 V` (section 2, row 3), which matches the eZ-FET's 3.3 V logic. Do not let mspdebug or UniFlash update the eZ-FET firmware unless the operator agrees (the tool never passes `--allow-fw-update`).

**Host software.** `mspdebug` with the `tilib` driver (MSP Debug Stack `MSP430.dll` / `libmsp430.so`), on Windows or in WSL with the LaunchPad attached through `usbipd`. Check with `python tools/msp430_sbw_dump.py --dry-run`: it prints the exact commands, only `md` and `hexout`.

**Procedure**
1. Unpowered: DMM continuity from MSP430 pin 1 and pin 2 to the `TC-Top`/`TC-Left` pads (section 1.2) to find a contact point; otherwise solder 30 AWG to the pin toes. Note the capacitor on `RST`: SBW needs ≤ 2.2 nF (a larger one gives connect errors; do not remove parts without asking).
2. Rehearse on the LaunchPad's own target (`MSP430FR2433`, jumpers fitted): `python tools/msp430_sbw_dump.py --regions tlv info main --out-dir scratch/fr2433_rehearsal`. Expect `lock = open`, matching hashes, and `main` partly vacant (`3FFFh`), since the FR2433 FRAM starts at `C400h`.
3. Board: production image, Otii `4.5 V / 0.8 A` (`svk_bench.py`). Measure MSP430 `DVCC` = 3.3 V before connecting. Connect `GND` first, then `SBWTCK` and `SBWTDIO`.
4. Run `python tools/msp430_sbw_dump.py` (default: all six regions into `~/svk_msp430_dump`). The SBW connect resets the MSP430 (the keypad restarts; harmless). Expect `lock = open`, `match = True` for every region, `reset vector` inside `8000h`–`FFFEh`, `rom_lib` not blank.
5. Disconnect the probe (signals first, `GND` last), then switch off the Otii (`main off`).
6. Record only the lock state, the reset vector and the SHA-256 values here. The `.bin` files are vendor firmware: never commit them.

**Abort if:** the lock is not `open`, any tool asks to unlock, erase or update the FET, `DVCC` is outside 3.0–3.6 V, the board current jumps by more than 5 mA when the probe is connected, or the hashes still differ after a second run.

**Ghidra.** Import `main_08000.bin` as Raw Binary, language `TI_MSP430X:LE:32:default`, base `0x8000`, then run `tools/ghidra_msp430_svk.py` (it adds the other regions, RAM and peripherals, labels the signatures and the reset vector, and disassembles from reset). Then look for: calls into `rom_lib` (CapTIvate `CAPT_*` library), the `eUSCI_B0` slave ISR and its opcode dispatch (compare with the opcode table in section 3), the element/sensor structures (8 self-capacitance channels), and the GPIO the firmware toggles before an `02` event (attention line; `PB11` on the EFR32 side is the candidate).
