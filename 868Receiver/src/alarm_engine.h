/**
 * @file alarm_engine.h
 * @brief Standalone gateway alarm state machine, zone config, PIN users, and event log.
 *
 * Decoupled from RF radio, MQTT, and downlink callers via the AlarmActions output struct.
 * Single-threaded in loop(); internal state is heap-allocated once at alarmEngineInit()
 * to keep .dram0.bss usage to a single 4-byte pointer on ESP32-S2.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "crypto.h"

/** Device ID in events and alarms that come from the gateway itself (sensors have 8 characters) */
#define ALARM_GATEWAY_ID       "GATEWAY"

#define MAX_ALARM_ZONES        16
#define MAX_ALARM_USERS        8
#define MAX_ALARM_EVENTS       32

#define ALARM_PIN_MIN_LEN      4
#define ALARM_PIN_MAX_LEN      8
#define ALARM_PIN_MAX_FAILS    5
#define ALARM_PIN_WINDOW_MS    600000UL
#define ALARM_PIN_LOCK_MS      30000UL
#define ALARM_BEEP_INTERVAL_MS 5000UL

#define ALARM_MAX_DELAY_SEC    180
#define ALARM_MIN_SIREN_SEC    10
#define ALARM_MAX_SIREN_SEC    180

enum AlarmState : uint8_t {
    ALARM_DISARMED = 0,
    ALARM_ARMING,
    ALARM_ARMED_HOME,
    ALARM_ARMED_AWAY,
    ALARM_PENDING,
    ALARM_TRIGGERED
};

enum AlarmMode : uint8_t {
    ALARM_MODE_GATEWAY = 0,
    ALARM_MODE_EXTERNAL
};

enum AlarmTriggerKind : uint8_t {
    ALARM_TRIG_NONE = 0,
    ALARM_TRIG_INTRUSION,
    ALARM_TRIG_FIRE,
    ALARM_TRIG_TAMPER,
    ALARM_TRIG_MANUAL
};

enum AlarmZoneType : uint8_t {
    ZONE_PERIMETER = 0,
    ZONE_ENTRY,
    ZONE_INTERIOR,
    ZONE_24H_FIRE,
    ZONE_DISABLED
};

enum AlarmEventType : uint8_t {
    AEVT_NONE = 0,
    AEVT_ARMING,
    AEVT_ARMED_HOME,
    AEVT_ARMED_AWAY,
    AEVT_DISARMED,
    AEVT_PENDING,
    AEVT_TRIGGERED,
    AEVT_FIRE,
    AEVT_TAMPER_INFO,
    AEVT_REARMED,
    AEVT_SIREN_SILENCED,
    AEVT_REBOOT,
    AEVT_PIN_LOCKOUT,
    AEVT_MAINS_LOST,
    AEVT_MAINS_RESTORED,
    AEVT_BATTERY_LOW
};

enum AlarmCommand : uint8_t {
    ACMD_DISARM = 0,
    ACMD_ARM_HOME,
    ACMD_ARM_AWAY,
    ACMD_SILENCE_SIREN,
    ACMD_TRIGGER
};

enum AlarmCmdResult : uint8_t {
    ACMD_OK = 0,
    ACMD_INVALID_PIN,
    ACMD_LOCKED_OUT,
    ACMD_INVALID_STATE,
    ACMD_EXTERNAL_MODE,
    ACMD_NOT_INITIALIZED
};

struct AlarmActions {
    bool stateChanged;
    bool setCamerasArmed;
    bool camerasArmed;
    bool triggerSirens;
    uint8_t sirenTone;        /**< 0 = alarm, 4 = beep */
    uint8_t sirenDurationSec;
    bool stopSirens;
    bool publishMqttState;
};

struct AlarmConfig {
    AlarmMode mode;
    uint16_t exitDelaySec;    /**< Default 30, range 0..180 */
    uint16_t entryDelaySec;   /**< Default 20, range 0..180 */
    uint8_t sirenDurationSec; /**< Default 180, range 10..180 */
    bool autoRearm;           /**< Default true */
    bool beepDelayHome;       /**< Default false */
    bool beepDelayAway;       /**< Default true */
};

struct AlarmZoneConfig {
    bool active;
    char deviceId[9];
    char name[25];
    AlarmZoneType zone;
};

struct AlarmEvent {
    uint32_t seq;
    uint32_t uptimeSec;
    AlarmEventType type;
    char deviceId[9];
    char detail[32];
};

struct AlarmStatus {
    AlarmState state;
    AlarmState targetState;
    AlarmMode mode;
    AlarmTriggerKind triggerKind;
    char triggerDeviceId[9];
    char changedBy[25];
    uint16_t remainingSec;
    bool sirenActive;
    bool lockedOut;
    uint16_t lockoutRemSec;
    uint8_t userCount;
};

