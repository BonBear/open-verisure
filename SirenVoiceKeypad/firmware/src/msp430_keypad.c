#include "msp430_keypad.h"

#include <string.h>

uint16_t msp430_crc16(const uint8_t *data, size_t len)
{
  uint32_t crc = 0xFFFFFFFFu;

  for (size_t i = 0u; i < len; i++) {
    crc ^= ((uint32_t)data[i] << 24);
    for (uint8_t b = 0u; b < 8u; b++) {
      if ((crc & 0x80000000u) != 0u) {
        crc = (crc << 1) ^ 0x04C11DB7u;
      } else {
        crc <<= 1;
      }
    }
  }
  return (uint16_t)(crc & 0xFFFFu);
}

size_t msp430_build_frame(uint8_t *out, size_t out_cap, const uint8_t *body, size_t body_len)
{
  if (out == NULL || body == NULL || body_len == 0u || out_cap < 2u || body_len > out_cap - 2u) {
    return 0u;
  }
  memcpy(out, body, body_len);
  const uint16_t crc = msp430_crc16(body, body_len);
  out[body_len]      = (uint8_t)(crc & 0xFFu);
  out[body_len + 1u] = (uint8_t)(crc >> 8);
  return body_len + 2u;
}

bool msp430_verify_frame(const uint8_t *frame, size_t frame_len)
{
  if (frame == NULL || frame_len < 4u) {
    return false;
  }
  const uint16_t calc = msp430_crc16(frame, frame_len - 2u);
  const uint16_t got  = (uint16_t)((uint16_t)frame[frame_len - 2u] |
                                   ((uint16_t)frame[frame_len - 1u] << 8));
  return calc == got;
}

bool msp430_parse_key_mask(const uint8_t rx[6], uint16_t *mask_out)
{
  if (rx == NULL || mask_out == NULL) {
    return false;
  }
  if (rx[0] != 0x02u || rx[1] != 0x01u || !msp430_verify_frame(rx, 6u)) {
    return false;
  }
  *mask_out = (uint16_t)((uint16_t)rx[2] | ((uint16_t)rx[3] << 8));
  return true;
}

#ifndef HOST_TEST

#include "board.h"
#include "em_cmu.h"
#include "em_gpio.h"
#include "em_i2c.h"

#define MSP430_I2C_TIMEOUT 50000u

static bool i2c1_xfer(uint8_t *tx, uint16_t tx_len, uint8_t *rx, uint16_t rx_len)
{
  I2C_TransferSeq_TypeDef seq;
  memset(&seq, 0, sizeof(seq));
  seq.addr = (uint16_t)(SVK_KEYPAD_I2C_ADDR << 1);

  if (tx != NULL && tx_len > 0u && rx != NULL && rx_len > 0u) {
    seq.flags = I2C_FLAG_WRITE_READ;
    seq.buf[0].data = tx;
    seq.buf[0].len  = tx_len;
    seq.buf[1].data = rx;
    seq.buf[1].len  = rx_len;
  } else if (tx != NULL && tx_len > 0u) {
    seq.flags = I2C_FLAG_WRITE;
    seq.buf[0].data = tx;
    seq.buf[0].len  = tx_len;
  } else if (rx != NULL && rx_len > 0u) {
    seq.flags = I2C_FLAG_READ;
    seq.buf[0].data = rx;
    seq.buf[0].len  = rx_len;
  } else {
    return false;
  }

  I2C_TransferReturn_TypeDef st = I2C_TransferInit(SVK_KEYPAD_I2C, &seq);
  uint32_t guard = MSP430_I2C_TIMEOUT;
  while (st == i2cTransferInProgress && guard-- > 0u) {
    st = I2C_Transfer(SVK_KEYPAD_I2C);
  }
  if (st == i2cTransferInProgress) {
    SVK_KEYPAD_I2C->CMD = I2C_CMD_ABORT;
    return false;
  }
  return st == i2cTransferDone;
}

bool msp430_keypad_init(void)
{
  CMU_ClockEnable(cmuClock_GPIO, true);
  CMU_ClockEnable(SVK_KEYPAD_I2C_CLK, true);

  GPIO_PinModeSet(SVK_KEYPAD_SDA_PORT, SVK_KEYPAD_SDA_PIN, gpioModeWiredAnd, 1u);
  GPIO_PinModeSet(SVK_KEYPAD_SCL_PORT, SVK_KEYPAD_SCL_PIN, gpioModeWiredAnd, 1u);

  SVK_KEYPAD_I2C->ROUTELOC0 = SVK_KEYPAD_LOC_SDA | SVK_KEYPAD_LOC_SCL;
  SVK_KEYPAD_I2C->ROUTEPEN  = I2C_ROUTEPEN_SDAPEN | I2C_ROUTEPEN_SCLPEN;

  I2C_Init_TypeDef init = I2C_INIT_DEFAULT;
  init.freq = I2C_FREQ_STANDARD_MAX;
  I2C_Init(SVK_KEYPAD_I2C, &init);

  /* Enable touch sensing: stock init writes 05 02 01 00 1B 93 and reads 4-byte ack. */
  static const uint8_t body_enable[4] = { 0x05u, 0x02u, 0x01u, 0x00u };
  uint8_t cmd[6];
  uint8_t ack[4];
  const size_t n = msp430_build_frame(cmd, sizeof(cmd), body_enable, sizeof(body_enable));
  if (n != sizeof(cmd)) {
    return false;
  }
  if (!i2c1_xfer(cmd, (uint16_t)n, NULL, 0u)) {
    return false;
  }
  if (!i2c1_xfer(NULL, 0u, ack, sizeof(ack))) {
    return false;
  }
  return msp430_verify_frame(ack, sizeof(ack));
}

bool msp430_keypad_poll(uint16_t *mask_out)
{
  /* Stock poll command: 02 02 FF FF D1 C8 -> 6-byte response [02 01 lo hi crc_lo crc_hi]. */
  static const uint8_t body_poll[4] = { 0x02u, 0x02u, 0xFFu, 0xFFu };
  uint8_t cmd[6];
  uint8_t rx[6];
  const size_t n = msp430_build_frame(cmd, sizeof(cmd), body_poll, sizeof(body_poll));
  if (n != sizeof(cmd)) {
    return false;
  }
  if (!i2c1_xfer(cmd, (uint16_t)n, NULL, 0u)) {
    return false;
  }
  if (!i2c1_xfer(NULL, 0u, rx, sizeof(rx))) {
    return false;
  }
  return msp430_parse_key_mask(rx, mask_out);
}

#endif /* !HOST_TEST */
