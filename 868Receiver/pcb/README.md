# Gateway PCB v1

A single-board OpenVerisure gateway designed in EasyEDA Pro and meant to be soldered by hand with a stencil, a hotplate and hot air. **Not built or tested yet.** The schematic, layout and manufacturing files are checked by tools and by an independent review only.

![Top side](v1/top.png)

A second variant for assembly by JLCPCB is described in [JLCPCB.md](JLCPCB.md).

| Item | Value |
| :--- | :--- |
| Board | 100 x 80 mm, 4 layers, 1.6 mm, all parts on the top side |
| Processor | ESP32-S3-WROOM-1-N16R8 (Wi-Fi, 16 MB flash, 8 MB PSRAM) |
| Radio | Two CC1101 at 868 MHz, each with an 0868BM15C0001 balun, an SMA connector and a clip-on shield |
| Network | W5500 with an RJ45 jack |
| Power | USB-C, 5 V only, at least 2 A. The same connector carries USB data to the ESP32-S3 |
| Backup | One Li-ion/LiPo cell (3.7 V, 1000-2400 mAh, JST PH) with charger, protection and an on/off switch on the board |
| Other | microSD, temperature and humidity sensor (SHT41), RGB status LED at the board edge, RESET and BOOT buttons |

## Files

| File | Content |
| :--- | :--- |
| [SOLDERING.md](SOLDERING.md) | Ordering, assembly order and first power-up |
| [FUTURE_VERSIONS.md](FUTURE_VERSIONS.md) | Features that were postponed |
| `v1/gateway_v1_gerber_final.zip` | Gerber and drill files for the board and the stencil |
| [`v1/schematic.pdf`](v1/schematic.pdf) | Schematic, five pages |
| `v1/bom.csv` | Parts list with LCSC numbers and replacements for parts that were out of stock |
| `v1/placement.csv` | Part positions |
| `v1/assembly.pdf` | Assembly drawing: values on page 1, designators on page 2 |
| `v1/easyeda_project.zip` | EasyEDA Pro source project |

> **Use the final zip, not a fresh export.** EasyEDA cannot edit paste and outline shapes that sit inside library footprints. The final zip has three corrections made after the export: paste windows under the exposed pads (and no paste on the SMA pads), two stray outline lines from the SMA footprints removed, and the copper discs in the mounting holes removed.

> **If the 0868BM15C0001 balun is out of stock**, use 0896BM15A0001 (LCSC C2917678). It is made for the CC1101 and has the same size and pins, but needs a series capacitor: fit 100 pF 0402 (LCSC C1546) at R103 and R203 instead of 0 ohm.

## Pin map

Signals shared with the Waveshare ESP32-S3-ETH build (`BOARD_WAVESHARE_S3_ETH`) keep the same pins.

| Function | GPIO |
| :--- | :--- |
| CC1101 SCK / MISO / MOSI | 41 / 40 / 42 |
| CC1101 CS, radio 1 / 2 | 39 / 38 |
| CC1101 GDO0, radio 1 / 2 | 47 / 48 |
| W5500 SPI, INT, RST | 11-14, 10, 9 |
| microSD | 4-7 |
| Supply and cell voltage (ADC) | 1, 2 |
| Charger status, charge disable | 15, 8 |
| RGB LED red / green / blue (active low) | 21 / 3 / 16 |
| I2C SDA / SCL (SHT41) | 44 / 43 |
| Battery switch sense | 46 |
| USB D- / D+ | 19 / 20 |
| Free | 17, 18 |

## Firmware work that this board needs

- Drive the RGB LED. The firmware drives no status LED today.
- Read the SHT41 over I2C.
- Read the battery switch on GPIO46. Disable the internal pull-down first, because the signal arrives through 1 Mohm.
- Detect a missing cell: set charge disable high for about 3 s, then measure the cell voltage.
- Stop charging outside 0-45 °C. The board has no cell temperature sensor, so the SHT41 is the only hint.
- Never lower `UPS_MAINS_OFF_MV`.

## Design notes

- Layer 1 parts and signals, layer 2 ground, layer 3 3.3 V with a separate battery area, layer 4 signals.
- A TLV803 supervisor holds the ESP32 in reset below 2.93 V. The power-good output of the TPS63021 cannot do this and is not connected.
- UART0 (GPIO43/44) is used by I2C, so USB is the only programming port.
- The sensor sits on an island with milled slots to keep it away from the heat of the board. The enclosure needs vents there.
