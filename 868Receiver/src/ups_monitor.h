/**
 * @file ups_monitor.h
 * @brief Mains and battery supervision of the UPS module in the gateway box (Waveshare
 *        ESP32-S3-ETH only; every other board gets the empty versions below).
 */

#pragma once

#include <Arduino.h>
#include "ups_policy.h"

/** What the portal, MQTT and the CLI show. present = false: no UPS found, the rest is 0. */
struct UpsStatus {
    bool present;
    bool mainsOk;
    bool low;
    uint16_t mainsMv;
    uint16_t cellMv;
    uint8_t percent;
};

/** Append the UPS as JSON members (no braces, no trailing comma); null while no UPS is found. */
inline void upsAppendJson(String& out, const UpsStatus& u) {
    if (!u.present) {
        out += "\"mains_power\":null,\"ups_battery\":null,\"ups_battery_mv\":null,\"ups_low_battery\":null";
        return;
    }
    out += "\"mains_power\":\"" + String(u.mainsOk ? "ON" : "OFF") + "\",";
    out += "\"ups_battery\":" + String((int)u.percent) + ",";
    out += "\"ups_battery_mv\":" + String((int)u.cellMv) + ",";
    out += "\"ups_low_battery\":\"" + String(u.low ? "ON" : "OFF") + "\"";
}

#ifdef BOARD_WAVESHARE_S3_ETH
void upsInit();
/** Samples the sense lines (rate limited, does not block). Returns UPS_EVT_* bits. */
uint8_t upsLoop();
UpsStatus upsGetStatus();
#else
inline void upsInit() {}
inline uint8_t upsLoop() { return UPS_EVT_NONE; }
inline UpsStatus upsGetStatus() { return {}; }
#endif
