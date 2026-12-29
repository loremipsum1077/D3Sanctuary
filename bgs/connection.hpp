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
#include "web.hpp"
#include "heroes.hpp"
#include "leaderboard.hpp"
#include "social.hpp"
#include "websocket.hpp"
#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
#include <mutex>
#include <set>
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
    explicit Session(HeroStore* heroes = nullptr, Social* social = nullptr)
        : social_(social ? social : &local_social_), heroes_(heroes ? heroes : &local_heroes_) {}
    ~Session() { leave_social(); }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Where other players' calls for this client wait; the server sends them with drain().
    std::shared_ptr<Outbox> outbox() const { return outbox_; }
    std::vector<uint8_t> drain() { return upgraded_ ? deliver(outbox_->take()) : std::vector<uint8_t>(); }
    // The id of the party an account founded.
    static EntityId party_channel_entity(int64_t founder) { return channel_id(founder); }
    // Leaves the shared channels and presence, as when the client goes away.
    void close_social() { leave_social(); }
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
    // The achievement definitions the web page serves, if the data folder has them.
    const web::Achievements* achievements = nullptr;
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
        const auto pushed = drain();
        out.insert(out.end(), pushed.begin(), pushed.end());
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
        if (hash == service_hash::kConnection && msg.header.method_id == 7) return handle_request_disconnect(msg);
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

        if (hash == service_hash::kPresence && msg.header.method_id >= 1 && msg.header.method_id <= 4)
            return handle_presence(msg);
        if (hash == service_hash::kFriends)
            return handle_friends(msg);
        if (hash == service_hash::kUserManager)
            return handle_user_manager(msg);
        if (hash == service_hash::kChannelInvitation)
            return handle_channel_invitation(msg);
        if (hash == service_hash::kNotificationService && msg.header.method_id == 1)
            return handle_send_notification(msg);
        if (hash == service_hash::kChannelOwner && msg.header.method_id == 4)
            return handle_list_channels(msg);
        if (hash == service_hash::kChannelOwner && msg.header.method_id == 3)
            return handle_join_channel(msg);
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

    // ConnectionService.RequestDisconnect (method 7, no response): the client is
    // done with this connection, after a logout or a login that failed. It waits
    // for the server to end the connection, and the next login hangs until then.
    // ForceDisconnect (method 4) hands its error code back before the close.
    std::vector<uint8_t> handle_request_disconnect(const Message &msg) {
        uint64_t code = 0;
        try {
            ProtoReader in(msg.body);
            while (!in.done()) {
                WireType type;
                if (in.tag(type) == 1 && type == WireType::Varint) code = in.varint();
                else in.skip(type);
            }
        } catch (const std::exception &) {}
        log("ConnectionService.RequestDisconnect -> ForceDisconnect, closing");
        ProtoWriter notification;
        notification.varint_field(1, code);
        auto out = ws::encode(ws::Binary, build_request(service_hash::kConnection, /*ForceDisconnect*/ 4, server_token_,
                                                        notification.take()));
        server_token_ += 2;
        closed_ = true;
        return out;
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
        if (req.msg_id == challenge::kFetchHeroData) {
            if (const auto week = heroes_->challenge()) {
                d3_reply = challenge::fetch_hero_data(*week);
                log("  -> ChallengeRiftFetchHeroDataResponse (challenge " + std::to_string(week->number) + ")");
            } else {
                log("  -> no challenge files in the data folder");
            }
        }
        if (req.msg_id == leaderboard::kList) d3_reply = leaderboard::list(heroes_->saves(), req.payload, account());
        if (req.msg_id == leaderboard::kFetchScores) d3_reply = leaderboard::fetch_scores(heroes_->saves(), req.payload);
        if (req.msg_id == kSelectHero) select_hero(req.payload);
        if (req.msg_id == kGetAccountPrefs) d3_reply = kept_setting("preferences");
        if (req.msg_id == kSetAccountSettings) keep_setting("account", req.payload);
        if (req.msg_id == kSetAccountPrefs) keep_setting("preferences", req.payload);
        if (req.msg_id == kTutorialFlags) keep_setting("tutorials", req.payload);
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
        // The client keys its friends lists by this identity, so it must be the
        // account that signed in.
        ProtoWriter account; account.fixed32_field(1, static_cast<uint32_t>(this->account()));
        GameAccountHandle game; game.id = static_cast<uint32_t>(this->account()); game.program = kProgramD3; game.region = 1;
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

    // Where the client gets the achievement definitions: D3.OnlineService.ContentHandle
    // { hash = 1; usage = 2; region = 3; proto_url = 4 }. Empty without the file.
    std::vector<uint8_t> achievements_handle() const {
        if (!achievements || achievements->bytes.empty()) return {};
        ProtoWriter handle;
        handle.string_field(1, achievements->hash);
        handle.string_field(2, "achu");
        handle.string_field(3, "US");
        handle.string_field(4, web_url("/resource/achievements"));
        return handle.take();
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
                                                                       heroes_->synced_vars(),
                                                                       heroes_->challenge().has_value(),
                                                                       {kept_setting("account"), kept_setting("tutorials")},
                                                                       achievements_handle())));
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
        if (auto request = parse_game_request(params)) {
            if (request->game_type == kChallengeGameType) {
                if (const auto week = heroes_->challenge()) {
                    request->extra = challenge::request_lines(*week);
                    log("  challenge rift " + std::to_string(week->number) + " from " + week->file.filename().string());
                } else {
                    log("  challenge rift asked for, but the data folder has no challenge files");
                }
            }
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
        auto push = ws::encode(ws::Binary, build_request(service_hash::kGameRequestListener, 5,
                                                         server_token_, matchmaking_result(request_id, params)));
        server_token_ += 2;
        out.insert(out.end(), push.begin(), push.end());
        bring_party_along(params);
        return out;
    }

    // MatchmakingResultNotification: the game is ready at the local game server.
    // Every game is the one shared game, so the same answer also sends a party
    // member into the game its leader is in.
    std::vector<uint8_t> matchmaking_result(const std::vector<uint8_t> &request_id,
                                            const std::vector<uint8_t> &params) const {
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
        return result.take();
    }
    static std::vector<uint8_t> unrequested_id() {
        ProtoWriter id;
        id.fixed64_field(1, 0);
        return id.take();
    }

    // A player in a party started a game: the party remembers it, and the other
    // members who are not in a game are sent along, as the leader's "Start Game"
    // pulls the party in. Members who join later follow from the party invitation.
    void bring_party_along(const std::vector<uint8_t> &params) {
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
        const int64_t me = account();
        social_->set_in_game(me, true);
        for (const auto number : social_->channels_of(me)) {
            if (number == Social::kGeneralChat) continue;
            auto *party = social_->find_channel(number);
            if (!party) continue;
            party->game_params = params;
            party->game_starter = me;
            for (const auto &m : party->members) {
                if (m.account == me || social_->in_game(m.account)) continue;
                send_into_game_locked(m.account, params);
            }
        }
    }
    void send_into_game_locked(int64_t who, const std::vector<uint8_t> &params) {
        log("  sending party member " + battle_tag_of(who) + " into the game");
        social_->post(who, Push{service_hash::kGameRequestListener, 5, 0, matchmaking_result(unrequested_id(), params)});
    }

    // ---- Shared with the other players: presence, friends, chat, parties (social.hpp) ----

    // First varint or fixed64 field `wanted` in `bytes`, or 0.
    static uint64_t number(const std::vector<uint8_t> &bytes, uint32_t wanted) {
        ProtoReader in(bytes);
        while (!in.done()) {
            WireType type;
            const auto field = in.tag(type);
            if (field == wanted && type == WireType::Varint) return in.varint();
            if (field == wanted && type == WireType::Fixed64) return in.fixed64();
            if (field == wanted && type == WireType::Fixed32) return in.fixed32();
            in.skip(type);
        }
        return 0;
    }
    static std::string text(const std::vector<uint8_t> &bytes, uint32_t wanted) {
        const auto value = child(bytes, wanted);
        return std::string(value.begin(), value.end());
    }
    static std::vector<uint8_t> entity(const EntityId &id) { return id.serialize(); }
    static int64_t entity_account(const std::vector<uint8_t> &id) {
        return static_cast<int64_t>(number(id, 2) & 0xffffffffffffULL);
    }

    static std::string make_battle_tag(const std::string &name, int64_t id) {
        // A battle tag is a name of letters and digits, then # and a number.
        std::string clean;
        for (unsigned char c : name)
            if (std::isalnum(c)) clean += static_cast<char>(c);
        if (clean.empty()) clean = "Player";
        if (clean.size() > 12) clean.resize(12);
        return clean + "#" + std::to_string(1000 + id);
    }
    std::string battle_tag_of(int64_t id) {
        if (id == account()) return battle_tag();
        return make_battle_tag(account_name ? account_name(id) : std::string(), id);
    }
    // The account a battle tag names, when it is a local account's tag.
    std::optional<int64_t> account_of_tag(const std::string &tag) {
        const auto hash = tag.rfind('#');
        if (hash == std::string::npos || hash + 1 >= tag.size()) return std::nullopt;
        int64_t number = 0;
        for (size_t i = hash + 1; i < tag.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(tag[i])) || number > 1000000000) return std::nullopt;
            number = number * 10 + (tag[i] - '0');
        }
        const int64_t id = number - 1000;
        if (id <= 0) return std::nullopt;
        if (account_name && account_name(id).empty()) return std::nullopt;
        auto lower = [](std::string s) {
            for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        if (lower(battle_tag_of(id)) != lower(tag)) return std::nullopt;
        return id;
    }

    static std::vector<uint8_t> identity(int64_t id) {
        ProtoWriter out;
        out.message_field(1, entity(make_account_id(static_cast<uint64_t>(id))));
        out.message_field(2, entity(make_game_account_id(static_cast<uint64_t>(id))));
        return out.take();
    }
    std::vector<uint8_t> member(int64_t id, uint32_t role) {
        ProtoWriter info;
        info.string_field(3, battle_tag_of(id));
        ProtoWriter state;
        if (role) state.varint_field(2, role);
        state.message_field(4, info.take());
        ProtoWriter out;
        out.message_field(1, identity(id));
        out.message_field(2, state.take());
        return out.take();
    }

    // FieldOperation { Field { FieldKey { program, group, field, unique_id }, Variant }, operation }.
    static std::vector<uint8_t> field_operation(uint32_t program, uint32_t group, uint32_t field,
                                                const std::vector<uint8_t> &variant, bool clear = false,
                                                uint64_t unique = 0) {
        ProtoWriter key;
        key.varint_field(1, program);
        key.varint_field(2, group);
        key.varint_field(3, field);
        if (unique) key.varint_field(4, unique);
        ProtoWriter f;
        f.message_field(1, key.take());
        f.message_field(2, variant);
        ProtoWriter op;
        op.message_field(1, f.take());
        if (clear) op.varint_field(2, 1);
        return op.take();
    }
    static std::vector<uint8_t> variant_bool(bool v) { ProtoWriter w; w.varint_field(2, v ? 1 : 0); return w.take(); }
    static std::vector<uint8_t> variant_int(int64_t v) { ProtoWriter w; w.varint_field(3, static_cast<uint64_t>(v)); return w.take(); }
    static std::vector<uint8_t> variant_string(const std::string &v) { ProtoWriter w; w.string_field(5, v); return w.take(); }
    static std::vector<uint8_t> variant_fourcc(const std::string &v) { ProtoWriter w; w.string_field(8, v); return w.take(); }
    static std::vector<uint8_t> variant_entity(const EntityId &v) { ProtoWriter w; w.message_field(10, v.serialize()); return w.take(); }

    static constexpr uint32_t kProgramBnet = 0x424E, kProgramD3 = 0x4433;

    // Joins the shared state once the account is known. Needs social_->mutex().
    void attach_locked() {
        if (attached_) return;
        attached_ = true;
        attached_account_ = account();
        social_->attach(attached_account_, battle_tag(), outbox_);
        // What a friend's client shows: online, the battle tag, the game account.
        const auto self = make_account_id(static_cast<uint64_t>(attached_account_));
        const auto game = make_game_account_id(static_cast<uint64_t>(attached_account_));
        set_presence_locked(entity(self), {field_operation(kProgramBnet, 1, 2, variant_bool(true)),
                                           field_operation(kProgramBnet, 1, 3, variant_entity(game), false, game.low),
                                           field_operation(kProgramBnet, 1, 4, variant_string(battle_tag()))});
        set_presence_locked(entity(game), {field_operation(kProgramBnet, 2, 1, variant_bool(true)),
                                           field_operation(kProgramBnet, 2, 3, variant_fourcc("D3")),
                                           field_operation(kProgramBnet, 2, 5, variant_string(battle_tag())),
                                           field_operation(kProgramBnet, 2, 7, variant_entity(self))});
    }
    void attach() {
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
    }

    // D3 message 3 (GetToonSettings { hero_id = 1 }) names the hero the player
    // picked. Its class, level, sex and name go into the game account's presence
    // (D3 group 3), which party members read for their portraits and levels.
    static constexpr int64_t kSelectHero = 3;
    // SetGameAccountSettings, GetAccountPrefs, SetAccountPrefs and TutorialFlags: menu state,
    // options with the key bindings, and the tutorials already shown.
    static constexpr int64_t kSetAccountSettings = 8, kGetAccountPrefs = 16, kSetAccountPrefs = 17, kTutorialFlags = 18;

    // Each of these requests holds one required field, number 1: the data to give back later.
    void keep_setting(const char* kind, const std::vector<uint8_t>& payload) {
        try {
            ProtoReader in(payload.data(), payload.size());
            WireType type;
            if (in.done() || in.tag(type) != 1 || type != WireType::Bytes) return;
            const auto data = in.bytes();
            if (data.size() > 65536) return;
            heroes_->saves().save_client_setting(account(), kind, std::string(data.begin(), data.end()));
            log(std::string("  -> kept the client's ") + kind);
        } catch (const std::exception& error) {
            log(std::string("  -> could not keep the client's ") + kind + ": " + error.what());
        }
    }

    std::vector<uint8_t> kept_setting(const char* kind) {
        try {
            const auto data = heroes_->saves().client_setting(account(), kind);
            return {data.begin(), data.end()};
        } catch (const std::exception& error) {
            log(std::string("  -> could not read the client's ") + kind + ": " + error.what());
            return {};
        }
    }
    static constexpr uint32_t kHeroFlagsUnknown = 0x40 | 0x80000 | 0x2000000;
    void select_hero(const std::vector<uint8_t> &payload) {
        uint64_t id = 0;
        try { id = number(payload, 1); } catch (const std::exception &) { return; }
        const auto hero = heroes_->saves().hero(static_cast<int64_t>(id));
        if (!hero || hero->account != account()) return;
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
        const auto game = make_game_account_id(static_cast<uint64_t>(account()));
        ProtoWriter hero_id; hero_id.message_field(7, d3_entity_id(0, static_cast<uint64_t>(hero->id)));
        const uint32_t flags = (hero->hardcore ? 1u : 0u) | (hero->female ? 2u : 0u) | kHeroFlagsUnknown;
        set_presence_locked(entity(game), {field_operation(kProgramD3, 2, 2, hero_id.take()),
                                           field_operation(kProgramD3, 3, 1, variant_int(static_cast<int32_t>(hero->class_gbid))),
                                           field_operation(kProgramD3, 3, 2, variant_int(hero->level)),
                                           field_operation(kProgramD3, 3, 4, variant_int(flags)),
                                           field_operation(kProgramD3, 3, 5, variant_string(hero->name)),
                                           field_operation(kProgramD3, 3, 8, variant_int(0))});
        log("  -> hero " + hero->name + " (level " + std::to_string(hero->level) + ") in presence");
    }

    // What a friend who is not signed in shows: the battle tag, offline. Only for
    // a local account's account entity.
    std::vector<std::vector<uint8_t>> offline_presence(const std::vector<uint8_t> &id) {
        if (number(id, 1) != kAccountIdHigh) return {};
        const auto other = entity_account(id);
        if (!other || (account_name && account_name(other).empty())) return {};
        return {field_operation(kProgramBnet, 1, 2, variant_bool(false)),
                field_operation(kProgramBnet, 1, 4, variant_string(battle_tag_of(other)))};
    }

    // Stores presence fields and tells everyone who listens to the entity.
    void set_presence_locked(const std::vector<uint8_t> &id, const std::vector<std::vector<uint8_t>> &ops) {
        if (ops.empty()) return;
        auto &stored = social_->presence(id);
        for (const auto &op : ops) stored[presence_key(op)] = op;
        own_entities_.insert(id);
        ProtoWriter presence;
        presence.message_field(1, id);
        for (const auto &op : ops) presence.message_field(2, op);
        ProtoWriter state;
        state.message_field(101, presence.take());
        const auto state_bytes = state.take();
        for (const auto &listener : social_->presence_listeners(id)) {
            ProtoWriter note;
            note.message_field(2, state_bytes);
            social_->post(listener.account, Push{service_hash::kChannelSubscriber, 6, listener.object, note.take()});
        }
    }

    // Leaves everything shared: channels, presence, invitations. Once.
    void leave_social() {
        if (!attached_) return;
        std::lock_guard<std::mutex> lock(social_->mutex());
        const int64_t me = attached_account_;
        for (const auto number : social_->channels_of(me)) leave_channel_locked(number, me, 0);
        social_->unlisten(me);
        social_->drop_party_invitations(me);
        const auto self = make_account_id(static_cast<uint64_t>(me));
        const auto game = make_game_account_id(static_cast<uint64_t>(me));
        for (const auto &id : own_entities_) {
            std::vector<std::vector<uint8_t>> clears;
            if (id == entity(self)) {
                clears.push_back(field_operation(kProgramBnet, 1, 2, variant_bool(false)));
                clears.push_back(field_operation(kProgramBnet, 1, 6, variant_int(static_cast<int64_t>(std::time(nullptr)) * 1000000)));
            } else if (id == entity(game)) {
                clears.push_back(field_operation(kProgramBnet, 2, 1, variant_bool(false)));
            }
            for (const auto &item : social_->presence(id)) {
                const auto key = presence_key(item.second);
                bool kept = false;
                for (const auto &c : clears) kept = kept || presence_key(c) == key;
                if (!kept && (id != entity(self) && id != entity(game))) {
                    // A field the client set itself: clear it.
                    std::vector<uint8_t> op = item.second;
                    ProtoWriter clear;
                    clear.varint_field(2, 1);
                    const auto tail = clear.take();
                    op.insert(op.end(), tail.begin(), tail.end());
                    clears.push_back(op);
                }
            }
            social_->forget_presence(id);
            set_presence_locked(id, clears);
            if (id != entity(self) && id != entity(game)) social_->forget_presence(id);
        }
        social_->detach(me, outbox_.get());
        attached_ = false;
    }

    // PresenceService.Subscribe (1), Unsubscribe (2) and Update (3). Presence
    // reaches a subscriber as a ChannelSubscriber notification whose channel
    // state carries extension 101.
    std::vector<uint8_t> handle_presence(const Message &msg) {
        const auto method = msg.header.method_id;
        auto out = ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
        if (method == 4) {  // Query: QueryResponse { repeated Field field = 2 }
            const auto id = child(msg.body, 1);
            std::vector<std::string> wanted;
            ProtoReader in(msg.body);
            while (!in.done()) {
                WireType type;
                if (in.tag(type) == 2 && type == WireType::Bytes) {
                    const auto key = in.bytes();
                    wanted.emplace_back(key.begin(), key.end());
                } else in.skip(type);
            }
            auto known = social_->presence(id);
            if (known.empty())
                for (const auto &op : offline_presence(id)) known[presence_key(op)] = op;
            ProtoWriter resp;
            for (const auto &[key, op] : known)
                if (wanted.empty() || std::find(wanted.begin(), wanted.end(), key) != wanted.end())
                    resp.message_field(2, child(op, 1));
            log("PresenceService.Query -> QueryResponse");
            return ws::encode(ws::Binary, build_response(msg.header, resp.take(), 0));
        }
        if (method == 2) {
            social_->unlisten(account(), number(msg.body, 3));
            log("PresenceService.Unsubscribe -> NoData");
            return out;
        }
        if (method == 3) {
            const auto id = child(msg.body, 1);
            std::vector<std::vector<uint8_t>> changed;
            ProtoReader in(msg.body);
            while (!in.done()) {
                WireType type;
                if (in.tag(type) == 2 && type == WireType::Bytes) changed.push_back(in.bytes());
                else in.skip(type);
            }
            set_presence_locked(id, changed);
            log("PresenceService.Update -> NoData + notify");
            return out;
        }
        const auto id = child(msg.body, 2);
        const auto object = number(msg.body, 3);
        social_->listen(account(), object, id);
        std::vector<std::vector<uint8_t>> stored;
        for (const auto &item : social_->presence(id)) stored.push_back(item.second);
        if (stored.empty()) stored = offline_presence(id);
        log("PresenceService.Subscribe -> NoData, " + std::to_string(stored.size()) + " stored field(s)");
        if (stored.empty()) return out;
        ProtoWriter presence;
        presence.message_field(1, id);
        for (const auto &op : stored) presence.message_field(2, op);
        ProtoWriter state;
        state.message_field(101, presence.take());
        ProtoWriter note;
        note.message_field(3, state.take());
        social_->post(account(), Push{service_hash::kChannelSubscriber, 1, object, note.take()});
        return out;
    }

    // ---- Friends (FriendsService, pushes to FriendsNotify) ----

    static constexpr uint32_t kFriendRole = 1;  // battle_tag_friend

    std::vector<uint8_t> friend_entry(int64_t id, int64_t created) {
        ProtoWriter out;
        out.message_field(1, entity(make_account_id(static_cast<uint64_t>(id))));
        out.varint_field(3, kFriendRole);
        out.varint_field(6, static_cast<uint64_t>(created) * 1000000ULL);
        return out.take();
    }
    std::vector<uint8_t> received_invitation(const sanctuary::storage::FriendRequest &request) {
        ProtoWriter extension;
        extension.varint_field(2, kFriendRole);
        ProtoWriter out;
        out.fixed64_field(1, static_cast<uint64_t>(request.id));
        out.message_field(2, identity(request.inviter));
        out.message_field(3, identity(request.invitee));
        out.string_field(4, battle_tag_of(request.inviter));
        out.string_field(5, battle_tag_of(request.invitee));
        out.varint_field(7, static_cast<uint64_t>(request.created) * 1000000ULL);
        out.fixed32_field(9, kProgramD3);
        out.message_field(103, extension.take());
        return out.take();
    }
    std::vector<uint8_t> sent_invitation(const sanctuary::storage::FriendRequest &request) {
        ProtoWriter out;
        out.fixed64_field(1, static_cast<uint64_t>(request.id));
        out.string_field(2, battle_tag_of(request.invitee));
        out.varint_field(3, kFriendRole);
        out.varint_field(5, static_cast<uint64_t>(request.created) * 1000000ULL);
        out.fixed32_field(6, kProgramD3);
        return out.take();
    }
    void post_friends(int64_t to, uint32_t method, const std::vector<uint8_t> &body) {
        social_->post(to, Push{service_hash::kFriendsNotify, method, social_->object(to, service_hash::kFriends), body});
    }
    void friend_added_locked(int64_t to, int64_t other, int64_t created) {
        ProtoWriter note;
        note.message_field(1, friend_entry(other, created));
        note.message_field(5, entity(make_account_id(static_cast<uint64_t>(to))));
        post_friends(to, 1, note.take());
    }
    void request_removed_locked(const sanctuary::storage::FriendRequest &request, uint32_t reason) {
        ProtoWriter received;
        received.message_field(1, received_invitation(request));
        received.varint_field(3, reason);
        received.message_field(5, entity(make_account_id(static_cast<uint64_t>(request.invitee))));
        post_friends(request.invitee, 4, received.take());
        ProtoWriter sent;
        sent.message_field(1, entity(make_account_id(static_cast<uint64_t>(request.inviter))));
        sent.fixed64_field(2, static_cast<uint64_t>(request.id));
        sent.varint_field(3, reason);
        post_friends(request.inviter, 6, sent.take());
    }

    std::vector<uint8_t> handle_friends(const Message &msg) {
        const auto method = msg.header.method_id;
        auto &friends = social_->friends();
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
        const int64_t me = account();
        auto ok = [&] { return ws::encode(ws::Binary, build_response(msg.header, {}, 0)); };
        try {
            if (method == 1) {  // Subscribe
                social_->set_object(me, service_hash::kFriends, number(msg.body, 2));
                ProtoWriter resp;
                resp.varint_field(1, 200);
                resp.varint_field(2, 100);
                resp.varint_field(3, 100);
                for (const auto &[id, name] : {std::pair<uint32_t, const char *>{1, "battle_tag_friend"},
                                              std::pair<uint32_t, const char *>{2, "real_id_friend"}}) {
                    ProtoWriter role;
                    role.varint_field(1, id);
                    role.string_field(2, name);
                    resp.message_field(4, role.take());
                }
                const auto list = friends.of(me);
                for (const auto &f : list) resp.message_field(5, friend_entry(f.account, f.created));
                for (const auto &r : friends.received(me)) resp.message_field(7, received_invitation(r));
                for (const auto &r : friends.sent(me)) resp.message_field(8, sent_invitation(r));
                log("FriendsService.Subscribe -> " + std::to_string(list.size()) + " friend(s)");
                return ws::encode(ws::Binary, build_response(msg.header, resp.take(), 0));
            }
            if (method == 2) {  // SendInvitation: params extension 103 names the battle tag.
                const auto params = child(child(msg.body, 3), 103);
                const auto tag = text(params, 2);
                auto target = account_of_tag(tag);
                if (!target) {
                    const auto low = entity_account(child(msg.body, 2));
                    if (low && account_name && !account_name(low).empty()) target = low;
                }
                if (!target || *target == me) {
                    log("FriendsService.SendInvitation -> no such local player");
                    return ws::encode(ws::Binary, build_response(msg.header, {}, kErrorNotFound));
                }
                const auto request = friends.request(me, *target);
                if (!request) {
                    log("FriendsService.SendInvitation -> already friends");
                    return ws::encode(ws::Binary, build_response(msg.header, {}, kErrorAlreadyExists));
                }
                log("FriendsService.SendInvitation -> request " + std::to_string(request->id));
                ProtoWriter sent;
                sent.message_field(1, entity(make_account_id(static_cast<uint64_t>(me))));
                sent.message_field(2, sent_invitation(*request));
                post_friends(me, 5, sent.take());
                ProtoWriter received;
                received.message_field(1, received_invitation(*request));
                received.message_field(5, entity(make_account_id(static_cast<uint64_t>(*target))));
                post_friends(*target, 3, received.take());
                return ok();
            }
            if (method == 3 || method == 5 || method == 6 || method == 4) {
                // Accept, Decline, Ignore (invitation_id 3) or Revoke (invitation_id 2).
                const uint64_t id = number(msg.body, method == 4 ? 2 : 3);
                const auto found = friends.find(static_cast<int64_t>(id));
                const bool mine = found && (method == 4 ? found->inviter == me : found->invitee == me);
                if (!mine) return ws::encode(ws::Binary, build_response(msg.header, {}, kErrorNotFound));
                const auto answered = friends.answer(found->id, method == 3);
                if (!answered) return ws::encode(ws::Binary, build_response(msg.header, {}, kErrorNotFound));
                const uint32_t reason = method == 3 ? 0 : method == 5 ? 1 : method == 4 ? 2 : 3;
                request_removed_locked(*answered, reason);
                if (method == 3) {
                    const auto when = static_cast<int64_t>(std::time(nullptr));
                    friend_added_locked(answered->inviter, answered->invitee, when);
                    friend_added_locked(answered->invitee, answered->inviter, when);
                }
                log("FriendsService method " + std::to_string(method) + " -> request " + std::to_string(id));
                return ok();
            }
            if (method == 8) {  // RemoveFriend
                const auto other = entity_account(child(msg.body, 2));
                if (friends.remove(me, other)) {
                    for (const auto &[to, gone] : {std::pair{me, other}, std::pair{other, me}}) {
                        ProtoWriter note;
                        note.message_field(1, friend_entry(gone, 0));
                        note.message_field(5, entity(make_account_id(static_cast<uint64_t>(to))));
                        post_friends(to, 2, note.take());
                    }
                }
                log("FriendsService.RemoveFriend -> NoData");
                return ok();
            }
            if (method == 13) {  // GetFriendList
                ProtoWriter resp;
                for (const auto &f : friends.of(me)) resp.message_field(1, friend_entry(f.account, f.created));
                return ws::encode(ws::Binary, build_response(msg.header, resp.take(), 0));
            }
            if (method == 9) return ws::encode(ws::Binary, build_response(msg.header, {}, 0));  // ViewFriends: none.
        } catch (const std::exception &error) {
            log(std::string("FriendsService failed: ") + error.what());
            return ws::encode(ws::Binary, build_response(msg.header, {}, kErrorInternal));
        }
        log("FriendsService method " + std::to_string(method) + " -> NoData");
        return ok();
    }

    // UserManagerService: no blocked or recent players are kept yet.
    std::vector<uint8_t> handle_user_manager(const Message &msg) {
        log("UserManagerService method " + std::to_string(msg.header.method_id) + " -> empty");
        return ws::encode(ws::Binary, build_response(msg.header, {}, 0));
    }

    // NotificationService.SendNotification: a whisper and other notes from one
    // player to another. The sender is stated by the server.
    std::vector<uint8_t> handle_send_notification(const Message &msg) {
        auto out = ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
        const auto target = entity_account(child(msg.body, 2));
        const auto type = text(msg.body, 3);
        if (!social_->online(target)) {
            log("NotificationService.SendNotification (" + type + ") -> the player is not online");
            return ws::encode(ws::Binary, build_response(msg.header, {}, kErrorNotFound));
        }
        std::vector<uint8_t> body = msg.body;
        ProtoWriter sender;
        sender.message_field(1, entity(make_game_account_id(static_cast<uint64_t>(account()))));
        sender.message_field(5, entity(make_account_id(static_cast<uint64_t>(account()))));
        sender.string_field(7, battle_tag());
        const auto tail = sender.take();
        body.insert(body.end(), tail.begin(), tail.end());
        social_->post(target, Push{service_hash::kNotificationListener, 1, 0, body});
        log("NotificationService.SendNotification (" + type + ") -> delivered");
        return out;
    }

    // ---- Channels: parties and the general chat ----

    // Channel ids pack kind 6, a 24-bit type and the host epoch into the high half,
    // and the host label and channel number into the low half. The client unpacks
    // them and rejects the channel (error 1) when a part is missing.
    static constexpr uint32_t kChannelType = 1, kChannelEpoch = 1, kChannelLabel = 1;
    static EntityId channel_id(int64_t number) {
        return EntityId{(6ULL << 56) | (uint64_t(kChannelType) << 32) | kChannelEpoch,
                        (uint64_t(kChannelLabel) << 32) | (static_cast<uint64_t>(number) & 0xffffffffULL)};
    }
    static std::vector<uint8_t> channel_id_parts(int64_t number) {
        ProtoWriter host;
        host.varint_field(1, kChannelLabel);
        host.varint_field(2, kChannelEpoch);
        ProtoWriter id;
        id.varint_field(1, kChannelType);
        id.message_field(2, host.take());
        id.fixed32_field(3, static_cast<uint32_t>(number));
        return id.take();
    }
    // In a Member (identity 1, state 2 holding attributes 1), whether
    // D3.PartyMember.GameId names a game; nothing when the attribute is absent.
    static std::optional<bool> member_game_id(const std::vector<uint8_t> &member) try {
        const auto state = child(member, 2);
        ProtoReader in(state);
        while (!in.done()) {
            WireType type;
            if (in.tag(type) != 1 || type != WireType::Bytes) { in.skip(type); continue; }
            auto s = in.str();
            std::vector<uint8_t> attr(s.begin(), s.end());
            if (text(attr, 1) != "D3.PartyMember.GameId") continue;
            const auto game = child(child(attr, 2), 7);
            return !game.empty();
        }
        return std::nullopt;
    } catch (const std::exception &) {
        return std::nullopt;
    }
    static int64_t channel_number(const std::vector<uint8_t> &id) {
        return static_cast<int64_t>(number(id, 2) & 0xffffffffULL);
    }

    std::vector<uint8_t> chat_state() const {
        ProtoWriter chat;
        chat.string_field(1, "D3_GeneralChat");
        chat.fixed32_field(3, chat_locale_);
        chat.varint_field(4, 1);
        // Without max_members the client reads the channel as full and keeps looking.
        ProtoWriter state;
        state.varint_field(1, 1000);
        state.string_field(8, "D3_GeneralChat");
        if (!chat_type_.empty()) state.string_field(10, chat_type_);
        state.fixed32_field(11, kProgramD3);
        state.message_field(100, chat.take());
        return state.take();
    }

    // Adds a member and tells the others; the new member gets OnJoin with everyone.
    void join_channel_locked(int64_t number, uint64_t listener, uint32_t role, uint64_t server_object) {
        auto &channel = social_->channel(number);
        const int64_t me = account();
        for (auto it = channel.members.begin(); it != channel.members.end();)
            it = it->account == me ? channel.members.erase(it) : it + 1;
        const auto self = member(me, role);
        for (const auto &other : channel.members) {
            ProtoWriter added;
            added.message_field(1, self);
            added.message_field(2, channel_id_parts(number));
            social_->post(other.account, Push{service_hash::kChannelSubscriber, 2, other.object, added.take()});
        }
        channel.members.push_back(Social::Member{me, listener, role});
        channels_[server_object] = number;
        ProtoWriter join;
        join.message_field(1, self);
        for (const auto &m : channel.members) join.message_field(2, member(m.account, m.role));
        join.message_field(3, channel.state);
        join.message_field(4, channel_id_parts(number));
        social_->post(me, Push{service_hash::kChannelSubscriber, 1, listener, join.take()});
    }

    // Takes `who` out of a channel: OnLeave to them, OnMemberRemoved to the rest.
    // A party with nobody left is gone.
    void leave_channel_locked(int64_t number, int64_t who, uint32_t reason) {
        auto *channel = social_->find_channel(number);
        if (!channel) return;
        std::optional<Social::Member> gone;
        for (auto it = channel->members.begin(); it != channel->members.end();) {
            if (it->account == who) {
                gone = *it;
                it = channel->members.erase(it);
            } else ++it;
        }
        if (!gone) return;
        const auto member_id = entity(make_game_account_id(static_cast<uint64_t>(who)));
        ProtoWriter left;
        left.message_field(2, member_id);
        left.varint_field(3, reason);
        left.message_field(4, channel_id_parts(number));
        const auto body = left.take();
        social_->post(who, Push{service_hash::kChannelSubscriber, 3, gone->object, body});
        for (const auto &other : channel->members)
            social_->post(other.account, Push{service_hash::kChannelSubscriber, 4, other.object, body});
        if (channel->members.empty() && number != Social::kGeneralChat) social_->erase_channel(number);
        for (auto it = channels_.begin(); it != channels_.end();)
            it = who == account() && it->second == number ? channels_.erase(it) : std::next(it);
    }

    // ChannelOwner.CreateChannel: object_id is required in the response, so an
    // empty reply fails to parse on the client (error 3008). Then report the join.
    std::vector<uint8_t> handle_create_channel(const Message &msg) {
        std::vector<uint8_t> state = child(msg.body, 3);
        const uint64_t listener = number(msg.body, 5);
        channel_listener_ = listener;
        log("ChannelOwner.CreateChannel -> CreateChannelResponse + OnJoin");
        // The request leaves the channel type to the server. The client only treats
        // a channel whose type is stated as "default" as a party.
        ProtoWriter defaults;
        defaults.string_field(10, "default");
        defaults.fixed32_field(11, kProgramD3);
        auto filled = defaults.take();
        state.insert(state.begin(), filled.begin(), filled.end());
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
        const int64_t party = account();
        // A player has one party: leave any other first.
        for (const auto number : social_->channels_of(party))
            if (number != Social::kGeneralChat) leave_channel_locked(number, party, 0);
        social_->erase_channel(party);
        social_->channel(party).state = state;
        ProtoWriter resp;
        resp.varint_field(1, kPartyChannelObject);
        resp.message_field(2, entity(channel_id(party)));
        auto out = ws::encode(ws::Binary, build_response(msg.header, resp.take(), 0));
        join_channel_locked(party, listener, 2 /* party leader */, kPartyChannelObject);
        return out;
    }

    // ChannelOwner.ListChannels: the general chat, the only public channel.
    std::vector<uint8_t> handle_list_channels(const Message &msg) {
        const auto options = child(msg.body, 2);
        if (const auto locale = number(options, 5)) chat_locale_ = static_cast<uint32_t>(locale);
        const auto type = text(options, 8);
        if (!type.empty()) chat_type_ = type;
        const auto name = text(options, 3);
        ProtoWriter resp;
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
        auto &chat = social_->channel(Social::kGeneralChat);
        if (chat.state.empty()) chat.state = chat_state();
        if (name.empty() || name == "D3_GeneralChat") {
            ProtoWriter description;
            description.message_field(1, entity(channel_id(Social::kGeneralChat)));
            description.varint_field(2, chat.members.size());
            description.message_field(3, chat.state);
            resp.message_field(1, description.take());
        }
        log("ChannelOwner.ListChannels (" + name + ") -> " + (name.empty() || name == "D3_GeneralChat" ? "1" : "0") +
            " channel");
        return ws::encode(ws::Binary, build_response(msg.header, resp.take(), 0));
    }

    // ChannelOwner.JoinChannel: the general chat, or a party by its id.
    std::vector<uint8_t> handle_join_channel(const Message &msg) {
        const auto number = channel_number(child(msg.body, 3));
        const uint64_t listener = msg.header.method_id == 3 ? this->number(msg.body, 4) : 0;
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
        if (number != Social::kGeneralChat && !social_->find_channel(number)) {
            log("ChannelOwner.JoinChannel -> no such channel");
            return ws::encode(ws::Binary, build_response(msg.header, {}, kErrorNotFound));
        }
        auto &channel = social_->channel(number);
        if (number == Social::kGeneralChat && channel.state.empty()) channel.state = chat_state();
        const uint64_t object = number == Social::kGeneralChat ? kChatChannelObject : next_object_++;
        ProtoWriter resp;
        resp.varint_field(1, object);
        resp.message_field(5, entity(make_game_account_id(static_cast<uint64_t>(account()))));
        auto out = ws::encode(ws::Binary, build_response(msg.header, resp.take(), 0));
        join_channel_locked(number, listener, number == Social::kGeneralChat ? 0 : 1, object);
        log("ChannelOwner.JoinChannel -> joined channel " + std::to_string(number));
        return out;
    }

    // Channel calls, on the channel the call's object names (the party when unknown).
    std::vector<uint8_t> handle_channel_call(const Message &msg) {
        const auto method = msg.header.method_id;
        log("Channel method " + std::to_string(method) + " -> NoData");
        auto out = ws::encode(ws::Binary, build_response(msg.header, {}, 0));
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
        const int64_t me = account();
        auto found = channels_.find(msg.header.object_id.value_or(kPartyChannelObject));
        const int64_t number = found != channels_.end() ? found->second : me;
        auto *channel = social_->find_channel(number);
        if (!channel) return out;
        const auto agent = entity(make_game_account_id(static_cast<uint64_t>(me)));
        if (method == 2) {  // RemoveMember
            const auto who = entity_account(child(msg.body, 2));
            leave_channel_locked(number, who ? who : me, static_cast<uint32_t>(this->number(msg.body, 3)));
            return out;
        }
        if (method == 6) {  // Dissolve
            std::vector<int64_t> everyone;
            for (const auto &m : channel->members) everyone.push_back(m.account);
            for (const auto who : everyone) leave_channel_locked(number, who, 2);
            return out;
        }
        ProtoWriter note;
        note.message_field(1, agent);
        if (method == 3) {  // SendMessage
            note.message_field(2, child(msg.body, 2));
            note.string_field(4, battle_tag());
            note.message_field(5, channel_id_parts(number));
            const auto body = note.take();
            for (const auto &m : channel->members)
                social_->post(m.account, Push{service_hash::kChannelSubscriber, 5, m.object, body});
            return out;
        }
        if (method != 4 && method != 5) return out;
        // Both requests carry state_change in field 2, as do the notifications.
        const auto change = child(msg.body, 2);
        if (method == 4) {
            // Later fields win, so the stored state stays the sum of the changes.
            channel->state.insert(channel->state.end(), change.begin(), change.end());
        }
        if (method == 5) {
            // A member's client sets D3.PartyMember.GameId on entering a game and clears it on leaving.
            if (const auto game = member_game_id(change)) {
                social_->set_in_game(me, *game);
                if (!*game && channel->game_starter == me) {
                    channel->game_params.clear();
                    channel->game_starter = 0;
                }
            }
        }
        note.message_field(2, change);
        note.message_field(method == 4 ? 3 : 4, channel_id_parts(number));
        const auto body = note.take();
        for (const auto &m : channel->members)
            social_->post(m.account, Push{service_hash::kChannelSubscriber, method == 4 ? 6u : 7u, m.object, body});
        return out;
    }

    // ---- Party invitations (ChannelInvitationService, pushes to ChannelInvitationNotify) ----

    std::vector<uint8_t> party_invitation(const Social::PartyInvitation &invitation) {
        ProtoWriter description;
        description.message_field(1, entity(channel_id(invitation.party)));
        if (auto *channel = social_->find_channel(invitation.party)) {
            description.varint_field(2, channel->members.size());
            description.message_field(3, channel->state);
        }
        ProtoWriter extension;
        extension.message_field(1, description.take());
        extension.varint_field(2, invitation.reserved ? 1 : 0);
        extension.varint_field(3, invitation.rejoin ? 1 : 0);
        extension.varint_field(4, invitation.service_type);
        ProtoWriter out;
        out.fixed64_field(1, invitation.id);
        out.message_field(2, identity(invitation.inviter));
        out.message_field(3, identity(invitation.invitee));
        out.string_field(4, battle_tag_of(invitation.inviter));
        out.string_field(5, battle_tag_of(invitation.invitee));
        out.varint_field(7, static_cast<uint64_t>(invitation.created) * 1000000ULL);
        out.message_field(105, extension.take());
        return out.take();
    }
    void post_invitation(int64_t to, uint32_t method, const std::vector<uint8_t> &body) {
        social_->post(to, Push{service_hash::kChannelInvitationNotify, method,
                               social_->object(to, service_hash::kChannelInvitation), body});
    }

    std::vector<uint8_t> handle_channel_invitation(const Message &msg) {
        const auto method = msg.header.method_id;
        auto ok = [&] { return ws::encode(ws::Binary, build_response(msg.header, {}, 0)); };
        std::lock_guard<std::mutex> lock(social_->mutex());
        attach_locked();
        const int64_t me = account();
        if (method == 1) {  // Subscribe
            social_->set_object(me, service_hash::kChannelInvitation, number(msg.body, 2));
            log("ChannelInvitationService.Subscribe -> NoData");
            auto out = ok();
            for (const auto &invitation : social_->party_invitations_for(me)) {
                ProtoWriter note;
                note.message_field(1, party_invitation(invitation));
                post_invitation(me, 1, note.take());
            }
            return out;
        }
        if (method == 3) {  // SendInvitation
            const auto target = entity_account(child(msg.body, 2));
            const auto params = child(child(msg.body, 3), 105);
            Social::PartyInvitation invitation;
            invitation.inviter = me;
            invitation.invitee = target;
            invitation.party = channel_number(child(params, 1));
            invitation.reserved = number(params, 2) != 0;
            invitation.rejoin = number(params, 3) != 0;
            invitation.service_type = static_cast<uint32_t>(number(params, 4));
            invitation.created = static_cast<int64_t>(std::time(nullptr));
            if (!invitation.party) invitation.party = me;
            if (!social_->online(target) || target == me || !social_->find_channel(invitation.party)) {
                log("ChannelInvitationService.SendInvitation -> the player is not online");
                return ws::encode(ws::Binary, build_response(msg.header, {}, kErrorNotFound));
            }
            invitation.id = social_->add_party_invitation(invitation);
            ProtoWriter note;
            note.message_field(1, party_invitation(invitation));
            post_invitation(target, 1, note.take());
            log("ChannelInvitationService.SendInvitation -> invitation " + std::to_string(invitation.id));
            return ok();
        }
        if (method == 4 || method == 5 || method == 6) {  // Accept, Decline, Revoke
            const uint64_t id = number(msg.body, 3);
            auto invitation = social_->take_party_invitation(id);
            if (!invitation || (method == 6 ? invitation->inviter : invitation->invitee) != me) {
                if (invitation) social_->add_party_invitation(*invitation);
                return ws::encode(ws::Binary, build_response(msg.header, {}, kErrorNotFound));
            }
            ProtoWriter removed;
            removed.message_field(1, party_invitation(*invitation));
            removed.varint_field(2, method == 4 ? 0 : method == 5 ? 1 : 2);
            post_invitation(invitation->invitee, 2, removed.take());
            if (method != 4) return ok();
            if (!social_->find_channel(invitation->party)) {
                log("ChannelInvitationService.AcceptInvitation -> the party is gone");
                return ws::encode(ws::Binary, build_response(msg.header, {}, kErrorNotFound));
            }
            // Leave one's own party, then join the other.
            for (const auto number : social_->channels_of(me))
                if (number != Social::kGeneralChat && number != invitation->party) leave_channel_locked(number, me, 0);
            const uint64_t object = next_object_++;
            ProtoWriter resp;
            resp.varint_field(1, object);
            auto out = ws::encode(ws::Binary, build_response(msg.header, resp.take(), 0));
            join_channel_locked(invitation->party, number(msg.body, 4), 1, object);
            log("ChannelInvitationService.AcceptInvitation -> joined party " + std::to_string(invitation->party));
            // Joining a party whose leader is playing takes the new member into that game.
            if (auto *party = social_->find_channel(invitation->party);
                party && party->game_starter && social_->in_game(party->game_starter) && !social_->in_game(me))
                send_into_game_locked(me, party->game_params);
            return out;
        }
        log("ChannelInvitationService method " + std::to_string(method) + " -> NoData");
        return ok();
    }

    // Frames for what other players (or this one) sent this client.
    std::vector<uint8_t> deliver(const std::vector<Push> &pushes) {
        std::vector<uint8_t> out;
        for (const auto &push : pushes) {
            Header h;
            h.service_id = 0;
            h.method_id = push.method;
            h.token = server_token_;
            if (push.object) h.object_id = push.object;
            h.service_hash = push.service_hash;
            server_token_ += 2;
            auto frame = ws::encode(ws::Binary, build_message(h, push.body));
            out.insert(out.end(), frame.begin(), frame.end());
        }
        return out;
    }

    static constexpr int64_t kChallengeGameType = 6;  // GT_CHALLENGE_RIFTS
    static constexpr uint32_t kErrorInternal = 1, kErrorNotFound = 5003, kErrorAlreadyExists = 5004;
    static constexpr uint64_t kPartyChannelObject = 1, kChatChannelObject = 2;
    uint64_t next_object_ = 100;
    uint64_t channel_listener_ = 0;
    std::map<uint64_t, int64_t> channels_;  // Server channel object -> channel number.
    std::set<std::vector<uint8_t>> own_entities_;
    uint32_t chat_locale_ = 0x656E5553;  // 'enUS'
    std::string chat_type_;  // As the client asked for it; none means "default".
    Social local_social_;
    Social* social_;
    std::shared_ptr<Outbox> outbox_ = std::make_shared<Outbox>();
    bool attached_ = false;
    int64_t attached_account_ = 0;
    HeroStore local_heroes_;
    HeroStore* heroes_;
    int64_t account_ = 0;  // The account this connection plays, once known.
    int64_t account() {
        if (!account_) account_ = heroes_->local_account();
        return account_;
    }
    std::string battle_tag() {
        return make_battle_tag(account_name ? account_name(account()) : std::string(), account());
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
