# GW-AUD-VB voicebox: bench worksheet

Fill in on the bench. Leave a cell empty when it has not been measured; write `n/a` when it does
not apply. Background and part list: [README.md](../README.md). Procedures, pinouts and the list of
actions that can erase the unit: [documentation/bench_recipes.md](../../documentation/bench_recipes.md).

Unit: 2AK2N9BR  Date: ________  Tools: ______________________

Power it from the bench supply (Otii Arc or PS3005D) at **3.0 V** through one of the battery JST
contacts (current limit ~200 mA to start; audio playback / DECT TX may need ~500 mA).

## 1. Power

| Point | Expected | Measured | Notes |
| :--- | :--- | :--- | :--- |
| Battery type | `3× CR-2/3AZ` (3.0 V Li-MnO2, `SH384552520`) | Confirmed (`3× CR-2/3AZ`) | 3 separate bays in back cover |
| Batteries: parallel OR-ed or split rails? | 3.0 V d.c. + 3× `SP1 539` + `F1`/`F2`/`F3` suggests parallel OR-ed | | Check continuity across `01`, `03`, `04` JSTs |
| MSP430 DVCC1/2/3/4 (pins 16, 51, 31, 67) | 1.8–3.6 V (likely ~3.0 V) | | All four should be equal |
| MSP430 AVCC (pin 11) | = DVCC (max 0.3 V difference) | | |
| MSP430 VCORE (pin 49, 470 nF cap) | ~1.4–1.9 V (PMM core level 0–3) | | Shows which core level the firmware runs; never load this pin |
| Si4460 VDD (pins 6, 8) | 1.8–3.6 V (likely ~3.0 V) | | |
| DCX81 core / IO rails | 1.2 V core; separate QSPI IO domain 1.8 V or 3.3 V (Synaptics brief) | | QSPI IO should read 1.8 V to match the W25Q16DW |
| W25Q16DW VCC (pin 8) | **1.65–1.95 V** (1.8 V ONLY!) | **1.903 V** (DMM MAX, 2026-12-28) | Upper part of the allowed range; keep anything that drives the flash below 1.95 V |
| Output of `WLAG` (SOT-23-5) | LDO (~1.0–3.0 V) or RF switch? | | |
| Rail at the 330 µF cap (`p3 330 6V`, `+` pad `44`) | ~3.0 V or boosted? | | |
| Idle current (3.0 V) | µA range | | |
| Current with the PIR triggered | | | |
| Current while transmitting 868 MHz | ~15–30 mA | | |
| Current during a voice session / audio playback | | | |

## 2. Clocks

| Part | Marking | Expected | Measured |
| :--- | :--- | :--- | :--- |
| Crystal next to the Si4460 (pins 16–17) | faint | 26 MHz (AN785 for 868 MHz) or 30 MHz | **26 MHz**: `POWER_UP` sets `XO_FREQ` = 26,000,000 Hz (SPI capture 2026-12-22) |
| MSP430 XT1 (pins 13–14, `P7.0/XIN`, `P7.1/XOUT`) | `DA609C` | 32.768 kHz | |
| MSP430 XT2 (pins 69–70, `P5.2/XT2IN`, `P5.3/XT2OUT`) | none visible | n/a, or used as GPIO | Check whether anything is connected |
| DCX81 crystal (left of DCX81) | `D138` | 13.824 MHz (standard DECT = 12 × 1.152 MHz) | |

## 3. Pogo pad cluster (front, next to the FPC)

Number each pad as printed (`02, 41, 42, 51–61, 66, 67`). Idle level with the board powered;
"goes to" by continuity with the supply off.

Verified **MSP430F5435A (LQFP-80 PN)** debug pins (Pin 1 = bottom-left white dot in
`voicebox_closeup_msp430.jpg`; pins 61–80 run top-to-bottom along the left edge):
- Pin **71**: `TEST/SBWTCK`
- Pin **72**: `PJ.0/TDO`
- Pin **73**: `PJ.1/TDI/TCLK`
- Pin **74**: `PJ.2/TMS`
- Pin **75**: `PJ.3/TCK`
- Pin **76**: `RST/NMI/SBWTDIO`
- Pin **18** / **19**: `P1.1` / `P1.2` = BSL TXD / RXD (do **not** invoke BSL!)

