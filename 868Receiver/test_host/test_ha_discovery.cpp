/**
 * @file test_ha_discovery.cpp
 * @brief Host tests of ha_discovery.cpp and gateway_diag.cpp: the gateway discovery payloads and
 *        the gateway state are valid JSON, the diagnostics entities are complete and the state
 *        carries every value their templates read.
 */

#include "test.h"
#include "ha_discovery.h"
#include "smoke_packet.h"
#include "gateway_diag.h"
#include "image_receiver.h"
#include "mqtt_manager.h"
#include <stdint.h>
#include <map>
#include <string>

/* ---- A small strict JSON parser: validates and collects the top-level members ---------------- */
namespace {
struct Json {
    const char* p;
    bool ok = true;
    std::map<std::string, std::string> top;    // strings unquoted, anything else as raw text

    explicit Json(const char* s) : p(s) {
        ws();
        value(0, nullptr);
        ws();
        if (*p) ok = false;                     // trailing garbage
    }
    void ws() { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++; }
    bool lit(const char* w) {
        size_t n = strlen(w);
        if (strncmp(p, w, n) != 0) return false;
        p += n;
        return true;
    }
    bool str(std::string* out) {
        if (*p != '"') return false;
        p++;
        while (*p && *p != '"') {
            unsigned char c = (unsigned char)*p;
            if (c < 0x20) return false;
            if (c == '\\') {
                p++;
                if (!strchr("\"\\/bfnrtu", *p) || !*p) return false;
                if (*p == 'u') {
                    for (int i = 1; i <= 4; i++) if (!isxdigit((unsigned char)p[i])) return false;
                    p += 4;
                }
            }
            if (out) *out += *p;
            p++;
        }
        if (*p != '"') return false;
        p++;
        return true;
    }
    bool num() {
        const char* s = p;
        if (*p == '-') p++;
        if (!isdigit((unsigned char)*p)) return false;
        if (*p == '0' && isdigit((unsigned char)p[1])) return false;
        while (isdigit((unsigned char)*p)) p++;
        if (*p == '.') { p++; if (!isdigit((unsigned char)*p)) return false; while (isdigit((unsigned char)*p)) p++; }
        if (*p == 'e' || *p == 'E') {
            p++;
            if (*p == '+' || *p == '-') p++;
            if (!isdigit((unsigned char)*p)) return false;
            while (isdigit((unsigned char)*p)) p++;
        }
        return p > s;
    }
    void value(int depth, std::string* out) {
        if (!ok || depth > 16) { ok = false; return; }
        const char* start = p;
        if (*p == '{') {
            p++;
            ws();
            if (*p == '}') { p++; }
            else for (;;) {
                std::string key, val;
                ws();
                if (!str(&key)) { ok = false; return; }
                ws();
                if (*p != ':') { ok = false; return; }
                p++;
                ws();
                value(depth + 1, depth == 0 ? &val : nullptr);
                if (!ok) return;
                if (depth == 0) {
                    if (top.count(key)) { ok = false; return; }   // duplicate member
                    top[key] = val;
                }
                ws();
                if (*p == ',') { p++; continue; }
                if (*p == '}') { p++; break; }
                ok = false;
                return;
            }
        } else if (*p == '[') {
            p++;
            ws();
            if (*p == ']') { p++; }
            else for (;;) {
                ws();
                value(depth + 1, nullptr);
                if (!ok) return;
                ws();
                if (*p == ',') { p++; continue; }
                if (*p == ']') { p++; break; }
                ok = false;
                return;
            }
        } else if (*p == '"') {
            std::string s;
            if (!str(&s)) { ok = false; return; }
            if (out) *out = s;
            return;
        } else if (!(lit("true") || lit("false") || lit("null") || num())) {
            ok = false;
            return;
        }
        if (out) out->assign(start, p - start);
    }
    bool has(const char* k) const { return top.count(k) != 0; }
    std::string get(const char* k) const { auto it = top.find(k); return it == top.end() ? "" : it->second; }
};

GatewayDiagSample sample() {
    GatewayDiagSample s;
    s.uptimeS = 4000000000UL;      // above 2^31: printed unsigned
    s.resetReason = "brownout";
    s.freeHeap = 123456;
    s.minFreeHeap = 98765;
    s.maxAllocHeap = 87654;
    return s;
}

const char* const DIAG_KEYS[] = {
    "uptime", "reset_reason", "free_heap", "min_free_heap", "max_alloc_heap", "rx_crc_ok", "auth_ok", "auth_fail",
    "replay_drop", "pic_stale", "session_full", "last_rejected_id",
};
}  // namespace

/* MQTT_MAX_PACKET_SIZE / setBufferSize(1024): topic, payload and ~10 header bytes must fit */
#define MQTT_BUFFER 1024

