#include "web_portal.h"
#include "image_receiver.h"
#include "config_manager.h"
#include "sensor_registry.h"
#include "hardware_pins.h"
#include "mqtt_manager.h"
#include "crypto.h"
#include "downlink.h"
#include "picture_token.h"
#include "duty_cycle.h"
#include "ha_discovery.h"
#include "smoke_packet.h"
#include "portal_util.h"     // hostOnly, jsonGetString, jsonGetInt
#include "ota_update.h"
#include "alarm_engine.h"
#include "e2e_crypto.h"
#include "cloud_client.h"
#include "net_link.h"
#include <WiFi.h>
#include <GuardedWebServer.h>   // not the core's <WebServer.h>: bounded run time per request (lib/GuardedWebServer)
#include <ESPmDNS.h>
#include <DNSServer.h>
#include "radio_task.h"
#include "esp_wifi.h"
#include <mbedtls/base64.h>
#include <atomic>

static GuardedWebServer s_server(80);
static DNSServer s_dnsServer;
static bool s_isApMode = false;
static std::atomic<bool> s_gotIpEvent{false};
static std::atomic<bool> s_staDisconnectedEvent{false};
static std::atomic<uint8_t> s_staDisconnectReason{0};
static bool s_rebootPending = false;
static unsigned long s_rebootSince = 0;
static unsigned long s_rebootDelayMs = 0;

static void scheduleReboot(unsigned long delayMs) {
    s_rebootPending = true;
    s_rebootSince = millis();
    s_rebootDelayMs = delayMs;
}
static int s_cachedRssi = -100;
static uint8_t s_cachedMarc = 0;
static uint32_t s_cachedPackets = 0;

// The portal page (INDEX_HTML, PROGMEM) lives in web/index.html; web/gen_index_html.py generates this
// header from it before every build (PlatformIO pre-script, run_cppcheck.sh).
#include "generated/index_html.h"

// Captive Portal helper
static bool isCaptivePortalRequest() {
    String host = s_server.hostHeader();
    if (host.length() == 0) return false;
    if (s_isApMode && host != "192.168.4.1" && host != "verisure-gateway.local") {
        return true;
    }
    return false;
}

static String jsonEscape(const String& in) {
    String out;
    out.reserve(in.length() + 8);
    for (unsigned i = 0; i < in.length(); i++) {
        char c = in[i];
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if ((unsigned char)c < 0x20) { char b[7]; snprintf(b, sizeof(b), "\\u%04x", c); out += b; }
        else out += c;
    }
    return out;
}

/* ============================================================================
 * Access control
 * ============================================================================
 * - Host check: the Host header must name the gateway (its IP or verisure-gateway[.local]), so
 *   a DNS-rebinding page cannot reach the API under its own name.
 * - Password: HTTP Basic auth (any user name) against the portal password, whose salted hash
 *   is in NVS. Without one the API only works in the setup access point (first setup, which
 *   sets it); outside it the page shows how to set one (serial: portalpass <password>).
 *   The access point gets no such trust while Ethernet has an address (a request could then come
 *   from the LAN), nor for a request that arrived on another address than the access point's.
 *   Five wrong passwords in a row lock the check for 30 s.
 * - CSRF: state-changing requests must be POST with the header X-Gateway: 1 (a cross-site page
 *   cannot add it without a CORS preflight, which is never answered) and, if the browser sends
 *   an Origin, it must be this host.
 * Basic auth over plain HTTP can be read by anyone on the same network: see SECURITY.md. */
enum Access { ACCESS_PUBLIC, ACCESS_READ, ACCESS_WRITE };

static const char* COLLECT_HEADERS[] = {"Authorization", "Origin", "X-Gateway", "X-OTA-MD5"};
// Wrong passwords are counted per client IP: 5 within 10 min lock that client for 30 s. A login
// by another client (the owner's open page polls every 2 s) does not reset an attacker's count,
// and one client cannot lock out the others. Times use millis() differences (wrap-safe).
#define AUTH_SLOTS      8
#define AUTH_MAX_FAILS  5
#define AUTH_LOCK_MS    30000UL
#define AUTH_WINDOW_MS  600000UL
struct AuthFailSlot {
    uint32_t ip;
    uint8_t fails;
    bool locked;
    unsigned long since;    // start of the failure window, or of the lock
};
static AuthFailSlot s_authSlots[AUTH_SLOTS];

static AuthFailSlot* authSlot(IPAddress ip) {
    uint32_t a = (uint32_t)ip;
    AuthFailSlot* freeSlot = nullptr;
    AuthFailSlot* victim = nullptr;
    for (auto& s : s_authSlots) {
        if (s.ip == a) return &s;
        if (!s.locked && s.fails == 0) {
            if (!freeSlot) freeSlot = &s;
        } else if (!s.locked && (!victim || millis() - s.since > millis() - victim->since)) {
            victim = &s;                      // the oldest unlocked failure window
        }
    }
    // a free slot, else the oldest unlocked one; a lock is only dropped if all 8 slots are locked
    AuthFailSlot* r = freeSlot ? freeSlot : (victim ? victim : &s_authSlots[0]);
    r->ip = a;
    r->fails = 0;
    r->locked = false;
    r->since = millis();
    return r;
}

static bool hostAllowed() {
    String h = hostOnly(s_server.hostHeader());
    if (h.length() == 0) return true;         // HTTP/1.0 client without Host (not a browser)
    if (h == "verisure-gateway.local" || h == "verisure-gateway") return true;
    if (s_isApMode && h == WiFi.softAPIP().toString()) return true;
    return netIsUp() && h == netLocalIp().toString();
}

static bool originAllowed() {
    String o = s_server.header("Origin");
    if (o.length() == 0) return true;         // not sent by every client; X-Gateway still applies
    int p = o.indexOf("://");
    if (p < 0) return false;
    return hostOnly(o.substring(p + 3)) == hostOnly(s_server.hostHeader());
}

static bool passwordFromHeader() {
    String a = s_server.header("Authorization");
    if (!a.startsWith("Basic ")) return false;
    String b64 = a.substring(6);
    b64.trim();
    unsigned char dec[160];
    size_t n = 0;
    if (b64.length() > 200 ||
        mbedtls_base64_decode(dec, sizeof(dec) - 1, &n, (const unsigned char*)b64.c_str(), b64.length()) != 0)
        return false;
    dec[n] = 0;
    char* colon = strchr((char*)dec, ':');
    bool ok = colon && ConfigManager::checkPortalPassword(colon + 1);
    memset(dec, 0, sizeof(dec));
    return ok;
}

/* /api/ota checks access when the body starts, before the upload is read; its reply can only be
 * sent after the body, so authorize() then keeps the reply here instead of sending it. */
static bool s_deferReply = false;
static int s_deferredCode = 0;
static const char* s_deferredBody = "";
static bool s_deferredAuthHeader = false;

static void authReply(int code, const char* body, bool authHeader = false) {
    if (s_deferReply) {
        s_deferredCode = code;
        s_deferredBody = body;
        s_deferredAuthHeader = authHeader;
        return;
    }
    if (authHeader) s_server.sendHeader("WWW-Authenticate", "Basic realm=\"Verisure Gateway\", charset=\"UTF-8\"");
    s_server.send(code, "application/json", body);
}

/** @return true if the request may go on; otherwise the error reply has been sent (or deferred). */
static bool authorize(Access access) {
    if (!hostAllowed()) {
        authReply(403, "{\"error\":\"bad_host\"}");
        return false;
    }
    if (access == ACCESS_WRITE && (s_server.header("X-Gateway") != "1" || !originAllowed())) {
        authReply(403, "{\"error\":\"csrf\",\"message\":\"POST with the header X-Gateway: 1 from this host\"}");
        return false;
    }
    if (access == ACCESS_PUBLIC) return true;
    if (!ConfigManager::hasPortalPassword()) {
        // first setup in the setup access point, only for a request that came in on it
        if (s_isApMode && !netEthHasIp() && s_server.client().localIP() == WiFi.softAPIP()) return true;
        authReply(403,
                  "{\"error\":\"no_portal_password\",\"message\":\"No web portal password is set. Set one on the "
                  "gateway's serial console (portalpass <password>) or in the setup access point.\"}");
        return false;
    }
    AuthFailSlot* slot = authSlot(s_server.client().remoteIP());
    if (slot->locked) {
        if (millis() - slot->since < AUTH_LOCK_MS) {
            authReply(429, "{\"error\":\"locked\",\"message\":\"Too many wrong passwords, wait 30 s\"}");
            return false;
        }
        slot->locked = false;                 // lock over: start counting again
        slot->fails = 0;
    }
    if (passwordFromHeader()) {
        slot->fails = 0;                      // only this client's count; others keep theirs
        return true;
    }
    if (s_server.header("Authorization").length()) {
        if (slot->fails == 0 || millis() - slot->since > AUTH_WINDOW_MS) {
            slot->fails = 0;
            slot->since = millis();           // a new window of failures
        }
        if (++slot->fails >= AUTH_MAX_FAILS) {
            slot->locked = true;
            slot->since = millis();
            Serial.printf("[WebPortal] %u wrong portal passwords from %s: locked for 30 s\n",
                          (unsigned)AUTH_MAX_FAILS, s_server.client().remoteIP().toString().c_str());
        }
    }
    authReply(401, "{\"error\":\"auth\"}", true);
    return false;
}

static void handleRoot() {
    if (isCaptivePortalRequest()) {
        s_server.sendHeader("Location", "http://192.168.4.1/", true);
        s_server.send(302, "text/plain", "");
        return;
    }
    // without a password the static page is shown (it explains how to set one); the API stays shut
    if (!authorize(ConfigManager::hasPortalPassword() ? ACCESS_READ : ACCESS_PUBLIC)) return;
    s_server.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
}

/** GET /api/replay?id=XXXXXXXX: the device's last accepted persistent counter (not secret; the
 *  door sensor's build script starts a reflashed sensor above it). */
static void handleApiReplay() {
    if (!authorize(ACCESS_PUBLIC)) return;
    String id = s_server.arg("id");
    bool valid = id.length() == 8;
    for (unsigned i = 0; valid && i < 8; i++) valid = isalnum((unsigned char)id[i]);
    if (!valid) {
        s_server.send(400, "application/json", "{\"error\":\"id must be 8 letters/digits\"}");
        return;
    }
    uint32_t ctr = 0;
    bool ok = cryptoReplayFloor(id.c_str(), &ctr);
    String json = "{\"id\":\"" + id + "\",\"known\":" +
                  String(ok ? "true" : "false") + ",\"counter\":" + String((unsigned long)ctr) + "}";
    s_server.send(200, "application/json", json);
}

