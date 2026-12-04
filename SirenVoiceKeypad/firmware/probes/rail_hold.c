/*
 * GW-SVK bench image: is the DECT/ULE module fed from the PC9/PB15 latched LED/aux rail?
 *
 *   make PROBE=rail_hold
 *
 * PC6 is never driven (module and MSP430 run normally). Si4463 asleep, GD25Q128 in deep
 * power-down, amplifier and aux rail LOW. At t ~ 3 s the LED/aux rail is pulsed OFF and PC9 is
 * then held LOW (it latches ON again by itself otherwise). The EFR32 sleeps in EM2 and wakes once
 * per second; at g_alive == 14 (after the ~9.25 s module wake) it runs the MSP430 keypad init.
 * SWD status: g_status 1 = ok, 0xE1 = Si4463/SPI init failed; g_msp_ok = keypad init result
 * (0xFF = not run yet).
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

volatile uint32_t g_status;
volatile uint32_t g_alive;
volatile uint32_t g_msp_ok = 0xFFu;

int main(void)
{
  CHIP_Init();
  CMU_ClockEnable(cmuClock_HFLE, true);
  WDOGn_Enable(DEFAULT_WDOG, false);
  CMU_ClockEnable(cmuClock_HFPER, true);
  CMU_ClockEnable(cmuClock_GPIO, true);

  GPIO_PinModeSet(SVK_AMP_EN_PORT, SVK_AMP_EN_PIN, gpioModePushPull, 0u);
  GPIO_PinModeSet(SVK_AUX_RAIL_PORT, SVK_AUX_RAIL_PIN, gpioModePushPull, 0u);
  svk_power_init();

  is31_set_rail(false);
  si4463_part_info_t rf;
  if (si4463_init(&rf)) {
    (void)si4463_sleep();
    ext_flash_wake();
    ext_flash_sleep();
    g_status = 1u;
  } else {
    g_status = 0xE1u;
  }

  for (;;) {
    g_alive++;
    if (g_alive == 3u) {
      is31_set_rail(false);
      GPIO_PinModeSet(SVK_LED_RAIL_OFF_PORT, SVK_LED_RAIL_OFF_PIN, gpioModePushPull, 0u);
    }
    if (g_alive == 14u) {
      g_msp_ok = msp430_keypad_init() ? 1u : 0u;
    }
    svk_power_sleep_ms(1000u);
  }
}
