/**
 * @file alarm_engine.cpp
 * @brief Standalone gateway alarm state machine, NVS persistence, PIN auth, and event log.
 */

#include "alarm_engine.h"
#include <Preferences.h>
#include <mbedtls/sha256.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#if defined(HOST_TEST)
#include <esp_mac.h>
#else
#include <esp_random.h>
#endif

namespace {

constexpr const char* NVS_NS = "alarm";
constexpr size_t ZONE_BLOB_LEN = 36; // 1 active + 1 zone + 9 deviceId + 25 name
constexpr size_t USER_BLOB_LEN = 66; // 1 active + 25 name + 8 salt + 32 pinHash

struct AlarmUserSlot {
    bool active;
    char name[25];
    uint8_t salt[8];
    uint8_t pinHash[32];
};

struct AlarmEngineState {
    AlarmConfig config;
    AlarmZoneConfig zones[MAX_ALARM_ZONES];
    AlarmUserSlot users[MAX_ALARM_USERS];

    AlarmState state;
    AlarmState targetState;
    AlarmState prevArmedState;
    AlarmTriggerKind triggerKind;
    char triggerDeviceId[9];
    char changedBy[25];

    uint32_t phaseStartMs;
    uint32_t lastBeepMs;
    bool sirenActive;
    uint32_t sirenStartMs;

    uint8_t pinFails;
    bool pinLocked;
    bool pinWindowActive;
    uint32_t pinWindowStartMs;
    uint32_t pinLockStartMs;

    AlarmEvent events[MAX_ALARM_EVENTS];
    uint8_t eventHead;
    uint8_t eventCount;
    uint32_t nextEventSeq;
};

// Single 4-byte pointer in .dram0.bss on ESP32-S2; state is calloc'd once at alarmEngineInit().
AlarmEngineState* s_st = nullptr;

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

AlarmConfig defaultConfig() {
    AlarmConfig cfg;
    cfg.mode = ALARM_MODE_GATEWAY;
    cfg.exitDelaySec = 30;
    cfg.entryDelaySec = 20;
    cfg.sirenDurationSec = 180;
    cfg.autoRearm = true;
    cfg.beepDelayHome = false;
    cfg.beepDelayAway = true;
    return cfg;
}

void clampConfig(AlarmConfig* cfg) {
    if (!cfg) return;
    if (cfg->mode > ALARM_MODE_EXTERNAL) {
        cfg->mode = ALARM_MODE_GATEWAY;
    }
    if (cfg->exitDelaySec > ALARM_MAX_DELAY_SEC) {
        cfg->exitDelaySec = ALARM_MAX_DELAY_SEC;
    }
    if (cfg->entryDelaySec > ALARM_MAX_DELAY_SEC) {
        cfg->entryDelaySec = ALARM_MAX_DELAY_SEC;
    }
    if (cfg->sirenDurationSec < ALARM_MIN_SIREN_SEC) {
        cfg->sirenDurationSec = ALARM_MIN_SIREN_SEC;
    } else if (cfg->sirenDurationSec > ALARM_MAX_SIREN_SEC) {
        cfg->sirenDurationSec = ALARM_MAX_SIREN_SEC;
    }
}

bool validDeviceId(const char* deviceId) {
    if (!deviceId || deviceId[0] == '\0') return false;
    size_t len = strlen(deviceId);
    return len >= 1 && len <= 8;
}

bool isValidPin(const char* pin) {
    if (!pin) return false;
    size_t len = strlen(pin);
    if (len < ALARM_PIN_MIN_LEN || len > ALARM_PIN_MAX_LEN) return false;
    for (size_t i = 0; i < len; i++) {
        if (pin[i] < '0' || pin[i] > '9') return false;
    }
    return true;
}

void generateSalt(uint8_t salt[8], uint32_t seedHint) {
#if defined(HOST_TEST)
    static uint32_t s_saltSeq = 0;
    s_saltSeq++;
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    uint8_t digest[32];
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    static const char label[] = "verisure-alarm-host-salt:";
    mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(label), sizeof(label) - 1);
    mbedtls_sha256_update(&ctx, mac, sizeof(mac));
    mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(&s_saltSeq), sizeof(s_saltSeq));
    mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(&seedHint), sizeof(seedHint));
    mbedtls_sha256_finish(&ctx, digest);
    mbedtls_sha256_free(&ctx);
    memcpy(salt, digest, 8);
    wipeBuffer(digest, sizeof(digest));
#else
    (void)seedHint;
    esp_fill_random(salt, 8);
#endif
}

void hashPin(const uint8_t salt[8], const char* pin, uint8_t outHash[32]) {
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    static const char label[] = "verisure-alarm-pin:";
    mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(label), sizeof(label) - 1);
    mbedtls_sha256_update(&ctx, salt, 8);
    mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(pin), strlen(pin));
    mbedtls_sha256_finish(&ctx, outHash);
    mbedtls_sha256_free(&ctx);
}

bool constantTimeEqual(const uint8_t* a, const uint8_t* b, size_t len) {
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    }
    return diff == 0;
}

void makeIndexedKey(const char* prefix, uint8_t idx, char out[16]) {
    snprintf(out, 16, "%s%u", prefix, static_cast<unsigned>(idx));
}

void nvsSaveConfig(const AlarmConfig& cfg) {
    Preferences prefs;
    if (!prefs.begin(NVS_NS, false)) return;
    prefs.putChar("mode", static_cast<int8_t>(cfg.mode));
    prefs.putUShort("exit_delay", cfg.exitDelaySec);
    prefs.putUShort("entry_delay", cfg.entryDelaySec);
    prefs.putUShort("siren_dur", cfg.sirenDurationSec);
    prefs.putBool("auto_rearm", cfg.autoRearm);
    prefs.putBool("beep_home", cfg.beepDelayHome);
    prefs.putBool("beep_away", cfg.beepDelayAway);
    prefs.end();
}

