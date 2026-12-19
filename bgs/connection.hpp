// Drives one PC-client connection at the byte level, independent of sockets and
// TLS so it can be unit-tested with synthetic bytes. A caller feeds received
// bytes in and writes whatever bytes come back out; TLS termination (and the
// real socket) live in bgs_server.cpp, and a TLS front can sit in front of this
// unchanged.
//
// Flow: HTTP WebSocket upgrade -> 101 -> bgs RPC messages over WebSocket frames.
// The only method answered so far is ConnectionService.Connect; every other call
// is logged (service hash + method) so a capture reveals what to implement next.
#pragma once
#include "bgs.hpp"
#include "websocket.hpp"
#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

namespace bgs {

class Session {
public:
    // Optional sink for human-readable progress lines (service/method seen, etc.).
    std::function<void(const std::string &)> log = [](const std::string &) {};

    // When true, every dispatched message's body is logged as hex. Off by default;
    // the server turns it on only when the BGS_DUMP environment variable is set, so
    // it is available for capturing an unknown request without a throwaway edit, yet
    // silent in normal runs. Bodies can carry what a player typed, so keep it off
    // except for a controlled local capture.
    bool dump_bodies = false;

    // True once the peer should be disconnected (bad handshake or a close frame).
    bool closed() const { return closed_; }

    // Feeds received bytes; returns bytes to send back (possibly empty).
    std::vector<uint8_t> feed(const uint8_t *data, size_t n) {
        in_.insert(in_.end(), data, data + n);
        std::vector<uint8_t> out;
        if (!upgraded_) {
            auto it = find_crlfcrlf(in_);
            if (it == in_.size()) return out; // headers incomplete
            std::string req(in_.begin(), in_.begin() + it);
            in_.erase(in_.begin(), in_.begin() + it + 4);
            out = handle_upgrade(req);
            if (closed_) return out;
        }
        // RPC phase: decode as many whole frames as are buffered.
        while (!closed_) {
            ws::Frame f;
            size_t used = 0;
            if (!ws::decode(in_, f, used)) break;
            in_.erase(in_.begin(), in_.begin() + used);
            auto reply = handle_frame(f);
            out.insert(out.end(), reply.begin(), reply.end());
        }
        return out;
    }

private:
    static size_t find_crlfcrlf(const std::vector<uint8_t> &b) {
        for (size_t i = 0; i + 3 < b.size(); i++)
            if (b[i] == '\r' && b[i + 1] == '\n' && b[i + 2] == '\r' && b[i + 3] == '\n')
                return i;
        return b.size();
    }

    static std::string header_value(const std::string &req, const std::string &name) {
        // Case-insensitive line search for "name:".
        std::string low = req, key = name + ":";
        for (char &c : low) c = static_cast<char>(tolower(c));
        std::string lowkey = key;
        for (char &c : lowkey) c = static_cast<char>(tolower(c));
        size_t p = low.find("\n" + lowkey);
        if (p == std::string::npos) {
            if (low.compare(0, lowkey.size(), lowkey) == 0) p = 0;
            else return "";
        } else {
            p += 1;
        }
        size_t vs = req.find(':', p) + 1;
        size_t ve = req.find('\r', vs);
        if (ve == std::string::npos) ve = req.find('\n', vs);
        if (ve == std::string::npos) ve = req.size();
        std::string v = req.substr(vs, ve - vs);
        size_t a = v.find_first_not_of(" \t");
        size_t b = v.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? "" : v.substr(a, b - a + 1);
    }

    std::vector<uint8_t> handle_upgrade(const std::string &req) {
        std::string key = header_value(req, "Sec-WebSocket-Key");
        std::string proto = header_value(req, "Sec-WebSocket-Protocol");
        if (key.empty()) {
            log("rejected: not a WebSocket upgrade");
            closed_ = true;
            std::string r = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n";
            return std::vector<uint8_t>(r.begin(), r.end());
        }
        log("websocket upgrade (subprotocol '" + proto + "')");
        std::string first = proto.substr(0, proto.find(','));
        size_t a = first.find_first_not_of(" \t");
        if (a != std::string::npos) first = first.substr(a);
        std::string resp =
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " + ws::accept_key(key) + "\r\n";
        if (!first.empty()) resp += "Sec-WebSocket-Protocol: " + first + "\r\n";
        resp += "\r\n";
        upgraded_ = true;
        return std::vector<uint8_t>(resp.begin(), resp.end());
    }

    std::vector<uint8_t> handle_frame(const ws::Frame &f) {
        if (f.opcode == ws::Close) {
            log("client closed the websocket");
            closed_ = true;
            return ws::encode(ws::Close, nullptr, 0);
        }
        if (f.opcode == ws::Ping) return ws::encode(ws::Pong, f.payload);
        if (f.opcode != ws::Binary && f.opcode != ws::Continuation) return {};
        Message msg;
        try {
            msg = parse_message(f.payload);
        } catch (const std::exception &e) {
            log(std::string("bad bgs frame: ") + e.what());
            return {};
        }
        return dispatch(msg);
    }

