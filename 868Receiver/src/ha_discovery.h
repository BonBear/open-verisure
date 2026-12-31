/**
 * @file ha_discovery.h
 * @brief Home Assistant MQTT Auto-Discovery Generator for Verisure Sensors & Gateway
 *
 * This component formats MQTT topics and JSON discovery payloads conforming to the
 * official Home Assistant Core MQTT Discovery Specification:
 * https://www.home-assistant.io/integrations/mqtt/#mqtt-discovery
 *
 * Discovery topic format:
 *   `<discovery_prefix>/<component>/<node_id>/<object_id>/config`
 *   e.g.: `homeassistant/binary_sensor/verisure_2JHL2MVN_contact/config`
 *
 * Each sensor automatically exposes 6 distinct Home Assistant entities:
 * 1. Contact (Door Sensor, device_class: door) - binary_sensor
 * 2. Vibration (Shock / Break-in Sensor) - binary_sensor
 * 3. Tamper (Sabotage / Cover Sensor) - binary_sensor
 * 4. Battery (Battery Percentage 0-100%) - sensor
 * 5. Battery Voltage (Millivolts mV) - sensor
 * 6. Signal Strength (RF RSSI in dBm) - sensor
 */

#pragma once

#include <Arduino.h>
#include "crypto.h"
#include "downlink.h"
#include "gateway_diag.h"
#include "ups_monitor.h"
#include "tamper_monitor.h"

/**
 * @struct HaEntityDef
 * @brief Metadata definition for an exposed Home Assistant entity.
 */
struct HaEntityDef {
    const char* key;         /**< JSON key identifier (e.g. "contact", "battery") */
    const char* component;   /**< HA platform ("binary_sensor" or "sensor") */
    const char* name;        /**< Friendly entity name displayed in HA UI */
    const char* deviceClass; /**< HA device class (e.g. "opening", "tamper", "battery") */
    const char* stateClass;  /**< HA state class ("measurement" for continuous gauges) */
    const char* unit;        /**< Unit of measurement ("%", "mV", "dBm") */
    const char* valTpl;      /**< Jinja2 value template extracting from state JSON */
    const char* plOn;        /**< Payload value representing ON/OPEN state */
    const char* plOff;       /**< Payload value representing OFF/CLOSED state */
    const char* category;    /**< Entity category ("diagnostic" or nullptr) */
};

/**
 * @brief Check if a sensor ID belongs to a Verisure Motion Detector Camera (GW MD CAM2).
 * @param deviceId 8-character sensor identifier.
 * @return True if device is a motion detector camera (e.g. "2NCE...").
 */
bool haIsMotionCameraSensor(const char* deviceId);

/**
 * @brief Check if a sensor ID belongs to a Verisure Siren (GW-SI).
 * @param deviceId 8-character sensor identifier.
 * @return True if device is a siren (e.g. "2S5F...").
 */
bool haIsSirenSensor(const char* deviceId);

/**
 * @brief Get total number of entity definitions exposed per door/window sensor node.
 * @return Number of sensor entities (typically 6).
 */
int haDiscoveryGetSensorEntityCount();

/**
 * @brief Get door/window entity definition by zero-based index.
 * @param idx Index from 0 to count-1.
 * @return Pointer to HaEntityDef structure.
 */
const HaEntityDef* haDiscoveryGetSensorEntityDef(int idx);

/**
 * @brief Get total number of entity definitions exposed per motion camera sensor node.
 * @return Number of motion sensor entities (5).
 */
int haDiscoveryGetMotionSensorEntityCount();

/**
 * @brief Get motion camera entity definition by zero-based index.
 * @param idx Index from 0 to count-1.
 * @return Pointer to HaEntityDef structure.
 */
const HaEntityDef* haDiscoveryGetMotionSensorEntityDef(int idx);

/**
 * @brief Get total number of sensor entity definitions exposed per siren node.
 * @return Number of siren sensor entities (4).
 */
