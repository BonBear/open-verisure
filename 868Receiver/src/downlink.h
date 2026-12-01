/**
 * @file downlink.h
 * @brief Gateway -> camera downlink: alarm state, picture requests and resend requests.
 *
 * The camera (MD_CAM CC1110, cam_alarm_loop) sends a poll packet every ~30 s (disarmed and
 * idle: every ~120 s): an ordinary telemetry packet in the persistent-counter format (flag
 * 0x20) with plain[12] = 0xBA and plain[13] = camera state (bit 0 armed, bit 1 Blackfin
 * powered, bit 2 a downlink command arrived, bits 7:3 battery voltage under load: 0 unknown,
 * else 2275 + 25 * value mV). After the poll it listens for ~0.1 s.
 *
 * The gateway answers only a poll that passed authentication and the replay filter, with a
 * 24-byte packet: 8 bytes device ID (plain) + AES-128-ECB(device key, plaintext):
 *   [0] 'D'  [1] 'L'  [2..5] the poll's 32-bit counter (big endian)  [6] armed (0/1)
 *   [7] command (0 none, 0xD1..0xD6 take a picture, 0xE8 HOLD, 0xF0 resend, 0xA0/0xA1 siren OFF/ON,
 *       0xA2/0xA3 smoke STOP/PLAY)
 *   [8..9] resend (cmd 0xF0): first chunk (big endian), [10..13] resend: bitmap, bit i (byte 10 + i/8,
 *   bit i%8) = chunk first + i is missing.
 *   When cmd == 0xA1 (siren ON): [8] duration in seconds (0 = firmware default: 60 s for alarm,
 *   1-shot natural duration for tones 1..5; else 1..180 s), [9] tone ID (0..5), [10] sirenFlags, [11..13] 0.
 *   When cmd == 0xA3 (smoke PLAY): [8] soundId (1..14), [9] repeats (1..60), [10] smokeFlags
 *   (DL_SFLAG_FAST_WAKE_*), [11] intervalSec (1..60), [12..13] 0.
 *   When cmd != 0xF0, 0xA1, 0xA3: [8] flags (DL_FLAG_*), [9] picture channel (0 = 869.525 MHz
 *   when DL_FLAG_PCH is set, else 0), [10] sirenFlags/smokeFlags, [11..13] 0.  [14] 'V'  [15] 'S'
 * The camera accepts it only if the counter is the one of its own last poll. The counter
 * never repeats (it survives resets, see crypto.cpp), so a recorded answer never fits again.
 */
#pragma once

#include <Arduino.h>

#define DOWNLINK_POLL_MARKER  0xBA
#define DOWNLINK_STATE_ARMED  0x01
#define DOWNLINK_STATE_BF_ON  0x02
#define DOWNLINK_STATE_ACK    0x04
#define DOWNLINK_STATE_LOAD_SHIFT 3   // bits 7:3: battery under load, see above

/** Cameras with a downlink slot (one queued command or resend request each); image_receiver.h's
 *  IMG_MAX_CAMERAS (picture slots) must equal it. */
#define DOWNLINK_MAX_CAMERAS  4

/** Total concurrent devices (cameras + sirens + smoke detectors) with a downlink slot. */
#define DOWNLINK_MAX_DEVICES  16

/** Battery voltage under load from a poll's state byte, in mV (0 = unknown). */
static inline uint16_t downlinkLoadMv(uint8_t state) {
    uint8_t v = state >> DOWNLINK_STATE_LOAD_SHIFT;
    return v ? 2275 + 25 * v : 0;
}

/** Load the stored alarm state from NVS. */
void downlinkInit();

/** Alarm state sent to the cameras. */
bool downlinkArmed();

/** Set and store the alarm state (from MQTT or the serial console). */
void downlinkSetArmed(bool armed);

/** Queue a picture command (0xD1 full, 0xD2 640x480, 0xD3 delta, 0xD4 grayscale with flash, 0xD5/0xD6 as 0xD3/0xD2 but flash in the dark) for a camera; sent with its next poll answer.
 *  Returns false for an unknown command or a full table. */
bool downlinkRequestPicture(const char* deviceId, uint8_t cmd);

#define DOWNLINK_CMD_RESEND    0xF0
#define DOWNLINK_CMD_SIREN_OFF 0xA0
#define DOWNLINK_CMD_SIREN_ON  0xA1
#define DOWNLINK_CMD_SMOKE_STOP 0xA2
#define DOWNLINK_CMD_SMOKE_PLAY 0xA3
#define DOWNLINK_SIREN_MAX_SEC 180
#define DOWNLINK_SIREN_MAX_TONE 5
#define DOWNLINK_SMOKE_MAX_SOUND    14
#define DOWNLINK_SMOKE_MAX_REPEATS  60
#define DOWNLINK_SMOKE_MAX_INTERVAL 60
#define DOWNLINK_SMOKE_MAX_LANG        15
#define DOWNLINK_SMOKE_DEFAULT_LANG    1
#define DOWNLINK_SMOKE_LANG_CONFIGURED 0xFF
#define DL_SMOKE_LANG_VALID            0x80
#define DL_SMOKE_LANG_MASK             0x0F