/** Allocate state once and load config, zones, users, and persisted state from NVS ("alarm"). */
void alarmEngineInit(uint32_t nowMs = 0);

/** Clear NVS namespace "alarm" and reset in-memory state to factory defaults. */
void alarmEngineReset();

/** Return current alarm configuration (or defaults if not yet initialized). */
AlarmConfig alarmEngineGetConfig();

/** Validate/clamp and persist alarm configuration to NVS. */
bool alarmEngineSetConfig(const AlarmConfig& cfg);

/** Add or update a sensor zone override and persist it to NVS. */
bool alarmEngineSetZone(const char* deviceId, const char* name, AlarmZoneType zone);

/** Remove a sensor zone override by deviceId and clear its NVS entry. */
bool alarmEngineRemoveZone(const char* deviceId);

/** Return number of configured zone overrides. */
uint8_t alarmEngineGetZoneCount();

/** Copy the active zone override at index 0..count-1 into out. */
bool alarmEngineGetZone(uint8_t idx, AlarmZoneConfig* out);

/** Look up a configured zone override by deviceId. */
bool alarmEngineFindZone(const char* deviceId, AlarmZoneConfig* out);

/** Return configured zone for deviceId if present, else type-based default. */
AlarmZoneType alarmEngineEffectiveZone(const char* deviceId, bool isSmoke, bool isCam, bool isSiren, bool isSvk);

/**
 * @brief Verify a 4..8 digit PIN against configured users using salted SHA-256 + constant-time compare.
 *        When 0 users are configured, returns true with outUserName = "".
 *        Enforces brute-force lockout (5 failures within 10 min -> 30 s lockout).
 */
bool alarmEngineVerifyPin(const char* pin, uint32_t nowMs, char* outUserName = nullptr,
                          size_t outNameLen = 0, bool* outLockedOut = nullptr);

/** Configure or replace a user slot (0..MAX_ALARM_USERS-1) with a 4..8 digit PIN. */
bool alarmEngineSetUser(uint8_t slot, const char* name, const char* pin);

/** Delete a configured user slot and remove its NVS entry. */
bool alarmEngineDeleteUser(uint8_t slot);

/** Return number of configured user slots. */
uint8_t alarmEngineUserCount();

/** Read-only metadata getter for a user's display name (never exposes salt or hash). */
bool alarmEngineGetUserName(uint8_t slot, char* out, size_t outLen);

/** Return number of events currently stored in the ring buffer (0..MAX_ALARM_EVENTS). */
uint8_t alarmEngineGetEventCount();

/** Copy event at newestIdx (0 = most recent) into out. */
bool alarmEngineGetEvent(int newestIdx, AlarmEvent* out);

/** Add an event from outside the alarm logic (UPS, a closed cover). The alarm state does not change. */
void alarmEngineLogEvent(AlarmEventType type, const char* detail, uint32_t nowMs, const char* deviceId = "");

/** Execute an alarm command (disarm, arm home/away, silence siren, manual trigger). */
AlarmCmdResult alarmEngineCommand(AlarmCommand cmd, const char* pin, const char* source,
                                  uint32_t nowMs, AlarmActions* outActions, bool requirePin = true);

/** Process validated sensor telemetry and emit required alarm actions. */
void alarmEngineOnTelemetry(const VerisureTelemetry& telem, bool isCam, bool isSiren,
                            uint32_t nowMs, AlarmActions* outActions);

/**
 * A tamper switch in the gateway itself opened: like a sensor's tamper switch, an alarm when armed or
 * during the exit/entry delay, otherwise only an event. In external mode always only an event.
 */
void alarmEngineOnGatewayTamper(const char* detail, uint32_t nowMs, AlarmActions* outActions);

/** Advance exit/entry delay timers, periodic delay beeps, and siren duration / auto-rearm. */
void alarmEngineTick(uint32_t nowMs, AlarmActions* outActions);

/** Snapshot current alarm status, countdowns, siren state, and lockout status. */
void alarmEngineGetStatus(uint32_t nowMs, AlarmStatus* out);

/** Apply emitted alarm actions to camera downlink, sirens, and MQTT (defined in main.cpp). */
void alarmApplyActions(const AlarmActions& act);

const char* alarmStateName(AlarmState s);
const char* alarmModeName(AlarmMode m);
const char* alarmZoneName(AlarmZoneType z);
const char* alarmTriggerName(AlarmTriggerKind k);
const char* alarmEventTypeName(AlarmEventType t);
bool alarmParseZone(const char* str, AlarmZoneType* out);
bool alarmParseMode(const char* str, AlarmMode* out);

