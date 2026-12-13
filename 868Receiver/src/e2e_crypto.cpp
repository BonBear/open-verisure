/**
 * @file e2e_crypto.cpp
 * @brief OpenVerisure E2E v1 AES-256-GCM encryption, client pairing, and replay protection.
 */

#include "e2e_crypto.h"
#include <Preferences.h>
#include <mbedtls/gcm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(HOST_TEST)
#include <esp_mac.h>
#include <mbedtls/sha256.h>
#else
#include <esp_random.h>
#endif

namespace {

constexpr const char* NVS_NS = "e2e";
constexpr size_t CLIENT_BLOB_LEN_V1 = 66; // 1 active + 25 name + 8 lastRxSeq BE + 32 clientKey
constexpr size_t CLIENT_BLOB_LEN = 67;    // v1 + 1 role
constexpr uint64_t SEQ_BLOCK_STEP = 64ULL;

struct E2eClientSlot {
    bool active;
    char name[25];
    uint64_t lastRxSeq;
    uint8_t clientKey[32];
    E2eClientRole role;
};

struct E2eState {
    uint8_t gatewayId[16];
    uint8_t gatewaySecret[32];
    uint8_t groupKey[32];
    uint64_t txSeq;
    uint64_t txSeqFloor;
    E2eClientSlot clients[E2E_MAX_CLIENTS];

    bool pairingActive;
    uint8_t pairingSlot;
    char pairingName[25];
    uint8_t pairingToken[16];
    uint8_t pairingClientKey[32];
    uint32_t pairingStartMs;
    E2eClientRole pairingRole;
};

// Single 4-byte pointer in .dram0.bss; allocated once in e2eCryptoInit().
E2eState* s_e2e = nullptr;

void copyStr(char* dst, size_t dstSize, const char* src) {
    if (!dst || dstSize == 0) return;
    size_t i = 0;
    if (src) {
        for (; i + 1 < dstSize && src[i] != '\0'; i++) {
            dst[i] = src[i];
        }
    }
    for (; i < dstSize; i++) {
        dst[i] = '\0';
    }
}

void wipeBuffer(void* buf, size_t len) {
    volatile uint8_t* p = static_cast<volatile uint8_t*>(buf);
    for (size_t i = 0; i < len; i++) {
        p[i] = 0;
    }
}

void writeU64BE(uint8_t out[8], uint64_t v) {
    for (int i = 0; i < 8; i++) {
        out[i] = static_cast<uint8_t>(v >> ((7 - i) * 8));
    }
}

uint64_t readU64BE(const uint8_t in[8]) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        v = (v << 8) | static_cast<uint64_t>(in[i]);
    }
    return v;
}

void bytesToHexLower(const uint8_t* in, size_t len, char* out) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[i * 2] = hex[(in[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hex[in[i] & 0x0F];
    }
    out[len * 2] = '\0';
}

void fillRandomBytes(uint8_t* out, size_t len) {
#if defined(HOST_TEST)
    static uint32_t s_rngSeq = 0;
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    size_t offset = 0;
    while (offset < len) {
        s_rngSeq++;
        uint8_t digest[32];
        mbedtls_sha256_context ctx;
        mbedtls_sha256_init(&ctx);
        mbedtls_sha256_starts(&ctx, 0);
        static const char lbl[] = "verisure-e2e-host-rng:";
        mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(lbl), sizeof(lbl) - 1);
        mbedtls_sha256_update(&ctx, mac, sizeof(mac));
        mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(&s_rngSeq), sizeof(s_rngSeq));
        mbedtls_sha256_finish(&ctx, digest);
        mbedtls_sha256_free(&ctx);
        const size_t take = (len - offset < sizeof(digest)) ? (len - offset) : sizeof(digest);
        memcpy(out + offset, digest, take);
        wipeBuffer(digest, sizeof(digest));
        offset += take;
    }
#else
    esp_fill_random(out, len);
#endif
}

void buildNonceAndAad(uint8_t direction, uint8_t senderSlot, uint64_t seq,
                      const uint8_t header[E2E_HEADER_LEN], const uint8_t gatewayId[16],
                      uint8_t nonce[12], uint8_t aad[27]) {
    nonce[0] = direction;
    nonce[1] = senderSlot;
    nonce[2] = 0;
    nonce[3] = 0;
    writeU64BE(nonce + 4, seq);

    memcpy(aad, header, E2E_HEADER_LEN);
    memcpy(aad + E2E_HEADER_LEN, gatewayId, 16);
}

