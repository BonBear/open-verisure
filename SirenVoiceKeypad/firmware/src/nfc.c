#include "nfc.h"

#include <string.h>

bool nfc_verify_uid_bcc(const uint8_t cl[5])
{
  if (cl == (const uint8_t *)0) {
    return false;
  }
  const uint8_t bcc = (uint8_t)(cl[0] ^ cl[1] ^ cl[2] ^ cl[3]);
  return bcc == cl[4];
}

bool nfc_parse_cl1(const uint8_t cl1[5], uint8_t sak1, nfc_tag_t *tag, bool *need_cl2)
{
  if (cl1 == (const uint8_t *)0 || tag == (nfc_tag_t *)0 || need_cl2 == (bool *)0) {
    return false;
  }
  if (!nfc_verify_uid_bcc(cl1)) {
    return false;
  }
  if (cl1[0] == NFC_CASCADE_TAG) {
    if ((sak1 & NFC_SAK_CASCADE_BIT) == 0u) {
      return false;
    }
    *need_cl2 = true;
    return true;
  }
  if ((sak1 & NFC_SAK_CASCADE_BIT) != 0u) {
    return false;
  }
  memcpy(tag->uid, cl1, 4u);
  tag->uid_len = 4u;
  tag->sak     = sak1;
  *need_cl2    = false;
  return true;
}

bool nfc_parse_cl2(const uint8_t cl1[5], const uint8_t cl2[5], uint8_t sak2, nfc_tag_t *tag)
{
  if (cl1 == (const uint8_t *)0 || cl2 == (const uint8_t *)0 || tag == (nfc_tag_t *)0) {
    return false;
  }
  if (cl1[0] != NFC_CASCADE_TAG || !nfc_verify_uid_bcc(cl1) || !nfc_verify_uid_bcc(cl2)) {
    return false;
  }
  /* Reject 10-byte triple-size UIDs (cascade tag in CL2 or SAK cascade bit still set). */
  if (cl2[0] == NFC_CASCADE_TAG || (sak2 & NFC_SAK_CASCADE_BIT) != 0u) {
    return false;
  }
  memcpy(&tag->uid[0], &cl1[1], 3u);
  memcpy(&tag->uid[3], &cl2[0], 4u);
  tag->uid_len = 7u;
  tag->sak     = sak2;
  return true;
}

volatile nfc_diag_t g_nfc_diag;

#ifndef HOST_TEST

#include "board.h"
#include "em_i2c.h"
#include "power.h"

#define NFC_I2C_TIMEOUT 50000u

