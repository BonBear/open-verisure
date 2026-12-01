#include "radio.h"

#include <string.h>

#include "em_core.h"
#include "em_device.h"
#include "em_emu.h"
#include "pa_conversions_efr32.h"
#include "rail.h"
#include "rail_config.h"

/* Calibrated sub-GHz TX power in deci-dBm (140 = +14.0 dBm, matching the EU 868.7-869.2 MHz
 * 25 mW ERP cap and stock GW-SD3 RSSI; conducted power at the PA pin, after matching + SAW filter
 * loss). Override with -DRADIO_TX_POWER_DBM=<deci-dBm> (1.8 V DC-DC curve range: -260..150). */
#ifndef RADIO_TX_POWER_DBM
#define RADIO_TX_POWER_DBM   140
#endif
#define RADIO_CHANNEL        0u
#define RADIO_TX_TIMEOUT_MS  100u

static RAIL_Handle_t s_rail;

/* Bring-up diagnostics, read over SWD. */
volatile uint32_t g_rail_first_ch;      /* first channel returned by RAIL_ConfigChannels */
volatile uint32_t g_rail_tx_power;      /* raw PA level RAIL reports back */
volatile int32_t  g_rail_tx_power_dbm;  /* quantized TX power in deci-dBm */
/* RAIL needs a power of two >= 64, aligned to RAIL_FIFO_ALIGNMENT */
static uint8_t s_tx_fifo[64] __attribute__((aligned(RAIL_FIFO_ALIGNMENT)));
static volatile bool s_tx_done;
static volatile bool s_tx_ok;

#define WOR_SAFETY_TIMEOUT_US  10000u

volatile uint32_t g_wor_init_err;
#ifdef RX_SNIFF_BENCH
volatile uint32_t g_sniff_ch_hop_ok;
volatile uint32_t g_sniff_sync;
volatile uint32_t g_wor_sync_bits;
volatile uint32_t g_wor_sync1;
volatile uint32_t g_wor_sync2;
volatile uint32_t g_wor_cache_ok;
#endif

static volatile bool s_rx_done;
static volatile bool s_rx_got_pkt;
static volatile bool s_rx_sync_seen;
static volatile bool s_rx_timer_done;
static volatile RAIL_RxPacketHandle_t s_rx_pkt_handle;
static RAIL_RxChannelHoppingConfigMultiMode_t s_wor_multi;
static bool s_duty_cycle_enabled;

static void rail_events(RAIL_Handle_t handle, RAIL_Events_t events)
{
  if (events & RAIL_EVENT_CAL_NEEDED) {
    (void)RAIL_Calibrate(handle, NULL, RAIL_CAL_ALL_PENDING);
  }
  if (events & RAIL_EVENT_TX_PACKET_SENT) {
    s_tx_ok = true;
    s_tx_done = true;
  }
  if (events & (RAIL_EVENT_TX_ABORTED | RAIL_EVENT_TX_BLOCKED | RAIL_EVENT_TX_UNDERFLOW)) {
    s_tx_ok = false;
    s_tx_done = true;
  }
  if (events & RAIL_EVENT_RX_SYNC1_DETECT) {
    s_rx_sync_seen = true;
#ifdef RX_SNIFF_BENCH
    g_sniff_sync++;
#endif
  }
  if (events & RAIL_EVENT_RX_PACKET_RECEIVED) {
    s_rx_pkt_handle = RAIL_HoldRxPacket(handle);
    s_rx_got_pkt = (s_rx_pkt_handle != RAIL_RX_PACKET_HANDLE_INVALID);
    s_rx_done = true;
  }
  if (events & (RAIL_EVENT_RX_TIMEOUT | RAIL_EVENT_RX_FIFO_OVERFLOW |
                RAIL_EVENT_RX_PACKET_ABORTED | RAIL_EVENT_RX_FRAME_ERROR)) {
    s_rx_done = true;
  }
  if (events & RAIL_EVENT_RX_DUTY_CYCLE_RX_END) {
    if (!(events & RAIL_EVENT_RX_PACKET_RECEIVED)) {
      RAIL_Idle(handle, RAIL_IDLE_ABORT, true);
    }
    s_rx_done = true;
  }
}

static RAIL_Config_t s_rail_cfg = {
  .eventsCallback = &rail_events,
};

