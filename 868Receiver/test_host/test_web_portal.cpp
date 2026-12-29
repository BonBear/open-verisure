/**
 * @file test_web_portal.cpp
 * @brief Host tests of web_portal.cpp: the access control (Host check against DNS rebinding, HTTP
 *        Basic password with per-client lock-out, CSRF header and Origin), the routes through the
 *        real GuardedWebServer on scripted sockets, the validation of every request parameter and the
 *        JSON replies of /api/replay, /api/radio, /api/scan and /api/status (never the secrets).
 *
 *        web_portal.cpp is compiled into this file (it is unchanged), so its static state can be
 *        set and read. The password is a test value (the portal stores only its salted hash). The
 *        modules that are not built for the host are replaced by small stand-ins below: sensor
 *        registry, OTA update, image receiver and the radio wake request (renamed with the macros
 *        under this comment, because test_mqtt.cpp and test_radio_task.cpp, in the same binary,
 *        define their own versions of some of them).
 */

#define sensorRegistryInit wp_sensorRegistryInit
#define sensorRegistryGetCount wp_sensorRegistryGetCount
#define sensorRegistryGetByIndex wp_sensorRegistryGetByIndex
#define sensorRegistryFind wp_sensorRegistryFind
#define radioRequestWake wp_radioRequestWake
#define smokeCrossRoomMute wp_smokeCrossRoomMute
#define alarmApplyActions wp_alarmApplyActions

#include <algorithm>
using std::max;                  // web_portal.cpp uses the Arduino core's max()

#include "test.h"
#include "alarm_engine.h"
void wp_alarmApplyActions(const AlarmActions& act);

// Ethernet as a test sets it: net_link.h is taken in first (its Wi-Fi-only versions), then the calls
// of web_portal.cpp are renamed to the stand-ins below
#include "net_link.h"
static bool g_ethIp = false;                     // Ethernet has an address (and is the one in use)
static NetSwitch g_netSwitch = NET_SWITCH_NONE;  // returned once by the next netLinkLoop()
static NetSwitch wp_netLinkLoop() {
    const NetSwitch s = g_netSwitch;
    g_netSwitch = NET_SWITCH_NONE;
    return s;
}
static bool wp_netEthHasIp() { return g_ethIp; }
static bool wp_netOnEthernet() { return g_ethIp; }
static bool wp_netIsUp() { return g_ethIp || WiFi.status() == WL_CONNECTED; }
static IPAddress wp_netLocalIp() {
    return g_ethIp ? IPAddress((10u << 24) | 7u) : WiFi.localIP();   // 10.0.0.7
}
#define netLinkLoop wp_netLinkLoop
#define netEthHasIp wp_netEthHasIp
#define netOnEthernet wp_netOnEthernet
#define netIsUp wp_netIsUp
#define netLocalIp wp_netLocalIp

#include "web_portal.cpp"
#include <Preferences.h>
#include <PubSubClient.h>
#include <mbedtls/aes.h>
#include <string>
#include <vector>

/* ---- stand-ins for what web_portal.cpp calls and the host does not build ----------------------- */

static SensorRecord g_rec;
static int g_recCount = 0;
void sensorRegistryInit() {}
int sensorRegistryGetCount() { return g_recCount; }
const SensorRecord* sensorRegistryGetByIndex(int i) { return (i >= 0 && i < g_recCount) ? &g_rec : nullptr; }
const SensorRecord* sensorRegistryFind(const char* id) {
    return (id && g_recCount > 0 && strcmp(g_rec.lastTelem.deviceId, id) == 0) ? &g_rec : nullptr;
}

static int g_wakes = 0;
static std::string g_wakeId;
bool radioRequestWake(const char* id) {
    g_wakes++;
    g_wakeId = id;
    return true;
}

static int g_smokeMutes = 0;
static std::string g_smokeMuteId;
void smokeCrossRoomMute(const char* id) {
    g_smokeMutes++;
    g_smokeMuteId = id ? id : "";
}
void wp_alarmApplyActions(const AlarmActions& act) {
    if (act.setCamerasArmed) downlinkSetArmed(act.camerasArmed);
}

struct OtaStub {
    int begins = 0;
    size_t beginSize = 0;
    std::string beginMd5;
    bool beginOk = true;
    int writes = 0;
    std::string data;
    int finishes = 0;
    bool finishOk = true;
    int aborts = 0;
    std::string error;
};
static OtaStub g_ota;
void otaInit() {}
void otaLoop(bool) {}
bool otaBegin(size_t n, const char* md5) {
    g_ota.begins++;
    g_ota.beginSize = n;
    g_ota.beginMd5 = md5 ? md5 : "";
    return g_ota.beginOk;
}
bool otaWrite(const uint8_t* d, size_t n) {
    g_ota.writes++;
    g_ota.data.append((const char*)d, n);
    return true;
}
bool otaFinish() {
    g_ota.finishes++;
    return g_ota.finishOk;
}
void otaAbort() { g_ota.aborts++; }
const char* otaError() { return g_ota.error.c_str(); }
const char* otaRunningPartition() { return "app0"; }
const char* otaAppState() { return "valid"; }
const String& otaFirmwareMd5() {
    static const String s("0123456789abcdef0123456789abcdef");
    return s;
}

static bool g_jpgOn = false, g_largeOn = false, g_pchOn = false;
static std::string g_jpgReqId;
static const uint8_t g_jpg[] = {0xFF, 0xD8, 0x01, 0x02, 0xFF, 0xD9};
const uint8_t* imageReceiverJpeg(size_t* len, uint16_t* missing, const char* id) {
    g_jpgReqId = id ? id : "(null)";
    if (!g_jpgOn) return nullptr;
    *len = sizeof(g_jpg);
    *missing = 3;
    return g_jpg;
}
const uint8_t* imageReceiverJpegLarge(size_t* len, uint16_t* missing, const char* id) {
    g_jpgReqId = id ? id : "(null)";
    if (!g_largeOn) return nullptr;
    *len = sizeof(g_jpg);
    *missing = 0;
    return g_jpg;
}
int imageReceiverPchGetStats(PchCamStats* out, int maxOut) {
    if (!g_pchOn || maxOut < 1) return 0;
    memset(&out[0], 0, sizeof(out[0]));
    strcpy(out[0].deviceId, "2NCE0001");
    out[0].pchChunks = 5;
    out[0].mainChunks = 7;
    out[0].misses = 1;
    out[0].suppressed = true;
    out[0].suppressRemSec = 30;
    return 1;
}

namespace {

const char* const PW = "test-portal-pass";          // a test value: the portal keeps only its salted hash
const char* const TEST_KEY = "000102030405060708090A0B0C0D0E0F";   // the public CI test master key
const char* const CAM = "2NCE0001";
const char* const SIR = "2S5F0001";
const char* const SMK = "3EA8W6D6";

std::string b64(const std::string& s) {
    std::vector<unsigned char> o(s.size() * 2 + 8);
    size_t n = 0;
    mbedtls_base64_encode(o.data(), o.size(), &n, (const unsigned char*)s.data(), s.size());
    return std::string((const char*)o.data(), n);
}

/** Request headers. */
std::string hostH(const std::string& h = "verisure-gateway.local") { return "Host: " + h + "\r\n"; }
std::string authH(const std::string& pw = PW, const std::string& user = "admin") {
    return "Authorization: Basic " + b64(user + ":" + pw) + "\r\n";
}
const std::string XG = "X-Gateway: 1\r\n";

/** What a normal browser call carries: Host, password and (for writes) the CSRF header. */
std::string readH() { return hostH() + authH(); }
std::string writeH() { return hostH() + authH() + XG; }

std::string getReq(const std::string& path, const std::string& hdrs) {
    return "GET " + path + " HTTP/1.1\r\n" + hdrs + "\r\n";
}

std::string postReq(const std::string& path, const std::string& hdrs, const std::string& body = "",
                    const std::string& type = "application/json") {
    std::string r = "POST " + path + " HTTP/1.1\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    if (!body.empty()) r += "Content-Type: " + type + "\r\n";
    return r + hdrs + "\r\n" + body;
}

struct Reply {
    int code = 0;
    std::string out, body;
    std::shared_ptr<HostSocket> sock;
    bool has(const std::string& s) const { return out.find(s) != std::string::npos; }
    bool bodyHas(const std::string& s) const { return body.find(s) != std::string::npos; }
};

/** Queue one request, let the portal's server handle it, return what it answered. */
Reply call(const std::string& req, uint32_t peerIp = 0) {
    Reply r;
    r.sock = hostNetQueue(req);
    if (peerIp) r.sock->remoteIp = peerIp;
    s_server.handleClient();
    r.out = r.sock->out;
    r.code = r.out.size() >= 12 ? atoi(r.out.c_str() + 9) : 0;
    const size_t p = r.out.find("\r\n\r\n");
    r.body = p == std::string::npos ? "" : r.out.substr(p + 4);
    return r;
}

Reply get(const std::string& path, const std::string& hdrs = readH()) { return call(getReq(path, hdrs)); }
Reply post(const std::string& path, const std::string& body = "", const std::string& hdrs = writeH()) {
    return call(postReq(path, hdrs, body));
}

/** A new peer address per call: wrong passwords of a table of cases must not lock each other out. */
uint32_t freshIp() {
    static uint32_t n = 0x0A000000u;
    return ++n;
}
Reply getF(const std::string& path, const std::string& hdrs) { return call(getReq(path, hdrs), freshIp()); }
Reply postF(const std::string& path, const std::string& body, const std::string& hdrs) {
    return call(postReq(path, hdrs, body), freshIp());
}

/** A portal as after boot: routes registered once, state of the test set here. */
void world(bool apMode, bool password) {
    static bool inited = false;
    hostNetReset();
    ConfigManager::begin();                  // the flash is empty (testResetWorld): defaults
    if (password) ConfigManager::setPortalPassword(PW);
    else ConfigManager::clearPortalPassword();
    if (!inited) {
        webPortalInit();                     // no SSID configured: starts the setup access point
        inited = true;
    }
    s_isApMode = apMode;
    s_rebootPending = false;
    s_deferReply = false;
    s_otaBody = s_otaAllowed = s_otaReplied = false;
    s_cachedRssi = -100;
    s_cachedMarc = 0;
    s_cachedPackets = 0;
    memset(s_authSlots, 0, sizeof(s_authSlots));
    WiFi = HostWiFi();
    g_ethIp = false;
    g_netSwitch = NET_SWITCH_NONE;
    g_ota = OtaStub();
    g_jpgOn = g_largeOn = g_pchOn = false;
    g_jpgReqId.clear();
    g_recCount = 0;
    memset(&g_rec, 0, sizeof(g_rec));
    g_wakes = 0;
    g_wakeId.clear();
    g_smokeMutes = 0;
    g_smokeMuteId.clear();
    downlinkInit();
    alarmEngineInit(0);
    e2eCryptoInit();
    cloudClientInit();
    dutyCycleInit();
    g_radioStatus.online = false;
    g_radioStatus.version = 0;
    g_radioStatus.partnum = 0;
    g_radioStatus.marcState = 0;
    g_radioStatus2.online = false;
}

/* ---- a counter in the replay filter, made with a real (test master key) packet --------------- */

void aesEnc(const uint8_t k[16], const uint8_t in[16], uint8_t out[16]) {
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, k, 128);
    mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, in, out);
    mbedtls_aes_free(&aes);
}

