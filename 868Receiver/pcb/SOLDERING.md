# Ordering and soldering gateway PCB v1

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

**Parts** (`v1/bom.csv`). The last column names replacements for parts that were out of stock on 2026-12-30. The balun 0868BM15C0001 can be replaced by 0896BM15A0001 together with two 100 pF capacitors, see [README.md](README.md). The two C113/C213 positions stay empty.

**Not in the parts list:** two shield lids Harwin S01-30200500 (30 x 20 mm), two 868 MHz SMA antennas, one 3.7 V cell with JST PH plug.

**Check before you order the board:** print the assembly drawing at 100 % and put the real RJ45 jack, SMA connectors and microSD socket on the paper. These footprints come from the part library and were not compared with physical parts.

## 2. Solder

Wear a wrist strap. The status LED D1 tolerates only 150 V of static discharge.

1. **Stencil and hotplate:** print paste and place all surface-mount parts except J4, J5 and U10. Check pin 1 on U1-U9, D1-D5 and Q1-Q3 against page 2 of the drawing.
2. **Inspect** U2, U3, U6, U7, U8 and J1 under magnification. Remove bridges with flux and wick.
3. **Clean the board now.** The next part must never be washed.
4. **U10 (SHT41):** solder with little paste and hot air at the board corner. Keep flux, alcohol and cleaning spray away from the opening.
5. **By iron:** J2 (RJ45), then J4 and J5 (SMA, also the pads on the bottom side).
6. **Shield lids:** file a notch of about 3 x 1 mm in each lid where the antenna line passes under the wall, next to the word NOTCH on the board. The wall must not touch that line. Press the lids on last.

## 3. First power-up

Do this **without** the battery.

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
- Make vents at the temperature sensor in the top right corner.
- The battery plug goes in from above. Leave room for the plug and the cable over J6.
- Make a small opening or a light guide at D1 on the front edge.
