/*
 * 868.950 MHz OpenVerisure PHY on the EFR32FG14 sub-GHz radio through RAIL.
 * The PHY (src/autogen/rail_config.c) is generated from radio/openverisure_868.radioconf.
 */
#ifndef RADIO_H
#define RADIO_H

#include <stdbool.h>
#include <stdint.h>

#include "packet.h"

#define RADIO_WOR_CHANNEL  34u   /* 869.525 MHz */

/* HFXO must already be the HF clock. Returns false when RAIL could not be set up. */
bool radio_init(void);

/* Sends len bytes (fixed-length PHY: must be PKT_AIR_LEN) and waits until done. */
bool radio_send(const uint8_t *data, uint16_t len);

typedef enum {
  RADIO_SLEEP_ERROR,     /* RAIL_Sleep failed: do not call radio_wake() */
  RADIO_SLEEP_SHALLOW,   /* RAIL asleep, but EM2 not allowed: EM1 only */
  RADIO_SLEEP_DEEP,      /* RAIL asleep, EM2 allowed */
} radio_sleep_t;

/* Before sleeping: idles RAIL and puts it to sleep. Unless the result is RADIO_SLEEP_ERROR, call
 * radio_wake() afterwards with the time slept (RAIL timer sync is disabled). */
radio_sleep_t radio_sleep(void);
void radio_wake(uint32_t slept_us);

/* RAIL microsecond time base (valid after radio_init). */
uint32_t radio_time_us(void);

#ifdef RADIO_TEST_CW
bool radio_test_cw(uint16_t ch);
#endif

/* Configures WOR sniff mode (3 = RSSI-gated 4000 us @ -88 dBm on ch 34 / 869.525 MHz). */
bool radio_wor_init(uint8_t mode);
bool radio_wor_sniff(uint8_t out_pkt[8], int8_t *out_rssi, uint32_t *out_us);
void radio_restore_tx(void);
void radio_enter_wor(uint8_t mode);

/* Waits up to timeout_ms (up to 3 RX attempts) on ch 0 (868.950 MHz) for a PKT_AIR_LEN frame
 * matching expected_id and CRC-16. Allows one 10 ms grace extension if sync1 fired near expiry. */
bool radio_recv_downlink(uint8_t out_air[PKT_AIR_LEN], const char *expected_id,
                         uint32_t timeout_ms);

#ifdef RX_SNIFF_BENCH
extern volatile uint32_t g_sniff_ch_hop_ok;
extern volatile uint32_t g_sniff_sync;
extern volatile uint32_t g_wor_sync_bits;
extern volatile uint32_t g_wor_sync1;
extern volatile uint32_t g_wor_sync2;
#endif

#endif /* RADIO_H */
