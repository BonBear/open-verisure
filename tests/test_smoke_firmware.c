/**
 * @file test_smoke_firmware.c
 * @brief Host unit tests for the GW-SD3 smoke detector firmware (SMOKE_DETECTOR/firmware/src):
 *        packet layout and CRC-16, battery percentage, the main-loop policy (DC-DC bypass
 *        hysteresis, low-battery flag, RTCC deadlines), and the persistent counter log on an
 *        emulated flash (NOR write semantics, failed writes/erases, power cut between steps).
 *
 * Run through pytest (tests/test_smoke_firmware.py), or by hand:
 *   gcc -Wall -Wextra -Werror -fsanitize=address,undefined -DHOST_TEST -I tests/smoke_host \
 *       -I SMOKE_DETECTOR/firmware/src tests/test_smoke_firmware.c \
 *       SMOKE_DETECTOR/firmware/src/packet.c SMOKE_DETECTOR/firmware/src/battery.c \
 *       SMOKE_DETECTOR/firmware/src/ctr_log.c SMOKE_DETECTOR/firmware/src/policy.c \
 *       -o test_smoke && ./test_smoke
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "battery.h"
#include "ctr_log.h"
#include "em_device.h"
#include "em_msc.h"
#include "packet.h"
#include "policy.h"

static int g_failures = 0;
static int g_tests = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_failures++; \
        return; \
    } \
} while (0)

#define CHECK_EQ(a, b) do { \
    unsigned long _va = (unsigned long)(a); \
    unsigned long _vb = (unsigned long)(b); \
    if (_va != _vb) { \
        fprintf(stderr, "FAIL %s:%d: %s = 0x%lX, expected 0x%lX\n", \
                __FILE__, __LINE__, #a, _va, _vb); \
        g_failures++; \
        return; \
    } \
} while (0)

#define RUN(fn) do { g_tests++; fn(); } while (0)

/* ---------------------------------------------------------------- emulated flash (em_msc.h) */

#define PAGE_WORDS  (FLASH_PAGE_SIZE / 4u)

uint32_t g_host_flash[2u * PAGE_WORDS];
static int s_fail_write_at = -1;   /* fail the n-th MSC_WriteWord (0-based), -1 = never */
static bool s_fail_all_writes;      /* every write returns an error */
static int s_stuck_write_at = -1;   /* the n-th write reports OK but does not change the flash */
static bool s_stuck_all_writes;     /* every write reports OK without changing the flash */
static int s_fail_erase_at = -1;
static int s_writes, s_erases;
static int s_msc_open;

static uint32_t *page_a(void) { return &g_host_flash[0]; }
static uint32_t *page_b(void) { return &g_host_flash[PAGE_WORDS]; }

static void flash_reset(void)
{
  memset(g_host_flash, 0xFF, sizeof(g_host_flash));
  s_fail_write_at = s_fail_erase_at = s_stuck_write_at = -1;
  s_fail_all_writes = false;
  s_stuck_all_writes = false;
  s_writes = s_erases = s_msc_open = 0;
  ctr_log_test_reset();              /* each test starts like a fresh boot */
}

static bool in_flash(const uint32_t *p)
{
  return p >= g_host_flash && p < g_host_flash + 2u * PAGE_WORDS;
}

void MSC_Init(void) { s_msc_open++; }
void MSC_Deinit(void) { s_msc_open--; }

MSC_Status_TypeDef MSC_WriteWord(uint32_t *address, void const *data, uint32_t numBytes)
{
  if (!in_flash(address) || numBytes != 4u) {
    return mscReturnInvalidAddr;
  }
  const int n = s_writes++;
  if (s_fail_all_writes || n == s_fail_write_at) {
    return mscReturnTimeOut;
  }
  if (s_stuck_all_writes || n == s_stuck_write_at) {
    return mscReturnOk;              /* reports success, flash unchanged: readback must catch it */
  }
  uint32_t v;
  memcpy(&v, data, 4u);
  *address &= v;                     /* NOR: a write can only clear bits */
  return mscReturnOk;
}

MSC_Status_TypeDef MSC_ErasePage(uint32_t *startAddress)
{
  if (startAddress != page_a() && startAddress != page_b()) {
    return mscReturnInvalidAddr;
  }
  if (s_erases++ == s_fail_erase_at) {
    return mscReturnTimeOut;
  }
  memset(startAddress, 0xFF, FLASH_PAGE_SIZE);
  return mscReturnOk;
}

/* ---------------------------------------------------------------- packet.c */

static void test_crc16_check_value(void)
{
  /* poly 0x8005, init 0xFFFF, MSB first, no reflection/xorout = CRC-16/CMS: check 0xAEE7 */
  const uint8_t msg[] = "123456789";
  CHECK_EQ(pkt_crc16(msg, 9u), 0xAEE7u);
  CHECK_EQ(pkt_crc16(msg, 0u), 0xFFFFu);
}

static void test_plain_layout(void)
{
  const pkt_fields_t f = {
    .counter = 0x12345678u, .flags = PKT_FLAG_ALARM | PKT_FLAG_BOOT, .rst_cause = PKT_RST_WATCHDOG,
    .batt_pct = 57u, .batt_mv = 2843u, .diag0 = PKT_TYPE_SMOKE_STATUS,
    .diag1 = PKT_SMOKE_TEST | PKT_SMOKE_HEARTBEAT,
  };
  uint8_t p[16];
  pkt_build_plain("3EA8W6D6", &f, p);
  CHECK_EQ(p[0], 0x56u);
  CHECK_EQ(p[1], 0x78u);
  CHECK_EQ(p[2], 0x01u | 0x08u | PKT_FLAG_CTR32 | (2u << 6));
  CHECK_EQ(p[3], 57u);
  CHECK_EQ((p[4] << 8) | p[5], 2843u);
  CHECK(memcmp(&p[6], "3EA8", 4u) == 0);
  CHECK(p[10] == 'V' && p[11] == 'S');
  CHECK_EQ(p[12], 0x5Du);
  CHECK_EQ(p[13], 0x0Cu);
  CHECK_EQ(p[14], 0x34u);
  CHECK_EQ(p[15], 0x12u);
}