bool radio_init(void)
{
  s_rail = RAIL_Init(&s_rail_cfg, NULL);
  if (s_rail == NULL) {
    return false;
  }
  if (RAIL_ConfigCal(s_rail, RAIL_CAL_ALL) != RAIL_STATUS_NO_ERROR) {
    return false;
  }
  g_rail_first_ch = RAIL_ConfigChannels(s_rail, channelConfigs[0], NULL);

  if (RAIL_InitTxPowerCurvesAlt(&RAIL_TxPowerCurvesDcdc) != RAIL_STATUS_NO_ERROR) {
    return false;
  }
  RAIL_TxPowerConfig_t pa = {
    .mode = RAIL_TX_POWER_MODE_SUBGIG_HP,
    .voltage = 1800,      /* mV, PA supply = DC-DC output */
    .rampTime = 10,       /* us */
  };
  if (RAIL_ConfigTxPower(s_rail, &pa) != RAIL_STATUS_NO_ERROR ||
      RAIL_SetTxPowerDbm(s_rail, RADIO_TX_POWER_DBM) != RAIL_STATUS_NO_ERROR) {
    return false;
  }
  g_rail_tx_power = RAIL_GetTxPower(s_rail);
  g_rail_tx_power_dbm = RAIL_GetTxPowerDbm(s_rail);
  static const RAIL_StateTransitions_t rx_trans = {
    .success = RAIL_RF_STATE_IDLE,
    .error = RAIL_RF_STATE_IDLE,
  };
  if (RAIL_SetRxTransitions(s_rail, &rx_trans) != RAIL_STATUS_NO_ERROR) {
    return false;
  }
  const RAIL_Events_t events = RAIL_EVENT_CAL_NEEDED | RAIL_EVENT_TX_PACKET_SENT |
                               RAIL_EVENT_TX_ABORTED | RAIL_EVENT_TX_BLOCKED |
                               RAIL_EVENT_TX_UNDERFLOW | RAIL_EVENT_RX_PACKET_RECEIVED |
                               RAIL_EVENT_RX_SYNC1_DETECT | RAIL_EVENT_RX_TIMEOUT |
                               RAIL_EVENT_RX_DUTY_CYCLE_RX_END | RAIL_EVENT_RX_FIFO_OVERFLOW |
                               RAIL_EVENT_RX_PACKET_ABORTED | RAIL_EVENT_RX_FRAME_ERROR;
  if (RAIL_ConfigEvents(s_rail, RAIL_EVENTS_ALL, events) != RAIL_STATUS_NO_ERROR) {
    return false;
  }
  if (RAIL_ConfigSleep(s_rail, RAIL_SLEEP_CONFIG_TIMERSYNC_DISABLED) != RAIL_STATUS_NO_ERROR) {
    return false;
  }
  return RAIL_SetTxFifo(s_rail, s_tx_fifo, 0, sizeof(s_tx_fifo)) == sizeof(s_tx_fifo);
}

radio_sleep_t radio_sleep(void)
{
  bool allowed = false;

  (void)RAIL_Idle(s_rail, RAIL_IDLE, true);
  if (RAIL_Sleep(0, &allowed) != RAIL_STATUS_NO_ERROR) {
    return RADIO_SLEEP_ERROR;
  }
  return allowed ? RADIO_SLEEP_DEEP : RADIO_SLEEP_SHALLOW;
}

void radio_wake(uint32_t slept_us)
{
  (void)RAIL_Wake(slept_us);
}

#ifdef RADIO_TEST_CW
/* Bench diagnostic: unmodulated carrier on channel ch (0 = 868.950 MHz, 1..33 = bench sweep
 * 868.750 + (ch - 1) * 12.5 kHz) until the next call or reset. */
bool radio_test_cw(uint16_t ch)
{
  (void)RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true);
  return RAIL_StartTxStream(s_rail, ch, RAIL_STREAM_CARRIER_WAVE) == RAIL_STATUS_NO_ERROR;
}
#endif

uint32_t radio_time_us(void)
{
  return RAIL_GetTime();
}

bool radio_send(const uint8_t *data, uint16_t len)
{
  s_tx_done = false;
  s_tx_ok = false;
  if (RAIL_WriteTxFifo(s_rail, data, len, true) != len) {
    return false;
  }
  if (RAIL_StartTx(s_rail, RADIO_CHANNEL, RAIL_TX_OPTIONS_DEFAULT, NULL) != RAIL_STATUS_NO_ERROR) {
    return false;
  }
  const uint32_t start = RAIL_GetTime();          /* us */
  while (!s_tx_done) {
    if ((RAIL_GetTime() - start) > RADIO_TX_TIMEOUT_MS * 1000u) {
      (void)RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true);
      return false;
    }
  }
  return s_tx_ok;
}