bool acceptCounter(const char* id, uint32_t ctr) {
    uint8_t master[16], block[16] = {0}, key[16], p[16] = {0}, pkt[24];
    for (int i = 0; i < 16; i++) master[i] = (uint8_t)i;
    memcpy(block, id, 8);
    aesEnc(master, block, key);                      // device key = AES(master, ID)
    p[0] = (uint8_t)(ctr >> 8);
    p[1] = (uint8_t)ctr;
    p[2] = 0x20;                                     // persistent counter format
    p[3] = 87;
    p[4] = 0x0B;
    p[5] = 0xC2;
    memcpy(&p[6], id, 4);
    p[10] = 'V';
    p[11] = 'S';
    p[12] = 0x12;
    p[13] = 0x34;
    p[14] = (uint8_t)(ctr >> 16);
    p[15] = (uint8_t)(ctr >> 24);
    memcpy(pkt, id, 8);
    aesEnc(key, p, &pkt[8]);
    VerisureTelemetry t;
    memset(&t, 0, sizeof(t));
    return cryptoProcessPacket(pkt, -71, 42, master, &t);
}

std::string pattern(size_t n) {
    std::string s(n, '\0');
    for (size_t i = 0; i < n; i++) s[i] = (char)(i * 7 + 3);
    return s;
}

}  // namespace

/* ---- the page and the setup access point ------------------------------------------------------ */

TEST(web_root_page_is_public_without_a_password_but_the_api_is_shut) {
    world(false, false);
    Reply r = get("/", hostH());
    CHECK_EQ(r.code, 200);
    CHECK(r.has("Content-Type: text/html"));
    CHECK(r.bodyHas("<!DOCTYPE"));
    r = get("/api/status", hostH());
    CHECK_EQ(r.code, 403);
    CHECK(r.bodyHas("no_portal_password"));          // tells how to set one, serves nothing
    CHECK(!r.bodyHas("\"wifi\""));
}

TEST(web_setup_ap_without_password_is_open_for_the_first_setup) {
    world(true, false);
    const Reply r = get("/api/status", hostH());
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("\"mode\":\"AP\""));
}

TEST(web_setup_ap_trust_ends_when_ethernet_has_an_address) {
    world(true, false);
    g_ethIp = true;                                   // the request could come from the LAN
    Reply r = get("/api/status", hostH());
    CHECK_EQ(r.code, 403);
    CHECK(r.bodyHas("no_portal_password"));
    CHECK_EQ(post("/api/reboot", "", hostH() + XG).code, 403);
    g_ethIp = false;
    CHECK_EQ(get("/api/status", hostH()).code, 200);
}

TEST(web_setup_ap_trust_only_for_requests_that_came_in_on_the_ap) {
    world(true, false);
    auto s = hostNetQueue(getReq("/api/status", hostH()));
    s->localIp = 0xC0A80132u;                         // 192.168.1.50: not the access point's address
    s_server.handleClient();
    CHECK(s->out.compare(0, 12, "HTTP/1.1 403") == 0);
    CHECK(s->out.find("no_portal_password") != std::string::npos);
    CHECK_EQ(get("/api/status", hostH()).code, 200);  // on 192.168.4.1
}

TEST(web_link_switch_stops_and_restarts_the_setup_ap) {
    world(true, false);
    g_ethIp = true;
    g_netSwitch = NET_SWITCH_TO_ETH;
    webPortalLoop(-100, 0, 0);
    CHECK(!webPortalIsApMode());
    CHECK(!s_dnsServer.started);
    CHECK_STR(webPortalGetIp().c_str(), "10.0.0.7");
    REQUIRE(ConfigManager::setPortalPassword(PW));
    const Reply r = get("/api/status", hostH("10.0.0.7") + authH());
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("\"net\":{\"link\":\"ethernet\",\"ip\":\"10.0.0.7\"}"));
    g_ethIp = false;
    g_netSwitch = NET_SWITCH_TO_WIFI;                 // no SSID configured: the setup AP comes back
    webPortalLoop(-100, 0, 0);
    CHECK(webPortalIsApMode());
    CHECK(s_dnsServer.started);
}

TEST(web_captive_portal_redirects_foreign_hosts_in_ap_mode_only) {
    world(true, false);
    Reply r = get("/", hostH("connectivitycheck.gstatic.com"));
    CHECK_EQ(r.code, 302);
    CHECK(r.has("Location: http://192.168.4.1/\r\n"));
    r = get("/generate_204", hostH("connectivitycheck.gstatic.com"));      // a captive portal probe
    CHECK_EQ(r.code, 302);
    r = get("/hotspot-detect.html", hostH("captive.apple.com"));
    CHECK_EQ(r.code, 302);
    CHECK_EQ(get("/", hostH("192.168.4.1")).code, 200);                     // the gateway's own names: the page
    CHECK_EQ(get("/", hostH("verisure-gateway.local")).code, 200);
    world(false, true);                                                     // station mode: no redirect, a foreign Host is refused
    r = get("/", hostH("connectivitycheck.gstatic.com"));
    CHECK_EQ(r.code, 403);
    CHECK(r.bodyHas("bad_host"));
}

TEST(web_ip_and_ap_state_follow_the_wifi_state) {
    world(true, false);
    CHECK(webPortalIsApMode());
    CHECK_STR(webPortalGetIp().c_str(), "192.168.4.1");
    webPortalOnStaConnected();                        // the station connected: the setup AP goes away
    CHECK(!webPortalIsApMode());
    CHECK(!s_dnsServer.started);
    CHECK_STR(webPortalGetIp().c_str(), "Connecting...");
    WiFi.statusVal = WL_CONNECTED;
    CHECK_STR(webPortalGetIp().c_str(), "192.168.1.50");
}

/* ---- password, lock-out, Host, CSRF ----------------------------------------------------------- */

TEST(web_api_needs_the_basic_password) {
    world(false, true);
    Reply r = getF("/api/radio", hostH());                                 // no credentials
    CHECK_EQ(r.code, 401);
    CHECK(r.has("WWW-Authenticate: Basic realm="));
    CHECK(r.bodyHas("\"error\":\"auth\""));
    CHECK_EQ(getF("/api/radio", hostH() + authH("wrong-password")).code, 401);
    CHECK_EQ(getF("/api/radio", readH()).code, 200);
    CHECK_EQ(getF("/api/radio", hostH() + authH(PW, "any-user-name")).code, 200);   // the user name is not checked
    CHECK_EQ(getF("/api/radio", hostH() + authH(std::string(PW) + "x")).code, 401);
    CHECK_EQ(getF("/api/radio", hostH() + authH(std::string(PW).substr(1))).code, 401);
    CHECK_EQ(getF("/api/radio", hostH() + "Authorization: Bearer abc\r\n").code, 401);
    CHECK_EQ(getF("/api/radio", hostH() + "Authorization: Basic !!!not-base64!!!\r\n").code, 401);
    CHECK_EQ(getF("/api/radio", hostH() + "Authorization: Basic " + b64("nocolon") + "\r\n").code, 401);
    CHECK_EQ(getF("/api/radio", hostH() + "Authorization: Basic " + std::string(300, 'A') + "\r\n").code, 401);
    CHECK_EQ(getF("/api/radio", hostH() + "Authorization: Basic\r\n").code, 401);
    CHECK_EQ(getF("/api/radio", hostH() + "Authorization: Basic " + b64(":") + "\r\n").code, 401);   // empty password
}

TEST(web_password_may_contain_colons_and_be_64_characters_long) {
    world(false, true);
    const std::string colons = "pa:ss:word1";
    REQUIRE(ConfigManager::setPortalPassword(colons.c_str()));
    CHECK_EQ(get("/api/radio", hostH() + authH(colons)).code, 200);        // only the first colon splits the user name
    const std::string p64(64, 'k');
    REQUIRE(ConfigManager::setPortalPassword(p64.c_str()));
    CHECK_EQ(get("/api/radio", hostH() + authH(p64, "u")).code, 200);
    CHECK_EQ(get("/api/radio", hostH() + authH(p64.substr(0, 63), "u")).code, 401);
}

