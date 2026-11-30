/**
 * @file test_radio_task.cpp
 * @brief Host tests of radio_task.cpp: the receive path from the CC1101 FIFO to the RX queue
 *        (frame assembly across polls, the 60-byte frame with its RSSI/LQI status bytes, partial
 *        and overflow drops, bounded reads), RSSI decoding and the self-heal, the poll answer
 *        transmit path (deadline, module 0 only), the Wake-on-Radio burst state machine, the
 *        command API and the queue accounting.
 *
 *        radio_task.cpp is compiled into this file (it is unchanged), so its static functions can
 *        be called. It runs against stubs/host_radio.cpp: two simulated CC1101 chips behind the SPI
 *        stub, the fake millis() clock and an in-memory FreeRTOS. No task runs by itself: tests call
 *        radioServiceFifo(), radioDoCommand() or the task body radioTaskMain() (left after n passes).
 *
 *        Where the frame goes after the queue (CRC, crypto, replay) is main.cpp, not built here.
 */

// test_mqtt.cpp has its own radioRequestWake() stand-in in the same binary: give the real one another name
#define radioRequestWake rt_radioRequestWake

#include "test.h"
#include "host_radio.h"
#include "radio_task.cpp"
#include <functional>
#include <string>
#include <vector>

namespace {

HostCc& cc0() { return hostCc(0); }
HostCc& cc1() { return hostCc(1); }

void clearLogs(HostCc& c) {
    c.strobes.clear();
    c.writes.clear();
    c.txSent.clear();
    c.transfers = 0;
}

void resetStatus(RadioStatus& s) {
    s.online = false;
    s.version = 0;
    s.partnum = 0;
    s.marcState = 0x01;
    s.rssiDbm = -100;
    s.sampledMs = 0;
    s.txCount = 0;
    s.txWakeCount = 0;
}

/** Everything radio_task.cpp keeps in RAM back to boot state (the chips are reset separately). */
void resetRadioState() {
    hostRadioReset();
    hostFreertosReset();
    s_task = nullptr;
    s_rxQ = nullptr;
    s_cmdQ = nullptr;
    s_done = nullptr;
    s_resetReq = false;
    s_calMode = false;
    s_doneSeq = 0;
    s_nextSeq = 0;
    s_pendingDrops = 0;
    s_lastHwmMs = 0;
    s_txActive = false;
    s_hasLastTx = false;
    s_txBeginUs = 0;
    s_lastTxEndUs = 0;
    memset(s_wakeTargets, 0, sizeof(s_wakeTargets));
    memset(&s_wake, 0, sizeof(s_wake));
    initModState();
    diagClear();
    memset(&g_radioLoopDiag, 0, sizeof(g_radioLoopDiag));
    g_radioDiag.stackFreeMin = 0;
    g_radioDiag2.stackFreeMin = 0;
    resetStatus(g_radioStatus);
    resetStatus(g_radioStatus2);
}

/** A booted gateway: radioInit() and radioTaskStart() done (the task body does not run). */
void startRadio(bool present0 = true, bool present1 = true, int8_t off1 = 0, int8_t off2 = 0) {
    resetRadioState();
    ConfigManager::begin();                 // the flash is empty: default settings
    ConfigManager::setFreqOffset(off1);
    ConfigManager::setFreqOffset2(off2);
    cc0().present = present0;
    cc1().present = present1;
    uint8_t v = 0, v2 = 0;
    bool on2 = false;
    const bool on1 = radioInit(&v, &v2, &on2);
    radioTaskStart(on1, on2);
}

/** 60 bytes as the radio delivers them: 58 over the air, then the RSSI and the LQI status byte. */
std::vector<uint8_t> frameBytes(uint8_t seed, uint8_t rssiRaw = 0xC8, uint8_t lqiRaw = 0x9A) {
    std::vector<uint8_t> v(RX_FRAME_LEN);
    for (int i = 0; i < RX_PKT_LEN; i++) v[i] = (uint8_t)(seed + i * 3);
    v[RX_PKT_LEN] = rssiRaw;
    v[RX_PKT_LEN + 1] = lqiRaw;
    return v;
}

std::vector<uint8_t> slice(const std::vector<uint8_t>& v, size_t from, size_t to) {
    return std::vector<uint8_t>(v.begin() + from, v.begin() + to);
}

void service(int module) { radioServiceFifo(s_mod[module], nullptr, nullptr); }

std::vector<RadioFrame> drain() {
    std::vector<RadioFrame> v;
    RadioFrame f;
    while (radioReceive(&f, 0)) v.push_back(f);
    return v;
}

/** Take the next queued command (what the task would do) and run it. */
bool runCmd() {
    RadioCmd c;
    if (xQueueReceive(s_cmdQ, &c, 0) != pdTRUE) return false;
    radioDoCommand(c);
    return true;
}

/** Queue a poll answer for a poll frame that started at startUs, and let the task send it. */
void sendTx(uint32_t startUs) {
    uint8_t pkt[VERISURE_PACKET_LEN];
    for (int i = 0; i < VERISURE_PACKET_LEN; i++) pkt[i] = (uint8_t)(0xA0 + i);
    REQUIRE(radioRequestTx(pkt, startUs));
    REQUIRE(runCmd());
}

/** The task body, left after the given number of passes; each(n) runs at the end of pass n. */
void runTask(int passes, const std::function<void(int)>& each = nullptr) {
    int n = 0;
    g_hostNotifyHook = [&]() {
        if (each) each(n);
        if (++n >= passes) throw HostTaskStop();
    };
    try {
        radioTaskMain(nullptr);
    } catch (const HostTaskStop&) {
    }
    g_hostNotifyHook = nullptr;
}

const char* const SIREN = "2S5F0001";

}  // namespace

/* ---- chip setup ------------------------------------------------------------------------------ */