/* 0x2DD42DD4 MSB-first -> bit-reversed per byte for RAIL's LSB-first sync word register. */
static const RAIL_SyncWordConfig_t s_wor_sync = {
  .syncWordBits = 32u,
  .syncWord1 = 0x2BB42BB4UL,
  .syncWord2 = 0x2BB42BB4UL,
};

static const RAIL_SyncWordConfig_t s_tx_sync = {
  .syncWordBits = 32u,
  .syncWord1 = 0x89CB89CBUL,
  .syncWord2 = 0UL,
};

static void wor_safety_timer_cb(RAIL_Handle_t handle)
{
  (void)handle;
  s_rx_done = true;
}

static void rx_dl_timer_cb(RAIL_Handle_t handle)
{
  (void)handle;
  s_rx_timer_done = true;
}

static bool wor_apply_config(uint8_t mode)
{
  const bool use_dc = (mode == 2u || mode == 3u);
  g_wor_init_err = 0u;
  RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true);
  if (RAIL_SetFixedLength(s_rail, 8u) != 8u) {
    g_wor_init_err = 1u;
    radio_restore_tx();
    return false;
  }
  if (RAIL_ConfigSyncWords(s_rail, &s_wor_sync) != RAIL_STATUS_NO_ERROR) {
    g_wor_init_err = 2u;
    radio_restore_tx();
    return false;
  }
#ifdef RX_SNIFF_BENCH
  RAIL_SyncWordConfig_t rb = { 0 };
  if (RAIL_GetSyncWords(s_rail, &rb) == RAIL_STATUS_NO_ERROR) {
    g_wor_sync_bits = rb.syncWordBits;
    g_wor_sync1 = rb.syncWord1;
    g_wor_sync2 = rb.syncWord2;
  }
#endif

  RAIL_StateTiming_t timing = {
    .idleToRx = RAIL_TRANSITION_TIME_KEEP,
    .txToRx = RAIL_TRANSITION_TIME_KEEP,
    .idleToTx = RAIL_TRANSITION_TIME_KEEP,
    .rxToTx = RAIL_TRANSITION_TIME_KEEP,
    .rxSearchTimeout = use_dc ? 0u : 4000u,
    .txToRxSearchTimeout = RAIL_TRANSITION_TIME_KEEP,
    .txToTx = RAIL_TRANSITION_TIME_KEEP,
  };
  if (RAIL_SetStateTiming(s_rail, &timing) != RAIL_STATUS_NO_ERROR) {
    g_wor_init_err = 3u;
    radio_restore_tx();
    return false;
  }

  if (mode == 2u) {
    s_wor_multi.syncDetect = 4000u;
    s_wor_multi.preambleSense = 1300u;
    s_wor_multi.timingSense = 600u;
    s_wor_multi.timingReSense = 260u;
    s_wor_multi.status = 0u;
    const RAIL_RxDutyCycleConfig_t dc = {
      .mode = RAIL_RX_CHANNEL_HOPPING_MODE_MULTI_SENSE,
      .parameter = (RAIL_RxChannelHoppingParameter_t)(uintptr_t)&s_wor_multi,
      .delay = 100000UL,   /* long suspend delay; callback/sniff immediately calls RAIL_Idle */
      .delayMode = RAIL_RX_CHANNEL_HOPPING_DELAY_MODE_STATIC,
      .options = RAIL_RX_CHANNEL_HOPPING_OPTIONS_NONE,
      .rssiThresholdDbm = 0,
      .reserved2 = { 0u },
    };
    if (RAIL_ConfigRxDutyCycle(s_rail, &dc) != RAIL_STATUS_NO_ERROR) {
      g_wor_init_err = 4u;
      radio_restore_tx();
      return false;
    }
    if (RAIL_EnableRxDutyCycle(s_rail, true) != RAIL_STATUS_NO_ERROR) {
      g_wor_init_err = 5u;
      radio_restore_tx();
      return false;
    }
    s_duty_cycle_enabled = true;
  } else if (mode == 3u) {
    const RAIL_RxDutyCycleConfig_t dc = {
      .mode = RAIL_RX_CHANNEL_HOPPING_MODE_TIMEOUT_WITH_OPTIONS,
      .parameter = 4000u,  /* stay up to 4000 us when carrier >= -88 dBm */
      .delay = 100000UL,
      .delayMode = RAIL_RX_CHANNEL_HOPPING_DELAY_MODE_STATIC,
      .options = RAIL_RX_CHANNEL_HOPPING_OPTION_RSSI_THRESHOLD,
      .rssiThresholdDbm = -88,
      .reserved2 = { 0u },
    };
    if (RAIL_ConfigRxDutyCycle(s_rail, &dc) != RAIL_STATUS_NO_ERROR) {
      g_wor_init_err = 4u;
      radio_restore_tx();
      return false;
    }
    if (RAIL_EnableRxDutyCycle(s_rail, true) != RAIL_STATUS_NO_ERROR) {
      g_wor_init_err = 5u;
      radio_restore_tx();
      return false;
    }
    s_duty_cycle_enabled = true;
  } else if (s_duty_cycle_enabled) {
    (void)RAIL_EnableRxDutyCycle(s_rail, false);
    s_duty_cycle_enabled = false;
  }
  return true;
}

