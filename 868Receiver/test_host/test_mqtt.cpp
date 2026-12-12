/**
 * @file test_mqtt.cpp
 * @brief Host tests of the MQTT command parser: onMqttMessage() in mqtt_manager.cpp (alarm, picture,
 *        siren and siren fast_wake topics). mqtt_manager.cpp is compiled into this file (it is
 *        unchanged) against the stubs of WiFi, PubSubClient and the sockets; the real downlink.cpp,
 *        duty_cycle.cpp and ha_discovery.cpp act as the sink, so "queued" means what the poll answer
 *        would carry (downlinkCommandForPoll()).
 */

#include <Preferences.h>
#include "test.h"
#include "alarm_engine.h"
#define alarmApplyActions mq_alarmApplyActions
void mq_alarmApplyActions(const AlarmActions& act);
#include "mqtt_manager.cpp"
#include "duty_cycle.h"
#include <string>
#include <vector>

/* ---- stand-ins for the modules mqtt_manager.cpp calls that are not built for the host ---------- */
static SensorRecord g_rec;
static bool g_recPresent = false;
static int g_wakes = 0;
static std::string g_wakeId;
static std::vector<std::string> g_muted;

const SensorRecord* sensorRegistryFind(const char*) { return g_recPresent ? &g_rec : nullptr; }
int sensorRegistryGetCount() { return 0; }
const SensorRecord* sensorRegistryGetByIndex(int) { return nullptr; }
bool radioRequestWake(const char* deviceId) {
    g_wakes++;
    g_wakeId = deviceId;
    return true;
}
void smokeCrossRoomMute(const char* deviceId) {
    if (deviceId) g_muted.push_back(deviceId);
}

namespace {

const char* const CAM = "2NCE0001";    // motion camera ID prefix
const char* const SIR = "2S5F0001";    // siren ID prefix
const char* const SMK = "5MKE0001";    // smoke detector ID

void setup(const char* base = "verisure") {
    hostNvsWipe();                     // downlinkInit() restores the persisted armed state
    downlinkInit();
    alarmEngineInit(0);
    dutyCycleInit();
    ConfigManager::setMqtt("", 1883, "", "", base);
    s_mqttClient.published.clear();
    memset(&g_rec, 0, sizeof(g_rec));
    g_recPresent = false;
    g_wakes = 0;
    g_wakeId.clear();
    g_muted.clear();
}

/** Deliver one message as PubSubClient would. len defaults to the payload size. */
void msg(const std::string& topic, const std::string& payload, long len = -1) {
    std::vector<char> t(topic.begin(), topic.end());
    t.push_back('\0');
    onMqttMessage(t.data(), (byte*)payload.data(), len < 0 ? (unsigned int)payload.size() : (unsigned int)len);
}

uint8_t pendingCmd(const char* id, uint16_t* first = nullptr) {
    uint16_t f = 0;
    uint32_t m = 0;
    const uint8_t c = downlinkCommandForPoll(id, 0, &f, &m);
    if (first) *first = f;
    return c;
}

struct SmokeCmd {
    uint8_t cmd;
    uint8_t sound;
    uint8_t repeats;
    uint8_t interval;
    uint8_t lang;
};

SmokeCmd pendingSmoke(const char* id) {
    uint16_t f = 0;
    uint32_t m = 0;
    SmokeCmd sc = {};
    sc.cmd = downlinkCommandForPoll(id, 0, &f, &m, &sc.sound, &sc.repeats, &sc.interval, &sc.lang);
    return sc;
}

std::string topicOf(const char* base, const char* dev, const char* tail) {
    return std::string(base) + "/" + dev + "/" + tail;
}

struct Siren {
    uint8_t cmd;
    uint16_t first;
    int dur() const { return first & 0xFF; }
    int tone() const { return first >> 8; }
};

/** Send a siren/set payload and report what was queued (cmd 0 = nothing). */
Siren siren(const std::string& payload) {
    setup();
    msg(topicOf("verisure", SIR, "siren/set"), payload);
    Siren s;
    s.first = 0;
    s.cmd = pendingCmd(SIR, &s.first);
    return s;
}

}  // namespace

void mq_alarmApplyActions(const AlarmActions& act) {
    if (act.setCamerasArmed) downlinkSetArmed(act.camerasArmed);
    if (act.publishMqttState || act.stateChanged) publishAlarmState();
}

static void setupExternal(const char* base = "verisure") {
    setup(base);
    AlarmConfig acfg = alarmEngineGetConfig();
    acfg.mode = ALARM_MODE_EXTERNAL;
    REQUIRE(alarmEngineSetConfig(acfg));
}

/* ---- alarm/set ------------------------------------------------------------------------------- */

TEST(mqtt_alarm_arm_and_disarm_payloads) {
    const char* const arm[] = {"ON", "armed_home", "armed_away", "armed_night", "armed", "triggered"};
    for (const char* p : arm) {
        setupExternal();
        msg("verisure/alarm/set", p);
        CHECK(downlinkArmed());
        REQUIRE(s_mqttClient.published.size() == 1);
        CHECK_STR(s_mqttClient.published[0].first, "verisure/alarm/state");
        CHECK_STR(s_mqttClient.published[0].second, "ON");
        CHECK(s_mqttClient.lastRetained);
    }
    const char* const disarm[] = {"OFF", "disarmed"};
    for (const char* p : disarm) {
        setupExternal();
        downlinkSetArmed(true);
        msg("verisure/alarm/set", p);
        CHECK(!downlinkArmed());
        REQUIRE(s_mqttClient.published.size() == 1);
        CHECK_STR(s_mqttClient.published[0].second, "OFF");
    }
}

TEST(mqtt_alarm_payload_is_trimmed) {
    setupExternal();
    msg("verisure/alarm/set", " \tON\r\n");
    CHECK(downlinkArmed());
    setupExternal();
    downlinkSetArmed(true);
    msg("verisure/alarm/set", "  OFF  ");
    CHECK(!downlinkArmed());
}

