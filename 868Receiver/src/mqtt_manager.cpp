/**
 * @file mqtt_manager.cpp
 * @brief MQTT Client State Machine & Message Publisher Implementation
 */

#include "mqtt_manager.h"
#include "config_manager.h"
#include "sensor_registry.h"
#include "ha_discovery.h"
#include "smoke_packet.h"
#include "downlink.h"
#include "duty_cycle.h"
#include "radio_task.h"
#include "portal_util.h"
#include "alarm_engine.h"
#include "net_link.h"
#include <WiFi.h>
#include <PubSubClient.h>
#include <GuardedSocket.h>   // gwsWriteBounded (lib/GuardedWebServer)
#include <atomic>

#define MQTT_WRITE_STALL_MS 2000   // a broker that accepts no byte for this long is dropped

/**
 * The broker connection. NetworkClient::write() waits up to 10 x 1 s for a broker that stopped
 * reading, longer than the 5 s loop watchdog; here a write without progress for
 * MQTT_WRITE_STALL_MS closes the connection instead (PubSubClient then reports it as lost and the
 * reconnect back-off takes over). The loop watchdog is fed while the broker keeps up.
 */
#define MQTT_WRITE_TOTAL_MS 20000  // one write (e.g. a picture publish) may take at most this long
#define MQTT_READ_MAX_PASS  4096   // bytes read per mqttLoop() pass before the broker is dropped

class MqttSocket : public WiFiClient {
public:
    using WiFiClient::write;
    using WiFiClient::read;
    size_t write(const uint8_t* buf, size_t size) override {
        return gwsWriteBounded(*this, buf, size, MQTT_WRITE_STALL_MS, MQTT_WRITE_TOTAL_MS);
    }
    size_t write(uint8_t b) override { return write(&b, 1); }
    // PubSubClient reads a whole announced message byte by byte without returning, keeping only the
    // first MQTT_MAX_PACKET_SIZE bytes. Every message the gateway subscribes to is tiny, so a pass
    // that reads more than MQTT_READ_MAX_PASS bytes (an oversized, perhaps retained, message on a
    // command topic) drops the connection instead of reading megabytes past the loop watchdog;
    // PubSubClient then reports the connection lost and the back-off takes over.
    int read() override {
        if (!passBudget(1)) return -1;
        return WiFiClient::read();
    }
    int read(uint8_t* buf, size_t size) override {
        if (!passBudget(size)) return -1;
        return WiFiClient::read(buf, size);
    }
    void startPass() { m_passBytes = 0; }

private:
    size_t m_passBytes = 0;
    bool passBudget(size_t n) {
        m_passBytes += n;
        if (m_passBytes <= MQTT_READ_MAX_PASS) return true;
        if (connected()) {
            Serial.printf("[MQTT] Incoming message over %u bytes: dropping the broker connection\n",
                          (unsigned)MQTT_READ_MAX_PASS);
            stop();
        }
        return false;
    }
};

static MqttSocket s_wifiClient;
static PubSubClient s_mqttClient(s_wifiClient);

/* ---- Broker host name lookup ----
 * A lookup (getaddrinfo, also .local via mDNS) blocks ~7 s when the DNS server is silent, longer
 * than the 5 s loop watchdog, so it never runs in loop(): one helper task, not subscribed to the
 * watchdog, does it and posts the result. The last good address is cached and used for the TCP
 * connect (by IP: no lookup there); a failed connect starts a refresh in the background. */
static unsigned long s_lastReconnectAttempt = 0;
static unsigned long s_reconnectIntervalMs = 5000;

enum { DNS_IDLE = 0, DNS_RUNNING, DNS_OK, DNS_FAILED };
// The helper task is created once on first use from the heap and never deleted: a static 5 KB stack
// did not fit .dram0.bss (internal RAM), and one boot-time allocation does not fragment the heap.
#define DNS_TASK_STACK 5120                         // bytes in ESP-IDF FreeRTOS
static TaskHandle_t s_dnsTask = nullptr;
static char s_dnsHost[65];                         // host of the running or last lookup (config size)
static IPAddress s_dnsResult;                      // written by the task before s_dnsState becomes DNS_OK
static std::atomic<uint8_t> s_dnsState{DNS_IDLE};
static char s_cachedHost[65];
static IPAddress s_cachedIp;
static bool s_cachedValid = false;

static void dnsTaskBody(void*) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        IPAddress ip;
        const bool ok = (WiFi.hostByName(s_dnsHost, ip) == 1);
        s_dnsResult = ip;
        s_dnsState.store(ok ? DNS_OK : DNS_FAILED, std::memory_order_release);
    }
}

/** Starts a lookup unless one is running; never blocks. */
static void dnsStart(const char* host) {
    if (s_dnsState.load(std::memory_order_acquire) != DNS_IDLE) return;
    strncpy(s_dnsHost, host, sizeof(s_dnsHost) - 1);   // set first: a failed task creation below names it too
    s_dnsHost[sizeof(s_dnsHost) - 1] = '\0';
    if (!s_dnsTask) {
        if (xTaskCreate(dnsTaskBody, "mqttdns", DNS_TASK_STACK, nullptr, 1, &s_dnsTask) != pdPASS) {
            s_dnsTask = nullptr;
            static bool s_logged = false;
            if (!s_logged) {
                s_logged = true;
                Serial.println("[MQTT] ERROR: could not create the DNS lookup task (no heap?); use an IP address for the broker");
            }
            s_dnsState.store(DNS_FAILED, std::memory_order_relaxed);   // counts as a failed lookup: the back-off applies
            return;
        }
    }
    s_dnsState.store(DNS_RUNNING, std::memory_order_relaxed);
    Serial.printf("[MQTT] Looking up broker host %s...\n", host);
    xTaskNotifyGive(s_dnsTask);
}

/** Takes over a finished lookup (cheap, call on every pass). A failed lookup without a cached
 *  address counts as a failed connection attempt for the back-off. */
static void dnsCollect(const char* host) {
    const uint8_t state = s_dnsState.load(std::memory_order_acquire);
    if (state != DNS_OK && state != DNS_FAILED) return;
    const bool same = (strcmp(s_dnsHost, host) == 0);   // the setting may have changed meanwhile
    const bool ok = (state == DNS_OK);
    if (same && ok) {
        s_cachedIp = s_dnsResult;
        strncpy(s_cachedHost, host, sizeof(s_cachedHost) - 1);
        s_cachedHost[sizeof(s_cachedHost) - 1] = '\0';
        s_cachedValid = true;
        Serial.printf("[MQTT] Broker host %s is %s\n", host, s_cachedIp.toString().c_str());
    } else if (same) {
        if (s_cachedValid && strcmp(s_cachedHost, host) == 0) {
            Serial.printf("[MQTT] Cannot resolve broker host %s, keeping the last address\n", host);
        } else {
            s_lastReconnectAttempt = millis();
            s_reconnectIntervalMs = (s_reconnectIntervalMs * 2 > 60000UL) ? 60000UL : s_reconnectIntervalMs * 2;
            Serial.printf("[MQTT] Cannot resolve broker host %s, next try in %lu s\n", host, s_reconnectIntervalMs / 1000);
        }
    }
    s_dnsState.store(DNS_IDLE, std::memory_order_release);
}

