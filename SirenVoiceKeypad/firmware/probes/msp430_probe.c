/*
 * GW-SVK MSP430FR2675 keypad bench probe (EM0, read over SWD by tools/msp430_scan.py and
 * tools/keypad_map.py). Not production firmware: it never sleeps and keeps the radio off.
 *
 *   make PROBE=msp430_probe                                   # keypad-map build (default)
 *   make PROBE=msp430_probe BUILD=build_msp430_scan EXTRA_CFLAGS=-DMSP430_SCAN_OPCODES  # + scan
 *   make PROBE=msp430_probe BUILD=build_gpio_watch EXTRA_CFLAGS=-DMSP430_GPIO_WATCH=1  # + pin watch
 *        (tools/msp430_gpio_watch.py; =2 / =3 add a pull-down / pull-up on the floating pins)
 *   make PROBE=msp430_probe BUILD=build_start1 EXTRA_CFLAGS=-DMSP430_START_TEST=1  # 1..7, see
 *        start_test_pre_boot() and main (tools/msp430_start_test.py runs them unattended)
 *   make PROBE=msp430_probe BUILD=build_keymap2 EXTRA_CFLAGS="-DMSP430_START_TEST=8 -DMSP430_EVENT_LOG"
 *        (tools/keypad_map.py: timestamped 02 events with 11/13/14/19/1C/1D/15 snapshots + 18 counts)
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

#ifdef MSP430_GPIO_WATCH
/* Free QFN-48 pins watched for an MSP430 -> EFR32 attention/IRQ line. MSP430_GPIO_WATCH selects the
 * pull on the pins with no known external pull (PB11 PB14 PC7 PC8): 1 = none, 2 = down, 3 = up.
 * PC6 (shared RESETn), PB12, PD14, PF2 and PF3 always stay plain inputs. */
#define N_WATCH   9u
#define N_WLOG    256u
#define WMARK     0x8000u   /* g_wlog_pins entry is a stage marker (low byte = stage) */
static const uint8_t k_wport[N_WATCH] = { gpioPortB, gpioPortB, gpioPortB, gpioPortC, gpioPortC,
                                          gpioPortC, gpioPortD, gpioPortF, gpioPortF };
static const uint8_t k_wpin[N_WATCH]  = { 11u, 12u, 14u, 6u, 7u, 8u, 14u, 2u, 3u };
static const uint8_t k_wpull[N_WATCH] = { 1u, 0u, 1u, 0u, 1u, 1u, 0u, 0u, 0u };
volatile uint16_t g_wlog_pins[N_WLOG];
volatile uint32_t g_wlog_ms[N_WLOG];
volatile uint32_t g_wlog_cnt;
volatile uint16_t g_wedges[N_WATCH];
volatile uint16_t g_wlast;
static uint32_t s_wt0;
static bool s_wready;

static uint16_t watch_read(void)
{
  uint16_t v = 0u;
  for (uint32_t i = 0u; i < N_WATCH; i++) {
    v |= (uint16_t)(GPIO_PinInGet((GPIO_Port_TypeDef)k_wport[i], k_wpin[i]) << i);
  }
  return v;
}

static void watch_log(uint16_t pins)
{
  const uint32_t ms = (uint32_t)(((uint64_t)(svk_power_now_ticks() - s_wt0) * 1000u) / SVK_RTCC_HZ);
  g_wlog_pins[g_wlog_cnt % N_WLOG] = pins;
  g_wlog_ms[g_wlog_cnt % N_WLOG]   = ms;
  g_wlog_cnt++;
}

static void watch_sample(void)
{
  if (!s_wready) {
    return;
  }
  const uint16_t v = watch_read();
  const uint16_t d = (uint16_t)(v ^ g_wlast);
  if (d != 0u) {
    for (uint32_t i = 0u; i < N_WATCH; i++) {
      if (((d >> i) & 1u) != 0u && g_wedges[i] != 0xFFFFu) {
        g_wedges[i]++;
      }
    }
    g_wlast = v;
    watch_log(v);
  }
}

