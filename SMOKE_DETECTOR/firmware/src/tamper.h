/*
 * IC44 optical tamper sensor on PD11 (active-low load switch gate) and PD12 (IC44 push-pull OUT:
 * 1 = mounted/OK, 0 = tamper/removed). Kept unpowered in EM2 with PD12 disabled for zero leakage.
 */
#ifndef TAMPER_H
#define TAMPER_H

#include <stdbool.h>

/* Sets PD11 to input pull-up (load switch off) and PD12 to disabled. Call after GPIO clock on. */
void tamper_init(void);

/* Powers IC44 for TAMPER_SETTLE_US in EM0, samples PD12, and powers off immediately.
 * Needs radio_init() (RAIL microsecond timer); call from main loop, never from an ISR. */
bool tamper_read(void);

#endif /* TAMPER_H */
