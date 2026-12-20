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
#include "heroes.hpp"
#include "websocket.hpp"
#include <cstdint>
#include <ctime>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace bgs {

class Session {
public:
    explicit Session(HeroStore* heroes = nullptr) : heroes_(heroes ? heroes : &local_heroes_) {}
    // Optional sink for human-readable progress lines (service/method seen, etc.).
    std::function<void(const std::string &)> log = [](const std::string &) {};

    // When true, every dispatched message's body is logged as hex. Off by default;
    // the server turns it on only when the BGS_DUMP environment variable is set, so
    // it is available for capturing an unknown request without a throwaway edit, yet
    // silent in normal runs. Bodies can carry what a player typed, so keep it off
    // except for a controlled local capture.
    bool dump_bodies = false;

    // The web-auth login URL pushed to the client after Logon. It points at a page
    // we serve on loopback; the client opens it to complete its credential step.
    // The server may override it (e.g. from an environment variable) before use.
    std::string web_auth_url = "http://127.0.0.1:40100/battlenet/login";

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
            char head[128];
            std::snprintf(head, sizeof(head),
                          "body 0x%08X/%u tok=%u obj=%lld (%zu bytes): ", hash,
                          msg.header.method_id, msg.header.token,
                          msg.header.object_id ? (long long)*msg.header.object_id : -1,
                          msg.body.size());
            log(std::string(head) + h);
        }
        if (hash == service_hash::kConnection && msg.header.method_id == 1)
            return handle_connect(msg);
        if (hash == service_hash::kAuthServer && msg.header.method_id == 1)
            return handle_logon(msg);
        if (hash == service_hash::kAuthServer && msg.header.method_id == 7)
            return handle_verify_web_credentials(msg);
        if (hash == service_hash::kAuthServer && msg.header.method_id == 6) {
            log("AuthenticationService.SelectGameAccount -> NoData");
            return ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        }
        if (hash == service_hash::kGameUtilities && msg.header.method_id == 1)
            return handle_process_client_request(msg);
        if (hash == service_hash::kNotificationService && msg.header.method_id == 6) {
            log("NotificationService method 6 -> NoData");
            return ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        }
        if (hash == 0x5DBB51C2 && msg.header.method_id == 1) {
            try {
                auto request = parse_d3_client_request(msg.body);
                if (request.msg_id != 270)
                    log("GameUtilities v2 custom-message RPC d3_msg_id=" + std::to_string(request.msg_id));
                return handle_process_client_request(msg);
            } catch (const std::exception &) {
                log("candidate custom-message RPC was not a ClientRequest");
            }
        }
        if (hash == service_hash::kSession && msg.header.method_id == 1)
            return handle_create_session(msg);
        if (hash == service_hash::kResources && msg.header.method_id == 1)
            return handle_get_content_handle(msg);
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
            // Send the initial-login push only after the client requested it and
            // received the queued response. The push is a separate notification.
            if (session_created_ && initial_login_requested_ && !initial_login_sent_) {
                initial_login_sent_ = true;
                return build_initial_login_push();
            }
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

    // AuthenticationService.Logon. The 2.8 retail client requires a web-auth round
    // trip: acknowledge the Logon RPC (NoData), then push the external challenge
    // (ChallengeNotify.OnExternalChallenge) carrying the login URL. The client fetches
    // that URL (our loopback login form), posts its credentials, and calls
    // VerifyWebCredentials, which is where the logon is completed. No real credential
    // is checked; the form accepts any throwaway value.
    std::vector<uint8_t> handle_logon(const Message &msg) {
        auto out = ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        log("AuthenticationService.Logon -> NoData + OnExternalChallenge(" + web_auth_url + ")");
        ChallengeExternalRequest ch;
        ch.payload_type = "web_auth_url";
        ch.payload = web_auth_url;
        ch.challenge_url = web_auth_url; // 2.8 client reads the URL from field 3
        auto call = ws::encode(
            ws::Binary, build_request(service_hash::kChallengeNotify,
                                      /*OnExternalChallenge*/ 3, server_token_,
                                      ch.serialize()));
        server_token_ += 2;
        out.insert(out.end(), call.begin(), call.end());
        return out;
    }

    // Pushes OnLogonComplete(success) to the client, called from the
    // VerifyWebCredentials path once the client finishes its web login. The 2.8
    // auth-client listener (hash 0x71240E35) registers only methods 5/10/12 -- it
    // has no OnGameAccountSelected (method 14) -- so we do not push one. The client
    // learns its game account from the InitialLoginData notification's target id.
    std::vector<uint8_t> complete_logon() {
        std::vector<uint8_t> out;
        LogonResult result;
        result.error_code = 0;
        result.account_id = make_account_id(1);
        result.game_account_id.push_back(make_game_account_id(1));
        result.battle_tag = "Tester#1234";
        result.available_region.push_back(1);
        result.connected_region = 1;
        result.geoip_country = "US";
        result.session_key = session_key();
        result.client_id = "local-client-1";

        auto complete = ws::encode(
            ws::Binary, build_request(service_hash::kAuthClient, /*OnLogonComplete*/ 5,
                                      server_token_, result.serialize()));
        server_token_ += 2;
        out.insert(out.end(), complete.begin(), complete.end());
        return out;
    }

    // AuthenticationService.VerifyWebCredentials (method 7): the client calls this
    // after its web login. We accept any credential, answer NoData, then push
    // OnLogonComplete (full result). Account selection is a later client action.
    std::vector<uint8_t> handle_verify_web_credentials(const Message &msg) {
        log("AuthenticationService.VerifyWebCredentials -> NoData + OnLogonComplete(ok)");
        auto out = ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        auto done = complete_logon();
        out.insert(out.end(), done.begin(), done.end());
        return out;
    }

    // GameUtilities.ProcessClientRequest (method 1): the client wraps a D3 message
    // in here. We answer hero creation (id 1) and hero-list requests (id 0);
    // other ids get an empty CustomMessage for now so the client is not left
    // waiting while we learn which ones it needs.
    std::vector<uint8_t> handle_process_client_request(const Message &msg) {
        D3ClientRequest req = parse_d3_client_request(msg.body);
        char buf[80];
        std::snprintf(buf, sizeof(buf),
                      "GameUtilities.ProcessClientRequest d3_msg_id=%lld",
                      static_cast<long long>(req.msg_id));
        if (req.msg_id != 270) log(buf);
        std::vector<uint8_t> d3_reply;
        if (req.msg_id == 0) d3_reply = heroes_->digest_list();
        if (req.msg_id == 1) {
            try {
                auto id = heroes_->create(req.payload);
                ProtoWriter created;
                created.varint_field(1, id); // CreateHeroResponse.hero_id
                d3_reply = created.take();
                log("  -> CreateHeroResponse and saved hero");
            } catch (const std::exception&) {
                log("  -> rejected invalid create-hero request");
                return ws::encode(ws::Binary, build_response(msg.header, {}, 1));
            }
        }
        if (req.msg_id == 6) {
            initial_login_requested_ = true;
            d3_reply = initial_login_queued_response(kInitialLoginServiceId);
            log("  -> InitialLoginDataQueuedResponse(service_id=1)");
        }
        auto out = ws::encode(ws::Binary,
                              build_response(msg.header, build_client_response(d3_reply), 0));
        if (req.msg_id == 6 && session_created_ && !initial_login_sent_) {
            initial_login_sent_ = true;
            auto notification = build_initial_login_push();
            out.insert(out.end(), notification.begin(), notification.end());
            log("  -> OnInitialLoginData immediately after queued response");
        }
        return out;
    }

    // SessionService.CreateSession: hand back a session id so the client has a
    // session to carry. A private server can mint any id.
    std::vector<uint8_t> handle_create_session(const Message &msg) {
        log("SessionService.CreateSession -> CreateSessionResponse + OnSessionCreated");
        CreateSessionResponse resp;
        resp.session_id = "d3-session-" + std::to_string(++session_counter_);
        // Initial login data follows the client's custom message 6 request. Do
        // not push it at session creation, before that request is observed.
        session_created_ = true;
        auto out = ws::encode(ws::Binary, build_response(msg.header, resp.serialize(), 0));
        // The session is usable only after the client receives its session
        // notification. Use the same runtime key and identity as logon.
        ProtoWriter account; account.fixed32_field(1, 1);
        GameAccountHandle game; game.id = 1; game.program = kProgramD3; game.region = 1;
        ProtoWriter identity;
        identity.message_field(1, account.take());
        identity.message_field(2, game.serialize());
        ProtoWriter notice;
        notice.message_field(1, identity.take());
        notice.varint_field(2, 0);
        notice.string_field(3, resp.session_id);
        notice.bytes_field(4, session_key());
        notice.string_field(5, "local-client-1");
        auto push = ws::encode(ws::Binary,
            build_request(service_hash::kSessionListener, 1, server_token_, notice.take()));
        server_token_ += 2;
        out.insert(out.end(), push.begin(), push.end());
        return out;
    }

    const std::vector<uint8_t> &session_key() {
        if (session_key_.empty()) {
            std::random_device random;
            for (size_t i = 0; i < 64; ++i)
                session_key_.push_back(static_cast<uint8_t>(random()));
        }
        return session_key_;
    }

    std::vector<uint8_t> handle_get_content_handle(const Message &msg) {
        // Serve a compressed synthetic WordFilters message on loopback.
        // The hash covers its complete local resource envelope.
        uint32_t usage = 0;
        ProtoReader request(msg.body);
        while (!request.done()) {
            WireType type; uint32_t field = request.tag(type);
            if (field == 2 && type == WireType::Fixed32)
                usage = request.fixed32();
            else if (field == 2 && type == WireType::Varint)
                usage = static_cast<uint32_t>(request.varint());
            else request.skip(type);
        }
        const uint8_t empty_sha256[] = {
            0x42,0xc8,0xea,0x1e,0xcd,0x26,0x83,0xb0,
            0x72,0x16,0x43,0x0d,0xac,0x86,0xc1,0xeb,
            0x24,0xcc,0x8a,0xbf,0x51,0x45,0x57,0x67,
            0x13,0x1d,0x14,0x82,0xaf,0xe1,0xe4,0xd0
        };
        ProtoWriter handle;
        handle.fixed32_field(1, 1);
        handle.fixed32_field(2, usage);
        handle.bytes_field(3, std::vector<uint8_t>(empty_sha256, empty_sha256 + sizeof(empty_sha256)));
        handle.string_field(4, "http://127.0.0.1:40100/resource/empty-wordfilters");
        log("ResourcesService.GetContentHandle -> local synthetic resource");
        return ws::encode(ws::Binary, build_response(msg.header, handle.take(), 0));
    }

    // Builds the OnNotificationReceived(InitialLoginData) push frame.
    std::vector<uint8_t> build_initial_login_push() {
        log("  -> OnNotificationReceived(InitialLoginData)");
        EntityId account_id = make_account_id(1);
        EntityId game_account_id = make_game_account_id(1);
        auto notif = ws::encode(
            ws::Binary, build_request(service_hash::kNotificationListener,
                                      /*OnNotificationReceived*/ 1, server_token_,
                                      build_initial_login_notification(account_id, game_account_id,
                                                                       kInitialLoginServiceId,
                                                                       heroes_->digest_list())));
        server_token_ += 2;
        return notif;
    }

    // AccountService.GetAccountState: answer with an empty account state (valid;
    // no fields are required). Enough to satisfy the query without inventing data.
    std::vector<uint8_t> handle_get_account_state(const Message &msg) {
        log("AccountService.GetAccountState -> GetAccountStateResponse");
        GetAccountStateResponse resp;
        return ws::encode(ws::Binary, build_response(msg.header, resp.serialize(), 0));
    }

    HeroStore local_heroes_;
    HeroStore* heroes_;
    std::vector<uint8_t> in_;
    uint32_t session_counter_ = 0;
    std::vector<uint8_t> session_key_;
    uint32_t server_token_ = 2; // token space for server-initiated calls
    bool upgraded_ = false;
    bool closed_ = false;
    bool session_created_ = false;     // CreateSession handled; ready to push login data
    static constexpr uint32_t kInitialLoginServiceId = 1;
    bool initial_login_requested_ = false;
    bool initial_login_sent_ = false;  // InitialLoginData push already sent once
    uint32_t client_counter_ = 0;
};

} // namespace bgs
