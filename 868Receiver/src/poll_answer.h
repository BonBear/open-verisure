/**
 * @file poll_answer.h
 * @brief The parts every downlink answer (camera poll, 0xBB token request, siren poll) shares:
 *        the deadline check and sealing the 24-byte packet. Header-only and free of the radio
 *        task, so the host tests (test_host/test_poll_answer.cpp) cover it; main.cpp queues the
 *        sealed packet.
 */
#pragma once

#include <stdint.h>
#include <string.h>

#include "crypto.h"

/** Length of an over-the-air packet: 8-byte plaintext device ID + one AES block. */
#define POLL_ANSWER_PACKET_LEN 24

/**
 * @brief True while an answer can still reach the device: the poll frame started at most maxMs
 *        ago. Wrap-safe for the 32-bit microsecond clock. *ageUs (optional) receives the age.
 */
inline bool pollAnswerInTime(uint32_t nowUs, uint32_t frameStartUs, uint32_t maxMs,
                             uint32_t* ageUs = nullptr) {
    const uint32_t age = nowUs - frameStartUs;
    if (ageUs) *ageUs = age;
    return age <= maxMs * 1000UL;
}

/**
 * @brief Builds the packet: device ID (8 bytes, not NUL-terminated) followed by the plaintext
 *        encrypted with the device key. The key is wiped in every case.
 * @return false when the encryption failed (pkt must then not be sent).
 */
inline bool pollAnswerSeal(const char* deviceId, uint8_t key[16], const uint8_t plain[16],
                           uint8_t pkt[POLL_ANSWER_PACKET_LEN]) {
    memcpy(pkt, deviceId, 8);
    const bool ok = cryptoEncryptPayload(key, plain, &pkt[8]);
    volatile uint8_t* k = key;   // volatile: the wipe must not be optimised away
    for (int i = 0; i < 16; i++) k[i] = 0;
    return ok;
}