void nvsLoadConfig(AlarmConfig* cfg) {
    *cfg = defaultConfig();
    Preferences prefs;
    if (!prefs.begin(NVS_NS, true)) return;
    int8_t rawMode = prefs.getChar("mode", static_cast<int8_t>(cfg->mode));
    if (rawMode >= 0 && rawMode <= static_cast<int8_t>(ALARM_MODE_EXTERNAL)) {
        cfg->mode = static_cast<AlarmMode>(rawMode);
    }
    cfg->exitDelaySec = prefs.getUShort("exit_delay", cfg->exitDelaySec);
    cfg->entryDelaySec = prefs.getUShort("entry_delay", cfg->entryDelaySec);
    uint16_t sirenDur = prefs.getUShort("siren_dur", cfg->sirenDurationSec);
    if (sirenDur < ALARM_MIN_SIREN_SEC) sirenDur = ALARM_MIN_SIREN_SEC;
    if (sirenDur > ALARM_MAX_SIREN_SEC) sirenDur = ALARM_MAX_SIREN_SEC;
    cfg->sirenDurationSec = static_cast<uint8_t>(sirenDur);
    cfg->autoRearm = prefs.getBool("auto_rearm", cfg->autoRearm);
    cfg->beepDelayHome = prefs.getBool("beep_home", cfg->beepDelayHome);
    cfg->beepDelayAway = prefs.getBool("beep_away", cfg->beepDelayAway);
    prefs.end();
    clampConfig(cfg);
}

void nvsSaveState(AlarmState state, const char changedBy[25]) {
    Preferences prefs;
    if (!prefs.begin(NVS_NS, false)) return;
    prefs.putChar("state", static_cast<int8_t>(state));
    prefs.putBytes("changed_by", changedBy, 25);
    prefs.end();
}

void nvsLoadState(AlarmState* outState, char changedBy[25]) {
    *outState = ALARM_DISARMED;
    memset(changedBy, 0, 25);
    Preferences prefs;
    if (!prefs.begin(NVS_NS, true)) return;
    int8_t rawState = prefs.getChar("state", static_cast<int8_t>(ALARM_DISARMED));
    if (rawState == static_cast<int8_t>(ALARM_ARMED_HOME) ||
        rawState == static_cast<int8_t>(ALARM_ARMED_AWAY) ||
        rawState == static_cast<int8_t>(ALARM_DISARMED)) {
        *outState = static_cast<AlarmState>(rawState);
    }
    char buf[25];
    if (prefs.getBytes("changed_by", buf, sizeof(buf)) == sizeof(buf)) {
        copyStr(changedBy, 25, buf);
    }
    prefs.end();
}

void nvsSaveZone(uint8_t idx, const AlarmZoneConfig& z) {
    char key[16];
    makeIndexedKey("zone_", idx, key);
    uint8_t blob[ZONE_BLOB_LEN];
    memset(blob, 0, sizeof(blob));
    blob[0] = z.active ? 1U : 0U;
    blob[1] = static_cast<uint8_t>(z.zone);
    memcpy(blob + 2, z.deviceId, 9);
    memcpy(blob + 11, z.name, 25);
    Preferences prefs;
    if (!prefs.begin(NVS_NS, false)) return;
    prefs.putBytes(key, blob, sizeof(blob));
    prefs.end();
}

void nvsRemoveZone(uint8_t idx) {
    char key[16];
    makeIndexedKey("zone_", idx, key);
    Preferences prefs;
    if (!prefs.begin(NVS_NS, false)) return;
    prefs.remove(key);
    prefs.end();
}

void nvsLoadZones(AlarmZoneConfig zones[MAX_ALARM_ZONES]) {
    Preferences prefs;
    if (!prefs.begin(NVS_NS, true)) return;
    for (uint8_t i = 0; i < MAX_ALARM_ZONES; i++) {
        char key[16];
        makeIndexedKey("zone_", i, key);
        uint8_t blob[ZONE_BLOB_LEN];
        if (prefs.getBytes(key, blob, sizeof(blob)) == sizeof(blob) && blob[0] == 1U) {
            zones[i].active = true;
            zones[i].zone = (blob[1] <= static_cast<uint8_t>(ZONE_DISABLED))
                                ? static_cast<AlarmZoneType>(blob[1])
                                : ZONE_PERIMETER;
            memcpy(zones[i].deviceId, blob + 2, 9);
            zones[i].deviceId[8] = '\0';
            memcpy(zones[i].name, blob + 11, 25);
            zones[i].name[24] = '\0';
        }
    }
    prefs.end();
}

void nvsSaveUser(uint8_t slot, const AlarmUserSlot& u) {
    char key[16];
    makeIndexedKey("user_", slot, key);
    uint8_t blob[USER_BLOB_LEN];
    memset(blob, 0, sizeof(blob));
    blob[0] = u.active ? 1U : 0U;
    memcpy(blob + 1, u.name, 25);
    memcpy(blob + 26, u.salt, 8);
    memcpy(blob + 34, u.pinHash, 32);
    Preferences prefs;
    if (prefs.begin(NVS_NS, false)) {
        prefs.putBytes(key, blob, sizeof(blob));
        prefs.end();
    }
    wipeBuffer(blob, sizeof(blob));
}

