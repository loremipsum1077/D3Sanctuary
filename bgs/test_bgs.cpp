// Unit tests for the bgs transport. All synthetic bytes - no game, no network.
// Includes the real Header bytes captured from the PC client's first message so
// a regression would show up immediately.
#include "bgs.hpp"
#include "connection.hpp"
#include "proto.hpp"
#include "websocket.hpp"
#include "web.hpp"
#include "../src/storage/accounts.hpp"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);          \
            failures++;                                                          \
        }                                                                        \
    } while (0)

static std::vector<uint8_t> hex(const std::string &h) {
    std::vector<uint8_t> b;
    for (size_t i = 0; i + 1 < h.size(); i += 2)
        b.push_back(static_cast<uint8_t>(std::stoi(h.substr(i, 2), nullptr, 16)));
    return b;
}

// A masked client->server WebSocket frame around `payload`.
static std::vector<uint8_t> client_frame(uint8_t opcode, const std::vector<uint8_t> &payload) {
    std::vector<uint8_t> f;
    f.push_back(0x80 | opcode);
    uint8_t mask[4] = {0x12, 0x34, 0x56, 0x78};
    if (payload.size() < 126) {
        f.push_back(0x80 | static_cast<uint8_t>(payload.size()));
    } else {
        f.push_back(0x80 | 126);
        f.push_back((payload.size() >> 8) & 0xff);
        f.push_back(payload.size() & 0xff);
    }
    for (int i = 0; i < 4; i++) f.push_back(mask[i]);
    for (size_t i = 0; i < payload.size(); i++) f.push_back(payload[i] ^ mask[i & 3]);
    return f;
}

