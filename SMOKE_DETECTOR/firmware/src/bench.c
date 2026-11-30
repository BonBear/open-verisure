#include "bench.h"

#include <stdbool.h>

#include "em_cmu.h"
#include "em_core.h"
#include "em_device.h"
#include "em_emu.h"
#include "em_gpio.h"
#include "em_rmu.h"

#include "chamber_scan.h"
#include "cp92_probe.h"
#include "ic301.h"
#include "policy.h"
#include "power.h"
#include "radio.h"

extern volatile uint32_t g_status;   /* main.c */

/* Busy wait on the RAIL microsecond timer (see main.c delay_ms). */
static void bench_wait_ms(uint32_t ms) __attribute__((unused));
static void bench_wait_ms(uint32_t ms)
{
  while (ms--) {
    const uint32_t start = radio_time_us();
    while ((radio_time_us() - start) < 1000u) {
    }
  }
}

#ifdef BENCH_PIN_RESET_OFF
void bench_boot_early(void)
{
  RMU_ResetControl(rmuResetPin, rmuResetModeDisabled);   /* ignore RESETn glitches */
}
#endif

#ifdef RADIO_TEST_CW
/* CW on 868.950 MHz; phases of 6 s: 0 none, 1 weak pull-up on all candidate GPIOs, 2 weak
 * pull-down on them (INPUTPULL, ~40 kOhm). PC6 is left out: pulled up it switches the battery
 * load-test MOSFET on. Never returns. */
static void radio_test_cw_run(void)
{
  static const uint8_t cand[][2] = {
    {0, 1}, {0, 2}, {0, 3}, {0, 4}, {0, 5}, {1, 12}, {1, 13},
    {2, 7}, {2, 8}, {2, 9}, {2, 10}, {2, 11},
    {3, 13}, {3, 14}, {3, 15}, {5, 2}, {5, 5}, {5, 6}, {5, 7},
  };
  CMU_ClockEnable(cmuClock_GPIO, true);
  (void)radio_test_cw(0u);
  for (uint32_t phase = 0u;; phase = (phase + 1u) % 3u) {
    for (uint32_t i = 0; i < sizeof(cand) / sizeof(cand[0]); i++) {
      const uint8_t port = cand[i][0];
      const uint8_t pin = cand[i][1];
      volatile uint32_t *mode = (pin < 8u) ? &GPIO->P[port].MODEL : &GPIO->P[port].MODEH;
      const uint32_t sh = (pin % 8u) * 4u;
      if (phase == 0u) {
        *mode &= ~(0xFu << sh);                                  /* disabled */
      } else {
        if (phase == 1u) {
          GPIO->P[port].DOUT |= (1u << pin);
        } else {
          GPIO->P[port].DOUT &= ~(1u << pin);
        }
        *mode = (*mode & ~(0xFu << sh)) | (2u << sh);            /* INPUTPULL */
      }
    }
    g_status = 0xC000u | phase;
    bench_wait_ms(6000u);
  }
}
#endif

#if defined(BENCH_NO_EM2) || defined(BENCH_PROBE_BUILD)
void bench_after_power_init(void)
{
#ifdef BENCH_NO_EM2
  EMU_EM2Block();                  /* EM1 instead of EM2, so SWD can reach GPIO registers */
#endif
#ifdef CHAMBER_SCAN
  chamber_scan_run();              /* never returns */
#endif
#ifdef CP92_PROBE
  cp92_probe_run();                /* never returns */
#endif
#ifdef RADIO_TEST_CW
  radio_test_cw_run();             /* never returns */
#endif
}
#endif

#ifdef PB11_TEST
#define PB11_PULSE_US   10u       /* busy-wait target; measured 14-17 us with the mode-set overhead
                                   * (stock firmware: ~10.6 us), both trigger IC301 */
#define PB11_PERIOD_MS  4000u     /* stock firmware: one pulse every 4.000 s (the packet adds ~10 ms) */
volatile uint32_t g_pb11_pulses;  /* trigger pulses sent */
/* Rising edges on PB11 that our own pulses did not cause (IC301 driving pin 21 is suspected to
 * carry the chamber result). Times are RTCC ticks (1024 Hz); the log is a ring indexed by edge
 * number % 8. Read over SWD. */
volatile uint32_t g_pb11_ext_edges;
volatile uint32_t g_pb11_ext_log[8];
volatile uint32_t g_pb11_last_pulse_tick;
static uint32_t s_next_pb11;

/* One high pulse on PB11, the chamber trigger seen in the stock firmware. Interrupts are masked
 * so the pulse stays short (14-17 us). */
