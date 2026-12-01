/**
 * @file test_smoke.cpp
 * @brief Host tests of smoke_packet.h: which rawP0 values are smoke packets and how smokeApply()
 *        carries status, temperature and humidity from the previous record.
 */

#include "test.h"
#include "smoke_packet.h"
#include <string.h>

namespace {
VerisureTelemetry mk(uint8_t p0, uint8_t p1) {
    VerisureTelemetry t = {};
    strcpy(t.deviceId, "5MKE0001");
    t.rawP0 = p0;
    t.rawP1 = p1;
    t.valid = true;
    return t;
}

/** What sensorRegistryUpdate() keeps: the last telemetry and the last temperature. */
SensorRecord record(const VerisureTelemetry& t) {
    SensorRecord r = {};
    r.active = true;
    r.lastTelem = t;
    r.hasTemp = t.hasTemp;
    r.tempC = t.tempC;
    return r;
}
}  // namespace

TEST(smoke_packet_type_range) {
    CHECK(!smokeIsPacket(0x5B));
    CHECK(smokeIsPacket(0x5C));
    CHECK(smokeIsPacket(0x5D));
    CHECK(smokeIsPacket(0x5E));
    CHECK(smokeIsPacket(0x5F));
    CHECK(!smokeIsPacket(0x60));
}

TEST(smoke_door_p0_values_are_never_smoke) {
    // door firmware drives P0_2/P0_4 low before sampling: bits 0x14 are always 0
    for (int p0 = 0; p0 < 256; p0++) {
        if ((p0 & 0x14) == 0x14) continue;      // not producible by the door firmware
        CHECK(!smokeIsPacket((uint8_t)p0));
    }
    CHECK(!smokeIsPacket(0xB6));                // siren temperature
    CHECK(!smokeIsPacket(0x00));
}

TEST(smoke_status_without_history) {
    VerisureTelemetry t = mk(0x5D, 0x08 | 0x02);
    smokeApply(t, nullptr);
    CHECK(t.isSmoke);
    CHECK_EQ(t.smokeStatus, 0x0A);
    CHECK(!t.hasTemp);
    CHECK(!t.hasHumidity);
}

TEST(smoke_status_then_climate) {
    VerisureTelemetry s = mk(0x5D, 0x08 | 0x01 | 0x10);
    smokeApply(s, nullptr);
    SensorRecord r = record(s);

    VerisureTelemetry c = mk(0x5E, 100);        // 100 * 0.5 - 40 = 10 C
    smokeApply(c, &r);
    CHECK(c.isSmoke);
    CHECK(c.hasTemp);
    CHECK(c.tempC > 9.99f && c.tempC < 10.01f);
    CHECK_EQ(c.smokeStatus, 0x08 | 0x01 | 0x10);
    r = record(c);

    VerisureTelemetry h = mk(0x5F, 55);
    smokeApply(h, &r);
    CHECK(h.hasHumidity);
    CHECK_EQ(h.humidityPct, 55);
    CHECK(h.hasTemp);
    CHECK(h.tempC > 9.99f && h.tempC < 10.01f);
    CHECK_EQ(h.smokeStatus, 0x08 | 0x01 | 0x10);
}

TEST(smoke_climate_then_status_keeps_values) {
    VerisureTelemetry c = mk(0x5E, 90);         // 5 C
    smokeApply(c, nullptr);
    SensorRecord r = record(c);
    VerisureTelemetry h = mk(0x5F, 40);
    smokeApply(h, &r);
    r = record(h);

    VerisureTelemetry s = mk(0x5D, 0x08);
    smokeApply(s, &r);
    CHECK_EQ(s.smokeStatus, 0x08);
    CHECK(s.hasTemp);
    CHECK(s.tempC > 4.99f && s.tempC < 5.01f);
    CHECK(s.hasHumidity);
    CHECK_EQ(s.humidityPct, 40);
}

TEST(smoke_test_bit_is_not_cached) {
    VerisureTelemetry s = mk(0x5D, 0x04 | 0x01);    // test button + chamber fault
    smokeApply(s, nullptr);
    CHECK_EQ(s.smokeStatus, 0x05);
    SensorRecord r = record(s);

    VerisureTelemetry c = mk(0x5E, 80);
    smokeApply(c, &r);
    CHECK_EQ(c.smokeStatus, 0x01);                  // fault stays, test event is gone
}