TEST(ha_gateway_discovery_payloads_are_valid_json) {
    int n = haDiscoveryGetGatewayEntityCount();
    CHECK_EQ(n, 3 + 11);
    for (int i = 0; i < n; i++) {
        const HaEntityDef* def = haDiscoveryGetGatewayEntityDef(i);
        REQUIRE(def);
        String topic = haDiscoveryBuildGatewayTopic(def);
        String payload = haDiscoveryBuildGatewayPayload(def, "verisure");
        Json j(payload.c_str());
        if (!j.ok) printf("    invalid JSON: %s\n", payload.c_str());
        CHECK(j.ok);
        CHECK(topic.length() + payload.length() + 10 < MQTT_BUFFER);
        CHECK_STR(j.get("unique_id"), std::string("verisure_gateway_") + def->key);
        CHECK_STR(j.get("state_topic"), "verisure/gateway/state");
        CHECK_STR(j.get("entity_category"), "diagnostic");
        CHECK(j.has("device"));
        CHECK(!j.has("expire_after"));
    }
    CHECK(!haDiscoveryGetGatewayEntityDef(n));
    CHECK(!haDiscoveryGetGatewayEntityDef(-1));
}

TEST(ha_gateway_diag_entities_classes) {
    struct Want { const char* key; const char* stateClass; const char* unit; const char* deviceClass; };
    const Want want[] = {
        {"uptime", "total_increasing", "s", "duration"},
        {"reset_reason", "", "", ""},
        {"free_heap", "measurement", "B", "data_size"},
        {"min_free_heap", "measurement", "B", "data_size"},
        {"rx_crc_ok", "total_increasing", "pkts", ""},
        {"auth_ok", "total_increasing", "pkts", ""},
        {"auth_fail", "total_increasing", "pkts", ""},
        {"replay_drop", "total_increasing", "pkts", ""},
        {"pic_stale", "total_increasing", "chunks", ""},
        {"session_full", "total_increasing", "events", ""},
        {"last_rejected_id", "", "", ""},
    };
    for (const Want& w : want) {
        const HaEntityDef* def = nullptr;
        for (int i = 0; i < haDiscoveryGetGatewayEntityCount(); i++) {
            if (strcmp(haDiscoveryGetGatewayEntityDef(i)->key, w.key) == 0) def = haDiscoveryGetGatewayEntityDef(i);
        }
        if (!def) printf("    missing entity %s\n", w.key);
        REQUIRE(def);
        Json j(haDiscoveryBuildGatewayPayload(def, "verisure").c_str());
        REQUIRE(j.ok);
        CHECK_STR(j.get("state_class"), w.stateClass);
        CHECK_STR(j.get("unit_of_measurement"), w.unit);
        CHECK_STR(j.get("device_class"), w.deviceClass);
        CHECK_STR(j.get("value_template"), std::string("{{ value_json.") + w.key + " }}");
    }
}

TEST(ha_gateway_state_has_every_template_value) {
    g_gatewayDiag.rxCrcOk = 4294967295UL;
    g_gatewayDiag.authOk = 7;
    g_gatewayDiag.authFail = 2;
    gatewayDiagNoteRejected("2K79A65A");
    String state = haStateBuildGatewayPayload(-98, 0x0D, 42, 3, sample());
    Json j(state.c_str());
    if (!j.ok) printf("    invalid JSON: %s\n", state.c_str());
    REQUIRE(j.ok);
    CHECK(state.length() < MQTT_BUFFER - 64);
    // every gateway entity reads a member of this state
    for (int i = 0; i < haDiscoveryGetGatewayEntityCount(); i++) {
        const char* key = haDiscoveryGetGatewayEntityDef(i)->key;
        if (!j.has(key)) printf("    state lacks %s\n", key);
        CHECK(j.has(key));
    }
    CHECK_STR(j.get("uptime"), "4000000000");
    CHECK_STR(j.get("reset_reason"), "brownout");
    CHECK_STR(j.get("free_heap"), "123456");
    CHECK_STR(j.get("min_free_heap"), "98765");
    CHECK_STR(j.get("max_alloc_heap"), "87654");
    CHECK_STR(j.get("rx_crc_ok"), "4294967295");
    CHECK_STR(j.get("auth_ok"), "7");
    CHECK_STR(j.get("auth_fail"), "2");
    CHECK_STR(j.get("replay_drop"), "0");
    CHECK_STR(j.get("last_rejected_id"), "2K79A65A");
    CHECK_STR(j.get("packets"), "42");
}

TEST(ha_ups_entities_match_the_state) {
    UpsStatus ups = {true, false, true, 330, 3590, 8};
    String state = haStateBuildGatewayPayload(-98, 0x0D, 4294967295UL, 32, sample(), &ups);
    Json j(state.c_str());
    REQUIRE(j.ok);
    CHECK(state.length() < MQTT_BUFFER - 64);
    CHECK_STR(j.get("mains_power"), "OFF");
    CHECK_STR(j.get("ups_battery"), "8");
    CHECK_STR(j.get("ups_battery_mv"), "3590");
    CHECK_STR(j.get("ups_low_battery"), "ON");
    const UpsStatus none = {};
    Json jn(haStateBuildGatewayPayload(-98, 0x0D, 42, 3, sample(), &none).c_str());
    REQUIRE(jn.ok);
    int n = haDiscoveryGetUpsEntityCount();
    CHECK_EQ(n, 4);
    for (int i = 0; i < n; i++) {
        const HaEntityDef* def = haDiscoveryGetUpsEntityDef(i);
        REQUIRE(def);
        String topic = haDiscoveryBuildGatewayTopic(def);
        String payload = haDiscoveryBuildGatewayPayload(def, "verisure");
        Json d(payload.c_str());
        REQUIRE(d.ok);
        CHECK(topic.length() + payload.length() + 10 < MQTT_BUFFER);
        CHECK(j.has(def->key));
        CHECK_STR(jn.get(def->key), "null");
        CHECK_STR(d.get("payload_on"), def->plOn ? "ON" : "");
    }
    CHECK(!haDiscoveryGetUpsEntityDef(n));
    CHECK(!haDiscoveryGetUpsEntityDef(-1));
    // a board without UPS support does not mention it
    CHECK(!Json(haStateBuildGatewayPayload(-98, 0x0D, 42, 3, sample()).c_str()).has("mains_power"));
}

