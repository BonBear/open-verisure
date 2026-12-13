/**
 * @file test_e2e_crypto.cpp
 * @brief Host unit tests for e2e_crypto.{h,cpp}: AES-256-GCM wire envelope, golden vector,
 *        tamper/AAD/direction/version rejection, multi-client replay protection, pairing
 *        window lifecycle, client revocation, and NVS persistence across reboots.
 */

#include "test.h"
#include "e2e_crypto.h"
#include <Preferences.h>
#include <stdio.h>
#include <string.h>
#include <string>

static std::string toHex(const uint8_t* data, size_t len) {
    static const char h[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; i++) {
        out.push_back(h[(data[i] >> 4) & 0x0F]);
        out.push_back(h[data[i] & 0x0F]);
    }
    return out;
}

TEST(e2e_seal_open_golden_vector) {
    uint8_t key[32];
    for (size_t i = 0; i < 32; i++) key[i] = static_cast<uint8_t>(i);
    uint8_t gwId[16];
    for (size_t i = 0; i < 16; i++) gwId[i] = static_cast<uint8_t>(0xA0U + i);

    const char* plain = "{\"state\":\"triggered\",\"zone\":\"Front Door\"}";
    const size_t plainLen = strlen(plain);
    REQUIRE(plainLen == 41);

    uint8_t pkt[128] = {0};
    size_t pktLen = 0;
    REQUIRE(e2eSeal(key, gwId, E2E_DIR_GW_TO_APP, 0, 1ULL,
                    reinterpret_cast<const uint8_t*>(plain), plainLen,
                    pkt, sizeof(pkt), &pktLen));
    REQUIRE(pktLen == plainLen + E2E_OVERHEAD);

    const uint8_t expectedHdr[E2E_HEADER_LEN] = {
        0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01
    };
    CHECK(memcmp(pkt, expectedHdr, E2E_HEADER_LEN) == 0);

    // Deterministic output printed for cross-verification in cloud/worker
    const std::string pktHex = toHex(pkt, pktLen);
    const std::string ctTagHex = toHex(pkt + E2E_HEADER_LEN, pktLen - E2E_HEADER_LEN);
    printf("    [GOLDEN_VECTOR] packet=%s\n", pktHex.c_str());
    printf("    [GOLDEN_VECTOR] ct_tag=%s\n", ctTagHex.c_str());

    uint8_t dec[128] = {0};
    size_t decLen = 0;
    uint8_t slot = 99;
    uint64_t seq = 0;
    REQUIRE(e2eOpen(key, gwId, E2E_DIR_GW_TO_APP, pkt, pktLen,
                    dec, sizeof(dec), &decLen, &slot, &seq));
    CHECK_EQ(decLen, plainLen);
    CHECK_EQ(slot, 0U);
    CHECK_EQ(seq, 1ULL);
    CHECK(memcmp(dec, plain, plainLen) == 0);
}