int haDiscoveryGetSirenEntityCount();

/**
 * @brief Get siren sensor entity definition by zero-based index.
 * @param idx Index from 0 to count-1.
 * @return Pointer to HaEntityDef structure.
 */
const HaEntityDef* haDiscoveryGetSirenEntityDef(int idx);

/**
 * @brief Get total number of sensor entity definitions exposed per smoke detector node.
 * @return Number of smoke detector entities (12).
 */
int haDiscoveryGetSmokeEntityCount();

/**
 * @brief Get smoke detector entity definition by zero-based index.
 * @param idx Index from 0 to count-1.
 * @return Pointer to HaEntityDef structure.
 */
const HaEntityDef* haDiscoveryGetSmokeEntityDef(int idx);

/**
 * @brief Get total number of entity definitions exposed per GW-SVK Siren Voice Keypad node.
 * @return Number of GW-SVK entities (7).
 */
int haDiscoveryGetSvkEntityCount();

/**
 * @brief Get GW-SVK Siren Voice Keypad entity definition by zero-based index.
 * @param idx Index from 0 to count-1.
 * @return Pointer to HaEntityDef structure.
 */
const HaEntityDef* haDiscoveryGetSvkEntityDef(int idx);

/**
 * @brief Construct MQTT config discovery topic for a Smoke Fast Wake (WOR) switch.
 * @param deviceId 8-character sensor identifier.
 * @return Full topic string: `homeassistant/switch/verisure_<deviceId>_fast_wake/config`.
 */
String haDiscoveryBuildSmokeFastWakeTopic(const char* deviceId);

/**
 * @brief Construct JSON payload for Smoke Fast Wake (WOR) switch auto-discovery.
 * @param deviceId 8-character sensor identifier.
 * @param baseTopic Base MQTT topic (e.g. "verisure").
 * @return JSON configuration string for Home Assistant MQTT Switch entity (< 850 B).
 */
String haDiscoveryBuildSmokeFastWakePayload(const char* deviceId, const char* baseTopic);

/**
 * @brief Construct MQTT config discovery topic for a Smoke Stop Sound button.
 * @param deviceId 8-character sensor identifier.
 * @return Full topic string: `homeassistant/button/verisure_<deviceId>_smoke_stop/config`.
 */
String haDiscoveryBuildSmokeStopTopic(const char* deviceId);

/**
 * @brief Construct JSON payload for Smoke Stop Sound button auto-discovery.
 * @param deviceId 8-character sensor identifier.
 * @param baseTopic Base MQTT topic (e.g. "verisure").
 * @return JSON configuration string for Home Assistant MQTT Button entity (< 850 B).
 */
String haDiscoveryBuildSmokeStopPayload(const char* deviceId, const char* baseTopic);

/**
 * @brief Construct MQTT config discovery topic for a Smoke Chirp button.
 * @param deviceId 8-character sensor identifier.
 * @return Full topic string: `homeassistant/button/verisure_<deviceId>_smoke_chirp/config`.
 */
String haDiscoveryBuildSmokeChirpTopic(const char* deviceId);

/**
 * @brief Construct JSON payload for Smoke Chirp button auto-discovery.
 * @param deviceId 8-character sensor identifier.
 * @param baseTopic Base MQTT topic (e.g. "verisure").
 * @return JSON configuration string for Home Assistant MQTT Button entity (< 850 B).
 */
String haDiscoveryBuildSmokeChirpPayload(const char* deviceId, const char* baseTopic);

/**
 * @brief Return canonical language name for smoke voice language 0..15 ("Swedish" if > 15).
 */
const char* haSmokeLanguageName(uint8_t lang);

/**
 * @brief Parse smoke voice language from canonical name (case-insensitive) or decimal 0..15.
 *        Trims ASCII whitespace; rejects trailing junk, signs, decimals, and out-of-range ints.
 */
