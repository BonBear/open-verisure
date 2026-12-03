#include "batt.h"

uint8_t svk_batt_mv_to_pct(uint16_t mv)
{
  if (mv <= SVK_BATT_EMPTY_MV) {
    return 0u;
  }
  if (mv >= SVK_BATT_FULL_MV) {
    return 100u;
  }
  const uint32_t span = (uint32_t)(SVK_BATT_FULL_MV - SVK_BATT_EMPTY_MV);
  return (uint8_t)(((uint32_t)(mv - SVK_BATT_EMPTY_MV) * 100u + (span / 2u)) / span);
}

#ifndef HOST_TEST

#include "board.h"
#include "em_adc.h"
#include "em_cmu.h"
#include "em_gpio.h"

#define BATT_SAMPLES 8u
#define VDD_REF_MV   3300u

uint16_t svk_batt_read_mv(void)
{
  CMU_ClockEnable(cmuClock_GPIO, true);
  CMU_ClockEnable(cmuClock_ADC0, true);

  GPIO_PinModeSet(SVK_BATT_ADC_PORT, SVK_BATT_ADC_PIN, gpioModeDisabled, 0u);

  ADC_Init_TypeDef init = ADC_INIT_DEFAULT;
  init.prescale = ADC_PrescaleCalc(1000000u, 0u);
  init.timebase = ADC_TimebaseCalc(0u);
  ADC_Init(ADC0, &init);

  ADC_InitSingle_TypeDef s = ADC_INITSINGLE_DEFAULT;
  s.reference = adcRefVDD;
  s.posSel    = SVK_BATT_ADC_POSSEL;
  s.negSel    = adcNegSelVSS;
  s.acqTime   = adcAcqTime8;
  ADC_InitSingle(ADC0, &s);

  uint32_t sum = 0u;
  for (uint32_t i = 0u; i < BATT_SAMPLES; i++) {
    ADC_Start(ADC0, adcStartSingle);
    while ((ADC0->STATUS & ADC_STATUS_SINGLEDV) == 0u) {
    }
    sum += ADC_DataSingleGet(ADC0);
  }

  ADC_Reset(ADC0);
  CMU_ClockEnable(cmuClock_ADC0, false);

  /* 1:2 hardware divider -> VBAT = 2 * V_PD13. */
  const uint32_t avg = sum / BATT_SAMPLES;
  return (uint16_t)((avg * VDD_REF_MV * 2u + 2047u) / 4095u);
}

#endif /* !HOST_TEST */