TEST(smoke_none_values_keep_previous) {
    VerisureTelemetry c = mk(0x5E, 100);
    smokeApply(c, nullptr);
    VerisureTelemetry h = mk(0x5F, 30);
    SensorRecord r = record(c);
    smokeApply(h, &r);
    r = record(h);

    VerisureTelemetry cn = mk(0x5E, 0xFF);
    smokeApply(cn, &r);
    CHECK(cn.hasTemp);
    CHECK(cn.tempC > 9.99f && cn.tempC < 10.01f);
    CHECK(cn.hasHumidity);
    CHECK_EQ(cn.humidityPct, 30);

    VerisureTelemetry hn = mk(0x5F, 0xFF);
    smokeApply(hn, &r);
    CHECK(hn.hasHumidity);
    CHECK_EQ(hn.humidityPct, 30);

    VerisureTelemetry first = mk(0x5F, 0xFF);       // none and no history: not set
    smokeApply(first, nullptr);
    CHECK(first.isSmoke);
    CHECK(!first.hasHumidity);
    CHECK(!first.hasTemp);
    CHECK_EQ(first.smokeStatus, 0);
    CHECK_EQ(first.fastWakeState, 0);
}

TEST(smoke_poll_and_status_mask_ack_and_track_fast_wake_and_playing) {
    // Poll with ACK + PLAYING + FAST_WAKE + FAULT
    VerisureTelemetry p = mk(SMOKE_TYPE_POLL,
                             SMOKE_STATUS_FAULT | SMOKE_STATUS_ACK | SMOKE_STATUS_PLAYING | SMOKE_STATUS_FAST_WAKE);
    smokeApply(p, nullptr);
    CHECK(p.isSmoke);
    CHECK_EQ(p.fastWakeState, 2);
    CHECK_EQ(p.smokeStatus, SMOKE_STATUS_FAULT | SMOKE_STATUS_PLAYING | SMOKE_STATUS_FAST_WAKE);
    CHECK(!(p.smokeStatus & SMOKE_STATUS_ACK));
    SensorRecord r = record(p);

    // Climate packet preserves fastWakeState and PLAYING, masks TEST and ACK
    VerisureTelemetry c = mk(SMOKE_TYPE_TEMP, 120);   // 20.0 C
    smokeApply(c, &r);
    CHECK_EQ(c.fastWakeState, 2);
    CHECK_EQ(c.smokeStatus, SMOKE_STATUS_FAULT | SMOKE_STATUS_PLAYING | SMOKE_STATUS_FAST_WAKE);

    // Status packet with FAST_WAKE off sets fastWakeState = 1 and clears PLAYING when bit is 0
    VerisureTelemetry s = mk(SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT | SMOKE_STATUS_ACK);
    smokeApply(s, &r);
    CHECK_EQ(s.fastWakeState, 1);
    CHECK_EQ(s.smokeStatus, SMOKE_STATUS_HEARTBEAT);
    r = record(s);

    VerisureTelemetry h = mk(SMOKE_TYPE_HUMIDITY, 48);
    smokeApply(h, &r);
    CHECK_EQ(h.fastWakeState, 1);
    CHECK_EQ(h.smokeStatus, SMOKE_STATUS_HEARTBEAT);
}

