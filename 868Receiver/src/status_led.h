/**
 * @file status_led.h
 * @brief RGB status LED (D1) of the OpenVerisure gateway board; other boards have none.
 */

#pragma once

#include "status_led_policy.h"

#ifdef BOARD_OPENVERISURE_GW
/** Attaches the pins to the PWM; white until the first statusLedShow(). */
void statusLedInit();
/** Sets the LED for this state; call it from loop(). Only writes when the color changes. */
void statusLedShow(const StatusLedInput& in);
#endif
