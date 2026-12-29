/**
 * @file net_policy.h
 * @brief Which link carries the gateway's traffic: Ethernet (primary) or Wi-Fi (fallback).
 *        Pure state machine without Arduino dependencies, host-tested (test_net_policy.cpp).
 */

#pragma once

#include <stdint.h>

/** Ethernet must have held its address this long, without a break, before it takes over. */
#define NET_ETH_HOLD_MS 3000UL

enum NetLink : uint8_t { NET_LINK_WIFI = 0, NET_LINK_ETH };
enum NetSwitch : uint8_t { NET_SWITCH_NONE = 0, NET_SWITCH_TO_ETH, NET_SWITCH_TO_WIFI };

/** Zero-initialized = on Wi-Fi, no Ethernet address seen. */
struct NetPolicy {
    NetLink link;
    bool holding;          // Ethernet has an address, the hold time is running
    uint32_t sinceMs;      // start of the hold time
    bool wifiUsed;         // Wi-Fi has been connected since Ethernet last took over
    bool wifiBeforeEth;    // the value of wifiUsed at the last NET_SWITCH_TO_ETH
};

/**
 * @brief One step of the state machine.
 * @param ethHasIp Ethernet has an address now.
 * @param nowMs millis() (wrap-safe: only differences are used).
 * @param wifiUp The Wi-Fi station is connected now.
 * @return The switch made by this step (returned once), else NET_SWITCH_NONE.
 */
inline NetSwitch netPolicyStep(NetPolicy& p, bool ethHasIp, uint32_t nowMs, bool wifiUp = false) {
    if (wifiUp) p.wifiUsed = true;
    if (!ethHasIp) {                       // lost: fall back at once
        p.holding = false;
        if (p.link != NET_LINK_ETH) return NET_SWITCH_NONE;
        p.link = NET_LINK_WIFI;
        return NET_SWITCH_TO_WIFI;
    }
    if (p.link == NET_LINK_ETH) return NET_SWITCH_NONE;
    if (!p.holding) {
        p.holding = true;
        p.sinceMs = nowMs;
        return NET_SWITCH_NONE;
    }
    if ((uint32_t)(nowMs - p.sinceMs) < NET_ETH_HOLD_MS) return NET_SWITCH_NONE;
    p.holding = false;
    p.link = NET_LINK_ETH;
    p.wifiBeforeEth = p.wifiUsed;
    p.wifiUsed = false;
    return NET_SWITCH_TO_ETH;
}