static void test_plain_humidity_and_tamper_flags(void)
{
  const pkt_fields_t f = {
    .counter = 0x00000102u,
    .flags = policy_uplink_flags(0u, LOW_BATT_MV - 1u, true),
    .rst_cause = PKT_RST_POWER_ON,
    .batt_pct = 10u,
    .batt_mv = LOW_BATT_MV - 1u,
    .diag0 = PKT_TYPE_SMOKE_HUMIDITY,
    .diag1 = 48u,
  };
  uint8_t p[16];
  pkt_build_plain("3EA8W6D6", &f, p);
  CHECK_EQ(p[2], PKT_FLAG_TAMPER | PKT_FLAG_LOW_BATT | PKT_FLAG_CTR32);
  CHECK_EQ(p[2] & 0x02u, 0u);  /* PKT_FLAG_SHOCK must remain 0 */
  CHECK_EQ(p[12], 0x5Fu);
  CHECK_EQ(p[13], 48u);

  const pkt_fields_t f0 = { .counter = 1u, .diag0 = PKT_TYPE_SMOKE_HUMIDITY, .diag1 = 0u };
  pkt_build_plain("3EA8W6D6", &f0, p);
  CHECK_EQ(p[12], 0x5Fu);
  CHECK_EQ(p[13], 0u);

  const pkt_fields_t f100 = { .counter = 2u, .diag0 = PKT_TYPE_SMOKE_HUMIDITY, .diag1 = 100u };
  pkt_build_plain("3EA8W6D6", &f100, p);
  CHECK_EQ(p[12], 0x5Fu);
  CHECK_EQ(p[13], 100u);
}

static void test_plain_climate(void)
{
  static const uint8_t vals[] = { 0u, 125u, 254u, 0xFFu };
  for (unsigned i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
    const pkt_fields_t f = {
      .counter = 10u + i,
      .flags = policy_uplink_flags(0u, 3000u, false),
      .diag0 = PKT_TYPE_SMOKE_CLIMATE,
      .diag1 = vals[i],
    };
    uint8_t p[16];
    pkt_build_plain("3EA8W6D6", &f, p);
    CHECK_EQ(p[12], 0x5Eu);
    CHECK_EQ(p[13], vals[i]);
  }
}

static void test_plain_masks_reserved_bits(void)
{
  /* flags above bit 4 and reset causes above 3 must not leak into CTR32 / the cause field */
  const pkt_fields_t f = { .counter = 1u, .flags = 0xFFu, .rst_cause = 0xFFu };
  uint8_t p[16];
  pkt_build_plain("AAAAAAAA", &f, p);
  CHECK_EQ(p[2], 0x1Fu | PKT_FLAG_CTR32 | 0xC0u);
  /* the door shock flag (bit 1) stays whatever the caller passes; smoke code never sets it */
}

static void test_frame(void)
{
  uint8_t cipher[16];
  uint8_t frame[PKT_AIR_LEN];
  for (unsigned i = 0; i < 16u; i++) {
    cipher[i] = (uint8_t)(0xA0u + i);
  }
  pkt_build_frame("3EA8W6D6", cipher, frame);
  CHECK(memcmp(frame, "3EA8W6D6", 8u) == 0);
  CHECK(memcmp(&frame[8], cipher, 16u) == 0);
  const uint16_t crc = pkt_crc16(frame, PKT_LEN);
  CHECK_EQ(frame[24], crc >> 8);
  CHECK_EQ(frame[25], crc & 0xFFu);
  /* a receiver running the CRC over the whole frame incl. the CRC gets 0 */
  CHECK_EQ(pkt_crc16(frame, PKT_AIR_LEN), 0u);
}

static void fill_dl_base(uint8_t plain[16], uint32_t ctr)
{
  memset(plain, 0, 16u);
  plain[0] = (uint8_t)'D';
  plain[1] = (uint8_t)'L';
  plain[2] = (uint8_t)(ctr >> 24);
  plain[3] = (uint8_t)(ctr >> 16);
  plain[4] = (uint8_t)(ctr >> 8);
  plain[5] = (uint8_t)ctr;
  plain[6] = 0u;
  plain[14] = (uint8_t)'V';
  plain[15] = (uint8_t)'S';
}