static void watch_mark(uint8_t stage)
{
  if (s_wready) {
    watch_log((uint16_t)(WMARK | stage));
  }
}

static void watch_setup(void)
{
  for (uint32_t i = 0u; i < N_WATCH; i++) {
    const bool pull = (k_wpull[i] != 0u) && (MSP430_GPIO_WATCH >= 2);
    GPIO_PinModeSet((GPIO_Port_TypeDef)k_wport[i], k_wpin[i], pull ? gpioModeInputPull : gpioModeInput,
                    (MSP430_GPIO_WATCH == 3) ? 1u : 0u);
  }
  s_wt0 = svk_power_now_ticks();
  g_wlast = watch_read();
  s_wready = true;
  watch_log(g_wlast);   /* initial state */
}

/* Pulse the shared RESETn (PC6, DECT/ULE + MSP430) LOW for 20 ms, then release it to the external pull-up. */
static void watch_reset_msp430(void)
{
  GPIO_PinModeSet(gpioPortC, 6u, gpioModePushPull, 0u);
  const uint32_t t0 = svk_power_now_ticks();
  while ((svk_power_now_ticks() - t0) < (uint32_t)((20u * SVK_RTCC_HZ) / 1000u + 1u)) {
  }
  GPIO_PinModeSet(gpioPortC, 6u, gpioModeInput, 0u);
}
#else
static inline void watch_sample(void) {}
static inline void watch_mark(uint8_t stage) { (void)stage; }
#endif

static void wait_ms(uint32_t ms)
{
  const uint32_t t0 = svk_power_now_ticks();
  const uint32_t ticks = (uint32_t)(((uint64_t)ms * SVK_RTCC_HZ + 999u) / 1000u) + 1u;
  while ((svk_power_now_ticks() - t0) < ticks) {
    watch_sample();
  }
}

#ifdef MSP430_START_TEST
/* CapTIvate start experiments (worksheet section 3, item 2), run before the MSP430 boot wait:
 * 1 = PF6 aux rail HIGH, 2 = PC6 LOW for 200 ms then released (MSP430 boots after the EFR32),
 * 3 = PD14 HIGH, 4 = PF2 HIGH, 5 = PF3 HIGH. 6..9 change the loop (see main): 6 = no polling
 * for 3 s after the init, 7 = 15 and 17 before each sweep, 8 = 6 + 7, 9 = 8 + 11/03 and 0.33 s pace,
 * 10 = 6 + one 15/17/18 pass, then only 02 polls at 0.33 s, 11 = 6 + event-driven: every 0040
 * is answered with the stock wake sequence (stock_wake), 12 = 11 + 05 02 01 00 after each wake,
 * 13 = 12 + the stock end of an active session (04 rewrite, then 05 02 00 00, after each 0200),
 * 14 = 11 + unattended re-arm test (rearm_test: which command restarts active mode after 05 off),
 * 15 = 11 + keep_active: re-send 05 02 01 00 whenever the 0020 stream stops for 1.5 s. */
static void start_test_pre_boot(void)
{
#if MSP430_START_TEST == 1
  GPIO_PinModeSet(SVK_AUX_RAIL_PORT, SVK_AUX_RAIL_PIN, gpioModePushPull, 1u);
#elif MSP430_START_TEST == 2
  GPIO_PinModeSet(gpioPortC, 6u, gpioModePushPull, 0u);
  wait_ms(200u);
  GPIO_PinModeSet(gpioPortC, 6u, gpioModeInput, 0u);   /* external pull-up releases reset */
#elif MSP430_START_TEST == 3
  GPIO_PinModeSet(gpioPortD, 14u, gpioModePushPull, 1u);
#elif MSP430_START_TEST == 4
  GPIO_PinModeSet(gpioPortF, 2u, gpioModePushPull, 1u);
#elif MSP430_START_TEST == 5
  GPIO_PinModeSet(gpioPortF, 3u, gpioModePushPull, 1u);
#endif
}
#endif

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
    watch_sample();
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