void nvsRemoveUser(uint8_t slot) {
    char key[16];
    makeIndexedKey("user_", slot, key);
    Preferences prefs;
    if (!prefs.begin(NVS_NS, false)) return;
    prefs.remove(key);
    prefs.end();
}

void nvsLoadUsers(AlarmUserSlot users[MAX_ALARM_USERS]) {
    Preferences prefs;
    if (!prefs.begin(NVS_NS, true)) return;
    for (uint8_t i = 0; i < MAX_ALARM_USERS; i++) {
        char key[16];
        makeIndexedKey("user_", i, key);
        uint8_t blob[USER_BLOB_LEN];
        if (prefs.getBytes(key, blob, sizeof(blob)) == sizeof(blob) && blob[0] == 1U) {
            users[i].active = true;
            memcpy(users[i].name, blob + 1, 25);
            users[i].name[24] = '\0';
            memcpy(users[i].salt, blob + 26, 8);
            memcpy(users[i].pinHash, blob + 34, 32);
        }
        wipeBuffer(blob, sizeof(blob));
    }
    prefs.end();
}

void pushEvent(AlarmEventType type, const char* deviceId, const char* detail, uint32_t nowMs) {
    if (!s_st) return;
    s_st->nextEventSeq++;
    AlarmEvent& ev = s_st->events[s_st->eventHead];
    ev.seq = s_st->nextEventSeq;
    ev.uptimeSec = nowMs / 1000UL;
    ev.type = type;
    copyStr(ev.deviceId, sizeof(ev.deviceId), deviceId);
    copyStr(ev.detail, sizeof(ev.detail), detail);
    s_st->eventHead = static_cast<uint8_t>((s_st->eventHead + 1U) % MAX_ALARM_EVENTS);
    if (s_st->eventCount < MAX_ALARM_EVENTS) {
        s_st->eventCount++;
    }
}

uint16_t msToRemSec(uint32_t remMs) {
    if (remMs == 0) return 0;
    uint32_t sec = (remMs + 999UL) / 1000UL;
    return (sec > 0xFFFFUL) ? 0xFFFFU : static_cast<uint16_t>(sec);
}

void enterTriggered(AlarmTriggerKind kind, const char* deviceId, const char* detail,
                    uint32_t nowMs, AlarmActions* outActions) {
    if (!s_st) return;
    const AlarmState prevState = s_st->state;
    const AlarmTriggerKind prevKind = s_st->triggerKind;

    // Preserve previous armed state if coming from armed or pending (not from disarmed/arming).
    if (prevState == ALARM_ARMED_HOME || prevState == ALARM_ARMED_AWAY) {
        s_st->prevArmedState = prevState;
    } else if (prevState == ALARM_DISARMED || prevState == ALARM_ARMING) {
        s_st->prevArmedState = ALARM_DISARMED;
    }

    // Avoid re-triggering sirens on repeated intrusion packets while already triggered & sounding.
    if (prevState == ALARM_TRIGGERED && s_st->sirenActive &&
        (kind != ALARM_TRIG_FIRE || prevKind == ALARM_TRIG_FIRE)) {
        return;
    }

    s_st->state = ALARM_TRIGGERED;
    s_st->targetState = ALARM_TRIGGERED;
    s_st->triggerKind = kind;
    copyStr(s_st->triggerDeviceId, sizeof(s_st->triggerDeviceId), deviceId);
    s_st->sirenActive = true;
    s_st->sirenStartMs = nowMs;

    if (outActions) {
        outActions->stateChanged = (prevState != ALARM_TRIGGERED);
        outActions->setCamerasArmed = true;
        outActions->camerasArmed = true;
        outActions->triggerSirens = true;
        outActions->sirenTone = 0;
        outActions->sirenDurationSec = s_st->config.sirenDurationSec;
        outActions->publishMqttState = true;
    }

    pushEvent(kind == ALARM_TRIG_FIRE ? AEVT_FIRE : AEVT_TRIGGERED,
              deviceId, detail ? detail : alarmTriggerName(kind), nowMs);
}

void refreshLockoutState(uint32_t nowMs) {
    if (!s_st || !s_st->pinLocked) return;
    uint32_t elapsed = static_cast<uint32_t>(nowMs - s_st->pinLockStartMs);
    if (elapsed >= ALARM_PIN_LOCK_MS) {
        s_st->pinLocked = false;
        s_st->pinFails = 0;
        s_st->pinWindowActive = false;
    }
}

}  // namespace

void alarmEngineInit(uint32_t nowMs) {
    if (!s_st) {
        s_st = static_cast<AlarmEngineState*>(calloc(1, sizeof(AlarmEngineState)));
        if (!s_st) return;
    } else {
        memset(s_st, 0, sizeof(*s_st));
    }

    nvsLoadConfig(&s_st->config);
    nvsLoadZones(s_st->zones);
    nvsLoadUsers(s_st->users);

    AlarmState restoredState = ALARM_DISARMED;
    nvsLoadState(&restoredState, s_st->changedBy);

    if (s_st->config.mode == ALARM_MODE_GATEWAY &&
        (restoredState == ALARM_ARMED_HOME || restoredState == ALARM_ARMED_AWAY)) {
        s_st->state = restoredState;
        s_st->targetState = restoredState;
        s_st->prevArmedState = restoredState;
        pushEvent(AEVT_REBOOT, "", alarmStateName(restoredState), nowMs);
    } else {
        s_st->state = ALARM_DISARMED;
        s_st->targetState = ALARM_DISARMED;
        s_st->prevArmedState = ALARM_DISARMED;
        if (s_st->config.mode == ALARM_MODE_EXTERNAL) {
            s_st->changedBy[0] = '\0';
        }
    }
}