bool haSmokeParseLanguage(const char* str, uint8_t* outLang);

/**
 * @brief Construct MQTT config discovery topic for a Smoke Voice Language select entity.
 * @param deviceId 8-character sensor identifier.
 * @return Full topic string: `homeassistant/select/verisure_<deviceId>_language/config`.
 */
String haDiscoveryBuildSmokeLanguageTopic(const char* deviceId);

/**
 * @brief Construct JSON payload for Smoke Voice Language select auto-discovery.
 * @param deviceId 8-character sensor identifier.
 * @param baseTopic Base MQTT topic (e.g. "verisure").
 * @return JSON configuration string for Home Assistant MQTT Select entity (< 850 B).
 */
String haDiscoveryBuildSmokeLanguagePayload(const char* deviceId, const char* baseTopic);

/**
 * @brief Construct MQTT config discovery topic for a Siren entity.
 * @param deviceId 8-character sensor identifier.
 * @return Full topic string: `homeassistant/siren/verisure_<deviceId>_siren/config`.
 */
String haDiscoveryBuildSirenTopic(const char* deviceId);

/**
 * @brief Construct JSON payload for Siren auto-discovery.
 * @param deviceId 8-character sensor identifier.
 * @param baseTopic Base MQTT topic (e.g. "verisure").
 * @return JSON configuration string for Home Assistant MQTT Siren entity.
 */
String haDiscoveryBuildSirenPayload(const char* deviceId, const char* baseTopic);

/**
 * @brief Construct MQTT config discovery topic for a Siren Fast Wake (Doorbell) switch.
 * @param deviceId 8-character sensor identifier.
 * @return Full topic string: `homeassistant/switch/verisure_<deviceId>_fast_wake/config`.
 */
String haDiscoveryBuildSirenFastWakeTopic(const char* deviceId);

/**
 * @brief Construct JSON payload for Siren Fast Wake (Doorbell) switch auto-discovery.
 * @param deviceId 8-character sensor identifier.
 * @param baseTopic Base MQTT topic (e.g. "verisure").
 * @return JSON configuration string for Home Assistant MQTT Switch entity (< 1024 B).
 */
String haDiscoveryBuildSirenFastWakePayload(const char* deviceId, const char* baseTopic);

/**
 * @brief Construct MQTT config discovery topic for a sensor entity.
 * @param deviceId 8-character sensor identifier.
 * @param def Entity definition pointer.
 * @return Full topic string: `homeassistant/<component>/verisure_<deviceId>_<key>/config`.
 */
String haDiscoveryBuildTopic(const char* deviceId, const HaEntityDef* def);

/**
 * @brief Construct MQTT config discovery topic for a Motion Detector Camera.
 * @param deviceId 8-character sensor identifier.
 * @return Full topic string: `homeassistant/camera/verisure_<deviceId>_camera/config`.
 */
String haDiscoveryBuildCameraTopic(const char* deviceId);

/**
 * @brief Construct JSON payload for Motion Detector Camera auto-discovery.
 * @param deviceId 8-character sensor identifier.
 * @param baseTopic Base MQTT topic (e.g. "verisure").
 * @return JSON configuration string for Home Assistant MQTT Camera entity.
 */
String haDiscoveryBuildCameraPayload(const char* deviceId, const char* baseTopic);

/**
 * @brief Construct JSON payload for sensor entity auto-discovery.
 * @param deviceId 8-character sensor identifier.
 * @param def Entity definition pointer.
 * @param baseTopic Base MQTT topic configured on gateway (e.g. "verisure").
 * @param isSmoke True when the device is a smoke detector (VerisureTelemetry::isSmoke); ignored
 *        for camera and siren ID prefixes.
 * @param isSvk True when the device is a GW-SVK Siren Voice Keypad (VerisureTelemetry::isSvk);
 *        ignored for camera, siren, and smoke devices.
 * @return JSON configuration string with device metadata, identifiers, and connections.
 */
