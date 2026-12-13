#include "cloud_protocol.h"

#include <cstdio>
#include <cstring>

namespace {

constexpr char WS_GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
constexpr char B64_ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

bool isHexChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool isValidHostChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
}

bool isValidPathChar(char c) {
    return isValidHostChar(c) || c == '/' || c == '~';
}

int b64Val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

uint32_t rotl32(uint32_t v, unsigned n) {
    return (v << n) | (v >> (32U - n));
}

void sha1ProcessBlock(uint32_t state[5], const uint8_t block[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4 + 0] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 80; ++i) {
        w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];

    for (int i = 0; i < 80; ++i) {
        uint32_t f = 0;
        uint32_t k = 0;
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999U;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1U;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCU;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6U;
        }
        uint32_t temp = rotl32(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl32(b, 30);
        b = a;
        a = temp;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

size_t skipWs(const char* s, size_t len, size_t pos) {
    while (pos < len && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
        ++pos;
    }
    return pos;
}

bool skipJsonString(const char* s, size_t len, size_t* pos) {
    if (*pos >= len || s[*pos] != '"') return false;
    size_t i = *pos + 1;
    while (i < len) {
        char ch = s[i];
        if (ch == '\\') {
            i += 2;
            continue;
        }
        if (ch == '"') {
            *pos = i + 1;
            return true;
        }
        ++i;
    }
    return false;
}

bool skipJsonValue(const char* s, size_t len, size_t* pos) {
    size_t i = skipWs(s, len, *pos);
    if (i >= len) return false;
    if (s[i] == '"') {
        *pos = i;
        return skipJsonString(s, len, pos);
    }
    if (s[i] == '{' || s[i] == '[') {
        int depth = 0;
        while (i < len) {
            if (s[i] == '"') {
                size_t sp = i;
                if (!skipJsonString(s, len, &sp)) return false;
                i = sp;
                continue;
            }
            if (s[i] == '{' || s[i] == '[') {
                ++depth;
            } else if (s[i] == '}' || s[i] == ']') {
                --depth;
                if (depth == 0) {
                    *pos = i + 1;
                    return true;
                }
            }
            ++i;
        }
        return false;
    }
    while (i < len && s[i] != ',' && s[i] != '}' && s[i] != ']' &&
           s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') {
        ++i;
    }
    *pos = i;
    return true;
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Find top-level JSON object key and return offset of its value.
bool findTopLevelKeyValue(const char* json, size_t jsonLen, const char* key, size_t* outValPos) {
    if (!json || !key || !outValPos) return false;
    size_t keyLen = strlen(key);
    size_t i = skipWs(json, jsonLen, 0);
    if (i >= jsonLen || json[i] != '{') return false;
    ++i;

    while (i < jsonLen) {
        i = skipWs(json, jsonLen, i);
        if (i >= jsonLen) return false;
        if (json[i] == '}') return false;
        if (json[i] == ',') {
            ++i;
            continue;
        }
        if (json[i] != '"') return false;

        size_t kStart = i + 1;
        size_t kEnd = i;
        if (!skipJsonString(json, jsonLen, &kEnd)) return false;
        size_t rawKLen = (kEnd - 1) - kStart;

        i = skipWs(json, jsonLen, kEnd);
        if (i >= jsonLen || json[i] != ':') return false;
        i = skipWs(json, jsonLen, i + 1);
        if (i >= jsonLen) return false;

        if (rawKLen == keyLen && memcmp(json + kStart, key, keyLen) == 0) {
            *outValPos = i;
            return true;
        }

        if (!skipJsonValue(json, jsonLen, &i)) return false;
    }
    return false;
}

bool appendRaw(char* out, size_t outCap, size_t* pos, const char* s) {
    if (!s) return true;
    size_t slen = strlen(s);
    if (*pos + slen >= outCap) return false;
    memcpy(out + *pos, s, slen);
    *pos += slen;
    out[*pos] = '\0';
    return true;
}

bool appendJsonQuoted(char* out, size_t outCap, size_t* pos, const char* s) {
    if (*pos + 1 >= outCap) return false;
    out[(*pos)++] = '"';
    if (s) {
        size_t rem = outCap - *pos;
        size_t escLen = cloudJsonEscapeStr(s, out + *pos, rem);
        // Check if truncated compared to full escaped length:
        for (size_t i = 0; s[i] != '\0'; ++i) {
            unsigned char ch = (unsigned char)s[i];
            size_t need = 1;
            if (ch == '"' || ch == '\\' || ch == '\n' || ch == '\r' || ch == '\t' || ch == '\b' || ch == '\f') {
                need = 2;
            } else if (ch < 0x20) {
                need = 6;
            }
            if (need > escLen) {
                return false;
            }
            escLen -= need;
            *pos += need;
        }
    }
    if (*pos + 1 >= outCap) return false;
    out[(*pos)++] = '"';
    out[*pos] = '\0';
    return true;
}

}  // namespace

bool cloudParseUrl(const char* url,
                   const char* gwIdHex,
                   char* outHost,
                   size_t hostCap,
                   uint16_t* outPort,
                   char* outWsPath,
                   size_t pathCap) {
    if (!url || !gwIdHex || !outHost || !outPort || !outWsPath || hostCap == 0 || pathCap == 0) {
        return false;
    }
    outHost[0] = '\0';
    outWsPath[0] = '\0';

    if (strlen(gwIdHex) != 32) return false;
    for (size_t i = 0; i < 32; ++i) {
        if (!isHexChar(gwIdHex[i])) return false;
    }

    size_t urlLen = strlen(url);
    if (urlLen == 0 || urlLen > CLOUD_MAX_URL_LEN) return false;
    for (size_t i = 0; i < urlLen; ++i) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c >= 0x7F || c == '?' || c == '#' || c == '@') {
            return false;
        }
    }

    const char* afterScheme = nullptr;
    if (strncmp(url, "https://", 8) == 0) {
        afterScheme = url + 8;
    } else if (strncmp(url, "wss://", 6) == 0) {
        afterScheme = url + 6;
    } else {
        return false;
    }

    const char* slash = strchr(afterScheme, '/');
    size_t authLen = slash ? (size_t)(slash - afterScheme) : strlen(afterScheme);
    if (authLen == 0) return false;

    const char* colon = nullptr;
    for (size_t i = 0; i < authLen; ++i) {
        if (afterScheme[i] == ':') {
            if (colon != nullptr) return false;  // multiple colons
            colon = afterScheme + i;
        }
    }

    size_t hostLen = colon ? (size_t)(colon - afterScheme) : authLen;
    if (hostLen == 0 || hostLen >= hostCap) return false;
    for (size_t i = 0; i < hostLen; ++i) {
        if (!isValidHostChar(afterScheme[i])) return false;
    }

    uint16_t port = 443;
    if (colon) {
        size_t portLen = authLen - hostLen - 1;
        if (portLen == 0 || portLen > 5) return false;
        uint32_t p = 0;
        for (size_t i = 0; i < portLen; ++i) {
            char d = colon[1 + i];
            if (d < '0' || d > '9') return false;
            p = p * 10U + (uint32_t)(d - '0');
        }
        if (p == 0 || p > 65535U) return false;
        port = (uint16_t)p;
    }

    char basePath[CLOUD_MAX_PATH_LEN];
    size_t baseLen = 0;
    if (slash) {
        baseLen = strlen(slash);
        while (baseLen > 0 && slash[baseLen - 1] == '/') {
            --baseLen;
        }
        if (baseLen >= sizeof(basePath)) return false;
        for (size_t i = 0; i < baseLen; ++i) {
            if (!isValidPathChar(slash[i])) return false;
            basePath[i] = slash[i];
        }
    }
    basePath[baseLen] = '\0';

    int n = snprintf(outWsPath, pathCap, "%s/ws/gateway/%s", basePath, gwIdHex);
    if (n <= 0 || (size_t)n >= pathCap) {
        outWsPath[0] = '\0';
        return false;
    }

    memcpy(outHost, afterScheme, hostLen);
    outHost[hostLen] = '\0';
    *outPort = port;
    return true;
}

