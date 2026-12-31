/**
 * @file tamper_policy.h
 * @brief Debounce of one tamper switch of the gateway board: no Arduino calls, host-tested
 *        (test_host/test_tamper_policy.cpp).
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/** A level counts after it has been steady this long; also bridges a lever that bounces on a knock. */
#define TAMPER_DEBOUNCE_MS 50UL

enum TamperEvent : uint8_t {
    TAMPER_EVT_NONE = 0,
    TAMPER_EVT_OPENED,
    TAMPER_EVT_CLOSED
};

struct TamperInput {
    bool sampled;      /**< rawOpen holds a sample */
    bool known;        /**< open holds a debounced state */
    bool open;
    bool rawOpen;
    uint32_t sinceMs;  /**< when rawOpen last changed */
};

/**
 * Feed one sample (rawOpen = the pin is high). A switch that is already open at the first known state
 * is reported as opened: opening the box with the power cut must not go unnoticed. A closed one is not
 * reported then.
 */
inline TamperEvent tamperStep(TamperInput& t, bool rawOpen, uint32_t nowMs) {
    if (!t.sampled || rawOpen != t.rawOpen) {
        t.sampled = true;
        t.rawOpen = rawOpen;
        t.sinceMs = nowMs;
        return TAMPER_EVT_NONE;
    }
    if ((uint32_t)(nowMs - t.sinceMs) < TAMPER_DEBOUNCE_MS) return TAMPER_EVT_NONE;
    if (t.known && t.open == rawOpen) return TAMPER_EVT_NONE;
    const bool first = !t.known;
    t.known = true;
    t.open = rawOpen;
    if (rawOpen) return TAMPER_EVT_OPENED;
    return first ? TAMPER_EVT_NONE : TAMPER_EVT_CLOSED;
}
