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
#include "leaderboard.hpp"
#include "websocket.hpp"
#include <cctype>
#include <map>
#include <optional>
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

    // The local web page (web.hpp, served by the login server) that serves the login form and the
    // client's resources, and the gateway port that Start Game hands to the client.
    // The server may change both before use.
    uint16_t web_port = 40100;
    // Turns the ticket the web login handed out into the account it opened.
    // Unset (tests), every login opens the local account.
    std::function<std::optional<int64_t>(const std::string &)> redeem;
    // The account's name, for the battle tag the client shows.
    std::function<std::string(int64_t)> account_name;
    uint16_t game_port = 6665;
    // The address the client reaches the web page and the gateway at: this
    // computer, or its address on a private network when friends join.
    std::string host = "127.0.0.1";
    // The web-auth login URL pushed to the client after Logon. The client opens it
    // to complete its credential step.
    std::string web_url(const char* path) const {
        return "http://" + host + ":" + std::to_string(web_port) + path;
    }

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

        if (hash == service_hash::kPresence && (msg.header.method_id == 1 || msg.header.method_id == 3))
            return handle_presence(msg);
        if (hash == service_hash::kGameRequest && msg.header.method_id == 1)
            return handle_queue_matchmaking(msg);
        if (hash == service_hash::kGameRequest && msg.header.method_id == 3)
            return ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        if (hash == service_hash::kChannelOwner && msg.header.method_id == 2)
            return handle_create_channel(msg);
        if (hash == service_hash::kChannel && msg.header.method_id >= 2 && msg.header.method_id <= 6)
            return handle_channel_call(msg);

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
        const auto web_auth_url = web_url("/battlenet/login");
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
        result.account_id = make_account_id(static_cast<uint64_t>(account()));
        result.game_account_id.push_back(make_game_account_id(static_cast<uint64_t>(account())));
        result.battle_tag = battle_tag();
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
        if (redeem) {
            std::string ticket;
            try {
                ProtoReader in(msg.body);
                while (!in.done()) {
                    WireType type;
                    if (in.tag(type) == 1 && type == WireType::Bytes) ticket = in.str();
                    else in.skip(type);
                }
            } catch (const std::exception &) {}
            const auto opened = redeem(ticket);
            if (!opened) {
                log("AuthenticationService.VerifyWebCredentials -> denied (unknown ticket)");
                return ws::encode(ws::Binary, build_response(msg.header, {}, 3));
            }
            account_ = *opened;
        }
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
        if (req.msg_id == 0) d3_reply = heroes_->digest_list(account());
        if (req.msg_id == 1) {
            try {
                auto id = heroes_->create(req.payload, account());
                ProtoWriter created;
                created.varint_field(1, id); // CreateHeroResponse.hero_id
                d3_reply = created.take();
                log("  -> CreateHeroResponse and saved hero");
            } catch (const std::exception&) {
                log("  -> rejected invalid create-hero request");
                return ws::encode(ws::Binary, build_response(msg.header, {}, 1));
            }
        }
        if (req.msg_id == leaderboard::kList) d3_reply = leaderboard::list(heroes_->saves(), req.payload, account());
        if (req.msg_id == leaderboard::kFetchScores) d3_reply = leaderboard::fetch_scores(heroes_->saves(), req.payload);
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
        const uint8_t rich_sha256[] = {
            0x47,0x1f,0xdd,0xc0,0x22,0xed,0xec,0x3c,
            0xa3,0xba,0x0b,0x21,0xca,0x03,0xe5,0x2b,
            0xf5,0x7e,0x33,0x9b,0x2e,0xae,0xa1,0x8c,
            0x77,0x4c,0xbb,0x26,0x58,0x1a,0x46,0x21
        };
        const bool rich = usage == 0x72707273; // 'rprs', the status text table (XML)
        const auto *hash = rich ? rich_sha256 : empty_sha256;
        ProtoWriter handle;
        handle.fixed32_field(1, 1);
        handle.fixed32_field(2, usage);
        handle.bytes_field(3, std::vector<uint8_t>(hash, hash + 32));
        handle.string_field(4, web_url(rich ? "/resource/rich-presence" : "/resource/empty-wordfilters"));
        log("ResourcesService.GetContentHandle -> local synthetic resource");
        return ws::encode(ws::Binary, build_response(msg.header, handle.take(), 0));
    }

    // Builds the OnNotificationReceived(InitialLoginData) push frame.
    std::vector<uint8_t> build_initial_login_push() {
        log("  -> OnNotificationReceived(InitialLoginData)");
        EntityId account_id = make_account_id(static_cast<uint64_t>(account()));
        EntityId game_account_id = make_game_account_id(static_cast<uint64_t>(account()));
        auto notif = ws::encode(
            ws::Binary, build_request(service_hash::kNotificationListener,
                                      /*OnNotificationReceived*/ 1, server_token_,
                                      build_initial_login_notification(account_id, game_account_id,
                                                                       kInitialLoginServiceId,
                                                                       heroes_->digest_list(account()),
                                                                       heroes_->season(),
                                                                       heroes_->synced_vars())));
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

    // Channel ids pack kind 6, a 24-bit type and the host epoch into the high half,
    // and the host label and channel number into the low half. The client unpacks
    // them and rejects the channel (error 1) when a part is missing.
    static constexpr uint32_t kPartyType = 1, kPartyEpoch = 1, kPartyLabel = 1, kPartyNumber = 1;
    static EntityId party_channel_id() {
        return EntityId{(6ULL << 56) | (uint64_t(kPartyType) << 32) | kPartyEpoch,
                        (uint64_t(kPartyLabel) << 32) | kPartyNumber};
    }
    static std::vector<uint8_t> party_channel_id_parts() {
        ProtoWriter host;
        host.varint_field(1, kPartyLabel);
        host.varint_field(2, kPartyEpoch);
        ProtoWriter id;
        id.varint_field(1, kPartyType);
        id.message_field(2, host.take());
        id.fixed32_field(3, kPartyNumber);
        return id.take();
    }

    std::vector<uint8_t> party_member(const std::vector<uint8_t> &state) {
        ProtoWriter identity;
        identity.message_field(1, make_account_id(static_cast<uint64_t>(account())).serialize());
        identity.message_field(2, make_game_account_id(static_cast<uint64_t>(account())).serialize());
        ProtoWriter member;
        member.message_field(1, identity.take());
        member.message_field(2, state);
        return member.take();
    }

    // A server call addressed to the channel object the client registered.
    std::vector<uint8_t> channel_push(uint32_t method, const std::vector<uint8_t> &body) {
        return channel_push(method, body, channel_listener_);
    }
    std::vector<uint8_t> channel_push(uint32_t method, const std::vector<uint8_t> &body, uint64_t object) {
        Header h;
        h.service_id = 0;
        h.method_id = method;
        h.token = server_token_;
        h.object_id = object;
        h.service_hash = service_hash::kChannelSubscriber;
        server_token_ += 2;
        return ws::encode(ws::Binary, build_message(h, body));
    }

    // PresenceService.Subscribe and Update. Presence reaches a subscriber as a
    // ChannelSubscriber notification whose channel state carries extension 101.
    // This server has one player, so every field comes from that player.
    std::vector<uint8_t> handle_presence(const Message &msg) {
        const bool subscribe = msg.header.method_id == 1;
        std::vector<uint8_t> entity;
        uint64_t object = 0;
        std::vector<std::vector<uint8_t>> changed;
        ProtoReader in(msg.body);
        while (!in.done()) {
            WireType type;
            auto field = in.tag(type);
            if (field == (subscribe ? 2u : 1u) && type == WireType::Bytes) {
                auto s = in.str();
                entity.assign(s.begin(), s.end());
            } else if (subscribe && field == 3 && type == WireType::Varint) {
                object = in.varint();
            } else if (!subscribe && field == 2 && type == WireType::Bytes) {
                auto s = in.str();
                changed.emplace_back(s.begin(), s.end());
            } else in.skip(type);
        }
        auto out = ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        auto &stored = presence_[entity];
        if (subscribe) {
            presence_listeners_[object] = entity;
            for (const auto &item : stored) changed.push_back(item.second);
            log("PresenceService.Subscribe -> NoData, " + std::to_string(changed.size()) + " stored field(s)");
        } else {
            for (const auto &op : changed) stored[presence_key(op)] = op;
            log("PresenceService.Update -> NoData + notify");
        }
        if (changed.empty()) return out;
        ProtoWriter presence;
        presence.message_field(1, entity);
        for (const auto &op : changed) presence.message_field(2, op);
        ProtoWriter state;
        state.message_field(101, presence.take());
        const auto state_bytes = state.take();
        for (const auto &listener : presence_listeners_) {
            if (listener.second != entity || (subscribe && listener.first != object)) continue;
            ProtoWriter note;
            note.message_field(subscribe ? 3 : 2, state_bytes);
            auto push = channel_push(subscribe ? 1 : 6, note.take(), listener.first);
            out.insert(out.end(), push.begin(), push.end());
        }
        return out;
    }

    // FieldOperation { Field field = 1 { FieldKey key = 1 } }
    static std::string presence_key(const std::vector<uint8_t> &op) {
        std::string inner(op.begin(), op.end());
        for (int depth = 0; depth < 2; ++depth) {
            std::vector<uint8_t> bytes(inner.begin(), inner.end());
            ProtoReader in(bytes);
            inner.clear();
            while (!in.done()) {
                WireType type;
                if (in.tag(type) == 1 && type == WireType::Bytes) { inner = in.str(); break; }
                in.skip(type);
            }
        }
        return inner;
    }

    // Value of the first length-delimited field `wanted` in `bytes`.
    static std::vector<uint8_t> child(const std::vector<uint8_t> &bytes, uint32_t wanted) {
        ProtoReader in(bytes);
        while (!in.done()) {
            WireType type;
            if (in.tag(type) == wanted && type == WireType::Bytes) {
                auto s = in.str();
                return std::vector<uint8_t>(s.begin(), s.end());
            }
            in.skip(type);
        }
        return {};
    }

    // bgs.protocol.v2.Attribute { name = 1; Variant value = 2 }
    static std::vector<uint8_t> attribute(const std::string &name, uint32_t variant_field,
                                          uint64_t number, const std::vector<uint8_t> &blob = {}) {
        ProtoWriter value;
        if (variant_field == 5) value.bytes_field(5, blob);
        else value.varint_field(variant_field, number);
        ProtoWriter out;
        out.string_field(1, name);
        out.message_field(2, value.take());
        return out.take();
    }

    // GameRequest.QueueMatchmaking: hand back a request id, then report at once
    // that the game is ready at the local game server.
    std::vector<uint8_t> handle_queue_matchmaking(const Message &msg) {
        log("GameRequest.QueueMatchmaking -> request id + OnMatchmakingResult");
        std::vector<uint8_t> params;
        const auto creation = child(child(msg.body, 1), 2);
        ProtoReader in(creation);
        while (!in.done()) {
            WireType type;
            if (in.tag(type) != 1 || type != WireType::Bytes) { in.skip(type); continue; }
            auto s = in.str();
            std::vector<uint8_t> attr(s.begin(), s.end());
            const auto name = child(attr, 1);
            if (std::string(name.begin(), name.end()) == "GameCreateParams")
                params = child(child(attr, 2), 5);
        }
        if (const auto request = parse_game_request(params)) {
            log("  game request: act=" + std::to_string(request->act) + " quest=" + std::to_string(request->sno_quest) +
                " step=" + std::to_string(request->quest_step) + " handicap=" + std::to_string(request->handicap) +
                " resume_hero=" + std::to_string(request->resume_hero));
            heroes_->save_game_request(*request);
        }
        ProtoWriter id;
        id.fixed64_field(1, 1);
        const auto request_id = id.take();
        ProtoWriter resp;
        resp.message_field(1, request_id);
        auto out = ws::encode(ws::Binary, build_response(msg.header, resp.take(), 0));

        ProtoWriter address;
        address.string_field(1, host);
        address.varint_field(2, game_port);
        ProtoWriter connect;
        connect.message_field(1, address.take());
        connect.message_field(2, attribute("SGameId", 2, 1));
        connect.message_field(2, attribute("GameCreateParams", 5, 0, params));
        connect.message_field(2, attribute("Token", 5, 0, std::vector<uint8_t>(16, 0x5a)));
        ProtoWriter game;
        game.fixed32_field(3, 1);
        game.fixed64_field(4, 1);
        game.fixed64_field(5, 1);
        ProtoWriter result;
        result.message_field(1, request_id);
        result.varint_field(2, 0);
        result.message_field(3, connect.take());
        result.message_field(4, game.take());
        auto push = ws::encode(ws::Binary, build_request(service_hash::kGameRequestListener, 5,
                                                         server_token_, result.take()));
        server_token_ += 2;
        out.insert(out.end(), push.begin(), push.end());
        return out;
    }

    // ChannelOwner.CreateChannel: object_id is required in the response, so an
    // empty reply fails to parse on the client (error 3008). Then report the join.
    std::vector<uint8_t> handle_create_channel(const Message &msg) {
        std::vector<uint8_t> state;
        ProtoReader in(msg.body);
        while (!in.done()) {
            WireType type;
            auto field = in.tag(type);
            if (field == 3 && type == WireType::Bytes) {
                auto s = in.str();
                state.assign(s.begin(), s.end());
            } else if (field == 5 && type == WireType::Varint) {
                channel_listener_ = in.varint();
            } else in.skip(type);
        }
        log("ChannelOwner.CreateChannel -> CreateChannelResponse + OnJoin");
        ProtoWriter resp;
        resp.varint_field(1, kPartyChannelObject);
        resp.message_field(2, party_channel_id().serialize());
        auto out = ws::encode(ws::Binary, build_response(msg.header, resp.take(), 0));
        ProtoWriter leader;
        leader.varint_field(2, 2); // party leader role
        auto self = party_member(leader.take());
        ProtoWriter join;
        join.message_field(1, self);
        join.message_field(2, self);
        // The request leaves the channel type to the server. The client only treats
        // a channel whose type is stated as "default" as a party.
        ProtoWriter defaults;
        defaults.string_field(10, "default");
        defaults.fixed32_field(11, 0x4433); // 'D3'
        auto filled = defaults.take();
        state.insert(state.begin(), filled.begin(), filled.end());
        join.message_field(3, state);
        join.message_field(4, party_channel_id_parts());
        auto push = channel_push(1, join.take());
        out.insert(out.end(), push.begin(), push.end());
        return out;
    }

    // Channel calls: acknowledge, then echo state changes to the only member.
    std::vector<uint8_t> handle_channel_call(const Message &msg) {
        const auto method = msg.header.method_id;
        log("Channel method " + std::to_string(method) + " -> NoData");
        auto out = ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        if (method != 4 && method != 5) return out;
        // Both requests carry state_change in field 2, as do the notifications.
        ProtoWriter note;
        note.message_field(1, make_game_account_id(static_cast<uint64_t>(account())).serialize());
        ProtoReader in(msg.body);
        while (!in.done()) {
            WireType type;
            auto field = in.tag(type);
            if (field == 2 && type == WireType::Bytes) {
                auto s = in.str();
                note.message_field(2, std::vector<uint8_t>(s.begin(), s.end()));
            } else in.skip(type);
        }
        note.message_field(method == 4 ? 3 : 4, party_channel_id_parts());
        auto push = channel_push(method == 4 ? 6 : 7, note.take());
        out.insert(out.end(), push.begin(), push.end());
        return out;
    }

    static constexpr uint64_t kPartyChannelObject = 1;
    uint64_t channel_listener_ = 0;
    std::map<std::vector<uint8_t>, std::map<std::string, std::vector<uint8_t>>> presence_;
    std::map<uint64_t, std::vector<uint8_t>> presence_listeners_;
    HeroStore local_heroes_;
    HeroStore* heroes_;
    int64_t account_ = 0;  // The account this connection plays, once known.
    int64_t account() {
        if (!account_) account_ = heroes_->local_account();
        return account_;
    }
    std::string battle_tag() {
        std::string name = account_name ? account_name(account()) : std::string();
        // A battle tag is a name of letters and digits, then # and a number.
        std::string clean;
        for (unsigned char c : name)
            if (std::isalnum(c)) clean += static_cast<char>(c);
        if (clean.empty()) clean = "Player";
        if (clean.size() > 12) clean.resize(12);
        return clean + "#" + std::to_string(1000 + account());
    }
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
