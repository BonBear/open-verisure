#include "cloud_client.h"

#include <Arduino.h>
#include <Preferences.h>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <cstdio>

#ifdef ENABLE_CLOUD_WSS
#include <fcntl.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_tls.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <mbedtls/sha256.h>

#include "downlink.h"
#include "duty_cycle.h"
#include "e2e_crypto.h"
#include "ha_discovery.h"
#include "radio_task.h"
#include "sensor_registry.h"
#endif

namespace {

constexpr const char* NVS_NS_CLOUD = "cloud";
constexpr uint32_t CLOUD_PING_INTERVAL_MS = 45000U;
constexpr uint32_t CLOUD_PONG_TIMEOUT_MS = 15000U;
constexpr uint32_t CLOUD_BACKOFF_MIN_MS = 2000U;
constexpr uint32_t CLOUD_BACKOFF_MAX_MS = 60000U;

#ifdef ENABLE_CLOUD_WSS
constexpr size_t CLOUD_TX_JSON_CAP = 8600;
constexpr size_t CLOUD_CMD_B64_CAP = 4096;
constexpr size_t CLOUD_PLAIN_CAP = 6144;
constexpr size_t CLOUD_IMG_JSON_CAP = 98304;
constexpr size_t CLOUD_IMG_CIPHER_CAP = 65536 + E2E_OVERHEAD;
constexpr size_t CLOUD_IMG_B64_CAP = 90000;
constexpr size_t CLOUD_WS_RX_CAP = 8192;
constexpr size_t CLOUD_WS_TX_CAP = 100000;
constexpr size_t CLOUD_TX_QUEUE_CAP = 12;
constexpr size_t CLOUD_RX_QUEUE_CAP = 4;

struct CloudTxMsg {
    uint16_t len;
    char json[CLOUD_TX_JSON_CAP];
};

struct CloudRxCmd {
    char reqId[CLOUD_MAX_REQ_ID_LEN + 1];
    uint8_t slot;
    uint16_t payloadB64Len;
    char payloadB64[CLOUD_CMD_B64_CAP + 1];
};
#endif

struct CloudState {
    bool initialized;
    CloudConfig cfg;
#ifdef ENABLE_CLOUD_WSS
    SemaphoreHandle_t lock;
    TaskHandle_t taskHandle;
    bool configChanged;
    bool connected;
    char lastError[64];
    uint32_t txCount;
    uint32_t rxCount;
    uint32_t reconnectCount;
    uint32_t lastConnectUptimeSec;

    // Pre-allocated PSRAM ring queues (guarded by lock).
    CloudTxMsg txRing[CLOUD_TX_QUEUE_CAP];
    uint8_t txHead;
    uint8_t txTail;
    uint8_t txQCount;

    CloudRxCmd rxRing[CLOUD_RX_QUEUE_CAP];
    uint8_t rxHead;
    uint8_t rxTail;
    uint8_t rxQCount;

    // Dedicated PSRAM slot for image_upload (loop() writes under lock; cloudTask sends & clears).
    bool imagePending;
    char imageUploadJson[CLOUD_IMG_JSON_CAP];

    // Pre-allocated scratch buffers owned strictly by loop() (single-threaded owner).
    CloudRxCmd loopRxCmd;
    char loopWsJson[CLOUD_TX_JSON_CAP];
    uint8_t loopPlain[CLOUD_PLAIN_CAP];
    uint8_t loopCipher[CLOUD_PLAIN_CAP + E2E_OVERHEAD];
    char loopB64[8400];
    uint8_t loopImgCipher[CLOUD_IMG_CIPHER_CAP];
    char loopImgB64[CLOUD_IMG_B64_CAP];

