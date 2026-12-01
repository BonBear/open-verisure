/*
 * EFR32FG14P231 internal factory-calibrated die temperature sensor read-out (ADC0 TEMP channel,
 * 1.25 V internal reference, 12-bit). Read immediately after EM2 wake before radio/sensor self-heating.
 */
#ifndef TEMP_H
#define TEMP_H

#include <stdint.h>

/* Discards TEMP_DISCARD_SAMPLES, averages TEMP_SAMPLES 12-bit ADC0 TEMP conversions (0..4095),
 * or returns 0xFFFF on ADC timeout. Needs radio_init() (RAIL microsecond timer); never call from ISR. */
uint16_t temp_read_code(void);

/* Factory calibration temperature in deg C from DEVINFO->CAL (0xFF = uncalibrated). */
uint8_t temp_cal_temp(void);

/* Factory calibration 12-bit ADC reading at temp_cal_temp() from DEVINFO->ADC0CAL3. */
uint16_t temp_cal_adc(void);

#endif /* TEMP_H */