TEST(mqtt_alarm_unknown_payload_changes_nothing) {
    const char* const bad[] = {"", "on", "off", "Off", "arming", "pending", "ARMED", "disarm", "1", "0",
                               "ON ON", "{\"state\":\"ON\"}", "disarmed_x", "OFFx", "triggered_x_"};
    for (const char* p : bad) {
        setupExternal();
        msg("verisure/alarm/set", p);
        CHECK(!downlinkArmed());
        CHECK(s_mqttClient.published.empty());
        setupExternal();
        downlinkSetArmed(true);
        s_mqttClient.published.clear();
        msg("verisure/alarm/set", p);
        // "armed..." / "triggered" prefixes are not in this list, so an armed gateway stays armed
        CHECK(downlinkArmed());
        CHECK(s_mqttClient.published.empty());
    }
}

/* ---- topic prefix and length ----------------------------------------------------------------- */

TEST(mqtt_wrong_topic_prefix_is_ignored) {
    const char* const bad[] = {"alarm/set", "/alarm/set", "other/alarm/set", "verisureX/alarm/set",
                               "Verisure/alarm/set", "verisure", "verisure/", "verisure//alarm/set",
                               "verisure/alarm/set/extra", "verisure/alarm", "verisure/alarm/SET",
                               "verisure/x/alarm/set", "", "veris"};
    for (const char* t : bad) {
        setup();
        msg(t, "ON");
        CHECK(!downlinkArmed());
        CHECK(s_mqttClient.published.empty());
    }
}

TEST(mqtt_picture_and_siren_topics_with_wrong_prefix_queue_nothing) {
    setup();
    msg(topicOf("other", CAM, "picture/set"), "D1");
    msg(topicOf("verisureX", CAM, "picture/set"), "D1");
    msg(topicOf("other", SIR, "siren/set"), "ON");
    msg(topicOf("other", SIR, "siren/fast_wake/set"), "ON");
    msg(std::string(CAM) + "/picture/set", "D1");             // no prefix at all
    CHECK_EQ(pendingCmd(CAM), 0);
    CHECK_EQ(pendingCmd(SIR), 0);
    CHECK(!downlinkGetSirenFastWake(SIR));
}

TEST(mqtt_custom_multi_level_base_topic) {
    setupExternal("home/verisure");
    msg("home/verisure/alarm/set", "ON");
    CHECK(downlinkArmed());
    REQUIRE(s_mqttClient.published.size() == 1);
    CHECK_STR(s_mqttClient.published[0].first, "home/verisure/alarm/state");
    msg("verisure/alarm/set", "OFF");                          // the default prefix no longer matches
    CHECK(downlinkArmed());
    msg(topicOf("home/verisure", CAM, "picture/set"), "D4");
    CHECK_EQ(pendingCmd(CAM), 0xD4);
}

TEST(mqtt_payload_length_limit_128) {
    setupExternal();
    std::string ok = "ON" + std::string(126, ' ');            // 128 bytes, trims to ON
    msg("verisure/alarm/set", ok);
    CHECK(downlinkArmed());
    setupExternal();
    std::string tooLong = "ON" + std::string(127, ' ');       // 129 bytes
    msg("verisure/alarm/set", tooLong);
    CHECK(!downlinkArmed());
    CHECK(s_mqttClient.published.empty());
    // the announced length counts, whatever the buffer holds (PubSubClient truncates to its buffer)
    msg("verisure/alarm/set", "ON", 100000);
    CHECK(!downlinkArmed());
    setup();
    msg(topicOf("verisure", CAM, "picture/set"), std::string(200, 'x'));
    CHECK_EQ(pendingCmd(CAM), 0);
    msg(topicOf("verisure", SIR, "siren/set"), "{\"state\":\"ON\"" + std::string(200, ' ') + "}");
    CHECK_EQ(pendingCmd(SIR), 0);
}

TEST(mqtt_zero_length_payload) {
    setup();
    msg("verisure/alarm/set", "");
    CHECK(!downlinkArmed());
    msg(topicOf("verisure", SIR, "siren/set"), "");
    CHECK_EQ(pendingCmd(SIR), 0);
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "");
    CHECK(!downlinkGetSirenFastWake(SIR));
}

/* ---- picture/set ----------------------------------------------------------------------------- */

TEST(mqtt_picture_commands) {
    struct { const char* payload; int cmd; } cases[] = {
        {"D1", 0xD1}, {"D2", 0xD2}, {"D3", 0xD3}, {"D4", 0xD4}, {"D5", 0xD5}, {"D6", 0xD6},
        {"HOLD", 0xE8}, {" D3 ", 0xD3},
        // anything else is the default picture (640x480), as documented in the discovery payload
        {"", 0xD2}, {"d1", 0xD2}, {"D7", 0xD2}, {"hold", 0xD2}, {"PRESS", 0xD2},
    };
    for (const auto& c : cases) {
        setup();
        msg(topicOf("verisure", CAM, "picture/set"), c.payload);
        CHECK_EQ(pendingCmd(CAM), c.cmd);
    }
}

TEST(mqtt_picture_bad_device_ids_queue_nothing) {
    const char* const bad[] = {"2NCE000", "2NCE00011", "2NCE00-1", "2NCE 001", "2NCE/001", "", "2NCE",
                               "ABCD0001", "2S5F0001" /* a siren */, "2nce0001", " 2NCE0001"};
    for (const char* d : bad) {
        setup();
        msg(std::string("verisure/") + d + "/picture/set", "D1");
        CHECK_EQ(pendingCmd(d), 0);
        CHECK_EQ(pendingCmd(CAM), 0);
        CHECK(s_mqttClient.published.empty());
    }
    setup();
    msg("verisure/picture/set", "D1");                         // no device at all
    msg("verisure/2NCE0001picture/set", "D1");                 // no slash before picture
    msg("verisure/2NCE0001/picture/set/x", "D1");
    msg("verisure/2NCE0001/picture", "D1");
    CHECK_EQ(pendingCmd(CAM), 0);
}