    // Pre-allocated scratch buffers owned strictly by cloudTask.
    CloudTxMsg taskTxMsg;
    CloudRxCmd taskRxCmd;
    uint8_t wsRxBuf[CLOUD_WS_RX_CAP];
    uint8_t wsTxFrame[CLOUD_WS_TX_CAP];
    char httpBuf[1024];
#endif
};

// Keep .dram0.bss footprint to a single 4-byte pointer.
static CloudState* s_cloud = nullptr;

void wipeBuf(void* p, size_t len) {
    if (!p || len == 0) return;
    volatile uint8_t* vp = static_cast<volatile uint8_t*>(p);
    while (len--) {
        *vp++ = 0;
    }
}

void copyBounded(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    while (i + 1 < cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

void nvsLoadConfig(CloudConfig* cfg) {
    memset(cfg, 0, sizeof(*cfg));
    Preferences prefs;
    if (!prefs.begin(NVS_NS_CLOUD, true)) return;
    size_t uLen = prefs.getBytesLength("url");
    if (uLen > 0 && uLen <= sizeof(cfg->url)) {
        prefs.getBytes("url", cfg->url, sizeof(cfg->url));
        cfg->url[sizeof(cfg->url) - 1] = '\0';
    }
    size_t pLen = prefs.getBytesLength("prov");
    if (pLen > 0 && pLen <= sizeof(cfg->provSecret)) {
        prefs.getBytes("prov", cfg->provSecret, sizeof(cfg->provSecret));
        cfg->provSecret[sizeof(cfg->provSecret) - 1] = '\0';
    }
    cfg->enabled = prefs.getBool("en", false);
    prefs.end();
}

void nvsSaveConfig(const CloudConfig& cfg) {
    Preferences prefs;
    if (!prefs.begin(NVS_NS_CLOUD, false)) return;
    prefs.putBytes("url", cfg.url, strlen(cfg.url) + 1);
    prefs.putBytes("prov", cfg.provSecret, strlen(cfg.provSecret) + 1);
    prefs.putBool("en", cfg.enabled);
    prefs.end();
}

bool validateCloudConfig(const CloudConfig& cfg) {
    for (size_t i = 0; cfg.provSecret[i] != '\0'; ++i) {
        const unsigned char c = static_cast<unsigned char>(cfg.provSecret[i]);
        if (c <= 0x1FU || c >= 0x7FU) {
            return false;
        }
    }
    if (cfg.url[0] == '\0') {
        return !cfg.enabled;
    }
    char dummyHost[CLOUD_MAX_HOST_LEN];
    char dummyPath[CLOUD_MAX_PATH_LEN];
    uint16_t dummyPort = 0;
    char dummyGwId[33];
    memset(dummyGwId, '0', 32);
    dummyGwId[32] = '\0';
    return cloudParseUrl(cfg.url, dummyGwId, dummyHost, sizeof(dummyHost), &dummyPort, dummyPath, sizeof(dummyPath));
}

#ifdef ENABLE_CLOUD_WSS

void setLastError(const char* msg) {
    if (!s_cloud || !s_cloud->lock) return;
    if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        copyBounded(s_cloud->lastError, sizeof(s_cloud->lastError), msg);
        xSemaphoreGive(s_cloud->lock);
    }
}

bool queueTxJson(const char* json, size_t len) {
    if (!s_cloud || !s_cloud->lock || !json || len == 0 || len >= CLOUD_TX_JSON_CAP) {
        return false;
    }
    if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        return false;
    }
    bool queued = false;
    if (s_cloud->txQCount < CLOUD_TX_QUEUE_CAP) {
        CloudTxMsg& slot = s_cloud->txRing[s_cloud->txTail];
        slot.len = (uint16_t)len;
        memcpy(slot.json, json, len);
        slot.json[len] = '\0';
        s_cloud->txTail = (uint8_t)((s_cloud->txTail + 1U) % CLOUD_TX_QUEUE_CAP);
        ++s_cloud->txQCount;
        queued = true;
    }
    xSemaphoreGive(s_cloud->lock);
    return queued;
}

bool sendPushWithOptionalImage(const AlarmStatus& st,
                               const char* detail,
                               bool isAlarmUrgency,
                               const char* imageId) {
    if (!s_cloud || !s_cloud->cfg.enabled || s_cloud->cfg.url[0] == '\0') return false;

    const char* zoneStr = "";
    AlarmZoneConfig zc = {};
    if (st.triggerDeviceId[0] != '\0' && alarmEngineFindZone(st.triggerDeviceId, &zc)) {
        zoneStr = zc.name[0] ? zc.name : zc.deviceId;
    } else if (st.triggerDeviceId[0] != '\0') {
        zoneStr = st.triggerDeviceId;
    }

    char* plain = reinterpret_cast<char*>(s_cloud->loopPlain);
    if (!cloudBuildE2ePushPlainJson(alarmStateName(st.state),
                                    alarmTriggerName(st.triggerKind),
                                    zoneStr,
                                    detail ? detail : "",
                                    plain,
                                    CLOUD_PLAIN_CAP)) {
        return false;
    }
    size_t cipherLen = 0;
    if (!e2eEncryptFromGateway(s_cloud->loopPlain, strlen(plain),
                               s_cloud->loopCipher, sizeof(s_cloud->loopCipher), &cipherLen)) {
        return false;
    }
    if (!cloudBase64Encode(s_cloud->loopCipher, cipherLen, s_cloud->loopB64, sizeof(s_cloud->loopB64))) {
        return false;
    }

    if (!cloudBuildPushJson(isAlarmUrgency ? "alarm" : "info", s_cloud->loopB64, imageId,
                            s_cloud->loopWsJson, sizeof(s_cloud->loopWsJson))) {
        return false;
    }
    return queueTxJson(s_cloud->loopWsJson, strlen(s_cloud->loopWsJson));
}

// Append helpers for building status snapshot without Arduino String.
struct JsonBuf {
    char* dst;
    size_t cap;
    size_t pos;
    bool overflow;
};

void jbRaw(JsonBuf* jb, const char* s) {
    if (jb->overflow || !s) return;
    size_t len = strlen(s);
    if (jb->pos + len >= jb->cap) {
        jb->overflow = true;
        return;
    }
    memcpy(jb->dst + jb->pos, s, len);
    jb->pos += len;
    jb->dst[jb->pos] = '\0';
}

void jbFmt(JsonBuf* jb, const char* fmt, ...) {
    if (jb->overflow) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(jb->dst + jb->pos, jb->cap - jb->pos, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= jb->cap - jb->pos) {
        jb->overflow = true;
        return;
    }
    jb->pos += (size_t)n;
}

void jbQuoted(JsonBuf* jb, const char* s) {
    if (jb->overflow) return;
    if (jb->pos + 2 >= jb->cap) {
        jb->overflow = true;
        return;
    }
    jb->dst[jb->pos++] = '"';
    if (s && s[0] != '\0') {
        size_t rem = jb->cap - jb->pos;
        size_t written = cloudJsonEscapeStr(s, jb->dst + jb->pos, rem);
        // Estimate exact full escaped size to detect truncation.
        size_t needed = 0;
        for (size_t i = 0; s[i] != '\0'; ++i) {
            unsigned char ch = (unsigned char)s[i];
            if (ch == '"' || ch == '\\' || ch == '\n' || ch == '\r' || ch == '\t' || ch == '\b' || ch == '\f') {
                needed += 2;
            } else if (ch < 0x20U) {
                needed += 6;
            } else {
                ++needed;
            }
        }
        if (written != needed) {
            jb->overflow = true;
            return;
        }
        jb->pos += written;
    }
    if (jb->pos + 1 >= jb->cap) {
        jb->overflow = true;
        return;
    }
    jb->dst[jb->pos++] = '"';
    jb->dst[jb->pos] = '\0';
}

const char* sensorTypeStr(const char* devId, bool isSmoke, bool isSvk) {
    if (haIsMotionCameraSensor(devId)) return "camera";
    if (haIsSirenSensor(devId)) return isSvk ? "svk" : "siren";
    if (isSmoke) return "smoke";
    return "contact";
}

bool buildStatusSnapshotJson(uint32_t nowMs, uint8_t selfSlot, char* out, size_t outCap) {
    AlarmStatus ast = {};
    alarmEngineGetStatus(nowMs, &ast);
    const AlarmConfig acfg = alarmEngineGetConfig();

    JsonBuf jb = {out, outCap, 0, false};
    jbFmt(&jb, "{\"ok\":true,\"self_slot\":%u,\"self_role\":\"%s\",\"status\":{\"state\":",
          (unsigned)selfSlot, e2eIsClientAdmin(selfSlot) ? "admin" : "member");
    jbQuoted(&jb, alarmStateName(ast.state));
    jbRaw(&jb, ",\"target_state\":");
    jbQuoted(&jb, alarmStateName(ast.targetState));
    jbRaw(&jb, ",\"mode\":");
    jbQuoted(&jb, alarmModeName(ast.mode));
    jbRaw(&jb, ",\"trigger_kind\":");
    jbQuoted(&jb, alarmTriggerName(ast.triggerKind));
    jbRaw(&jb, ",\"trigger_device\":");
    jbQuoted(&jb, ast.triggerDeviceId);
    jbRaw(&jb, ",\"changed_by\":");
    jbQuoted(&jb, ast.changedBy);
    jbFmt(&jb, ",\"remaining_sec\":%u,\"siren_active\":%s,\"locked_out\":%s,\"lockout_rem_sec\":%u,\"user_count\":%u},",
          (unsigned)ast.remainingSec,
          ast.sirenActive ? "true" : "false",
          ast.lockedOut ? "true" : "false",
          (unsigned)ast.lockoutRemSec,
          (unsigned)ast.userCount);

    jbRaw(&jb, "\"config\":{\"mode\":");
    jbQuoted(&jb, alarmModeName(acfg.mode));
    jbFmt(&jb, ",\"exit_delay\":%u,\"entry_delay\":%u,\"siren_duration\":%u,\"auto_rearm\":%s,\"beep_home\":%s,\"beep_away\":%s},",
          (unsigned)acfg.exitDelaySec,
          (unsigned)acfg.entryDelaySec,
          (unsigned)acfg.sirenDurationSec,
          acfg.autoRearm ? "true" : "false",
          acfg.beepDelayHome ? "true" : "false",
          acfg.beepDelayAway ? "true" : "false");

    jbRaw(&jb, "\"zones\":[");
    bool firstZone = true;
    const uint8_t zCount = alarmEngineGetZoneCount();
    for (uint8_t i = 0; i < zCount && !jb.overflow; ++i) {
        AlarmZoneConfig z = {};
        if (!alarmEngineGetZone(i, &z)) continue;
        if (!firstZone) jbRaw(&jb, ",");
        firstZone = false;
        const SensorRecord* rec = sensorRegistryFind(z.deviceId);
        const char* typ = sensorTypeStr(z.deviceId, rec && rec->lastTelem.isSmoke, rec && rec->lastTelem.isSvk);
        jbRaw(&jb, "{\"id\":");
        jbQuoted(&jb, z.deviceId);
        jbRaw(&jb, ",\"name\":");
        jbQuoted(&jb, z.name);
        jbRaw(&jb, ",\"zone\":");
        jbQuoted(&jb, alarmZoneName(z.zone));
        jbRaw(&jb, ",\"effective_zone\":");
        jbQuoted(&jb, alarmZoneName(z.zone));
        jbRaw(&jb, ",\"configured\":true,\"type\":");
        jbQuoted(&jb, typ);
        jbFmt(&jb, ",\"open\":%s,\"smoke\":%s,\"battery_pct\":%u,\"rssi\":%d}",
              (rec && rec->lastTelem.isOpen) ? "true" : "false",
              (rec && rec->lastTelem.isSmoke) ? "true" : "false",
              rec ? (unsigned)rec->lastTelem.batteryPct : 0U,
              rec ? rec->lastTelem.rssi : 0);
    }
    const int sCount = sensorRegistryGetCount();
    for (int i = 0; i < sCount && !jb.overflow; ++i) {
        const SensorRecord* rec = sensorRegistryGetByIndex(i);
        if (!rec || !rec->active) continue;
        const char* id = rec->lastTelem.deviceId;
        if (alarmEngineFindZone(id, nullptr)) continue;
        if (!firstZone) jbRaw(&jb, ",");
        firstZone = false;
        const AlarmZoneType eff = alarmEngineEffectiveZone(
            id, rec->lastTelem.isSmoke, haIsMotionCameraSensor(id),
            haIsSirenSensor(id), rec->lastTelem.isSvk);
        const char* typ = sensorTypeStr(id, rec->lastTelem.isSmoke, rec->lastTelem.isSvk);
        jbRaw(&jb, "{\"id\":");
        jbQuoted(&jb, id);
        jbRaw(&jb, ",\"name\":\"\",\"zone\":");
        jbQuoted(&jb, alarmZoneName(eff));
        jbRaw(&jb, ",\"effective_zone\":");
        jbQuoted(&jb, alarmZoneName(eff));
        jbRaw(&jb, ",\"configured\":false,\"type\":");
        jbQuoted(&jb, typ);
        jbFmt(&jb, ",\"open\":%s,\"smoke\":%s,\"battery_pct\":%u,\"rssi\":%d}",
              rec->lastTelem.isOpen ? "true" : "false",
              rec->lastTelem.isSmoke ? "true" : "false",
              (unsigned)rec->lastTelem.batteryPct,
              rec->lastTelem.rssi);
    }
    jbRaw(&jb, "],\"events\":[");

    const uint8_t evCount = alarmEngineGetEventCount();
    for (uint8_t i = 0; i < evCount && !jb.overflow; ++i) {
        AlarmEvent ev = {};
        if (!alarmEngineGetEvent(i, &ev)) continue;
        // Stop cleanly before overflowing so JSON remains valid if buffer gets tight.
        size_t savedPos = jb.pos;
        if (i > 0) jbRaw(&jb, ",");
        jbFmt(&jb, "{\"seq\":%lu,\"uptime_sec\":%lu,\"type\":",
              (unsigned long)ev.seq, (unsigned long)ev.uptimeSec);
        jbQuoted(&jb, alarmEventTypeName(ev.type));
        jbRaw(&jb, ",\"device_id\":");
        jbQuoted(&jb, ev.deviceId);
        jbRaw(&jb, ",\"detail\":");
        jbQuoted(&jb, ev.detail);
        jbRaw(&jb, "}");
        if (jb.overflow || jb.pos + 4 >= jb.cap) {
            jb.overflow = false;
            jb.pos = savedPos;
            jb.dst[jb.pos] = '\0';
            break;
        }
    }
    jbRaw(&jb, "]}");
    return !jb.overflow;
}

bool isValidId8(const char* s) {
    if (!s || strlen(s) != 8) return false;
    for (size_t i = 0; i < 8; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) {
            return false;
        }
    }
    return true;
}