/** Queue a siren ON/OFF command (0xA1/0xA0) for a siren device; sent with its next poll answer.
 *  tone is 0..5 (unknown values > 5 fall back to 0 "alarm"). When on is true, durationSec is
 *  clamped to DOWNLINK_SIREN_MAX_SEC; durationSec == 0 defaults to 60 s for tone 0 ("alarm") or
 *  stays 0 for tones 1..5 so the siren firmware selects its natural 1-shot duration.
 *  Returns false for an invalid ID or a full table. */
bool downlinkRequestSiren(const char* deviceId, bool on, uint8_t durationSec = 60, uint8_t tone = 0);

/** Queue a smoke PLAY command (0xA3) for a smoke detector; soundId must be 1..14, repeats and
 *  intervalSec are clamped to 1..60. Returns false for an invalid ID, invalid soundId, or full table. */
bool downlinkRequestSmokePlay(const char* deviceId, uint8_t soundId, uint8_t repeats = 1,
                              uint8_t intervalSec = 2, uint8_t lang = DOWNLINK_SMOKE_LANG_CONFIGURED);

/** Queue a smoke STOP command (0xA2) for a smoke detector. Returns false for an invalid ID or full table. */
bool downlinkRequestSmokeStop(const char* deviceId);

/** True while an un-ACKed DOWNLINK_CMD_SMOKE_PLAY is pending for this smoke detector. */
bool downlinkHasPendingSmokePlay(const char* deviceId);

#define DL_FLAG_PCH              0x01
#define DL_FLAG_GRANT            0x02
#define DL_FLAG_HOLD             0x04
#define DL_FLAG_TOKEN            0x08
#define DL_PCH_CH_869525         0

#define DL_SFLAG_FAST_WAKE_VALID 0x80
#define DL_SFLAG_FAST_WAKE_ON    0x01
#define SIREN_STATE_FAST_WAKE    0x08

/** Ask a camera to resend the picture chunks first + i for every bit i set in map (32 chunks
 *  at most per request) with its next poll answer (sent once; it goes before a picture command,
 *  also one already sent). */
bool downlinkRequestResend(const char* deviceId, uint16_t first, uint32_t map);

/** Drop a resend request that has not gone out yet (the resend ended: completed or given up);
 *  a queued picture command stays. */
void downlinkCancelResend(const char* deviceId);

/** True while a resend request for this camera waits for its next poll answer. */
bool downlinkResendPending(const char* deviceId);

/** Command to put in the answer to this poll (0 = none) and, for DOWNLINK_CMD_RESEND, its first
 *  chunk and bitmap (or smoke sound/repeats/interval for DOWNLINK_CMD_SMOKE_PLAY).
 *  A pending picture/siren/smoke command is first sent in the answer to a poll without
 *  DOWNLINK_STATE_ACK (so a later ACK can only be for it) and stays queued until the device
 *  reports DOWNLINK_STATE_ACK in a later poll; a resend request goes out once. A pending resend
 *  request goes before any command (the camera takes an answer without a resend request as the
 *  acknowledgement of the open picture); the ACK check of a sent command still runs first. */
uint8_t downlinkCommandForPoll(const char* deviceId, uint8_t cameraState, uint16_t* first, uint32_t* map,
                               uint8_t* outSmokeSound = nullptr, uint8_t* outSmokeRepeats = nullptr,
                               uint8_t* outSmokeInterval = nullptr, uint8_t* outSmokeLang = nullptr);

/** Persist per-device fast_wake (CC1101 WOR) preference in NVS ("downlink" / "fw_<id>"). */
void downlinkSetFastWake(const char* deviceId, bool enabled);

/** Return persisted per-device fast_wake preference (false by default). */
bool downlinkGetFastWake(const char* deviceId);

/** Persist per-siren fast_wake (CC1101 WOR) preference in NVS ("downlink" / "fw_<id>"). */
void downlinkSetSirenFastWake(const char* deviceId, bool enabled);

/** Return persisted per-siren fast_wake preference (false by default). */
bool downlinkGetSirenFastWake(const char* deviceId);

/** Persist per-smoke fast_wake (CC1101 WOR) preference in NVS ("downlink" / "fw_<id>"). */
void downlinkSetSmokeFastWake(const char* deviceId, bool enabled);

/** Return persisted per-smoke fast_wake preference (false by default). */
bool downlinkGetSmokeFastWake(const char* deviceId);

/** Persist per-smoke voice language (0..15) in NVS ("downlink" / "lg_<id>"). */
void downlinkSetSmokeLanguage(const char* deviceId, uint8_t lang);

/** Return persisted per-smoke voice language (DOWNLINK_SMOKE_DEFAULT_LANG by default). */
uint8_t downlinkGetSmokeLanguage(const char* deviceId);

/** Build the 16-byte plaintext of a poll answer (see the format above). */
void downlinkBuildPlain(uint32_t pollCounter, bool armed, uint8_t cmd, uint16_t first, uint32_t map,
                        uint8_t out[16], uint8_t flags = 0, uint8_t channel = 0,
                        uint8_t sirenFlags = 0, uint8_t smokeInterval = 0,
                        uint8_t smokeLang = DOWNLINK_SMOKE_LANG_CONFIGURED);