#ifdef MSP430_EVENT_LOG
/* Per-event snapshot (tools/keypad_map.py attributes the events to pads by the operator's Enter
 * times read from g_now_ms). Snapshot layout (162 B): 11 (30 B) | 13 (30 B) | 14 (20 B) |
 * 19 (16 B) | 1C (24 B) | 1D (16 B) | 15 (26 B); 0xEE = read failed. For every event except the
 * periodic 0020, 17 02 00 00 and the 18 sweep follow (as stock does after an event) and the 192
 * 16-bit counts are kept in g_elog_r18 (index x * 8 + y; 0xFFFF = not read). */
#define N_ELOG    48u
#define SNAP_LEN  162u
volatile uint32_t g_now_ms;
volatile uint32_t g_elog_cnt;
volatile uint32_t g_elog_ms[N_ELOG];
volatile uint16_t g_elog_ev[N_ELOG];
volatile uint8_t  g_elog_snap[N_ELOG][SNAP_LEN];
volatile uint16_t g_elog_r18[N_ELOG][N_X * N_Y];

static void log_event(uint16_t ev, uint32_t ms)
{
  static const uint8_t ops[7]  = { 0x11u, 0x13u, 0x14u, 0x19u, 0x1Cu, 0x1Du, 0x15u };
  static const uint8_t plen[7] = { 30u, 30u, 20u, 16u, 24u, 16u, 26u };
  static const uint8_t c17[4]  = { 0x17u, 0x02u, 0x00u, 0x00u };
  const uint32_t slot = g_elog_cnt % N_ELOG;
  uint32_t off = 0u;

  g_elog_ms[slot] = ms;
  g_elog_ev[slot] = ev;
  for (uint32_t k = 0u; k < 7u; k++) {
    const uint8_t body[2] = { ops[k], 0x01u };
    uint8_t r[34];
    const bool ok = msp_body(body, sizeof(body), r, (uint16_t)(plen[k] + 4u));
    for (uint32_t i = 0u; i < plen[k]; i++) {
      g_elog_snap[slot][off + i] = ok ? r[2u + i] : 0xEEu;
    }
    off += plen[k];
  }
  for (uint32_t i = 0u; i < N_X * N_Y; i++) {
    g_elog_r18[slot][i] = 0xFFFFu;
  }
  if (ev != 0x0020u) {
    uint8_t r[4];
    (void)msp_body(c17, sizeof(c17), r, 4u);
    for (uint32_t x = 0u; x < N_X; x++) {
      for (uint32_t y = 0u; y < N_Y; y++) {
        const uint8_t body[4] = { 0x18u, 0x02u, (uint8_t)x, (uint8_t)y };
        uint8_t rx[9];
        if (msp_body(body, sizeof(body), rx, sizeof(rx)) && rx[0] == 0x18u) {
          g_elog_r18[slot][x * N_Y + y] = (uint16_t)((uint16_t)rx[4] | ((uint16_t)rx[5] << 8));
        }
      }
    }
  }
  g_elog_cnt++;
}
#endif