static void handleApiStatus() {
    if (!authorize(ACCESS_READ)) return;
    const GatewayConfig& cfg = ConfigManager::get();
    unsigned long now = millis();

    String json;
    json.reserve(4096);
    json += "{";
    json += "\"wifi\":{";
    json += "\"mode\":\"" + String(s_isApMode ? "AP" : "STA") + "\",";
    json += "\"connected\":" + String((WiFi.status() == WL_CONNECTED) ? "true" : "false") + ",";
    json += "\"ssid\":\"" + jsonEscape(s_isApMode ? "Verisure-Gateway" : cfg.wifiSsid) + "\",";
    json += "\"ip\":\"" + (s_isApMode ? WiFi.softAPIP().toString() : WiFi.localIP().toString()) + "\",";
    json += "\"rssi\":" + String(s_isApMode ? 0 : WiFi.RSSI()) + "},";

    const char* link = netOnEthernet() ? "ethernet" : s_isApMode ? "ap" : netIsUp() ? "wifi" : "none";
    json += "\"net\":{\"link\":\"" + String(link) + "\",";
    json += "\"ip\":\"" + (strcmp(link, "none") ? webPortalGetIp() : String("")) + "\"},";

    json += "\"radio\":{";
    json += "\"rssi\":" + String(s_cachedRssi) + ",";
    json += "\"marcstate\":\"0x" + String(s_cachedMarc, HEX) + "\",";
    json += "\"total_packets\":" + String(s_cachedPackets) + "},";

    json += "\"radio_diag\":{";   // radio task counters since boot (radio_task.h)
    radioDiagAppendJson(json, 0);
    json += "},";

    json += "\"radio_diag2\":{";
    radioDiagAppendJson(json, 1);
    json += "},";

    PchCamStats pchCams[IMG_MAX_CAMERAS];
    int nPchCams = imageReceiverPchGetStats(pchCams, IMG_MAX_CAMERAS);
    uint32_t totalPchChunks = 0, totalMainChunks = 0;
    for (int i = 0; i < nPchCams; i++) {
        totalPchChunks += pchCams[i].pchChunks;
        totalMainChunks += pchCams[i].mainChunks;
    }
    json += "\"pch\":{";
    json += "\"enabled\":" + String(cfg.pchEnabled ? "true" : "false") + ",";
    json += "\"online\":" + String(g_radioStatus2.online ? "true" : "false") + ",";
    json += "\"mode\":\"" + String(radioIsCalMode() ? "cal" : "pch") + "\",";
    json += "\"freq_offset2\":" + String((int)cfg.freqOffset2) + ",";
    json += "\"rssi\":" + String((int)g_radioStatus2.rssiDbm) + ",";
    json += "\"marcstate\":\"0x" + String(g_radioStatus2.marcState, HEX) + "\",";
    json += "\"pch_chunks\":" + String(totalPchChunks) + ",";
    json += "\"main_chunks\":" + String(totalMainChunks) + ",";
    json += "\"cameras\":[";
    for (int i = 0; i < nPchCams; i++) {
        if (i > 0) json += ",";
        json += "{\"id\":\"" + String(pchCams[i].deviceId) + "\",";
        json += "\"pch_chunks\":" + String(pchCams[i].pchChunks) + ",";
        json += "\"main_chunks\":" + String(pchCams[i].mainChunks) + ",";
        json += "\"misses\":" + String((unsigned)pchCams[i].misses) + ",";
        json += "\"suppressed\":" + String(pchCams[i].suppressed ? "true" : "false") + ",";
        json += "\"suppress_rem_sec\":" + String(pchCams[i].suppressRemSec) + "}";
    }
    json += "]},";

    PicTokenStatus tok;
    pictureTokenGetStatus((uint32_t)now, &tok);
    const char* tokState = (tok.state == PIC_TOK_HELD) ? "held"
                         : (tok.state == PIC_TOK_RESERVED) ? "reserved" : "idle";
    json += "\"token\":{";
    json += "\"state\":\"" + String(tokState) + "\",";
    json += "\"holder\":\"" + jsonEscape(tok.holderId) + "\",";
    json += "\"legacy\":" + String(tok.holderLegacy ? "true" : "false") + ",";
    json += "\"hold_ms\":" + String(tok.holdMs) + ",";
    json += "\"lease_rem_ms\":" + String(tok.leaseRemMs) + ",";
    json += "\"queue\":[";
    for (uint8_t i = 0; i < tok.waitCount; i++) {
        if (i > 0) json += ",";
        json += "\"" + jsonEscape(tok.waitIds[i]) + "\"";
    }
    json += "],";
    json += "\"grants\":" + String(tok.grants) + ",";
    json += "\"holds\":" + String(tok.holds) + ",";
    json += "\"releases\":" + String(tok.releases) + ",";
    json += "\"expiries\":" + String(tok.expiries) + ",";
    json += "\"legacy_claims\":" + String(tok.legacyClaims) + "},";

    DutyCycleStatus duty;
    dutyCycleGetStatus((uint32_t)now, &duty);
    json += "\"duty\":{";
    json += "\"gw_tx_1h_ms\":" + String((unsigned long)duty.gwTx1hMs) + ",";
    json += "\"gw_tx_pct_tenths\":" + String((unsigned long)duty.gwTxBudgetPctTenths) + ",";
    json += "\"gw_tx_peak_1h_ms\":" + String((unsigned long)duty.gwTxPeak1hMs) + ",";
    json += "\"gw_tx_over_count\":" + String((unsigned long)duty.gwTxOverBudgetCount) + ",";
    json += "\"gw_tx_over_budget\":" + String(duty.gwTxOverBudget ? "true" : "false") + ",";
    json += "\"gw_tx_packets\":" + String((unsigned long)duty.gwTxPackets) + ",";
    json += "\"gw_tx_total_ms\":" + String((unsigned long)duty.gwTxTotalMs) + ",";
    json += "\"gw_b54_1h_ms\":" + String((unsigned long)duty.gwB54_1hMs) + ",";
    json += "\"gw_b54_pct_tenths\":" + String((unsigned long)duty.gwB54PctTenths) + ",";
    json += "\"gw_b54_packets\":" + String((unsigned long)duty.gwB54Packets) + ",";
    json += "\"fallback_pictures\":" + String((unsigned long)duty.totalFallbackPictures) + ",";
    json += "\"fallback_chunks\":" + String((unsigned long)duty.totalFallbackChunks) + ",";
    json += "\"fallback_airtime_ms\":" + String((unsigned long)duty.totalFallbackAirtimeMs) + ",";
    json += "\"cam_b50_over_count\":" + String((unsigned long)duty.totalCamB50OverBudgetCount) + ",";
    json += "\"any_b50_over_budget\":" + String(duty.anyB50OverBudget ? "true" : "false") + ",";
    json += "\"cur_bucket_age_ms\":" + String((unsigned long)duty.curBucketAgeMs) + ",";
    json += "\"cameras\":[";
    for (uint8_t i = 0; i < duty.cameraCount; i++) {
        const CamDutyStatus& c = duty.cameras[i];
        if (i > 0) json += ",";
        json += "{\"id\":\"" + jsonEscape(c.deviceId) + "\",";
        json += "\"b50_1h_ms\":" + String((unsigned long)c.b50_1hMs) + ",";
        json += "\"b50_pct_tenths\":" + String((unsigned long)c.b50BudgetPctTenths) + ",";
        json += "\"b50_peak_1h_ms\":" + String((unsigned long)c.b50Peak1hMs) + ",";
        json += "\"b50_over\":" + String(c.b50OverBudget ? "true" : "false") + ",";
        json += "\"b50_over_count\":" + String((unsigned long)c.b50OverBudgetCount) + ",";
        json += "\"b54_1h_ms\":" + String((unsigned long)c.b54_1hMs) + ",";
        json += "\"b54_pct_tenths\":" + String((unsigned long)c.b54BudgetPctTenths) + ",";
        json += "\"b54_peak_1h_ms\":" + String((unsigned long)c.b54Peak1hMs) + ",";
        json += "\"b54_over\":" + String(c.b54OverBudget ? "true" : "false") + ",";
        json += "\"b54_over_count\":" + String((unsigned long)c.b54OverBudgetCount) + ",";
        json += "\"pkt24\":" + String((unsigned long)c.pkt24Count) + ",";
        json += "\"pch_chunks\":" + String((unsigned long)c.pchChunks) + ",";
        json += "\"fallback_chunks\":" + String((unsigned long)c.fallbackChunks) + ",";
        json += "\"fallback_pictures\":" + String((unsigned long)c.fallbackPictures) + ",";
        json += "\"fallback_ms\":" + String((unsigned long)c.fallbackAirtimeMs) + "}";
    }
    json += "]},";

    json += "\"diag\":{";       // counters since boot (gateway_diag.h)
    gatewayDiagAppendJson(json, gatewayDiagSample());
    json += "},";

    const UpsStatus ups = upsGetStatus();
    if (ups.present) {          // left out without a UPS (ups_monitor.h)
        json += "\"ups\":{\"input_mv\":" + String((int)ups.mainsMv) + ",";
        upsAppendJson(json, ups);
        json += "},";
    }

    json += "\"mqtt\":{";
    json += "\"connected\":" + String(mqttIsConnected() ? "true" : "false") + ",";
    json += "\"status\":\"" + jsonEscape(mqttGetStatusString()) + "\"},";

    json += "\"config\":{";
    json += "\"wifi_ssid\":\"" + jsonEscape(cfg.wifiSsid) + "\",";
    json += "\"mqtt_host\":\"" + jsonEscape(cfg.mqttHost) + "\",";
    json += "\"mqtt_port\":" + String(cfg.mqttPort) + ",";
    json += "\"mqtt_user\":\"" + jsonEscape(cfg.mqttUser) + "\",";
    json += "\"mqtt_topic\":\"" + jsonEscape(cfg.mqttTopic) + "\",";
    // The master key is never sent back to the browser, only whether one is set.
    json += "\"master_key_set\":" + String(cfg.masterKeyHex[0] ? "true" : "false") + ",";
    json += "\"master_key_example\":" + String(ConfigManager::masterKeyIsExample() ? "true" : "false") + ",";
    json += "\"portal_password_set\":" + String(ConfigManager::hasPortalPassword() ? "true" : "false") + "},";

    json += "\"firmware\":{\"md5\":\"" + otaFirmwareMd5() + "\",\"partition\":\"" + otaRunningPartition() +
            "\",\"state\":\"" + otaAppState() + "\"},";
    json += "\"armed\":" + String(downlinkArmed() ? "true" : "false") + ",";
    {
        AlarmStatus ast = {};
        alarmEngineGetStatus((uint32_t)now, &ast);
        json += "\"alarm_state\":\"" + String(alarmStateName(ast.state)) + "\",";
        json += "\"alarm_mode\":\"" + String(alarmModeName(ast.mode)) + "\",";
        json += "\"alarm_remaining_sec\":" + String((unsigned)ast.remainingSec) + ",";
        json += "\"alarm_siren_active\":" + String(ast.sirenActive ? "true" : "false") + ",";
        json += "\"alarm_locked_out\":" + String(ast.lockedOut ? "true" : "false") + ",";
        json += "\"alarm_user_count\":" + String((unsigned)ast.userCount) + ",";
    }
    json += "\"sensors\":[";
    int count = sensorRegistryGetCount();
    for (int i = 0; i < count; i++) {
        const SensorRecord* rec = sensorRegistryGetByIndex(i);
        if (!rec) continue;
        if (i > 0) json += ",";
        unsigned long ageSec = (now >= rec->lastSeenMs) ? (now - rec->lastSeenMs) / 1000 : 0;
        json += "{";
        json += "\"id\":\"" + String(rec->lastTelem.deviceId) + "\",";
        json += "\"camera\":" + String(haIsMotionCameraSensor(rec->lastTelem.deviceId) ? "true" : "false") + ",";
        json += "\"siren\":" + String(haIsSirenSensor(rec->lastTelem.deviceId) ? "true" : "false") + ",";
        json += "\"smoke\":" + String(rec->lastTelem.isSmoke ? "true" : "false") + ",";
        json += "\"svk\":" + String(rec->lastTelem.isSvk ? "true" : "false") + ",";
        if (rec->lastTelem.isSmoke) {
            json += "\"smoke_status\":" + String(rec->lastTelem.smokeStatus) + ",";
            json += "\"smoke_fast_wake\":" + String(downlinkGetSmokeFastWake(rec->lastTelem.deviceId) ? "true" : "false") + ",";
            json += "\"smoke_language\":\"" + String(haSmokeLanguageName(downlinkGetSmokeLanguage(rec->lastTelem.deviceId))) + "\",";
        }
        if (rec->hasTemp) {
            char tbuf[12];
            snprintf(tbuf, sizeof(tbuf), "%.1f", rec->tempC);
            json += "\"temperature_c\":" + String(tbuf) + ",";
        }
        if (rec->lastTelem.hasHumidity) json += "\"humidity_pct\":" + String(rec->lastTelem.humidityPct) + ",";
        json += "\"seq\":" + String(rec->lastTelem.counter) + ",";
        json += "\"magnet\":" + String(rec->lastTelem.isOpen ? "true" : "false") + ",";
        json += "\"shock\":" + String(rec->lastTelem.isShock ? "true" : "false") + ",";
        json += "\"button\":" + String(rec->lastTelem.isButton ? "true" : "false") + ",";
        json += "\"power_on\":" + String(rec->lastTelem.isPowerOn ? "true" : "false") + ",";
        json += "\"low_battery\":" + String(rec->lastTelem.isLowBatt ? "true" : "false") + ",";
        if (rec->lastTelem.isSvk && rec->lastTelem.batteryMv == 0) {
            json += "\"battery_mv\":null,\"battery_pct\":null,";   // GW-SVK: unknown after a warm reset
        } else {
            json += "\"battery_mv\":" + String(rec->lastTelem.batteryMv) + ",";
            json += "\"battery_pct\":" + String(rec->lastTelem.batteryPct) + ",";
        }
        json += "\"rssi\":" + String(rec->lastTelem.rssi) + ",";
        json += "\"lqi\":" + String(rec->lastTelem.lqi) + ",";
        json += "\"p0\":" + String(rec->lastTelem.rawP0) + ",";
        json += "\"p1\":" + String(rec->lastTelem.rawP1) + ",";
        json += "\"p2\":" + String(rec->lastTelem.rawP2) + ",";
        json += "\"rst\":" + String(rec->lastTelem.rawRst) + ",";
        json += "\"last_seen_sec\":" + String(ageSec) + ",";
        json += "\"packets\":" + String(rec->packetCount);
        json += "}";
    }
    json += "]}";

    s_server.send(200, "application/json", json);
}