/** @return true with the broker's address in *ip; false while a lookup is needed (started here). */
static bool brokerAddress(const char* host, IPAddress* ip) {
    if (ip->fromString(host)) return true;               // an IP address needs no lookup
    if (s_cachedValid && strcmp(s_cachedHost, host) == 0) {
        *ip = s_cachedIp;
        return true;
    }
    dnsStart(host);
    return false;
}

/** After a failed connection: look the host name up again in the background (the broker may have
 *  a new address); the cached one stays in use until the new one is known. */
static void dnsRefresh(const char* host) {
    IPAddress literal;
    if (!literal.fromString(host)) dnsStart(host);
}

static unsigned long s_lastGatewayStatePub = 0;
static bool s_wasConnected = false;

enum DiscoveredKind : uint8_t {
    DISC_KIND_DEFAULT = 0,
    DISC_KIND_SMOKE   = 1,
    DISC_KIND_SVK     = 2
};

static char s_discoveredDevices[MAX_SENSORS][9];
static uint8_t s_discoveredKind[MAX_SENSORS];   // class announced for each entry (DiscoveredKind)
static int s_numDiscovered = 0;

static uint8_t discoveryKindFor(bool isSmoke, bool isSvk) {
    if (isSmoke) return DISC_KIND_SMOKE;
    if (isSvk) return DISC_KIND_SVK;
    return DISC_KIND_DEFAULT;
}

/**
 * @brief Check if Home Assistant auto-discovery has already been published for this device
 *        as this class (a sensor that turns out to be a smoke detector or SVK is announced again).
 * @param deviceId Sensor identifier.
 * @param isSmoke True if the device is a smoke detector.
 * @param isSvk True if the device is a GW-SVK Siren Voice Keypad.
 * @return True if previously published with the same class.
 */
static bool isDeviceDiscovered(const char* deviceId, bool isSmoke, bool isSvk) {
    const uint8_t want = discoveryKindFor(isSmoke, isSvk);
    for (int i = 0; i < s_numDiscovered; i++) {
        if (strcmp(s_discoveredDevices[i], deviceId) == 0) return s_discoveredKind[i] == want;
    }
    return false;
}

/**
 * @brief Register a device as announced in the discovery cache.
 * @param deviceId Sensor identifier.
 * @param kind DiscoveredKind value announced for this device.
 */
static void markDeviceDiscovered(const char* deviceId, uint8_t kind) {
    for (int i = 0; i < s_numDiscovered; i++) {
        if (strcmp(s_discoveredDevices[i], deviceId) == 0) {
            s_discoveredKind[i] = kind;
            return;
        }
    }
    if (s_numDiscovered < MAX_SENSORS) {
        strncpy(s_discoveredDevices[s_numDiscovered], deviceId, 8);
        s_discoveredDevices[s_numDiscovered][8] = '\0';
        s_discoveredKind[s_numDiscovered++] = kind;
    }
}

/**
 * @brief Publish Home Assistant discovery configs for all entities of a sensor.
 * @param deviceId Sensor identifier.
 * @param baseTopic Gateway base MQTT topic prefix.
 */
/* ---- Camera downlink: alarm state and picture requests (see downlink.h) ---- */

static String gatewayDeviceJson() {
    return "\"device\":{\"identifiers\":[\"verisure_gateway\"],\"name\":\"Verisure 868 Gateway\"}";
}

static String mqttJsonEscape(const char* s) {
    String out;
    if (!s) return out;
    for (size_t i = 0; s[i] != '\0'; i++) {
        char c = s[i];
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if ((unsigned char)c < 0x20) { char b[7]; snprintf(b, sizeof(b), "\\u%04x", (unsigned char)c); out += b; }
        else out += c;
    }
    return out;
}

static void publishLegacyAlarmState() {
    const GatewayConfig& cfg = ConfigManager::get();
    String t = String(cfg.mqttTopic) + "/alarm/state";
    s_mqttClient.publish(t.c_str(), downlinkArmed() ? "ON" : "OFF", true);
}

static void publishAlarmPanelState() {
    const GatewayConfig& cfg = ConfigManager::get();
    AlarmStatus st = {};
    alarmEngineGetStatus((uint32_t)millis(), &st);

    String stTopic = String(cfg.mqttTopic) + "/alarm/panel/state";
    s_mqttClient.publish(stTopic.c_str(), alarmStateName(st.state), true);

    String attrTopic = String(cfg.mqttTopic) + "/alarm/panel/attributes";
    String attr = "{";
    attr += "\"mode\":\"" + String(alarmModeName(st.mode)) + "\",";
    attr += "\"trigger_kind\":\"" + String(alarmTriggerName(st.triggerKind)) + "\",";
    attr += "\"trigger_device\":\"" + mqttJsonEscape(st.triggerDeviceId) + "\",";
    attr += "\"changed_by\":\"" + mqttJsonEscape(st.changedBy) + "\",";
    attr += "\"remaining_sec\":" + String((unsigned)st.remainingSec) + ",";
    attr += "\"siren_active\":" + String(st.sirenActive ? "true" : "false") + ",";
    attr += "\"users_configured\":" + String(st.userCount > 0 ? "true" : "false");
    attr += "}";
    s_mqttClient.publish(attrTopic.c_str(), attr.c_str(), true);
}

static void publishAlarmState() {
    publishLegacyAlarmState();
    publishAlarmPanelState();
}

void mqttPublishAlarmState() {
    if (s_mqttClient.connected()) publishAlarmState();   // on reconnect it is sent anyway
}

/** Switch on the gateway device: the alarm state the cameras get. Its command topic also
 *  takes Home Assistant alarm_control_panel states (armed_*, triggered, disarmed). */
static void publishAlarmDiscovery(const char* baseTopic) {
    String b(baseTopic);
    const bool isExternal = (alarmEngineGetConfig().mode == ALARM_MODE_EXTERNAL);
    if (isExternal) {
        String p = "{";
        p += "\"name\":\"Alarm (cameras)\",";
        p += "\"unique_id\":\"verisure_gateway_alarm\",";
        p += "\"icon\":\"mdi:shield-home\",";
        p += "\"command_topic\":\"" + b + "/alarm/set\",";
        p += "\"state_topic\":\"" + b + "/alarm/state\",";
        p += "\"availability_topic\":\"" + b + "/status\",";
        p += gatewayDeviceJson();
        p += "}";
        s_mqttClient.publish("homeassistant/switch/verisure_gateway_alarm/config", p.c_str(), true);
    } else {
        s_mqttClient.publish("homeassistant/switch/verisure_gateway_alarm/config", "", true);
    }

    String panelTopic = haDiscoveryBuildAlarmPanelTopic();
    String panelPayload = haDiscoveryBuildAlarmPanelPayload(baseTopic, alarmEngineUserCount() > 0);
    s_mqttClient.publish(panelTopic.c_str(), panelPayload.c_str(), true);
}

