/**
 * @file host_radio.h (host test stub)
 * @brief A simulated pair of CC1101 chips behind the SPI stub, for test_radio_task.cpp. The chip
 *        whose chip-select pin (PIN_CS = module 0, PIN_CS2 = module 1) is low gets the SPI bytes:
 *        header byte (bit 7 read, bit 6 burst, bits 5..0 address) then data. Configuration
 *        registers keep what was written; status registers hold what the test sets, except
 *        RXBYTES and TXBYTES (computed from the FIFOs); strobes move MARCSTATE (SRX = 0x0D RX,
 *        SIDLE/SRES = 0x01 IDLE, STX = 0x01 or, with stxStaysInTx, 0x13 TX) and flush the FIFOs.
 *        Everything the firmware did to a chip is logged for the test to check.
 */

#pragma once

#include <Arduino.h>
#include <deque>
#include <utility>
#include <vector>

struct HostCc {
    bool present = true;                 // false: SO stays high, no byte is answered (module missing / lost)
    uint8_t cfg[0x40];                   // configuration registers 0x00..0x2F as written
    uint8_t status[0x40];                // status registers 0x30..0x3D: PARTNUM, VERSION, FREQEST, ..., MARCSTATE
    uint8_t patable = 0;                 // last PATABLE byte written
    std::deque<uint8_t> rx;              // RX FIFO (RXBYTES = size, at most 127)
    bool rxOverflow = false;             // RXBYTES bit 7
    std::vector<uint8_t> txfifo;         // TX FIFO content
    std::vector<std::vector<uint8_t>> txSent;   // the TX FIFO at each STX strobe
    std::vector<uint8_t> strobes;        // every strobe, in order (0x30..0x3D)
    std::vector<std::pair<uint8_t, uint8_t>> writes;   // every configuration register write (address, value)
    bool stxStaysInTx = false;           // STX leaves MARCSTATE = 0x13 (TX) instead of returning to IDLE
    int txBytesOverride = -1;            // >= 0: TXBYTES returns this
    unsigned transfers = 0;              // SPI bytes answered

    HostCc() { reset(); }
    void reset();                        // power-on state, VERSION 0x14, MARCSTATE IDLE; logs cleared
    uint8_t& marc() { return status[0x35]; }
    uint8_t& rssi() { return status[0x34]; }
    uint8_t& version() { return status[0x31]; }
    uint8_t& freqest() { return status[0x32]; }
    void feed(const std::vector<uint8_t>& bytes) { rx.insert(rx.end(), bytes.begin(), bytes.end()); }
    unsigned strobeCount(uint8_t s) const;
    /** How often register reg was written with value val (val < 0: any value). */
    unsigned writeCount(uint8_t reg, int val = -1) const;
    /** The last value written to reg, or -1. */
    int lastWrite(uint8_t reg) const;
};

HostCc& hostCc(int module);              // 0 = PIN_CS, 1 = PIN_CS2
void hostRadioReset();                   // both chips to power-on state, bus idle, counters cleared
/** True if a chip was ever selected while the other one still was (never allowed on the shared bus). */
bool hostCsOverlapSeen();