TEST(radio_init_programs_both_modules) {
    startRadio(true, true, -3, 5);
    // sync word, fixed packet length of 58 + 2 status bytes appended, no hardware CRC
    for (HostCc* c : {&cc0(), &cc1()}) {
        CHECK_EQ(c->cfg[CC1101_SYNC1], 0xD3);
        CHECK_EQ(c->cfg[CC1101_SYNC0], 0x91);
        CHECK_EQ(c->cfg[CC1101_PKTLEN], RX_PKT_LEN);
        CHECK_EQ(c->cfg[CC1101_PKTCTRL1], 0x04);
        CHECK_EQ(c->cfg[CC1101_PKTCTRL0], 0x00);
        CHECK_EQ(c->cfg[CC1101_IOCFG1], 0x2E);       // SO tri-stated while CSn is high (shared bus)
        CHECK_EQ(c->cfg[CC1101_FREQ2], 0x21);
        CHECK_EQ(c->marc(), 0x0D);                    // receiving
    }
    // module 0: 868.950 MHz, +10 dBm; module 1: picture channel 869.525 MHz, receive only (PATABLE 0)
    CHECK_EQ(cc0().cfg[CC1101_FREQ1], 0x6B);
    CHECK_EQ(cc0().cfg[CC1101_FREQ0], 0xD1);
    CHECK_EQ(cc0().patable, 0xC0);
    CHECK_EQ(cc1().cfg[CC1101_FREQ1], 0x71);
    CHECK_EQ(cc1().cfg[CC1101_FREQ0], 0x7A);
    CHECK_EQ(cc1().patable, 0x00);
    // each module gets its own crystal offset (signed steps, written as two's complement)
    CHECK_EQ(cc0().cfg[CC1101_FSCTRL0], 0xFD);
    CHECK_EQ(cc1().cfg[CC1101_FSCTRL0], 0x05);
    CHECK(g_radioStatus.online);
    CHECK(g_radioStatus2.online);
    CHECK_EQ(g_radioStatus.version, 0x14);
    CHECK(!hostCsOverlapSeen());                      // never both chip selects low
}

TEST(radio_init_reports_missing_and_unknown_chips) {
    resetRadioState();
    ConfigManager::begin();
    cc0().present = false;                            // no answer on SO
    cc1().version() = 0x03;                           // a chip that is not a CC1101
    uint8_t v = 0xEE, v2 = 0xEE;
    bool on2 = true;
    CHECK(!radioInit(&v, &v2, &on2));
    CHECK_EQ(v, 0);
    CHECK_EQ(v2, 0x03);
    CHECK(!on2);
    CHECK_EQ(cc1().writes.size(), 0);                 // an unknown chip is not configured
    // the two VERSION values of the CC1101 are accepted
    resetRadioState();
    cc0().version() = 0x04;
    cc1().version() = 0x14;
    CHECK(radioInit(&v, &v2, &on2));
    CHECK_EQ(v, 0x04);
    CHECK(on2);
}

/* ---- receive path: FIFO to queue ------------------------------------------------------------- */

TEST(radio_rx_complete_frame_is_queued_unchanged) {
    startRadio();
    const std::vector<uint8_t> f = frameBytes(0x10, 0xC8, 0x9A);
    cc0().freqest() = (uint8_t)(int8_t)-5;
    cc0().feed(f);
    service(0);
    const std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 1);
    const RadioFrame& it = items[0];
    CHECK_EQ(it.kind, RADIO_ITEM_FRAME);
    CHECK_EQ(it.len, RX_FRAME_LEN);                   // 58 packet bytes + RSSI + LQI
    CHECK(memcmp(it.data, f.data(), RX_FRAME_LEN) == 0);
    CHECK_EQ(it.data[RX_PKT_LEN], 0xC8);              // the status bytes are kept raw for main.cpp
    CHECK_EQ(it.data[RX_PKT_LEN + 1], 0x9A);
    CHECK_EQ(it.module, 0);
    CHECK_EQ(it.channel, RADIO_CH_MAIN);
    CHECK_EQ(it.flags, 0);
    CHECK_EQ(it.freqEst, -5);
    CHECK_EQ(it.dropsBefore, 0);
    CHECK_EQ((uint32_t)(it.doneUs - it.startUs), (uint32_t)RX_FRAME_LEN * 208U);   // start = 60 bytes of air time ago
    CHECK_EQ(g_radioDiag.frames, 1);
    CHECK(cc0().rx.empty());
    CHECK_EQ(s_mod[0].frameLen, 0);
}

TEST(radio_rx_frame_is_assembled_across_polls_leaving_the_last_byte) {
    startRadio();
    const std::vector<uint8_t> f = frameBytes(0x40);
    cc0().feed(slice(f, 0, 30));
    service(0);
    CHECK_EQ(s_mod[0].frameLen, 29);                  // the last byte stays in the FIFO (errata)
    CHECK_EQ(cc0().rx.size(), 1);
    CHECK(drain().empty());
    hostAdvanceMillis(2);
    cc0().feed(slice(f, 30, RX_FRAME_LEN));
    service(0);
    const std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 1);
    CHECK(memcmp(items[0].data, f.data(), RX_FRAME_LEN) == 0);
    CHECK_EQ((uint32_t)(items[0].doneUs - items[0].startUs), 30U * 208U + 2000U);   // from the first bytes
    CHECK(cc0().rx.empty());
}

TEST(radio_rx_never_reads_more_than_one_frame_per_poll) {
    startRadio();
    std::vector<uint8_t> big(100);
    for (size_t i = 0; i < big.size(); i++) big[i] = (uint8_t)i;
    cc0().feed(big);                                  // more than a frame (and than the real FIFO holds)
    service(0);
    std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 1);
    CHECK(memcmp(items[0].data, big.data(), RX_FRAME_LEN) == 0);
    CHECK_EQ(cc0().rx.size(), 40);                    // the rest waits for the next poll
    service(0);                                       // 40 bytes: 39 taken, one stays
    CHECK(drain().empty());
    CHECK_EQ(s_mod[0].frameLen, 39);
    CHECK_EQ(s_mod[0].frame[0], 60);                  // the next frame starts where the first one ended
    CHECK_EQ(cc0().rx.size(), 1);
}

TEST(radio_rx_stalled_partial_frame_is_dropped_and_reported) {
    startRadio();
    clearLogs(cc0());
    const std::vector<uint8_t> f = frameBytes(0x70);
    cc0().feed(slice(f, 0, 20));
    service(0);                                       // 19 taken
    CHECK_EQ(s_mod[0].frameLen, 19);
    hostAdvanceMillis(RADIO_PARTIAL_TIMEOUT_MS);      // exactly the limit: still waiting
    service(0);
    CHECK(drain().empty());
    CHECK_EQ(g_radioDiag.partialDrops, 0);
    hostAdvanceMillis(1);
    service(0);
    const std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 1);
    CHECK_EQ(items[0].kind, RADIO_ITEM_PARTIAL);
    CHECK_EQ(items[0].len, 20);                       // bytes lost: read so far + still in the FIFO
    CHECK(memcmp(items[0].data, f.data(), 19) == 0);  // the ID and the rest read so far are reported
    CHECK_EQ(g_radioDiag.partialDrops, 1);
    CHECK_EQ(s_mod[0].frameLen, 0);                   // assembler restarts
    CHECK_EQ(cc0().strobeCount(0x3A), 1);             // SFRX: FIFO flushed
    CHECK_EQ(cc0().strobeCount(0x34), 1);             // SRX: receiving again
    CHECK(cc0().rx.empty());
}

