#include "power.h"

#include "em_cmu.h"
#include "em_core.h"
#include "em_device.h"
#include "em_emu.h"
#include "em_rtcc.h"

#define WAKE_CH 1

void RTCC_IRQHandler(void)
{
  RTCC_IntClear(RTCC_IF_CC1);
}

void svk_power_init(void)
{
  CMU_ClockEnable(cmuClock_HFLE, true);
  CMU_OscillatorEnable(cmuOsc_LFRCO, true, true);
  CMU_ClockSelectSet(cmuClock_LFE, cmuSelect_LFRCO);
  CMU_ClockEnable(cmuClock_RTCC, true);

  RTCC_Init_TypeDef init = RTCC_INIT_DEFAULT;  /* presc /32 -> 1024 Hz */
  RTCC_Init(&init);

  RTCC_CCChConf_TypeDef ch = RTCC_CH_INIT_COMPARE_DEFAULT;
  RTCC_ChannelInit(WAKE_CH, &ch);
  RTCC_IntClear(RTCC_IF_CC1);
  RTCC_IntEnable(RTCC_IF_CC1);
  NVIC_ClearPendingIRQ(RTCC_IRQn);
  NVIC_EnableIRQ(RTCC_IRQn);

  EMU_EM23Init_TypeDef em23 = EMU_EM23INIT_DEFAULT;
  EMU_EM23Init(&em23);
}

uint32_t svk_power_now_ticks(void)
{
  return RTCC_CounterGet();
}

void svk_power_sleep_ms(uint32_t ms)
{
  if (ms == 0u) {
    return;
  }
  uint32_t ticks = (uint32_t)(((uint64_t)ms * SVK_RTCC_HZ + 999u) / 1000u);
  if (ticks == 0u) {
    ticks = 1u;
  }
  const uint32_t start    = RTCC_CounterGet();
  const uint32_t deadline = start + ticks;

  RTCC_IntClear(RTCC_IF_CC1);
  RTCC_ChannelCCVSet(WAKE_CH, deadline);

  CORE_DECLARE_IRQ_STATE;
  CORE_ENTER_CRITICAL();
  while ((RTCC_CounterGet() - start) < ticks) {
    EMU_EnterEM2(true);  /* restores 38 MHz HFRCO on wake */
    RTCC_IntClear(RTCC_IF_CC1);
    CORE_EXIT_CRITICAL();
    CORE_ENTER_CRITICAL();
  }
  CORE_EXIT_CRITICAL();
}
