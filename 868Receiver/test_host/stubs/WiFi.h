/**
 * @file WiFi.h (host test stub)
 * @brief WiFiClient, IPAddress, the WiFi object and the few FreeRTOS calls that mqtt_manager.cpp
 *        uses, so the host test can compile that file. Nothing here talks to a network.
 */

#pragma once

#include <Arduino.h>
#include "Network.h"

#define WL_CONNECTED 3
#define pdPASS 1
#define pdTRUE 1
#define portMAX_DELAY 0xFFFFFFFFUL

typedef void* TaskHandle_t;
inline int xTaskCreate(void (*)(void*), const char*, unsigned, void*, int, TaskHandle_t* h) {
    if (h) *h = (TaskHandle_t)1;
    return pdPASS;
}
inline unsigned long ulTaskNotifyTake(int, unsigned long) { return 0; }
inline int xTaskNotifyGive(TaskHandle_t) { return 1; }

class IPAddress {
public:
    bool fromString(const char* s) {
        unsigned a, b, c, d;
        char tail;
        if (!s || sscanf(s, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4) return false;
        if (a > 255 || b > 255 || c > 255 || d > 255) return false;
        v_ = (a << 24) | (b << 16) | (c << 8) | d;
        return true;
    }
    String toString() const {
        char b[20];
        snprintf(b, sizeof(b), "%u.%u.%u.%u", (v_ >> 24) & 255, (v_ >> 16) & 255, (v_ >> 8) & 255, v_ & 255);
        return String(b);
    }
private:
    uint32_t v_ = 0;
};

class WiFiClient : public NetworkClient {
public:
    int connect(IPAddress, uint16_t, int32_t) { return 0; }
};

struct HostWiFi {
    int hostByName(const char*, IPAddress&) { return 0; }
    bool isConnected() { return false; }
    int status() { return 0; }
    String macAddress() { return String("02:00:00:00:00:01"); }
};
inline HostWiFi WiFi;
