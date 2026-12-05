/*
 * GW-SVK bench probe: find what draws ~25 mA while an MSP430FR2675 event is unread.
 *
 *   make PROBE=msp_irq              (Otii-recorded; host flashes it, writes g_go, dumps g_*)
 *
 * Board quiet as in probes/msp_sleep.c (Si4463 asleep, GD25Q128 deep power-down, LED/aux rail
 * OFF, amp OFF). The free GPIOs PB11 PB12 PB14 PC7 PC8 PD9-PD14 PF2 PF3 stay disabled (reset
 * state) until the host writes g_go, then become plain inputs without pull (never driven);
 * PC10/PC11 (I2C1) are read as they are. PC6 (RESETn) is never touched: with all these pins and PC6
 * as inputs from reset, the DECT/ULE module stayed awake > 10 min on two cold boots in a row.
 * After the stock init and sensing start the core polls 02 every 500 ms until the host writes
 * g_go = 1 (DECT/ULE module idle). Then three cycles of:
 *   05 02 00 00 (sensing off; about 2 s later the board draws ~27.5 mA until 02 is read),
 *   25 s without I2C, one 02 read (logged), 10 s more.
 * Every 50 ms (EM2 in between) the watched port bits are read; every change is logged with its
 * time (ms since go) in g_log*, and the 02 reads in g_ev*. No radio TX, no flash write.
 * With -DMSP_IRQ_POLL_SWEEP the cycles are followed by 30 min without I2C and 5 min each of 02
 * polls every 5 s, 2 s, 1 s and 0.5 s (BUILD=build_msp_irq_sweep).
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "em_chip.h"
#include "em_cmu.h"
#include "em_device.h"
#include "em_gpio.h"
#include "em_i2c.h"
#include "em_wdog.h"

#include "board.h"
#include "ext_flash.h"
#include "is31fl3235a.h"
#include "msp430_keypad.h"
#include "power.h"
#include "si4463.h"

#define N_EV  16u
#define N_LOG 256u

/* Watched bits per port B, C, D, F (A and E not watched). */
#define W_B ((1u << 11) | (1u << 12) | (1u << 14))
#define W_C ((1u << 7) | (1u << 8) | (1u << 10) | (1u << 11))
#define W_D (0x3Fu << 9)
#define W_F ((1u << 2) | (1u << 3))

volatile uint32_t g_status;      /* 1 = baseline, 2 = cycles, 3 = done, 0xE1 = Si4463 init failed */
volatile uint32_t g_init_ok;
volatile uint32_t g_go;
volatile uint32_t g_cycle;
volatile uint32_t g_off_ack;     /* bit per cycle: 05 02 00 00 acked */
volatile uint32_t g_polls;
volatile uint32_t g_poll_fail;
volatile uint32_t g_ev_n;
volatile uint16_t g_ev[N_EV];
volatile uint32_t g_ev_ms[N_EV];
volatile uint16_t g_base[4];     /* B C D F levels before go */
volatile uint32_t g_log_n;
volatile uint32_t g_log_ms[N_LOG];
volatile uint16_t g_log_val[N_LOG][4];

static uint32_t ms_since(uint32_t t0)
{
  return (uint32_t)(((uint64_t)(svk_power_now_ticks() - t0) * 1000u) / SVK_RTCC_HZ);
}

static void busy_ms(uint32_t ms)
{
  const uint32_t t0 = svk_power_now_ticks();
  const uint32_t ticks = (uint32_t)(((uint64_t)ms * SVK_RTCC_HZ + 999u) / 1000u) + 1u;
  while ((svk_power_now_ticks() - t0) < ticks) {
  }
}

