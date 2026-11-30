#include "policy.h"

#include <stddef.h>

#include "packet.h"

dcdc_action_t policy_dcdc(dcdc_state_t *st, bool dcdc_ok, uint16_t mv)
{
  if (!dcdc_ok || mv == 0u) {
    return DCDC_KEEP;
  }
  if (!st->bypass) {
    if (mv < DCDC_BYPASS_MV) {
      st->bypass = true;
      st->good_reads = 0u;
      return DCDC_TO_BYPASS;
    }
    return DCDC_KEEP;
  }
  st->good_reads = (mv >= DCDC_RETURN_MV) ? st->good_reads + 1u : 0u;
  if (st->good_reads >= DCDC_RETURN_READS) {
    st->bypass = false;
    st->good_reads = 0u;
    return DCDC_TO_REGULATION;
  }
  return DCDC_KEEP;
}

uint8_t policy_batt_flags(uint8_t flags, uint16_t mv)
{
  if (mv != 0u && mv < LOW_BATT_MV) {
    flags |= PKT_FLAG_LOW_BATT;
  }
  return flags;
}

bool policy_due(uint32_t now, uint32_t deadline)
{
  return (int32_t)(now - deadline) >= 0;
}

uint32_t policy_next_deadline(uint32_t now, uint32_t deadline, uint32_t period)
{
  uint32_t next = deadline + period;
  if (policy_due(now, next)) {
    next = now + period;
  }
  return next;
}

uint32_t policy_earlier(uint32_t a, uint32_t b)
{
  return ((int32_t)(a - b) < 0) ? a : b;
}

static uint32_t lfsr_next(uint32_t *state)
{
  uint32_t x = *state;
  if (x == 0u) {
    x = 0xA3C59AC3u;
  }
  const uint32_t lsb = x & 1u;
  x >>= 1;
  if (lsb != 0u) {
    x ^= 0x80200003u;
  }
  *state = x;
  return x;
}

uint32_t policy_wor_next_ms(wor_policy_t *w)
{
  if (w == NULL) {
    return 935u;
  }
  return 935u + (lfsr_next(&w->prng_state) & 0x1Fu);
}

uint32_t policy_wor_on_result(wor_policy_t *w, bool got_action, uint32_t now_s)
{
  if (w == NULL) {
    return WOR_COOLDOWN_CMD_S;
  }
  if (got_action) {
    if (w->empty_streak != 0u && (uint32_t)(now_s - w->last_empty_tick) >= WOR_CALM_S) {
      w->empty_streak = 0u;
      w->backoff_s = WOR_BACKOFF_MIN_S;
    }
    return WOR_COOLDOWN_CMD_S;
  }
  if (w->empty_streak == 0u || (uint32_t)(now_s - w->last_empty_tick) >= WOR_CALM_S) {
    w->empty_streak = 0u;
    w->backoff_s = WOR_BACKOFF_MIN_S;
  }
  w->last_empty_tick = now_s;
  w->empty_streak++;
  if (w->empty_streak >= WOR_EMPTY_STRIKE_MAX) {
    w->empty_streak = 0u;
    w->backoff_s = WOR_BACKOFF_MIN_S;
    return WOR_PAUSE_S;
  }
  const uint32_t wait_s = (w->backoff_s < WOR_BACKOFF_MIN_S) ? WOR_BACKOFF_MIN_S : w->backoff_s;
  uint32_t next_backoff = wait_s * 2u;
  if (next_backoff > WOR_BACKOFF_MAX_S) {
    next_backoff = WOR_BACKOFF_MAX_S;
  }
  w->backoff_s = (uint8_t)next_backoff;
  return wait_s;
}

void policy_wor_reset(wor_policy_t *w)
{
  if (w == NULL) {
    return;
  }
  w->empty_streak = 0u;
  w->backoff_s = WOR_BACKOFF_MIN_S;
  w->paused_until_tick = 0u;
  w->last_empty_tick = 0u;
}
