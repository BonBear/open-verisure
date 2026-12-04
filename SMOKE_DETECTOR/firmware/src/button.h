/*
 * Test button: GND to EFR32 PA0 (pin 25, also the back SW pad) through 22 Ohm, external pull-up,
 * so the button is active low (see .agents/memory/smoke_hw.md [SMOKE/TEST_BUTTON]). Both edges
 * raise an EM2-capable GPIO interrupt that ends the current wakeable power_sleep_until() early.
 */
#ifndef BUTTON_H
#define BUTTON_H

#include <stdbool.h>

/* PA0 as filtered input (no internal pull) with an interrupt on both edges. Call after
 * pins_init (GPIO clock on). */
void button_init(void);

/* True when an edge was seen since the last call (clears the flag). */
bool button_edge_pending(void);

/* Current level: true while the button is held (PA0 low). */
bool button_pressed(void);

#endif /* BUTTON_H */