void sendCmdReply(const char* reqId, const char* replyPlainJson) {
    if (!s_cloud || !reqId || !replyPlainJson) return;
    size_t plainLen = strlen(replyPlainJson);
    size_t cipherLen = 0;
    if (!e2eEncryptFromGateway(reinterpret_cast<const uint8_t*>(replyPlainJson), plainLen,
                               s_cloud->loopCipher, sizeof(s_cloud->loopCipher), &cipherLen)) {
        return;
    }
    if (!cloudBase64Encode(s_cloud->loopCipher, cipherLen, s_cloud->loopB64, sizeof(s_cloud->loopB64))) {
        return;
    }
    if (!cloudBuildCmdReplyJson(reqId, s_cloud->loopB64, s_cloud->loopWsJson, sizeof(s_cloud->loopWsJson))) {
        return;
    }
    queueTxJson(s_cloud->loopWsJson, strlen(s_cloud->loopWsJson));
}

void sendCmdReplyForClient(const char* reqId, uint8_t slot, const char* replyPlainJson) {
    if (!s_cloud || !reqId || !replyPlainJson) return;
    size_t plainLen = strlen(replyPlainJson);
    size_t cipherLen = 0;
    if (!e2eEncryptForClient(slot, reinterpret_cast<const uint8_t*>(replyPlainJson), plainLen,
                             s_cloud->loopCipher, sizeof(s_cloud->loopCipher), &cipherLen)) {
        return;
    }
    if (!cloudBase64Encode(s_cloud->loopCipher, cipherLen, s_cloud->loopB64, sizeof(s_cloud->loopB64))) {
        wipeBuf(s_cloud->loopCipher, sizeof(s_cloud->loopCipher));
        return;
    }
    if (cloudBuildCmdReplyJson(reqId, s_cloud->loopB64, s_cloud->loopWsJson, sizeof(s_cloud->loopWsJson))) {
        queueTxJson(s_cloud->loopWsJson, strlen(s_cloud->loopWsJson));
    }
    wipeBuf(s_cloud->loopCipher, sizeof(s_cloud->loopCipher));
    wipeBuf(s_cloud->loopB64, sizeof(s_cloud->loopB64));
}

bool normalizeHttpsUrl(char* url, size_t cap) {
    if (!url || cap < 9) return false;
    if ((url[0] == 'w' || url[0] == 'W') &&
        (url[1] == 's' || url[1] == 'S') &&
        (url[2] == 's' || url[2] == 'S') &&
        url[3] == ':' && url[4] == '/' && url[5] == '/') {
        const size_t restLen = strlen(url + 6);
        if (8U + restLen >= cap) return false;
        memmove(url + 8, url + 6, restLen + 1);
        memcpy(url, "https://", 8);
    }
    return true;
}