static void handleApiRadio() {
    if (!authorize(ACCESS_READ)) return;
    // cached by the radio task (it owns the SPI bus): VERSION/PARTNUM from the last init or
    // probe, MARCSTATE from the last sample (at most RADIO_STATUS_INTERVAL_MS old while idle)
    const bool online = g_radioStatus.online;
    const uint8_t ver = g_radioStatus.version;
    const uint8_t part = g_radioStatus.partnum;
    const uint8_t marc = g_radioStatus.marcState;

    String json = "{";
    json += "\"chip_version\":\"0x" + String(ver, HEX) + "\",";
    json += "\"chip_partnum\":\"0x" + String(part, HEX) + "\",";
    json += "\"marcstate\":\"0x" + String(marc, HEX) + "\",";
    json += "\"spi_ok\":" + String((online && (ver == 0x04 || ver == 0x14)) ? "true" : "false") + "}";

    s_server.send(200, "application/json", json);
}

// Asynchronous scan: the first request starts it and gets 202 {"scanning":true}; the page asks
// again until the list is ready (a synchronous scan blocked the loop for ~2-3 s).
static void handleApiScan() {
    if (!authorize(ACCESS_READ)) return;
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_FAILED) {
        WiFi.scanNetworks(true);
        n = WIFI_SCAN_RUNNING;
    }
    if (n == WIFI_SCAN_RUNNING) {
        s_server.send(202, "application/json", "{\"scanning\":true}");
        return;
    }
    String json = "[";
    for (int i = 0; i < n; i++) {
        if (i > 0) json += ",";
        json += "{";
        json += "\"ssid\":\"" + jsonEscape(WiFi.SSID(i)) + "\",";
        json += "\"rssi\":" + String(WiFi.RSSI(i)) + ",";
        json += "\"secure\":" + String((WiFi.encryptionType(i) != WIFI_AUTH_OPEN) ? "true" : "false");
        json += "}";
    }
    json += "]";
    WiFi.scanDelete();
    s_server.send(200, "application/json", json);
}

static void handleApiSave() {
    if (!authorize(ACCESS_WRITE)) return;
    if (!s_server.hasArg("plain")) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"No payload\"}");
        return;
    }

    String body = s_server.arg("plain");

    String ssid = jsonGetString(body, "wifi_ssid");
    String pass = jsonGetString(body, "wifi_pass");
    String host = jsonGetString(body, "mqtt_host");
    long port   = jsonGetInt(body, "mqtt_port", 1883);
    String portalPass = jsonGetString(body, "portal_pass");
    String user = jsonGetString(body, "mqtt_user");
    String mpass= jsonGetString(body, "mqtt_pass");
    String topic= jsonGetString(body, "mqtt_topic");
    String key  = jsonGetString(body, "master_key");

    if (port < 1 || port > 65535) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"MQTT port must be 1..65535\"}");
        return;
    }
    // the first setup must set a portal password; later an empty field keeps it
    if (portalPass.length() || !ConfigManager::hasPortalPassword()) {
        if (portalPass.length() < 8 || portalPass.length() > 64) {
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"The web portal password must be 8-64 characters\"}");
            return;
        }
    }
    uint8_t keyCheck[16];
    if (key.length() && (key.length() != 32 || !ConfigManager::hexToBytes(key.c_str(), keyCheck, 16))) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid Master Key (must be 32 hex characters)\"}");
        return;
    }

    // MQTT first: a rejected topic must leave every setting untouched
    // The passwords are never sent to the browser, so an empty field means "keep the saved one"
    // (a null pass keeps it). Wi-Fi: a new SSID with an empty field is an open network.
    if (!ConfigManager::setMqtt(host.c_str(), (uint16_t)port, user.c_str(), mpass.length() ? mpass.c_str() : nullptr,
                                topic.length() ? topic.c_str() : "verisure")) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid MQTT topic (allowed: A-Z a-z 0-9 _ - and single '/')\"}");
        return;
    }
    if (ssid.length() > 0) {
        bool sameSsid = ssid == ConfigManager::get().wifiSsid;
        ConfigManager::setWifi(ssid.c_str(), (pass.length() || !sameSsid) ? pass.c_str() : nullptr);
    }

    if (key.length() == 32) {
        if (!ConfigManager::setMasterKeyHex(key.c_str())) {
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid Master Key (must be 32 hex characters)\"}");
            return;
        }
    }

    if (portalPass.length()) ConfigManager::setPortalPassword(portalPass.c_str());
    ConfigManager::save();
    s_server.send(200, "application/json", "{\"ok\":true}");

    scheduleReboot(1500);
}

static void handleApiReboot() {
    if (!authorize(ACCESS_WRITE)) return;
    s_server.send(200, "application/json", "{\"ok\":true}");
    scheduleReboot(1000);
}

static void handleApiReset() {
    if (!authorize(ACCESS_WRITE)) return;
    ConfigManager::resetToDefaults();
    s_server.send(200, "application/json", "{\"ok\":true}");
    scheduleReboot(1000);
}