TEST(radio_rx_fifo_overflow_is_reported_and_flushed) {
    startRadio();
    clearLogs(cc0());
    cc0().feed(std::vector<uint8_t>(10, 0xAA));
    cc0().rxOverflow = true;
    service(0);
    const std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 1);                       // no frame is made of overflowed data
    CHECK_EQ(items[0].kind, RADIO_ITEM_OVERFLOW);
    CHECK_EQ(items[0].len, 10);
    CHECK_EQ(g_radioDiag.fifoOverflows, 1);
    CHECK_EQ(cc0().strobeCount(0x3A), 1);
    CHECK_EQ(cc0().strobeCount(0x34), 1);
    CHECK(!cc0().rxOverflow);
    CHECK_EQ(s_mod[0].frameLen, 0);
}

TEST(radio_rx_module_1_is_the_picture_channel_or_the_calibration_channel) {
    startRadio();
    cc1().feed(frameBytes(1));
    service(1);
    std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 1);
    CHECK_EQ(items[0].module, 1);
    CHECK_EQ(items[0].channel, RADIO_CH_PCH);
    CHECK_EQ(items[0].flags, 0);
    // calibration mode: module 1 listens on the main channel and its frames are flagged
    CHECK(!radioIsCalMode());
    CHECK(!radioRequestSetMode(true, 0));             // the task is not running: no completion
    REQUIRE(runCmd());
    CHECK(radioIsCalMode());
    CHECK_EQ(cc1().lastWrite(CC1101_FREQ1), 0x6B);
    CHECK_EQ(cc1().lastWrite(CC1101_FREQ0), 0xD1);
    cc1().feed(frameBytes(2));
    service(1);
    items = drain();
    REQUIRE(items.size() == 1);
    CHECK_EQ(items[0].channel, RADIO_CH_MAIN);
    CHECK_EQ(items[0].flags, RADIO_FLAG_CAL);
    CHECK(!radioRequestSetMode(false, 0));
    REQUIRE(runCmd());
    CHECK(!radioIsCalMode());
    CHECK_EQ(cc1().lastWrite(CC1101_FREQ1), 0x71);
    CHECK_EQ(cc1().lastWrite(CC1101_FREQ0), 0x7A);
}

TEST(radio_rx_service_gap_diagnostics) {
    startRadio();
    service(0);
    hostAdvanceMillis(6);
    service(0);
    CHECK_EQ(g_radioDiag.gapOver5ms, 1);
    CHECK_EQ(g_radioDiag.gapOver10ms, 0);
    hostAdvanceMillis(21);
    service(0);
    CHECK_EQ(g_radioDiag.gapOver5ms, 2);
    CHECK_EQ(g_radioDiag.gapOver10ms, 1);
    CHECK_EQ(g_radioDiag.gapOver20ms, 1);
    CHECK_EQ(g_radioDiag.maxGapUs, 21000);
}

TEST(radio_rx_frame_overlapping_own_transmission_on_module_1_is_flagged) {
    startRadio();
    cc1().feed(frameBytes(9));                        // module 1 hears something while module 0 sends
    sendTx(radioNowUs());
    const std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 1);
    CHECK_EQ(items[0].module, 1);
    CHECK_EQ(items[0].flags & RADIO_FLAG_TX_OVERLAP, RADIO_FLAG_TX_OVERLAP);
}

TEST(radio_tx_overlap_marking_windows) {
    RadioFrame f;
    memset(&f, 0, sizeof(f));
    s_txActive = false;
    s_hasLastTx = false;
    f.module = 0;                                     // module 0 transmits itself: never flagged
    s_txActive = true;
    s_txBeginUs = 1000;
    f.doneUs = 5000;
    markTxOverlap(f);
    CHECK_EQ(f.flags, 0);
    f.module = 1;                                     // module 1, TX under way and the frame ended after it began
    markTxOverlap(f);
    CHECK_EQ(f.flags, RADIO_FLAG_TX_OVERLAP);
    f.flags = 0;
    f.doneUs = 999;                                   // ended before the TX began
    markTxOverlap(f);
    CHECK_EQ(f.flags, 0);
    // TX over: a frame that spans the TX end (and ended within 1 s of it) overlapped
    s_txActive = false;
    s_hasLastTx = true;
    s_txBeginUs = 950000;
    s_lastTxEndUs = 1000000;
    f.startUs = 900000;
    f.doneUs = 1000500;
    markTxOverlap(f);
    CHECK_EQ(f.flags, RADIO_FLAG_TX_OVERLAP);
    f.flags = 0;
    f.startUs = 1000100;                              // began after the TX ended
    markTxOverlap(f);
    CHECK_EQ(f.flags, 0);
    f.startUs = 900000;
    f.doneUs = 1000000 + 1000000;                     // more than 1 s later
    markTxOverlap(f);
    CHECK_EQ(f.flags, 0);
    // all of it across the wrap of the 32-bit microsecond clock
    s_txBeginUs = 0xFFFFF000U;
    s_lastTxEndUs = 0xFFFFFF00U;
    f.startUs = 0xFFFFFE00U;
    f.doneUs = 0x00000100U;
    markTxOverlap(f);
    CHECK_EQ(f.flags, RADIO_FLAG_TX_OVERLAP);
}

/* ---- status, RSSI decoding, self-heal -------------------------------------------------------- */

TEST(radio_status_rssi_is_decoded_to_dbm) {
    startRadio();
    const struct { uint8_t raw; int dbm; } cases[] = {
        {0, -74}, {20, -64}, {127, -11}, {128, -138}, {200, -102}, {255, -74},
    };
    for (const auto& c : cases) {
        cc0().rssi() = c.raw;
        radioSampleStatus(s_mod[0]);
        CHECK_EQ(g_radioStatus.rssiDbm, c.dbm);
    }
    CHECK_EQ(g_radioStatus.marcState, 0x0D);
    CHECK_EQ(g_radioStatus.sampledMs, millis());
    cc1().rssi() = 100;                               // module 1 has its own cached status
    radioSampleStatus(s_mod[1]);
    CHECK_EQ(g_radioStatus2.rssiDbm, -24);
}