void mqttRepublishAlarmDiscovery() {
    if (!s_mqttClient.connected()) return;
    const GatewayConfig& cfg = ConfigManager::get();
    publishAlarmDiscovery(cfg.mqttTopic);
    publishAlarmState();
}

/** Button on a camera device that takes a picture (sent with the camera's next poll):
 *  suffix "" = 640x480 (D2), "_flash" = 320x240 grayscale lit by the flash (D4). */
static void publishPictureButtonDiscovery(const char* deviceId, const char* baseTopic, const char* suffix,
                                          const char* name, const char* icon, const char* payload) {
    String id(deviceId), b(baseTopic);
    String p = "{";
    p += "\"name\":\"" + String(name) + "\",";
    p += "\"unique_id\":\"verisure_" + id + "_picture" + suffix + "\",";
    p += "\"icon\":\"" + String(icon) + "\",";
    p += "\"command_topic\":\"" + b + "/" + id + "/picture/set\",";
    p += "\"payload_press\":\"" + String(payload) + "\",";
    p += "\"availability_topic\":\"" + b + "/status\",";
    p += "\"device\":{\"identifiers\":[\"verisure_" + id + "\"]}";
    p += "}";
    String topic = "homeassistant/button/verisure_" + id + "_picture" + suffix + "/config";
    s_mqttClient.publish(topic.c_str(), p.c_str(), true);
}

/** ON/OFF from the switch, or an alarm_control_panel state. -1 = no change (arming, pending). */
static int parseAlarmPayload(const String& v) {
    if (v == "ON" || v.startsWith("armed") || v == "triggered") return 1;
    if (v == "OFF" || v == "disarmed") return 0;
    return -1;
}

static bool isDeviceIdText(const String& s) {
    if (s.length() != 8) return false;
    for (unsigned int i = 0; i < 8; i++) {
        if (!isalnum((unsigned char)s[i])) return false;
    }
    return true;
}

static uint8_t smokeToneIdFromName(const String& name) {
    struct Entry { const char* name; uint8_t id; };
    static const Entry kSmokeTones[] = {
        {"smoke_alarm",      1},
        {"smoke_other_room", 2},
        {"check_detector",   3},
        {"check_other_room", 4},
        {"chirp_3x",         5},
        {"test_ok",          8},
        {"gas_alarm",        9},
        {"chirp",           11},
        {"soft_tone",       12},
        {"chirp_2x",        13},
    };
    for (size_t i = 0; i < sizeof(kSmokeTones) / sizeof(kSmokeTones[0]); i++) {
        if (name == kSmokeTones[i].name) return kSmokeTones[i].id;
    }
    return 0;
}

static bool isSmokeCmdEligible(const String& dev, bool isFastWakeSet, const SensorRecord** outRec = nullptr) {
    if (!isDeviceIdText(dev)) return false;
    const char* id = dev.c_str();
    if (haIsMotionCameraSensor(id) || haIsSirenSensor(id)) return false;
    const SensorRecord* rec = sensorRegistryFind(id);
    if (outRec) *outRec = rec;
    if (rec) return rec->lastTelem.isSmoke;
    return isFastWakeSet || downlinkGetSmokeFastWake(id);
}

static void handleSmokeStop(const char* dev) {
    smokeCrossRoomMute(dev);
    bool ok = downlinkRequestSmokeStop(dev);
    if (ok && downlinkGetSmokeFastWake(dev) &&
        dutyCycleAllowGwWake((uint32_t)millis())) {
        radioRequestWake(dev);
    }
    Serial.printf("[Downlink] Smoke STOP for %s %s\n", dev, ok ? "queued" : "NOT queued");
}

