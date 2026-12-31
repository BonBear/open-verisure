/**
 * @file test_alarm_engine.cpp
 * @brief Host unit tests for alarm_engine.{h,cpp}: state machine, zone routing,
 *        exit/entry delays, beeps, 24h fire, tamper, auto-rearm, salted SHA-256 PINs,
 *        brute-force lockout, NVS persistence, external mode, and event ring buffer.
 */

#include "test.h"
#include "alarm_engine.h"
#include <Preferences.h>
#include <esp_mac.h>
#include <string.h>
#include <string>

static VerisureTelemetry makeTelem(const char* id, bool isOpen = false, bool isShock = false,
                                   bool isButton = false, bool isSmoke = false, bool isSvk = false) {
    VerisureTelemetry t = {};
    if (id) {
        snprintf(t.deviceId, sizeof(t.deviceId), "%.8s", id);
    }
    t.isOpen = isOpen;
    t.isShock = isShock;
    t.isButton = isButton;
    t.isSmoke = isSmoke;
    t.isSvk = isSvk;
    t.valid = true;
    return t;
}

static bool flashContains(const char* text) {
    std::string needle(text);
    for (const auto& ns : hostNvs()) {
        for (const auto& kv : ns.second) {
            std::string v(kv.second.data.begin(), kv.second.data.end());
            if (v.find(needle) != std::string::npos) return true;
        }
    }
    return false;
}

TEST(alarm_engine_defaults_and_config_clamping_nvs) {
    alarmEngineInit(0);
    AlarmConfig cfg = alarmEngineGetConfig();
    CHECK_EQ(cfg.mode, ALARM_MODE_GATEWAY);
    CHECK_EQ(cfg.exitDelaySec, 30);
    CHECK_EQ(cfg.entryDelaySec, 20);
    CHECK_EQ(cfg.sirenDurationSec, 180);
    CHECK(cfg.autoRearm);
    CHECK(!cfg.beepDelayHome);
    CHECK(cfg.beepDelayAway);

    // Out-of-range values are clamped; invalid mode is rejected
    AlarmConfig badMode = cfg;
    badMode.mode = static_cast<AlarmMode>(99);
    CHECK(!alarmEngineSetConfig(badMode));

    AlarmConfig clampTest = cfg;
    clampTest.exitDelaySec = 500;
    clampTest.entryDelaySec = 250;
    clampTest.sirenDurationSec = 3;
    clampTest.autoRearm = false;
    clampTest.beepDelayHome = true;
    clampTest.beepDelayAway = false;
    REQUIRE(alarmEngineSetConfig(clampTest));

    AlarmConfig got = alarmEngineGetConfig();
    CHECK_EQ(got.exitDelaySec, 180);
    CHECK_EQ(got.entryDelaySec, 180);
    CHECK_EQ(got.sirenDurationSec, 10);
    CHECK(!got.autoRearm);
    CHECK(got.beepDelayHome);
    CHECK(!got.beepDelayAway);

    // Upper siren clamp
    clampTest.sirenDurationSec = 250;
    REQUIRE(alarmEngineSetConfig(clampTest));
    CHECK_EQ(alarmEngineGetConfig().sirenDurationSec, 180);

    // Persists across simulated reboot
    alarmEngineInit(1000);
    got = alarmEngineGetConfig();
    CHECK_EQ(got.exitDelaySec, 180);
    CHECK_EQ(got.entryDelaySec, 180);
    CHECK_EQ(got.sirenDurationSec, 180);
    CHECK(!got.autoRearm);
    CHECK(got.beepDelayHome);
    CHECK(!got.beepDelayAway);

    alarmEngineReset();
    got = alarmEngineGetConfig();
    CHECK_EQ(got.exitDelaySec, 30);
    CHECK_EQ(got.entryDelaySec, 20);
    CHECK_EQ(got.sirenDurationSec, 180);
    CHECK(got.autoRearm);
}

