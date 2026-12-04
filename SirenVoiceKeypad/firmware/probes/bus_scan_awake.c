/*
 * GW-SVK bench image: look for the DECT/ULE module on the shared buses once it is awake.
 *
 *   make PROBE=bus_scan_awake                                                          # module awake
 *   make PROBE=bus_scan_awake BUILD=build_bus_scan_reset \n *        EXTRA_CFLAGS=-DBUS_SCAN_DECT_RESET                                          # baseline
 *
 * The earlier bus scan ran at t = 1.6 s, before the module wakes (9.25 s after the PC6 release).
 * This image waits until BUS_SCAN_AT_MS (12 s) with PC6 untouched (or held LOW for the baseline
 * build, which also keeps the MSP430 in reset), then:
 *   1. I2C1 (PC10/PC11, MSP430 bus) 7-bit address scan 0x08..0x77 (empty write, ACK only)
 *   2. I2C0 (PF4/PF5, LED/NFC bus, rail switched ON) address scan 0x08..0x77
 *   3. USART0 SPI (1 MHz-class, Si4463 asleep, GD25Q128 CS# HIGH): baseline transfer with no CS,
 *      then each free GPIO driven LOW as CS# (Hi-Z between, never HIGH) for 4 bytes 00 00 00 00 and 4 bytes 9F 00 00 00
 *      (JEDEC read ID); MISO bytes are kept per pin.
 * No write payloads, no radio TX, no flash write. SWD results: g_i2c0/g_i2c1 128-bit ACK bitmaps,
 * g_spi_base, g_spi_ctrl (GD25Q128 JEDEC ID, positive control), g_spi_zero[], g_spi_9f[] (MSB = first byte), g_status 3 = done.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "em_chip.h"
#include "em_cmu.h"
#include "em_device.h"
#include "em_gpio.h"
#include "em_i2c.h"
#include "em_usart.h"
#include "em_wdog.h"

#include "board.h"
#include "ext_flash.h"
#include "is31fl3235a.h"
#include "power.h"
#include "si4463.h"

#ifndef BUS_SCAN_AT_MS
#define BUS_SCAN_AT_MS 12000u
#endif

#define N_CS 13u

typedef struct {
  uint8_t port;
  uint8_t pin;
} pin_t;

/* Free GPIOs (pin diff 2026-12-04): PB11 PB12 PB14 PC7 PC8 PD9..PD14 PF2 PF3. */
static const pin_t k_cs[N_CS] = {
  { gpioPortB, 11u }, { gpioPortB, 12u }, { gpioPortB, 14u }, { gpioPortC, 7u },
  { gpioPortC, 8u },  { gpioPortD, 9u },  { gpioPortD, 10u }, { gpioPortD, 11u },
  { gpioPortD, 12u }, { gpioPortD, 13u }, { gpioPortD, 14u }, { gpioPortF, 2u },
  { gpioPortF, 3u },
};

volatile uint32_t g_status;
volatile uint32_t g_dect_reset;
volatile uint32_t g_i2c0[4];
volatile uint32_t g_i2c1[4];
volatile uint32_t g_spi_base;
volatile uint32_t g_spi_ctrl;               /* positive control: GD25Q128 9F via PD15 */
volatile uint32_t g_spi_zero[N_CS];
volatile uint32_t g_spi_9f[N_CS];
volatile uint32_t g_scan_ms;

static void wait_ms(uint32_t ms)
{
  const uint32_t t0 = svk_power_now_ticks();
  const uint32_t ticks = (uint32_t)(((uint64_t)ms * SVK_RTCC_HZ + 999u) / 1000u);
  while ((svk_power_now_ticks() - t0) < ticks) {
  }
}

static bool i2c_ack(I2C_TypeDef *i2c, uint8_t addr7)
{
  I2C_TransferSeq_TypeDef seq;
  uint8_t dummy = 0u;
  memset(&seq, 0, sizeof(seq));
  seq.addr = (uint16_t)(addr7 << 1);
  seq.flags = I2C_FLAG_WRITE;
  seq.buf[0].data = &dummy;
  seq.buf[0].len = 0u;
  I2C_TransferReturn_TypeDef st = I2C_TransferInit(i2c, &seq);
  for (uint32_t g = 20000u; (st == i2cTransferInProgress) && (g > 0u); g--) {
    st = I2C_Transfer(i2c);
  }
  if (st == i2cTransferInProgress) {
    i2c->CMD = I2C_CMD_ABORT;
    return false;
  }
  return st == i2cTransferDone;
}

