#include "ctr_log.h"

#include <stdint.h>

#include "em_device.h"
#include "em_msc.h"

#define CTR_PAGE_SIZE   FLASH_PAGE_SIZE
/* uintptr_t so the host tests can map the pages onto a RAM array (same width on the target). */
#define CTR_PAGE_A      ((uintptr_t)FLASH_BASE + FLASH_SIZE - 2u * CTR_PAGE_SIZE)
#define CTR_PAGE_B      ((uintptr_t)FLASH_BASE + FLASH_SIZE - 1u * CTR_PAGE_SIZE)
#define CTR_WORDS       (CTR_PAGE_SIZE / 4u)
#define CTR_EMPTY       0xFFFFFFFFu
#define CTR_BLOCK_MAX   0xFEFFFFu
#define CTR_RETRY_MAX   3u

/* Block confirmed in flash during this boot; counters of any other block are never sent. */
static uint32_t s_logged_block;

typedef struct {
  uint32_t best;
  bool     has_best;
  uint32_t next_free;   /* index after the last non-0xFFFFFFFFu word (0..CTR_WORDS) */
  bool     page_clean;  /* true only if every word in the page is 0xFFFFFFFFu */
} page_info_t;

/* Count of 0 bits in the 24-bit block (Berger code, matching CC1110 and SIREN). */
static uint8_t ctr_check(uint32_t block)
{
  uint8_t n = 24u;
  uint32_t v = block & 0x00FFFFFFu;

  while (v != 0u) {
    n--;
    v &= (v - 1u);
  }
  return n;
}

static uint32_t ctr_encode(uint32_t block)
{
  return ((uint32_t)ctr_check(block) << 24) | (block & 0x00FFFFFFu);
}

static bool ctr_decode(uint32_t word, uint32_t *block)
{
  const uint32_t v = word & 0x00FFFFFFu;
  const uint8_t chk = (uint8_t)(word >> 24);

  if (v == 0u || v > CTR_BLOCK_MAX || chk != ctr_check(v)) {
    return false;
  }
  *block = v;
  return true;
}

/* Scan all words in a page: never stop at an erased slot so worn slots or partial erases later
 * in the page are always seen. */
static void page_scan(uintptr_t base, page_info_t *info)
{
  const volatile uint32_t *w = (const volatile uint32_t *)base;

  info->best = 0u;
  info->has_best = false;
  info->next_free = 0u;
  info->page_clean = true;

  for (uint32_t i = 0u; i < CTR_WORDS; i++) {
    const uint32_t word = w[i];
    if (word == CTR_EMPTY) {
      continue;
    }
    info->page_clean = false;
    info->next_free = i + 1u;
    uint32_t block = 0u;
    if (ctr_decode(word, &block) && (!info->has_best || block > info->best)) {
      info->best = block;
      info->has_best = true;
    }
  }
}

static bool flash_write(uintptr_t addr, uint32_t value)
{
  return MSC_WriteWord((uint32_t *)addr, &value, sizeof(value)) == mscReturnOk &&
         *(const volatile uint32_t *)addr == value;   /* read back: a failed write never counts */
}

static bool flash_erase(uintptr_t addr)
{
  return MSC_ErasePage((uint32_t *)addr) == mscReturnOk;
}

/* Logs block in the page that holds the newest entry; when that page is full, writes the other
 * page first and only then erases the full one, so a power cut never loses the highest block. */
static bool log_block(uint32_t block)
{
  if (block == 0u || block > CTR_BLOCK_MAX) {
    return false;   /* counter exhausted: send nothing rather than reuse a value */
  }

  page_info_t a, b;
  page_scan(CTR_PAGE_A, &a);
  page_scan(CTR_PAGE_B, &b);

  const bool use_a = (a.best >= b.best);
  const uintptr_t cur_page = use_a ? CTR_PAGE_A : CTR_PAGE_B;
  const uintptr_t oth_page = use_a ? CTR_PAGE_B : CTR_PAGE_A;
  const page_info_t *cur_info = use_a ? &a : &b;
  const page_info_t *oth_info = use_a ? &b : &a;

  const uint32_t word = ctr_encode(block);
  uintptr_t page = cur_page;
  uint32_t slot = cur_info->next_free;
  bool switched = false;
  bool ok = false;

  MSC_Init();
  for (uint32_t tries = 0u; tries < CTR_RETRY_MAX; tries++) {
    if (slot >= CTR_WORDS) {
      if (switched) {
        break;
      }
      if (!oth_info->page_clean && !flash_erase(oth_page)) {
        break;
      }
      page = oth_page;
      slot = 0u;
      switched = true;
    }

    if (flash_write(page + 4u * slot, word)) {
      ok = switched ? flash_erase(cur_page) : true;
      break;
    }
    slot++;
  }
  MSC_Deinit();
  return ok;
}

bool ctr_log_init(uint32_t *counter)
{
  page_info_t a, b;
  page_scan(CTR_PAGE_A, &a);
  page_scan(CTR_PAGE_B, &b);
  const uint32_t max = (a.best > b.best) ? a.best : b.best;
  const uint32_t block = max + 1u;   /* block 0 is never used */

  *counter = block << 8;
  if (!log_block(block)) {
    return false;
  }
  s_logged_block = block;
  return true;
}

#ifdef HOST_TEST
/* Host tests only (tests/test_smoke_firmware.c): forget the logged block, as after a reboot. */
void ctr_log_test_reset(void)
{
  s_logged_block = 0u;
}
#endif

bool ctr_log_reserve(uint32_t counter)
{
  const uint32_t block = counter >> 8;

  if (block == s_logged_block && block != 0u) {
    return true;
  }
  /* New block (or a block whose logging failed before): log it first. Never go back: after the
   * 32-bit counter wrapped (block 0, then 1, ...) nothing is sent again. log_block also refuses
   * blocks above CTR_BLOCK_MAX. */
  if (block == 0u || block < s_logged_block || !log_block(block)) {
    return false;
  }
  s_logged_block = block;
  return true;
}
