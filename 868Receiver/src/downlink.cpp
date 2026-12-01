/**
 * @file downlink.cpp
 * @brief Gateway -> camera downlink state (see downlink.h).
 */
#include "downlink.h"
#include "sensor_registry.h"

#include <Preferences.h>
#include <stdlib.h>
#include <string.h>

static_assert(DOWNLINK_MAX_DEVICES == MAX_SENSORS, "DOWNLINK_MAX_DEVICES must equal MAX_SENSORS");

#define DOWNLINK_CMD_TTL_MS    (15UL * 60UL * 1000UL)   // a request not delivered by then is dropped
#define DOWNLINK_MAX_FAST_WAKE 16

struct PendingCommand {
    char deviceId[9];
    uint8_t cmd;
    uint8_t smokeSound;
    uint8_t smokeRepeats;
    uint8_t smokeInterval;
    uint8_t smokeLang;
    uint32_t resendMap;     // resend request (0 = none): bit i = chunk resendFirst + i
    uint16_t resendFirst;
    bool sent;      // included in at least one poll answer
    unsigned long queuedAt;
};

struct FastWakeEntry {
    bool used;
    bool fwLoaded;
    bool enabled;
    bool langLoaded;
    uint8_t smokeLang;
    char deviceId[9];
};

static bool s_armed = false;
// Heap-allocated once to keep .dram0.bss to 4-byte pointers on ESP32-S2.
static PendingCommand* s_pending = nullptr;
static FastWakeEntry* s_fw = nullptr;

static PendingCommand* getPendingTable() {
    if (!s_pending) {
        s_pending = static_cast<PendingCommand*>(calloc(DOWNLINK_MAX_DEVICES, sizeof(PendingCommand)));
    }
    return s_pending;
}

static void expirePending() {
    PendingCommand* tbl = getPendingTable();
    if (!tbl) return;
    unsigned long now = millis();
    for (int i = 0; i < DOWNLINK_MAX_DEVICES; i++) {
        if ((tbl[i].cmd || tbl[i].resendMap) && now - tbl[i].queuedAt > DOWNLINK_CMD_TTL_MS) {
            tbl[i].cmd = 0;
            tbl[i].resendMap = 0;
        }
    }
}


void downlinkInit() {
    Preferences prefs;
    prefs.begin("downlink", true);
    s_armed = prefs.getBool("armed", false);
    prefs.end();
    if (!s_pending) {
        s_pending = static_cast<PendingCommand*>(calloc(DOWNLINK_MAX_DEVICES, sizeof(PendingCommand)));
    } else {
        memset(s_pending, 0, sizeof(PendingCommand) * DOWNLINK_MAX_DEVICES);
    }
    if (!s_fw) {
        s_fw = static_cast<FastWakeEntry*>(calloc(DOWNLINK_MAX_FAST_WAKE, sizeof(FastWakeEntry)));
    } else {
        memset(s_fw, 0, sizeof(FastWakeEntry) * DOWNLINK_MAX_FAST_WAKE);
    }
}

static bool validDeviceId(const char* deviceId) {
    if (!deviceId) return false;
    for (int i = 0; i < 8; i++) {
        if (!deviceId[i]) return false;
    }
    return deviceId[8] == '\0';
}

static void makeDeviceKey(const char* prefix, const char* deviceId, char outKey[12]) {
    memcpy(outKey, prefix, 3);
    memcpy(outKey + 3, deviceId, 8);
    outKey[11] = '\0';
}

static FastWakeEntry* getFwTable() {
    if (!s_fw) {
        s_fw = static_cast<FastWakeEntry*>(calloc(DOWNLINK_MAX_FAST_WAKE, sizeof(FastWakeEntry)));
    }
    return s_fw;
}