TEST(web_five_wrong_passwords_lock_that_client_for_30_s) {
    world(false, true);
    for (int i = 0; i < 10; i++) CHECK_EQ(get("/api/radio", hostH()).code, 401);   // no credentials at all do not count
    CHECK_EQ(get("/api/radio", readH()).code, 200);
    for (int i = 0; i < AUTH_MAX_FAILS; i++) CHECK_EQ(get("/api/radio", hostH() + authH("wrong-" + std::to_string(i))).code, 401);
    Reply r = get("/api/radio", readH());                                  // even the right one is refused now
    CHECK_EQ(r.code, 429);
    CHECK(r.bodyHas("locked"));
    const Reply other = call(getReq("/api/radio", readH()), 0xC0A80165u);  // another client is not affected
    CHECK_EQ(other.code, 200);
    hostAdvanceMillis(AUTH_LOCK_MS - 1);
    CHECK_EQ(get("/api/radio", readH()).code, 429);
    hostAdvanceMillis(1);
    CHECK_EQ(get("/api/radio", readH()).code, 200);                        // the lock is over, counting restarts
    for (int i = 0; i < AUTH_MAX_FAILS - 1; i++) get("/api/radio", hostH() + authH("wrong"));
    CHECK_EQ(get("/api/radio", readH()).code, 200);                        // 4 wrong are no lock
}

TEST(web_a_good_login_clears_only_the_failures_of_its_own_client) {
    world(false, true);
    const uint32_t attacker = 0xC0A80166u, owner = 0xC0A80167u;
    for (int i = 0; i < 4; i++) call(getReq("/api/radio", hostH() + authH("wrong")), attacker);
    CHECK_EQ(call(getReq("/api/radio", readH()), owner).code, 200);        // the owner's page polls: no reset for the attacker
    CHECK_EQ(call(getReq("/api/radio", hostH() + authH("wrong")), attacker).code, 401);   // the 5th
    CHECK_EQ(call(getReq("/api/radio", readH()), attacker).code, 429);
    CHECK_EQ(call(getReq("/api/radio", readH()), owner).code, 200);
    // the failures of a client that logs in correctly in between start from zero
    world(false, true);
    for (int i = 0; i < 4; i++) get("/api/radio", hostH() + authH("wrong"));
    CHECK_EQ(get("/api/radio", readH()).code, 200);
    for (int i = 0; i < 4; i++) get("/api/radio", hostH() + authH("wrong"));
    CHECK_EQ(get("/api/radio", readH()).code, 200);
}

TEST(web_failures_older_than_the_window_do_not_add_up) {
    world(false, true);
    for (int i = 0; i < 4; i++) get("/api/radio", hostH() + authH("wrong"));
    hostAdvanceMillis(AUTH_WINDOW_MS + 1);
    get("/api/radio", hostH() + authH("wrong"));                           // a new window: 1 of 5
    CHECK_EQ(get("/api/radio", readH()).code, 200);
}

TEST(web_other_host_names_are_refused_against_dns_rebinding) {
    world(false, true);
    const std::string rid = "/api/replay?id=2K79A65A";                     // public: only the Host check applies
    CHECK_EQ(get(rid, hostH("evil.example")).code, 403);
    CHECK(get(rid, hostH("evil.example")).bodyHas("bad_host"));
    CHECK_EQ(get(rid, hostH("verisure-gateway.local.evil.example")).code, 403);
    CHECK_EQ(get(rid, hostH("192.168.1.50")).code, 403);                   // the own address, but the station is not connected
    WiFi.statusVal = WL_CONNECTED;
    CHECK_EQ(get(rid, hostH("192.168.1.50")).code, 200);
    CHECK_EQ(get(rid, hostH("192.168.1.50:80")).code, 200);
    CHECK_EQ(get(rid, hostH("192.168.1.51")).code, 403);
    CHECK_EQ(get(rid, hostH("192.168.4.1")).code, 403);                    // the setup AP address outside AP mode
    CHECK_EQ(get(rid, hostH("Verisure-Gateway.LOCAL")).code, 200);
    CHECK_EQ(get(rid, hostH("verisure-gateway")).code, 200);
    CHECK_EQ(get(rid, "").code, 200);                                      // HTTP/1.0 style, no Host header
}

TEST(web_state_changing_requests_need_the_csrf_header_and_a_same_host_origin) {
    world(false, true);
    CHECK_EQ(post("/api/reboot", "", hostH() + authH()).code, 403);        // no X-Gateway
    CHECK(post("/api/reboot", "", hostH() + authH()).bodyHas("csrf"));
    CHECK_EQ(post("/api/reboot", "", hostH() + authH() + "X-Gateway: 0\r\n").code, 403);
    CHECK_EQ(post("/api/reboot", "", hostH() + authH() + "X-Gateway: 11\r\n").code, 403);
    CHECK_EQ(post("/api/reboot", "", writeH() + "Origin: http://evil.example\r\n").code, 403);
    CHECK_EQ(post("/api/reboot", "", writeH() + "Origin: evil\r\n").code, 403);       // no scheme
    CHECK_EQ(post("/api/reboot", "", writeH() + "Origin: null\r\n").code, 403);
    CHECK(!s_rebootPending);
    CHECK_EQ(post("/api/reboot", "", hostH() + XG).code, 401);             // the header alone is not enough
    CHECK_EQ(post("/api/reboot", "", hostH() + XG).code, 401);
    CHECK(!s_rebootPending);
    CHECK_EQ(post("/api/reboot", "", writeH() + "Origin: http://verisure-gateway.local\r\n").code, 200);
    CHECK(s_rebootPending);
    s_rebootPending = false;
    CHECK_EQ(post("/api/reboot", "", writeH() + "Origin: http://verisure-gateway.local:8080\r\n").code, 200);   // ports are not compared
    s_rebootPending = false;
    CHECK_EQ(post("/api/reboot", "").code, 200);                           // no Origin: allowed (not every client sends one)
    CHECK(s_rebootPending);
}

TEST(web_csrf_check_comes_before_the_password_check) {
    world(false, true);
    CHECK_EQ(post("/api/save", "{}", hostH()).code, 403);                  // cross-site form post: refused before anything
    CHECK_EQ(post("/api/save", "{}", hostH("evil.example") + authH() + XG).code, 403);
    CHECK(post("/api/save", "{}", hostH("evil.example") + authH() + XG).bodyHas("bad_host"));
}

TEST(web_a_get_request_never_runs_a_write_route) {
    world(false, true);
    ConfigManager::setMqtt("broker", 1883, "u", "p", "verisure");
    for (const char* path : {"/api/reboot", "/api/reset", "/api/save", "/api/siren?id=2S5F0001&state=ON",
                             "/api/smoke?id=3EA8W6D6&action=chirp", "/api/ota"}) {
        const Reply r = get(path, writeH());
        CHECK_EQ(r.code, 200);                                             // the page: unknown GET routes show it
        CHECK(r.bodyHas("<!DOCTYPE"));
    }
    CHECK(!s_rebootPending);
    CHECK_STR(ConfigManager::get().mqttHost, "broker");
    CHECK_EQ(downlinkCommandForPoll(SIR, 0, nullptr, nullptr), 0);
}

TEST(web_every_write_route_refuses_a_missing_or_wrong_password) {
    world(false, true);
    ConfigManager::setMqtt("broker", 1883, "u", "p", "verisure");
    const char* const routes[] = {"/api/save", "/api/reboot", "/api/reset", "/api/camera_test?id=2NCE0001",
                                  "/api/picture?id=2NCE0001&cmd=D1", "/api/siren?id=2S5F0001&state=ON",
                                  "/api/smoke?id=3EA8W6D6&action=fast_wake&state=ON", "/api/ota"};
    for (const char* path : routes) {
        const std::string body = std::string(path) == "/api/save" ? "{\"mqtt_host\":\"evil\"}" : "";
        CHECK_EQ(postF(path, body, hostH() + XG).code, 401);                         // no password
        CHECK_EQ(postF(path, body, hostH() + authH("wrong") + XG).code, 401);        // wrong password
        CHECK_EQ(postF(path, body, hostH() + authH()).code, 403);                    // no CSRF header
    }
    CHECK(!s_rebootPending);
    CHECK_STR(ConfigManager::get().mqttHost, "broker");
    CHECK_EQ(g_ota.begins, 0);
    CHECK_EQ(downlinkCommandForPoll(SIR, 0, nullptr, nullptr), 0);
    CHECK_EQ(downlinkCommandForPoll(CAM, 0, nullptr, nullptr), 0);
    CHECK(!downlinkGetSmokeFastWake(SMK));
    // the read routes too
    for (const char* path : {"/api/status", "/api/radio", "/api/scan", "/api/camera.jpg", "/api/camera_large.jpg"}) {
        CHECK_EQ(getF(path, hostH()).code, 401);
        CHECK_EQ(getF(path, hostH() + authH("wrong")).code, 401);
    }
    CHECK_EQ(get("/api/replay?id=2K79A65A", hostH()).code, 200);                     // only /api/replay is public
}

TEST(web_reboot_waits_for_its_delay_then_restarts_once) {
    world(false, true);
    const unsigned before = hostRestarts();
    const unsigned long t0 = millis();
    CHECK_EQ(post("/api/reboot").code, 200);
    CHECK(s_rebootPending);
    CHECK_EQ(s_rebootSince, t0);
    CHECK_EQ(s_rebootDelayMs, 1000UL);                                    // ~1 s, so the reply gets out
    webPortalLoop(-90, 0x0D, 5);
    CHECK_EQ(hostRestarts(), before);                                     // the reply is sent first
    // a loop pass moves the fake clock by ~1 ms (handleClient), so set it absolutely
    hostSetMillis(s_rebootSince + s_rebootDelayMs - 3);
    webPortalLoop(-90, 0x0D, 5);
    CHECK((unsigned long)(millis() - s_rebootSince) < s_rebootDelayMs);
    CHECK_EQ(hostRestarts(), before);
    hostSetMillis(s_rebootSince + s_rebootDelayMs);
    webPortalLoop(-90, 0x0D, 5);
    CHECK_EQ(hostRestarts(), before + 1);
    CHECK_EQ(s_cachedRssi, -90);                                          // the loop caches the radio values for /api/status
    CHECK_EQ(s_cachedPackets, 5);
}

/* ---- /api/replay, /api/radio, /api/scan --------------------------------------------------------- */

