/**
 * @file test_ups_policy.cpp
 * @brief Host tests of ups_policy.h: mains loss, low battery and detection of the UPS.
 */

#include "test.h"
#include "ups_policy.h"

namespace {
const uint16_t MAINS_PIN = 2430, NO_MAINS_PIN = 140, CELL_PIN = 2020;   // bench values 2026-12-29

/** Samples every 250 ms for ms; returns all events seen. */
uint8_t run(UpsPolicy& p, uint16_t mainsPin, uint16_t cellPin, uint32_t& now, uint32_t ms) {
    uint8_t ev = 0;
    for (uint32_t t = 0; t < ms; t += 250) {
        now += 250;
        ev |= upsPolicyStep(p, mainsPin, cellPin, now);
    }
    return ev;
}

UpsPolicy found(uint32_t& now, uint16_t mainsPin = MAINS_PIN) {
    UpsPolicy p = {};
    upsPolicyStep(p, mainsPin, 553, now);     // probe with the pull-down on
    now += 250;
    upsPolicyStep(p, mainsPin, 553, now);     // settling sample is ignored
    return p;
}
}  // namespace

TEST(ups_an_unconnected_pin_is_not_a_ups) {
    UpsPolicy p = {};
    uint32_t now = 0;
    CHECK_EQ(run(p, 0, 0, now, 60000), UPS_EVT_NONE);
    CHECK_EQ(run(p, 1500, UPS_PROBE_MIN_PIN_MV - 1, now, 60000), UPS_EVT_NONE);
    CHECK(!p.present);
}

TEST(ups_found_with_mains_reports_nothing) {
    uint32_t now = 0;
    UpsPolicy p = found(now);
    CHECK(p.present);
    CHECK_EQ(p.cellMv, 0);
    CHECK_EQ(run(p, MAINS_PIN, CELL_PIN, now, 10000), UPS_EVT_NONE);
    CHECK(p.mainsOk);
    CHECK_EQ(p.mainsMv, 4860);
    CHECK_EQ(p.cellMv, 4040);
}

TEST(ups_mains_lost_and_restored_are_reported_once_after_the_hold_time) {
    uint32_t now = 0xFFFFF000UL;     // millis() wraps during the test
    UpsPolicy p = found(now);
    CHECK_EQ(run(p, NO_MAINS_PIN, CELL_PIN, now, UPS_HOLD_MS), UPS_EVT_NONE);
    CHECK_EQ(run(p, NO_MAINS_PIN, CELL_PIN, now, 250), UPS_EVT_MAINS_LOST);
    CHECK(!p.mainsOk);
    CHECK_EQ(run(p, NO_MAINS_PIN, CELL_PIN, now, 60000), UPS_EVT_NONE);
    CHECK_EQ(run(p, MAINS_PIN, CELL_PIN, now, UPS_HOLD_MS), UPS_EVT_NONE);
    CHECK_EQ(run(p, MAINS_PIN, CELL_PIN, now, 250), UPS_EVT_MAINS_RESTORED);
    CHECK_EQ(run(p, MAINS_PIN, CELL_PIN, now, 60000), UPS_EVT_NONE);
}

TEST(ups_a_short_dip_is_ignored) {
    uint32_t now = 0;
    UpsPolicy p = found(now);
    CHECK_EQ(run(p, NO_MAINS_PIN, CELL_PIN, now, 1500), UPS_EVT_NONE);
    CHECK_EQ(run(p, MAINS_PIN, CELL_PIN, now, 250), UPS_EVT_NONE);
    CHECK_EQ(run(p, NO_MAINS_PIN, CELL_PIN, now, 1500), UPS_EVT_NONE);   // the hold time starts again
    CHECK(p.mainsOk);
}

TEST(ups_voltages_between_the_limits_keep_the_state) {
    uint32_t now = 0;
    UpsPolicy p = found(now);
    CHECK_EQ(run(p, 1750, CELL_PIN, now, 10000), UPS_EVT_NONE);          // 3.5 V
    CHECK(p.mainsOk);
    CHECK_EQ(run(p, NO_MAINS_PIN, CELL_PIN, now, 10000), UPS_EVT_MAINS_LOST);
    CHECK_EQ(run(p, 1750, CELL_PIN, now, 10000), UPS_EVT_NONE);
    CHECK(!p.mainsOk);
}

TEST(ups_low_battery_only_on_battery_and_once) {
    uint32_t now = 0;
    UpsPolicy p = found(now);
    CHECK_EQ(run(p, MAINS_PIN, 1750, now, 60000), UPS_EVT_NONE);         // 3.5 V, but charging
    CHECK(!p.low);
    CHECK_EQ(run(p, NO_MAINS_PIN, 1750, now, 60000), UPS_EVT_MAINS_LOST | UPS_EVT_BATTERY_LOW);
    CHECK(p.low);
    CHECK_EQ(run(p, NO_MAINS_PIN, 1850, now, 60000), UPS_EVT_NONE);      // 3.7 V: not clear yet
    CHECK(p.low);
    CHECK_EQ(run(p, MAINS_PIN, 1850, now, 10000), UPS_EVT_MAINS_RESTORED);
    CHECK(!p.low);
}

TEST(ups_removed_cells_end_the_supervision) {
    uint32_t now = 0;
    UpsPolicy p = found(now);
    run(p, MAINS_PIN, CELL_PIN, now, 5000);
    CHECK_EQ(run(p, MAINS_PIN, 100, now, 5000), UPS_EVT_NONE);
    CHECK(!p.present);
    CHECK_EQ(p.cellMv, 0);
}

TEST(ups_a_single_bad_sample_does_not_forget_the_state) {
    uint32_t now = 0;
    UpsPolicy p = found(now);
    CHECK_EQ(run(p, NO_MAINS_PIN, CELL_PIN, now, 5000), UPS_EVT_MAINS_LOST);
    CHECK_EQ(run(p, NO_MAINS_PIN, 0, now, 750), UPS_EVT_NONE);
    CHECK_EQ(run(p, NO_MAINS_PIN, CELL_PIN, now, 60000), UPS_EVT_NONE);   // not reported again
    CHECK(p.present);
    CHECK(!p.mainsOk);
}

TEST(ups_cell_percent_is_monotonic_and_bounded) {
    CHECK_EQ(upsCellPercent(0), 0);
    CHECK_EQ(upsCellPercent(3300), 0);
    CHECK_EQ(upsCellPercent(3820), 50);
    CHECK_EQ(upsCellPercent(4150), 100);
    CHECK_EQ(upsCellPercent(5000), 100);
    uint8_t last = 0;
    for (uint16_t mv = 3200; mv < 4300; mv++) {
        const uint8_t pct = upsCellPercent(mv);
        CHECK(pct >= last);
        last = pct;
    }
}