TEST(radio_status_sample_of_a_lost_module_changes_nothing) {
    startRadio();
    g_radioStatus.rssiDbm = -50;
    cc0().present = false;
    radioSampleStatus(s_mod[0]);
    CHECK(s_mod[0].stallSuspect);                     // the task loop confirms it with a VERSION read
    CHECK_EQ(g_radioStatus.rssiDbm, -50);
}

TEST(radio_selfheal_restarts_rx_and_rewrites_lost_registers) {
    // IDLE although it should receive: RX restarted
    startRadio();
    clearLogs(cc0());
    cc0().marc() = 0x01;
    radioSampleStatus(s_mod[0]);
    CHECK_EQ(g_radioDiag.rxRestarts, 1);
    CHECK_EQ(g_radioDiag.rxReinits, 0);
    CHECK_EQ(cc0().strobeCount(0x34), 1);
    CHECK_EQ(cc0().marc(), 0x0D);
    // RXFIFO_OVERFLOW (0x11) and TXFIFO_UNDERFLOW (0x16): restarted without a VERSION check
    startRadio();
    cc0().marc() = 0x11;
    cc0().version() = 0x00;
    radioSampleStatus(s_mod[0]);
    CHECK_EQ(g_radioDiag.rxRestarts, 1);
    CHECK(s_mod[0].online);
    cc0().marc() = 0x16;
    radioSampleStatus(s_mod[0]);
    CHECK_EQ(g_radioDiag.rxRestarts, 2);
    // a chip that lost its registers (FREQ2 != 0x21) gets them back
    startRadio();
    clearLogs(cc0());
    cc0().marc() = 0x00;
    cc0().cfg[CC1101_FREQ2] = 0x00;
    radioSampleStatus(s_mod[0]);
    CHECK_EQ(g_radioDiag.rxReinits, 1);
    CHECK_EQ(g_radioDiag.rxRestarts, 0);
    CHECK_EQ(cc0().lastWrite(CC1101_FREQ2), 0x21);
    CHECK_EQ(cc0().lastWrite(CC1101_SYNC1), 0xD3);
    // module 1 on the picture channel: a main-channel FREQ1 counts as lost registers
    startRadio();
    cc1().marc() = 0x01;
    cc1().cfg[CC1101_FREQ1] = 0x6B;
    radioSampleStatus(s_mod[1]);
    CHECK_EQ(g_radioDiag2.rxReinits, 1);
    CHECK_EQ(cc1().cfg[CC1101_FREQ1], 0x71);
}

TEST(radio_selfheal_goes_offline_when_the_chip_does_not_answer_version) {
    startRadio();
    cc0().marc() = 0x01;
    cc0().version() = 0x00;
    radioSampleStatus(s_mod[0]);
    CHECK(!s_mod[0].online);
    CHECK(!g_radioStatus.online);
    const std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 1);
    CHECK_EQ(items[0].kind, RADIO_ITEM_OFFLINE);
    CHECK_EQ(items[0].module, 0);
}

TEST(radio_selfheal_periodic_recalibration_only_when_idle_in_rx) {
    startRadio();
    clearLogs(cc0());
    s_mod[0].lastRecalMs = millis() - (RADIO_RECAL_INTERVAL_MS - 1);
    radioSampleStatus(s_mod[0]);
    CHECK_EQ(cc0().strobes.size(), 0);                // not yet
    s_mod[0].lastRecalMs = millis() - RADIO_RECAL_INTERVAL_MS;
    radioSampleStatus(s_mod[0]);
    CHECK_EQ(cc0().strobeCount(0x34), 1);
    CHECK_EQ(s_mod[0].lastRecalMs, millis());
    CHECK_EQ(g_radioDiag.rxRestarts, 0);              // a planned restart is not a self-heal
    clearLogs(cc0());
    cc0().marc() = 0x13;                              // transmitting: left alone, even when a restart is due
    s_mod[0].lastRecalMs = millis() - RADIO_RECAL_INTERVAL_MS;
    radioSampleStatus(s_mod[0]);
    CHECK_EQ(cc0().strobes.size(), 0);
}

/* ---- transmit (poll answer) ------------------------------------------------------------------ */

TEST(radio_tx_sends_the_24_byte_packet_and_returns_to_rx) {
    startRadio();
    clearLogs(cc0());
    clearLogs(cc1());
    uint8_t pkt[VERISURE_PACKET_LEN];
    for (int i = 0; i < VERISURE_PACKET_LEN; i++) pkt[i] = (uint8_t)(0xA0 + i);
    const uint32_t start = radioNowUs() - 20000;
    CHECK(radioRequestTx(pkt, start));
    RadioCmd c;
    REQUIRE(xQueueReceive(s_cmdQ, &c, 0) == pdTRUE);
    CHECK_EQ(c.type, RADIO_CMD_TX);
    CHECK_EQ(c.module, 0);
    CHECK_EQ(c.frameStartUs, start);
    CHECK(memcmp(c.pkt, pkt, sizeof(pkt)) == 0);
    radioDoCommand(c);
    REQUIRE(cc0().txSent.size() == 1);
    CHECK(cc0().txSent[0] == std::vector<uint8_t>(pkt, pkt + sizeof(pkt)));
    CHECK_EQ(cc0().writeCount(CC1101_PKTLEN, VERISURE_PACKET_LEN), 1);   // fixed length 24 for the TX
    CHECK_EQ(cc0().lastWrite(CC1101_PKTLEN), RX_PKT_LEN);                // back to the receive frame
    CHECK_EQ(cc0().lastWrite(CC1101_PKTCTRL0), 0x00);
    CHECK_EQ(cc0().marc(), 0x0D);
    CHECK_EQ(g_radioDiag.txDone, 1);
    CHECK_EQ(g_radioDiag.txTimeouts, 0);
    CHECK_EQ(g_radioDiag.txLate, 0);
    CHECK_EQ(g_radioDiag.maxTxLatencyUs, 20000);      // poll frame start to STX
    CHECK_EQ(g_radioStatus.txCount, 1);
    CHECK(!s_txActive);
    CHECK(s_hasLastTx);
    CHECK_EQ(cc1().strobeCount(0x35), 0);             // module 1 never transmits
    CHECK(!hostCsOverlapSeen());
}

