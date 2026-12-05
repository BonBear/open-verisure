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
#include "power.h"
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

/* Write a framed command, read rx_len bytes back and verify the reply CRC. */
static bool msp_body(const uint8_t *body, size_t body_len, uint8_t *rx, uint16_t rx_len)
{
  uint8_t frame[8];
  const size_t n = msp430_build_frame(frame, sizeof(frame), body, body_len);
  return n != 0u && i2c1_xfer(frame, (uint16_t)n, NULL, 0u) && i2c1_xfer(NULL, 0u, rx, rx_len) &&
         msp430_verify_frame(rx, rx_len);
}

/* Busy wait on the RTCC (EM0; boot only). */
static void wait_ms(uint32_t ms)
{
  const uint32_t t0 = svk_power_now_ticks();
  const uint32_t ticks = (uint32_t)(((uint64_t)ms * SVK_RTCC_HZ + 999u) / 1000u) + 1u;
  while ((svk_power_now_ticks() - t0) < ticks) {
  }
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

  /* Stock boot sequence (Saleae 20261202_172631): 01 until ready, 03 04 09 0C 01 07 05 02 1B 1A. */
  static const uint8_t b01[2] = { 0x01u, 0x01u };
  static const uint8_t b03[2] = { 0x03u, 0x01u };
  static const uint8_t b04[32] = {
    0x04u, 0x10u, 0x14u, 0x00u, 0x4Du, 0x01u, 0x20u, 0x00u, 0x00u, 0x04u, 0xFAu, 0x00u,
    0xE0u, 0x01u, 0x28u, 0x14u, 0x05u, 0x05u, 0x08u, 0x07u, 0x0Au, 0x64u, 0x03u, 0x02u,
    0x0Au, 0x02u, 0x03u, 0x02u, 0x03u, 0xFEu, 0x03u, 0x03u
  };
  static const uint8_t b09[2] = { 0x09u, 0x01u };
  static const uint8_t b0c[2] = { 0x0Cu, 0x01u };
  static const uint8_t b07[4] = { 0x07u, 0x02u, 0x00u, 0x00u };
  static const uint8_t b05[4] = { 0x05u, 0x02u, 0x01u, 0x00u };
  static const uint8_t b02[4] = { 0x02u, 0x02u, 0xFFu, 0xFFu };
  static const uint8_t b1b[4] = { 0x1Bu, 0x02u, 0x01u, 0x00u };
  static const uint8_t b1a[4] = { 0x1Au, 0x02u, 0x01u, 0x00u };
  uint8_t rx[34];
  bool up = false;

  for (uint32_t tries = 0u; tries < 40u; tries++) {
    if (msp_body(b01, sizeof(b01), rx, 28u) && rx[11] != 0xFFu) {
      up = true;
      break;
    }
    wait_ms(50u);
  }
  if (!up) {
    return false;
  }
  (void)msp_body(b03, sizeof(b03), rx, 34u);
  /* The 04 frame is 34 bytes with its CRC, longer than msp_body's frame buffer. */
  {
    uint8_t f04[34];
    const size_t n = msp430_build_frame(f04, sizeof(f04), b04, sizeof(b04));
    (void)(n == sizeof(f04) && i2c1_xfer(f04, (uint16_t)n, NULL, 0u) && i2c1_xfer(NULL, 0u, rx, 6u));
  }
  (void)msp_body(b09, sizeof(b09), rx, 8u);
  (void)msp_body(b0c, sizeof(b0c), rx, 7u);
  (void)msp_body(b01, sizeof(b01), rx, 28u);
  (void)msp_body(b07, sizeof(b07), rx, 4u);
  (void)msp_body(b05, sizeof(b05), rx, 4u);
  (void)msp_body(b02, sizeof(b02), rx, 6u);
  wait_ms(67u);   /* stock gap before 1B */
  (void)msp_body(b1b, sizeof(b1b), rx, 4u);
  (void)msp_body(b1a, sizeof(b1a), rx, 4u);

  /* Sensing starts only after ~3 s without 02 polls, then 15 01, 17 02 00 00 and one 18 sweep
   * (bench 2026-12-04, 10/10 cold boots). */
  wait_ms(3000u);
  static const uint8_t b15[2] = { 0x15u, 0x01u };
  static const uint8_t b17[4] = { 0x17u, 0x02u, 0x00u, 0x00u };
  (void)msp_body(b15, sizeof(b15), rx, 30u);
  (void)msp_body(b17, sizeof(b17), rx, 4u);
  for (int32_t y = 7; y >= 0; y--) {
    for (uint32_t x = 0u; x < 24u; x++) {
      const uint8_t b18[4] = { 0x18u, 0x02u, (uint8_t)x, (uint8_t)y };
      (void)msp_body(b18, sizeof(b18), rx, 9u);
    }
  }
  return true;
}

bool msp430_keypad_scan_stream_off(void)
{
  /* 05 02 00 00 stops the periodic 0020 scan-ready stream; touches still raise 0040/0008/0010.
   * Every unread event keeps a ~25 mA load on (bench 2026-12-05), so poll 02 promptly. */
  static const uint8_t b05_off[4] = { 0x05u, 0x02u, 0x00u, 0x00u };
  uint8_t ack[4];
  return msp_body(b05_off, sizeof(b05_off), ack, sizeof(ack));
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