TEST(web_api_replay_validates_the_id) {
    world(false, false);
    const char* const bad[] = {"", "2K79A65", "2K79A65AB", "2K79A6!A", "2K79%2065A", "2K79A65%22", "..%2F..%2Fx", "%00%00%00%00%00%00%00%00"};
    for (const char* id : bad) {
        const Reply r = get(std::string("/api/replay?id=") + id, hostH());
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("id must be 8 letters/digits"));
    }
    CHECK_EQ(get("/api/replay", hostH()).code, 400);                      // no id at all
}

TEST(web_api_replay_reports_the_counter_floor_of_a_device) {
    world(false, false);
    Reply r = get("/api/replay?id=2K79A65A", hostH());
    CHECK_EQ(r.code, 200);
    CHECK(r.has("Content-Type: application/json"));
    CHECK_STR(r.body.c_str(), "{\"id\":\"2K79A65A\",\"known\":false,\"counter\":0}");
    REQUIRE(acceptCounter("2K79A65A", 0x0500));
    r = get("/api/replay?id=2K79A65A", hostH());
    CHECK_STR(r.body.c_str(), "{\"id\":\"2K79A65A\",\"known\":true,\"counter\":1280}");
    REQUIRE(acceptCounter("2K79A65A", 0x00120000));
    r = get("/api/replay?id=2K79A65A", hostH());
    CHECK_STR(r.body.c_str(), "{\"id\":\"2K79A65A\",\"known\":true,\"counter\":1179648}");
    CHECK_STR(get("/api/replay?id=2K79A65B", hostH()).body.c_str(), "{\"id\":\"2K79A65B\",\"known\":false,\"counter\":0}");
}

TEST(web_api_radio_reports_the_cached_chip_state) {
    world(false, true);
    g_radioStatus.online = true;
    g_radioStatus.version = 0x14;
    g_radioStatus.partnum = 0;
    g_radioStatus.marcState = 0x0D;
    Reply r = get("/api/radio");
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "{\"chip_version\":\"0x14\",\"chip_partnum\":\"0x0\",\"marcstate\":\"0xd\",\"spi_ok\":true}");
    g_radioStatus.version = 0x03;                                         // not a CC1101
    CHECK(get("/api/radio").bodyHas("\"spi_ok\":false"));
    g_radioStatus.version = 0x04;
    CHECK(get("/api/radio").bodyHas("\"spi_ok\":true"));
    g_radioStatus.online = false;                                         // module lost
    CHECK(get("/api/radio").bodyHas("\"spi_ok\":false"));
}

TEST(web_api_scan_is_asynchronous) {
    world(false, true);
    WiFi.scanResult = WIFI_SCAN_FAILED;                                   // nothing started yet
    Reply r = get("/api/scan");
    CHECK_EQ(r.code, 202);
    CHECK_STR(r.body.c_str(), "{\"scanning\":true}");
    CHECK_EQ(WiFi.scanStarts, 1);
    r = get("/api/scan");                                                 // still running: no second scan
    CHECK_EQ(r.code, 202);
    CHECK_EQ(WiFi.scanStarts, 1);
    WiFi.scanResult = 2;
    WiFi.scanSsid = String("Ne\"t");
    r = get("/api/scan");
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "[{\"ssid\":\"Ne\\\"t\",\"rssi\":-70,\"secure\":true},{\"ssid\":\"Ne\\\"t\",\"rssi\":-70,\"secure\":true}]");
    CHECK_EQ(WiFi.scanDeletes, 1);                                        // the result is released
    WiFi.scanResult = 0;
    CHECK_STR(get("/api/scan").body.c_str(), "[]");
}

/* ---- /api/status ------------------------------------------------------------------------------ */

TEST(web_api_status_has_every_section_and_never_the_secrets) {
    world(false, true);
    ConfigManager::setMqtt("broker.local", 1884, "mqttuser", "mqtt-secret-xyz", "home/verisure");
    ConfigManager::setWifi("a\"b\\c\x01", "wifi-secret-xyz");
    REQUIRE(ConfigManager::setMasterKeyHex(TEST_KEY));
    s_cachedRssi = -77;
    s_cachedMarc = 0x0D;
    s_cachedPackets = 42;
    g_radioStatus2.online = true;
    g_pchOn = true;
    const Reply r = get("/api/status");
    REQUIRE(r.code == 200);
    CHECK(r.has("Content-Type: application/json"));
    const std::string& b = r.body;
    CHECK_EQ(b[0], '{');
    CHECK_EQ(b[b.size() - 1], '}');
    CHECK_EQ(std::count(b.begin(), b.end(), '{'), std::count(b.begin(), b.end(), '}'));
    CHECK_EQ(std::count(b.begin(), b.end(), '['), std::count(b.begin(), b.end(), ']'));
    CHECK(r.bodyHas("\"wifi\":{\"mode\":\"STA\",\"connected\":false,\"ssid\":\"a\\\"b\\\\c\\u0001\",\"ip\":\"192.168.1.50\",\"rssi\":-60}"));
    CHECK(r.bodyHas("\"radio\":{\"rssi\":-77,\"marcstate\":\"0xd\",\"total_packets\":42}"));
    CHECK(r.bodyHas("\"radio_diag\":{\"frames\":"));
    CHECK(r.bodyHas("\"radio_diag2\":{\"frames\":"));
    CHECK(r.bodyHas("\"pch\":{\"enabled\":"));
    CHECK(r.bodyHas("\"online\":true,"));
    CHECK(r.bodyHas("\"pch_chunks\":5,\"main_chunks\":7,\"cameras\":[{\"id\":\"2NCE0001\",\"pch_chunks\":5,\"main_chunks\":7,\"misses\":1,\"suppressed\":true,\"suppress_rem_sec\":30}]}"));
    CHECK(r.bodyHas("\"token\":{\"state\":\"idle\""));
    CHECK(r.bodyHas("\"duty\":{"));
    CHECK(r.bodyHas("\"diag\":{"));
    CHECK(r.bodyHas("\"mqtt\":{\"connected\":false,\"status\":\"No network\"}"));
    CHECK(r.bodyHas("\"mqtt_host\":\"broker.local\",\"mqtt_port\":1884,\"mqtt_user\":\"mqttuser\",\"mqtt_topic\":\"home/verisure\""));
    CHECK(r.bodyHas("\"master_key_set\":true"));
    CHECK(r.bodyHas("\"portal_password_set\":true"));
    CHECK(r.bodyHas("\"firmware\":{\"md5\":\"0123456789abcdef0123456789abcdef\",\"partition\":\"app0\",\"state\":\"valid\"}"));
    CHECK(r.bodyHas("\"armed\":false"));
    CHECK(r.bodyHas("\"alarm_state\":\"disarmed\""));
    CHECK(r.bodyHas("\"alarm_mode\":\"gateway\""));
    CHECK(r.bodyHas("\"sensors\":[]}"));
    // not a trace of the secrets: passwords, master key, portal password
    CHECK(!r.bodyHas("mqtt-secret-xyz"));
    CHECK(!r.bodyHas("wifi-secret-xyz"));
    CHECK(!r.bodyHas(PW));
    CHECK(!r.bodyHas(TEST_KEY));
    CHECK(!r.bodyHas("000102030405060708090a0b0c0d0e0f"));
    CHECK(!r.bodyHas("mqtt_pass"));
    CHECK(!r.bodyHas("wifi_pass"));
}

TEST(web_api_status_lists_the_sensors) {
    world(false, true);
    strcpy(g_rec.lastTelem.deviceId, CAM);
    g_rec.lastTelem.counter = 77;
    g_rec.lastTelem.isOpen = true;
    g_rec.lastTelem.rssi = -71;
    g_rec.lastTelem.batteryMv = 3010;
    g_rec.hasTemp = true;
    g_rec.tempC = 21.5f;
    g_rec.packetCount = 9;
    g_rec.lastSeenMs = (unsigned long)millis() - 5000;
    g_recCount = 1;
    Reply r = get("/api/status");
    REQUIRE(r.code == 200);
    CHECK(r.bodyHas("\"sensors\":[{\"id\":\"2NCE0001\",\"camera\":true,\"siren\":false,\"smoke\":false,\"svk\":false,\"temperature_c\":21.5,\"seq\":77,\"magnet\":true,"));
    CHECK(r.bodyHas("\"battery_mv\":3010,"));
    CHECK(r.bodyHas("\"rssi\":-71,"));
    g_rec.lastTelem.isSvk = true;                                         // GW-SVK with an unknown battery (0 mV)
    g_rec.lastTelem.batteryMv = 0;
    r = get("/api/status");
    CHECK(r.bodyHas("\"battery_mv\":null,\"battery_pct\":null,"));
    g_rec.lastTelem.isSvk = false;
    g_rec.lastTelem.batteryMv = 3010;
    CHECK(r.bodyHas("\"last_seen_sec\":5,\"packets\":9}]}"));
    strcpy(g_rec.lastTelem.deviceId, SIR);                                // a siren; a last-seen time in the future counts as 0
    g_rec.hasTemp = false;
    g_rec.lastSeenMs = (unsigned long)millis() + 1000;
    r = get("/api/status");
    CHECK(r.bodyHas("{\"id\":\"2S5F0001\",\"camera\":false,\"siren\":true,\"smoke\":false,\"svk\":false,\"seq\":77,"));
    CHECK(!r.bodyHas("temperature_c"));
    CHECK(r.bodyHas("\"last_seen_sec\":0,"));

    // Smoke sensor with hasHumidity == true emits "humidity_pct":48; false omits it
    strcpy(g_rec.lastTelem.deviceId, "5MKE0001");
    g_rec.lastTelem.isSmoke = true;
    g_rec.lastTelem.hasHumidity = true;
    g_rec.lastTelem.humidityPct = 48;
    r = get("/api/status");
    REQUIRE(r.code == 200);
    CHECK(r.bodyHas("\"smoke\":true,"));
    CHECK(r.bodyHas("\"smoke_fast_wake\":false,"));
    CHECK(r.bodyHas("\"smoke_language\":\"Swedish\","));
    CHECK(r.bodyHas("\"humidity_pct\":48,"));

    g_rec.lastTelem.hasHumidity = false;
    r = get("/api/status");
    REQUIRE(r.code == 200);
    CHECK(!r.bodyHas("humidity_pct"));

    // Smoke sensor with both hasTemp (including negative) and hasHumidity emits both keys
    g_rec.hasTemp = true;
    g_rec.tempC = -5.5f;
    g_rec.lastTelem.hasHumidity = true;
    g_rec.lastTelem.humidityPct = 48;
    r = get("/api/status");
    REQUIRE(r.code == 200);
    CHECK(r.bodyHas("\"temperature_c\":-5.5,"));
    CHECK(r.bodyHas("\"humidity_pct\":48,"));

    g_rec.hasTemp = false;
    r = get("/api/status");
    REQUIRE(r.code == 200);
    CHECK(!r.bodyHas("temperature_c"));
    CHECK(r.bodyHas("\"humidity_pct\":48,"));
}

