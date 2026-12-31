/**
 * @file hardware_pins.h
 * @brief Pin Definitions and Hardware Mapping for WEMOS LOLIN S2 Mini & CC1101
 *
 * ============================================================================
 * CRITICAL HARDWARE DESIGN NOTE (ESP32-S2 ADC1 vs ADC2 & Wi-Fi Coexistence):
 * ============================================================================
 * On the ESP32-S2 microcontroller, the Wi-Fi baseband and radio modem internally
 * arbitrate the ADC2 peripheral block (GPIO 11 through GPIO 20).
 *
 * If fast digital SPI clock or data signals (SCK, MOSI, MISO) are assigned to
 * any pin in the ADC2 domain (such as default FSPI GPIO 11/12):
 * 1. Digital RF/SPI switching noise leaks directly into the Wi-Fi receiver frontend.
 * 2. The ESP32-S2 fails the WPA2 4-way key exchange handshake with the router.
 * 3. The connection drops repeatedly with `WIFI_REASON_AUTH_EXPIRE (Reason 2)`.
 *
 * To guarantee 100% stable Wi-Fi performance and instant connection:
 * All SPI pins MUST be mapped to the isolated ADC1 domain (GPIO 1 to GPIO 10).
 *
 * ============================================================================
 * WIRING TABLE: LOLIN S2 Mini -> CC1101 SPI Transceiver (868 MHz)
 * ============================================================================
 * ESP32-S2 Pin    Domain     CC1101 Pin    Wire Color    Description
 * ----------------------------------------------------------------------------
 * 3V3             Power      VCC           Red           3.3V Power Supply
 * GND             Power      GND           Black         Ground Reference
 * GPIO 2          ADC1_CH1   CSN2 / SS2    -             Optional 2nd CC1101 Chip Select (Active LOW)
 * GPIO 3          ADC1_CH2   CSN / SS      Orange        SPI Chip Select (Active LOW)
 * GPIO 5          ADC1_CH4   MOSI          Blue          SPI Master Out Slave In
 * GPIO 7          ADC1_CH6   SCK           Yellow        SPI Bus Clock (Up to 10 MHz)
 * GPIO 9          ADC1_CH8   MISO / GDO1   Green         SPI Master In Slave Out
 * ============================================================================
 */

#pragma once

#include <stdint.h>

#if defined(BOARD_WAVESHARE_S3_ETH)
/*
 * Waveshare ESP32-S3-ETH: GPIO 9-14 belong to the W5500 Ethernet chip, GPIO 4-7 to the microSD slot,
 * GPIO 21 to the RGB LED and GPIO 33-37 to the PSRAM. The CC1101 bus uses the header row next to the
 * modules (header pins 9-12 and 14), shared with the unused camera connector.
 */
/** @brief SPI Clock Pin on the Waveshare ESP32-S3-ETH (header pin 10) */
#define CC1101_PIN_SCK   41
#define PIN_SCK          CC1101_PIN_SCK

/** @brief SPI Master In Slave Out Pin on the Waveshare ESP32-S3-ETH (header pin 11) */
#define CC1101_PIN_MISO  40
#define PIN_MISO         CC1101_PIN_MISO

/** @brief SPI Master Out Slave In Pin on the Waveshare ESP32-S3-ETH (header pin 9) */
#define CC1101_PIN_MOSI  42
#define PIN_MOSI         CC1101_PIN_MOSI

/** @brief SPI Chip Select Pin for main CC1101 on the Waveshare ESP32-S3-ETH (header pin 12) */
#define CC1101_PIN_CS    39
#define PIN_CS           CC1101_PIN_CS

/** @brief SPI Chip Select Pin for picture-channel CC1101 on the Waveshare ESP32-S3-ETH (header pin 14) */
#define CC1101_PIN_CS2   38
#define PIN_CS2          CC1101_PIN_CS2

/** @brief Onboard W5500 Ethernet (fixed on the board, vendor wiki), on SPI3 (net_link.cpp) */
#define W5500_PIN_MOSI   11
#define W5500_PIN_MISO   12
#define W5500_PIN_SCK    13
#define W5500_PIN_CS     14
#define W5500_PIN_INT    10
#define W5500_PIN_RST    9

/** @brief UPS 5 V input through a 100k/100k divider (ADC1_CH0, header pin 25), see ups_policy.h */
#define UPS_PIN_MAINS    1

/** @brief UPS cell voltage through a 100k/100k divider (ADC1_CH1, header pin 26) */
#define UPS_PIN_CELL     2

#if defined(BOARD_OPENVERISURE_GW)
/** @brief Tamper switches of the OpenVerisure gateway board (pcb/README.md): low = closed = safe */
#define TAMPER_PIN_COVER 6
#define TAMPER_PIN_WALL  7

/** @brief RGB status LED. Active high (common cathode); boards marked V1.1 need STATUS_LED_ACTIVE_LOW=1 */
#define STATUS_LED_PIN_R 21
#define STATUS_LED_PIN_G 3
#define STATUS_LED_PIN_B 16
#ifndef STATUS_LED_ACTIVE_LOW
#define STATUS_LED_ACTIVE_LOW 0
#endif
#endif
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
/** @brief SPI Clock Pin on ESP32-S3 (ADC1_CH6, non-strapping, avoids Flash/OPI PSRAM 26..37 & USB 19..20) */
#define CC1101_PIN_SCK   7
#define PIN_SCK          CC1101_PIN_SCK

/** @brief SPI Master In Slave Out Pin on ESP32-S3 (ADC1_CH8, non-strapping) */
#define CC1101_PIN_MISO  9
#define PIN_MISO         CC1101_PIN_MISO

/** @brief SPI Master Out Slave In Pin on ESP32-S3 (ADC1_CH4, non-strapping) */
#define CC1101_PIN_MOSI  5
#define PIN_MOSI         CC1101_PIN_MOSI

/** @brief SPI Chip Select Pin for main CC1101 on ESP32-S3 (ADC1_CH9, non-strapping) */
#define CC1101_PIN_CS    10
#define PIN_CS           CC1101_PIN_CS

/** @brief SPI Chip Select Pin for picture-channel CC1101 on ESP32-S3 (ADC1_CH3, non-strapping) */
#define CC1101_PIN_CS2   4
#define PIN_CS2          CC1101_PIN_CS2
#else
/** @brief SPI Clock Pin on ESP32-S2 (ADC1 Domain, isolated from Wi-Fi) */
#define CC1101_PIN_SCK   7
#define PIN_SCK          CC1101_PIN_SCK

/** @brief SPI Master In Slave Out Pin on ESP32-S2 (ADC1 Domain) */
#define CC1101_PIN_MISO  9
#define PIN_MISO         CC1101_PIN_MISO

/** @brief SPI Master Out Slave In Pin on ESP32-S2 (ADC1 Domain) */
#define CC1101_PIN_MOSI  5
#define PIN_MOSI         CC1101_PIN_MOSI

/** @brief SPI Chip Select Pin for main CC1101 on ESP32-S2 (ADC1 Domain) */
#define CC1101_PIN_CS    3
#define PIN_CS           CC1101_PIN_CS

/** @brief SPI Chip Select Pin for picture-channel CC1101 on ESP32-S2 (ADC1_CH1, not a strapping pin) */
#define CC1101_PIN_CS2   2
#define PIN_CS2          CC1101_PIN_CS2
#endif
