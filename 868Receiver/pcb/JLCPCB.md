# Let JLCPCB solder the gateway PCB

The [gateway board](README.md) can also be ordered with the small parts already soldered. It is the same board and the same Gerber file as for hand soldering. **Not ordered, built or tested yet.**

## Files in `v1/`

| File | Content |
| :--- | :--- |
| `gateway_v1_gerber_final.zip` | Gerber and drill files |
| `bom_jlcpcb.csv` | Parts list in JLCPCB's format, 57 part types, 160 parts per board |
| `cpl_jlcpcb.csv` | Part positions in JLCPCB's format |
| `assembly.pdf` | Drawing with values and designators |

> Upload these files, not a fresh export from EasyEDA. The Gerber zip has corrections that EasyEDA cannot make itself, and the parts list has replacements for parts that are out of stock.

## Price

Estimate from JLCPCB's price list and part prices on 2026-12-31, for **two** assembled boards. The quote on their site is what counts.

| Item | USD |
| :--- | ---: |
| Parts | 76 |
| Loading fee, 1.53 for each of 57 part types | 87 |
| Setup and stencil | 34 |
| Soldering and X-ray, roughly | 25 |
| **Sum** | **about 220** |

Bare boards, shipping, VAT, a possible handling fee (about 15) and the parts that you solder yourself are not included.

The ESP32-S3 module is only available with **Standard** assembly. In Standard, the loading fee applies to every part type, also to JLCPCB's Basic parts.

## Order

1. Upload the Gerber zip. Use the board settings in [SOLDERING.md](SOLDERING.md#1-order), but do not order a separate stencil.
2. Choose **PCB Assembly**, **Standard**, top side, **2 boards** assembled. Upload the parts list and the positions.
3. Every line must show as matched and in stock. Look at **U6** (charger) first: only 4 pieces of BQ24079RGTR (C140287) were listed on 2026-12-31, and they may be reserved. The replacement BQ24079QWRGTRQ1 (C2876751) has the same pins, but only 2 were listed. If neither can be ordered, pre-order the part or solder U6 yourself with hot air. Do not use BQ24075: it charges to 4.2 V instead of 4.1 V.
4. In the 3D preview, check the rotation and pin 1 of every IC, diode, LED and connector against `assembly.pdf`. Look extra carefully at **Q1**, because its replacement comes from another manufacturer. A wrong rotation is the most common fault in such an order.
5. J2, J4, J5, D1, SW4, J7, C113 and C213 are left out on purpose. JLCPCB may ask about them: you fit the first five yourself, J7 is optional, and C113 and C213 stay empty.
6. Add a remark: "Connectors and the ESP32 antenna overhang the board. Edge rails need cut-outs." Standard assembly needs edge rails and fiducials.

## Solder yourself

| Part | Per board | Type | LCSC |
| :--- | :--- | :--- | :--- |
| J2 | 1 | RJ45 with magnetics, HR911105A | C12074 |
| J4, J5 | 2 | SMA edge connector, BWSMA-KE-P001. Solder the pads on the bottom side too | C496550 |
| SW4 | 1 | Cover switch, Omron D2F-01L | C231335 |
| D1 | 1 | 5 mm RGB LED, **common cathode**, 4 legs, see [SOLDERING.md](SOLDERING.md#status-led) | - |

Then continue with the shield lids and the [first power-up](SOLDERING.md#3-first-power-up).

## Checks made

- Both lists contain the same parts, and every part of the board is either in them or in the list of parts left out.
- The positions agree with `placement.csv`.
- Part numbers, stock and prices were looked up at JLCPCB on 2026-12-31.

Not checked: JLCPCB's own part rotations, and whether JLCPCB accepts the order without questions.