Photo overlay (`docs/images/voicebox_overlay_msp430_on_front.jpg`, about ±1.5 mm): pins 71–76
fall on the pad row next to the labels `51`/`54`/`56`, so beep those pads (and one row either side)
against pins 71–76 first. The microscope overlay
(`docs/images/voicebox_overlay_msp430_pins_on_front.jpg`, about 0.1 mm) narrows this down: pin 71
lies under the upper and pin 76 under the lower pad of the middle column of the right-hand group
(below the label `56`); position only, confirm by continuity. SBW needs only pins 71 and 76 plus `DVCC`/`GND`, so the JTAG test below
can use thin wires on the IC pins before this table is filled in.

| Pad | Idle level (V) | Goes to (IC + pin) | Function |
| :--- | :--- | :--- | :--- |
| 02 | | | |
| 41 | | | |
| 42 | | | |
| 51 | | | |
| 52 | | | |
| 53 | | | |
| 54 | | | |
| 55 | | | |
| 56 | | | |
| 57 | | | |
| 58 | | | |
| 59 | | | |
| 60 | | | |
| 61 | | | |
| 66 | | | |
| 67 | | | |
| 49 (next to tact switch) | | | |

### MSP430 JTAG / SBW test

| Step | Result |
| :--- | :--- |
| Tool (MSP-FET / LaunchPad eZ-FET SBW / mspdebug) | 2026-12-21: MSP-EXP430FR4133 eZ-FET (fw `31501001`, jumpers `3V3`/`SBWTDIO`/`SBWTCK` removed), `mspdebug tilib` in WSL; board fed 3.3 V from the Otii Arc on a battery JST (200 mA trips on inrush, 500 mA is fine) |
| Pin 71 / pin 76 board network (supply off) | Pin 71 has a ~10 kOhm pull-down to GND (10.0 / 9.3 kOhm both polarities). Pin 76 has a ~10 kOhm pull-up (blue part, 4.7 / 10 kOhm by polarity in circuit), a capacitor, and SOT-363 `21` pins 1+2; no resistive path to GND. Neither pin beeps to pogo pads A–F. Thin wires were soldered to the pull-down / pull-up pads |
| Levels (powered, idle) | `DVCC` (pin 67) 3.3 V, pin 71 0 V, pin 76 3.3 V |
| Device ID read | **No response**: `MSP430_OpenDevice: Unknown device (error = 5)` on every attempt. Saleae Logic 4 on pins 71/76: SBWTCK swings full rail (no capacitive loading as on the GW-SVK) and the burst structure matches a reference capture of the LaunchPad's own FR4133 (which connects, id `0x0187`), but in the first ID burst the target never drives the TDO slot low (FR4133 does) |
| JTAG locked? (F5xx electronic fuse: lock signature in flash) | Likely, not proven: a locked F5xx disables JTAG/SBW in its boot code and then answers nothing, which matches the capture. Stopped here; next steps are the user's call |
| Flash dump (file, size, SHA-256) | Not possible over SBW |
| **Do not try the BSL**: a wrong password mass-erases the flash | ☑ read and understood |

## 4. Back test pads (`70–79`, `101–105`) & Si4460 SPI

Verified **Si4460 (QFN-20)** pins (Pin 1 dot = bottom-right in `voicebox_board_front.jpg`; left edge
top-to-bottom = pins 11–15):
- Pin **1**: `SDN` (shutdown, active high)
- Pin **11**: `nIRQ`
- Pin **12**: `SCLK`
- Pin **13**: `SDO` (MISO)
- Pin **14**: `SDI` (MOSI)
- Pin **15**: `nSEL` (CSn)
- Pins **9 / 10 / 19 / 20**: `GPIO0` / `GPIO1` / `GPIO2` / `GPIO3` (may carry RX data, TX/RX
  switch control or clock out)