TEST(radio_tx_older_than_the_deadline_is_dropped) {
    startRadio();
    clearLogs(cc0());
    sendTx(radioNowUs() - RADIO_TX_MAX_AGE_MS * 1000U);          // exactly 105 ms: still sent
    CHECK_EQ(cc0().txSent.size(), 1);
    CHECK_EQ(g_radioDiag.txLate, 0);
    sendTx(radioNowUs() - RADIO_TX_MAX_AGE_MS * 1000U - 1U);     // 1 us more: too late for the camera
    CHECK_EQ(cc0().txSent.size(), 1);
    CHECK_EQ(g_radioDiag.txLate, 1);
    CHECK_EQ(g_radioStatus.txCount, 1);
    // across the wrap of the microsecond clock
    hostSetMillis(4294968);                           // radioNowUs() = 704 after the wrap
    sendTx(0xFFFFFF00U);                              // 960 us old
    CHECK_EQ(cc0().txSent.size(), 2);
    sendTx(radioNowUs() - 106000U);
    CHECK_EQ(cc0().txSent.size(), 2);
    CHECK_EQ(g_radioDiag.txLate, 2);
}

TEST(radio_tx_is_refused_on_module_1_and_on_an_offline_module_0) {
    startRadio();
    clearLogs(cc0());
    clearLogs(cc1());
    RadioCmd c;
    memset(&c, 0, sizeof(c));
    c.type = RADIO_CMD_TX;
    c.module = 1;
    c.frameStartUs = radioNowUs();
    radioDoCommand(c);
    CHECK_EQ(cc0().strobes.size(), 0);
    CHECK_EQ(cc1().strobes.size(), 0);
    s_mod[0].online = false;
    sendTx(radioNowUs());
    CHECK_EQ(cc0().strobes.size(), 0);
    CHECK_EQ(g_radioStatus.txCount, 0);
}

TEST(radio_tx_that_never_ends_is_counted_and_rx_restarts) {
    startRadio();
    cc0().stxStaysInTx = true;
    const unsigned long t0 = millis();
    sendTx(radioNowUs());
    CHECK_EQ(g_radioDiag.txTimeouts, 1);
    CHECK_EQ(g_radioDiag.txDone, 0);
    CHECK(millis() - t0 >= RADIO_TX_TIMEOUT_MS);      // bounded
    CHECK(millis() - t0 <= RADIO_TX_TIMEOUT_MS + 5);
    CHECK_EQ(cc0().marc(), 0x0D);                     // forced back to receive
    CHECK(!s_txActive);
}

TEST(radio_tx_abandons_a_frame_being_received) {
    startRadio();
    s_mod[0].frameLen = 10;
    sendTx(radioNowUs());
    CHECK_EQ(g_radioDiag.txAbortedRx, 1);
    CHECK_EQ(s_mod[0].frameLen, 0);
    CHECK_EQ(g_radioDiag.txDone, 1);
}

/* ---- command API and queues ------------------------------------------------------------------ */

TEST(radio_api_needs_the_task_and_has_bounded_queues) {
    resetRadioState();
    uint8_t pkt[VERISURE_PACKET_LEN] = {0};
    CHECK(!radioRequestTx(pkt, 0));                   // before radioTaskStart()
    CHECK(!radioRequestWake(SIREN));
    CHECK(!radioRequestReinit(0, 0));
    RadioFrame f;
    const unsigned long t0 = millis();
    CHECK(!radioReceive(&f, 7));                      // no queue: waits the time, returns nothing
    CHECK_EQ(millis() - t0, 7);

    startRadio();
    for (int i = 0; i < RADIO_CMD_QUEUE_DEPTH; i++) CHECK(radioRequestTx(pkt, 0));
    CHECK(!radioRequestTx(pkt, 0));                   // the command queue is full: refused, not blocked
    while (runCmd()) {}
    CHECK(radioRequestTx(pkt, 0));
    CHECK(g_hostNotifies >= 1);                       // the task is woken for a command
}

TEST(radio_wake_requests_need_a_full_device_id_and_carry_its_hash) {
    startRadio();
    CHECK(!radioRequestWake(nullptr));
    CHECK(!radioRequestWake("2S5F000"));              // 7 characters
    CHECK(!radioRequestWake(""));
    uint8_t addr = 0;
    uint16_t tag = 0;
    radioWorIdHash(SIREN, &addr, &tag);
    CHECK(radioRequestWake(SIREN));
    RadioCmd c;
    REQUIRE(xQueueReceive(s_cmdQ, &c, 0) == pdTRUE);
    CHECK_EQ(c.type, RADIO_CMD_WAKE);
    CHECK_EQ(c.arg, addr);
    CHECK_EQ(((uint16_t)c.pkt[0] << 8) | c.pkt[1], tag);
    radioCancelWake(SIREN);
    REQUIRE(xQueueReceive(s_cmdQ, &c, 0) == pdTRUE);
    CHECK_EQ(c.type, RADIO_CMD_WAKE_CANCEL);
    CHECK_EQ(c.arg, addr);
    radioCancelWake("short");                         // refused silently
    CHECK(!runCmd());
}

TEST(radio_task_start_failures_leave_the_radio_offline) {
    resetRadioState();
    g_hostFailQueueCaps = true;                       // no PSRAM for the RX queue
    CHECK(!radioTaskStart(true, true));
    CHECK(s_task == nullptr);
    CHECK(!g_radioStatus.online);
    hostFreertosReset();
    g_hostFailTaskCreate = true;
    CHECK(!radioTaskStart(true, true));
    CHECK(!g_radioStatus.online);
    CHECK(!g_radioStatus2.online);
    CHECK(s_rxQ == nullptr);
    CHECK(s_cmdQ == nullptr);
    hostFreertosReset();
    CHECK(radioTaskStart(true, false));
    CHECK(g_radioStatus.online);
    CHECK(!g_radioStatus2.online);
    CHECK(radioTaskStart(true, true));                // a second start does nothing
    CHECK(!g_radioStatus2.online);
}

