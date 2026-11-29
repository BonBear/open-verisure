#include "policy.h"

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
