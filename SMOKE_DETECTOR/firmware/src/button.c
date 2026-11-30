#include "button.h"

#include "em_core.h"
#include "em_device.h"
#include "em_gpio.h"

#include "ic301.h"
#include "power.h"

#define BTN_PORT  gpioPortA
#define BTN_PIN   0u          /* external interrupt 0 -> GPIO_EVEN_IRQn */

static volatile bool s_edge;

void GPIO_EVEN_IRQHandler(void)
{
  const uint32_t flags = GPIO_IntGetEnabled() & 0x5555u;   /* even interrupt lines */
  GPIO_IntClear(flags);
  if (flags & (1u << BTN_PIN)) {
    s_edge = true;
    power_wake_request();
  }
  if (flags & (1u << IC301_BUSY_PIN)) {
    ic301_on_busy_irq();
  }
}

void button_init(void)
{
  /* gpioModeInput with DOUT = 1 enables the glitch filter, not a pull: the board pull-up holds
   * PA0 high, so the idle current stays unchanged. */
  GPIO_PinModeSet(BTN_PORT, BTN_PIN, gpioModeInput, 1);
  GPIO_ExtIntConfig(BTN_PORT, BTN_PIN, BTN_PIN, true, true, true);
  NVIC_ClearPendingIRQ(GPIO_EVEN_IRQn);
  NVIC_EnableIRQ(GPIO_EVEN_IRQn);
}

bool button_edge_pending(void)
{
  CORE_DECLARE_IRQ_STATE;
  CORE_ENTER_CRITICAL();
  const bool e = s_edge;
  s_edge = false;
  CORE_EXIT_CRITICAL();
  return e;
}

bool button_pressed(void)
{
  return GPIO_PinInGet(BTN_PORT, BTN_PIN) == 0u;
}
