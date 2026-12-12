/**
 * @file test_rx_dispatch.cpp
 * @brief Host tests of handleRadioFrame() in main.cpp: what the gateway does with one item from
 *        the radio task's queue. Radio events are only logged; a frame without a valid CRC is
 *        dropped; a CAL frame is only measured (paired with module #1, never decrypted); a sensor
 *        packet is authenticated and replay-checked by the real crypto.cpp, then cached and
 *        published; camera and siren polls and camera token requests are answered with a sealed
 *        downlink packet handed to the radio task before anything slow (picture publish), and
 *        only while the frame is young enough for the device's RX window.
 *
 *        main.cpp is compiled into this file (it is unchanged), so its static functions and state
 *        can be reached. The real crypto, downlink, picture token, duty cycle, HA discovery and
 *        config modules run underneath. What main.cpp hands to other modules (radio task, sensor
 *        registry, MQTT telemetry, image receiver, serial CLI) is replaced by recorders below,
 *        renamed with the macros under this comment because other test files in the same binary
 *        build the real radio_task.cpp and mqtt_manager.cpp or their own stand-ins.
 *
 *        Only the public CI test master key 00 01 .. 0F is used (see .github/scripts/check_secrets.py).
 *        Packets are built here with mbedTLS directly, not with the code under test.
 */

#define setup md_setup
#define loop md_loop
#define sensorRegistryFind md_sensorRegistryFind
#define sensorRegistryUpdate md_sensorRegistryUpdate
#define sensorRegistryGetCount md_sensorRegistryGetCount
#define sensorRegistryGetByIndex md_sensorRegistryGetByIndex
#define mqttPublishTelemetry md_mqttPublishTelemetry
#define mqttPublishAlarmState md_mqttPublishAlarmState
#define alarmApplyActions md_alarmApplyActions
#define radioRequestTx md_radioRequestTx
#define radioRequestWake md_radioRequestWake
#define radioCancelWake md_radioCancelWake
#define radioIsCalMode md_radioIsCalMode
#define smokeCrossRoomMute md_smokeCrossRoomMute
#define imageReceiverInit md_imageReceiverInit
#define imageReceiverLoop md_imageReceiverLoop
#define imageReceiverPollSeen md_imageReceiverPollSeen
#define imageReceiverNotePollAnswer md_imageReceiverNotePollAnswer
#define imageReceiverAfterPollAnswer md_imageReceiverAfterPollAnswer
#define imageReceiverPchSuppressed md_imageReceiverPchSuppressed
#define imageReceiverNotePicStart md_imageReceiverNotePicStart
#define serialCliInit md_serialCliInit
#define serialCliLoop md_serialCliLoop

#include "test.h"
#include "main.cpp"
#include <Preferences.h>
#include <mbedtls/aes.h>
#include <map>
#include <string>
#include <vector>

void cryptoHostTestRestart();       // crypto.cpp, HOST_TEST only

/* ---- recorders for what main.cpp hands to other modules -------------------------------------- */

namespace {

std::vector<std::string> g_log;                     // the order of the hand-overs ("tx", "publish", ...)
std::vector<std::vector<uint8_t>> g_tx;             // each poll answer handed to the radio task
std::vector<uint32_t> g_txStartUs;
bool g_txQueueFull = false;
uint32_t g_nowUs = 0;                               // radioNowUs() at boot(): millis() * 1000 on the host
std::vector<std::string> g_cancelled;               // radioCancelWake()
std::vector<std::string> g_wakes;                   // radioRequestWake()
std::vector<VerisureTelemetry> g_published;         // mqttPublishTelemetry()
std::map<std::string, SensorRecord> g_registry;     // sensorRegistryUpdate()
std::vector<std::string> g_picStarts;               // imageReceiverNotePicStart()

}  // namespace

bool md_radioRequestTx(const uint8_t pkt[VERISURE_PACKET_LEN], uint32_t frameStartUs) {
    if (g_txQueueFull) return false;
    g_tx.emplace_back(pkt, pkt + VERISURE_PACKET_LEN);
    g_txStartUs.push_back(frameStartUs);
    g_log.push_back("tx");
    return true;
}
bool md_radioRequestWake(const char* id) {
    if (id) g_wakes.push_back(id);
    return true;
}
void md_radioCancelWake(const char* id) { g_cancelled.push_back(id); }
bool md_radioIsCalMode() { return false; }

int md_sensorRegistryGetCount() { return (int)g_registry.size(); }
const SensorRecord* md_sensorRegistryGetByIndex(int idx) {
    if (idx < 0 || idx >= (int)g_registry.size()) return nullptr;
    int i = 0;
    for (auto it = g_registry.begin(); it != g_registry.end(); ++it, ++i) {
        if (i == idx) return &it->second;
    }
    return nullptr;
}
const SensorRecord* md_sensorRegistryFind(const char* id) {
    auto it = g_registry.find(id);
    return it == g_registry.end() ? nullptr : &it->second;
}
void md_sensorRegistryUpdate(const VerisureTelemetry& t) {
    SensorRecord& r = g_registry[t.deviceId];
    r.active = true;
    r.lastTelem = t;
    r.packetCount++;
    if (t.hasTemp) {
        r.hasTemp = true;
        r.tempC = t.tempC;
    }
}
void md_mqttPublishTelemetry(const VerisureTelemetry& t) {
    g_published.push_back(t);
    g_log.push_back("publish");
}
void md_mqttPublishAlarmState() {}

void md_imageReceiverInit() {}
void md_imageReceiverLoop() {}
void md_imageReceiverPollSeen(const char*) { g_log.push_back("pollSeen"); }
void md_imageReceiverNotePollAnswer(const char*, bool) {}
void md_imageReceiverAfterPollAnswer(const char*) { g_log.push_back("afterAnswer"); }
bool md_imageReceiverPchSuppressed(const char*) { return false; }
void md_imageReceiverNotePicStart(const char* id) { g_picStarts.push_back(id); }
void md_serialCliInit() {}
void md_serialCliLoop() {}

/* ---- helpers --------------------------------------------------------------------------------- */

