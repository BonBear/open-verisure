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

/* Pure helper (host-testable): verify ISO 14443A CL1 4-byte UID + BCC byte. */
bool nfc_verify_uid_bcc(const uint8_t cl1[5]);

/* Hardware driver (assumes I2C0 and PB13/PB15 rail are enabled via is31_init()). */
bool nfc_init(uint8_t *version_out);
bool nfc_standby(void);
bool nfc_poll_uid4(uint8_t uid_out[4]);

#endif /* SVK_NFC_H */