TEST(ha_tamper_entities_match_the_state) {
    const UpsStatus ups = {true, false, true, 330, 3590, 100};
    const TamperStatus tamper = {true, true, true, false};
    const TamperStatus unknown = {};
    String state = haStateBuildGatewayPayload(-98, 0x0D, 4294967295UL, 32, sample(), &ups, &tamper);
    CHECK(state.length() < MQTT_BUFFER - 64);
    Json j(state.c_str());
    Json ju(haStateBuildGatewayPayload(-98, 0x0D, 42, 3, sample(), &ups, &unknown).c_str());
    REQUIRE(j.ok);
    REQUIRE(ju.ok);
    CHECK_STR(j.get("cover_tamper"), "ON");
    CHECK_STR(j.get("wall_tamper"), "OFF");
    const int n = haDiscoveryGetTamperEntityCount();
    CHECK_EQ(n, 2);
    for (int i = 0; i < n; i++) {
        const HaEntityDef* def = haDiscoveryGetTamperEntityDef(i);
        REQUIRE(def);
        String payload = haDiscoveryBuildGatewayPayload(def, "verisure");
        Json d(payload.c_str());
        REQUIRE(d.ok);
        CHECK(haDiscoveryBuildGatewayTopic(def).length() + payload.length() + 10 < MQTT_BUFFER);
        CHECK_STR(ju.get(def->key), "null");
        CHECK_STR(d.get("device_class"), "tamper");
    }
    CHECK(!haDiscoveryGetTamperEntityDef(n));
    CHECK(!haDiscoveryGetTamperEntityDef(-1));
    // a board without the switches does not mention them
    CHECK(!Json(haStateBuildGatewayPayload(-98, 0x0D, 42, 3, sample(), &ups).c_str()).has("cover_tamper"));
}

TEST(diag_json_without_rejected_id_is_null) {
    String s = "{";
    gatewayDiagAppendJson(s, sample());
    s += "}";
    Json j(s.c_str());
    REQUIRE(j.ok);
    CHECK_STR(j.get("last_rejected_id"), "null");
    for (const char* k : DIAG_KEYS) CHECK(j.has(k));
    CHECK_EQ(j.top.size(), sizeof(DIAG_KEYS) / sizeof(DIAG_KEYS[0]));
}

TEST(diag_rejected_id_only_alphanumeric) {
    gatewayDiagNoteRejected("ABCD1234");
    CHECK_STR(g_gatewayDiag.lastRejectedId, "ABCD1234");
    gatewayDiagNoteRejected("AB\"D1234");     // would break the JSON: not taken
    gatewayDiagNoteRejected("ABC");           // short
    gatewayDiagNoteRejected(nullptr);
    CHECK_STR(g_gatewayDiag.lastRejectedId, "ABCD1234");
    gatewayDiagNoteRejected("ZZZZ9999XYZ");   // only the first 8 characters
    CHECK_STR(g_gatewayDiag.lastRejectedId, "ZZZZ9999");
}

TEST(json_checker_rejects_bad_json) {
    CHECK(!Json("{\"a\":1,}").ok);
    CHECK(!Json("{\"a\":1 \"b\":2}").ok);
    CHECK(!Json("{\"a\":\"x\"\"}").ok);
    CHECK(!Json("{\"a\":01}").ok);
    CHECK(!Json("{\"a\":1,\"a\":2}").ok);
    CHECK(Json("{\"a\":[1,{\"b\":null}],\"c\":\"\\\"\"}").ok);
}

TEST(mqtt_camera_image_length_guard) {
    CHECK(!mqttCameraImageLengthOk(23, 0));
    CHECK(!mqttCameraImageLengthOk(0, 0));

    // "verisure/2NCEKS3T/image" (23 B): 2 + 23 + 65510 = 65535 (max uint16_t)
    CHECK(mqttCameraImageLengthOk(23, 65510));
    CHECK(!mqttCameraImageLengthOk(23, 65511));
    CHECK(!mqttCameraImageLengthOk(23, MAX_IMAGE_SIZE));

    // Max 32-char base topic (".../2NCEKS3T/image" = 47 B): 2 + 47 + 65486 = 65535
    CHECK(mqttCameraImageLengthOk(47, 65486));
    CHECK(!mqttCameraImageLengthOk(47, 65487));

    // Topic/payload extremes and wrap-around safety
    CHECK(!mqttCameraImageLengthOk(65534, 1));
    CHECK(!mqttCameraImageLengthOk(65533, 1));
    CHECK(mqttCameraImageLengthOk(65532, 1));
    CHECK(!mqttCameraImageLengthOk(23, SIZE_MAX));
    CHECK(!mqttCameraImageLengthOk(0, SIZE_MAX));
}