void makeClientKey(uint8_t slot, char out[16]) {
    snprintf(out, 16, "cli_%u", static_cast<unsigned>(slot));
}

void nvsSaveTxFloor(uint64_t floorVal) {
    uint8_t buf[8];
    writeU64BE(buf, floorVal);
    Preferences prefs;
    if (prefs.begin(NVS_NS, false)) {
        prefs.putBytes("tx_seq", buf, sizeof(buf));
        prefs.end();
    }
}

void nvsSaveClient(uint8_t slot, const E2eClientSlot& c) {
    char key[16];
    makeClientKey(slot, key);
    uint8_t blob[CLIENT_BLOB_LEN];
    memset(blob, 0, sizeof(blob));
    blob[0] = c.active ? 1U : 0U;
    memcpy(blob + 1, c.name, 25);
    writeU64BE(blob + 26, c.lastRxSeq);
    memcpy(blob + 34, c.clientKey, 32);
    blob[66] = static_cast<uint8_t>(c.role);
    Preferences prefs;
    if (prefs.begin(NVS_NS, false)) {
        prefs.putBytes(key, blob, sizeof(blob));
        prefs.end();
    }
    wipeBuffer(blob, sizeof(blob));
}

void nvsRemoveClient(uint8_t slot) {
    char key[16];
    makeClientKey(slot, key);
    Preferences prefs;
    if (prefs.begin(NVS_NS, false)) {
        prefs.remove(key);
        prefs.end();
    }
}

void loadOrCreateIdentityAndKeys() {
    Preferences prefs;
    bool loadedId = false;
    bool loadedSecret = false;
    bool loadedKey = false;

    if (prefs.begin(NVS_NS, true)) {
        loadedId = (prefs.getBytes("gw_id", s_e2e->gatewayId, 16) == 16);
        loadedSecret = (prefs.getBytes("gw_secret", s_e2e->gatewaySecret, 32) == 32);
        loadedKey = (prefs.getBytes("group_key", s_e2e->groupKey, 32) == 32);

        uint8_t seqBuf[8];
        if (prefs.getBytes("tx_seq", seqBuf, sizeof(seqBuf)) == sizeof(seqBuf)) {
            s_e2e->txSeqFloor = readU64BE(seqBuf);
            s_e2e->txSeq = s_e2e->txSeqFloor;
        }

        for (uint8_t slot = 1; slot <= E2E_MAX_CLIENTS; slot++) {
            char key[16];
            makeClientKey(slot, key);
            uint8_t blob[CLIENT_BLOB_LEN];
            const size_t got = prefs.getBytes(key, blob, sizeof(blob));
            if ((got == CLIENT_BLOB_LEN || got == CLIENT_BLOB_LEN_V1) && blob[0] == 1U) {
                E2eClientSlot& c = s_e2e->clients[slot - 1];
                c.active = true;
                memcpy(c.name, blob + 1, 25);
                c.name[24] = '\0';
                c.lastRxSeq = readU64BE(blob + 26);
                memcpy(c.clientKey, blob + 34, 32);
                if (got == CLIENT_BLOB_LEN) {
                    c.role = (blob[66] == static_cast<uint8_t>(E2E_ROLE_ADMIN))
                                 ? E2E_ROLE_ADMIN
                                 : E2E_ROLE_MEMBER;
                } else {
                    c.role = (slot == 1) ? E2E_ROLE_ADMIN : E2E_ROLE_MEMBER;
                }
            }
            wipeBuffer(blob, sizeof(blob));
        }
        prefs.end();
    }

    if (!loadedId || !loadedSecret || !loadedKey) {
        if (!loadedId) fillRandomBytes(s_e2e->gatewayId, 16);
        if (!loadedSecret) fillRandomBytes(s_e2e->gatewaySecret, 32);
        if (!loadedKey) fillRandomBytes(s_e2e->groupKey, 32);
        if (prefs.begin(NVS_NS, false)) {
            if (!loadedId) prefs.putBytes("gw_id", s_e2e->gatewayId, 16);
            if (!loadedSecret) prefs.putBytes("gw_secret", s_e2e->gatewaySecret, 32);
            if (!loadedKey) prefs.putBytes("group_key", s_e2e->groupKey, 32);
            prefs.end();
        }
    }
}