static void nfc_wait_ms(uint32_t ms)
{
  const uint32_t t0 = svk_power_now_ticks();
  /* Add +1 tick to guarantee at least ms elapsed regardless of RTCC tick phase. */
  const uint32_t ticks = (uint32_t)(((uint64_t)ms * SVK_RTCC_HZ + 999u) / 1000u) + 1u;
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

static bool nfc_set_rf_field(bool enable)
{
  uint8_t drv = 0x86u;
  if (!nfc_read_reg(NFC_REG_DRV_MOD, &drv)) {
    if (enable) {
      return false;
    }
    return nfc_write_reg(NFC_REG_DRV_MOD, 0x86u);
  }
  if (enable) {
    drv |= NFC_DRV_MOD_TX_EN;
  } else {
    drv = (uint8_t)(drv & ~NFC_DRV_MOD_TX_EN);
  }
  return nfc_write_reg(NFC_REG_DRV_MOD, drv);
}

static bool nfc_transceive(const uint8_t *tx, size_t tx_len, uint8_t tx_bits,
                           uint8_t crc_mode, uint8_t *rx, size_t rx_cap,
                           size_t *rx_len_out)
{
  if (!nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_IDLE) ||
      !nfc_write_reg(NFC_REG_FIFO_CTRL, NFC_FIFO_CTRL_FLUSH) ||
      !nfc_write_reg(NFC_REG_IRQ0, 0x7Fu) ||
      !nfc_write_reg(NFC_REG_IRQ1, 0x7Fu) ||
      !nfc_write_reg(NFC_REG_RX_BIT_CTRL, 0x00u) ||
      !nfc_write_reg(NFC_REG_TX_CRC, crc_mode) ||
      !nfc_write_reg(NFC_REG_RX_CRC, crc_mode) ||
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

  /* Wait up to ~4 ms (5 ticks at 1024 Hz) for RxIRQ, IdleIRQ, or ErrIRQ. */
  const uint32_t t0 = svk_power_now_ticks();
  uint8_t irq0 = 0u;
  while ((svk_power_now_ticks() - t0) < 5u) {
    if (!nfc_read_reg(NFC_REG_IRQ0, &irq0)) {
      return false;
    }
    if ((irq0 & (NFC_IRQ0_IDLE | NFC_IRQ0_RX | NFC_IRQ0_ERR)) != 0u) {
      break;
    }
  }
  (void)nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_IDLE);

  uint8_t err = 0u;
  uint8_t rx_bit_ctrl = 0u;
  uint8_t flen = 0u;
  (void)nfc_read_reg(NFC_REG_ERROR, &err);
  (void)nfc_read_reg(NFC_REG_RX_BIT_CTRL, &rx_bit_ctrl);
  (void)nfc_read_reg(NFC_REG_FIFO_LEN, &flen);
  g_nfc_diag.irq0        = irq0;
  g_nfc_diag.err         = err;
  g_nfc_diag.rx_bit_ctrl = rx_bit_ctrl;
  g_nfc_diag.flen        = flen;

  if ((irq0 & NFC_IRQ0_RX) == 0u || (err & NFC_ERR_MASK) != 0u ||
      (rx_bit_ctrl & 0x07u) != 0u || flen == 0u || flen > rx_cap) {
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

  if (!nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_IDLE) ||
      !nfc_write_reg(NFC_REG_IRQ0, 0x7Fu) ||
      !nfc_write_reg(NFC_REG_IRQ1, 0x7Fu) ||
      !nfc_write_reg(NFC_REG_FIFO_CTRL, NFC_FIFO_CTRL_FLUSH) ||
      !nfc_write_reg(NFC_REG_FIFO_DATA, 0x00u) ||
      !nfc_write_reg(NFC_REG_FIFO_DATA, 0x00u) ||
      !nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_LOAD_PROTOCOL)) {
    return false;
  }

  /* LoadProtocol asserts IdleIRQ (0x10) on completion; poll up to ~10 ms. */
  const uint32_t t0 = svk_power_now_ticks();
  uint8_t irq0 = 0u;
  while ((svk_power_now_ticks() - t0) < 12u) {
    if (!nfc_read_reg(NFC_REG_IRQ0, &irq0)) {
      return false;
    }
    if ((irq0 & (NFC_IRQ0_IDLE | NFC_IRQ0_ERR)) != 0u) {
      break;
    }
  }
  uint8_t err = 0u;
  if ((irq0 & NFC_IRQ0_IDLE) == 0u || (irq0 & NFC_IRQ0_ERR) != 0u ||
      !nfc_read_reg(NFC_REG_ERROR, &err) || (err & NFC_ERR_MASK) != 0u) {
    return false;
  }

  /* Keep 13.56 MHz RF field OFF until nfc_poll_tag() is explicitly called. */
  return nfc_set_rf_field(false) &&
         nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_IDLE);
}

bool nfc_standby(void)
{
  (void)nfc_set_rf_field(false);
  return nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_STANDBY);
}

