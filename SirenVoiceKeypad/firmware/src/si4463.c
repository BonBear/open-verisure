#include "si4463.h"

#include <stddef.h>
#include <string.h>

#include "board.h"
#include "em_cmu.h"
#include "em_gpio.h"
#include "em_usart.h"
#include "power.h"

#define SI4463_CMD_PART_INFO       0x01u
#define SI4463_CMD_POWER_UP        0x02u
#define SI4463_CMD_SET_PROPERTY    0x11u
#define SI4463_CMD_GPIO_PIN_CFG    0x13u
#define SI4463_CMD_FIFO_INFO       0x15u
#define SI4463_CMD_GET_INT_STATUS  0x20u
#define SI4463_CMD_START_TX        0x31u
#define SI4463_CMD_START_RX        0x32u
#define SI4463_CMD_CHANGE_STATE    0x34u
#define SI4463_CMD_READ_CMD_BUFF   0x44u
#define SI4463_CMD_WRITE_TX_FIFO   0x66u
#define SI4463_CMD_READ_RX_FIFO    0x77u

#define SI4463_STATE_SLEEP         0x01u
#define SI4463_STATE_READY         0x03u
#define SI4463_STATE_RX            0x08u

#define SI4463_CTS_RETRIES         25000u
#define SI4463_TX_POLL_RETRIES     50000u

static void delay_loops(uint32_t loops)
{
  for (volatile uint32_t i = 0u; i < loops; i++) {
    /* busy wait for short reset/POR guards */
  }
}

static inline void cs_low(void)
{
  GPIO_PinOutClear(SVK_RF_NSEL_PORT, SVK_RF_NSEL_PIN);
}

static inline void cs_high(void)
{
  GPIO_PinOutSet(SVK_RF_NSEL_PORT, SVK_RF_NSEL_PIN);
}

static uint8_t spi_xfer(uint8_t b)
{
  return USART_SpiTransfer(SVK_SPI_USART, b);
}

static bool wait_cts(uint8_t *resp, size_t resp_len)
{
  for (uint32_t tries = 0u; tries < SI4463_CTS_RETRIES; tries++) {
    cs_low();
    (void)spi_xfer(SI4463_CMD_READ_CMD_BUFF);
    const uint8_t cts = spi_xfer(0xFFu);
    if (cts == 0xFFu) {
      for (size_t i = 0u; i < resp_len; i++) {
        resp[i] = spi_xfer(0xFFu);
      }
      cs_high();
      return true;
    }
    cs_high();
  }
  return false;
}

static bool send_cmd(const uint8_t *cmd, size_t cmd_len, uint8_t *resp, size_t resp_len)
{
  if (!wait_cts(NULL, 0u)) {
    return false;
  }
  cs_low();
  for (size_t i = 0u; i < cmd_len; i++) {
    (void)spi_xfer(cmd[i]);
  }
  cs_high();
  return wait_cts(resp, resp_len);
}

static bool set_props(uint8_t group, uint8_t start_prop, const uint8_t *vals, uint8_t count)
{
  if (count == 0u || count > 12u) {
    return false;
  }
  uint8_t buf[4u + 12u];
  buf[0] = SI4463_CMD_SET_PROPERTY;
  buf[1] = group;
  buf[2] = count;
  buf[3] = start_prop;
  memcpy(&buf[4], vals, count);
  return send_cmd(buf, (size_t)(4u + count), NULL, 0u);
}