bool appendEscapedJsonStr(char* dst, size_t cap, size_t* pos, const char* src) {
    if (!src) src = "";
    for (size_t i = 0; src[i] != '\0'; i++) {
        const unsigned char ch = static_cast<unsigned char>(src[i]);
        if (ch < 0x20U) return false;
        if (ch == '"' || ch == '\\') {
            if (*pos + 2 >= cap) return false;
            dst[(*pos)++] = '\\';
            dst[(*pos)++] = static_cast<char>(ch);
        } else {
            if (*pos + 1 >= cap) return false;
            dst[(*pos)++] = static_cast<char>(ch);
        }
    }
    dst[*pos] = '\0';
    return true;
}

}  // namespace

bool e2eSeal(const uint8_t key[32], const uint8_t gatewayId[16],
             uint8_t direction, uint8_t senderSlot, uint64_t seq,
             const uint8_t* plaintext, size_t plainLen,
             uint8_t* outBuf, size_t outCap, size_t* outLen) {
    if (!key || !gatewayId || !outBuf || !outLen) return false;
    if (seq == 0) return false;
    if (direction != E2E_DIR_GW_TO_APP && direction != E2E_DIR_APP_TO_GW) return false;
    if (senderSlot > E2E_MAX_CLIENTS) return false;
    if (plainLen > 0 && !plaintext) return false;
    if (plainLen > SIZE_MAX - E2E_OVERHEAD || outCap < plainLen + E2E_OVERHEAD) return false;

    uint8_t header[E2E_HEADER_LEN];
    header[0] = E2E_VERSION;
    header[1] = direction;
    header[2] = senderSlot;
    writeU64BE(header + 3, seq);

    uint8_t nonce[12];
    uint8_t aad[27];
    buildNonceAndAad(direction, senderSlot, seq, header, gatewayId, nonce, aad);

    memcpy(outBuf, header, E2E_HEADER_LEN);
    uint8_t dummy = 0;
    const uint8_t* inPtr = (plainLen > 0) ? plaintext : &dummy;
    uint8_t* ctPtr = (plainLen > 0) ? (outBuf + E2E_HEADER_LEN) : &dummy;
    uint8_t* tagPtr = outBuf + E2E_HEADER_LEN + plainLen;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(
            &gcm, MBEDTLS_GCM_ENCRYPT, plainLen,
            nonce, sizeof(nonce),
            aad, sizeof(aad),
            inPtr, ctPtr,
            E2E_TAG_LEN, tagPtr);
    }
    mbedtls_gcm_free(&gcm);
    wipeBuffer(nonce, sizeof(nonce));
    wipeBuffer(aad, sizeof(aad));

    if (rc != 0) {
        wipeBuffer(outBuf, plainLen + E2E_OVERHEAD);
        *outLen = 0;
        return false;
    }

    *outLen = plainLen + E2E_OVERHEAD;
    return true;
}

bool e2eOpen(const uint8_t key[32], const uint8_t gatewayId[16],
             uint8_t expectedDirection, const uint8_t* packet, size_t packetLen,
             uint8_t* outPlain, size_t outCap, size_t* outPlainLen,
             uint8_t* outSenderSlot, uint64_t* outSeq) {
    if (!key || !gatewayId || !packet || !outPlainLen) return false;
    if (expectedDirection != E2E_DIR_GW_TO_APP && expectedDirection != E2E_DIR_APP_TO_GW) return false;
    if (packetLen < E2E_OVERHEAD) return false;

    if (packet[0] != E2E_VERSION) return false;
    if (packet[1] != expectedDirection) return false;
    const uint8_t senderSlot = packet[2];
    if (senderSlot > E2E_MAX_CLIENTS) return false;

    const uint64_t seq = readU64BE(packet + 3);
    if (seq == 0) return false;

    const size_t cipherLen = packetLen - E2E_OVERHEAD;
    if (cipherLen > 0 && (!outPlain || outCap < cipherLen)) return false;

    uint8_t nonce[12];
    uint8_t aad[27];
    buildNonceAndAad(expectedDirection, senderSlot, seq, packet, gatewayId, nonce, aad);

    uint8_t dummy = 0;
    const uint8_t* ctPtr = (cipherLen > 0) ? (packet + E2E_HEADER_LEN) : &dummy;
    uint8_t* plainPtr = (cipherLen > 0) ? outPlain : &dummy;
    const uint8_t* tagPtr = packet + E2E_HEADER_LEN + cipherLen;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_auth_decrypt(
            &gcm, cipherLen,
            nonce, sizeof(nonce),
            aad, sizeof(aad),
            tagPtr, E2E_TAG_LEN,
            ctPtr, plainPtr);
    }
    mbedtls_gcm_free(&gcm);
    wipeBuffer(nonce, sizeof(nonce));
    wipeBuffer(aad, sizeof(aad));

    if (rc != 0) {
        if (cipherLen > 0 && outPlain) {
            wipeBuffer(outPlain, cipherLen);
        }
        *outPlainLen = 0;
        return false;
    }

    *outPlainLen = cipherLen;
    if (outSenderSlot) *outSenderSlot = senderSlot;
    if (outSeq) *outSeq = seq;
    return true;
}

