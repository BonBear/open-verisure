/*
 * GW-SVK MSP430FR2675 keypad bench probe (EM0, read over SWD by tools/msp430_scan.py and
 * tools/keypad_map.py). Not production firmware: it never sleeps and keeps the radio off.
 *
 *   make PROBE=msp430_probe                                   # keypad-map build (default)
 *   make PROBE=msp430_probe BUILD=build_msp430_scan EXTRA_CFLAGS=-DMSP430_SCAN_OPCODES  # + scan
 *
 * 1. Stock boot init: the stock EFR32 command sequence and bytes from Saleae 20261202_172631
 *    (01 polls, 03, 04, 09, 0C, 01, 07, 05, 02, 1B, 1A).
 * 2. (MSP430_SCAN_OPCODES only) send "<op> 01 <crc>" for op 0x00..0x1F, store the raw 64-byte
 *    reply, and check that "01 01" still answers after every opcode; abort on the first failure.
 *    Write-style opcodes (04 05 07 1A 1B), the ACK-only action opcodes found by the first scan
 *    (08 0D 10 17 1E 1F) and 0x0E are never sent: 0x0E silenced the MSP430 until the next power
 *    cycle on 2026-12-04. The scan is skipped when the stock init did not get a ready reply.
 * 3. Loop: poll the 02 event register (log non-zero events), snapshot the 11 reply, and sweep the
 *    stock raw-data read "18 02 <x 0..23> <y 7..0>" with min/max tracking of the 16-bit count.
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
#include "is31fl3235a.h"
#include "msp430_keypad.h"
#include "power.h"

#define RESP_LEN  64u
#define N_OPS     32u
#define N_X       24u
#define N_Y       8u
#define N_EVT     32u

/* Opcode status: 0 = not run, 1 = write NACK, 2 = read failed, 3 = read ok, 4 = skipped. */
volatile uint32_t g_stage;      /* 1 = init done, 2 = scan done, 3 = loop running */
volatile uint32_t g_done;
volatile uint32_t g_abort_op;   /* 0xFF = no abort */
volatile uint8_t  g_init_ok;
volatile uint8_t  g_led_ok;   /* 1 = both IS31FL3235A backlight drivers ACKed */
#ifdef MSP430_SCAN_OPCODES
volatile uint8_t  g_op_status[N_OPS];
volatile uint8_t  g_op_health[N_OPS];
volatile uint8_t  g_op_resp[N_OPS][RESP_LEN];
#endif
volatile uint8_t  g_r18_ok[N_X][N_Y];
volatile uint8_t  g_r18[N_X][N_Y][6];
volatile uint16_t g_r18_min[N_X][N_Y];
volatile uint16_t g_r18_max[N_X][N_Y];
volatile uint32_t g_r18_fail;
volatile uint32_t g_loops;
volatile uint32_t g_evt_cnt;
volatile uint16_t g_evt_log[N_EVT];
volatile uint32_t g_evt_ms[N_EVT];
volatile uint8_t  g_r11[30];
volatile uint32_t g_r11_changes;

static void wait_ms(uint32_t ms)
{
  const uint32_t t0 = svk_power_now_ticks();
  const uint32_t ticks = (uint32_t)(((uint64_t)ms * SVK_RTCC_HZ + 999u) / 1000u) + 1u;
  while ((svk_power_now_ticks() - t0) < ticks) {
  }
}

