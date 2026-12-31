/**
 * @file test_tamper_policy.cpp
 * @brief Host tests of tamper_policy.h: debounce and the state found at boot.
 */

#include "test.h"
#include "tamper_policy.h"

namespace {
/** Samples every 5 ms for ms; returns the last event and counts all of them. */
TamperEvent run(TamperInput& t, bool open, uint32_t& now, uint32_t ms, int* count = nullptr) {
    TamperEvent last = TAMPER_EVT_NONE;
    for (uint32_t i = 0; i < ms; i += 5) {
        now += 5;
        const TamperEvent ev = tamperStep(t, open, now);
        if (ev != TAMPER_EVT_NONE) {
            last = ev;
            if (count) (*count)++;
        }
    }
    return last;
}
}  // namespace

TEST(tamper_closed_at_boot_is_silent) {
    TamperInput t = {};
    uint32_t now = 0;
    CHECK(!t.known);
    CHECK_EQ(run(t, false, now, 1000), TAMPER_EVT_NONE);
    CHECK(t.known);
    CHECK(!t.open);
}

TEST(tamper_open_at_boot_is_reported_once) {
    TamperInput t = {};
    uint32_t now = 0;
    int count = 0;
    CHECK_EQ(run(t, true, now, 5000, &count), TAMPER_EVT_OPENED);
    CHECK_EQ(count, 1);
    CHECK(t.open);
}

TEST(tamper_open_and_close_are_reported_after_the_debounce_time) {
    TamperInput t = {};
    uint32_t now = 0xFFFFFFFFUL - 1020;   // millis() wraps while the lid is open
    run(t, false, now, 1000);
    CHECK_EQ(run(t, true, now, TAMPER_DEBOUNCE_MS), TAMPER_EVT_NONE);
    CHECK_EQ(run(t, true, now, 5), TAMPER_EVT_OPENED);
    CHECK_EQ(run(t, true, now, 5000), TAMPER_EVT_NONE);
    CHECK_EQ(run(t, false, now, 1000), TAMPER_EVT_CLOSED);
    CHECK(!t.open);
}

TEST(tamper_bounces_are_ignored) {
    TamperInput t = {};
    uint32_t now = 0;
    run(t, false, now, 1000);
    for (int i = 0; i < 50; i++) {
        CHECK_EQ(run(t, true, now, TAMPER_DEBOUNCE_MS), TAMPER_EVT_NONE);
        CHECK_EQ(run(t, false, now, 5), TAMPER_EVT_NONE);
    }
    CHECK(!t.open);
}