TEST(alarm_engine_zone_defaults_overrides_and_nvs) {
    alarmEngineInit(0);

    // Type-based defaults
    CHECK_EQ(alarmEngineEffectiveZone("SMK00001", true, false, false, false), ZONE_24H_FIRE);
    CHECK_EQ(alarmEngineEffectiveZone("CAM00001", false, true, false, false), ZONE_INTERIOR);
    CHECK_EQ(alarmEngineEffectiveZone("SIR00001", false, false, true, false), ZONE_DISABLED);
    CHECK_EQ(alarmEngineEffectiveZone("SVK00001", false, false, false, true), ZONE_DISABLED);
    CHECK_EQ(alarmEngineEffectiveZone("DOR00001", false, false, false, false), ZONE_PERIMETER);

    // Override door sensor -> entry, camera -> disabled, update in-place
    REQUIRE(alarmEngineSetZone("DOR00001", "Front Door", ZONE_ENTRY));
    REQUIRE(alarmEngineSetZone("CAM00001", "Hallway Cam", ZONE_DISABLED));
    CHECK_EQ(alarmEngineGetZoneCount(), 2U);
    CHECK_EQ(alarmEngineEffectiveZone("DOR00001", false, false, false, false), ZONE_ENTRY);
    CHECK_EQ(alarmEngineEffectiveZone("CAM00001", false, true, false, false), ZONE_DISABLED);

    REQUIRE(alarmEngineSetZone("DOR00001", "Main Door", ZONE_PERIMETER));
    CHECK_EQ(alarmEngineGetZoneCount(), 2U);
    AlarmZoneConfig z = {};
    REQUIRE(alarmEngineFindZone("DOR00001", &z));
    CHECK_STR(z.name, "Main Door");
    CHECK_EQ(z.zone, ZONE_PERIMETER);

    // Persists across reboot
    alarmEngineInit(500);
    CHECK_EQ(alarmEngineGetZoneCount(), 2U);
    CHECK_EQ(alarmEngineEffectiveZone("DOR00001", false, false, false, false), ZONE_PERIMETER);

    // Fill up to MAX_ALARM_ZONES = 16; 17th is rejected
    for (int i = 2; i < MAX_ALARM_ZONES; i++) {
        char id[16];
        snprintf(id, sizeof(id), "DEV%05d", i);
        REQUIRE(alarmEngineSetZone(id, "Sensor", ZONE_INTERIOR));
    }
    CHECK_EQ(alarmEngineGetZoneCount(), MAX_ALARM_ZONES);
    CHECK(!alarmEngineSetZone("EXTRA001", "Overflow", ZONE_PERIMETER));

    CHECK(alarmEngineRemoveZone("DOR00001"));
    CHECK(!alarmEngineRemoveZone("DOR00001"));
    CHECK_EQ(alarmEngineGetZoneCount(), MAX_ALARM_ZONES - 1);
    CHECK(alarmEngineSetZone("EXTRA001", "Now Fits", ZONE_ENTRY));
}

TEST(alarm_engine_arm_away_exit_delay_and_beeps) {
    alarmEngineInit(0);
    AlarmConfig cfg = alarmEngineGetConfig();
    cfg.exitDelaySec = 12;
    cfg.beepDelayAway = true;
    REQUIRE(alarmEngineSetConfig(cfg));

    AlarmActions act = {};
    AlarmStatus st = {};
    uint32_t t = 1000;

    REQUIRE(alarmEngineCommand(ACMD_ARM_AWAY, nullptr, "web", t, &act) == ACMD_OK);
    CHECK(act.stateChanged);
    CHECK(act.publishMqttState);
    CHECK(!act.setCamerasArmed);
    CHECK(act.triggerSirens);
    CHECK_EQ(act.sirenTone, 4);
    CHECK_EQ(act.sirenDurationSec, 1);

    alarmEngineGetStatus(t, &st);
    CHECK_EQ(st.state, ALARM_ARMING);
    CHECK_EQ(st.targetState, ALARM_ARMED_AWAY);
    CHECK_EQ(st.remainingSec, 12U);

    // At +4999 ms: no beep yet
    alarmEngineTick(t + 4999, &act);
    CHECK(!act.triggerSirens);
    CHECK(!act.stateChanged);

    // At +5000 ms: periodic beep
    alarmEngineTick(t + 5000, &act);
    CHECK(act.triggerSirens);
    CHECK_EQ(act.sirenTone, 4);
    CHECK_EQ(act.sirenDurationSec, 1);
    CHECK(!act.stateChanged);

    // At +10000 ms: second periodic beep
    alarmEngineTick(t + 10000, &act);
    CHECK(act.triggerSirens);
    alarmEngineGetStatus(t + 10500, &st);
    CHECK_EQ(st.remainingSec, 2U);

    // At +12000 ms: exit delay expires -> ARMED_AWAY (no beep on expiration)
    alarmEngineTick(t + 12000, &act);
    CHECK(act.stateChanged);
    CHECK(act.setCamerasArmed);
    CHECK(act.camerasArmed);
    CHECK(act.publishMqttState);
    CHECK(!act.triggerSirens);

    alarmEngineGetStatus(t + 12000, &st);
    CHECK_EQ(st.state, ALARM_ARMED_AWAY);
    CHECK_EQ(st.remainingSec, 0U);

    // Zero exit delay arms immediately
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "web", t + 13000, &act) == ACMD_OK);
    cfg.exitDelaySec = 0;
    REQUIRE(alarmEngineSetConfig(cfg));
    REQUIRE(alarmEngineCommand(ACMD_ARM_AWAY, nullptr, "mqtt", t + 14000, &act) == ACMD_OK);
    CHECK(act.stateChanged);
    CHECK(act.setCamerasArmed);
    CHECK(act.camerasArmed);
    alarmEngineGetStatus(t + 14000, &st);
    CHECK_EQ(st.state, ALARM_ARMED_AWAY);
}