void e2eCryptoInit() {
    if (!s_e2e) {
        s_e2e = static_cast<E2eState*>(calloc(1, sizeof(E2eState)));
        if (!s_e2e) return;
    } else {
        wipeBuffer(s_e2e, sizeof(*s_e2e));
    }
    loadOrCreateIdentityAndKeys();
}

void e2eCryptoReset() {
    Preferences prefs;
    if (prefs.begin(NVS_NS, false)) {
        prefs.clear();
        prefs.end();
    }
    if (!s_e2e) {
        s_e2e = static_cast<E2eState*>(calloc(1, sizeof(E2eState)));
        if (!s_e2e) return;
    } else {
        wipeBuffer(s_e2e, sizeof(*s_e2e));
    }
    loadOrCreateIdentityAndKeys();
}

bool e2eEncryptFromGateway(const uint8_t* plain, size_t plainLen,
                           uint8_t* outBuf, size_t outCap, size_t* outLen) {
    if (!s_e2e) return false;
    if (s_e2e->txSeq == UINT64_MAX) return false;
    const uint64_t nextSeq = s_e2e->txSeq + 1ULL;
    if (nextSeq > s_e2e->txSeqFloor) {
        const uint64_t nextFloor = (nextSeq > UINT64_MAX - SEQ_BLOCK_STEP)
                                       ? UINT64_MAX
                                       : (nextSeq + SEQ_BLOCK_STEP - 1ULL);
        s_e2e->txSeqFloor = nextFloor;
        nvsSaveTxFloor(s_e2e->txSeqFloor);
    }
    s_e2e->txSeq = nextSeq;
    return e2eSeal(s_e2e->groupKey, s_e2e->gatewayId,
                   E2E_DIR_GW_TO_APP, 0, nextSeq,
                   plain, plainLen, outBuf, outCap, outLen);
}

bool e2eEncryptForClient(uint8_t slot, const uint8_t* plain, size_t plainLen,
                         uint8_t* outBuf, size_t outCap, size_t* outLen) {
    if (!s_e2e || slot < 1 || slot > E2E_MAX_CLIENTS) return false;
    const E2eClientSlot& c = s_e2e->clients[slot - 1];
    if (!c.active) return false;
    if (s_e2e->txSeq == UINT64_MAX) return false;
    const uint64_t nextSeq = s_e2e->txSeq + 1ULL;
    if (nextSeq > s_e2e->txSeqFloor) {
        const uint64_t nextFloor = (nextSeq > UINT64_MAX - SEQ_BLOCK_STEP)
                                       ? UINT64_MAX
                                       : (nextSeq + SEQ_BLOCK_STEP - 1ULL);
        s_e2e->txSeqFloor = nextFloor;
        nvsSaveTxFloor(s_e2e->txSeqFloor);
    }
    s_e2e->txSeq = nextSeq;
    return e2eSeal(c.clientKey, s_e2e->gatewayId,
                   E2E_DIR_GW_TO_APP, 0, nextSeq,
                   plain, plainLen, outBuf, outCap, outLen);
}