TEST(e2e_open_rejects_tamper_wrong_dir_version_and_seq_zero) {
    uint8_t key[32];
    for (size_t i = 0; i < 32; i++) key[i] = static_cast<uint8_t>(0x10U + i);
    uint8_t gwId[16];
    for (size_t i = 0; i < 16; i++) gwId[i] = static_cast<uint8_t>(0xB0U + i);

    const char* msg = "arm_away";
    const size_t msgLen = strlen(msg);
    uint8_t pkt[64] = {0};
    size_t pktLen = 0;

    // seq == 0 rejected
    CHECK(!e2eSeal(key, gwId, E2E_DIR_APP_TO_GW, 1, 0ULL,
                   reinterpret_cast<const uint8_t*>(msg), msgLen,
                   pkt, sizeof(pkt), &pktLen));

    // Tiny output buffer rejected
    CHECK(!e2eSeal(key, gwId, E2E_DIR_APP_TO_GW, 1, 42ULL,
                   reinterpret_cast<const uint8_t*>(msg), msgLen,
                   pkt, msgLen + E2E_OVERHEAD - 1, &pktLen));

    REQUIRE(e2eSeal(key, gwId, E2E_DIR_APP_TO_GW, 1, 42ULL,
                    reinterpret_cast<const uint8_t*>(msg), msgLen,
                    pkt, sizeof(pkt), &pktLen));

    uint8_t dec[64] = {0};
    size_t decLen = 0;
    uint8_t slot = 0;
    uint64_t seq = 0;

    // Wrong direction
    CHECK(!e2eOpen(key, gwId, E2E_DIR_GW_TO_APP, pkt, pktLen,
                   dec, sizeof(dec), &decLen, &slot, &seq));

    // Wrong gatewayId (AAD mismatch)
    uint8_t otherGw[16];
    memcpy(otherGw, gwId, 16);
    otherGw[0] ^= 0x01;
    CHECK(!e2eOpen(key, otherGw, E2E_DIR_APP_TO_GW, pkt, pktLen,
                   dec, sizeof(dec), &decLen, &slot, &seq));

    // Tampered ciphertext
    pkt[E2E_HEADER_LEN] ^= 0x80;
    CHECK(!e2eOpen(key, gwId, E2E_DIR_APP_TO_GW, pkt, pktLen,
                   dec, sizeof(dec), &decLen, &slot, &seq));
    pkt[E2E_HEADER_LEN] ^= 0x80;

    // Tampered tag
    pkt[pktLen - 1] ^= 0x01;
    CHECK(!e2eOpen(key, gwId, E2E_DIR_APP_TO_GW, pkt, pktLen,
                   dec, sizeof(dec), &decLen, &slot, &seq));
    pkt[pktLen - 1] ^= 0x01;

    // Wrong version
    pkt[0] = 0x02;
    CHECK(!e2eOpen(key, gwId, E2E_DIR_APP_TO_GW, pkt, pktLen,
                   dec, sizeof(dec), &decLen, &slot, &seq));
    pkt[0] = E2E_VERSION;

    // Truncated packet
    CHECK(!e2eOpen(key, gwId, E2E_DIR_APP_TO_GW, pkt, E2E_OVERHEAD - 1,
                   dec, sizeof(dec), &decLen, &slot, &seq));

    // Empty plaintext (0 bytes) roundtrip
    uint8_t emptyPkt[E2E_OVERHEAD] = {0};
    size_t emptyLen = 0;
    REQUIRE(e2eSeal(key, gwId, E2E_DIR_GW_TO_APP, 0, 7ULL, nullptr, 0,
                    emptyPkt, sizeof(emptyPkt), &emptyLen));
    CHECK_EQ(emptyLen, E2E_OVERHEAD);
    REQUIRE(e2eOpen(key, gwId, E2E_DIR_GW_TO_APP, emptyPkt, emptyLen,
                    nullptr, 0, &decLen, &slot, &seq));
    CHECK_EQ(decLen, 0U);
    CHECK_EQ(seq, 7ULL);
}

