/*
 * Bench probe (-DCP92_PROBE only): find out how CP92 (temperature/humidity sensor, single data
 * line on PF3, supply behind the PF2 load switch, active low) talks. Never deploy.
 *
 * Each round power-cycles CP92 and runs four phases; results are read over SWD:
 *   g_cp92_idle[3]        PF3 level after power-on: no pull, weak pull-up, weak pull-down
 *   phase 0               passive: edges for 2 s after power-on (weak pull-up)
 *   phase 1 / 2           host start pulse (PF3 driven low 1 ms / 18 ms, as single-bus
 *                         AM2302 / DHT11 sensors expect), then edges for 10 ms (weak pull-up)
 *   phase 3               like phase 1, but PF3 released without a pull (open line)
 *   g_cp92_n[p], g_cp92_t[p][i] (us after release), g_cp92_lvl[p][i] (level after edge i)
 *   phase 4 (ADC)         PF3 analog (VDD reference, codes 0..4095), no pull, after power-on:
 *                         g_cp92_adc[i] every 1 ms for 32 ms, then every 60 ms up to ~2 s
 *   g_cp92_round          completed rounds
 * Edges are polled on the RAIL microsecond timer (a few us of jitter).
 */
#ifdef CP92_PROBE
#include "cp92_probe.h"

#include <stdbool.h>
#include <stdint.h>

#include "em_adc.h"
#include "em_cmu.h"
#include "em_core.h"
#include "em_gpio.h"

#include "radio.h"

#define CP92_PWR_PORT   gpioPortF
#define CP92_PWR_PIN    2u
#define CP92_DATA_PORT  gpioPortF
#define CP92_DATA_PIN   3u
#define CP92_PHASES     4u
#define CP92_EDGES      96u

volatile uint32_t g_cp92_round;
volatile uint32_t g_cp92_idle[3];
volatile uint32_t g_cp92_n[CP92_PHASES];
volatile uint32_t g_cp92_t[CP92_PHASES][CP92_EDGES];
volatile uint8_t  g_cp92_lvl[CP92_PHASES][CP92_EDGES];
volatile uint32_t g_cp92_start_lvl[CP92_PHASES];
#define CP92_ADC_N  64u
volatile uint16_t g_cp92_adc[CP92_ADC_N];
volatile uint32_t g_cp92_adc_t[CP92_ADC_N];    /* ms after power-on */

static void wait_us(uint32_t us)
{
  const uint32_t t0 = radio_time_us();
  while ((radio_time_us() - t0) < us) {
  }
}

static void cp92_power(bool on)
{
  /* PF2 low = load switch on; also feeds the LED rail, PD13/PD15 stay low (LEDs off). */
  GPIO_PinModeSet(CP92_PWR_PORT, CP92_PWR_PIN, on ? gpioModePushPull : gpioModeInputPull, on ? 0 : 1);
}

static void capture(uint32_t phase, uint32_t window_us)
{
  uint32_t n = 0;
  uint32_t last = GPIO_PinInGet(CP92_DATA_PORT, CP92_DATA_PIN);
  const uint32_t t0 = radio_time_us();

  g_cp92_start_lvl[phase] = last;
  CORE_DECLARE_IRQ_STATE;
  CORE_ENTER_CRITICAL();
  for (;;) {
    const uint32_t now = radio_time_us() - t0;
    if (now >= window_us) {
      break;
    }
    const uint32_t lvl = GPIO_PinInGet(CP92_DATA_PORT, CP92_DATA_PIN);
    if (lvl != last) {
      if (n < CP92_EDGES) {
        g_cp92_t[phase][n] = now;
        g_cp92_lvl[phase][n] = (uint8_t)lvl;
      }
      n++;
      last = lvl;
    }
  }
  CORE_EXIT_CRITICAL();
  g_cp92_n[phase] = n;
}

static void start_pulse(uint32_t low_us, GPIO_Mode_TypeDef release_mode)
{
  GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, gpioModePushPull, 0);
  wait_us(low_us);
  GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, release_mode, 1);   /* DOUT 1: pull-up if any */
}

static uint16_t adc_pf3(void)
{
  ADC_Start(ADC0, adcStartSingle);
  const uint32_t t0 = radio_time_us();
  while ((ADC0->STATUS & ADC_STATUS_SINGLEDV) == 0u) {
    if ((radio_time_us() - t0) >= 1000u) {
      return 0xFFFFu;
    }
  }
  return (uint16_t)ADC_DataSingleGet(ADC0);
}

static void adc_phase(void)
{
  ADC_Init_TypeDef init = ADC_INIT_DEFAULT;
  ADC_InitSingle_TypeDef single = ADC_INITSINGLE_DEFAULT;

  cp92_power(false);
  GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, gpioModeInputPull, 0);
  wait_us(1000000u);
  GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, gpioModeDisabled, 0);   /* analog, no pull */
  CMU_ClockEnable(cmuClock_ADC0, true);
  init.timebase = ADC_TimebaseCalc(0);
  init.prescale = ADC_PrescaleCalc(1000000, 0);
  ADC_Init(ADC0, &init);
  single.posSel = adcPosSelAPORT1YCH19;                     /* PF3 */
  single.reference = adcRefVDD;
  single.acqTime = adcAcqTime64;
  ADC_InitSingle(ADC0, &single);
  (void)adc_pf3();
  const uint32_t t0 = radio_time_us();
  cp92_power(true);
  for (uint32_t i = 0; i < CP92_ADC_N; i++) {
    const uint32_t at_ms = (i < 32u) ? i : 32u + (i - 32u) * 60u;
    while ((radio_time_us() - t0) < at_ms * 1000u) {
    }
    g_cp92_adc_t[i] = at_ms;
    g_cp92_adc[i] = adc_pf3();
  }
  ADC_Reset(ADC0);
  CMU_ClockEnable(cmuClock_ADC0, false);
}

void cp92_probe_run(void)
{
  CMU_ClockEnable(cmuClock_GPIO, true);
  for (;;) {
    for (uint32_t phase = 0; phase < CP92_PHASES; phase++) {
      cp92_power(false);
      GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, gpioModeInputPull, 0);   /* no back-feed */
      wait_us(1000000u);
      GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, gpioModeInputPull, 1);   /* weak pull-up */
      cp92_power(true);
      if (phase == 0u) {
        capture(0u, 2000000u);
        GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, gpioModeInput, 0);
        wait_us(2000u);
        g_cp92_idle[0] = GPIO_PinInGet(CP92_DATA_PORT, CP92_DATA_PIN);
        GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, gpioModeInputPull, 1);
        wait_us(2000u);
        g_cp92_idle[1] = GPIO_PinInGet(CP92_DATA_PORT, CP92_DATA_PIN);
        GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, gpioModeInputPull, 0);
        wait_us(2000u);
        g_cp92_idle[2] = GPIO_PinInGet(CP92_DATA_PORT, CP92_DATA_PIN);
        continue;
      }
      wait_us(1500000u);                                /* single-bus sensors: > 1 s after power-on */
      if (phase == 1u) {
        start_pulse(1000u, gpioModeInputPull);
      } else if (phase == 2u) {
        start_pulse(18000u, gpioModeInputPull);
      } else {
        start_pulse(1000u, gpioModeInput);
      }
      capture(phase, 10000u);
    }
    adc_phase();
    cp92_power(false);
    GPIO_PinModeSet(CP92_DATA_PORT, CP92_DATA_PIN, gpioModeInputPull, 0);
    g_cp92_round++;
    wait_us(2000000u);
  }
}

#endif /* CP92_PROBE */
