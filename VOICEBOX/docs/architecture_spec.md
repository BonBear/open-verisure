# Verisure Voicebox (`GW-AUD-VB`) — Preliminary Hardware & RF Architecture Specification

**Status:** Pre-bench preliminary specification (prior to Phase 0/1 measurements `Del A` + `Del B` in `scratch/voicebox_measure_list.md` and [re_worksheet.md](re_worksheet.md)).  
**Unit under study:** `GW-AUD-VB`, Serial/Device ID `2AK2N9BR`, Part No `121900`, HW `6.0`, SW `18.00`, Date `160521`, PCB `K1969-1` (Panasonic Corporation for Securitas Direct AB, Made in Japan).

Throughout this document, every hardware fact is tagged as:
- **Confirmed (repo/photo):** Directly verified from PCB markings, photos, or existing OpenVerisure source/docs.
- **Datasheet:** From manufacturer documentation (`TI SLAS655H`, `SLAU208`, `SLAU319`, `Silicon Labs Si4464/63/61/60`, `AN633`, `AN785`, `Winbond W25Q16DW`).
- **Assumption / To verify:** Hypothesis pending `Del A` (unpowered continuity) or `Del B` (powered 3.0 V / SPI sniff / RF capture).

---

## 1. MCU: TI `MSP430F5435A` (LQFP-80 `PN` Package)

**Confirmed PCB marking:** `TI 61A47XTG4 M430F5435A REV H` (Pin 1 white dot at bottom-left in `voicebox_closeup_msp430.jpg`; pins 61–80 run top-to-bottom along the left edge directly behind the front pogo cluster).

### 1.1 Memory Map (`TI SLAS655H`, Datasheet)

The `MSP430F5435A` uses the 20-bit **MSP430X CPUXv2** architecture (`192 KB` Main Flash, `16 KB` SRAM):

