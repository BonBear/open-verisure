/**
 * @file svk_packet.h
 * @brief GW-SVK Siren Voice Keypad packet types (plain[12] / rawP0).
 *
 * Header-only so the host tests can use it. Matches SirenVoiceKeypad/firmware/src/packet.h:
 *   0x54 poll:   rawP1 = keypad health / status summary; gateway replies with armed-state downlink.
 *   0x55 status: rawP1 = keypad / status byte (low 8 bits of touch mask during bring-up).
 */

#pragma once

#include <stdint.h>
#include "crypto.h"

#define SVK_TYPE_POLL   0x54
#define SVK_TYPE_STATUS 0x55

static inline bool svkIsPacket(uint8_t rawP0) {
    return rawP0 == SVK_TYPE_POLL || rawP0 == SVK_TYPE_STATUS;
}

static inline void svkApply(VerisureTelemetry& telem) {
    telem.isSvk = true;
}
