# Gateway PCB v1.3

A single-board OpenVerisure gateway designed in EasyEDA Pro and meant to be soldered by hand with a stencil, a hotplate and hot air. **Not built or tested yet.** The schematic, layout and manufacturing files are checked by tools and by an independent review only.

![Top side](v1/top.png)

JLCPCB can also solder most of the parts, see [JLCPCB.md](JLCPCB.md).

| Item | Value |
| :--- | :--- |
| Board | 100 x 80 mm, 4 layers, 1.6 mm, all parts on the top side |
| Processor | ESP32-S3-WROOM-1-N16R8 (Wi-Fi, 16 MB flash, 8 MB PSRAM) |
| Radio | Two CC1101 at 868 MHz, each with an 0896BM15A0001 balun, an SMA connector and a clip-on shield |
| Network | W5500 with an RJ45 jack |
| Power | USB-C, 5 V only, at least 2 A. The same connector carries USB data to the ESP32-S3 |
| Backup | One Li-ion/LiPo cell (3.7 V, 1000-2400 mAh, JST PH) with charger, protection and an on/off switch on the board |
| Other | Four holes for a 5 mm RGB status LED with legs, RESET and BOOT buttons |
| Tamper | Lever switch SW4 for the cover, and two holes (J7, WALL) for an optional second switch towards the wall |

## Files

| File | Content |
| :--- | :--- |
| [SOLDERING.md](SOLDERING.md) | Ordering, assembly order and first power-up |
| [JLCPCB.md](JLCPCB.md) | Ordering the board with parts soldered by JLCPCB |
| [FUTURE_VERSIONS.md](FUTURE_VERSIONS.md) | Features that were postponed or removed |
| `v1/gateway_v1_gerber_final.zip` | Gerber and drill files for the board and the stencil |
| [`v1/schematic.pdf`](v1/schematic.pdf) | Schematic, five pages |
| `v1/bom.csv` | Parts list with LCSC numbers and replacements for parts that were out of stock |
| `v1/placement.csv` | Part positions |
| `v1/bom_jlcpcb.csv`, `v1/cpl_jlcpcb.csv` | Parts list and positions in JLCPCB's format |
| `v1/assembly.pdf` | Assembly drawing: values on page 1, designators on page 2 |
| `v1/easyeda_project.zip` | EasyEDA Pro source project |

> **Use the final zip, not a fresh export.** EasyEDA cannot edit paste and outline shapes that sit inside library footprints. The final zip has three corrections made after the export: paste windows under the exposed pads (and no paste on the SMA pads), two stray outline lines from the SMA footprints removed, and the copper discs in the mounting holes removed.

> **Balun:** the schematic shows 0868BM15C0001 with 0 ohm at R103 and R203. That balun is out of stock, so the parts lists and the assembly drawing use 0896BM15A0001 (LCSC C2917678) with **100 pF 0402** (LCSC C1546) at R103 and R203. It is made for the CC1101 and has the same size and pins, but needs these series capacitors. Never mix the two combinations.

## Pin map

Signals shared with the Waveshare ESP32-S3-ETH build (`BOARD_WAVESHARE_S3_ETH`) keep the same pins.

| Function | GPIO |
| :--- | :--- |
| CC1101 SCK / MISO / MOSI | 41 / 40 / 42 |
| CC1101 CS, radio 1 / 2 | 39 / 38 |
| CC1101 GDO0, radio 1 / 2 | 47 / 48 |
| W5500 SPI, INT, RST | 11-14, 10, 9 |
| Supply and cell voltage (ADC) | 1, 2 |
| Charger status, charge disable | 15, 8 |
| RGB LED red / green / blue (active high) | 21 / 3 / 16 |
| Battery switch sense | 46 |
| Tamper, cover (SW4) / wall (J7): low = closed = safe | 6 / 7 |
| USB D- / D+ | 19 / 20 |
| Free | 4, 5, 17, 18, 43, 44 |

## Firmware work that this board needs

- Drive the RGB LED. The firmware drives no status LED today. The polarity must be a build setting, because boards marked V1.1 are active low.
- Read the battery switch on GPIO46. Disable the internal pull-down first, because the signal arrives through 1 Mohm.
- Detect a missing cell: set charge disable high for about 3 s, then measure the cell voltage.
- Stop charging outside 0-45 °C. The board has no temperature sensor, so this needs a value from elsewhere, for example the ESP32-S3's own chip temperature as a rough hint.
- Read the tamper switches on GPIO6 (cover) and GPIO7 (wall). High means open, and also a broken wire. Debounce for about 50 ms. The wall input reads open when no switch is fitted, so it must be off by default. Not written yet: until then the switches do nothing.
- Never lower `UPS_MAINS_OFF_MV`.

## Design notes

- Layer 1 parts and signals, layer 2 ground, layer 3 3.3 V with a separate battery area, layer 4 signals.
- A TLV803 supervisor holds the ESP32 in reset below 2.93 V. The power-good output of the TPS63021 cannot do this and is not connected.
- USB is the only programming port. UART0 (GPIO43/44) is free but has no pads.
- The holes for D1 have 2.54 mm pitch and stand 2.8 mm from the front edge, so the LED can be bent forward or connected with wires. See [SOLDERING.md](SOLDERING.md#status-led).

## Changes

| Version | Change |
| :--- | :--- |
| 1.3 | Cover switch SW4 and holes J7 for a wall switch, each with 2.2 kohm pull-up, 100 nF and 1 kohm in series. All older parts, holes and tracks are unchanged |
| 1.2 | D1 is for an RGB LED with common cathode, so the common leg goes to ground instead of 3.3 V. No other change to the board. The parts lists use the 0896BM15A0001 balun. The separate low-cost board for JLCPCB is removed; JLCPCB can solder this board instead |
| 1.1 | microSD and the temperature and humidity sensor removed. RGB LED with legs instead of a surface-mount LED. |
| 1.0 | First version, never built |