TEST(alarm_engine_entry_delay_pending_to_triggered_and_disarm) {
    alarmEngineInit(0);
    AlarmConfig cfg = alarmEngineGetConfig();
    cfg.exitDelaySec = 0;
    cfg.entryDelaySec = 10;
    cfg.beepDelayAway = true;
    cfg.beepDelayHome = false;
    REQUIRE(alarmEngineSetConfig(cfg));
    REQUIRE(alarmEngineSetZone("ENTRY001", "Front Door", ZONE_ENTRY));

    AlarmActions act = {};
    AlarmStatus st = {};
    uint32_t t = 5000;

    REQUIRE(alarmEngineCommand(ACMD_ARM_AWAY, nullptr, "mqtt", t, &act) == ACMD_OK);

    // Entry door opens -> PENDING with entry beep
    alarmEngineOnTelemetry(makeTelem("ENTRY001", true), false, false, t + 1000, &act);
    CHECK(act.stateChanged);
    CHECK(act.publishMqttState);
    CHECK(act.triggerSirens);
    CHECK_EQ(act.sirenTone, 4);
    CHECK_EQ(act.sirenDurationSec, 1);

    alarmEngineGetStatus(t + 1000, &st);
    CHECK_EQ(st.state, ALARM_PENDING);
    CHECK_EQ(st.triggerKind, ALARM_TRIG_INTRUSION);
    CHECK_STR(st.triggerDeviceId, "ENTRY001");
    CHECK_EQ(st.remainingSec, 10U);

    // 5 s beep during entry delay
    alarmEngineTick(t + 6000, &act);
    CHECK(act.triggerSirens);
    CHECK_EQ(act.sirenTone, 4);

    // 10 s elapsed -> TRIGGERED with full siren
    alarmEngineTick(t + 11000, &act);
    CHECK(act.stateChanged);
    CHECK(act.triggerSirens);
    CHECK_EQ(act.sirenTone, 0);
    CHECK_EQ(act.sirenDurationSec, 180U);
    CHECK(act.setCamerasArmed);
    CHECK(act.camerasArmed);

    alarmEngineGetStatus(t + 11000, &st);
    CHECK_EQ(st.state, ALARM_TRIGGERED);
    CHECK(st.sirenActive);

    // Disarm clears triggered state & stops siren
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "portal", t + 12000, &act) == ACMD_OK);
    CHECK(act.stateChanged);
    CHECK(act.stopSirens);
    CHECK(act.setCamerasArmed);
    CHECK(!act.camerasArmed);
    alarmEngineGetStatus(t + 12000, &st);
    CHECK_EQ(st.state, ALARM_DISARMED);
    CHECK(!st.sirenActive);

    // Disarming during PENDING in ARMED_HOME (silent entry delay)
    REQUIRE(alarmEngineCommand(ACMD_ARM_HOME, nullptr, "portal", t + 13000, &act) == ACMD_OK);
    alarmEngineOnTelemetry(makeTelem("ENTRY001", true), false, false, t + 14000, &act);
    CHECK(act.stateChanged);
    CHECK(!act.triggerSirens); // beepDelayHome is false
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "portal", t + 15000, &act) == ACMD_OK);
    CHECK(act.stateChanged);
    CHECK(!act.stopSirens);
}

TEST(alarm_engine_home_vs_away_zones) {
    alarmEngineInit(0);
    AlarmConfig cfg = alarmEngineGetConfig();
    cfg.exitDelaySec = 10;
    REQUIRE(alarmEngineSetConfig(cfg));

    AlarmActions act = {};
    AlarmStatus st = {};
    uint32_t t = 1000;

    // During ARMING (exit delay), interior/perimeter/entry contact events are ignored
    REQUIRE(alarmEngineCommand(ACMD_ARM_AWAY, nullptr, "web", t, &act) == ACMD_OK);
    alarmEngineOnTelemetry(makeTelem("CAM00001", true), true, false, t + 100, &act);
    CHECK(!act.stateChanged);
    alarmEngineOnTelemetry(makeTelem("PERIM001", true), false, false, t + 200, &act);
    CHECK(!act.stateChanged);

    // ARMED_HOME ignores ZONE_INTERIOR (camera/motion), triggers on ZONE_PERIMETER
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "web", t + 300, &act) == ACMD_OK);
    REQUIRE(alarmEngineCommand(ACMD_ARM_HOME, nullptr, "web", t + 400, &act) == ACMD_OK);
    CHECK(act.stateChanged);
    CHECK(act.setCamerasArmed);
    CHECK(act.camerasArmed);
    alarmEngineGetStatus(t + 400, &st);
    CHECK_EQ(st.state, ALARM_ARMED_HOME);

    alarmEngineOnTelemetry(makeTelem("CAM00001", true), true, false, t + 500, &act);
    CHECK(!act.stateChanged);
    CHECK(!act.triggerSirens);

    alarmEngineOnTelemetry(makeTelem("PERIM001", false, true), false, false, t + 600, &act);
    CHECK(act.stateChanged);
    CHECK(act.triggerSirens);
    CHECK_EQ(act.sirenTone, 0);
    alarmEngineGetStatus(t + 600, &st);
    CHECK_EQ(st.state, ALARM_TRIGGERED);
    CHECK_EQ(st.triggerKind, ALARM_TRIG_INTRUSION);
    CHECK_STR(st.triggerDeviceId, "PERIM001");

    // ARMED_AWAY triggers immediately on ZONE_INTERIOR
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "web", t + 700, &act) == ACMD_OK);
    cfg.exitDelaySec = 0;
    REQUIRE(alarmEngineSetConfig(cfg));
    REQUIRE(alarmEngineCommand(ACMD_ARM_AWAY, nullptr, "web", t + 800, &act) == ACMD_OK);
    alarmEngineOnTelemetry(makeTelem("CAM00001", true), true, false, t + 900, &act);
    CHECK(act.stateChanged);
    CHECK(act.triggerSirens);
    alarmEngineGetStatus(t + 900, &st);
    CHECK_EQ(st.state, ALARM_TRIGGERED);
}