static FastWakeEntry* findOrAllocFwEntry(FastWakeEntry* tbl, const char* deviceId, bool* wasCached) {
    if (wasCached) *wasCached = false;
    FastWakeEntry* freeSlot = nullptr;
    for (int i = 0; i < DOWNLINK_MAX_FAST_WAKE; i++) {
        if (tbl[i].used) {
            if (strncmp(tbl[i].deviceId, deviceId, 8) == 0) {
                if (wasCached) *wasCached = true;
                return &tbl[i];
            }
        } else if (!freeSlot) {
            freeSlot = &tbl[i];
        }
    }
    FastWakeEntry* slot = freeSlot ? freeSlot : &tbl[0];
    slot->used = true;
    slot->fwLoaded = false;
    slot->enabled = false;
    slot->langLoaded = false;
    slot->smokeLang = DOWNLINK_SMOKE_DEFAULT_LANG;
    memcpy(slot->deviceId, deviceId, 8);
    slot->deviceId[8] = '\0';
    return slot;
}

void downlinkSetFastWake(const char* deviceId, bool enabled) {
    if (!validDeviceId(deviceId)) return;
    FastWakeEntry* tbl = getFwTable();
    bool cached = false;
    FastWakeEntry* e = tbl ? findOrAllocFwEntry(tbl, deviceId, &cached) : nullptr;
    char key[12];
    makeDeviceKey("fw_", deviceId, key);

    bool prev = false;
    if (cached && e && e->fwLoaded) {
        prev = e->enabled;
    } else {
        Preferences prefs;
        prefs.begin("downlink", true);
        prev = prefs.getBool(key, false);
        prefs.end();
    }
    if (e) {
        e->fwLoaded = true;
        e->enabled = enabled;
    }
    if (prev != enabled) {
        Preferences prefs;
        prefs.begin("downlink", false);
        prefs.putBool(key, enabled);
        prefs.end();
    }
}

bool downlinkGetFastWake(const char* deviceId) {
    if (!validDeviceId(deviceId)) return false;
    FastWakeEntry* tbl = getFwTable();
    if (tbl) {
        for (int i = 0; i < DOWNLINK_MAX_FAST_WAKE; i++) {
            if (tbl[i].used && tbl[i].fwLoaded && strncmp(tbl[i].deviceId, deviceId, 8) == 0) {
                return tbl[i].enabled;
            }
        }
    }
    char key[12];
    makeDeviceKey("fw_", deviceId, key);
    Preferences prefs;
    prefs.begin("downlink", true);
    bool en = prefs.getBool(key, false);
    prefs.end();
    if (tbl) {
        FastWakeEntry* e = findOrAllocFwEntry(tbl, deviceId, nullptr);
        if (e) {
            e->fwLoaded = true;
            e->enabled = en;
        }
    }
    return en;
}

void downlinkSetSirenFastWake(const char* deviceId, bool enabled) {
    downlinkSetFastWake(deviceId, enabled);
}

bool downlinkGetSirenFastWake(const char* deviceId) {
    return downlinkGetFastWake(deviceId);
}

void downlinkSetSmokeFastWake(const char* deviceId, bool enabled) {
    downlinkSetFastWake(deviceId, enabled);
}

bool downlinkGetSmokeFastWake(const char* deviceId) {
    return downlinkGetFastWake(deviceId);
}

void downlinkSetSmokeLanguage(const char* deviceId, uint8_t lang) {
    if (!validDeviceId(deviceId) || lang > DOWNLINK_SMOKE_MAX_LANG) return;
    FastWakeEntry* tbl = getFwTable();
    bool cached = false;
    FastWakeEntry* e = tbl ? findOrAllocFwEntry(tbl, deviceId, &cached) : nullptr;
    char key[12];
    makeDeviceKey("lg_", deviceId, key);

    uint8_t prev = DOWNLINK_SMOKE_DEFAULT_LANG;
    if (cached && e && e->langLoaded) {
        prev = e->smokeLang;
    } else {
        Preferences prefs;
        prefs.begin("downlink", true);
        int8_t raw = prefs.getChar(key, (int8_t)DOWNLINK_SMOKE_DEFAULT_LANG);
        prefs.end();
        prev = (raw >= 0 && raw <= DOWNLINK_SMOKE_MAX_LANG)
                   ? (uint8_t)raw
                   : (uint8_t)DOWNLINK_SMOKE_DEFAULT_LANG;
    }
    if (e) {
        e->langLoaded = true;
        e->smokeLang = lang;
    }
    if (prev != lang) {
        Preferences prefs;
        prefs.begin("downlink", false);
        prefs.putChar(key, (int8_t)lang);
        prefs.end();
    }
}