/* ---- /api/save -------------------------------------------------------------------------------- */

TEST(web_api_save_rejects_bad_input_and_changes_nothing) {
    world(true, false);                                                    // first setup: no password yet, setup AP
    ConfigManager::setMqtt("broker", 1883, "u", "p", "verisure");
    const std::string pw = "\"portal_pass\":\"longenough1\"";
    struct Case { std::string body; const char* error; } cases[] = {
        {"{\"mqtt_port\":0," + pw + "}", "MQTT port must be 1..65535"},
        {"{\"mqtt_port\":65536," + pw + "}", "MQTT port must be 1..65535"},
        {"{\"mqtt_port\":70000," + pw + "}", "MQTT port must be 1..65535"},
        {"{\"mqtt_port\":-1," + pw + "}", "MQTT port must be 1..65535"},
        {"{\"mqtt_port\":\"99999\"," + pw + "}", "MQTT port must be 1..65535"},
        {"{\"mqtt_port\":1883}", "8-64 characters"},                                       // the first setup must set a password
        {"{\"mqtt_port\":1883,\"portal_pass\":\"1234567\"}", "8-64 characters"},
        {"{\"mqtt_port\":1883,\"portal_pass\":\"" + std::string(65, 'x') + "\"}", "8-64 characters"},
        {"{\"mqtt_port\":1883," + pw + ",\"master_key\":\"" + std::string(31, 'A') + "\"}", "Invalid Master Key"},
        {"{\"mqtt_port\":1883," + pw + ",\"master_key\":\"" + std::string(33, 'A') + "\"}", "Invalid Master Key"},
        {"{\"mqtt_port\":1883," + pw + ",\"master_key\":\"" + std::string(31, 'A') + "G\"}", "Invalid Master Key"},
        {"{\"mqtt_host\":\"evil\",\"mqtt_port\":1883," + pw + ",\"mqtt_topic\":\"bad topic\"}", "Invalid MQTT topic"},
        {"{\"mqtt_host\":\"evil\",\"mqtt_port\":1883," + pw + ",\"mqtt_topic\":\"a//b\"}", "Invalid MQTT topic"},
        {"{\"mqtt_host\":\"evil\",\"mqtt_port\":1883," + pw + ",\"mqtt_topic\":\"../x\"}", "Invalid MQTT topic"},
        {"{\"mqtt_host\":\"evil\",\"mqtt_port\":1883," + pw + ",\"mqtt_topic\":\"" + std::string(40, 't') + "\"}", "Invalid MQTT topic"},
    };
    for (const auto& c : cases) {
        const Reply r = post("/api/save", c.body, hostH() + XG);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas(c.error));
        CHECK(r.bodyHas("\"ok\":false"));
    }
    CHECK_EQ(post("/api/save", "", hostH() + XG).code, 400);               // no body at all
    CHECK(post("/api/save", "", hostH() + XG).bodyHas("No payload"));
    CHECK_STR(ConfigManager::get().mqttHost, "broker");                    // not one setting changed
    CHECK_EQ(ConfigManager::get().mqttPort, 1883);
    CHECK(!ConfigManager::hasPortalPassword());
    CHECK(!s_rebootPending);
}

TEST(web_api_save_stores_the_settings_hashes_the_password_and_schedules_a_reboot) {
    world(true, false);
    const std::string body = std::string("{\"wifi_ssid\":\"HomeNet\",\"wifi_pass\":\"wifi-pw-test\",\"mqtt_host\":\"broker.local\","
                                         "\"mqtt_port\":1884,\"mqtt_user\":\"mqttuser\",\"mqtt_pass\":\"mqtt-pw-test\","
                                         "\"mqtt_topic\":\"home/verisure\",\"master_key\":\"") + TEST_KEY +
                             "\",\"portal_pass\":\"portal-pass-test\"}";
    const Reply r = post("/api/save", body, hostH() + XG);
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "{\"ok\":true}");
    const GatewayConfig& c = ConfigManager::get();
    CHECK_STR(c.wifiSsid, "HomeNet");
    CHECK_STR(c.wifiPass, "wifi-pw-test");
    CHECK_STR(c.mqttHost, "broker.local");
    CHECK_EQ(c.mqttPort, 1884);
    CHECK_STR(c.mqttUser, "mqttuser");
    CHECK_STR(c.mqttPass, "mqtt-pw-test");
    CHECK_STR(c.mqttTopic, "home/verisure");
    CHECK_EQ(c.masterKey[0], 0x00);
    CHECK_EQ(c.masterKey[15], 0x0F);
    CHECK(ConfigManager::checkPortalPassword("portal-pass-test"));
    CHECK(s_rebootPending);
    CHECK_EQ(s_rebootDelayMs, 1500UL);                                     // after the reply, so the browser gets it
    // it was saved: a reload from the flash gives the same, and the flash holds no plain password
    ConfigManager::begin();
    CHECK_STR(ConfigManager::get().mqttHost, "broker.local");
    CHECK(ConfigManager::checkPortalPassword("portal-pass-test"));
    bool plain = false;
    for (auto& ns : hostNvs())
        for (auto& kv : ns.second) {
            const std::string v(kv.second.data.begin(), kv.second.data.end());
            if (v.find("portal-pass-test") != std::string::npos) plain = true;
        }
    CHECK(!plain);
}

TEST(web_api_save_keeps_stored_secrets_when_the_fields_are_empty) {
    world(false, true);
    CHECK_EQ(post("/api/save", "{\"wifi_ssid\":\"Net\",\"wifi_pass\":\"w1-test\",\"mqtt_host\":\"h1\",\"mqtt_pass\":\"m1-test\"}").code, 200);
    CHECK_STR(ConfigManager::get().mqttPass, "m1-test");
    // same broker and SSID, password fields empty: kept; the portal password too (the field is empty)
    CHECK_EQ(post("/api/save", "{\"wifi_ssid\":\"Net\",\"mqtt_host\":\"h1\",\"mqtt_port\":1883}").code, 200);
    CHECK_STR(ConfigManager::get().mqttPass, "m1-test");
    CHECK_STR(ConfigManager::get().wifiPass, "w1-test");
    CHECK(ConfigManager::checkPortalPassword(PW));
    // another broker without a new password: the stored one must not go there
    CHECK_EQ(post("/api/save", "{\"wifi_ssid\":\"Net\",\"mqtt_host\":\"h2\"}").code, 200);
    CHECK_STR(ConfigManager::get().mqttHost, "h2");
    CHECK_STR(ConfigManager::get().mqttPass, "");
    // another SSID without a password is an open network
    CHECK_EQ(post("/api/save", "{\"wifi_ssid\":\"Other\",\"mqtt_host\":\"h2\"}").code, 200);
    CHECK_STR(ConfigManager::get().wifiSsid, "Other");
    CHECK_STR(ConfigManager::get().wifiPass, "");
    // a new portal password replaces the old one; the old one then fails
    CHECK_EQ(post("/api/save", "{\"mqtt_host\":\"h2\",\"portal_pass\":\"a-new-password\"}").code, 200);
    CHECK(ConfigManager::checkPortalPassword("a-new-password"));
    CHECK(!ConfigManager::checkPortalPassword(PW));
}

TEST(web_api_reset_wipes_the_settings_and_schedules_a_reboot) {
    world(false, true);
    ConfigManager::setMqtt("broker", 1883, "u", "p", "verisure");
    REQUIRE(ConfigManager::save());
    CHECK_EQ(post("/api/reset").code, 200);
    CHECK(strcmp(ConfigManager::get().mqttHost, "broker") != 0);
    CHECK(!ConfigManager::hasPortalPassword());
    CHECK(s_rebootPending);
    CHECK_EQ(s_rebootDelayMs, 1000UL);
}

/* ---- siren, picture and camera endpoints ------------------------------------------------------- */

TEST(web_api_siren_validates_every_parameter) {
    world(false, true);
    const char* const bad[] = {
        "", "id=2S5F0001", "state=ON", "id=2S5F0001&state=on", "id=2S5F0001&state=1", "id=2S5F0001&state=",
        "id=2NCE0001&state=ON",                                          // a camera is not a siren
        "id=2S5F000&state=ON", "id=2S5F00011&state=ON", "id=2S5F00!1&state=ON", "id=2S5F%2F001&state=ON",
    };
    for (const char* q : bad) {
        const Reply r = post(std::string("/api/siren?") + q);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Need id=<siren ID> and state=ON|OFF"));
    }
    const char* const badTone[] = {"tone=Alarm", "tone=siren", "tone=alarm%20", "tone=7", "tone=beep;"};
    for (const char* t : badTone) {
        const Reply r = post(std::string("/api/siren?id=2S5F0001&state=ON&") + t);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Invalid tone"));
    }
    const char* const badDur[] = {"duration=abc", "duration=-1", "duration=1.5", "duration=+5", "duration=%205", "duration=5s"};
    for (const char* d : badDur) {
        const Reply r = post(std::string("/api/siren?id=2S5F0001&state=ON&") + d);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Invalid duration"));
    }
    const char* const tooLong[] = {"duration=181", "duration=999", "duration=99999999999999999999999"};
    for (const char* d : tooLong) {
        const Reply r = post(std::string("/api/siren?id=2S5F0001&state=ON&") + d);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Duration must be 0..180"));
    }
    CHECK_EQ(downlinkCommandForPoll(SIR, 0, nullptr, nullptr), 0);        // nothing was queued by any of them
    CHECK_EQ(g_wakes, 0);
}

