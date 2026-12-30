# Gateway PCB v1, variant assembled by JLCPCB

The same gateway as the [hand-soldered board](README.md), redrawn as a separate board so that JLCPCB can solder it at the lowest price for **two boards**. **Not built or tested yet.** It is checked by tools, simulation and an independent review only.

![Top side](v1-jlc/top.png)

Outline, mounting holes, connectors, pin map and radio layout are the same as on the hand-soldered board, so one enclosure fits both.

## What is different

JLCPCB charges about 3 USD per order for every part type outside its Basic and Preferred lists. With two boards this fee matters more than the part price, so the design uses as few such part types as possible.

| Function | Hand-soldered board | This board |
| :--- | :--- | :--- |
| Charger | BQ24079 | TP4056, 500 mA (no fee) |
| Switch-over USB/battery | Inside the BQ24079 | Diode D6 and two AO3401A |
| 3.3 V converter | TPS63021 | TPS63020 with a resistor divider |
| Cell protection | BQ29700 + FS8205A | DW01A + FS8205A |
| Reset supervisor | TLV803 | None, the ESP32-S3 brown-out detector is used |
| Temperature and humidity | SHT41 | AHT20 (+-0.3 C, +-2 % RH) |
| Balun | 0868BM15C0001 | 0896BM15A0001 with 100 pF in series |

## Files in `v1-jlc/`

| File | Content |
| :--- | :--- |
| `gateway_v1_jlc_gerber.zip` | Gerber and drill files |
| `bom_jlcpcb.csv` | Parts list in JLCPCB's format |
| `cpl_jlcpcb.csv` | Part positions in JLCPCB's format |
| [`schematic.pdf`](v1-jlc/schematic.pdf) | Schematic, five pages |
| `assembly.pdf` | Drawing with values and designators |
| `easyeda_project.zip` | EasyEDA Pro source project |

> Upload these files, not a fresh export from EasyEDA. The zip has corrections (paste openings, outline, mounting holes) that EasyEDA cannot make itself.

## Order

1. Upload the Gerber zip. Choose 4 layers, 1.6 mm, green, stackup **JLC04161H-7628** (the antenna lines are designed for it), and 5 boards (the smallest number JLCPCB makes).
2. Choose **PCB Assembly**, Economic, top side, **2 boards** assembled. Upload the parts list and the positions.
3. Every line must show as in stock and matched. If a part is missing, stop and look for a replacement first; do not let JLCPCB leave it out.
4. In the 3D preview, check the rotation and pin 1 of every IC, diode, LED and connector against `assembly.pdf`. A wrong rotation is the most common fault in such an order.
5. Leave C113, C213 and the shield clips out. They are not in the parts list on purpose, and their pads get no solder paste.
6. Add a remark: "Connectors and the ESP32 antenna overhang the board on all four sides. If edge rails are added, they need cut-outs. Do not wash the boards after assembly (humidity sensor U10)."

Estimated on 2026-12-30: parts and assembly 121 USD for two boards and 180 USD for five. Bare boards, shipping, VAT and the shield clips are not included. If you solder the two SMA connectors and the RJ45 yourself, two boards cost about 15 USD less.

## After delivery

1. Solder the 12 shield clips (Harwin S1711-46R) if you want shields. Each lid needs a small cut-out where the antenna line passes under the wall, next to the word NOTCH.
2. Solder the ground pads of the SMA connectors on the **bottom** side by hand. JLCPCB solders the top side only.
3. **Before the first power-up**, without battery and USB, measure on each board:
   - 3.3 V to GND: no short.
   - Across R44: about 150-180 kohm. Across R43: about 1 Mohm. If R43 is open, or pins 2 and 3 of U7 are bridged, the 3.3 V supply can rise above 5 V and destroy the ESP32, the radios and the Ethernet chip.
4. Power from USB-C, 5 V and at least 2 A, without a cell. Check 3.2-3.35 V. Never use a supply above 5.5 V: this board has no over-voltage cut-off.
5. Connect the cell with the right polarity (+ and - are printed at the connector). After a new cell is connected, the protection may stay off until USB power has been connected once.

Unplug the cell when the board is stored. A 500 mA computer port may sag while the cell charges.

## Firmware work that this board needs

The pin map in [README.md](README.md#pin-map) applies, with the AHT20 in place of the SHT41. In addition to the list there:

- Driver for the AHT20 (I2C address 0x38).
- Charge time limit of about 10 h (GPIO8 high stops charging). The TP4056 has no timer.
- Reduce the load or shut down below about 3.2 V cell voltage. The cell protection cuts off as late as about 2.4 V.

## Checks made

- Netlist rebuilt from the Gerber and drill files alone and compared with the schematic: no difference.
- Design rule checks in EasyEDA and in KiCad 10: no shorts, no open connections, smallest copper gap 0.13 mm (JLCPCB's limit is 0.09 mm). The remaining messages concern the SMA pads at the board edge and are intended.
- Independent layout review from the Gerber files: no errors.
- ngspice simulation of the switch-over between USB and battery, and of plugging in USB. The parts are simplified models, so this does not replace a measurement.

Not checked: JLCPCB's own part rotations, and the direction of the SW3 lever against its datasheet. Check with a multimeter that ON really connects the battery.
