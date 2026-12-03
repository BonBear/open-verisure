/*
 * GW-SVK battery voltage measurement via ADC0 on PD13 (VBAT+ / 2 divider, APORT4XCH5).
 * Bench-verified 2250 mV +- 2 mV at 4.50 V supply (3S2P 6x AAA, 3.3 V empty .. 4.5 V full).
 */
#ifndef SVK_BATT_H
#define SVK_BATT_H

#include <stdint.h>

#define SVK_BATT_EMPTY_MV  3300u
#define SVK_BATT_LOW_MV    3600u
#define SVK_BATT_FULL_MV   4500u

uint16_t svk_batt_read_mv(void);
uint8_t  svk_batt_mv_to_pct(uint16_t mv);

#endif /* SVK_BATT_H */
