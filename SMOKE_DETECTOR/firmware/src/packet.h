/*
 * OpenVerisure 24-byte uplink packet (same format as the door sensor, see
 * documentation/cryptography_and_protocol.md) plus the CC1101-style CRC-16.
 */
#ifndef PACKET_H
#define PACKET_H

#include <stdbool.h>
#include <stdint.h>

#define PKT_ID_LEN        8u
#define PKT_LEN           24u            /* 8-byte plaintext ID + one AES block */
#define PKT_AIR_LEN       (PKT_LEN + 2u) /* + CRC-16, as the PHY sends fixed 26 bytes */

#define PKT_FLAG_ALARM    0x01u  /* bit 0: alarm active (door: reed open) */
#define PKT_FLAG_TAMPER   0x04u
#define PKT_FLAG_BOOT     0x08u  /* first packet after power-on */
#define PKT_FLAG_LOW_BATT 0x10u
#define PKT_FLAG_CTR32    0x20u  /* 32-bit counter, high half in plain[14..15] */
/* flags bit 1 (0x02) is the door shock flag: it must stay 0 here. */

/* plain[12] packet type of the smoke detector. The gateway tells smoke from door sensors by
 * these values (door firmware cannot produce them: bits 0x14 are driven low before sampling).
 * Every smoke packet type must stay within 0x5C..0x5F: the gateway classifies per packet. */
#define PKT_TYPE_SMOKE_POLL     0x5Cu  /* plain[13] = PKT_SMOKE_* bits; gateway replies with DL */
#define PKT_TYPE_SMOKE_STATUS   0x5Du  /* plain[13] = PKT_SMOKE_* bits */
#define PKT_TYPE_SMOKE_CLIMATE  0x5Eu  /* plain[13] = temperature, (T + 40) * 2 (0..254), 0xFF = invalid */
#define PKT_TYPE_SMOKE_HUMIDITY 0x5Fu  /* plain[13] = RH 0..100 %, 0xFF = invalid */

/* plain[13] status bits of PKT_TYPE_SMOKE_POLL / PKT_TYPE_SMOKE_STATUS. */
#define PKT_SMOKE_FAULT     0x01u  /* chamber fault */
#define PKT_SMOKE_DIRTY     0x02u  /* chamber dirty / maintenance */
#define PKT_SMOKE_TEST      0x04u  /* test button pressed */
#define PKT_SMOKE_HEARTBEAT 0x08u  /* periodic timer packet (0 = event packet) */
#define PKT_SMOKE_HUSHED    0x10u  /* alarm hushed */
#define PKT_SMOKE_ACK       0x20u  /* last downlink had cmd != 0 or fast_wake change */
#define PKT_SMOKE_PLAYING   0x40u  /* remote/repeat playback state machine active */
#define PKT_SMOKE_FAST_WAKE 0x80u  /* 869.525 MHz WOR sniff enabled */

/* Encrypted downlink commands and status flags (plain[7] and plain[10]). */
#define SMOKE_CMD_NONE            0x00u
#define SMOKE_CMD_STOP            0xA2u
#define SMOKE_CMD_PLAY            0xA3u
#define DL_SFLAG_FAST_WAKE_VALID  0x80u
#define DL_SFLAG_FAST_WAKE_ON     0x01u

#ifndef SMOKE_DEFAULT_LANG
#define SMOKE_DEFAULT_LANG        1u     /* Swedish */
#endif
_Static_assert(SMOKE_DEFAULT_LANG <= 15u, "SMOKE_DEFAULT_LANG must be 0..15");
#define SMOKE_MAX_LANG            15u
#define DL_SMOKE_LANG_VALID       0x80u
#define DL_SMOKE_LANG_MASK        0x0Fu

/* Reset cause in flags bits 7:6, same codes as the CC1110 devices. */
#define PKT_RST_POWER_ON  0u
#define PKT_RST_PIN       1u
#define PKT_RST_WATCHDOG  2u
#define PKT_RST_OTHER     3u

typedef struct {
  uint32_t counter;
  uint8_t  flags;        /* PKT_FLAG_* without PKT_FLAG_CTR32 and reset cause */
  uint8_t  rst_cause;    /* PKT_RST_* */
  uint8_t  batt_pct;
  uint16_t batt_mv;
  uint8_t  diag0;        /* plain[12]: packet type / diagnostic */
  uint8_t  diag1;        /* plain[13] */
} pkt_fields_t;

typedef struct {
  uint8_t cmd;          /* 0x00, 0xA2, 0xA3 */
  uint8_t sound_id;     /* 1..14 for PLAY */
  uint8_t repeat_count; /* 1..60 for PLAY */
  uint8_t interval_s;   /* 1..60 for PLAY (default 2 when 0) */
  bool    fw_valid;
  bool    fw_on;
  bool    lang_valid;
  uint8_t lang;         /* 0..15 for PLAY (SMOKE_DEFAULT_LANG when not specified) */
} pkt_downlink_t;

/* Fills the 16-byte plaintext block for device_id (8 characters). */
void pkt_build_plain(const char *device_id, const pkt_fields_t *f, uint8_t plain[16]);

/* CRC-16 as the CC1101 computes it: poly 0x8005, init 0xFFFF, MSB first, no reflection. */
uint16_t pkt_crc16(const uint8_t *data, uint32_t len);

/* Builds the on-air frame: ID, ciphertext and CRC-16 (big-endian). */
void pkt_build_frame(const char *device_id, const uint8_t cipher[16], uint8_t frame[PKT_AIR_LEN]);

/* Validates and parses a 16-byte decrypted downlink block against expected_ctr. */
bool pkt_parse_downlink(const uint8_t plain[16], uint32_t expected_ctr, pkt_downlink_t *out);

/* Derives the 8-bit WOR address and 16-bit tag from the 8-character device_id (FNV-1a). */
void pkt_wor_derive_id(const char *device_id, uint8_t *out_addr, uint16_t *out_tag);

/* Validates an 8-byte WOR beacon and extracts rx_in_ms (clamped to 200 ms). */
bool pkt_wor_match(const uint8_t pkt[8], uint8_t addr, uint16_t tag, uint8_t *out_rx_in_ms);

#endif /* PACKET_H */
