#pragma once

#include <cstddef>
#include <cstdint>

constexpr size_t CLOUD_MAX_URL_LEN = 128;
constexpr size_t CLOUD_MAX_HOST_LEN = 96;
constexpr size_t CLOUD_MAX_PATH_LEN = 128;
constexpr size_t CLOUD_MAX_REQ_ID_LEN = 64;
constexpr size_t CLOUD_MAX_IMAGE_ID_LEN = 48;
constexpr size_t CLOUD_MAX_WS_PAYLOAD = 262144;

constexpr uint8_t CLOUD_WS_OP_CONT = 0x0;
constexpr uint8_t CLOUD_WS_OP_TEXT = 0x1;
constexpr uint8_t CLOUD_WS_OP_BIN = 0x2;
constexpr uint8_t CLOUD_WS_OP_CLOSE = 0x8;
constexpr uint8_t CLOUD_WS_OP_PING = 0x9;
constexpr uint8_t CLOUD_WS_OP_PONG = 0xA;

enum CloudWsDecodeResult {
    CLOUD_WS_NEED_MORE = 0,
    CLOUD_WS_FRAME_OK = 1,
    CLOUD_WS_PROTO_ERROR = -1,
};

enum CloudWsMsgType {
    CLOUD_MSG_UNKNOWN = 0,
    CLOUD_MSG_PONG,
    CLOUD_MSG_CMD,
};

struct CloudWsCmdMsg {
    char reqId[CLOUD_MAX_REQ_ID_LEN + 1];
    uint8_t slot;
    size_t payloadB64Offset;
    size_t payloadB64Len;
};

struct CloudE2eCommand {
    char action[24];
    char pin[16];
    char deviceId[12];
    char name[25];
    char role[12];
    uint8_t slot;
};

// Parse https:// or wss:// URL and append /ws/gateway/<gwIdHex> (32 hex chars).
// Rejects http://, ws://, whitespace, CR/LF, credentials, query/fragment, and invalid characters.
bool cloudParseUrl(const char* url,
                   const char* gwIdHex,
                   char* outHost,
                   size_t hostCap,
                   uint16_t* outPort,
                   char* outWsPath,
                   size_t pathCap);

size_t cloudBase64EncodedLen(size_t rawLen);
bool cloudBase64Encode(const uint8_t* in, size_t inLen, char* out, size_t outCap, size_t* outLen = nullptr);
bool cloudBase64Decode(const char* in, size_t inLen, uint8_t* out, size_t outCap, size_t* outLen);

void cloudSha1(const uint8_t* data, size_t len, uint8_t outDigest[20]);
bool cloudComputeWsAccept(const char* clientKeyB64, char* outAcceptB64, size_t outCap);
bool cloudConstantTimeEqual(const char* a, const char* b, size_t len);

// Encode a masked client RFC 6455 frame (FIN=1, MASK=1).
bool cloudWsEncodeFrame(uint8_t opcode,
                        const uint8_t* payload,
                        size_t payloadLen,
                        const uint8_t maskKey[4],
                        uint8_t* outBuf,
                        size_t outCap,
                        size_t* outLen);

// Decode a server RFC 6455 frame (rejects masked server frames and payloads > maxPayloadLen).
CloudWsDecodeResult cloudWsDecodeFrame(const uint8_t* buf,
                                         size_t bufLen,
                                         uint8_t* outOpcode,
                                         bool* outFin,
                                         size_t* outPayloadOffset,
                                         size_t* outPayloadLen,
                                         size_t* outFrameLen,
                                         size_t maxPayloadLen = CLOUD_MAX_WS_PAYLOAD);

// JSON escaping / extraction (pure C++17, zero heap allocation).
size_t cloudJsonEscapeStr(const char* src, char* dst, size_t dstCap);
bool cloudJsonExtractString(const char* json,
                            size_t jsonLen,
                            const char* key,
                            char* out,
                            size_t outCap,
                            size_t* outValOffset = nullptr,
                            size_t* outValLen = nullptr);
bool cloudJsonExtractUint(const char* json, size_t jsonLen, const char* key, uint64_t* outVal);

// Outbound WS JSON builders.
bool cloudBuildPingJson(char* out, size_t outCap);
bool cloudBuildPushJson(const char* urgency,
                        const char* payloadB64,
                        const char* imageId,
                        char* out,
                        size_t outCap,
                        uint8_t targetSlot = 0);
bool cloudBuildCmdReplyJson(const char* reqId, const char* payloadB64, char* out, size_t outCap);
bool cloudBuildPairingOpenJson(uint8_t slot,
                               const char* tokenHashHex,
                               uint16_t ttlSec,
                               char* out,
                               size_t outCap);
bool cloudBuildRevokeClientJson(uint8_t slot, char* out, size_t outCap);
bool cloudBuildImageUploadJson(const char* imageId, const char* payloadB64, char* out, size_t outCap);

// Inbound WS JSON parser & E2E payload helpers.
CloudWsMsgType cloudParseWsMessage(const char* json, size_t jsonLen, CloudWsCmdMsg* outCmd);
bool cloudBuildE2ePushPlainJson(const char* state,
                                const char* triggerKind,
                                const char* zone,
                                const char* detail,
                                char* out,
                                size_t outCap);
bool cloudParseE2eCommand(const char* json, size_t jsonLen, CloudE2eCommand* outCmd);