void alarmEngineReset() {
    Preferences prefs;
    if (prefs.begin(NVS_NS, false)) {
        prefs.clear();
        prefs.end();
    }
    if (s_st) {
        memset(s_st, 0, sizeof(*s_st));
        s_st->config = defaultConfig();
        s_st->state = ALARM_DISARMED;
        s_st->targetState = ALARM_DISARMED;
        s_st->prevArmedState = ALARM_DISARMED;
    }
}

AlarmConfig alarmEngineGetConfig() {
    if (!s_st) return defaultConfig();
    return s_st->config;
}

bool alarmEngineSetConfig(const AlarmConfig& cfg) {
    if (!s_st) return false;
    if (cfg.mode > ALARM_MODE_EXTERNAL) return false;
    if (cfg.mode == ALARM_MODE_EXTERNAL && s_st->state != ALARM_DISARMED) return false;
    AlarmConfig clean = cfg;
    clampConfig(&clean);
    s_st->config = clean;
    nvsSaveConfig(clean);
    return true;
}

bool alarmEngineSetZone(const char* deviceId, const char* name, AlarmZoneType zone) {
    if (!s_st || !validDeviceId(deviceId)) return false;
    if (zone > ZONE_DISABLED) return false;

    int freeIdx = -1;
    int matchIdx = -1;
    for (int i = 0; i < MAX_ALARM_ZONES; i++) {
        if (s_st->zones[i].active) {
            if (strcmp(s_st->zones[i].deviceId, deviceId) == 0) {
                matchIdx = i;
                break;
            }
        } else if (freeIdx < 0) {
            freeIdx = i;
        }
    }

    int idx = (matchIdx >= 0) ? matchIdx : freeIdx;
    if (idx < 0) return false;

    AlarmZoneConfig& z = s_st->zones[idx];
    z.active = true;
    copyStr(z.deviceId, sizeof(z.deviceId), deviceId);
    copyStr(z.name, sizeof(z.name), name);
    z.zone = zone;
    nvsSaveZone(static_cast<uint8_t>(idx), z);
    return true;
}

bool alarmEngineRemoveZone(const char* deviceId) {
    if (!s_st || !validDeviceId(deviceId)) return false;
    for (int i = 0; i < MAX_ALARM_ZONES; i++) {
        if (s_st->zones[i].active && strcmp(s_st->zones[i].deviceId, deviceId) == 0) {
            memset(&s_st->zones[i], 0, sizeof(s_st->zones[i]));
            nvsRemoveZone(static_cast<uint8_t>(i));
            return true;
        }
    }
    return false;
}

uint8_t alarmEngineGetZoneCount() {
    if (!s_st) return 0;
    uint8_t count = 0;
    for (int i = 0; i < MAX_ALARM_ZONES; i++) {
        if (s_st->zones[i].active) count++;
    }
    return count;
}

bool alarmEngineGetZone(uint8_t idx, AlarmZoneConfig* out) {
    if (!s_st || !out) return false;
    uint8_t seen = 0;
    for (int i = 0; i < MAX_ALARM_ZONES; i++) {
        if (!s_st->zones[i].active) continue;
        if (seen == idx) {
            *out = s_st->zones[i];
            return true;
        }
        seen++;
    }
    return false;
}

bool alarmEngineFindZone(const char* deviceId, AlarmZoneConfig* out) {
    if (!s_st || !validDeviceId(deviceId)) return false;
    for (int i = 0; i < MAX_ALARM_ZONES; i++) {
        if (s_st->zones[i].active && strcmp(s_st->zones[i].deviceId, deviceId) == 0) {
            if (out) *out = s_st->zones[i];
            return true;
        }
    }
    return false;
}

AlarmZoneType alarmEngineEffectiveZone(const char* deviceId, bool isSmoke, bool isCam,
                                       bool isSiren, bool isSvk) {
    AlarmZoneConfig cfg;
    if (deviceId && alarmEngineFindZone(deviceId, &cfg)) {
        return cfg.zone;
    }
    if (isSmoke) return ZONE_24H_FIRE;
    if (isCam) return ZONE_INTERIOR;
    if (isSiren || isSvk) return ZONE_DISABLED;
    return ZONE_PERIMETER;
}

bool alarmEngineVerifyPin(const char* pin, uint32_t nowMs, char* outUserName,
                          size_t outNameLen, bool* outLockedOut) {
    if (outUserName && outNameLen > 0) outUserName[0] = '\0';
    if (outLockedOut) *outLockedOut = false;
    if (!s_st) return false;

    if (alarmEngineUserCount() == 0) {
        return true;
    }

    refreshLockoutState(nowMs);
    if (s_st->pinLocked) {
        if (outLockedOut) *outLockedOut = true;
        return false;
    }

    bool matched = false;
    int matchedSlot = -1;
    if (isValidPin(pin)) {
        uint8_t digest[32];
        for (int i = 0; i < MAX_ALARM_USERS; i++) {
            if (!s_st->users[i].active) continue;
            hashPin(s_st->users[i].salt, pin, digest);
            if (constantTimeEqual(digest, s_st->users[i].pinHash, 32) && !matched) {
                matched = true;
                matchedSlot = i;
            }
        }
        wipeBuffer(digest, sizeof(digest));
    }

    if (matched) {
        s_st->pinFails = 0;
        s_st->pinLocked = false;
        s_st->pinWindowActive = false;
        if (outUserName && outNameLen > 0) {
            copyStr(outUserName, outNameLen, s_st->users[matchedSlot].name);
        }
        return true;
    }

    if (!s_st->pinWindowActive ||
        static_cast<uint32_t>(nowMs - s_st->pinWindowStartMs) >= ALARM_PIN_WINDOW_MS) {
        s_st->pinWindowActive = true;
        s_st->pinWindowStartMs = nowMs;
        s_st->pinFails = 1;
    } else {
        s_st->pinFails++;
    }

    if (s_st->pinFails >= ALARM_PIN_MAX_FAILS) {
        s_st->pinLocked = true;
        s_st->pinLockStartMs = nowMs;
        if (outLockedOut) *outLockedOut = true;
        pushEvent(AEVT_PIN_LOCKOUT, "", "pin_lockout", nowMs);
    }

    return false;
}