static const uint8_t S_MINIMAL_JPEG[] = {
    0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0x00, 0x01,
    0x01, 0x01, 0x00, 0x48, 0x00, 0x48, 0x00, 0x00, 0xFF, 0xDB, 0x00, 0x43,
    0x00, 0x03, 0x02, 0x02, 0x03, 0x02, 0x02, 0x03, 0x03, 0x03, 0x03, 0x04,
    0x06, 0x04, 0x04, 0x04, 0x04, 0x04, 0x08, 0x06, 0x06, 0x05, 0x06, 0x09,
    0x08, 0x0A, 0x0A, 0x09, 0x08, 0x09, 0x09, 0x0A, 0x0C, 0x0F, 0x0C, 0x0A,
    0x0B, 0x0E, 0x0B, 0x09, 0x09, 0x0D, 0x11, 0x0D, 0x0E, 0x0F, 0x10, 0x10,
    0x11, 0x10, 0x0A, 0x0C, 0x12, 0x13, 0x12, 0x10, 0x13, 0x0F, 0x10, 0x10,
    0x10, 0xFF, 0xC0, 0x00, 0x0B, 0x08, 0x00, 0x01, 0x00, 0x01, 0x01, 0x01,
    0x11, 0x00, 0xFF, 0xC4, 0x00, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09,
    0xFF, 0xDA, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x3F, 0x00, 0x37, 0xFF, 0xD9
};

// Optional ?id=<camera ID> of the picture endpoints: empty = the camera with the newest picture.
// Answers 400 and returns false for an ID that is not 8 alphanumeric characters.
static bool cameraIdArg(String& devId) {
    if (!s_server.hasArg("id")) {
        devId = "";
        return true;
    }
    devId = s_server.arg("id");
    bool idOk = devId.length() == 8;
    for (unsigned i = 0; idOk && i < devId.length(); i++) idOk = isalnum((unsigned char)devId[i]);
    if (!idOk) s_server.send(400, "text/plain", "Invalid device ID");
    return idOk;
}

static void handleApiCameraJpg() {
    if (!authorize(ACCESS_READ)) return;
    String devId;
    if (!cameraIdArg(devId)) return;
    size_t len = 0;
    uint16_t missing = 0;
    const uint8_t* jpg = imageReceiverJpeg(&len, &missing, s_server.hasArg("id") ? devId.c_str() : nullptr);
    if (!jpg) {
        s_server.send(404, "text/plain", "no picture yet");
        return;
    }
    s_server.sendHeader("X-Missing-Chunks", String(missing));
    s_server.send_P(200, "image/jpeg", (const char*)jpg, len);
}

static void handleApiCameraLargeJpg() {
    if (!authorize(ACCESS_READ)) return;
    String devId;
    if (!cameraIdArg(devId)) return;
    size_t len = 0;
    uint16_t missing = 0;
    const uint8_t* jpg = imageReceiverJpegLarge(&len, &missing, s_server.hasArg("id") ? devId.c_str() : nullptr);
    if (!jpg) {
        s_server.send(404, "text/plain", "no large picture yet");
        return;
    }
    s_server.sendHeader("X-Missing-Chunks", String(missing));
    s_server.send_P(200, "image/jpeg", (const char*)jpg, len);
}

static void handleApiCameraTest() {
    if (!authorize(ACCESS_WRITE)) return;
    if (!s_server.hasArg("id")) {
        s_server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing id (the camera's 8-character ID)\"}");
        return;
    }
    String devId = s_server.arg("id");
    // the ID becomes an MQTT topic level: 8 alphanumeric characters only
    bool idOk = devId.length() == 8;
    for (unsigned i = 0; idOk && i < devId.length(); i++) idOk = isalnum((unsigned char)devId[i]);
    if (!idOk) {
        s_server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"Invalid device ID\"}");
        return;
    }
    bool ok = mqttPublishCameraImage(devId.c_str(), S_MINIMAL_JPEG, sizeof(S_MINIMAL_JPEG));
    if (ok) {
        s_server.send(200, "application/json", "{\"status\":\"ok\",\"published\":true}");
    } else {
        s_server.send(500, "application/json", "{\"status\":\"error\",\"message\":\"MQTT publish failed\"}");
    }
}

// POST /api/picture?id=<camera>&cmd=D1..D6: queue a picture request like MQTT picture/set
static void handleApiPicture() {
    if (!authorize(ACCESS_WRITE)) return;
    String devId = s_server.arg("id");
    String cmd = s_server.arg("cmd");
    bool ok = devId.length() == 8 && haIsMotionCameraSensor(devId.c_str()) && cmd.length() == 2 &&
              cmd[0] == 'D' && cmd[1] >= '1' && cmd[1] <= '6';
    for (unsigned i = 0; ok && i < devId.length(); i++) ok = isalnum((unsigned char)devId[i]);
    if (!ok) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Need id=<camera ID> and cmd=D1..D6\"}");
        return;
    }
    uint8_t c = (uint8_t)(0xD0 + (cmd[1] - '0'));
    if (!downlinkRequestPicture(devId.c_str(), c)) {
        s_server.send(503, "application/json", "{\"ok\":false,\"error\":\"Request table full\"}");
        return;
    }
    Serial.printf("[WebPortal] Picture %s requested for %s\n", cmd.c_str(), devId.c_str());
    s_server.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/siren?id=<siren>&state=ON|OFF[&tone=alarm|ding_dong|chime|double_beep|beep|tone][&duration=0..180]
static void handleApiSiren() {
    if (!authorize(ACCESS_WRITE)) return;
    String devId = s_server.arg("id");
    String state = s_server.arg("state");
    bool ok = devId.length() == 8 && haIsSirenSensor(devId.c_str());
    for (unsigned i = 0; ok && i < devId.length(); i++) ok = isalnum((unsigned char)devId[i]);
    if (!ok || (state != "ON" && state != "OFF")) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Need id=<siren ID> and state=ON|OFF\"}");
        return;
    }

    bool isOn = (state == "ON");
    uint8_t toneId = 0;
    if (s_server.hasArg("tone") && s_server.arg("tone").length() > 0) {
        String tone = s_server.arg("tone");
        static const char* const kTones[] = {
            "alarm", "ding_dong", "chime", "double_beep", "beep", "tone"
        };
        bool matched = false;
        for (uint8_t i = 0; i < (uint8_t)(sizeof(kTones) / sizeof(kTones[0])); i++) {
            if (tone == kTones[i]) {
                toneId = i;
                matched = true;
                break;
            }
        }
        if (!matched) {
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid tone\"}");
            return;
        }
    }

    uint8_t dur = (toneId == 0) ? 60 : 0;
    if (s_server.hasArg("duration") && s_server.arg("duration").length() > 0) {
        String durStr = s_server.arg("duration");
        for (unsigned i = 0; i < durStr.length(); i++) {
            if (!isdigit((unsigned char)durStr[i])) {
                s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid duration\"}");
                return;
            }
        }
        unsigned int rawDur = 0;
        for (unsigned i = 0; i < durStr.length(); i++) {
            rawDur = rawDur * 10U + (unsigned int)(durStr[i] - '0');
            if (rawDur > DOWNLINK_SIREN_MAX_SEC) {
                s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Duration must be 0..180\"}");
                return;
            }
        }
        dur = (uint8_t)rawDur;
    }

    uint8_t effDur = (toneId == 0 && dur == 0) ? 60 : dur;
    if (!downlinkRequestSiren(devId.c_str(), isOn, effDur, toneId)) {
        s_server.send(503, "application/json", "{\"ok\":false,\"error\":\"Request table full\"}");
        return;
    }
    if (downlinkGetSirenFastWake(devId.c_str()) && dutyCycleAllowGwWake((uint32_t)millis())) {
        radioRequestWake(devId.c_str());
    }
    Serial.printf("[WebPortal] Siren %s (%u s, tone %u) requested for %s\n",
                  isOn ? "ON" : "OFF", (unsigned)effDur, (unsigned)toneId, devId.c_str());
    char resp[64];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"duration\":%u,\"tone\":%u}",
             (unsigned)(isOn ? effDur : 0), (unsigned)toneId);
    s_server.send(200, "application/json", resp);
}

static bool parseStrictUint(const String& s, unsigned int minVal, unsigned int maxVal, uint8_t* out) {
    if (s.length() == 0) return false;
    unsigned int val = 0;
    for (unsigned i = 0; i < s.length(); i++) {
        if (!isdigit((unsigned char)s[i])) return false;
        val = val * 10U + (unsigned int)(s[i] - '0');
        if (val > maxVal) return false;
    }
    if (val < minVal) return false;
    *out = (uint8_t)val;
    return true;
}

static uint8_t parseSmokeSound(const String& s) {
    if (s.length() == 0) return 0;
    if (isdigit((unsigned char)s[0])) {
        uint8_t id = 0;
        return parseStrictUint(s, 1, DOWNLINK_SMOKE_MAX_SOUND, &id) ? id : 0;
    }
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
        if (s == kSmokeTones[i].name) return kSmokeTones[i].id;
    }
    return 0;
}