Front-side probe vias (traced in the microscope mosaic; the 2026-12-22 capture decodes with this
mapping). View: front, chip text upside down, pins 11–15 on the lower edge left to right. Each pin has
a short trace to its own via just below the chip: pin 11 `nIRQ` to the far-left via (diagonal trace),
pin 12 `SCLK`, pin 13 `SDO` (lowest via), pin 14 `SDI`, and pin 15 `nSEL` to the far-right via.
PCBite needles in the via holes are enough; no soldering needed.

MSP430F5435A serial-port candidates (USCI) for the Si4460 and DCX81 links:

| USCI | Pins (PN) | Signals |
| :--- | :--- | :--- |
| `UCB0` / `UCA0` | 35, 36, 37, 38 | `P3.0` STE/`UCA0CLK`, `P3.1` SIMO/SDA, `P3.2` SOMI/SCL, `P3.3` `UCB0CLK`/`UCA0STE` |
| `UCA0` UART/SPI | 39, 40 | `P3.4` TXD/SIMO, `P3.5` RXD/SOMI |
| `UCB1` / `UCA1` | 41, 42, 54, 55 | `P3.6` STE/`UCA1CLK`, `P3.7` SIMO/SDA, `P5.4` SOMI/SCL, `P5.5` `UCB1CLK`/`UCA1STE` |
| `UCA1` UART/SPI | 56, 57 | `P5.6` TXD/SIMO, `P5.7` RXD/SOMI |

**Result (2026-12-22): the Si4460 is on `UCB0`.** The back traces were followed in the microscope mosaic
and each via/pad was then beeped to its MSP430 pin. The front-side vias go straight through the board
and surface around pad `77` on the back. `SDN` is only half confirmed: pad `72` to pin 28 is beeped, but
the front trace from Si4460 pin 1 to that net is read from the image (partly under silkscreen).

| Si4460 signal | MSP430 pin | Port / function | Back pad | Status |
| :--- | :--- | :--- | :--- | :--- |
| `nSEL` (15) | 35 | `P3.0` / `UCB0STE` | 79 | Beeped |
| `SDI` (14) | 36 | `P3.1` / `UCB0SIMO` | none | Beeped |
| `SDO` (13) | 37 | `P3.2` / `UCB0SOMI` | 77 | Beeped |
| `SCLK` (12) | 38 | `P3.3` / `UCB0CLK` | 76 | Beeped |
| `nIRQ` (11) | 25 | `P2.0` (interrupt-capable) | none | Beeped |
| `SDN` (1) | 28 | `P2.3` | 72 | Pad to pin beeped; Si4460 side from image only |
| `GPIO0` (9) | 27 | `P2.2` | none | Image only |
| `GPIO1` (10) | 26 | `P2.1` | none | Image only |

| Pad (back, around MSP430) | MSP430 pin | Si4460 pin (or other net) | Function |
| :--- | :--- | :--- | :--- |
| 70 | | | |
| 71 | | | |
| 72 | 28 (`P2.3`) | 1 (`SDN`, Si4460 side from image only) | Radio shutdown |
| 76 | 38 (`P3.3`) | 12 (`SCLK`) | SPI clock |
| 77 | 37 (`P3.2`) | 13 (`SDO`) | SPI MISO |
| 79 | 35 (`P3.0`) | 15 (`nSEL`) | SPI chip select |
| 101 | | | |
| 102 | | | |
| 104 | | | |
| 105 | | | |
| Si4460 `GPIO2`/`GPIO3` (pins 19, 20) | | | |

## 5. DCX81 and its 1.8 V flash (`W25Q16DW`)

