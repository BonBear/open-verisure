#pragma once

#include <cstddef>
#include <cstdint>

#include "alarm_engine.h"
#include "cloud_protocol.h"

constexpr size_t CLOUD_PROV_SECRET_MAX_LEN = 64;

struct CloudConfig {
    char url[CLOUD_MAX_URL_LEN + 1];
    char provSecret[CLOUD_PROV_SECRET_MAX_LEN + 1];
    bool enabled;
};

struct CloudStatus {
    bool enabled;
    bool configured;
    bool connected;
    bool provSecretSet;
    char url[CLOUD_MAX_URL_LEN + 1];
    char lastError[64];
    uint32_t txCount;
    uint32_t rxCount;
    uint32_t reconnectCount;
    uint32_t lastConnectUptimeSec;
};

void cloudClientInit();
void cloudClientReset();
void cloudClientLoop();
/** The network link changed: cloudTask closes its connection and reconnects. Configuration,
 *  queued messages and alarm state are kept. */
void cloudClientNetworkChanged();

CloudConfig cloudClientGetConfig();
bool cloudClientSetConfig(const CloudConfig& cfg);
void cloudClientGetStatus(CloudStatus* out);

void cloudClientNotifyAlarm(const AlarmStatus& st, const char* detail, bool isAlarmUrgency);
void cloudClientNotifyImage(const char* deviceId, const uint8_t* jpeg, size_t len);
void cloudClientNotifyPairingOpen(uint8_t slot, const char* pairingTokenHex);
void cloudClientNotifyRevoke(uint8_t slot);
void cloudClientBroadcastRekey(uint8_t skipSlot = 0);

