/*
 * RTCC-timed EM2 deep sleep for GW-SVK (EFR32BG13P532F512GM48).
 *
 * Uses internal LFRCO (32.768 kHz / 32 = 1024 Hz RTCC tick) so sleep timing
 * has no external crystal dependency.
 */
#ifndef SVK_POWER_H
#define SVK_POWER_H

#include <stdint.h>

#define SVK_RTCC_HZ 1024u

void     svk_power_init(void);
uint32_t svk_power_now_ticks(void);
void     svk_power_sleep_ms(uint32_t ms);

#endif /* SVK_POWER_H */
