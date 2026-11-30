/*
 * Bench-only code of the GW-SD3 firmware, kept out of main.c. Every hook is an empty inline
 * function unless its -D flag is set, so the production image is not affected. Never deploy a
 * bench build. Flags (see README "Build & flash"):
 *   PB11_TEST            chamber trigger pulse on PB11 every 4 s + external edge counter
 *   IC301_TEST           short chirp after every heartbeat, PA4 busy time
 *   SOUND_SWEEP          one IC301 sound per heartbeat: sounds 1-14 in Swedish, then sound 1 in
 *                        variants 0-15 (repeats), PA4 busy time
 *   CHAMBER_SCAN         GPIO/ADC chamber probe (chamber_scan.c), never returns
 *   CP92_PROBE           CP92 sensor probe (cp92_probe.c), never returns
 *   RADIO_TEST_CW        868.950 MHz carrier with GPIO pull phases, never returns
 *   BENCH_NO_EM2         EM1 instead of EM2 so SWD can reach the GPIO registers
 *   BENCH_PIN_RESET_OFF  ignore the RESETn pin (board supervisor)
 *   BENCH_WDOG_HANG      hang after the third heartbeat (watchdog test)
 *   RX_SNIFF_BENCH       869.525 MHz WOR RX sniff benchmark & live wake test
 */
#ifndef BENCH_H
#define BENCH_H

#include <stdint.h>

/* PB11 (EFR32 pin 31) -> IC301 pin 21: chamber trigger line, see README "PB11 chamber trigger".
 * pins_init() holds it as an input with a weak pull-down in every build. */
#define PB11_PORT       gpioPortB
#define PB11_PIN        11u

/* Probe builds never return to the main loop and do not feed the watchdog. */
#if defined(CHAMBER_SCAN) || defined(RADIO_TEST_CW) || defined(CP92_PROBE)
#define BENCH_PROBE_BUILD 1
#endif

/* Right after CHIP_Init(). */
#ifdef BENCH_PIN_RESET_OFF
void bench_boot_early(void);
#else
static inline void bench_boot_early(void) {}
#endif

/* After radio_init() and power_init(); the probe builds never return from here. */
#if defined(BENCH_NO_EM2) || defined(BENCH_PROBE_BUILD)
void bench_after_power_init(void);
#else
static inline void bench_after_power_init(void) {}
#endif

/* Once before the main loop, and the next deadline in each pass (PB11 pulses). */
#ifdef PB11_TEST
void bench_loop_init(void);
uint32_t bench_deadline(uint32_t deadline);
#else
static inline void bench_loop_init(void) {}
static inline uint32_t bench_deadline(uint32_t deadline) { return deadline; }
#endif

/* After each heartbeat packet; heartbeats = count including this one. */
#if defined(IC301_TEST) || defined(SOUND_SWEEP) || defined(BENCH_WDOG_HANG)
void bench_after_heartbeat(uint32_t heartbeats);
#else
static inline void bench_after_heartbeat(uint32_t heartbeats) { (void)heartbeats; }
#endif

/* RX sniff benchmark loop (replaces main loop after boot_blink when RX_SNIFF_BENCH is defined). */
#ifdef RX_SNIFF_BENCH
void bench_rx_sniff_loop(const char *device_id, void (*send_status_fn)(uint8_t status));
#else
static inline void bench_rx_sniff_loop(const char *device_id,
                                       void (*send_status_fn)(uint8_t status))
{
  (void)device_id;
  (void)send_status_fn;
}
#endif

#endif /* BENCH_H */
