/*
 * GW-SVK bench image: characterise PD11, which (dect_hunt 2026-12-04) keeps both the DECT/ULE
 * module and the MSP430 from starting when held HIGH (weak drive) across the PC6 release.
 *
 *   make PROBE=pd11_probe          # run with the Otii recording at 4 kHz, ~75 s
 *
 * PD11 is normally pulled LOW by something on the board and is only ever driven HIGH with the
 * weak alternate drive strength (~1 mA). LED/aux rail OFF with PC9 held LOW, as in dect_hold.
 *   case 0  PC6 release with PD11 idle; at +12 s (module awake) PD11 HIGH for 15 s, then idle 12 s
 *   case 1  PD11 HIGH from before the PC6 release; MSP430 keypad init at +5 s (g_msp_ok[1]);
 *           at +12 s PD11 idle, watch 14 s (time from the PD11 release to the module wake)
 *   case 2  as case 1 (repeat)
 * SWD: g_status 3 = done, g_t_rel/g_t_on/g_t_off ms per case, g_msp_ok, g_pc6_in, g_pd11_in.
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
#include "msp430_keypad.h"
#include "power.h"
#include "si4463.h"

#define PD11_PORT gpioPortD
#define PD11_PIN  11u
#define N_CASES   3u

volatile uint32_t g_status;
volatile uint32_t g_t_rel[N_CASES];
volatile uint32_t g_t_on[N_CASES];
volatile uint32_t g_t_off[N_CASES];
volatile uint32_t g_msp_ok[N_CASES];
volatile uint32_t g_pc6_in[N_CASES];
volatile uint32_t g_pd11_in[N_CASES];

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

static void pd11(bool high)
{
  GPIO_PinModeSet(PD11_PORT, PD11_PIN, high ? gpioModePushPullAlternate : gpioModeDisabled, high ? 1u : 0u);
}

static void sample(uint32_t c)
{
  g_pc6_in[c] = GPIO_PinInGet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN);
  g_pd11_in[c] = GPIO_PinInGet(PD11_PORT, PD11_PIN);
}

static void release_cycle(uint32_t c, bool pd11_first)
{
  pd11(false);
  GPIO_PinModeSet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN, gpioModePushPull, 0u);
  wait_ms(500u);
  if (pd11_first) {
    pd11(true);
    g_t_on[c] = now_ms();
    wait_ms(20u);
  }
  g_t_rel[c] = now_ms();
  GPIO_PinModeSet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN, gpioModeInput, 0u);
}

int main(void)
{
  CHIP_Init();
  CMU_ClockEnable(cmuClock_HFLE, true);
  WDOGn_Enable(DEFAULT_WDOG, false);
  CMU_ClockEnable(cmuClock_HFPER, true);
  CMU_ClockEnable(cmuClock_GPIO, true);

  GPIO_PinModeSet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN, gpioModePushPull, 0u);
  GPIO_PinModeSet(SVK_AMP_EN_PORT, SVK_AMP_EN_PIN, gpioModePushPull, 0u);
  GPIO_PinModeSet(SVK_AUX_RAIL_PORT, SVK_AUX_RAIL_PIN, gpioModePushPull, 0u);
  svk_power_init();
  GPIO_DriveStrengthSet(gpioPortD, gpioDriveStrengthStrongAlternateWeak);
  is31_set_rail(false);
  si4463_part_info_t rf;
  if (si4463_init(&rf)) {
    (void)si4463_sleep();
    ext_flash_wake();
    ext_flash_sleep();
  }
  wait_ms(2500u);
  is31_set_rail(false);
  GPIO_PinModeSet(SVK_LED_RAIL_OFF_PORT, SVK_LED_RAIL_OFF_PIN, gpioModePushPull, 0u);
  g_status = 2u;

  /* case 0: module awake, then PD11 HIGH for 15 s */
  release_cycle(0u, false);
  wait_ms(12000u);
  pd11(true);
  g_t_on[0] = now_ms();
  wait_ms(5000u);
  sample(0u);
  g_msp_ok[0] = msp430_keypad_init() ? 1u : 0u;
  wait_ms(10000u);
  pd11(false);
  g_t_off[0] = now_ms();
  wait_ms(12000u);

  /* cases 1, 2: PD11 HIGH across the release, MSP430 probe at +5 s, PD11 off at +12 s */
  for (uint32_t c = 1u; c < N_CASES; c++) {
    release_cycle(c, true);
    wait_ms(5000u);
    sample(c);
    g_msp_ok[c] = msp430_keypad_init() ? 1u : 0u;
    wait_ms(7000u);
    pd11(false);
    g_t_off[c] = now_ms();
    wait_ms(14000u);
  }

  GPIO_PinModeSet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN, gpioModePushPull, 0u);
  g_status = 3u;
  for (;;) {
    svk_power_sleep_ms(1000u);
  }
}