TEST(mqtt_picture_two_cameras_keep_separate_slots) {
    setup();
    msg(topicOf("verisure", "2NCE0001", "picture/set"), "D1");
    msg(topicOf("verisure", "2NCE0002", "picture/set"), "D4");
    CHECK_EQ(pendingCmd("2NCE0001"), 0xD1);
    CHECK_EQ(pendingCmd("2NCE0002"), 0xD4);
}

/* ---- siren/fast_wake/set --------------------------------------------------------------------- */

TEST(mqtt_siren_fast_wake_payloads) {
    setup();
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "ON");
    CHECK(downlinkGetSirenFastWake(SIR));
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "OFF");
    CHECK(!downlinkGetSirenFastWake(SIR));
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), " 1 ");
    CHECK(downlinkGetSirenFastWake(SIR));
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "0");
    CHECK(!downlinkGetSirenFastWake(SIR));
    // other payloads change nothing
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "ON");
    const char* const bad[] = {"on", "off", "true", "2", "", "ONN", "{\"state\":\"OFF\"}"};
    for (const char* p : bad) {
        msg(topicOf("verisure", SIR, "siren/fast_wake/set"), p);
        CHECK(downlinkGetSirenFastWake(SIR));
    }
}

TEST(mqtt_siren_fast_wake_bad_device_ids) {
    const char* const bad[] = {"2S5F000", "2S5F00011", "2S5F00-1", "2NCE0001" /* a camera */, "ABCD0001", ""};
    for (const char* d : bad) {
        setup();
        msg(std::string("verisure/") + d + "/siren/fast_wake/set", "ON");
        CHECK(!downlinkGetSirenFastWake(d));
        CHECK(!downlinkGetSirenFastWake(SIR));
    }
}

TEST(mqtt_siren_fast_wake_off_wakes_a_siren_that_has_it_on) {
    setup();
    g_recPresent = true;
    g_rec.lastTelem.fastWakeState = 2;                         // the siren reports fast_wake ON
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "OFF");
    CHECK_EQ(g_wakes, 1);
    CHECK_STR(g_wakeId, SIR);

    setup();                                                   // reports OFF / unknown: no wake
    g_recPresent = true;
    g_rec.lastTelem.fastWakeState = 1;
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "OFF");
    g_rec.lastTelem.fastWakeState = 0;
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "OFF");
    CHECK_EQ(g_wakes, 0);

    setup();                                                   // ON never wakes; an unknown siren neither
    g_recPresent = true;
    g_rec.lastTelem.fastWakeState = 2;
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "ON");
    CHECK_EQ(g_wakes, 0);
    g_recPresent = false;
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "OFF");
    CHECK_EQ(g_wakes, 0);
}

TEST(mqtt_siren_fast_wake_off_no_wake_when_wake_budget_is_used_up) {
    setup();
    g_recPresent = true;
    g_rec.lastTelem.fastWakeState = 2;
    int guard = 0;
    // the band 54 budget is 360 s per hour and a wake costs 3.335 ms: ~108k wakes
    while (dutyCycleAllowGwWake((uint32_t)millis()) && guard++ < 200000) dutyCycleRecordGwWakeTx((uint32_t)millis());
    REQUIRE(!dutyCycleAllowGwWake((uint32_t)millis()));
    msg(topicOf("verisure", SIR, "siren/fast_wake/set"), "OFF");
    CHECK_EQ(g_wakes, 0);
    CHECK(!downlinkGetSirenFastWake(SIR));                     // the new setting (OFF) is applied anyway
}

/* ---- siren/set ------------------------------------------------------------------------------- */

