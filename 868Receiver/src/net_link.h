/**
 * @file net_link.h
 * @brief The gateway's network link: the W5500 Ethernet port of the Waveshare ESP32-S3-ETH
 *        (BOARD_WAVESHARE_S3_ETH) with Wi-Fi as fallback, or Wi-Fi alone on every other board (the
 *        inline versions below: no Ethernet library, no static RAM).
 *        web_portal.cpp does the switching (webPortalLoop()); everything but the Ethernet event
 *        handler runs in loopTask.
 */

#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include "net_policy.h"

#ifdef BOARD_WAVESHARE_S3_ETH

/** Start the Ethernet port. If it does not start, this is logged once and only Wi-Fi is used. */
void netLinkInit();
/** Call on every pass of loop(). @return the link switch to carry out now, if any. */
NetSwitch netLinkLoop();
/** After NET_SWITCH_TO_ETH: Wi-Fi was connected before, so open connections may still use it. */
bool netTookOverFromWifi();
/** Either link has an address. */
bool netIsUp();
/** The address in use: Ethernet's if netOnEthernet(), else the station's. */
IPAddress netLocalIp();
/** The address in use is Ethernet's. */
bool netOnEthernet();
/** Ethernet has an address (also before it has taken over): the portal then does not trust the
 *  setup access point. */
bool netEthHasIp();
/** Cable and link partner present. */
bool netEthLinkUp();
/** Ethernet link speed in Mbit/s, 0 without a link. */
unsigned netEthSpeed();

#else

inline void netLinkInit() {}
inline NetSwitch netLinkLoop() { return NET_SWITCH_NONE; }
inline bool netTookOverFromWifi() { return false; }
inline bool netIsUp() { return WiFi.status() == WL_CONNECTED; }
inline IPAddress netLocalIp() { return WiFi.localIP(); }
inline bool netOnEthernet() { return false; }
inline bool netEthHasIp() { return false; }
inline bool netEthLinkUp() { return false; }
inline unsigned netEthSpeed() { return 0; }

#endif