static void spi_bus_init(void)
{
  CMU_ClockEnable(cmuClock_GPIO, true);
  CMU_ClockEnable(SVK_SPI_CLOCK, true);

  /* Park GD25Q128EWIG Flash CS# HIGH first so it never drives MISO during Si4463 traffic. */
  GPIO_PinModeSet(SVK_FLASH_CS_PORT, SVK_FLASH_CS_PIN, gpioModePushPull, 1u);
  GPIO_PinModeSet(SVK_RF_NSEL_PORT,  SVK_RF_NSEL_PIN,  gpioModePushPull, 1u);
  GPIO_PinModeSet(SVK_RF_SDN_PORT,   SVK_RF_SDN_PIN,   gpioModePushPull, 1u);
  GPIO_PinModeSet(SVK_RF_NIRQ_PORT,  SVK_RF_NIRQ_PIN,  gpioModeInputPull, 1u);

  GPIO_PinModeSet(SVK_SPI_MOSI_PORT, SVK_SPI_MOSI_PIN, gpioModePushPull, 0u);
  GPIO_PinModeSet(SVK_SPI_MISO_PORT, SVK_SPI_MISO_PIN, gpioModeInput,    0u);
  GPIO_PinModeSet(SVK_SPI_SCLK_PORT, SVK_SPI_SCLK_PIN, gpioModePushPull, 0u);

  USART_InitSync_TypeDef init = USART_INITSYNC_DEFAULT;
  init.baudrate  = 4000000u;           /* conservative 4 MHz (stock runs 9.6 MHz) */
  init.clockMode = usartClockMode0;    /* CPOL=0, CPHA=0 */
  init.msbf      = true;               /* USART_INITSYNC_DEFAULT has msbf=false! */
  USART_InitSync(SVK_SPI_USART, &init);

  SVK_SPI_USART->ROUTELOC0 = SVK_SPI_LOC_TX | SVK_SPI_LOC_RX | SVK_SPI_LOC_CLK;
  /* Manual CS on PA3: keep CSPEN=0 so PD15 (flash) and PA3 (Si4463) never collide. */
  SVK_SPI_USART->ROUTEPEN  = USART_ROUTEPEN_TXPEN | USART_ROUTEPEN_RXPEN | USART_ROUTEPEN_CLKPEN;
}

