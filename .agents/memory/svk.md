# GW-SVK Siren Voice Keypad (`SirenVoiceKeypad`)

Confirmed bench findings on unit `2F48 ZCN4` (`SVK_V13L 20210625`, `EFR32BG13P532F512GM48` QFN-48 + `Si4463` rev C2A + `MSP430FR2675` + 2× `IS31FL3235A` + `GD25Q128EWIG` + `PAM8945` + NXP `96403` NFC):

- [2026-12-03] [SVK/POWER]: Bench supply is `4.5 V` / `0.8 A` OCP (boot peak up to `~390 mA`, `200 mA` trips OCP). `VREGVDD` (pin 39) & `DVDD` (pin 40) are shorted at `3.3 V` with `VREGSW` NC (no buck inductor) — leave EMU DC-DC bypassed. Pin 9 is `RFVDD` (`3.3 V`), NOT a GPIO.
- [2026-12-03] [SVK/SWD]: Connect only `SWCLK` (`TC-Left` Pad 3 / `PF0`), `SWDIO` (Pad 7 / `PF1`), and `GND` (Pad 5 / `BAT-`) to a 3.3 V CMSIS-DAP probe; never connect Pad 1 (`4.49 V` `VBAT+`) or Pad 10 (`4.24 V` `RESETn`). Unlocked via Series 1 `AAP DEVICE_ERASE` (`AP[0] 0x26E60011 -> 0x24770011`, `MSP430FR2675` untouched).
- [2026-12-03] [SVK/CLOCK]: `CMU_HFXOInit` hangs (`HFXORDY=0`) on `GW-SVK`; run `EFR32BG13` on internal `38 MHz HFRCO` (`Si4463` has its own dedicated `26 MHz` XTAL).
- [2026-12-03] [SVK/RF]: `Si4463` rev C2A (`0x4463`) on shared `USART0` SPI LOC0 (`PA0..PA2`, `PA3` `nSEL`, `PA4` `nIRQ`, `PA5` `SDN`; park `PD15` `GD25Q128` `CS#` HIGH first). `AS179` SPDT RF switch requires `GPIO_PIN_CFG`: `GPIO0 = RX_STATE (0x21)`, `GPIO1 = TX_STATE (0x20)` (+32 dB over inverted polarity). `SYNC_BITS` must be bit-reversed (`0xCB 0x89 0xCB 0x89` for `0xD391D391`). `GLOBAL_XO_TUNE = 0x6C` centers 868.950 MHz to `+1.6 kHz` (`LQI 0`, `-40` to `-50 dBm` on gateway `COM9`).
- [2026-12-03] [SVK/FLASH]: `GD25Q128EWIG` (`PD15` `CS#`) shares `USART0` SPI; verified JEDEC ID `0xC84018` (16 MB).
- [2026-12-03] [SVK/KEYPAD]: Stock `MSP430FR2675` CapTIvate controller on `I2C1` LOC19 (`PC10`/`PC11`, 7-bit `0x0A`) works untouched; 2-byte LE trailer is low 16 bits of CRC-32/MPEG-2 (`poly=0x04C11DB7, init=0xFFFFFFFF, xorout=0`).
- [2026-12-03] [SVK/LEDS]: 2× `IS31FL3235A` on `I2C0` LOC28 (`PF4`/`PF5`, 7-bit `0x3C` & `0x3F`). Shared `SDB` / rail enable is **`PB13`** (active HIGH; needs ~35 ms startup settle before `0x3C`/`0x3F` ACK on `I2C0`).
- [2026-12-03] [SVK/AUDIO]: `PAM8945` 4 W Class-G speaker amp `EN` (pin 8) is on **`PF7`** (active HIGH); hold `LOW` to keep the 4 Ω speaker silent.
- [2026-12-03] [SVK/GPIOS]: Remaining unassigned QFN-48 pin scan: `PF6` draws `+13.5 mA` mean / `149–182 mA` inrush when HIGH (external module/rail enable, keep LOW when unused); `PB11` draws `+4.2 mA` / `25 mA` peak; `PC6` is externally pulled HIGH; `PD14`, `PF2`, `PF3` are externally pulled LOW.