void handleCloudCommand(const CloudRxCmd& rx) {
    if (!s_cloud) return;
    size_t cipherLen = 0;
    if (!cloudBase64Decode(rx.payloadB64, rx.payloadB64Len,
                           s_cloud->loopCipher, sizeof(s_cloud->loopCipher), &cipherLen)) {
        return;
    }

    const uint32_t nowMs = (uint32_t)millis();
    size_t plainLen = 0;
    uint8_t openedSlot = 0;
    if (!e2eDecryptFromClient(s_cloud->loopCipher, cipherLen,
                              s_cloud->loopPlain, CLOUD_PLAIN_CAP - 1U,
                              &plainLen, &openedSlot, nowMs != 0U ? nowMs : 1U)) {
        return;
    }
    if (openedSlot != rx.slot) {
        return;
    }
    s_cloud->loopPlain[plainLen] = '\0';

    CloudE2eCommand cmd = {};
    if (!cloudParseE2eCommand(reinterpret_cast<const char*>(s_cloud->loopPlain), plainLen, &cmd)) {
        wipeBuf(&cmd, sizeof(cmd));
        sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"invalid_command\"}");
        return;
    }

    char* reply = reinterpret_cast<char*>(s_cloud->loopPlain);
    // Keep cmd_reply plaintext <= 3040 B so ciphertext (+27 B) encodes to <= 4096 B Base64.
    constexpr size_t CLOUD_STATUS_PLAIN_CAP = 3040U;

    if (strcmp(cmd.action, "get_status") == 0) {
        wipeBuf(&cmd, sizeof(cmd));
        if (!buildStatusSnapshotJson(nowMs, openedSlot, reply, CLOUD_STATUS_PLAIN_CAP)) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"snapshot_too_large\"}");
            return;
        }
        sendCmdReply(rx.reqId, reply);
        return;
    }

    if (strcmp(cmd.action, "list_clients") == 0) {
        wipeBuf(&cmd, sizeof(cmd));
        if (!e2eIsClientAdmin(openedSlot)) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"forbidden\"}");
            return;
        }
        JsonBuf jb = {reply, CLOUD_STATUS_PLAIN_CAP, 0, false};
        jbFmt(&jb, "{\"ok\":true,\"self_slot\":%u,\"self_role\":\"admin\",\"clients\":[",
              (unsigned)openedSlot);
        bool first = true;
        for (uint8_t s = 1; s <= E2E_MAX_CLIENTS && !jb.overflow; ++s) {
            char cname[25] = {0};
            if (!e2eGetClientName(s, cname, sizeof(cname))) continue;
            if (!first) jbRaw(&jb, ",");
            first = false;
            jbFmt(&jb, "{\"slot\":%u,\"name\":", (unsigned)s);
            jbQuoted(&jb, cname);
            jbFmt(&jb, ",\"role\":\"%s\"}", e2eIsClientAdmin(s) ? "admin" : "member");
        }
        jbRaw(&jb, "]}");
        if (jb.overflow) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"snapshot_too_large\"}");
            return;
        }
        sendCmdReply(rx.reqId, reply);
        return;
    }

    if (strcmp(cmd.action, "invite_client") == 0) {
        char nameBuf[25];
        char roleBuf[12];
        copyBounded(nameBuf, sizeof(nameBuf), cmd.name);
        copyBounded(roleBuf, sizeof(roleBuf), cmd.role);
        wipeBuf(&cmd, sizeof(cmd));

        if (!e2eIsClientAdmin(openedSlot)) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"forbidden\"}");
            return;
        }
        bool nameOk = (nameBuf[0] != '\0');
        for (size_t i = 0; nameOk && nameBuf[i] != '\0'; ++i) {
            const unsigned char ch = static_cast<unsigned char>(nameBuf[i]);
            if (ch < 0x20U || ch > 0x7EU) nameOk = false;
        }
        if (!nameOk) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"invalid_name\"}");
            return;
        }

        const E2eClientRole role = (strcmp(roleBuf, "admin") == 0) ? E2E_ROLE_ADMIN : E2E_ROLE_MEMBER;
        char cloudUrl[CLOUD_MAX_URL_LEN + 4] = {0};
        if (s_cloud->lock && xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(50)) == pdTRUE) {
            copyBounded(cloudUrl, sizeof(cloudUrl), s_cloud->cfg.url);
            xSemaphoreGive(s_cloud->lock);
        }
        if (cloudUrl[0] == '\0' || !normalizeHttpsUrl(cloudUrl, sizeof(cloudUrl))) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"cloud_not_configured\"}");
            return;
        }

        uint8_t newSlot = 0;
        char tokHex[33] = {0};
        if (!e2eStartPairing(nowMs, nameBuf, &newSlot, tokHex, sizeof(tokHex), role)) {
            wipeBuf(tokHex, sizeof(tokHex));
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"slots_full\"}");
            return;
        }

        char qrBuf[512] = {0};
        if (!e2eBuildPairingPayload(cloudUrl, qrBuf, sizeof(qrBuf))) {
            e2eCancelPairing();
            wipeBuf(tokHex, sizeof(tokHex));
            wipeBuf(qrBuf, sizeof(qrBuf));
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"internal_error\"}");
            return;
        }

        const int rn = snprintf(reply, CLOUD_PLAIN_CAP,
                                "{\"ok\":true,\"slot\":%u,\"role\":\"%s\",\"qr_payload\":%s}",
                                (unsigned)newSlot,
                                (role == E2E_ROLE_ADMIN) ? "admin" : "member",
                                qrBuf);
        wipeBuf(qrBuf, sizeof(qrBuf));
        if (rn < 0 || static_cast<size_t>(rn) >= CLOUD_PLAIN_CAP) {
            e2eCancelPairing();
            wipeBuf(tokHex, sizeof(tokHex));
            wipeBuf(s_cloud->loopPlain, sizeof(s_cloud->loopPlain));
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"internal_error\"}");
            return;
        }

        cloudClientNotifyPairingOpen(newSlot, tokHex);
        wipeBuf(tokHex, sizeof(tokHex));
        sendCmdReply(rx.reqId, reply);
        wipeBuf(s_cloud->loopPlain, sizeof(s_cloud->loopPlain));
        wipeBuf(s_cloud->loopCipher, sizeof(s_cloud->loopCipher));
        wipeBuf(s_cloud->loopB64, sizeof(s_cloud->loopB64));
        return;
    }

    if (strcmp(cmd.action, "revoke_client") == 0) {
        const uint8_t targetSlot = cmd.slot;
        wipeBuf(&cmd, sizeof(cmd));
        if (!e2eIsClientAdmin(openedSlot)) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"forbidden\"}");
            return;
        }
        if (targetSlot < 1U || targetSlot > E2E_MAX_CLIENTS) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"invalid_slot\"}");
            return;
        }
        if (targetSlot == openedSlot) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"cannot_revoke_self\"}");
            return;
        }
        if (!e2eRevokeClient(targetSlot)) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"not_found\"}");
            return;
        }
        cloudClientNotifyRevoke(targetSlot);
        cloudClientBroadcastRekey(openedSlot);

        char gkHex[65] = {0};
        if (!e2eGetGroupKeyHex(gkHex)) {
            sendCmdReplyForClient(rx.reqId, openedSlot, "{\"ok\":false,\"error\":\"internal_error\"}");
            return;
        }
        const int rn = snprintf(reply, CLOUD_PLAIN_CAP,
                                "{\"ok\":true,\"revoked_slot\":%u,\"group_key\":\"%s\"}",
                                (unsigned)targetSlot, gkHex);
        wipeBuf(gkHex, sizeof(gkHex));
        if (rn < 0 || static_cast<size_t>(rn) >= CLOUD_PLAIN_CAP) {
            wipeBuf(s_cloud->loopPlain, sizeof(s_cloud->loopPlain));
            sendCmdReplyForClient(rx.reqId, openedSlot, "{\"ok\":false,\"error\":\"internal_error\"}");
            return;
        }
        sendCmdReplyForClient(rx.reqId, openedSlot, reply);
        wipeBuf(s_cloud->loopPlain, sizeof(s_cloud->loopPlain));
        return;
    }

    if (strcmp(cmd.action, "set_config") == 0) {
        if (!e2eIsClientAdmin(openedSlot)) {
            wipeBuf(&cmd, sizeof(cmd));
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"forbidden\"}");
            return;
        }
        AlarmConfig ac = alarmEngineGetConfig();
        uint64_t val = 0;
        const char* inJson = reinterpret_cast<const char*>(s_cloud->loopPlain);
        if (cloudJsonExtractUint(inJson, plainLen, "exit_delay", &val)) {
            ac.exitDelaySec = (val > ALARM_MAX_DELAY_SEC) ? ALARM_MAX_DELAY_SEC : (uint16_t)val;
        }
        if (cloudJsonExtractUint(inJson, plainLen, "entry_delay", &val)) {
            ac.entryDelaySec = (val > ALARM_MAX_DELAY_SEC) ? ALARM_MAX_DELAY_SEC : (uint16_t)val;
        }
        if (cloudJsonExtractUint(inJson, plainLen, "siren_duration", &val)) {
            if (val < ALARM_MIN_SIREN_SEC) val = ALARM_MIN_SIREN_SEC;
            if (val > ALARM_MAX_SIREN_SEC) val = ALARM_MAX_SIREN_SEC;
            ac.sirenDurationSec = (uint8_t)val;
        }
        wipeBuf(&cmd, sizeof(cmd));
        if (!alarmEngineSetConfig(ac)) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"save_failed\"}");
            return;
        }
        const AlarmConfig saved = alarmEngineGetConfig();
        snprintf(reply, CLOUD_PLAIN_CAP,
                 "{\"ok\":true,\"exit_delay\":%u,\"entry_delay\":%u,\"siren_duration\":%u}",
                 (unsigned)saved.exitDelaySec,
                 (unsigned)saved.entryDelaySec,
                 (unsigned)saved.sirenDurationSec);
        sendCmdReply(rx.reqId, reply);
        return;
    }

    AlarmCommand aCmd = ACMD_DISARM;
    bool isAlarmCmd = true;
    if (strcmp(cmd.action, "arm_home") == 0) {
        aCmd = ACMD_ARM_HOME;
    } else if (strcmp(cmd.action, "arm_away") == 0) {
        aCmd = ACMD_ARM_AWAY;
    } else if (strcmp(cmd.action, "disarm") == 0) {
        aCmd = ACMD_DISARM;
    } else if (strcmp(cmd.action, "silence_siren") == 0 || strcmp(cmd.action, "silence") == 0) {
        aCmd = ACMD_SILENCE_SIREN;
    } else {
        isAlarmCmd = false;
    }

    if (isAlarmCmd) {
        AlarmActions act = {};
        const AlarmCmdResult res = alarmEngineCommand(aCmd, cmd.pin, "cloud", nowMs, &act, true);
        wipeBuf(&cmd, sizeof(cmd));
        if (res == ACMD_OK) {
            alarmApplyActions(act);
            AlarmStatus st = {};
            alarmEngineGetStatus(nowMs, &st);
            snprintf(reply, CLOUD_PLAIN_CAP, "{\"ok\":true,\"state\":\"%s\"}", alarmStateName(st.state));
        } else if (res == ACMD_INVALID_PIN) {
            copyBounded(reply, CLOUD_PLAIN_CAP, "{\"ok\":false,\"error\":\"invalid_pin\"}");
        } else if (res == ACMD_LOCKED_OUT) {
            AlarmStatus st = {};
            alarmEngineGetStatus(nowMs, &st);
            snprintf(reply, CLOUD_PLAIN_CAP, "{\"ok\":false,\"error\":\"locked\",\"lockout_rem_sec\":%u}",
                     (unsigned)st.lockoutRemSec);
        } else if (res == ACMD_EXTERNAL_MODE) {
            copyBounded(reply, CLOUD_PLAIN_CAP, "{\"ok\":false,\"error\":\"external_mode\"}");
        } else {
            copyBounded(reply, CLOUD_PLAIN_CAP, "{\"ok\":false,\"error\":\"invalid_state\"}");
        }
        sendCmdReply(rx.reqId, reply);
        return;
    }

    if (strcmp(cmd.action, "take_picture") == 0) {
        char devId[12];
        copyBounded(devId, sizeof(devId), cmd.deviceId);
        wipeBuf(&cmd, sizeof(cmd));
        if (!isValidId8(devId) || !haIsMotionCameraSensor(devId)) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"invalid_device_id\"}");
            return;
        }
        if (downlinkRequestPicture(devId, 0xD2)) {
            sendCmdReply(rx.reqId, "{\"ok\":true}");
        } else {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"queue_full\"}");
        }
        return;
    }

    if (strcmp(cmd.action, "siren_test") == 0) {
        char devId[12];
        copyBounded(devId, sizeof(devId), cmd.deviceId);
        wipeBuf(&cmd, sizeof(cmd));
        if (!isValidId8(devId) || !haIsSirenSensor(devId)) {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"invalid_device_id\"}");
            return;
        }
        const bool ok = downlinkRequestSiren(devId, true, 3, 4);
        if (ok && downlinkGetSirenFastWake(devId) && dutyCycleAllowGwWake(nowMs)) {
            radioRequestWake(devId);
        }
        if (ok) {
            sendCmdReply(rx.reqId, "{\"ok\":true}");
        } else {
            sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"queue_full\"}");
        }
        return;
    }

    wipeBuf(&cmd, sizeof(cmd));
    sendCmdReply(rx.reqId, "{\"ok\":false,\"error\":\"unknown_action\"}");
}

