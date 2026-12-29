/**
 * @file net_link.cpp
 * @brief Ethernet (W5500 on SPI3) of the Waveshare ESP32-S3-ETH, see net_link.h. The CC1101s use
 *        the Arduino global SPI (SPI2), which the radio task owns, so the W5500 has its own host.
 *
 *        "Ethernet has an address" is read from the interface, not from events: a lost lease is
 *        only reported 120 s late, and the same address regained is not reported at all. These
 *        reads do not block.
 *
 *        DNS: lwIP has one server table for all interfaces, and every DHCP start (station connect,
 *        Ethernet link-up) clears or replaces it. Each link's servers are therefore saved when its
 *        lease arrives, and those of the link in use are written back if the table differs.
 */

#include "net_link.h"

#ifdef BOARD_WAVESHARE_S3_ETH

#include <ETH.h>
#include <atomic>
#include "hardware_pins.h"

#define NET_DNS_SERVERS  2          // main and backup
#define NET_DNS_CHECK_MS 1000UL

static NetPolicy s_policy;
static std::atomic<uint32_t> s_ethDns[NET_DNS_SERVERS];    // each link's servers (IPv4), 0 = none saved
static std::atomic<uint32_t> s_wifiDns[NET_DNS_SERVERS];
static bool s_started = false;

/** Ethernet is usable: link up and an address. */
static bool ethUp() {
    return s_started && ETH.linkUp() && (uint32_t)ETH.localIP() != 0;
}

/** Event task: save the servers of the lease that just arrived (0.0.0.0 never replaces a saved one). */
static void saveDns(std::atomic<uint32_t>* saved, const NetworkInterface& nif) {
    for (uint8_t i = 0; i < NET_DNS_SERVERS; i++) {
        const uint32_t ip = (uint32_t)nif.dnsIP(i);
        if (ip) saved[i].store(ip, std::memory_order_release);
    }
}

/** Event task: the link went down; the next one may be another network and reports its lease again. */
static void forgetDns(std::atomic<uint32_t>* saved) {
    for (uint8_t i = 0; i < NET_DNS_SERVERS; i++) saved[i].store(0, std::memory_order_release);
}

/** Write the saved DNS servers of the link in use back if the shared table differs. */
static void restoreDns(const std::atomic<uint32_t>* saved, NetworkInterface& nif, const char* name) {
    for (uint8_t i = 0; i < NET_DNS_SERVERS; i++) {
        const uint32_t want = saved[i].load(std::memory_order_acquire);
        if (want && (uint32_t)nif.dnsIP(i) != want) {
            nif.dnsIP(i, IPAddress(want));
            Serial.printf("[Net] Restored %s DNS server %u: %s\n", name, (unsigned)i,
                          IPAddress(want).toString().c_str());
        }
    }
}

void netLinkInit() {
    // runs in the event task
    Network.onEvent([](arduino_event_id_t event) {
        switch (event) {
            case ARDUINO_EVENT_ETH_GOT_IP:            saveDns(s_ethDns, ETH); break;
            case ARDUINO_EVENT_ETH_DISCONNECTED:
            case ARDUINO_EVENT_ETH_STOP:              forgetDns(s_ethDns); break;
            case ARDUINO_EVENT_WIFI_STA_GOT_IP:       saveDns(s_wifiDns, WiFi.STA); break;
            case ARDUINO_EVENT_WIFI_STA_DISCONNECTED: forgetDns(s_wifiDns); break;
            default: break;
        }
    });
    s_started = ETH.begin(ETH_PHY_W5500, 1, W5500_PIN_CS, W5500_PIN_INT, W5500_PIN_RST, SPI3_HOST,
                          W5500_PIN_SCK, W5500_PIN_MISO, W5500_PIN_MOSI);
    if (!s_started) Serial.println("[Net] ERROR: W5500 Ethernet did not start, using Wi-Fi only");
}

NetSwitch netLinkLoop() {
    static uint32_t s_lastDnsMs = 0;
    const uint32_t now = (uint32_t)millis();
    const NetSwitch sw = netPolicyStep(s_policy, ethUp(), now, WiFi.status() == WL_CONNECTED);
    if (sw == NET_SWITCH_TO_ETH || now - s_lastDnsMs >= NET_DNS_CHECK_MS) {
        s_lastDnsMs = now;
        if (netOnEthernet()) {
            restoreDns(s_ethDns, ETH, "Ethernet");
        } else if (WiFi.status() == WL_CONNECTED) {
            restoreDns(s_wifiDns, WiFi.STA, "Wi-Fi");
        }
    }
    return sw;
}

bool netTookOverFromWifi() {
    return s_policy.wifiBeforeEth;
}

bool netOnEthernet() {
    // during the hold time Ethernet counts only while there is no Wi-Fi connection
    return ethUp() && (s_policy.link == NET_LINK_ETH || WiFi.status() != WL_CONNECTED);
}

bool netIsUp() {
    return WiFi.status() == WL_CONNECTED || ethUp();
}

IPAddress netLocalIp() {
    return netOnEthernet() ? ETH.localIP() : WiFi.localIP();
}

bool netEthHasIp() {
    return s_started && (uint32_t)ETH.localIP() != 0;   // any address, whatever the link says
}

bool netEthLinkUp() {
    return s_started && ETH.linkUp();
}

unsigned netEthSpeed() {
    return netEthLinkUp() ? ETH.linkSpeed() : 0;
}

#endif  // BOARD_WAVESHARE_S3_ETH
