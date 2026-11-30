/**
 * @file SPI.h (host test stub)
 * @brief The SPI object of radio_task.cpp. Its bytes go to the CC1101 simulation in host_radio.cpp
 *        (host_radio.h): the chip whose chip-select pin is low gets them.
 */

#pragma once

#include <Arduino.h>

#define MSBFIRST  1
#define SPI_MODE0 0

struct SPISettings {
    SPISettings(uint32_t, uint8_t, uint8_t) {}
};

class SPIClass {
public:
    void begin(int sck = -1, int miso = -1, int mosi = -1, int ss = -1);
    void end();
    void beginTransaction(SPISettings) {}
    void endTransaction() {}
    uint8_t transfer(uint8_t b);
};
extern SPIClass SPI;