bool alarmEngineSetUser(uint8_t slot, const char* name, const char* pin) {
    if (!s_st || slot >= MAX_ALARM_USERS || !isValidPin(pin)) return false;

    AlarmUserSlot& u = s_st->users[slot];
    u.active = true;
    copyStr(u.name, sizeof(u.name), name);
    generateSalt(u.salt, static_cast<uint32_t>(slot) + 1U);
    hashPin(u.salt, pin, u.pinHash);
    nvsSaveUser(slot, u);
    return true;
}

bool alarmEngineDeleteUser(uint8_t slot) {
    if (!s_st || slot >= MAX_ALARM_USERS || !s_st->users[slot].active) return false;
    wipeBuffer(&s_st->users[slot], sizeof(s_st->users[slot]));
    nvsRemoveUser(slot);
    return true;
}

uint8_t alarmEngineUserCount() {
    if (!s_st) return 0;
    uint8_t count = 0;
    for (int i = 0; i < MAX_ALARM_USERS; i++) {
        if (s_st->users[i].active) count++;
    }
    return count;
}

bool alarmEngineGetUserName(uint8_t slot, char* out, size_t outLen) {
    if (!s_st || slot >= MAX_ALARM_USERS || !s_st->users[slot].active) {
        if (out && outLen > 0) out[0] = '\0';
        return false;
    }
    if (out && outLen > 0) {
        copyStr(out, outLen, s_st->users[slot].name);
    }
    return true;
}

uint8_t alarmEngineGetEventCount() {
    return s_st ? s_st->eventCount : 0;
}

bool alarmEngineGetEvent(int newestIdx, AlarmEvent* out) {
    if (!s_st || !out || newestIdx < 0 || newestIdx >= static_cast<int>(s_st->eventCount)) {
        return false;
    }
    int pos = (static_cast<int>(s_st->eventHead) - 1 - newestIdx + MAX_ALARM_EVENTS) % MAX_ALARM_EVENTS;
    *out = s_st->events[pos];
    return true;
}

void alarmEngineLogEvent(AlarmEventType type, const char* detail, uint32_t nowMs, const char* deviceId) {
    pushEvent(type, deviceId, detail, nowMs);
}

