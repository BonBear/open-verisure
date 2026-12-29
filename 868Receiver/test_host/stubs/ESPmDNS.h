/**
 * @file ESPmDNS.h (host test stub)
 * @brief MDNS.begin() of web_portal.cpp: counted, nothing is announced.
 */

#pragma once

#include <Arduino.h>

struct HostMdns {
    int begins = 0;
    bool begin(const char*) { begins++; return true; }
    void end() {}
};
inline HostMdns MDNS;
