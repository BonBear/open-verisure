/**
 * @file status_led.cpp
 * @brief Drives the RGB status LED with PWM, see status_led.h.
 */

#include "status_led.h"

#ifdef BOARD_OPENVERISURE_GW

#include <Arduino.h>
#include "hardware_pins.h"

#define STATUS_LED_PWM_HZ   1000
#define STATUS_LED_PWM_BITS 8

static StatusLedColor s_shown;

static void writePin(uint8_t pin, uint8_t level) {
#if STATUS_LED_ACTIVE_LOW
    level = (uint8_t)(255 - level);
#endif
    ledcWrite(pin, level);   // the core turns 255 into constantly high
}

static void writeColor(const StatusLedColor& c) {
    writePin(STATUS_LED_PIN_R, c.r);
    writePin(STATUS_LED_PIN_G, c.g);
    writePin(STATUS_LED_PIN_B, c.b);
    s_shown = c;
}

void statusLedInit() {
    bool ok = ledcAttach(STATUS_LED_PIN_R, STATUS_LED_PWM_HZ, STATUS_LED_PWM_BITS);
    ok = ledcAttach(STATUS_LED_PIN_G, STATUS_LED_PWM_HZ, STATUS_LED_PWM_BITS) && ok;
    ok = ledcAttach(STATUS_LED_PIN_B, STATUS_LED_PWM_HZ, STATUS_LED_PWM_BITS) && ok;
    if (!ok) Serial.println("[LED] No PWM channel for the status LED");
    writeColor({STATUS_LED_DIM, STATUS_LED_DIM, STATUS_LED_DIM});
}

void statusLedShow(const StatusLedInput& in) {
    const StatusLedColor c = statusLedColor(in, (uint32_t)millis());
    if (c.r == s_shown.r && c.g == s_shown.g && c.b == s_shown.b) return;
    writeColor(c);
}

#endif  // BOARD_OPENVERISURE_GW
