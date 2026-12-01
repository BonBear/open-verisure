#include "temp.h"

#include <stdbool.h>

#include "em_adc.h"
#include "em_cmu.h"
#include "em_device.h"

#include "radio.h"

#define TEMP_DISCARD_SAMPLES  2u
#define TEMP_SAMPLES          8u
#define ADC_TIMEOUT_US        1000u

uint16_t temp_read_code(void)
{
  ADC_Init_TypeDef init = ADC_INIT_DEFAULT;
  ADC_InitSingle_TypeDef single = ADC_INITSINGLE_DEFAULT;
  uint32_t sum = 0u;
  bool ok = true;

  CMU_ClockEnable(cmuClock_ADC0, true);
  init.timebase = ADC_TimebaseCalc(0);
  init.prescale = ADC_PrescaleCalc(1000000, 0);
  ADC_Init(ADC0, &init);

  single.posSel = adcPosSelTEMP;
  single.negSel = adcNegSelVSS;
  single.reference = adcRef1V25;
  single.resolution = adcRes12Bit;
  single.acqTime = adcAcqTime64;
  ADC_InitSingle(ADC0, &single);

  for (uint32_t i = 0u; ok && i < (TEMP_DISCARD_SAMPLES + TEMP_SAMPLES); i++) {
    ADC_Start(ADC0, adcStartSingle);
    const uint32_t t0 = radio_time_us();
    while ((ADC0->STATUS & ADC_STATUS_SINGLEDV) == 0u) {
      if ((uint32_t)(radio_time_us() - t0) >= ADC_TIMEOUT_US) {
        ok = false;
        break;
      }
    }
    if (ok) {
      const uint16_t sample = (uint16_t)ADC_DataSingleGet(ADC0);
      if (i >= TEMP_DISCARD_SAMPLES) {
        sum += sample;
      }
    }
  }

  ADC_Reset(ADC0);
  CMU_ClockEnable(cmuClock_ADC0, false);
  return ok ? (uint16_t)(sum / TEMP_SAMPLES) : 0xFFFFu;
}

uint8_t temp_cal_temp(void)
{
  return (uint8_t)((DEVINFO->CAL & _DEVINFO_CAL_TEMP_MASK) >> _DEVINFO_CAL_TEMP_SHIFT);
}

uint16_t temp_cal_adc(void)
{
  return (uint16_t)((DEVINFO->ADC0CAL3 & _DEVINFO_ADC0CAL3_TEMPREAD1V25_MASK) >>
                    _DEVINFO_ADC0CAL3_TEMPREAD1V25_SHIFT);
}