TEST(alarm_engine_24h_fire_and_tamper) {
    alarmEngineInit(0);
    AlarmActions act = {};
    AlarmStatus st = {};
    uint32_t t = 2000;

    // Tamper when DISARMED -> AEVT_TAMPER_INFO only, no siren
    alarmEngineOnTelemetry(makeTelem("SIREN001", false, false, true, false, false),
                           false, true, t, &act);
    CHECK(!act.stateChanged);
    CHECK(!act.triggerSirens);
    alarmEngineGetStatus(t, &st);
    CHECK_EQ(st.state, ALARM_DISARMED);
    AlarmEvent ev = {};
    REQUIRE(alarmEngineGetEvent(0, &ev));
    CHECK_EQ(ev.type, AEVT_TAMPER_INFO);
    CHECK_STR(ev.deviceId, "SIREN001");

    // 24h fire triggers even when DISARMED
    alarmEngineOnTelemetry(makeTelem("SMOKE001", true, false, false, true, false),
                           false, false, t + 1000, &act);
    CHECK(act.stateChanged);
    CHECK(act.triggerSirens);
    CHECK_EQ(act.sirenTone, 0);
    CHECK(act.camerasArmed);
    alarmEngineGetStatus(t + 1000, &st);
    CHECK_EQ(st.state, ALARM_TRIGGERED);
    CHECK_EQ(st.triggerKind, ALARM_TRIG_FIRE);
    REQUIRE(alarmEngineGetEvent(0, &ev));
    CHECK_EQ(ev.type, AEVT_FIRE);

    // Tamper when ARMED_HOME triggers ALARM_TRIG_TAMPER
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "cli", t + 2000, &act) == ACMD_OK);
    REQUIRE(alarmEngineCommand(ACMD_ARM_HOME, nullptr, "cli", t + 3000, &act) == ACMD_OK);
    alarmEngineOnTelemetry(makeTelem("SVK00001", false, false, true, false, true),
                           false, false, t + 4000, &act);
    CHECK(act.stateChanged);
    CHECK(act.triggerSirens);
    alarmEngineGetStatus(t + 4000, &st);
    CHECK_EQ(st.state, ALARM_TRIGGERED);
    CHECK_EQ(st.triggerKind, ALARM_TRIG_TAMPER);
    CHECK_STR(st.triggerDeviceId, "SVK00001");
}

