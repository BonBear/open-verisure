/**
 * @file test_serial_cli.cpp
 * @brief Host unit tests of serial_cli.cpp: command parsing, line-buffer overflow protection,
 *        setkey (validation + KCV without echoing key), portalpass (validation + clear + no echo),
 *        setmqtt, freqoffset/freqoffset2 bounds, pch modes, alarm, drop, replay reset, and reboot.
 *
 *        serial_cli.cpp is compiled directly into this file (unchanged) with prefixed symbols for
 *        its own functions and external stand-ins so it never collides with other test files.
 */

#define serialCliInit cli_serialCliInit
#define serialCliLoop cli_serialCliLoop
#define radioRequestTestSpi cli_radioRequestTestSpi
#define radioDiagReset cli_radioDiagReset
#define radioRequestReinit cli_radioRequestReinit
#define radioRequestSetMode cli_radioRequestSetMode
#define radioIsCalMode cli_radioIsCalMode
#define g_radioStatus cli_g_radioStatus
#define g_radioStatus2 cli_g_radioStatus2
#define g_radioDiag cli_g_radioDiag
#define g_radioDiag2 cli_g_radioDiag2
#define g_radioLoopDiag cli_g_radioLoopDiag
#define pchCalGetStats cli_pchCalGetStats
#define pchCalReset cli_pchCalReset
#define imageReceiverSetDrop cli_imageReceiverSetDrop
#define imageReceiverPchPrintStatus cli_imageReceiverPchPrintStatus
#define imageReceiverPchReset cli_imageReceiverPchReset
#define webPortalIsApMode cli_webPortalIsApMode
#define webPortalGetIp cli_webPortalGetIp
#define webPortalOnStaConnected cli_webPortalOnStaConnected
#define mqttGetStatusString cli_mqttGetStatusString
#define mqttPublishAlarmState cli_mqttPublishAlarmState
#define mqttRepublishAlarmDiscovery cli_mqttRepublishAlarmDiscovery
#define alarmApplyActions cli_alarmApplyActions
#define sensorRegistryGetCount cli_sensorRegistryGetCount
#define sensorRegistryGetByIndex cli_sensorRegistryGetByIndex

#include "test.h"
#include "serial_cli.cpp"
#include <Preferences.h>
#include <string>

/* ---- minimal stand-ins for modules outside COMMON ---------------------------------------------- */

RadioStatus g_radioStatus = {};
RadioStatus g_radioStatus2 = {};
RadioDiag g_radioDiag = {};
RadioDiag g_radioDiag2 = {};
RadioLoopDiag g_radioLoopDiag = {};

static struct {
    int reinitCalls = 0;
    uint8_t lastReinitMod = 255;
    int setModeCalls = 0;
    bool lastCalMode = false;
    bool calMode = false;
    int pchCalResets = 0;
    int pchImgResets = 0;
    uint32_t lastDrop = 0;
    int alarmPubs = 0;
    int diagResets = 0;
    int testSpiCalls = 0;
    uint8_t lastTestSpiMod = 255;
    SensorRecord sensorRec = {};
    int sensorCount = 0;
} g_cli;

static void resetCliStubs() {
    g_cli = {};
    g_radioStatus = {};
    g_radioStatus2 = {};
    g_radioDiag = {};
    g_radioDiag2 = {};
    g_radioLoopDiag = {};
    hostNvsWipe();
    hostSerialClearInput();
    ConfigManager::begin();
    downlinkInit();
    alarmEngineInit(0);
    cloudClientInit();
    serialCliInit();
}

void cli_alarmApplyActions(const AlarmActions& act) {
    if (act.setCamerasArmed) downlinkSetArmed(act.camerasArmed);
    if (act.publishMqttState || act.stateChanged) cli_mqttPublishAlarmState();
}
void cli_mqttRepublishAlarmDiscovery() {}

