/**
 * @file Network.h (host test stub)
 * @brief NetworkClient / NetworkServer on scripted in-memory sockets, for the GuardedWebServer and
 *        mqtt_manager host tests. A test queues a HostSocket (hostNetQueue) holding the bytes the
 *        peer sends; the code under test accepts it, reads it and writes its reply into out.
 *        Time is the fake millis(): the bytes of a "trickling" socket arrive per delay() call.
 */

#pragma once

#include <Arduino.h>
#include <memory>
#include <string>
#include <vector>

/** IPv4 address (WiFi.h and the web portal use it; here so NetworkClient::remoteIP() can return one). */
class IPAddress {
public:
    IPAddress() {}
    explicit IPAddress(uint32_t v) : v_(v) {}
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
    operator uint32_t() const { return v_; }
private:
    uint32_t v_ = 0;
};

struct HostSocket {
    uint32_t remoteIp = 0xC0A80164u;   // 192.168.1.100: the peer address (NetworkClient::remoteIP())
    uint32_t localIp = 0xC0A80401u;    // 192.168.4.1: the address it came in on (localIP())
    std::string in;              // everything the peer sends
    size_t pos = 0;              // consumed by the code under test
    size_t visible;              // bytes that have arrived so far (all of them unless trickled)
    size_t dripPerMs = 0;        // trickle: this many more bytes arrive per ms of delay()
    bool peerClosed = false;     // the peer closed after sending in: connected() ends with the data
    bool stopped = false;        // stop() was called
    std::string out;             // what the code under test wrote

    explicit HostSocket(const std::string& data) : in(data), visible(data.size()) {}
};

class NetworkClient {
public:
    NetworkClient() {}
    explicit NetworkClient(std::shared_ptr<HostSocket> s) : s_(s) {}
    NetworkClient(const NetworkClient&) = default;
    NetworkClient& operator=(const NetworkClient&) = default;
    virtual ~NetworkClient() {}

    explicit operator bool() const { return s_ != nullptr; }

    virtual int read() {
        if (!s_ || s_->stopped || s_->pos >= s_->visible) return -1;
        return (uint8_t)s_->in[s_->pos++];
    }
    virtual int read(uint8_t* buf, size_t size) {
        if (!s_ || s_->stopped) return -1;
        if (s_->pos >= s_->visible) return connected() ? 0 : -1;
        size_t n = s_->visible - s_->pos;
        if (n > size) n = size;
        memcpy(buf, s_->in.data() + s_->pos, n);
        s_->pos += n;
        return (int)n;
    }
    virtual size_t write(const uint8_t* buf, size_t size) {
        if (!s_ || s_->stopped) return 0;
        s_->out.append((const char*)buf, size);
        return size;
    }
    virtual size_t write(uint8_t b) { return write(&b, 1); }
    virtual int available() { return (s_ && !s_->stopped) ? (int)(s_->visible - s_->pos) : 0; }
    virtual bool connected() {
        return s_ && !s_->stopped && (!s_->peerClosed || s_->pos < s_->in.size());
    }
    virtual void stop() { if (s_) s_->stopped = true; }
    void clear() { if (s_) s_->pos = s_->visible; }   // drop the input that is pending
    IPAddress remoteIP() const { return IPAddress(s_ ? s_->remoteIp : 0u); }
    IPAddress localIP() const { return IPAddress(s_ ? s_->localIp : 0u); }

private:
    std::shared_ptr<HostSocket> s_;
};

class NetworkServer {
public:
    explicit NetworkServer(uint16_t = 80) {}
    void begin() {}
    void setNoDelay(bool) {}
    NetworkClient accept();                  // the next queued socket, or an empty client
};

/** Queue a socket for the server's next accept(); the returned pointer lets the test inspect and
 *  change it (out, stopped, in/visible to deliver more data later). */
std::shared_ptr<HostSocket> hostNetQueue(const std::string& data);
/** Forget queued and trickling sockets (call at the start of a test). */
void hostNetReset();