static bool i2c1_xfer(const uint8_t *tx, uint16_t tx_len, uint8_t *rx, uint16_t rx_len)
{
  I2C_TransferSeq_TypeDef seq;
  memset(&seq, 0, sizeof(seq));
  seq.addr = (uint16_t)(SVK_KEYPAD_I2C_ADDR << 1);
  if (tx != NULL && tx_len > 0u) {
    seq.flags = I2C_FLAG_WRITE;
    seq.buf[0].data = (uint8_t *)(uintptr_t)tx;
    seq.buf[0].len  = tx_len;
  } else {
    seq.flags = I2C_FLAG_READ;
    seq.buf[0].data = rx;
    seq.buf[0].len  = rx_len;
  }
  I2C_TransferReturn_TypeDef st = I2C_TransferInit(SVK_KEYPAD_I2C, &seq);
  uint32_t guard = 50000u;
  while (st == i2cTransferInProgress && guard-- > 0u) {
    st = I2C_Transfer(SVK_KEYPAD_I2C);
  }
  if (st == i2cTransferInProgress) {
    SVK_KEYPAD_I2C->CMD = I2C_CMD_ABORT;
    return false;
  }
  return st == i2cTransferDone;
}

static bool msp_cmd(const uint8_t *tx, uint16_t tx_len, uint8_t *rx, uint16_t rx_len)
{
  return i2c1_xfer(tx, tx_len, NULL, 0u) && i2c1_xfer(NULL, 0u, rx, rx_len) &&
         msp430_verify_frame(rx, rx_len);
}

static bool msp_body(const uint8_t *body, size_t body_len, uint8_t *rx, uint16_t rx_len)
{
  uint8_t frame[8];
  const size_t n = msp430_build_frame(frame, sizeof(frame), body, body_len);
  return n != 0u && msp_cmd(frame, (uint16_t)n, rx, rx_len);
}

static void i2c1_setup(void)
{
  CMU_ClockEnable(SVK_KEYPAD_I2C_CLK, true);
  GPIO_PinModeSet(SVK_KEYPAD_SDA_PORT, SVK_KEYPAD_SDA_PIN, gpioModeWiredAnd, 1u);
  GPIO_PinModeSet(SVK_KEYPAD_SCL_PORT, SVK_KEYPAD_SCL_PIN, gpioModeWiredAnd, 1u);
  SVK_KEYPAD_I2C->ROUTELOC0 = SVK_KEYPAD_LOC_SDA | SVK_KEYPAD_LOC_SCL;
  SVK_KEYPAD_I2C->ROUTEPEN  = I2C_ROUTEPEN_SDAPEN | I2C_ROUTEPEN_SCLPEN;
  I2C_Init_TypeDef init = I2C_INIT_DEFAULT;
  init.freq = I2C_FREQ_STANDARD_MAX;
  I2C_Init(SVK_KEYPAD_I2C, &init);
}

/* Stock boot sequence (same bytes as probes/msp430_probe.c stock_init). */
static bool stock_init(void)
{
  static const uint8_t cmd_01[4] = { 0x01, 0x01, 0x16, 0xB8 };
  static const uint8_t cmd_04[34] = {
    0x04, 0x10, 0x14, 0x00, 0x4D, 0x01, 0x20, 0x00, 0x00, 0x04, 0xFA, 0x00,
    0xE0, 0x01, 0x28, 0x14, 0x05, 0x05, 0x08, 0x07, 0x0A, 0x64, 0x03, 0x02,
    0x0A, 0x02, 0x03, 0x02, 0x03, 0xFE, 0x03, 0x03, 0x91, 0x6D
  };
  static const uint8_t cmd_03[4] = { 0x03, 0x01, 0x19, 0x26 };
  static const uint8_t cmd_09[4] = { 0x09, 0x01, 0x44, 0xFB };
  static const uint8_t cmd_0c[4] = { 0x0C, 0x01, 0x31, 0x1B };
  static const uint8_t cmd_07[6] = { 0x07, 0x02, 0x00, 0x00, 0x1E, 0x7A };
  static const uint8_t cmd_05[6] = { 0x05, 0x02, 0x01, 0x00, 0x1B, 0x93 };
  static const uint8_t cmd_02[6] = { 0x02, 0x02, 0xFF, 0xFF, 0xD1, 0xC8 };
  static const uint8_t cmd_1b[6] = { 0x1B, 0x02, 0x01, 0x00, 0x6E, 0x42 };
  static const uint8_t cmd_1a[6] = { 0x1A, 0x02, 0x01, 0x00, 0xD9, 0xD8 };
  uint8_t rx[34];
  bool up = false;

  for (uint32_t tries = 0u; tries < 40u; tries++) {
    if (msp_cmd(cmd_01, sizeof(cmd_01), rx, 28u) && rx[11] != 0xFFu) {
      up = true;
      break;
    }
    busy_ms(50u);
  }
  (void)msp_cmd(cmd_03, sizeof(cmd_03), rx, 34u);
  (void)msp_cmd(cmd_04, sizeof(cmd_04), rx, 6u);
  (void)msp_cmd(cmd_09, sizeof(cmd_09), rx, 8u);
  (void)msp_cmd(cmd_0c, sizeof(cmd_0c), rx, 7u);
  (void)msp_cmd(cmd_01, sizeof(cmd_01), rx, 28u);
  (void)msp_cmd(cmd_07, sizeof(cmd_07), rx, 4u);
  (void)msp_cmd(cmd_05, sizeof(cmd_05), rx, 4u);
  (void)msp_cmd(cmd_02, sizeof(cmd_02), rx, 6u);
  busy_ms(67u);
  (void)msp_cmd(cmd_1b, sizeof(cmd_1b), rx, 4u);
  (void)msp_cmd(cmd_1a, sizeof(cmd_1a), rx, 4u);
  return up;
}