TEST(ha_siren_discovery_and_state_payload) {
    CHECK(haIsSirenSensor("2S5F554X"));
    CHECK(!haIsSirenSensor("2JHL2MVN"));
    CHECK(!haIsSirenSensor("2NCEKS3T"));
    CHECK(!haIsSirenSensor(nullptr));

    int count = haDiscoveryGetSirenEntityCount();
    CHECK_EQ(count, 5);
    CHECK(!haDiscoveryGetSirenEntityDef(-1));
    CHECK(!haDiscoveryGetSirenEntityDef(count));

    bool sawTempEntity = false;
    for (int i = 0; i < count; i++) {
        const HaEntityDef* def = haDiscoveryGetSirenEntityDef(i);
        REQUIRE(def);
        CHECK(strcmp(def->key, "contact") != 0);
        CHECK(strcmp(def->key, "vibration") != 0);
        String topic = haDiscoveryBuildTopic("2S5F554X", def);
        String payload = haDiscoveryBuildPayload("2S5F554X", def, "verisure", false);
        Json j(payload.c_str());
        REQUIRE(j.ok);
        CHECK(topic.length() + payload.length() + 10 < MQTT_BUFFER);
        CHECK(strstr(payload.c_str(), "Verisure Siren (GW-SI)") != nullptr);
        if (strcmp(def->key, "temperature") == 0) {
            sawTempEntity = true;
            CHECK_STR(j.get("device_class"), "temperature");
            CHECK_STR(j.get("state_class"), "measurement");
            CHECK_STR(j.get("unit_of_measurement"), "°C");
            CHECK_STR(j.get("value_template"),
                      "{{ value_json.temperature_c if value_json.temperature_c is defined else None }}");
        }
    }
    CHECK(sawTempEntity);

    String sirenTopic = haDiscoveryBuildSirenTopic("2S5F554X");
    CHECK_STR(sirenTopic.c_str(), "homeassistant/siren/verisure_2S5F554X_siren/config");

    String sirenPayload = haDiscoveryBuildSirenPayload("2S5F554X", "verisure");
    Json sj(sirenPayload.c_str());
    REQUIRE(sj.ok);
    CHECK(sirenTopic.length() + sirenPayload.length() + 10 < MQTT_BUFFER);
    CHECK_STR(sj.get("command_topic"), "verisure/2S5F554X/siren/set");
    CHECK_STR(sj.get("state_topic"), "verisure/2S5F554X/state");
    CHECK_STR(sj.get("value_template"), "{{ value_json.siren }}");
    CHECK_STR(sj.get("payload_on"), "ON");
    CHECK_STR(sj.get("payload_off"), "OFF");
    CHECK_STR(sj.get("support_duration"), "true");
    CHECK(sj.has("available_tones"));
    CHECK_STR(sj.get("available_tones"), "[\"alarm\",\"ding_dong\",\"chime\",\"double_beep\",\"beep\",\"tone\"]");
    CHECK(strstr(sirenPayload.c_str(), "Verisure Siren (GW-SI)") != nullptr);

    VerisureTelemetry t = {};
    strcpy(t.deviceId, "2S5F554X");
    t.batteryPct = 95;
    t.batteryMv = 3010;
    t.rssi = -52;
    t.lqi = 40;
    t.counter = 0x105;
    t.isOpen = true;
    t.hasTemp = true;
    t.tempC = 22.5f;
    t.valid = true;
    Json stOn(haStateBuildPayload(t).c_str());
    REQUIRE(stOn.ok);
    CHECK_STR(stOn.get("siren"), "ON");
    CHECK_STR(stOn.get("temperature_c"), "22.5");

    t.isOpen = false;
    t.hasTemp = false;
    Json stOff(haStateBuildPayload(t).c_str());
    REQUIRE(stOff.ok);
    CHECK_STR(stOff.get("siren"), "OFF");
    CHECK(!stOff.has("temperature_c"));

    strcpy(t.deviceId, "2JHL2MVN");
    Json stDoor(haStateBuildPayload(t).c_str());
    REQUIRE(stDoor.ok);
    CHECK(!stDoor.has("siren"));

    strcpy(t.deviceId, "2NCEKS3T");
    Json stCam(haStateBuildPayload(t).c_str());
    REQUIRE(stCam.ok);
    CHECK(!stCam.has("siren"));
}