bool si4463_init(si4463_part_info_t *info_out)
{
  spi_bus_init();

  /* Hardware reset via SDN (active HIGH >= 100 us, then LOW and wait ~6 ms for POR). */
  GPIO_PinOutSet(SVK_RF_SDN_PORT, SVK_RF_SDN_PIN);
  delay_loops(20000u);
  GPIO_PinOutClear(SVK_RF_SDN_PORT, SVK_RF_SDN_PIN);
  delay_loops(80000u);

  /* POWER_UP: FUNC=1 (EZRadioPRO), XTAL (0x00), 26,000,000 Hz (0x018CBA80). */
  static const uint8_t cmd_power_up[7] = {
    SI4463_CMD_POWER_UP, 0x01u, 0x00u, 0x01u, 0x8Cu, 0xBAu, 0x80u
  };
  if (!send_cmd(cmd_power_up, sizeof(cmd_power_up), NULL, 0u)) {
    return false;
  }

  /* Clear pending power-on interrupts. */
  static const uint8_t cmd_clr_int[4] = { SI4463_CMD_GET_INT_STATUS, 0x00u, 0x00u, 0x00u };
  uint8_t int_resp[8];
  if (!send_cmd(cmd_clr_int, sizeof(cmd_clr_int), int_resp, sizeof(int_resp))) {
    return false;
  }

  /* Verify PART_INFO (expect part 0x4463, rev C2A = 0x22, ROMID = 0x06). */
  static const uint8_t cmd_part[1] = { SI4463_CMD_PART_INFO };
  uint8_t pinfo[8];
  if (!send_cmd(cmd_part, sizeof(cmd_part), pinfo, sizeof(pinfo))) {
    return false;
  }
  const uint16_t part = (uint16_t)(((uint16_t)pinfo[1] << 8) | pinfo[2]);
  if (info_out != NULL) {
    info_out->chiprev = pinfo[0];
    info_out->part    = part;
    info_out->romid   = pinfo[7];
  }
  if (part != 0x4463u) {
    return false;
  }

  /* AS179 SPDT RF switch (bench-verified 2026-12-03: +32 dB over inverted polarity):
   * GPIO0 = RX_STATE (0x21), GPIO1 = TX_STATE (0x20). */
  static const uint8_t cmd_gpio[8] = {
    SI4463_CMD_GPIO_PIN_CFG, 0x21u, 0x20u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u
  };
  if (!send_cmd(cmd_gpio, sizeof(cmd_gpio), NULL, 0u)) {
    return false;
  }

  /* GLOBAL_XO_TUNE (0x0000): trim 26 MHz crystal load cap to center 868.950 MHz on gateway. */
  static const uint8_t prop_xo_tune[1] = { 0x6Cu };

  /* OpenVerisure 868.950 MHz 2-FSK, 38.4 kbps, +-21.4 kHz, 26 MHz XTAL:
   * MODEM_CLKGEN_BAND (0x2051): BAND=0 (outdiv=4), SY_SEL=1 (Npresc=2) -> 13.0 MHz/int. */
  static const uint8_t prop_clkgen[1] = { 0x08u };
  /* FREQ_CONTROL_INTE/FRAC (0x4000..0x4003): 65 + 965900/524288 -> 868,949,992.4 Hz. */
  static const uint8_t prop_freq[4]   = { 0x41u, 0x0Eu, 0xBDu, 0x0Cu };
  /* MODEM_MOD_TYPE (0x2000)=0x02 (2-FSK FIFO), MAP_CONTROL (0x2001)=0x00. */
  static const uint8_t prop_mod[2]    = { 0x02u, 0x00u };
  /* MODEM_DATA_RATE (0x2003..0x2005)=384000, TX_NCO_MODE (0x2006..0x2009)=26e6 (OSR=10). */
  static const uint8_t prop_rate[7]   = { 0x05u, 0xDCu, 0x00u, 0x01u, 0x8Cu, 0xBAu, 0x80u };
  /* MODEM_FREQ_DEV (0x200A..0x200C)=863 (0x00035F) -> 21,400.9 Hz. */
  static const uint8_t prop_dev[3]    = { 0x00u, 0x03u, 0x5Fu };
  /* PREAMBLE_TX_LENGTH (0x1000)=4 bytes; PREAMBLE_CONFIG (0x1004)=0x31 (0xAA MSB-first). */
  static const uint8_t prop_pre_len[1] = { 0x04u };
  static const uint8_t prop_pre_cfg[1] = { 0x31u };
  /* SYNC_CONFIG (0x1100)=0x23 ([6:4] RX_ERRORS=2, [3] 4FSK=0, [2] MANCH=0, [1:0] LENGTH=3 -> 4B);
   * SYNC_BITS (0x1101..0x1104): Si4463 sends SYNC_BITS[31:24] first, LSB-first per byte,
   * so bit-reverse 0xD3/0x91 to 0xCB/0x89 to transmit 0xD391D391 MSB-first. */
  static const uint8_t prop_sync[5]   = { 0x23u, 0xCBu, 0x89u, 0xCBu, 0x89u };
  /* PKT_CRC_CONFIG (0x1200)=0x00 (SW CRC-16), PKT_CONFIG1 (0x1206)=0x00 (MSB-first, shared). */
  static const uint8_t prop_crc[1]    = { 0x00u };
  static const uint8_t prop_pkt1[1]   = { 0x00u };
  /* PKT_FIELD_1 (0x120D..0x1212): fixed 26 bytes, no whitening/CRC; FIELD_2 length = 0. */
  static const uint8_t prop_f1[6]     = { 0x00u, PKT_AIR_LEN, 0x00u, 0x00u, 0x00u, 0x00u };
  /* PA_MODE (0x2200)=0x08 (Class-E), PA_PWR_LVL (0x2201)=SVK_PA_PWR_LVL. */
  static const uint8_t prop_pa[2]     = { 0x08u, (uint8_t)SVK_PA_PWR_LVL };

  /* RX modem properties (26 MHz XTAL, 38.4 kbps 2-FSK, +-21.4 kHz, Fixed-IF -406.25 kHz):
   * INT_CTL (0x0100..0x0101): enable PH PACKET_SENT | PACKET_RX. */
  static const uint8_t prop_int[2]    = { 0x01u, 0x30u };
  /* PREAMBLE_CONFIG_STD_1 (0x1001)=0x10 (16-bit RX thresh), STD_2 (0x1003)=0x0F (60-bit timeout). */
  static const uint8_t prop_pre_rx1[1] = { 0x10u };
  static const uint8_t prop_pre_rx2[1] = { 0x0Fu };
  /* MODEM_IF_CONTROL (0x201A)=0x08 (Fixed-IF), IF_FREQ (0x201B..0x201D)=-16384 (-406.25 kHz),
   * DECIMATION_CFG1 (0x201E)=0x06 (NDEC2=0, NDEC1=0, NDEC0=3 -> /8 -> f_ChFlt=406.25 kHz),
   * DECIMATION_CFG0 (0x201F)=0x20. */
  static const uint8_t prop_rx_if[6]  = { 0x08u, 0x03u, 0xC0u, 0x00u, 0x06u, 0x20u };
  /* MODEM_BCR (0x2022..0x202B): RXOSR=11 (0x000B), NCOFF=99112 (0x018328 = 2^20*38400/406250),
   * GAIN=0x0400, GEAR=2. Bench-verified live against gateway CC1101 downlink (CRC OK). */
  static const uint8_t prop_rx_bcr[10] = {
    0x00u, 0x0Bu, 0x01u, 0x83u, 0x28u, 0x04u, 0x00u, 0x02u, 0x00u, 0x00u
  };
  /* MODEM_AFC (0x202C..0x2032): GEAR=0x04, WAIT=0x12, GAIN=0x8060, LIMITER=0x0180, MISC=0xA0. */
  static const uint8_t prop_rx_afc[7] = { 0x04u, 0x12u, 0x80u, 0x60u, 0x01u, 0x80u, 0xA0u };

  return set_props(0x00u, 0x00u, prop_xo_tune, sizeof(prop_xo_tune)) &&
         set_props(0x01u, 0x00u, prop_int,     sizeof(prop_int))     &&
         set_props(0x20u, 0x51u, prop_clkgen,  sizeof(prop_clkgen))  &&
         set_props(0x40u, 0x00u, prop_freq,    sizeof(prop_freq))    &&
         set_props(0x20u, 0x00u, prop_mod,     sizeof(prop_mod))     &&
         set_props(0x20u, 0x03u, prop_rate,    sizeof(prop_rate))    &&
         set_props(0x20u, 0x0Au, prop_dev,     sizeof(prop_dev))     &&
         set_props(0x20u, 0x1Au, prop_rx_if,   sizeof(prop_rx_if))   &&
         set_props(0x20u, 0x22u, prop_rx_bcr,  sizeof(prop_rx_bcr))  &&
         set_props(0x20u, 0x2Cu, prop_rx_afc,  sizeof(prop_rx_afc))  &&
         set_props(0x10u, 0x00u, prop_pre_len, sizeof(prop_pre_len)) &&
         set_props(0x10u, 0x01u, prop_pre_rx1, sizeof(prop_pre_rx1)) &&
         set_props(0x10u, 0x03u, prop_pre_rx2, sizeof(prop_pre_rx2)) &&
         set_props(0x10u, 0x04u, prop_pre_cfg, sizeof(prop_pre_cfg)) &&
         set_props(0x11u, 0x00u, prop_sync,    sizeof(prop_sync))    &&
         set_props(0x12u, 0x00u, prop_crc,     sizeof(prop_crc))     &&
         set_props(0x12u, 0x06u, prop_pkt1,    sizeof(prop_pkt1))    &&
         set_props(0x12u, 0x0Du, prop_f1,      sizeof(prop_f1))      &&
         set_props(0x22u, 0x00u, prop_pa,      sizeof(prop_pa));
}

