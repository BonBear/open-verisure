/**
 * @file driver/gpio.h (host test stub)
 * @brief gpio_get_level() for radio_task.cpp: the level of MISO (SO) of the CC1101 that is selected
 *        (host_radio.cpp): low = crystal ready, high = no module answers.
 */

#pragma once

typedef int gpio_num_t;
int gpio_get_level(gpio_num_t pin);
