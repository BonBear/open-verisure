/**
 * @file PubSubClient.h (host test stub)
 * @brief Records the publishes and subscribes of mqtt_manager.cpp; never connects by itself.
 *        A test that needs a connected broker (the streaming picture publish) sets the shared
 *        host* members below, which every translation unit of the test binary sees, and calls
 *        hostReset() when done.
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
    bool connected() { return hostConnected; }
    int state() { return 0; }
    bool loop() { return false; }
    bool connect(const char*, const char*, const char*, const char*, uint8_t, bool, const char*) { return false; }
    bool publish(const char* topic, const char* payload, bool retained = false) {
        published.push_back(std::make_pair(std::string(topic), std::string(payload)));
        lastRetained = retained;
        return true;
    }
    bool subscribe(const char*) { return true; }
    bool beginPublish(const char* topic, unsigned int len, bool retained) {
        hostStreamTopic = topic;
        hostStreamLen = len;
        hostStreamRetained = retained;
        hostStream.clear();
        return hostBeginOk;
    }
    size_t write(const uint8_t* d, size_t n) {
        if (hostWriteShort && n > 0) n--;               // a stalled socket: one byte short
        hostStream.insert(hostStream.end(), d, d + n);
        return n;
    }
    bool endPublish() { return hostEndOk; }

    /* shared by all translation units (C++17 inline variables) */
    static inline bool hostConnected = false;       // connected()
    static inline bool hostBeginOk = true;          // beginPublish() result
    static inline bool hostEndOk = true;            // endPublish() result
    static inline bool hostWriteShort = false;      // write() takes one byte less than offered
    static inline std::string hostStreamTopic;      // the last beginPublish()
    static inline unsigned hostStreamLen = 0;
    static inline bool hostStreamRetained = false;
    static inline std::vector<uint8_t> hostStream;  // what write() took since then
    static void hostReset() {
        hostConnected = false;
        hostBeginOk = hostEndOk = true;
        hostWriteShort = false;
        hostStreamTopic.clear();
        hostStreamLen = 0;
        hostStreamRetained = false;
        hostStream.clear();
    }

    Callback cb_ = nullptr;
    std::vector<std::pair<std::string, std::string>> published;   // (topic, payload)
    bool lastRetained = false;
};
