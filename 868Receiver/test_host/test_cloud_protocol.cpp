/**
 * @file test_cloud_protocol.cpp
 * @brief Host unit tests for cloud_protocol.{h,cpp} and NVS config in cloud_client.{h,cpp}.
 */

#include "test.h"
#include "cloud_protocol.h"
#include "cloud_client.h"
#include <Preferences.h>
#include <string.h>
#include <vector>

static const char* kTestGwId = "0123456789abcdef0123456789abcdef";

TEST(cloud_url_parse_valid_and_rejects) {
    char host[CLOUD_MAX_HOST_LEN] = {0};
    char path[CLOUD_MAX_PATH_LEN] = {0};
    uint16_t port = 0;

    REQUIRE(cloudParseUrl("https://verisure.example.workers.dev", kTestGwId,
                          host, sizeof(host), &port, path, sizeof(path)));
    CHECK(strcmp(host, "verisure.example.workers.dev") == 0);
    CHECK(port == 443);
    CHECK(strcmp(path, "/ws/gateway/0123456789abcdef0123456789abcdef") == 0);

    REQUIRE(cloudParseUrl("wss://relay.home.arpa:8443/v1/relay/", kTestGwId,
                          host, sizeof(host), &port, path, sizeof(path)));
    CHECK(strcmp(host, "relay.home.arpa") == 0);
    CHECK(port == 8443);
    CHECK(strcmp(path, "/v1/relay/ws/gateway/0123456789abcdef0123456789abcdef") == 0);

    // Reject insecure / malformed / CRLF injection URLs.
    CHECK(!cloudParseUrl("http://verisure.example.com", kTestGwId, host, sizeof(host), &port, path, sizeof(path)));
    CHECK(!cloudParseUrl("ws://verisure.example.com", kTestGwId, host, sizeof(host), &port, path, sizeof(path)));
    CHECK(!cloudParseUrl("https://", kTestGwId, host, sizeof(host), &port, path, sizeof(path)));
    CHECK(!cloudParseUrl("https://evil.com\r\nX-Inject: 1", kTestGwId, host, sizeof(host), &port, path, sizeof(path)));
    CHECK(!cloudParseUrl("https://evil.com/path with space", kTestGwId, host, sizeof(host), &port, path, sizeof(path)));
    CHECK(!cloudParseUrl("https://user@evil.com", kTestGwId, host, sizeof(host), &port, path, sizeof(path)));
    CHECK(!cloudParseUrl("https://evil.com?q=1", kTestGwId, host, sizeof(host), &port, path, sizeof(path)));
    CHECK(!cloudParseUrl("https://evil.com:0", kTestGwId, host, sizeof(host), &port, path, sizeof(path)));
    CHECK(!cloudParseUrl("https://evil.com:70000", kTestGwId, host, sizeof(host), &port, path, sizeof(path)));
    CHECK(!cloudParseUrl("https://evil.com", "short", host, sizeof(host), &port, path, sizeof(path)));
}

TEST(cloud_base64_roundtrip_and_rejects) {
    char enc[128] = {0};
    uint8_t dec[96] = {0};
    size_t encLen = 0;
    size_t decLen = 0;

    // Empty
    REQUIRE(cloudBase64Encode(nullptr, 0, enc, sizeof(enc), &encLen));
    CHECK(encLen == 0);
    CHECK(strcmp(enc, "") == 0);
    REQUIRE(cloudBase64Decode("", 0, dec, sizeof(dec), &decLen));
    CHECK(decLen == 0);

    // RFC 4648 vectors
    REQUIRE(cloudBase64Encode(reinterpret_cast<const uint8_t*>("foobar"), 6, enc, sizeof(enc), &encLen));
    CHECK(strcmp(enc, "Zm9vYmFy") == 0);
    REQUIRE(cloudBase64Decode(enc, encLen, dec, sizeof(dec), &decLen));
    CHECK(decLen == 6);
    CHECK(memcmp(dec, "foobar", 6) == 0);

    // Unaligned lengths (1 and 2 remainder)
    REQUIRE(cloudBase64Encode(reinterpret_cast<const uint8_t*>("foob"), 4, enc, sizeof(enc), &encLen));
    CHECK(strcmp(enc, "Zm9vYg==") == 0);
    REQUIRE(cloudBase64Decode(enc, encLen, dec, sizeof(dec), &decLen));
    CHECK(decLen == 4);
    CHECK(memcmp(dec, "foob", 4) == 0);

    // Binary 0x00..0x2F
    uint8_t raw[48];
    for (size_t i = 0; i < sizeof(raw); ++i) raw[i] = static_cast<uint8_t>(i * 5U + 3U);
    REQUIRE(cloudBase64Encode(raw, sizeof(raw), enc, sizeof(enc), &encLen));
    REQUIRE(cloudBase64Decode(enc, encLen, dec, sizeof(dec), &decLen));
    CHECK(decLen == sizeof(raw));
    CHECK(memcmp(dec, raw, sizeof(raw)) == 0);

    // Invalid inputs
    CHECK(!cloudBase64Decode("abc", 3, dec, sizeof(dec), &decLen));
    CHECK(!cloudBase64Decode("ab!d", 4, dec, sizeof(dec), &decLen));
    CHECK(!cloudBase64Decode("a=b=", 4, dec, sizeof(dec), &decLen));
    CHECK(!cloudBase64Encode(raw, sizeof(raw), enc, 10, &encLen));
    CHECK(!cloudBase64Decode(enc, encLen, dec, 4, &decLen));
}

