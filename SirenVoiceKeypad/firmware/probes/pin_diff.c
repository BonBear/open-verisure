/*
 * GW-SVK bench image: find the EFR32 <-> DECT/ULE module host lines by comparing pin levels with
 * the module held in reset and after it is released, and timestamp every edge while it boots.
 *
 *   make PROBE=pin_diff BUILD=build_pin_diff_pd EXTRA_CFLAGS=-DPIN_DIFF_PULL=1   # pull-down
 *   make PROBE=pin_diff BUILD=build_pin_diff_pu EXTRA_CFLAGS=-DPIN_DIFF_PULL=2   # pull-up
 *   python tools/pin_diff.py
 *
 * Every GPIO of the package that has no known function is an input with the same internal pull
 * for the whole run (one cold boot per pull, so module inputs never see a toggling pull):
 *   0 s      PC6 LOW (DECT/ULE module + MSP430 in reset), Si4463 asleep, GD25Q128 deep power-down
 *   ~2.5 s   LED/aux rail pulsed OFF, PC9 then held LOW (see probes/dect_hold.c)
 *   6 s      snapshot 0, PC6 released (input, external pull-up): module and MSP430 boot
 *   8 s      snapshot 1 (before the ~9.25 s module wake)
 *   PIN_DIFF_RUN_MS  snapshot 2, then the core idles
 * A tight EM0 loop (HFRCO 38 MHz, DWT cycle counter) logs each change of the input ports with a
 * timestamp, counts edges per pin and keeps the shortest high/low time per pin (UART bit time).
 * Read-only towards every chip: no SPI/I2C traffic after the init, no radio TX, no flash write.
 * Excluded (known function): PA0-PA5 Si4463/SPI, PB13 SDB, PB15/PC9 rail latch, PC6 reset,
 * PC10/PC11 I2C1, PD15 flash CS#, PF0/PF1 SWD, PF4/PF5 I2C0, PF6 aux rail, PF7 amp EN.
 */
#include <stdbool.h>
#include <stdint.h>

#include "em_chip.h"
#include "em_cmu.h"
#include "em_device.h"
#include "em_gpio.h"
#include "em_wdog.h"

#include "board.h"
#include "ext_flash.h"
#include "is31fl3235a.h"
#include "power.h"
#include "si4463.h"

#ifndef PIN_DIFF_PULL
#define PIN_DIFF_PULL 1           /* 1 = pull-down, 2 = pull-up */
#endif
#ifndef PIN_DIFF_RUN_MS
#define PIN_DIFF_RUN_MS 30000u
#endif

#define N_PORTS    6u             /* A..F; port E does not exist on this package (mask 0) */
#define LOG_CAP    1024u
#define RELEASE_MS 6000u
#define SNAP1_MS   8000u

static const uint16_t k_exclude[N_PORTS] = {
  0x003Fu,                                  /* A: PA0-PA5 */
  (1u << 13) | (1u << 15),                  /* B: PB13, PB15 */
  (1u << 6) | (1u << 9) | (1u << 10) | (1u << 11), /* C: PC6, PC9, PC10, PC11 */
  (1u << 15),                               /* D: PD15 */
  0xFFFFu,                                  /* E: none */
  0x00F3u,                                  /* F: PF0, PF1, PF4, PF5, PF6, PF7 */
};

volatile uint32_t g_status;                 /* 1 init, 2 running, 3 done */
volatile uint32_t g_pull;
volatile uint16_t g_mask[N_PORTS];          /* pins under test */
volatile uint16_t g_snap[3][N_PORTS];       /* DIN at 6 s (reset), 8 s, end */
volatile uint32_t g_log_cnt;                /* changes seen (log keeps the first LOG_CAP) */
volatile uint32_t g_log_t[LOG_CAP];         /* cycles since the PC6 release (38 MHz) */
volatile uint16_t g_log_val[LOG_CAP][N_PORTS];
volatile uint32_t g_edges[N_PORTS * 16u];
volatile uint32_t g_minw[N_PORTS * 16u];    /* shortest level time in cycles (0 = < 2 edges) */
volatile uint32_t g_hz;
volatile uint32_t g_ms;

static uint32_t s_last_edge[N_PORTS * 16u];

static inline void read_ports(uint16_t *v)
{
  for (uint32_t p = 0u; p < N_PORTS; p++) {
    v[p] = (uint16_t)(GPIO->P[p].DIN & g_mask[p]);
  }
}

static void log_entry(uint32_t t, const uint16_t *v)
{
  const uint32_t i = g_log_cnt;
  if (i < LOG_CAP) {
    g_log_t[i] = t;
    for (uint32_t p = 0u; p < N_PORTS; p++) {
      g_log_val[i][p] = v[p];
    }
  }
  g_log_cnt = i + 1u;
}