static void onMqttMessage(char* topic, byte* payload, unsigned int len) {
    const GatewayConfig& cfg = ConfigManager::get();
    String base = String(cfg.mqttTopic) + "/";
    String t(topic);
    if (!t.startsWith(base) || len > 128) return;
    String v;
    for (unsigned int i = 0; i < len; i++) v += (char)payload[i];
    v.trim();
    String rest = t.substring(base.length());

    if (rest == "alarm/set") {
        if (alarmEngineGetConfig().mode != ALARM_MODE_EXTERNAL) {
            Serial.println("[Downlink] Ignoring legacy alarm/set in gateway mode (use alarm/panel/set or switch to external mode)");
            return;
        }
        int a = parseAlarmPayload(v);
        if (a < 0) return;
        downlinkSetArmed(a == 1);
        publishLegacyAlarmState();
        Serial.printf("[Downlink] Alarm %s (MQTT \"%s\")\n", a ? "ARMED" : "DISARMED", v.c_str());
        return;
    }
    if (rest == "alarm/panel/set") {
        String cmdStr;
        String code;
        if (v.length() > 0 && v[0] == '{') {
            cmdStr = jsonGetString(v, "command");
            if (cmdStr.length() == 0) cmdStr = jsonGetString(v, "action");
            code = jsonGetString(v, "code");
            if (code.length() == 0) code = jsonGetString(v, "pin");
        } else {
            cmdStr = v;
        }
        cmdStr.trim();
        cmdStr.toLowerCase();
        AlarmCommand cmd;
        if (cmdStr == "disarm") cmd = ACMD_DISARM;
        else if (cmdStr == "arm_home") cmd = ACMD_ARM_HOME;
        else if (cmdStr == "arm_away") cmd = ACMD_ARM_AWAY;
        else if (cmdStr == "trigger") cmd = ACMD_TRIGGER;
        else if (cmdStr == "silence" || cmdStr == "silence_siren") cmd = ACMD_SILENCE_SIREN;
        else return;

        AlarmActions act = {};
        const AlarmCmdResult res = alarmEngineCommand(
            cmd, code.length() ? code.c_str() : nullptr, "mqtt", (uint32_t)millis(), &act, true);
        if (res == ACMD_OK) {
            alarmApplyActions(act);
            Serial.printf("[Alarm] Panel command %s via MQTT -> OK\n", cmdStr.c_str());
        } else {
            Serial.printf("[Alarm] Panel command %s via MQTT rejected (%d)\n", cmdStr.c_str(), (int)res);
        }
        return;
    }
    const String suffix = "/picture/set";
    if (rest.endsWith(suffix)) {
        String dev = rest.substring(0, rest.length() - suffix.length());
        if (!isDeviceIdText(dev) || !haIsMotionCameraSensor(dev.c_str())) return;
        uint8_t cmd = 0xD2;
        if (v == "D1") cmd = 0xD1;
        else if (v == "D3") cmd = 0xD3;
        else if (v == "D4") cmd = 0xD4;
        else if (v == "D5") cmd = 0xD5;     // as D3 with light, flash picture in the dark
        else if (v == "D6") cmd = 0xD6;     // as D2 with light, flash picture in the dark
        else if (v == "HOLD") cmd = 0xE8;   // service: Blackfin on for 10 min, no picture (JTAG)
        bool ok = downlinkRequestPicture(dev.c_str(), cmd);
        Serial.printf("[Downlink] Picture 0x%02X for %s %s\n", cmd, dev.c_str(), ok ? "queued" : "NOT queued");
        return;
    }
    const String sirenFwSuffix = "/siren/fast_wake/set";
    if (rest.endsWith(sirenFwSuffix)) {
        String dev = rest.substring(0, rest.length() - sirenFwSuffix.length());
        if (!isDeviceIdText(dev) || !haIsSirenSensor(dev.c_str())) return;
        bool fwOn = false;
        if (v == "ON" || v == "1") {
            fwOn = true;
        } else if (v == "OFF" || v == "0") {
            fwOn = false;
        } else {
            return;
        }
        const SensorRecord* rec = sensorRegistryFind(dev.c_str());
        downlinkSetSirenFastWake(dev.c_str(), fwOn);
        Serial.printf("[Downlink] Siren %s fast_wake=%s (MQTT)\n",
                      dev.c_str(), fwOn ? "ON" : "OFF");
        if (!fwOn && rec && rec->lastTelem.fastWakeState == 2 &&
            dutyCycleAllowGwWake((uint32_t)millis())) {
            radioRequestWake(dev.c_str());
        }
        return;
    }
    const String sirenSuffix = "/siren/set";
    if (rest.endsWith(sirenSuffix)) {
        String dev = rest.substring(0, rest.length() - sirenSuffix.length());
        if (!isDeviceIdText(dev) || !haIsSirenSensor(dev.c_str())) return;

        bool on = false;
        bool valid = false;
        uint8_t dur = 60;
        uint8_t tone = 0;
        bool hasDuration = false;
        const char* s = v.c_str();
        if (v == "ON" || v == "1") {
            on = true;
            valid = true;
        } else if (v == "OFF" || v == "0") {
            on = false;
            valid = true;
        } else if (s[0] == '{') {
            String stateStr = jsonGetString(v, "state");
            if (stateStr == "ON" || stateStr == "on") {
                on = true;
                valid = true;
            } else if (stateStr == "OFF" || stateStr == "off") {
                on = false;
                valid = true;
            } else {
                return;
            }
            String toneStr = jsonGetString(v, "tone");
            if (toneStr.length() > 0) {
                static const char* const kTones[] = {
                    "alarm", "ding_dong", "chime", "double_beep", "beep", "tone"
                };
                for (uint8_t i = 0; i < (uint8_t)(sizeof(kTones) / sizeof(kTones[0])); i++) {
                    if (toneStr == kTones[i]) {
                        tone = i;
                        break;
                    }
                }
            }
            if (v.indexOf("\"duration\"") >= 0) {
                int dp = jsonValueStart(v, "duration");
                if (dp < 0 || dp >= (int)v.length()) return;
                const char* p = s + dp;
                if (strncmp(p, "null", 4) == 0) {
                    p += 4;
                    while (*p && isspace((unsigned char)*p)) p++;
                    if (*p != ',' && *p != '}' && *p != '\0') return;
                } else if (isdigit((unsigned char)*p)) {
                    hasDuration = true;
                    unsigned int rawDur = 0;
                    while (isdigit((unsigned char)*p)) {
                        if (rawDur <= DOWNLINK_SIREN_MAX_SEC) {
                            rawDur = rawDur * 10U + (unsigned int)(*p - '0');
                        }
                        p++;
                    }
                    while (*p && isspace((unsigned char)*p)) p++;
                    if (*p != ',' && *p != '}' && *p != '\0') return;
                    if (rawDur == 0) dur = (tone == 0) ? 60 : 0;
                    else if (rawDur > DOWNLINK_SIREN_MAX_SEC) dur = DOWNLINK_SIREN_MAX_SEC;
                    else dur = (uint8_t)rawDur;
                } else {
                    return;
                }
            }
            if (!hasDuration && tone != 0) {
                dur = 0;
            }
        }
        if (!valid) return;
        bool ok = downlinkRequestSiren(dev.c_str(), on, dur, tone);
        if (ok && downlinkGetSirenFastWake(dev.c_str()) &&
            dutyCycleAllowGwWake((uint32_t)millis())) {
            radioRequestWake(dev.c_str());
        }
        Serial.printf("[Downlink] Siren %s (%u s, tone %u) for %s %s\n",
                      on ? "ON" : "OFF", (unsigned)dur, (unsigned)tone, dev.c_str(), ok ? "queued" : "NOT queued");
        return;
    }
    const String smokeFwSuffix = "/smoke/fast_wake/set";
    if (rest.endsWith(smokeFwSuffix)) {
        String dev = rest.substring(0, rest.length() - smokeFwSuffix.length());
        const SensorRecord* rec = nullptr;
        if (!isSmokeCmdEligible(dev, true, &rec)) return;
        bool fwOn = false;
        if (v == "ON" || v == "1") {
            fwOn = true;
        } else if (v == "OFF" || v == "0") {
            fwOn = false;
        } else {
            return;
        }
        downlinkSetSmokeFastWake(dev.c_str(), fwOn);
        Serial.printf("[Downlink] Smoke %s fast_wake=%s (MQTT)\n",
                      dev.c_str(), fwOn ? "ON" : "OFF");
        if (!fwOn && rec && rec->lastTelem.fastWakeState == 2 &&
            dutyCycleAllowGwWake((uint32_t)millis())) {
            radioRequestWake(dev.c_str());
        }
        return;
    }
    const String smokeStopSuffix = "/smoke/stop";
    if (rest.endsWith(smokeStopSuffix)) {
        String dev = rest.substring(0, rest.length() - smokeStopSuffix.length());
        if (!isSmokeCmdEligible(dev, false)) return;
        handleSmokeStop(dev.c_str());
        return;
    }
    const String smokeLangSuffix = "/smoke/language/set";
    if (rest.endsWith(smokeLangSuffix)) {
        String dev = rest.substring(0, rest.length() - smokeLangSuffix.length());
        const SensorRecord* rec = nullptr;
        if (!isSmokeCmdEligible(dev, true, &rec)) return;
        uint8_t lang = DOWNLINK_SMOKE_DEFAULT_LANG;
        if (!haSmokeParseLanguage(v.c_str(), &lang)) return;
        downlinkSetSmokeLanguage(dev.c_str(), lang);
        Serial.printf("[Downlink] Smoke %s language=%s (%u) (MQTT)\n",
                      dev.c_str(), haSmokeLanguageName(lang), (unsigned)lang);
        if (s_mqttClient.connected() && rec != nullptr) {
            String stateTopic = haStateBuildTopic(dev.c_str(), cfg.mqttTopic);
            String statePayload = haStateBuildPayload(rec->lastTelem, lang);
            s_mqttClient.publish(stateTopic.c_str(), statePayload.c_str(), false);
        }
        return;
    }
    const String smokePlaySuffix = "/smoke/play/set";
    if (rest.endsWith(smokePlaySuffix)) {
        String dev = rest.substring(0, rest.length() - smokePlaySuffix.length());
        if (!isSmokeCmdEligible(dev, false)) return;
        if (v.length() == 0) return;

        uint8_t soundId = 0;
        uint8_t repeats = 1;
        uint8_t intervalSec = 2;
        uint8_t lang = DOWNLINK_SMOKE_LANG_CONFIGURED;
        if (v[0] == '{') {
            String stateStr = jsonGetString(v, "state");
            if (stateStr.length() > 0) {
                if (stateStr == "OFF" || stateStr == "off") {
                    handleSmokeStop(dev.c_str());
                    return;
                }
                if (stateStr != "ON" && stateStr != "on") return;
            }
            if (v.indexOf("\"sound\"") >= 0) {
                long s = jsonGetInt(v, "sound", -1);
                if (s < 1 || s > DOWNLINK_SMOKE_MAX_SOUND) return;
                soundId = (uint8_t)s;
            } else if (v.indexOf("\"tone\"") >= 0) {
                soundId = smokeToneIdFromName(jsonGetString(v, "tone"));
                if (soundId == 0) return;
            } else {
                return;
            }
            if (v.indexOf("\"language\"") >= 0) {
                int lp = jsonValueStart(v, "language");
                if (lp < 0 || lp >= (int)v.length()) return;
                const char* p = v.c_str() + lp;
                if (*p == '"') {
                    String langStr = jsonGetString(v, "language");
                    if (!haSmokeParseLanguage(langStr.c_str(), &lang)) return;
                } else if (strncmp(p, "null", 4) == 0) {
                    p += 4;
                    while (*p && isspace((unsigned char)*p)) p++;
                    if (*p != ',' && *p != '}' && *p != '\0') return;
                    lang = DOWNLINK_SMOKE_LANG_CONFIGURED;
                } else if (isdigit((unsigned char)*p)) {
                    unsigned int rawLang = 0;
                    while (isdigit((unsigned char)*p)) {
                        if (rawLang <= DOWNLINK_SMOKE_MAX_LANG) {
                            rawLang = rawLang * 10U + (unsigned int)(*p - '0');
                        }
                        p++;
                    }
                    while (*p && isspace((unsigned char)*p)) p++;
                    if (*p != ',' && *p != '}' && *p != '\0') return;
                    if (rawLang > DOWNLINK_SMOKE_MAX_LANG) return;
                    lang = (uint8_t)rawLang;
                } else {
                    return;
                }
            }
            long rep = jsonGetInt(v, "repeats", 1);
            long itv = jsonGetInt(v, "interval", 2);
            if (rep < 1) rep = 1;
            else if (rep > DOWNLINK_SMOKE_MAX_REPEATS) rep = DOWNLINK_SMOKE_MAX_REPEATS;
            if (itv < 1) itv = 1;
            else if (itv > DOWNLINK_SMOKE_MAX_INTERVAL) itv = DOWNLINK_SMOKE_MAX_INTERVAL;
            repeats = (uint8_t)rep;
            intervalSec = (uint8_t)itv;
        } else {
            soundId = smokeToneIdFromName(v);
            if (soundId == 0) {
                bool allDigits = (v.length() >= 1 && v.length() <= 2);
                for (unsigned int i = 0; allDigits && i < v.length(); i++) {
                    if (!isdigit((unsigned char)v[i])) allDigits = false;
                }
                if (!allDigits) return;
                long n = v.toInt();
                if (n < 1 || n > DOWNLINK_SMOKE_MAX_SOUND) return;
                soundId = (uint8_t)n;
            }
        }
        bool ok = downlinkRequestSmokePlay(dev.c_str(), soundId, repeats, intervalSec, lang);
        if (ok && downlinkGetSmokeFastWake(dev.c_str()) &&
            dutyCycleAllowGwWake((uint32_t)millis())) {
            radioRequestWake(dev.c_str());
        }
        Serial.printf("[Downlink] Smoke play sound %u (%ux, %u s, lang %u) for %s %s\n",
                      (unsigned)soundId, (unsigned)repeats, (unsigned)intervalSec, (unsigned)lang,
                      dev.c_str(), ok ? "queued" : "NOT queued");
    }
}

