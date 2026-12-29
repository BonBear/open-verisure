/**
 * @file ups_monitor.cpp
 * @brief Reads the UPS sense lines on ADC1 (usable with Wi-Fi on), see ups_monitor.h.
 */

#include "ups_monitor.h"

#ifdef BOARD_WAVESHARE_S3_ETH

#include <driver/gpio.h>
#include "hardware_pins.h"

#define UPS_SAMPLE_MS 250UL
#define UPS_READS     8

static UpsPolicy s_ups;

static uint16_t readPinMv(uint8_t pin) {
    uint32_t sum = 0;
    for (int i = 0; i < UPS_READS; i++) sum += analogReadMilliVolts(pin);
    return (uint16_t)(sum / UPS_READS);
}

void upsInit() {
    s_ups = {};
    // The first read attaches the pins to the ADC, which clears the pulls: the pull-down comes after.
    readPinMv(UPS_PIN_MAINS);
    readPinMv(UPS_PIN_CELL);
    gpio_pulldown_en((gpio_num_t)UPS_PIN_CELL);
}

uint8_t upsLoop() {
    static uint32_t s_lastMs = 0;
    const uint32_t now = (uint32_t)millis();
    if (now - s_lastMs < UPS_SAMPLE_MS) return UPS_EVT_NONE;
    s_lastMs = now;

    const bool wasPresent = s_ups.present;
    const uint16_t cellPinMv = readPinMv(UPS_PIN_CELL);
    const uint8_t events = upsPolicyStep(s_ups, readPinMv(UPS_PIN_MAINS), cellPinMv, now);
    if (s_ups.present != wasPresent) {
        if (s_ups.present) {
            gpio_pulldown_dis((gpio_num_t)UPS_PIN_CELL);
        } else {
            gpio_pulldown_en((gpio_num_t)UPS_PIN_CELL);
        }
        Serial.printf("[UPS] %s (cell pin %u mV)\n", s_ups.present ? "Found" : "No cells or no UPS",
                      (unsigned)cellPinMv);
    }
    return events;
}

UpsStatus upsGetStatus() {
    UpsStatus u = {};
    u.present = s_ups.present && s_ups.cellMv != 0;
    if (!u.present) return u;
    u.mainsOk = s_ups.mainsOk;
    u.low = s_ups.low;
    u.mainsMv = s_ups.mainsMv;
    u.cellMv = s_ups.cellMv;
    u.percent = upsCellPercent(s_ups.cellMv);
    return u;
}

#endif  // BOARD_WAVESHARE_S3_ETH