bool radioRequestTestSpi(uint8_t module, RadioTestSpiResult* out, uint32_t) {
    g_cli.testSpiCalls++;
    g_cli.lastTestSpiMod = module;
    if (out) {
        *out = {};
        out->misoHigh = 1;
        out->misoLow = 0;
        out->part = 0x00;
        out->ver = 0x14;
        out->marc = 0x01;
    }
    return true;
}
void radioDiagReset() { g_cli.diagResets++; }
bool radioRequestReinit(uint8_t module, uint32_t) {
    g_cli.reinitCalls++;
    g_cli.lastReinitMod = module;
    return true;
}
bool radioRequestSetMode(bool cal, uint32_t) {
    g_cli.setModeCalls++;
    g_cli.lastCalMode = cal;
    g_cli.calMode = cal;
    return true;
}
bool radioIsCalMode() { return g_cli.calMode; }
void pchCalGetStats(PchCalStats* out) { if (out) *out = {}; }
void pchCalReset() { g_cli.pchCalResets++; }
void imageReceiverSetDrop(uint32_t n) { g_cli.lastDrop = n; }
void imageReceiverPchPrintStatus() {}
void imageReceiverPchReset(const char*) { g_cli.pchImgResets++; }
bool webPortalIsApMode() { return false; }
String webPortalGetIp() { return String("192.168.1.50"); }
void webPortalOnStaConnected() {}
String mqttGetStatusString() { return String("Connected"); }
void mqttPublishAlarmState() { g_cli.alarmPubs++; }
int sensorRegistryGetCount() { return g_cli.sensorCount; }
const SensorRecord* sensorRegistryGetByIndex(int i) {
    return (i >= 0 && i < g_cli.sensorCount) ? &g_cli.sensorRec : nullptr;
}

static std::string runCmd(const char* line) {
    hostSerialCaptureStart();
    hostSerialFeed(line);
    hostSerialFeed("\n");
    while (Serial.available()) serialCliLoop();
    return hostSerialCaptureStop();
}

/* ---- tests ------------------------------------------------------------------------------------- */

TEST(serial_cli_setkey_validates_and_never_echoes_key) {
    resetCliStubs();
    const char* testKey = "000102030405060708090a0b0c0d0e0f";   // public test vector

    // Too short -> rejected
    std::string out = runCmd("setkey 00010203");
    CHECK(out.find("Error") != std::string::npos);

    // Non-hex -> rejected
    out = runCmd("setkey zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz");
    CHECK(out.find("Error") != std::string::npos);

    // Valid 32 hex chars -> accepted, KCV C6A13B printed, raw key never echoed
    out = runCmd("setkey 000102030405060708090a0b0c0d0e0f");
    CHECK(out.find("C6A13B") != std::string::npos);
    CHECK(out.find(testKey) == std::string::npos);

    // Persisted in ConfigManager
    char kcv[7];
    cryptoKeyCheckValue(ConfigManager::get().masterKey, kcv);
    CHECK_STR(kcv, "C6A13B");
}

TEST(serial_cli_portalpass_set_clear_and_no_echo) {
    resetCliStubs();
    CHECK(!ConfigManager::hasPortalPassword());

    // Too short (< 8 chars) -> rejected
    std::string out = runCmd("portalpass short");
    CHECK(out.find("Error") != std::string::npos);
    CHECK(!ConfigManager::hasPortalPassword());

    // Valid password -> stored, never echoed
    const char* pw = "test-portal-pw-123";
    out = runCmd("portalpass test-portal-pw-123");
    CHECK(out.find("password set") != std::string::npos);
    CHECK(out.find(pw) == std::string::npos);
    CHECK(ConfigManager::hasPortalPassword());
    CHECK(ConfigManager::checkPortalPassword(pw));

    // Status shows set, clear removes it
    out = runCmd("portalpass");
    CHECK(out.find("set") != std::string::npos);

    out = runCmd("portalpass clear");
    CHECK(out.find("cleared") != std::string::npos);
    CHECK(!ConfigManager::hasPortalPassword());
}

