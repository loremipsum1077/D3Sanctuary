// Minimal server-side WebSocket (RFC 6455) support: the accept-key computation
// for the opening handshake, and encode/decode of data frames. Enough to carry
// the Battle.net "bgs" RPC stream the PC client speaks after the TLS + HTTP
// upgrade on port 1119 (subprotocol "v1.rpc.battle.net").
//
// Self-contained: a small SHA-1 and Base64 are included so the project keeps its
// no-external-dependency build. No third-party code, no game data.
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace bgs::ws {

// --- SHA-1 (RFC 3174), for the Sec-WebSocket-Accept value only ---
inline std::array<uint8_t, 20> sha1(const uint8_t *data, size_t len) {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    auto rol = [](uint32_t v, int c) { return (v << c) | (v >> (32 - c)); };
    uint64_t total = len;
    std::vector<uint8_t> msg(data, data + len);
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; i--) msg.push_back((total * 8 >> (8 * i)) & 0xff);
    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = (msg[off + 4 * i] << 24) | (msg[off + 4 * i + 1] << 16) |
                   (msg[off + 4 * i + 2] << 8) | msg[off + 4 * i + 3];
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::array<uint8_t, 20> out{};
    for (int i = 0; i < 5; i++)
        for (int j = 0; j < 4; j++) out[4 * i + j] = (h[i] >> (24 - 8 * j)) & 0xff;
    return out;
}

inline std::string base64(const uint8_t *data, size_t len) {
    static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t n = data[i] << 16;
        if (i + 1 < len) n |= data[i + 1] << 8;
        if (i + 2 < len) n |= data[i + 2];
        out.push_back(t[(n >> 18) & 63]);
        out.push_back(t[(n >> 12) & 63]);
        out.push_back(i + 1 < len ? t[(n >> 6) & 63] : '=');
        out.push_back(i + 2 < len ? t[n & 63] : '=');
    }
    return out;
}

// The Sec-WebSocket-Accept response value for a given client Sec-WebSocket-Key.
inline std::string accept_key(const std::string &client_key) {
    static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::string s = client_key + GUID;
    auto d = sha1(reinterpret_cast<const uint8_t *>(s.data()), s.size());
    return base64(d.data(), d.size());
}

// --- Data frames ---
enum Opcode { Continuation = 0x0, Text = 0x1, Binary = 0x2, Close = 0x8, Ping = 0x9, Pong = 0xA };

struct Frame {
    uint8_t opcode = 0;
    bool fin = true;
    std::vector<uint8_t> payload;
};

// Tries to decode one frame from the front of `in`. On success fills `out`, sets
// `consumed` to the number of bytes used, and returns true. Returns false if more
// bytes are needed. Client->server frames are masked (RFC 6455); the mask is
// applied here so `out.payload` is plaintext.
inline bool decode(const std::vector<uint8_t> &in, Frame &out, size_t &consumed) {
    if (in.size() < 2) return false;
    out.fin = in[0] & 0x80;
    out.opcode = in[0] & 0x0f;
    bool masked = in[1] & 0x80;
    uint64_t len = in[1] & 0x7f;
    size_t pos = 2;
    if (len == 126) {
        if (in.size() < pos + 2) return false;
        len = (in[pos] << 8) | in[pos + 1];
        pos += 2;
    } else if (len == 127) {
        if (in.size() < pos + 8) return false;
        len = 0;
        for (int i = 0; i < 8; i++) len = (len << 8) | in[pos + i];
        pos += 8;
    }
    uint8_t mask[4] = {0, 0, 0, 0};
    if (masked) {
        if (in.size() < pos + 4) return false;
        for (int i = 0; i < 4; i++) mask[i] = in[pos + i];
        pos += 4;
    }
    if (in.size() < pos + len) return false;
    out.payload.resize(len);
    for (uint64_t i = 0; i < len; i++) out.payload[i] = in[pos + i] ^ mask[i & 3];
    consumed = pos + len;
    return true;
}

// Encodes a server->client frame. Server frames are never masked.
inline std::vector<uint8_t> encode(uint8_t opcode, const uint8_t *data, size_t len) {
    std::vector<uint8_t> out;
    out.push_back(0x80 | (opcode & 0x0f)); // FIN + opcode
    if (len < 126) {
        out.push_back(static_cast<uint8_t>(len));
    } else if (len <= 0xffff) {
        out.push_back(126);
        out.push_back((len >> 8) & 0xff);
        out.push_back(len & 0xff);
    } else {
        out.push_back(127);
        for (int i = 7; i >= 0; i--) out.push_back((len >> (8 * i)) & 0xff);
    }
    out.insert(out.end(), data, data + len);
    return out;
}
inline std::vector<uint8_t> encode(uint8_t opcode, const std::vector<uint8_t> &v) {
    return encode(opcode, v.data(), v.size());
}

} // namespace bgs::ws