bool isTlsWouldBlock(int r) {
    return r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE;
}

bool tlsWriteAll(esp_tls_t* tls, const uint8_t* data, size_t len, uint32_t timeoutMs) {
    size_t sent = 0;
    const uint32_t startMs = (uint32_t)millis();
    while (sent < len) {
        int r = esp_tls_conn_write(tls, data + sent, len - sent);
        if (r > 0) {
            sent += (size_t)r;
            continue;
        }
        if (r == 0) {
            return false;
        }
        if (!isTlsWouldBlock(r)) {
            return false;
        }
        if ((uint32_t)millis() - startMs >= timeoutMs) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return true;
}

bool sendWsFrame(esp_tls_t* tls, uint8_t opcode, const uint8_t* payload, size_t payloadLen) {
    if (!s_cloud) return false;
    uint8_t mask[4];
    esp_fill_random(mask, sizeof(mask));
    size_t frameLen = 0;
    if (!cloudWsEncodeFrame(opcode, payload, payloadLen, mask,
                            s_cloud->wsTxFrame, sizeof(s_cloud->wsTxFrame), &frameLen)) {
        return false;
    }
    return tlsWriteAll(tls, s_cloud->wsTxFrame, frameLen, 5000U);
}

bool eqIgnoreCaseAsciiN(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        char ca = (a[i] >= 'A' && a[i] <= 'Z') ? (char)(a[i] + 32) : a[i];
        char cb = (b[i] >= 'A' && b[i] <= 'Z') ? (char)(b[i] + 32) : b[i];
        if (ca != cb) return false;
    }
    return true;
}

bool findHeaderValueCI(const char* headers, const char* headerName, char* outVal, size_t outCap) {
    const size_t nameLen = strlen(headerName);
    const char* p = headers;
    while (p && *p) {
        const char* eol = strstr(p, "\r\n");
        size_t lineLen = eol ? (size_t)(eol - p) : strlen(p);
        if (lineLen > nameLen + 1 && eqIgnoreCaseAsciiN(p, headerName, nameLen) && p[nameLen] == ':') {
            const char* v = p + nameLen + 1;
            const char* lineEnd = p + lineLen;
            while (v < lineEnd && (*v == ' ' || *v == '\t')) ++v;
            while (lineEnd > v && (lineEnd[-1] == ' ' || lineEnd[-1] == '\t')) --lineEnd;
            size_t vlen = (size_t)(lineEnd - v);
            if (vlen >= outCap) return false;
            memcpy(outVal, v, vlen);
            outVal[vlen] = '\0';
            return true;
        }
        if (!eol) break;
        p = eol + 2;
    }
    return false;
}