static void publishSensorDiscovery(const char* deviceId, const char* baseTopic, bool isSmoke, bool isSvk = false) {
    bool isMotionCam = haIsMotionCameraSensor(deviceId);
    bool isSiren = haIsSirenSensor(deviceId);
    if (isMotionCam || isSiren) {
        isSmoke = false;   // the ID prefix wins
        isSvk = false;
    } else if (isSmoke) {
        isSvk = false;
    }
    if (isMotionCam || isSmoke || isSvk) {
        // Clear any legacy Door/Vibration discovery topics for this Motion Camera / Smoke Detector / SVK ID
        String oldContact = "homeassistant/binary_sensor/verisure_" + String(deviceId) + "_contact/config";
        String oldVib     = "homeassistant/binary_sensor/verisure_" + String(deviceId) + "_vibration/config";
        s_mqttClient.publish(oldContact.c_str(), "", true);
        s_mqttClient.publish(oldVib.c_str(), "", true);
    }
    if (isSmoke) {
        int count = haDiscoveryGetSmokeEntityCount();
        for (int i = 0; i < count; i++) {
            const HaEntityDef* def = haDiscoveryGetSmokeEntityDef(i);
            if (!def) continue;

            String topic = haDiscoveryBuildTopic(deviceId, def);
            String payload = haDiscoveryBuildPayload(deviceId, def, baseTopic, true);

            s_mqttClient.publish(topic.c_str(), payload.c_str(), true); // Retained message
        }
        String fwTopic = haDiscoveryBuildSmokeFastWakeTopic(deviceId);
        String fwPayload = haDiscoveryBuildSmokeFastWakePayload(deviceId, baseTopic);
        s_mqttClient.publish(fwTopic.c_str(), fwPayload.c_str(), true);

        String stopTopic = haDiscoveryBuildSmokeStopTopic(deviceId);
        String stopPayload = haDiscoveryBuildSmokeStopPayload(deviceId, baseTopic);
        s_mqttClient.publish(stopTopic.c_str(), stopPayload.c_str(), true);

        String chirpTopic = haDiscoveryBuildSmokeChirpTopic(deviceId);
        String chirpPayload = haDiscoveryBuildSmokeChirpPayload(deviceId, baseTopic);
        s_mqttClient.publish(chirpTopic.c_str(), chirpPayload.c_str(), true);

        String langTopic = haDiscoveryBuildSmokeLanguageTopic(deviceId);
        String langPayload = haDiscoveryBuildSmokeLanguagePayload(deviceId, baseTopic);
        s_mqttClient.publish(langTopic.c_str(), langPayload.c_str(), true);

        markDeviceDiscovered(deviceId, DISC_KIND_SMOKE);
        Serial.printf("[MQTT] Published Home Assistant Discovery for Smoke Detector \"%s\" (%d entities + 1 switch + 2 buttons + 1 select retained)\n", deviceId, count);
    } else if (isMotionCam) {
        int count = haDiscoveryGetMotionSensorEntityCount();
        for (int i = 0; i < count; i++) {
            const HaEntityDef* def = haDiscoveryGetMotionSensorEntityDef(i);
            if (!def) continue;

            String topic = haDiscoveryBuildTopic(deviceId, def);
            String payload = haDiscoveryBuildPayload(deviceId, def, baseTopic, false);

            s_mqttClient.publish(topic.c_str(), payload.c_str(), true); // Retained message
        }

        // Publish Home Assistant Camera entity discovery
        String camTopic = haDiscoveryBuildCameraTopic(deviceId);
        String camPayload = haDiscoveryBuildCameraPayload(deviceId, baseTopic);
        s_mqttClient.publish(camTopic.c_str(), camPayload.c_str(), true); // Retained message
        publishPictureButtonDiscovery(deviceId, baseTopic, "", "Take 640x480 picture", "mdi:camera", "D2");
        publishPictureButtonDiscovery(deviceId, baseTopic, "_flash", "Take flash picture", "mdi:camera-flash", "D4");

        markDeviceDiscovered(deviceId, DISC_KIND_DEFAULT);
        Serial.printf("[MQTT] Published Home Assistant Discovery for Motion Camera \"%s\" (%d sensor entities + 1 camera retained)\n", deviceId, count);
    } else if (isSiren) {
        int count = haDiscoveryGetSirenEntityCount();
        for (int i = 0; i < count; i++) {
            const HaEntityDef* def = haDiscoveryGetSirenEntityDef(i);
            if (!def) continue;

            String topic = haDiscoveryBuildTopic(deviceId, def);
            String payload = haDiscoveryBuildPayload(deviceId, def, baseTopic, false);

            s_mqttClient.publish(topic.c_str(), payload.c_str(), true);
        }

        String sirenTopic = haDiscoveryBuildSirenTopic(deviceId);
        String sirenPayload = haDiscoveryBuildSirenPayload(deviceId, baseTopic);
        s_mqttClient.publish(sirenTopic.c_str(), sirenPayload.c_str(), true);

        String fwTopic = haDiscoveryBuildSirenFastWakeTopic(deviceId);
        String fwPayload = haDiscoveryBuildSirenFastWakePayload(deviceId, baseTopic);
        s_mqttClient.publish(fwTopic.c_str(), fwPayload.c_str(), true);

        markDeviceDiscovered(deviceId, DISC_KIND_DEFAULT);
        Serial.printf("[MQTT] Published Home Assistant Discovery for Siren \"%s\" (%d sensor entities + 1 siren + 1 switch retained)\n", deviceId, count);
    } else if (isSvk) {
        int count = haDiscoveryGetSvkEntityCount();
        for (int i = 0; i < count; i++) {
            const HaEntityDef* def = haDiscoveryGetSvkEntityDef(i);
            if (!def) continue;

            String topic = haDiscoveryBuildTopic(deviceId, def);
            String payload = haDiscoveryBuildPayload(deviceId, def, baseTopic, false, true);

            s_mqttClient.publish(topic.c_str(), payload.c_str(), true); // Retained message
        }
        markDeviceDiscovered(deviceId, DISC_KIND_SVK);
        Serial.printf("[MQTT] Published Home Assistant Discovery for Siren Voice Keypad \"%s\" (%d entities retained)\n", deviceId, count);
    } else {
        // Announced as a smoke detector or SVK before: clear retained class-only entities
        // (those whose key the door table does not have; the shared ones are overwritten below)
        for (int i = 0; i < s_numDiscovered; i++) {
            if (strcmp(s_discoveredDevices[i], deviceId) != 0) continue;
            if (s_discoveredKind[i] == DISC_KIND_SMOKE) {
                for (int k = 0; k < haDiscoveryGetSmokeEntityCount(); k++) {
                    const HaEntityDef* sdef = haDiscoveryGetSmokeEntityDef(k);
                    bool shared = false;
                    for (int d = 0; d < haDiscoveryGetSensorEntityCount(); d++) {
                        if (strcmp(haDiscoveryGetSensorEntityDef(d)->key, sdef->key) == 0) shared = true;
                    }
                    if (shared) continue;
                    String oldTopic = haDiscoveryBuildTopic(deviceId, sdef);
                    s_mqttClient.publish(oldTopic.c_str(), "", true);
                }
                s_mqttClient.publish(haDiscoveryBuildSmokeFastWakeTopic(deviceId).c_str(), "", true);
                s_mqttClient.publish(haDiscoveryBuildSmokeStopTopic(deviceId).c_str(), "", true);
                s_mqttClient.publish(haDiscoveryBuildSmokeChirpTopic(deviceId).c_str(), "", true);
                s_mqttClient.publish(haDiscoveryBuildSmokeLanguageTopic(deviceId).c_str(), "", true);
            } else if (s_discoveredKind[i] == DISC_KIND_SVK) {
                for (int k = 0; k < haDiscoveryGetSvkEntityCount(); k++) {
                    const HaEntityDef* vdef = haDiscoveryGetSvkEntityDef(k);
                    bool shared = false;
                    for (int d = 0; d < haDiscoveryGetSensorEntityCount(); d++) {
                        if (strcmp(haDiscoveryGetSensorEntityDef(d)->key, vdef->key) == 0) shared = true;
                    }
                    if (shared) continue;
                    String oldTopic = haDiscoveryBuildTopic(deviceId, vdef);
                    s_mqttClient.publish(oldTopic.c_str(), "", true);
                }
            }
        }
        int count = haDiscoveryGetSensorEntityCount();
        for (int i = 0; i < count; i++) {
            const HaEntityDef* def = haDiscoveryGetSensorEntityDef(i);
            if (!def) continue;

            String topic = haDiscoveryBuildTopic(deviceId, def);
            String payload = haDiscoveryBuildPayload(deviceId, def, baseTopic, false);

            s_mqttClient.publish(topic.c_str(), payload.c_str(), true); // Retained message
        }
        markDeviceDiscovered(deviceId, DISC_KIND_DEFAULT);
        Serial.printf("[MQTT] Published Home Assistant Discovery for sensor \"%s\" (%d entities retained)\n", deviceId, count);
    }
}