TEST(mqtt_siren_plain_payloads) {
    Siren s = siren("ON");
    CHECK_EQ(s.cmd, DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(s.dur(), 60);
    CHECK_EQ(s.tone(), 0);
    s = siren(" 1 ");
    CHECK_EQ(s.cmd, DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(s.dur(), 60);
    CHECK_EQ(siren("OFF").cmd, DOWNLINK_CMD_SIREN_OFF);
    CHECK_EQ(siren("0").cmd, DOWNLINK_CMD_SIREN_OFF);
    const char* const bad[] = {"", "on", "off", "yes", "2", "ONN", "ON,60", "state=ON", "[\"ON\"]", "null"};
    for (const char* p : bad) CHECK_EQ(siren(p).cmd, 0);
}

TEST(mqtt_siren_json_state) {
    CHECK_EQ(siren("{\"state\":\"ON\"}").cmd, DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(siren("{\"state\":\"on\"}").cmd, DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(siren("{\"state\":\"OFF\"}").cmd, DOWNLINK_CMD_SIREN_OFF);
    CHECK_EQ(siren("{\"state\":\"off\"}").cmd, DOWNLINK_CMD_SIREN_OFF);
    CHECK_EQ(siren("{ \"state\" : \"ON\" }").cmd, DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(siren("{\"state\":\"On\"}").cmd, 0);
    CHECK_EQ(siren("{\"state\":\"MAYBE\"}").cmd, 0);
    CHECK_EQ(siren("{\"state\":\"\"}").cmd, 0);
    CHECK_EQ(siren("{\"state\":1}").cmd, 0);
    CHECK_EQ(siren("{}").cmd, 0);
    CHECK_EQ(siren("{\"tone\":\"chime\"}").cmd, 0);            // a state is required
    CHECK_EQ(siren("{\"duration\":30}").cmd, 0);
    CHECK_EQ(siren("{").cmd, 0);
}

TEST(mqtt_siren_json_tone) {
    Siren s = siren("{\"state\":\"ON\",\"tone\":\"alarm\"}");
    CHECK_EQ(s.tone(), 0);
    CHECK_EQ(s.dur(), 60);
    const char* const names[] = {"alarm", "ding_dong", "chime", "double_beep", "beep", "tone"};
    for (int i = 1; i < 6; i++) {
        s = siren(std::string("{\"state\":\"ON\",\"tone\":\"") + names[i] + "\"}");
        CHECK_EQ(s.cmd, DOWNLINK_CMD_SIREN_ON);
        CHECK_EQ(s.tone(), i);
        CHECK_EQ(s.dur(), 0);                                  // natural one-shot duration
    }
    s = siren("{\"state\":\"ON\",\"tone\":\"nonsense\"}");     // unknown tone name: the alarm tone
    CHECK_EQ(s.cmd, DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(s.tone(), 0);
    CHECK_EQ(s.dur(), 60);
    s = siren("{\"state\":\"ON\",\"tone\":\"Chime\"}");        // names are case sensitive
    CHECK_EQ(s.tone(), 0);
    s = siren("{\"state\":\"OFF\",\"tone\":\"chime\"}");
    CHECK_EQ(s.cmd, DOWNLINK_CMD_SIREN_OFF);
}

TEST(mqtt_siren_json_duration) {
    Siren s = siren("{\"state\":\"ON\",\"duration\":30}");
    CHECK_EQ(s.dur(), 30);
    CHECK_EQ(s.tone(), 0);
    s = siren("{\"state\":\"ON\",\"tone\":\"beep\",\"duration\":30}");
    CHECK_EQ(s.dur(), 30);
    CHECK_EQ(s.tone(), 4);
    s = siren("{\"state\":\"ON\",\"duration\":0}");            // alarm tone: default 60 s
    CHECK_EQ(s.dur(), 60);
    s = siren("{\"state\":\"ON\",\"tone\":\"chime\",\"duration\":0}");   // other tones: natural duration
    CHECK_EQ(s.dur(), 0);
    s = siren("{\"state\":\"ON\",\"duration\":180}");
    CHECK_EQ(s.dur(), 180);
    s = siren("{\"state\":\"ON\",\"duration\":181}");
    CHECK_EQ(s.dur(), 180);
    s = siren("{\"state\":\"ON\",\"duration\":500}");
    CHECK_EQ(s.dur(), 180);
    s = siren("{\"state\":\"ON\",\"duration\":99999999999999999999}");   // no overflow
    CHECK_EQ(s.dur(), 180);
    s = siren("{ \"state\" : \"ON\" , \"duration\" : 45 }");
    CHECK_EQ(s.dur(), 45);
    s = siren("{\"duration\":45,\"state\":\"ON\"}");
    CHECK_EQ(s.dur(), 45);
    s = siren("{\"state\":\"ON\",\"duration\":null}");
    CHECK_EQ(s.cmd, DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(s.dur(), 60);
    s = siren("{\"state\":\"ON\",\"tone\":\"chime\",\"duration\":null}");
    CHECK_EQ(s.dur(), 0);
    s = siren("{\"state\":\"ON\",\"duration\":null }");
    CHECK_EQ(s.cmd, DOWNLINK_CMD_SIREN_ON);
}

TEST(mqtt_siren_json_bad_duration_is_refused) {
    const char* const bad[] = {
        "{\"state\":\"ON\",\"duration\":\"30\"}",     // quoted
        "{\"state\":\"ON\",\"duration\":-5}",
        "{\"state\":\"ON\",\"duration\":abc}",
        "{\"state\":\"ON\",\"duration\":30x}",
        "{\"state\":\"ON\",\"duration\":3 0}",
        "{\"state\":\"ON\",\"duration\":nullx}",
        "{\"state\":\"ON\",\"duration\":true}",
        "{\"state\":\"ON\",\"duration\":",             // value missing
        "{\"state\":\"ON\",\"duration\"",              // no colon
        "{\"state\":\"ON\",\"duration\":30.5}",
    };
    for (const char* p : bad) CHECK_EQ(siren(p).cmd, 0);
}

TEST(mqtt_siren_bad_device_ids_and_topics) {
    const char* const bad[] = {"2S5F000", "2S5F00011", "2S5F00-1", "2NCE0001" /* a camera */, "ABCD0001", ""};
    for (const char* d : bad) {
        setup();
        msg(std::string("verisure/") + d + "/siren/set", "ON");
        CHECK_EQ(pendingCmd(d), 0);
        CHECK_EQ(pendingCmd(SIR), 0);
    }
    setup();
    msg("verisure/siren/set", "ON");
    msg("verisure/2S5F0001siren/set", "ON");
    msg("verisure/2S5F0001/siren/set/x", "ON");
    msg("verisure/2S5F0001/siren", "ON");
    CHECK_EQ(pendingCmd(SIR), 0);
}

TEST(mqtt_siren_on_wakes_only_with_fast_wake_enabled) {
    setup();
    msg(topicOf("verisure", SIR, "siren/set"), "ON");
    CHECK_EQ(g_wakes, 0);                                      // fast_wake off (default)

    setup();
    downlinkSetSirenFastWake(SIR, true);
    msg(topicOf("verisure", SIR, "siren/set"), "ON");
    CHECK_EQ(g_wakes, 1);
    CHECK_STR(g_wakeId, SIR);
    msg(topicOf("verisure", SIR, "siren/set"), "garbage");      // refused: no second wake
    CHECK_EQ(g_wakes, 1);
}

TEST(mqtt_unrelated_and_bad_input_never_publishes_or_queues) {
    setup();
    const char* const topics[] = {"verisure/gateway/state", "verisure/2NCE0001/state", "verisure/2NCE0001/image",
                                  "verisure/status", "verisure/+/picture/set", "verisure/#"};
    for (const char* t : topics) msg(t, "D1");
    msg(topicOf("verisure", CAM, "picture/set"), "D1" + std::string(200, '!'));
    CHECK(s_mqttClient.published.empty());
    CHECK(!downlinkArmed());
    CHECK_EQ(pendingCmd(CAM), 0);
    CHECK_EQ(g_wakes, 0);
}

/* ---- camera picture publish (streaming, retained) ------------------------------------------- */

TEST(mqtt_camera_image_streams_the_whole_picture_retained) {
    setup("verisure");
    std::vector<uint8_t> jpg(2500);                    // three 1024-byte write() pieces
    for (size_t i = 0; i < jpg.size(); i++) jpg[i] = (uint8_t)(i * 7);
    CHECK(!mqttPublishCameraImage(CAM, jpg.data(), jpg.size()));   // not connected
    CHECK(PubSubClient::hostStreamTopic.empty());

    PubSubClient::hostConnected = true;
    const unsigned long feeds = hostWdtFeeds();
    CHECK(mqttPublishCameraImage(CAM, jpg.data(), jpg.size()));
    CHECK_STR(PubSubClient::hostStreamTopic.c_str(), "verisure/2NCE0001/image");
    CHECK_EQ(PubSubClient::hostStreamLen, 2500u);
    CHECK(PubSubClient::hostStreamRetained);
    CHECK(PubSubClient::hostStream == jpg);
    CHECK(hostWdtFeeds() - feeds >= 3);                // the loop watchdog is fed per piece
    CHECK(!mqttPublishCameraImage(CAM, nullptr, 10));
    CHECK(!mqttPublishCameraImage(CAM, jpg.data(), 0));
    PubSubClient::hostReset();
}

TEST(mqtt_camera_image_reports_a_failed_or_short_stream) {
    setup("verisure");
    const uint8_t jpg[] = {0xFF, 0xD8, 0x00, 0xFF, 0xD9};
    PubSubClient::hostConnected = true;
    PubSubClient::hostBeginOk = false;                 // the broker refused the publish header
    CHECK(!mqttPublishCameraImage(CAM, jpg, sizeof(jpg)));
    CHECK(PubSubClient::hostStream.empty());
    PubSubClient::hostBeginOk = true;
    PubSubClient::hostWriteShort = true;               // the socket took less than offered
    CHECK(!mqttPublishCameraImage(CAM, jpg, sizeof(jpg)));
    PubSubClient::hostWriteShort = false;
    PubSubClient::hostEndOk = false;                   // the final flush failed
    CHECK(!mqttPublishCameraImage(CAM, jpg, sizeof(jpg)));
    PubSubClient::hostReset();
}

/* ---- smoke/play/set, smoke/stop, smoke/fast_wake/set ----------------------------------------- */

TEST(mqtt_smoke_play_numeric_and_named_tones) {
    setup();
    g_recPresent = true;
    g_rec.active = true;
    g_rec.lastTelem.isSmoke = true;

    for (int id = 1; id <= 14; id++) {
        downlinkInit();
        msg(topicOf("verisure", SMK, "smoke/play/set"), std::to_string(id));
        SmokeCmd sc = pendingSmoke(SMK);
        CHECK_EQ(sc.cmd, DOWNLINK_CMD_SMOKE_PLAY);
        CHECK_EQ(sc.sound, id);
        CHECK_EQ(sc.repeats, 1);
        CHECK_EQ(sc.interval, 2);
    }

    const struct { const char* name; uint8_t id; } tones[] = {
        {"smoke_alarm", 1}, {"smoke_other_room", 2}, {"check_detector", 3}, {"check_other_room", 4},
        {"chirp_3x", 5}, {"test_ok", 8}, {"gas_alarm", 9}, {"chirp", 11}, {"soft_tone", 12},
        {"chirp_2x", 13},
    };
    for (const auto& t : tones) {
        downlinkInit();
        msg(topicOf("verisure", SMK, "smoke/play/set"), t.name);
        SmokeCmd sc = pendingSmoke(SMK);
        CHECK_EQ(sc.cmd, DOWNLINK_CMD_SMOKE_PLAY);
        CHECK_EQ(sc.sound, t.id);
        CHECK_EQ(sc.repeats, 1);
        CHECK_EQ(sc.interval, 2);
    }

    const char* const bad[] = {"", "0", "15", "-1", "11x", "CHIRP", "unknown", "OFF"};
    for (const char* p : bad) {
        downlinkInit();
        msg(topicOf("verisure", SMK, "smoke/play/set"), p);
        CHECK_EQ(pendingSmoke(SMK).cmd, 0);
    }
}

TEST(mqtt_smoke_play_json_and_stop) {
    setup();
    g_recPresent = true;
    g_rec.active = true;
    g_rec.lastTelem.isSmoke = true;

    msg(topicOf("verisure", SMK, "smoke/play/set"), "{\"sound\":2,\"repeats\":4,\"interval\":2}");
    SmokeCmd sc = pendingSmoke(SMK);
    CHECK_EQ(sc.cmd, DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(sc.sound, 2);
    CHECK_EQ(sc.repeats, 4);
    CHECK_EQ(sc.interval, 2);

    downlinkInit();
    msg(topicOf("verisure", SMK, "smoke/play/set"), "{\"tone\":\"chirp_3x\",\"repeats\":10,\"interval\":1}");
    sc = pendingSmoke(SMK);
    CHECK_EQ(sc.cmd, DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(sc.sound, 5);
    CHECK_EQ(sc.repeats, 10);
    CHECK_EQ(sc.interval, 1);

    // Clamping upper/lower repeats & interval
    downlinkInit();
    msg(topicOf("verisure", SMK, "smoke/play/set"), "{\"sound\":8,\"repeats\":0,\"interval\":999}");
    sc = pendingSmoke(SMK);
    CHECK_EQ(sc.cmd, DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(sc.sound, 8);
    CHECK_EQ(sc.repeats, 1);
    CHECK_EQ(sc.interval, 60);

    // {"state":"OFF"} stops and mutes
    downlinkInit();
    g_muted.clear();
    msg(topicOf("verisure", SMK, "smoke/play/set"), "{\"state\":\"OFF\"}");
    CHECK_EQ(pendingSmoke(SMK).cmd, DOWNLINK_CMD_SMOKE_STOP);
    REQUIRE(g_muted.size() == 1);
    CHECK_STR(g_muted[0], SMK);

    const char* const badJson[] = {
        "{}", "{\"repeats\":4}", "{\"sound\":0}", "{\"sound\":15}", "{\"tone\":\"bad\"}",
        "{\"state\":\"MAYBE\",\"sound\":2}", "{\"sound\":\"x\"}",
    };
    for (const char* p : badJson) {
        downlinkInit();
        msg(topicOf("verisure", SMK, "smoke/play/set"), p);
        CHECK_EQ(pendingSmoke(SMK).cmd, 0);
    }
}

TEST(mqtt_smoke_stop_and_fast_wake) {
    setup();
    g_recPresent = true;
    g_rec.active = true;
    g_rec.lastTelem.isSmoke = true;
    g_rec.lastTelem.fastWakeState = 2;

    // fast_wake OFF -> persists and wakes if detector currently has fastWakeState == 2
    msg(topicOf("verisure", SMK, "smoke/fast_wake/set"), "ON");
    CHECK(downlinkGetSmokeFastWake(SMK));
    CHECK_EQ(g_wakes, 0);
    msg(topicOf("verisure", SMK, "smoke/fast_wake/set"), "OFF");
    CHECK(!downlinkGetSmokeFastWake(SMK));
    CHECK_EQ(g_wakes, 1);
    CHECK_STR(g_wakeId, SMK);

    // smoke/stop with fast_wake ON mutes, queues STOP, and wakes
    g_wakes = 0;
    msg(topicOf("verisure", SMK, "smoke/fast_wake/set"), "1");
    msg(topicOf("verisure", SMK, "smoke/stop"), "STOP");
    CHECK_EQ(pendingSmoke(SMK).cmd, DOWNLINK_CMD_SMOKE_STOP);
    CHECK_EQ(g_wakes, 1);
    REQUIRE(g_muted.size() == 1);
    CHECK_STR(g_muted[0], SMK);
}

TEST(mqtt_smoke_eligibility_checks) {
    // Camera and siren IDs are rejected on all smoke topics
    setup();
    for (const char* id : {CAM, SIR}) {
        msg(topicOf("verisure", id, "smoke/fast_wake/set"), "ON");
        CHECK(!downlinkGetSmokeFastWake(id));
        msg(topicOf("verisure", id, "smoke/play/set"), "11");
        msg(topicOf("verisure", id, "smoke/stop"), "STOP");
        CHECK_EQ(pendingSmoke(id).cmd, 0);
    }

    // Known non-smoke device (door sensor) is rejected even on fast_wake/set
    setup();
    g_recPresent = true;
    g_rec.active = true;
    g_rec.lastTelem.isSmoke = false;
    msg(topicOf("verisure", "2JHL0001", "smoke/fast_wake/set"), "ON");
    CHECK(!downlinkGetSmokeFastWake("2JHL0001"));
    msg(topicOf("verisure", "2JHL0001", "smoke/play/set"), "11");
    CHECK_EQ(pendingSmoke("2JHL0001").cmd, 0);

    // Unknown device (rec == nullptr): fast_wake/set allowed; play/stop allowed ONLY when fast_wake is true
    setup();
    g_recPresent = false;
    msg(topicOf("verisure", SMK, "smoke/play/set"), "11");
    msg(topicOf("verisure", SMK, "smoke/stop"), "STOP");
    CHECK_EQ(pendingSmoke(SMK).cmd, 0);

    msg(topicOf("verisure", SMK, "smoke/fast_wake/set"), "ON");
    CHECK(downlinkGetSmokeFastWake(SMK));
    msg(topicOf("verisure", SMK, "smoke/play/set"), "11");
    CHECK_EQ(pendingSmoke(SMK).cmd, DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(g_wakes, 1);

    msg(topicOf("verisure", SMK, "smoke/stop"), "STOP");
    CHECK_EQ(pendingSmoke(SMK).cmd, DOWNLINK_CMD_SMOKE_STOP);
    CHECK_EQ(g_wakes, 2);
}

TEST(mqtt_smoke_discovery_publishes_controls) {
    setup();
    s_numDiscovered = 0;
    PubSubClient::hostConnected = true;
    VerisureTelemetry t = {};
    strcpy(t.deviceId, SMK);
    t.isSmoke = true;
    t.valid = true;
    mqttPublishTelemetry(t);

    bool sawPlaying = false, sawFw = false, sawStop = false, sawChirp = false, sawLang = false;
    for (const auto& kv : s_mqttClient.published) {
        if (kv.first == "homeassistant/binary_sensor/verisure_5MKE0001_playing/config") sawPlaying = true;
        if (kv.first == "homeassistant/switch/verisure_5MKE0001_fast_wake/config") sawFw = true;
        if (kv.first == "homeassistant/button/verisure_5MKE0001_smoke_stop/config") sawStop = true;
        if (kv.first == "homeassistant/button/verisure_5MKE0001_smoke_chirp/config") sawChirp = true;
        if (kv.first == "homeassistant/select/verisure_5MKE0001_language/config") sawLang = true;
    }
    CHECK(sawPlaying);
    CHECK(sawFw);
    CHECK(sawStop);
    CHECK(sawChirp);
    CHECK(sawLang);
    PubSubClient::hostReset();
}

TEST(mqtt_smoke_language_set_and_play_json_override) {
    setup();
    PubSubClient::hostConnected = true;
    g_recPresent = true;
    g_rec.active = true;
    strcpy(g_rec.lastTelem.deviceId, SMK);
    g_rec.lastTelem.isSmoke = true;
    g_rec.lastTelem.valid = true;

    // Valid name/numeric language/set updates NVS, triggers zero WOR wakes, republishes state
    msg(topicOf("verisure", SMK, "smoke/language/set"), "German");
    CHECK_EQ(downlinkGetSmokeLanguage(SMK), 7);
    CHECK_EQ(g_wakes, 0);
    REQUIRE(!s_mqttClient.published.empty());
    CHECK_STR(s_mqttClient.published.back().first.c_str(), "verisure/5MKE0001/state");
    CHECK(s_mqttClient.published.back().second.find("\"language\":\"German\"") != std::string::npos);

    s_mqttClient.published.clear();
    msg(topicOf("verisure", SMK, "smoke/language/set"), " 0 ");
    CHECK_EQ(downlinkGetSmokeLanguage(SMK), 0);
    CHECK_EQ(g_wakes, 0);
    REQUIRE(!s_mqttClient.published.empty());
    CHECK(s_mqttClient.published.back().second.find("\"language\":\"English\"") != std::string::npos);

    s_mqttClient.published.clear();
    msg(topicOf("verisure", SMK, "smoke/language/set"), "chinese");
    CHECK_EQ(downlinkGetSmokeLanguage(SMK), 15);
    REQUIRE(!s_mqttClient.published.empty());
    CHECK(s_mqttClient.published.back().second.find("\"language\":\"Chinese\"") != std::string::npos);

    // Invalid payloads do not change language or publish
    const char* const badLang[] = {"", "-1", "16", "1.5", "1x", "Klingon"};
    for (const char* p : badLang) {
        s_mqttClient.published.clear();
        msg(topicOf("verisure", SMK, "smoke/language/set"), p);
        CHECK_EQ(downlinkGetSmokeLanguage(SMK), 15);
        CHECK(s_mqttClient.published.empty());
        CHECK_EQ(g_wakes, 0);
    }

    // Eligibility: rejects camera, siren, and known non-smoke door sensor
    for (const char* id : {CAM, SIR}) {
        msg(topicOf("verisure", id, "smoke/language/set"), "English");
        CHECK_EQ(downlinkGetSmokeLanguage(id), DOWNLINK_SMOKE_DEFAULT_LANG);
    }
    g_rec.lastTelem.isSmoke = false;
    strcpy(g_rec.lastTelem.deviceId, "2JHL0001");
    msg(topicOf("verisure", "2JHL0001", "smoke/language/set"), "English");
    CHECK_EQ(downlinkGetSmokeLanguage("2JHL0001"), DOWNLINK_SMOKE_DEFAULT_LANG);

    // Restore smoke record for play/set tests; configure NVS lang=7 and fast_wake=ON
    strcpy(g_rec.lastTelem.deviceId, SMK);
    g_rec.lastTelem.isSmoke = true;
    downlinkSetSmokeLanguage(SMK, 7);
    downlinkSetSmokeFastWake(SMK, true);

    // Omitted and null resolve to NVS (7)
    downlinkInit();
    g_wakes = 0;
    msg(topicOf("verisure", SMK, "smoke/play/set"), "{\"sound\":2}");
    SmokeCmd sc = pendingSmoke(SMK);
    CHECK_EQ(sc.cmd, DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(sc.lang, 7);
    CHECK_EQ(g_wakes, 1);

    downlinkInit();
    g_wakes = 0;
    msg(topicOf("verisure", SMK, "smoke/play/set"), "{\"sound\":2,\"language\":null}");
    sc = pendingSmoke(SMK);
    CHECK_EQ(sc.cmd, DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(sc.lang, 7);

    // Explicit integer, stringified integer, and name override without altering NVS
    downlinkInit();
    msg(topicOf("verisure", SMK, "smoke/play/set"), "{\"sound\":2,\"language\":0}");
    CHECK_EQ(pendingSmoke(SMK).lang, 0);
    downlinkInit();
    msg(topicOf("verisure", SMK, "smoke/play/set"), "{\"sound\":2,\"language\":\"14\"}");
    CHECK_EQ(pendingSmoke(SMK).lang, 14);
    downlinkInit();
    msg(topicOf("verisure", SMK, "smoke/play/set"), "{\"sound\":2,\"language\":\"French\"}");
    CHECK_EQ(pendingSmoke(SMK).lang, 6);
    CHECK_EQ(downlinkGetSmokeLanguage(SMK), 7);

    // Invalid "language" in JSON rejects whole command (no queue, no wake)
    const char* const badPlayLang[] = {
        "{\"sound\":2,\"language\":-1}",
        "{\"sound\":2,\"language\":16}",
        "{\"sound\":2,\"language\":1.5}",
        "{\"sound\":2,\"language\":\"1x\"}",
        "{\"sound\":2,\"language\":true}",
        "{\"sound\":2,\"language\":\"\"}",
        "{\"sound\":2,\"language\":\"bad\"}",
    };
    for (const char* p : badPlayLang) {
        downlinkInit();
        g_wakes = 0;
        msg(topicOf("verisure", SMK, "smoke/play/set"), p);
        CHECK_EQ(pendingSmoke(SMK).cmd, 0);
        CHECK_EQ(g_wakes, 0);
    }
    PubSubClient::hostReset();
}

TEST(mqtt_svk_discovery_and_reannounce) {
    setup();
    s_mqttClient.hostConnected = true;

    VerisureTelemetry t = {};
    strcpy(t.deviceId, "2F48ZCN4");
    t.isSvk = true;
    t.rawP0 = 0x54;
    t.rawP1 = 0x01;
    t.batteryPct = 100;
    t.batteryMv = 4500;
    t.rssi = -48;
    t.counter = 1;
    t.valid = true;

    mqttPublishTelemetry(t);

    bool clearedContact = false, clearedVib = false;
    bool pubLastEvent = false, pubKeypadStatus = false, pubState = false;
    for (const auto& kv : s_mqttClient.published) {
        if (kv.first == "homeassistant/binary_sensor/verisure_2F48ZCN4_contact/config" && kv.second.empty())
            clearedContact = true;
        if (kv.first == "homeassistant/binary_sensor/verisure_2F48ZCN4_vibration/config" && kv.second.empty())
            clearedVib = true;
        if (kv.first == "homeassistant/sensor/verisure_2F48ZCN4_last_event/config" &&
            kv.second.find("GW-SVK (Siren Voice Keypad)") != std::string::npos)
            pubLastEvent = true;
        if (kv.first == "homeassistant/sensor/verisure_2F48ZCN4_keypad_status/config" &&
            kv.second.find("keypad_status") != std::string::npos)
            pubKeypadStatus = true;
        if (kv.first == "verisure/2F48ZCN4/state" &&
            kv.second.find("\"last_event\":\"poll\"") != std::string::npos)
            pubState = true;
    }
    CHECK(clearedContact);
    CHECK(clearedVib);
    CHECK(pubLastEvent);
    CHECK(pubKeypadStatus);
    CHECK(pubState);

    // Second SVK telemetry does not re-publish discovery
    s_mqttClient.published.clear();
    t.rawP0 = 0x55;
    t.rawP1 = 0x06;
    t.counter = 2;
    mqttPublishTelemetry(t);
    CHECK_EQ(s_mqttClient.published.size(), 1u);
    CHECK_STR(s_mqttClient.published[0].first, "verisure/2F48ZCN4/state");
    CHECK(s_mqttClient.published[0].second.find("\"last_event\":\"status\"") != std::string::npos);

    // Transitioning back to non-SVK clears SVK-only retained topics
    s_mqttClient.published.clear();
    t.isSvk = false;
    t.rawP0 = 0x00;
    t.counter = 3;
    mqttPublishTelemetry(t);
    bool clearedLastEvent = false, clearedKeypadStatus = false;
    for (const auto& kv : s_mqttClient.published) {
        if (kv.first == "homeassistant/sensor/verisure_2F48ZCN4_last_event/config" && kv.second.empty())
            clearedLastEvent = true;
        if (kv.first == "homeassistant/sensor/verisure_2F48ZCN4_keypad_status/config" && kv.second.empty())
            clearedKeypadStatus = true;
    }
    CHECK(clearedLastEvent);
    CHECK(clearedKeypadStatus);

    PubSubClient::hostReset();
}

TEST(mqtt_alarm_panel_set_plain_and_json_with_pin) {
    setup();
    REQUIRE(alarmEngineSetUser(0, "Alice", "1234"));

    // Plain ARM_HOME
    msg("verisure/alarm/panel/set", "ARM_HOME");
    CHECK(downlinkArmed());
    bool sawState = false, sawAttr = false;
    for (const auto& kv : s_mqttClient.published) {
        if (kv.first == "verisure/alarm/panel/state" && kv.second == "armed_home") sawState = true;
        if (kv.first == "verisure/alarm/panel/attributes" &&
            kv.second.find("\"users_configured\":true") != std::string::npos) sawAttr = true;
    }
    CHECK(sawState);
    CHECK(sawAttr);

    // Wrong PIN JSON disarm is rejected
    s_mqttClient.published.clear();
    msg("verisure/alarm/panel/set", "{\"command\":\"DISARM\",\"code\":\"0000\"}");
    CHECK(downlinkArmed());
    CHECK(s_mqttClient.published.empty());

    // Valid PIN JSON disarm succeeds and attributes reflect changed_by = Alice
    msg("verisure/alarm/panel/set", "{\"command\":\"DISARM\",\"code\":\"1234\"}");
    CHECK(!downlinkArmed());
    sawState = false;
    sawAttr = false;
    for (const auto& kv : s_mqttClient.published) {
        if (kv.first == "verisure/alarm/panel/state" && kv.second == "disarmed") sawState = true;
        if (kv.first == "verisure/alarm/panel/attributes" &&
            kv.second.find("\"changed_by\":\"Alice\"") != std::string::npos) sawAttr = true;
    }
    CHECK(sawState);
    CHECK(sawAttr);

    // Plain ARM_AWAY enters arming (default 30s exit delay)
    s_mqttClient.published.clear();
    msg("verisure/alarm/panel/set", "ARM_AWAY");
    sawState = false;
    for (const auto& kv : s_mqttClient.published) {
        if (kv.first == "verisure/alarm/panel/state" && kv.second == "arming") sawState = true;
    }
    CHECK(sawState);

    // Legacy alarm/set OFF is ignored in gateway mode (cannot bypass PIN)
    s_mqttClient.published.clear();
    msg("verisure/alarm/set", "OFF");
    CHECK(s_mqttClient.published.empty());
    AlarmStatus ast = {};
    alarmEngineGetStatus((uint32_t)millis(), &ast);
    CHECK_EQ(ast.state, ALARM_ARMING);

    // Discovery clears legacy switch in gateway mode and publishes it in external mode
    s_mqttClient.published.clear();
    publishAlarmDiscovery("verisure");
    bool clearedLegacySwitch = false, pubPanel = false;
    for (const auto& kv : s_mqttClient.published) {
        if (kv.first == "homeassistant/switch/verisure_gateway_alarm/config" && kv.second.empty())
            clearedLegacySwitch = true;
        if (kv.first == "homeassistant/alarm_control_panel/verisure_gateway_alarm_panel/config" &&
            !kv.second.empty())
            pubPanel = true;
    }
    CHECK(clearedLegacySwitch);
    CHECK(pubPanel);
}