AlarmCmdResult alarmEngineCommand(AlarmCommand cmd, const char* pin, const char* source,
                                  uint32_t nowMs, AlarmActions* outActions, bool requirePin) {
    if (outActions) memset(outActions, 0, sizeof(*outActions));
    if (!s_st) return ACMD_NOT_INITIALIZED;
    if (s_st->config.mode == ALARM_MODE_EXTERNAL) return ACMD_EXTERNAL_MODE;

    char userName[25] = {0};
    if ((cmd == ACMD_DISARM || cmd == ACMD_SILENCE_SIREN) &&
        requirePin && alarmEngineUserCount() > 0) {
        bool lockedOut = false;
        if (!alarmEngineVerifyPin(pin, nowMs, userName, sizeof(userName), &lockedOut)) {
            return lockedOut ? ACMD_LOCKED_OUT : ACMD_INVALID_PIN;
        }
    }

    const char* actor = (userName[0] != '\0') ? userName : (source ? source : "");

    switch (cmd) {
        case ACMD_DISARM: {
            if (s_st->state == ALARM_DISARMED && !s_st->sirenActive) {
                return ACMD_OK;
            }
            const bool hadSiren = s_st->sirenActive;
            s_st->state = ALARM_DISARMED;
            s_st->targetState = ALARM_DISARMED;
            s_st->prevArmedState = ALARM_DISARMED;
            s_st->triggerKind = ALARM_TRIG_NONE;
            s_st->triggerDeviceId[0] = '\0';
            s_st->sirenActive = false;
            copyStr(s_st->changedBy, sizeof(s_st->changedBy), actor);
            nvsSaveState(ALARM_DISARMED, s_st->changedBy);
            pushEvent(AEVT_DISARMED, "", actor, nowMs);
            if (outActions) {
                outActions->stateChanged = true;
                outActions->setCamerasArmed = true;
                outActions->camerasArmed = false;
                outActions->stopSirens = hadSiren;
                outActions->publishMqttState = true;
            }
            return ACMD_OK;
        }

        case ACMD_ARM_HOME: {
            if (s_st->state == ALARM_ARMED_HOME) {
                return ACMD_OK;
            }
            if (s_st->state != ALARM_DISARMED) {
                return ACMD_INVALID_STATE;
            }
            s_st->state = ALARM_ARMED_HOME;
            s_st->targetState = ALARM_ARMED_HOME;
            s_st->prevArmedState = ALARM_ARMED_HOME;
            s_st->triggerKind = ALARM_TRIG_NONE;
            s_st->triggerDeviceId[0] = '\0';
            copyStr(s_st->changedBy, sizeof(s_st->changedBy), actor);
            nvsSaveState(ALARM_ARMED_HOME, s_st->changedBy);
            pushEvent(AEVT_ARMED_HOME, "", actor, nowMs);
            if (outActions) {
                outActions->stateChanged = true;
                outActions->setCamerasArmed = true;
                outActions->camerasArmed = true;
                outActions->publishMqttState = true;
            }
            return ACMD_OK;
        }

        case ACMD_ARM_AWAY: {
            if (s_st->state == ALARM_ARMED_AWAY || s_st->state == ALARM_ARMING) {
                return ACMD_OK;
            }
            if (s_st->state != ALARM_DISARMED) {
                return ACMD_INVALID_STATE;
            }
            copyStr(s_st->changedBy, sizeof(s_st->changedBy), actor);
            s_st->triggerKind = ALARM_TRIG_NONE;
            s_st->triggerDeviceId[0] = '\0';

            if (s_st->config.exitDelaySec > 0) {
                s_st->state = ALARM_ARMING;
                s_st->targetState = ALARM_ARMED_AWAY;
                s_st->phaseStartMs = nowMs;
                s_st->lastBeepMs = nowMs;
                pushEvent(AEVT_ARMING, "", actor, nowMs);
                if (outActions) {
                    outActions->stateChanged = true;
                    outActions->publishMqttState = true;
                    if (s_st->config.beepDelayAway) {
                        outActions->triggerSirens = true;
                        outActions->sirenTone = 4;
                        outActions->sirenDurationSec = 1;
                    }
                }
            } else {
                s_st->state = ALARM_ARMED_AWAY;
                s_st->targetState = ALARM_ARMED_AWAY;
                s_st->prevArmedState = ALARM_ARMED_AWAY;
                nvsSaveState(ALARM_ARMED_AWAY, s_st->changedBy);
                pushEvent(AEVT_ARMED_AWAY, "", actor, nowMs);
                if (outActions) {
                    outActions->stateChanged = true;
                    outActions->setCamerasArmed = true;
                    outActions->camerasArmed = true;
                    outActions->publishMqttState = true;
                }
            }
            return ACMD_OK;
        }

        case ACMD_SILENCE_SIREN: {
            if (s_st->state != ALARM_TRIGGERED && !s_st->sirenActive) {
                return ACMD_INVALID_STATE;
            }
            if (!s_st->sirenActive) {
                return ACMD_OK;
            }
            s_st->sirenActive = false;
            pushEvent(AEVT_SIREN_SILENCED, "", actor, nowMs);
            if (outActions) {
                outActions->stopSirens = true;
                outActions->publishMqttState = true;
            }
            return ACMD_OK;
        }

        case ACMD_TRIGGER: {
            copyStr(s_st->changedBy, sizeof(s_st->changedBy), actor);
            enterTriggered(ALARM_TRIG_MANUAL, "", actor, nowMs, outActions);
            return ACMD_OK;
        }

        default:
            return ACMD_INVALID_STATE;
    }
}

void alarmEngineOnTelemetry(const VerisureTelemetry& telem, bool isCam, bool isSiren,
                            uint32_t nowMs, AlarmActions* outActions) {
    if (outActions) memset(outActions, 0, sizeof(*outActions));
    if (!s_st || s_st->config.mode == ALARM_MODE_EXTERNAL || telem.deviceId[0] == '\0') {
        return;
    }

    const AlarmZoneType zone = alarmEngineEffectiveZone(
        telem.deviceId, telem.isSmoke, isCam, isSiren, telem.isSvk);

    // 1. 24h fire triggers regardless of current armed/disarmed state.
    if (zone == ZONE_24H_FIRE && telem.isOpen) {
        enterTriggered(ALARM_TRIG_FIRE, telem.deviceId, "fire", nowMs, outActions);
        return;
    }

    // 2. Tamper switch: info log when disarmed, immediate alarm when armed/arming/pending.
    if (telem.isButton) {
        if (s_st->state == ALARM_DISARMED) {
            pushEvent(AEVT_TAMPER_INFO, telem.deviceId, "tamper", nowMs);
            return;
        }
        if (s_st->state == ALARM_ARMED_HOME || s_st->state == ALARM_ARMED_AWAY ||
            s_st->state == ALARM_ARMING || s_st->state == ALARM_PENDING) {
            enterTriggered(ALARM_TRIG_TAMPER, telem.deviceId, "tamper", nowMs, outActions);
            return;
        }
    }

    // 3. Intrusion (reed open or shock/motion).
    if (!(telem.isOpen || telem.isShock)) {
        return;
    }
    if (zone == ZONE_DISABLED || zone == ZONE_24H_FIRE) {
        return;
    }

    const bool armedAny = (s_st->state == ALARM_ARMED_HOME || s_st->state == ALARM_ARMED_AWAY);
    if (zone == ZONE_ENTRY) {
        if (!armedAny) return;
        if (s_st->config.entryDelaySec > 0) {
            s_st->prevArmedState = s_st->state;
            s_st->state = ALARM_PENDING;
            s_st->targetState = ALARM_TRIGGERED;
            s_st->triggerKind = ALARM_TRIG_INTRUSION;
            copyStr(s_st->triggerDeviceId, sizeof(s_st->triggerDeviceId), telem.deviceId);
            s_st->phaseStartMs = nowMs;
            s_st->lastBeepMs = nowMs;
            pushEvent(AEVT_PENDING, telem.deviceId, "entry_delay", nowMs);
            if (outActions) {
                outActions->stateChanged = true;
                outActions->publishMqttState = true;
                const bool beep = (s_st->prevArmedState == ALARM_ARMED_HOME)
                                      ? s_st->config.beepDelayHome
                                      : s_st->config.beepDelayAway;
                if (beep) {
                    outActions->triggerSirens = true;
                    outActions->sirenTone = 4;
                    outActions->sirenDurationSec = 1;
                }
            }
        } else {
            enterTriggered(ALARM_TRIG_INTRUSION, telem.deviceId, "entry", nowMs, outActions);
        }
    } else if (zone == ZONE_PERIMETER) {
        if (armedAny) {
            enterTriggered(ALARM_TRIG_INTRUSION, telem.deviceId, "perimeter", nowMs, outActions);
        }
    } else if (zone == ZONE_INTERIOR) {
        if (s_st->state == ALARM_ARMED_AWAY) {
            enterTriggered(ALARM_TRIG_INTRUSION, telem.deviceId, "interior", nowMs, outActions);
        }
    }
}