static void test_parse_downlink_valid(void)
{
  const uint32_t ctr = 0x01020304u;
  uint8_t p[16];
  pkt_downlink_t dl;

  /* Valid PLAY with fast_wake ON */
  fill_dl_base(p, ctr);
  p[7] = SMOKE_CMD_PLAY;
  p[8] = 5u;
  p[9] = 3u;
  p[10] = DL_SFLAG_FAST_WAKE_VALID | DL_SFLAG_FAST_WAKE_ON;
  p[11] = 10u;
  CHECK(pkt_parse_downlink(p, ctr, &dl));
  CHECK_EQ(dl.cmd, SMOKE_CMD_PLAY);
  CHECK_EQ(dl.sound_id, 5u);
  CHECK_EQ(dl.repeat_count, 3u);
  CHECK_EQ(dl.interval_s, 10u);
  CHECK(dl.fw_valid);
  CHECK(dl.fw_on);
  CHECK(!dl.lang_valid);
  CHECK_EQ(dl.lang, SMOKE_DEFAULT_LANG);

  /* PLAY with explicit languages 0 (English) and 15 (Chinese) */
  fill_dl_base(p, ctr);
  p[7] = SMOKE_CMD_PLAY;
  p[8] = 2u;
  p[12] = DL_SMOKE_LANG_VALID | 0u;
  CHECK(pkt_parse_downlink(p, ctr, &dl));
  CHECK(dl.lang_valid);
  CHECK_EQ(dl.lang, 0u);

  p[12] = DL_SMOKE_LANG_VALID | 15u;
  CHECK(pkt_parse_downlink(p, ctr, &dl));
  CHECK(dl.lang_valid);
  CHECK_EQ(dl.lang, 15u);

  /* Invalid upper bits in plain[12] fall back to SMOKE_DEFAULT_LANG (1, NOT 0) */
  static const uint8_t bad_lang[] = { 0x00u, 0x90u, 0xFFu, 0x10u };
  for (unsigned i = 0; i < sizeof(bad_lang) / sizeof(bad_lang[0]); i++) {
    p[12] = bad_lang[i];
    CHECK(pkt_parse_downlink(p, ctr, &dl));
    CHECK(!dl.lang_valid);
    CHECK_EQ(dl.lang, SMOKE_DEFAULT_LANG);
  }

  /* Valid STOP with plain[6] == 1 and fast_wake OFF */
  fill_dl_base(p, ctr);
  p[6] = 1u;
  p[7] = SMOKE_CMD_STOP;
  p[10] = DL_SFLAG_FAST_WAKE_VALID;
  CHECK(pkt_parse_downlink(p, ctr, &dl));
  CHECK_EQ(dl.cmd, SMOKE_CMD_STOP);
  CHECK(dl.fw_valid);
  CHECK(!dl.fw_on);

  /* Valid NONE with fast_wake invalid */
  fill_dl_base(p, ctr);
  p[7] = SMOKE_CMD_NONE;
  p[10] = DL_SFLAG_FAST_WAKE_ON;
  CHECK(pkt_parse_downlink(p, ctr, &dl));
  CHECK_EQ(dl.cmd, SMOKE_CMD_NONE);
  CHECK(!dl.fw_valid);
  CHECK(dl.fw_on);
}

static void test_parse_downlink_invalid_and_clamping(void)
{
  const uint32_t ctr = 0x11223344u;
  uint8_t p[16];
  pkt_downlink_t dl;

  /* Bad magic */
  fill_dl_base(p, ctr);
  p[0] = (uint8_t)'X';
  CHECK(!pkt_parse_downlink(p, ctr, &dl));
  fill_dl_base(p, ctr);
  p[15] = (uint8_t)'X';
  CHECK(!pkt_parse_downlink(p, ctr, &dl));

  /* Wrong counter */
  fill_dl_base(p, ctr);
  CHECK(!pkt_parse_downlink(p, ctr + 1u, &dl));

  /* plain[6] > 1 */
  fill_dl_base(p, ctr);
  p[6] = 2u;
  CHECK(!pkt_parse_downlink(p, ctr, &dl));

  /* Invalid sound_id (0 and 15) */
  fill_dl_base(p, ctr);
  p[7] = SMOKE_CMD_PLAY;
  p[8] = 0u;
  CHECK(!pkt_parse_downlink(p, ctr, &dl));
  p[8] = 15u;
  CHECK(!pkt_parse_downlink(p, ctr, &dl));

  /* Clamping low (0 -> repeat 1, interval 2) and boundary sound_id = 1 */
  fill_dl_base(p, ctr);
  p[7] = SMOKE_CMD_PLAY;
  p[8] = 1u;
  p[9] = 0u;
  p[11] = 0u;
  CHECK(pkt_parse_downlink(p, ctr, &dl));
  CHECK_EQ(dl.sound_id, 1u);
  CHECK_EQ(dl.repeat_count, 1u);
  CHECK_EQ(dl.interval_s, 2u);

  /* Clamping high (>60 -> 60) and boundary sound_id = 14 */
  p[8] = 14u;
  p[9] = 250u;
  p[11] = 120u;
  CHECK(pkt_parse_downlink(p, ctr, &dl));
  CHECK_EQ(dl.sound_id, 14u);
  CHECK_EQ(dl.repeat_count, 60u);
  CHECK_EQ(dl.interval_s, 60u);
}

static void test_parse_downlink_unknown_cmd_and_null(void)
{
  const uint32_t ctr = 0x55AA1234u;
  uint8_t p[16];
  pkt_downlink_t dl;

  /* Unknown command degrades safely to SMOKE_CMD_NONE while keeping fast_wake flags */
  fill_dl_base(p, ctr);
  p[7] = 0x7Fu;
  p[10] = DL_SFLAG_FAST_WAKE_VALID | DL_SFLAG_FAST_WAKE_ON;
  CHECK(pkt_parse_downlink(p, ctr, &dl));
  CHECK_EQ(dl.cmd, SMOKE_CMD_NONE);
  CHECK(dl.fw_valid);
  CHECK(dl.fw_on);

  /* NULL pointers rejected without dereference */
  CHECK(!pkt_parse_downlink(NULL, ctr, &dl));
  CHECK(!pkt_parse_downlink(p, ctr, NULL));
  CHECK(!pkt_wor_match(NULL, 0x42u, 0x1234u, NULL));
}

static void test_wor_derive_sweep(void)
{
  static const char *const ids[] = {
    "3EA8W6D6", "3EB7KFZQ", "3EA8VKXK", "00000000", "FFFFFFFF", "AAAAAAAA", "2S5F554X"
  };
  for (unsigned i = 0u; i < sizeof(ids) / sizeof(ids[0]); i++) {
    uint8_t addr1 = 0u, addr2 = 0u;
    uint16_t tag1 = 0u, tag2 = 0u;
    pkt_wor_derive_id(ids[i], &addr1, &tag1);
    pkt_wor_derive_id(ids[i], &addr2, &tag2);
    CHECK(addr1 != 0u && addr1 != 0xFFu);
    CHECK_EQ(addr1, addr2);
    CHECK_EQ(tag1, tag2);
  }
}

