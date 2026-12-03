#include "nfc.h"

bool nfc_verify_uid_bcc(const uint8_t cl1[5])
{
  if (cl1 == (const uint8_t *)0) {
    return false;
  }
  const uint8_t bcc = (uint8_t)(cl1[0] ^ cl1[1] ^ cl1[2] ^ cl1[3]);
  return bcc == cl1[4];
}

#ifndef HOST_TEST

#include <string.h>

#include "board.h"
#include "em_i2c.h"
#include "power.h"

#define NFC_I2C_TIMEOUT 50000u

static void nfc_wait_ms(uint32_t ms)
{
  const uint32_t t0 = svk_power_now_ticks();
  const uint32_t ticks = (uint32_t)(((uint64_t)ms * SVK_RTCC_HZ + 999u) / 1000u);
  while ((svk_power_now_ticks() - t0) < ticks) {
  }
}

static bool nfc_read_reg(uint8_t reg, uint8_t *val_out)
{
  I2C_TransferSeq_TypeDef seq;
  memset(&seq, 0, sizeof(seq));
  seq.addr        = (uint16_t)(SVK_NFC_I2C_ADDR << 1);
  seq.flags       = I2C_FLAG_WRITE_READ;
  seq.buf[0].data = &reg;
  seq.buf[0].len  = 1u;
  seq.buf[1].data = val_out;
  seq.buf[1].len  = 1u;

  I2C_TransferReturn_TypeDef st = I2C_TransferInit(SVK_NFC_I2C, &seq);
  for (uint32_t g = NFC_I2C_TIMEOUT; st == i2cTransferInProgress && g-- > 0u; ) {
    st = I2C_Transfer(SVK_NFC_I2C);
  }
  if (st == i2cTransferInProgress) {
    SVK_NFC_I2C->CMD = I2C_CMD_ABORT;
    return false;
  }
  return st == i2cTransferDone;
}

static bool nfc_write_reg(uint8_t reg, uint8_t val)
{
  uint8_t buf[2] = { reg, val };
  I2C_TransferSeq_TypeDef seq;
  memset(&seq, 0, sizeof(seq));
  seq.addr        = (uint16_t)(SVK_NFC_I2C_ADDR << 1);
  seq.flags       = I2C_FLAG_WRITE;
  seq.buf[0].data = buf;
  seq.buf[0].len  = sizeof(buf);

  I2C_TransferReturn_TypeDef st = I2C_TransferInit(SVK_NFC_I2C, &seq);
  for (uint32_t g = NFC_I2C_TIMEOUT; st == i2cTransferInProgress && g-- > 0u; ) {
    st = I2C_Transfer(SVK_NFC_I2C);
  }
  if (st == i2cTransferInProgress) {
    SVK_NFC_I2C->CMD = I2C_CMD_ABORT;
    return false;
  }
  return st == i2cTransferDone;
}

static bool nfc_transceive(const uint8_t *tx, size_t tx_len, uint8_t tx_bits,
                           uint8_t *rx, size_t rx_cap, size_t *rx_len_out)
{
  if (!nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_IDLE) ||
      !nfc_write_reg(NFC_REG_FIFO_CTRL, 0xB0u) ||
      !nfc_write_reg(NFC_REG_IRQ0, 0x7Fu) ||
      !nfc_write_reg(NFC_REG_IRQ1, 0x7Fu) ||
      !nfc_write_reg(NFC_REG_TX_DATA_NUM, (uint8_t)(0x08u | (tx_bits & 0x07u)))) {
    return false;
  }
  for (size_t i = 0u; i < tx_len; i++) {
    if (!nfc_write_reg(NFC_REG_FIFO_DATA, tx[i])) {
      return false;
    }
  }
  if (!nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_TRANSCEIVE)) {
    return false;
  }

  /* Wait up to 12 ms for RxIRQ (bit 2) or IdleIRQ (bit 4). */
  const uint32_t t0 = svk_power_now_ticks();
  uint8_t irq0 = 0u;
  while ((svk_power_now_ticks() - t0) < 13u) {
    if (!nfc_read_reg(NFC_REG_IRQ0, &irq0)) {
      return false;
    }
    if ((irq0 & 0x14u) != 0u) {
      break;
    }
  }
  (void)nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_IDLE);

  uint8_t err = 0u;
  uint8_t flen = 0u;
  if ((irq0 & 0x04u) == 0u || !nfc_read_reg(NFC_REG_ERROR, &err) || (err & 0x07u) != 0u ||
      !nfc_read_reg(NFC_REG_FIFO_LEN, &flen) || flen == 0u || flen > rx_cap) {
    return false;
  }
  for (size_t i = 0u; i < flen; i++) {
    if (!nfc_read_reg(NFC_REG_FIFO_DATA, &rx[i])) {
      return false;
    }
  }
  *rx_len_out = flen;
  return true;
}