| Region | Address Range | Size | Notes / OpenVerisure Use |
| :--- | :--- | :--- | :--- |
| **Main Flash (Bank A–C)** | `0x05C00–0x35BFF` | `192 KB` (`3 × 64 KB` banks, `512 B` erase sectors) | Lower `~41 KB` (`0x05C00–0x0FFFF`) holds interrupt vectors (`0xFF80–0xFFFF`) and 16-bit addressable code; `0x10000–0x35BFF` requires 20-bit MSP430X addressing. |
| **Interrupt Vector Table** | `0x0FF80–0x0FFFF` | `128 B` (top `32 B` `0xFFE0–0xFFFF` = BSL password) | Inside lower Main Flash; erased if UART BSL receives a wrong password. |
| **SRAM** | `0x01C00–0x05BFF` | `16 KB` (`4 × 4 KB` sectors) | Contiguous 16-bit addressable RAM (8× larger than `MSP430F149`'s `2 KB`). |
| **TLV Device Descriptors** | `0x01A00–0x01AFF` | `256 B` (read-only) | Factory calibration constants (DCO/ADC/REF/die ID). |
| **Info Flash (Info A–D)** | `0x01800–0x019FF` | `512 B` (`4 × 128 B` segments) | **Info D** `0x1800–0x187F`, **Info C** `0x1880–0x18FF`, **Info B** `0x1900–0x197F`, **Info A** `0x1980–0x19FF` (`LOCKA`-protected). **Recommended for OpenVerisure rolling counter log:** Info B + Info C (`0x1880–0x197F`), leaving Info A untouched. |
| **BSL Flash** | `0x01000–0x017FF` | `2 KB` (`4 × 512 B` sectors) | TI UART Bootstrap Loader + **electronic JTAG lock signature** (`0x017FC–0x017FF`). |
| **SFRs & Peripherals** | `0x00000–0x00FFF` | `4 KB` | PMM, UCS, WDT_A, Ports, USCI_A/B, Timer_A/B, RTC_A, ADC12_A, REF, Flash Ctrl. |

### 1.2 Power Management (PMM) & Clock System (UCS)

- **PMM / `VCORE` (`SLAS655H`, confirmed pinout in `bench_recipes.md`):** Unlike `MSP430F149`, the `F5435A` integrates an internal core LDO (`VCORE` on **pin 49**, decoupling `470 nF` cap — **never load this pin**). `DVCC1–4` (`pins 16, 51, 31, 67`) and `AVCC` (`pin 11`, max `0.3 V` diff from `DVCC`) supply `1.8–3.6 V`; `PMMCOREV` levels `0..3` scale `VCORE` (`~1.4–1.9 V`) to match MCLK frequency (level 0 supports up to `8 MHz`, level 3 up to `25 MHz`).
- **32.768 kHz `LFXT1` (`Confirmed visually` + `bench_recipes.md`):** Metal can `DA609C` routes directly to **pin 13 (`P7.0/XIN`)** and **pin 14 (`P7.1/XOUT`)**. Drives `ACLK` (`32.768 kHz`) and `Timer_A` / `RTC_A` in `LPM3`.
- **High-Frequency Clocks (`UCS`, `Datasheet`):**
  - `XT2` (**pins 69–70**, `P5.2/XT2IN`, `P5.3/XT2OUT`) has no visible crystal in PCB photos (**To verify** in `re_worksheet.md` §2 — likely unpopulated / GPIO).
  - `DCO` + `FLL` hardware locks automatically to `LFXT1` (`FLLREF = XT1CLK`, unlike `MSP430F149` which required a software FLL loop in [hal_msp430.c](../../SIREN/firmware/src/hal_msp430.c)).
  - **Fail-safe clock:** If `LFXT1` (`DA609C`) faults on boot, `UCS` falls back to internal `REFO` (`~32.768 kHz`) for `ACLK`/`FLLREF` and `VLO` (`~10 kHz`), avoiding the `LPM0` fallback required on `F149`.
  - **Recommended OpenVerisure MCLK/SMCLK:** `4.194 MHz` (`128 × 32.768 kHz`) or `1.048576 MHz` (`32 × 32.768 kHz`, matching `SIREN` at `PMMCOREV = 0` for lowest active current; `4–8 MHz` speeds up AES-128 and SPI burst setup within `PMMCOREV = 0`).

### 1.3 `LPM3` / `LPM4` Sleep Strategy

- **Normal operation (`LPM3`):** `CPU`, `MCLK`, `SMCLK`, and `DCO` OFF; `LFXT1` (`32.768 kHz`) + `ACLK` ON, driving `Timer_A0` (e.g. `ACLK / 8 = 4096 Hz`, `CCR0 = 4095` for `1.000 s` wakeup tick, matching `SIREN`), `WDT_A` (clocked from `ACLK`), and edge-triggered `Port` interrupts (`PIR`, tamper switch, `Si4460 nIRQ`). Expected `MSP430F5435A` `LPM3` current at `3.0 V`: `~1.8–2.5 µA` (`SLAS655H`).
- **Low-battery / storage lockout (`LPM4` or `LPM3` slow recheck):** If `AVCC` drops below `BOOT_MIN_MV` (e.g. `2700 mV` per `SIREN`), avoid flash writes and sleep in `LPM3` with `60 s` recheck (or `LPM4`, `~1.2 µA` with `ACLK` off, waking only on external `RST` or pin IRQ).
- **SVS/SVM note:** Enable `SVSML` brownout/supervision cleanly without leaving high-performance SVS monitors active in `LPM3` (`SVSMLCTL` low-power / disabled in `LPM3` per `SLAS655H` to avoid extra `~2–5 µA` quiescent draw).

### 1.4 Debug Pins (`71–76`) & Why UART BSL Must NEVER Be Triggered on Stock Units

Verified `MSP430F5435A` (`LQFP-80 PN`, `TI SLAS655H` figure 7-2, [bench_recipes.md](../../documentation/bench_recipes.md)):

| Pin | Signal | Function |
| :--- | :--- | :--- |
| **71** | `TEST / SBWTCK` | JTAG mode enable / Spy-Bi-Wire clock |
| **72** | `PJ.0 / TDO` | 4-wire JTAG `TDO` |
| **73** | `PJ.1 / TDI / TCLK` | 4-wire JTAG `TDI` |
| **74** | `PJ.2 / TMS` | 4-wire JTAG `TMS` |
| **75** | `PJ.3 / TCK` | 4-wire JTAG `TCK` |
| **76** | `RST / NMI / SBWTDIO` | Active-low Reset / Spy-Bi-Wire bidirectional data |
| **18 / 19** | `P1.1 / P1.2` | ROM UART BSL `TXD` / `RXD` (**map only — NEVER invoke on stock unit**) |

> [!CAUTION]
> **NEVER trigger UART BSL on a stock `MSP430F5435A` unit.** Per `TI SLAU319`, the `F5435A` UART BSL password is the **32-byte interrupt vector table (`0xFFE0–0xFFFF`)**. Without the firmware dump, the password is unknown, and submitting any wrong password **mass-erases the entire MSP430 flash** by hardware/BSL design.
>
> Unlike `SIREN`'s `MSP430F149` (4-wire JTAG only, physical irreversible fuse), the `F5435A` supports **2-wire Spy-Bi-Wire (`SBWTCK` pin 71 + `SBWTDIO` pin 76 + `DVCC`/`GND`)** via a TI LaunchPad `eZ-FET` as well as 4-wire JTAG (`MSP-FET`), and its JTAG lock is a flash-resident **electronic fuse** (`0x17FC–0x17FF`). Always check Device ID and lock status read-only via SBW/JTAG first.

### 1.5 Toolchain Comparison: `MSP430F5435A` vs `SIREN` (`MSP430F149`)

| Aspect | `SIREN` (`MSP430F149`, Rev S) | `VOICEBOX` (`MSP430F5435A`, Rev H) |
| :--- | :--- | :--- |
| **Core / ISA** | 16-bit MSP430 CPU (`60 KB` flash, `2 KB` RAM) | 20-bit **MSP430X CPUXv2** (`192 KB` flash, `16 KB` RAM) |
| **PlatformIO / GCC** | `platform = timsp430@2.4.0` ([platformio.ini](../../SIREN/firmware/platformio.ini); legacy `msp430-gcc` 4.6.x, `board = verisure_siren_f149`) | **Prefer TI `msp430-elf-gcc`** (standalone Make or custom PlatformIO `platform_packages`/linker script). Legacy `msp430-gcc` 4.6 lacks mature `F5xx` CPUXv2/upper-flash support; `msp430-elf-gcc` gives current TI `<msp430.h>`, `msp430f5435a.ld`, and clean `-msmall` (keeps code/data in lower `~41 KB` `0x05C00–0x0FFFF` with 16-bit pointers — plenty for OpenVerisure) or `-mlarge` (`192 KB`). |
| **Clock Peripheral** | `BCS+` (`DCO` calibrated in software via `Timer_A` FLL) | `UCS` (hardware FLL locks `DCO` to `32.768 kHz LFXT1` / `REFO`) |
| **Core Power** | Direct `DVCC` | Integrated `PMM` LDO (`VCORE` pin 49 with `470 nF` cap) |
| **Serial Peripherals** | `USART0/1` (`U1CTL`, `ME2`, `IFG2`) | `USCI_A0/A1/A2/A3` & `USCI_B0/B1/B2/B3` (`UCB0`/`UCA0` pins 35–40; `UCB1`/`UCA1` pins 41–42, 54–57) |
| **GPIO Pulls** | No `PxREN` internal pull resistors | Built-in `PxREN` programmable pull-up/pull-down resistors |
| **Info Flash** | `256 B` (`0x1000–0x10FF`, Info A/B) | `512 B` (`0x1800–0x19FF`, Info A–D; `0x1880–0x197F` Info B/C for counter log) |
| **Debug / Lock** | 4-wire JTAG only; physical fuse (blown on stock) | 4-wire JTAG **and 2-wire SBW**; electronic fuse in BSL flash |

---

## 2. Sub-GHz Radio: Silicon Labs `Si4460` Rev B1 (`QFN-20`)

**Confirmed PCB marking:** `44601B BCL01Z 1534` (`4×4 mm` QFN-20, pin 1 dot at bottom-right in `voicebox_board_front.jpg`, connected to U.FL `2` and long wire antenna).

### 2.1 Pinout (`Si4460` QFN-20 — Indicative, Verify Against Rev B1 Datasheet / Del A.4)

Per [bench_recipes.md](../../documentation/bench_recipes.md) (QFN-20 numbering indicative pending datasheet revision check):

| QFN-20 Pin | Signal | Direction (from MCU) | Role / Notes |
| :---: | :--- | :--- | :--- |
| **1** | `SDN` | Output | Active-high shutdown (`~30 nA` off; **resets all properties** — requires `POWER_UP` + `SET_PROPERTY` on wake). |
| **2 / 3** | `RXp / RXn` | RF In | Differential LNA receive input (to matching network / U.FL `2`). |
| **4 or 5** | `TX` | RF Out | PA transmit output (verify exact pin & `WLAG` switch/LDO wiring in Del A.5). |
| **6, 8** *(or 7–8)* | `VDD` | Power | `1.8–3.6 V` supply (expected `~3.0 V`; verify decoupling & `WLAG` link in Del B.6). |
| **9, 10, 19, 20** | `GPIO0..GPIO3` | Bidirectional | Programmable via `GPIO_PIN_CFG` (`0x13`): may drive RF switch, `CTS`, `RX_DATA`, or clock out. |
| **11** | `nIRQ` | Input | Active-low interrupt (`GET_INT_STATUS` `0x20` clears pending flags). |
| **12** | `SCLK` | Output | SPI clock (SPI Mode 0: `CPOL=0`, `CPHA=0`, MSB-first, max `10 MHz`). |
| **13** | `SDO` | Input | SPI MISO. |
| **14** | `SDI` | Output | SPI MOSI. |
| **15** | `nSEL` | Output | Active-low SPI chip select. |
| **16 / 17** | `XOUT / XIN` | Crystal | Routed to faint-marked 4-pad crystal (`26 MHz` expected per `AN785`, or `30 MHz` family default — **measure in Del B.7**). |
| **Exposed Pad** | `GND` | Ground | `3×3` via field under QFN-20. |

### 2.2 EZRadioPRO Command/Property Architecture (vs TI `CC1101`)

Unlike `CC1101`'s memory-mapped registers + 1-byte strobes, `Si4460` uses a **command + property API** (documented in [tools/si446x_spi_decode.py](../../tools/si446x_spi_decode.py)):

1. **CTS (`0xFF`) Flow Control:** After `SDN` release (`>= 10 µs` high pulse, then ~6–14 ms POR) and after every command except FIFO/FRR transfers, the MCU must poll `READ_CMD_BUFF` (`0x44`) until `MISO[1] == 0xFF` (CTS ready) before issuing the next command or reading reply bytes `MISO[2..]`. Fast Response Registers (`FRR_A..D_READ`: `0x50, 0x51, 0x53, 0x57`) return status in `MISO[1]` **without** CTS polling.
2. **Boot & Init Sequence:**
   - Release `SDN` LOW -> wait `CTS == 0xFF`.
   - `POWER_UP` (`0x02`): `[0x02, BOOT_OPTIONS, XTAL_OPTIONS, XO_FREQ_31_24, XO_FREQ_23_16, XO_FREQ_15_8, XO_FREQ_7_0]`
     - `BOOT_OPTIONS = 0x01` (`PATCH=0, FUNC=1` EZRadioPRO) unless `Del B` capture shows a Silicon Labs rev B1 ROM patch (`PATCH=1` prepended before `POWER_UP`).
     - `XTAL_OPTIONS = 0x00` (crystal oscillator, `TCXO = 0`).
     - `XO_FREQ` = `26000000` (`0x01 8C BA 80`) or `30000000` (`0x01 C9 C3 80`).
   - `GET_INT_STATUS` (`0x20`, `[0x20, 0x00, 0x00, 0x00]`) to clear boot flags; `PART_INFO` (`0x01`) should return `PART = 0x4460`.
   - `GPIO_PIN_CFG` (`0x13`): configure `GPIO0..GPIO3`, `NIRQ`, `SDO`, `GEN_CONFIG`.
   - `SET_PROPERTY` (`0x11`, `[0x11, GROUP, NUM_PROPS, START_PROP, data...]`, max 12 data bytes per command): program `GLOBAL (0x00)`, `INT_CTL (0x01)`, `PREAMBLE (0x10)`, `SYNC (0x11)`, `PKT (0x12)`, `MODEM (0x20)`, `MODEM_CHFLT (0x21)`, `PA (0x22)`, `SYNTH (0x23)`, `FREQ_CONTROL (0x40)`.
3. **TX/RX Execution:**
   - TX: `FIFO_INFO` (`0x15`, `0x01` reset TX FIFO) -> `WRITE_TX_FIFO` (`0x66`, 26 bytes, no CTS wait) -> `START_TX` (`0x31`, `[0x31, ch, (3<<4) /* -> READY */, 0x00, 26]`) -> wait for `nIRQ` `PACKET_SENT` (`GET_INT_STATUS` `0x20`).
   - RX: `FIFO_INFO` (`0x15`, `0x02` reset RX FIFO) -> `START_RX` (`0x32`, `[0x32, ch, 0x00, 0x00, 26, rx_timeout_state, 3 /* READY */, 3 /* READY */]`) -> wait `nIRQ` `PACKET_RX` -> `READ_RX_FIFO` (`0x77`, 26 bytes).
   - Sleep: `CHANGE_STATE` (`0x34`, `0x01` = `SLEEP`) retains all programmed properties at sub-µA draw (unlike `SDN` high).

### 2.3 Exact OpenVerisure Gateway-Compatible PHY Parameters (`Si4460`)

Baseline verified from [868Receiver/src/radio_task.cpp](../../868Receiver/src/radio_task.cpp), [868Receiver/src/rx_frame.h](../../868Receiver/src/rx_frame.h), [SIREN/firmware/src/cc1101.c](../../SIREN/firmware/src/cc1101.c), and [SMOKE_DETECTOR/firmware/README.md](../../SMOKE_DETECTOR/firmware/README.md):

| Parameter | OpenVerisure Gateway / Fleet Standard | `Si4460` Target Configuration |
| :--- | :--- | :--- |
| **Main RF Channel (`ch 0`)** | **`868.950 MHz`** (`CC1101` 26 MHz `FREQ=0x216BD1`; `CC1110` 27 MHz `0x202EEF`) | `FREQ_CONTROL_INTE` (`0x4000`) + `FRAC` (`0x4001..0x4003`) — **depends on crystal** (table below) |
| **WOR / Fast-Wake Channel** | **`869.525 MHz`** (EU Band 54, 10% duty cycle; `CC1101` `0x21717A`) | `575 kHz` above `868.950 MHz` (`23 × 25 kHz` step, or direct `INTE/FRAC` switch) |
| **Modulation** | `2-FSK` (OpenVerisure gateway/EFR32) / `2-GFSK` (`SIREN` stock capture); no Manchester | `MODEM_MOD_TYPE` (`0x2000`): `0x02` (`2FSK`, `PACKET` source) or `0x03` (`2GFSK`, match `Del B` if compatible) |
| **Symbol / Data Rate** | **`38.4 kBaud`** (`38,383` on 26 MHz CC1101; `38,418` on 27 MHz CC1110; `38,400` on EFR32) | `38,400 bps` via `MODEM_DATA_RATE` (`0x2003..0x2005`) + `MODEM_TX_NCO_MODE` (`0x2006..0x2009`, `TXOSR=10x`) |
| **Frequency Deviation** | **`~20.6–21.4 kHz`** (`CC1101 DEVIATN=0x35`: `20.63 kHz` @ 26 MHz, `21.42 kHz` @ 27 MHz; EFR32: `21.4 kHz`) | `20.63–21.4 kHz` via `MODEM_FREQ_DEV` (`0x200A..0x200C`); confirm exact stock value in `Del B` |
| **Preamble** | **`32 bits`** (`4 bytes`) of `0xAA` (`1010...`, MSB-first) | `PREAMBLE_TX_LENGTH` (`0x1000`) = `0x04`; `PREAMBLE_CONFIG` (`0x1004`) standard `1010` pattern |
| **Main Sync Word** | **`0xD391` repeated (`0xD3 0x91 0xD3 0x91`, 32 bits)** (`CC1101 SYNC_MODE 30/32`) | **CRITICAL BIT-ORDER QUIRK:** `Si446x` sends `SYNC_BITS` byte 3 (`0x1104`) first, **each byte LSB-first** (`si446x_spi_decode.py`; same reversal as EFR32 `0x89CB89CB`). Set `SYNC_CONFIG` (`0x1100`) = `0x03` (4 B) and `SYNC_BITS` (`0x1101..0x1104`) = **`0x89 0xCB 0x89 0xCB`** (`0xD3` rev = `0xCB`, `0x91` rev = `0x89`). |
| **WOR Wake Sync Word** | **`0x2DD4` repeated (`0x2D 0xD4 0x2D 0xD4`, 32 bits)** | Bit-reversed per byte (`0x2D` -> `0xB4`, `0xD4` -> `0x2B`): `SYNC_BITS` (`0x1101..0x1104`) = **`0x2B 0xB4 0x2B 0xB4`**, length `6 B` (`WAKE_PKT_LEN`). |
| **Payload Bit Order / Whitening** | MSB-first, **no whitening** | `PKT_CONFIG1` (`0x1206`) bit 0 = `0` (MSB first); whitening disabled (`PKT_WHT_*` off). |
| **Packet Length & CRC-16** | **Fixed `26 bytes` on air** (`8 B` plaintext ID + `16 B` AES-128-ECB + `2 B` big-endian CRC-16) | **Hardware CRC OFF** (`PKT_CRC_CONFIG` `0x1200` = `0x00`), `PKT_FIELD_1_LENGTH` = `26` (`0x001A`). Compute **`CRC-16` (`poly 0x8005`, `init 0xFFFF`, MSB-first, no final XOR)** in software (per `rxCcCrc16()` in `rx_frame.h`), because `Si446x` hardware `CRC-16 IBM` uses reflected/LSB-first conventions. |

#### Crystal Dependency: `26.000 MHz` (`AN785` Recommended) vs `30.000 MHz` (Family Default)

Using the `Si446x` formulas in [tools/si446x_spi_decode.py](../../tools/si446x_spi_decode.py) with `OUTDIV = 4` (`MODEM_CLKGEN_BAND` `0x2051[2:0] = 0`) and `SY_SEL = 1` (`NPRESC = 2`, `0x2051 = 0x08`, so `k = f_xo / 2`; constraint `1 <= FRAC / 2^19 < 2`):

| Property (`Group/Prop`) | `f_xo = 26.000 MHz` (`k = 13.0 MHz`) | `f_xo = 30.000 MHz` (`k = 15.0 MHz`) | Notes |
| :--- | :--- | :--- | :--- |
| `GLOBAL_XO_TUNE` (`0x0000`) | Board crystal load cap tune | Board crystal load cap tune | Measure carrier error against gateway `FREQEST` |
| `MODEM_CLKGEN_BAND` (`0x2051`) | `0x08` (`OUTDIV=4, NPRESC=2`) | `0x08` (`OUTDIV=4, NPRESC=2`) | Verify `SY_SEL` in `Del B` SPI capture / WDS |
| **`868.950 MHz`** `INTE` / `FRAC` (`0x4000..0x4003`) | `0x41` (`65`), `0x0EBD0C` (`965,900`) -> `868.949992 MHz` | `0x38` (`56`), `0x0F70A4` (`1,011,876`) -> `868.950005 MHz` | `fc = (INTE + FRAC/2^19) * k` |
| **`869.525 MHz`** `INTE` / `FRAC` (`0x4000..0x4003`) | `0x41` (`65`), `0x0F17A1` (`989,089`) -> `869.524988 MHz` | `0x38` (`56`), `0x0FBF26` (`1,031,974`) -> `869.525013 MHz` | WOR / Fast-Wake channel (`+575 kHz`) |
| `CHANNEL_STEP_SIZE` (`0x4004..0x4005`) | `0x03F0` (`25.0 kHz`, `ch 23` = `869.525`) or `0x5A96` (`575 kHz`, `ch 1`) | `0x036A` (`25.0 kHz`, `ch 23` = `869.525`) or `0x4E82` (`575 kHz`, `ch 1`) | `step_hz = val * k / 2^19` |
| `MODEM_FREQ_DEV` (`0x200A..0x200C`, `21.0–21.4 kHz`) | `0x000340` (`20.63 kHz`) / `0x00035F` (`21.40 kHz`) | `0x0002D1` (`20.63 kHz`) / `0x0002EC` (`21.40 kHz`) | `f_dev = val * k / 2^19` |
| `MODEM_DATA_RATE` + `TX_NCO_MODE` (`0x2003..0x2009`) | `0x05DC00` (`384,000`), `NCOMOD = 26,000,000` (`0x018CBA80`, `TXOSR=10x`) | `0x05DC00` (`384,000`), `NCOMOD = 30,000,000` (`0x01C9C380`, `TXOSR=10x`) | Exact `38,400.0 bps` (`rate = DR * f_xo / NCOMOD / TXOSR`) |
| **RX Filter / BCR / AFC / Synth (`0x20xx, 0x21xx, 0x23xx`)** | **Generate with Silicon Labs WDS for `26 MHz`** (or import from `Del B` capture) | **Generate with Silicon Labs WDS for `30 MHz`** (or import from `Del B` capture) | `RX` decimator, `IF_FREQ`, `BCR`, `AFC`, and `RX1/RX2_CHFLT_COE` cannot be scaled linearly — must come from WDS / `Del B` |

*(Note on `869.525 MHz` Fast Wake / WOR: Unlike `CC1101`'s autonomous `SWOR` FSM, `Si4460` WOR can either use its internal `GLOBAL_WUT_*` + `WUT_LDC` (`0x0004..0x0009`, internal 32 kHz RC oscillator) OR — more deterministically and with off-harmonic jitter like `SMOKE_DETECTOR` — have the `MSP430F5435A` wake from `LPM3` every ~`1.0 s` on `LFXT1`, transition `Si4460` `SLEEP -> RX` on `869.525 MHz` with preamble/RSSI timeout for ~`2–3 ms`, and return to `SLEEP`, answering matching `6 B` `[addr8, 'W', 'O', tag16, rxInMs]` wake frames with an `868.950 MHz` poll.)*

---

## 3. Power & Safety Constraints

1. **Battery Supply (`3× CR-2/3AZ`, `3.0 V` Li-MnO2, `SH384552520`) — Confirmed:**
   - Three separate battery bays connect to front 2-pin JST headers (`01`/`110`, `03`/`108`, `04`) near three `SP1 539` DFN switches, SMD fuses `F1`/`F2`/`F3` (`N`), `M` diodes, and a `330 µF / 6.3 V` reservoir cap (`p3 330 6V`, `+` pad `44`).
   - **Mandatory bench rule:** Unplug **all 3** battery JSTs before any continuity test (`Del A`). When powering from Otii Arc / PS3005D (`Del B`), start at **`3.0 V` / `200 mA` current limit** (raise to ~`500 mA` only for audio/DECT tests) and first verify in `Del A.2` whether the 3 bays OR-tie to one `3.0 V` rail or feed separate rails.
   - **Flash-write battery guard:** Follow `SIREN`'s `2700 mV` minimum threshold (`BOOT_MIN_MV` / `CTR_MIN_BATT_MV`) before erasing/writing MSP430 Info Flash so a depleted `CR-2/3AZ` cannot brown out mid-erase (`SLAS655H` absolute minimum flash program voltage is `1.8 V`, but `2.7 V` protects cell droop under TX/audio load).
2. **`W25Q16DW` External SPI Flash (`1.8 V` ONLY!) — Confirmed Marking:**
   - Part: Winbond `W25Q16DW` (`25Q16DWSIG 1602`, SOIC-8, 16 Mbit / 2 MiB, expected JEDEC ID `EF 60 15`).
   - **Electrical limit (`Datasheet`):** `VCC = 1.65–1.95 V`, **Absolute Max `2.4 V`**.
   - **Never connect a `3.3 V` FT232H or `3.0 V` supply directly.** Doing so risks permanent destruction of both `W25Q16DW` and `DCX81` (whose QSPI IO rail shares the `1.8 V` supply).
   - **Safe dump procedure (`Del B.6` + `Del C`):** Confirm `pin 8 ≈ 1.8 V` while powered; dump with MSP430 held in reset (`RST` pin 76 LOW) and DCX81 held in reset/powered cleanly, using either a 4-channel bidirectional level shifter (`TXB0104` / `TXS0108` on `CLK`, `MOSI`, `MISO`, `CS#`) or a `1.8 V` `VCCIO`-modified FT232H (`1.8 V` `MISO` is marginal for `3.3 V` FT232H input thresholds).
3. **`DCX81` DECT / Voice SoC Isolation & Coexistence:**
   - **Confirmed parts:** `DSP Group DCX81ACPCFAE4FNC-PB` LQFP + `13.824 MHz` XTAL `D138` (`12 × 1.152 MHz` DECT clock) + `W25Q16DW` (`1.8 V`) + `NJM2732` MEMS mic op-amp + short L-wire antenna + U.FL `F1` + unpopulated shield frame + two `M36BN20-A 8Ω 0.5W` speakers (`W B` JSTs at `45`/`28`).
   - **Voltage-domain isolation:** `DCX81` operates with a `~1.2 V` core and `1.8 V` QSPI/flash domain, whereas `MSP430F5435A` operates at `~3.0 V` (`DVCC`). Any MSP430 ↔ DCX81 control/UART/SPI/reset lines likely pass through the `21` (SOT-363 6-pin) or `64` (SOT-23) interface transistors near the MSP430. **Do not drive unmapped MSP430 pins HIGH** during early firmware bring-up — keep unmapped interface pins `INPUT` (Hi-Z) until `Del A/B` establishes exact idle levels and pull-ups.
   - **Power-gating for µA idle:** To achieve multi-year battery life on `3× CR-2/3AZ`, OpenVerisure must keep the `DCX81` subsystem (`DCX81`, `1.8 V` rail, `NJM2732`, speaker amplifier) completely powered down (`µA` floor) during idle and only enable it when voice/audio is actively triggered (or remain sub-GHz-only in Phase 1/2).
   - **RF / Power Coexistence:** `868.950 MHz` (Si4460) and `1.88–1.90 GHz` (DECT) have non-overlapping antennas/bands (`2 × 868.95 = 1737.9 MHz`, no harmonic conflict), so primary coexistence risk is **peak battery current droop** if DECT/speaker playback overlaps MSP430 flash writes or `Si4460` TX. Gate flash writes away from audio/DECT bursts.

---

## 4. Proposed OpenVerisure Firmware Architecture & Open Questions Matrix

### 4.1 Proposed Firmware Architecture (`VOICEBOX/firmware/`, Phase 1–3 Roadmap)

Modelled directly on the verified `SIREN/firmware` and `SMOKE_DETECTOR/firmware` patterns:

```text
VOICEBOX/firmware/
├── include/config.h          # git-ignored; DEVICE_ID ("2AK2N9BR") + AES-128 key via derive_key.py
├── src/
│   ├── main.c                # Boot (POR + <2700 mV check), LPM3 loop, PIR/tamper/poll/WOR scheduler
│   ├── hal_msp430f5xx.{c,h}  # PMM VCORE, UCS (32.768 kHz LFXT1 + FLL), Timer_A0 1s tick, USCI SPI Mode 0,
│   │                         # ADC12_A (AVCC/2), safe GPIO/DCX81 isolation, WDT_A
│   ├── si4460.{c,h}          # SDN reset, CTS poll, POWER_UP, SET_PROPERTY (<=12B chunks), WDS PHY config,
│   │                         # START_TX (868.950 MHz), 120 ms START_RX downlink, SLEEP park, optional 869.525 WOR
│   ├── packet.{c,h}          # UPLINK_PLAIN_FILL (common/uplink_plain.h) + software CRC-16 (0x8005, init 0xFFFF)
│   ├── aes128.{c,h}          # Zero-static-RAM AES-128-ECB + stack wipe (reused from SIREN/firmware)
│   ├── flash_ctr.{c,h}       # 32-bit Berger-coded rolling counter in Info B+C (0x1880..0x197F), host-tested
│   ├── policy.{c,h}          # Hardware-free PIR/tamper debounce & backoff, poll cadence, WOR anti-DoS (host-tested)
│   └── audio_dcx81.{c,h}     # Phase 3: DCX81 power-rail + UART/SPI prompt control (kept OFF/isolated in Phase 1-2)
└── test_host/                # Host unit tests for flash_ctr, packet CRC, and policy
```

- **Protocol integration (`common/uplink_plain.h` & [cryptography_and_protocol.md](../../documentation/cryptography_and_protocol.md)):**
  - Standard **26-byte on-air frame**: `8 B` plaintext ID (`2AK2N9BR`) + `16 B` AES-128-ECB (`UPLINK_PLAIN_FILL`, flag bit 5 `0x20` persistent 32-bit counter + reset cause in bits `7:6`, `POR` bit 3 `0x08`, `TAMPER` bit 2 `0x04`, `LOW_BATT` bit 4 `0x10`) + `2 B` big-endian software CRC-16 (`0x8005`, init `0xFFFF`).
  - **Phase 1 (Sub-GHz bring-up):** Boot (`0x00`), PIR motion (`0xB9` or voicebox type), tamper (`0xB5`), periodic poll (`0xBA`, `120 s`/`30 s` + `120 ms` RX window), `DCX81` isolated/OFF -> achieve `~2–5 µA` `LPM3` idle.
  - **Phase 2 (Fast Wake / Downlink):** Optional `869.525 MHz` (`0x2DD4` sync) WOR wakeup + authenticated `DL...VS` downlink triggers for local chime/voice prompt playback once audio path is mapped.
  - **Phase 3 (Audio / Speakers):** Control `DCX81` (`W25Q16DW` prompts) or speaker driver (`4G34/54663`) depending on `Del A.5` / `Del C` findings.

### 4.2 Open Questions Matrix (Closed by `Del A`, `Del B`, `Del C`)

Reference: `scratch/voicebox_measure_list.md` (`Del A` unpowered, `Del B` powered 3.0 V, `Del C` flash/JTAG).

| Unknown | Why It Matters | Measurement Item | Target Outcome |
| :--- | :--- | :--- | :--- |
| **3× `CR-2/3AZ` rail topology** (`01`, `03`, `04`, `SP1 539`, `F1–F3`, `330 µF`) | Determines whether one bench supply powers the whole board or if `DCX81`/audio sits on an isolated rail | `Del A.2`, `Del B.6` | Parallel OR-ed single `3.0 V` rail vs split rails; safe Otii Arc feed point |
| **Front pogo pads (`02, 41, 42, 51–61, 66, 67`)** | Solderless `SBW`/`JTAG` probe attachment + `GND` clip point (`Del A.2/A.3`) | `Del A.3` | Map `MSP430` pins `71–76` (`TEST`, `PJ.0–3`, `RST`), `DVCC`, `GND`, and `P1.1/P1.2` |
| **MSP430 JTAG/SBW lock state** | If unlocked, stock dump reveals every port direction/pin/protocol immediately | `Del C` (after `Del A.3`) | Read Device ID & electronic fuse via TI LaunchPad `eZ-FET` (`SBW`) or `MSP-FET` |
| **Si4460 SPI & control pads (`70–79`, `101–105`)** | Allows solderless Saleae Logic 4 capture of stock boot `POWER_UP` + `SET_PROPERTY` | `Del A.4`, `Del B.7` | Map `SDN` (1), `nIRQ` (11), `SCLK` (12), `SDO` (13), `SDI` (14), `nSEL` (15) to pads & `MSP430` `USCI` pins |
| **Si4460 crystal frequency (`26` vs `30 MHz`) & `WLAG` role** | Sets exact `INTE/FRAC`, `DATA_RATE`, `FREQ_DEV`, and WDS RX filter coeffs; `WLAG` could be Si4460 LDO or RF switch | `Del A.5`, `Del B.6`, `Del B.7` | Confirmed `XO_FREQ` (`POWER_UP` + scope/SDR) and `WLAG` net/voltage |
| **Stock 868 MHz PHY & packet compatibility** | Verifies whether stock SW `18.00` uses `868.950 MHz`, `38.4 kBaud`, `0xD391`, 2-FSK vs 2-GFSK, HW vs SW CRC | `Del B.7` (`sniff all` + `si446x_spi_decode.py`) | Complete decoded property image & raw RF payload for `2AK2N9BR` |
| **Speaker driver (`4G34/54663`), `NJM2732`, & `DCX81` interface** | Determines whether `MSP430` can drive speakers directly or only via `DCX81`, and which `DCX81` rails/pins must be gated for `µA` sleep | `Del A.5`, `Del B.6`, `Del C` (`1.8 V` `W25Q16DW` dump) | Speaker driver ID, `1.8 V` rail enable pin, `MSP430 ↔ DCX81` UART/SPI pins, `DCX81` DECT usage (`1.88–1.90 GHz` SDR) |
| **Peripherals: PIR (`M1821`), tact switch (`49`), 24-pin FPC** | Needed for HAL pin table & safe `INPUT`/pull configuration | `Del A.1`, `Del A.3`, `Del A.5` | Exact `MSP430` GPIOs + polarity for PIR, tamper/pairing switch, front-panel buttons/LEDs |
| **Antenna lengths (long 868 MHz, short DECT)** | Confirms quarter-wave resonance and RF test baseline | `Del A.1` | Exact mm lengths (`~80–90 mm` sub-GHz, `~35–42 mm` DECT) |
