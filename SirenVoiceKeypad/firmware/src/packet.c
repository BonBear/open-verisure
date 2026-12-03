#include "packet.h"

#include "../../../common/uplink_plain.h"

void pkt_build_plain(const char *device_id, const pkt_fields_t *f, uint8_t plain[16])
{
  const uint8_t flags = (uint8_t)((f->flags & 0x1Fu) | PKT_FLAG_CTR32 | ((f->rst_cause & 0x3u) << 6));

  UPLINK_PLAIN_FILL(plain, f->counter, flags, f->batt_pct, f->batt_mv, device_id, f->diag0, f->diag1);
}

uint16_t pkt_crc16(const uint8_t *data, uint32_t len)
{
  uint16_t crc = 0xFFFFu;

  while (len--) {
    uint8_t b = *data++;
    for (uint8_t i = 0u; i < 8u; i++) {
      if (((crc & 0x8000u) >> 8) ^ (b & 0x80u)) {
        crc = (uint16_t)((crc << 1) ^ 0x8005u);
      } else {
        crc = (uint16_t)(crc << 1);
      }
      b = (uint8_t)(b << 1);
    }
  }
  return crc;
}

void pkt_build_frame(const char *device_id, const uint8_t cipher[16], uint8_t frame[PKT_AIR_LEN])
{
  for (uint32_t i = 0u; i < PKT_ID_LEN; i++) {
    frame[i] = (uint8_t)device_id[i];
  }
  for (uint32_t i = 0u; i < 16u; i++) {
    frame[PKT_ID_LEN + i] = cipher[i];
  }
  const uint16_t crc = pkt_crc16(frame, PKT_LEN);
  frame[PKT_LEN]      = (uint8_t)(crc >> 8);
  frame[PKT_LEN + 1u] = (uint8_t)crc;
}

bool pkt_parse_downlink(const uint8_t plain[16], uint32_t expected_ctr, pkt_downlink_t *out)
{
  if (plain[0] != (uint8_t)'D' || plain[1] != (uint8_t)'L' ||
      plain[14] != (uint8_t)'V' || plain[15] != (uint8_t)'S') {
    return false;
  }
  const uint32_t ctr = ((uint32_t)plain[2] << 24) |
                       ((uint32_t)plain[3] << 16) |
                       ((uint32_t)plain[4] << 8)  |
                       (uint32_t)plain[5];
  if (ctr != expected_ctr) {
    return false;
  }
  if (out != (pkt_downlink_t *)0) {
    out->armed = (plain[6] != 0u);
    out->cmd   = plain[7];
  }
  return true;
}
