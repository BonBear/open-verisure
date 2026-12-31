/**
 * @file tamper_monitor.cpp
 * @brief Reads the tamper switches, see tamper_monitor.h. The board has the pull-ups and filters.
 */

#include "tamper_monitor.h"

#ifdef BOARD_OPENVERISURE_GW

#include "config_manager.h"
#include "hardware_pins.h"

static TamperInput s_cover;
static TamperInput s_wall;

void tamperInit() {
    s_cover = {};
    s_wall = {};
    pinMode(TAMPER_PIN_COVER, INPUT);
    pinMode(TAMPER_PIN_WALL, INPUT);
}

TamperEvents tamperLoop() {
    const uint32_t now = (uint32_t)millis();
    TamperEvents ev = {TAMPER_EVT_NONE, TAMPER_EVT_NONE};
    ev.cover = tamperStep(s_cover, digitalRead(TAMPER_PIN_COVER) == HIGH, now);
    if (ConfigManager::get().wallTamperEnabled) {
        ev.wall = tamperStep(s_wall, digitalRead(TAMPER_PIN_WALL) == HIGH, now);
    } else {
        s_wall = {};
    }
    return ev;
}

TamperStatus tamperGetStatus() {
    // turned off counts at once, not only after the next tamperLoop()
    const bool wall = ConfigManager::get().wallTamperEnabled && s_wall.known;
    return {s_cover.known, s_cover.open, wall, wall && s_wall.open};
}

#endif  // BOARD_OPENVERISURE_GW
