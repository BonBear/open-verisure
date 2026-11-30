/**
 * @file esp_task_wdt.h (host test stub)
 * @brief Task watchdog calls of radio_task.cpp: only counted (host_radio.cpp).
 */

#pragma once

int esp_task_wdt_add(void* task);
int esp_task_wdt_reset();
unsigned hostTaskWdtResets();