static void build_wor_pkt(uint8_t pkt[8], uint8_t addr, uint16_t tag, uint8_t rx_in_ms)
{
  pkt[0] = addr;
  pkt[1] = (uint8_t)'W';
  pkt[2] = (uint8_t)'O';
  pkt[3] = (uint8_t)(tag >> 8);
  pkt[4] = (uint8_t)tag;
  pkt[5] = rx_in_ms;
  const uint16_t crc = pkt_crc16(pkt, 6u);
  pkt[6] = (uint8_t)(crc >> 8);
  pkt[7] = (uint8_t)crc;
}

static void test_wor_derive_and_match(void)
{
  uint8_t addr = 0u;
  uint16_t tag = 0u;
  pkt_wor_derive_id("3EA8W6D6", &addr, &tag);
  CHECK(addr != 0u && addr != 0xFFu);

  uint8_t pkt[8];
  uint8_t rx_in_ms = 0u;
  build_wor_pkt(pkt, addr, tag, 75u);
  CHECK(pkt_wor_match(pkt, addr, tag, &rx_in_ms));
  CHECK_EQ(rx_in_ms, 75u);

  /* rx_in_ms > 200 clamped to 200 */
  build_wor_pkt(pkt, addr, tag, 250u);
  CHECK(pkt_wor_match(pkt, addr, tag, &rx_in_ms));
  CHECK_EQ(rx_in_ms, 200u);

  /* Bad CRC */
  pkt[7] ^= 0x01u;
  CHECK(!pkt_wor_match(pkt, addr, tag, &rx_in_ms));

  /* Wrong addr / tag / magic */
  build_wor_pkt(pkt, (uint8_t)(addr ^ 0x01u), tag, 50u);
  CHECK(!pkt_wor_match(pkt, addr, tag, &rx_in_ms));
  build_wor_pkt(pkt, addr, (uint16_t)(tag ^ 0x01u), 50u);
  CHECK(!pkt_wor_match(pkt, addr, tag, &rx_in_ms));
  build_wor_pkt(pkt, addr, tag, 50u);
  pkt[1] = (uint8_t)'X';
  const uint16_t crc = pkt_crc16(pkt, 6u);
  pkt[6] = (uint8_t)(crc >> 8);
  pkt[7] = (uint8_t)crc;
  CHECK(!pkt_wor_match(pkt, addr, tag, &rx_in_ms));
}

/* ---------------------------------------------------------------- battery.c */

static void test_battery_pct(void)
{
  CHECK_EQ(battery_pct(3300u), 100u);
  CHECK_EQ(battery_pct(3000u), 100u);
  CHECK_EQ(battery_pct(2999u), 99u);
  CHECK_EQ(battery_pct(2825u), 50u);
  CHECK_EQ(battery_pct(BATT_EMPTY_MV + 1u), 0u);
  CHECK_EQ(battery_pct(BATT_EMPTY_MV), 0u);
  CHECK_EQ(battery_pct(2000u), 0u);
  CHECK_EQ(battery_pct(0u), 0u);
  for (uint32_t mv = 2000u; mv < 3100u; mv++) {          /* monotonic, never above 100 */
    CHECK(battery_pct((uint16_t)mv) <= 100u);
    CHECK(battery_pct((uint16_t)mv) <= battery_pct((uint16_t)(mv + 1u)));
  }
}

/* ---------------------------------------------------------------- policy.c */

static void test_policy_dcdc_enter_bypass(void)
{
  dcdc_state_t st = {0};
  CHECK_EQ(policy_dcdc(&st, true, 0u), DCDC_KEEP);              /* no reading */
  CHECK_EQ(policy_dcdc(&st, true, DCDC_BYPASS_MV), DCDC_KEEP);  /* boundary: not below */
  CHECK(!st.bypass);
  CHECK_EQ(policy_dcdc(&st, true, DCDC_BYPASS_MV - 1u), DCDC_TO_BYPASS);
  CHECK(st.bypass);
  CHECK_EQ(policy_dcdc(&st, true, 2000u), DCDC_KEEP);           /* already in bypass */
}

static void test_policy_dcdc_init_refused(void)
{
  dcdc_state_t st = {0};
  CHECK_EQ(policy_dcdc(&st, false, 2000u), DCDC_KEEP);          /* bypass for good: never switch */
  CHECK(!st.bypass);
}

static void test_policy_dcdc_return_hysteresis(void)
{
  dcdc_state_t st = {0};
  CHECK_EQ(policy_dcdc(&st, true, 2400u), DCDC_TO_BYPASS);
  for (uint32_t i = 1u; i < DCDC_RETURN_READS; i++) {
    CHECK_EQ(policy_dcdc(&st, true, DCDC_RETURN_MV), DCDC_KEEP);  /* boundary counts as good */
  }
  CHECK_EQ(st.good_reads, DCDC_RETURN_READS - 1u);
  CHECK_EQ(policy_dcdc(&st, true, DCDC_RETURN_MV - 1u), DCDC_KEEP); /* one weak read restarts */
  CHECK_EQ(st.good_reads, 0u);
  for (uint32_t i = 1u; i < DCDC_RETURN_READS; i++) {
    CHECK_EQ(policy_dcdc(&st, true, 3000u), DCDC_KEEP);
  }
  CHECK_EQ(policy_dcdc(&st, true, 0u), DCDC_KEEP);              /* no reading: no count, no reset */
  CHECK_EQ(st.good_reads, DCDC_RETURN_READS - 1u);
  CHECK_EQ(policy_dcdc(&st, true, 3000u), DCDC_TO_REGULATION);
  CHECK(!st.bypass);
  CHECK_EQ(st.good_reads, 0u);
}

static void test_policy_batt_flags(void)
{
  CHECK_EQ(policy_batt_flags(0u, 0u), 0u);                      /* no reading yet */
  CHECK_EQ(policy_batt_flags(0u, LOW_BATT_MV), 0u);
  CHECK_EQ(policy_batt_flags(0u, LOW_BATT_MV - 1u), PKT_FLAG_LOW_BATT);
  CHECK_EQ(policy_batt_flags(PKT_FLAG_BOOT, 2000u), PKT_FLAG_BOOT | PKT_FLAG_LOW_BATT);
  CHECK(LOW_BATT_MV > BATT_EMPTY_MV);                           /* warn before the reset level */
}

