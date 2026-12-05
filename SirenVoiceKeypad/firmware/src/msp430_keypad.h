/*
 * MSP430FR2675 CapTIvate touch controller driver (I2C1 LOC19, PC10/PC11, 7-bit addr 0x0A).
 *
 * Wire framing: [CMD] [SUB/LEN] [PAYLOAD...] [CRC_LO] [CRC_HI]
 * Checksum (verified 361/361 captured frames): low 16 bits (little-endian) of CRC-32/MPEG-2
 * (poly 0x04C11DB7, init 0xFFFFFFFF, MSB-first, xorout 0x00000000).
 */
#ifndef SVK_MSP430_KEYPAD_H
#define SVK_MSP430_KEYPAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 02 event bits (clear-on-read). 0020 = periodic scan data ready (active mode), not a touch. */
#define MSP430_EVT_SCAN_READY 0x0020u
#define MSP430_EVT_TOUCH      0x0008u   /* finger lands (0010 = release) */
#define MSP430_EVT_WAKE       0x0040u   /* wake from touch while the scan stream is off */

/* Pure protocol helpers (also built in host tests). */
uint16_t msp430_crc16(const uint8_t *data, size_t len);
size_t   msp430_build_frame(uint8_t *out, size_t out_cap, const uint8_t *body, size_t body_len);
bool     msp430_verify_frame(const uint8_t *frame, size_t frame_len);
bool     msp430_parse_key_mask(const uint8_t rx[6], uint16_t *mask_out);

#ifndef HOST_TEST
/* Hardware I2C1 driver (EFR32BG13P532F512GM48). */
bool msp430_keypad_init(void);            /* stock init + sensing start, ~3.5 s busy */
bool msp430_keypad_poll(uint16_t *mask_out);
bool msp430_keypad_scan_stream_off(void); /* 05 02 00 00 */
#endif

#endif /* SVK_MSP430_KEYPAD_H */
