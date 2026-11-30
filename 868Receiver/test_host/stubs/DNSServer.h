/**
 * @file DNSServer.h (host test stub)
 * @brief The captive-portal DNS server of web_portal.cpp: only its state is kept.
 */

#pragma once

#include <Arduino.h>
#include "WiFi.h"

class DNSServer {
public:
    bool started = false;
    int processed = 0;
    bool start(uint16_t, const char*, IPAddress) { started = true; return true; }
    void stop() { started = false; }
    void processNextRequest() { processed++; }
};