TEST(radio_rx_queue_full_drops_counts_and_tells_the_next_item) {
    startRadio();
    RadioFrame f;
    memset(&f, 0, sizeof(f));
    f.kind = RADIO_ITEM_FRAME;
    for (int i = 0; i < RADIO_QUEUE_DEPTH; i++) pushItem(s_mod[0], f);
    CHECK_EQ(g_radioDiag.queueHighWater, RADIO_QUEUE_DEPTH);
    CHECK_EQ(g_radioDiag2.queueHighWater, RADIO_QUEUE_DEPTH);
    for (int i = 0; i < 3; i++) pushItem(s_mod[1], f);         // dropped, never blocks
    CHECK_EQ(g_radioDiag2.queueDrops, 3);
    CHECK_EQ(g_radioDiag.queueDrops, 0);
    REQUIRE(radioReceive(&f, 0));
    pushItem(s_mod[0], f);
    const std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == RADIO_QUEUE_DEPTH);
    CHECK_EQ(items.front().dropsBefore, 0);
    CHECK_EQ(items.back().dropsBefore, 3);            // the loop sees how many items were lost before it
    // the count saturates at 255
    for (int i = 0; i < RADIO_QUEUE_DEPTH; i++) pushItem(s_mod[0], f);
    for (int i = 0; i < 300; i++) pushItem(s_mod[0], f);
    CHECK_EQ(s_pendingDrops, 255);
    REQUIRE(radioReceive(&f, 0));
    pushItem(s_mod[0], f);
    CHECK_EQ(s_pendingDrops, 0);
}

/* ---- the task loop --------------------------------------------------------------------------- */

TEST(radio_task_queues_frames_of_both_modules_in_arrival_order) {
    startRadio();
    cc0().feed(frameBytes(1));                        // 60 bytes in the FIFO of module 0
    std::vector<uint8_t> more = frameBytes(2);
    more.insert(more.end(), 4, 0x00);                 // module 1 already holds 4 bytes of the next frame: its frame began earlier
    cc1().feed(more);
    runTask(1);
    std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 2);
    CHECK_EQ(items[0].module, 1);
    CHECK_EQ(items[1].module, 0);
    CHECK_EQ(g_radioDiag.frames, 1);
    CHECK_EQ(g_radioDiag2.frames, 1);
    // equal start: module 0 first
    cc1().rx.clear();                                 // the 4 leftover bytes
    cc0().feed(frameBytes(3));
    cc1().feed(frameBytes(4));
    runTask(1);
    items = drain();
    REQUIRE(items.size() == 2);
    CHECK_EQ(items[0].module, 0);
    CHECK_EQ(items[1].module, 1);
}

TEST(radio_task_marks_an_unresponsive_module_offline_and_probes_it_back) {
    startRadio();
    cc0().present = false;                            // module 0 stops answering
    runTask(2, [](int n) {
        if (n == 0) {
            clearLogs(cc0());
            hostAdvanceMillis(RADIO_PROBE_INTERVAL_MS + 1);
            cc0().present = true;                     // and comes back
        }
    });
    const std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 2);
    CHECK_EQ(items[0].kind, RADIO_ITEM_OFFLINE);
    CHECK_EQ(items[0].module, 0);
    CHECK_EQ(items[1].kind, RADIO_ITEM_ONLINE);
    CHECK_EQ(items[1].module, 0);
    CHECK_EQ(items[1].data[0], 0x14);                 // VERSION
    CHECK(g_radioStatus.online);
    CHECK(s_mod[0].online);
    CHECK_EQ(cc0().lastWrite(CC1101_SYNC1), 0xD3);    // registers written again after the probe
    CHECK_EQ(cc0().marc(), 0x0D);
    CHECK(g_radioStatus2.online);                     // module 1 was never affected
}

TEST(radio_task_clears_the_diagnostics_when_asked) {
    startRadio();
    g_radioDiag.frames = 7;
    g_radioDiag.txLate = 2;
    g_radioDiag2.frames = 9;
    g_radioStatus.txCount = 4;
    g_radioLoopDiag.pollAnswers = 5;
    radioDiagReset();
    CHECK_EQ(g_radioLoopDiag.pollAnswers, 0);         // loop-side counters at once
    CHECK_EQ(g_radioDiag.frames, 7);                  // the task side by the task
    runTask(1);
    CHECK_EQ(g_radioDiag.frames, 0);
    CHECK_EQ(g_radioDiag.txLate, 0);
    CHECK_EQ(g_radioDiag2.frames, 0);
    CHECK_EQ(g_radioStatus.txCount, 4);               // cumulative, never reset
}

TEST(radio_diag_json_members) {
    startRadio();
    g_radioDiag.frames = 7;
    g_radioDiag.txLate = 2;
    g_radioDiag2.frames = 9;
    g_radioDiag2.stackFreeMin = 4321;
    g_radioLoopDiag.pollAnswers = 5;
    g_radioLoopDiag.maxDrainGapMs = 33;
    String j0;
    radioDiagAppendJson(j0, 0);
    CHECK(j0.indexOf("\"frames\":7,") >= 0);
    CHECK(j0.indexOf("\"tx_late\":2,") >= 0);
    CHECK(j0.indexOf("\"poll_answers\":5,") >= 0);    // module 0 carries the loop-side counters
    CHECK(j0.endsWith("\"max_drain_gap_ms\":33"));
    String j1;
    radioDiagAppendJson(j1, 1);
    CHECK(j1.indexOf("\"frames\":9,") >= 0);
    CHECK(j1.indexOf("poll_answers") < 0);
    CHECK(j1.endsWith("\"stack_free\":4321"));        // no trailing comma: the caller adds the braces
}

/* ---- Wake-on-Radio burst --------------------------------------------------------------------- */

TEST(radio_wake_packet_layout_and_reply_window) {
    memset(&s_wake, 0, sizeof(s_wake));
    s_wake.activeCount = 2;
    s_wake.activePair[0] = {0x11, 1, 0x1234, 0};
    s_wake.activePair[1] = {0x22, 1, 0xABCD, 0};
    uint8_t out[WAKE_PKT_LEN];
    wakeBuildPacket(0, false, out);
    CHECK_EQ(out[0], 0x11);
    CHECK_EQ(out[1], 'W');
    CHECK_EQ(out[2], 'O');
    CHECK_EQ(out[3], 0x12);
    CHECK_EQ(out[4], 0x34);
    CHECK_EQ(out[5], 128);                            // ms until the siren's RX window, counted down per packet
    wakeBuildPacket(1, false, out);                   // two targets alternate
    CHECK_EQ(out[0], 0x22);
    CHECK_EQ(out[3], 0xAB);
    CHECK_EQ(out[4], 0xCD);
    CHECK_EQ(out[5], 124);
    wakeBuildPacket(0, true, out);                    // final slice: shorter lead
    CHECK_EQ(out[5], 53);
    wakeBuildPacket(15, true, out);
    CHECK_EQ(out[5], 3);
    wakeBuildPacket(16, true, out);                   // would be negative: clamped to 0
    CHECK_EQ(out[5], 0);
    wakeBuildPacket(20, true, out);
    CHECK_EQ(out[5], 0);
    s_wake.activeCount = 1;                           // one target: every packet is for it
    wakeBuildPacket(1, false, out);
    CHECK_EQ(out[0], 0x11);
}