static void pb11_pulse(void)
{
  CORE_DECLARE_IRQ_STATE;
  CORE_ENTER_CRITICAL();
  GPIO_IntDisable(1u << PB11_PIN);                              /* do not count our own edge */
  GPIO_PinModeSet(PB11_PORT, PB11_PIN, gpioModePushPull, 1);
  const uint32_t start = radio_time_us();
  while ((radio_time_us() - start) < PB11_PULSE_US) {
  }
  GPIO_PinModeSet(PB11_PORT, PB11_PIN, gpioModeInputPull, 0);   /* back to weak pull-down */
  GPIO_IntClear(1u << PB11_PIN);
  GPIO_IntEnable(1u << PB11_PIN);
  CORE_EXIT_CRITICAL();
  g_pb11_last_pulse_tick = power_now_ticks();
  g_pb11_pulses++;
}

/* Counts rising edges on PB11 outside our own pulses (async edge, works in EM2). */
void GPIO_ODD_IRQHandler(void)
{
  const uint32_t flags = GPIO_IntGetEnabled() & 0xAAAAu;      /* odd interrupt lines */
  GPIO_IntClear(flags);
  if (flags & (1u << PB11_PIN)) {
    g_pb11_ext_log[g_pb11_ext_edges % 8u] = power_now_ticks();
    g_pb11_ext_edges++;
  }
}

void bench_loop_init(void)
{
  GPIO_ExtIntConfig(PB11_PORT, PB11_PIN, PB11_PIN, true, false, true);
  NVIC_ClearPendingIRQ(GPIO_ODD_IRQn);
  NVIC_EnableIRQ(GPIO_ODD_IRQn);
  s_next_pb11 = power_now_ticks();
}

/* One trigger pulse every 4 s, independent of the heartbeat. */
uint32_t bench_deadline(uint32_t deadline)
{
  if (policy_due(power_now_ticks(), s_next_pb11)) {
    pb11_pulse();
    s_next_pb11 = power_now_ticks() + power_ms_to_ticks(PB11_PERIOD_MS);
  }
  return policy_earlier(deadline, s_next_pb11);
}
#endif

#if defined(IC301_TEST) || defined(SOUND_SWEEP) || defined(BENCH_WDOG_HANG)
#if defined(IC301_TEST) || defined(SOUND_SWEEP)
volatile uint32_t g_ic301_tx_ok;      /* ic301_play frames sent / failed */
volatile uint32_t g_ic301_tx_fail;
volatile uint32_t g_ic301_busy_ms;    /* ms PA4 was low after the last command */
#endif
#ifdef SOUND_SWEEP
#define SWEEP_STEPS         30u       /* 14 sounds + 16 variants of sound 1 */
#define SWEEP_MAX_SOUND_MS  9000u     /* longest sound ~7 s; heartbeat is 12 s */
volatile uint32_t g_sweep_step;       /* last step played, 0-29 */
volatile uint8_t g_sweep_a;           /* its sound number and variant byte */
volatile uint8_t g_sweep_b;
#endif

void bench_after_heartbeat(uint32_t heartbeats)
{
  (void)heartbeats;
#ifdef IC301_TEST
  /* Short chirp after every heartbeat, then time how long PA4 stays low. */
  if (ic301_play(0x0Bu, 0x0Cu)) {
    g_ic301_tx_ok++;
  } else {
    g_ic301_tx_fail++;
  }
  g_ic301_busy_ms = ic301_wait_idle_ms(1000u);
#endif
#ifdef SOUND_SWEEP
  /* IC6 sound table (docs/re_worksheet.md section 4): `0x81 a b`, a = sound 1-14, b = probably
   * the language record (0x01 = Swedish). Steps 0-13 play sounds 1-14 with b = 0x01, steps 14-29
   * play sound 1 ("smoke alarm") with b = 0-15, then the sweep repeats. Heartbeat n plays step
   * (n - 1) % 30; the step and its a/b are published for SWD. The longest sound lasts ~7 s. */
  const uint32_t step = (heartbeats - 1u) % SWEEP_STEPS;
  g_sweep_step = step;
  g_sweep_a = (step < 14u) ? (uint8_t)(step + 1u) : 1u;
  g_sweep_b = (step < 14u) ? 0x01u : (uint8_t)(step - 14u);
  if (ic301_play(g_sweep_a, g_sweep_b)) {
    g_ic301_tx_ok++;
  } else {
    g_ic301_tx_fail++;
  }
  g_ic301_busy_ms = ic301_wait_idle_ms(SWEEP_MAX_SOUND_MS);
#endif
#ifdef BENCH_WDOG_HANG
  if (heartbeats == 3u) {
    for (;;) {                       /* hang in EM0: the watchdog must reset */
    }
  }
#endif
}
#endif
