/*
 * NXP 96403 (CLRC66303 / MFRC63003) 13.56 MHz ISO 14443A NFC/RFID driver
 * on shared I2C0 (PF4/PF5, 7-bit 0x28, shares PB13/PC9/PB15 rail with IS31FL3235A).
 */
#ifndef SVK_NFC_H
#define SVK_NFC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NFC_REG_COMMAND       0x00u
#define NFC_REG_FIFO_CTRL     0x02u
#define NFC_REG_FIFO_LEN      0x04u
#define NFC_REG_FIFO_DATA     0x05u
#define NFC_REG_IRQ0          0x06u
#define NFC_REG_IRQ1          0x07u
#define NFC_REG_ERROR         0x0Au
#define NFC_REG_RX_BIT_CTRL   0x0Cu
#define NFC_REG_DRV_MOD       0x28u
#define NFC_REG_TX_CRC        0x2Cu
#define NFC_REG_RX_CRC        0x2Du
#define NFC_REG_TX_DATA_NUM   0x2Eu
#define NFC_REG_VERSION       0x7Fu

#define NFC_CMD_IDLE          0x00u
#define NFC_CMD_TRANSCEIVE    0x07u
#define NFC_CMD_LOAD_PROTOCOL 0x0Du
#define NFC_CMD_SOFT_RESET    0x1Fu
#define NFC_CMD_STANDBY       0x80u

#define NFC_FIFO_CTRL_FLUSH   0xB0u  /* FIFOSize=1 (255-byte FIFO) + FlushFIFO */
#define NFC_IRQ0_ERR          0x02u
#define NFC_IRQ0_RX           0x04u
#define NFC_IRQ0_IDLE         0x10u
#define NFC_ERR_MASK          0x7Fu
#define NFC_DRV_MOD_TX_EN     0x08u
#define NFC_CRC_OFF           0x18u  /* ISO 14443A preset (0x6363), CRC disabled */
#define NFC_CRC_ON            0x19u  /* ISO 14443A preset (0x6363), CRC enabled */
#define NFC_CASCADE_TAG       0x88u
#define NFC_SAK_CASCADE_BIT   0x04u
#define NFC_UID_MAX_LEN       7u

typedef struct {
  uint8_t uid[NFC_UID_MAX_LEN];
  uint8_t uid_len;  /* 4 (single-size) or 7 (double-size) */
  uint8_t atqa[2];
  uint8_t sak;
} nfc_tag_t;

/* Pure helpers (host-testable): verify ISO 14443A BCC and decode CL1/CL2 UIDs. */
bool nfc_verify_uid_bcc(const uint8_t cl[5]);
bool nfc_parse_cl1(const uint8_t cl1[5], uint8_t sak1, nfc_tag_t *tag, bool *need_cl2);
bool nfc_parse_cl2(const uint8_t cl1[5], const uint8_t cl2[5], uint8_t sak2, nfc_tag_t *tag);

typedef struct {
  uint32_t polls;
  uint8_t  stage;       /* 0=idle, 1=wupa, 2=cl1, 3=sel1, 4=cl2, 5=sel2, 6=ok */
  uint8_t  drv_mod;     /* DrvMod (0x28) readback when RF field enabled */
  uint8_t  irq0;        /* last IRQ0 (0x06) */
  uint8_t  err;         /* last Error (0x0A) */
  uint8_t  rx_bit_ctrl; /* last RxBitCtrl (0x0C) */
  uint8_t  flen;        /* last FIFOLength (0x04) */
} nfc_diag_t;

extern volatile nfc_diag_t g_nfc_diag;

/* Hardware driver (assumes I2C0 and PB13/PB15 rail are enabled via is31_init()). */
bool nfc_init(uint8_t *version_out);
bool nfc_standby(void);
bool nfc_poll_tag(nfc_tag_t *tag_out);

#endif /* SVK_NFC_H */