static bool hexToBytes(const char* hex, uint8_t* out, size_t byteLen) {
    if (!hex || strlen(hex) != byteLen * 2) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < byteLen; i++) {
        int hi = nib(hex[i * 2]), lo = nib(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

static bool extractHexKey(const char* json, const char* field, uint8_t* out, size_t byteLen) {
    char pat[16];
    snprintf(pat, sizeof(pat), "\"%s\":\"", field);
    const char* p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    char hex[65] = {0};
    if (byteLen * 2 >= sizeof(hex) || strlen(p) < byteLen * 2) return false;
    memcpy(hex, p, byteLen * 2);
    return hexToBytes(hex, out, byteLen);
}

TEST(e2e_multi_client_replay_revocation_and_nvs_persistence) {
    e2eCryptoInit();

    char gwHex[33] = {0};
    REQUIRE(e2eGetGatewayIdHex(gwHex));
    uint8_t gwId[16];
    REQUIRE(hexToBytes(gwHex, gwId, 16));

    // Pair client 1 (Phone A) and extract groupKey ("k") + per-slot clientKey ("ck")
    uint8_t slot1 = 0, slot2 = 0;
    char tok1[33] = {0}, tok2[33] = {0};
    REQUIRE(e2eStartPairing(1000, "Phone A", &slot1, tok1, sizeof(tok1)));
    CHECK_EQ(slot1, 1U);

    char qr1[512] = {0};
    REQUIRE(e2eBuildPairingPayload("https://relay.example.com", qr1, sizeof(qr1)));
    uint8_t groupKeyA[32], clientKeyA[32];
    REQUIRE(extractHexKey(qr1, "k", groupKeyA, 32));
    REQUIRE(extractHexKey(qr1, "ck", clientKeyA, 32));
    CHECK(memcmp(groupKeyA, clientKeyA, 32) != 0);

    // Unconfirmed client packet must be rejected
    uint8_t pkt[128] = {0}, dec[128] = {0};
    size_t pktLen = 0, decLen = 0;
    uint8_t rxSlot = 0;
    REQUIRE(e2eSeal(clientKeyA, gwId, E2E_DIR_APP_TO_GW, 1, 1ULL,
                    reinterpret_cast<const uint8_t*>("ping"), 4, pkt, sizeof(pkt), &pktLen));
    CHECK(!e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot));

    // Confirm slot 1, then pair and confirm slot 2 (Phone B)
    REQUIRE(e2eConfirmPairing(1, 2000));
    CHECK(!e2eBuildPairingPayload("https://relay.example.com", qr1, sizeof(qr1))); // consumed
    REQUIRE(e2eStartPairing(3000, "Phone B", &slot2, tok2, sizeof(tok2)));
    CHECK_EQ(slot2, 2U);
    char qr2[512] = {0};
    REQUIRE(e2eBuildPairingPayload("https://relay.example.com", qr2, sizeof(qr2)));
    uint8_t clientKey2[32];
    REQUIRE(extractHexKey(qr2, "ck", clientKey2, 32));
    CHECK(memcmp(clientKeyA, clientKey2, 32) != 0);
    REQUIRE(e2eConfirmPairing(2, 4000));
    CHECK_EQ(e2eGetClientCount(), 2U);

    // Client 1 seq=1 accepted, seq=1 replay rejected, seq=5 accepted, seq=4 rejected
    REQUIRE(e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot));
    CHECK_EQ(rxSlot, 1U);
    CHECK_EQ(decLen, 4U);
    CHECK(!e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot));

    // Sealing App->GW with groupKey instead of clientKey must fail
    uint8_t badPkt[128] = {0};
    size_t badLen = 0;
    REQUIRE(e2eSeal(groupKeyA, gwId, E2E_DIR_APP_TO_GW, 1, 2ULL,
                    reinterpret_cast<const uint8_t*>("bad"), 3, badPkt, sizeof(badPkt), &badLen));
    CHECK(!e2eDecryptFromClient(badPkt, badLen, dec, sizeof(dec), &decLen, &rxSlot));

    uint8_t pktA5[128] = {0};
    size_t pktA5Len = 0;
    REQUIRE(e2eSeal(clientKeyA, gwId, E2E_DIR_APP_TO_GW, 1, 5ULL,
                    reinterpret_cast<const uint8_t*>("cmd5"), 4, pktA5, sizeof(pktA5), &pktA5Len));
    REQUIRE(e2eDecryptFromClient(pktA5, pktA5Len, dec, sizeof(dec), &decLen, &rxSlot));
    REQUIRE(e2eSeal(clientKeyA, gwId, E2E_DIR_APP_TO_GW, 1, 4ULL,
                    reinterpret_cast<const uint8_t*>("cmd4"), 4, pkt, sizeof(pkt), &pktLen));
    CHECK(!e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot));

    // Client 2 has independent replay counter and its own clientKey: seq=1 is accepted
    REQUIRE(e2eSeal(clientKey2, gwId, E2E_DIR_APP_TO_GW, 2, 1ULL,
                    reinterpret_cast<const uint8_t*>("b1"), 2, pkt, sizeof(pkt), &pktLen));
    REQUIRE(e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot));
    CHECK_EQ(rxSlot, 2U);

    // Gateway encryption increments txSeq and survives simulated reboot without reusing nonces
    uint8_t gwPkt1[128] = {0}, gwPkt2[128] = {0};
    size_t gwLen1 = 0, gwLen2 = 0;
    uint64_t gwSeq1 = 0, gwSeq2 = 0;
    REQUIRE(e2eEncryptFromGateway(reinterpret_cast<const uint8_t*>("ev1"), 3, gwPkt1, sizeof(gwPkt1), &gwLen1));
    REQUIRE(e2eOpen(groupKeyA, gwId, E2E_DIR_GW_TO_APP, gwPkt1, gwLen1, dec, sizeof(dec), &decLen, &rxSlot, &gwSeq1));
    CHECK_EQ(gwSeq1, 1ULL);

    // Simulated reboot: identity, keys, client replay floors, and txSeq floor persist
    e2eCryptoInit();
    char gwHexAfter[33] = {0};
    REQUIRE(e2eGetGatewayIdHex(gwHexAfter));
    CHECK_STR(gwHexAfter, gwHex);
    CHECK_EQ(e2eGetClientCount(), 2U);

    // Replay of slot 1 seq=5 after reboot is still rejected
    CHECK(!e2eDecryptFromClient(pktA5, pktA5Len, dec, sizeof(dec), &decLen, &rxSlot));

    // Next gateway TX after reboot jumps safely past persisted floor
    REQUIRE(e2eEncryptFromGateway(reinterpret_cast<const uint8_t*>("ev2"), 3, gwPkt2, sizeof(gwPkt2), &gwLen2));
    REQUIRE(e2eOpen(groupKeyA, gwId, E2E_DIR_GW_TO_APP, gwPkt2, gwLen2, dec, sizeof(dec), &decLen, &rxSlot, &gwSeq2));
    CHECK(gwSeq2 > gwSeq1);

    // Revoke client 1 -> slot wiped, groupKey rotated, re-pairing slot 1 issues fresh clientKey
    REQUIRE(e2eRevokeClient(1));
    CHECK_EQ(e2eGetClientCount(), 1U);
    char cname[25] = {0};
    CHECK(!e2eGetClientName(1, cname, sizeof(cname)));

    // Re-pair Client B on slot 1
    uint8_t slotRe = 0;
    char tokRe[33] = {0};
    REQUIRE(e2eStartPairing(5000, "Phone B-New", &slotRe, tokRe, sizeof(tokRe)));
    CHECK_EQ(slotRe, 1U);
    char qrRe[512] = {0};
    REQUIRE(e2eBuildPairingPayload("https://relay.example.com", qrRe, sizeof(qrRe)));
    uint8_t groupKeyNew[32], clientKeyNew[32];
    REQUIRE(extractHexKey(qrRe, "k", groupKeyNew, 32));
    REQUIRE(extractHexKey(qrRe, "ck", clientKeyNew, 32));
    CHECK(memcmp(groupKeyNew, groupKeyA, 32) != 0);
    CHECK(memcmp(clientKeyNew, clientKeyA, 32) != 0);
    REQUIRE(e2eConfirmPairing(1, 6000));

    // (a) Client A's old seq=5 (and seq=99) packets are REJECTED
    CHECK(!e2eDecryptFromClient(pktA5, pktA5Len, dec, sizeof(dec), &decLen, &rxSlot));
    REQUIRE(e2eSeal(clientKeyA, gwId, E2E_DIR_APP_TO_GW, 1, 99ULL,
                    reinterpret_cast<const uint8_t*>("x"), 1, pkt, sizeof(pkt), &pktLen));
    CHECK(!e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot));

    // (b) Client B's seq=1 with new clientKey is ACCEPTED (zero key/nonce reuse)
    REQUIRE(e2eSeal(clientKeyNew, gwId, E2E_DIR_APP_TO_GW, 1, 1ULL,
                    reinterpret_cast<const uint8_t*>("new1"), 4, pkt, sizeof(pkt), &pktLen));
    REQUIRE(e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot));
    CHECK_EQ(rxSlot, 1U);
    CHECK_EQ(decLen, 4U);

    // (c) Rotated groupKey: old groupKeyA cannot decrypt new GW->App packet; groupKeyNew can
    uint8_t gwPkt3[128] = {0};
    size_t gwLen3 = 0;
    uint64_t gwSeq3 = 0;
    REQUIRE(e2eEncryptFromGateway(reinterpret_cast<const uint8_t*>("ev3"), 3, gwPkt3, sizeof(gwPkt3), &gwLen3));
    CHECK(!e2eOpen(groupKeyA, gwId, E2E_DIR_GW_TO_APP, gwPkt3, gwLen3, dec, sizeof(dec), &decLen, &rxSlot, &gwSeq3));
    REQUIRE(e2eOpen(groupKeyNew, gwId, E2E_DIR_GW_TO_APP, gwPkt3, gwLen3, dec, sizeof(dec), &decLen, &rxSlot, &gwSeq3));
    CHECK(gwSeq3 > gwSeq2);

    // Reset rotates gateway identity
    e2eCryptoReset();
    char gwHexReset[33] = {0};
    REQUIRE(e2eGetGatewayIdHex(gwHexReset));
    CHECK(strcmp(gwHexReset, gwHex) != 0);
    CHECK_EQ(e2eGetClientCount(), 0U);
}

