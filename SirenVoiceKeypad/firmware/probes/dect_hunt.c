/*
 * GW-SVK bench image: brute-force hunt for a DECT/ULE sleep/off control on the EFR32 pins whose
 * destination is unknown, plus a pin cross-coupling map. Runs unattended for about 29 minutes
 * while an Otii Arc records the current; tools/dect_hunt.py aligns the case log with the
 * recording (the module draws about 26 mA once awake, 9.25 s after every PC6 release).
 *
 *   make PROBE=dect_hunt                                              # full run (~29 min)
 *   make PROBE=dect_hunt BUILD=build_dect_hunt_quick EXTRA_CFLAGS=-DHUNT_QUICK   # ~2 min dry run
 *
 * Pins (index): 0-6 floating  PB12 PB14 PC7 PC8 PD9 PD12 PD13
 *               7-10 loads    PD14 PF6 PF2 PF3; only PF6 (aux rail enable, +13.5 mA) is driven strong.
 *                     PD14 reads LOW even when driven HIGH strong (~74 mA, near short, likely a
 *                     transistor base) and PF2/PF3 follow the PF6 rail (their +8 mA HIGH current is
 *                     back-powering), so they are only ever driven with the weak (~1 mA) strength
 *               11-13 LOW-driven by something else: PB11 PD10 PD11, also weak drive only
 * arg bit 7 on HOLD/PULSE: PF6 (aux rail) is held ON for the whole case.
 * Every case starts with PC6 LOW for 0.5 s (module and MSP430 in reset), then releases PC6:
 *   HOLD   pin HIGH from before the release; at +10.5 s back to idle, watch 2.5 s
 *   PULSE  pin idle at the release; at +10.5 s HIGH for 300 ms, back to idle, watch 2.5 s
 *   STRAP  the 7 floating pins driven to the 7-bit combination from before the release to +10.5 s
 *   XMAP   cross-coupling map with PC6 LOW, then again at +10.5 s with the module awake: every
 *          pin in turn driven HIGH (others with pull-down) and LOW (others with pull-up), all
 *          others read back; loads are driven for 5 ms only.
 * The LED/aux rail is pulsed OFF once and PC9 held LOW for the whole run. No bus traffic after
 * the init, no radio TX, no flash write. SWD: g_status 3 = done, case log g_c_*.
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

#define N_PINS    14u
#define N_FLOAT   7u
#define FIRST_LD  7u
#define FIRST_WK  11u
#define PIN_PF6   8u
#define WITH_PF6  0x80u
#define N_PORTS   6u
#define MAX_CASES 160u

#define T_RESET_MS 500u
#define T_AWAKE_MS 10500u
#define T_PULSE_MS 300u
#define T_WATCH_MS 2500u

enum { CASE_HOLD = 1, CASE_PULSE = 2, CASE_STRAP = 3, CASE_XMAP = 4 };

typedef struct {
  uint8_t port;
  uint8_t pin;
} pin_t;

static const pin_t k_pins[N_PINS] = {
  { gpioPortB, 12u }, { gpioPortB, 14u }, { gpioPortC, 7u },  { gpioPortC, 8u },
  { gpioPortD, 9u },  { gpioPortD, 12u }, { gpioPortD, 13u },
  { gpioPortD, 14u }, { gpioPortF, 6u },  { gpioPortF, 2u },  { gpioPortF, 3u },
  { gpioPortB, 11u }, { gpioPortD, 10u }, { gpioPortD, 11u },
};

volatile uint32_t g_status;
volatile uint32_t g_n_cases;
volatile uint8_t  g_c_type[MAX_CASES];
volatile uint8_t  g_c_arg[MAX_CASES];       /* pin index, or strap combination */
volatile uint32_t g_c_rel[MAX_CASES];       /* ms (RTCC since boot) of the PC6 release */
volatile uint32_t g_c_act[MAX_CASES];       /* ms of the +10.5 s action (drop / pulse / strap end) */
volatile uint32_t g_c_end[MAX_CASES];
volatile uint16_t g_c_din[MAX_CASES][N_PORTS];  /* DIN at +10.4 s */
volatile uint16_t g_x_hi[2][N_PINS];        /* [reset, awake][driver]: bitmask of other pins read 1 */
volatile uint16_t g_x_lo[2][N_PINS];        /* bitmask of other pins read 0 */
volatile uint16_t g_x_base_pd[2];           /* no driver, all pull-down: pins read 1 */
volatile uint16_t g_x_base_pu[2];           /* no driver, all pull-up: pins read 0 */
volatile uint16_t g_x_self[2][N_PINS];      /* bit0 = driver read back 1 when HIGH, bit1 = 0 when LOW */

