# Gateway PCB v1.1, variant assembled by JLCPCB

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
| Battery connector and switch | Surface mount | With legs |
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
5. Leave these out: J2, J4, J5, J6, SW3, D1, C113, C213 and the shield clips. They are not in the parts list on purpose, and their pads get no solder paste. JLCPCB may ask about it; answer that you fit them yourself.
6. Add a remark: "Connectors and the ESP32 antenna overhang the board. If edge rails are added, they need cut-outs."

Estimated on 2026-12-30: parts and assembly 86 USD for two boards and 135 USD for five (version 1.0: 121 and 180 USD). Bare boards, shipping, VAT, the shield clips and the parts below are not included.

## Parts that you solder yourself

| Part | Per board | Type | LCSC |
| :--- | :--- | :--- | :--- |
| J2 | 1 | RJ45 with magnetics, HR911105A | C12074 |
| J4, J5 | 2 | SMA edge connector, BWSMA-KE-P001 | C496550 |
| J6 | 1 | Battery connector, JST PH 2-pin, straight, B2B-PH-K-S | C131337 (at least 20) |
| SW3 | 1 | Slide switch, 3 legs with 2.5 mm pitch, SS-12D00-G3 | C22355741 |
| D1 | 1 | 5 mm RGB LED, common anode, 4 legs, for example TJ-L5FCMXHTCYLCRGB-A5 | C2837018 (at least 5) |

Together about 6 USD for two boards at LCSC on 2026-12-30, without shipping. The shield clips (Harwin S1711-46R, 12 per board) are not sold by LCSC.

## After delivery

1. Solder J2, J6, SW3 and D1. For D1, see [SOLDERING.md](SOLDERING.md#status-led). Solder the 12 shield clips if you want shields. Each lid needs a small cut-out where the antenna line passes under the wall, next to the word NOTCH.
2. Solder J4 and J5, including the ground pads on the **bottom** side.
3. **Before the first power-up**, without battery and USB, measure on each board:
   - 3.3 V to GND: no short.
   - Across R44: about 150-180 kohm. Across R43: about 1 Mohm. If R43 is open, or pins 2 and 3 of U7 are bridged, the 3.3 V supply can rise above 5 V and destroy the ESP32, the radios and the Ethernet chip.
4. Power from USB-C, 5 V and at least 2 A, without a cell. Check 3.2-3.35 V. Never use a supply above 5.5 V: this board has no over-voltage cut-off.
5. Connect the cell with the right polarity (+ and - are printed at the connector). After a new cell is connected, the protection may stay off until USB power has been connected once.

Unplug the cell when the board is stored. A 500 mA computer port may sag while the cell charges.

## Firmware work that this board needs

The pin map in [README.md](README.md#pin-map) applies. In addition to the list there:

- Charge time limit of about 10 h (GPIO8 high stops charging). The TP4056 has no timer.
- Reduce the load or shut down below about 3.2 V cell voltage. The cell protection cuts off as late as about 2.4 V.

## Checks made

- Every planned via is present in the drill file.
- Netlist rebuilt from the Gerber and drill files alone and compared with the schematic: no difference.
- Design rule checks in EasyEDA and in KiCad 10: no shorts, no open connections, smallest copper gap 0.13 mm (JLCPCB's limit is 0.09 mm). EasyEDA reports no errors. KiCad's remaining messages come from its own stricter default rules and from the import.
- Independent review of the 1.1 changes from the Gerber files: no errors.
- ngspice simulation of the switch-over between USB and battery, and of plugging in USB. The parts are simplified models, so this does not replace a measurement.

Not checked: JLCPCB's own part rotations. The SW3 direction agrees with the datasheet, but check with a multimeter that ON really connects the battery.