TEST(e2e_pairing_window_expiry_and_wraparound) {
    e2eCryptoInit();

    const uint32_t start = 0xFFFF0000UL;
    uint8_t slot = 0;
    char tok[33] = {0};
    char qr[512] = {0};

    REQUIRE(e2eStartPairing(start, "Tablet", &slot, tok, sizeof(tok)));
    CHECK(e2eIsPairingActive(static_cast<uint32_t>(start + E2E_PAIRING_TTL_MS - 1U)));
    CHECK(e2eBuildPairingPayload("https://relay.example.com", qr, sizeof(qr)));

    // Expired across 32-bit millis wraparound
    CHECK(!e2eIsPairingActive(static_cast<uint32_t>(start + E2E_PAIRING_TTL_MS)));
    CHECK(!e2eBuildPairingPayload("https://relay.example.com", qr, sizeof(qr)));
    CHECK(!e2eConfirmPairing(slot, static_cast<uint32_t>(start + E2E_PAIRING_TTL_MS)));
    CHECK_EQ(e2eGetClientCount(), 0U);
}

TEST(e2e_auto_confirm_on_first_valid_packet) {
    hostNvsWipe();
    e2eCryptoInit();

    char gwHex[33] = {0};
    REQUIRE(e2eGetGatewayIdHex(gwHex));
    uint8_t gwId[16] = {0};
    for (size_t i = 0; i < 16; ++i) {
        unsigned v = 0;
        sscanf(gwHex + i * 2, "%2x", &v);
        gwId[i] = static_cast<uint8_t>(v);
    }

    uint8_t slot = 0;
    char tok[33] = {0};
    char qr[512] = {0};
    REQUIRE(e2eStartPairing(10000U, "AutoPhone", &slot, tok, sizeof(tok)));
    REQUIRE(e2eBuildPairingPayload("https://relay.example.com", qr, sizeof(qr)));
    const char* ckPos = strstr(qr, "\"ck\":\"");
    REQUIRE(ckPos != nullptr);
    uint8_t clientKey[32] = {0};
    for (size_t i = 0; i < 32; ++i) {
        unsigned v = 0;
        sscanf(ckPos + 6 + i * 2, "%2x", &v);
        clientKey[i] = static_cast<uint8_t>(v);
    }

    uint8_t badKey[32];
    memset(badKey, 0x5A, sizeof(badKey));
    uint8_t pkt[128] = {0}, dec[128] = {0};
    size_t pktLen = 0, decLen = 0;
    uint8_t rxSlot = 0;

    // Wrong key must not confirm the slot and must leave pairing open
    REQUIRE(e2eSeal(badKey, gwId, E2E_DIR_APP_TO_GW, slot, 1ULL,
                    reinterpret_cast<const uint8_t*>("hi"), 2, pkt, sizeof(pkt), &pktLen));
    CHECK(!e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot, 12000U));
    CHECK_EQ(e2eGetClientCount(), 0U);
    CHECK(e2eIsPairingActive(12000U));

    // Expired pairing window rejects even the right pairingClientKey
    REQUIRE(e2eSeal(clientKey, gwId, E2E_DIR_APP_TO_GW, slot, 1ULL,
                    reinterpret_cast<const uint8_t*>("get_status"), 10, pkt, sizeof(pkt), &pktLen));
    CHECK(!e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot, 10000U + E2E_PAIRING_TTL_MS));
    CHECK_EQ(e2eGetClientCount(), 0U);

    // Start fresh pairing and send valid packet within 2-minute window -> auto-activates slot
    REQUIRE(e2eStartPairing(20000U, "AutoPhone", &slot, tok, sizeof(tok)));
    REQUIRE(e2eBuildPairingPayload("https://relay.example.com", qr, sizeof(qr)));
    ckPos = strstr(qr, "\"ck\":\"");
    REQUIRE(ckPos != nullptr);
    for (size_t i = 0; i < 32; ++i) {
        unsigned v = 0;
        sscanf(ckPos + 6 + i * 2, "%2x", &v);
        clientKey[i] = static_cast<uint8_t>(v);
    }

    REQUIRE(e2eSeal(clientKey, gwId, E2E_DIR_APP_TO_GW, slot, 1ULL,
                    reinterpret_cast<const uint8_t*>("get_status"), 10, pkt, sizeof(pkt), &pktLen));
    REQUIRE(e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot, 25000U));
    CHECK_EQ(rxSlot, slot);
    CHECK_EQ(decLen, 10U);
    CHECK_EQ(e2eGetClientCount(), 1U);
    CHECK(!e2eIsPairingActive(25000U));

    // Replay of seq=1 must fail, seq=2 must succeed
    CHECK(!e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot, 26000U));
    REQUIRE(e2eSeal(clientKey, gwId, E2E_DIR_APP_TO_GW, slot, 2ULL,
                    reinterpret_cast<const uint8_t*>("ping2"), 5, pkt, sizeof(pkt), &pktLen));
    REQUIRE(e2eDecryptFromClient(pkt, pktLen, dec, sizeof(dec), &decLen, &rxSlot, 26000U));
    CHECK_EQ(decLen, 5U);
}