TEST(alarm_engine_gateway_tamper) {
    alarmEngineInit(0);
    AlarmConfig cfg = alarmEngineGetConfig();
    cfg.exitDelaySec = 30;
    REQUIRE(alarmEngineSetConfig(cfg));
    AlarmActions act = {};
    AlarmStatus st = {};
    AlarmEvent ev = {};
    uint32_t t = 2000;

    // Disarmed: only an event
    alarmEngineOnGatewayTamper("Gateway cover opened", t, &act);
    CHECK(!act.stateChanged);
    CHECK(!act.triggerSirens);
    alarmEngineGetStatus(t, &st);
    CHECK_EQ(st.state, ALARM_DISARMED);
    REQUIRE(alarmEngineGetEvent(0, &ev));
    CHECK_EQ(ev.type, AEVT_TAMPER_INFO);
    CHECK_STR(ev.deviceId, ALARM_GATEWAY_ID);
    CHECK_STR(ev.detail, "Gateway cover opened");

    // Armed home, and during the exit delay: an alarm at once
    const AlarmCommand arm[] = {ACMD_ARM_HOME, ACMD_ARM_AWAY};
    for (AlarmCommand cmd : arm) {
        t += 1000;
        REQUIRE(alarmEngineCommand(cmd, nullptr, "cli", t, &act) == ACMD_OK);
        alarmEngineOnGatewayTamper("Gateway cover opened", t + 100, &act);
        CHECK(act.stateChanged);
        CHECK(act.triggerSirens);
        alarmEngineGetStatus(t + 100, &st);
        CHECK_EQ(st.state, ALARM_TRIGGERED);
        CHECK_EQ(st.triggerKind, ALARM_TRIG_TAMPER);
        CHECK_STR(st.triggerDeviceId, ALARM_GATEWAY_ID);

        // The second switch during that alarm is only logged
        alarmEngineOnGatewayTamper("Gateway off the wall", t + 200, &act);
        CHECK(!act.stateChanged);
        CHECK(!act.triggerSirens);
        REQUIRE(alarmEngineGetEvent(0, &ev));
        CHECK_EQ(ev.type, AEVT_TAMPER_INFO);
        REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "cli", t + 300, &act) == ACMD_OK);
    }

    // During the entry delay: an alarm at once
    REQUIRE(alarmEngineSetZone("DOOR0001", "Door", ZONE_ENTRY));
    REQUIRE(alarmEngineCommand(ACMD_ARM_HOME, nullptr, "cli", t + 400, &act) == ACMD_OK);
    alarmEngineOnTelemetry(makeTelem("DOOR0001", true), false, false, t + 410, &act);
    alarmEngineGetStatus(t + 410, &st);
    REQUIRE(st.state == ALARM_PENDING);
    alarmEngineOnGatewayTamper("Gateway cover opened", t + 420, &act);
    CHECK(act.triggerSirens);
    alarmEngineGetStatus(t + 420, &st);
    CHECK_EQ(st.state, ALARM_TRIGGERED);
    CHECK_EQ(st.triggerKind, ALARM_TRIG_TAMPER);
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "cli", t + 430, &act) == ACMD_OK);

    // External mode: only an event, the external system decides
    cfg.mode = ALARM_MODE_EXTERNAL;
    REQUIRE(alarmEngineSetConfig(cfg));
    alarmEngineOnGatewayTamper("Gateway cover opened", t + 500, &act);
    CHECK(!act.stateChanged);
    CHECK(!act.triggerSirens);
    REQUIRE(alarmEngineGetEvent(0, &ev));
    CHECK_EQ(ev.type, AEVT_TAMPER_INFO);
}

TEST(alarm_engine_siren_timeout_silence_and_auto_rearm) {
    alarmEngineInit(0);
    AlarmConfig cfg = alarmEngineGetConfig();
    cfg.exitDelaySec = 0;
    cfg.sirenDurationSec = 15;
    cfg.autoRearm = true;
    REQUIRE(alarmEngineSetConfig(cfg));

    AlarmActions act = {};
    AlarmStatus st = {};
    uint32_t t = 10000;

    // Armed away -> intrusion -> after 15 s stops siren and auto-rearms to ARMED_AWAY
    REQUIRE(alarmEngineCommand(ACMD_ARM_AWAY, nullptr, "web", t, &act) == ACMD_OK);
    alarmEngineOnTelemetry(makeTelem("DOR00001", true), false, false, t + 1000, &act);
    REQUIRE(act.stateChanged);

    alarmEngineTick(t + 15999, &act);
    CHECK(!act.stopSirens);
    CHECK(!act.stateChanged);

    alarmEngineTick(t + 16000, &act);
    CHECK(act.stopSirens);
    CHECK(act.stateChanged);
    CHECK(act.publishMqttState);
    alarmEngineGetStatus(t + 16000, &st);
    CHECK_EQ(st.state, ALARM_ARMED_AWAY);
    CHECK(!st.sirenActive);
    CHECK_EQ(st.triggerKind, ALARM_TRIG_NONE);

    AlarmEvent ev = {};
    REQUIRE(alarmEngineGetEvent(0, &ev));
    CHECK_EQ(ev.type, AEVT_REARMED);

    // Fire alarm NEVER auto-rearms even with autoRearm=true
    alarmEngineOnTelemetry(makeTelem("SMK00001", true, false, false, true, false),
                           false, false, t + 17000, &act);
    alarmEngineTick(t + 32000, &act);
    CHECK(act.stopSirens);
    CHECK(!act.stateChanged);
    alarmEngineGetStatus(t + 32000, &st);
    CHECK_EQ(st.state, ALARM_TRIGGERED);
    CHECK(!st.sirenActive);

    // Manual trigger + ACMD_SILENCE_SIREN
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "web", t + 33000, &act) == ACMD_OK);
    REQUIRE(alarmEngineCommand(ACMD_TRIGGER, nullptr, "panic", t + 34000, &act) == ACMD_OK);
    CHECK(act.triggerSirens);
    CHECK(act.camerasArmed);
    REQUIRE(alarmEngineCommand(ACMD_SILENCE_SIREN, nullptr, "web", t + 35000, &act) == ACMD_OK);
    CHECK(act.stopSirens);
    CHECK(!act.stateChanged);
    alarmEngineGetStatus(t + 35000, &st);
    CHECK_EQ(st.state, ALARM_TRIGGERED);
    CHECK(!st.sirenActive);
    REQUIRE(alarmEngineGetEvent(0, &ev));
    CHECK_EQ(ev.type, AEVT_SIREN_SILENCED);

    // autoRearm = false keeps state TRIGGERED with siren stopped after timeout
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "web", t + 36000, &act) == ACMD_OK);
    cfg.autoRearm = false;
    REQUIRE(alarmEngineSetConfig(cfg));
    REQUIRE(alarmEngineCommand(ACMD_ARM_HOME, nullptr, "web", t + 37000, &act) == ACMD_OK);
    alarmEngineOnTelemetry(makeTelem("DOR00001", true), false, false, t + 38000, &act);
    alarmEngineTick(t + 53000, &act);
    CHECK(act.stopSirens);
    CHECK(!act.stateChanged);
    alarmEngineGetStatus(t + 53000, &st);
    CHECK_EQ(st.state, ALARM_TRIGGERED);
    CHECK(!st.sirenActive);
}

