#include "tamper.h"

#include <stdint.h>

#include "em_gpio.h"

#include "radio.h"

#define TAMPER_PWR_PORT   gpioPortD
#define TAMPER_PWR_PIN    11u
#define TAMPER_DATA_PORT  gpioPortD
#define TAMPER_DATA_PIN   12u
#define TAMPER_SETTLE_US  2200u

void tamper_init(void)
{
  GPIO_PinModeSet(TAMPER_PWR_PORT, TAMPER_PWR_PIN, gpioModeInputPull, 1);
  GPIO_PinModeSet(TAMPER_DATA_PORT, TAMPER_DATA_PIN, gpioModeDisabled, 0);
}

bool tamper_read(void)
{
  GPIO_PinModeSet(TAMPER_DATA_PORT, TAMPER_DATA_PIN, gpioModeInput, 0);
  GPIO_PinModeSet(TAMPER_PWR_PORT, TAMPER_PWR_PIN, gpioModePushPull, 0);

  const uint32_t t0 = radio_time_us();
  while ((uint32_t)(radio_time_us() - t0) < TAMPER_SETTLE_US) {
  }

  const bool tampered = (GPIO_PinInGet(TAMPER_DATA_PORT, TAMPER_DATA_PIN) == 0u);

  GPIO_PinModeSet(TAMPER_PWR_PORT, TAMPER_PWR_PIN, gpioModeInputPull, 1);
  GPIO_PinModeSet(TAMPER_DATA_PORT, TAMPER_DATA_PIN, gpioModeDisabled, 0);

  return tampered;
}