bool radio_wor_init(uint8_t mode)
{
  const bool ch_hop_ok = RAIL_SupportsChannelHopping(s_rail);
#ifdef RX_SNIFF_BENCH
  g_sniff_ch_hop_ok = ch_hop_ok ? 1u : 0u;
#endif
  if ((mode == 2u || mode == 3u) && !ch_hop_ok) {
    g_wor_init_err = 6u;
    return false;
  }
  RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true);
  return wor_apply_config(mode);
}

bool radio_wor_sniff(uint8_t out_pkt[8], int8_t *out_rssi, uint32_t *out_us)
{
  const uint32_t t0 = RAIL_GetTime();
  bool got = false;

  s_rx_done = false;
  s_rx_got_pkt = false;
  s_rx_pkt_handle = RAIL_RX_PACKET_HANDLE_INVALID;

  if (RAIL_SetTimer(s_rail, WOR_SAFETY_TIMEOUT_US, RAIL_TIME_DELAY, &wor_safety_timer_cb) ==
      RAIL_STATUS_NO_ERROR) {
    if (RAIL_StartRx(s_rail, RADIO_WOR_CHANNEL, NULL) == RAIL_STATUS_NO_ERROR) {
      CORE_DECLARE_IRQ_STATE;
      CORE_ENTER_CRITICAL();
      while (!s_rx_done) {
        if ((RAIL_GetTime() - t0) >= WOR_SAFETY_TIMEOUT_US) {
          break;
        }
        EMU_EnterEM1();
        CORE_EXIT_CRITICAL();
        CORE_ENTER_CRITICAL();
      }
      CORE_EXIT_CRITICAL();
    }
  }

  RAIL_CancelTimer(s_rail);
  RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true);

  if (s_rx_got_pkt && s_rx_pkt_handle != RAIL_RX_PACKET_HANDLE_INVALID) {
    RAIL_RxPacketInfo_t info;
    const RAIL_RxPacketHandle_t h = RAIL_GetRxPacketInfo(s_rail, s_rx_pkt_handle, &info);
    if (h != RAIL_RX_PACKET_HANDLE_INVALID) {
      if ((info.packetStatus == RAIL_RX_PACKET_READY_SUCCESS ||
           info.packetStatus == RAIL_RX_PACKET_READY_CRC_ERROR) &&
          info.packetBytes == 8u && out_pkt != NULL) {
        RAIL_CopyRxPacket(out_pkt, &info);
        if (out_rssi != NULL) {
          RAIL_RxPacketDetails_t details = {
            .timeReceived = {
              .totalPacketBytes = info.packetBytes,
              .timePosition = RAIL_PACKET_TIME_INVALID,
            },
          };
          *out_rssi = (RAIL_GetRxPacketDetails(s_rail, h, &details) == RAIL_STATUS_NO_ERROR)
                        ? details.rssi : RAIL_RSSI_INVALID_DBM;
        }
        got = true;
      }
      (void)RAIL_ReleaseRxPacket(s_rail, h);
    }
    s_rx_got_pkt = false;
    s_rx_pkt_handle = RAIL_RX_PACKET_HANDLE_INVALID;
  }

  if (out_us != NULL) {
    *out_us = RAIL_GetTime() - t0;
  }
  return got;
}

