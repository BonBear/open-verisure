/**
 * @file tamper_monitor.h
 * @brief Tamper switches of the OpenVerisure gateway board (868Receiver/pcb): SW4 under the cover and an
 *        optional switch towards the wall on J7. Other boards have none: callers
 *        are guarded by BOARD_OPENVERISURE_GW.
 */

#pragma once

#include <Arduino.h>
#include "tamper_policy.h"

/** What MQTT and the CLI show. */
struct TamperStatus {
    bool coverKnown;   /**< false for the first moments after boot */
    bool coverOpen;
    bool wallKnown;    /**< false while the wall switch is turned off (the default) */
    bool wallOpen;
};

/** Append the switches as JSON members (no braces, no trailing comma); null = unknown or turned off. */
inline void tamperAppendJson(String& out, const TamperStatus& t) {
    out += "\"cover_tamper\":" + String(!t.coverKnown ? "null" : t.coverOpen ? "\"ON\"" : "\"OFF\"") + ",";
    out += "\"wall_tamper\":" + String(!t.wallKnown ? "null" : t.wallOpen ? "\"ON\"" : "\"OFF\"");
}

#ifdef BOARD_OPENVERISURE_GW
struct TamperEvents {
    TamperEvent cover;
    TamperEvent wall;
};
void tamperInit();
/** Samples both switches; does not block. The wall switch is ignored while turned off in the config. */
TamperEvents tamperLoop();
TamperStatus tamperGetStatus();
#endif