TEST(smoke_humidity_bounds_and_tamper_state_across_packets) {
    // Bounds: 0 -> 0, 100 -> 100, 101..254 -> clamped to 100, 0xFF -> keeps prior / leaves unset
    VerisureTelemetry h0 = mk(SMOKE_TYPE_HUMIDITY, 0);
    smokeApply(h0, nullptr);
    CHECK(h0.hasHumidity);
    CHECK_EQ(h0.humidityPct, 0);

    VerisureTelemetry h100 = mk(SMOKE_TYPE_HUMIDITY, 100);
    smokeApply(h100, nullptr);
    CHECK(h100.hasHumidity);
    CHECK_EQ(h100.humidityPct, 100);

    for (uint8_t raw = 101; raw < 255; raw++) {
        VerisureTelemetry hClamp = mk(SMOKE_TYPE_HUMIDITY, raw);
        smokeApply(hClamp, nullptr);
        CHECK(hClamp.hasHumidity);
        CHECK_EQ(hClamp.humidityPct, 100);
    }

    SensorRecord r = record(h100);
    VerisureTelemetry hInv = mk(SMOKE_TYPE_HUMIDITY, 0xFF);
    smokeApply(hInv, &r);
    CHECK(hInv.hasHumidity);
    CHECK_EQ(hInv.humidityPct, 100);

    // 0x5C (isButton=true) -> 0x5F (isButton=false) -> 0x5C retains humidityPct and updates isButton
    VerisureTelemetry p1 = mk(SMOKE_TYPE_POLL, SMOKE_STATUS_HEARTBEAT);
    p1.isButton = true;
    smokeApply(p1, nullptr);
    CHECK(p1.isButton);
    r = record(p1);

    VerisureTelemetry h48 = mk(SMOKE_TYPE_HUMIDITY, 48);
    h48.isButton = false;
    smokeApply(h48, &r);
    CHECK(!h48.isButton);
    CHECK(h48.hasHumidity);
    CHECK_EQ(h48.humidityPct, 48);
    r = record(h48);

    VerisureTelemetry p2 = mk(SMOKE_TYPE_POLL, SMOKE_STATUS_HEARTBEAT);
    p2.isButton = true;
    smokeApply(p2, &r);
    CHECK(p2.isButton);
    CHECK(p2.hasHumidity);
    CHECK_EQ(p2.humidityPct, 48);
}

TEST(smoke_climate_temp_decoding_and_preservation) {
    // Bench and boundary raw values: 125 -> 22.5 C, 0 -> -40.0 C, 80 -> 0.0 C, 254 -> 87.0 C
    VerisureTelemetry c125 = mk(SMOKE_TYPE_CLIMATE, 125);
    smokeApply(c125, nullptr);
    CHECK(c125.isSmoke);
    CHECK(c125.hasTemp);
    CHECK(c125.tempC > 22.49f && c125.tempC < 22.51f);

    VerisureTelemetry c0 = mk(SMOKE_TYPE_CLIMATE, 0);
    smokeApply(c0, nullptr);
    CHECK(c0.hasTemp);
    CHECK(c0.tempC > -40.01f && c0.tempC < -39.99f);

    VerisureTelemetry c80 = mk(SMOKE_TYPE_CLIMATE, 80);
    smokeApply(c80, nullptr);
    CHECK(c80.hasTemp);
    CHECK(c80.tempC > -0.01f && c80.tempC < 0.01f);

    VerisureTelemetry c254 = mk(SMOKE_TYPE_CLIMATE, 254);
    smokeApply(c254, nullptr);
    CHECK(c254.hasTemp);
    CHECK(c254.tempC > 86.99f && c254.tempC < 87.01f);

    // 0x5C -> 0x5F -> 0x5E preserves humidityPct, smokeStatus, fastWakeState, and packet isButton
    VerisureTelemetry p = mk(SMOKE_TYPE_POLL, SMOKE_STATUS_HEARTBEAT | SMOKE_STATUS_FAST_WAKE | SMOKE_STATUS_TEST);
    p.isButton = true;
    smokeApply(p, nullptr);
    SensorRecord r = record(p);

    VerisureTelemetry h = mk(SMOKE_TYPE_HUMIDITY, 48);
    smokeApply(h, &r);
    r = record(h);

    VerisureTelemetry c = mk(SMOKE_TYPE_CLIMATE, 125);
    c.isButton = true;
    smokeApply(c, &r);
    CHECK(c.isSmoke);
    CHECK(c.hasTemp);
    CHECK(c.tempC > 22.49f && c.tempC < 22.51f);
    CHECK(c.hasHumidity);
    CHECK_EQ(c.humidityPct, 48);
    CHECK_EQ(c.smokeStatus, SMOKE_STATUS_HEARTBEAT | SMOKE_STATUS_FAST_WAKE);
    CHECK_EQ(c.fastWakeState, 2);
    CHECK(c.isButton);
}