/**
 * @brief Publish Home Assistant discovery configs for the Gateway device itself.
 * @param baseTopic Gateway base MQTT topic prefix.
 */
static void publishGatewayDiscovery(const char* baseTopic) {
    int count = haDiscoveryGetGatewayEntityCount();
    for (int i = 0; i < count; i++) {
        const HaEntityDef* def = haDiscoveryGetGatewayEntityDef(i);
        if (!def) continue;

        String topic = haDiscoveryBuildGatewayTopic(def);
        String payload = haDiscoveryBuildGatewayPayload(def, baseTopic);

        s_mqttClient.publish(topic.c_str(), payload.c_str(), true); // Retained message
    }
    Serial.printf("[MQTT] Published Home Assistant Discovery for Gateway (%d entities retained)\n", count);
}

#ifdef BOARD_WAVESHARE_S3_ETH
static bool s_upsAnnounced = false;   // on this broker connection

static void publishUpsDiscovery(const char* baseTopic) {
    for (int i = 0; i < haDiscoveryGetUpsEntityCount(); i++) {
        const HaEntityDef* def = haDiscoveryGetUpsEntityDef(i);
        s_mqttClient.publish(haDiscoveryBuildGatewayTopic(def).c_str(),
                             haDiscoveryBuildGatewayPayload(def, baseTopic).c_str(), true);
    }
    s_upsAnnounced = true;
}
#endif