void alarmEngineOnGatewayTamper(const char* detail, uint32_t nowMs, AlarmActions* outActions) {
    if (outActions) memset(outActions, 0, sizeof(*outActions));
    if (!s_st) return;
    if (s_st->config.mode == ALARM_MODE_EXTERNAL ||
        s_st->state == ALARM_DISARMED || s_st->state == ALARM_TRIGGERED) {
        pushEvent(AEVT_TAMPER_INFO, ALARM_GATEWAY_ID, detail, nowMs);
        return;
    }
    enterTriggered(ALARM_TRIG_TAMPER, ALARM_GATEWAY_ID, detail, nowMs, outActions);
}

void alarmEngineTick(uint32_t nowMs, AlarmActions* outActions) {
    if (outActions) memset(outActions, 0, sizeof(*outActions));
    if (!s_st) return;

    refreshLockoutState(nowMs);
    if (s_st->config.mode == ALARM_MODE_EXTERNAL) return;

    if (s_st->state == ALARM_ARMING) {
        const uint32_t delayMs = static_cast<uint32_t>(s_st->config.exitDelaySec) * 1000UL;
        if (static_cast<uint32_t>(nowMs - s_st->phaseStartMs) >= delayMs) {
            s_st->state = ALARM_ARMED_AWAY;
            s_st->targetState = ALARM_ARMED_AWAY;
            s_st->prevArmedState = ALARM_ARMED_AWAY;
            nvsSaveState(ALARM_ARMED_AWAY, s_st->changedBy);
            pushEvent(AEVT_ARMED_AWAY, "", s_st->changedBy, nowMs);
            if (outActions) {
                outActions->stateChanged = true;
                outActions->setCamerasArmed = true;
                outActions->camerasArmed = true;
                outActions->publishMqttState = true;
            }
        } else if (s_st->config.beepDelayAway &&
                   static_cast<uint32_t>(nowMs - s_st->lastBeepMs) >= ALARM_BEEP_INTERVAL_MS) {
            s_st->lastBeepMs = nowMs;
            if (outActions) {
                outActions->triggerSirens = true;
                outActions->sirenTone = 4;
                outActions->sirenDurationSec = 1;
            }
        }
    } else if (s_st->state == ALARM_PENDING) {
        const uint32_t delayMs = static_cast<uint32_t>(s_st->config.entryDelaySec) * 1000UL;
        if (static_cast<uint32_t>(nowMs - s_st->phaseStartMs) >= delayMs) {
            char trigId[9];
            copyStr(trigId, sizeof(trigId), s_st->triggerDeviceId);
            enterTriggered(ALARM_TRIG_INTRUSION, trigId, "entry_timeout", nowMs, outActions);
        } else {
            const bool beep = (s_st->prevArmedState == ALARM_ARMED_HOME)
                                  ? s_st->config.beepDelayHome
                                  : s_st->config.beepDelayAway;
            if (beep && static_cast<uint32_t>(nowMs - s_st->lastBeepMs) >= ALARM_BEEP_INTERVAL_MS) {
                s_st->lastBeepMs = nowMs;
                if (outActions) {
                    outActions->triggerSirens = true;
                    outActions->sirenTone = 4;
                    outActions->sirenDurationSec = 1;
                }
            }
        }
    } else if (s_st->state == ALARM_TRIGGERED && s_st->sirenActive) {
        const uint32_t sirenMs = static_cast<uint32_t>(s_st->config.sirenDurationSec) * 1000UL;
        if (static_cast<uint32_t>(nowMs - s_st->sirenStartMs) >= sirenMs) {
            s_st->sirenActive = false;
            if (outActions) {
                outActions->stopSirens = true;
                outActions->publishMqttState = true;
            }
            if (s_st->config.autoRearm && s_st->triggerKind != ALARM_TRIG_FIRE &&
                (s_st->prevArmedState == ALARM_ARMED_HOME || s_st->prevArmedState == ALARM_ARMED_AWAY)) {
                s_st->state = s_st->prevArmedState;
                s_st->targetState = s_st->prevArmedState;
                s_st->triggerKind = ALARM_TRIG_NONE;
                s_st->triggerDeviceId[0] = '\0';
                nvsSaveState(s_st->state, s_st->changedBy);
                pushEvent(AEVT_REARMED, "", alarmStateName(s_st->state), nowMs);
                if (outActions) {
                    outActions->stateChanged = true;
                }
            } else {
                pushEvent(AEVT_SIREN_SILENCED, "", "timeout", nowMs);
            }
        }
    }
}

