/**
 * @file e2e_crypto.h
 * @brief OpenVerisure E2E v1 AES-256-GCM encryption, client pairing, and replay protection.
 *
 * Wire format (27 + N bytes):
 *   [0]       version (0x01)
 *   [1]       direction (0x01 = GW->App, 0x02 = App->GW)
 *   [2]       senderSlot (0 = gateway, 1..8 = paired client slot)
 *   [3..10]   seq (uint64 big-endian, >= 1)
 *   [11..10+N] ciphertext (N bytes)
 *   [11+N..26+N] 16-byte GCM authentication tag
 *
 * Nonce (12 bytes): [direction, senderSlot, 0, 0, seq(8 BE)]
 * AAD (27 bytes):   header[0..10] || gatewayId[0..15]
 *
 * Internal persistent state is allocated once via calloc() at e2eCryptoInit() to keep
 * .dram0.bss usage to a single 4-byte pointer on ESP32-S2/S3. No Arduino String usage.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define E2E_VERSION        0x01
#define E2E_DIR_GW_TO_APP  0x01
#define E2E_DIR_APP_TO_GW  0x02
#define E2E_HEADER_LEN     11
#define E2E_TAG_LEN        16
#define E2E_OVERHEAD       27
#define E2E_MAX_CLIENTS    8
#define E2E_PAIRING_TTL_MS 120000UL

enum E2eClientRole : uint8_t {
    E2E_ROLE_MEMBER = 0,
    E2E_ROLE_ADMIN = 1,
};

/** Seal plaintext into the OpenVerisure E2E v1 binary envelope using AES-256-GCM. */
bool e2eSeal(const uint8_t key[32], const uint8_t gatewayId[16],
             uint8_t direction, uint8_t senderSlot, uint64_t seq,
             const uint8_t* plaintext, size_t plainLen,
             uint8_t* outBuf, size_t outCap, size_t* outLen);

/** Open and authenticate an OpenVerisure E2E v1 packet using AES-256-GCM. */
bool e2eOpen(const uint8_t key[32], const uint8_t gatewayId[16],
             uint8_t expectedDirection, const uint8_t* packet, size_t packetLen,
             uint8_t* outPlain, size_t outCap, size_t* outPlainLen,
             uint8_t* outSenderSlot, uint64_t* outSeq);

/** Allocate state once and load or generate E2E keys/client table from NVS ("e2e"). */
void e2eCryptoInit();

/** Wipe NVS namespace "e2e" and regenerate fresh gatewayId, gatewaySecret, and groupKey. */
void e2eCryptoReset();

/** Increment txSeq, persist floor, and seal a gateway->app broadcast packet with groupKey (senderSlot = 0). */
bool e2eEncryptFromGateway(const uint8_t* plain, size_t plainLen,
                           uint8_t* outBuf, size_t outCap, size_t* outLen);

/** Increment txSeq, persist floor, and seal a unicast gateway->app packet for an active
 *  client slot (1..8) using that slot's individual clientKey (senderSlot = 0). */
bool e2eEncryptForClient(uint8_t slot, const uint8_t* plain, size_t plainLen,
                         uint8_t* outBuf, size_t outCap, size_t* outLen);

/** Open an app->gateway packet, verify active client slot 1..8 (or confirm a pending
 *  pairing slot within the active 2-minute window when authenticated with pairingClientKey),
 *  and enforce strict seq > lastRxSeq. */
bool e2eDecryptFromClient(const uint8_t* packet, size_t packetLen,
                          uint8_t* outPlain, size_t outCap, size_t* outPlainLen,
                          uint8_t* outSlot, uint32_t nowMs = 0);

/** Start a 2-minute pairing window for a free client slot (1..8) and generate a 16-byte token
 *  plus a fresh 32-byte per-slot clientKey. Slot 0 active count forces E2E_ROLE_ADMIN. */
bool e2eStartPairing(uint32_t nowMs, const char* clientName,
                     uint8_t* outSlot, char* outPairingTokenHex, size_t tokenCap,
                     E2eClientRole role = E2E_ROLE_MEMBER);

/** Format local QR pairing JSON (including groupKey "k" and per-slot clientKey "ck") while
 *  the pairing window is active (false if inactive/expired). */
bool e2eBuildPairingPayload(const char* cloudUrl, char* outJson, size_t outCap);

/** True while a pairing window is open and has not exceeded E2E_PAIRING_TTL_MS. */
bool e2eIsPairingActive(uint32_t nowMs);

/** Cancel any active pairing window and wipe the temporary pairing token and clientKey. */
void e2eCancelPairing();

/** Confirm pairing for slot (1..8) within the active 2-minute window, activating and persisting it. */
bool e2eConfirmPairing(uint8_t slot, uint32_t nowMs);

/** Revoke client slot (1..8), wipe its record & clientKey, delete its NVS entry, and rotate
 *  the shared groupKey (while preserving monotonic txSeq). */
bool e2eRevokeClient(uint8_t slot);

/** Write lowercase 32-char hex gatewayId + NUL into out[33]. */
bool e2eGetGatewayIdHex(char out[33]);

/** Write lowercase 64-char hex gatewaySecret (for cloud relay auth) + NUL into out[65]. */
bool e2eGetGatewaySecretHex(char out[65]);

/** Write lowercase 64-char hex groupKey (for targeted client rekeying only!) + NUL into out[65]. */
bool e2eGetGroupKeyHex(char out[65]);

/** Return number of active paired clients (0..E2E_MAX_CLIENTS). */
uint8_t e2eGetClientCount();

/** Copy active client name for slot (1..8) into out; returns false if slot is invalid or inactive. */
bool e2eGetClientName(uint8_t slot, char* out, size_t cap);

/** Return role for active slot (1..8), or E2E_ROLE_MEMBER if invalid/inactive. */
E2eClientRole e2eGetClientRole(uint8_t slot);

/** True only if slot (1..8) is active and has role E2E_ROLE_ADMIN. */
bool e2eIsClientAdmin(uint8_t slot);