    std::vector<uint8_t> dispatch(const Message &msg) {
        uint32_t hash = msg.header.service_hash.value_or(0);
        if (dump_bodies) {
            std::string h;
            char t[4];
            for (unsigned char c : msg.body) {
                std::snprintf(t, sizeof(t), "%02x", c);
                h += t;
            }
            char head[96];
            std::snprintf(head, sizeof(head), "body 0x%08X/%u (%zu bytes): ", hash,
                          msg.header.method_id, msg.body.size());
            log(std::string(head) + h);
        }
        if (hash == service_hash::kConnection && msg.header.method_id == 1)
            return handle_connect(msg);
        if (hash == service_hash::kAuthServer && msg.header.method_id == 1)
            return handle_logon(msg);
        if (hash == service_hash::kSession && msg.header.method_id == 1)
            return handle_create_session(msg);
        if (hash == service_hash::kAccount && msg.header.method_id == 30)
            return handle_get_account_state(msg);
        if (hash == service_hash::kAccount && msg.header.method_id == 25) {
            // AccountService.Subscribe -> SubscriptionUpdateResponse. An empty
            // response (no refs) is valid; notifications, if needed, come later.
            log("AccountService.Subscribe -> SubscriptionUpdateResponse");
            return ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        }
        if (hash == service_hash::kConnection && msg.header.method_id == 5) {
            // ConnectionService.KeepAlive is declared NO_RESPONSE: the client sends
            // it periodically and expects nothing back. Replying (even an empty OK)
            // is an unexpected message that makes the client treat the link as
            // unhealthy ("Disconnected from Diablo Network"), so stay silent.
            return {};
        }

        char buf[96];
        std::snprintf(buf, sizeof(buf),
                      "unhandled call: service_hash=0x%08X method=%u token=%u (body %zu bytes)",
                      hash, msg.header.method_id, msg.header.token, msg.body.size());
        log(buf);
        // Reply with an empty OK so the client is not left waiting while we learn
        // which service this is from the log.
        return ws::encode(ws::Binary, build_response(msg.header, {}, 0));
    }

    std::vector<uint8_t> handle_connect(const Message &msg) {
        log("ConnectionService.Connect -> ConnectResponse");
        ConnectResponse resp;
        resp.server_id.label = 1;
        resp.server_id.epoch = static_cast<uint32_t>(std::time(nullptr));
        resp.client_id.label = ++client_counter_;
        resp.client_id.epoch = resp.server_id.epoch;
        resp.server_time = static_cast<uint64_t>(resp.server_id.epoch) * 1000ULL;
        return ws::encode(ws::Binary, build_response(msg.header, resp.serialize(), 0));
    }

    // AuthenticationService.Logon. Real Battle.net would run a password module
    // exchange here; this private, offline server accepts any login and reports
    // success straight away. We first answer the Logon RPC (NoData), then make a
    // server-initiated call to the client's AuthenticationListener.OnLogonComplete
    // (method 5) carrying a LogonResult with error_code 0 and synthetic account
    // ids. No credential is checked and none is needed.
    std::vector<uint8_t> handle_logon(const Message &msg) {
        log("AuthenticationService.Logon -> NoData + OnLogonComplete(ok)");
        auto out = ws::encode(ws::Binary, build_response(msg.header, {}, 0));

        LogonResult result;
        result.error_code = 0;
        result.account_id = {0x100000000ULL, 1};
        result.game_account_id.push_back({0x200000000ULL, 1});
        auto call = ws::encode(ws::Binary,
                               build_request(service_hash::kAuthClient, /*OnLogonComplete*/ 5,
                                             server_token_, result.serialize()));
        server_token_ += 2;
        out.insert(out.end(), call.begin(), call.end());
        return out;
    }

    // SessionService.CreateSession: hand back a session id so the client has a
    // session to carry. A private server can mint any id.
    std::vector<uint8_t> handle_create_session(const Message &msg) {
        log("SessionService.CreateSession -> CreateSessionResponse");
        CreateSessionResponse resp;
        resp.session_id = "d3-session-" + std::to_string(++session_counter_);
        return ws::encode(ws::Binary, build_response(msg.header, resp.serialize(), 0));
    }

    // AccountService.GetAccountState: answer with an empty account state (valid;
    // no fields are required). Enough to satisfy the query without inventing data.
    std::vector<uint8_t> handle_get_account_state(const Message &msg) {
        log("AccountService.GetAccountState -> GetAccountStateResponse");
        GetAccountStateResponse resp;
        return ws::encode(ws::Binary, build_response(msg.header, resp.serialize(), 0));
    }

    std::vector<uint8_t> in_;
    uint32_t session_counter_ = 0;
    uint32_t server_token_ = 2; // token space for server-initiated calls
    bool upgraded_ = false;
    bool closed_ = false;
    uint32_t client_counter_ = 0;
};

} // namespace bgs
