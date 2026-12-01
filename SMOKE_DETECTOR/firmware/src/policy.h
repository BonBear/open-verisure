/*
 * Hardware-free decisions of the GW-SD3 main loop: DC-DC bypass hysteresis, packet flags and the
 * RTCC deadline arithmetic. main.c performs the actions; tests/test_smoke_firmware.c covers the
 * decisions on the host.
 */
#ifndef POLICY_H
#define POLICY_H

#include <stdbool.h>
#include <stdint.h>

/* Low-battery flag threshold (post-TX AVDD reading). The board's supervisor pulls RESETn below
 * ~2.65 V (bench 2026-11-29), so the warning must go out well above that: at 2750 mV a CR-2/3AZ
 * still has some capacity left, and the flag is set on every packet from then on. */
#define LOW_BATT_MV  2750u

/* DC-DC bypass near the end of battery life. Series 1 has no automatic bypass: below ~2.4 V
 * input (LN <= 100 mA, LP <= 10 mA) the buck drops out of regulation, so firmware switches
 * DVDD/RFVDD straight to the battery. One post-TX reading below DCDC_BYPASS_MV enters bypass
 * (the safe direction); DCDC_RETURN_READS readings in a row at or above DCDC_RETURN_MV return to
 * regulation (Li-MnO2 recovers at rest and with temperature).
 * Note: on GW-SD3 the board's supervisor resets the EFR32 below ~2.65 V, so with the pin reset
 * enabled (production) the bypass threshold is normally not reached; it matters if that changes. */
#define DCDC_BYPASS_MV     2500u
#define DCDC_RETURN_MV     2650u
#ifndef DCDC_RETURN_READS
#define DCDC_RETURN_READS  6u
#endif

typedef struct {
  bool     bypass;       /* DC-DC currently in bypass */
  uint32_t good_reads;   /* consecutive readings >= DCDC_RETURN_MV while in bypass */
} dcdc_state_t;

typedef enum {
  DCDC_KEEP,             /* no change */
  DCDC_TO_BYPASS,        /* switch DVDD to the battery */
  DCDC_TO_REGULATION,    /* back to low-noise regulation */
} dcdc_action_t;

/* Decides the DC-DC mode after a battery reading (mv = 0: no reading, no change). dcdc_ok = false
 * means EMU_DCDCInit was refused and the board stays in bypass for good. Updates *st to the new
 * mode; the caller performs the returned action. */
dcdc_action_t policy_dcdc(dcdc_state_t *st, bool dcdc_ok, uint16_t mv);

/* Adds PKT_FLAG_LOW_BATT for a reading below LOW_BATT_MV (mv = 0: no reading yet, no flag). */
uint8_t policy_batt_flags(uint8_t flags, uint16_t mv);

/* Combines policy_batt_flags(base_flags, batt_mv) with PKT_FLAG_TAMPER when tampered. */
uint8_t policy_uplink_flags(uint8_t base_flags, uint16_t batt_mv, bool tampered);

/* Tamper anti-flood exponential backoff (2 s -> 4 s -> ... -> 300 s, calm reset at 600 s). */
#define TAMPER_MIN_GAP_S  2u
#define TAMPER_MAX_GAP_S  300u
#define TAMPER_CALM_S     600u

typedef struct {
  bool     has_sent;
  uint32_t last_send_s;
  uint32_t current_gap_s;
} policy_tamper_state_t;

void policy_tamper_init(policy_tamper_state_t *st);
bool policy_tamper_can_send(policy_tamper_state_t *st, uint32_t now_s);
void policy_tamper_on_send(policy_tamper_state_t *st, uint32_t now_s);

/* CE82 (SHT3x-ARP analog ratiometric RH) conversion from 12-bit ADC code (0..4095).
 * Returns tenths of % RH in [0, 1000], or 0xFFFFu when code > 4095u. */
uint16_t policy_ce82_rh_x10(uint16_t code);

/* Rounds tenths of % RH [0, 1000] to whole % [0, 100], or 0xFFu when rh_x10 > 1000u. */
uint8_t policy_ce82_rh_pct(uint16_t rh_x10);

/* EFR32 internal die temperature conversion from 12-bit ADC0 TEMP reading and DEVINFO calibration.
 * Returns tenths of deg C, or TEMP_X10_INVALID when code/cal inputs are invalid. */
#define TEMP_X10_INVALID  INT16_MIN

int16_t policy_efr32_temp_x10(uint16_t code, uint8_t cal_temp, uint16_t cal_adc);

/* Encodes tenths of deg C into PKT_TYPE_SMOKE_CLIMATE wire byte: (T + 40) * 2 clamped to 0..254,
 * or 0xFFu when temp_x10 == TEMP_X10_INVALID. */
uint8_t policy_smoke_temp_raw(int16_t temp_x10);

/* True once the RTCC tick counter has reached deadline (wrap-safe up to half the counter range). */
bool policy_due(uint32_t now, uint32_t deadline);

/* Next heartbeat deadline after one is sent: deadline + period, or now + period when the loop fell
 * a whole period behind (no catch-up burst). */
uint32_t policy_next_deadline(uint32_t now, uint32_t deadline, uint32_t period);

/* The earlier of two future deadlines (wrap-safe). */
uint32_t policy_earlier(uint32_t a, uint32_t b);

/* WOR anti-DoS & off-harmonic jitter policy (869.525 MHz fast-wake). */
#define WOR_COOLDOWN_CMD_S    2u    /* > 2.07 s burst after poll+ACK; allows fast STOP */
#define WOR_BACKOFF_MIN_S     5u
#define WOR_BACKOFF_MAX_S     40u
#define WOR_EMPTY_STRIKE_MAX  5u
#define WOR_PAUSE_S           300u
#define WOR_CALM_S            600u

typedef struct {
  uint8_t  empty_streak;
  uint8_t  backoff_s;
  uint32_t paused_until_tick;
  uint32_t last_empty_tick;
  uint32_t prng_state;
} wor_policy_t;

/* Off-harmonic jittered WOR sniff period in ms (935..966 ms, avoids 76.92 ms gateway slices). */
uint32_t policy_wor_next_ms(wor_policy_t *w);

/* Updates anti-DoS backoff/cooldown after a WOR wake and returns the wait time in seconds. */
uint32_t policy_wor_on_result(wor_policy_t *w, bool got_action, uint32_t now_s);

/* Clears WOR empty streak, backoff, and pause state. */
void policy_wor_reset(wor_policy_t *w);

#endif /* POLICY_H */