TEST(ha_smoke_discovery_and_state_payload) {
    const char* ID = "5MKE0001";
    VerisureTelemetry t = {};
    strcpy(t.deviceId, ID);
    t.isSmoke = true;
    t.isOpen = true;                 // smoke alarm (flags bit 0)
    t.smokeStatus = 0x01 | 0x04 | 0x10 | SMOKE_STATUS_PLAYING;
    t.fastWakeState = 2;
    t.hasTemp = true;
    t.tempC = 21.5f;
    t.hasHumidity = true;
    t.humidityPct = 45;
    t.batteryPct = 90;
    t.batteryMv = 3000;
    t.rssi = -60;
    t.lqi = 50;
    t.counter = 0x10;
    t.valid = true;
    Json st(haStateBuildPayload(t).c_str());
    REQUIRE(st.ok);
    CHECK_STR(st.get("smoke"), "ON");
    CHECK_STR(st.get("chamber_fault"), "ON");
    CHECK_STR(st.get("maintenance"), "OFF");
    CHECK_STR(st.get("test"), "ON");
    CHECK_STR(st.get("hushed"), "ON");
    CHECK_STR(st.get("playing"), "ON");
    CHECK_STR(st.get("fast_wake"), "ON");
    CHECK_STR(st.get("temperature_c"), "21.5");
    CHECK_STR(st.get("humidity_pct"), "45");
    CHECK(!st.has("contact"));
    CHECK(!st.has("motion"));
    CHECK(!st.has("vibration"));

    int count = haDiscoveryGetSmokeEntityCount();
    CHECK_EQ(count, 12);
    CHECK(!haDiscoveryGetSmokeEntityDef(-1));
    CHECK(!haDiscoveryGetSmokeEntityDef(count));
    bool sawSmoke = false;
    bool sawPlaying = false;
    bool sawButton = false;
    bool sawHumidity = false;
    bool sawTemperature = false;
    for (int i = 0; i < count; i++) {
        const HaEntityDef* def = haDiscoveryGetSmokeEntityDef(i);
        REQUIRE(def);
        String topic = haDiscoveryBuildTopic(ID, def);
        String payload = haDiscoveryBuildPayload(ID, def, "verisure", true);
        Json j(payload.c_str());
        REQUIRE(j.ok);
        CHECK(payload.length() < 850u);
        CHECK(topic.length() + payload.length() + 10 < MQTT_BUFFER);
        CHECK_STR(j.get("expire_after"), "9000");
        CHECK(strstr(payload.c_str(), "Verisure Smoke Detector 5MKE0001") != nullptr);
        CHECK(strstr(payload.c_str(), "GW-SD3 (Smoke Detector)") != nullptr);
        // every key the value template reads is in the state JSON
        std::string tpl = j.get("value_template");
        size_t at = tpl.find("value_json.");
        REQUIRE(at != std::string::npos);
        std::string key;
        for (size_t k = at + 11; k < tpl.size() && (isalnum((unsigned char)tpl[k]) || tpl[k] == '_'); k++) key += tpl[k];
        CHECK(st.has(key.c_str()));
        if (strcmp(def->key, "smoke") == 0) {
            sawSmoke = true;
            CHECK_STR(j.get("device_class"), "smoke");
            CHECK_STR(j.get("payload_on"), "ON");
            CHECK_STR(j.get("payload_off"), "OFF");
        } else if (strcmp(def->key, "playing") == 0) {
            sawPlaying = true;
            CHECK_STR(j.get("device_class"), "sound");
            CHECK_STR(j.get("payload_on"), "ON");
            CHECK_STR(j.get("payload_off"), "OFF");
        } else if (strcmp(def->key, "button") == 0) {
            sawButton = true;
            CHECK_STR(j.get("name"), "Tamper");
            CHECK_STR(j.get("device_class"), "tamper");
            CHECK_STR(j.get("payload_on"), "ON");
            CHECK_STR(j.get("payload_off"), "OFF");
            CHECK_STR(j.get("entity_category"), "diagnostic");
        } else if (strcmp(def->key, "humidity") == 0) {
            sawHumidity = true;
            CHECK_STR(j.get("name"), "Humidity");
            CHECK_STR(j.get("device_class"), "humidity");
            CHECK_STR(j.get("unit_of_measurement"), "%");
            CHECK_STR(j.get("state_class"), "measurement");
        } else if (strcmp(def->key, "temperature") == 0) {
            sawTemperature = true;
            CHECK_STR(j.get("name"), "Temperature");
            CHECK_STR(j.get("device_class"), "temperature");
            CHECK_STR(j.get("unit_of_measurement"), "°C");
            CHECK_STR(j.get("state_class"), "measurement");
            CHECK(strstr(payload.c_str(), "value_json.temperature_c") != nullptr);
        }
    }
    CHECK(sawSmoke);
    CHECK(sawPlaying);
    CHECK(sawButton);
    CHECK(sawHumidity);
    CHECK(sawTemperature);

    // humidity_pct bounds 0 and 100 in haStateBuildPayload()
    t.humidityPct = 0;
    Json stHum0(haStateBuildPayload(t).c_str());
    REQUIRE(stHum0.ok);
    CHECK_STR(stHum0.get("humidity_pct"), "0");
    t.humidityPct = 100;
    Json stHum100(haStateBuildPayload(t).c_str());
    REQUIRE(stHum100.ok);
    CHECK_STR(stHum100.get("humidity_pct"), "100");

    // temperature_c formatting for -40.0, 0.0, 22.5, 87.0
    static const struct { float tempC; const char* expected; } tempCases[] = {
        { -40.0f, "-40.0" },
        {   0.0f,   "0.0" },
        {  22.5f,  "22.5" },
        {  87.0f,  "87.0" },
    };
    for (const auto& tc : tempCases) {
        t.hasTemp = true;
        t.tempC = tc.tempC;
        Json stTemp(haStateBuildPayload(t).c_str());
        REQUIRE(stTemp.ok);
        CHECK_STR(stTemp.get("temperature_c"), tc.expected);
    }

    // The ID prefix of a camera or siren wins over the smoke marker
    t.rawP0 = 0x5D;
    strcpy(t.deviceId, "2S5F554X");
    Json stSiren(haStateBuildPayload(t).c_str());
    REQUIRE(stSiren.ok);
    CHECK(!stSiren.has("smoke"));
    CHECK(stSiren.has("contact"));

    // Without climate values the optional keys are absent; fastWakeState 0 omits fast_wake
    strcpy(t.deviceId, ID);
    t.smokeStatus = 0;
    t.fastWakeState = 0;
    t.hasTemp = false;
    t.hasHumidity = false;
    Json stNo(haStateBuildPayload(t).c_str());
    REQUIRE(stNo.ok);
    CHECK_STR(stNo.get("playing"), "OFF");
    CHECK(!stNo.has("fast_wake"));
    CHECK(!stNo.has("temperature_c"));
    CHECK(!stNo.has("humidity_pct"));

    // fastWakeState 1 emits "fast_wake":"OFF"
    t.fastWakeState = 1;
    Json stFwOff(haStateBuildPayload(t).c_str());
    REQUIRE(stFwOff.ok);
    CHECK_STR(stFwOff.get("fast_wake"), "OFF");
}