bool si4463_tx_frame(const uint8_t frame[PKT_AIR_LEN])
{
  if (frame == NULL) {
    return false;
  }

  /* Reset TX FIFO and clear pending IRQs. */
  static const uint8_t cmd_fifo_rst[2] = { SI4463_CMD_FIFO_INFO, 0x01u };
  static const uint8_t cmd_clr_int[4]  = { SI4463_CMD_GET_INT_STATUS, 0x00u, 0x00u, 0x00u };
  uint8_t dummy[8];
  if (!send_cmd(cmd_fifo_rst, sizeof(cmd_fifo_rst), dummy, 2u) ||
      !send_cmd(cmd_clr_int, sizeof(cmd_clr_int), dummy, sizeof(dummy))) {
    return false;
  }

  /* Write 26-byte air frame to TX FIFO. */
  if (!wait_cts(NULL, 0u)) {
    return false;
  }
  cs_low();
  (void)spi_xfer(SI4463_CMD_WRITE_TX_FIFO);
  for (uint32_t i = 0u; i < PKT_AIR_LEN; i++) {
    (void)spi_xfer(frame[i]);
  }
  cs_high();

  /* START_TX: channel 0, return to READY (0x30) after TX, length = PKT_AIR_LEN. */
  const uint8_t cmd_tx[5] = {
    SI4463_CMD_START_TX, 0x00u, (uint8_t)(SI4463_STATE_READY << 4), 0x00u, PKT_AIR_LEN
  };
  if (!send_cmd(cmd_tx, sizeof(cmd_tx), NULL, 0u)) {
    return false;
  }

  /* Poll PH_PEND bit 5 (PACKET_SENT). */
  for (uint32_t tries = 0u; tries < SI4463_TX_POLL_RETRIES; tries++) {
    uint8_t st[8];
    if (!send_cmd(cmd_clr_int, sizeof(cmd_clr_int), st, sizeof(st))) {
      return false;
    }
    if ((st[2] & 0x20u) != 0u) {
      return true;
    }
  }
  return false;
}

