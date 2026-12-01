/* CE82 (previously read CP92, SHT3x-ARP analog ratiometric RH sensor) behind PF2 load switch. */
#include "cp92.h"

#include <stdbool.h>

#include "em_adc.h"
#include "em_cmu.h"
#include "em_gpio.h"

#include "radio.h"

#define CP92_PWR_PORT    gpioPortF
#define CP92_PWR_PIN     2u
#define CP92_DATA_PORT   gpioPortF
#define CP92_DATA_PIN    3u
#define CP92_SETTLE_MS   15u      /* bench: RC settles within ~10 ms after power-on */
#define CP92_SAMPLES     8u
#define ADC_TIMEOUT_US   1000u

static void wait_us(uint32_t us)
{
  const uint32_t t0 = radio_time_us();
  while ((radio_time_us() - t0) < us) {
  }
}

uint16_t cp92_read_code(void)
{
  ADC_Init_TypeDef init = ADC_INIT_DEFAULT;
  ADC_InitSingle_TypeDef single = ADC_INITSINGLE_DEFAULT;
  uint32_t sum = 0u;
  bool ok = true;

  GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, gpioModeDisabled, 0);   /* analog, no pull */
  GPIO_PinModeSet(CP92_PWR_PORT, CP92_PWR_PIN, gpioModePushPull, 0);     /* CP92 on */
  CMU_ClockEnable(cmuClock_ADC0, true);
  init.timebase = ADC_TimebaseCalc(0);
  init.prescale = ADC_PrescaleCalc(1000000, 0);
  ADC_Init(ADC0, &init);
  single.posSel = adcPosSelAPORT1YCH19;                                  /* PF3 */
  single.reference = adcRefVDD;                                          /* ratiometric */
  single.acqTime = adcAcqTime64;
  ADC_InitSingle(ADC0, &single);
  wait_us(CP92_SETTLE_MS * 1000u);

  for (uint32_t i = 0; i < CP92_SAMPLES && ok; i++) {
    ADC_Start(ADC0, adcStartSingle);
    const uint32_t t0 = radio_time_us();
    while ((ADC0->STATUS & ADC_STATUS_SINGLEDV) == 0u) {
      if ((radio_time_us() - t0) >= ADC_TIMEOUT_US) {
        ok = false;
        break;
      }
    }
    if (ok) {
      sum += ADC_DataSingleGet(ADC0);
    }
  }

  ADC_Reset(ADC0);
  CMU_ClockEnable(cmuClock_ADC0, false);
  GPIO_PinModeSet(CP92_PWR_PORT, CP92_PWR_PIN, gpioModeInputPull, 1);    /* off: pins_init level */
  return ok ? (uint16_t)(sum / CP92_SAMPLES) : 0xFFFFu;
}