TEST(ha_siren_fast_wake_discovery_and_state) {
    String fwTopic = haDiscoveryBuildSirenFastWakeTopic("2S5F554X");
    CHECK_STR(fwTopic.c_str(), "homeassistant/switch/verisure_2S5F554X_fast_wake/config");

    String fwPayload = haDiscoveryBuildSirenFastWakePayload("2S5F554X", "verisure");
    Json j(fwPayload.c_str());
    REQUIRE(j.ok);
    CHECK(fwTopic.length() + fwPayload.length() + 10 < MQTT_BUFFER);
    CHECK_STR(j.get("name"), "Fast Wake (Doorbell)");
    CHECK_STR(j.get("unique_id"), "verisure_2S5F554X_fast_wake");
    CHECK_STR(j.get("entity_category"), "config");
    CHECK_STR(j.get("icon"), "mdi:bell-ring-outline");
    CHECK_STR(j.get("command_topic"), "verisure/2S5F554X/siren/fast_wake/set");
    CHECK_STR(j.get("state_topic"), "verisure/2S5F554X/state");
    CHECK_STR(j.get("payload_on"), "ON");
    CHECK_STR(j.get("payload_off"), "OFF");
    CHECK(strstr(fwPayload.c_str(), "Verisure Siren (GW-SI)") != nullptr);

    VerisureTelemetry t = {};
    strcpy(t.deviceId, "2S5F554X");
    t.valid = true;

    // 0 = unknown -> omitted from state JSON
    t.fastWakeState = 0;
    Json stUnk(haStateBuildPayload(t).c_str());
    REQUIRE(stUnk.ok);
    CHECK(!stUnk.has("fast_wake"));

    // 1 = OFF -> "fast_wake":"OFF"
    t.fastWakeState = 1;
    Json stOff(haStateBuildPayload(t).c_str());
    REQUIRE(stOff.ok);
    CHECK_STR(stOff.get("fast_wake"), "OFF");

    // 2 = ON -> "fast_wake":"ON"
    t.fastWakeState = 2;
    Json stOn(haStateBuildPayload(t).c_str());
    REQUIRE(stOn.ok);
    CHECK_STR(stOn.get("fast_wake"), "ON");

    // Non-sirens never emit fast_wake
    strcpy(t.deviceId, "2JHL2MVN");
    Json stDoor(haStateBuildPayload(t).c_str());
    REQUIRE(stDoor.ok);
    CHECK(!stDoor.has("fast_wake"));
}

