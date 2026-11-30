/**
 * @file rx_frame.h
 * @brief Pure helpers of the gateway's receive path (handleRadioFrame() in main.cpp): the software
 *        CRC check of a fixed-length frame, the RSSI/FREQEST conversions, the CAL pairing time
 *        window and the routing decision (which handler a received frame goes to).
 *
 * Header-only and free of Serial/MQTT/crypto, so the host tests (test_host/test_rx_frame.cpp) cover
 * exactly the code the firmware runs.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

/** @brief CRC-16 as the CC1101 computes it (poly 0x8005, init 0xFFFF, no whitening). */
static inline uint16_t rxCcCrc16(const uint8_t* d, size_t n) {
    uint16_t crc = 0xFFFF;
    while (n--) {
        uint8_t b = *d++;
        for (int i = 0; i < 8; i++) {
            if (((crc & 0x8000) >> 8) ^ (b & 0x80)) crc = (uint16_t)((crc << 1) ^ 0x8005);
            else crc = (uint16_t)(crc << 1);
            b <<= 1;
        }
    }
    return crc;
}

/**
 * @brief True when the n bytes at f are followed by their CRC-16 (big-endian, f[n], f[n + 1]).
 *        The caller guarantees n + 2 readable bytes (the receive frame always holds RX_PKT_LEN).
 */
static inline bool rxCrcAt(const uint8_t* f, size_t n) {
    return rxCcCrc16(f, n) == (uint16_t)(((uint16_t)f[n] << 8) | f[n + 1]);
}

/** @brief Raw CC1101 RSSI status byte to dBm (datasheet section 17.3, RSSI_offset 74). */
static inline int rxRssiDbm(uint8_t raw) {
    return (raw >= 128) ? ((raw - 256) / 2) - 74 : (raw / 2) - 74;
}

/** @brief FREQEST (two's complement, f_xosc / 2^14 = 1.587 kHz per step at 26 MHz) to kHz. */
static inline float rxFreqErrKhz(int8_t freqEst) {
    return freqEst * (26000.0f / 16384.0f);
}

/** @brief True when two frame start times (microseconds, wrapping) are within +-50 ms. */
static inline bool rxCalMatchTime(uint32_t aUs, uint32_t bUs) {
    int32_t diff = (int32_t)(aUs - bUs);
    return diff >= -50000L && diff <= 50000L;
}

/** @brief Where handleRadioFrame() sends a complete frame. */
enum RxRoute : uint8_t {
    RX_ROUTE_CAL,      ///< calibration frame (module #2 in CAL mode): measured only, never decrypted
    RX_ROUTE_BIG,      ///< 56-byte camera image packet (either module)
    RX_ROUTE_SMALL,    ///< 24-byte sensor packet (module #1 only)
    RX_ROUTE_INVALID,  ///< no valid CRC for this module: dropped
    RX_ROUTE_SMALL_OR_BIG  ///< module #1, both CRCs valid: try the 24-byte packet, then the 56-byte one
};

/**
 * @brief Routing decision for one complete frame.
 * @param calFlag  RADIO_FLAG_CAL was set on the frame (wins over everything: a CAL frame never
 *                 reaches crypto, replay, MQTT or the downlink)
 * @param module   0 = main module, 1 = picture channel module
 * @param crcBig   rxCrcAt(frame, BIG_PACKET_LEN)
 * @param crcSmall rxCrcAt(frame, VERISURE_PACKET_LEN)
 * Module #2 listens only on the picture channel: a 24-byte CRC match there is not a sensor packet.
 * Both CRCs valid on module #1 is ambiguous: the CC1101 CRC is not reflected and has no final XOR,
 * so a 24-byte packet followed by its CRC and a 32-byte tail t with CRC-16(init 0)(t[0..29]) ==
 * t[30..31] (all zeros, or 1 in 65536 random tails) also passes the 56-byte check, and 1 in 65536 picture
 * chunks passes the 24-byte one. handleRadioFrame() then tries the 24-byte packet first.
 */
static inline RxRoute rxFrameRoute(bool calFlag, uint8_t module, bool crcBig, bool crcSmall) {
    if (calFlag) return RX_ROUTE_CAL;
    if (crcBig && crcSmall && module == 0) return RX_ROUTE_SMALL_OR_BIG;
    if (crcBig) return RX_ROUTE_BIG;
    if (module == 0 && crcSmall) return RX_ROUTE_SMALL;
    return RX_ROUTE_INVALID;
}
