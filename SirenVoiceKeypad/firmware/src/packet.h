/*
 * OpenVerisure 24-byte uplink packet + CC1101-style CRC-16 for GW-SVK.
 */
#ifndef SVK_PACKET_H
#define SVK_PACKET_H

#include <stdbool.h>
#include <stdint.h>

#define PKT_ID_LEN        8u
#define PKT_LEN           24u            /* 8-byte plaintext ID + 16-byte AES-128-ECB block */
#define PKT_AIR_LEN       (PKT_LEN + 2u) /* + CRC-16 (poly 0x8005, init 0xFFFF, BE) */

#define PKT_FLAG_ALARM    0x01u
#define PKT_FLAG_TAMPER   0x04u
#define PKT_FLAG_BOOT     0x08u
#define PKT_FLAG_LOW_BATT 0x10u
#define PKT_FLAG_CTR32    0x20u

/* Reset cause in flags[7:6], matching CC1110 and SMOKE_DETECTOR. */
#define PKT_RST_POWER_ON  0u
#define PKT_RST_PIN       1u
#define PKT_RST_WATCHDOG  2u
#define PKT_RST_OTHER     3u

/* Reserved plain[12] packet types for GW-SVK (outside smoke 0x5C..0x5F, bits 0x14 set). */
#define PKT_TYPE_SVK_POLL   0x54u
#define PKT_TYPE_SVK_STATUS 0x55u

typedef struct {
  uint32_t counter;
  uint8_t  flags;     /* PKT_FLAG_* without PKT_FLAG_CTR32 and reset cause */
  uint8_t  rst_cause; /* PKT_RST_* */
  uint8_t  batt_pct;
  uint16_t batt_mv;
  uint8_t  diag0;     /* plain[12]: packet type */
  uint8_t  diag1;     /* plain[13]: status / keypad summary */
} pkt_fields_t;

typedef struct {
  bool    armed;
  uint8_t cmd;
} pkt_downlink_t;

void pkt_build_plain(const char *device_id, const pkt_fields_t *f, uint8_t plain[16]);
uint16_t pkt_crc16(const uint8_t *data, uint32_t len);
void pkt_build_frame(const char *device_id, const uint8_t cipher[16], uint8_t frame[PKT_AIR_LEN]);
bool pkt_parse_downlink(const uint8_t plain[16], uint32_t expected_ctr, pkt_downlink_t *out);

#endif /* SVK_PACKET_H */
