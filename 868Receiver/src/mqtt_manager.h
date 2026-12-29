/**
 * @file mqtt_manager.h
 * @brief MQTT Client, Connection Management & Telemetry Publisher
 *
 * Handles MQTT broker connectivity, automated Home Assistant auto-discovery
 * announcement, telemetry packet publishing, and periodic gateway heartbeats.
 */

#pragma once

#include <Arduino.h>
#include "crypto.h"

/**
 * @brief Initialize MQTT client buffer and internal state tracking.
 */
void mqttInit();

/**
 * @brief Non-blocking MQTT service loop.
 * @param currentRssi Background RF signal/noise in dBm.
 * @param marcstate Radio modem state register.
 * @param totalPackets Total received packets counter.
 * @note Call regularly from main loop. Handles auto-reconnect and periodic heartbeats.
 */
void mqttLoop(int currentRssi, uint8_t marcstate, uint32_t totalPackets);

/**
 * @brief Publish a decrypted sensor telemetry packet to MQTT.
 * @param telem Decrypted and authenticated telemetry packet.
 * @details Also publishes Home Assistant discovery payload if this device hasn't been seen yet.
 */
void mqttPublishTelemetry(const VerisureTelemetry& telem);

/**
 * @brief Check that a camera JPEG payload fits PubSubClient 2.8's uint16_t remaining length.
 * PubSubClient::buildHeader() takes uint16_t length = 2 + topicLen + payloadLen; larger
 * payloads wrap modulo 65536 and corrupt the MQTT TCP stream.
 */
static inline bool mqttCameraImageLengthOk(size_t topicLen, size_t payloadLen) {
    return payloadLen > 0 && topicLen <= 65533U && payloadLen <= 65533U - topicLen;
}

/**
 * @brief Publish a camera JPEG binary image to Home Assistant.
 * @param deviceId 8-character sensor identifier.
 * @param jpegBuf Pointer to JPEG byte array.
 * @param len Size of JPEG in bytes.
 * @return True if published successfully.
 */
bool mqttPublishCameraImage(const char* deviceId, const uint8_t* jpegBuf, size_t len);

/**
 * @brief Check if the gateway is currently connected to the MQTT broker.
 * @return True if connected.
 */
bool mqttIsConnected();

/** Publish verisure/gateway/state at the next mqttLoop() instead of after up to 30 s. */
void mqttRequestGatewayState();

/** The network link changed: drop the broker socket and allow a new attempt at once. */
void mqttNetworkChanged();

/** Publish the current alarm state (retained) after it changed outside MQTT, e.g. on the CLI. */
void mqttPublishAlarmState();

/** Republish alarm discovery (e.g. after user PIN or alarm mode changes) if connected. */
void mqttRepublishAlarmDiscovery();

/**
 * @brief Get human-readable connection status string.
 * @return "Connected (IP:Port)" or "Disconnected / Retrying...".
 */
String mqttGetStatusString();