size_t cloudBase64EncodedLen(size_t rawLen) {
    return ((rawLen + 2U) / 3U) * 4U;
}

bool cloudBase64Encode(const uint8_t* in, size_t inLen, char* out, size_t outCap, size_t* outLen) {
    if (!out || outCap == 0) return false;
    if (inLen > 0 && !in) return false;
    size_t needed = cloudBase64EncodedLen(inLen);
    if (needed >= outCap) return false;

    size_t o = 0;
    for (size_t i = 0; i < inLen; i += 3) {
        uint32_t b0 = in[i];
        uint32_t b1 = (i + 1 < inLen) ? in[i + 1] : 0U;
        uint32_t b2 = (i + 2 < inLen) ? in[i + 2] : 0U;
        uint32_t triple = (b0 << 16) | (b1 << 8) | b2;

        out[o++] = B64_ALPHABET[(triple >> 18) & 0x3F];
        out[o++] = B64_ALPHABET[(triple >> 12) & 0x3F];
        out[o++] = (i + 1 < inLen) ? B64_ALPHABET[(triple >> 6) & 0x3F] : '=';
        out[o++] = (i + 2 < inLen) ? B64_ALPHABET[triple & 0x3F] : '=';
    }
    out[o] = '\0';
    if (outLen) *outLen = o;
    return true;
}