TEST(alarm_engine_pin_hashing_salts_and_nvs) {
    alarmEngineInit(0);
    char userBuf[25] = {0};
    bool locked = true;

    // 0 users configured -> open PIN verification succeeds with empty name
    CHECK_EQ(alarmEngineUserCount(), 0U);
    CHECK(alarmEngineVerifyPin("anything", 1000, userBuf, sizeof(userBuf), &locked));
    CHECK_STR(userBuf, "");
    CHECK(!locked);

    // PIN validation (4..8 ASCII digits)
    CHECK(!alarmEngineSetUser(0, "Alice", nullptr));
    CHECK(!alarmEngineSetUser(0, "Alice", ""));
    CHECK(!alarmEngineSetUser(0, "Alice", "123"));
    CHECK(!alarmEngineSetUser(0, "Alice", "123456789"));
    CHECK(!alarmEngineSetUser(0, "Alice", "12a4"));
    CHECK(!alarmEngineSetUser(MAX_ALARM_USERS, "Alice", "1234"));

    REQUIRE(alarmEngineSetUser(0, "Alice", "1234"));
    REQUIRE(alarmEngineSetUser(1, "Bob", "1234")); // same PIN -> different salt & hash
    REQUIRE(alarmEngineSetUser(2, "Carol", "87654321"));
    CHECK_EQ(alarmEngineUserCount(), 3U);

    // Plaintext PINs must never exist in NVS; user blobs must differ despite identical PIN
    CHECK(!flashContains("1234"));
    CHECK(!flashContains("87654321"));
    const auto& ns = hostNvs()["alarm"];
    auto it0 = ns.find("user_0");
    auto it1 = ns.find("user_1");
    REQUIRE(it0 != ns.end() && it1 != ns.end());
    REQUIRE(it0->second.data.size() == 66 && it1->second.data.size() == 66);
    // Salt bytes [26..33] and hash bytes [34..65] must differ
    CHECK(memcmp(it0->second.data.data() + 26, it1->second.data.data() + 26, 8) != 0);
    CHECK(memcmp(it0->second.data.data() + 34, it1->second.data.data() + 34, 32) != 0);

    CHECK(alarmEngineGetUserName(2, userBuf, sizeof(userBuf)));
    CHECK_STR(userBuf, "Carol");
    CHECK(!alarmEngineGetUserName(3, userBuf, sizeof(userBuf)));

    // Verify PIN and command enforcement
    CHECK(alarmEngineVerifyPin("87654321", 2000, userBuf, sizeof(userBuf), &locked));
    CHECK_STR(userBuf, "Carol");

    AlarmActions act = {};
    REQUIRE(alarmEngineCommand(ACMD_ARM_HOME, nullptr, "web", 3000, &act) == ACMD_OK);
    CHECK_EQ(alarmEngineCommand(ACMD_DISARM, "0000", "web", 4000, &act, true), ACMD_INVALID_PIN);
    CHECK_EQ(alarmEngineCommand(ACMD_DISARM, "1234", "web", 5000, &act, true), ACMD_OK);

    // requirePin=false bypasses PIN check (local CLI)
    REQUIRE(alarmEngineCommand(ACMD_ARM_HOME, nullptr, "cli", 6000, &act) == ACMD_OK);
    CHECK_EQ(alarmEngineCommand(ACMD_DISARM, nullptr, "cli", 7000, &act, false), ACMD_OK);

    // Reboot preserves users; delete removes user
    alarmEngineInit(8000);
    CHECK_EQ(alarmEngineUserCount(), 3U);
    CHECK(alarmEngineVerifyPin("87654321", 9000, userBuf, sizeof(userBuf), &locked));
    CHECK(alarmEngineDeleteUser(2));
    CHECK(!alarmEngineDeleteUser(2));
    CHECK_EQ(alarmEngineUserCount(), 2U);
    CHECK(!alarmEngineVerifyPin("87654321", 10000, userBuf, sizeof(userBuf), &locked));
}

