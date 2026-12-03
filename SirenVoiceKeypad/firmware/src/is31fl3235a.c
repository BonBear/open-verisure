#include "is31fl3235a.h"

#include <string.h>

#include "board.h"
#include "em_cmu.h"
#include "em_gpio.h"
#include "em_i2c.h"
#include "power.h"

#define IS31_I2C_TIMEOUT 50000u

static bool i2c0_write(uint8_t addr7, const uint8_t *buf, uint16_t len)
{
  I2C_TransferSeq_TypeDef seq;
  memset(&seq, 0, sizeof(seq));
  seq.addr  = (uint16_t)(addr7 << 1);
  seq.flags = I2C_FLAG_WRITE;
  /* emlib I2C_TransferSeq_TypeDef takes non-const data pointer even for WRITE. */
  seq.buf[0].data = (uint8_t *)(uintptr_t)buf;
  seq.buf[0].len  = len;

  I2C_TransferReturn_TypeDef st = I2C_TransferInit(SVK_LED_I2C, &seq);
  uint32_t guard = IS31_I2C_TIMEOUT;
  while (st == i2cTransferInProgress && guard-- > 0u) {
    st = I2C_Transfer(SVK_LED_I2C);
  }
  if (st == i2cTransferInProgress) {
    SVK_LED_I2C->CMD = I2C_CMD_ABORT;
    return false;
  }
  return st == i2cTransferDone;
}

static bool write_reg(uint8_t addr7, uint8_t reg, uint8_t val)
{
  uint8_t buf[2] = { reg, val };
  return i2c0_write(addr7, buf, sizeof(buf));
}

static bool init_one(uint8_t addr7)
{
  uint8_t ctrl[1u + IS31_NUM_CHANNELS];
  ctrl[0] = IS31_REG_CTRL_BASE;
  memset(&ctrl[1], 0x01u, IS31_NUM_CHANNELS);

  if (!write_reg(addr7, IS31_REG_SHUTDOWN, 0x01u)) {
    return false;
  }
  if (!write_reg(addr7, IS31_REG_FREQ, 0x01u)) {
    return false;
  }
  if (!i2c0_write(addr7, ctrl, sizeof(ctrl))) {
    return false;
  }
  return write_reg(addr7, IS31_REG_UPDATE, 0x00u);
}

static void wait_ms(uint32_t ms)
{
  const uint32_t t0 = svk_power_now_ticks();
  const uint32_t ticks = (uint32_t)(((uint64_t)ms * SVK_RTCC_HZ + 999u) / 1000u);
  while ((svk_power_now_ticks() - t0) < ticks) {
    /* busy wait using exact 1024 Hz RTCC ticks */
  }
}

void is31_set_sdb(bool enable)
{
  CMU_ClockEnable(cmuClock_GPIO, true);
  GPIO_PinModeSet(SVK_LED_SDB_PORT, SVK_LED_SDB_PIN, gpioModePushPull, enable ? 1u : 0u);
}

void is31_set_rail(bool enable)
{
  CMU_ClockEnable(cmuClock_GPIO, true);
  if (enable) {
    /* 20 ms HIGH pulse on PB15 latches LED/aux rail ON, then release to Hi-Z. */
    GPIO_PinModeSet(SVK_LED_RAIL_ON_PORT, SVK_LED_RAIL_ON_PIN, gpioModePushPull, 1u);
    wait_ms(20u);
    GPIO_PinModeSet(SVK_LED_RAIL_ON_PORT, SVK_LED_RAIL_ON_PIN, gpioModeDisabled, 0u);
    wait_ms(40u);
  } else {
    /* Reset I2C0 and Hi-Z SDA/SCL before dropping the rail to avoid back-powering
     * and prevent I2C0 from latching BUSY across rail power cycles. */
    CMU_ClockEnable(SVK_LED_I2C_CLK, true);
    I2C_Reset(SVK_LED_I2C);
    GPIO_PinModeSet(SVK_LED_SDA_PORT, SVK_LED_SDA_PIN, gpioModeDisabled, 0u);
    GPIO_PinModeSet(SVK_LED_SCL_PORT, SVK_LED_SCL_PIN, gpioModeDisabled, 0u);
    /* Drop SDB first, then 20 ms LOW pulse on PC9 latches rail OFF (-723 uA). */
    is31_set_sdb(false);
    GPIO_PinModeSet(SVK_LED_RAIL_OFF_PORT, SVK_LED_RAIL_OFF_PIN, gpioModePushPull, 0u);
    wait_ms(20u);
    GPIO_PinModeSet(SVK_LED_RAIL_OFF_PORT, SVK_LED_RAIL_OFF_PIN, gpioModeDisabled, 0u);
  }
}

bool is31_init(void)
{
  CMU_ClockEnable(cmuClock_GPIO, true);
  CMU_ClockEnable(SVK_LED_I2C_CLK, true);

  /* Ensure latched LED rail is ON (handles warm reset after is31_set_rail(false)). */
  is31_set_rail(true);

  /* Drive shared SDB / LED rail enable (PB13) HIGH and allow ~40 ms startup settle. */
  GPIO_PinModeSet(SVK_LED_SDB_PORT, SVK_LED_SDB_PIN, gpioModePushPull, 1u);
  wait_ms(40u);

  I2C_Reset(SVK_LED_I2C);
  GPIO_PinModeSet(SVK_LED_SDA_PORT, SVK_LED_SDA_PIN, gpioModeWiredAnd, 1u);
  GPIO_PinModeSet(SVK_LED_SCL_PORT, SVK_LED_SCL_PIN, gpioModeWiredAnd, 1u);

  SVK_LED_I2C->ROUTELOC0 = SVK_LED_LOC_SDA | SVK_LED_LOC_SCL;
  SVK_LED_I2C->ROUTEPEN  = I2C_ROUTEPEN_SDAPEN | I2C_ROUTEPEN_SCLPEN;

  I2C_Init_TypeDef init = I2C_INIT_DEFAULT;
  init.freq = I2C_FREQ_FAST_MAX;
  I2C_Init(SVK_LED_I2C, &init);
  SVK_LED_I2C->CMD = I2C_CMD_ABORT;

  const bool ok_main = init_one(SVK_LED_ADDR_MAIN);
  const bool ok_keys = init_one(SVK_LED_ADDR_KEYS);
  return ok_main && ok_keys;
}

bool is31_set_pwm(uint8_t addr7, uint8_t out_1_to_28, uint8_t pwm)
{
  if (out_1_to_28 < 1u || out_1_to_28 > IS31_NUM_CHANNELS) {
    return false;
  }
  return write_reg(addr7, (uint8_t)(IS31_REG_PWM_BASE + (out_1_to_28 - 1u)), pwm);
}

bool is31_update(uint8_t addr7)
{
  return write_reg(addr7, IS31_REG_UPDATE, 0x00u);
}

bool is31_shutdown(uint8_t addr7, bool enable_normal)
{
  return write_reg(addr7, IS31_REG_SHUTDOWN, enable_normal ? 0x01u : 0x00u);
}

bool is31_reset(uint8_t addr7)
{
  return write_reg(addr7, IS31_REG_RESET, 0x00u);
}