TEST(cloud_ws_accept_rfc6455_golden_vector) {
    char accept[36] = {0};
    REQUIRE(cloudComputeWsAccept("dGhlIHNhbXBsZSBub25jZQ==", accept, sizeof(accept)));
    CHECK(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);
    CHECK(cloudConstantTimeEqual(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", strlen(accept)));
    CHECK(!cloudConstantTimeEqual(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOp=", strlen(accept)));
}

TEST(cloud_ws_frame_encode_decode) {
    const uint8_t mask[4] = {0x37, 0xFA, 0x21, 0x3D};

    // 1. Small text frame (< 126)
    const char* msg = "Hello WebSocket";
    const size_t msgLen = strlen(msg);
    uint8_t wire[128] = {0};
    size_t wireLen = 0;
    REQUIRE(cloudWsEncodeFrame(CLOUD_WS_OP_TEXT,
                               reinterpret_cast<const uint8_t*>(msg), msgLen,
                               mask, wire, sizeof(wire), &wireLen));
    REQUIRE(wireLen == 2 + 4 + msgLen);
    CHECK(wire[0] == 0x81);
    CHECK(wire[1] == (0x80U | msgLen));

    // Convert masked client frame into unmasked server frame to test decoder
    std::vector<uint8_t> serverFrame;
    serverFrame.push_back(0x81);
    serverFrame.push_back(static_cast<uint8_t>(msgLen));
    serverFrame.insert(serverFrame.end(), msg, msg + msgLen);

    uint8_t op = 0;
    bool fin = false;
    size_t pOff = 0, pLen = 0, fLen = 0;
    CHECK(cloudWsDecodeFrame(serverFrame.data(), 1, &op, &fin, &pOff, &pLen, &fLen) == CLOUD_WS_NEED_MORE);
    CHECK(cloudWsDecodeFrame(serverFrame.data(), serverFrame.size() - 1, &op, &fin, &pOff, &pLen, &fLen) == CLOUD_WS_NEED_MORE);
    REQUIRE(cloudWsDecodeFrame(serverFrame.data(), serverFrame.size(), &op, &fin, &pOff, &pLen, &fLen) == CLOUD_WS_FRAME_OK);
    CHECK(op == CLOUD_WS_OP_TEXT);
    CHECK(fin);
    CHECK(pLen == msgLen);
    CHECK(memcmp(serverFrame.data() + pOff, msg, msgLen) == 0);

    // 2. 16-bit extended length (300 bytes)
    std::vector<uint8_t> med(300, 'A');
    std::vector<uint8_t> medWire(400);
    size_t medWireLen = 0;
    REQUIRE(cloudWsEncodeFrame(CLOUD_WS_OP_TEXT, med.data(), med.size(), mask, medWire.data(), medWire.size(), &medWireLen));
    CHECK(medWireLen == 4 + 4 + 300);
    CHECK(medWire[1] == (0x80U | 126U));

    std::vector<uint8_t> medSrv;
    medSrv.push_back(0x81);
    medSrv.push_back(126);
    medSrv.push_back((300 >> 8) & 0xFF);
    medSrv.push_back(300 & 0xFF);
    medSrv.insert(medSrv.end(), med.begin(), med.end());
    REQUIRE(cloudWsDecodeFrame(medSrv.data(), medSrv.size(), &op, &fin, &pOff, &pLen, &fLen) == CLOUD_WS_FRAME_OK);
    CHECK(pLen == 300);

    // 3. 64-bit extended length (70000 bytes)
    std::vector<uint8_t> big(70000, 'B');
    std::vector<uint8_t> bigWire(70032);
    size_t bigWireLen = 0;
    REQUIRE(cloudWsEncodeFrame(CLOUD_WS_OP_BIN, big.data(), big.size(), mask, bigWire.data(), bigWire.size(), &bigWireLen));
    CHECK(bigWireLen == 10 + 4 + 70000);
    CHECK(bigWire[1] == (0x80U | 127U));

    std::vector<uint8_t> bigSrv;
    bigSrv.push_back(0x82);
    bigSrv.push_back(127);
    for (int i = 7; i >= 0; --i) bigSrv.push_back(static_cast<uint8_t>((70000ULL >> (i * 8)) & 0xFF));
    bigSrv.insert(bigSrv.end(), big.begin(), big.end());
    REQUIRE(cloudWsDecodeFrame(bigSrv.data(), bigSrv.size(), &op, &fin, &pOff, &pLen, &fLen, 80000) == CLOUD_WS_FRAME_OK);
    CHECK(op == CLOUD_WS_OP_BIN);
    CHECK(pLen == 70000);
    // Reject if over maxPayloadLen cap
    CHECK(cloudWsDecodeFrame(bigSrv.data(), bigSrv.size(), &op, &fin, &pOff, &pLen, &fLen, 65535) == CLOUD_WS_PROTO_ERROR);

    // 4. Protocol errors: masked server frame & non-zero RSV
    CHECK(cloudWsDecodeFrame(wire, wireLen, &op, &fin, &pOff, &pLen, &fLen) == CLOUD_WS_PROTO_ERROR);
    uint8_t rsvFrame[4] = {0x91, 0x00, 0, 0};
    CHECK(cloudWsDecodeFrame(rsvFrame, 2, &op, &fin, &pOff, &pLen, &fLen) == CLOUD_WS_PROTO_ERROR);
}

TEST(cloud_json_builders_and_parsers) {
    char buf[512] = {0};

    REQUIRE(cloudBuildPingJson(buf, sizeof(buf)));
    CHECK(strcmp(buf, "{\"type\":\"ping\"}") == 0);

    REQUIRE(cloudBuildPushJson("alarm", "YWJj", "img_12345678", buf, sizeof(buf)));
    CHECK(strcmp(buf, "{\"type\":\"push\",\"urgency\":\"alarm\",\"payload_b64\":\"YWJj\",\"image_id\":\"img_12345678\"}") == 0);
    CHECK(!cloudBuildPushJson("bad_urgency", "YWJj", nullptr, buf, sizeof(buf)));

    REQUIRE(cloudBuildPushJson("info", "UkVLRVk=", nullptr, buf, sizeof(buf), 3));
    CHECK(strcmp(buf, "{\"type\":\"push\",\"urgency\":\"info\",\"payload_b64\":\"UkVLRVk=\",\"target_slot\":3}") == 0);

    REQUIRE(cloudBuildCmdReplyJson("req-42", "ZGVm", buf, sizeof(buf)));
    CHECK(strcmp(buf, "{\"type\":\"cmd_reply\",\"req_id\":\"req-42\",\"payload_b64\":\"ZGVm\"}") == 0);

    const char* hash64 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    REQUIRE(cloudBuildPairingOpenJson(2, hash64, 120, buf, sizeof(buf)));
    CHECK(strstr(buf, "\"type\":\"pairing_open\"") != nullptr);
    CHECK(strstr(buf, "\"slot\":2") != nullptr);
    CHECK(!cloudBuildPairingOpenJson(0, hash64, 120, buf, sizeof(buf)));
    CHECK(!cloudBuildPairingOpenJson(2, "tooshort", 120, buf, sizeof(buf)));

    REQUIRE(cloudBuildRevokeClientJson(3, buf, sizeof(buf)));
    CHECK(strcmp(buf, "{\"type\":\"revoke_client\",\"slot\":3}") == 0);

    REQUIRE(cloudBuildImageUploadJson("img_abc12345", "AAAA", buf, sizeof(buf)));
    CHECK(strcmp(buf, "{\"type\":\"image_upload\",\"image_id\":\"img_abc12345\",\"payload_b64\":\"AAAA\"}") == 0);

    // Inbound WS parsing
    CloudWsCmdMsg cmd = {};
    const char* pongJson = "{\"type\":\"pong\",\"ts\":12345}";
    CHECK(cloudParseWsMessage(pongJson, strlen(pongJson), &cmd) == CLOUD_MSG_PONG);

    const char* cmdJson = "{\"type\":\"cmd\",\"req_id\":\"r1\",\"slot\":2,\"payload_b64\":\"AQIDBA==\"}";
    REQUIRE(cloudParseWsMessage(cmdJson, strlen(cmdJson), &cmd) == CLOUD_MSG_CMD);
    CHECK(strcmp(cmd.reqId, "r1") == 0);
    CHECK(cmd.slot == 2);
    CHECK(cmd.payloadB64Len == 8);
    CHECK(memcmp(cmdJson + cmd.payloadB64Offset, "AQIDBA==", 8) == 0);

    const char* badSlotJson = "{\"type\":\"cmd\",\"req_id\":\"r1\",\"slot\":9,\"payload_b64\":\"AQID\"}";
    CHECK(cloudParseWsMessage(badSlotJson, strlen(badSlotJson), &cmd) == CLOUD_MSG_UNKNOWN);

    // E2E push plaintext with special chars escaped
    REQUIRE(cloudBuildE2ePushPlainJson("triggered", "intrusion", "Hall \"A\"\\1", "door\nopen", buf, sizeof(buf)));
    char extractedZone[64] = {0};
    REQUIRE(cloudJsonExtractString(buf, strlen(buf), "zone", extractedZone, sizeof(extractedZone)));
    CHECK(strcmp(extractedZone, "Hall \"A\"\\1") == 0);

    // E2E command parsing
    CloudE2eCommand e2eCmd = {};
    const char* e2eJson = "{\"action\":\"disarm\",\"pin\":\"1234\",\"device_id\":\"2JHL2MVN\"}";
    REQUIRE(cloudParseE2eCommand(e2eJson, strlen(e2eJson), &e2eCmd));
    CHECK(strcmp(e2eCmd.action, "disarm") == 0);
    CHECK(strcmp(e2eCmd.pin, "1234") == 0);
    CHECK(strcmp(e2eCmd.deviceId, "2JHL2MVN") == 0);
    CHECK_EQ(e2eCmd.slot, 0U);

    const char* inviteJson = "{\"action\":\"invite_client\",\"name\":\"Alice Phone\",\"role\":\"admin\",\"slot\":4}";
    REQUIRE(cloudParseE2eCommand(inviteJson, strlen(inviteJson), &e2eCmd));
    CHECK(strcmp(e2eCmd.action, "invite_client") == 0);
    CHECK(strcmp(e2eCmd.name, "Alice Phone") == 0);
    CHECK(strcmp(e2eCmd.role, "admin") == 0);
    CHECK_EQ(e2eCmd.slot, 4U);

    const char* badCmdSlot = "{\"action\":\"revoke_client\",\"slot\":99}";
    REQUIRE(cloudParseE2eCommand(badCmdSlot, strlen(badCmdSlot), &e2eCmd));
    CHECK(strcmp(e2eCmd.action, "revoke_client") == 0);
    CHECK_EQ(e2eCmd.slot, 0U);
}

TEST(cloud_client_config_nvs_persistence) {
    hostNvsWipe();
    cloudClientInit();

    CloudStatus st = {};
    cloudClientGetStatus(&st);
    CHECK(!st.enabled);
    CHECK(!st.configured);
    CHECK(!st.provSecretSet);

    CloudConfig cfg = {};
    cfg.enabled = true;
    CHECK(!cloudClientSetConfig(cfg));  // empty URL with enabled=true rejected

    snprintf(cfg.url, sizeof(cfg.url), "http://insecure.example.com");
    CHECK(!cloudClientSetConfig(cfg));  // http:// rejected

    // CR/LF/control chars in provSecret rejected (HTTP header injection protection)
    snprintf(cfg.url, sizeof(cfg.url), "https://relay.example.workers.dev");
    snprintf(cfg.provSecret, sizeof(cfg.provSecret), "bad\r\nX-Evil: 1");
    CHECK(!cloudClientSetConfig(cfg));
    snprintf(cfg.provSecret, sizeof(cfg.provSecret), "bad\tsecret");
    CHECK(!cloudClientSetConfig(cfg));

    snprintf(cfg.url, sizeof(cfg.url), "https://relay.example.workers.dev");
    snprintf(cfg.provSecret, sizeof(cfg.provSecret), "super-secret-prov-token");
    cfg.enabled = true;
    REQUIRE(cloudClientSetConfig(cfg));

    cloudClientGetStatus(&st);
    CHECK(st.enabled);
    CHECK(st.configured);
    CHECK(st.provSecretSet);
    CHECK(strcmp(st.url, "https://relay.example.workers.dev") == 0);

    // Simulate reboot via re-init
    cloudClientInit();
    CloudConfig loaded = cloudClientGetConfig();
    CHECK(loaded.enabled);
    CHECK(strcmp(loaded.url, "https://relay.example.workers.dev") == 0);
    CHECK(strcmp(loaded.provSecret, "super-secret-prov-token") == 0);

    cloudClientReset();
    cloudClientGetStatus(&st);
    CHECK(!st.enabled);
    CHECK(!st.configured);
    CHECK(!st.provSecretSet);
}