bool performWsHandshake(esp_tls_t* tls,
                        const char* host,
                        uint16_t port,
                        const char* wsPath,
                        const char* provSecret,
                        size_t* outTrailingLen) {
    *outTrailingLen = 0;

    uint8_t keyRaw[16];
    esp_fill_random(keyRaw, sizeof(keyRaw));
    char wsKeyB64[32] = {0};
    if (!cloudBase64Encode(keyRaw, sizeof(keyRaw), wsKeyB64, sizeof(wsKeyB64))) {
        return false;
    }
    char expectedAccept[36] = {0};
    if (!cloudComputeWsAccept(wsKeyB64, expectedAccept, sizeof(expectedAccept))) {
        return false;
    }

    char gwSecretHex[65] = {0};
    if (!e2eGetGatewaySecretHex(gwSecretHex)) {
        return false;
    }

    char hostHdr[CLOUD_MAX_HOST_LEN + 8];
    if (port == 443) {
        copyBounded(hostHdr, sizeof(hostHdr), host);
    } else {
        snprintf(hostHdr, sizeof(hostHdr), "%s:%u", host, (unsigned)port);
    }

    char* req = s_cloud->httpBuf;
    int reqLen = 0;
    if (provSecret && provSecret[0] != '\0') {
        reqLen = snprintf(req, sizeof(s_cloud->httpBuf),
                          "GET %s HTTP/1.1\r\n"
                          "Host: %s\r\n"
                          "Upgrade: websocket\r\n"
                          "Connection: Upgrade\r\n"
                          "Sec-WebSocket-Key: %s\r\n"
                          "Sec-WebSocket-Version: 13\r\n"
                          "Authorization: Bearer %s\r\n"
                          "X-Provision-Secret: %s\r\n"
                          "\r\n",
                          wsPath, hostHdr, wsKeyB64, gwSecretHex, provSecret);
    } else {
        reqLen = snprintf(req, sizeof(s_cloud->httpBuf),
                          "GET %s HTTP/1.1\r\n"
                          "Host: %s\r\n"
                          "Upgrade: websocket\r\n"
                          "Connection: Upgrade\r\n"
                          "Sec-WebSocket-Key: %s\r\n"
                          "Sec-WebSocket-Version: 13\r\n"
                          "Authorization: Bearer %s\r\n"
                          "\r\n",
                          wsPath, hostHdr, wsKeyB64, gwSecretHex);
    }
    wipeBuf(gwSecretHex, sizeof(gwSecretHex));

    if (reqLen <= 0 || (size_t)reqLen >= sizeof(s_cloud->httpBuf)) {
        wipeBuf(req, sizeof(s_cloud->httpBuf));
        setLastError("upgrade req overflow");
        return false;
    }
    const bool sent = tlsWriteAll(tls, reinterpret_cast<const uint8_t*>(req), (size_t)reqLen, 5000U);
    wipeBuf(req, sizeof(s_cloud->httpBuf));
    if (!sent) {
        setLastError("upgrade write failed");
        return false;
    }

    size_t total = 0;
    char* hdrEnd = nullptr;
    const uint32_t startMs = (uint32_t)millis();
    while (total < sizeof(s_cloud->httpBuf) - 1U) {
        int r = esp_tls_conn_read(tls, s_cloud->httpBuf + total, sizeof(s_cloud->httpBuf) - 1U - total);
        if (r > 0) {
            total += (size_t)r;
            s_cloud->httpBuf[total] = '\0';
            hdrEnd = strstr(s_cloud->httpBuf, "\r\n\r\n");
            if (hdrEnd) break;
            continue;
        }
        if (r == 0 || !isTlsWouldBlock(r) || (uint32_t)millis() - startMs > 8000U) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    if (!hdrEnd) {
        setLastError("http 101 timeout");
        return false;
    }

    size_t hdrBytes = (size_t)(hdrEnd - s_cloud->httpBuf) + 4U;
    size_t trailing = total - hdrBytes;
    if (trailing > sizeof(s_cloud->wsRxBuf)) {
        setLastError("trailing overflow");
        return false;
    }
    if (trailing > 0) {
        memcpy(s_cloud->wsRxBuf, s_cloud->httpBuf + hdrBytes, trailing);
    }
    *hdrEnd = '\0';

    if (strncmp(s_cloud->httpBuf, "HTTP/1.1 101", 12) != 0 ||
        (s_cloud->httpBuf[12] != ' ' && s_cloud->httpBuf[12] != '\r')) {
        setLastError("http status != 101");
        return false;
    }

    char gotAccept[48] = {0};
    if (!findHeaderValueCI(s_cloud->httpBuf, "sec-websocket-accept", gotAccept, sizeof(gotAccept))) {
        setLastError("missing ws accept");
        return false;
    }
    const size_t expLen = strlen(expectedAccept);
    if (strlen(gotAccept) != expLen || !cloudConstantTimeEqual(gotAccept, expectedAccept, expLen)) {
        setLastError("bad ws accept");
        return false;
    }

    *outTrailingLen = trailing;
    return true;
}

void cloudTask(void* /*arg*/) {
    uint32_t backoffMs = CLOUD_BACKOFF_MIN_MS;

    for (;;) {
        CloudConfig cfg = {};
        bool changed = false;
        if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            cfg = s_cloud->cfg;
            s_cloud->configChanged = false;
            s_cloud->connected = false;
            xSemaphoreGive(s_cloud->lock);
        }

        if (!cfg.enabled || cfg.url[0] == '\0') {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        char gwIdHex[33] = {0};
        e2eGetGatewayIdHex(gwIdHex);

        char host[CLOUD_MAX_HOST_LEN] = {0};
        char wsPath[CLOUD_MAX_PATH_LEN] = {0};
        uint16_t port = 443;
        if (!cloudParseUrl(cfg.url, gwIdHex, host, sizeof(host), &port, wsPath, sizeof(wsPath))) {
            setLastError("invalid cloud url");
            wipeBuf(&cfg, sizeof(cfg));
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        esp_tls_t* tls = esp_tls_init();
        if (!tls) {
            setLastError("esp_tls_init failed");
            wipeBuf(&cfg, sizeof(cfg));
            vTaskDelay(pdMS_TO_TICKS(backoffMs));
            backoffMs = (backoffMs * 2U <= CLOUD_BACKOFF_MAX_MS) ? backoffMs * 2U : CLOUD_BACKOFF_MAX_MS;
            continue;
        }

        esp_tls_cfg_t tlsCfg = {};
        tlsCfg.crt_bundle_attach = esp_crt_bundle_attach;
        tlsCfg.timeout_ms = 5000;

        size_t wsRxLen = 0;
        bool handshakeOk = false;
        if (esp_tls_conn_new_sync(host, (int)strlen(host), (int)port, &tlsCfg, tls) == 1) {
            handshakeOk = performWsHandshake(tls, host, port, wsPath, cfg.provSecret, &wsRxLen);
        } else {
            setLastError("tls connect failed");
        }
        wipeBuf(&cfg, sizeof(cfg));

        if (!handshakeOk) {
            esp_tls_conn_destroy(tls);
            if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(100)) == pdTRUE) {
                ++s_cloud->reconnectCount;
                changed = s_cloud->configChanged;
                xSemaphoreGive(s_cloud->lock);
            }
            if (!changed) {
                uint32_t waited = 0;
                while (waited < backoffMs) {
                    uint32_t step = (backoffMs - waited > 250U) ? 250U : (backoffMs - waited);
                    vTaskDelay(pdMS_TO_TICKS(step));
                    waited += step;
                    if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(20)) == pdTRUE) {
                        bool cfgDirty = s_cloud->configChanged;
                        xSemaphoreGive(s_cloud->lock);
                        if (cfgDirty) {
                            changed = true;
                            break;
                        }
                    }
                }
                backoffMs = (backoffMs * 2U <= CLOUD_BACKOFF_MAX_MS) ? backoffMs * 2U : CLOUD_BACKOFF_MAX_MS;
            }
            if (changed) backoffMs = CLOUD_BACKOFF_MIN_MS;   // new config or link: start over
            continue;
        }

        // Switch socket to non-blocking for concurrent read/write loop.
        int sock = -1;
        if (esp_tls_get_conn_sockfd(tls, &sock) == ESP_OK && sock >= 0) {
            int flags = fcntl(sock, F_GETFL, 0);
            if (flags >= 0) fcntl(sock, F_SETFL, flags | O_NONBLOCK);
        }

        backoffMs = CLOUD_BACKOFF_MIN_MS;
        uint32_t lastPingMs = (uint32_t)millis();
        uint32_t pingSentMs = lastPingMs;
        bool awaitingPong = false;

        if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_cloud->connected = true;
            s_cloud->lastError[0] = '\0';
            s_cloud->lastConnectUptimeSec = lastPingMs / 1000U;
            xSemaphoreGive(s_cloud->lock);
        }

        bool alive = true;
        bool deliberateDisconnect = false;
        while (alive) {
            bool didWork = false;
            bool cfgDirty = false;
            bool hasTx = false;
            bool hasImg = false;

            if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(50)) == pdTRUE) {
                cfgDirty = s_cloud->configChanged || !s_cloud->cfg.enabled;
                if (!cfgDirty) {
                    // Prioritize image_upload over txRing so JPEG arrives before push referencing image_id.
                    if (s_cloud->imagePending) {
                        size_t jLen = strlen(s_cloud->imageUploadJson);
                        uint8_t mask[4];
                        esp_fill_random(mask, sizeof(mask));
                        size_t frameLen = 0;
                        if (cloudWsEncodeFrame(CLOUD_WS_OP_TEXT,
                                               reinterpret_cast<const uint8_t*>(s_cloud->imageUploadJson),
                                               jLen,
                                               mask,
                                               s_cloud->wsTxFrame,
                                               sizeof(s_cloud->wsTxFrame),
                                               &frameLen)) {
                            hasImg = (frameLen > 0);
                        }
                        s_cloud->imagePending = false;
                    } else if (s_cloud->txQCount > 0) {
                        s_cloud->taskTxMsg = s_cloud->txRing[s_cloud->txHead];
                        s_cloud->txHead = (uint8_t)((s_cloud->txHead + 1U) % CLOUD_TX_QUEUE_CAP);
                        --s_cloud->txQCount;
                        hasTx = true;
                    }
                }
                xSemaphoreGive(s_cloud->lock);
            }

            if (cfgDirty) {
                deliberateDisconnect = true;
                break;
            }

            if (hasTx) {
                didWork = true;
                if (!sendWsFrame(tls, CLOUD_WS_OP_TEXT,
                                 reinterpret_cast<const uint8_t*>(s_cloud->taskTxMsg.json),
                                 s_cloud->taskTxMsg.len)) {
                    setLastError("ws tx failed");
                    break;
                }
                if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(20)) == pdTRUE) {
                    ++s_cloud->txCount;
                    xSemaphoreGive(s_cloud->lock);
                }
            } else if (hasImg) {
                didWork = true;
                // Recompute frameLen cleanly if > 65535, actually decode length or track size_t:
                // Encode outside? Note imageUploadJson max is 98304 B (~44 KB actual for 32 KB JPEG).
                // Read exact frame length directly from wsTxFrame header!
                size_t hdrLen = 6U;
                size_t pLen = s_cloud->wsTxFrame[1] & 0x7FU;
                if (pLen == 126U) {
                    hdrLen = 8U;
                    pLen = ((size_t)s_cloud->wsTxFrame[2] << 8) | s_cloud->wsTxFrame[3];
                } else if (pLen == 127U) {
                    hdrLen = 14U;
                    pLen = 0;
                    for (int b = 0; b < 8; ++b) {
                        pLen = (pLen << 8) | s_cloud->wsTxFrame[2 + b];
                    }
                }
                if (!tlsWriteAll(tls, s_cloud->wsTxFrame, hdrLen + pLen, 10000U)) {
                    setLastError("ws image tx failed");
                    break;
                }
                if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(20)) == pdTRUE) {
                    ++s_cloud->txCount;
                    xSemaphoreGive(s_cloud->lock);
                }
            }

            // Read available WebSocket bytes.
            for (int iter = 0; iter < 4 && wsRxLen < sizeof(s_cloud->wsRxBuf); ++iter) {
                int r = esp_tls_conn_read(tls, s_cloud->wsRxBuf + wsRxLen,
                                          sizeof(s_cloud->wsRxBuf) - wsRxLen);
                if (r > 0) {
                    wsRxLen += (size_t)r;
                    didWork = true;
                } else if (r == 0) {
                    setLastError("ws closed by server");
                    alive = false;
                    break;
                } else if (isTlsWouldBlock(r)) {
                    break;
                } else {
                    setLastError("ws read failed");
                    alive = false;
                    break;
                }
            }
            if (!alive) break;

            // Decode complete WS frames.
            while (wsRxLen > 0) {
                uint8_t opcode = 0;
                bool fin = false;
                size_t pOff = 0;
                size_t pLen = 0;
                size_t fLen = 0;
                CloudWsDecodeResult dr = cloudWsDecodeFrame(
                    s_cloud->wsRxBuf, wsRxLen, &opcode, &fin, &pOff, &pLen, &fLen,
                    sizeof(s_cloud->wsRxBuf) - 16U);
                if (dr == CLOUD_WS_NEED_MORE) {
                    break;
                }
                if (dr == CLOUD_WS_PROTO_ERROR || !fin) {
                    setLastError("ws proto error");
                    alive = false;
                    break;
                }

                const uint8_t* payload = s_cloud->wsRxBuf + pOff;
                if (opcode == CLOUD_WS_OP_PING) {
                    if (pLen <= 125U && !sendWsFrame(tls, CLOUD_WS_OP_PONG, payload, pLen)) {
                        setLastError("ws pong failed");
                        alive = false;
                        break;
                    }
                } else if (opcode == CLOUD_WS_OP_PONG) {
                    awaitingPong = false;
                } else if (opcode == CLOUD_WS_OP_CLOSE) {
                    setLastError("ws close frame");
                    alive = false;
                    break;
                } else if (opcode == CLOUD_WS_OP_TEXT) {
                    CloudWsCmdMsg parsed = {};
                    const CloudWsMsgType mtype = cloudParseWsMessage(
                        reinterpret_cast<const char*>(payload), pLen, &parsed);
                    if (mtype == CLOUD_MSG_PONG) {
                        awaitingPong = false;
                    } else if (mtype == CLOUD_MSG_CMD && parsed.payloadB64Len <= CLOUD_CMD_B64_CAP) {
                        copyBounded(s_cloud->taskRxCmd.reqId, sizeof(s_cloud->taskRxCmd.reqId), parsed.reqId);
                        s_cloud->taskRxCmd.slot = parsed.slot;
                        s_cloud->taskRxCmd.payloadB64Len = (uint16_t)parsed.payloadB64Len;
                        memcpy(s_cloud->taskRxCmd.payloadB64, payload + parsed.payloadB64Offset, parsed.payloadB64Len);
                        s_cloud->taskRxCmd.payloadB64[parsed.payloadB64Len] = '\0';

                        if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(50)) == pdTRUE) {
                            if (s_cloud->rxQCount < CLOUD_RX_QUEUE_CAP) {
                                s_cloud->rxRing[s_cloud->rxTail] = s_cloud->taskRxCmd;
                                s_cloud->rxTail = (uint8_t)((s_cloud->rxTail + 1U) % CLOUD_RX_QUEUE_CAP);
                                ++s_cloud->rxQCount;
                            }
                            ++s_cloud->rxCount;
                            xSemaphoreGive(s_cloud->lock);
                        }
                    }
                }

                if (fLen < wsRxLen) {
                    memmove(s_cloud->wsRxBuf, s_cloud->wsRxBuf + fLen, wsRxLen - fLen);
                }
                wsRxLen -= fLen;
                didWork = true;
            }
            if (!alive) break;

            const uint32_t nowMs = (uint32_t)millis();
            if (!awaitingPong && (nowMs - lastPingMs >= CLOUD_PING_INTERVAL_MS)) {
                char pingJson[24];
                if (cloudBuildPingJson(pingJson, sizeof(pingJson))) {
                    if (!sendWsFrame(tls, CLOUD_WS_OP_TEXT,
                                     reinterpret_cast<const uint8_t*>(pingJson), strlen(pingJson))) {
                        setLastError("ws ping failed");
                        break;
                    }
                    lastPingMs = nowMs;
                    pingSentMs = nowMs;
                    awaitingPong = true;
                }
            } else if (awaitingPong && (nowMs - pingSentMs >= CLOUD_PONG_TIMEOUT_MS)) {
                setLastError("pong timeout");
                break;
            }

            if (!didWork) {
                vTaskDelay(pdMS_TO_TICKS(20));
            }
        }

        esp_tls_conn_destroy(tls);
        if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_cloud->connected = false;
            if (!deliberateDisconnect) {
                ++s_cloud->reconnectCount;
            }
            xSemaphoreGive(s_cloud->lock);
        }
        if (deliberateDisconnect) {
            backoffMs = CLOUD_BACKOFF_MIN_MS;
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(backoffMs));
        backoffMs = (backoffMs * 2U <= CLOUD_BACKOFF_MAX_MS) ? backoffMs * 2U : CLOUD_BACKOFF_MAX_MS;
    }
}

