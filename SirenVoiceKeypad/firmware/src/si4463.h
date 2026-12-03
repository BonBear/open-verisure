/*
 * Si4463 rev C2A (26.000 MHz XTAL) driver over USART0 SPI (LOC0: PA0..PA2, PA3 nSEL, PA4 nIRQ,
 * PA5 SDN; GD25Q128EWIG CS# on PD15 parked HIGH).
 *
 * Configured for OpenVerisure 868.950 MHz 2-FSK, 38.4 kbps, +-21.4 kHz deviation,
 * 4-byte 0xAA preamble, 32-bit sync 0xD391D391 (bit-reversed to 0xCB 0x89 0xCB 0x89 for Si4463),
 * fixed 26-byte packet (24-byte payload + software CC1101 CRC-16).
 */
#ifndef SVK_SI4463_H
#define SVK_SI4463_H

#include <stdbool.h>
#include <stdint.h>

#include "packet.h"

/* Default EU 25 mW (+14 dBm) safe PA level (0x7F is +20 dBm; calibrate against gateway RSSI). */
#ifndef SVK_PA_PWR_LVL
#define SVK_PA_PWR_LVL  0x28u
#endif

typedef struct {
  uint8_t  chiprev;
  uint16_t part;
  uint8_t  romid;
} si4463_part_info_t;

bool si4463_init(si4463_part_info_t *info_out);
bool si4463_tx_frame(const uint8_t frame[PKT_AIR_LEN]);
bool si4463_rx_frame(uint8_t frame_out[PKT_AIR_LEN], uint32_t timeout_ms);
bool si4463_sleep(void);

#endif /* SVK_SI4463_H */
