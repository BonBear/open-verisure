/**
 * @file test_net_policy.cpp
 * @brief Host tests of net_policy.h: when the gateway switches between Wi-Fi and Ethernet.
 */

#include "test.h"
#include "net_policy.h"

TEST(net_policy_ethernet_takes_over_only_after_the_hold_time) {
    NetPolicy p = {};
    CHECK(netPolicyStep(p, false, 100) == NET_SWITCH_NONE);
    CHECK(netPolicyStep(p, true, 1000) == NET_SWITCH_NONE);
    CHECK(netPolicyStep(p, true, 1000 + NET_ETH_HOLD_MS - 1) == NET_SWITCH_NONE);
    CHECK(p.link == NET_LINK_WIFI);
    CHECK(netPolicyStep(p, true, 1000 + NET_ETH_HOLD_MS) == NET_SWITCH_TO_ETH);
    CHECK(p.link == NET_LINK_ETH);
    CHECK(netPolicyStep(p, true, 1001 + NET_ETH_HOLD_MS) == NET_SWITCH_NONE);    // reported once
    CHECK(netPolicyStep(p, true, 100000) == NET_SWITCH_NONE);
}

TEST(net_policy_a_break_during_the_hold_time_starts_it_again) {
    NetPolicy p = {};
    netPolicyStep(p, true, 0);
    CHECK(netPolicyStep(p, false, 2000) == NET_SWITCH_NONE);                     // not on Ethernet yet
    CHECK(netPolicyStep(p, true, 2500) == NET_SWITCH_NONE);
    CHECK(netPolicyStep(p, true, 2500 + NET_ETH_HOLD_MS - 1) == NET_SWITCH_NONE);
    CHECK(netPolicyStep(p, true, 2500 + NET_ETH_HOLD_MS) == NET_SWITCH_TO_ETH);
}

TEST(net_policy_falls_back_to_wifi_at_once) {
    NetPolicy p = {};
    netPolicyStep(p, true, 0);
    REQUIRE(netPolicyStep(p, true, NET_ETH_HOLD_MS) == NET_SWITCH_TO_ETH);
    CHECK(netPolicyStep(p, false, NET_ETH_HOLD_MS + 1) == NET_SWITCH_TO_WIFI);
    CHECK(p.link == NET_LINK_WIFI);
    CHECK(netPolicyStep(p, false, NET_ETH_HOLD_MS + 2) == NET_SWITCH_NONE);      // reported once
    CHECK(netPolicyStep(p, true, 10000) == NET_SWITCH_NONE);                     // back: the hold time again
    CHECK(netPolicyStep(p, true, 10000 + NET_ETH_HOLD_MS) == NET_SWITCH_TO_ETH);
}

TEST(net_policy_remembers_whether_wifi_was_used_before_ethernet_took_over) {
    NetPolicy p = {};
    netPolicyStep(p, true, 0);                                     // boot with the cable in, no Wi-Fi
    REQUIRE(netPolicyStep(p, true, NET_ETH_HOLD_MS) == NET_SWITCH_TO_ETH);
    CHECK(!p.wifiBeforeEth);
    netPolicyStep(p, false, 10000);
    netPolicyStep(p, false, 11000, true);                          // on Wi-Fi for a while
    netPolicyStep(p, true, 20000);                                 // cable back, Wi-Fi gone meanwhile
    REQUIRE(netPolicyStep(p, true, 20000 + NET_ETH_HOLD_MS) == NET_SWITCH_TO_ETH);
    CHECK(p.wifiBeforeEth);
    netPolicyStep(p, false, 30000);
    netPolicyStep(p, true, 31000);
    REQUIRE(netPolicyStep(p, true, 31000 + NET_ETH_HOLD_MS) == NET_SWITCH_TO_ETH);
    CHECK(!p.wifiBeforeEth);                                       // forgotten at the last take-over
}

TEST(net_policy_hold_time_survives_the_millis_wrap) {
    NetPolicy p = {};
    const uint32_t start = 0xFFFFFFFFu - 1000u;
    netPolicyStep(p, true, start);
    CHECK(netPolicyStep(p, true, 0xFFFFFFFFu) == NET_SWITCH_NONE);
    CHECK(netPolicyStep(p, true, (uint32_t)(start + NET_ETH_HOLD_MS - 1)) == NET_SWITCH_NONE);
    CHECK(netPolicyStep(p, true, (uint32_t)(start + NET_ETH_HOLD_MS)) == NET_SWITCH_TO_ETH);
}
