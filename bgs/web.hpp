#pragma once
// The local web page the client opens during login: the login form, which
// accepts anything and hands back a ticket, and two resources, the name filters
// and the status text table. It runs inside the login server on --web-port.
// This replaces bgs/loopback_auth.py and serves the same bytes.
#include <cstdint>
#include <random>
#include <string>

namespace bgs::web {

inline std::string from_hex(const char* hex) {
    std::string out;
    for (; hex[0] && hex[1]; hex += 2) {
        auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
        out += static_cast<char>(nibble(hex[0]) << 4 | nibble(hex[1]));
    }
    return out;
}

// "ZpmC", four zero bytes, the plain size and the zlib stream, as zlib's default
// level wrote them. The login server advertises the SHA-256 of the filters, so
// these bytes must not change. Both payloads are ours: two made-up filter words
// and the text "Playing". The status table must stay apart from the filters,
// because the client's XML reader never returns when it gets anything else.
inline const std::string& word_filters() {
    static const std::string bytes = from_hex(
        "5a706d43000000001f00000000000000789ce3e2e6624e4a4c1162d1b057d4e412e0e2284a2d4e2d2a4b858a00005b090664");
    return bytes;
}

inline const std::string& rich_presence() {
    static const std::string bytes = from_hex(
        "5a706d43000000001c00000000000000789cb349b1b34955c84cb1553250b20bc849accccc4bb7d14fb5b3d14fb10300769d084b");
    return bytes;
}

inline std::string login_form() {
    return R"({"type": "LOGIN_FORM", "inputs": [)"
           R"({"input_id": "account_name", "type": "text", "label": "E-mail", "max_length": 320}, )"
           R"({"input_id": "password", "type": "password", "label": "Password", "max_length": 128}, )"
           R"({"input_id": "log_in_submit", "type": "submit", "label": "Log In"}]})";
}

inline std::string ticket() {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::random_device random;
    std::string out;
    for (int i = 0; i < 32; ++i) out += alphabet[random() % 64];
    return out;
}

inline std::string response(int status, const std::string& body, const char* type) {
    const char* reason = status == 200 ? "OK" : status == 404 ? "Not Found" : status == 413 ? "Payload Too Large"
                                                                                             : "Bad Request";
    return "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\nContent-Type: " + type +
           "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

// The answer to one request. `headers` holds the request line and headers; the
// body of a login post is never looked at, so typed credentials are not kept.
inline std::string answer(const std::string& method, const std::string& path) {
    const char* json = "application/json;charset=utf-8";
    if (method == "GET" && path == "/resource/empty-wordfilters")
        return response(200, word_filters(), "application/octet-stream");
    if (method == "GET" && path == "/resource/rich-presence")
        return response(200, rich_presence(), "application/octet-stream");
    if (method == "GET" && path == "/battlenet/login") return response(200, login_form(), json);
    if (method == "POST" && path == "/battlenet/login")
        return response(200, R"({"authentication_state": "DONE", "login_ticket": ")" + ticket() + "\"}", json);
    return response(404, "", "text/plain");
}

}  // namespace bgs::web