| Item | Result |
| :--- | :--- |
| W25Q16DW VCC (pin 8) verified at ~1.8 V | Yes: 1.903 V maximum during a cold boot (2026-12-28) |
| W25Q16DW JEDEC ID (expected `EF 60 15`) | `EF 60 15` (2026-12-28), status registers `00` / `02` (`QE` set) |
| Flash dumped (**1.8 V level-shifted only!**) file, size, SHA-256 | Full image, 2,097,152 bytes, SHA-256 `fabc331c842be7018414197ea4e4796b14768d68d62b64cbbabd27ad05030a3f` (2026-12-28, consensus of many reads, see below) |
| Content (DCX81 code, audio prompts, strings) | DCX81 firmware with DECT and tone/melody code, see below. Audio prompts not identified yet |
| DCX81 JTAG / UART test pads found (`03`/`100`/`108` or bottom pads `13`/`17`/`60`?) | |
| Link between the MSP430 and the DCX81 (UART / SPI, which pins) | **Link found: `UCA1` in SPI mode, not UART** (2026-12-22), through the four 5-pin `WW` parts (section 6): pin 41 (`P3.6`/`UCA1CLK`) clock, pin 56 (`UCA1SIMO`), pin 57 (`UCA1SOMI`), pin 55 (`P5.5`) chip select, active low. Clock 125 kHz, idle high, data changes after the falling edge and is sampled on the rising edge (mode 3), MSB first. Boot dialogue below. Dead ends by continuity: the five back traces that cross the narrow neck to the DCX81 and six further vias next to it do not reach an MSP430 pin directly; from images, three of those traces run to the FPC connector / front pads |
| Link between the MSP430 and the Si4460 (SPI pins, `nIRQ`, `SDN`) | `UCB0` on pins 35–38, `nIRQ` pin 25, `SDN` pin 28 (see section 4) |

### MSP430 to DCX81 SPI dialogue at cold boot (2026-12-23)

Setup: Saleae Logic 4 on the solder bridges next to the `WW` parts (Ch0 pin 56, Ch1 pin 57, Ch2 pin 55,
Ch3 pin 41), Otii Arc 3.3 V / 0.5 A on a battery JST. Two cold boots (2026-12-22 and 2026-12-23) gave
identical DCX81 replies; pins 56 and 55 were only captured in the second one.

The MSP430 is the SPI master. It clocks replies out by sending `A9` fill bytes. Frame layout:

`length (bytes that follow) | sequence (2, big endian) | command | status/parameters | checksum`

- The first DCX81 frame (`09 10 00 C0 ...`) is unsolicited and looks like a boot message; its sequence
  field is `10 00`.
- A reply repeats the sequence number and sets bit 7 of the command (`12` is answered by `92`).
- Checksum: 8-bit sum of all bytes before it **except the last data byte**. This holds for all 14 frames.
  A plain sum over everything fails on the `92` and `93` replies, the only frames where that byte is not 0.

| Time after DCX81 select | MSP430 sends | DCX81 answers | Meaning |
| :--- | :--- | :--- | :--- |
| +0.30 s | | `C0`, 9 bytes | Boot / ready message (assumed) |
| +0.31 s | `00`, 24 bytes | `80`, 8 bytes | Configuration (assumed) |
| +0.31 s | `12`, no data | `92`, 20 bytes | Fixed data, same on both boots: version or ID (assumed) |
| +0.34 s | `13`, no data | `93`, 24 bytes | Fixed data, same on both boots: ID (assumed) |
| +0.35 s | `0E`, one zero byte | `8E`, 8 bytes | Unknown, last command before the link goes quiet |

The contents of the `92` and `93` replies are left out on purpose: they are fixed per unit and may contain
identifiers or key material. Chip select, idle high, drops to 0 V about 3.2 s
after it first went high and nothing more is sent, so the DCX81 is probably switched off again. No audio or voice prompt is triggered at boot.

### Passive sniff of the W25Q16DW at cold boot (2026-12-28)

Setup: SLA5032 logic analyzer on the flash pins (`CS`, `CLK`, `DI`, `DO`, `WP`, `HOLD`), Otii Arc 3.3 V /
0.5 A on a battery JST. The analyzer ran a bitstream with a low input threshold (about 0.6–0.9 V), because the
normal one switches at about 1.5 V. Nothing was driven into the flash. Five cold boots at 500 MS/s, 130 ms each.

- **Boot loader phase, 0–5.5 ms:** 500 reads with opcode `03`, in 4 or 16 byte pieces, clock 14–20 MHz.
- **Main phase, from 6.0 ms:** opcode `0B` (fast read, one data line), clock 79.5 MHz, in 4 or 16 byte pieces.
  Some clock lows are swallowed at this speed, so an ideal clock was fitted to each chip-select window.
  The decode was checked against the boot loader phase: all 532 bytes read in both phases matched.
