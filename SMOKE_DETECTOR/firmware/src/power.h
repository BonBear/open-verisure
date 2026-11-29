/*
 * EM2 sleep between packets. The RTCC runs from the 32.768 kHz LFXO (A320L on PB14/PB15;
 * LFRCO fallback when the crystal does not start) and wakes the core; RAIL is put to sleep and
 * woken around it, so the radio timebase stays consistent.
 */
#ifndef POWER_H
#define POWER_H

#include <stdbool.h>
#include <stdint.h>

/* Starts the LF clock and the RTCC (call after radio_init: the LFXO wait uses the RAIL time
 * base). Returns true when the LFXO runs, false on LFRCO. */
bool power_init(void);

/* RTCC tick counter (1024 Hz, wraps after ~48 days; compare with unsigned differences). */
uint32_t power_now_ticks(void);
uint32_t power_ms_to_ticks(uint32_t ms);

/* Sleeps until the RTCC reaches deadline (ticks): EM2, or EM1 when RAIL does not allow EM2
 * (counted in g_sleep_refused). The radio must be idle. With wakeable, returns true when
 * power_wake_request() ended the sleep early (also when it was requested before the call) and
 * consumes the request; false at the deadline or when the deadline already passed. Without
 * wakeable (fixed pauses, e.g. between event repeats) the sleep always runs to the deadline and
 * leaves a pending request for the next wakeable sleep. */
bool power_sleep_until(uint32_t deadline, bool wakeable);

/* power_sleep_until(now + ms, wakeable). */
bool power_sleep_ms(uint32_t ms, bool wakeable);

/* ISR-safe: ends the current (or next) wakeable power_sleep_until() early. */
void power_wake_request(void);

#endif /* POWER_H */