#ifdef BOARD_OPENVERISURE_GW
static void publishTamperDiscovery(const char* baseTopic) {
    for (int i = 0; i < haDiscoveryGetTamperEntityCount(); i++) {
        const HaEntityDef* def = haDiscoveryGetTamperEntityDef(i);
        s_mqttClient.publish(haDiscoveryBuildGatewayTopic(def).c_str(),
                             haDiscoveryBuildGatewayPayload(def, baseTopic).c_str(), true);
    }
}
#endif

void mqttRequestGatewayState() {
    s_lastGatewayStatePub = 0;
}

void mqttInit() {
    s_mqttClient.setBufferSize(1024);
    s_mqttClient.setCallback(onMqttMessage);
    s_numDiscovered = 0;
}

bool mqttIsConnected() {
    return s_mqttClient.connected();
}

void mqttNetworkChanged() {
    s_wifiClient.stop();
    s_reconnectIntervalMs = 5000;
    // one interval in the past (unsigned arithmetic): due at once, also shortly after boot
    s_lastReconnectAttempt = millis() - s_reconnectIntervalMs;
}

String mqttGetStatusString() {
    if (!netIsUp()) return "No network";
    if (s_mqttClient.connected()) {
        const GatewayConfig& cfg = ConfigManager::get();
        return "Connected to " + String(cfg.mqttHost) + ":" + String(cfg.mqttPort);
    }
    return "Disconnected (reconnecting...)";
}

/**
 * @brief Internal connection and retry logic.
 */
static void checkMqttConnection() {
    if (s_mqttClient.connected()) return;
    if (!netIsUp()) return;

    const GatewayConfig& cfg = ConfigManager::get();
    if (cfg.mqttHost[0] == '\0') return; // MQTT is not configured

    dnsCollect(cfg.mqttHost);   // takes over a finished host name lookup (a failure paces the retries below)

    // Everything below blocks the radio loop, so keep each attempt short and back off
    // (5 s, doubling to 60 s) while the broker stays unreachable.
    unsigned long now = millis();
    if (now - s_lastReconnectAttempt < s_reconnectIntervalMs) return;

    // The host name is resolved in the background (no blocking lookup in loop()); an attempt only
    // starts once the address is known, and a pending lookup does not use up an attempt.
    IPAddress brokerIp;
    if (!brokerAddress(cfg.mqttHost, &brokerIp)) return;

    s_lastReconnectAttempt = now;
    s_reconnectIntervalMs = (s_reconnectIntervalMs * 2 > 60000UL) ? 60000UL : s_reconnectIntervalMs * 2;

    s_mqttClient.setServer(brokerIp, cfg.mqttPort);
    s_mqttClient.setSocketTimeout(2);   // CONNACK wait, seconds (default 15)
    feedLoopWDT();   // a fresh window; worst case below: 1.5 s TCP connect + 2 s CONNACK wait, then the discovery publishes (each write bounded)

    // Open TCP ourselves, by IP address and with a bounded timeout; PubSubClient reuses a connected client.
    if (!s_wifiClient.connected() && !s_wifiClient.connect(brokerIp, cfg.mqttPort, 1500)) {
        Serial.printf("[MQTT] Broker %s:%d not reachable, next try in %lu s\n",
                      cfg.mqttHost, cfg.mqttPort, s_reconnectIntervalMs / 1000);
        dnsRefresh(cfg.mqttHost);
        return;
    }
    // (No s_wifiClient.setTimeout() here: in core 3.x that is Stream::setTimeout() in milliseconds
    // and only affects readBytes(), which PubSubClient does not use. A write that stalls is bounded
    // by MqttSocket::write(); the CONNACK wait by setSocketTimeout() above.)
    feedLoopWDT();   // between the TCP connect and the MQTT CONNECT

    // Build unique Client-ID from ESP32-S2 MAC address
    String clientId = "verisure-gw-" + WiFi.macAddress();
    clientId.replace(":", "");

    Serial.printf("[MQTT] Connecting to broker %s:%d (Client-ID: %s)...\n",
                  cfg.mqttHost, cfg.mqttPort, clientId.c_str());

    String statusTopic = String(cfg.mqttTopic) + "/status";

    bool connected = false;
    if (cfg.mqttUser[0] != '\0') {
        connected = s_mqttClient.connect(clientId.c_str(), cfg.mqttUser, cfg.mqttPass,
                                         statusTopic.c_str(), 0, true, "offline");
    } else {
        connected = s_mqttClient.connect(clientId.c_str(), nullptr, nullptr,
                                         statusTopic.c_str(), 0, true, "offline");
    }

    if (connected) {
        Serial.println("[MQTT] Connected to broker!");
        s_wasConnected = true;
        s_reconnectIntervalMs = 5000;
        feedLoopWDT();

        // Publish Gateway Online Status (Retained)
        s_mqttClient.publish(statusTopic.c_str(), "online", true);

#ifdef BOARD_WAVESHARE_S3_ETH
        s_upsAnnounced = false;
#endif
        // Immediately publish gateway discovery and announce all known sensors
        publishGatewayDiscovery(cfg.mqttTopic);
#ifdef BOARD_OPENVERISURE_GW
        publishTamperDiscovery(cfg.mqttTopic);
#endif
        feedLoopWDT();
        publishAlarmDiscovery(cfg.mqttTopic);
        publishAlarmState();
        String alarmSet = String(cfg.mqttTopic) + "/alarm/set";
        String alarmPanelSet = String(cfg.mqttTopic) + "/alarm/panel/set";
        String pictureSet = String(cfg.mqttTopic) + "/+/picture/set";
        String sirenSet = String(cfg.mqttTopic) + "/+/siren/set";
        String sirenFwSet = String(cfg.mqttTopic) + "/+/siren/fast_wake/set";
        String smokePlaySet = String(cfg.mqttTopic) + "/+/smoke/play/set";
        String smokeStop = String(cfg.mqttTopic) + "/+/smoke/stop";
        String smokeFwSet = String(cfg.mqttTopic) + "/+/smoke/fast_wake/set";
        String smokeLangSet = String(cfg.mqttTopic) + "/+/smoke/language/set";
        s_mqttClient.subscribe(alarmSet.c_str());
        s_mqttClient.subscribe(alarmPanelSet.c_str());
        s_mqttClient.subscribe(pictureSet.c_str());
        s_mqttClient.subscribe(sirenSet.c_str());
        s_mqttClient.subscribe(sirenFwSet.c_str());
        s_mqttClient.subscribe(smokePlaySet.c_str());
        s_mqttClient.subscribe(smokeStop.c_str());
        s_mqttClient.subscribe(smokeFwSet.c_str());
        s_mqttClient.subscribe(smokeLangSet.c_str());

        int count = sensorRegistryGetCount();
        for (int i = 0; i < count; i++) {
            const SensorRecord* rec = sensorRegistryGetByIndex(i);
            if (rec && rec->active) {
                publishSensorDiscovery(rec->lastTelem.deviceId, cfg.mqttTopic, rec->lastTelem.isSmoke, rec->lastTelem.isSvk);
                feedLoopWDT();   // one sensor = up to ~20 publishes
            }
        }
    } else {
        Serial.printf("[MQTT] Connection error! rc=%d, next try in %lu s\n",
                      s_mqttClient.state(), s_reconnectIntervalMs / 1000);
        s_wifiClient.stop();
        dnsRefresh(cfg.mqttHost);
    }
}