bool cloudBase64Decode(const char* in, size_t inLen, uint8_t* out, size_t outCap, size_t* outLen) {
    if (!outLen) return false;
    *outLen = 0;
    if (inLen == 0) return true;
    if (!in || (!out && outCap > 0) || (inLen % 4U) != 0) return false;

    size_t pad = 0;
    if (in[inLen - 1] == '=') ++pad;
    if (in[inLen - 2] == '=') {
        if (pad == 0) return false;  // "=X" is invalid
        ++pad;
    }

    size_t decodedLen = (inLen / 4U) * 3U - pad;
    if (decodedLen > outCap) return false;

    size_t o = 0;
    for (size_t i = 0; i < inLen; i += 4) {
        bool last = (i + 4 == inLen);
        int v0 = b64Val((unsigned char)in[i]);
        int v1 = b64Val((unsigned char)in[i + 1]);
        if (v0 < 0 || v1 < 0) return false;

        int v2 = 0;
        int v3 = 0;
        bool has2 = !(last && pad >= 2);
        bool has3 = !(last && pad >= 1);

        if (has2) {
            v2 = b64Val((unsigned char)in[i + 2]);
            if (v2 < 0) return false;
        }
        if (has3) {
            v3 = b64Val((unsigned char)in[i + 3]);
            if (v3 < 0) return false;
        }

        uint32_t triple = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12) |
                          ((uint32_t)v2 << 6) | (uint32_t)v3;
        out[o++] = (uint8_t)((triple >> 16) & 0xFF);
        if (has2) out[o++] = (uint8_t)((triple >> 8) & 0xFF);
        if (has3) out[o++] = (uint8_t)(triple & 0xFF);
    }

    *outLen = o;
    return true;
}

void cloudSha1(const uint8_t* data, size_t len, uint8_t outDigest[20]) {
    uint32_t state[5] = {
        0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U
    };

    size_t fullBlocks = len / 64U;
    for (size_t i = 0; i < fullBlocks; ++i) {
        sha1ProcessBlock(state, data + i * 64U);
    }

    uint8_t tail[128];
    memset(tail, 0, sizeof(tail));
    size_t rem = len % 64U;
    if (rem > 0 && data) {
        memcpy(tail, data + fullBlocks * 64U, rem);
    }
    tail[rem] = 0x80;
    size_t totalTailLen = (rem < 56U) ? 64U : 128U;
    uint64_t bitLen = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; ++i) {
        tail[totalTailLen - 1 - (size_t)i] = (uint8_t)((bitLen >> (i * 8)) & 0xFFU);
    }
    for (size_t off = 0; off < totalTailLen; off += 64U) {
        sha1ProcessBlock(state, tail + off);
    }

    for (int i = 0; i < 5; ++i) {
        outDigest[i * 4 + 0] = (uint8_t)((state[i] >> 24) & 0xFFU);
        outDigest[i * 4 + 1] = (uint8_t)((state[i] >> 16) & 0xFFU);
        outDigest[i * 4 + 2] = (uint8_t)((state[i] >> 8) & 0xFFU);
        outDigest[i * 4 + 3] = (uint8_t)(state[i] & 0xFFU);
    }
}