static uint32_t now_ms(void)
{
  return (uint32_t)(((uint64_t)svk_power_now_ticks() * 1000u) / SVK_RTCC_HZ);
}

static void wait_ms(uint32_t ms)
{
  const uint32_t t0 = now_ms();
  while ((now_ms() - t0) < ms) {
  }
}

static GPIO_Port_TypeDef port_of(uint32_t i)
{
  return (GPIO_Port_TypeDef)k_pins[i].port;
}

static void pin_idle(uint32_t i)
{
  if ((i >= FIRST_LD) && (i < FIRST_WK)) {
    GPIO_PinModeSet(port_of(i), k_pins[i].pin, gpioModePushPull, 0u);   /* loads stay OFF */
  } else {
    GPIO_PinModeSet(port_of(i), k_pins[i].pin, gpioModeDisabled, 0u);
  }
}

static void all_idle(void)
{
  for (uint32_t i = 0u; i < N_PINS; i++) {
    pin_idle(i);
  }
}

static bool is_weak(uint32_t i)
{
  return (i >= FIRST_LD) && (i != PIN_PF6);   /* PD14, PF2, PF3, PB11, PD10, PD11 */
}

/* Drive pin i to level; PD14/PF2/PF3 and the LOW-driven pins only ever with the weak alternate
 * drive strength (ports B/D/F are set to strong + weak alternate once at start). */
static void pin_drive(uint32_t i, unsigned level)
{
  GPIO_PinModeSet(port_of(i), k_pins[i].pin, is_weak(i) ? gpioModePushPullAlternate : gpioModePushPull,
                  level);
}

static void read_din(volatile uint16_t *v)
{
  for (uint32_t p = 0u; p < N_PORTS; p++) {
    v[p] = (uint16_t)GPIO->P[p].DIN;
  }
}

static uint16_t pins_read(void)
{
  uint16_t m = 0u;
  for (uint32_t i = 0u; i < N_PINS; i++) {
    if (GPIO_PinInGet(port_of(i), k_pins[i].pin) != 0u) {
      m |= (uint16_t)(1u << i);
    }
  }
  return m;
}

static void others_pull(uint32_t drv, unsigned up)
{
  for (uint32_t i = 0u; i < N_PINS; i++) {
    if (i != drv) {
      GPIO_PinModeSet(port_of(i), k_pins[i].pin, gpioModeInputPull, up);
    }
  }
}

static void xmap(uint32_t s)
{
  others_pull(N_PINS, 0u);
  wait_ms(2u);
  g_x_base_pd[s] = pins_read();
  others_pull(N_PINS, 1u);
  wait_ms(2u);
  g_x_base_pu[s] = (uint16_t)(~pins_read() & ((1u << N_PINS) - 1u));
  for (uint32_t d = 0u; d < N_PINS; d++) {
    const uint16_t others = (uint16_t)(((1u << N_PINS) - 1u) & ~(1u << d));
    uint16_t self = 0u;
    others_pull(d, 0u);
    pin_drive(d, 1u);
    wait_ms(5u);
    const uint16_t hi = pins_read();
    if ((hi >> d) & 1u) {
      self |= 1u;
    }
    g_x_hi[s][d] = (uint16_t)(hi & others);
    others_pull(d, 1u);
    pin_drive(d, 0u);
    wait_ms(5u);
    const uint16_t lo = pins_read();
    if (((lo >> d) & 1u) == 0u) {
      self |= 2u;
    }
    g_x_lo[s][d] = (uint16_t)(~lo & others);
    g_x_self[s][d] = self;
    all_idle();
  }
  all_idle();
}

static void dect_reset(bool hold)
{
  if (hold) {
    GPIO_PinModeSet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN, gpioModePushPull, 0u);
  } else {
    GPIO_PinModeSet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN, gpioModeInput, 0u);   /* external pull-up */
  }
}

static void strap_set(uint32_t combo)
{
  for (uint32_t i = 0u; i < N_FLOAT; i++) {
    pin_drive(i, (combo >> i) & 1u);
  }
}