namespace {

const char* const DOOR = "2JHL0001";
const char* const CAM = "2NCE0001";
const char* const SIR = "2S5F0001";

void testMaster(uint8_t m[16]) {
    for (int i = 0; i < 16; i++) m[i] = (uint8_t)i;     // public CI test master 00..0F
}

void aes(bool enc, const uint8_t k[16], const uint8_t in[16], uint8_t out[16]) {
    mbedtls_aes_context a;
    mbedtls_aes_init(&a);
    if (enc) mbedtls_aes_setkey_enc(&a, k, 128);
    else mbedtls_aes_setkey_dec(&a, k, 128);
    mbedtls_aes_crypt_ecb(&a, enc ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, in, out);
    mbedtls_aes_free(&a);
}

/** Reference KDF: AES-128-ECB(master, ID padded with zeros to 16 bytes). */
void refDeviceKey(const char* id, uint8_t out[16]) {
    uint8_t m[16], block[16] = {0};
    testMaster(m);
    memcpy(block, id, 8);
    aes(true, m, block, out);
}

/** The 24-byte packet of a device with the persistent counter (flag 0x20), port bytes p0/p1. */
std::vector<uint8_t> packet(const char* id, uint32_t ctr, uint8_t p0, uint8_t p1, uint8_t flags = 0) {
    uint8_t p[16] = {0}, k[16];
    p[0] = (uint8_t)(ctr >> 8);
    p[1] = (uint8_t)ctr;
    p[2] = (uint8_t)(flags | 0x20);
    p[3] = 87;
    p[4] = 0x0B;            // 3010 mV
    p[5] = 0xC2;
    memcpy(&p[6], id, 4);
    p[10] = 'V';
    p[11] = 'S';
    p[12] = p0;
    p[13] = p1;
    p[14] = (uint8_t)(ctr >> 16);
    p[15] = (uint8_t)(ctr >> 24);
    std::vector<uint8_t> pkt(VERISURE_PACKET_LEN);
    memcpy(pkt.data(), id, 8);
    refDeviceKey(id, k);
    aes(true, k, p, &pkt[8]);
    return pkt;
}

/** A complete queue item: the bytes, their CC1101 CRC-16, then the RSSI and LQI status bytes. */
RadioFrame frame(const std::vector<uint8_t>& bytes, uint8_t module = 0, uint8_t flags = 0,
                 uint32_t startUs = 0, int8_t freqEst = 0, bool goodCrc = true) {
    RadioFrame f;
    memset(&f, 0, sizeof(f));
    f.kind = RADIO_ITEM_FRAME;
    f.len = RX_FRAME_LEN;
    f.module = module;
    f.flags = flags;
    f.freqEst = freqEst;
    f.startUs = startUs ? startUs : g_nowUs - 20000;   // 20 ms old: in time for an answer
    memcpy(f.data, bytes.data(), bytes.size());
    const uint16_t crc = rxCcCrc16(f.data, bytes.size());
    f.data[bytes.size()] = (uint8_t)(crc >> 8);
    f.data[bytes.size() + 1] = (uint8_t)(goodCrc ? crc : crc ^ 0x5A);
    // after a short packet the fixed-length frame holds noise, never zeros: a packet followed by
    // its own CRC and zeros has a valid CRC over every longer length too (non-reflected CRC, no
    // final XOR), so it would also pass the 56-byte check
    for (size_t i = bytes.size() + 2; i < RX_PKT_LEN; i++) f.data[i] = (uint8_t)(0xA5 + 31 * i);
    f.data[RX_PKT_LEN] = 0xC8;          // RSSI -102 dBm
    f.data[RX_PKT_LEN + 1] = 0x9A;      // CRC_OK bit and LQI 26
    return f;
}

RadioFrame event(uint8_t kind, uint8_t module = 0) {
    RadioFrame f;
    memset(&f, 0, sizeof(f));
    f.kind = kind;
    f.module = module;
    f.len = 12;
    f.data[0] = 0x14;
    return f;
}

/** The decrypted 16-byte plaintext of a poll answer, after checking its plaintext ID. */
std::vector<uint8_t> openAnswer(const std::vector<uint8_t>& pkt, const char* id) {
    CHECK_EQ(pkt.size(), VERISURE_PACKET_LEN);
    if (pkt.size() != VERISURE_PACKET_LEN) return std::vector<uint8_t>(16, 0);
    CHECK(memcmp(pkt.data(), id, 8) == 0);
    uint8_t k[16], p[16];
    refDeviceKey(id, k);
    aes(false, k, &pkt[8], p);
    return std::vector<uint8_t>(p, p + 16);
}

uint32_t answerCounter(const std::vector<uint8_t>& p) {
    return ((uint32_t)p[2] << 24) | ((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 8) | p[5];
}

int indexOf(const std::string& what) {
    for (size_t i = 0; i < g_log.size(); i++) if (g_log[i] == what) return (int)i;
    return -1;
}

/** A booted gateway with the CI test key and empty state; module #2 offline. */
void boot() {
    hostNvsWipe();
    ConfigManager::begin();
    uint8_t m[16];
    testMaster(m);
    ConfigManager::setMasterKeyBytes(m);
    cryptoHostTestRestart();
    downlinkInit();
    alarmEngineInit(0);
    pictureTokenInit();
    dutyCycleInit();
    pchCalReset();
    memset(&g_radioLoopDiag, 0, sizeof(g_radioLoopDiag));
    g_radioStatus2.online = false;
    packetCount = 0;
    g_log.clear();
    g_tx.clear();
    g_txStartUs.clear();
    g_txQueueFull = false;
    hostSetMillis(1000);
    g_nowUs = radioNowUs();
    g_cancelled.clear();
    g_wakes.clear();
    memset(&s_crossRoom, 0, sizeof(s_crossRoom));
    g_published.clear();
    g_registry.clear();
    g_picStarts.clear();
}

}  // namespace

/* ---- radio events and invalid frames ------------------------------------------------------------ */

TEST(rx_dispatch_radio_events_are_only_logged) {
    boot();
    const uint32_t crcOk = g_gatewayDiag.rxCrcOk;
    for (uint8_t k : {RADIO_ITEM_OVERFLOW, RADIO_ITEM_PARTIAL, RADIO_ITEM_ONLINE, RADIO_ITEM_OFFLINE}) {
        RadioFrame e = event(k);
        e.dropsBefore = 3;
        // an event carries bytes of a valid packet: they must not be processed
        memcpy(e.data, packet(DOOR, 0x100, 0x00, 0x00).data(), VERISURE_PACKET_LEN);
        handleRadioFrame(e);
    }
    RadioFrame unknown = event(0x7F);
    handleRadioFrame(unknown);
    CHECK_EQ(g_gatewayDiag.rxCrcOk, crcOk);
    CHECK(g_published.empty());
    CHECK(g_tx.empty());
    CHECK_EQ(packetCount, 0ul);
}

TEST(rx_dispatch_drops_a_frame_without_a_valid_crc) {
    boot();
    const uint32_t crcOk = g_gatewayDiag.rxCrcOk;
    const uint32_t authOk = g_gatewayDiag.authOk;
    handleRadioFrame(frame(packet(DOOR, 0x100, 0x00, 0x00), 0, 0, 0, 0, false));
    // module #2 listens on the picture channel: a valid 24-byte CRC there is not a sensor packet
    handleRadioFrame(frame(packet(DOOR, 0x101, 0x00, 0x00), 1));
    CHECK_EQ(g_gatewayDiag.rxCrcOk, crcOk);
    CHECK_EQ(g_gatewayDiag.authOk, authOk);            // never reached the crypto layer
    CHECK(g_published.empty());
    CHECK_EQ(packetCount, 0ul);
}

TEST(rx_dispatch_rejects_a_big_packet_that_does_not_authenticate) {
    boot();
    const uint32_t crcOk = g_gatewayDiag.rxCrcOk;
    std::vector<uint8_t> big(BIG_PACKET_LEN);
    memcpy(big.data(), CAM, 8);
    for (int i = 8; i < BIG_PACKET_LEN; i++) big[i] = (uint8_t)(i * 13);   // not sealed with the key
    handleRadioFrame(frame(big, 1));
    CHECK_EQ(g_gatewayDiag.rxCrcOk, crcOk + 1);        // the CRC was fine
    CHECK(g_published.empty());
    CHECK(g_tx.empty());
}

/* ---- sensor packets ----------------------------------------------------------------------------- */

TEST(rx_dispatch_publishes_an_authenticated_packet_once) {
    boot();
    const uint32_t crcOk = g_gatewayDiag.rxCrcOk;
    const RadioFrame f = frame(packet(DOOR, 0x105, 0x00, 0x00, 0x01 /* open */));
    handleRadioFrame(f);
    REQUIRE(g_published.size() == 1);
    CHECK_STR(g_published[0].deviceId, DOOR);
    CHECK(g_published[0].isOpen);
    CHECK_EQ(g_published[0].counter, 0x105u);
    CHECK_EQ(g_published[0].rssi, -102);
    CHECK_EQ(g_published[0].lqi, 26);
    CHECK_EQ(g_registry[DOOR].packetCount, 1u);
    CHECK_EQ(packetCount, 1ul);
    CHECK(g_tx.empty());                               // a door sensor is never answered

    handleRadioFrame(f);                               // the same frame again: a replay
    CHECK_EQ(g_published.size(), 1u);
    CHECK_EQ(packetCount, 1ul);
    CHECK_EQ(g_gatewayDiag.rxCrcOk, crcOk + 2);        // both had a valid CRC

    // a packet sealed for another ID is rejected by the crypto layer
    std::vector<uint8_t> forged = packet(DOOR, 0x200, 0x00, 0x00);
    memcpy(forged.data(), "2JHL0002", 8);
    handleRadioFrame(frame(forged));
    CHECK_EQ(g_published.size(), 1u);
}

TEST(rx_dispatch_marks_smoke_packets) {
    boot();
    handleRadioFrame(frame(packet("3EA8W6D6", 0x300, SMOKE_TYPE_STATUS, 0x00)));
    REQUIRE(g_published.size() == 1);
    CHECK(g_published[0].isSmoke);
}

TEST(rx_dispatch_takes_a_short_packet_whose_tail_also_passes_the_big_crc) {
    boot();
    RadioFrame f = frame(packet(DOOR, 0x900, 0x00, 0x00));
    // zeros after the packet's CRC: the 56-byte CRC is valid too (see rxFrameRoute())
    memset(&f.data[VERISURE_PACKET_LEN + 2], 0, RX_PKT_LEN - VERISURE_PACKET_LEN - 2);
    REQUIRE(rxCrcAt(f.data, BIG_PACKET_LEN));
    REQUIRE(rxCrcAt(f.data, VERISURE_PACKET_LEN));
    const uint32_t crcOk = g_gatewayDiag.rxCrcOk;
    const uint32_t authFail = g_gatewayDiag.authFail;
    handleRadioFrame(f);
    REQUIRE(g_published.size() == 1);
    CHECK_STR(g_published[0].deviceId, DOOR);
    CHECK_EQ(g_gatewayDiag.rxCrcOk, crcOk + 1);        // counted once
    CHECK_EQ(g_gatewayDiag.authFail, authFail);        // the big path was never tried
    handleRadioFrame(f);                               // and the replay filter still holds
    CHECK_EQ(g_published.size(), 1u);
    CHECK_EQ(g_gatewayDiag.authFail, authFail);        // a replay is not tried as a chunk either
}

TEST(rx_dispatch_falls_back_to_the_picture_chunk_when_both_crcs_pass) {
    boot();
    // the camera's counter packet opens its replay window; the chunk carries that counter as tag
    const uint32_t tag = 0x00012345;
    handleRadioFrame(frame(packet(CAM, tag, 0x00, 0x00)));
    REQUIRE(g_published.size() == 1);

    // a 48-byte picture chunk (type 0x82, 10 bytes, first), CBC under the device key (IV 0)
    uint8_t k[16];
    refDeviceKey(CAM, k);
    uint8_t p[48] = {0}, c[48];
    p[0] = (uint8_t)(tag >> 8);
    p[1] = (uint8_t)tag;
    p[2] = 0x82;
    p[5] = 0x80 | 10;
    p[46] = (uint8_t)(tag >> 24);
    p[47] = (uint8_t)(tag >> 16);
    std::vector<uint8_t> big(BIG_PACKET_LEN);
    memcpy(big.data(), CAM, 8);
    aes(true, k, p, c);
    memcpy(&big[8], c, 16);
    const uint16_t smallCrc = rxCcCrc16(big.data(), VERISURE_PACKET_LEN);
    // search three unused data bytes of the second block until its first two cipher bytes equal the
    // CRC of the first 24 bytes: then the 24-byte CRC check passes as well (1 in 65536 chunks)
    bool found = false;
    for (uint32_t v = 0; v < (1u << 24) && !found; v++) {
        p[20] = (uint8_t)v;
        p[21] = (uint8_t)(v >> 8);
        p[22] = (uint8_t)(v >> 16);
        uint8_t x[16];
        for (int i = 0; i < 16; i++) x[i] = p[16 + i] ^ c[i];
        aes(true, k, x, &c[16]);
        found = c[16] == (uint8_t)(smallCrc >> 8) && c[17] == (uint8_t)smallCrc;
    }
    REQUIRE(found);
    uint8_t x[16];
    for (int i = 0; i < 16; i++) x[i] = p[32 + i] ^ c[16 + i];
    aes(true, k, x, &c[32]);
    memcpy(&big[8], c, 48);
    RadioFrame f = frame(big);
    REQUIRE(rxCrcAt(f.data, BIG_PACKET_LEN));
    REQUIRE(rxCrcAt(f.data, VERISURE_PACKET_LEN));

    const uint32_t authOk = g_gatewayDiag.authOk;
    const uint32_t authFail = g_gatewayDiag.authFail;
    const uint32_t picStale = g_gatewayDiag.picStale;
    handleRadioFrame(f);
    CHECK_EQ(g_gatewayDiag.authFail, authFail + 1);    // the 24-byte attempt
    CHECK_EQ(g_gatewayDiag.picStale, picStale);        // accepted, not dropped as stale
    CHECK_EQ(g_gatewayDiag.authOk, authOk + 1);        // then the chunk authenticated
    CHECK_EQ(g_published.size(), 1u);                  // a chunk is not telemetry
    CHECK(g_tx.empty());
}

/* ---- camera polls and token requests ------------------------------------------------------------ */

TEST(rx_dispatch_answers_a_camera_poll_before_anything_slow) {
    boot();
    downlinkSetArmed(true);
    const RadioFrame f = frame(packet(CAM, 0x4407, DOWNLINK_POLL_MARKER, DOWNLINK_STATE_ARMED));
    handleRadioFrame(f);
    REQUIRE(g_tx.size() == 1);
    CHECK_EQ(g_txStartUs[0], f.startUs);               // the radio task gets the frame's start time
    const std::vector<uint8_t> p = openAnswer(g_tx[0], CAM);
    CHECK_EQ(p[0], 'D');
    CHECK_EQ(p[1], 'L');
    CHECK_EQ(answerCounter(p), 0x4407u);              // the answer echoes the poll counter
    CHECK_EQ(p[6], 1);                                 // armed
    CHECK_EQ(p[7], 0);                                 // nothing queued
    CHECK(p[8] & DL_FLAG_TOKEN);
    CHECK(!(p[8] & DL_FLAG_PCH));                      // module #2 offline: no picture channel
    CHECK_EQ(p[14], 'V');
    CHECK_EQ(p[15], 'S');
    CHECK_EQ(g_radioLoopDiag.pollAnswers, 1u);
    // the order: poll seen, answer handed over, then the (blocking) picture publish, then telemetry
    REQUIRE(indexOf("pollSeen") >= 0);
    CHECK(indexOf("pollSeen") < indexOf("tx"));
    CHECK(indexOf("tx") < indexOf("afterAnswer"));
    CHECK(indexOf("afterAnswer") < indexOf("publish"));
    REQUIRE(g_published.size() == 1);
    CHECK_STR(g_published[0].deviceId, CAM);
}

TEST(rx_dispatch_skips_a_poll_answer_that_would_arrive_too_late) {
    boot();
    const uint32_t late = g_nowUs - (POLL_ANSWER_MAX_AGE_MS + 1) * 1000UL;
    handleRadioFrame(frame(packet(CAM, 0x4407, DOWNLINK_POLL_MARKER, 0x00), 0, 0, late));
    CHECK(g_tx.empty());
    CHECK_EQ(g_radioLoopDiag.pollLate, 1u);
    CHECK_EQ(g_radioLoopDiag.pollAnswers, 0u);
    CHECK(indexOf("afterAnswer") >= 0);                // the finished picture is still published
    CHECK_EQ(g_published.size(), 1u);                  // and so is the telemetry

    // a full radio command queue: nothing sent, not counted as answered
    g_txQueueFull = true;
    handleRadioFrame(frame(packet(CAM, 0x4408, DOWNLINK_POLL_MARKER, 0x00)));
    CHECK(g_tx.empty());
    CHECK_EQ(g_radioLoopDiag.pollAnswers, 0u);
}

TEST(rx_dispatch_does_not_answer_a_poll_without_the_persistent_counter) {
    boot();
    // old format: no flag 0x20, 16-bit sequence
    uint8_t p[16] = {0}, k[16];
    p[1] = 5;
    p[3] = 80;
    memcpy(&p[6], CAM, 4);
    p[10] = 'V';
    p[11] = 'S';
    p[12] = DOWNLINK_POLL_MARKER;
    std::vector<uint8_t> pkt(VERISURE_PACKET_LEN);
    memcpy(pkt.data(), CAM, 8);
    refDeviceKey(CAM, k);
    aes(true, k, p, &pkt[8]);
    handleRadioFrame(frame(pkt));
    CHECK(g_tx.empty());
    CHECK_EQ(g_published.size(), 1u);
}

TEST(rx_dispatch_grants_the_picture_token_and_tracks_picture_packets) {
    boot();
    handleRadioFrame(frame(packet(CAM, 0x500, PIC_TOKEN_REQ_MARKER, 0x00)));
    REQUIRE(g_tx.size() == 1);
    std::vector<uint8_t> p = openAnswer(g_tx[0], CAM);
    CHECK_EQ(answerCounter(p), 0x500u);
    CHECK_EQ(p[7], 0);                                 // a token answer never carries a command
    CHECK(p[8] & DL_FLAG_GRANT);
    CHECK(!(p[8] & DL_FLAG_HOLD));

    // a second camera asks while the first holds the token: HOLD
    handleRadioFrame(frame(packet("2NCE0002", 0x600, PIC_TOKEN_REQ_MARKER, 0x00)));
    REQUIRE(g_tx.size() == 2);
    p = openAnswer(g_tx[1], "2NCE0002");
    CHECK(p[8] & DL_FLAG_HOLD);
    CHECK(!(p[8] & DL_FLAG_GRANT));

    handleRadioFrame(frame(packet(CAM, 0x501, 0xB2, 0x00)));   // picture start
    REQUIRE(g_picStarts.size() == 1);
    CHECK_STR(g_picStarts[0].c_str(), CAM);
    handleRadioFrame(frame(packet(CAM, 0x502, PIC_TOKEN_REL_MARKER, 0x00)));   // released
    handleRadioFrame(frame(packet("2NCE0002", 0x601, PIC_TOKEN_REQ_MARKER, 0x00)));
    REQUIRE(g_tx.size() == 3);
    p = openAnswer(g_tx[2], "2NCE0002");
    CHECK(p[8] & DL_FLAG_GRANT);                       // free again: the waiting camera gets it
    CHECK_EQ(g_published.size(), 5u);
}

/* ---- siren polls and temperature ---------------------------------------------------------------- */

TEST(rx_dispatch_answers_a_siren_poll_and_cancels_its_wake_burst) {
    boot();
    handleRadioFrame(frame(packet(SIR, 0x700, DOWNLINK_POLL_MARKER, SIREN_STATE_FAST_WAKE)));
    REQUIRE(g_tx.size() == 1);
    const std::vector<uint8_t> p = openAnswer(g_tx[0], SIR);
    CHECK_EQ(answerCounter(p), 0x700u);
    CHECK(p[10] & DL_SFLAG_FAST_WAKE_VALID);
    REQUIRE(g_cancelled.size() == 1);
    CHECK_STR(g_cancelled[0].c_str(), SIR);
    REQUIRE(g_published.size() == 1);
    CHECK_EQ(g_published[0].fastWakeState, 2);         // the siren reported fast wake on

    // a temperature packet (0.5 C steps from -40 C), then a packet that carries none keeps it
    handleRadioFrame(frame(packet(SIR, 0x701, 0xB6, 130)));
    REQUIRE(g_published.size() == 2);
    CHECK(g_published[1].hasTemp);
    CHECK(g_published[1].tempC > 24.9f && g_published[1].tempC < 25.1f);
    CHECK_EQ(g_published[1].fastWakeState, 2);         // carried over from the last poll
    handleRadioFrame(frame(packet(SIR, 0x702, 0xB6, 0xFF)));   // 0xFF = no reading
    REQUIRE(g_published.size() == 3);
    CHECK(g_published[2].hasTemp);
    CHECK(g_published[2].tempC > 24.9f && g_published[2].tempC < 25.1f);
    CHECK_EQ(g_tx.size(), 1u);                         // only the poll was answered
}

/* ---- CAL mode: module #2 frames are measured, never decrypted ----------------------------------- */

TEST(rx_dispatch_pairs_cal_frames_with_module_one_in_either_order) {
    boot();
    const uint32_t authOk = g_gatewayDiag.authOk;
    // module #2 first (CAL frame), module #1 30 ms later
    handleRadioFrame(frame(packet(DOOR, 0x800, 0x00, 0x00), 1, RADIO_FLAG_CAL, g_nowUs - 50000, -6));
    CHECK_EQ(g_gatewayDiag.authOk, authOk);            // a CAL frame never reaches the crypto layer
    CHECK(g_published.empty());
    PchCalStats s;
    pchCalGetStats(&s);
    CHECK_EQ(s.count, 0u);
    handleRadioFrame(frame(packet(DOOR, 0x800, 0x00, 0x00), 0, 0, g_nowUs - 20000, 2));
    pchCalGetStats(&s);
    CHECK_EQ(s.count, 1u);
    CHECK_EQ(s.lastFreqEst1, 2);
    CHECK_EQ(s.lastFreqEst2, -6);
    CHECK_EQ(s.suggestedOffset, -6);                   // offset 0 plus the module #2 average
    CHECK_EQ(g_published.size(), 1u);                  // the module #1 frame is a normal packet

    // module #1 first, CAL frame after
    handleRadioFrame(frame(packet(DOOR, 0x801, 0x00, 0x00), 0, 0, g_nowUs - 20000, 1));
    handleRadioFrame(frame(packet(DOOR, 0x801, 0x00, 0x00), 1, RADIO_FLAG_CAL, g_nowUs - 10000, -4));
    pchCalGetStats(&s);
    CHECK_EQ(s.count, 2u);
    CHECK_EQ(s.lastFreqEst2, -4);
    CHECK_EQ(s.suggestedOffset, -5);                   // (-6 + -4) / 2

    // too far apart in time (> 50 ms) or another ID: no pair
    handleRadioFrame(frame(packet(DOOR, 0x802, 0x00, 0x00), 0, 0, g_nowUs - 200000, 1));
    handleRadioFrame(frame(packet(DOOR, 0x802, 0x00, 0x00), 1, RADIO_FLAG_CAL, g_nowUs - 10000, -4));
    handleRadioFrame(frame(packet("2JHL0002", 0x10, 0x00, 0x00), 0, 0, g_nowUs - 9000, 1));
    pchCalGetStats(&s);
    CHECK_EQ(s.count, 2u);
    // a CAL frame with a bad CRC is not even kept as a candidate (a third ID: the unpaired
    // DOOR CAL frame above is still a candidate)
    handleRadioFrame(frame(packet("2JHL0003", 0x10, 0x00, 0x00), 1, RADIO_FLAG_CAL, g_nowUs - 5000, -4, false));
    handleRadioFrame(frame(packet("2JHL0003", 0x10, 0x00, 0x00), 0, 0, g_nowUs - 4000, 1));
    pchCalGetStats(&s);
    CHECK_EQ(s.count, 2u);
}

/* ---- smoke polls and gateway-autonomous cross-room alarm -------------------------------------- */

TEST(rx_dispatch_answers_smoke_poll_and_cancels_wake) {
    boot();
    const char* const SMK = "5MKE0001";
    downlinkSetSmokeFastWake(SMK, true);
    REQUIRE(downlinkRequestSmokePlay(SMK, 2, 4, 2));

    // Late poll is skipped without consuming the queued command
    const uint32_t late = g_nowUs - (POLL_ANSWER_MAX_AGE_MS + 1) * 1000UL;
    handleRadioFrame(frame(packet(SMK, 0x100, SMOKE_TYPE_POLL, SMOKE_STATUS_FAST_WAKE), 0, 0, late));
    CHECK(g_tx.empty());
    CHECK_EQ(g_radioLoopDiag.pollLate, 1u);
    CHECK(downlinkHasPendingSmokePlay(SMK));

    // On-time poll gets the PLAY answer before telemetry publish, and cancels WOR wake
    g_log.clear();
    handleRadioFrame(frame(packet(SMK, 0x101, SMOKE_TYPE_POLL,
                                  SMOKE_STATUS_FAST_WAKE | SMOKE_STATUS_PLAYING)));
    REQUIRE(g_tx.size() == 1);
    CHECK(indexOf("tx") >= 0 && indexOf("tx") < indexOf("publish"));
    REQUIRE(g_cancelled.size() == 1);
    CHECK_STR(g_cancelled[0].c_str(), SMK);
    const std::vector<uint8_t> p = openAnswer(g_tx[0], SMK);
    CHECK_EQ(p[0], 'D');
    CHECK_EQ(p[1], 'L');
    CHECK_EQ(answerCounter(p), 0x101u);
    CHECK_EQ(p[7], DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(p[8], 2);
    CHECK_EQ(p[9], 4);
    CHECK_EQ(p[10], DL_SFLAG_FAST_WAKE_VALID | DL_SFLAG_FAST_WAKE_ON);
    CHECK_EQ(p[11], 2);
    CHECK_EQ(p[14], 'V');
    CHECK_EQ(p[15], 'S');
    CHECK_EQ(g_published.back().fastWakeState, 2);
    CHECK_EQ(g_published.back().smokeStatus, SMOKE_STATUS_FAST_WAKE | SMOKE_STATUS_PLAYING);

    // Poll with ACK clears the command (answer carries cmd == 0) and ACK bit is masked from cache
    handleRadioFrame(frame(packet(SMK, 0x102, SMOKE_TYPE_POLL,
                                  SMOKE_STATUS_FAST_WAKE | SMOKE_STATUS_ACK)));
    REQUIRE(g_tx.size() == 2);
    const std::vector<uint8_t> p2 = openAnswer(g_tx[1], SMK);
    CHECK_EQ(p2[7], 0);
    CHECK(!downlinkHasPendingSmokePlay(SMK));
    CHECK(!(g_published.back().smokeStatus & SMOKE_STATUS_ACK));
}

TEST(rx_dispatch_cross_room_alarm_episode_and_mute) {
    boot();
    const char* const S1 = "5MKE0001";
    const char* const S2 = "5MKE0002";
    const char* const S3 = "5MKE0003";
    downlinkSetSmokeFastWake(S2, true);
    downlinkSetSmokeFastWake(S3, false);

    // Register 3 smoke detectors (no alarm)
    handleRadioFrame(frame(packet(S1, 0x10, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT)));
    handleRadioFrame(frame(packet(S2, 0x10, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT | SMOKE_STATUS_FAST_WAKE)));
    handleRadioFrame(frame(packet(S3, 0x10, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT)));
    CHECK(g_wakes.empty());

    // S1 enters smoke alarm -> S2 & S3 get play(2,4,2); only S2 (fast_wake) gets WOR wake
    handleRadioFrame(frame(packet(S1, 0x11, SMOKE_TYPE_STATUS, 0x00, 0x01 /* alarm */)));
    CHECK(!downlinkHasPendingSmokePlay(S1));
    CHECK(downlinkHasPendingSmokePlay(S2));
    CHECK(downlinkHasPendingSmokePlay(S3));
    REQUIRE(g_wakes.size() == 1);
    CHECK_STR(g_wakes[0].c_str(), S2);

    // Before 20 s: no refresh
    hostAdvanceMillis(CROSS_ROOM_REFRESH_MS - 1);
    g_nowUs = radioNowUs();
    smokeCrossRoomCheck((uint32_t)millis());
    CHECK_EQ(g_wakes.size(), 1u);

    // At 20 s while S2 is still un-ACKed: do not overwrite / re-wake
    hostAdvanceMillis(1);
    g_nowUs = radioNowUs();
    smokeCrossRoomCheck((uint32_t)millis());
    CHECK_EQ(g_wakes.size(), 1u);

    // S2 receives PLAY and ACKs it; S3 is manually muted
    handleRadioFrame(frame(packet(S2, 0x11, SMOKE_TYPE_POLL, SMOKE_STATUS_FAST_WAKE)));
    handleRadioFrame(frame(packet(S2, 0x12, SMOKE_TYPE_POLL, SMOKE_STATUS_FAST_WAKE | SMOKE_STATUS_ACK)));
    CHECK(!downlinkHasPendingSmokePlay(S2));
    handleRadioFrame(frame(packet(S3, 0x11, SMOKE_TYPE_POLL, 0)));
    handleRadioFrame(frame(packet(S3, 0x12, SMOKE_TYPE_POLL, SMOKE_STATUS_ACK)));
    smokeCrossRoomMute(S3);

    // At next 20 s refresh: S2 gets refreshed PLAY + wake; muted S3 is skipped
    hostAdvanceMillis(CROSS_ROOM_REFRESH_MS);
    g_nowUs = radioNowUs();
    g_wakes.clear();
    smokeCrossRoomCheck((uint32_t)millis());
    CHECK(downlinkHasPendingSmokePlay(S2));
    CHECK(!downlinkHasPendingSmokePlay(S3));
    REQUIRE(g_wakes.size() == 1);
    CHECK_STR(g_wakes[0].c_str(), S2);

    // S1 clears alarm -> S2 and S3 both receive STOP, and S2 gets WOR wake
    g_wakes.clear();
    g_tx.clear();
    handleRadioFrame(frame(packet(S1, 0x12, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT, 0x00)));
    REQUIRE(g_wakes.size() == 1);
    CHECK_STR(g_wakes[0].c_str(), S2);
    uint16_t first = 0;
    uint32_t map = 0;
    CHECK_EQ(downlinkCommandForPoll(S2, 0, &first, &map), DOWNLINK_CMD_SMOKE_STOP);
    CHECK_EQ(downlinkCommandForPoll(S3, 0, &first, &map), DOWNLINK_CMD_SMOKE_STOP);

    // Mute was cleared when episode ended -> new episode targets S3 again
    handleRadioFrame(frame(packet(S1, 0x13, SMOKE_TYPE_STATUS, 0x00, 0x01 /* alarm */)));
    CHECK(downlinkHasPendingSmokePlay(S3));
}

TEST(rx_dispatch_cross_room_hush_mutes_and_cancels_play) {
    boot();
    const char* const S1 = "5MKE0001";
    const char* const S2 = "5MKE0002";
    downlinkSetSmokeFastWake(S2, true);

    handleRadioFrame(frame(packet(S1, 0x10, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT)));
    handleRadioFrame(frame(packet(S2, 0x10, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT | SMOKE_STATUS_FAST_WAKE)));

    // S1 alarms -> S2 gets queued PLAY
    handleRadioFrame(frame(packet(S1, 0x11, SMOKE_TYPE_STATUS, 0x00, 0x01 /* alarm */)));
    REQUIRE(downlinkHasPendingSmokePlay(S2));

    // User presses physical hush button on S2 -> S2 polls with TEST | HUSHED
    g_tx.clear();
    g_wakes.clear();
    handleRadioFrame(frame(packet(S2, 0x11, SMOKE_TYPE_POLL,
                                  SMOKE_STATUS_TEST | SMOKE_STATUS_HUSHED | SMOKE_STATUS_FAST_WAKE)));
    REQUIRE(g_tx.size() == 1);
    const std::vector<uint8_t> ans = openAnswer(g_tx[0], S2);
    CHECK(ans[7] != DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(ans[7], DOWNLINK_CMD_SMOKE_STOP);
    CHECK(!downlinkHasPendingSmokePlay(S2));

    // S2 ACKs STOP
    handleRadioFrame(frame(packet(S2, 0x12, SMOKE_TYPE_POLL,
                                  SMOKE_STATUS_HUSHED | SMOKE_STATUS_FAST_WAKE | SMOKE_STATUS_ACK)));

    // Subsequent 20 s cross-room refreshes must NOT re-target hushed S2
    hostAdvanceMillis(CROSS_ROOM_REFRESH_MS);
    g_nowUs = radioNowUs();
    g_wakes.clear();
    smokeCrossRoomCheck((uint32_t)millis());
    CHECK(!downlinkHasPendingSmokePlay(S2));
    CHECK(g_wakes.empty());

    // Clearing the episode clears the mute so a later episode targets S2 again
    handleRadioFrame(frame(packet(S1, 0x12, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT, 0x00)));
    handleRadioFrame(frame(packet(S1, 0x13, SMOKE_TYPE_STATUS, 0x00, 0x01 /* alarm */)));
    CHECK(downlinkHasPendingSmokePlay(S2));
}

TEST(rx_dispatch_smoke_tamper_and_humidity_flow) {
    boot();
    const char* const SMK = "5MKE0010";
    const char* const SMK_EARLY = "5MKE0011";

    // Encrypted 0x5F before first 0x5C classifies as smoke, emits humidityPct, sends no DL
    handleRadioFrame(frame(packet(SMK_EARLY, 0x100, SMOKE_TYPE_HUMIDITY, 59)));
    REQUIRE(g_published.size() == 1);
    CHECK(g_published.back().isSmoke);
    CHECK(g_published.back().hasHumidity);
    CHECK_EQ(g_published.back().humidityPct, 59);
    CHECK(g_tx.empty());

    // Encrypted 0x5D and 0x5C with flags = 0x24 (CTR32 | TAMPER) set isSmoke && isButton
    handleRadioFrame(frame(packet(SMK, 0x100, SMOKE_TYPE_STATUS, 0x00, 0x04 /* tamper */)));
    REQUIRE(g_published.size() == 2);
    CHECK(g_published.back().isSmoke);
    CHECK(g_published.back().isButton);
    CHECK(g_tx.empty());

    g_tx.clear();
    handleRadioFrame(frame(packet(SMK, 0x101, SMOKE_TYPE_POLL,
                                  SMOKE_STATUS_HEARTBEAT | SMOKE_STATUS_TEST | SMOKE_STATUS_ACK,
                                  0x04 /* tamper */)));
    REQUIRE(g_published.size() == 3);
    CHECK(g_published.back().isSmoke);
    CHECK(g_published.back().isButton);
    CHECK_EQ(g_published.back().smokeStatus, SMOKE_STATUS_HEARTBEAT | SMOKE_STATUS_TEST);
    CHECK_EQ(g_tx.size(), 1u);

    // Encrypted 0x5F after 0x5C preserves smokeStatus (masks TEST/ACK), emits humidityPct, sends no DL
    g_tx.clear();
    handleRadioFrame(frame(packet(SMK, 0x102, SMOKE_TYPE_HUMIDITY, 48, 0x04 /* tamper */)));
    REQUIRE(g_published.size() == 4);
    CHECK(g_published.back().isSmoke);
    CHECK(g_published.back().isButton);
    CHECK_EQ(g_published.back().smokeStatus, SMOKE_STATUS_HEARTBEAT);
    CHECK(g_published.back().hasHumidity);
    CHECK_EQ(g_published.back().humidityPct, 48);
    CHECK(g_tx.empty());

    // Subsequent 0x5C preserves humidityPct and clears tamper when flags = 0x20
    handleRadioFrame(frame(packet(SMK, 0x103, SMOKE_TYPE_POLL, SMOKE_STATUS_HEARTBEAT, 0x00)));
    REQUIRE(g_published.size() == 5);
    CHECK(g_published.back().isSmoke);
    CHECK(!g_published.back().isButton);
    CHECK(g_published.back().hasHumidity);
    CHECK_EQ(g_published.back().humidityPct, 48);
    CHECK_EQ(g_tx.size(), 1u);
}

TEST(rx_dispatch_smoke_climate_temp_flow) {
    boot();
    const char* const SMK = "5MKE0012";
    const char* const SMK_EARLY = "5MKE0013";

    // Early 0x5E before first 0x5C classifies as smoke, sets tempC, sends no DL
    handleRadioFrame(frame(packet(SMK_EARLY, 0x100, SMOKE_TYPE_CLIMATE, 125)));
    REQUIRE(g_published.size() == 1);
    CHECK(g_published.back().isSmoke);
    CHECK(g_published.back().hasTemp);
    CHECK(g_published.back().tempC > 22.49f && g_published.back().tempC < 22.51f);
    CHECK(g_tx.empty());

    // 0x5C -> 0x5F -> 0x5E (125 -> 22.5 C, 0 -> -40.0 C, 0xFF keeps -40.0 C)
    handleRadioFrame(frame(packet(SMK, 0x100, SMOKE_TYPE_POLL, SMOKE_STATUS_HEARTBEAT | SMOKE_STATUS_FAST_WAKE)));
    REQUIRE(g_published.size() == 2);
    CHECK_EQ(g_tx.size(), 1u);

    g_tx.clear();
    handleRadioFrame(frame(packet(SMK, 0x101, SMOKE_TYPE_HUMIDITY, 48)));
    REQUIRE(g_published.size() == 3);
    CHECK(g_tx.empty());

    handleRadioFrame(frame(packet(SMK, 0x102, SMOKE_TYPE_CLIMATE, 125)));
    REQUIRE(g_published.size() == 4);
    CHECK(g_published.back().isSmoke);
    CHECK(g_published.back().hasTemp);
    CHECK(g_published.back().tempC > 22.49f && g_published.back().tempC < 22.51f);
    CHECK(g_published.back().hasHumidity);
    CHECK_EQ(g_published.back().humidityPct, 48);
    CHECK(g_tx.empty());

    handleRadioFrame(frame(packet(SMK, 0x103, SMOKE_TYPE_CLIMATE, 0)));
    REQUIRE(g_published.size() == 5);
    CHECK(g_published.back().hasTemp);
    CHECK(g_published.back().tempC > -40.01f && g_published.back().tempC < -39.99f);
    CHECK(g_tx.empty());

    handleRadioFrame(frame(packet(SMK, 0x104, SMOKE_TYPE_CLIMATE, 0xFF)));
    REQUIRE(g_published.size() == 6);
    CHECK(g_published.back().hasTemp);
    CHECK(g_published.back().tempC > -40.01f && g_published.back().tempC < -39.99f);
    CHECK(g_tx.empty());
}

TEST(rx_dispatch_smoke_language_per_detector_and_cross_room) {
    boot();
    const char* const S1 = "5MKE0020";   // alarm source
    const char* const S2 = "5MKE0021";   // lang 0 (English)
    const char* const S3 = "5MKE0022";   // lang 7 (German)
    const char* const S4 = "5MKE0023";   // unconfigured -> default 1 (Swedish)

    downlinkSetSmokeLanguage(S2, 0);
    downlinkSetSmokeLanguage(S3, 7);

    // Register detectors
    handleRadioFrame(frame(packet(S1, 0x10, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT)));
    handleRadioFrame(frame(packet(S2, 0x10, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT)));
    handleRadioFrame(frame(packet(S3, 0x10, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT)));
    handleRadioFrame(frame(packet(S4, 0x10, SMOKE_TYPE_STATUS, SMOKE_STATUS_HEARTBEAT)));

    // Direct play request with explicit override encodes plain[12] = 0x80 | 14
    REQUIRE(downlinkRequestSmokePlay(S2, 11, 1, 2, 14));
    g_tx.clear();
    handleRadioFrame(frame(packet(S2, 0x11, SMOKE_TYPE_POLL, 0)));
    REQUIRE(g_tx.size() == 1);
    std::vector<uint8_t> ansOverride = openAnswer(g_tx[0], S2);
    CHECK_EQ(ansOverride[7], DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(ansOverride[12], DL_SMOKE_LANG_VALID | 14);
    handleRadioFrame(frame(packet(S2, 0x12, SMOKE_TYPE_POLL, SMOKE_STATUS_ACK)));

    // S1 enters smoke alarm -> cross-room targets S2 (0), S3 (7), S4 (1)
    handleRadioFrame(frame(packet(S1, 0x11, SMOKE_TYPE_STATUS, 0x00, 0x01 /* alarm */)));
    REQUIRE(downlinkHasPendingSmokePlay(S2));
    REQUIRE(downlinkHasPendingSmokePlay(S3));
    REQUIRE(downlinkHasPendingSmokePlay(S4));

    g_tx.clear();
    handleRadioFrame(frame(packet(S2, 0x13, SMOKE_TYPE_POLL, 0)));
    handleRadioFrame(frame(packet(S3, 0x11, SMOKE_TYPE_POLL, 0)));
    handleRadioFrame(frame(packet(S4, 0x11, SMOKE_TYPE_POLL, 0)));
    REQUIRE(g_tx.size() == 3);

    CHECK_EQ(openAnswer(g_tx[0], S2)[12], DL_SMOKE_LANG_VALID | 0);
    CHECK_EQ(openAnswer(g_tx[1], S3)[12], DL_SMOKE_LANG_VALID | 7);
    CHECK_EQ(openAnswer(g_tx[2], S4)[12], DL_SMOKE_LANG_VALID | 1);
}

TEST(rx_dispatch_answers_svk_poll_with_armed_state) {
    boot();
    const char* const SVK = "2F48ZCN4";
    downlinkSetArmed(true);
    g_tx.clear();
    handleRadioFrame(frame(packet(SVK, 0x200, SVK_TYPE_POLL, 0x01)));
    REQUIRE(g_published.size() == 1);
    CHECK(g_published.back().isSvk);
    REQUIRE(g_tx.size() == 1);
    std::vector<uint8_t> ans = openAnswer(g_tx[0], SVK);
    CHECK_EQ(ans[0], 'D');
    CHECK_EQ(ans[1], 'L');
    CHECK_EQ(ans[4], 0x02);
    CHECK_EQ(ans[5], 0x00);
    CHECK_EQ(ans[6], 1);   // armed
    CHECK_EQ(ans[14], 'V');
    CHECK_EQ(ans[15], 'S');

    // SVK_TYPE_STATUS (0x55) is marked isSvk and does not trigger a poll answer
    g_tx.clear();
    handleRadioFrame(frame(packet(SVK, 0x201, SVK_TYPE_STATUS, 0x20)));
    REQUIRE(g_published.size() == 2);
    CHECK(g_published.back().isSvk);
    CHECK(g_tx.empty());
}
