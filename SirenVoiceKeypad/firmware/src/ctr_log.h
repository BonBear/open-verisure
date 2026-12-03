/*
 * Persistent 32-bit packet counter (anti-replay, Berger-code 2-page flash log).
 * On EFR32BG13P532F512GM48 (512 KB flash, 2 KB pages), uses 0x7F000 and 0x7F800.
 */
#ifndef SVK_CTR_LOG_H
#define SVK_CTR_LOG_H

#include <stdbool.h>
#include <stdint.h>

bool ctr_log_init(uint32_t *counter);
bool ctr_log_reserve(uint32_t counter);

#ifdef HOST_TEST
void ctr_log_test_reset(void);
#endif

#endif /* SVK_CTR_LOG_H */