TEST(serial_cli_freqoffset_pch_alarm_drop_and_setmqtt) {
    resetCliStubs();

    // Out-of-range freqoffset rejected
    std::string out = runCmd("freqoffset 128");
    CHECK(out.find("Error") != std::string::npos);
    CHECK_EQ(g_cli.reinitCalls, 0);

    out = runCmd("freqoffset -129");
    CHECK(out.find("Error") != std::string::npos);

    out = runCmd("freqoffset 12abc");
    CHECK(out.find("Error") != std::string::npos);

    // Valid freqoffset #1 and #2 saved and trigger radio reinit
    out = runCmd("freqoffset -12");
    CHECK_EQ(ConfigManager::get().freqOffset, -12);
    CHECK_EQ(g_cli.reinitCalls, 1);
    CHECK_EQ(g_cli.lastReinitMod, 0);

    out = runCmd("freqoffset2 25");
    CHECK_EQ(ConfigManager::get().freqOffset2, 25);
    CHECK_EQ(g_cli.reinitCalls, 2);
    CHECK_EQ(g_cli.lastReinitMod, 1);
    CHECK_EQ(g_cli.pchCalResets, 1);

    // PCH on / cal / off
    runCmd("pch on");
    CHECK(ConfigManager::get().pchEnabled);
    CHECK_EQ(g_cli.pchImgResets, 1);
    CHECK(!g_cli.lastCalMode);

    runCmd("pch cal");
    CHECK(g_cli.lastCalMode);
    CHECK_EQ(g_cli.pchCalResets, 2);

    runCmd("pch off");
    CHECK(!ConfigManager::get().pchEnabled);
    CHECK(!g_cli.lastCalMode);

    // Legacy Alarm on / off in external mode
    runCmd("alarm mode external");
    runCmd("alarm on");
    CHECK(downlinkArmed());
    CHECK_EQ(g_cli.alarmPubs, 1);

    runCmd("alarm off");
    CHECK(!downlinkArmed());
    CHECK_EQ(g_cli.alarmPubs, 2);
    runCmd("alarm mode gateway");

    // Drop every Nth chunk
    runCmd("drop 5");
    CHECK_EQ(g_cli.lastDrop, 5U);
    runCmd("drop 0");
    CHECK_EQ(g_cli.lastDrop, 0U);

    // setmqtt
    runCmd("setmqtt 192.168.0.10 1883 myuser mypass home/verisure");
    CHECK_STR(ConfigManager::get().mqttHost, "192.168.0.10");
    CHECK_EQ(ConfigManager::get().mqttPort, 1883);
    CHECK_STR(ConfigManager::get().mqttTopic, "home/verisure");

    // setmqtt rejects invalid ports without changing existing settings
    out = runCmd("setmqtt 10.0.0.1 0");
    CHECK(out.find("Error") != std::string::npos);
    out = runCmd("setmqtt 10.0.0.1 -1");
    CHECK(out.find("Error") != std::string::npos);
    out = runCmd("setmqtt 10.0.0.1 70000");
    CHECK(out.find("Error") != std::string::npos);
    CHECK_STR(ConfigManager::get().mqttHost, "192.168.0.10");
    CHECK_EQ(ConfigManager::get().mqttPort, 1883);
}

TEST(serial_cli_replay_reset_testspi_overflow_and_reboot) {
    resetCliStubs();

    // Bad replay reset ID length -> usage
    std::string out = runCmd("replay reset SHORT");
    CHECK(out.find("Usage") != std::string::npos);

    // Valid replay reset ID -> accepted
    out = runCmd("replay reset 2JHL2KMX 12");
    CHECK(out.find("2JHL2KMX") != std::string::npos);
    CHECK(out.find("1..12") != std::string::npos);

    // testspi 1 / 2 / invalid
    runCmd("testspi");
    CHECK_EQ(g_cli.testSpiCalls, 1);
    CHECK_EQ(g_cli.lastTestSpiMod, 0);

    runCmd("testspi 2");
    CHECK_EQ(g_cli.testSpiCalls, 2);
    CHECK_EQ(g_cli.lastTestSpiMod, 1);

    out = runCmd("testspi 3");
    CHECK(out.find("Usage") != std::string::npos);
    CHECK_EQ(g_cli.testSpiCalls, 2);

    // Line-buffer overflow (>= 256 chars) is dropped with an error, next command still works
    std::string huge(300, 'a');
    out = runCmd(huge.c_str());
    CHECK(out.find("command too long") != std::string::npos);

    out = runCmd("radio reset");
    CHECK_EQ(g_cli.diagResets, 1);

    // Reboot calls ESP.restart()
    unsigned before = hostRestarts();
    runCmd("reboot");
    CHECK_EQ(hostRestarts(), before + 1);
}