static void test_policy_deadlines(void)
{
  CHECK(policy_due(100u, 100u));
  CHECK(!policy_due(99u, 100u));
  CHECK(policy_due(5u, 0xFFFFFFF0u));                           /* counter wrapped past it */
  CHECK(!policy_due(0xFFFFFFF0u, 5u));                          /* still ahead across the wrap */
  CHECK_EQ(policy_next_deadline(100u, 100u, 10u), 110u);
  CHECK_EQ(policy_next_deadline(125u, 100u, 10u), 135u);        /* fell behind: no catch-up burst */
  CHECK_EQ(policy_next_deadline(0xFFFFFFFEu, 0xFFFFFFFAu, 10u), 4u);
  CHECK_EQ(policy_earlier(10u, 20u), 10u);
  CHECK_EQ(policy_earlier(20u, 10u), 10u);
  CHECK_EQ(policy_earlier(0xFFFFFFF0u, 5u), 0xFFFFFFF0u);       /* across the wrap */
}

static void test_policy_wor_jitter_and_backoff(void)
{
  wor_policy_t w = {0};

  /* Off-harmonic sniff period in 935..966 ms with non-constant PRNG sequence */
  uint32_t first = policy_wor_next_ms(&w);
  bool saw_diff = false;
  CHECK(first >= 935u && first <= 966u);
  for (uint32_t i = 0u; i < 64u; i++) {
    const uint32_t ms = policy_wor_next_ms(&w);
    CHECK(ms >= 935u && ms <= 966u);
    if (ms != first) {
      saw_diff = true;
    }
  }
  CHECK(saw_diff);

  /* Empty wake backoff escalation: 5 -> 10 -> 20 -> 40 -> 300 */
  policy_wor_reset(&w);
  CHECK_EQ(policy_wor_on_result(&w, false, 10u), 5u);
  CHECK_EQ(policy_wor_on_result(&w, false, 15u), 10u);
  CHECK_EQ(policy_wor_on_result(&w, false, 25u), 20u);
  CHECK_EQ(policy_wor_on_result(&w, false, 45u), 40u);
  CHECK_EQ(policy_wor_on_result(&w, false, 85u), 300u);
  CHECK_EQ(w.empty_streak, 0u);

  /* Build up streak then test calm reset after WOR_CALM_S */
  CHECK_EQ(policy_wor_on_result(&w, false, 400u), 5u);
  CHECK_EQ(policy_wor_on_result(&w, false, 405u), 10u);
  CHECK_EQ(policy_wor_on_result(&w, false, 405u + WOR_CALM_S), 5u);

  /* got_action cooldown and calm reset */
  CHECK_EQ(policy_wor_on_result(&w, false, 405u + WOR_CALM_S + 5u), 10u);
  CHECK_EQ(policy_wor_on_result(&w, true, 405u + WOR_CALM_S + 10u), WOR_COOLDOWN_CMD_S);
  CHECK_EQ(policy_wor_on_result(&w, true, 405u + (2u * WOR_CALM_S) + 10u), WOR_COOLDOWN_CMD_S);
  CHECK_EQ(w.empty_streak, 0u);

  /* Wrap-safe calm reset across 0xFFFFFFFF -> 0 */
  policy_wor_reset(&w);
  CHECK_EQ(policy_wor_on_result(&w, false, 0xFFFFFFF0u), 5u);
  CHECK_EQ(policy_wor_on_result(&w, false, 0xFFFFFFF5u), 10u);
  CHECK_EQ(policy_wor_on_result(&w, false, (uint32_t)(0xFFFFFFF5u + WOR_CALM_S)), 5u);
}

static void test_policy_uplink_flags(void)
{
  CHECK_EQ(policy_uplink_flags(0u, 3000u, false), 0u);
  CHECK_EQ(policy_uplink_flags(0u, 3000u, true), PKT_FLAG_TAMPER);
  CHECK_EQ(policy_uplink_flags(PKT_FLAG_BOOT, LOW_BATT_MV - 1u, true),
           PKT_FLAG_BOOT | PKT_FLAG_LOW_BATT | PKT_FLAG_TAMPER);
  CHECK_EQ(policy_uplink_flags(0u, 0u, true), PKT_FLAG_TAMPER);
}

static void test_policy_tamper_backoff_and_calm(void)
{
  policy_tamper_state_t st;
  policy_tamper_init(&st);

  /* First send allowed immediately; sets gap to TAMPER_MIN_GAP_S (2 s). */
  uint32_t t = 100u;
  CHECK(policy_tamper_can_send(&st, t));
  policy_tamper_on_send(&st, t);

  /* Exponential backoff: 2 -> 4 -> 8 -> 16 -> 32 -> 64 -> 128 -> 256 -> 300 -> 300 */
  static const uint32_t gaps[] = { 2u, 4u, 8u, 16u, 32u, 64u, 128u, 256u, 300u, 300u };
  for (unsigned i = 0; i < sizeof(gaps) / sizeof(gaps[0]); i++) {
    const uint32_t g = gaps[i];
    CHECK(!policy_tamper_can_send(&st, t + g - 1u));
    CHECK(policy_tamper_can_send(&st, t + g));  /* pending transition fires when cooldown elapses */
    t += g;
    policy_tamper_on_send(&st, t);
  }

  /* Calm reset at TAMPER_CALM_S (600 s): allowed and resets next gap to TAMPER_MIN_GAP_S (2 s). */
  CHECK(!policy_tamper_can_send(&st, t + 299u));
  CHECK(policy_tamper_can_send(&st, t + TAMPER_CALM_S));
  t += TAMPER_CALM_S;
  policy_tamper_on_send(&st, t);
  CHECK(!policy_tamper_can_send(&st, t + 1u));
  CHECK(policy_tamper_can_send(&st, t + 2u));

  /* Wrap-safe uint32_t timestamps across 0xFFFFFFFF -> 0 */
  policy_tamper_init(&st);
  policy_tamper_on_send(&st, 0xFFFFFFFEu);
  CHECK(!policy_tamper_can_send(&st, 0xFFFFFFFFu));
  CHECK(policy_tamper_can_send(&st, 0u));
}