static void run_case(uint8_t type, uint8_t arg)
{
  const uint32_t c = g_n_cases;
  if (c >= MAX_CASES) {
    return;
  }
  const bool pf6 = ((type == CASE_HOLD) || (type == CASE_PULSE)) && ((arg & WITH_PF6) != 0u);
  const uint32_t pin = arg & 0x7Fu;
  all_idle();
  dect_reset(true);
  wait_ms(T_RESET_MS);
  if (pf6) {
    pin_drive(PIN_PF6, 1u);
  }
  if (type == CASE_HOLD) {
    pin_drive(pin, 1u);
  } else if (type == CASE_STRAP) {
    strap_set(arg);
  } else if (type == CASE_XMAP) {
    xmap(0u);
  }
  wait_ms(20u);
  g_c_type[c] = type;
  g_c_arg[c] = arg;
  g_c_rel[c] = now_ms();
  dect_reset(false);
  wait_ms(T_AWAKE_MS - 100u);
  read_din(g_c_din[c]);
  wait_ms(100u);
  g_c_act[c] = now_ms();
  if (type == CASE_PULSE) {
    pin_drive(pin, 1u);
    wait_ms(T_PULSE_MS);
    pin_idle(pin);
  } else if (type == CASE_XMAP) {
    xmap(1u);
  } else if (type == CASE_HOLD) {
    pin_idle(pin);
  } else {
    all_idle();
  }
  wait_ms((type == CASE_STRAP) ? 300u : T_WATCH_MS);
  g_c_end[c] = now_ms();
  all_idle();
  g_n_cases = c + 1u;
}

int main(void)
{
  CHIP_Init();
  CMU_ClockEnable(cmuClock_HFLE, true);
  WDOGn_Enable(DEFAULT_WDOG, false);
  CMU_ClockEnable(cmuClock_HFPER, true);
  CMU_ClockEnable(cmuClock_GPIO, true);

  dect_reset(true);
  GPIO_PinModeSet(SVK_AMP_EN_PORT, SVK_AMP_EN_PIN, gpioModePushPull, 0u);
  svk_power_init();
  GPIO_DriveStrengthSet(gpioPortB, gpioDriveStrengthStrongAlternateWeak);
  GPIO_DriveStrengthSet(gpioPortD, gpioDriveStrengthStrongAlternateWeak);
  GPIO_DriveStrengthSet(gpioPortF, gpioDriveStrengthStrongAlternateWeak);
  all_idle();
  is31_set_rail(false);
  si4463_part_info_t rf;
  if (si4463_init(&rf)) {
    (void)si4463_sleep();
    ext_flash_wake();
    ext_flash_sleep();
  }
  /* With PC6 LOW the rail latches ON again ~1.6 s after power-on: wait, pulse OFF, hold PC9 LOW. */
  wait_ms(2500u);
  is31_set_rail(false);
  GPIO_PinModeSet(SVK_LED_RAIL_OFF_PORT, SVK_LED_RAIL_OFF_PIN, gpioModePushPull, 0u);
  g_status = 2u;

  run_case(CASE_XMAP, 0u);
#ifdef HUNT_QUICK
  run_case(CASE_HOLD, FIRST_LD);
  run_case(CASE_PULSE, FIRST_WK);
  run_case(CASE_HOLD, (uint8_t)(9u | WITH_PF6));
  run_case(CASE_STRAP, 0x7Fu);
#else
  for (uint8_t i = FIRST_LD; i < N_PINS; i++) {
    run_case(CASE_HOLD, i);
    run_case(CASE_PULSE, i);
  }
  /* No PF2/PF3 cases with PF6 ON: PF6 HIGH alone draws ~106-117 mA (ramping up over ~4 s) and
   * would mask the module current. HUNT_QUICK keeps one such case. */
  for (uint8_t i = 0u; i < N_FLOAT; i++) {
    run_case(CASE_PULSE, i);
  }
  for (uint32_t combo = 0u; combo < (1u << N_FLOAT); combo++) {
    run_case(CASE_STRAP, (uint8_t)combo);
  }
#endif
  all_idle();
  dect_reset(true);   /* leave the module off */
  g_status = 3u;
  for (;;) {
    svk_power_sleep_ms(1000u);
  }
}