uint8_t downlinkGetSmokeLanguage(const char* deviceId) {
    if (!validDeviceId(deviceId)) return DOWNLINK_SMOKE_DEFAULT_LANG;
    FastWakeEntry* tbl = getFwTable();
    if (tbl) {
        for (int i = 0; i < DOWNLINK_MAX_FAST_WAKE; i++) {
            if (tbl[i].used && tbl[i].langLoaded && strncmp(tbl[i].deviceId, deviceId, 8) == 0) {
                return tbl[i].smokeLang;
            }
        }
    }
    char key[12];
    makeDeviceKey("lg_", deviceId, key);
    Preferences prefs;
    prefs.begin("downlink", true);
    int8_t raw = prefs.getChar(key, (int8_t)DOWNLINK_SMOKE_DEFAULT_LANG);
    prefs.end();
    uint8_t lang = (raw >= 0 && raw <= DOWNLINK_SMOKE_MAX_LANG)
                       ? (uint8_t)raw
                       : (uint8_t)DOWNLINK_SMOKE_DEFAULT_LANG;
    if (tbl) {
        FastWakeEntry* e = findOrAllocFwEntry(tbl, deviceId, nullptr);
        if (e) {
            e->langLoaded = true;
            e->smokeLang = lang;
        }
    }
    return lang;
}

bool downlinkArmed() {
    return s_armed;
}

void downlinkSetArmed(bool armed) {
    if (armed == s_armed) return;
    s_armed = armed;
    Preferences prefs;
    prefs.begin("downlink", false);
    prefs.putBool("armed", armed);
    prefs.end();
}

static PendingCommand* findPending(const char* deviceId) {
    if (!deviceId) return nullptr;
    PendingCommand* tbl = getPendingTable();
    if (!tbl) return nullptr;
    for (int i = 0; i < DOWNLINK_MAX_DEVICES; i++) {
        if ((tbl[i].cmd || tbl[i].resendMap) && strncmp(tbl[i].deviceId, deviceId, 8) == 0)
            return &tbl[i];
    }
    return nullptr;
}

static PendingCommand* allocOrFindPending(const char* deviceId, bool* wasNew) {
    PendingCommand* tbl = getPendingTable();
    if (!tbl) return nullptr;
    PendingCommand* p = findPending(deviceId);
    if (p) {
        if (wasNew) *wasNew = false;
        return p;
    }
    for (int i = 0; i < DOWNLINK_MAX_DEVICES; i++) {
        if (!tbl[i].cmd && !tbl[i].resendMap) {
            memset(&tbl[i], 0, sizeof(tbl[i]));
            strncpy(tbl[i].deviceId, deviceId, 8);
            tbl[i].deviceId[8] = '\0';
            if (wasNew) *wasNew = true;
            return &tbl[i];
        }
    }
    return nullptr;
}

bool downlinkRequestPicture(const char* deviceId, uint8_t cmd) {
    if (!deviceId || deviceId[0] == '\0' || ((cmd < 0xD1 || cmd > 0xD6) && cmd != 0xE8)) return false;   // 0xE8: HOLD (service)
    expirePending();
    PendingCommand* p = allocOrFindPending(deviceId, nullptr);
    if (!p) return false;
    p->cmd = cmd;
    p->sent = false;
    p->queuedAt = millis();
    return true;
}

bool downlinkRequestSiren(const char* deviceId, bool on, uint8_t durationSec, uint8_t tone) {
    if (!deviceId || deviceId[0] == '\0') return false;
    expirePending();
    PendingCommand* p = allocOrFindPending(deviceId, nullptr);
    if (!p) return false;
    p->cmd = on ? DOWNLINK_CMD_SIREN_ON : DOWNLINK_CMD_SIREN_OFF;
    p->resendMap = 0;
    if (on) {
        uint8_t t = (tone <= DOWNLINK_SIREN_MAX_TONE) ? tone : 0;
        uint16_t dur = durationSec;
        if (t == 0 && dur == 0) dur = 60;
        if (dur > DOWNLINK_SIREN_MAX_SEC) dur = DOWNLINK_SIREN_MAX_SEC;
        p->resendFirst = (uint16_t)(((uint16_t)t << 8) | (dur & 0xFFU));
    } else {
        p->resendFirst = 0;
    }
    p->sent = false;
    p->queuedAt = millis();
    return true;
}