static void test_policy_ce82_rh_conversion(void)
{
  /* Bench vectors */
  CHECK_EQ(policy_ce82_rh_x10(1268u), 262u);
  CHECK_EQ(policy_ce82_rh_pct(262u), 26u);
  CHECK_EQ(policy_ce82_rh_x10(2343u), 590u);
  CHECK_EQ(policy_ce82_rh_pct(590u), 59u);
  CHECK_EQ(policy_ce82_rh_x10(2126u), 524u);
  CHECK_EQ(policy_ce82_rh_pct(524u), 52u);
  CHECK_EQ(policy_ce82_rh_x10(1966u), 475u);
  CHECK_EQ(policy_ce82_rh_pct(475u), 48u);

  /* Lower clamp */
  CHECK_EQ(policy_ce82_rh_x10(0u), 0u);
  CHECK_EQ(policy_ce82_rh_pct(0u), 0u);
  CHECK_EQ(policy_ce82_rh_x10(409u), 0u);
  CHECK_EQ(policy_ce82_rh_x10(410u), 0u);
  CHECK_EQ(policy_ce82_rh_x10(411u), 0u);
  CHECK_EQ(policy_ce82_rh_pct(0u), 0u);
  CHECK_EQ(policy_ce82_rh_x10(412u), 1u);
  CHECK_EQ(policy_ce82_rh_pct(1u), 0u);

  /* Upper clamp */
  CHECK_EQ(policy_ce82_rh_x10(3685u), 1000u);
  CHECK_EQ(policy_ce82_rh_pct(1000u), 100u);
  CHECK_EQ(policy_ce82_rh_x10(3686u), 1000u);
  CHECK_EQ(policy_ce82_rh_x10(4095u), 1000u);
  CHECK_EQ(policy_ce82_rh_pct(1000u), 100u);

  /* Rounding */
  CHECK_EQ(policy_ce82_rh_pct(264u), 26u);
  CHECK_EQ(policy_ce82_rh_pct(265u), 27u);
  CHECK_EQ(policy_ce82_rh_pct(995u), 100u);

  /* Invalid */
  CHECK_EQ(policy_ce82_rh_x10(4096u), 0xFFFFu);
  CHECK_EQ(policy_ce82_rh_x10(0xFFFFu), 0xFFFFu);
  CHECK_EQ(policy_ce82_rh_pct(1001u), 0xFFu);
  CHECK_EQ(policy_ce82_rh_pct(0xFFFFu), 0xFFu);
}

static void test_policy_efr32_temp(void)
{
  /* Bench vector */
  CHECK(policy_efr32_temp_x10(2245u, 26u, 2225u) == 227);

  /* Identity */
  CHECK(policy_efr32_temp_x10(2225u, 26u, 2225u) == 260);
  CHECK(policy_efr32_temp_x10(1500u, 0u, 1500u) == 0);

  /* Warmer (code < cal_adc) and colder including sub-zero (code > cal_adc) */
  CHECK(policy_efr32_temp_x10(2205u, 26u, 2225u) == 293);
  CHECK(policy_efr32_temp_x10(2425u, 26u, 2225u) == -73);

  /* Rounding symmetry around diff = +/-3 */
  CHECK(policy_efr32_temp_x10(2222u, 26u, 2225u) == 265);
  CHECK(policy_efr32_temp_x10(2228u, 26u, 2225u) == 255);

  /* Extremes within 12-bit range */
  CHECK(policy_efr32_temp_x10(0u, 26u, 2225u) != TEMP_X10_INVALID);
  CHECK(policy_efr32_temp_x10(0u, 26u, 2225u) > 260);
  CHECK(policy_efr32_temp_x10(4095u, 26u, 2225u) != TEMP_X10_INVALID);
  CHECK(policy_efr32_temp_x10(4095u, 26u, 2225u) < 0);

  /* Invalid inputs */
  CHECK(policy_efr32_temp_x10(4096u, 26u, 2225u) == TEMP_X10_INVALID);
  CHECK(policy_efr32_temp_x10(0xFFFFu, 26u, 2225u) == TEMP_X10_INVALID);
  CHECK(policy_efr32_temp_x10(2225u, 0xFFu, 2225u) == TEMP_X10_INVALID);
  CHECK(policy_efr32_temp_x10(2225u, 26u, 0u) == TEMP_X10_INVALID);
  CHECK(policy_efr32_temp_x10(2225u, 26u, 4095u) == TEMP_X10_INVALID);
}

static void test_policy_smoke_temp_raw(void)
{
  CHECK_EQ(policy_smoke_temp_raw(TEMP_X10_INVALID), 0xFFu);

  /* Lower and upper clamps */
  CHECK_EQ(policy_smoke_temp_raw(-500), 0u);
  CHECK_EQ(policy_smoke_temp_raw(-401), 0u);
  CHECK_EQ(policy_smoke_temp_raw(-400), 0u);
  CHECK_EQ(policy_smoke_temp_raw(870), 254u);
  CHECK_EQ(policy_smoke_temp_raw(871), 254u);
  CHECK_EQ(policy_smoke_temp_raw(1000), 254u);

  /* Rounding boundaries */
  CHECK_EQ(policy_smoke_temp_raw(-398), 0u);
  CHECK_EQ(policy_smoke_temp_raw(-397), 1u);
  CHECK_EQ(policy_smoke_temp_raw(-53), 69u);
  CHECK_EQ(policy_smoke_temp_raw(-52), 70u);
  CHECK_EQ(policy_smoke_temp_raw(-3), 79u);
  CHECK_EQ(policy_smoke_temp_raw(-2), 80u);
  CHECK_EQ(policy_smoke_temp_raw(0), 80u);
  CHECK_EQ(policy_smoke_temp_raw(227), 125u);
  CHECK_EQ(policy_smoke_temp_raw(228), 126u);
  CHECK_EQ(policy_smoke_temp_raw(867), 253u);
  CHECK_EQ(policy_smoke_temp_raw(868), 254u);
}