// POST /api/smoke?id=<smoke>&action=play|chirp|stop|language|fast_wake[&sound=...][&repeats=1..60][&interval=1..60][&language=...][&state=ON|OFF]
static void handleApiSmoke() {
    if (!authorize(ACCESS_WRITE)) return;
    String devId = s_server.arg("id");
    String action = s_server.arg("action");
    bool idOk = devId.length() == 8 && !haIsMotionCameraSensor(devId.c_str()) && !haIsSirenSensor(devId.c_str());
    for (unsigned i = 0; idOk && i < devId.length(); i++) idOk = isalnum((unsigned char)devId[i]);
    const bool validAction = (action == "play" || action == "chirp" || action == "stop" ||
                              action == "language" || action == "fast_wake");
    if (!idOk || !validAction) {
        s_server.send(400, "application/json",
                      "{\"ok\":false,\"error\":\"Need id=<smoke ID> and action=play|chirp|stop|language|fast_wake\"}");
        return;
    }
    const SensorRecord* rec = sensorRegistryFind(devId.c_str());
    const bool isConfigAction = (action == "fast_wake" || action == "language");
    const bool eligible = rec ? rec->lastTelem.isSmoke
                              : (isConfigAction || downlinkGetSmokeFastWake(devId.c_str()));
    if (!eligible) {
        s_server.send(400, "application/json",
                      "{\"ok\":false,\"error\":\"Device is not a registered smoke detector\"}");
        return;
    }

    if (action == "play") {
        uint8_t soundId = parseSmokeSound(s_server.arg("sound"));
        if (soundId == 0) {
            s_server.send(400, "application/json",
                          "{\"ok\":false,\"error\":\"Invalid sound (1..14 or tone name)\"}");
            return;
        }
        uint8_t repeats = 1;
        if (s_server.hasArg("repeats") && s_server.arg("repeats").length() > 0) {
            if (!parseStrictUint(s_server.arg("repeats"), 1, DOWNLINK_SMOKE_MAX_REPEATS, &repeats)) {
                s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Repeats must be 1..60\"}");
                return;
            }
        }
        uint8_t intervalSec = 2;
        if (s_server.hasArg("interval") && s_server.arg("interval").length() > 0) {
            if (!parseStrictUint(s_server.arg("interval"), 1, DOWNLINK_SMOKE_MAX_INTERVAL, &intervalSec)) {
                s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Interval must be 1..60\"}");
                return;
            }
        }
        uint8_t lang = DOWNLINK_SMOKE_LANG_CONFIGURED;
        if (s_server.hasArg("language") && s_server.arg("language").length() > 0) {
            if (!haSmokeParseLanguage(s_server.arg("language").c_str(), &lang)) {
                s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid language\"}");
                return;
            }
        }
        if (!downlinkRequestSmokePlay(devId.c_str(), soundId, repeats, intervalSec, lang)) {
            s_server.send(503, "application/json", "{\"ok\":false,\"error\":\"Request table full\"}");
            return;
        }
        if (downlinkGetSmokeFastWake(devId.c_str()) && dutyCycleAllowGwWake((uint32_t)millis())) {
            radioRequestWake(devId.c_str());
        }
        uint8_t effLang = (lang == DOWNLINK_SMOKE_LANG_CONFIGURED) ? downlinkGetSmokeLanguage(devId.c_str()) : lang;
        Serial.printf("[WebPortal] Smoke play sound %u (%ux, %u s, lang %u) requested for %s\n",
                      (unsigned)soundId, (unsigned)repeats, (unsigned)intervalSec, (unsigned)effLang, devId.c_str());
        char resp[128];
        snprintf(resp, sizeof(resp),
                 "{\"ok\":true,\"action\":\"play\",\"sound\":%u,\"repeats\":%u,\"interval\":%u,\"language\":\"%s\"}",
                 (unsigned)soundId, (unsigned)repeats, (unsigned)intervalSec, haSmokeLanguageName(effLang));
        s_server.send(200, "application/json", resp);
        return;
    }

    if (action == "chirp") {
        if (!downlinkRequestSmokePlay(devId.c_str(), 11, 1, 1)) {
            s_server.send(503, "application/json", "{\"ok\":false,\"error\":\"Request table full\"}");
            return;
        }
        if (downlinkGetSmokeFastWake(devId.c_str()) && dutyCycleAllowGwWake((uint32_t)millis())) {
            radioRequestWake(devId.c_str());
        }
        Serial.printf("[WebPortal] Smoke chirp requested for %s\n", devId.c_str());
        s_server.send(200, "application/json",
                      "{\"ok\":true,\"action\":\"chirp\",\"sound\":11,\"repeats\":1,\"interval\":1}");
        return;
    }

    if (action == "stop") {
        smokeCrossRoomMute(devId.c_str());
        if (!downlinkRequestSmokeStop(devId.c_str())) {
            s_server.send(503, "application/json", "{\"ok\":false,\"error\":\"Request table full\"}");
            return;
        }
        if (downlinkGetSmokeFastWake(devId.c_str()) && dutyCycleAllowGwWake((uint32_t)millis())) {
            radioRequestWake(devId.c_str());
        }
        Serial.printf("[WebPortal] Smoke STOP requested for %s\n", devId.c_str());
        s_server.send(200, "application/json", "{\"ok\":true,\"action\":\"stop\"}");
        return;
    }

    if (action == "language") {
        uint8_t lang = DOWNLINK_SMOKE_DEFAULT_LANG;
        if (!s_server.hasArg("language") || !haSmokeParseLanguage(s_server.arg("language").c_str(), &lang)) {
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid language\"}");
            return;
        }
        downlinkSetSmokeLanguage(devId.c_str(), lang);
        Serial.printf("[WebPortal] Smoke %s language=%s (%u)\n",
                      devId.c_str(), haSmokeLanguageName(lang), (unsigned)lang);
        char resp[96];
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"action\":\"language\",\"language\":\"%s\",\"language_id\":%u}",
                 haSmokeLanguageName(lang), (unsigned)lang);
        s_server.send(200, "application/json", resp);
        return;
    }

    // action == "fast_wake"
    String state = s_server.arg("state");
    if (state != "ON" && state != "OFF") {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Need state=ON|OFF\"}");
        return;
    }
    const bool fwOn = (state == "ON");
    downlinkSetSmokeFastWake(devId.c_str(), fwOn);
    if (!fwOn && rec && rec->lastTelem.fastWakeState == 2 && dutyCycleAllowGwWake((uint32_t)millis())) {
        radioRequestWake(devId.c_str());
    }
    Serial.printf("[WebPortal] Smoke %s fast_wake=%s\n", devId.c_str(), fwOn ? "ON" : "OFF");
    char resp[64];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"action\":\"fast_wake\",\"fast_wake\":%s}",
             fwOn ? "true" : "false");
    s_server.send(200, "application/json", resp);
}

static bool jsonGetBool(const String& json, const char* key, bool defaultVal, bool* outValid = nullptr) {
    int p = jsonValueStart(json, key);
    if (p < 0 || p >= (int)json.length()) {
        if (outValid) *outValid = true;
        return defaultVal;
    }
    const char* s = json.c_str() + p;
    auto isDelim = [](char c) { return c == ',' || c == '}' || c == '\0' || isspace((unsigned char)c); };
    if (strncmp(s, "true", 4) == 0 && isDelim(s[4])) {
        if (outValid) *outValid = true;
        return true;
    }
    if (strncmp(s, "false", 5) == 0 && isDelim(s[5])) {
        if (outValid) *outValid = true;
        return false;
    }
    if (s[0] == '1' && isDelim(s[1])) {
        if (outValid) *outValid = true;
        return true;
    }
    if (s[0] == '0' && isDelim(s[1])) {
        if (outValid) *outValid = true;
        return false;
    }
    if (outValid) *outValid = false;
    return defaultVal;
}

static bool isValidAlnumId(const String& s) {
    if (s.length() != 8) return false;
    for (unsigned i = 0; i < 8; i++) {
        if (!isalnum((unsigned char)s[i])) return false;
    }
    return true;
}

static const char* alarmSensorTypeStr(const char* id, bool isSmoke, bool isSvk) {
    if (haIsMotionCameraSensor(id)) return "camera";
    if (haIsSirenSensor(id)) return "siren";
    if (isSmoke) return "smoke";
    if (isSvk) return "svk";
    return "door";
}

static void handleApiAlarmGet() {
    if (!authorize(ACCESS_READ)) return;
    const uint32_t nowMs = (uint32_t)millis();
    AlarmStatus ast = {};
    alarmEngineGetStatus(nowMs, &ast);
    const AlarmConfig acfg = alarmEngineGetConfig();

    String json;
    json.reserve(2048);
    json += "{";
    json += "\"status\":{";
    json += "\"state\":\"" + String(alarmStateName(ast.state)) + "\",";
    json += "\"target_state\":\"" + String(alarmStateName(ast.targetState)) + "\",";
    json += "\"mode\":\"" + String(alarmModeName(ast.mode)) + "\",";
    json += "\"trigger_kind\":\"" + String(alarmTriggerName(ast.triggerKind)) + "\",";
    json += "\"trigger_device\":\"" + jsonEscape(ast.triggerDeviceId) + "\",";
    json += "\"changed_by\":\"" + jsonEscape(ast.changedBy) + "\",";
    json += "\"remaining_sec\":" + String((unsigned)ast.remainingSec) + ",";
    json += "\"siren_active\":" + String(ast.sirenActive ? "true" : "false") + ",";
    json += "\"locked_out\":" + String(ast.lockedOut ? "true" : "false") + ",";
    json += "\"lockout_rem_sec\":" + String((unsigned)ast.lockoutRemSec) + ",";
    json += "\"user_count\":" + String((unsigned)ast.userCount) + "},";

    json += "\"config\":{";
    json += "\"mode\":\"" + String(alarmModeName(acfg.mode)) + "\",";
    json += "\"exit_delay\":" + String((unsigned)acfg.exitDelaySec) + ",";
    json += "\"entry_delay\":" + String((unsigned)acfg.entryDelaySec) + ",";
    json += "\"siren_duration\":" + String((unsigned)acfg.sirenDurationSec) + ",";
    json += "\"auto_rearm\":" + String(acfg.autoRearm ? "true" : "false") + ",";
    json += "\"beep_home\":" + String(acfg.beepDelayHome ? "true" : "false") + ",";
    json += "\"beep_away\":" + String(acfg.beepDelayAway ? "true" : "false") + "},";

    json += "\"zones\":[";
    bool firstZone = true;
    const uint8_t zCount = alarmEngineGetZoneCount();
    for (uint8_t i = 0; i < zCount; i++) {
        AlarmZoneConfig z = {};
        if (!alarmEngineGetZone(i, &z)) continue;
        if (!firstZone) json += ",";
        firstZone = false;
        const SensorRecord* rec = sensorRegistryFind(z.deviceId);
        const char* typ = alarmSensorTypeStr(z.deviceId, rec && rec->lastTelem.isSmoke,
                                             rec && rec->lastTelem.isSvk);
        json += "{\"id\":\"" + jsonEscape(z.deviceId) + "\",";
        json += "\"name\":\"" + jsonEscape(z.name) + "\",";
        json += "\"zone\":\"" + String(alarmZoneName(z.zone)) + "\",";
        json += "\"effective_zone\":\"" + String(alarmZoneName(z.zone)) + "\",";
        json += "\"configured\":true,";
        json += "\"type\":\"" + String(typ) + "\"}";
    }
    const int sCount = sensorRegistryGetCount();
    for (int i = 0; i < sCount; i++) {
        const SensorRecord* rec = sensorRegistryGetByIndex(i);
        if (!rec || !rec->active) continue;
        const char* id = rec->lastTelem.deviceId;
        if (alarmEngineFindZone(id, nullptr)) continue;
        if (!firstZone) json += ",";
        firstZone = false;
        const AlarmZoneType eff = alarmEngineEffectiveZone(
            id, rec->lastTelem.isSmoke, haIsMotionCameraSensor(id),
            haIsSirenSensor(id), rec->lastTelem.isSvk);
        const char* typ = alarmSensorTypeStr(id, rec->lastTelem.isSmoke, rec->lastTelem.isSvk);
        json += "{\"id\":\"" + jsonEscape(id) + "\",";
        json += "\"name\":\"\",";
        json += "\"zone\":\"" + String(alarmZoneName(eff)) + "\",";
        json += "\"effective_zone\":\"" + String(alarmZoneName(eff)) + "\",";
        json += "\"configured\":false,";
        json += "\"type\":\"" + String(typ) + "\"}";
    }
    json += "],";

    json += "\"users\":[";
    bool firstUser = true;
    for (uint8_t slot = 0; slot < MAX_ALARM_USERS; slot++) {
        char uName[25] = {0};
        if (!alarmEngineGetUserName(slot, uName, sizeof(uName))) continue;
        if (!firstUser) json += ",";
        firstUser = false;
        json += "{\"slot\":" + String((unsigned)slot) + ",\"name\":\"" + jsonEscape(uName) + "\"}";
    }
    json += "],";

    json += "\"events\":[";
    const uint8_t evCount = alarmEngineGetEventCount();
    for (uint8_t i = 0; i < evCount; i++) {
        AlarmEvent ev = {};
        if (!alarmEngineGetEvent(i, &ev)) continue;
        if (i > 0) json += ",";
        json += "{\"seq\":" + String((unsigned long)ev.seq) + ",";
        json += "\"uptime_sec\":" + String((unsigned long)ev.uptimeSec) + ",";
        json += "\"type\":\"" + String(alarmEventTypeName(ev.type)) + "\",";
        json += "\"device_id\":\"" + jsonEscape(ev.deviceId) + "\",";
        json += "\"detail\":\"" + jsonEscape(ev.detail) + "\"}";
    }
    json += "]}";

    s_server.send(200, "application/json", json);
}

