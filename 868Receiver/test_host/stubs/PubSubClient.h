/**
 * @file PubSubClient.h (host test stub)
 * @brief Records the publishes and subscribes of mqtt_manager.cpp; never connects.
 */

#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <string>
#include <utility>
#include <vector>

class PubSubClient {
public:
    typedef void (*Callback)(char*, byte*, unsigned int);

    explicit PubSubClient(NetworkClient&) {}
    bool setBufferSize(uint16_t) { return true; }
    PubSubClient& setCallback(Callback cb) { cb_ = cb; return *this; }
    PubSubClient& setServer(IPAddress, uint16_t) { return *this; }
    PubSubClient& setSocketTimeout(uint16_t) { return *this; }
    bool connected() { return false; }
    int state() { return 0; }
    bool loop() { return false; }
    bool connect(const char*, const char*, const char*, const char*, uint8_t, bool, const char*) { return false; }
    bool publish(const char* topic, const char* payload, bool retained = false) {
        published.push_back(std::make_pair(std::string(topic), std::string(payload)));
        lastRetained = retained;
        return true;
    }
    bool subscribe(const char*) { return true; }
    bool beginPublish(const char*, unsigned int, bool) { return false; }
    size_t write(const uint8_t*, size_t n) { return n; }
    bool endPublish() { return false; }

    Callback cb_ = nullptr;
    std::vector<std::pair<std::string, std::string>> published;   // (topic, payload)
    bool lastRetained = false;
};