bool nfc_init(uint8_t *version_out)
{
  /* Allow CLRC66303 oscillator/POR settle after rail enable (observed ~20 ms). */
  nfc_wait_ms(25u);

  uint8_t ver = 0u;
  if (!nfc_read_reg(NFC_REG_VERSION, &ver)) {
    return false;
  }
  if (version_out != NULL) {
    *version_out = ver;
  }
  if (ver == 0x00u || ver == 0xFFu) {
    return false;
  }

  /* Soft-reset, then load built-in ISO 14443A 106 kbps TX/RX protocol (0x00, 0x00). */
  if (!nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_SOFT_RESET)) {
    return false;
  }
  nfc_wait_ms(10u);

  if (!nfc_write_reg(NFC_REG_FIFO_CTRL, 0xB0u) ||
      !nfc_write_reg(NFC_REG_FIFO_DATA, 0x00u) ||
      !nfc_write_reg(NFC_REG_FIFO_DATA, 0x00u) ||
      !nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_LOAD_PROTOCOL)) {
    return false;
  }
  nfc_wait_ms(5u);

  /* Keep 13.56 MHz RF field OFF until nfc_poll_uid4() is explicitly called. */
  return nfc_write_reg(NFC_REG_DRV_MOD, 0x86u) &&
         nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_IDLE);
}

bool nfc_standby(void)
{
  (void)nfc_write_reg(NFC_REG_DRV_MOD, 0x86u);
  return nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_STANDBY);
}

bool nfc_poll_uid4(uint8_t uid_out[4])
{
  if (uid_out == NULL) {
    return false;
  }

  /* Turn RF field ON, disable TX/RX CRC for REQA & Anticollision CL1. */
  if (!nfc_write_reg(NFC_REG_TX_CRC, 0x18u) ||
      !nfc_write_reg(NFC_REG_RX_CRC, 0x18u) ||
      !nfc_write_reg(NFC_REG_DRV_MOD, 0x8Eu)) {
    return false;
  }
  nfc_wait_ms(5u);  /* tag power-up guard */

  bool found = false;
  const uint8_t reqa = 0x26u;
  uint8_t atqa[4];
  size_t rx_len = 0u;
  if (nfc_transceive(&reqa, 1u, 7u, atqa, sizeof(atqa), &rx_len) && rx_len == 2u) {
    static const uint8_t anticoll[2] = { 0x93u, 0x20u };
    uint8_t cl1[8];
    if (nfc_transceive(anticoll, sizeof(anticoll), 0u, cl1, sizeof(cl1), &rx_len) &&
        rx_len == 5u && nfc_verify_uid_bcc(cl1)) {
      memcpy(uid_out, cl1, 4u);
      found = true;
    }
  }

  /* Always turn RF field OFF immediately after poll. */
  (void)nfc_write_reg(NFC_REG_DRV_MOD, 0x86u);
  return found;
}

#endif /* !HOST_TEST */
