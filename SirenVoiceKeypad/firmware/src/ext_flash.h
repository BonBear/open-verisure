/*
 * GD25Q128EWIG (16 MB SPI NOR flash) driver on shared USART0 SPI (PD15 CS#).
 * Assumes si4463_init() has already initialized USART0 and PA3 nSEL HIGH.
 */
#ifndef SVK_EXT_FLASH_H
#define SVK_EXT_FLASH_H

#include <stddef.h>
#include <stdint.h>

uint32_t ext_flash_read_jedec(void);
void     ext_flash_read(uint32_t addr, uint8_t *buf, size_t len);
void     ext_flash_sleep(void);
void     ext_flash_wake(void);

#endif /* SVK_EXT_FLASH_H */