bool e2eDecryptFromClient(const uint8_t* packet, size_t packetLen,
                          uint8_t* outPlain, size_t outCap, size_t* outPlainLen,
                          uint8_t* outSlot, uint32_t nowMs) {
    if (!s_e2e || !packet || !outPlainLen || packetLen < E2E_OVERHEAD) return false;
    const uint8_t hdrSlot = packet[2];
    if (hdrSlot < 1 || hdrSlot > E2E_MAX_CLIENTS) return false;
    E2eClientSlot& c = s_e2e->clients[hdrSlot - 1];

    bool pendingActivation = false;
    const uint8_t* key = nullptr;
    uint64_t minSeqExclusive = 0;
    if (c.active) {
        key = c.clientKey;
        minSeqExclusive = c.lastRxSeq;
    } else if (nowMs != 0 && e2eIsPairingActive(nowMs) && hdrSlot == s_e2e->pairingSlot) {
        pendingActivation = true;
        key = s_e2e->pairingClientKey;
        minSeqExclusive = 0;
    } else {
        return false;
    }

    uint8_t slot = 0;
    uint64_t seq = 0;
    if (!e2eOpen(key, s_e2e->gatewayId,
                 E2E_DIR_APP_TO_GW, packet, packetLen,
                 outPlain, outCap, outPlainLen, &slot, &seq)) {
        return false;
    }
    if (slot != hdrSlot || seq <= minSeqExclusive) {
        if (outPlain && *outPlainLen > 0) wipeBuffer(outPlain, *outPlainLen);
        *outPlainLen = 0;
        return false;
    }
    if (pendingActivation && !e2eConfirmPairing(slot, nowMs)) {
        if (outPlain && *outPlainLen > 0) wipeBuffer(outPlain, *outPlainLen);
        *outPlainLen = 0;
        return false;
    }
    c.lastRxSeq = seq;
    nvsSaveClient(slot, c);
    if (outSlot) *outSlot = slot;
    return true;
}

bool e2eStartPairing(uint32_t nowMs, const char* clientName,
                     uint8_t* outSlot, char* outPairingTokenHex, size_t tokenCap,
                     E2eClientRole role) {
    if (!s_e2e) return false;
    if (outPairingTokenHex && tokenCap < 33) return false;

    uint8_t freeSlot = 0;
    for (uint8_t slot = 1; slot <= E2E_MAX_CLIENTS; slot++) {
        if (!s_e2e->clients[slot - 1].active) {
            freeSlot = slot;
            break;
        }
    }
    if (freeSlot == 0) return false;

    s_e2e->pairingActive = true;
    s_e2e->pairingSlot = freeSlot;
    s_e2e->pairingRole = (e2eGetClientCount() == 0)
                             ? E2E_ROLE_ADMIN
                             : ((role == E2E_ROLE_ADMIN) ? E2E_ROLE_ADMIN : E2E_ROLE_MEMBER);
    copyStr(s_e2e->pairingName, sizeof(s_e2e->pairingName),
            (clientName && clientName[0]) ? clientName : "App Client");
    fillRandomBytes(s_e2e->pairingToken, sizeof(s_e2e->pairingToken));
    fillRandomBytes(s_e2e->pairingClientKey, sizeof(s_e2e->pairingClientKey));
    s_e2e->pairingStartMs = nowMs;

    if (outSlot) *outSlot = freeSlot;
    if (outPairingTokenHex) {
        bytesToHexLower(s_e2e->pairingToken, sizeof(s_e2e->pairingToken), outPairingTokenHex);
    }
    return true;
}

bool e2eBuildPairingPayload(const char* cloudUrl, char* outJson, size_t outCap) {
    if (!s_e2e || !s_e2e->pairingActive || !cloudUrl || !cloudUrl[0] || !outJson || outCap == 0) {
        return false;
    }
    char gwHex[33];
    char keyHex[65];
    char ckHex[65];
    char tokHex[33];
    bytesToHexLower(s_e2e->gatewayId, 16, gwHex);
    bytesToHexLower(s_e2e->groupKey, 32, keyHex);
    bytesToHexLower(s_e2e->pairingClientKey, 32, ckHex);
    bytesToHexLower(s_e2e->pairingToken, 16, tokHex);

    bool ok = false;
    size_t pos = 0;
    int n = snprintf(outJson, outCap, "{\"v\":1,\"url\":\"");
    if (n >= 0 && static_cast<size_t>(n) < outCap) {
        pos = static_cast<size_t>(n);
        if (appendEscapedJsonStr(outJson, outCap, &pos, cloudUrl)) {
            int tail = snprintf(outJson + pos, outCap - pos,
                                "\",\"gw\":\"%s\",\"slot\":%u,\"k\":\"%s\",\"ck\":\"%s\",\"t\":\"%s\"}",
                                gwHex, static_cast<unsigned>(s_e2e->pairingSlot),
                                keyHex, ckHex, tokHex);
            if (tail >= 0 && pos + static_cast<size_t>(tail) < outCap) {
                ok = true;
            }
        }
    }
    if (!ok) {
        wipeBuffer(outJson, outCap);
    }
    wipeBuffer(gwHex, sizeof(gwHex));
    wipeBuffer(keyHex, sizeof(keyHex));
    wipeBuffer(ckHex, sizeof(ckHex));
    wipeBuffer(tokHex, sizeof(tokHex));
    return ok;
}