#endif  // ENABLE_CLOUD_WSS

}  // namespace

void cloudClientInit() {
    if (!s_cloud) {
#if defined(ESP32) && defined(BOARD_HAS_PSRAM)
        s_cloud = static_cast<CloudState*>(ps_calloc(1, sizeof(CloudState)));
        if (!s_cloud) {
            s_cloud = static_cast<CloudState*>(calloc(1, sizeof(CloudState)));
        }
#else
        s_cloud = static_cast<CloudState*>(calloc(1, sizeof(CloudState)));
#endif
        if (!s_cloud) return;
    }

    nvsLoadConfig(&s_cloud->cfg);
    s_cloud->initialized = true;

#ifdef ENABLE_CLOUD_WSS
    if (!s_cloud->lock) {
        s_cloud->lock = xSemaphoreCreateMutex();
    }
    if (!s_cloud->taskHandle && s_cloud->lock) {
        xTaskCreatePinnedToCore(cloudTask, "cloud_wss", 8192, nullptr, 2, &s_cloud->taskHandle, 0);
    }
#endif
}

void cloudClientReset() {
    Preferences prefs;
    if (prefs.begin(NVS_NS_CLOUD, false)) {
        prefs.clear();
        prefs.end();
    }
    if (!s_cloud) return;
#ifdef ENABLE_CLOUD_WSS
    if (s_cloud->lock && xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        wipeBuf(&s_cloud->cfg, sizeof(s_cloud->cfg));
        s_cloud->configChanged = true;
        s_cloud->txHead = 0;
        s_cloud->txTail = 0;
        s_cloud->txQCount = 0;
        s_cloud->rxHead = 0;
        s_cloud->rxTail = 0;
        s_cloud->rxQCount = 0;
        s_cloud->imagePending = false;
        s_cloud->lastError[0] = '\0';
        xSemaphoreGive(s_cloud->lock);
    }
#else
    wipeBuf(&s_cloud->cfg, sizeof(s_cloud->cfg));
#endif
}

void cloudClientNetworkChanged() {
#ifdef ENABLE_CLOUD_WSS
    // cloudTask owns the TLS handle: only flag it. configChanged makes it close the connection
    // (before taking anything off the queues) and connect again with the unchanged configuration.
    if (!s_cloud || !s_cloud->lock) return;
    if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_cloud->configChanged = true;
        xSemaphoreGive(s_cloud->lock);
    }
#endif
}

void cloudClientLoop() {
#ifdef ENABLE_CLOUD_WSS
    if (!s_cloud || !s_cloud->initialized || !s_cloud->lock) return;
    for (;;) {
        bool hasCmd = false;
        if (xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(10)) == pdTRUE) {
            if (s_cloud->rxQCount > 0) {
                s_cloud->loopRxCmd = s_cloud->rxRing[s_cloud->rxHead];
                s_cloud->rxHead = (uint8_t)((s_cloud->rxHead + 1U) % CLOUD_RX_QUEUE_CAP);
                --s_cloud->rxQCount;
                hasCmd = true;
            }
            xSemaphoreGive(s_cloud->lock);
        }
        if (!hasCmd) break;
        handleCloudCommand(s_cloud->loopRxCmd);
    }