static void i2c_scan(I2C_TypeDef *i2c, volatile uint32_t *map)
{
  for (uint8_t a = 0x08u; a <= 0x77u; a++) {
    if (i2c_ack(i2c, a)) {
      map[a >> 5] |= 1u << (a & 31u);
    }
  }
}

static uint32_t spi4(uint8_t first)
{
  uint32_t v = USART_SpiTransfer(SVK_SPI_USART, first);
  for (uint32_t i = 0u; i < 3u; i++) {
    v = (v << 8) | USART_SpiTransfer(SVK_SPI_USART, 0x00u);
  }
  return v;
}

int main(void)
{
  CHIP_Init();
  CMU_ClockEnable(cmuClock_HFLE, true);
  WDOGn_Enable(DEFAULT_WDOG, false);
  CMU_ClockEnable(cmuClock_HFPER, true);
  CMU_ClockEnable(cmuClock_GPIO, true);

#ifdef BUS_SCAN_DECT_RESET
  GPIO_PinModeSet(SVK_DECT_RST_PORT, SVK_DECT_RST_PIN, gpioModePushPull, 0u);
  g_dect_reset = 1u;
#endif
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
  g_status = 1u;

  while (svk_power_now_ticks() < (uint32_t)(((uint64_t)BUS_SCAN_AT_MS * SVK_RTCC_HZ) / 1000u)) {
  }
  g_scan_ms = (uint32_t)(((uint64_t)svk_power_now_ticks() * 1000u) / SVK_RTCC_HZ);
  g_status = 2u;

  /* 1. I2C1 (MSP430 bus). */
  CMU_ClockEnable(SVK_KEYPAD_I2C_CLK, true);
  GPIO_PinModeSet(SVK_KEYPAD_SDA_PORT, SVK_KEYPAD_SDA_PIN, gpioModeWiredAnd, 1u);
  GPIO_PinModeSet(SVK_KEYPAD_SCL_PORT, SVK_KEYPAD_SCL_PIN, gpioModeWiredAnd, 1u);
  SVK_KEYPAD_I2C->ROUTELOC0 = SVK_KEYPAD_LOC_SDA | SVK_KEYPAD_LOC_SCL;
  SVK_KEYPAD_I2C->ROUTEPEN = I2C_ROUTEPEN_SDAPEN | I2C_ROUTEPEN_SCLPEN;
  I2C_Init_TypeDef i2c1_init = I2C_INIT_DEFAULT;
  i2c1_init.freq = I2C_FREQ_STANDARD_MAX;
  I2C_Init(SVK_KEYPAD_I2C, &i2c1_init);
  SVK_KEYPAD_I2C->CMD = I2C_CMD_ABORT;
  i2c_scan(SVK_KEYPAD_I2C, g_i2c1);

  /* 2. I2C0 (LED/NFC bus): is31_init() latches the rail ON and sets up I2C0. */
  (void)is31_init();
  i2c_scan(SVK_LED_I2C, g_i2c0);
  is31_set_rail(false);

  /* 3. USART0 SPI: Si4463 nSEL and GD25Q128 CS# are HIGH after their drivers ran. */
  g_spi_base = spi4(0x00u);
  ext_flash_wake();
  GPIO_PinOutClear(SVK_FLASH_CS_PORT, SVK_FLASH_CS_PIN);
  g_spi_ctrl = spi4(0x9Fu);   /* expect FF C8 40 18 */
  GPIO_PinOutSet(SVK_FLASH_CS_PORT, SVK_FLASH_CS_PIN);
  ext_flash_sleep();
  for (uint32_t i = 0u; i < N_CS; i++) {
    const GPIO_Port_TypeDef port = (GPIO_Port_TypeDef)k_cs[i].port;
    GPIO_PinModeSet(port, k_cs[i].pin, gpioModePushPull, 0u);
    wait_ms(1u);
    g_spi_zero[i] = spi4(0x00u);
    GPIO_PinModeSet(port, k_cs[i].pin, gpioModeDisabled, 0u);   /* never drive HIGH: PD14/PF2/PF3 */
    wait_ms(1u);
    GPIO_PinModeSet(port, k_cs[i].pin, gpioModePushPull, 0u);
    wait_ms(1u);
    g_spi_9f[i] = spi4(0x9Fu);
    GPIO_PinModeSet(port, k_cs[i].pin, gpioModeDisabled, 0u);
  }

  g_status = 3u;
  for (;;) {
    svk_power_sleep_ms(1000u);
  }
}