bool downlinkRequestSmokePlay(const char* deviceId, uint8_t soundId, uint8_t repeats, uint8_t intervalSec, uint8_t lang) {
    if (!deviceId || deviceId[0] == '\0') return false;
    if (soundId < 1 || soundId > DOWNLINK_SMOKE_MAX_SOUND) return false;
    if (lang > DOWNLINK_SMOKE_MAX_LANG && lang != DOWNLINK_SMOKE_LANG_CONFIGURED) return false;
    if (repeats < 1) repeats = 1;
    else if (repeats > DOWNLINK_SMOKE_MAX_REPEATS) repeats = DOWNLINK_SMOKE_MAX_REPEATS;
    if (intervalSec < 1) intervalSec = 1;
    else if (intervalSec > DOWNLINK_SMOKE_MAX_INTERVAL) intervalSec = DOWNLINK_SMOKE_MAX_INTERVAL;
    uint8_t resolvedLang = (lang == DOWNLINK_SMOKE_LANG_CONFIGURED) ? downlinkGetSmokeLanguage(deviceId) : lang;
    expirePending();
    PendingCommand* p = allocOrFindPending(deviceId, nullptr);
    if (!p) return false;
    p->cmd = DOWNLINK_CMD_SMOKE_PLAY;
    p->resendMap = 0;
    p->resendFirst = 0;
    p->smokeSound = soundId;
    p->smokeRepeats = repeats;
    p->smokeInterval = intervalSec;
    p->smokeLang = resolvedLang;
    p->sent = false;
    p->queuedAt = millis();
    return true;
}

bool downlinkRequestSmokeStop(const char* deviceId) {
    if (!deviceId || deviceId[0] == '\0') return false;
    expirePending();
    PendingCommand* p = allocOrFindPending(deviceId, nullptr);
    if (!p) return false;
    p->cmd = DOWNLINK_CMD_SMOKE_STOP;
    p->resendMap = 0;
    p->resendFirst = 0;
    p->smokeSound = 0;
    p->smokeRepeats = 0;
    p->smokeInterval = 0;
    p->smokeLang = 0;
    p->sent = false;
    p->queuedAt = millis();
    return true;
}

bool downlinkHasPendingSmokePlay(const char* deviceId) {
    if (!deviceId || deviceId[0] == '\0') return false;
    expirePending();
    PendingCommand* p = findPending(deviceId);
    return p && p->cmd == DOWNLINK_CMD_SMOKE_PLAY;
}

bool downlinkRequestResend(const char* deviceId, uint16_t first, uint32_t map) {
    if (!deviceId || deviceId[0] == '\0' || map == 0) return false;
    expirePending();
    PendingCommand* p = allocOrFindPending(deviceId, nullptr);
    if (!p) return false;
    p->resendFirst = first;
    p->resendMap = map;
    p->queuedAt = millis();
    return true;
}

void downlinkCancelResend(const char* deviceId) {
    if (!deviceId) return;
    PendingCommand* p = findPending(deviceId);
    if (p) p->resendMap = 0;        // the slot is free again when no command is queued
}

bool downlinkResendPending(const char* deviceId) {
    if (!deviceId) return false;
    expirePending();
    PendingCommand* p = findPending(deviceId);
    return p && p->resendMap;
}

