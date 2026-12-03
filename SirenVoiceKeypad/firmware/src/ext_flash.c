#include "ext_flash.h"

#include "board.h"
#include "em_gpio.h"
#include "em_usart.h"

static inline void flash_select(void)
{
  GPIO_PinOutSet(SVK_RF_NSEL_PORT, SVK_RF_NSEL_PIN);
  GPIO_PinOutClear(SVK_FLASH_CS_PORT, SVK_FLASH_CS_PIN);
}

static inline void flash_deselect(void)
{
  GPIO_PinOutSet(SVK_FLASH_CS_PORT, SVK_FLASH_CS_PIN);
}

uint32_t ext_flash_read_jedec(void)
{
  flash_select();
  (void)USART_SpiTransfer(SVK_SPI_USART, 0x9Fu);
  const uint8_t mfr = USART_SpiTransfer(SVK_SPI_USART, 0xFFu);
  const uint8_t typ = USART_SpiTransfer(SVK_SPI_USART, 0xFFu);
  const uint8_t cap = USART_SpiTransfer(SVK_SPI_USART, 0xFFu);
  flash_deselect();
  return ((uint32_t)mfr << 16) | ((uint32_t)typ << 8) | (uint32_t)cap;
}

void ext_flash_read(uint32_t addr, uint8_t *buf, size_t len)
{
  if (buf == NULL || len == 0u) {
    return;
  }
  flash_select();
  (void)USART_SpiTransfer(SVK_SPI_USART, 0x03u);
  (void)USART_SpiTransfer(SVK_SPI_USART, (uint8_t)((addr >> 16) & 0xFFu));
  (void)USART_SpiTransfer(SVK_SPI_USART, (uint8_t)((addr >> 8) & 0xFFu));
  (void)USART_SpiTransfer(SVK_SPI_USART, (uint8_t)(addr & 0xFFu));
  for (size_t i = 0u; i < len; i++) {
    buf[i] = USART_SpiTransfer(SVK_SPI_USART, 0xFFu);
  }
  flash_deselect();
}

void ext_flash_sleep(void)
{
  /* GD25Q128EWIG Deep Power-Down (0xB9): ~1 uA standby after CS# rises (tDP <= 3 us). */
  flash_select();
  (void)USART_SpiTransfer(SVK_SPI_USART, 0xB9u);
  flash_deselect();
}

void ext_flash_wake(void)
{
  /* Release from Deep Power-Down (0xAB): tRES1 <= 20 us after CS# rises. */
  flash_select();
  (void)USART_SpiTransfer(SVK_SPI_USART, 0xABu);
  flash_deselect();
  for (volatile uint32_t i = 0u; i < 150u; i++) {
    /* ~40 us settle at 38 MHz HFRCO */
  }
}
