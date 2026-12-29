/**
 * @file ups_policy.h
 * @brief Decides from the two UPS sense voltages whether mains is present and the battery is low.
 *        Pure state machine without Arduino dependencies, host-tested (test_ups_policy.cpp).
 *
 *        Both sense lines are halved by a 100k/100k divider. Values bench-measured 2026-12-29
 *        (LX-2BUPS): input pad 4.82 V with mains (2.43 V on the pin), 0.33 V without (0.14 V).
 */

#pragma once

#include <stdint.h>

#define UPS_DIVIDER           2U       // 100k / 100k
#define UPS_MAINS_ON_MV       4000U    // UPS 5 V input, hysteresis between the two
#define UPS_MAINS_OFF_MV      3000U
#define UPS_HOLD_MS           2000UL   // a change must last this long before it counts
#define UPS_LOW_MV            3600U    // cell voltage on battery, about 8 % left
#define UPS_LOW_CLEAR_MV      3750U
#define UPS_LOW_HOLD_MS       10000UL
#define UPS_CELL_MIN_MV       2000U    // below: no cells or no UPS (its protection cuts off above this)
#define UPS_MISSING_SAMPLES   4U       // in a row, before the UPS counts as gone
/** Pin voltage with the internal pull-down on: 553 mV measured with 4.1 V cells behind the divider
 *  (270 mV at UPS_CELL_MIN_MV), about 0 V expected on an unconnected pin. */
#define UPS_PROBE_MIN_PIN_MV  200U

enum UpsEvent : uint8_t {
    UPS_EVT_NONE           = 0,
    UPS_EVT_MAINS_LOST     = 1 << 0,
    UPS_EVT_MAINS_RESTORED = 1 << 1,
    UPS_EVT_BATTERY_LOW    = 1 << 2,
};

/** Zero-initialized = no UPS found yet. */
struct UpsPolicy {
    bool present;          // a UPS with cells is wired; false = the pin is being probed
    bool settling;         // skip the first sample after the probe pull-down was switched off
    uint8_t missing;       // samples in a row without cell voltage
    bool mainsOk;
    bool mainsChanging;    // the input disagrees with mainsOk, the hold time is running
    uint32_t mainsSinceMs;
    bool low;
    bool lowChanging;
    uint32_t lowSinceMs;
    uint16_t mainsMv;      // UPS 5 V input
    uint16_t cellMv;       // smoothed cell voltage
};

/** Rough charge of a Li-ion cell from its voltage (0..100). Reads high while charging. */
inline uint8_t upsCellPercent(uint16_t mv) {
    static const struct { uint16_t mv; uint8_t pct; } CURVE[] = {
        {3300, 0}, {3450, 5}, {3680, 10}, {3740, 20}, {3770, 30}, {3790, 40},
        {3820, 50}, {3870, 60}, {3920, 70}, {3980, 80}, {4060, 90}, {4150, 100},
    };
    const int n = sizeof(CURVE) / sizeof(CURVE[0]);
    if (mv <= CURVE[0].mv) return 0;
    for (int i = 1; i < n; i++) {
        if (mv >= CURVE[i].mv) continue;
        const uint32_t span = CURVE[i].mv - CURVE[i - 1].mv;
        const uint32_t part = (uint32_t)(mv - CURVE[i - 1].mv) * (uint32_t)(CURVE[i].pct - CURVE[i - 1].pct);
        return (uint8_t)(CURVE[i - 1].pct + part / span);
    }
    return 100;
}

/**
 * @brief One sample.
 * @param mainsPinMv,cellPinMv Voltages on the ESP32 pins (after the dividers). While !p.present the
 *        caller must keep the pull-down of the cell pin on, else off.
 * @param nowMs millis() (wrap-safe: only differences are used).
 * @return UPS_EVT_* bits, each reported once per change. A start on battery reports MAINS_LOST.
 */
inline uint8_t upsPolicyStep(UpsPolicy& p, uint16_t mainsPinMv, uint16_t cellPinMv, uint32_t nowMs) {
    if (!p.present) {
        if (cellPinMv < UPS_PROBE_MIN_PIN_MV) return UPS_EVT_NONE;
        p = {};
        p.present = true;
        p.settling = true;
        p.mainsOk = true;       // assumed until the hold time has shown otherwise
        return UPS_EVT_NONE;
    }

    const uint16_t cell = (uint16_t)(cellPinMv * UPS_DIVIDER);
    if (p.settling) {
        p.settling = false;
        return UPS_EVT_NONE;
    }
    if (cell < UPS_CELL_MIN_MV) {
        if (++p.missing >= UPS_MISSING_SAMPLES) p = {};
        return UPS_EVT_NONE;
    }
    p.missing = 0;
    p.cellMv = p.cellMv ? (uint16_t)(((uint32_t)p.cellMv * 7U + cell + 4U) / 8U) : cell;
    p.mainsMv = (uint16_t)(mainsPinMv * UPS_DIVIDER);

    uint8_t events = UPS_EVT_NONE;
    const bool mainsDiffers = p.mainsOk ? (p.mainsMv <= UPS_MAINS_OFF_MV) : (p.mainsMv >= UPS_MAINS_ON_MV);
    if (!mainsDiffers) {
        p.mainsChanging = false;
    } else if (!p.mainsChanging) {
        p.mainsChanging = true;
        p.mainsSinceMs = nowMs;
    } else if ((uint32_t)(nowMs - p.mainsSinceMs) >= UPS_HOLD_MS) {
        p.mainsChanging = false;
        p.mainsOk = !p.mainsOk;
        events |= p.mainsOk ? UPS_EVT_MAINS_RESTORED : UPS_EVT_MAINS_LOST;
    }

    if (p.mainsOk) {               // charging: the warning is over
        p.low = false;
        p.lowChanging = false;
        return events;
    }
    const bool lowDiffers = p.low ? (p.cellMv >= UPS_LOW_CLEAR_MV) : (p.cellMv <= UPS_LOW_MV);
    if (!lowDiffers) {
        p.lowChanging = false;
    } else if (!p.lowChanging) {
        p.lowChanging = true;
        p.lowSinceMs = nowMs;
    } else if ((uint32_t)(nowMs - p.lowSinceMs) >= UPS_LOW_HOLD_MS) {
        p.lowChanging = false;
        p.low = !p.low;
        if (p.low) events |= UPS_EVT_BATTERY_LOW;
    }
    return events;
}