TEST(web_api_siren_queues_the_command_with_tone_and_duration) {
    world(false, true);
    Reply r = post("/api/siren?id=2S5F0001&state=ON");
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "{\"ok\":true,\"duration\":60,\"tone\":0}");   // the alarm tone defaults to 60 s
    uint16_t first = 0;
    uint32_t map = 0;
    CHECK_EQ(downlinkCommandForPoll(SIR, 0, &first, &map), DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(first & 0xFF, 60);
    CHECK_EQ(first >> 8, 0);
    world(false, true);
    CHECK_STR(post("/api/siren?id=2S5F0001&state=ON&duration=0").body.c_str(), "{\"ok\":true,\"duration\":60,\"tone\":0}");
    CHECK_STR(post("/api/siren?id=2S5F0001&state=ON&duration=180").body.c_str(), "{\"ok\":true,\"duration\":180,\"tone\":0}");
    CHECK_STR(post("/api/siren?id=2S5F0001&state=ON&tone=beep").body.c_str(), "{\"ok\":true,\"duration\":0,\"tone\":4}");   // own length
    CHECK_STR(post("/api/siren?id=2S5F0001&state=ON&tone=tone&duration=7").body.c_str(), "{\"ok\":true,\"duration\":7,\"tone\":5}");
    CHECK_STR(post("/api/siren?id=2S5F0001&state=ON&tone=&duration=").body.c_str(), "{\"ok\":true,\"duration\":60,\"tone\":0}");
    const char* const tones[] = {"alarm", "ding_dong", "chime", "double_beep", "beep", "tone"};
    for (int i = 0; i < 6; i++) {
        r = post(std::string("/api/siren?id=2S5F0001&state=ON&duration=3&tone=") + tones[i]);
        CHECK_EQ(r.code, 200);
        CHECK(r.bodyHas("\"tone\":" + std::to_string(i) + "}"));
    }
    world(false, true);
    r = post("/api/siren?id=2S5F0001&state=OFF&duration=30&tone=chime");
    CHECK_STR(r.body.c_str(), "{\"ok\":true,\"duration\":0,\"tone\":2}");        // off: no duration
    CHECK_EQ(downlinkCommandForPoll(SIR, 0, &first, &map), DOWNLINK_CMD_SIREN_OFF);
}

TEST(web_api_siren_fast_wake_starts_a_wake_burst_only_when_enabled) {
    world(false, true);
    CHECK_EQ(post("/api/siren?id=2S5F0001&state=ON").code, 200);
    CHECK_EQ(g_wakes, 0);
    downlinkSetSirenFastWake(SIR, true);
    CHECK_EQ(post("/api/siren?id=2S5F0001&state=ON").code, 200);
    CHECK_EQ(g_wakes, 1);
    CHECK_STR(g_wakeId.c_str(), SIR);
}

TEST(web_api_smoke_validates_every_parameter) {
    world(false, true);
    // Bad ID or bad/missing action
    const char* const bad[] = {
        "", "id=3EA8W6D6", "action=chirp", "id=3EA8W6D6&action=unknown", "id=3EA8W6D6&action=CHIRP",
        "id=2NCE0001&action=chirp",                                      // camera is not a smoke detector
        "id=2S5F0001&action=chirp",                                      // siren is not a smoke detector
        "id=3EA8W6D&action=chirp", "id=3EA8W6D66&action=chirp", "id=3EA8W6!6&action=chirp",
    };
    for (const char* q : bad) {
        const Reply r = post(std::string("/api/smoke?") + q);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Need id=<smoke ID> and action="));
    }

    // Registered non-smoke (door) sensor is rejected even for config actions
    strcpy(g_rec.lastTelem.deviceId, "2JHL2KMX");
    g_rec.lastTelem.isSmoke = false;
    g_recCount = 1;
    CHECK_EQ(post("/api/smoke?id=2JHL2KMX&action=chirp").code, 400);
    CHECK_EQ(post("/api/smoke?id=2JHL2KMX&action=fast_wake&state=ON").code, 400);
    CHECK_EQ(post("/api/smoke?id=2JHL2KMX&action=language&language=English").code, 400);

    // Unregistered device is rejected for play/chirp/stop when fast_wake is OFF
    g_recCount = 0;
    CHECK_EQ(post("/api/smoke?id=3EA8W6D6&action=chirp").code, 400);
    CHECK_EQ(post("/api/smoke?id=3EA8W6D6&action=play&sound=11").code, 400);
    CHECK_EQ(post("/api/smoke?id=3EA8W6D6&action=stop").code, 400);

    // Register 3EA8W6D6 as a smoke detector for parameter validation
    strcpy(g_rec.lastTelem.deviceId, SMK);
    g_rec.lastTelem.isSmoke = true;
    g_recCount = 1;

    for (const char* s : {"", "0", "15", "-1", "11a", "9999999999999999999", "Chirp", "unknown"}) {
        const Reply r = post(std::string("/api/smoke?id=3EA8W6D6&action=play&sound=") + s);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Invalid sound"));
    }
    for (const char* rep : {"0", "61", "-1", "2x", "9999999999999999999"}) {
        const Reply r = post(std::string("/api/smoke?id=3EA8W6D6&action=play&sound=11&repeats=") + rep);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Repeats must be 1..60"));
    }
    for (const char* itv : {"0", "61", "-1", "2s", "9999999999999999999"}) {
        const Reply r = post(std::string("/api/smoke?id=3EA8W6D6&action=play&sound=11&interval=") + itv);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Interval must be 1..60"));
    }
    for (const char* lg : {"16", "-1", "Klingon", "1a"}) {
        CHECK_EQ(post(std::string("/api/smoke?id=3EA8W6D6&action=play&sound=11&language=") + lg).code, 400);
        CHECK_EQ(post(std::string("/api/smoke?id=3EA8W6D6&action=language&language=") + lg).code, 400);
    }
    CHECK_EQ(post("/api/smoke?id=3EA8W6D6&action=language").code, 400);
    for (const char* st : {"", "on", "off", "1", "0", "true"}) {
        const Reply r = post(std::string("/api/smoke?id=3EA8W6D6&action=fast_wake&state=") + st);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Need state=ON|OFF"));
    }
    CHECK_EQ(downlinkCommandForPoll(SMK, 0, nullptr, nullptr), 0);
    CHECK_EQ(g_wakes, 0);
    CHECK_EQ(g_smokeMutes, 0);
}

TEST(web_api_smoke_queues_play_chirp_stop_and_wakes_only_with_fast_wake) {
    world(false, true);
    strcpy(g_rec.lastTelem.deviceId, SMK);
    g_rec.lastTelem.isSmoke = true;
    g_recCount = 1;

    // Play by numeric sound with defaults (fast_wake OFF -> no wake)
    Reply r = post("/api/smoke?id=3EA8W6D6&action=play&sound=2");
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "{\"ok\":true,\"action\":\"play\",\"sound\":2,\"repeats\":1,\"interval\":2,\"language\":\"Swedish\"}");
    CHECK_EQ(g_wakes, 0);
    uint8_t snd = 0, rep = 0, itv = 0, lg = 0;
    CHECK_EQ(downlinkCommandForPoll(SMK, 0, nullptr, nullptr, &snd, &rep, &itv, &lg), DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(snd, 2);
    CHECK_EQ(rep, 1);
    CHECK_EQ(itv, 2);
    CHECK_EQ(lg, DOWNLINK_SMOKE_DEFAULT_LANG);

    // Play by tone name with explicit repeats, interval, language override, and fast_wake ON
    downlinkSetSmokeFastWake(SMK, true);
    r = post("/api/smoke?id=3EA8W6D6&action=play&sound=gas_alarm&repeats=5&interval=3&language=Danish");
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "{\"ok\":true,\"action\":\"play\",\"sound\":9,\"repeats\":5,\"interval\":3,\"language\":\"Danish\"}");
    CHECK_EQ(g_wakes, 1);
    CHECK_STR(g_wakeId.c_str(), SMK);
    CHECK_EQ(downlinkCommandForPoll(SMK, 0, nullptr, nullptr, &snd, &rep, &itv, &lg), DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(snd, 9);
    CHECK_EQ(rep, 5);
    CHECK_EQ(itv, 3);
    CHECK_EQ(lg, 2);

    // Chirp shortcut
    r = post("/api/smoke?id=3EA8W6D6&action=chirp");
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "{\"ok\":true,\"action\":\"chirp\",\"sound\":11,\"repeats\":1,\"interval\":1}");
    CHECK_EQ(g_wakes, 2);
    CHECK_EQ(downlinkCommandForPoll(SMK, 0, nullptr, nullptr, &snd, &rep, &itv, &lg), DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(snd, 11);
    CHECK_EQ(rep, 1);
    CHECK_EQ(itv, 1);

    // Stop queues DOWNLINK_CMD_SMOKE_STOP, mutes cross-room, and wakes
    r = post("/api/smoke?id=3EA8W6D6&action=stop");
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "{\"ok\":true,\"action\":\"stop\"}");
    CHECK_EQ(g_smokeMutes, 1);
    CHECK_STR(g_smokeMuteId.c_str(), SMK);
    CHECK_EQ(g_wakes, 3);
    CHECK_EQ(downlinkCommandForPoll(SMK, 0, nullptr, nullptr), DOWNLINK_CMD_SMOKE_STOP);
}