bool si4463_rx_frame(uint8_t frame_out[PKT_AIR_LEN], uint32_t timeout_ms)
{
  if (frame_out == NULL) {
    return false;
  }

  /* Flush RX FIFO (bit 1) and clear pending interrupts. */
  static const uint8_t cmd_fifo_rst[2] = { SI4463_CMD_FIFO_INFO, 0x02u };
  static const uint8_t cmd_clr_int[4]  = { SI4463_CMD_GET_INT_STATUS, 0x00u, 0x00u, 0x00u };
  uint8_t st[8];
  if (!send_cmd(cmd_fifo_rst, sizeof(cmd_fifo_rst), st, 2u) ||
      !send_cmd(cmd_clr_int, sizeof(cmd_clr_int), st, sizeof(st))) {
    return false;
  }

  /* START_RX: ch 0, immediate, 26 B, re-arm RX on timeout/invalid, READY on valid. */
  const uint8_t cmd_rx[8] = {
    SI4463_CMD_START_RX, 0x00u, 0x00u, 0x00u, PKT_AIR_LEN,
    SI4463_STATE_RX, SI4463_STATE_READY, SI4463_STATE_RX
  };
  if (!send_cmd(cmd_rx, sizeof(cmd_rx), NULL, 0u)) {
    return false;
  }

  /* Poll GET_INT_STATUS PH_PEND bit 4 (PACKET_RX) using exact RTCC ticks (1024 Hz). */
  const uint32_t t0 = svk_power_now_ticks();
  const uint32_t wait_ticks = (uint32_t)(((uint64_t)timeout_ms * SVK_RTCC_HZ + 999u) / 1000u);
  while ((svk_power_now_ticks() - t0) < wait_ticks) {
    if (send_cmd(cmd_clr_int, sizeof(cmd_clr_int), st, sizeof(st)) &&
        (st[2] & 0x10u) != 0u) {
      if (!wait_cts(NULL, 0u)) {
        return false;
      }
      cs_low();
      (void)spi_xfer(SI4463_CMD_READ_RX_FIFO);
      for (uint32_t i = 0u; i < PKT_AIR_LEN; i++) {
        frame_out[i] = spi_xfer(0xFFu);
      }
      cs_high();
      return true;
    }
  }

  /* Timed out: return to READY so caller can sleep cleanly. */
  static const uint8_t cmd_ready[2] = { SI4463_CMD_CHANGE_STATE, SI4463_STATE_READY };
  (void)send_cmd(cmd_ready, sizeof(cmd_ready), NULL, 0u);
  return false;
}

bool si4463_sleep(void)
{
  /* Wait for CTS before sending CHANGE_STATE(SLEEP), then do NOT poll CTS:
   * any subsequent nSEL falling edge wakes Si4463 back to SPI_ACTIVE (~1.35 mA). */
  if (!wait_cts(NULL, 0u)) {
    return false;
  }
  cs_low();
  (void)spi_xfer(SI4463_CMD_CHANGE_STATE);
  (void)spi_xfer(SI4463_STATE_SLEEP);
  cs_high();
  return true;
}