TEST(radio_wake_request_starts_a_burst_of_ten_packets_on_module_0) {
    startRadio();
    cc0().stxStaysInTx = true;
    clearLogs(cc0());
    uint8_t addr = 0;
    uint16_t tag = 0;
    radioWorIdHash(SIREN, &addr, &tag);
    CHECK(radioRequestWake(SIREN));
    REQUIRE(runCmd());
    CHECK_EQ(s_wake.phase, WAKE_TX);
    CHECK(s_txActive);                                // module 1 frames are flagged while this runs
    REQUIRE(cc0().txSent.size() == 1);
    const std::vector<uint8_t>& tx = cc0().txSent[0];
    REQUIRE(tx.size() == WAKE_INITIAL_PKTS * WAKE_PKT_LEN);
    for (int k = 0; k < WAKE_INITIAL_PKTS; k++) {
        CHECK_EQ(tx[k * WAKE_PKT_LEN + 0], addr);
        CHECK_EQ(tx[k * WAKE_PKT_LEN + 1], 'W');
        CHECK_EQ(tx[k * WAKE_PKT_LEN + 2], 'O');
        CHECK_EQ(tx[k * WAKE_PKT_LEN + 3], tag >> 8);
        CHECK_EQ(tx[k * WAKE_PKT_LEN + 4], tag & 0xFF);
    }
    CHECK_EQ(tx[5], 128);
    CHECK_EQ(tx[11], 124);
    CHECK_EQ(tx[59], 98);
    // the burst uses its own sync word and packet length, not the receive settings
    CHECK_EQ(cc0().lastWrite(CC1101_SYNC1), 0x2D);
    CHECK_EQ(cc0().lastWrite(CC1101_SYNC0), 0xD4);
    CHECK_EQ(cc0().lastWrite(CC1101_PKTLEN), WAKE_PKT_LEN);
    CHECK_EQ(cc0().lastWrite(CC1101_PKTCTRL0), 0x04);
    CHECK_EQ(g_radioStatus.txWakeCount, WAKE_INITIAL_PKTS);
    CHECK_EQ(g_radioStatus.txCount, 0);               // wake packets are not poll answers
}

TEST(radio_wake_is_ignored_while_module_0_is_offline) {
    startRadio();
    s_mod[0].online = false;
    clearLogs(cc0());
    CHECK(radioRequestWake(SIREN));
    REQUIRE(runCmd());
    CHECK_EQ(s_wake.phase, WAKE_IDLE);
    CHECK_EQ(cc0().strobes.size(), 0);
    CHECK(!wakeHasAnyTarget(millis()));
}

TEST(radio_wake_cancel_restores_the_receive_settings) {
    startRadio();
    cc0().stxStaysInTx = true;
    REQUIRE(radioRequestWake(SIREN));
    REQUIRE(runCmd());
    REQUIRE(s_wake.phase == WAKE_TX);
    clearLogs(cc0());
    radioCancelWake("2S5F0002");                      // another siren: the burst goes on
    REQUIRE(runCmd());
    CHECK_EQ(s_wake.phase, WAKE_TX);
    radioCancelWake(SIREN);
    REQUIRE(runCmd());
    CHECK_EQ(s_wake.phase, WAKE_IDLE);
    CHECK(!s_txActive);
    CHECK_EQ(cc0().strobeCount(0x3B), 1);             // TX FIFO flushed
    CHECK_EQ(cc0().lastWrite(CC1101_SYNC1), 0xD3);
    CHECK_EQ(cc0().lastWrite(CC1101_SYNC0), 0x91);
    CHECK_EQ(cc0().lastWrite(CC1101_PKTLEN), RX_PKT_LEN);
    CHECK_EQ(cc0().lastWrite(CC1101_PKTCTRL0), 0x00);
    CHECK_EQ(cc0().lastWrite(CC1101_MCSM1), 0x3C);
    CHECK_EQ(cc0().lastWrite(CC1101_FREQ1), 0x6B);
    CHECK_EQ(cc0().marc(), 0x0D);
}

TEST(radio_poll_answer_preempts_a_running_wake_burst) {
    startRadio();
    cc0().stxStaysInTx = true;
    REQUIRE(radioRequestWake(SIREN));
    REQUIRE(runCmd());
    REQUIRE(s_wake.phase == WAKE_TX);
    cc0().stxStaysInTx = false;                       // the poll answer itself ends normally
    sendTx(radioNowUs());
    REQUIRE(cc0().txSent.size() == 2);
    CHECK_EQ(cc0().txSent[1].size(), VERISURE_PACKET_LEN);
    CHECK_EQ(g_radioDiag.txDone, 1);
    CHECK_EQ(cc0().lastWrite(CC1101_SYNC1), 0xD3);    // main-channel sync word again
    CHECK_EQ(cc0().lastWrite(CC1101_FREQ1), 0x6B);
    CHECK_EQ(cc0().lastWrite(CC1101_PKTLEN), RX_PKT_LEN);
    CHECK_EQ(s_wake.phase, WAKE_RX);                  // the burst continues with its receive slice
}

