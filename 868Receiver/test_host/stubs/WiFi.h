/**
 * @file WiFi.h (host test stub)
 * @brief WiFiClient, IPAddress (in Network.h), the WiFi object and the few FreeRTOS calls that
 *        mqtt_manager.cpp uses, so the host tests can compile that file and web_portal.cpp.
 *        Nothing here talks to a network: the WiFi object only holds the state a test sets.
 */

#pragma once

#include <Arduino.h>
#include "Network.h"

#define WL_CONNECTED 3
#define pdPASS 1
#define pdTRUE 1
#define portMAX_DELAY 0xFFFFFFFFUL

typedef int wl_status_t;
typedef void* TaskHandle_t;
inline int xTaskCreate(void (*)(void*), const char*, unsigned, void*, int, TaskHandle_t* h) {
    static int s_dummyTask;
    if (h) *h = &s_dummyTask;
    return pdPASS;
}
inline unsigned long ulTaskNotifyTake(int, unsigned long) { return 0; }
inline int xTaskNotifyGive(TaskHandle_t) { return 1; }

class WiFiClient : public NetworkClient {
public:
    int connect(IPAddress, uint16_t, int32_t) { return 0; }
};

/* ---- what web_portal.cpp uses of the Wi-Fi driver ----------------------------------------------- */
enum wifi_mode_t { WIFI_OFF = 0, WIFI_STA, WIFI_AP, WIFI_AP_STA };
typedef int wifi_auth_mode_t;
enum {
    WIFI_AUTH_OPEN = 0,
    WIFI_AUTH_WPA_PSK = 2,
    WIFI_AUTH_WPA2_PSK = 3,
    WIFI_AUTH_WPA_WPA2_PSK = 4,
    WIFI_AUTH_WPA2_ENTERPRISE = 5,
    WIFI_AUTH_WPA3_PSK = 6,
    WIFI_AUTH_WPA2_WPA3_PSK = 7
};
#define WIFI_SCAN_RUNNING (-1)
#define WIFI_SCAN_FAILED  (-2)
enum WiFiEvent_t { ARDUINO_EVENT_WIFI_STA_GOT_IP = 1, ARDUINO_EVENT_WIFI_STA_DISCONNECTED = 2 };
struct WiFiEventInfo_t {
    struct { uint8_t reason; } wifi_sta_disconnected;
};
typedef void (*WiFiEventCb)(WiFiEvent_t, WiFiEventInfo_t);

struct HostWiFi {
    wifi_mode_t modeVal = WIFI_STA;
    int statusVal = 0;                         // status(): 0 = not connected, WL_CONNECTED = 3
    IPAddress apIp{(192u << 24) | (168u << 16) | (4u << 8) | 1u};          // 192.168.4.1
    IPAddress staIp{(192u << 24) | (168u << 16) | (1u << 8) | 50u};        // 192.168.1.50
    int staRssi = -60;
    int scanResult = WIFI_SCAN_FAILED;         // scanComplete(): count, or RUNNING / FAILED
    int scanStarts = 0;                        // scanNetworks() calls
    int scanDeletes = 0;
    String scanSsid = String("Net");

    int hostByName(const char*, IPAddress&) { return 0; }
    bool isConnected() { return statusVal == WL_CONNECTED; }
    int status() { return statusVal; }
    String macAddress() { return String("02:00:00:00:00:01"); }

    void onEvent(WiFiEventCb) {}
    bool mode(wifi_mode_t m) { modeVal = m; return true; }
    wifi_mode_t getMode() { return modeVal; }
    void setSleep(bool) {}
    void setAutoReconnect(bool) {}
    int begin(const char*, const char*) { return 0; }
    bool disconnect(bool = false, bool = false) { return true; }
    bool softAP(const char*, const char*) { return true; }
    bool softAPdisconnect(bool) { return true; }
    IPAddress softAPIP() { return apIp; }
    IPAddress localIP() { return staIp; }
    int RSSI() { return staRssi; }
    int RSSI(int) { return -70; }
    int channel(int) { return 6; }
    String BSSIDstr(int) { return String("AA:BB:CC:DD:EE:FF"); }
    String SSID() { return String("HomeNet"); }
    String SSID(int) { return scanSsid; }
    wifi_auth_mode_t encryptionType(int) { return WIFI_AUTH_WPA2_PSK; }
    int scanComplete() { return scanResult; }
    int scanNetworks(bool, bool = false) { scanStarts++; scanResult = WIFI_SCAN_RUNNING; return WIFI_SCAN_RUNNING; }
    void scanDelete() { scanDeletes++; scanResult = WIFI_SCAN_FAILED; }
};
inline HostWiFi WiFi;