#endif
}

CloudConfig cloudClientGetConfig() {
    CloudConfig out = {};
    if (!s_cloud) return out;
#ifdef ENABLE_CLOUD_WSS
    if (s_cloud->lock && xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        out = s_cloud->cfg;
        xSemaphoreGive(s_cloud->lock);
    } else {
        out = s_cloud->cfg;
    }
#else
    out = s_cloud->cfg;
#endif
    return out;
}

bool cloudClientSetConfig(const CloudConfig& cfg) {
    if (!s_cloud || !s_cloud->initialized) return false;
    if (!validateCloudConfig(cfg)) return false;
    nvsSaveConfig(cfg);
#ifdef ENABLE_CLOUD_WSS
    if (s_cloud->lock && xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_cloud->cfg = cfg;
        s_cloud->configChanged = true;
        xSemaphoreGive(s_cloud->lock);
    }
#else
    s_cloud->cfg = cfg;
#endif
    return true;
}

void cloudClientGetStatus(CloudStatus* out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s_cloud || !s_cloud->initialized) return;

#ifdef ENABLE_CLOUD_WSS
    if (s_cloud->lock && xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        out->enabled = s_cloud->cfg.enabled;
        out->configured = (s_cloud->cfg.url[0] != '\0');
        out->connected = s_cloud->connected;
        out->provSecretSet = (s_cloud->cfg.provSecret[0] != '\0');
        copyBounded(out->url, sizeof(out->url), s_cloud->cfg.url);
        copyBounded(out->lastError, sizeof(out->lastError), s_cloud->lastError);
        out->txCount = s_cloud->txCount;
        out->rxCount = s_cloud->rxCount;
        out->reconnectCount = s_cloud->reconnectCount;
        out->lastConnectUptimeSec = s_cloud->lastConnectUptimeSec;
        xSemaphoreGive(s_cloud->lock);
    }
#else
    out->enabled = s_cloud->cfg.enabled;
    out->configured = (s_cloud->cfg.url[0] != '\0');
    out->connected = false;
    out->provSecretSet = (s_cloud->cfg.provSecret[0] != '\0');
    copyBounded(out->url, sizeof(out->url), s_cloud->cfg.url);
#endif
}

void cloudClientNotifyAlarm(const AlarmStatus& st, const char* detail, bool isAlarmUrgency) {
#ifdef ENABLE_CLOUD_WSS
    sendPushWithOptionalImage(st, detail, isAlarmUrgency, nullptr);
#else
    (void)st;
    (void)detail;
    (void)isAlarmUrgency;
#endif
}

void cloudClientNotifyImage(const char* deviceId, const uint8_t* jpeg, size_t len) {
#ifdef ENABLE_CLOUD_WSS
    if (!s_cloud || !s_cloud->initialized || !s_cloud->cfg.enabled || s_cloud->cfg.url[0] == '\0') {
        return;
    }
    if (!jpeg || len == 0 || len > 65536U) return;

    char imageId[CLOUD_MAX_IMAGE_ID_LEN + 1];
    snprintf(imageId, sizeof(imageId), "img_%08lx_%08lx",
             (unsigned long)esp_random(), (unsigned long)millis());

    size_t cipherLen = 0;
    if (!e2eEncryptFromGateway(jpeg, len, s_cloud->loopImgCipher, sizeof(s_cloud->loopImgCipher), &cipherLen)) {
        return;
    }
    if (!cloudBase64Encode(s_cloud->loopImgCipher, cipherLen, s_cloud->loopImgB64, sizeof(s_cloud->loopImgB64))) {
        return;
    }

    bool queued = false;
    if (s_cloud->lock && xSemaphoreTake(s_cloud->lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        if (!s_cloud->imagePending &&
            cloudBuildImageUploadJson(imageId, s_cloud->loopImgB64,
                                      s_cloud->imageUploadJson, sizeof(s_cloud->imageUploadJson))) {
            s_cloud->imagePending = true;
            queued = true;
        }
        xSemaphoreGive(s_cloud->lock);
    }

    if (queued) {
        AlarmStatus st = {};
        alarmEngineGetStatus((uint32_t)millis(), &st);
        if (st.state == ALARM_TRIGGERED) {
            sendPushWithOptionalImage(st, deviceId ? deviceId : "camera", true, imageId);
        }
    }
#else
    (void)deviceId;
    (void)jpeg;
    (void)len;
#endif
}

void cloudClientNotifyPairingOpen(uint8_t slot, const char* pairingTokenHex) {
#ifdef ENABLE_CLOUD_WSS
    if (!s_cloud || !s_cloud->initialized || !s_cloud->cfg.enabled || s_cloud->cfg.url[0] == '\0') {
        return;
    }
    if (!pairingTokenHex || pairingTokenHex[0] == '\0' || slot < 1 || slot > 8) return;

    uint8_t digest[32];
    mbedtls_sha256(reinterpret_cast<const uint8_t*>(pairingTokenHex), strlen(pairingTokenHex), digest, 0);

    static const char kHex[] = "0123456789abcdef";
    char hashHex[65];
    for (size_t i = 0; i < 32; ++i) {
        hashHex[i * 2] = kHex[(digest[i] >> 4) & 0x0F];
        hashHex[i * 2 + 1] = kHex[digest[i] & 0x0F];
    }
    hashHex[64] = '\0';

    if (cloudBuildPairingOpenJson(slot, hashHex, 120, s_cloud->loopWsJson, sizeof(s_cloud->loopWsJson))) {
        queueTxJson(s_cloud->loopWsJson, strlen(s_cloud->loopWsJson));
    }
#else
    (void)slot;
    (void)pairingTokenHex;
#endif
}

void cloudClientNotifyRevoke(uint8_t slot) {
#ifdef ENABLE_CLOUD_WSS
    if (!s_cloud || !s_cloud->initialized || !s_cloud->cfg.enabled || s_cloud->cfg.url[0] == '\0') {
        return;
    }
    if (cloudBuildRevokeClientJson(slot, s_cloud->loopWsJson, sizeof(s_cloud->loopWsJson))) {
        queueTxJson(s_cloud->loopWsJson, strlen(s_cloud->loopWsJson));
    }
#else
    (void)slot;
#endif
}

void cloudClientBroadcastRekey(uint8_t skipSlot) {
#ifdef ENABLE_CLOUD_WSS
    if (!s_cloud || !s_cloud->initialized || !s_cloud->cfg.enabled || s_cloud->cfg.url[0] == '\0') {
        return;
    }
    char gkHex[65] = {0};
    if (!e2eGetGroupKeyHex(gkHex)) return;

    char rekeyJson[112] = {0};
    const int rn = snprintf(rekeyJson, sizeof(rekeyJson),
                            "{\"type\":\"rekey\",\"group_key\":\"%s\"}", gkHex);
    wipeBuf(gkHex, sizeof(gkHex));
    if (rn <= 0 || static_cast<size_t>(rn) >= sizeof(rekeyJson)) {
        wipeBuf(rekeyJson, sizeof(rekeyJson));
        return;
    }

    for (uint8_t s = 1; s <= E2E_MAX_CLIENTS; ++s) {
        if (s == skipSlot || !e2eGetClientName(s, nullptr, 0)) continue;
        size_t cipherLen = 0;
        if (!e2eEncryptForClient(s, reinterpret_cast<const uint8_t*>(rekeyJson),
                                 static_cast<size_t>(rn),
                                 s_cloud->loopCipher, sizeof(s_cloud->loopCipher), &cipherLen)) {
            continue;
        }
        if (!cloudBase64Encode(s_cloud->loopCipher, cipherLen,
                               s_cloud->loopB64, sizeof(s_cloud->loopB64))) {
            continue;
        }
        if (cloudBuildPushJson("info", s_cloud->loopB64, nullptr,
                               s_cloud->loopWsJson, sizeof(s_cloud->loopWsJson), s)) {
            queueTxJson(s_cloud->loopWsJson, strlen(s_cloud->loopWsJson));
        }
    }

    wipeBuf(rekeyJson, sizeof(rekeyJson));
    wipeBuf(s_cloud->loopCipher, sizeof(s_cloud->loopCipher));
    wipeBuf(s_cloud->loopB64, sizeof(s_cloud->loopB64));
#else
    (void)skipSlot;
#endif
}