static void handleApiAlarmPost() {
    if (!authorize(ACCESS_WRITE)) return;
    if (!s_server.hasArg("plain")) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"No payload\"}");
        return;
    }
    String body = s_server.arg("plain");
    String action = jsonGetString(body, "action");
    String pin = jsonGetString(body, "pin");

    AlarmCommand cmd;
    if (action == "arm_home") cmd = ACMD_ARM_HOME;
    else if (action == "arm_away") cmd = ACMD_ARM_AWAY;
    else if (action == "disarm") cmd = ACMD_DISARM;
    else if (action == "silence") cmd = ACMD_SILENCE_SIREN;
    else if (action == "trigger") cmd = ACMD_TRIGGER;
    else {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid action\"}");
        return;
    }

    const uint32_t nowMs = (uint32_t)millis();
    AlarmActions act = {};
    const AlarmCmdResult res = alarmEngineCommand(
        cmd, pin.length() ? pin.c_str() : nullptr, "web", nowMs, &act, true);
    AlarmStatus ast = {};
    alarmEngineGetStatus(nowMs, &ast);

    if (res == ACMD_OK) {
        alarmApplyActions(act);
        char resp[96];
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"state\":\"%s\"}", alarmStateName(ast.state));
        s_server.send(200, "application/json", resp);
        return;
    }
    if (res == ACMD_INVALID_PIN) {
        s_server.send(403, "application/json", "{\"ok\":false,\"error\":\"invalid_pin\"}");
        return;
    }
    if (res == ACMD_LOCKED_OUT) {
        char resp[96];
        snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"locked\",\"lockout_rem_sec\":%u}",
                 (unsigned)ast.lockoutRemSec);
        s_server.send(429, "application/json", resp);
        return;
    }
    if (res == ACMD_EXTERNAL_MODE) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"external_mode\"}");
        return;
    }
    s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"invalid_state\"}");
}

static void handleApiAlarmConfig() {
    if (!authorize(ACCESS_WRITE)) return;
    if (!s_server.hasArg("plain")) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"No payload\"}");
        return;
    }
    String body = s_server.arg("plain");
    AlarmConfig cfg = alarmEngineGetConfig();

    if (jsonValueStart(body, "mode") >= 0) {
        String modeStr = jsonGetString(body, "mode");
        if (!alarmParseMode(modeStr.c_str(), &cfg.mode)) {
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid mode\"}");
            return;
        }
    }
    if (jsonValueStart(body, "exit_delay") >= 0) {
        long v = jsonGetInt(body, "exit_delay", -1);
        if (v < 0 || v > ALARM_MAX_DELAY_SEC) {
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"exit_delay must be 0..180\"}");
            return;
        }
        cfg.exitDelaySec = (uint16_t)v;
    }
    if (jsonValueStart(body, "entry_delay") >= 0) {
        long v = jsonGetInt(body, "entry_delay", -1);
        if (v < 0 || v > ALARM_MAX_DELAY_SEC) {
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"entry_delay must be 0..180\"}");
            return;
        }
        cfg.entryDelaySec = (uint16_t)v;
    }
    if (jsonValueStart(body, "siren_duration") >= 0) {
        long v = jsonGetInt(body, "siren_duration", -1);
        if (v < ALARM_MIN_SIREN_SEC || v > ALARM_MAX_SIREN_SEC) {
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"siren_duration must be 10..180\"}");
            return;
        }
        cfg.sirenDurationSec = (uint8_t)v;
    }
    bool okBool = true;
    cfg.autoRearm = jsonGetBool(body, "auto_rearm", cfg.autoRearm, &okBool);
    if (!okBool) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid auto_rearm\"}");
        return;
    }
    cfg.beepDelayHome = jsonGetBool(body, "beep_home", cfg.beepDelayHome, &okBool);
    if (!okBool) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid beep_home\"}");
        return;
    }
    cfg.beepDelayAway = jsonGetBool(body, "beep_away", cfg.beepDelayAway, &okBool);
    if (!okBool) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid beep_away\"}");
        return;
    }

    if (!alarmEngineSetConfig(cfg)) {
        if (cfg.mode == ALARM_MODE_EXTERNAL && alarmEngineGetConfig().mode != ALARM_MODE_EXTERNAL) {
            s_server.send(409, "application/json",
                          "{\"error\":\"must_disarm_first\",\"message\":\"Disarm the alarm before switching to external mode\"}");
        } else {
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Failed to update config\"}");
        }
        return;
    }
    mqttRepublishAlarmDiscovery();
    s_server.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiAlarmZone() {
    if (!authorize(ACCESS_WRITE)) return;
    if (!s_server.hasArg("plain")) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"No payload\"}");
        return;
    }
    String body = s_server.arg("plain");
    String id = jsonGetString(body, "id");
    if (!isValidAlnumId(id)) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"id must be 8 alphanumeric characters\"}");
        return;
    }
    if (jsonGetBool(body, "remove", false) || jsonGetBool(body, "delete", false)) {
        alarmEngineRemoveZone(id.c_str());
        s_server.send(200, "application/json", "{\"ok\":true}");
        return;
    }
    String zoneStr = jsonGetString(body, "zone");
    AlarmZoneType zt;
    if (!alarmParseZone(zoneStr.c_str(), &zt)) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid zone\"}");
        return;
    }
    String name = jsonGetString(body, "name");
    if (!alarmEngineSetZone(id.c_str(), name.c_str(), zt)) {
        s_server.send(503, "application/json", "{\"ok\":false,\"error\":\"Zone table full\"}");
        return;
    }
    s_server.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiAlarmUser() {
    if (!authorize(ACCESS_WRITE)) return;
    if (!s_server.hasArg("plain")) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"No payload\"}");
        return;
    }
    String body = s_server.arg("plain");
    long slot = jsonGetInt(body, "slot", -1);
    if (slot < 0 || slot >= MAX_ALARM_USERS) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"slot must be 0..7\"}");
        return;
    }
    if (jsonGetBool(body, "delete", false) || jsonGetBool(body, "remove", false)) {
        alarmEngineDeleteUser((uint8_t)slot);
        mqttRepublishAlarmDiscovery();
        s_server.send(200, "application/json", "{\"ok\":true}");
        return;
    }
    String name = jsonGetString(body, "name");
    String pin = jsonGetString(body, "pin");
    if (!alarmEngineSetUser((uint8_t)slot, name.c_str(), pin.c_str())) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"PIN must be 4-8 digits\"}");
        return;
    }
    mqttRepublishAlarmDiscovery();
    s_server.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiE2eStatus() {
    if (!authorize(ACCESS_READ)) return;
    char gwHex[33] = {0};
    e2eGetGatewayIdHex(gwHex);
    const bool pairingActive = e2eIsPairingActive((uint32_t)millis());

    String json;
    json.reserve(512);
    json += "{\"gateway_id\":\"" + String(gwHex) + "\",\"clients\":[";
    bool first = true;
    for (uint8_t slot = 1; slot <= E2E_MAX_CLIENTS; slot++) {
        char cname[25] = {0};
        if (!e2eGetClientName(slot, cname, sizeof(cname))) continue;
        if (!first) json += ",";
        first = false;
        json += "{\"slot\":" + String((unsigned)slot) +
                ",\"name\":\"" + jsonEscape(cname) + "\"" +
                ",\"role\":\"" + String(e2eIsClientAdmin(slot) ? "admin" : "member") + "\"}";
    }
    json += "],\"pairing_active\":" + String(pairingActive ? "true" : "false") + "}";
    s_server.send(200, "application/json", json);
}

static void wpWipe(void* p, size_t n) {
    volatile uint8_t* vp = reinterpret_cast<volatile uint8_t*>(p);
    while (n--) *vp++ = 0;
}