TEST(web_api_smoke_language_and_fast_wake_persist_and_wake_on_disable) {
    world(false, true);
    strcpy(g_rec.lastTelem.deviceId, SMK);
    g_rec.lastTelem.isSmoke = true;
    g_rec.lastTelem.fastWakeState = 2;                                   // device currently reports fast_wake ON
    g_recCount = 1;

    // Language update persists and appears in /api/status
    Reply r = post("/api/smoke?id=3EA8W6D6&action=language&language=Norwegian");
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "{\"ok\":true,\"action\":\"language\",\"language\":\"Norwegian\",\"language_id\":3}");
    CHECK_EQ(downlinkGetSmokeLanguage(SMK), 3);

    // Fast wake ON persists without triggering a wake burst
    r = post("/api/smoke?id=3EA8W6D6&action=fast_wake&state=ON");
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "{\"ok\":true,\"action\":\"fast_wake\",\"fast_wake\":true}");
    CHECK(downlinkGetSmokeFastWake(SMK));
    CHECK_EQ(g_wakes, 0);

    Reply st = get("/api/status");
    CHECK_EQ(st.code, 200);
    CHECK(st.bodyHas("\"smoke_fast_wake\":true,"));
    CHECK(st.bodyHas("\"smoke_language\":\"Norwegian\","));

    // Fast wake OFF while device reports fastWakeState == 2 triggers immediate WOR wake
    r = post("/api/smoke?id=3EA8W6D6&action=fast_wake&state=OFF");
    CHECK_EQ(r.code, 200);
    CHECK_STR(r.body.c_str(), "{\"ok\":true,\"action\":\"fast_wake\",\"fast_wake\":false}");
    CHECK(!downlinkGetSmokeFastWake(SMK));
    CHECK_EQ(g_wakes, 1);
    CHECK_STR(g_wakeId.c_str(), SMK);

    // Fast wake OFF when device already reports OFF does not wake
    g_rec.lastTelem.fastWakeState = 1;
    r = post("/api/smoke?id=3EA8W6D6&action=fast_wake&state=OFF");
    CHECK_EQ(r.code, 200);
    CHECK_EQ(g_wakes, 1);
}

TEST(web_api_picture_validates_camera_and_command) {
    world(false, true);
    const char* const bad[] = {
        "", "id=2NCE0001", "cmd=D1", "id=2NCE0001&cmd=", "id=2NCE0001&cmd=D", "id=2NCE0001&cmd=D0", "id=2NCE0001&cmd=D7",
        "id=2NCE0001&cmd=d1", "id=2NCE0001&cmd=E1", "id=2NCE0001&cmd=D11",
        "id=2S5F0001&cmd=D1",                                            // a siren is not a camera
        "id=2NCE000&cmd=D1", "id=2NCE00012&cmd=D1", "id=2NCE00%211&cmd=D1",
    };
    for (const char* q : bad) {
        const Reply r = post(std::string("/api/picture?") + q);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Need id=<camera ID> and cmd=D1..D6"));
    }
    CHECK_EQ(downlinkCommandForPoll(CAM, 0, nullptr, nullptr), 0);
    for (int d = 1; d <= 6; d++) {
        world(false, true);
        const Reply r = post("/api/picture?id=2NCE0001&cmd=D" + std::to_string(d));
        CHECK_EQ(r.code, 200);
        CHECK_STR(r.body.c_str(), "{\"ok\":true}");
        uint16_t first = 0;
        uint32_t map = 0;
        CHECK_EQ(downlinkCommandForPoll(CAM, 0, &first, &map), 0xD0 + d);
    }
}

TEST(web_api_picture_reports_a_full_request_table) {
    world(false, true);
    for (int i = 1; i <= DOWNLINK_MAX_DEVICES; i++) {                      // every device slot holds one queued command
        char id[24];
        snprintf(id, sizeof(id), "2NCE00%02d", i);
        CHECK_EQ(post(std::string("/api/picture?id=") + id + "&cmd=D1").code, 200);
    }
    const Reply r = post("/api/picture?id=2NCE0099&cmd=D1");
    CHECK_EQ(r.code, 503);
    CHECK(r.bodyHas("Request table full"));
}

TEST(web_api_camera_jpg_validates_the_id_and_serves_the_picture) {
    world(false, true);
    CHECK_EQ(get("/api/camera.jpg?id=2NCE00").code, 400);
    CHECK(get("/api/camera.jpg?id=2NCE00").has("Content-Type: text/plain"));
    CHECK_EQ(get("/api/camera.jpg?id=").code, 400);                        // an empty id is not "any camera"
    CHECK_EQ(get("/api/camera.jpg?id=2NCE00%22%22").code, 400);
    CHECK_EQ(get("/api/camera_large.jpg?id=../etc").code, 400);
    Reply r = get("/api/camera.jpg");
    CHECK_EQ(r.code, 404);
    CHECK(r.bodyHas("no picture yet"));
    CHECK_STR(g_jpgReqId.c_str(), "(null)");                               // no id: the newest picture of any camera
    CHECK_EQ(get("/api/camera_large.jpg").code, 404);
    g_jpgOn = true;
    r = get("/api/camera.jpg?id=2NCE0001");
    CHECK_EQ(r.code, 200);
    CHECK(r.has("Content-Type: image/jpeg"));
    CHECK(r.has("X-Missing-Chunks: 3\r\n"));
    CHECK_EQ(r.body.size(), sizeof(g_jpg));
    CHECK(memcmp(r.body.data(), g_jpg, sizeof(g_jpg)) == 0);
    CHECK_STR(g_jpgReqId.c_str(), "2NCE0001");
    g_largeOn = true;
    r = get("/api/camera_large.jpg");
    CHECK_EQ(r.code, 200);
    CHECK(r.has("X-Missing-Chunks: 0\r\n"));
}

TEST(web_api_camera_test_validates_the_id_before_publishing) {
    world(false, true);
    Reply r = post("/api/camera_test");
    CHECK_EQ(r.code, 400);
    CHECK(r.bodyHas("Missing id"));
    for (const char* id : {"2NCE", "2NCE0001x", "2NCE000%2F", "2NCE%2201", ""}) {
        r = post(std::string("/api/camera_test?id=") + id);
        CHECK_EQ(r.code, 400);
        CHECK(r.bodyHas("Invalid device ID"));
    }
    r = post("/api/camera_test?id=2NCE0001");                               // valid, but MQTT is not connected
    CHECK_EQ(r.code, 500);
    CHECK(r.bodyHas("MQTT publish failed"));
    PubSubClient::hostConnected = true;                                     // the success path
    r = post("/api/camera_test?id=2NCE0001");
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("\"published\":true"));
    CHECK(PubSubClient::hostStreamTopic.size() > 15);
    CHECK_STR(PubSubClient::hostStreamTopic.c_str() + PubSubClient::hostStreamTopic.size() - 15,
              "/2NCE0001/image");
    CHECK_EQ(PubSubClient::hostStream.size(), sizeof(S_MINIMAL_JPEG));
    CHECK(memcmp(PubSubClient::hostStream.data(), S_MINIMAL_JPEG, sizeof(S_MINIMAL_JPEG)) == 0);
    PubSubClient::hostReset();
}

/* ---- /api/ota ----------------------------------------------------------------------------------- */

namespace {
std::string otaReq(const std::string& hdrs, const std::string& body, long contentLength = -1) {
    const long cl = contentLength < 0 ? (long)body.size() : contentLength;
    return "POST /api/ota HTTP/1.1\r\nContent-Length: " + std::to_string(cl) +
           "\r\nContent-Type: application/octet-stream\r\n" + hdrs + "\r\n" + body;
}
}  // namespace

TEST(web_api_ota_refuses_before_the_body_is_read) {
    const std::string img = pattern(3000);
    // no password: answered at once, nothing started
    world(false, true);
    Reply r = call(otaReq(hostH() + XG, img));
    CHECK_EQ(r.code, 401);
    CHECK(r.has("WWW-Authenticate: Basic"));
    CHECK(r.sock->stopped);                                                // the connection is closed, the body is not waited for
    CHECK_EQ(g_ota.begins, 0);
    CHECK_EQ(g_ota.writes, 0);
    // wrong password
    r = call(otaReq(hostH() + authH("wrong") + XG, img));
    CHECK_EQ(r.code, 401);
    CHECK_EQ(g_ota.begins, 0);
    // no CSRF header
    r = call(otaReq(hostH() + authH(), img));
    CHECK_EQ(r.code, 403);
    CHECK(r.bodyHas("csrf"));
    CHECK_EQ(g_ota.begins, 0);
    // a foreign Host
    r = call(otaReq(hostH("evil.example") + authH() + XG, img));
    CHECK_EQ(r.code, 403);
    CHECK_EQ(g_ota.begins, 0);
    // allowed, but not in the setup access point
    world(true, false);
    r = call(otaReq(hostH() + XG, img));
    CHECK_EQ(r.code, 403);
    CHECK(r.bodyHas("No firmware update in the setup access point"));
    CHECK_EQ(g_ota.begins, 0);
    // an update was just activated
    world(false, true);
    s_rebootPending = true;
    r = call(otaReq(writeH(), img));
    CHECK_EQ(r.code, 409);
    CHECK_EQ(g_ota.begins, 0);
    // the update code refuses (e.g. not an app image or too big): its reason is returned, escaped
    world(false, true);
    g_ota.beginOk = false;
    g_ota.error = "image \"too\" big";
    r = call(otaReq(writeH() + "X-OTA-MD5: 0123456789abcdef0123456789abcdef\r\n", img));
    CHECK_EQ(r.code, 400);
    CHECK_STR(r.body.c_str(), "{\"ok\":false,\"error\":\"image \\\"too\\\" big\"}");
    CHECK_EQ(g_ota.begins, 1);
    CHECK_EQ(g_ota.beginSize, 3000);                                       // the announced size
    CHECK_STR(g_ota.beginMd5.c_str(), "0123456789abcdef0123456789abcdef");
    CHECK_EQ(g_ota.writes, 0);
    CHECK_EQ(g_ota.aborts, 0);
    CHECK_EQ(g_ota.finishes, 0);
    CHECK(!s_rebootPending);
}