bool e2eIsPairingActive(uint32_t nowMs) {
    if (!s_e2e || !s_e2e->pairingActive) return false;
    if (static_cast<uint32_t>(nowMs - s_e2e->pairingStartMs) >= E2E_PAIRING_TTL_MS) {
        e2eCancelPairing();
        return false;
    }
    return true;
}

void e2eCancelPairing() {
    if (!s_e2e) return;
    s_e2e->pairingActive = false;
    s_e2e->pairingSlot = 0;
    s_e2e->pairingRole = E2E_ROLE_MEMBER;
    wipeBuffer(s_e2e->pairingName, sizeof(s_e2e->pairingName));
    wipeBuffer(s_e2e->pairingToken, sizeof(s_e2e->pairingToken));
    wipeBuffer(s_e2e->pairingClientKey, sizeof(s_e2e->pairingClientKey));
}

bool e2eConfirmPairing(uint8_t slot, uint32_t nowMs) {
    if (!e2eIsPairingActive(nowMs)) return false;
    if (slot < 1 || slot > E2E_MAX_CLIENTS || slot != s_e2e->pairingSlot) return false;

    E2eClientSlot& c = s_e2e->clients[slot - 1];
    c.active = true;
    c.role = s_e2e->pairingRole;
    copyStr(c.name, sizeof(c.name), s_e2e->pairingName);
    c.lastRxSeq = 0;
    memcpy(c.clientKey, s_e2e->pairingClientKey, sizeof(c.clientKey));
    nvsSaveClient(slot, c);

    e2eCancelPairing();
    return true;
}

bool e2eRevokeClient(uint8_t slot) {
    if (!s_e2e || slot < 1 || slot > E2E_MAX_CLIENTS) return false;
    E2eClientSlot& c = s_e2e->clients[slot - 1];
    if (!c.active) return false;
    wipeBuffer(&c, sizeof(c));
    nvsRemoveClient(slot);

    // Rotate the broadcast groupKey so revoked clients cannot decrypt future GW->App traffic,
    // while keeping txSeq monotonically advancing so (groupKey, txSeq) never repeats.
    fillRandomBytes(s_e2e->groupKey, sizeof(s_e2e->groupKey));
    Preferences prefs;
    if (prefs.begin(NVS_NS, false)) {
        prefs.putBytes("group_key", s_e2e->groupKey, sizeof(s_e2e->groupKey));
        prefs.end();
    }
    return true;
}

bool e2eGetGatewayIdHex(char out[33]) {
    if (!s_e2e || !out) return false;
    bytesToHexLower(s_e2e->gatewayId, 16, out);
    return true;
}

bool e2eGetGatewaySecretHex(char out[65]) {
    if (!s_e2e || !out) return false;
    bytesToHexLower(s_e2e->gatewaySecret, 32, out);
    return true;
}

bool e2eGetGroupKeyHex(char out[65]) {
    if (!s_e2e || !out) return false;
    bytesToHexLower(s_e2e->groupKey, 32, out);
    return true;
}

uint8_t e2eGetClientCount() {
    if (!s_e2e) return 0;
    uint8_t count = 0;
    for (uint8_t i = 0; i < E2E_MAX_CLIENTS; i++) {
        if (s_e2e->clients[i].active) count++;
    }
    return count;
}

bool e2eGetClientName(uint8_t slot, char* out, size_t cap) {
    if (!s_e2e || slot < 1 || slot > E2E_MAX_CLIENTS || !s_e2e->clients[slot - 1].active) {
        if (out && cap > 0) out[0] = '\0';
        return false;
    }
    if (out && cap > 0) {
        copyStr(out, cap, s_e2e->clients[slot - 1].name);
    }
    return true;
}

E2eClientRole e2eGetClientRole(uint8_t slot) {
    if (!s_e2e || slot < 1 || slot > E2E_MAX_CLIENTS || !s_e2e->clients[slot - 1].active) {
        return E2E_ROLE_MEMBER;
    }
    return s_e2e->clients[slot - 1].role;
}

bool e2eIsClientAdmin(uint8_t slot) {
    if (!s_e2e || slot < 1 || slot > E2E_MAX_CLIENTS) return false;
    const E2eClientSlot& c = s_e2e->clients[slot - 1];
    return c.active && c.role == E2E_ROLE_ADMIN;
}