static uint32_t elapsed_ms(uint32_t t0)
{
  return (uint32_t)(((uint64_t)(svk_power_now_ticks() - t0) * 1000u) / SVK_RTCC_HZ);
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

/* Write a complete frame, read rx_len bytes back and verify the reply CRC. */
static bool msp_cmd(const uint8_t *tx, uint16_t tx_len, uint8_t *rx, uint16_t rx_len)
{
  return i2c1_xfer(tx, tx_len, NULL, 0u) && i2c1_xfer(NULL, 0u, rx, rx_len) &&
         msp430_verify_frame(rx, rx_len);
}

/* Build "<body> <crc>" and run msp_cmd. */
static bool msp_body(const uint8_t *body, size_t body_len, uint8_t *rx, uint16_t rx_len)
{
  uint8_t frame[8];
  const size_t n = msp430_build_frame(frame, sizeof(frame), body, body_len);
  return n != 0u && msp_cmd(frame, (uint16_t)n, rx, rx_len);
}

static void i2c1_setup(void)
{
  GPIO_PinModeSet(SVK_KEYPAD_SDA_PORT, SVK_KEYPAD_SDA_PIN, gpioModeWiredAnd, 1u);
  GPIO_PinModeSet(SVK_KEYPAD_SCL_PORT, SVK_KEYPAD_SCL_PIN, gpioModeWiredAnd, 1u);
  SVK_KEYPAD_I2C->ROUTELOC0 = SVK_KEYPAD_LOC_SDA | SVK_KEYPAD_LOC_SCL;
  SVK_KEYPAD_I2C->ROUTEPEN  = I2C_ROUTEPEN_SDAPEN | I2C_ROUTEPEN_SCLPEN;
  I2C_Init_TypeDef init = I2C_INIT_DEFAULT;
  init.freq = I2C_FREQ_STANDARD_MAX;
  I2C_Init(SVK_KEYPAD_I2C, &init);
}

/* Stock boot sequence in capture order (Saleae 20261202_172631, t = 3.41..3.66 s). */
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
    wait_ms(50u);
  }
  (void)msp_cmd(cmd_03, sizeof(cmd_03), rx, 34u);
  (void)msp_cmd(cmd_04, sizeof(cmd_04), rx, 6u);
  (void)msp_cmd(cmd_09, sizeof(cmd_09), rx, 8u);
  (void)msp_cmd(cmd_0c, sizeof(cmd_0c), rx, 7u);
  (void)msp_cmd(cmd_01, sizeof(cmd_01), rx, 28u);
  (void)msp_cmd(cmd_07, sizeof(cmd_07), rx, 4u);
  (void)msp_cmd(cmd_05, sizeof(cmd_05), rx, 4u);
  (void)msp_cmd(cmd_02, sizeof(cmd_02), rx, 6u);
  wait_ms(67u);   /* stock gap before 1B */
  (void)msp_cmd(cmd_1b, sizeof(cmd_1b), rx, 4u);
  (void)msp_cmd(cmd_1a, sizeof(cmd_1a), rx, 4u);
  return up;
}

#ifdef MSP430_SCAN_OPCODES
static bool msp_alive(void)
{
  static const uint8_t body[2] = { 0x01u, 0x01u };
  uint8_t rx[28];
  for (uint32_t i = 0u; i < 3u; i++) {
    if (msp_body(body, sizeof(body), rx, sizeof(rx))) {
      return true;
    }
    wait_ms(20u);
  }
  return false;
}

static bool never_send(uint8_t op)
{
  switch (op) {
    case 0x04u: case 0x05u: case 0x07u: case 0x1Au: case 0x1Bu:   /* stock writes */
    case 0x08u: case 0x0Du: case 0x10u: case 0x17u: case 0x1Eu: case 0x1Fu:   /* ACK-only actions */
    case 0x0Eu:                                                   /* silences the MSP430 */
      return true;
    default:
      return false;
  }
}

static void opcode_scan(void)
{
  for (uint32_t op = 0u; op < N_OPS; op++) {
    uint8_t rx[RESP_LEN];
    uint8_t frame[8];
    const uint8_t poll02[4] = { 0x02u, 0x02u, 0xFFu, 0xFFu };
    const uint8_t read1[2]  = { (uint8_t)op, 0x01u };

    if (never_send((uint8_t)op)) {
      g_op_status[op] = 4u;
    } else {
      const size_t n = (op == 0x02u)
                           ? msp430_build_frame(frame, sizeof(frame), poll02, sizeof(poll02))
                           : msp430_build_frame(frame, sizeof(frame), read1, sizeof(read1));
      if (n == 0u || !i2c1_xfer(frame, (uint16_t)n, NULL, 0u)) {
        g_op_status[op] = 1u;
      } else {
        wait_ms(5u);
        memset(rx, 0xEE, sizeof(rx));
        g_op_status[op] = i2c1_xfer(NULL, 0u, rx, RESP_LEN) ? 3u : 2u;
        for (uint32_t i = 0u; i < RESP_LEN; i++) {
          g_op_resp[op][i] = rx[i];
        }
      }
    }
    const bool alive = msp_alive();
    g_op_health[op] = alive ? 1u : 0u;
    if (!alive) {
      g_abort_op = op;
      return;
    }
  }
}
#endif

