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

uint8_t policy_uplink_flags(uint8_t base_flags, uint16_t batt_mv, bool tampered)
{
  uint8_t flags = policy_batt_flags(base_flags, batt_mv);
  if (tampered) {
    flags |= PKT_FLAG_TAMPER;
  }
  return flags;
}

void policy_tamper_init(policy_tamper_state_t *st)
{
  if (st == NULL) {
    return;
  }
  st->has_sent = false;
  st->last_send_s = 0u;
  st->current_gap_s = TAMPER_MIN_GAP_S;
}

bool policy_tamper_can_send(policy_tamper_state_t *st, uint32_t now_s)
{
  if (st == NULL) {
    return false;
  }
  if (!st->has_sent) {
    st->current_gap_s = TAMPER_MIN_GAP_S;
    return true;
  }
  const uint32_t elapsed = (uint32_t)(now_s - st->last_send_s);
  if (elapsed >= TAMPER_CALM_S) {
    st->current_gap_s = TAMPER_MIN_GAP_S;
    return true;
  }
  return elapsed >= st->current_gap_s;
}

void policy_tamper_on_send(policy_tamper_state_t *st, uint32_t now_s)
{
  if (st == NULL) {
    return;
  }
  if (!st->has_sent || (uint32_t)(now_s - st->last_send_s) >= TAMPER_CALM_S) {
    st->has_sent = true;
    st->last_send_s = now_s;
    st->current_gap_s = TAMPER_MIN_GAP_S;
    return;
  }
  st->last_send_s = now_s;
  uint32_t next_gap = st->current_gap_s * 2u;
  if (next_gap > TAMPER_MAX_GAP_S) {
    next_gap = TAMPER_MAX_GAP_S;
  }
  st->current_gap_s = next_gap;
}

uint16_t policy_ce82_rh_x10(uint16_t code)
{
  if (code > 4095u) {
    return 0xFFFFu;
  }
  int32_t raw_x10 = (int32_t)(((uint32_t)code * 1250u + 2047u) / 4095u) - 125;
  if (raw_x10 < 0) {
    raw_x10 = 0;
  } else if (raw_x10 > 1000) {
    raw_x10 = 1000;
  }
  return (uint16_t)raw_x10;
}

uint8_t policy_ce82_rh_pct(uint16_t rh_x10)
{
  if (rh_x10 > 1000u) {
    return 0xFFu;
  }
  return (uint8_t)((rh_x10 + 5u) / 10u);
}

int16_t policy_efr32_temp_x10(uint16_t code, uint8_t cal_temp, uint16_t cal_adc)
{
  if (code > 4095u || cal_temp == 0xFFu || cal_adc == 0u || cal_adc >= 4095u) {
    return TEMP_X10_INVALID;
  }
  const int32_t diff = (int32_t)cal_adc - (int32_t)code;
  const int32_t num = diff * 78125;
  const int32_t dt_x10 = (num >= 0) ? ((num + 23488) / 46976) : -(((-num) + 23488) / 46976);
  return (int16_t)((int32_t)cal_temp * 10 + dt_x10);
}

uint8_t policy_smoke_temp_raw(int16_t temp_x10)
{
  if (temp_x10 == TEMP_X10_INVALID) {
    return 0xFFu;
  }
  if (temp_x10 <= -400) {
    return 0u;
  }
  if (temp_x10 >= 870) {
    return 254u;
  }
  return (uint8_t)(((uint32_t)(temp_x10 + 400) + 2u) / 5u);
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