bool nfc_poll_tag(nfc_tag_t *tag_out)
{
  if (tag_out == NULL) {
    return false;
  }

  /* Wake from Standby and wait >= 3 ms for the 27.12 MHz XTAL to stabilize. */
  if (!nfc_write_reg(NFC_REG_COMMAND, NFC_CMD_IDLE)) {
    return false;
  }
  nfc_wait_ms(3u);

  g_nfc_diag.polls++;
  g_nfc_diag.stage = 1u;

  /* Turn 13.56 MHz RF field ON and wait >= 10 ms tag power-up guard (covers MIFARE Classic). */
  if (!nfc_set_rf_field(true)) {
    return false;
  }
  uint8_t drv = 0u;
  if (nfc_read_reg(NFC_REG_DRV_MOD, &drv)) {
    g_nfc_diag.drv_mod = drv;
  }
  nfc_wait_ms(10u);

  nfc_tag_t tag;
  memset(&tag, 0, sizeof(tag));
  bool found = false;
  size_t rx_len = 0u;

  /* 1. WUPA (0x52, 7-bit short frame, CRC off) -> 2-byte ATQA.
   * Retry once after +5 ms if the first WUPA saw tag activity (RxIRQ/ErrIRQ)
   * while a slower tag's charge pump was still settling. */
  const uint8_t wupa = 0x52u;
  uint8_t atqa[4];
  bool wupa_ok = nfc_transceive(&wupa, 1u, 7u, NFC_CRC_OFF, atqa, sizeof(atqa), &rx_len) &&
                 rx_len == 2u;
  if (!wupa_ok && (g_nfc_diag.irq0 & (NFC_IRQ0_RX | NFC_IRQ0_ERR)) != 0u) {
    nfc_wait_ms(5u);
    wupa_ok = nfc_transceive(&wupa, 1u, 7u, NFC_CRC_OFF, atqa, sizeof(atqa), &rx_len) &&
              rx_len == 2u;
  }
  if (wupa_ok) {
    tag.atqa[0] = atqa[0];
    tag.atqa[1] = atqa[1];
    g_nfc_diag.stage = 2u;

    /* 2. Anticollision CL1 (0x93 0x20, CRC off) -> 5-byte UID/CT + BCC. */
    static const uint8_t anticoll_cl1[2] = { 0x93u, 0x20u };
    uint8_t cl1[8];
    if (nfc_transceive(anticoll_cl1, sizeof(anticoll_cl1), 0u, NFC_CRC_OFF,
                       cl1, sizeof(cl1), &rx_len) &&
        rx_len == 5u && nfc_verify_uid_bcc(cl1)) {
      g_nfc_diag.stage = 3u;
      /* 3. Select CL1 (0x93 0x70 + 5 bytes, CRC on) -> 1-byte SAK. */
      uint8_t sel_cl1[7];
      sel_cl1[0] = 0x93u;
      sel_cl1[1] = 0x70u;
      memcpy(&sel_cl1[2], cl1, 5u);
      uint8_t sak_buf[4];
      bool need_cl2 = false;
      if (nfc_transceive(sel_cl1, sizeof(sel_cl1), 0u, NFC_CRC_ON,
                         sak_buf, sizeof(sak_buf), &rx_len) &&
          rx_len == 1u && nfc_parse_cl1(cl1, sak_buf[0], &tag, &need_cl2)) {
        if (!need_cl2) {
          g_nfc_diag.stage = 6u;
          found = true;
        } else {
          g_nfc_diag.stage = 4u;
          /* 4. Anticollision CL2 (0x95 0x20, CRC off) -> 5-byte UID3..6 + BCC. */
          static const uint8_t anticoll_cl2[2] = { 0x95u, 0x20u };
          uint8_t cl2[8];
          if (nfc_transceive(anticoll_cl2, sizeof(anticoll_cl2), 0u, NFC_CRC_OFF,
                             cl2, sizeof(cl2), &rx_len) &&
              rx_len == 5u && nfc_verify_uid_bcc(cl2)) {
            g_nfc_diag.stage = 5u;
            /* 5. Select CL2 (0x95 0x70 + 5 bytes, CRC on) -> 1-byte SAK. */
            uint8_t sel_cl2[7];
            sel_cl2[0] = 0x95u;
            sel_cl2[1] = 0x70u;
            memcpy(&sel_cl2[2], cl2, 5u);
            if (nfc_transceive(sel_cl2, sizeof(sel_cl2), 0u, NFC_CRC_ON,
                               sak_buf, sizeof(sak_buf), &rx_len) &&
                rx_len == 1u && nfc_parse_cl2(cl1, cl2, sak_buf[0], &tag)) {
              g_nfc_diag.stage = 6u;
              found = true;
            }
          }
        }
      }
    }
  }

  /* Always turn RF field OFF immediately after poll (resets PICC without HLTA). */
  (void)nfc_set_rf_field(false);
  if (found) {
    *tag_out = tag;
  }
  return found;
}

#endif /* !HOST_TEST */
