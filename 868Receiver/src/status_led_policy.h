/**
 * @file status_led_policy.h
 * @brief What the status LED shows: no Arduino calls, host-tested (test_host/test_status_led.cpp).
 *
 * The LED can be seen from outside, so it never shows that the alarm is armed or in its entry delay.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Brightness of the steady "all is well" light and of everything that needs attention (0..255). */
#define STATUS_LED_DIM    24
#define STATUS_LED_BRIGHT 255

struct StatusLedInput {
    bool alarm;         /**< alarm triggered */
    bool exitDelay;     /**< arming: the exit delay is running */
    bool radioFault;    /**< the receiver (CC1101 #1) does not answer */
    bool tamper;        /**< a tamper switch is open */
    bool setupMode;     /**< the setup access point is on */
    bool networkDown;   /**< neither Ethernet nor Wi-Fi has an address */
    bool onBattery;     /**< mains lost, running on the battery */
    bool batteryLow;
};

struct StatusLedColor {
    uint8_t r, g, b;
};

/** Color at nowMs. The first condition that applies wins, in the order of the lines below. */
inline StatusLedColor statusLedColor(const StatusLedInput& in, uint32_t nowMs) {
    const uint8_t on = STATUS_LED_BRIGHT;
    const StatusLedColor off = {0, 0, 0};
    const bool fast = (nowMs % 250U) < 125U;      // 4 Hz
    const bool slow = (nowMs % 1000U) < 500U;     // 1 Hz
    const bool flash = (nowMs % 3000U) < 100U;    // short flash every 3 s

    if (in.alarm)       return fast ? StatusLedColor{on, 0, 0} : off;            // red, fast
    if (in.exitDelay)   return slow ? StatusLedColor{on, on / 2, 0} : off;       // yellow, slow
    if (in.radioFault)  return slow ? StatusLedColor{on, 0, on} : off;           // purple, slow
    if (in.tamper)      return slow ? StatusLedColor{on, 0, 0} : off;            // red, slow
    if (in.batteryLow)  return flash ? StatusLedColor{on, 0, 0} : off;           // red flash
    if (in.setupMode)   return slow ? StatusLedColor{0, 0, on} : off;            // blue, slow
    if (in.networkDown) return flash ? StatusLedColor{0, 0, on} : off;           // blue flash
    if (in.onBattery)   return flash ? StatusLedColor{on, on / 2, 0} : off;      // yellow flash
    return {0, STATUS_LED_DIM, 0};                                               // green, steady and dim
}