static void poll_events_and_state(uint32_t t_start)
{
  static const uint8_t c02[4] = { 0x02u, 0x02u, 0xFFu, 0xFFu };
  static const uint8_t c11[2] = { 0x11u, 0x01u };
  uint8_t r[34];

#ifdef MSP430_EVENT_LOG
  g_now_ms = elapsed_ms(t_start);
#endif
  if (msp_body(c02, sizeof(c02), r, 6u)) {
    const uint16_t ev = (uint16_t)((uint16_t)r[2] | ((uint16_t)r[3] << 8));
    if (ev != 0u) {
      g_evt_log[g_evt_cnt % N_EVT] = ev;
      g_evt_ms[g_evt_cnt % N_EVT]  = elapsed_ms(t_start);
      g_evt_cnt++;
#ifdef MSP430_EVENT_LOG
      log_event(ev, elapsed_ms(t_start));
#endif
    }
  }
#if defined(MSP430_START_TEST) && MSP430_START_TEST == 10
  (void)c11;
  if (false) {   /* stock reads 11 only after an event (log_event snapshot) */
#else
  if (msp_body(c11, sizeof(c11), r, 34u)) {
#endif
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

#if defined(MSP430_START_TEST) && (MSP430_START_TEST >= 11 && MSP430_START_TEST <= 15)
/* Start test 11: answer the MSP430 like the stock EFR32 (Saleae 20261202_172631). Poll 02 at about
 * 0.33 s; on a 0040 wake send 11, 15, 17 02 00 00, the 18 sweep (with a 02 poll after every row,
 * as stock polls 02 inside the sweep), 11 and 03. */
static uint16_t poll02(uint32_t t_start)
{
  static const uint8_t c02[4] = { 0x02u, 0x02u, 0xFFu, 0xFFu };
  uint8_t r[6];
  uint16_t ev = 0u;

#ifdef MSP430_EVENT_LOG
  g_now_ms = elapsed_ms(t_start);
#endif
  if (msp_body(c02, sizeof(c02), r, 6u)) {
    ev = (uint16_t)((uint16_t)r[2] | ((uint16_t)r[3] << 8));
    if (ev != 0u) {
      g_evt_log[g_evt_cnt % N_EVT] = ev;
      g_evt_ms[g_evt_cnt % N_EVT]  = elapsed_ms(t_start);
      g_evt_cnt++;
#ifdef MSP430_EVENT_LOG
      log_event(ev, elapsed_ms(t_start));
#endif
    }
  }
  return ev;
}

static void stock_wake(uint32_t t_start)
{
  static const uint8_t c11[2] = { 0x11u, 0x01u };
  static const uint8_t c15[2] = { 0x15u, 0x01u };
  static const uint8_t c17[4] = { 0x17u, 0x02u, 0x00u, 0x00u };
  static const uint8_t c03[2] = { 0x03u, 0x01u };
  uint8_t r[34];

  (void)msp_body(c11, sizeof(c11), r, 34u);
  (void)msp_body(c15, sizeof(c15), r, 30u);
  (void)msp_body(c17, sizeof(c17), r, 4u);
  for (int32_t y = (int32_t)N_Y - 1; y >= 0; y--) {
    for (uint32_t x = 0u; x < N_X; x++) {
      const uint8_t body[4] = { 0x18u, 0x02u, (uint8_t)x, (uint8_t)y };
      uint8_t rx[9];
      if (msp_body(body, sizeof(body), rx, sizeof(rx)) && rx[0] == 0x18u) {
        for (uint32_t i = 0u; i < 6u; i++) {
          g_r18[x][y][i] = rx[2u + i];
        }
        g_r18_ok[x][y] = 1u;
      } else {
        g_r18_fail++;
      }
    }
    (void)poll02(t_start);
  }
  (void)msp_body(c11, sizeof(c11), r, 34u);
  (void)msp_body(c03, sizeof(c03), r, 34u);
#if MSP430_START_TEST == 12 || MSP430_START_TEST == 13
  {   /* re-enable active scanning (stock init write; stock sends 05 02 00 00 to stop it) */
    static const uint8_t c05[6] = { 0x05u, 0x02u, 0x01u, 0x00u, 0x1Bu, 0x93u };
    (void)msp_cmd(c05, sizeof(c05), r, 4u);
  }
#endif
}
#endif

#if defined(MSP430_START_TEST) && MSP430_START_TEST == 13
/* Stock end of an active session (Saleae 20261202_172631): about 1 s after the touch event 0200
 * the EFR32 rewrites the 04 config with bytes 8-9 = CB 03, about 2 s after it sends 05 02 00 00. */
volatile uint32_t g_exit_cnt;

static void stock_exit_step(uint16_t ev, uint32_t now)
{
  static const uint8_t c04[34] = {
    0x04, 0x10, 0x14, 0x00, 0x4D, 0x01, 0x20, 0x00, 0xCB, 0x03, 0xFA, 0x00,
    0xE0, 0x01, 0x28, 0x14, 0x05, 0x05, 0x08, 0x07, 0x0A, 0x64, 0x03, 0x02,
    0x0A, 0x02, 0x03, 0x02, 0x03, 0xFE, 0x03, 0x03, 0x93, 0xB8
  };
  static const uint8_t c05_off[6] = { 0x05u, 0x02u, 0x00u, 0x00u, 0xC7u, 0x52u };
  static uint32_t t_touch;
  static uint8_t  phase;   /* 0 idle, 1 waiting for the 04 rewrite, 2 waiting for 05 off */
  uint8_t r[6];

  if ((ev & 0x0200u) != 0u) {
    t_touch = now;
    phase = 1u;
  }
  if (phase == 1u && now - t_touch >= 960u) {
    (void)msp_cmd(c04, sizeof(c04), r, 6u);
    phase = 2u;
  } else if (phase == 2u && now - t_touch >= 1960u) {
    (void)msp_cmd(c05_off, sizeof(c05_off), r, 4u);
    phase = 0u;
    g_exit_cnt++;
  }
}
#endif

#if defined(MSP430_START_TEST) && MSP430_START_TEST == 14
/* Start test 14 (unattended): which command brings the MSP430 back into active mode (the 0020
 * stream) after 05 02 00 00 stopped it? Per candidate: 05 off, count 0020 for 3 s (g_c_off20),
 * send the candidate, count 0020 for 5 s (g_c_on20), OR of all events (g_c_evor), 01 liveness. */
#define N_CAND 13u
volatile uint32_t g_boot20;
volatile uint32_t g_c_done;
volatile uint32_t g_c_off20[N_CAND];
volatile uint32_t g_c_on20[N_CAND];
volatile uint16_t g_c_evor[N_CAND];
volatile uint8_t  g_c_alive[N_CAND];

static uint32_t count20(uint32_t t_start, uint32_t ms, uint16_t *evor)
{
  const uint32_t t0 = elapsed_ms(t_start);
  uint32_t n = 0u;
  while (elapsed_ms(t_start) - t0 < ms) {
    const uint16_t ev = poll02(t_start);
    if ((ev & 0x0020u) != 0u) {
      n++;
    }
    if ((ev & 0x0040u) != 0u) {
      stock_wake(t_start);
    }
    *evor |= ev;
    wait_ms(310u);
  }
  return n;
}

static void body(uint8_t a, uint8_t b, uint8_t c, uint8_t d, size_t len)
{
  const uint8_t bd[4] = { a, b, c, d };
  uint8_t r[34];
  (void)msp_body(bd, len, r, (a == 0x01u) ? 28u : 4u);
}

static void send_cand(uint32_t k)
{
  static const uint8_t c04[34] = {
    0x04, 0x10, 0x14, 0x00, 0x4D, 0x01, 0x20, 0x00, 0x00, 0x04, 0xFA, 0x00,
    0xE0, 0x01, 0x28, 0x14, 0x05, 0x05, 0x08, 0x07, 0x0A, 0x64, 0x03, 0x02,
    0x0A, 0x02, 0x03, 0x02, 0x03, 0xFE, 0x03, 0x03, 0x91, 0x6D
  };
  uint8_t r[6];
  switch (k) {
    case 1u:  body(0x05u, 0x02u, 0x01u, 0x00u, 4u); break;
    case 2u:  (void)msp_cmd(c04, sizeof(c04), r, 6u); body(0x05u, 0x02u, 0x01u, 0x00u, 4u); break;
    case 3u:  body(0x07u, 0x02u, 0x00u, 0x00u, 4u); body(0x05u, 0x02u, 0x01u, 0x00u, 4u); break;
    case 4u:  body(0x1Bu, 0x02u, 0x01u, 0x00u, 4u); body(0x1Au, 0x02u, 0x01u, 0x00u, 4u); break;
    case 5u:  body(0x1Bu, 0x02u, 0x01u, 0x00u, 4u); body(0x1Au, 0x02u, 0x01u, 0x00u, 4u);
              body(0x05u, 0x02u, 0x01u, 0x00u, 4u); break;
    case 6u:  body(0x17u, 0x02u, 0x00u, 0x00u, 4u); break;
    case 7u:  (void)stock_init(); break;
    case 8u:  body(0x08u, 0x01u, 0u, 0u, 2u); break;   /* ACK-only actions from the opcode scan */
    case 9u:  body(0x0Du, 0x01u, 0u, 0u, 2u); break;
    case 10u: body(0x10u, 0x01u, 0u, 0u, 2u); break;
    case 11u: body(0x1Eu, 0x01u, 0u, 0u, 2u); break;
    case 12u: body(0x1Fu, 0x01u, 0u, 0u, 2u); break;
    default:  break;   /* 0 = control: nothing */
  }
}

static void rearm_test(uint32_t t_start)
{
  static const uint8_t c05_off[6] = { 0x05u, 0x02u, 0x00u, 0x00u, 0xC7u, 0x52u };
  static const uint8_t c01[2] = { 0x01u, 0x01u };
  uint16_t evor = 0u;
  uint8_t r[28];

  g_boot20 = count20(t_start, 15000u, &evor);
  for (uint32_t k = 0u; k < N_CAND; k++) {
    uint16_t e = 0u;
    (void)msp_cmd(c05_off, sizeof(c05_off), r, 4u);
    g_c_off20[k] = count20(t_start, 3000u, &e);
    send_cand(k);
    g_c_on20[k] = count20(t_start, 5000u, &e);
    g_c_evor[k] = e;
    g_c_alive[k] = msp_body(c01, sizeof(c01), r, 28u) ? 1u : 0u;
    if (g_c_alive[k] == 0u) {
      break;   /* the MSP430 stopped answering: do not go on */
    }
  }
  g_c_done = 1u;
}
#endif

#if defined(MSP430_START_TEST) && MSP430_START_TEST == 15
/* Start test 15: keep the MSP430 in active mode (05 02 01 00 restarts the 0020 stream, start
 * test 14) by sending 05 off, then 05 on, whenever no 0020 arrived for 1.5 s. */
volatile uint32_t g_rearm_cnt;

static void keep_active(uint16_t ev, uint32_t now)
{
  static uint32_t t_last20;
  if ((ev & 0x0020u) != 0u) {
    t_last20 = now;
  } else if (now - t_last20 > 1500u) {
    const uint8_t off[4] = { 0x05u, 0x02u, 0x00u, 0x00u };
    const uint8_t on[4]  = { 0x05u, 0x02u, 0x01u, 0x00u };
    uint8_t r[4];
    (void)msp_body(off, sizeof(off), r, 4u);   /* 05 on alone did not restart it; off first */
    wait_ms(300u);
    (void)msp_body(on, sizeof(on), r, 4u);
    t_last20 = now;
    g_rearm_cnt++;
  }
}
#endif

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
#ifdef MSP430_GPIO_WATCH
  watch_setup();
#endif
#ifdef MSP430_START_TEST
  start_test_pre_boot();
#endif
  wait_ms(1600u);   /* MSP430 CapTIvate boot, as in the stock timing */
  i2c1_setup();
  watch_mark(1u);   /* stock init start */
  g_init_ok = stock_init() ? 1u : 0u;
  watch_mark(2u);   /* stock init done */
  backlight_on();   /* after the 1.6 s wait: I2C0 / LED rail needs it after a cold POR */
  watch_mark(3u);   /* backlight on */
  g_stage = 1u;

#ifdef MSP430_SCAN_OPCODES
  if (g_init_ok != 0u) {
    opcode_scan();
  } else {
    g_abort_op = 0xFEu;   /* no ready reply from the stock init: do not scan */
  }
#endif
#if defined(MSP430_START_TEST) && (MSP430_START_TEST == 6 || MSP430_START_TEST >= 8)
  wait_ms(3000u);   /* stock: first event 2.4 s after the init, no polling before it */
#endif
  g_stage = 2u;
  g_done = 1u;

  const uint32_t t_start = svk_power_now_ticks();
  g_stage = 3u;
#ifdef MSP430_GPIO_WATCH
  bool reset_done = false;
#endif
  for (;;) {
#ifdef MSP430_GPIO_WATCH
    /* One MSP430 reboot ~20 s into the loop, to see its boot on the watched pins a second time. */
    if (!reset_done && elapsed_ms(t_start) > 20000u) {
      reset_done = true;
      watch_mark(4u);   /* PC6 reset pulse */
      watch_reset_msp430();
      wait_ms(1600u);
      watch_mark(5u);   /* second stock init start */
      (void)stock_init();
      watch_mark(6u);   /* second stock init done */
    }
#endif
    if (g_abort_op == 0xFFu) {
#if defined(MSP430_START_TEST) && (MSP430_START_TEST >= 11 && MSP430_START_TEST <= 15)
      (void)poll_events_and_state;   /* unused in this test build */
      (void)sweep_raw_counts;
      {
        const uint16_t ev = poll02(t_start);
        if ((ev & 0x0040u) != 0u) {
          stock_wake(t_start);
        }
#if MSP430_START_TEST == 13
        stock_exit_step(ev, elapsed_ms(t_start));
#elif MSP430_START_TEST == 15
        keep_active(ev, elapsed_ms(t_start));
#elif MSP430_START_TEST == 14
        static bool ran;
        if (!ran) {
          ran = true;
          rearm_test(t_start);
        }
#endif
      }
      wait_ms(310u);
#else
      poll_events_and_state(t_start);
#endif
#if defined(MSP430_START_TEST) && (MSP430_START_TEST >= 11 && MSP430_START_TEST <= 15)
      /* event-driven: nothing else per loop */
#elif defined(MSP430_START_TEST) && MSP430_START_TEST == 10
      if (g_loops == 0u) {   /* stock-like: one 15/17/18 pass after the first event, then 02 only */
        static const uint8_t c15[2] = { 0x15u, 0x01u };
        static const uint8_t c17[4] = { 0x17u, 0x02u, 0x00u, 0x00u };
        uint8_t r[30];
        (void)msp_body(c15, sizeof(c15), r, 30u);
        (void)msp_body(c17, sizeof(c17), r, 4u);
        sweep_raw_counts();
      }
      wait_ms(310u);
#else
#if defined(MSP430_START_TEST) && (MSP430_START_TEST == 7 || MSP430_START_TEST >= 8)
      {   /* stock follow-up reads before each raw-data sweep */
        static const uint8_t c15[2] = { 0x15u, 0x01u };
        static const uint8_t c17[4] = { 0x17u, 0x02u, 0x00u, 0x00u };
        uint8_t r[30];
        (void)msp_body(c15, sizeof(c15), r, 30u);
        (void)msp_body(c17, sizeof(c17), r, 4u);
      }
#endif
      sweep_raw_counts();
#endif
#if defined(MSP430_START_TEST) && MSP430_START_TEST == 9
      {   /* stock: 11 and 03 after the sweep, then poll at about 0.33 s */
        static const uint8_t c11[2] = { 0x11u, 0x01u };
        static const uint8_t c03[2] = { 0x03u, 0x01u };
        uint8_t r[34];
        (void)msp_body(c11, sizeof(c11), r, 34u);
        (void)msp_body(c03, sizeof(c03), r, 34u);
        wait_ms(310u);
      }
#endif
      g_loops++;
    }
    wait_ms(20u);
  }
}