/* Start test 8: 15 01, 17 02 00 00 and one full 18 sweep (y 7..0, x 0..23). */
static void start_sensing(void)
{
  static const uint8_t c15[2] = { 0x15u, 0x01u };
  static const uint8_t c17[4] = { 0x17u, 0x02u, 0x00u, 0x00u };
  uint8_t r[30];
  (void)msp_body(c15, sizeof(c15), r, 30u);
  (void)msp_body(c17, sizeof(c17), r, 4u);
  for (int32_t y = 7; y >= 0; y--) {
    for (uint32_t x = 0u; x < 24u; x++) {
      const uint8_t body[4] = { 0x18u, 0x02u, (uint8_t)x, (uint8_t)y };
      uint8_t rx[9];
      (void)msp_body(body, sizeof(body), rx, sizeof(rx));
    }
  }
}

static uint16_t poll02(uint32_t t_go)
{
  static const uint8_t c02[4] = { 0x02u, 0x02u, 0xFFu, 0xFFu };
  uint8_t r[6];
  g_polls++;
  if (!msp_body(c02, sizeof(c02), r, 6u)) {
    g_poll_fail++;
    return 0u;
  }
  const uint16_t ev = (uint16_t)((uint16_t)r[2] | ((uint16_t)r[3] << 8));
  if (t_go != 0u && g_ev_n < N_EV) {
    g_ev[g_ev_n]    = ev;
    g_ev_ms[g_ev_n] = ms_since(t_go);
    g_ev_n++;
  }
  return ev;
}

static void read_watch(uint16_t v[4])
{
  v[0] = (uint16_t)(GPIO->P[gpioPortB].DIN & W_B);
  v[1] = (uint16_t)(GPIO->P[gpioPortC].DIN & W_C);
  v[2] = (uint16_t)(GPIO->P[gpioPortD].DIN & W_D);
  v[3] = (uint16_t)(GPIO->P[gpioPortF].DIN & W_F);
}

static void watch_inputs(void)
{
  static const uint8_t pins_b[] = { 11u, 12u, 14u };
  static const uint8_t pins_c[] = { 7u, 8u };
  static const uint8_t pins_f[] = { 2u, 3u };
  for (uint32_t i = 0u; i < sizeof(pins_b); i++) {
    GPIO_PinModeSet(gpioPortB, pins_b[i], gpioModeInput, 0u);
  }
  for (uint32_t i = 0u; i < sizeof(pins_c); i++) {
    GPIO_PinModeSet(gpioPortC, pins_c[i], gpioModeInput, 0u);
  }
  for (uint8_t pin = 9u; pin <= 14u; pin++) {
    GPIO_PinModeSet(gpioPortD, pin, gpioModeInput, 0u);
  }
  for (uint32_t i = 0u; i < sizeof(pins_f); i++) {
    GPIO_PinModeSet(gpioPortF, pins_f[i], gpioModeInput, 0u);
  }
}