/* ---------------------------------------------------------------- ctr_log.c */

static uint32_t expected_ctr_word(uint32_t block)
{
  uint8_t zeros = 24u;
  uint32_t v = block & 0x00FFFFFFu;

  while (v != 0u) {
    zeros--;
    v &= (v - 1u);
  }
  return ((uint32_t)zeros << 24) | (block & 0x00FFFFFFu);
}

static void test_ctr_first_boot(void)
{
  uint32_t ctr = 0;
  flash_reset();
  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, 1u << 8);                 /* block 0 is never used */
  CHECK_EQ(page_a()[0], expected_ctr_word(1u));
  CHECK_EQ(s_msc_open, 0);
  /* counters inside the logged block need no flash write */
  const int w = s_writes;
  CHECK(ctr_log_reserve(ctr));
  CHECK(ctr_log_reserve(ctr + 255u));
  CHECK_EQ(s_writes, w);
}

static void test_ctr_reboot_continues(void)
{
  uint32_t ctr = 0;
  flash_reset();
  CHECK(ctr_log_init(&ctr));
  CHECK(ctr_log_reserve(ctr + 256u));     /* next block gets logged */
  CHECK_EQ(page_a()[1], expected_ctr_word(2u));
  CHECK(ctr_log_init(&ctr));              /* "reboot": never reuse a sent block */
  CHECK_EQ(ctr, 3u << 8);
  CHECK_EQ(page_a()[2], expected_ctr_word(3u));
}

static void test_ctr_never_backwards(void)
{
  uint32_t ctr = 0;
  flash_reset();
  CHECK(ctr_log_init(&ctr));
  CHECK(ctr_log_reserve(ctr + 512u));     /* block 3 */
  CHECK(!ctr_log_reserve(ctr));           /* block 1 again: refused */
  CHECK(!ctr_log_reserve(0x000000FFu));   /* block 0 (32-bit wrap): refused */
}

static void test_ctr_page_rollover(void)
{
  uint32_t ctr = 0;
  flash_reset();
  for (uint32_t i = 0; i < PAGE_WORDS; i++) {
    page_a()[i] = expected_ctr_word(i + 1u);   /* page A full, newest block = PAGE_WORDS */
  }
  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, (PAGE_WORDS + 1u) << 8);
  CHECK_EQ(page_b()[0], expected_ctr_word(PAGE_WORDS + 1u)); /* written to the other page first */
  CHECK_EQ(page_a()[0], 0xFFFFFFFFu);                        /* then the full page is erased */
  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, (PAGE_WORDS + 2u) << 8);
  CHECK_EQ(page_b()[1], expected_ctr_word(PAGE_WORDS + 2u));
}

static void test_ctr_power_cut_during_rollover(void)
{
  uint32_t ctr = 0;
  flash_reset();
  for (uint32_t i = 0; i < PAGE_WORDS; i++) {
    page_a()[i] = expected_ctr_word(i + 1u);
  }
  s_fail_erase_at = 0;                    /* B written, erase of A "lost" (power cut) */
  CHECK(!ctr_log_init(&ctr));
  CHECK_EQ(page_b()[0], expected_ctr_word(PAGE_WORDS + 1u));
  s_fail_erase_at = -1;
  CHECK(ctr_log_init(&ctr));              /* both pages hold data: highest block wins */
  CHECK_EQ(ctr, (PAGE_WORDS + 2u) << 8);
}

static void test_ctr_failed_write(void)
{
  uint32_t ctr = 0;
  flash_reset();
  s_fail_all_writes = true;
  CHECK(!ctr_log_init(&ctr));             /* never send a counter that is not logged */
  CHECK_EQ(ctr, 1u << 8);
  CHECK(!ctr_log_reserve(ctr));           /* still failing: still refused */
  CHECK_EQ(page_a()[0], 0xFFFFFFFFu);
  s_fail_all_writes = false;
  CHECK(ctr_log_reserve(ctr));            /* flash works again: the block is logged first */
  CHECK_EQ(page_a()[0], expected_ctr_word(1u));
}

static void test_ctr_write_not_sticking(void)
{
  uint32_t ctr = 0;
  flash_reset();
  s_stuck_all_writes = true;              /* MSC says OK, the word stays erased */
  CHECK(!ctr_log_init(&ctr));             /* the readback refuses every retry */
  CHECK_EQ(page_a()[0], 0xFFFFFFFFu);
  CHECK_EQ(page_a()[1], 0xFFFFFFFFu);
  CHECK_EQ(page_a()[2], 0xFFFFFFFFu);
}

static void test_ctr_rollover_onto_stale_page(void)
{
  /* State after a power cut during rollover that later filled the new page too: both pages are
   * full. The stale page must be erased before the new block is written into it (NOR: writing
   * over old data only clears bits, and the readback would fail). */
  uint32_t ctr = 0;
  flash_reset();
  for (uint32_t i = 0; i < PAGE_WORDS; i++) {
    page_a()[i] = expected_ctr_word(i + 1u);
    page_b()[i] = expected_ctr_word(PAGE_WORDS + i + 1u);
  }
  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, (2u * PAGE_WORDS + 1u) << 8);
  CHECK_EQ(page_a()[0], expected_ctr_word(2u * PAGE_WORDS + 1u));
  CHECK_EQ(page_a()[1], 0xFFFFFFFFu);
  CHECK_EQ(page_b()[0], 0xFFFFFFFFu);
}