static void handleApiE2ePair() {
    if (!authorize(ACCESS_WRITE)) return;
    if (!s_server.hasArg("plain")) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"No payload\"}");
        return;
    }
    String body = s_server.arg("plain");
    String name = jsonGetString(body, "name");
    String cloudUrl = jsonGetString(body, "cloud_url");
    if (cloudUrl.length() == 0) {
        CloudConfig ccfg = cloudClientGetConfig();
        if (ccfg.url[0] != '\0') {
            if ((ccfg.url[0] == 'w' || ccfg.url[0] == 'W') &&
                (ccfg.url[1] == 's' || ccfg.url[1] == 'S') &&
                (ccfg.url[2] == 's' || ccfg.url[2] == 'S') &&
                ccfg.url[3] == ':' && ccfg.url[4] == '/' && ccfg.url[5] == '/') {
                cloudUrl = String("https://") + String(ccfg.url + 6);
            } else {
                cloudUrl = String(ccfg.url);
            }
        }
        wpWipe(&ccfg, sizeof(ccfg));
    }
    if (cloudUrl.length() == 0 || cloudUrl.length() > 200 || !cloudUrl.startsWith("https://")) {
        s_server.send(400, "application/json",
                      "{\"ok\":false,\"error\":\"invalid_cloud_url\",\"message\":\"cloud_url must start with https://\"}");
        return;
    }

    uint8_t slot = 0;
    char tokHex[33] = {0};
    if (!e2eStartPairing((uint32_t)millis(), name.c_str(), &slot, tokHex, sizeof(tokHex))) {
        s_server.send(503, "application/json", "{\"ok\":false,\"error\":\"All client slots full\"}");
        return;
    }

    char qrJson[512];
    if (!e2eBuildPairingPayload(cloudUrl.c_str(), qrJson, sizeof(qrJson))) {
        volatile uint8_t* tp = reinterpret_cast<volatile uint8_t*>(tokHex);
        for (size_t i = 0; i < sizeof(tokHex); i++) tp[i] = 0;
        e2eCancelPairing();
        s_server.send(500, "application/json", "{\"ok\":false,\"error\":\"Failed to build pairing payload\"}");
        return;
    }
    char resp[640];
    int rn = snprintf(resp, sizeof(resp),
                      "{\"ok\":true,\"slot\":%u,\"expires_sec\":120,\"qr_payload\":%s}",
                      (unsigned)slot, qrJson);
    volatile uint8_t* qp = reinterpret_cast<volatile uint8_t*>(qrJson);
    for (size_t i = 0; i < sizeof(qrJson); i++) qp[i] = 0;
    if (rn < 0 || static_cast<size_t>(rn) >= sizeof(resp)) {
        volatile uint8_t* tp = reinterpret_cast<volatile uint8_t*>(tokHex);
        for (size_t i = 0; i < sizeof(tokHex); i++) tp[i] = 0;
        volatile uint8_t* rp = reinterpret_cast<volatile uint8_t*>(resp);
        for (size_t i = 0; i < sizeof(resp); i++) rp[i] = 0;
        e2eCancelPairing();
        s_server.send(500, "application/json", "{\"ok\":false,\"error\":\"Payload overflow\"}");
        return;
    }
    cloudClientNotifyPairingOpen(slot, tokHex);
    {
        volatile uint8_t* tp = reinterpret_cast<volatile uint8_t*>(tokHex);
        for (size_t i = 0; i < sizeof(tokHex); i++) tp[i] = 0;
    }
    s_server.send(200, "application/json", resp);
    volatile uint8_t* rp = reinterpret_cast<volatile uint8_t*>(resp);
    for (size_t i = 0; i < sizeof(resp); i++) rp[i] = 0;
}

static void handleApiE2eRevoke() {
    if (!authorize(ACCESS_WRITE)) return;
    if (!s_server.hasArg("plain")) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"No payload\"}");
        return;
    }
    String body = s_server.arg("plain");
    long slot = jsonGetInt(body, "slot", -1);
    if (slot < 1 || slot > E2E_MAX_CLIENTS) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"slot must be 1..8\"}");
        return;
    }
    if (!e2eRevokeClient((uint8_t)slot)) {
        s_server.send(404, "application/json", "{\"ok\":false,\"error\":\"Client slot not active\"}");
        return;
    }
    cloudClientNotifyRevoke((uint8_t)slot);
    cloudClientBroadcastRekey();
    s_server.send(200, "application/json", "{\"ok\":true}");
}

static void handleApiCloudGet() {
    if (!authorize(ACCESS_READ)) return;
    CloudStatus st = {};
    cloudClientGetStatus(&st);

    String json;
    json.reserve(320);
    json += "{";
    json += "\"enabled\":" + String(st.enabled ? "true" : "false") + ",";
    json += "\"configured\":" + String(st.configured ? "true" : "false") + ",";
    json += "\"connected\":" + String(st.connected ? "true" : "false") + ",";
    json += "\"prov_secret_set\":" + String(st.provSecretSet ? "true" : "false") + ",";
    json += "\"url\":\"" + jsonEscape(st.url) + "\",";
    json += "\"last_error\":\"" + jsonEscape(st.lastError) + "\",";
    json += "\"tx_count\":" + String((unsigned long)st.txCount) + ",";
    json += "\"rx_count\":" + String((unsigned long)st.rxCount) + ",";
    json += "\"reconnect_count\":" + String((unsigned long)st.reconnectCount) + ",";
    json += "\"last_connect_uptime_sec\":" + String((unsigned long)st.lastConnectUptimeSec);
    json += "}";
    s_server.send(200, "application/json", json);
}

static void handleApiCloudPost() {
    if (!authorize(ACCESS_WRITE)) return;
    if (!s_server.hasArg("plain")) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"No payload\"}");
        return;
    }
    String body = s_server.arg("plain");
    CloudConfig cfg = cloudClientGetConfig();

    if (jsonValueStart(body, "url") >= 0) {
        String u = jsonGetString(body, "url");
        if (u.length() > CLOUD_MAX_URL_LEN) {
            wpWipe(&cfg, sizeof(cfg));
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"URL too long\"}");
            return;
        }
        snprintf(cfg.url, sizeof(cfg.url), "%s", u.c_str());
    }
    if (jsonValueStart(body, "provision_secret") >= 0) {
        String s = jsonGetString(body, "provision_secret");
        if (s.length() > CLOUD_PROV_SECRET_MAX_LEN) {
            wpWipe(&cfg, sizeof(cfg));
            s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Provision secret too long\"}");
            return;
        }
        snprintf(cfg.provSecret, sizeof(cfg.provSecret), "%s", s.c_str());
    }
    bool okBool = true;
    cfg.enabled = jsonGetBool(body, "enabled", cfg.enabled, &okBool);
    if (!okBool) {
        wpWipe(&cfg, sizeof(cfg));
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid enabled\"}");
        return;
    }

    const bool saved = cloudClientSetConfig(cfg);
    wpWipe(&cfg, sizeof(cfg));
    if (!saved) {
        s_server.send(400, "application/json",
                      "{\"ok\":false,\"error\":\"invalid_cloud_config\",\"message\":\"URL must start with https:// or wss://\"}");
        return;
    }
    s_server.send(200, "application/json", "{\"ok\":true}");
}

/* POST /api/ota: firmware update. The image is the raw request body (Content-Type
 * application/octet-stream, Content-Length required), optional header X-OTA-MD5: <32 hex>.
 * The GuardedWebServer hands the body over in ~1.4 kB pieces (handleApiOtaBody) and calls
 * handleApiOta after the last one. Access is checked on the first piece, before anything is
 * written; a refused upload is answered at once and its connection closed. A dropped, stalled
 * (a piece not complete within 3 s) or too slow connection aborts the update. The running
 * firmware stays in every error case. The whole upload blocks loop(), so nothing in here (or in
 * the web server's wait loops) may block longer than the 5 s loop watchdog without feeding it,
 * and nothing may publish to MQTT: the radio task keeps queueing frames meanwhile (256 entries)
 * and loop() handles them after the upload (when it failed; a successful one reboots). */
static bool s_otaBody = false;          // this request's body came as a raw stream
static bool s_otaAllowed = false;
static bool s_otaReplied = false;       // refused at the start: reply sent, connection closed

/* A refused upload is answered at once and its connection closed, so the WebServer stops
 * reading the body: otherwise a client announcing a huge Content-Length and sending a byte every
 * few seconds would hold handleClient() (and so MQTT, Wi-Fi reconnect, the CLI) indefinitely,
 * without any password (review 2026-11-19). */
static void otaRefuse(int code, const String& body) {
    s_server.send(code, "application/json", body);
    s_otaReplied = true;
    s_otaAllowed = false;
    s_server.client().stop();
}

static void handleApiOtaBody() {
    if (!s_server.hasRaw()) return;     // multipart form: refused in handleApiOta
    HTTPRaw& raw = s_server.raw();
    switch (raw.status) {
        case RAW_START:
            // The web server gives a piece 3 s (GWS_RAW_PIECE_MS) to arrive completely and feeds the
            // loop watchdog while it waits, so a stalled or trickling client ends in RAW_ABORTED.
            s_otaBody = true;
            s_otaReplied = false;
            s_deferReply = true;
            s_otaAllowed = authorize(ACCESS_WRITE);
            s_deferReply = false;
            if (!s_otaAllowed) {
                authReply(s_deferredCode, s_deferredBody, s_deferredAuthHeader);
                s_otaReplied = true;
                s_server.client().stop();
            } else if (s_isApMode) {
                // in the setup AP (maybe without a portal password yet) no update: it also
                // could not be confirmed there (no station Wi-Fi) and would be rolled back
                otaRefuse(403, "{\"ok\":false,\"error\":\"No firmware update in the setup access point\"}");
            } else if (s_rebootPending) {
                // an update was just activated: a second one would overwrite the selected slot
                otaRefuse(409, "{\"ok\":false,\"error\":\"Rebooting into the new firmware, try again afterwards\"}");
            } else if (!otaBegin((size_t)max(0, s_server.clientContentLength()), s_server.header("X-OTA-MD5").c_str())) {
                otaRefuse(400, "{\"ok\":false,\"error\":\"" + jsonEscape(otaError()) + "\"}");
            }
            break;
        case RAW_WRITE:
            if (s_otaAllowed) otaWrite(raw.buf, raw.currentSize);
            break;
        case RAW_END:
            break;
        case RAW_ABORTED:               // connection lost (or closed by otaRefuse): nothing activated
            if (s_otaAllowed) otaAbort();
            s_otaBody = false;
            s_otaAllowed = false;
            s_otaReplied = false;
            break;
    }
    // the upload blocks loop() until it is complete: feed the loop task watchdog for every piece
    // (the OTA path must never be killed by it). Nothing else happens here: no radio frame
    // handling (it publishes to MQTT and prints, which can block), see the comment above.
    feedLoopWDT();
}