bool cloudComputeWsAccept(const char* clientKeyB64, char* outAcceptB64, size_t outCap) {
    if (!clientKeyB64 || !outAcceptB64 || outCap < 29) return false;
    size_t keyLen = strlen(clientKeyB64);
    if (keyLen == 0 || keyLen > 64) return false;

    char combined[120];
    size_t guidLen = sizeof(WS_GUID) - 1U;
    if (keyLen + guidLen >= sizeof(combined)) return false;
    memcpy(combined, clientKeyB64, keyLen);
    memcpy(combined + keyLen, WS_GUID, guidLen);

    uint8_t digest[20];
    cloudSha1(reinterpret_cast<const uint8_t*>(combined), keyLen + guidLen, digest);
    return cloudBase64Encode(digest, sizeof(digest), outAcceptB64, outCap);
}

bool cloudConstantTimeEqual(const char* a, const char* b, size_t len) {
    if (!a || !b) return false;
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

bool cloudWsEncodeFrame(uint8_t opcode,
                        const uint8_t* payload,
                        size_t payloadLen,
                        const uint8_t maskKey[4],
                        uint8_t* outBuf,
                        size_t outCap,
                        size_t* outLen) {
    if (!maskKey || !outBuf || !outLen || opcode > 0x0F) return false;
    if (payloadLen > 0 && !payload) return false;

    size_t extLenBytes = 0;
    if (payloadLen >= 126U && payloadLen <= 65535U) {
        extLenBytes = 2;
    } else if (payloadLen > 65535U) {
        extLenBytes = 8;
    }
    size_t hdrLen = 2U + extLenBytes + 4U;
    if (payloadLen > outCap || hdrLen > outCap - payloadLen) return false;

    outBuf[0] = (uint8_t)(0x80U | (opcode & 0x0FU));
    if (extLenBytes == 0) {
        outBuf[1] = (uint8_t)(0x80U | (payloadLen & 0x7FU));
    } else if (extLenBytes == 2) {
        outBuf[1] = 0x80U | 126U;
        outBuf[2] = (uint8_t)((payloadLen >> 8) & 0xFFU);
        outBuf[3] = (uint8_t)(payloadLen & 0xFFU);
    } else {
        outBuf[1] = 0x80U | 127U;
        uint64_t plen64 = (uint64_t)payloadLen;
        for (int i = 0; i < 8; ++i) {
            outBuf[2 + i] = (uint8_t)((plen64 >> ((7 - i) * 8)) & 0xFFU);
        }
    }

    memcpy(outBuf + 2 + extLenBytes, maskKey, 4);
    for (size_t i = 0; i < payloadLen; ++i) {
        outBuf[hdrLen + i] = (uint8_t)(payload[i] ^ maskKey[i & 3U]);
    }

    *outLen = hdrLen + payloadLen;
    return true;
}

CloudWsDecodeResult cloudWsDecodeFrame(const uint8_t* buf,
                                         size_t bufLen,
                                         uint8_t* outOpcode,
                                         bool* outFin,
                                         size_t* outPayloadOffset,
                                         size_t* outPayloadLen,
                                         size_t* outFrameLen,
                                         size_t maxPayloadLen) {
    if (!buf || !outOpcode || !outFin || !outPayloadOffset || !outPayloadLen || !outFrameLen) {
        return CLOUD_WS_PROTO_ERROR;
    }
    if (bufLen < 2U) return CLOUD_WS_NEED_MORE;

    if ((buf[0] & 0x70U) != 0U) return CLOUD_WS_PROTO_ERROR;  // RSV bits must be 0
    if ((buf[1] & 0x80U) != 0U) return CLOUD_WS_PROTO_ERROR;  // Server frames must not be masked

    bool fin = (buf[0] & 0x80U) != 0U;
    uint8_t opcode = (uint8_t)(buf[0] & 0x0FU);
    uint8_t len7 = (uint8_t)(buf[1] & 0x7FU);

    size_t hdrLen = 2U;
    uint64_t payloadLen = 0;
    if (len7 < 126U) {
        payloadLen = len7;
    } else if (len7 == 126U) {
        if (bufLen < 4U) return CLOUD_WS_NEED_MORE;
        hdrLen = 4U;
        payloadLen = ((uint64_t)buf[2] << 8) | (uint64_t)buf[3];
        if (payloadLen < 126U) return CLOUD_WS_PROTO_ERROR;  // non-minimal
    } else {
        if (bufLen < 10U) return CLOUD_WS_NEED_MORE;
        hdrLen = 10U;
        if ((buf[2] & 0x80U) != 0U) return CLOUD_WS_PROTO_ERROR;  // MSB must be 0
        for (int i = 0; i < 8; ++i) {
            payloadLen = (payloadLen << 8) | (uint64_t)buf[2 + i];
        }
        if (payloadLen <= 65535ULL) return CLOUD_WS_PROTO_ERROR;  // non-minimal
    }

    if (payloadLen > (uint64_t)maxPayloadLen) return CLOUD_WS_PROTO_ERROR;
    if ((uint64_t)(bufLen - hdrLen) < payloadLen) return CLOUD_WS_NEED_MORE;

    *outOpcode = opcode;
    *outFin = fin;
    *outPayloadOffset = hdrLen;
    *outPayloadLen = (size_t)payloadLen;
    *outFrameLen = hdrLen + (size_t)payloadLen;
    return CLOUD_WS_FRAME_OK;
}

size_t cloudJsonEscapeStr(const char* src, char* dst, size_t dstCap) {
    if (!dst || dstCap == 0) return 0;
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    size_t o = 0;
    for (size_t i = 0; src[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)src[i];
        const char* esc = nullptr;
        char ubuf[7];
        size_t need = 1;
        switch (c) {
            case '"': esc = "\\\""; need = 2; break;
            case '\\': esc = "\\\\"; need = 2; break;
            case '\b': esc = "\\b"; need = 2; break;
            case '\f': esc = "\\f"; need = 2; break;
            case '\n': esc = "\\n"; need = 2; break;
            case '\r': esc = "\\r"; need = 2; break;
            case '\t': esc = "\\t"; need = 2; break;
            default:
                if (c < 0x20U) {
                    snprintf(ubuf, sizeof(ubuf), "\\u%04x", (unsigned)c);
                    esc = ubuf;
                    need = 6;
                }
                break;
        }
        if (o + need >= dstCap) break;
        if (esc) {
            memcpy(dst + o, esc, need);
            o += need;
        } else {
            dst[o++] = (char)c;
        }
    }
    dst[o] = '\0';
    return o;
}

bool cloudJsonExtractString(const char* json,
                            size_t jsonLen,
                            const char* key,
                            char* out,
                            size_t outCap,
                            size_t* outValOffset,
                            size_t* outValLen) {
    size_t valPos = 0;
    if (!findTopLevelKeyValue(json, jsonLen, key, &valPos)) return false;
    if (valPos >= jsonLen || json[valPos] != '"') return false;

    size_t rawStart = valPos + 1;
    size_t i = rawStart;
    size_t o = 0;
    while (i < jsonLen) {
        char c = json[i];
        if (c == '"') {
            if (out && outCap > 0) out[o] = '\0';
            if (outValOffset) *outValOffset = rawStart;
            if (outValLen) *outValLen = i - rawStart;
            return true;
        }
        if (c == '\\') {
            if (i + 1 >= jsonLen) return false;
            char esc = json[i + 1];
            char decoded = esc;
            size_t adv = 2;
            switch (esc) {
                case '"': decoded = '"'; break;
                case '\\': decoded = '\\'; break;
                case '/': decoded = '/'; break;
                case 'b': decoded = '\b'; break;
                case 'f': decoded = '\f'; break;
                case 'n': decoded = '\n'; break;
                case 'r': decoded = '\r'; break;
                case 't': decoded = '\t'; break;
                case 'u': {
                    if (i + 5 >= jsonLen) return false;
                    int h0 = hexNibble(json[i + 2]);
                    int h1 = hexNibble(json[i + 3]);
                    int h2 = hexNibble(json[i + 4]);
                    int h3 = hexNibble(json[i + 5]);
                    if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return false;
                    uint16_t cp = (uint16_t)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                    decoded = (cp < 0x80U) ? (char)cp : '?';
                    adv = 6;
                    break;
                }
                default: return false;
            }
            if (out && outCap > 0) {
                if (o + 1 >= outCap) return false;
                out[o++] = decoded;
            }
            i += adv;
            continue;
        }
        if ((unsigned char)c < 0x20U) return false;
        if (out && outCap > 0) {
            if (o + 1 >= outCap) return false;
            out[o++] = c;
        }
        ++i;
    }
    return false;
}

bool cloudJsonExtractUint(const char* json, size_t jsonLen, const char* key, uint64_t* outVal) {
    if (!outVal) return false;
    size_t valPos = 0;
    if (!findTopLevelKeyValue(json, jsonLen, key, &valPos)) return false;
    if (valPos >= jsonLen || json[valPos] < '0' || json[valPos] > '9') return false;

    uint64_t val = 0;
    size_t i = valPos;
    while (i < jsonLen && json[i] >= '0' && json[i] <= '9') {
        uint64_t d = (uint64_t)(json[i] - '0');
        if (val > (UINT64_MAX - d) / 10ULL) return false;
        val = val * 10ULL + d;
        ++i;
    }
    *outVal = val;
    return true;
}

bool cloudBuildPingJson(char* out, size_t outCap) {
    if (!out || outCap < 16) return false;
    int n = snprintf(out, outCap, "{\"type\":\"ping\"}");
    return n > 0 && (size_t)n < outCap;
}

bool cloudBuildPushJson(const char* urgency,
                        const char* payloadB64,
                        const char* imageId,
                        char* out,
                        size_t outCap,
                        uint8_t targetSlot) {
    if (!out || outCap == 0 || !urgency || !payloadB64 || payloadB64[0] == '\0') return false;
    if (strcmp(urgency, "alarm") != 0 && strcmp(urgency, "info") != 0) return false;

    size_t pos = 0;
    if (!appendRaw(out, outCap, &pos, "{\"type\":\"push\",\"urgency\":") ||
        !appendJsonQuoted(out, outCap, &pos, urgency) ||
        !appendRaw(out, outCap, &pos, ",\"payload_b64\":") ||
        !appendJsonQuoted(out, outCap, &pos, payloadB64)) {
        return false;
    }
    if (imageId && imageId[0] != '\0') {
        if (!appendRaw(out, outCap, &pos, ",\"image_id\":") ||
            !appendJsonQuoted(out, outCap, &pos, imageId)) {
            return false;
        }
    }
    if (targetSlot >= 1U && targetSlot <= 8U) {
        char slotFrag[20];
        snprintf(slotFrag, sizeof(slotFrag), ",\"target_slot\":%u", (unsigned)targetSlot);
        if (!appendRaw(out, outCap, &pos, slotFrag)) {
            return false;
        }
    }
    return appendRaw(out, outCap, &pos, "}");
}

bool cloudBuildCmdReplyJson(const char* reqId, const char* payloadB64, char* out, size_t outCap) {
    if (!out || outCap == 0 || !reqId || reqId[0] == '\0' || !payloadB64 || payloadB64[0] == '\0') {
        return false;
    }
    size_t pos = 0;
    return appendRaw(out, outCap, &pos, "{\"type\":\"cmd_reply\",\"req_id\":") &&
           appendJsonQuoted(out, outCap, &pos, reqId) &&
           appendRaw(out, outCap, &pos, ",\"payload_b64\":") &&
           appendJsonQuoted(out, outCap, &pos, payloadB64) &&
           appendRaw(out, outCap, &pos, "}");
}

bool cloudBuildPairingOpenJson(uint8_t slot,
                               const char* tokenHashHex,
                               uint16_t ttlSec,
                               char* out,
                               size_t outCap) {
    if (!out || outCap == 0 || !tokenHashHex || slot < 1 || slot > 8) return false;
    if (strlen(tokenHashHex) != 64) return false;
    for (size_t i = 0; i < 64; ++i) {
        if (!isHexChar(tokenHashHex[i])) return false;
    }
    int n = snprintf(out, outCap,
                     "{\"type\":\"pairing_open\",\"slot\":%u,\"token_hash\":\"%s\",\"ttl_sec\":%u}",
                     (unsigned)slot, tokenHashHex, (unsigned)ttlSec);
    return n > 0 && (size_t)n < outCap;
}

bool cloudBuildRevokeClientJson(uint8_t slot, char* out, size_t outCap) {
    if (!out || outCap == 0 || slot < 1 || slot > 8) return false;
    int n = snprintf(out, outCap, "{\"type\":\"revoke_client\",\"slot\":%u}", (unsigned)slot);
    return n > 0 && (size_t)n < outCap;
}

bool cloudBuildImageUploadJson(const char* imageId, const char* payloadB64, char* out, size_t outCap) {
    if (!out || outCap == 0 || !imageId || imageId[0] == '\0' || !payloadB64 || payloadB64[0] == '\0') {
        return false;
    }
    size_t pos = 0;
    return appendRaw(out, outCap, &pos, "{\"type\":\"image_upload\",\"image_id\":") &&
           appendJsonQuoted(out, outCap, &pos, imageId) &&
           appendRaw(out, outCap, &pos, ",\"payload_b64\":") &&
           appendJsonQuoted(out, outCap, &pos, payloadB64) &&
           appendRaw(out, outCap, &pos, "}");
}

CloudWsMsgType cloudParseWsMessage(const char* json, size_t jsonLen, CloudWsCmdMsg* outCmd) {
    if (!json || jsonLen == 0) return CLOUD_MSG_UNKNOWN;
    char typeBuf[24];
    if (!cloudJsonExtractString(json, jsonLen, "type", typeBuf, sizeof(typeBuf))) {
        return CLOUD_MSG_UNKNOWN;
    }
    if (strcmp(typeBuf, "pong") == 0) {
        return CLOUD_MSG_PONG;
    }
    if (strcmp(typeBuf, "cmd") == 0) {
        if (!outCmd) return CLOUD_MSG_UNKNOWN;
        memset(outCmd, 0, sizeof(*outCmd));
        if (!cloudJsonExtractString(json, jsonLen, "req_id", outCmd->reqId, sizeof(outCmd->reqId)) ||
            outCmd->reqId[0] == '\0') {
            return CLOUD_MSG_UNKNOWN;
        }
        uint64_t slotVal = 0;
        if (!cloudJsonExtractUint(json, jsonLen, "slot", &slotVal) || slotVal < 1 || slotVal > 8) {
            return CLOUD_MSG_UNKNOWN;
        }
        size_t off = 0;
        size_t plen = 0;
        if (!cloudJsonExtractString(json, jsonLen, "payload_b64", nullptr, 0, &off, &plen) || plen == 0) {
            return CLOUD_MSG_UNKNOWN;
        }
        outCmd->slot = (uint8_t)slotVal;
        outCmd->payloadB64Offset = off;
        outCmd->payloadB64Len = plen;
        return CLOUD_MSG_CMD;
    }
    return CLOUD_MSG_UNKNOWN;
}

bool cloudBuildE2ePushPlainJson(const char* state,
                                const char* triggerKind,
                                const char* zone,
                                const char* detail,
                                char* out,
                                size_t outCap) {
    if (!out || outCap == 0 || !state) return false;
    size_t pos = 0;
    return appendRaw(out, outCap, &pos, "{\"state\":") &&
           appendJsonQuoted(out, outCap, &pos, state) &&
           appendRaw(out, outCap, &pos, ",\"trigger_kind\":") &&
           appendJsonQuoted(out, outCap, &pos, triggerKind ? triggerKind : "none") &&
           appendRaw(out, outCap, &pos, ",\"zone\":") &&
           appendJsonQuoted(out, outCap, &pos, zone ? zone : "") &&
           appendRaw(out, outCap, &pos, ",\"detail\":") &&
           appendJsonQuoted(out, outCap, &pos, detail ? detail : "") &&
           appendRaw(out, outCap, &pos, "}");
}

bool cloudParseE2eCommand(const char* json, size_t jsonLen, CloudE2eCommand* outCmd) {
    if (!json || jsonLen == 0 || !outCmd) return false;
    memset(outCmd, 0, sizeof(*outCmd));
    if (!cloudJsonExtractString(json, jsonLen, "action", outCmd->action, sizeof(outCmd->action)) ||
        outCmd->action[0] == '\0') {
        return false;
    }
    cloudJsonExtractString(json, jsonLen, "pin", outCmd->pin, sizeof(outCmd->pin));
    cloudJsonExtractString(json, jsonLen, "device_id", outCmd->deviceId, sizeof(outCmd->deviceId));
    cloudJsonExtractString(json, jsonLen, "name", outCmd->name, sizeof(outCmd->name));
    cloudJsonExtractString(json, jsonLen, "role", outCmd->role, sizeof(outCmd->role));
    uint64_t slotVal = 0;
    if (cloudJsonExtractUint(json, jsonLen, "slot", &slotVal) && slotVal >= 1ULL && slotVal <= 8ULL) {
        outCmd->slot = static_cast<uint8_t>(slotVal);
    }
    return true;
}

