# Ordering and soldering gateway PCB v1.3

## 1. Order

**Board** (`v1/gateway_v1_gerber_final.zip`)

| Setting | Value |
| :--- | :--- |
| Layers, thickness | 4 layers, 1.6 mm |
| Impedance control / stackup | JLC04161H-7628. Other stackups change the antenna line impedance |
| Solder mask | Green. Other colours need wider mask bridges than the small pins allow |
| Surface | ENIG is recommended, because the pads of the small chips stay flat |
| Via covering | Tented |
| Stencil | Top side only, 0.10-0.12 mm. Add the remark "make the openings exactly as in the paste layer", because JLCPCB reworks them by default |

**Parts** (`v1/bom.csv`). The last column names replacements for parts that were out of stock on 2026-12-31. The balun 0896BM15A0001 needs 100 pF at R103 and R203, although the schematic shows 0 ohm there, see [README.md](README.md). The two C113/C213 positions stay empty.

**Not in the parts list:** two shield lids Harwin S01-30200500 (30 x 20 mm), two 868 MHz SMA antennas, one 3.7 V cell with JST PH plug.

**The shields are optional.** LCSC search no longer finds the shield clips (Harwin S1711-46R, C3308752, checked 2026-12-31); buy them from another distributor. Without shields, leave SC101-SC106 and SC201-SC206 empty and wipe the paste off those pads. You can solder the clips on later.

**Check before you order the board:** print the assembly drawing at 100 % and put the real RJ45 jack and SMA connectors on the paper. These footprints come from the part library and were not compared with physical parts.

## 2. Solder

Wear a wrist strap.

1. **Stencil and hotplate:** print paste and place all surface-mount parts except J4 and J5. Check pin 1 on U1-U9, D2-D5 and Q1-Q3 against page 2 of the drawing.
2. **Inspect** U2, U3, U6, U7, U8 and J1 under magnification. Remove bridges with flux and wick.
3. **Clean the board.**
4. **By iron:** J2 (RJ45), then J4 and J5 (SMA, also the pads on the bottom side), SW4, and D1 last.
5. **Shield lids:** file a notch of about 3 x 1 mm in each lid where the antenna line passes under the wall, next to the word NOTCH on the board. The wall must not touch that line. Press the lids on last.

### Status LED

D1 is four holes marked **R - G B** for a 5 mm RGB LED with four legs and **common cathode** (common minus). A common-anode LED does not work. Boards marked V1.1 are the opposite: their holes are marked **R + G B** and need common anode.

1. Check the LED before you solder it. Put 3 V through 1 kohm: minus on the common leg (the longest one), plus on each of the others in turn. Note which leg gives which colour. The usual order is red, common, green, blue. On a common-anode board, swap plus and minus.
2. If your LED has another order, cross the legs or use wires. If only the colours are swapped, nothing breaks.
3. Try the LED in the enclosure first. Then bend the legs forward over the front edge so that the LED points out through a 5 mm hole. Legs that are too short can be extended with insulated wires.
4. Spread the legs to fit the holes, and solder at least 3 mm from the LED body. Put sleeves on the bent legs, or keep them 1-2 mm above the board: there is ground copper under them, covered only by solder mask.

The LED gets 1-4 mA per colour. For more or less light, change R6 (red), R41 (green) or R42 (blue). Do not go below 100 ohm.

### Tamper switches

**SW4** detects that the cover is removed. Use an Omron D2F-01L (LCSC C231335). It fits both ways round, because both outer pins are ground. Push it flat against the board before you solder. Point the free end of the lever the way your enclosure needs.

**J7 (WALL)** is optional: two wires to a switch that is closed while the gateway hangs on the wall. Leave it empty if you do not use it.

## 3. First power-up

Do this **without** the battery, also if JLCPCB soldered the board.

1. Measure resistance to ground at C16 (3.3 V), C9 (system supply) and D3 (5 V). None may be a short circuit.
2. Set the battery switch to OFF and connect USB from a supply with a current limit, for example 5 V and 500 mA.
3. Expect 5 V at D3, about 4.4-5 V at C9, 3.3 V at C16, and the red PWR LED lit.
4. Connect to a computer. The ESP32-S3 should appear as a USB device. If not, hold BOOT, press RESET, and release BOOT.

## 4. Battery

> **Measure the polarity of the cell plug before you connect it.** Cells with the same JST PH plug are sold with both polarities. Compare with + and - on the board. If a cell was connected the wrong way round, unplug it at once.

1. Use a protected 3.7 V Li-ion or LiPo cell of 1000-2400 mAh. The charge current is fixed on the board.
2. Plug in the cell with the switch OFF, then set it to ON.
3. Connect USB once after the first time you plug in the cell. The protection chip may stay off until then.

With the switch OFF the cell is not charged, and it still loses 15-20 µA.

## 5. Place in an enclosure

- Keep metal and the battery at least 15 mm from the ESP32 antenna at the top edge.
- The battery plug goes in from above. Leave room for the plug and the cable over J6.
- Drill a 5 mm hole for D1 in the front wall.
- The cover needs a pin that presses the lever of SW4 when it is screwed on. By the datasheet, the lever end rests at most 11.5 mm above the board and the switch closes at 8.3 mm +/- 1.5 mm. After that point only 0.55 mm more travel is guaranteed, so use a pin with a spring or soft foam, and adjust it to the switch that you fitted.