TEST(ha_smoke_controls_discovery) {
    const char* ID = "5MKE0001";
    const char* LONG_BASE = "home_automation/verisure_gateway";

    String fwTopic = haDiscoveryBuildSmokeFastWakeTopic(ID);
    CHECK_STR(fwTopic.c_str(), "homeassistant/switch/verisure_5MKE0001_fast_wake/config");
    String fwPayload = haDiscoveryBuildSmokeFastWakePayload(ID, LONG_BASE);
    Json jFw(fwPayload.c_str());
    REQUIRE(jFw.ok);
    CHECK(fwPayload.length() < 850u);
    CHECK(fwTopic.length() + fwPayload.length() + 10 < MQTT_BUFFER);
    CHECK_STR(jFw.get("unique_id"), "verisure_5MKE0001_fast_wake");
    CHECK_STR(jFw.get("command_topic"), "home_automation/verisure_gateway/5MKE0001/smoke/fast_wake/set");
    CHECK_STR(jFw.get("state_topic"), "home_automation/verisure_gateway/5MKE0001/state");
    CHECK_STR(jFw.get("expire_after"), "9000");

    String stopTopic = haDiscoveryBuildSmokeStopTopic(ID);
    CHECK_STR(stopTopic.c_str(), "homeassistant/button/verisure_5MKE0001_smoke_stop/config");
    String stopPayload = haDiscoveryBuildSmokeStopPayload(ID, LONG_BASE);
    Json jStop(stopPayload.c_str());
    REQUIRE(jStop.ok);
    CHECK(stopPayload.length() < 850u);
    CHECK(stopTopic.length() + stopPayload.length() + 10 < MQTT_BUFFER);
    CHECK_STR(jStop.get("unique_id"), "verisure_5MKE0001_smoke_stop");
    CHECK_STR(jStop.get("command_topic"), "home_automation/verisure_gateway/5MKE0001/smoke/stop");
    CHECK_STR(jStop.get("payload_press"), "STOP");

    String chirpTopic = haDiscoveryBuildSmokeChirpTopic(ID);
    CHECK_STR(chirpTopic.c_str(), "homeassistant/button/verisure_5MKE0001_smoke_chirp/config");
    String chirpPayload = haDiscoveryBuildSmokeChirpPayload(ID, LONG_BASE);
    Json jChirp(chirpPayload.c_str());
    REQUIRE(jChirp.ok);
    CHECK(chirpPayload.length() < 850u);
    CHECK(chirpTopic.length() + chirpPayload.length() + 10 < MQTT_BUFFER);
    CHECK_STR(jChirp.get("unique_id"), "verisure_5MKE0001_smoke_chirp");
    CHECK_STR(jChirp.get("command_topic"), "home_automation/verisure_gateway/5MKE0001/smoke/play/set");
    CHECK_STR(jChirp.get("payload_press"), "11");

    String langTopic = haDiscoveryBuildSmokeLanguageTopic(ID);
    CHECK_STR(langTopic.c_str(), "homeassistant/select/verisure_5MKE0001_language/config");
    String langPayload = haDiscoveryBuildSmokeLanguagePayload(ID, LONG_BASE);
    Json jLang(langPayload.c_str());
    REQUIRE(jLang.ok);
    CHECK(langPayload.length() < 920u);
    CHECK(langTopic.length() + langPayload.length() + 10 < MQTT_BUFFER);
    CHECK_STR(jLang.get("name"), "Voice Language");
    CHECK_STR(jLang.get("unique_id"), "verisure_5MKE0001_language");
    CHECK_STR(jLang.get("icon"), "mdi:translate");
    CHECK_STR(jLang.get("entity_category"), "config");
    CHECK_STR(jLang.get("command_topic"), "home_automation/verisure_gateway/5MKE0001/smoke/language/set");
    CHECK_STR(jLang.get("state_topic"), "home_automation/verisure_gateway/5MKE0001/state");
    CHECK(!jLang.has("expire_after"));
    for (uint8_t i = 0; i <= 15; i++) {
        std::string quoted = std::string("\"") + haSmokeLanguageName(i) + "\"";
        CHECK(langPayload.indexOf(quoted.c_str()) >= 0);
    }

    // haSmokeLanguageName & haSmokeParseLanguage
    CHECK_STR(haSmokeLanguageName(0), "English");
    CHECK_STR(haSmokeLanguageName(1), "Swedish");
    CHECK_STR(haSmokeLanguageName(15), "Chinese");
    CHECK_STR(haSmokeLanguageName(16), "Swedish");

    uint8_t parsed = 99;
    CHECK(haSmokeParseLanguage(" 0 ", &parsed) && parsed == 0);
    CHECK(haSmokeParseLanguage("15", &parsed) && parsed == 15);
    CHECK(haSmokeParseLanguage("  fReNcH\t", &parsed) && parsed == 6);
    CHECK(!haSmokeParseLanguage("-1", &parsed));
    CHECK(!haSmokeParseLanguage("+1", &parsed));
    CHECK(!haSmokeParseLanguage("16", &parsed));
    CHECK(!haSmokeParseLanguage("1.5", &parsed));
    CHECK(!haSmokeParseLanguage("1x", &parsed));
    CHECK(!haSmokeParseLanguage("", &parsed));

    // haStateBuildPayload language field for smoke vs omission for door/camera/siren
    VerisureTelemetry t = {};
    strcpy(t.deviceId, ID);
    t.isSmoke = true;
    t.valid = true;
    Json stDef(haStateBuildPayload(t).c_str());
    REQUIRE(stDef.ok);
    CHECK_STR(stDef.get("language"), "Swedish");
    Json stGer(haStateBuildPayload(t, 7).c_str());
    REQUIRE(stGer.ok);
    CHECK_STR(stGer.get("language"), "German");
    Json stInv(haStateBuildPayload(t, 99).c_str());
    REQUIRE(stInv.ok);
    CHECK_STR(stInv.get("language"), "Swedish");

    for (const char* nonSmokeId : {"2JHL2MVN", "2NCEKS3T", "2S5F554X"}) {
        strcpy(t.deviceId, nonSmokeId);
        t.isSmoke = false;
        Json stNon(haStateBuildPayload(t, 0).c_str());
        REQUIRE(stNon.ok);
        CHECK(!stNon.has("language"));
    }
}