void alarmEngineGetStatus(uint32_t nowMs, AlarmStatus* out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s_st) return;

    refreshLockoutState(nowMs);

    out->state = s_st->state;
    out->targetState = s_st->targetState;
    out->mode = s_st->config.mode;
    out->triggerKind = s_st->triggerKind;
    copyStr(out->triggerDeviceId, sizeof(out->triggerDeviceId), s_st->triggerDeviceId);
    copyStr(out->changedBy, sizeof(out->changedBy), s_st->changedBy);
    out->sirenActive = s_st->sirenActive;
    out->userCount = alarmEngineUserCount();

    if (s_st->state == ALARM_ARMING) {
        const uint32_t delayMs = static_cast<uint32_t>(s_st->config.exitDelaySec) * 1000UL;
        const uint32_t elapsed = static_cast<uint32_t>(nowMs - s_st->phaseStartMs);
        out->remainingSec = (elapsed < delayMs) ? msToRemSec(delayMs - elapsed) : 0;
    } else if (s_st->state == ALARM_PENDING) {
        const uint32_t delayMs = static_cast<uint32_t>(s_st->config.entryDelaySec) * 1000UL;
        const uint32_t elapsed = static_cast<uint32_t>(nowMs - s_st->phaseStartMs);
        out->remainingSec = (elapsed < delayMs) ? msToRemSec(delayMs - elapsed) : 0;
    } else if (s_st->state == ALARM_TRIGGERED && s_st->sirenActive) {
        const uint32_t sirenMs = static_cast<uint32_t>(s_st->config.sirenDurationSec) * 1000UL;
        const uint32_t elapsed = static_cast<uint32_t>(nowMs - s_st->sirenStartMs);
        out->remainingSec = (elapsed < sirenMs) ? msToRemSec(sirenMs - elapsed) : 0;
    }

    if (s_st->pinLocked) {
        const uint32_t elapsed = static_cast<uint32_t>(nowMs - s_st->pinLockStartMs);
        if (elapsed < ALARM_PIN_LOCK_MS) {
            out->lockedOut = true;
            out->lockoutRemSec = msToRemSec(ALARM_PIN_LOCK_MS - elapsed);
        }
    }
}

const char* alarmStateName(AlarmState s) {
    switch (s) {
        case ALARM_DISARMED:   return "disarmed";
        case ALARM_ARMING:     return "arming";
        case ALARM_ARMED_HOME: return "armed_home";
        case ALARM_ARMED_AWAY: return "armed_away";
        case ALARM_PENDING:    return "pending";
        case ALARM_TRIGGERED:  return "triggered";
        default:               return "unknown";
    }
}

const char* alarmModeName(AlarmMode m) {
    switch (m) {
        case ALARM_MODE_GATEWAY:  return "gateway";
        case ALARM_MODE_EXTERNAL: return "external";
        default:                  return "unknown";
    }
}

const char* alarmZoneName(AlarmZoneType z) {
    switch (z) {
        case ZONE_PERIMETER: return "perimeter";
        case ZONE_ENTRY:     return "entry";
        case ZONE_INTERIOR:  return "interior";
        case ZONE_24H_FIRE:  return "24h_fire";
        case ZONE_DISABLED:  return "disabled";
        default:             return "unknown";
    }
}

const char* alarmTriggerName(AlarmTriggerKind k) {
    switch (k) {
        case ALARM_TRIG_NONE:      return "none";
        case ALARM_TRIG_INTRUSION: return "intrusion";
        case ALARM_TRIG_FIRE:      return "fire";
        case ALARM_TRIG_TAMPER:    return "tamper";
        case ALARM_TRIG_MANUAL:    return "manual";
        default:                   return "unknown";
    }
}

const char* alarmEventTypeName(AlarmEventType t) {
    switch (t) {
        case AEVT_NONE:           return "none";
        case AEVT_ARMING:         return "arming";
        case AEVT_ARMED_HOME:     return "armed_home";
        case AEVT_ARMED_AWAY:     return "armed_away";
        case AEVT_DISARMED:       return "disarmed";
        case AEVT_PENDING:        return "pending";
        case AEVT_TRIGGERED:      return "triggered";
        case AEVT_FIRE:           return "fire";
        case AEVT_TAMPER_INFO:    return "tamper_info";
        case AEVT_REARMED:        return "rearmed";
        case AEVT_SIREN_SILENCED: return "siren_silenced";
        case AEVT_REBOOT:         return "reboot";
        case AEVT_PIN_LOCKOUT:    return "pin_lockout";
        case AEVT_MAINS_LOST:     return "mains_lost";
        case AEVT_MAINS_RESTORED: return "mains_restored";
        case AEVT_BATTERY_LOW:    return "battery_low";
        default:                  return "unknown";
    }
}

bool alarmParseZone(const char* str, AlarmZoneType* out) {
    if (!str || !out) return false;
    if (strcasecmp(str, "perimeter") == 0) { *out = ZONE_PERIMETER; return true; }
    if (strcasecmp(str, "entry") == 0)     { *out = ZONE_ENTRY;     return true; }
    if (strcasecmp(str, "interior") == 0)  { *out = ZONE_INTERIOR;  return true; }
    if (strcasecmp(str, "24h_fire") == 0 || strcasecmp(str, "fire") == 0 ||
        strcasecmp(str, "24h") == 0) {
        *out = ZONE_24H_FIRE;
        return true;
    }
    if (strcasecmp(str, "disabled") == 0)  { *out = ZONE_DISABLED;  return true; }
    return false;
}

bool alarmParseMode(const char* str, AlarmMode* out) {
    if (!str || !out) return false;
    if (strcasecmp(str, "gateway") == 0)  { *out = ALARM_MODE_GATEWAY;  return true; }
    if (strcasecmp(str, "external") == 0) { *out = ALARM_MODE_EXTERNAL; return true; }
    return false;
}