TEST(e2e_roles_persistence_and_unicast_encrypt_for_client) {
    hostNvsWipe();
    e2eCryptoInit();

    uint8_t s1 = 0, s2 = 0, s3 = 0;
    char tok[33] = {0};
    char qr1[512] = {0}, qr2[512] = {0}, qr3[512] = {0};

    // First client (slot 1) MUST be promoted to ADMIN even if MEMBER is requested
    REQUIRE(e2eStartPairing(1000U, "Owner", &s1, tok, sizeof(tok), E2E_ROLE_MEMBER));
    CHECK_EQ(s1, 1U);
    REQUIRE(e2eBuildPairingPayload("https://relay.example.com", qr1, sizeof(qr1)));
    REQUIRE(e2eConfirmPairing(s1, 1100U));
    CHECK(e2eIsClientAdmin(1));
    CHECK_EQ(e2eGetClientRole(1), E2E_ROLE_ADMIN);

    // Second client defaults to MEMBER
    REQUIRE(e2eStartPairing(2000U, "Guest", &s2, tok, sizeof(tok)));
    CHECK_EQ(s2, 2U);
    REQUIRE(e2eBuildPairingPayload("https://relay.example.com", qr2, sizeof(qr2)));
    REQUIRE(e2eConfirmPairing(s2, 2100U));
    CHECK(!e2eIsClientAdmin(2));
    CHECK_EQ(e2eGetClientRole(2), E2E_ROLE_MEMBER);

    // Third client explicitly invited as ADMIN
    REQUIRE(e2eStartPairing(3000U, "CoAdmin", &s3, tok, sizeof(tok), E2E_ROLE_ADMIN));
    CHECK_EQ(s3, 3U);
    REQUIRE(e2eBuildPairingPayload("https://relay.example.com", qr3, sizeof(qr3)));
    REQUIRE(e2eConfirmPairing(s3, 3100U));
    CHECK(e2eIsClientAdmin(3));

    // Persistence across simulated reboot
    e2eCryptoInit();
    CHECK(e2eIsClientAdmin(1));
    CHECK(!e2eIsClientAdmin(2));
    CHECK(e2eIsClientAdmin(3));
    CHECK(!e2eIsClientAdmin(4));

    // Unicast e2eEncryptForClient seals with slot's individual clientKey (NOT groupKey or another slot's key)
    auto extractHex = [](const char* json, const char* key, uint8_t* out, size_t nBytes) {
        const char* p = strstr(json, key);
        REQUIRE(p != nullptr);
        p += strlen(key);
        for (size_t i = 0; i < nBytes; ++i) {
            unsigned v = 0;
            sscanf(p + i * 2, "%2x", &v);
            out[i] = static_cast<uint8_t>(v);
        }
    };

    uint8_t gwId[16] = {0}, ck1[32] = {0}, ck2[32] = {0}, gk[32] = {0};
    char gwHex[33] = {0}, gkHex[65] = {0};
    REQUIRE(e2eGetGatewayIdHex(gwHex));
    REQUIRE(e2eGetGroupKeyHex(gkHex));
    for (size_t i = 0; i < 16; ++i) {
        unsigned v = 0;
        sscanf(gwHex + i * 2, "%2x", &v);
        gwId[i] = static_cast<uint8_t>(v);
    }
    for (size_t i = 0; i < 32; ++i) {
        unsigned v = 0;
        sscanf(gkHex + i * 2, "%2x", &v);
        gk[i] = static_cast<uint8_t>(v);
    }
    extractHex(qr1, "\"ck\":\"", ck1, 32);
    extractHex(qr2, "\"ck\":\"", ck2, 32);

    const char* rekeyMsg = "{\"type\":\"rekey\",\"group_key\":\"abcd\"}";
    uint8_t pkt[256] = {0}, dec[256] = {0};
    size_t pktLen = 0, decLen = 0;
    uint8_t sender = 0;
    uint64_t seq = 0;

    REQUIRE(e2eEncryptForClient(2, reinterpret_cast<const uint8_t*>(rekeyMsg), strlen(rekeyMsg),
                                pkt, sizeof(pkt), &pktLen));
    CHECK(!e2eOpen(gk, gwId, E2E_DIR_GW_TO_APP, pkt, pktLen, dec, sizeof(dec), &decLen, &sender, &seq));
    CHECK(!e2eOpen(ck1, gwId, E2E_DIR_GW_TO_APP, pkt, pktLen, dec, sizeof(dec), &decLen, &sender, &seq));
    REQUIRE(e2eOpen(ck2, gwId, E2E_DIR_GW_TO_APP, pkt, pktLen, dec, sizeof(dec), &decLen, &sender, &seq));
    CHECK_EQ(decLen, strlen(rekeyMsg));
    CHECK(memcmp(dec, rekeyMsg, decLen) == 0);

    // Backward-compatible load of legacy 66-byte V1 NVS blobs: slot 1 -> ADMIN, slot 2 -> MEMBER
    hostNvs()["e2e"]["cli_1"].data.resize(66);
    hostNvs()["e2e"]["cli_2"].data.resize(66);
    hostNvs()["e2e"]["cli_3"].data.resize(66);
    e2eCryptoInit();
    CHECK(e2eIsClientAdmin(1));
    CHECK(!e2eIsClientAdmin(2));
    CHECK(!e2eIsClientAdmin(3));
}