TEST(ha_svk_discovery_and_state_payload) {
    const char* ID = "2F48ZCN4";
    VerisureTelemetry t = {};
    strcpy(t.deviceId, ID);
    t.isSvk = true;
    t.rawP0 = 0x54;   // SVK_TYPE_POLL
    t.rawP1 = 0x01;
    t.isButton = false;
    t.isPowerOn = true;
    t.batteryPct = 100;
    t.batteryMv = 4500;
    t.rssi = -48;
    t.lqi = 0;
    t.counter = 0x30;
    t.valid = true;

    Json stPoll(haStateBuildPayload(t).c_str());
    REQUIRE(stPoll.ok);
    CHECK_STR(stPoll.get("last_event"), "poll");
    CHECK_STR(stPoll.get("keypad_status"), "1");
    CHECK_STR(stPoll.get("button"), "OFF");
    CHECK_STR(stPoll.get("battery_mv"), "4500");
    CHECK(!stPoll.has("contact"));
    CHECK(!stPoll.has("motion"));
    CHECK(!stPoll.has("vibration"));

    t.rawP0 = 0x55;   // SVK_TYPE_STATUS
    t.rawP1 = 0x06;
    Json stStatus(haStateBuildPayload(t).c_str());
    REQUIRE(stStatus.ok);
    CHECK_STR(stStatus.get("last_event"), "status");
    CHECK_STR(stStatus.get("keypad_status"), "6");

    // Battery unknown (0 mV, e.g. after a warm reset): null so HA shows "unknown", not 0 %.
    t.batteryMv = 0;
    t.batteryPct = 0;
    String stUnk = haStateBuildPayload(t);
    Json jUnk(stUnk.c_str());
    REQUIRE(jUnk.ok);
    CHECK(stUnk.indexOf("\"battery_mv\":null") >= 0);
    CHECK(stUnk.indexOf("\"battery_pct\":null") >= 0);
    CHECK_STR(jUnk.get("low_battery"), "OFF");
    // Other devices keep reporting 0 as a number.
    t.isSvk = false;
    String stDoor = haStateBuildPayload(t);
    CHECK(stDoor.indexOf("\"battery_mv\":0,") >= 0);
    t.isSvk = true;
    t.batteryMv = 4500;
    t.batteryPct = 100;

    int count = haDiscoveryGetSvkEntityCount();
    CHECK_EQ(count, 7);
    CHECK(!haDiscoveryGetSvkEntityDef(-1));
    CHECK(!haDiscoveryGetSvkEntityDef(count));
    bool sawLastEvent = false;
    bool sawKeypadStatus = false;
    for (int i = 0; i < count; i++) {
        const HaEntityDef* def = haDiscoveryGetSvkEntityDef(i);
        REQUIRE(def);
        String topic = haDiscoveryBuildTopic(ID, def);
        String payload = haDiscoveryBuildPayload(ID, def, "verisure", false, true);
        Json j(payload.c_str());
        REQUIRE(j.ok);
        CHECK(topic.length() + payload.length() + 10 < MQTT_BUFFER);
        CHECK_STR(j.get("expire_after"), "9000");
        CHECK(strstr(payload.c_str(), "Verisure Siren Voice Keypad 2F48ZCN4") != nullptr);
        CHECK(strstr(payload.c_str(), "GW-SVK (Siren Voice Keypad)") != nullptr);
        CHECK(strstr(payload.c_str(), "1.0-EFR32BG13") != nullptr);
        std::string tpl = j.get("value_template");
        size_t at = tpl.find("value_json.");
        REQUIRE(at != std::string::npos);
        std::string key;
        for (size_t k = at + 11; k < tpl.size() && (isalnum((unsigned char)tpl[k]) || tpl[k] == '_'); k++) key += tpl[k];
        CHECK(stPoll.has(key.c_str()));
        if (strcmp(def->key, "last_event") == 0) sawLastEvent = true;
        if (strcmp(def->key, "keypad_status") == 0) sawKeypadStatus = true;
    }
    CHECK(sawLastEvent);
    CHECK(sawKeypadStatus);

    // Camera and siren ID prefixes win over isSvk
    strcpy(t.deviceId, "2NCEKS3T");
    Json stCam(haStateBuildPayload(t).c_str());
    REQUIRE(stCam.ok);
    CHECK(!stCam.has("last_event"));
    CHECK(stCam.has("contact"));
    String camPl = haDiscoveryBuildPayload("2NCEKS3T", haDiscoveryGetMotionSensorEntityDef(0), "verisure", false, true);
    CHECK(strstr(camPl.c_str(), "GW MD CAM2") != nullptr);
}

TEST(ha_discovery_alarm_control_panel_payload_and_size) {
    String topic = haDiscoveryBuildAlarmPanelTopic();
    CHECK_STR(topic.c_str(), "homeassistant/alarm_control_panel/verisure_gateway_alarm_panel/config");

    String plNoPin = haDiscoveryBuildAlarmPanelPayload("home/verisure", false);
    CHECK(topic.length() + plNoPin.length() + 10 < MQTT_BUFFER);
    CHECK(plNoPin.length() < 900U);
    Json j0(plNoPin.c_str());
    REQUIRE(j0.ok);
    CHECK_STR(j0.get("name"), "Verisure Alarm");
    CHECK_STR(j0.get("unique_id"), "verisure_gateway_alarm_panel");
    CHECK_STR(j0.get("state_topic"), "home/verisure/alarm/panel/state");
    CHECK_STR(j0.get("command_topic"), "home/verisure/alarm/panel/set");
    CHECK_STR(j0.get("json_attributes_topic"), "home/verisure/alarm/panel/attributes");
    CHECK_STR(j0.get("code_arm_required"), "false");
    CHECK_STR(j0.get("code_disarm_required"), "false");

    String plWithPin = haDiscoveryBuildAlarmPanelPayload("verisure", true);
    CHECK(plWithPin.length() < 900U);
    Json j1(plWithPin.c_str());
    REQUIRE(j1.ok);
    CHECK_STR(j1.get("code_disarm_required"), "true");
    CHECK_STR(j1.get("code"), "REMOTE_CODE");
}
