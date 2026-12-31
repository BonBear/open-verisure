/**
 * @file test_status_led.cpp
 * @brief Host tests of status_led_policy.h: priority, colors and blinking.
 */

#include "test.h"
#include "status_led_policy.h"

namespace {
bool is(const StatusLedColor& c, uint8_t r, uint8_t g, uint8_t b) { return c.r == r && c.g == g && c.b == b; }
}  // namespace

TEST(status_led_all_well_is_steady_dim_green) {
    const StatusLedInput in = {};
    for (uint32_t t = 0; t < 6000; t += 10) CHECK(is(statusLedColor(in, t), 0, STATUS_LED_DIM, 0));
}

TEST(status_led_first_condition_wins) {
    const uint8_t on = STATUS_LED_BRIGHT;
    StatusLedInput in = {true, true, true, true, true, true, true, true};
    CHECK(is(statusLedColor(in, 0), on, 0, 0));
    CHECK(is(statusLedColor(in, 125), 0, 0, 0));       // alarm: fast
    CHECK(is(statusLedColor(in, 250), on, 0, 0));
    in.alarm = false;
    CHECK(is(statusLedColor(in, 0), on, on / 2, 0));   // exit delay
    in.exitDelay = false;
    CHECK(is(statusLedColor(in, 0), on, 0, on));       // radio fault
    in.radioFault = false;
    CHECK(is(statusLedColor(in, 250), on, 0, 0));      // tamper: slow
    CHECK(is(statusLedColor(in, 500), 0, 0, 0));
    in.tamper = false;
    CHECK(is(statusLedColor(in, 0), on, 0, 0));        // battery low: a flash
    CHECK(is(statusLedColor(in, 100), 0, 0, 0));
    in.batteryLow = false;
    CHECK(is(statusLedColor(in, 250), 0, 0, on));      // setup access point: slow
    in.setupMode = false;
    CHECK(is(statusLedColor(in, 0), 0, 0, on));        // no network: a flash
    CHECK(is(statusLedColor(in, 250), 0, 0, 0));
    in.networkDown = false;
    CHECK(is(statusLedColor(in, 0), on, on / 2, 0));   // on battery: a flash
    in.onBattery = false;
    CHECK(is(statusLedColor(in, 0), 0, STATUS_LED_DIM, 0));
}