TEST(alarm_engine_pin_lockout_and_wraparound) {
    alarmEngineInit(0);
    REQUIRE(alarmEngineSetUser(0, "Alice", "4321"));

    uint32_t t = 0xFFFFFF00UL; // near 32-bit wraparound
    bool locked = false;
    char name[25] = {0};

    // 4 failures within window -> not locked yet
    for (int i = 0; i < 4; i++) {
        CHECK(!alarmEngineVerifyPin("9999", t + static_cast<uint32_t>(i * 100), name, sizeof(name), &locked));
        CHECK(!locked);
    }

    // 5th failure across wraparound triggers 30 s lockout and logs AEVT_PIN_LOCKOUT
    uint32_t lockAt = static_cast<uint32_t>(t + 500U); // wrapped past 0
    CHECK(!alarmEngineVerifyPin("9999", lockAt, name, sizeof(name), &locked));
    CHECK(locked);

    AlarmEvent ev = {};
    REQUIRE(alarmEngineGetEvent(0, &ev));
    CHECK_EQ(ev.type, AEVT_PIN_LOCKOUT);

    // Even valid PIN is rejected while locked out
    CHECK(!alarmEngineVerifyPin("4321", static_cast<uint32_t>(lockAt + 29999U), name, sizeof(name), &locked));
    CHECK(locked);
    AlarmStatus st = {};
    alarmEngineGetStatus(static_cast<uint32_t>(lockAt + 15000U), &st);
    CHECK(st.lockedOut);
    CHECK_EQ(st.lockoutRemSec, 15U);

    // At +30000 ms lockout expires
    CHECK(alarmEngineVerifyPin("4321", static_cast<uint32_t>(lockAt + 30000U), name, sizeof(name), &locked));
    CHECK(!locked);
    CHECK_STR(name, "Alice");

    // 4 failures at t2, then 5th failure after 10 min window resets counter (no lockout)
    uint32_t t2 = 500000UL;
    for (int i = 0; i < 4; i++) {
        CHECK(!alarmEngineVerifyPin("0000", t2 + static_cast<uint32_t>(i * 1000), name, sizeof(name), &locked));
        CHECK(!locked);
    }
    CHECK(!alarmEngineVerifyPin("0000", t2 + ALARM_PIN_WINDOW_MS, name, sizeof(name), &locked));
    CHECK(!locked);
    CHECK(alarmEngineVerifyPin("4321", t2 + ALARM_PIN_WINDOW_MS + 100U, name, sizeof(name), &locked));
}

TEST(alarm_engine_reboot_persistence_and_external_mode) {
    alarmEngineInit(0);
    AlarmConfig cfg = alarmEngineGetConfig();
    cfg.exitDelaySec = 0;
    REQUIRE(alarmEngineSetConfig(cfg));

    AlarmActions act = {};
    AlarmStatus st = {};
    REQUIRE(alarmEngineCommand(ACMD_ARM_AWAY, nullptr, "web", 1000, &act) == ACMD_OK);

    // Simulated reboot restores ARMED_AWAY and logs AEVT_REBOOT
    alarmEngineInit(2000);
    alarmEngineGetStatus(2000, &st);
    CHECK_EQ(st.state, ALARM_ARMED_AWAY);
    AlarmEvent ev = {};
    REQUIRE(alarmEngineGetEvent(0, &ev));
    CHECK_EQ(ev.type, AEVT_REBOOT);

    // External mode makes telemetry, commands, and tick no-ops; switching while armed is rejected
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "web", 3000, &act) == ACMD_OK);

    // Block ARM_HOME <-> ARM_AWAY without disarming, and block switching to external while armed
    REQUIRE(alarmEngineCommand(ACMD_ARM_HOME, nullptr, "web", 3100, &act) == ACMD_OK);
    CHECK_EQ(alarmEngineCommand(ACMD_ARM_AWAY, nullptr, "web", 3200, &act), ACMD_INVALID_STATE);
    cfg.mode = ALARM_MODE_EXTERNAL;
    CHECK(!alarmEngineSetConfig(cfg));
    CHECK_EQ(alarmEngineGetConfig().mode, ALARM_MODE_GATEWAY);
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "web", 3300, &act) == ACMD_OK);

    cfg.exitDelaySec = 10;
    cfg.mode = ALARM_MODE_GATEWAY;
    REQUIRE(alarmEngineSetConfig(cfg));
    REQUIRE(alarmEngineCommand(ACMD_ARM_AWAY, nullptr, "web", 3400, &act) == ACMD_OK);
    CHECK_EQ(alarmEngineCommand(ACMD_ARM_HOME, nullptr, "web", 3500, &act), ACMD_INVALID_STATE);
    alarmEngineTick(13400, &act);
    CHECK_EQ(alarmEngineCommand(ACMD_ARM_HOME, nullptr, "web", 13500, &act), ACMD_INVALID_STATE);
    REQUIRE(alarmEngineCommand(ACMD_DISARM, nullptr, "web", 13600, &act) == ACMD_OK);

    cfg.mode = ALARM_MODE_EXTERNAL;
    REQUIRE(alarmEngineSetConfig(cfg));

    CHECK_EQ(alarmEngineCommand(ACMD_ARM_AWAY, nullptr, "web", 4000, &act), ACMD_EXTERNAL_MODE);
    CHECK(!act.stateChanged);

    alarmEngineOnTelemetry(makeTelem("SMK00001", true, false, true, true, false),
                           false, false, 5000, &act);
    CHECK(!act.stateChanged);
    CHECK(!act.triggerSirens);
    alarmEngineTick(6000, &act);
    CHECK(!act.stateChanged);
    alarmEngineGetStatus(6000, &st);
    CHECK_EQ(st.state, ALARM_DISARMED);
    CHECK_EQ(st.mode, ALARM_MODE_EXTERNAL);
}

