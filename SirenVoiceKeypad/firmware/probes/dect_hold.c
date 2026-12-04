/*
 * GW-SVK bench image for the MX25 1.8 V flash dump (docs/re_worksheet.md section 6.3.1).
 *
 *   make PROBE=dect_hold
 *
 * Drives PC6 LOW right after reset (before the DECT/ULE module wakes at t = 9.25 s) and keeps it
 * LOW, so the module (and the MSP430FR2675) stays in reset and its SPI lines can be tested for
 * high-Z. Everything else is quiet: Si4463 asleep, GD25Q128 in deep power-down, LED/aux rail
 * latched OFF (PC9 then held LOW), amplifier and aux rail LOW. The EFR32 then sleeps in EM2
 * (GPIO state is kept, 240 uA total) and wakes once per second to refresh g_alive. No radio TX,
 * no flash write.
 * SWD status: g_status 1 = holding, 0xE1 = Si4463/SPI init failed (PC6 is still held LOW);
 * g_pc6_in = PC6 input level read back (expect 0).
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

volatile uint32_t g_status;
volatile uint32_t g_pc6_in;
volatile uint32_t g_alive;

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
    g_status = 1u;
  } else {
    g_status = 0xE1u;
  }

  for (;;) {
    g_pc6_in = GPIO_PinInGet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN);
    g_alive++;
    /* The LED/aux rail latches ON by itself ~1.6 s after a cold power-on and again ~1.8 s after
     * every PC9 OFF pulse while PC6 is LOW (77 mA inrush, then +0.72 mA; holding PB15 LOW does
     * not stop it). Pulse it OFF once it is up, then hold PC9 LOW: 240 uA steady (bench 2026-12-04). */
    if (g_alive == 3u) {
      is31_set_rail(false);
      GPIO_PinModeSet(SVK_LED_RAIL_OFF_PORT, SVK_LED_RAIL_OFF_PIN, gpioModePushPull, 0u);
    }
    svk_power_sleep_ms(1000u);
  }
}