/* Sample the watched bits every 50 ms for ms milliseconds, logging every change. */
static void watch_for(uint32_t t_go, uint32_t ms, uint16_t last[4])
{
  const uint32_t t0 = svk_power_now_ticks();
  while (ms_since(t0) < ms) {
    uint16_t v[4];
    read_watch(v);
    if (memcmp(v, last, sizeof(v)) != 0) {
      memcpy(last, v, sizeof(v));
      if (g_log_n < N_LOG) {
        g_log_ms[g_log_n] = ms_since(t_go);
        for (uint32_t p = 0u; p < 4u; p++) {
          g_log_val[g_log_n][p] = v[p];
        }
      }
      g_log_n++;
    }
    svk_power_sleep_ms(50u);
  }
}

int main(void)
{
  CHIP_Init();
  CMU_ClockEnable(cmuClock_HFLE, true);
  WDOGn_Enable(DEFAULT_WDOG, false);
  CMU_HFRCOBandSet(cmuHFRCOFreq_38M0Hz);
  CMU_ClockSelectSet(cmuClock_HF, cmuSelect_HFRCO);
  CMU_ClockEnable(cmuClock_HFPER, true);
  CMU_ClockEnable(cmuClock_GPIO, true);

  GPIO_PinModeSet(SVK_AMP_EN_PORT, SVK_AMP_EN_PIN, gpioModePushPull, 0u);
  GPIO_PinModeSet(SVK_AUX_RAIL_PORT, SVK_AUX_RAIL_PIN, gpioModePushPull, 0u);
  svk_power_init();

  si4463_part_info_t rf;
  if (si4463_init(&rf)) {
    (void)si4463_sleep();
  } else {
    g_status = 0xE1u;
  }
  ext_flash_wake();
  ext_flash_sleep();

  busy_ms(1600u);   /* MSP430 CapTIvate boot, stock timing; also the SWD attach window */
  i2c1_setup();
  g_init_ok = stock_init() ? 1u : 0u;
  is31_set_rail(false);
  busy_ms(3000u);
  start_sensing();
  if (g_status == 0u) {
    g_status = 1u;
  }

  while (g_go == 0u) {
    (void)poll02(0u);
    svk_power_sleep_ms(500u);
  }
  watch_inputs();
  busy_ms(5u);
  uint16_t last[4];
  read_watch(last);
  for (uint32_t p = 0u; p < 4u; p++) {
    g_base[p] = last[p];
  }

  g_status = 2u;
  const uint32_t t_go = svk_power_now_ticks();
  for (uint32_t c = 0u; c < 3u; c++) {
    static const uint8_t c05_off[4] = { 0x05u, 0x02u, 0x00u, 0x00u };
    uint8_t r[4];
    g_cycle = c + 1u;
    if (msp_body(c05_off, sizeof(c05_off), r, 4u)) {
      g_off_ack |= 1u << c;
    }
    watch_for(t_go, 25000u, last);
    (void)poll02(t_go);
    watch_for(t_go, 10000u, last);
  }
#ifdef MSP_IRQ_POLL_SWEEP
  /* Does the post-read level hold without I2C, and what does a periodic 02 poll cost?
   * 30 min without any I2C, then 5 min each of 02 polls every 5 s, 2 s, 1 s and 0.5 s. */
  g_status = 4u;
  watch_for(t_go, 30u * 60u * 1000u, last);
  static const uint32_t k_poll_ms[4] = { 5000u, 2000u, 1000u, 500u };
  for (uint32_t k = 0u; k < 4u; k++) {
    g_status = 5u + k;
    const uint32_t t_k = svk_power_now_ticks();
    while (ms_since(t_k) < 5u * 60u * 1000u) {
      (void)poll02(t_go);
      svk_power_sleep_ms(k_poll_ms[k]);
    }
  }
#endif
  g_status = 3u;
  for (;;) {
    (void)poll02(0u);
    svk_power_sleep_ms(1000u);
  }
}
