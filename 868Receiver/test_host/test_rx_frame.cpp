/**
 * @file test_rx_frame.cpp
 * @brief Host unit tests for rx_frame.h (receive path of handleRadioFrame(): software CRC check,
 *        RSSI/FREQEST conversion, CAL pairing window, frame routing).
 */

#include "test.h"
#include "radio_task.h"
#include "rx_frame.h"
#include <string.h>

/** Appends the CC1101 CRC (big-endian) after n bytes. */
static void putCrc(uint8_t* f, size_t n) {
    const uint16_t c = rxCcCrc16(f, n);
    f[n] = (uint8_t)(c >> 8);
    f[n + 1] = (uint8_t)c;
}

TEST(rx_crc16_check_value) {
    // poly 0x8005, init 0xFFFF, MSB first, no reflection/xorout = CRC-16/CMS: check value 0xAEE7,
    // the same vector tests/test_smoke_firmware.c uses for the smoke detector's transmitter.
    const uint8_t v[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK_EQ(rxCcCrc16(v, sizeof(v)), 0xAEE7);
    CHECK_EQ(rxCcCrc16(v, 0), 0xFFFF);
}

TEST(rx_crc_at_small_and_big) {
    uint8_t f[RX_FRAME_LEN];
    for (size_t i = 0; i < sizeof(f); i++) f[i] = (uint8_t)(i * 37 + 5);

    putCrc(f, VERISURE_PACKET_LEN);
    CHECK(rxCrcAt(f, VERISURE_PACKET_LEN));
    CHECK(!rxCrcAt(f, BIG_PACKET_LEN));

    putCrc(f, BIG_PACKET_LEN);
    CHECK(rxCrcAt(f, BIG_PACKET_LEN));
}

TEST(rx_crc_at_detects_every_single_bit_error) {
    uint8_t f[RX_FRAME_LEN] = {};
    for (size_t i = 0; i < BIG_PACKET_LEN; i++) f[i] = (uint8_t)(0xA5 ^ i);
    putCrc(f, BIG_PACKET_LEN);
    REQUIRE(rxCrcAt(f, BIG_PACKET_LEN));
    // payload and CRC bytes: one flipped bit must always fail
    for (size_t byte = 0; byte < BIG_PACKET_LEN + 2; byte++) {
        for (int bit = 0; bit < 8; bit++) {
            f[byte] ^= (uint8_t)(1u << bit);
            CHECK(!rxCrcAt(f, BIG_PACKET_LEN));
            f[byte] ^= (uint8_t)(1u << bit);
        }
    }
    CHECK(rxCrcAt(f, BIG_PACKET_LEN));
}

TEST(rx_crc_at_reads_only_n_plus_two_bytes) {
    // ASan guard: an exact-size buffer for the 56-byte check, nothing beyond f[57] is read.
    uint8_t* f = new uint8_t[RX_PKT_LEN];
    memset(f, 0x3C, RX_PKT_LEN);
    putCrc(f, BIG_PACKET_LEN);
    CHECK(rxCrcAt(f, BIG_PACKET_LEN));
    delete[] f;
}

TEST(rx_crc_all_zero_and_all_ff_frames_fail) {
    // A stuck-at-0/1 demodulator output must never pass as a packet.
    uint8_t f[RX_FRAME_LEN];
    memset(f, 0x00, sizeof(f));
    CHECK(!rxCrcAt(f, VERISURE_PACKET_LEN));
    CHECK(!rxCrcAt(f, BIG_PACKET_LEN));
    memset(f, 0xFF, sizeof(f));
    CHECK(!rxCrcAt(f, VERISURE_PACKET_LEN));
    CHECK(!rxCrcAt(f, BIG_PACKET_LEN));
}

TEST(rx_rssi_dbm_conversion) {
    CHECK_EQ(rxRssiDbm(0), -74);
    CHECK_EQ(rxRssiDbm(1), -74);        // integer division truncates
    CHECK_EQ(rxRssiDbm(2), -73);
    CHECK_EQ(rxRssiDbm(127), -11);      // strongest
    CHECK_EQ(rxRssiDbm(128), -138);     // weakest
    CHECK_EQ(rxRssiDbm(255), -74);      // -1 / 2 = 0 (C truncation)
    CHECK_EQ(rxRssiDbm(0xC0), -106);    // -64 / 2 - 74
    CHECK_EQ(rxRssiDbm(0xF1), -81);     // -15 / 2 = -7
}

TEST(rx_freq_err_khz_conversion) {
    CHECK(rxFreqErrKhz(0) == 0.0f);
    const float step = 26000.0f / 16384.0f;   // 1.587 kHz
    CHECK(rxFreqErrKhz(1) == step);
    CHECK(rxFreqErrKhz(-1) == -step);
    CHECK(rxFreqErrKhz(127) > 201.5f && rxFreqErrKhz(127) < 201.6f);
    CHECK(rxFreqErrKhz(-128) > -203.2f && rxFreqErrKhz(-128) < -203.1f);
}

TEST(rx_cal_match_time_window) {
    CHECK(rxCalMatchTime(1000000, 1000000));
    CHECK(rxCalMatchTime(1050000, 1000000));
    CHECK(rxCalMatchTime(1000000, 1050000));
    CHECK(!rxCalMatchTime(1050001, 1000000));
    CHECK(!rxCalMatchTime(1000000, 1050001));
    // across the 32-bit wrap of the microsecond timer (~71.6 min)
    CHECK(rxCalMatchTime(10000u, 0xFFFFFFFFu - 30000u));
    CHECK(rxCalMatchTime(0xFFFFFFFFu - 30000u, 10000u));
    CHECK(!rxCalMatchTime(30000u, 0xFFFFFFFFu - 30000u));
}

TEST(rx_route_cal_flag_wins) {
    // A CAL frame never reaches crypto/replay/MQTT/downlink, whatever its CRC says.
    for (int m = 0; m < 2; m++) {
        for (int b = 0; b < 2; b++) {
            for (int s = 0; s < 2; s++) {
                CHECK_EQ(rxFrameRoute(true, (uint8_t)m, b != 0, s != 0), RX_ROUTE_CAL);
            }
        }
    }
}

TEST(rx_route_table) {
    // module 0 (main channel)
    CHECK_EQ(rxFrameRoute(false, 0, false, false), RX_ROUTE_INVALID);
    CHECK_EQ(rxFrameRoute(false, 0, false, true), RX_ROUTE_SMALL);
    CHECK_EQ(rxFrameRoute(false, 0, true, false), RX_ROUTE_BIG);
    CHECK_EQ(rxFrameRoute(false, 0, true, true), RX_ROUTE_SMALL_OR_BIG);   // ambiguous: both are tried
    // module 1 (picture channel): a 24-byte match is not a sensor packet
    CHECK_EQ(rxFrameRoute(false, 1, false, false), RX_ROUTE_INVALID);
    CHECK_EQ(rxFrameRoute(false, 1, false, true), RX_ROUTE_INVALID);
    CHECK_EQ(rxFrameRoute(false, 1, true, false), RX_ROUTE_BIG);
    CHECK_EQ(rxFrameRoute(false, 1, true, true), RX_ROUTE_BIG);
}

TEST(rx_route_from_real_frames) {
    // End to end over the CRC: a 24-byte sensor frame followed by noise, as the radio delivers it.
    uint8_t f[RX_FRAME_LEN];
    for (size_t i = 0; i < sizeof(f); i++) f[i] = (uint8_t)(i * 11 + 1);
    putCrc(f, VERISURE_PACKET_LEN);
    bool big = rxCrcAt(f, BIG_PACKET_LEN), small = rxCrcAt(f, VERISURE_PACKET_LEN);
    CHECK_EQ(rxFrameRoute(false, 0, big, small), RX_ROUTE_SMALL);
    CHECK_EQ(rxFrameRoute(false, 1, big, small), RX_ROUTE_INVALID);

    putCrc(f, BIG_PACKET_LEN);
    big = rxCrcAt(f, BIG_PACKET_LEN);
    small = rxCrcAt(f, VERISURE_PACKET_LEN);
    CHECK_EQ(rxFrameRoute(false, 1, big, small), RX_ROUTE_BIG);
}

TEST(rx_route_short_packet_with_a_zero_tail_is_ambiguous) {
    // The CC1101 CRC has no reflection and no final XOR: a packet followed by its own CRC leaves
    // the register at 0, and zeros keep it there, so the 56-byte check passes as well.
    uint8_t f[RX_FRAME_LEN] = {0};
    for (int i = 0; i < VERISURE_PACKET_LEN; i++) f[i] = (uint8_t)(i * 11 + 1);
    putCrc(f, VERISURE_PACKET_LEN);
    const bool big = rxCrcAt(f, BIG_PACKET_LEN), small = rxCrcAt(f, VERISURE_PACKET_LEN);
    CHECK(big);
    CHECK(small);
    CHECK_EQ(rxFrameRoute(false, 0, big, small), RX_ROUTE_SMALL_OR_BIG);
    CHECK_EQ(rxFrameRoute(false, 1, big, small), RX_ROUTE_BIG);     // never a sensor packet on #2
}