int main() {
    using namespace bgs;

    // --- the full game's content licenses, so nothing shows as the Starter Edition ---
    {
        const auto list = full_game_content_licenses();
        ProtoReader in(list.data(), list.size());
        std::vector<uint64_t> ids;
        while (!in.done()) {
            WireType type;
            CHECK(in.tag(type) == 1 && type == WireType::Bytes);
            const auto entry = in.bytes();
            ProtoReader license(entry.data(), entry.size());
            uint64_t id = 99, quantity = 0;
            while (!license.done()) {
                WireType t;
                const auto field = license.tag(t);
                if (field == 1) id = license.varint();
                else if (field == 3) quantity = license.varint();
                else license.skip(t);
            }
            CHECK(quantity == 1);
            ids.push_back(id);
        }
        CHECK((ids == std::vector<uint64_t>{0, 1, 2, 3, 4, 7, 8, 9, 12, 13, 20, 21}));
    }

    // --- the game the client asks for: Adventure Mode on Torment I ---
    {
        ProtoWriter hero;
        hero.varint_field(1, 0);
        hero.varint_field(2, 7);
        ProtoWriter coop;
        coop.varint_field(1, 6000);   // act 3000, zigzag
        coop.fixed32_field(2, 0xffffffffu);
        coop.varint_field(3, 0xffffffffffffffffull);
        coop.message_field(4, hero.take());
        coop.varint_field(7, 4);
        coop.string_field(8, "Default");
        ProtoWriter params;
        params.varint_field(1, 2);    // game type 1, zigzag
        params.varint_field(2, 1u << 18);
        params.message_field(3, coop.take());
        const auto request = parse_game_request(params.take());
        CHECK(request && request->act == 3000 && request->sno_quest == -1 && request->quest_step == -1);
        CHECK(request && request->handicap == 4 && request->resume_hero == 7 && request->game_type == 1);
        CHECK(request && request->creation_flags == (1u << 18) && request->game_tag == "Default");
        CHECK(!parse_game_request({}));
        CHECK(!parse_game_request({0x0a, 0x05}));  // Cut short.
        CHECK(game_request_text(*request).find("act=3000\nquest=-1\nstep=-1\nhandicap=4\n") == 0);
    }

    // --- leaderboards answer from the stored scores ---
    {
        HeroStore store;
        store.saves().post_score({1, 6, 3, 1, 700, 5, ""});
        ProtoWriter ask;
        ask.varint_field(1, 6);
        ask.varint_field(2, 3);
        ask.varint_field(3, 0);
        ask.varint_field(4, 1004);
        ask.varint_field(6, 0);
        ask.varint_field(7, 1);
        const auto reply = leaderboard::list(store.saves(), ask.take(), 1);
        ProtoReader in(reply.data(), reply.size());
        uint64_t limit = 0, total = 0, own = 0;
        int entries = 0;
        while (!in.done()) {
            WireType type;
            const auto field = in.tag(type);
            if (field == 3) { in.bytes(); ++entries; }
            else if (field == 2) limit = in.varint();
            else if (field == 4) total = in.varint();
            else if (field == 5) own = in.varint();
            else in.skip(type);
        }
        CHECK(limit == 1000 && total == 1 && own == 1 && entries == 1);
        ProtoWriter fetch;
        fetch.varint_field(1, 1);
        fetch.varint_field(2, 1);
        fetch.varint_field(3, 1);
        fetch.varint_field(4, 6);
        fetch.varint_field(5, 3);
        CHECK(!leaderboard::fetch_scores(store.saves(), fetch.take()).empty());
    }

    // --- protobuf roundtrip ---
    {
        ProtoWriter w;
        w.varint_field(1, 300);
        w.fixed32_field(11, 0x65446991);
        w.string_field(5, "BGS C++ SDK");
        auto buf = w.take();
        ProtoReader r(buf);
        bool saw1 = false, saw11 = false, saw5 = false;
        while (!r.done()) {
            WireType wt;
            uint32_t f = r.tag(wt);
            if (f == 1) { CHECK(r.varint() == 300); saw1 = true; }
            else if (f == 11) { CHECK(r.fixed32() == 0x65446991); saw11 = true; }
            else if (f == 5) { CHECK(r.str() == "BGS C++ SDK"); saw5 = true; }
            else r.skip(wt);
        }
        CHECK(saw1 && saw11 && saw5);
    }

    // --- WebSocket accept key (RFC 6455 example) ---
    CHECK(ws::accept_key("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    // --- real captured Header from the PC client's first message ---
    // 2-byte length (0x000b) + 11 header bytes. Confirms it is
    // ConnectionService (hash 0x65446991), method 1 (Connect), as a request.
    {
        auto cap = hex("000b" "0800100118005d91694465");
        Message m = parse_message(cap);
        CHECK(m.header.service_id == 0);
        CHECK(m.header.method_id == 1);
        CHECK(m.header.service_hash.has_value());
        CHECK(m.header.service_hash.value() == service_hash::kConnection);
    }

    // --- build/parse a response roundtrip ---
    {
        Header req;
        req.token = 42;
        req.service_hash = service_hash::kConnection;
        req.method_id = 1;
        ConnectResponse resp;
        resp.server_id.label = 1;
        resp.server_id.epoch = 1000;
        resp.client_id.label = 7;
        resp.client_id.epoch = 1000;
        resp.server_time = 1234;
        auto frame = build_response(req, resp.serialize(), 0);
        Message m = parse_message(frame);
        CHECK(m.header.service_id == kResponseServiceId);
        CHECK(m.header.token == 42);
        CHECK(m.header.status.has_value() && m.header.status.value() == 0);
        // body should hold the ConnectResponse; spot-check server_time (field 6,
        // varint) and that server_id (field 1) is a sub-message with varint fields.
        ProtoReader r(m.body);
        uint64_t server_time = 0;
        bool saw_server_id = false, saw_bindless = false;
        while (!r.done()) {
            WireType wt; uint32_t f = r.tag(wt);
            if (f == 6 && wt == WireType::Varint) server_time = r.varint();
            else if (f == 7 && wt == WireType::Varint) { saw_bindless = r.varint() == 1; }
            else if (f == 1 && wt == WireType::Bytes) {
                auto sub = r.bytes();
                ProtoReader sr(sub);
                WireType swt; uint32_t sf = sr.tag(swt);
                CHECK(sf == 1 && swt == WireType::Varint); // label is a varint
                CHECK(sr.varint() == 1);
                saw_server_id = true;
            } else r.skip(wt);
        }
        CHECK(server_time == 1234);
        CHECK(saw_server_id);
        CHECK(saw_bindless);
    }

    // --- end to end: a Session handles the upgrade and answers Connect ---
    {
        Session s;
        std::vector<std::string> seen;
        s.log = [&](const std::string &m) { seen.push_back(m); };

        std::string upgrade =
            "GET / HTTP/1.1\r\nHost: us.actual.battle.net\r\n"
            "Upgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
            "Sec-WebSocket-Version: 13\r\n"
            "Sec-WebSocket-Protocol: v1.rpc.battle.net\r\n\r\n";
        auto out = s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());
        std::string resp(out.begin(), out.end());
        CHECK(resp.find("101 Switching Protocols") != std::string::npos);
        CHECK(resp.find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos);
        CHECK(resp.find("v1.rpc.battle.net") != std::string::npos);
        CHECK(!s.closed());

        // Now a Connect request inside a masked binary frame.
        Header h;
        h.service_id = 0;
        h.method_id = 1;
        h.token = 5;
        h.service_hash = service_hash::kConnection;
        std::vector<uint8_t> body = hex("1801"); // small synthetic ConnectRequest
        auto msg = build_message(h, body);
        auto frame = client_frame(ws::Binary, msg);
        auto reply = s.feed(frame.data(), frame.size());
        CHECK(!reply.empty());
        ws::Frame rf; size_t used = 0;
        CHECK(ws::decode(reply, rf, used));
        CHECK(rf.opcode == ws::Binary);
        Message rm = parse_message(rf.payload);
        CHECK(rm.header.service_id == kResponseServiceId);
        CHECK(rm.header.token == 5);
        bool logged_connect = false;
        for (auto &l : seen)
            if (l.find("ConnectionService.Connect") != std::string::npos) logged_connect = true;
        CHECK(logged_connect);
    }

    // --- the exact bytes a real client sent: Connect header + ConnectRequest ---
    // Captured on a loopback test from the retail client. Header: service_id=0,
    // method_id=1, token=0, service_hash=0x65446991. Body is the client's
    // ConnectRequest (client info + use_bindless_rpc=true). No game data: just the
    // opening handshake of the public RPC. We must answer it, not drop it.
    {
        Session s;
        bool logged_connect = false;
        s.log = [&](const std::string &m) {
            if (m.find("ConnectionService.Connect") != std::string::npos) logged_connect = true;
        };
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
            "Sec-WebSocket-Protocol: v1.rpc.battle.net\r\n\r\n";
        s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());

        // [2-byte header length][header][body], exactly as captured.
        auto real = hex("000b" "0800100118005d91694465"
                        "180120002a370a0b42475320432b2b2053444b120d0806100518012205"
                        "362e352e311a190803100e18022211332e31342e322d3835613237636465"
                        "6330");
        // sanity: our parser reads the captured header the way the client meant it
        Message cm = parse_message(real);
        CHECK(cm.header.service_id == 0);
        CHECK(cm.header.method_id == 1);
        CHECK(cm.header.service_hash.has_value() &&
              cm.header.service_hash.value() == service_hash::kConnection);

        auto frame = client_frame(ws::Binary, real);
        auto reply = s.feed(frame.data(), frame.size());
        CHECK(!reply.empty());
        ws::Frame rf; size_t used = 0;
        CHECK(ws::decode(reply, rf, used));
        CHECK(rf.opcode == ws::Binary);
        Message rm = parse_message(rf.payload);
        CHECK(rm.header.service_id == kResponseServiceId);
        CHECK(rm.header.token == 0); // echoes the captured token
        CHECK(logged_connect);
        CHECK(!s.closed());
    }

    // --- the real captured Logon: ack + OnExternalChallenge(web-auth URL) ---
    // Body bytes are the exact AuthenticationService.Logon request a real client
    // sent (program "D3", platform "Wn64", locale "enUS", version, metrics blob).
    // The 2.8 client needs the web-auth round trip, so Logon answers NoData and
    // pushes the external challenge; the logon is completed on VerifyWebCredentials.
    {
        Session s;
        std::vector<std::string> seen;
        s.log = [&](const std::string &m) { seen.push_back(m); };
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());

        Header h;
        h.service_id = 0;
        h.method_id = 1;
        h.token = 1;
        h.service_hash = service_hash::kAuthServer;
        auto body = hex(
            "0a0244331204576e36341a04656e55532a1442475320432b2b2053444b202d2076"
            "302e302e3030202d7ae0037b202252474b5922203a20323636303833333130352c"
            "20224350474522203a20323239303232363437322c2022554c4e4722203a203231"
            "36393637383833302c2022534c4e4722203a20323136393637383833302c202243"
            "4e4d4522203a203138393136383837392c2022554e4d4522203a20343239303739"
            "343733382c20225554434f22203a20313330363036353034362c20224341524322"
            "203a20313030373436353339362c20224352455622203a203336363934373432"
            "332c2022434c564c22203a20323334373933313232352c2022504d454d22203a20"
            "313339393937323130342c202250535a4522203a20343136393135333537302c20"
            "224f56455222203a20343230323534313630332c20224356524122203a20323037"
            "383033333938352c20224346544322203a20313930343939313533312c20224346"
            "544422203a20333135333632303237392c20224345464322203a20333334313435"
            "343831352c20224345464422203a20313235393332333434302c22434252442220"
            "3a20333337303235313436362c20224356454e22203a20313236323432393833302"
            "c2022414e4d4522203a20323736343833323038302c20224144534322203a203134"
            "39363531373537352c20224d414322203a203930323233363135207d8a0100");
        // Drive the frame with the captured header + body; the handler does not
        // parse the body, it just answers.
        auto msg = build_message(h, body);
        auto frame = client_frame(ws::Binary, msg);
        auto reply = s.feed(frame.data(), frame.size());
        CHECK(!reply.empty());

        // First frame: the NoData response to the Logon RPC.
        ws::Frame f1; size_t u1 = 0;
        CHECK(ws::decode(reply, f1, u1));
        CHECK(f1.opcode == ws::Binary);
        Message ack = parse_message(f1.payload);
        CHECK(ack.header.service_id == kResponseServiceId);
        CHECK(ack.header.token == 1);

        // Second frame: a server-initiated OnExternalChallenge call to the client,
        // on ChallengeNotify (method 3), carrying the login URL in field 3 (the
        // field the 2.8 client reads).
        std::vector<uint8_t> rest(reply.begin() + u1, reply.end());
        ws::Frame f2; size_t u2 = 0;
        CHECK(ws::decode(rest, f2, u2));
        CHECK(f2.opcode == ws::Binary);
        Message call = parse_message(f2.payload);
        CHECK(call.header.service_id == 0); // a request, not a response
        CHECK(call.header.method_id == 3);  // OnExternalChallenge
        CHECK(call.header.service_hash.has_value() &&
              call.header.service_hash.value() == service_hash::kChallengeNotify);
        // ChallengeExternalRequest.challenge_url (field 3) must carry the login URL.
        ProtoReader cr(call.body);
        std::string challenge_url;
        while (!cr.done()) {
            WireType wt; uint32_t f = cr.tag(wt);
            if (f == 3 && wt == WireType::Bytes) challenge_url = cr.str();
            else cr.skip(wt);
        }
        CHECK(!challenge_url.empty());
        CHECK(challenge_url.find("/battlenet/login") != std::string::npos);
    }

    // --- VerifyWebCredentials: ack + OnLogonComplete(success), nothing after ---
    {
        Session s;
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());

        Header h;
        h.service_id = 0; h.method_id = 7; h.token = 9;
        h.service_hash = service_hash::kAuthServer;
        auto body = hex("0a04746573740a04"); // a token-ish blob; handler ignores it
        auto frame = client_frame(ws::Binary, build_message(h, body));
        auto reply = s.feed(frame.data(), frame.size());
        CHECK(!reply.empty());

        // Frame 1: NoData ack.
        ws::Frame f1; size_t u1 = 0;
        CHECK(ws::decode(reply, f1, u1));
        Message ack = parse_message(f1.payload);
        CHECK(ack.header.service_id == kResponseServiceId);
        CHECK(ack.header.token == 9);

        // Frame 2: OnLogonComplete (method 5) with error_code 0.
        std::vector<uint8_t> rest(reply.begin() + u1, reply.end());
        ws::Frame f2; size_t u2 = 0;
        CHECK(ws::decode(rest, f2, u2));
        Message lc = parse_message(f2.payload);
        CHECK(lc.header.service_id == 0);
        CHECK(lc.header.method_id == 5);
        CHECK(lc.header.service_hash.value() == service_hash::kAuthClient);

        // The 2.8 auth listener has no OnGameAccountSelected (method 14), so nothing
        // follows OnLogonComplete here.
        CHECK(rest.size() == u2);
    }

    // --- GameUtilities.ProcessClientRequest: hero-list request (D3 id 0) answered ---
    {
        Session s;
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());

        // Build a ClientRequest: attribute[0] unused, attribute[1].value.int_value=0
        // (D3 msg id 0), attribute[2].value.blob_value={} (empty payload).
        auto attr_int = [](int64_t v) {
            ProtoWriter var; var.varint_field(2, (uint64_t)v);
            ProtoWriter a; a.string_field(1, "cmdId"); a.message_field(2, var.take());
            return a.take();
        };
        ProtoWriter cr;
        { ProtoWriter a; a.string_field(1, "x"); cr.message_field(1, a.take()); } // attr[0]
        cr.message_field(1, attr_int(0));                                          // attr[1]
        { ProtoWriter var; var.bytes_field(5, std::vector<uint8_t>{});
          ProtoWriter a; a.string_field(1, "payload"); a.message_field(2, var.take());
          cr.message_field(1, a.take()); }                                         // attr[2]

        Header h;
        h.service_id = 0; h.method_id = 1; h.token = 11;
        h.service_hash = service_hash::kGameUtilities;
        auto frame = client_frame(ws::Binary, build_message(h, cr.take()));
        auto reply = s.feed(frame.data(), frame.size());
        CHECK(!reply.empty());
        ws::Frame rf; size_t u = 0;
        CHECK(ws::decode(reply, rf, u));
        Message rm = parse_message(rf.payload);
        CHECK(rm.header.service_id == kResponseServiceId);
        CHECK(rm.header.token == 11);
        // Response body is a ClientResponse with a "CustomMessage" attribute.
        bool saw_custom = false;
        ProtoReader rr(rm.body);
        while (!rr.done()) {
            WireType wt; uint32_t f = rr.tag(wt);
            if (f == 1 && wt == WireType::Bytes) {
                auto a = rr.bytes(); ProtoReader ar(a);
                while (!ar.done()) {
                    WireType awt; uint32_t af = ar.tag(awt);
                    if (af == 1 && awt == WireType::Bytes) {
                        if (ar.str() == "CustomMessage") saw_custom = true;
                    } else ar.skip(awt);
                }
            } else rr.skip(wt);
        }
        CHECK(saw_custom);
    }

    // --- post-logon: CreateSession and GetAccountState from captured bytes ---
    {
        Session s;
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());

        // SessionService.CreateSession (captured body) -> CreateSessionResponse.
        Header hs;
        hs.service_id = 0; hs.method_id = 1; hs.token = 3;
        hs.service_hash = service_hash::kSession;
        auto sbody = hex("0a150a050d00000000120c0d000000001500000000180015"
                         "34366e571d53556e6528d08c063209446961626c6f4949493a00");
        auto sframe = client_frame(ws::Binary, build_message(hs, sbody));
        auto sreply = s.feed(sframe.data(), sframe.size());
        ws::Frame sf; size_t su = 0;
        CHECK(ws::decode(sreply, sf, su));
        Message sm = parse_message(sf.payload);
        CHECK(sm.header.service_id == kResponseServiceId);
        CHECK(sm.header.token == 3);
        // response body carries a session_id string at field 1
        ProtoReader sr(sm.body);
        bool saw_session = false;
        while (!sr.done()) {
            WireType wt; uint32_t f = sr.tag(wt);
            if (f == 1 && wt == WireType::Bytes) { sr.bytes(); saw_session = true; }
            else sr.skip(wt);
        }
        CHECK(saw_session);

        // AccountService.GetAccountState (captured body) -> GetAccountStateResponse.
        Header ha;
        ha.service_id = 0; ha.method_id = 30; ha.token = 2;
        ha.service_hash = service_hash::kAccount;
        auto abody = hex("0a1209000000000000000111000000000000000052021001");
        auto aframe = client_frame(ws::Binary, build_message(ha, abody));
        auto areply = s.feed(aframe.data(), aframe.size());
        ws::Frame af; size_t au = 0;
        CHECK(ws::decode(areply, af, au));
        Message am = parse_message(af.payload);
        CHECK(am.header.service_id == kResponseServiceId);
        CHECK(am.header.token == 2);
    }

    // --- CreateSession establishes the session; initial login waits for request 6 ---
    {
        Session s;
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());

        Header hs;
        hs.service_id = 0; hs.method_id = 1; hs.token = 3;
        hs.service_hash = service_hash::kSession;
        auto sbody = hex("0a150a050d00000000120c0d000000001500000000180015"
                         "34366e571d53556e6528d08c063209446961626c6f4949493a00");
        auto sframe = client_frame(ws::Binary, build_message(hs, sbody));
        auto sreply = s.feed(sframe.data(), sframe.size());
        // Session creation sends a response and a matching session notification.
        ws::Frame sf; size_t su = 0;
        CHECK(ws::decode(sreply, sf, su));
        Message session_response = parse_message(sf.payload);
        CHECK(session_response.header.service_id == kResponseServiceId);
        std::vector<uint8_t> pending(sreply.begin() + su, sreply.end());
        ws::Frame session_notice_frame; size_t session_notice_used = 0;
        CHECK(ws::decode(pending, session_notice_frame, session_notice_used));
        CHECK(session_notice_used == pending.size());
        Message created = parse_message(session_notice_frame.payload);
        CHECK(created.header.service_hash == service_hash::kSessionListener);
        CHECK(created.header.method_id == 1);
        CHECK(created.header.service_id == 0);

        // A keepalive alone must not trigger login data before the client's
        // InitialLoginDataRequest (custom message 6).
        Header hk;
        hk.service_id = 0; hk.method_id = 5; hk.token = 7;
        hk.service_hash = service_hash::kConnection;
        auto kframe = client_frame(ws::Binary, build_message(hk, {}));
        CHECK(s.feed(kframe.data(), kframe.size()).empty());

        ProtoWriter request;
        { ProtoWriter a; a.string_field(1, "Version"); request.message_field(1, a.take()); }
        { ProtoWriter v; v.varint_field(2, 6);
          ProtoWriter a; a.string_field(1, "CustomMessageId"); a.message_field(2, v.take());
          request.message_field(1, a.take()); }
        { ProtoWriter v; v.bytes_field(5, std::vector<uint8_t>{});
          ProtoWriter a; a.string_field(1, "CustomMessage"); a.message_field(2, v.take());
          request.message_field(1, a.take()); }
        Header hr;
        hr.service_id = 0; hr.method_id = 1; hr.token = 8;
        hr.service_hash = 0x5DBB51C2; // observed v2 custom-message service
        auto rframe = client_frame(ws::Binary, build_message(hr, request.take()));
        auto rreply = s.feed(rframe.data(), rframe.size());
        ws::Frame rf; size_t ru = 0;
        CHECK(ws::decode(rreply, rf, ru));
        Message queued = parse_message(rf.payload);
        CHECK(queued.header.token == 8);
        uint32_t queued_service_id = 0;
        bool saw_timeout = false;
        ProtoReader qr(queued.body);
        while (!qr.done()) {
            WireType wt; uint32_t f = qr.tag(wt);
            if (f != 1 || wt != WireType::Bytes) { qr.skip(wt); continue; }
            auto attr = qr.bytes(); ProtoReader ar(attr);
            while (!ar.done()) {
                WireType awt; uint32_t af = ar.tag(awt);
                if (af != 2 || awt != WireType::Bytes) { ar.skip(awt); continue; }
                auto variant = ar.bytes(); ProtoReader vr(variant);
                while (!vr.done()) {
                    WireType vwt; uint32_t vf = vr.tag(vwt);
                    if (vf != 5 || vwt != WireType::Bytes) { vr.skip(vwt); continue; }
                    auto payload = vr.bytes(); ProtoReader pr(payload);
                    while (!pr.done()) {
                        WireType pwt; uint32_t pf = pr.tag(pwt);
                        if (pf == 1 && pwt == WireType::Varint)
                            queued_service_id = static_cast<uint32_t>(pr.varint());
                        else if (pf == 2 && pwt == WireType::Varint)
                            saw_timeout = pr.varint() == 1800;
                        else pr.skip(pwt);
                    }
                }
            }
        }
        CHECK(queued_service_id == 1);
        CHECK(saw_timeout);

        // The matching notification follows the queued response in the same
        // ordered WebSocket stream; this client does not send a keepalive here.
        std::vector<uint8_t> kreply(rreply.begin() + ru, rreply.end());
        CHECK(!kreply.empty());
        ws::Frame nf; size_t nu = 0;
        CHECK(ws::decode(kreply, nf, nu));
        Message nm = parse_message(nf.payload);
        CHECK(nm.header.service_hash.value() == service_hash::kNotificationListener);
        CHECK(nm.header.method_id == 1);  // OnNotificationReceived
        // The queued response and the later notification must identify the same
        // initial-login service; otherwise the client discards the notification.
        bool saw_matching_service_id = false;
        ProtoReader nr(nm.body);
        while (!nr.done()) {
            WireType wt; uint32_t f = nr.tag(wt);
            if (f != 4 || wt != WireType::Bytes) { nr.skip(wt); continue; }
            auto attr = nr.bytes(); ProtoReader ar(attr);
            std::string name;
            std::vector<uint8_t> payload;
            while (!ar.done()) {
                WireType awt; uint32_t af = ar.tag(awt);
                if (af == 1 && awt == WireType::Bytes) name = ar.str();
                else if (af == 2 && awt == WireType::Bytes) {
                    auto variant = ar.bytes(); ProtoReader vr(variant);
                    while (!vr.done()) {
                        WireType vwt; uint32_t vf = vr.tag(vwt);
                        if (vf == 7 && vwt == WireType::Bytes) payload = vr.bytes();
                        else vr.skip(vwt);
                    }
                } else ar.skip(awt);
            }
            if (name != "D3.NotificationMessage.Payload") continue;
            ProtoReader response(payload);
            while (!response.done()) {
                WireType rwt; uint32_t field = response.tag(rwt);
                if (field == 2 && rwt == WireType::Varint)
                    saw_matching_service_id = response.varint() == queued_service_id;
                else response.skip(rwt);
            }
        }
        CHECK(saw_matching_service_id);

        // The push happens once: a subsequent KeepAlive is silent.
        auto kreply2 = s.feed(kframe.data(), kframe.size());
        CHECK(kreply2.empty());
    }

    // --- ConnectionService.KeepAlive (method 5) gets NO reply (NO_RESPONSE) ---
    {
        Session s;
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());
        Header h;
        h.service_id = 0; h.method_id = 5; h.token = 7;
        h.service_hash = service_hash::kConnection;
        auto frame = client_frame(ws::Binary, build_message(h, {}));
        auto reply = s.feed(frame.data(), frame.size());
        CHECK(reply.empty()); // silent: the client expects nothing back
        CHECK(!s.closed());
    }

    // --- ConnectionService.RequestDisconnect (method 7): the server ends the connection ---
    {
        Session s;
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());
        Header h;
        h.service_id = 0; h.method_id = 7; h.token = 8;
        h.service_hash = service_hash::kConnection;
        ProtoWriter request;
        request.varint_field(1, 5);
        auto frame = client_frame(ws::Binary, build_message(h, request.take()));
        auto reply = s.feed(frame.data(), frame.size());
        ws::Frame rf; size_t used = 0;
        CHECK(ws::decode(reply, rf, used) && used == reply.size());
        Message m = parse_message(rf.payload);
        CHECK(m.header.service_hash.value() == service_hash::kConnection);
        CHECK(m.header.method_id == 4); // ForceDisconnect, with the client's code
        CHECK(m.body == std::vector<uint8_t>({0x08, 0x05}));
        CHECK(s.closed()); // left open, the client's next login waits forever
    }

    // --- an unknown service is logged and gets an empty OK ---
    {
        Session s;
        std::string note;
        s.log = [&](const std::string &m) { if (m.find("unhandled") != std::string::npos) note = m; };
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());
        Header h;
        h.method_id = 3;
        h.token = 9;
        h.service_hash = 0xDEADBEEF;
        auto frame = client_frame(ws::Binary, build_message(h, {}));
        auto reply = s.feed(frame.data(), frame.size());
        CHECK(!reply.empty());
        CHECK(note.find("0xDEADBEEF") != std::string::npos);
    }

    // --- a created hero survives reopening the saves and has a digest ---
    {
        auto root = std::filesystem::temp_directory_path() /
            ("d3-hero-test-" + std::to_string(std::random_device{}()));
        std::filesystem::create_directory(root);
        ProtoWriter request;
        request.string_field(1, "Aldric");
        request.fixed32_field(2, 0x4fb91ee2);
        request.varint_field(3, 0);
        request.varint_field(4, 1);
        request.varint_field(5, 0);
        {
            HeroStore store(root);
            CHECK(store.create(request.data()) == 1);
            CHECK(store.list().size() == 1);
            CHECK(!store.digest_list().empty());
        }
        CHECK(std::filesystem::is_regular_file(root / "auth.db"));
        CHECK(std::filesystem::is_regular_file(root / "characters.db"));
        {
            HeroStore store(root);
            CHECK(store.list().size() == 1);
            CHECK(store.list()[0].name == "Aldric");
            CHECK(store.list()[0].gbid_class == 0x4fb91ee2);
            CHECK(store.list()[0].female);
            CHECK(!store.digest_list().empty());
            bool rejected = false;
            try { store.create(request.data()); }
            catch (const std::runtime_error&) { rejected = true; }
            CHECK(rejected);
            ProtoWriter second;
            second.string_field(1, "Bryn");
            second.fixed32_field(2, 0x4fb91ee2);
            second.varint_field(3, 0);
            second.varint_field(4, 0);
            second.varint_field(5, 0);
            CHECK(store.create(second.data()) == 2);
        }
        CHECK(HeroStore(root).list().size() == 2);

        // The list shows the digest of a saved hero, and survives a damaged save.
        auto text = [&] {
            const auto data = HeroStore(root).digest_list();
            return std::string(data.begin(), data.end());
        };
        ProtoWriter progress;
        progress.varint_field(1, 905);
        progress.string_field(2, "SAVED-DIGEST");
        const auto& saved = progress.data();
        {
            HeroStore store(root);
            store.saves().save_progress(1, std::string(saved.begin(), saved.end()), "ACCOUNT");
            CHECK(store.saves().account_save(store.saves().local_account(), false) == "ACCOUNT");
            CHECK(store.saves().account_save(store.saves().local_account(), true).empty());
        }
        CHECK(text().find("SAVED-DIGEST") != std::string::npos);
        CHECK(text().find("Bryn") != std::string::npos);
        CHECK(text().find("Aldric") == std::string::npos);
        HeroStore(root).saves().save_progress(1, "\x12\x7f", "ACCOUNT");
        CHECK(text().find("Aldric") != std::string::npos);
        // A season runs only when the settings say so.
        CHECK(HeroStore(root).season() == 0);
        CHECK(HeroStore(root).synced_vars() ==
              "OnlineService.Season.Num=1 OnlineService.Season.State=0 ChallengeRift.ChallengeRiftEnabled=0");
        {
            std::ofstream(root / "settings.json") << "{\"Schema\":1,\"Values\":{\"season\":30,\"seasonState\":1}}";
        }
        CHECK(HeroStore(root).season() == 30);
        CHECK(HeroStore(root).synced_vars() ==
              "OnlineService.Season.Num=30 OnlineService.Season.State=1 ChallengeRift.ChallengeRiftEnabled=0");
        {
            // Challenge files the player supplies (made up here): this week's opens the tab.
            ProtoWriter rift; rift.varint_field(1, 44); rift.varint_field(9, 387666);
            ProtoWriter digest; digest.varint_field(1, 1); digest.string_field(3, "Snapshot");
            ProtoWriter hero; hero.varint_field(1, 1); hero.message_field(2, digest.take());
            ProtoWriter account; account.varint_field(1, 116);
            ProtoWriter week;
            week.message_field(1, rift.take()); week.message_field(2, hero.take()); week.message_field(3, account.take());
            const auto bytes = week.take();
            std::filesystem::create_directories(root / "rift_data");
            for (const char* name : {"challengerift_00.dat", "challengerift_10.dat"})
                std::ofstream(root / "rift_data" / name, std::ios::binary)
                    .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            std::ofstream(root / "rift_data" / "challengerift_01.dat", std::ios::binary) << "not a challenge";
            CHECK(challenge::files(root).size() == 1);  // the copy once, the broken file not at all
            const int64_t third_week = challenge::kFirstWeek + 2 * challenge::kWeek + 60;
            const auto picked = challenge::current(root, challenge::kFirstWeek + 60);
            CHECK(picked && picked->number == 1 && picked->file.filename() == "challengerift_00.dat");
            const auto later = challenge::current(root, third_week);
            CHECK(later && later->number == 3 && later->end_time == challenge::kFirstWeek + 3 * challenge::kWeek);
            CHECK(!challenge::current({}, third_week));
            if (picked) {
                const auto answer = challenge::fetch_hero_data(*picked);
                ProtoReader in(answer.data(), answer.size());
                uint64_t target = 0;
                bool named = false;
                while (!in.done()) {
                    WireType type;
                    const auto f = in.tag(type);
                    if (f == 5 && type == WireType::Varint) target = in.varint();
                    else if (f == 2 && type == WireType::Bytes) { const auto d = in.str(); named = d.find("Snapshot") != std::string::npos; }
                    else in.skip(type);
                }
                CHECK(target == 387666 && named);
                CHECK(challenge::request_lines(*picked).find("challenge_number=1\n") == 0);
            }
            const auto vars = HeroStore(root).synced_vars();
            CHECK(vars.find("ChallengeRift.ChallengeRiftEnabled=1 ChallengeRift.ChallengeNumber=") != std::string::npos ||
                  vars.find("ChallengeRift.ChallengeRiftEnabled=0") != std::string::npos);
            std::filesystem::remove_all(root / "rift_data");
        }
        {
            std::ofstream(root / "settings.json") << "{\"Schema\":1,\"Values\":{\"season\":30,\"seasonState\":2}}";
        }
        CHECK(HeroStore(root).season() == 0);
        std::filesystem::remove_all(root);
    }

    // --- the BGS custom-message path returns a new id, then its hero digest ---
    {
        HeroStore heroes;
        Session session(&heroes);
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        session.feed(reinterpret_cast<const uint8_t*>(upgrade.data()), upgrade.size());
        auto send_d3 = [&](int id, const std::vector<uint8_t>& payload) {
            ProtoWriter body;
            { ProtoWriter a; a.string_field(1, "Version"); body.message_field(1, a.take()); }
            { ProtoWriter v; v.varint_field(2, id);
              ProtoWriter a; a.string_field(1, "CustomMessageId"); a.message_field(2, v.take());
              body.message_field(1, a.take()); }
            { ProtoWriter v; v.bytes_field(5, payload);
              ProtoWriter a; a.string_field(1, "CustomMessage"); a.message_field(2, v.take());
              body.message_field(1, a.take()); }
            Header header;
            header.service_hash = service_hash::kGameUtilities;
            header.method_id = 1; header.token = static_cast<uint32_t>(100 + id);
            auto frame = client_frame(ws::Binary, build_message(header, body.take()));
            auto reply = session.feed(frame.data(), frame.size());
            ws::Frame result; size_t used = 0;
            CHECK(ws::decode(reply, result, used));
            auto message = parse_message(result.payload);
            CHECK(message.header.token == header.token);
            ProtoReader response(message.body);
            while (!response.done()) {
                WireType type; auto field = response.tag(type);
                if (field != 1 || type != WireType::Bytes) { response.skip(type); continue; }
                auto attribute_bytes = response.bytes();
                ProtoReader attr(attribute_bytes);
                while (!attr.done()) {
                    WireType at; auto af = attr.tag(at);
                    if (af != 2 || at != WireType::Bytes) { attr.skip(at); continue; }
                    auto variant_bytes = attr.bytes();
                    ProtoReader variant(variant_bytes);
                    while (!variant.done()) {
                        WireType vt; auto vf = variant.tag(vt);
                        if (vf == 5 && vt == WireType::Bytes) return variant.bytes();
                        variant.skip(vt);
                    }
                }
            }
            return std::vector<uint8_t>{};
        };
        ProtoWriter create;
        create.string_field(1, "Aldric");
        create.fixed32_field(2, 0x4fb91ee2);
        create.varint_field(3, 0); create.varint_field(4, 1); create.varint_field(5, 0);
        auto answer = send_d3(1, create.take());
        ProtoReader created(answer);
        WireType type;
        CHECK(created.tag(type) == 1 && type == WireType::Varint);
        CHECK(created.varint() == 1);
        auto list = send_d3(0, {});
        ProtoReader digests(list);
        CHECK(digests.tag(type) == 1 && type == WireType::Bytes);
        auto digest = digests.bytes();
        CHECK(!digest.empty());
        ProtoReader fields(digest);
        bool saw_female = false;
        while (!fields.done()) {
            WireType ft; auto field = fields.tag(ft);
            if (field == 6 && ft == WireType::Varint) {
                saw_female = (fields.varint() & 2u) != 0;
            } else fields.skip(ft);
        }
        CHECK(saw_female);
        CHECK(digests.done());
        // Picking the hero puts its name and level into the game account's presence.
        ProtoWriter pick; pick.varint_field(1, 1);
        send_d3(3, pick.take());
        ProtoWriter query;
        query.message_field(1, make_game_account_id(static_cast<uint64_t>(heroes.local_account())).serialize());
        Header qh; qh.service_hash = service_hash::kPresence; qh.method_id = 4; qh.token = 300;
        auto qframe = client_frame(ws::Binary, build_message(qh, query.take()));
        auto qreply = session.feed(qframe.data(), qframe.size());
        ws::Frame qresult; size_t qused = 0;
        CHECK(ws::decode(qreply, qresult, qused));
        const auto presence = parse_message(qresult.payload).body;
        const std::string name = "Aldric";
        CHECK(std::search(presence.begin(), presence.end(), name.begin(), name.end()) != presence.end());
    }

    // --- party, presence and matchmaking: each reply is followed by its push ---
    {
        Session session;
        std::string upgrade =
            "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        session.feed(reinterpret_cast<const uint8_t*>(upgrade.data()), upgrade.size());
        auto call = [&](uint32_t service, uint32_t method, const std::vector<uint8_t>& body) {
            Header header;
            header.service_hash = service; header.method_id = method; header.token = 50;
            auto frame = client_frame(ws::Binary, build_message(header, body));
            auto reply = session.feed(frame.data(), frame.size());
            std::vector<Message> messages;
            ws::Frame result; size_t used = 0;
            while (!reply.empty() && ws::decode(reply, result, used)) {
                messages.push_back(parse_message(result.payload));
                reply.erase(reply.begin(), reply.begin() + used);
            }
            return messages;
        };
        auto contains = [](const std::vector<uint8_t>& bytes, const std::string& text) {
            return std::search(bytes.begin(), bytes.end(), text.begin(), text.end()) != bytes.end();
        };
        // The client's own request: private channel, listener object 4.
        auto created = call(service_hash::kChannelOwner, 2, {0x1a, 0x02, 0x38, 0x03, 0x28, 0x04});
        CHECK(created.size() == 2);
        if (created.size() == 2) {
            ProtoReader reply(created[0].body);
            WireType type;
            CHECK(reply.tag(type) == 1 && type == WireType::Varint); // required object id
            CHECK(created[1].header.service_hash == service_hash::kChannelSubscriber);
            CHECK(created[1].header.method_id == 1);
            CHECK(created[1].header.object_id && *created[1].header.object_id == 4);
            CHECK(contains(created[1].body, "default"));
        }
        const auto entity = make_game_account_id(1).serialize();
        ProtoWriter subscribe;
        subscribe.message_field(2, entity); subscribe.varint_field(3, 3);
        // The server already states the game account's own fields: online, the battle tag.
        const auto subscribed = call(service_hash::kPresence, 1, subscribe.take());
        CHECK(subscribed.size() == 2);
        if (subscribed.size() == 2) CHECK(contains(subscribed[1].body, "Player#1001"));
        ProtoWriter key; key.varint_field(1, 0x4433); key.varint_field(2, 2); key.varint_field(3, 3);
        ProtoWriter value; value.varint_field(3, 1);
        ProtoWriter field; field.message_field(1, key.take()); field.message_field(2, value.take());
        ProtoWriter operation; operation.message_field(1, field.take());
        ProtoWriter update; update.message_field(1, entity); update.message_field(2, operation.take());
        auto echoed = call(service_hash::kPresence, 3, update.take());
        CHECK(echoed.size() == 2);
        if (echoed.size() == 2) CHECK(echoed[1].header.object_id && *echoed[1].header.object_id == 3);

        ProtoWriter blob; blob.bytes_field(5, std::vector<uint8_t>{'P', 'A', 'R', 'M'});
        ProtoWriter attr; attr.string_field(1, "GameCreateParams"); attr.message_field(2, blob.take());
        ProtoWriter creation; creation.message_field(1, attr.take());
        ProtoWriter options; options.message_field(2, creation.take());
        ProtoWriter queue; queue.message_field(1, options.take());
        auto matched = call(service_hash::kGameRequest, 1, queue.take());
        CHECK(matched.size() == 2);
        if (matched.size() == 2) {
            CHECK(matched[1].header.service_hash == service_hash::kGameRequestListener);
            CHECK(matched[1].header.method_id == 5);
            CHECK(contains(matched[1].body, "127.0.0.1") && contains(matched[1].body, "SGameId"));
            CHECK(contains(matched[1].body, "PARM"));
        }
    }

    // --- web login: the account is checked and a one-time ticket names it ---
    {
        sanctuary::storage::Accounts accounts;
        const auto bryn = accounts.create("Bryn", "hunter2!");
        web::Tickets tickets;
        bool required = true;
        web::Login login = [&](const web::Typed& t) { return accounts.login(t.name, t.secret, required); };
        auto post = [&](const std::string& body) {
            return web::answer("POST", "/battlenet/login", body, login, &tickets);
        };
        const std::string good = R"({"inputs":[{"input_id":"account_name","value":"Bryn"},)"
                                 R"({"input_id":"password","value":"hunter2!"}]})";
        const auto ok = post(good);
        CHECK(ok.find("\"DONE\"") != std::string::npos);
        const auto at = ok.find("\"login_ticket\": \"") + 17;
        const auto ticket = ok.substr(at, ok.find('"', at) - at);
        CHECK(ticket.size() == 32);
        const auto bad = post(R"({"inputs":[{"input_id":"account_name","value":"Bryn"},)"
                              R"({"input_id":"password","value":"nope"}]})");
        CHECK(bad.find("INVALID_ACCOUNT_OR_CREDENTIALS") != std::string::npos && bad.find("DONE") == std::string::npos);
        CHECK(post("not json").find("DONE") == std::string::npos);
        CHECK(bad.find("nope") == std::string::npos);

        // The achievement definitions, only when the data folder has them.
        web::Achievements none, some;
        some.bytes = "definitions";
        auto fetch = [&](const web::Achievements* from) {
            return web::answer("GET", "/resource/achievements", {}, {}, nullptr, from);
        };
        CHECK(fetch(nullptr).find(" 404 ") != std::string::npos && fetch(&none).find(" 404 ") != std::string::npos);
        CHECK(fetch(&some).find("definitions") != std::string::npos);

        // Kept settings and the achievements handle go into the login data.
        const EntityId id;
        auto login_data = [&](const KeptSettings& kept, const std::vector<uint8_t>& handle) {
            const auto out = build_initial_login_notification(id, id, 1, {}, 0, {}, false, kept, handle);
            return std::string(out.begin(), out.end());
        };
        const KeptSettings kept{{0x0a, 3, 'a', 'c', 'c'}, {'t', 'u', 't'}};
        CHECK(login_data({}, {}).find("tut") == std::string::npos);
        const auto full = login_data(kept, {0x0a, 4, 'h', 'a', 's', 'h'});
        CHECK(full.find("acc") != std::string::npos && full.find("tut") != std::string::npos &&
              full.find("hash") != std::string::npos);

        // The connection redeems the ticket once and plays that account.
        auto verify = [&](const std::string& value) {
            Session s;
            s.redeem = [&](const std::string& t) { return tickets.redeem(t); };
            s.account_name = [&](int64_t id) { return accounts.get(id)->name; };
            std::string upgrade =
                "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
            s.feed(reinterpret_cast<const uint8_t *>(upgrade.data()), upgrade.size());
            Header h;
            h.service_id = 0; h.method_id = 7; h.token = 9;
            h.service_hash = service_hash::kAuthServer;
            ProtoWriter body;
            body.string_field(1, value);
            auto frame = client_frame(ws::Binary, build_message(h, body.take()));
            return s.feed(frame.data(), frame.size());
        };
        auto reply = verify(ticket);
        ws::Frame f1; size_t u1 = 0;
        CHECK(ws::decode(reply, f1, u1));
        CHECK(parse_message(f1.payload).header.status == 0);
        std::vector<uint8_t> rest(reply.begin() + u1, reply.end());
        ws::Frame f2; size_t u2 = 0;
        CHECK(ws::decode(rest, f2, u2));
        const std::string tag = "Bryn#" + std::to_string(1000 + bryn);
        CHECK(std::search(f2.payload.begin(), f2.payload.end(), tag.begin(), tag.end()) != f2.payload.end());
        // A ticket works once.
        auto again = verify(ticket);
        ws::Frame f3; size_t u3 = 0;
        CHECK(ws::decode(again, f3, u3));
        CHECK(parse_message(f3.payload).header.status == 3);
        CHECK(again.size() == u3);
    }

    // --- two players on one login server: friends, chat, whispers, presence, party invites ---
    {
        auto root = std::filesystem::temp_directory_path() /
            ("d3-social-test-" + std::to_string(std::random_device{}()));
        std::filesystem::create_directory(root);
        {
            sanctuary::storage::Accounts accounts(root);
            const auto ann = accounts.create("Ann");
            const auto bob = accounts.create("Bob");
            const auto cy = accounts.create("Cy");
            Social social(root);
            HeroStore heroes;
            auto make = [&](std::unique_ptr<Session>& session) {
                session = std::make_unique<Session>(&heroes, &social);
                session->redeem = [](const std::string& ticket) -> std::optional<int64_t> { return std::stoll(ticket); };
                session->account_name = [&accounts](int64_t id) {
                    const auto found = accounts.get(id);
                    return found ? found->name : std::string();
                };
                std::string upgrade =
                    "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
                session->feed(reinterpret_cast<const uint8_t*>(upgrade.data()), upgrade.size());
            };
            auto decode_all = [](std::vector<uint8_t> bytes) {
                std::vector<Message> messages;
                ws::Frame result; size_t used = 0;
                while (!bytes.empty() && ws::decode(bytes, result, used)) {
                    messages.push_back(parse_message(result.payload));
                    bytes.erase(bytes.begin(), bytes.begin() + used);
                }
                return messages;
            };
            auto call = [&](Session& session, uint32_t service, uint32_t method, const std::vector<uint8_t>& body,
                            std::optional<uint64_t> object = std::nullopt) {
                Header header;
                header.service_hash = service; header.method_id = method; header.token = 70; header.object_id = object;
                auto frame = client_frame(ws::Binary, build_message(header, body));
                return decode_all(session.feed(frame.data(), frame.size()));
            };
            auto pushes = [&](Session& session) { return decode_all(session.drain()); };
            auto find = [](const std::vector<Message>& messages, uint32_t service, uint32_t method) -> const Message* {
                for (const auto& m : messages)
                    if (m.header.service_hash && *m.header.service_hash == service && m.header.method_id == method) return &m;
                return nullptr;
            };
            auto contains = [](const std::vector<uint8_t>& bytes, const std::string& text) {
                return std::search(bytes.begin(), bytes.end(), text.begin(), text.end()) != bytes.end();
            };
            auto field_bytes = [](const std::vector<uint8_t>& bytes, uint32_t wanted) {
                ProtoReader in(bytes);
                while (!in.done()) {
                    WireType type;
                    if (in.tag(type) == wanted && type == WireType::Bytes) return in.bytes();
                    in.skip(type);
                }
                return std::vector<uint8_t>{};
            };
            auto field_fixed64 = [](const std::vector<uint8_t>& bytes, uint32_t wanted) -> uint64_t {
                ProtoReader in(bytes);
                while (!in.done()) {
                    WireType type;
                    if (in.tag(type) == wanted && type == WireType::Fixed64) return in.fixed64();
                    in.skip(type);
                }
                return 0;
            };
            auto login = [&](Session& session, int64_t id) {
                ProtoWriter ticket; ticket.string_field(1, std::to_string(id));
                call(session, service_hash::kAuthServer, 7, ticket.take());
            };
            std::unique_ptr<Session> a, b;
            make(a); make(b);
            login(*a, ann); login(*b, bob);

            // Friends: the limits and roles lift the client's block on requests.
            ProtoWriter subscribe_a; subscribe_a.varint_field(2, 7);
            const auto subscribed = call(*a, service_hash::kFriends, 1, subscribe_a.take());
            CHECK(!subscribed.empty() && contains(subscribed[0].body, "battle_tag_friend"));
            ProtoWriter subscribe_b; subscribe_b.varint_field(2, 8);
            call(*b, service_hash::kFriends, 1, subscribe_b.take());
            ProtoWriter tag; tag.string_field(2, "bob#1002"); tag.varint_field(6, 1);
            ProtoWriter params; params.message_field(103, tag.take());
            ProtoWriter invite; invite.message_field(2, make_account_id(0).serialize()); invite.message_field(3, params.take());
            const auto sent = call(*a, service_hash::kFriends, 2, invite.take());
            CHECK(!sent.empty() && !sent[0].header.status.value_or(0));
            CHECK(find(sent, service_hash::kFriendsNotify, 5) != nullptr);
            const auto received = pushes(*b);
            const auto* arrived = find(received, service_hash::kFriendsNotify, 3);
            CHECK(arrived && arrived->header.object_id && *arrived->header.object_id == 8);
            CHECK(arrived && contains(arrived->body, "Ann#1001"));
            const uint64_t request = arrived ? field_fixed64(field_bytes(arrived->body, 1), 1) : 0;
            CHECK(request != 0);
            ProtoWriter accept; accept.fixed64_field(3, request);
            const auto accepted = call(*b, service_hash::kFriends, 3, accept.take());
            CHECK(find(accepted, service_hash::kFriendsNotify, 4) && find(accepted, service_hash::kFriendsNotify, 1));
            const auto told = pushes(*a);
            CHECK(find(told, service_hash::kFriendsNotify, 6) && find(told, service_hash::kFriendsNotify, 1));
            CHECK(social.friends().are_friends(ann, bob) && social.friends().are_friends(bob, ann));
            ProtoWriter unknown_tag; unknown_tag.string_field(2, "Nobody#1234");
            ProtoWriter unknown_params; unknown_params.message_field(103, unknown_tag.take());
            ProtoWriter unknown; unknown.message_field(2, make_account_id(0).serialize()); unknown.message_field(3, unknown_params.take());
            const auto refused = call(*a, service_hash::kFriends, 2, unknown.take());
            CHECK(!refused.empty() && refused[0].header.status.value_or(0) != 0);

            // The general chat: listed, joined by both, and a message reaches both.
            ProtoWriter list_options; list_options.string_field(3, "D3_GeneralChat");
            ProtoWriter list; list.message_field(2, list_options.take());
            const auto listed = call(*a, service_hash::kChannelOwner, 4, list.take());
            CHECK(!listed.empty() && contains(listed[0].body, "D3_GeneralChat"));
            const auto chat = listed.empty() ? std::vector<uint8_t>{} : field_bytes(field_bytes(listed[0].body, 1), 1);
            ProtoWriter join_a; join_a.message_field(3, chat); join_a.varint_field(4, 11);
            const auto joined_a = call(*a, service_hash::kChannelOwner, 3, join_a.take());
            const auto* on_join = find(joined_a, service_hash::kChannelSubscriber, 1);
            CHECK(on_join && on_join->header.object_id && *on_join->header.object_id == 11);
            ProtoWriter join_b; join_b.message_field(3, chat); join_b.varint_field(4, 12);
            CHECK(find(call(*b, service_hash::kChannelOwner, 3, join_b.take()), service_hash::kChannelSubscriber, 1));
            CHECK(find(pushes(*a), service_hash::kChannelSubscriber, 2));
            ProtoWriter text_value; text_value.string_field(5, "hello there");
            ProtoWriter text_attr; text_attr.string_field(1, "message_text"); text_attr.message_field(2, text_value.take());
            ProtoWriter message; message.message_field(1, text_attr.take());
            ProtoWriter say; say.message_field(2, message.take());
            const auto said = call(*b, service_hash::kChannel, 3, say.take(), 2);
            CHECK(find(said, service_hash::kChannelSubscriber, 5));
            const auto heard = pushes(*a);
            const auto* line = find(heard, service_hash::kChannelSubscriber, 5);
            CHECK(line && contains(line->body, "hello there") && contains(line->body, "Bob#1002"));
            CHECK(line && line->header.object_id && *line->header.object_id == 11);

            // A whisper: a notification from one player to the other, sender stated by the server.
            ProtoWriter whisper;
            whisper.message_field(2, make_game_account_id(static_cast<uint64_t>(bob)).serialize());
            whisper.string_field(3, "WHISPER");
            call(*a, service_hash::kNotificationService, 1, whisper.take());
            const auto whispered = pushes(*b);
            const auto* note = find(whispered, service_hash::kNotificationListener, 1);
            CHECK(note && contains(note->body, "WHISPER") && contains(note->body, "Ann#1001"));

            // Party invitation: Bob joins Ann's party.
            ProtoWriter create; create.varint_field(5, 21);
            call(*a, service_hash::kChannelOwner, 2, create.take());
            ProtoWriter invitations; invitations.varint_field(2, 9);
            call(*b, service_hash::kChannelInvitation, 1, invitations.take());
            ProtoWriter channel_params;
            channel_params.message_field(1, Session::party_channel_entity(ann).serialize());
            channel_params.varint_field(4, 1);
            ProtoWriter party_params; party_params.message_field(105, channel_params.take());
            ProtoWriter party_invite;
            party_invite.message_field(2, make_game_account_id(static_cast<uint64_t>(bob)).serialize());
            party_invite.message_field(3, party_params.take());
            const auto invited = call(*a, service_hash::kChannelInvitation, 3, party_invite.take());
            CHECK(!invited.empty() && !invited[0].header.status.value_or(0));
            const auto offers = pushes(*b);
            const auto* offer = find(offers, service_hash::kChannelInvitationNotify, 1);
            CHECK(offer && offer->header.object_id && *offer->header.object_id == 9);
            const uint64_t invitation = offer ? field_fixed64(field_bytes(offer->body, 1), 1) : 0;
            ProtoWriter take; take.fixed64_field(3, invitation); take.varint_field(4, 13);
            const auto in_party = call(*b, service_hash::kChannelInvitation, 4, take.take());
            const auto* party_join = find(in_party, service_hash::kChannelSubscriber, 1);
            CHECK(party_join && party_join->header.object_id && *party_join->header.object_id == 13);
            CHECK(party_join && contains(party_join->body, "Ann#1001") && contains(party_join->body, "Bob#1002"));
            const auto joined = pushes(*a);
            const auto* added = find(joined, service_hash::kChannelSubscriber, 2);
            CHECK(added && added->header.object_id && *added->header.object_id == 21);

            // Ann starts a game: Bob, in her party and not playing, is sent into it.
            auto start_game = [&](Session& session) {
                ProtoWriter blob; blob.bytes_field(5, std::vector<uint8_t>{'P', 'A', 'R', 'M'});
                ProtoWriter attr; attr.string_field(1, "GameCreateParams"); attr.message_field(2, blob.take());
                ProtoWriter creation; creation.message_field(1, attr.take());
                ProtoWriter options; options.message_field(2, creation.take());
                ProtoWriter queue; queue.message_field(1, options.take());
                return call(session, service_hash::kGameRequest, 1, queue.take());
            };
            auto member_game = [&](Session& session, int64_t who, uint64_t object, bool playing) {
                ProtoWriter id; if (playing) id.varint_field(1, 1);
                ProtoWriter value; value.bytes_field(7, id.take());
                ProtoWriter attr; attr.string_field(1, "D3.PartyMember.GameId"); attr.message_field(2, value.take());
                ProtoWriter state; state.message_field(1, attr.take());
                ProtoWriter identity; identity.message_field(2, make_game_account_id(static_cast<uint64_t>(who)).serialize());
                ProtoWriter member; member.message_field(1, identity.take()); member.message_field(2, state.take());
                ProtoWriter update; update.message_field(2, member.take());
                call(session, service_hash::kChannel, 5, update.take(), object);
            };
            uint64_t bob_party = 0;
            if (!in_party.empty()) {
                ProtoReader reply(in_party[0].body);
                while (!reply.done()) {
                    WireType type;
                    if (reply.tag(type) == 1 && type == WireType::Varint) bob_party = reply.varint();
                    else reply.skip(type);
                }
            }
            CHECK(find(start_game(*a), service_hash::kGameRequestListener, 5));
            member_game(*a, ann, 1, true);
            {
                const auto followed = pushes(*b);
                const auto* go = find(followed, service_hash::kGameRequestListener, 5);
                CHECK(go && contains(go->body, "PARM") && contains(go->body, "SGameId"));
            }
            // Bob in the game too: starting again leaves him be.
            member_game(*b, bob, bob_party, true);
            pushes(*b);
            start_game(*a);
            {
                const auto stayed = pushes(*b);
                CHECK(!find(stayed, service_hash::kGameRequestListener, 5));
            }
            // Bob leaves the game and the party, then joins again while Ann plays: he follows her in.
            member_game(*b, bob, bob_party, false);
            ProtoWriter leave; leave.message_field(2, make_game_account_id(static_cast<uint64_t>(bob)).serialize());
            call(*b, service_hash::kChannel, 2, leave.take(), bob_party);
            pushes(*a);
            pushes(*b);
            {
                ProtoWriter channel_params2;
                channel_params2.message_field(1, Session::party_channel_entity(ann).serialize());
                channel_params2.varint_field(4, 1);
                ProtoWriter party_params2; party_params2.message_field(105, channel_params2.take());
                ProtoWriter party_invite2;
                party_invite2.message_field(2, make_game_account_id(static_cast<uint64_t>(bob)).serialize());
                party_invite2.message_field(3, party_params2.take());
                call(*a, service_hash::kChannelInvitation, 3, party_invite2.take());
            }
            {
                const auto again = pushes(*b);
                const auto* offer2 = find(again, service_hash::kChannelInvitationNotify, 1);
                CHECK(offer2 != nullptr);
                ProtoWriter take2;
                take2.fixed64_field(3, offer2 ? field_fixed64(field_bytes(offer2->body, 1), 1) : 0);
                take2.varint_field(4, 13);
                const auto rejoined = call(*b, service_hash::kChannelInvitation, 4, take2.take());
                const auto late = pushes(*b);
                CHECK(find(rejoined, service_hash::kGameRequestListener, 5) || find(late, service_hash::kGameRequestListener, 5));
            }

            // Presence: Bob sees Ann online, then offline when she leaves.
            ProtoWriter watch;
            watch.message_field(2, make_account_id(static_cast<uint64_t>(ann)).serialize());
            watch.varint_field(3, 31);
            const auto watched = call(*b, service_hash::kPresence, 1, watch.take());
            const auto* seen = find(watched, service_hash::kChannelSubscriber, 1);
            CHECK(seen && contains(seen->body, "Ann#1001"));
            // A friend who is not signed in still shows a name, offline.
            ProtoWriter watch_cy;
            watch_cy.message_field(2, make_account_id(static_cast<uint64_t>(cy)).serialize());
            watch_cy.varint_field(3, 32);
            const auto offline = call(*b, service_hash::kPresence, 1, watch_cy.take());
            const auto* cy_seen = find(offline, service_hash::kChannelSubscriber, 1);
            CHECK(cy_seen && contains(cy_seen->body, "Cy#1003"));
            ProtoWriter query; query.message_field(1, make_account_id(static_cast<uint64_t>(cy)).serialize());
            const auto queried = call(*b, service_hash::kPresence, 4, query.take());
            CHECK(!queried.empty() && contains(queried[0].body, "Cy#1003"));
            a.reset();
            const auto after = pushes(*b);
            CHECK(find(after, service_hash::kChannelSubscriber, 6) != nullptr);  // offline
            CHECK(find(after, service_hash::kChannelSubscriber, 4) != nullptr);  // left the party and chat
        }
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }

    if (failures == 0) std::printf("ALL BGS TRANSPORT TESTS PASSED\n");
    else std::printf("%d CHECK(S) FAILED\n", failures);
    return failures ? 1 : 0;
}