void radio_restore_tx(void)
{
  RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true);
  if (s_duty_cycle_enabled) {
    (void)RAIL_EnableRxDutyCycle(s_rail, false);
    s_duty_cycle_enabled = false;
  }
  (void)RAIL_ConfigSyncWords(s_rail, &s_tx_sync);
  (void)RAIL_SetFixedLength(s_rail, PKT_AIR_LEN);
  RAIL_StateTiming_t timing = {
    .idleToRx = RAIL_TRANSITION_TIME_KEEP,
    .txToRx = RAIL_TRANSITION_TIME_KEEP,
    .idleToTx = RAIL_TRANSITION_TIME_KEEP,
    .rxToTx = RAIL_TRANSITION_TIME_KEEP,
    .rxSearchTimeout = 0u,
    .txToRxSearchTimeout = RAIL_TRANSITION_TIME_KEEP,
    .txToTx = RAIL_TRANSITION_TIME_KEEP,
  };
  (void)RAIL_SetStateTiming(s_rail, &timing);
}

void radio_enter_wor(uint8_t mode)
{
  (void)wor_apply_config(mode);
}

bool radio_recv_downlink(uint8_t out_air[PKT_AIR_LEN], const char *expected_id,
                         uint32_t timeout_ms)
{
  if (out_air == NULL || expected_id == NULL || timeout_ms == 0u) {
    return false;
  }

  const uint32_t t0 = RAIL_GetTime();
  const uint32_t timeout_us = timeout_ms * 1000u;
  bool ok = false;

  for (uint32_t attempt = 0u; attempt < 3u && !ok; attempt++) {
    const uint32_t elapsed = RAIL_GetTime() - t0;
    if (elapsed >= timeout_us) {
      break;
    }
    const uint32_t rem_us = timeout_us - elapsed;

    RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true);
    s_rx_done = false;
    s_rx_got_pkt = false;
    s_rx_sync_seen = false;
    s_rx_timer_done = false;
    s_rx_pkt_handle = RAIL_RX_PACKET_HANDLE_INVALID;
    bool grace_used = false;

    if (RAIL_SetTimer(s_rail, rem_us, RAIL_TIME_DELAY, &rx_dl_timer_cb) != RAIL_STATUS_NO_ERROR) {
      break;
    }
    if (RAIL_StartRx(s_rail, RADIO_CHANNEL, NULL) == RAIL_STATUS_NO_ERROR) {
      CORE_DECLARE_IRQ_STATE;
      CORE_ENTER_CRITICAL();
      while (!s_rx_done) {
        if (s_rx_timer_done) {
          if (s_rx_sync_seen && !grace_used) {
            grace_used = true;
            s_rx_timer_done = false;
            s_rx_sync_seen = false;
            CORE_EXIT_CRITICAL();
            if (RAIL_SetTimer(s_rail, 10000u, RAIL_TIME_DELAY, &rx_dl_timer_cb) !=
                RAIL_STATUS_NO_ERROR) {
              CORE_ENTER_CRITICAL();
              break;
            }
            CORE_ENTER_CRITICAL();
            continue;
          }
          break;
        }
        EMU_EnterEM1();
        CORE_EXIT_CRITICAL();
        CORE_ENTER_CRITICAL();
      }
      CORE_EXIT_CRITICAL();
    }
    RAIL_CancelTimer(s_rail);
    RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true);

    if (s_rx_got_pkt && s_rx_pkt_handle != RAIL_RX_PACKET_HANDLE_INVALID) {
      RAIL_RxPacketInfo_t info;
      const RAIL_RxPacketHandle_t h = RAIL_GetRxPacketInfo(s_rail, s_rx_pkt_handle, &info);
      if (h != RAIL_RX_PACKET_HANDLE_INVALID) {
        if (info.packetStatus == RAIL_RX_PACKET_READY_SUCCESS &&
            info.packetBytes == PKT_AIR_LEN) {
          uint8_t buf[PKT_AIR_LEN];
          RAIL_CopyRxPacket(buf, &info);
          const uint16_t rx_crc =
            (uint16_t)(((uint16_t)buf[PKT_LEN] << 8) | buf[PKT_LEN + 1u]);
          if (pkt_crc16(buf, PKT_LEN) == rx_crc &&
              memcmp(buf, expected_id, PKT_ID_LEN) == 0) {
            memcpy(out_air, buf, PKT_AIR_LEN);
            ok = true;
          }
        }
        (void)RAIL_ReleaseRxPacket(s_rail, h);
      }
      s_rx_got_pkt = false;
      s_rx_pkt_handle = RAIL_RX_PACKET_HANDLE_INVALID;
    }
    if (!ok && s_rx_timer_done) {
      break;
    }
  }

  RAIL_CancelTimer(s_rail);
  RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true);
  return ok;
}
