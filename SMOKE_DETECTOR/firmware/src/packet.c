#include "packet.h"

#include <stddef.h>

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
    for (uint8_t i = 0; i < 8u; i++) {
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
  for (uint32_t i = 0; i < PKT_ID_LEN; i++) {
    frame[i] = (uint8_t)device_id[i];
  }
  for (uint32_t i = 0; i < 16u; i++) {
    frame[PKT_ID_LEN + i] = cipher[i];
  }
  const uint16_t crc = pkt_crc16(frame, PKT_LEN);
  frame[PKT_LEN]      = (uint8_t)(crc >> 8);
  frame[PKT_LEN + 1u] = (uint8_t)crc;
}

static uint16_t read_be16(const uint8_t *p)
{
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t read_be32(const uint8_t *p)
{
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

bool pkt_parse_downlink(const uint8_t plain[16], uint32_t expected_ctr, pkt_downlink_t *out)
{
  if (plain == NULL || out == NULL) {
    return false;
  }
  *out = (pkt_downlink_t){0};

  if (plain[0] != (uint8_t)'D' || plain[1] != (uint8_t)'L' ||
      plain[14] != (uint8_t)'V' || plain[15] != (uint8_t)'S') {
    return false;
  }
  if (read_be32(&plain[2]) != expected_ctr) {
    return false;
  }
  if (plain[6] > 1u) {
    return false;
  }

  const uint8_t cmd = plain[7];
  const uint8_t sound_id = plain[8];
  uint8_t repeat_count = plain[9];
  uint8_t interval_s = plain[11];

  out->fw_valid = (plain[10] & DL_SFLAG_FAST_WAKE_VALID) != 0u;
  out->fw_on = (plain[10] & DL_SFLAG_FAST_WAKE_ON) != 0u;

  if (cmd == SMOKE_CMD_PLAY) {
    if (sound_id < 1u || sound_id > 14u) {
      return false;
    }
    if (repeat_count == 0u) {
      repeat_count = 1u;
    } else if (repeat_count > 60u) {
      repeat_count = 60u;
    }
    if (interval_s == 0u) {
      interval_s = 2u;
    } else if (interval_s > 60u) {
      interval_s = 60u;
    }
    out->cmd = cmd;
    out->sound_id = sound_id;
    out->repeat_count = repeat_count;
    out->interval_s = interval_s;
    if ((plain[12] & 0xF0u) == DL_SMOKE_LANG_VALID) {
      out->lang_valid = true;
      out->lang = (uint8_t)(plain[12] & DL_SMOKE_LANG_MASK);
    } else {
      out->lang_valid = false;
      out->lang = SMOKE_DEFAULT_LANG;
    }
  } else if (cmd == SMOKE_CMD_STOP || cmd == SMOKE_CMD_NONE) {
    out->cmd = cmd;
  } else {
    out->cmd = SMOKE_CMD_NONE;
  }
  return true;
}

void pkt_wor_derive_id(const char *device_id, uint8_t *out_addr, uint16_t *out_tag)
{
  if (device_id == NULL || out_addr == NULL || out_tag == NULL) {
    return;
  }
  uint32_t h = 2166136261UL;
  for (uint32_t i = 0u; i < PKT_ID_LEN && device_id[i] != '\0'; i++) {
    h ^= (uint8_t)device_id[i];
    h *= 16777619UL;
  }
  uint8_t a = (uint8_t)((h ^ (h >> 8)) & 0xFFu);
  if (a == 0u || a == 0xFFu) {
    a ^= 0x5Au;
  }
  *out_addr = a;
  *out_tag = (uint16_t)(h >> 16);
}

bool pkt_wor_match(const uint8_t pkt[8], uint8_t addr, uint16_t tag, uint8_t *out_rx_in_ms)
{
  if (pkt == NULL) {
    return false;
  }
  if (pkt_crc16(pkt, 6u) != read_be16(pkt + 6)) {
    return false;
  }
  if (pkt[0] != addr || pkt[1] != (uint8_t)'W' || pkt[2] != (uint8_t)'O' ||
      read_be16(pkt + 3) != tag) {
    return false;
  }
  if (out_rx_in_ms != NULL) {
    *out_rx_in_ms = (pkt[5] > 200u) ? 200u : pkt[5];
  }
  return true;
}