static void handleApiOta() {
    if (!s_otaBody) {
        if (!authorize(ACCESS_WRITE)) return;
        s_server.send(415, "application/json", "{\"ok\":false,\"error\":\"Send the image as the raw request body (Content-Type: application/octet-stream)\"}");
        return;
    }
    s_otaBody = false;
    if (s_otaReplied) {                 // already answered at the start
        s_otaReplied = false;
        return;
    }
    if (!s_otaAllowed) {
        authReply(s_deferredCode, s_deferredBody, s_deferredAuthHeader);
        return;
    }
    s_otaAllowed = false;
    feedLoopWDT();   // otaFinish(): MD5 check and esp_ota_set_boot_partition() verifying the whole image
    const bool otaOk = otaFinish();
    feedLoopWDT();
    if (!otaOk) {
        s_server.send(400, "application/json", "{\"ok\":false,\"error\":\"" + jsonEscape(otaError()) + "\"}");
        return;
    }
    s_server.send(200, "application/json", "{\"ok\":true,\"message\":\"Firmware written and verified, rebooting\"}");
    scheduleReboot(1500);
}

/** Start the setup access point and its captive portal DNS. */
static void startSetupAp() {
    WiFi.mode(WIFI_AP);
    // every gateway has its own AP password (see ConfigManager::apPassword): with a common
    // one, anyone who recorded the setup could read the settings typed on the page
    char apPass[64];
    ConfigManager::apPassword(apPass);
    WiFi.softAP("Verisure-Gateway", apPass);
    s_dnsServer.start(53, "*", WiFi.softAPIP());
    s_isApMode = true;
    Serial.printf("[Wi-Fi] AP started! IP: %s (Password: %s)\n", WiFi.softAPIP().toString().c_str(), apPass);
    memset(apPass, 0, sizeof(apPass));
}

void webPortalInit() {
    sensorRegistryInit();
    otaInit();
    ConfigManager::begin();
    const GatewayConfig& cfg = ConfigManager::get();

    WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info) {
        if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
            s_gotIpEvent.store(true, std::memory_order_release);
        } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
            s_staDisconnectReason.store(info.wifi_sta_disconnected.reason, std::memory_order_relaxed);
            s_staDisconnectedEvent.store(true, std::memory_order_release);
        }
    });

    s_isApMode = false;
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);

    if (cfg.wifiSsid[0]) {
        Serial.printf("[Wi-Fi] Connecting to configured SSID: %s...\n", cfg.wifiSsid);
        WiFi.begin(cfg.wifiSsid, cfg.wifiPass);   // returns at once; setup() waits up to 8 s
    } else {
        Serial.println("[Wi-Fi] No Wi-Fi SSID configured. Starting Access Point 'Verisure-Gateway'...");
        startSetupAp();
    }
    netLinkInit();   // Ethernet, on boards that have it

    // Web routes (access rules: authorize())
    s_server.collectHeaders(COLLECT_HEADERS, sizeof(COLLECT_HEADERS) / sizeof(COLLECT_HEADERS[0]));
    s_server.on("/", HTTP_GET, handleRoot);
    s_server.on("/api/status", HTTP_GET, handleApiStatus);
    s_server.on("/api/replay", HTTP_GET, handleApiReplay);
    s_server.on("/api/radio", HTTP_GET, handleApiRadio);
    s_server.on("/api/scan", HTTP_GET, handleApiScan);
    s_server.on("/api/save", HTTP_POST, handleApiSave);
    s_server.on("/api/reboot", HTTP_POST, handleApiReboot);
    s_server.on("/api/reset", HTTP_POST, handleApiReset);
    s_server.on("/api/camera.jpg", HTTP_GET, handleApiCameraJpg);
    s_server.on("/api/camera_large.jpg", HTTP_GET, handleApiCameraLargeJpg);
    s_server.on("/api/camera_test", HTTP_POST, handleApiCameraTest);
    s_server.on("/api/picture", HTTP_POST, handleApiPicture);
    s_server.on("/api/siren", HTTP_POST, handleApiSiren);
    s_server.on("/api/smoke", HTTP_POST, handleApiSmoke);
    s_server.on("/api/alarm", HTTP_GET, handleApiAlarmGet);
    s_server.on("/api/alarm", HTTP_POST, handleApiAlarmPost);
    s_server.on("/api/alarm/config", HTTP_POST, handleApiAlarmConfig);
    s_server.on("/api/alarm/zone", HTTP_POST, handleApiAlarmZone);
    s_server.on("/api/alarm/user", HTTP_POST, handleApiAlarmUser);
    s_server.on("/api/e2e/status", HTTP_GET, handleApiE2eStatus);
    s_server.on("/api/e2e/pair", HTTP_POST, handleApiE2ePair);
    s_server.on("/api/e2e/revoke", HTTP_POST, handleApiE2eRevoke);
    s_server.on("/api/cloud", HTTP_GET, handleApiCloudGet);
    s_server.on("/api/cloud", HTTP_POST, handleApiCloudPost);
    s_server.onRawUpload("/api/ota", HTTP_POST, handleApiOta, handleApiOtaBody);   // the only route exempt from the 3 s request deadline

    // Captive portal probes
    s_server.on("/generate_204", HTTP_GET, handleRoot);
    s_server.on("/hotspot-detect.html", HTTP_GET, handleRoot);
    s_server.on("/ncsi.txt", HTTP_GET, handleRoot);
    s_server.on("/canonical.html", HTTP_GET, handleRoot);
    s_server.onNotFound(handleRoot);

    s_server.begin();
    Serial.println("[WebPortal] HTTP server started on port 80.");
}

void webPortalLoop(int currentRssi, uint8_t marcstate, uint32_t totalPackets) {
    s_cachedRssi = currentRssi;
    s_cachedMarc = marcstate;
    s_cachedPackets = totalPackets;

    static bool wasConnected = false;
    static unsigned long lastAttempt = millis();

    // Link switch (Ethernet boards), before any request is served. Never both links up: lwIP may
    // pick either interface when both are in the same subnet, so the station is on standby
    // (disconnected, radio on for scans) while Ethernet is in use.
    const NetSwitch linkSwitch = netLinkLoop();
    if (linkSwitch == NET_SWITCH_TO_ETH) {
        webPortalOnStaConnected();                 // stops the setup access point
        WiFi.setAutoReconnect(false);
        WiFi.disconnect();
        MDNS.end();
        MDNS.begin("verisure-gateway");
        Serial.printf("[Net] Ethernet: %s (%u Mbit/s), Wi-Fi on standby\n",
                      netLocalIp().toString().c_str(), netEthSpeed());
    } else if (linkSwitch == NET_SWITCH_TO_WIFI) {
        const GatewayConfig& cfg = ConfigManager::get();
        Serial.println("[Net] Ethernet lost, switching to Wi-Fi");
        MDNS.end();
        wasConnected = false;                      // mDNS starts again when the station has an address
        WiFi.setAutoReconnect(true);
        if (cfg.wifiSsid[0]) {
            lastAttempt = millis();
            WiFi.begin(cfg.wifiSsid, cfg.wifiPass);
        } else {
            startSetupAp();
        }
    }
    // reconnect at once over the new link; not when everything already went over Ethernet (no Wi-Fi
    // during the hold time, e.g. at boot), so that a working session is kept
    if (linkSwitch == NET_SWITCH_TO_WIFI || (linkSwitch == NET_SWITCH_TO_ETH && netTookOverFromWifi())) {
        mqttNetworkChanged();
        cloudClientNetworkChanged();
    } else if (linkSwitch == NET_SWITCH_TO_ETH) {
        // without any network the cloud's back-off has grown (up to 60 s): do not wait it out
        CloudStatus cloud = {};
        cloudClientGetStatus(&cloud);
        if (!cloud.connected) cloudClientNetworkChanged();
    }

    s_server.handleClient();

    if (s_isApMode) {
        s_dnsServer.processNextRequest();
        // repeat the AP password on the serial console for whoever opens it after the boot
        static unsigned long lastApHint = 0;
        if (millis() - lastApHint >= 60000UL) {
            lastApHint = millis();
            char apPass[64];
            ConfigManager::apPassword(apPass);
            Serial.printf("[Wi-Fi] Setup access point 'Verisure-Gateway', password: %s, page http://192.168.4.1\n", apPass);
            memset(apPass, 0, sizeof(apPass));
        }
    }

    // Non-blocking Wi-Fi monitor & reconnect: WiFi.begin() returns at once, so the radio FIFO is
    // still read while the gateway reconnects (WiFiMulti.run() blocked the loop for up to 3 s)
    const wl_status_t status = WiFi.status();
    const unsigned long reconnectInterval = 20000;   // the driver's auto-reconnect usually wins

    if (s_staDisconnectedEvent.exchange(false, std::memory_order_acquire)) {
        Serial.printf("[WiFi-Event] Disconnected from Wi-Fi. Reason: %u\n",
                      (unsigned)s_staDisconnectReason.load(std::memory_order_relaxed));
    }
    const bool gotIp = s_gotIpEvent.exchange(false, std::memory_order_acquire);

    otaLoop(netIsUp());
    if (netOnEthernet()) {
        wasConnected = false;
        if (status == WL_CONNECTED) WiFi.disconnect();   // e.g. a late association after CLI 'connect'
    } else if (status == WL_CONNECTED) {
        if (!wasConnected || gotIp) {
            wasConnected = true;
            webPortalOnStaConnected();
            Serial.printf("[Wi-Fi] Connected to \"%s\"! IP: %s | RSSI: %d dBm\n",
                          WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());
            MDNS.begin("verisure-gateway");
        }
    } else {
        wasConnected = false;
        const GatewayConfig& cfg = ConfigManager::get();
        if (!s_isApMode && cfg.wifiSsid[0] && millis() - lastAttempt >= reconnectInterval) {
            lastAttempt = millis();
            Serial.println("[Wi-Fi] Not connected, starting a new connection attempt...");
            WiFi.disconnect();
            WiFi.begin(cfg.wifiSsid, cfg.wifiPass);
        }
    }

    if (s_rebootPending && (millis() - s_rebootSince >= s_rebootDelayMs)) {
        Serial.println("[System] Rebooting ESP32 now...");
        delay(100);
        ESP.restart();
    }
}

bool webPortalIsApMode() {
    return s_isApMode;
}

void webPortalOnStaConnected() {
    if (s_isApMode) {
        s_dnsServer.stop();
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
        s_isApMode = false;
        Serial.println("[Wi-Fi] Network connected; setup access point stopped.");
    }
}

String webPortalGetIp() {
    if (netOnEthernet()) return netLocalIp().toString();
    if (s_isApMode) return WiFi.softAPIP().toString();
    if (netIsUp()) return netLocalIp().toString();
    return "Connecting...";
}
