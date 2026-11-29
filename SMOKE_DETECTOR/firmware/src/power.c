#include "power.h"

#include "em_cmu.h"
#include "em_core.h"
#include "em_device.h"
#include "em_emu.h"
#include "em_rtcc.h"

#include "radio.h"

#define RTCC_HZ          1024u     /* rtccCntPresc_32 on 32.768 kHz */
#define WAKE_CH          1
#define LFXO_TIMEOUT_US  2000000u  /* LFXORDY needs ~1.1-1.5 s (32K-cycle startup timeout) */

/* Sleeps RAIL could not allow in EM2 (spent in EM1 instead); read over SWD. */
volatile uint32_t g_sleep_refused;

/* Set from an ISR (power_wake_request) to end the current sleep early. */
static volatile bool s_wake_req;

void RTCC_IRQHandler(void)
{
  RTCC_IntClear(RTCC_IF_CC1);
}

bool power_init(void)
{
  CMU_LFXOInit_TypeDef lfxo = CMU_LFXOINIT_DEFAULT;

  CMU_ClockEnable(cmuClock_HFLE, true);
  CMU_LFXOInit(&lfxo);
  CMU_OscillatorEnable(cmuOsc_LFXO, true, false);
  const uint32_t t0 = radio_time_us();
  while ((CMU->STATUS & CMU_STATUS_LFXORDY) == 0u && (radio_time_us() - t0) < LFXO_TIMEOUT_US) {
  }
  const bool lfxo_ok = (CMU->STATUS & CMU_STATUS_LFXORDY) != 0u;
  if (lfxo_ok) {
    CMU_ClockSelectSet(cmuClock_LFE, cmuSelect_LFXO);
  } else {
    CMU_OscillatorEnable(cmuOsc_LFXO, false, false);
    CMU_OscillatorEnable(cmuOsc_LFRCO, true, true);
    CMU_ClockSelectSet(cmuClock_LFE, cmuSelect_LFRCO);
  }
  CMU_ClockEnable(cmuClock_RTCC, true);

  RTCC_Init_TypeDef init = RTCC_INIT_DEFAULT;          /* 1024 Hz tick, starts counting */
  RTCC_Init(&init);
  RTCC_CCChConf_TypeDef ch = RTCC_CH_INIT_COMPARE_DEFAULT;
  RTCC_ChannelInit(WAKE_CH, &ch);
  RTCC_IntClear(RTCC_IF_CC1);
  RTCC_IntEnable(RTCC_IF_CC1);
  NVIC_ClearPendingIRQ(RTCC_IRQn);
  NVIC_EnableIRQ(RTCC_IRQn);

  EMU_EM23Init_TypeDef em23 = EMU_EM23INIT_DEFAULT;
  EMU_EM23Init(&em23);
  return lfxo_ok;
}

void power_wake_request(void)
{
  s_wake_req = true;
}

uint32_t power_now_ticks(void)
{
  return RTCC_CounterGet();
}

bool power_sleep_until(uint32_t deadline, bool wakeable)
{
  const uint32_t start = RTCC_CounterGet();
  const uint32_t ticks = deadline - start;
  CORE_DECLARE_IRQ_STATE;

  /* Deadline reached or already passed (wrap-safe: more than half the counter range ahead
   * means it lies in the past). */
  if (ticks == 0u || ticks > 0x80000000u) {
    return false;
  }
  RTCC_IntClear(RTCC_IF_CC1);
  RTCC_ChannelCCVSet(WAKE_CH, deadline);

  /* PRIMASK critical section: an interrupt still ends WFI, but its handler runs only when the
   * section is briefly opened after each wake (the radio stays asleep meanwhile). */
  CORE_ENTER_CRITICAL();
  const radio_sleep_t rs = radio_sleep();
  if (rs != RADIO_SLEEP_DEEP) {
    g_sleep_refused++;
  }
  bool woken = wakeable && s_wake_req;
  while (!woken && (RTCC_CounterGet() - start) < ticks) {
    if (rs == RADIO_SLEEP_DEEP) {
      EMU_EnterEM2(true);                               /* restores HFXO as HFCLK on wake */
    } else {
      EMU_EnterEM1();                                   /* HF clocks keep running for RAIL */
    }
    RTCC_IntClear(RTCC_IF_CC1);
    CORE_EXIT_CRITICAL();                               /* let pending GPIO/RTCC handlers run */
    CORE_ENTER_CRITICAL();
    woken = wakeable && s_wake_req;
  }
  if (wakeable) {
    s_wake_req = false;          /* a non-wakeable sleep leaves the request for the caller's loop */
  }
  if (rs != RADIO_SLEEP_ERROR) {
    radio_wake((uint32_t)(((uint64_t)(RTCC_CounterGet() - start) * 1000000u) / RTCC_HZ));
  }
  CORE_EXIT_CRITICAL();
  return woken;
}

bool power_sleep_ms(uint32_t ms, bool wakeable)
{
  return power_sleep_until(RTCC_CounterGet() + power_ms_to_ticks(ms), wakeable);
}

uint32_t power_ms_to_ticks(uint32_t ms)
{
  return (uint32_t)(((uint64_t)ms * RTCC_HZ) / 1000u);
}