- **Two starts:** all bus lines go low about 16 ms after the first read. The bus starts again about 1.95 s
  after the first read, runs for about 24 ms and then stays idle with `CS` and `HOLD` high (one 3.3 s
  overview capture). This looks like the DCX81 being switched off and on again, but the supply rail was not
  recorded.
- **Coverage:** 53,740 bytes, mostly one block at `0x0962E8`–`0x0A225F`, plus small pieces near `0x000000`,
  `0x041640` and `0x04B6E0`–`0x0505BF`. 53,642 bytes were identical every time they were captured, 97
  were decided by majority and 1 is undecided. 10–50 bytes per boot were misread.
- **Code:** a mix of ARM and Thumb instructions, big endian. Text is stored with the bytes of each 32-bit
  word reversed.
- **Strings:** a DECT production test menu (`LMAC ATE Tests`, carrier, slot, preamble, PP/FP sync pattern,
  BER/FER measurement, continuous RX/TX) and a table of supported flash chips that includes the W25Q family.
  So the firmware contains a DECT radio stack. This does not show that the voice box uses it in normal operation.

### Full read-only dump (2026-12-28)

Setup: FT232H through a TXB0108, board fed only with 1.80 V from the Otii Arc (0.1 A limit) on flash pin 8,
batteries out, `HOLD` pulled up with 10 kOhm. Only read opcodes were used (`AB`, `9F`, `05`, `35`, `03`).

- **`CS` through the TXB0108 did not work.** The ID was right every time, but array reads turned to all ones after
  the first 0 to 1 change on `DO`, at every clock from 0.05 to 2 MHz. Driving `CS` from the FT232H through a
  1 kOhm / 1 kOhm divider (1.65 V) removed that error, so the weak `CS` drive was the likely cause.
- **Remaining error:** a transaction was either right or wrong as a whole (wrong command or address), and long
  ones lost the chip after a while. `CLK` and `DI` still go through the TXB0108 and are the likely cause; dividers
  there too should be tried next time.
- **How the image was made:** 21 passes of 256-byte reads at 1 MHz with different start addresses, then extra
  reads of the weak places. A read counts only if it agrees with the others. Every byte has at least 4 agreeing
  reads.
- **Check:** 53,739 of the 53,740 sniffed bytes match. The last one (`0x04C0E1`, dump `0A`) is the byte the sniff
  left undecided; 16 of 21 raw reads gave `0A`.

| Address | Content |
| :--- | :--- |
| `0x000000`–`0x06BFFF` | Data (code and text) |
| `0x06C000`–`0x06FFFF` | Zeros |
| `0x070000`–`0x0A225F` | Data; `0x0962E8`–`0x0A225F` is what the DCX81 reads at start |
| `0x0A2260`–`0x1FFFFF` | Blank (`FF`), 69 % of the chip |

Strings point to a general DECT handset/base firmware adapted for this product: call and network tones,
`Melody`, a wideband voice (NG-DECT) profile, voice activity detection settings, an `AT+DECT=` command set and a
CPU interface (`CpuifTone...`) with tone type, volume and cycle.

The images are vendor firmware and are not in the repository.

### Firmware analysis (2026-12-28)

The image is **little-endian ARM code**, but every 32-bit word is byte-reversed in our dump (byte lanes
swapped between the flash and the DCX81), so strings are only readable after swapping each word. Code starts
at `0x100` (`0xE3A00502` = `MOV`), preceded by the marker `BA5EBA11` ("base ball") at `0x0FC`.

It is **DSP Group's DECT/CAT-iq reference firmware** (the `DCX81`/Sofia host stack), not Verisure code. The
whole `0x000000`-`0x0A225F` region is code plus debug-string tables; there are **no stored audio samples or
voice prompts** (no large PCM/ADPCM blobs, 69 % of the chip is blank). The `Software Version(Build)` string is
a `%s` format filled at run time, so no fixed version is stored.