TEST(radio_wake_slices_refill_hand_over_to_rx_and_repeat) {
    startRadio();
    cc0().stxStaysInTx = true;
    REQUIRE(radioRequestWake(SIREN));
    REQUIRE(runCmd());
    // 1: the TX FIFO has room: four more packets
    wakeTick(millis(), false);
    CHECK_EQ(g_radioStatus.txWakeCount, WAKE_INITIAL_PKTS + WAKE_REFILL_PKTS);
    CHECK_EQ(cc0().txfifo.size(), WAKE_REFILL_PKTS * WAKE_PKT_LEN);
    // 2: nearly empty: the last packet goes out and the chip must return to IDLE afterwards
    wakeTick(millis(), false);
    CHECK_EQ(s_wake.phase, WAKE_TX);
    cc0().txBytesOverride = 3;
    wakeTick(millis(), false);
    CHECK_EQ(cc0().lastWrite(CC1101_MCSM1), 0x30);
    // 3: the chip is idle: receive slice for the siren's answer
    cc0().marc() = 0x01;
    wakeTick(millis(), false);
    CHECK_EQ(s_wake.phase, WAKE_RX);
    CHECK(!s_txActive);
    CHECK_EQ(cc0().lastWrite(CC1101_SYNC1), 0xD3);
    CHECK_EQ(cc0().marc(), 0x0D);
    cc0().txBytesOverride = -1;
    // 4: a frame came in: wait 40 ms for the rest of the reply, then the next slice
    wakeTick(millis(), true);
    hostAdvanceMillis(39);
    wakeTick(millis(), false);
    CHECK_EQ(s_wake.phase, WAKE_RX);
    hostAdvanceMillis(1);
    wakeTick(millis(), false);
    CHECK_EQ(s_wake.phase, WAKE_TX);
    CHECK_EQ(s_wake.sliceIdx, 1);
    CHECK_EQ(cc0().txSent.size(), 2);
    // 5: a quiet slice ends after 74 ms in total
    cc0().marc() = 0x01;
    wakeTick(millis(), false);
    CHECK_EQ(s_wake.phase, WAKE_RX);
    hostAdvanceMillis(WAKE_SLICE_MS);
    wakeTick(millis(), false);
    CHECK_EQ(s_wake.phase, WAKE_TX);
    CHECK_EQ(s_wake.sliceIdx, 2);
    CHECK_EQ(cc0().txSent.size(), 3);
}

TEST(radio_wake_burst_ends_when_the_targets_expire) {
    startRadio();
    cc0().stxStaysInTx = true;
    REQUIRE(radioRequestWake(SIREN));
    REQUIRE(runCmd());
    cc0().marc() = 0x01;
    wakeTick(millis(), false);                        // to the receive slice
    REQUIRE(s_wake.phase == WAKE_RX);
    hostAdvanceMillis(WAKE_BURST_MS + 1);             // the 2.07 s burst time is over
    wakeTick(millis(), true);
    hostAdvanceMillis(WAKE_RX_REPLY_WAIT_US / 1000);
    wakeTick(millis(), false);
    CHECK_EQ(s_wake.phase, WAKE_IDLE);
    CHECK(!wakeHasAnyTarget(millis()));
}

TEST(radio_wake_target_table_is_bounded_refreshed_and_expires) {
    startRadio();
    cc0().stxStaysInTx = true;
    const uint32_t t0 = millis();
    wakeAddTarget(0x11, 1, t0);                       // starts the burst
    for (int i = 1; i < WAKE_MAX_TARGETS; i++) {
        hostAdvanceMillis(10);
        wakeAddTarget((uint8_t)(0x11 * (i + 1)), (uint16_t)(i + 1), millis());
    }
    CHECK_EQ(s_wakeTargets[WAKE_MAX_TARGETS - 1].addr8, (uint8_t)(0x11 * WAKE_MAX_TARGETS));
    hostAdvanceMillis(10);
    wakeAddTarget(0x99, 9, millis());                 // table full: the one that expires first is replaced
    CHECK_EQ(s_wakeTargets[0].addr8, 0x99);
    CHECK_EQ(s_wakeTargets[1].addr8, 0x22);
    CHECK_EQ(cc0().txSent.size(), 1);                 // adding does not restart a running burst
    s_wake.sliceIdx = 5;
    wakeAddTarget(0x22, 2, millis());                 // the same target again: refreshed, no second slot
    CHECK_EQ(s_wake.sliceIdx, 0);
    int n = 0;
    for (const auto& t : s_wakeTargets) n += t.used;
    CHECK_EQ(n, WAKE_MAX_TARGETS);
    hostAdvanceMillis(WAKE_BURST_MS + 1);
    wakePruneExpired(millis());
    CHECK(!wakeHasAnyTarget(millis()));
}

/* ---- CLI testspi ------------------------------------------------------------------------------ */

TEST(radio_testspi_resets_reads_the_chip_and_restores_rx) {
    startRadio();
    RadioTestSpiResult out;
    CHECK(!radioRequestTestSpi(1, &out, 0));          // queued; the task is not running: no completion
    cc1().cfg[CC1101_FREQ2] = 0x00;                   // registers lost: the test must write them again
    clearLogs(cc0());
    clearLogs(cc1());
    REQUIRE(runCmd());
    CHECK(!hostCsOverlapSeen());                      // module 0 kept deselected throughout
    CHECK_EQ(cc1().strobeCount(0x30), 1);             // one SRES, only to the module under test
    CHECK_EQ(cc0().strobeCount(0x30), 0);
    CHECK_EQ(cc0().transfers, 0u);
    CHECK_EQ(s_testResult.ver, 0x14);
    CHECK_EQ(s_testResult.part, 0x00);
    CHECK_EQ(s_testResult.misoLow, 0);                // SO low after chip select: chip ready
    CHECK_EQ(cc1().cfg[CC1101_FREQ2], 0x21);          // initModuleRegisters() ran again
    CHECK(s_mod[1].online);
    CHECK_EQ(g_radioStatus2.version, 0x14);
    CHECK(drain().empty());                           // already online: no ONLINE event
}

TEST(radio_testspi_brings_a_module_online_or_takes_it_offline) {
    startRadio(true, false);                          // module 1 missing at boot
    CHECK(!s_mod[1].online);
    drain();
    cc1().present = true;                             // plugged in: testspi finds it
    radioDoTestSpi(1);
    CHECK(s_mod[1].online);
    CHECK(g_radioStatus2.online);
    std::vector<RadioFrame> items = drain();
    REQUIRE(items.size() == 1);
    CHECK_EQ(items[0].kind, RADIO_ITEM_ONLINE);
    CHECK_EQ(items[0].module, 1);
    CHECK_EQ(items[0].data[0], 0x14);

    cc0().present = false;                            // module 0 lost: testspi takes it offline
    radioDoTestSpi(0);
    CHECK_EQ(s_testResult.misoLow, 1);                // SO never went low
    CHECK(s_testResult.ver != 0x14 && s_testResult.ver != 0x04);
    CHECK(!s_mod[0].online);
    CHECK(!g_radioStatus.online);
    items = drain();
    REQUIRE(items.size() == 1);
    CHECK_EQ(items[0].kind, RADIO_ITEM_OFFLINE);
    CHECK_EQ(items[0].module, 0);
    radioDoTestSpi(0);                                // already offline: no second event
    CHECK(drain().empty());

    cc0().present = true;
    radioDoTestSpi(7);                                // an out-of-range module means module 0
    CHECK(s_mod[0].online);
    CHECK(!hostCsOverlapSeen());
}