TEST(serial_cli_status_prints_smoke_humidity) {
    resetCliStubs();
    g_cli.sensorCount = 1;
    g_cli.sensorRec = {};
    g_cli.sensorRec.active = true;
    g_cli.sensorRec.packetCount = 3;
    strcpy(g_cli.sensorRec.lastTelem.deviceId, "5MKE0001");
    g_cli.sensorRec.lastTelem.isSmoke = true;
    g_cli.sensorRec.lastTelem.hasHumidity = true;
    g_cli.sensorRec.lastTelem.humidityPct = 48;
    g_cli.sensorRec.lastTelem.batteryMv = 3010;
    g_cli.sensorRec.lastTelem.batteryPct = 100;
    g_cli.sensorRec.lastTelem.rssi = -55;

    std::string out = runCmd("status");
    CHECK(out.find("5MKE0001") != std::string::npos);
    CHECK(out.find("| RH: 48%") != std::string::npos);

    g_cli.sensorRec.lastTelem.hasHumidity = false;
    out = runCmd("status");
    CHECK(out.find("5MKE0001") != std::string::npos);
    CHECK(out.find("| RH:") == std::string::npos);
    CHECK(out.find("| Temp:") == std::string::npos);

    // hasTemp == true alongside hasHumidity == true (positive and negative temperatures)
    g_cli.sensorRec.hasTemp = true;
    g_cli.sensorRec.tempC = 22.5f;
    g_cli.sensorRec.lastTelem.hasHumidity = true;
    g_cli.sensorRec.lastTelem.humidityPct = 48;
    out = runCmd("status");
    CHECK(out.find("| Temp: 22.5 C | RH: 48%") != std::string::npos);

    g_cli.sensorRec.tempC = -5.5f;
    out = runCmd("status");
    CHECK(out.find("| Temp: -5.5 C | RH: 48%") != std::string::npos);
}

TEST(serial_cli_alarm_engine_commands) {
    resetCliStubs();
    std::string out = runCmd("alarm");
    CHECK(out.find("disarmed") != std::string::npos);
    CHECK(out.find("gateway") != std::string::npos);

    out = runCmd("alarm home");
    CHECK(out.find("armed_home") != std::string::npos);
    CHECK(downlinkArmed());
    CHECK_EQ(g_cli.alarmPubs, 1);

    // Switching to external mode while armed is rejected
    out = runCmd("alarm mode external");
    CHECK(out.find("Error") != std::string::npos);

    out = runCmd("alarm disarm");
    CHECK(out.find("disarmed") != std::string::npos);
    CHECK(!downlinkArmed());

    // alarm on / off in gateway mode routes through AlarmEngine
    out = runCmd("alarm on");
    CHECK(out.find("arming") != std::string::npos);
    out = runCmd("alarm off");
    CHECK(out.find("disarmed") != std::string::npos);

    out = runCmd("alarm away");
    CHECK(out.find("arming") != std::string::npos);

    out = runCmd("alarm mode external");
    CHECK(out.find("external") != std::string::npos);
    out = runCmd("alarm mode invalid");
    CHECK(out.find("Usage") != std::string::npos);
}

TEST(serial_cli_cloud_commands) {
    resetCliStubs();
    std::string out = runCmd("cloud");
    CHECK(out.find("disabled") != std::string::npos);
    CHECK(out.find("(unset)") != std::string::npos);

    out = runCmd("cloud on");
    CHECK(out.find("Error") != std::string::npos);

    out = runCmd("cloud url http://bad.example.com");
    CHECK(out.find("Error") != std::string::npos);

    out = runCmd("cloud url https://relay.example.com");
    CHECK(out.find("https://relay.example.com") != std::string::npos);

    out = runCmd("cloud secret top-secret-prov");
    CHECK(out.find("saved") != std::string::npos);
    CHECK(out.find("top-secret-prov") == std::string::npos);

    out = runCmd("cloud on");
    CHECK(out.find("enabled") != std::string::npos);

    out = runCmd("cloud status");
    CHECK(out.find("ENABLED") != std::string::npos);
    CHECK(out.find("prov_secret: SET") != std::string::npos);
    CHECK(out.find("top-secret-prov") == std::string::npos);

    out = runCmd("cloud off");
    CHECK(out.find("disabled") != std::string::npos);

    out = runCmd("cloud clear");
    CHECK(out.find("cleared") != std::string::npos);
}