void mqttLoop(int currentRssi, uint8_t marcstate, uint32_t totalPackets) {
    feedLoopWDT();   // a fresh window: the socket reads below wait at most 2 s, every write at most 2 s without progress
    s_wifiClient.startPass();   // read budget per pass (MQTT_READ_MAX_PASS)
    checkMqttConnection();

    if (s_mqttClient.connected()) {
        s_mqttClient.loop();

        // Periodic Gateway heartbeat publishing every 30 seconds
        unsigned long now = millis();
        if (now - s_lastGatewayStatePub >= 30000 || s_lastGatewayStatePub == 0) {
            s_lastGatewayStatePub = now;
            const GatewayConfig& cfg = ConfigManager::get();
            String topic = String(cfg.mqttTopic) + "/gateway/state";
#ifdef BOARD_WAVESHARE_S3_ETH
            const UpsStatus ups = upsGetStatus();
            if (ups.present && !s_upsAnnounced) publishUpsDiscovery(cfg.mqttTopic);
#ifdef BOARD_OPENVERISURE_GW
            const TamperStatus tamperNow = tamperGetStatus();
            const TamperStatus* const tamper = &tamperNow;
#else
            const TamperStatus* const tamper = nullptr;
#endif
            String payload = haStateBuildGatewayPayload(currentRssi, marcstate, totalPackets, sensorRegistryGetCount(),
                                                        gatewayDiagSample(), &ups, tamper);
#else
            String payload = haStateBuildGatewayPayload(currentRssi, marcstate, totalPackets, sensorRegistryGetCount(),
                                                        gatewayDiagSample());
#endif
            s_mqttClient.publish(topic.c_str(), payload.c_str(), false);
        }
    }
}

void mqttPublishTelemetry(const VerisureTelemetry& telem) {
    if (!telem.valid) return;

    const GatewayConfig& cfg = ConfigManager::get();
    if (!s_mqttClient.connected()) return;

    // 1. Ensure Home Assistant discovery is registered for this device
    if (!isDeviceDiscovered(telem.deviceId, telem.isSmoke, telem.isSvk)) {
        publishSensorDiscovery(telem.deviceId, cfg.mqttTopic, telem.isSmoke, telem.isSvk);
    }

    // 2. Publish state payload: <baseTopic>/<deviceId>/state
    String topic = haStateBuildTopic(telem.deviceId, cfg.mqttTopic);
    const uint8_t smokeLang = telem.isSmoke ? downlinkGetSmokeLanguage(telem.deviceId)
                                            : DOWNLINK_SMOKE_DEFAULT_LANG;
    String payload = haStateBuildPayload(telem, smokeLang);

    bool ok = s_mqttClient.publish(topic.c_str(), payload.c_str(), false);
    if (ok) {
        Serial.printf("[MQTT] >> Published to %s: %s\n", topic.c_str(), payload.c_str());
    } else {
        Serial.printf("[MQTT] Error publishing to %s\n", topic.c_str());
    }
}

bool mqttPublishCameraImage(const char* deviceId, const uint8_t* jpegBuf, size_t len) {
    if (!s_mqttClient.connected() || !jpegBuf || len == 0) return false;

    const GatewayConfig& cfg = ConfigManager::get();
    String topic = String(cfg.mqttTopic) + "/" + String(deviceId) + "/image";

    if (!mqttCameraImageLengthOk(topic.length(), len)) {
        Serial.printf("[MQTT] Refusing Camera Image (%u bytes, topic %u B): exceeds PubSubClient 16-bit length limit\n",
                      (unsigned int)len, (unsigned int)topic.length());
        return false;
    }

    // Use PubSubClient streaming publish to support images larger than MQTT_MAX_PACKET_SIZE
    bool ok = s_mqttClient.beginPublish(topic.c_str(), len, true);
    if (ok) {
        // In pieces, feeding the loop task watchdog between them: a ~35 KB picture to a slow broker
        // link can take longer than the 5 s watchdog although it keeps moving. (MqttSocket drops a
        // broker that accepts nothing for MQTT_WRITE_STALL_MS, or one write after MQTT_WRITE_TOTAL_MS.)
        size_t written = 0;
        while (written < len) {
            const size_t n = (len - written > 1024) ? 1024 : (len - written);
            const size_t w = s_mqttClient.write(jpegBuf + written, n);
            written += w;
            feedLoopWDT();
            if (w != n) break;
        }
        if (written != len) {
            s_wifiClient.stop();
        } else if (s_mqttClient.endPublish()) {
            Serial.printf("[MQTT] >> Successfully published Camera Image (%u bytes) to %s\n", (unsigned int)len, topic.c_str());
            return true;
        }
    }
    Serial.printf("[MQTT] Error publishing Camera Image (%u bytes) to %s\n", (unsigned int)len, topic.c_str());
    return false;
}