uint8_t downlinkCommandForPoll(const char* deviceId, uint8_t cameraState, uint16_t* first, uint32_t* map,
                               uint8_t* outSmokeSound, uint8_t* outSmokeRepeats,
                               uint8_t* outSmokeInterval, uint8_t* outSmokeLang) {
    if (first) *first = 0;
    if (map) *map = 0;
    if (outSmokeSound) *outSmokeSound = 0;
    if (outSmokeRepeats) *outSmokeRepeats = 0;
    if (outSmokeInterval) *outSmokeInterval = 0;
    if (outSmokeLang) *outSmokeLang = DOWNLINK_SMOKE_LANG_CONFIGURED;
    if (!deviceId) return 0;
    expirePending();
    PendingCommand* p = findPending(deviceId);
    if (!p) return 0;
    // The camera's ACK bit only says "the last answer I received carried a command", not which
    // one. So a command goes out the first time only in the answer to a poll WITHOUT the ACK bit
    // (the camera's last received answer had none); every ACK after that can only be for this
    // command. Otherwise an ACK left over from an older command, whose answer to it was lost,
    // would clear a newer command that never arrived. While the camera still reports an old ACK
    // it gets an answer without a command (it clears the bit when it receives one): at most one
    // more poll.
    if (p->cmd && p->sent && (cameraState & DOWNLINK_STATE_ACK))
        p->cmd = 0;             // delivered with an earlier answer
    // A pending resend request goes before ANY command, also one already sent. The camera takes
    // an answer without a resend request as the acknowledgement of the open picture, so a command
    // first would end that picture with holes (and break the delta base). This is ACK-safe: the
    // ACK check above ran first, the camera sets the ACK bit only for 0xD1..0xD6/0xE8 and a
    // 0xF0 answer clears it, and a sent command without ACK in the poll was not received. A
    // command cannot starve: the rounds are bounded by RS_MAX_ROUNDS / RS_TOTAL_MS in
    // image_receiver.cpp, which also cancels a request it gives up (downlinkCancelResend).
    if (p->resendMap) {
        if (first) *first = p->resendFirst;
        if (map) *map = p->resendMap;
        p->resendMap = 0;       // once: the gateway asks again for what is still missing
        return DOWNLINK_CMD_RESEND;
    }
    if (p->cmd && !(cameraState & DOWNLINK_STATE_ACK)) {
        p->sent = true;
        if (p->cmd == DOWNLINK_CMD_SIREN_ON && first) *first = p->resendFirst;
        if (p->cmd == DOWNLINK_CMD_SMOKE_PLAY) {
            if (outSmokeSound) *outSmokeSound = p->smokeSound;
            if (outSmokeRepeats) *outSmokeRepeats = p->smokeRepeats;
            if (outSmokeInterval) *outSmokeInterval = p->smokeInterval;
            if (outSmokeLang) *outSmokeLang = p->smokeLang;
        }
        return p->cmd;
    }
    return 0;
}

void downlinkBuildPlain(uint32_t pollCounter, bool armed, uint8_t cmd, uint16_t first, uint32_t map,
                        uint8_t out[16], uint8_t flags, uint8_t channel, uint8_t sirenFlags,
                        uint8_t smokeInterval, uint8_t smokeLang) {
    memset(out, 0, 16);
    out[0] = 'D';
    out[1] = 'L';
    out[2] = (uint8_t)(pollCounter >> 24);
    out[3] = (uint8_t)(pollCounter >> 16);
    out[4] = (uint8_t)(pollCounter >> 8);
    out[5] = (uint8_t)pollCounter;
    out[6] = armed ? 1 : 0;
    out[7] = cmd;
    if (cmd == DOWNLINK_CMD_RESEND) {
        out[8] = (uint8_t)(first >> 8);
        out[9] = (uint8_t)first;
        for (int i = 0; i < 4; i++) out[10 + i] = (uint8_t)(map >> (8 * i));
    } else if (cmd == DOWNLINK_CMD_SIREN_ON) {
        out[8] = (first > DOWNLINK_SIREN_MAX_SEC) ? (uint8_t)DOWNLINK_SIREN_MAX_SEC : (uint8_t)first;
        out[9] = (channel <= DOWNLINK_SIREN_MAX_TONE) ? channel : 0;
        out[10] = sirenFlags;
    } else if (cmd == DOWNLINK_CMD_SMOKE_PLAY) {
        out[8] = flags;
        out[9] = channel;
        out[10] = sirenFlags;
        out[11] = smokeInterval;
        out[12] = (smokeLang <= DOWNLINK_SMOKE_MAX_LANG) ? (uint8_t)(DL_SMOKE_LANG_VALID | smokeLang) : 0u;
    } else {
        out[8] = flags;
        out[9] = (flags & DL_FLAG_PCH) ? channel : 0;
        out[10] = sirenFlags;
    }
    out[14] = 'V';
    out[15] = 'S';
}