static void test_ctr_corrupt_word_ignored(void)
{
  uint32_t ctr = 0;
  flash_reset();
  page_a()[0] = expected_ctr_word(5u);
  page_a()[1] = 0x12345678u;              /* invalid Berger check byte: ignored */
  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, 6u << 8);
  CHECK_EQ(page_a()[2], expected_ctr_word(6u));
}

static void test_ctr_torn_write_rejected(void)
{
  uint32_t ctr = 0;
  flash_reset();
  page_a()[0] = expected_ctr_word(5u);
  page_a()[1] = 0x00FFFFFFu;              /* torn write above CTR_BLOCK_MAX (check byte 0 matches) */
  page_a()[2] = 0x18000010u;              /* wrong Berger check byte (24 for block 16, expected 23) */
  page_a()[3] = 0x18000000u;              /* block 0 with valid Berger check: still forbidden */
  page_a()[4] = expected_ctr_word(7u);    /* valid entry after torn words */
  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, 8u << 8);
  CHECK_EQ(page_a()[5], expected_ctr_word(8u));

  /* A page containing only a torn write still boots cleanly at block 1. */
  flash_reset();
  page_a()[0] = 0x00FFFFFFu;
  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, 1u << 8);
  CHECK_EQ(page_a()[1], expected_ctr_word(1u));
}

static void test_ctr_partially_erased_page_erased(void)
{
  uint32_t ctr = 0;
  flash_reset();
  for (uint32_t i = 0; i < PAGE_WORDS; i++) {
    page_a()[i] = expected_ctr_word(i + 1u);
  }
  /* Simulate interrupted erase on page B: w[0] is erased, stale data remains later in page. */
  page_b()[10] = expected_ctr_word(1u);
  page_b()[20] = 0x12345678u;

  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, (PAGE_WORDS + 1u) << 8);
  CHECK_EQ(s_erases, 2);                  /* B erased before writing, then A erased */
  CHECK_EQ(page_b()[0], expected_ctr_word(PAGE_WORDS + 1u));
  CHECK_EQ(page_b()[10], 0xFFFFFFFFu);
  CHECK_EQ(page_b()[20], 0xFFFFFFFFu);
  CHECK_EQ(page_a()[0], 0xFFFFFFFFu);
}

static void test_ctr_stuck_slot_skipped_and_retried(void)
{
  uint32_t ctr = 0;
  flash_reset();
  s_stuck_write_at = 0;                   /* slot 0 fails to stick; retry succeeds in slot 1 */
  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, 1u << 8);
  CHECK_EQ(page_a()[0], 0xFFFFFFFFu);
  CHECK_EQ(page_a()[1], expected_ctr_word(1u));

  /* Reboot: full-page scan must not stop at page_a()[0] == 0xFFFFFFFFu. */
  ctr_log_test_reset();
  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, 2u << 8);
  CHECK_EQ(page_a()[2], expected_ctr_word(2u));

  /* Stuck last slot in page A must ping-pong onto page B and then erase page A. */
  flash_reset();
  for (uint32_t i = 0; i < PAGE_WORDS - 1u; i++) {
    page_a()[i] = expected_ctr_word(i + 1u);
  }
  s_stuck_write_at = 0;
  CHECK(ctr_log_init(&ctr));
  CHECK_EQ(ctr, PAGE_WORDS << 8);
  CHECK_EQ(page_b()[0], expected_ctr_word(PAGE_WORDS));
  CHECK_EQ(page_a()[0], 0xFFFFFFFFu);
}

static void test_ctr_exhausted(void)
{
  uint32_t ctr = 0;
  flash_reset();
  page_a()[0] = expected_ctr_word(0x00FEFFFFu); /* last valid block used: nothing may be sent */
  CHECK(!ctr_log_init(&ctr));
  CHECK_EQ(page_a()[1], 0xFFFFFFFFu);
}

int main(void)
{
  RUN(test_crc16_check_value);
  RUN(test_plain_layout);
  RUN(test_plain_humidity_and_tamper_flags);
  RUN(test_plain_climate);
  RUN(test_plain_masks_reserved_bits);
  RUN(test_frame);
  RUN(test_parse_downlink_valid);
  RUN(test_parse_downlink_invalid_and_clamping);
  RUN(test_parse_downlink_unknown_cmd_and_null);
  RUN(test_wor_derive_and_match);
  RUN(test_wor_derive_sweep);
  RUN(test_battery_pct);
  RUN(test_policy_dcdc_enter_bypass);
  RUN(test_policy_dcdc_init_refused);
  RUN(test_policy_dcdc_return_hysteresis);
  RUN(test_policy_batt_flags);
  RUN(test_policy_deadlines);
  RUN(test_policy_wor_jitter_and_backoff);
  RUN(test_policy_uplink_flags);
  RUN(test_policy_tamper_backoff_and_calm);
  RUN(test_policy_ce82_rh_conversion);
  RUN(test_policy_efr32_temp);
  RUN(test_policy_smoke_temp_raw);
  RUN(test_ctr_first_boot);
  RUN(test_ctr_reboot_continues);
  RUN(test_ctr_never_backwards);
  RUN(test_ctr_page_rollover);
  RUN(test_ctr_power_cut_during_rollover);
  RUN(test_ctr_failed_write);
  RUN(test_ctr_write_not_sticking);
  RUN(test_ctr_rollover_onto_stale_page);
  RUN(test_ctr_corrupt_word_ignored);
  RUN(test_ctr_torn_write_rejected);
  RUN(test_ctr_partially_erased_page_erased);
  RUN(test_ctr_stuck_slot_skipped_and_retried);
  RUN(test_ctr_exhausted);
  printf("%d tests, %d failures\n", g_tests, g_failures);
  return g_failures ? 1 : 0;
}