static void poll_events_and_state(uint32_t t_start)
{
  static const uint8_t c02[4] = { 0x02u, 0x02u, 0xFFu, 0xFFu };
  static const uint8_t c11[2] = { 0x11u, 0x01u };
  uint8_t r[34];

  if (msp_body(c02, sizeof(c02), r, 6u)) {
    const uint16_t ev = (uint16_t)((uint16_t)r[2] | ((uint16_t)r[3] << 8));
    if (ev != 0u) {
      g_evt_log[g_evt_cnt % N_EVT] = ev;
      g_evt_ms[g_evt_cnt % N_EVT]  = elapsed_ms(t_start);
      g_evt_cnt++;
    }
  }
  if (msp_body(c11, sizeof(c11), r, 34u)) {
    bool diff = false;
    for (uint32_t i = 0u; i < 30u; i++) {
      diff = diff || (g_r11[i] != r[2u + i]);
      g_r11[i] = r[2u + i];
    }
    if (diff) {
      g_r11_changes++;
    }
  }
}

static void sweep_raw_counts(void)
{
  for (int32_t y = (int32_t)N_Y - 1; y >= 0; y--) {
    for (uint32_t x = 0u; x < N_X; x++) {
      const uint8_t body[4] = { 0x18u, 0x02u, (uint8_t)x, (uint8_t)y };
      uint8_t rx[9];
      if (!msp_body(body, sizeof(body), rx, sizeof(rx)) || rx[0] != 0x18u) {
        g_r18_fail++;
        continue;
      }
      const uint16_t count = (uint16_t)((uint16_t)rx[4] | ((uint16_t)rx[5] << 8));
      for (uint32_t i = 0u; i < 6u; i++) {
        g_r18[x][y][i] = rx[2u + i];
      }
      g_r18_ok[x][y] = 1u;
      if (count < g_r18_min[x][y]) {
        g_r18_min[x][y] = count;
      }
      if (count > g_r18_max[x][y]) {
        g_r18_max[x][y] = count;
      }
    }
  }
}

/* Light every channel of both IS31FL3235A drivers at a low, constant level.
 * Constant light does not move the CapTIvate baseline; the result is kept in g_led_ok. */
static void backlight_on(void)
{
  bool ok = is31_init();
  for (uint8_t ch = 1u; ch <= IS31_NUM_CHANNELS; ch++) {
    ok = is31_set_pwm(SVK_LED_ADDR_KEYS, ch, 0x40u) && ok;
    ok = is31_set_pwm(SVK_LED_ADDR_MAIN, ch, 0x20u) && ok;
  }
  ok = is31_update(SVK_LED_ADDR_KEYS) && ok;
  ok = is31_update(SVK_LED_ADDR_MAIN) && ok;
  g_led_ok = ok ? 1u : 0u;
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
  CMU_ClockEnable(SVK_KEYPAD_I2C_CLK, true);

  /* Speaker amplifier and auxiliary rail stay OFF. */
  GPIO_PinModeSet(SVK_AMP_EN_PORT, SVK_AMP_EN_PIN, gpioModePushPull, 0u);
  GPIO_PinModeSet(SVK_AUX_RAIL_PORT, SVK_AUX_RAIL_PIN, gpioModePushPull, 0u);

  g_abort_op = 0xFFu;
  for (uint32_t x = 0u; x < N_X; x++) {
    for (uint32_t y = 0u; y < N_Y; y++) {
      g_r18_min[x][y] = 0xFFFFu;
    }
  }
  svk_power_init();
  wait_ms(1600u);   /* MSP430 CapTIvate boot, as in the stock timing */
  i2c1_setup();
  g_init_ok = stock_init() ? 1u : 0u;
  backlight_on();   /* after the 1.6 s wait: I2C0 / LED rail needs it after a cold POR */
  g_stage = 1u;

#ifdef MSP430_SCAN_OPCODES
  if (g_init_ok != 0u) {
    opcode_scan();
  } else {
    g_abort_op = 0xFEu;   /* no ready reply from the stock init: do not scan */
  }
#endif
  g_stage = 2u;
  g_done = 1u;

  const uint32_t t_start = svk_power_now_ticks();
  g_stage = 3u;
  for (;;) {
    if (g_abort_op == 0xFFu) {
      poll_events_and_state(t_start);
      sweep_raw_counts();
      g_loops++;
    }
    wait_ms(20u);
  }
}
