/*
 * CE82 relative humidity sensor read-out (production build; previously read as CP92, SHT3x-ARP
 * analog ratiometric RH sensor). CE82 sits behind the PF2 load switch (active low, also feeds
 * the LED rail) and its PF3 output is analog and ratiometric to VDD.
 */
#ifndef CP92_H
#define CP92_H

#include <stdint.h>

/* Powers CE82 (previously read CP92) for ~CP92_SETTLE_MS (EM0), averages the PF3 ADC code
 * (VDD reference, 0..4095) and powers it off again. Returns the average code, 0xFFFF when the ADC
 * timed out. Needs radio_init() (RAIL microsecond timer); call with the radio idle, never from
 * an ISR. */
uint16_t cp92_read_code(void);

#endif /* CP92_H */
