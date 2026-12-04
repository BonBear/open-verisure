/*
 * GW-SVK Siren Voice Keypad (EFR32BG13P532F512GM48 QFN-48) confirmed board pin map.
 *
 * Hardware notes (verified by DMM + Saleae captures on unit 2F48 ZCN4):
 * - Power: VREGVDD (pin 39) & DVDD (pin 40) are shorted at 3.3 V with VREGSW (pin 38)
 *   unconnected (no buck inductor). Leave EMU DC-DC off/bypassed.
 * - Pin 9 is RFVDD (3.3 V supply rail), NOT a GPIO.
 * - Shared USART0 SPI bus (LOC0): Si4463 (PA3 nSEL) + GD25Q128EWIG (PD15 CS#).
 *   PD15 MUST be driven HIGH before any Si4463 transaction.
 * - I2C0 (LOC28, PF4/PF5): 2x IS31FL3235A LED drivers at 7-bit 0x3C (AD=GND) & 0x3F (AD=VCC).
 * - I2C1 (LOC19, PC10/PC11): MSP430FR2675 CapTIvate keypad at 7-bit 0x0A.
 *   (I2C1 only routes to PC10/PC11 on EFR32BG13P532F512GM48; I2C0 handles PF4/PF5.)
 */
#ifndef SVK_BOARD_H
#define SVK_BOARD_H

#include "em_gpio.h"

/* Shared USART0 SPI bus (LOC0: PA0=MOSI, PA1=MISO, PA2=SCLK) */
#define SVK_SPI_USART       USART0
#define SVK_SPI_CLOCK       cmuClock_USART0
#define SVK_SPI_MOSI_PORT   gpioPortA
#define SVK_SPI_MOSI_PIN    0u
#define SVK_SPI_MISO_PORT   gpioPortA
#define SVK_SPI_MISO_PIN    1u
#define SVK_SPI_SCLK_PORT   gpioPortA
#define SVK_SPI_SCLK_PIN    2u
#define SVK_SPI_LOC_TX      USART_ROUTELOC0_TXLOC_LOC0
#define SVK_SPI_LOC_RX      USART_ROUTELOC0_RXLOC_LOC0
#define SVK_SPI_LOC_CLK     USART_ROUTELOC0_CLKLOC_LOC0

/* GD25Q128EWIG SPI Flash CS# (parked HIGH so it never collides with Si4463) */
#define SVK_FLASH_CS_PORT   gpioPortD
#define SVK_FLASH_CS_PIN    15u

/* Si4463 rev C2A sub-GHz transceiver (26 MHz crystal) */
#define SVK_RF_NSEL_PORT    gpioPortA
#define SVK_RF_NSEL_PIN     3u
#define SVK_RF_NIRQ_PORT    gpioPortA
#define SVK_RF_NIRQ_PIN     4u
#define SVK_RF_SDN_PORT     gpioPortA
#define SVK_RF_SDN_PIN      5u

/* MSP430FR2675 CapTIvate touch controller on I2C1 (LOC19: PC10=SDA, PC11=SCL) */
#define SVK_KEYPAD_I2C      I2C1
#define SVK_KEYPAD_I2C_CLK  cmuClock_I2C1
#define SVK_KEYPAD_SDA_PORT gpioPortC
#define SVK_KEYPAD_SDA_PIN  10u
#define SVK_KEYPAD_SCL_PORT gpioPortC
#define SVK_KEYPAD_SCL_PIN  11u
#define SVK_KEYPAD_LOC_SDA  I2C_ROUTELOC0_SDALOC_LOC19
#define SVK_KEYPAD_LOC_SCL  I2C_ROUTELOC0_SCLLOC_LOC19
#define SVK_KEYPAD_I2C_ADDR 0x0Au

/* 2x IS31FL3235A LED drivers on I2C0 (LOC28: PF4=SDA, PF5=SCL) + SDB (PB13) + latched rail (PC9/PB15) */
#define SVK_LED_I2C            I2C0
#define SVK_LED_I2C_CLK        cmuClock_I2C0
#define SVK_LED_SDA_PORT       gpioPortF
#define SVK_LED_SDA_PIN        4u
#define SVK_LED_SCL_PORT       gpioPortF
#define SVK_LED_SCL_PIN        5u
#define SVK_LED_SDB_PORT       gpioPortB
#define SVK_LED_SDB_PIN        13u
#define SVK_LED_RAIL_OFF_PORT  gpioPortC
#define SVK_LED_RAIL_OFF_PIN   9u   /* 20 ms LOW pulse latches LED/aux rail OFF (-723 uA) */
#define SVK_LED_RAIL_ON_PORT   gpioPortB
#define SVK_LED_RAIL_ON_PIN    15u  /* 20 ms HIGH pulse latches LED/aux rail ON */
#define SVK_LED_LOC_SDA        I2C_ROUTELOC0_SDALOC_LOC28
#define SVK_LED_LOC_SCL        I2C_ROUTELOC0_SCLLOC_LOC28
#define SVK_LED_ADDR_MAIN      0x3Cu  /* AD = GND (22 active channels: 6 RGB + 4 single) */
#define SVK_LED_ADDR_KEYS      0x3Fu  /* AD = VCC (11 active channels: numeric backlight) */

/* NXP 96403 (CLRC66303 / MFRC63003) 13.56 MHz NFC/RFID frontend on shared I2C0 (PF4/PF5) */
#define SVK_NFC_I2C            SVK_LED_I2C
#define SVK_NFC_I2C_ADDR       0x28u  /* silicon version reg 0x7F = 0x1A; shares PB13/PC9/PB15 rail */

/* VBAT+ / 2 battery voltage divider on PD13 (ADC0 APORT4XCH5; 2250 mV at 4.50 V) */
#define SVK_BATT_ADC_PORT      gpioPortD
#define SVK_BATT_ADC_PIN       13u
#define SVK_BATT_ADC_POSSEL    adcPosSelAPORT4XCH5

/* Auxiliary module rail enable (active HIGH, +13.5 mA / 180 mA inrush; hold LOW when unused) */
#define SVK_AUX_RAIL_PORT      gpioPortF
#define SVK_AUX_RAIL_PIN       6u

/* PAM8945 4 W Class-G speaker amplifier enable (active HIGH; hold LOW to keep speaker silent) */
#define SVK_AMP_EN_PORT        gpioPortF
#define SVK_AMP_EN_PIN         7u

/* PC6 (pin 43, external pull-up): LOW holds the DECT/ULE module AND the MSP430FR2675 in reset
 * (240 uA floor); any LOW pulse reboots the MSP430. Only bench images drive it. */
#define SVK_DECT_RST_PORT      gpioPortC
#define SVK_DECT_RST_PIN       6u

#endif /* SVK_BOARD_H */