int main(void)
{
  CHIP_Init();
  CMU_ClockEnable(cmuClock_HFLE, true);
  WDOGn_Enable(DEFAULT_WDOG, false);
  CMU_ClockEnable(cmuClock_HFPER, true);
  CMU_ClockEnable(cmuClock_GPIO, true);

  /* First action: hold the DECT/ULE module (and the MSP430) in reset. */
  GPIO_PinModeSet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN, gpioModePushPull, 0u);
  GPIO_PinModeSet(SVK_AMP_EN_PORT, SVK_AMP_EN_PIN, gpioModePushPull, 0u);
  GPIO_PinModeSet(SVK_AUX_RAIL_PORT, SVK_AUX_RAIL_PIN, gpioModePushPull, 0u);
  svk_power_init();
  is31_set_rail(false);
  si4463_part_info_t rf;
  if (si4463_init(&rf)) {
    (void)si4463_sleep();
    ext_flash_wake();
    ext_flash_sleep();
  }

  /* Inputs under test, all with the same pull for the whole run. */
  g_pull = PIN_DIFF_PULL;
  const unsigned dout = (PIN_DIFF_PULL == 2) ? 1u : 0u;
  for (uint32_t p = 0u; p < N_PORTS; p++) {
    uint16_t m = 0u;
    for (uint32_t pin = 0u; pin < 16u; pin++) {
      if (GPIO_PORT_PIN_VALID(p, pin) && !((k_exclude[p] >> pin) & 1u)) {
        GPIO_PinModeSet((GPIO_Port_TypeDef)p, pin, gpioModeInputPull, dout);
        m |= (uint16_t)(1u << pin);
      }
    }
    g_mask[p] = m;
  }

  CMU_HFRCOBandSet(cmuHFRCOFreq_38M0Hz);
  g_hz = SystemCoreClockGet();
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0u;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  const uint32_t cyc_ms = g_hz / 1000u;
  g_status = 1u;

  /* Reset phase: 6 s, rail pulsed OFF at 2.5 s and PC9 held LOW afterwards. */
  bool rail_done = false;
  while ((DWT->CYCCNT / cyc_ms) < RELEASE_MS) {
    g_ms = DWT->CYCCNT / cyc_ms;
    if (!rail_done && g_ms >= 2500u) {
      is31_set_rail(false);
      GPIO_PinModeSet(SVK_LED_RAIL_OFF_PORT, SVK_LED_RAIL_OFF_PIN, gpioModePushPull, 0u);
      rail_done = true;
    }
  }
  uint16_t cur[N_PORTS];
  uint16_t prev[N_PORTS];
  read_ports(cur);
  for (uint32_t p = 0u; p < N_PORTS; p++) {
    g_snap[0][p] = cur[p];
    prev[p] = cur[p];
  }

  /* Release PC6 (external pull-up) and log every change from here on. */
  GPIO_PinModeSet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN, gpioModeInput, 0u);
  const uint32_t t0 = DWT->CYCCNT;
  log_entry(0u, cur);
  g_status = 2u;
  bool snap1 = false;
  for (;;) {
    const uint32_t now = DWT->CYCCNT - t0;
    read_ports(cur);
    bool changed = false;
    for (uint32_t p = 0u; p < N_PORTS; p++) {
      uint16_t diff = (uint16_t)(cur[p] ^ prev[p]);
      if (diff == 0u) {
        continue;
      }
      changed = true;
      while (diff != 0u) {
        const uint32_t pin = (uint32_t)__builtin_ctz(diff);
        const uint32_t k = p * 16u + pin;
        if (g_edges[k] != 0u) {
          const uint32_t w = now - s_last_edge[k];
          if (g_minw[k] == 0u || w < g_minw[k]) {
            g_minw[k] = w;
          }
        }
        s_last_edge[k] = now;
        g_edges[k]++;
        diff &= (uint16_t)(diff - 1u);
      }
      prev[p] = cur[p];
    }
    if (changed) {
      log_entry(now, cur);
    }
    const uint32_t ms = RELEASE_MS + now / cyc_ms;
    g_ms = ms;
    if (!snap1 && ms >= SNAP1_MS) {
      for (uint32_t p = 0u; p < N_PORTS; p++) {
        g_snap[1][p] = cur[p];
      }
      snap1 = true;
    }
    if (ms >= PIN_DIFF_RUN_MS) {
      break;
    }
  }
  for (uint32_t p = 0u; p < N_PORTS; p++) {
    g_snap[2][p] = cur[p];
  }
  g_status = 3u;
  for (;;) {
    __NOP();
  }
}
