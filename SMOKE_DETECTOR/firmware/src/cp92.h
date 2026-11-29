/*
 * CP92 temperature/humidity sensor read-out (production build). CP92 sits behind the PF2 load
 * switch (active low, also feeds the LED rail) and its PF3 output is analog and ratiometric to
 * VDD (bench 2026-11-29, see README "CP92 sensor probe"). Which quantity it is (RH or an NTC
 * temperature) is not known yet, so the reading is only kept for SWD and not sent.
 */
#ifndef CP92_H
#define CP92_H

#include <stdint.h>

/* Powers CP92 for ~CP92_SETTLE_MS (EM0), averages the PF3 ADC code (VDD reference, 0..4095) and
 * powers it off again. Returns the average code, 0xFFFF when the ADC timed out. Needs
 * radio_init() (RAIL microsecond timer); call with the radio idle, never from an ISR. */
uint16_t cp92_read_code(void);

#endif /* CP92_H */