String haDiscoveryBuildPayload(const char* deviceId, const HaEntityDef* def, const char* baseTopic,
                               bool isSmoke, bool isSvk = false);

/**
 * @brief Construct telemetry state topic for a sensor node.
 * @param deviceId 8-character sensor identifier.
 * @param baseTopic Base MQTT topic (e.g. "verisure").
 * @return Full topic string: `<baseTopic>/<deviceId>/state`.
 */
String haStateBuildTopic(const char* deviceId, const char* baseTopic);

/**
 * @brief Serialize a VerisureTelemetry struct into a JSON state message.
 * @param telem Validated telemetry data.
 * @return JSON payload containing contact, vibration, button, battery, etc.
 */
String haStateBuildPayload(const VerisureTelemetry& telem, uint8_t smokeLang = DOWNLINK_SMOKE_DEFAULT_LANG);

/**
 * @brief Get total number of entity definitions exposed for the gateway itself.
 * @return Gateway entity count (RF RSSI, packet count, active sensors, diagnostics).
 */
int haDiscoveryGetGatewayEntityCount();

/** Entities of the UPS (ups_monitor.h), only announced when one was found. Same topics as the gateway's. */
int haDiscoveryGetUpsEntityCount();
const HaEntityDef* haDiscoveryGetUpsEntityDef(int idx);

/** Entities of the tamper switches (tamper_monitor.h), only announced by the OpenVerisure gateway board. */
int haDiscoveryGetTamperEntityCount();
const HaEntityDef* haDiscoveryGetTamperEntityDef(int idx);

/**
 * @brief Get gateway entity definition by zero-based index.
 * @param idx Index from 0 to count-1.
 * @return Pointer to HaEntityDef structure.
 */
const HaEntityDef* haDiscoveryGetGatewayEntityDef(int idx);

/**
 * @brief Construct MQTT config discovery topic for a gateway entity.
 * @param def Entity definition pointer.
 * @return Full topic string.
 */
String haDiscoveryBuildGatewayTopic(const HaEntityDef* def);

/**
 * @brief Construct JSON payload for gateway entity auto-discovery.
 * @param def Entity definition pointer.
 * @param baseTopic Base MQTT topic.
 * @return JSON configuration string.
 */
String haDiscoveryBuildGatewayPayload(const HaEntityDef* def, const char* baseTopic);

/**
 * @brief Serialize gateway heartbeat and diagnostic metrics into a JSON state message.
 * @param radioRssi Background RF noise/signal in dBm.
 * @param marcstate Radio modem state register.
 * @param totalPackets Cumulative number of successfully received packets.
 * @param activeSensors Number of active sensors registered.
 * @param diag Uptime, reset reason and heap; the counters come from g_gatewayDiag.
 * @param ups UPS state to append, nullptr on a board without UPS support.
 * @param tamper Tamper switches to append, nullptr on a board without them.
 * @return JSON payload.
 */
String haStateBuildGatewayPayload(int radioRssi, uint8_t marcstate, uint32_t totalPackets, int activeSensors,
                                  const GatewayDiagSample& diag, const UpsStatus* ups = nullptr,
                                  const TamperStatus* tamper = nullptr);

/**
 * @brief Construct MQTT config discovery topic for the gateway alarm_control_panel entity.
 * @return Full topic string: `homeassistant/alarm_control_panel/verisure_gateway_alarm_panel/config`.
 */
String haDiscoveryBuildAlarmPanelTopic();

/**
 * @brief Construct JSON payload for the gateway alarm_control_panel auto-discovery (< 900 B).
 * @param baseTopic Base MQTT topic.
 * @param codeDisarmRequired True when gateway alarm user PINs are configured.
 * @return JSON configuration string.
 */
String haDiscoveryBuildAlarmPanelPayload(const char* baseTopic, bool codeDisarmRequired);
