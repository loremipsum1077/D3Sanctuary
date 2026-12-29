#pragma once
// The local web page the client opens during login: the login form, which
// checks the account and hands back a ticket for it, and two resources, the
// name filters and the status text table. It runs inside the login server on
// --web-port.
#include "../src/data_json.hpp"
#include "../src/play/sha256.hpp"
#include "../src/storage/password.hpp"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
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

// The achievement definitions from the player's own Switch data. The game server
// writes them to generated/achievements.bin (src/play/play.hpp). The client keeps
// its copy by hash, so the hash must be that of these bytes.
struct Achievements {
    std::string bytes, hash;

    static Achievements load(const std::filesystem::path& file) {
        Achievements out;
        std::ifstream in(file, std::ios::binary);
        if (!in) return out;
        out.bytes.assign(std::istreambuf_iterator<char>(in), {});
        if (!out.bytes.empty()) out.hash = sanctuary::play::sha256_file(file);
        return out;
    }
};

inline std::string login_form() {
    return R"({"type": "LOGIN_FORM", "inputs": [)"
           R"({"input_id": "account_name", "type": "text", "label": "E-mail", "max_length": 320}, )"
           R"({"input_id": "password", "type": "password", "label": "Password", "max_length": 128}, )"
           R"({"input_id": "log_in_submit", "type": "submit", "label": "Log In"}]})";
}

inline std::string ticket() {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    for (unsigned char byte : sanctuary::storage::password::random_bytes(32)) out += alphabet[byte % 64];
    return out;
}

// Tickets the login form handed out, each good once and for ten minutes.
class Tickets {
public:
    std::string issue(int64_t account) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto now = std::chrono::steady_clock::now();
        for (auto it = open_.begin(); it != open_.end();)
            it = now - it->second.second > std::chrono::minutes(10) ? open_.erase(it) : std::next(it);
        auto value = ticket();
        open_[value] = {account, now};
        return value;
    }
    std::optional<int64_t> redeem(const std::string& value) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = open_.find(value);
        if (it == open_.end()) return std::nullopt;
        const auto entry = it->second;
        open_.erase(it);
        if (std::chrono::steady_clock::now() - entry.second > std::chrono::minutes(10)) return std::nullopt;
        return entry.first;
    }

private:
    std::mutex mutex_;
    std::map<std::string, std::pair<int64_t, std::chrono::steady_clock::time_point>> open_;
};

// What the login form typed: the account name and the password, from the
// client's post {"inputs": [{"input_id": "account_name", "value": "..."}, ...]}.
struct Typed {
    std::string name, secret;
};

inline std::optional<Typed> typed(const std::string& body) {
    try {
        const auto json = sanctuary::data::JsonParser(body).parse();
        Typed out;
        for (const auto& input : json.list("inputs", 16)) {
            const auto id = input.text("input_id");
            if (id == "account_name") out.name = input.text("value");
            if (id == "password") out.secret = input.text("value");
        }
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// Opens an account for the typed name and password, or none.
using Login = std::function<std::optional<int64_t>(const Typed&)>;

inline std::string response(int status, const std::string& body, const char* type) {
    const char* reason = status == 200 ? "OK" : status == 404 ? "Not Found" : status == 413 ? "Payload Too Large"
                                                                                             : "Bad Request";
    return "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\nContent-Type: " + type +
           "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

// The answer to one request. A login post's body is read only to check the
// account; what was typed is never kept or logged.
inline std::string answer(const std::string& method, const std::string& path, const std::string& body = {},
                          const Login& login = {}, Tickets* tickets = nullptr,
                          const Achievements* achievements = nullptr) {
    const char* json = "application/json;charset=utf-8";
    if (method == "GET" && path == "/resource/empty-wordfilters")
        return response(200, word_filters(), "application/octet-stream");
    if (method == "GET" && path == "/resource/rich-presence")
        return response(200, rich_presence(), "application/octet-stream");
    if (method == "GET" && path == "/resource/achievements" && achievements && !achievements->bytes.empty())
        return response(200, achievements->bytes, "application/octet-stream");
    if (method == "GET" && path == "/battlenet/login") return response(200, login_form(), json);
    if (method == "POST" && path == "/battlenet/login") {
        if (!login || !tickets)
            return response(200, R"({"authentication_state": "DONE", "login_ticket": ")" + ticket() + "\"}", json);
        // A body in another shape counts as an empty form: local play still
        // opens the first account, and a server that requires accounts refuses.
        const auto account = login(typed(body).value_or(Typed{}));
        if (!account) {
            // The form again, with the reason, as the real page answers a wrong password.
            auto form = login_form();
            form.insert(form.size() - 1, R"(, "error_code": "INVALID_ACCOUNT_OR_CREDENTIALS", )"
                                         R"("error_message": "Check the account name and password.")");
            return response(200, form, json);
        }
        return response(200, R"({"authentication_state": "DONE", "login_ticket": ")" + tickets->issue(*account) + "\"}",
                        json);
    }
    return response(404, "", "text/plain");
}

}  // namespace bgs::web
