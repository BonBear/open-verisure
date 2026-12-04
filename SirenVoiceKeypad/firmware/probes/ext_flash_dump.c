/*
 * GW-SVK GD25Q128EWIG read-only dump probe (EM0 bench image, used by tools/ext_flash_dump.py).
 *
 *   make PROBE=ext_flash_dump
 *
 * The host writes g_req_addr / g_req_len over SWD and bumps g_req_seq; the probe reads that range
 * with the 0x03 READ command into g_buf and sets g_ack_seq = g_req_seq. Only JEDEC ID (0x9F),
 * release from deep power-down (0xAB) and READ (0x03) are ever sent: no write, erase or status-
 * register command exists in this image. Si4463 is initialised only to bring up the shared
 * USART0 SPI bus and is put to sleep right away; the MSP430, LEDs, amplifier and aux rail stay off.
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
#include "power.h"
#include "si4463.h"

#define DUMP_BUF_LEN 16384u

volatile uint32_t g_status;     /* 1 = ready, 0xE1 = Si4463/SPI init failed */
volatile uint32_t g_jedec;
volatile uint32_t g_req_addr;
volatile uint32_t g_req_len;
volatile uint32_t g_req_seq;
volatile uint32_t g_ack_seq;
volatile uint32_t g_ack_len;    /* bytes actually read for g_ack_seq (request clamped to the buffer) */
volatile uint8_t  g_buf[DUMP_BUF_LEN];

int main(void)
{
  CHIP_Init();
  CMU_ClockEnable(cmuClock_HFLE, true);
  WDOGn_Enable(DEFAULT_WDOG, false);
  CMU_HFRCOBandSet(cmuHFRCOFreq_38M0Hz);
  CMU_ClockSelectSet(cmuClock_HF, cmuSelect_HFRCO);
  CMU_ClockEnable(cmuClock_HFPER, true);
  CMU_ClockEnable(cmuClock_GPIO, true);

  GPIO_PinModeSet(SVK_AMP_EN_PORT, SVK_AMP_EN_PIN, gpioModePushPull, 0u);
  GPIO_PinModeSet(SVK_AUX_RAIL_PORT, SVK_AUX_RAIL_PIN, gpioModePushPull, 0u);
  svk_power_init();

  si4463_part_info_t rf;
  if (!si4463_init(&rf)) {
    g_status = 0xE1u;
    for (;;) {
    }
  }
  (void)si4463_sleep();
  ext_flash_wake();
  g_jedec = ext_flash_read_jedec();
  g_status = 1u;

  for (;;) {
    const uint32_t seq = g_req_seq;
    if (seq != g_ack_seq) {
      uint32_t len = g_req_len;
      if (len > DUMP_BUF_LEN) {
        len = DUMP_BUF_LEN;
      }
      ext_flash_read(g_req_addr, (uint8_t *)(uintptr_t)g_buf, len);
      g_ack_len = len;
      g_ack_seq = seq;
    }
  }
}