What the strings show the module can do:
- **Two-way DECT voice (speakerphone), not local playback.** A session API `CPI_Sess_SetupReq (0) - call
  speakerphone` / `CPI_Sess_ReleaseReq`, codecs `G.711 A/u-law PCM`, `G.729.1` and `NG-DECT Part 1: Wideband
  voice`. The "tones" (`Dial`, `Ring-back`, `Busy`, `Confirm`, ...) are telephony call-progress tones the DSP
  generates, not alarm phrases.
- **Audio front-end tuning** over `vUI_SrdIf_Config`: `NOISE_REDUCT`, `VOICE_ACT_DET` (+ time), `AUTO_GAIN`
  (RX1/RX2 ref/min/max), `FIXED_GAIN_RX/TX`.
- **Sound level reporting**: `vUI_Audio_Spl...` / `vUI_Cpu_SplInfoCfm` return SPL min/max/average, so the box
  can measure ambient sound.
- **DECT base + handset roles**: `Attached handsets`, `De-register HS`, `CPI_mm_SearchForBase`,
  `CPI_mm_SubscribeToBase(Pin Code = 1590)` (a reference default, not this unit's), a full stack trace
  (`PTCC`/`PTMM`/`PTMI` = Call Control / Mobility Management / interface), SMS and `AT+` debug commands.

**How this maps to the captured SPI link (section 5):** the MSP430 is the host CPU and the SPI bus is the DSPG
**CPU interface** (`CPUIF`). The boot dialogue we decoded (`00` config, `12`->`92` and `13`->`93` fixed
ID/version, `0E`) is the CPUIF boot/version handshake; `vUI_Sub_Cpuif...` handlers (Config, Tone, SoundCtl,
Register, Loopback) are the command set behind it. A real audio session would be a `CPI_Sess_SetupReq`
speakerphone call to the hub, so **audio is started by a command from the MSP430, which is told to by the hub
over 868 MHz** - matching the earlier assumption. No evidence of locally stored voice was found.

## 6. Unknown parts

| Ref / location | Marking | Package | Nets / connected parts | Identified as |
| :--- | :--- | :--- | :--- | :--- |
| `WLAG` (front, next to Si4460) | `WLAG` | SOT-23-5 | | Candidate `S-1315` LDO or RF switch |
| Mic preamp (back, top) | `2732 / 613 / JRC` | MSOP-8 (VSP8) | Below MEMS mic | **NJM2732** dual RRIO op-amp (confirm) |
| Back right of top (near U.FL `F1`) | `4G34 / 54663` (tentative) | MSOP-8 | | |
| Battery switches (back, ×3) | `SP1 539` | DFN-4/6 | Paired with `F1`/`F2`/`F3` (`N`) & `M` diodes | Candidate per-bay battery OR-ing / load switch |
| 6-pin near MSP430 (×2) | `21` | SOT-363 | Beeped 2026-12-22 (back view, marking side up as in the mosaic): the lower part's right-middle and right-bottom pins are tied together and to MSP430 pin 76 (`RST`); its left-bottom pin goes to the upper part's right-bottom pin. No other pin of either part reaches an MSP430 pin | Dual transistor in the reset circuit? |
| 5-pin next to MSP430 (×4, back) | `WW` | SOT-353 / SC-70-5 | Beeped 2026-12-22: `W1` to MSP430 pin 57, `W2` pin 56, `W3` pin 55, `W4` pin 41 (`W1`–`W3` left to right above the MSP430, `W4` next to `104`); the middle pins of `W2`, `W3` and `W4` are GND. Images only: a shared net goes to front pad `110` | Candidate level shifters towards the DCX81 (for example a `1G125`-type buffer with grounded input used as open drain); they carry the `UCA1` SPI bus |
| SOT-23 parts (×5) | `64` | SOT-23 | | |
| Black foam squares on back (×2) | — | — | Mechanical spacers or parts underneath? | |

## 7. Connectors and peripherals

| Item | Pins | Measured / traced | Function |
| :--- | :--- | :--- | :--- |
| FPC connector (front) | 24-pin ZIF | | Front panel (buttons / LEDs)? |
| Top 2-pin JST (near `110`/`01`/`F3`) | 2 | | Battery bay 1 (`CR-2/3AZ`) |
| Middle 2-pin JST (near `03`/`108`/`F2`) | 2 | | Battery bay 2 (`CR-2/3AZ`) |
| Bottom 2-pin JST (near `04`/`F1`) | 2 | | Battery bay 3 (`CR-2/3AZ`) |
| Upper 2-pin `W B` JST (pad `45`) | 2 | Confirmed visually | Speaker 1 (`M36BN20-A 8Ω 0.5W`) |
| Lower 2-pin `W B` JST (pad `28`) | 2 | Confirmed visually | Speaker 2 (`M36BN20-A 8Ω 0.5W`) |
| 4-pin connector, back (R/B/W wires) | 4 (3 used) | Confirmed visually | PIR board `M1821` |
| PIR output: MSP430 pin | — | White wire of the PIR connector: logic signal, 0 V idle, pulses to 3.25 V on motion (3.3 V supply). Goes to **MSP430 pin 20 (`P1.3`/`TA0.2`)**, confirmed by continuity 2026-12-22 | Motion detect, active high, interrupt-capable pin |
| MEMS microphone: analog → `NJM2732` → ? | — | | |
| Tact switch (front, pad `49`) | 2 | 2026-12-23: a 5 s press about 27 s after power-on raises the supply current from about 5 µA to 74 µA (about 47 kOhm to GND at 3.3 V, so probably a pull-up). Neither that press nor a short one starts any traffic to the DCX81 (chip select and pin 56 stay silent) or a larger current, and no LED blinked. The speakers were not connected, so silence proves nothing by itself. Held from before power-on: the board waits at about 0.7 mA and the normal start-up, with the same DCX81 dialogue in both directions, only follows about 14 s later, around the time the button was released; no special mode or LED pattern was seen | Tamper or pairing button? |
| U.FL `F1` (back top) | 1 | Visually traced to DCX81 | 1.9 GHz DECT RF test point |
| U.FL `2` (back bottom) | 1 | Visually traced to Si4460 | 868 MHz sub-GHz RF test point |
| Long wire antenna length (mm) | — | Visually traced to Si4460 | 868 MHz (expect ~80–90 mm) |
| Short wire antenna length (mm) | — | Visually traced to DCX81 | 1.9 GHz DECT (expect ~35–42 mm) |

## 8. Radio

| Item | Result |
| :--- | :--- |
| 868 MHz: frequency, modulation, data rate | From SPI; the 868.90 MHz channel is confirmed on air: base 868.150 MHz + 150 kHz × channel, 2GFSK, 38.4 kbps, 19.04 kHz deviation (details below) |
| Seen by the gateway (`sniff`) with the door sensor settings? | Yes, with the receiver moved from 868.950 to 868.900 MHz (2026-12-22, below) |
| Packet length, first bytes, device ID (`2AK2N9BR`) in plaintext? | 20 bytes + CRC-16, starts `13 10`; the label ID is not present as ASCII |
| Supervision/heartbeat interval | Without a gateway answer: the boot packet session repeats every 60 s (section below) |
| DECT 1.88–1.90 GHz activity during a voice session? | |
| What starts a voice session (alarm, hub, button)? | |

### Si4460 SPI capture at cold boot (2026-12-22)

Setup: Saleae Logic 4 at 12 MS/s on `SCLK`/`SDI`/`SDO`/`nSEL`, Otii Arc 3.3 V / 0.5 A on a battery
JST, three cold boots. SCLK runs at about 7 MHz, which is under 2 samples per clock, so the Logic 2 SPI
analyser output is garbage. The bytes were rebuilt by fitting each 8-clock burst to an ideal clock and
taking a majority vote over the three boots. All eight packet variants below have a valid CRC-16, which
confirms the method; single register bits can still be wrong.

- **Profile:** 2GFSK packet mode, 38.4 kbps, 19.04 kHz deviation, 12-byte preamble, sync
  `CB 89 CB 89` (LSB first on air = `D391 D391`), PN9 whitening done by the MSP430 (the FIFO
  bytes are already whitened). Same profile as the siren.
- **Frequency:** `INTE` `0x41`, `FRAC` `0x0E3F03`, channel step `0x17A1` (150 kHz): base 868.150 MHz.
  A later `FRAC` write reads as `063F44`; its top byte is outside the valid range, so it is most likely
  a misread `0E3F44` (+1.6 kHz).
- **TX hopping:** channels 0, 1, 2, 5, 6 in turn (868.15, 868.30, 868.45, 868.90, 869.05 MHz), one
  packet about every 0.32 s, RX after each packet. No received packet was identified.
- **Timing:** the first session starts about 4.2 s after the first radio setup and lasts about 4.8 s
  (15 packets). The radio is then silent; the next session starts 60.0 s after the previous one.
- **PIR test (100 s capture, PIR board connected, operator asked to stay still for 60 s and then move
  for 35 s):** only the two timed sessions at 9.6 s and 69.6 s with the same packet, and no radio SPI
  activity at any other time. Motion triggered no transmission in this state (no gateway answer seen,
  probably not enrolled).
- **PIR output (white wire, Logic 4 analog, 0.5 s samples about every 1.1 s for 150 s):** active for the
  first ~11 s after power-on, then 0 V in all samples with the room empty (12–75 s). With a person moving
  1–2 m in front of it (75–105 s) all 26 samples show pulses to 3.25 V; 0 V again from 107 s to the end
  with the room empty. So the PIR board works and reports motion, but the MSP430 sends nothing for it in
  this state.
- **A second register set** (sync `2D D4`, direct mode, 4 kbps, 858.8 MHz) is loaded briefly at boot,
  followed by one `START_RX`; purpose unknown.
- **Boot packet, whitening removed:**
  `13 10 00 02 22 0A 1D FF FF FF FF 89 56 02 6A 36 18 17 06 12` + CRC-16 (poly `0x8005`, init
  `0xFFFF`) `B1 6B`. Byte 2 steps by 4 (`00`–`1C`, then wraps); all other bytes are constant over the
  three boots. Same layout as the siren's boot packet (`13 10 .. .. .. .. .. FF FF FF FF 89 ..`).

### On-air reception (2026-12-22)

The S2 gateway (evaluation build, `sniff all`) was moved to 868.90 MHz, voice box channel 5, by lowering
`freqoffset` 32 steps (38 to 6); every other radio setting was the door sensor default. The voice box ran
from the Otii Arc at 3.3 V.

- 6 packets in a 78 s run, all with a valid CRC-16 after removing the PN9 whitening, at -41 dBm on the
  bench. They came as two groups of three, 60 s apart, with 1.6 s between packets in a group. That is one
  packet in five, as expected when listening to one of the five hop channels.
- The content is the boot packet from the SPI capture; only byte 2 changes (`10 04 18 0C 00 14`, which is
  +20 modulo 32 per received packet, or +4 per sent packet).
- The gateway prints them as "invalid CRC" because it does not remove the whitening or know this length.
- Not tested: whether the voice box accepts an answer or can be enrolled.

## 9. Open questions

- [ ] Are the three `CR-2/3AZ` battery bays parallel OR-ed to a single 3.0 V rail or split across MCU vs DCX81?
- [ ] Which front pogo pads carry MSP430 JTAG/SBW (`pins 71–76`)?
- [x] The Si4460 SPI bus can be sniffed on the front-side vias, or from the back on pads `76` (`SCLK`), `77` (`SDO`) and `79` (`nSEL`); `SDI` and `nIRQ` only on their vias (section 4).
- [ ] Is the MSP430 JTAG locked (electronic fuse)? 2026-12-21: no SBW response with clean signals, so likely locked (see section 3).
- [x] What is stored in the 1.8 V `W25Q16DW`? DSP Group DECT voice firmware in the first 649 KB, rest blank (section 5). No stored voice prompts; audio is a live DECT call.
- [x] Is the 868 MHz link the same PHY and packet format as the siren? Yes for the boot packet (2026-12-22, section 8).
- [x] Is the DCX81 used as a DECT radio or only as the voice DSP? Both: the firmware is a full DECT/CAT-iq voice stack (section 5). It does two-way DECT speakerphone audio to the hub, not local playback. On-air DECT not yet captured.
