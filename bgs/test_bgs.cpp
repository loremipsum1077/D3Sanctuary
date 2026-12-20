// Unit tests for the bgs transport. All synthetic bytes - no game, no network.
// Includes the real Header bytes captured from the PC client's first message so
// a regression would show up immediately.
#include "bgs.hpp"
#include "connection.hpp"
#include "proto.hpp"
#include "websocket.hpp"
#include <cstdio>
#include <cstdint>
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
        // (D3 msg id 0), attribute[2].value.message_value={} (empty payload).
        auto attr_int = [](int64_t v) {
            ProtoWriter var; var.varint_field(3, (uint64_t)v);
            ProtoWriter a; a.string_field(1, "cmdId"); a.message_field(2, var.take());
            return a.take();
        };
        ProtoWriter cr;
        { ProtoWriter a; a.string_field(1, "x"); cr.message_field(1, a.take()); } // attr[0]
        cr.message_field(1, attr_int(0));                                          // attr[1]
        { ProtoWriter var; var.bytes_field(7, std::vector<uint8_t>{});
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

    // --- after CreateSession, the first KeepAlive carries the InitialLoginData push ---
    // CreateSession no longer pushes inline (the client is still wiring up its
    // per-account subsystems then); the push waits for the first keepalive.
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
        // CreateSession returns only the session response - no inline notification.
        ws::Frame sf; size_t su = 0;
        CHECK(ws::decode(sreply, sf, su));
        CHECK(su == sreply.size());

        // First KeepAlive would normally be silent, but now it carries the push.
        Header hk;
        hk.service_id = 0; hk.method_id = 5; hk.token = 7;
        hk.service_hash = service_hash::kConnection;
        auto kframe = client_frame(ws::Binary, build_message(hk, {}));
        auto kreply = s.feed(kframe.data(), kframe.size());
        CHECK(!kreply.empty());
        ws::Frame nf; size_t nu = 0;
        CHECK(ws::decode(kreply, nf, nu));
        Message nm = parse_message(nf.payload);
        CHECK(nm.header.service_hash.value() == service_hash::kNotificationListener);
        CHECK(nm.header.method_id == 1);  // OnNotificationReceived

        // The push happens once: a second KeepAlive is silent again.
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

    if (failures == 0) std::printf("ALL BGS TRANSPORT TESTS PASSED\n");
    else std::printf("%d CHECK(S) FAILED\n", failures);
    return failures ? 1 : 0;
}