TEST(alarm_engine_event_ring_buffer_and_string_helpers) {
    alarmEngineInit(0);
    AlarmActions act = {};
    uint32_t t = 1000;

    // Generate 40 tamper info events (> MAX_ALARM_EVENTS = 32)
    for (int i = 0; i < 40; i++) {
        char id[16];
        snprintf(id, sizeof(id), "DEV%05d", i);
        alarmEngineOnTelemetry(makeTelem(id, false, false, true, false, false),
                               false, false, t + static_cast<uint32_t>(i * 1000), &act);
    }
    CHECK_EQ(alarmEngineGetEventCount(), MAX_ALARM_EVENTS);

    AlarmEvent newest = {}, oldest = {};
    REQUIRE(alarmEngineGetEvent(0, &newest));
    REQUIRE(alarmEngineGetEvent(MAX_ALARM_EVENTS - 1, &oldest));
    CHECK_EQ(newest.seq, 40U);
    CHECK_STR(newest.deviceId, "DEV00039");
    CHECK_EQ(oldest.seq, 9U);
    CHECK_STR(oldest.deviceId, "DEV00008");
    CHECK(!alarmEngineGetEvent(-1, &newest));
    CHECK(!alarmEngineGetEvent(MAX_ALARM_EVENTS, &newest));

    CHECK_STR(alarmStateName(ALARM_DISARMED), "disarmed");
    CHECK_STR(alarmStateName(ALARM_ARMED_AWAY), "armed_away");
    CHECK_STR(alarmModeName(ALARM_MODE_GATEWAY), "gateway");
    CHECK_STR(alarmModeName(ALARM_MODE_EXTERNAL), "external");
    CHECK_STR(alarmZoneName(ZONE_24H_FIRE), "24h_fire");
    CHECK_STR(alarmTriggerName(ALARM_TRIG_TAMPER), "tamper");
    CHECK_STR(alarmEventTypeName(AEVT_REARMED), "rearmed");

    AlarmZoneType z = ZONE_DISABLED;
    CHECK(alarmParseZone("PERIMETER", &z) && z == ZONE_PERIMETER);
    CHECK(alarmParseZone("Entry", &z) && z == ZONE_ENTRY);
    CHECK(alarmParseZone("interior", &z) && z == ZONE_INTERIOR);
    CHECK(alarmParseZone("24H_FIRE", &z) && z == ZONE_24H_FIRE);
    CHECK(alarmParseZone("disabled", &z) && z == ZONE_DISABLED);
    CHECK(!alarmParseZone("unknown", &z));

    AlarmMode m = ALARM_MODE_EXTERNAL;
    CHECK(alarmParseMode("Gateway", &m) && m == ALARM_MODE_GATEWAY);
    CHECK(alarmParseMode("EXTERNAL", &m) && m == ALARM_MODE_EXTERNAL);
    CHECK(!alarmParseMode("other", &m));
}


TEST(alarm_engine_external_events_only_reach_the_log) {
    hostNvsWipe();
    alarmEngineInit(0);
    AlarmStatus before = {}, after = {};
    alarmEngineGetStatus(5000, &before);
    const uint8_t count = alarmEngineGetEventCount();
    alarmEngineLogEvent(AEVT_MAINS_LOST, "Mains lost, battery 90 %", 5000);
    CHECK_EQ(alarmEngineGetEventCount(), count + 1);
    AlarmEvent ev = {};
    REQUIRE(alarmEngineGetEvent(0, &ev));
    CHECK_EQ(ev.type, AEVT_MAINS_LOST);
    CHECK_EQ(ev.uptimeSec, 5);
    CHECK(strcmp(alarmEventTypeName(ev.type), "mains_lost") == 0);
    CHECK(strcmp(ev.detail, "Mains lost, battery 90 %") == 0);
    alarmEngineGetStatus(5000, &after);
    CHECK_EQ(after.state, before.state);
}