TEST(web_api_ota_writes_the_image_and_reboots_after_a_verified_finish) {
    world(false, true);
    const std::string img = pattern(3000);
    const unsigned long feeds = hostWdtFeeds();
    Reply r = call(otaReq(writeH(), img));
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("Firmware written and verified"));
    CHECK_EQ(g_ota.begins, 1);
    CHECK_EQ(g_ota.beginSize, 3000);
    CHECK_STR(g_ota.beginMd5.c_str(), "");
    CHECK(g_ota.data == img);                                              // all pieces, in order
    CHECK_EQ(g_ota.writes, 3);                                             // 1436 + 1436 + 128
    CHECK_EQ(g_ota.finishes, 1);
    CHECK_EQ(g_ota.aborts, 0);
    CHECK(s_rebootPending);
    CHECK(hostWdtFeeds() >= feeds + 3);                                    // the loop watchdog is fed for every piece
    // the check at the end fails: the reason is returned and no reboot is scheduled
    world(false, true);
    g_ota.finishOk = false;
    g_ota.error = "MD5 mismatch";
    r = call(otaReq(writeH(), img));
    CHECK_EQ(r.code, 400);
    CHECK_STR(r.body.c_str(), "{\"ok\":false,\"error\":\"MD5 mismatch\"}");
    CHECK_EQ(g_ota.finishes, 1);
    CHECK(!s_rebootPending);
}

TEST(web_api_ota_aborts_when_the_connection_drops_and_never_finishes) {
    world(false, true);
    const std::string img = pattern(1500);                                 // announces 3000, 1500 arrive, then the peer closes
    Reply r;
    r.sock = hostNetQueue(otaReq(writeH(), img, 3000));
    r.sock->peerClosed = true;
    s_server.handleClient();
    CHECK_EQ(g_ota.begins, 1);
    CHECK_EQ(g_ota.aborts, 1);
    CHECK_EQ(g_ota.finishes, 0);
    CHECK(r.sock->out.find("200 OK") == std::string::npos);
    CHECK(!s_rebootPending);
    // the state machine is clean for the next upload
    CHECK(!s_otaBody);
    CHECK(!s_otaAllowed);
    const Reply ok = call(otaReq(writeH(), pattern(100)));
    CHECK_EQ(ok.code, 200);
    CHECK_EQ(g_ota.finishes, 1);
}

TEST(web_api_ota_needs_a_raw_body) {
    world(false, true);
    const std::string multipart = "--x\r\nContent-Disposition: form-data; name=f\r\n\r\ndata\r\n--x--\r\n";
    std::string req = "POST /api/ota HTTP/1.1\r\nContent-Length: " + std::to_string(multipart.size()) +
                      "\r\nContent-Type: multipart/form-data; boundary=x\r\n";
    Reply r = call(req + hostH() + XG + "\r\n" + multipart);               // no password
    CHECK_EQ(r.code, 401);
    r = call(req + writeH() + "\r\n" + multipart);
    CHECK_EQ(r.code, 415);
    CHECK_EQ(g_ota.begins, 0);
    CHECK(!s_rebootPending);
}

TEST(web_api_alarm_endpoints_and_pin_security) {
    world(false, true);
    g_recCount = 1;
    strcpy(g_rec.lastTelem.deviceId, "2JHL0001");
    g_rec.active = true;

    // GET /api/alarm includes discovered sensor's effective_zone
    Reply r = get("/api/alarm");
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("\"state\":\"disarmed\""));
    CHECK(r.bodyHas("\"id\":\"2JHL0001\""));
    CHECK(r.bodyHas("\"effective_zone\":\"perimeter\""));

    // Configure user PIN in slot 0; invalid PIN rejected
    CHECK_EQ(post("/api/alarm/user", "{\"slot\":0,\"name\":\"Alice\",\"pin\":\"12\"}").code, 400);
    r = post("/api/alarm/user", "{\"slot\":0,\"name\":\"Alice\",\"pin\":\"2468\"}");
    CHECK_EQ(r.code, 200);
    r = get("/api/alarm");
    CHECK(r.bodyHas("\"slot\":0"));
    CHECK(r.bodyHas("\"name\":\"Alice\""));
    CHECK(!r.bodyHas("2468"));
    CHECK(!r.bodyHas("pinHash"));
    CHECK(!r.bodyHas("salt"));

    // Configure zone override
    CHECK_EQ(post("/api/alarm/zone", "{\"id\":\"BAD\",\"zone\":\"entry\"}").code, 400);
    r = post("/api/alarm/zone", "{\"id\":\"2JHL0001\",\"name\":\"Front Door\",\"zone\":\"entry\"}");
    CHECK_EQ(r.code, 200);
    r = get("/api/alarm");
    CHECK(r.bodyHas("\"zone\":\"entry\""));
    CHECK(r.bodyHas("\"configured\":true"));

    // Configure alarm settings
    CHECK_EQ(post("/api/alarm/config", "{\"siren_duration\":5}").code, 400);
    r = post("/api/alarm/config",
             "{\"mode\":\"gateway\",\"exit_delay\":15,\"entry_delay\":10,\"siren_duration\":60,"
             "\"auto_rearm\":false,\"beep_home\":true,\"beep_away\":false}");
    CHECK_EQ(r.code, 200);

    // Arm home -> switching to external while armed returns 409 -> wrong PIN disarm (403) -> 5 fails lockout (429) -> wait 30s -> disarm (200)
    r = post("/api/alarm", "{\"action\":\"arm_home\"}");
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("\"state\":\"armed_home\""));
    CHECK(downlinkArmed());

    r = post("/api/alarm/config", "{\"mode\":\"external\"}");
    CHECK_EQ(r.code, 409);
    CHECK(r.bodyHas("must_disarm_first"));

    for (int i = 0; i < 4; i++) {
        r = post("/api/alarm", "{\"action\":\"disarm\",\"pin\":\"0000\"}");
        CHECK_EQ(r.code, 403);
    }
    r = post("/api/alarm", "{\"action\":\"disarm\",\"pin\":\"0000\"}");
    CHECK_EQ(r.code, 429);
    CHECK(r.bodyHas("\"error\":\"locked\""));

    hostAdvanceMillis(30000);
    r = post("/api/alarm", "{\"action\":\"disarm\",\"pin\":\"2468\"}");
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("\"state\":\"disarmed\""));
    CHECK(!downlinkArmed());
}

TEST(web_api_e2e_pairing_status_and_revoke) {
    world(false, true);

    char gwHex[33] = {0};
    REQUIRE(e2eGetGatewayIdHex(gwHex));

    // Status exposes gateway_id and empty client list, never secret or group key
    Reply r = get("/api/e2e/status");
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas(std::string("\"gateway_id\":\"") + gwHex + "\""));
    CHECK(r.bodyHas("\"pairing_active\":false"));

    char secretHex[65] = {0};
    REQUIRE(e2eGetGatewaySecretHex(secretHex));
    CHECK(!r.bodyHas(secretHex));

    // Start pairing -> rejects non-https URLs, returns QR payload once and marks pairing active
    CHECK_EQ(post("/api/e2e/pair", "{\"name\":\"Phone\"}").code, 400);
    r = post("/api/e2e/pair", "{\"name\":\"Phone\",\"cloud_url\":\"http://relay.example.com\"}");
    CHECK_EQ(r.code, 400);
    CHECK(r.bodyHas("invalid_cloud_url"));
    r = post("/api/e2e/pair", "{\"name\":\"Bjorn Phone\",\"cloud_url\":\"https://relay.example.com\"}");
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("\"ok\":true"));
    CHECK(r.bodyHas("\"slot\":1"));
    CHECK(r.bodyHas("\"expires_sec\":120"));
    CHECK(r.bodyHas("\"url\":\"https://relay.example.com\""));
    CHECK(r.bodyHas("\"ck\":\""));

    r = get("/api/e2e/status");
    CHECK(r.bodyHas("\"pairing_active\":true"));

    // Confirm pairing -> client appears in status, pairing_active becomes false
    REQUIRE(e2eConfirmPairing(1, (uint32_t)millis()));
    r = get("/api/e2e/status");
    CHECK(r.bodyHas("\"slot\":1,\"name\":\"Bjorn Phone\",\"role\":\"admin\""));
    CHECK(r.bodyHas("\"pairing_active\":false"));

    // Revoke client -> removed, second revoke returns 404
    CHECK_EQ(post("/api/e2e/revoke", "{\"slot\":0}").code, 400);
    CHECK_EQ(post("/api/e2e/revoke", "{\"slot\":1}").code, 200);
    CHECK_EQ(post("/api/e2e/revoke", "{\"slot\":1}").code, 404);
}

TEST(web_portal_cloud_api) {
    world(false, true);

    Reply r = get("/api/cloud");
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("\"enabled\":false"));
    CHECK(r.bodyHas("\"configured\":false"));
    CHECK(r.bodyHas("\"prov_secret_set\":false"));

    // Reject insecure URL when enabling
    r = post("/api/cloud", "{\"url\":\"http://bad.example.com\",\"enabled\":true}");
    CHECK_EQ(r.code, 400);

    // Save valid cloud URL + provision secret
    r = post("/api/cloud", "{\"url\":\"https://relay.example.com\",\"provision_secret\":\"my-prov-sec\",\"enabled\":true}");
    CHECK_EQ(r.code, 200);

    r = get("/api/cloud");
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("\"enabled\":true"));
    CHECK(r.bodyHas("\"configured\":true"));
    CHECK(r.bodyHas("\"prov_secret_set\":true"));
    CHECK(r.bodyHas("\"url\":\"https://relay.example.com\""));
    CHECK(!r.bodyHas("my-prov-sec"));  // never expose provision_secret!

    // Fallback when cloud_url is omitted with wss:// configured normalizes to https:// in QR payload
    r = post("/api/cloud", "{\"url\":\"wss://relay.example.com:8443\",\"enabled\":true}");
    CHECK_EQ(r.code, 200);
    r = post("/api/e2e/pair", "{\"name\":\"WssFallback\"}");
    CHECK_EQ(r.code, 200);
    CHECK(r.bodyHas("\"url\":\"https://relay.example.com:8443\""));
}
