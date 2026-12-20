// Battle.net "bgs" RPC framing for the PC Diablo III client.
//
// After TLS + the WebSocket upgrade on port 1119, the client speaks a simple RPC:
// each WebSocket binary frame carries one message made of
//   [2-byte big-endian header length][Header protobuf][body protobuf]
// where the Header names the target service (by hash on first contact), the
// method, a correlation token, and the body size. The body is the method's
// request/response protobuf.
//
// This models only the pieces we need to answer the opening handshake. Message
// shapes follow the public Battle.net RPC design; this is our own code and
// carries no third-party source and no game data.
#pragma once
#include "proto.hpp"
#include <cstdint>
#include <optional>
#include <vector>

namespace bgs {

// Service hashes seen on the wire. ConnectionService's value was confirmed from a
// real client capture (it is what the client sends in the Header on first
// contact). Others are added as captures reveal them; unknown hashes are logged
// by the dispatcher rather than guessed.
// Each service is addressed by the FNV-1a 32-bit hash of its fully-qualified
// name, e.g. fnv1a("bnet.protocol.connection.ConnectionService") == 0x65446991.
// That formula reproduces every hash seen on the wire, so the client-side
// listener's hash is computed the same way.
namespace service_hash {
constexpr uint32_t kConnection = 0x65446991; // bnet.protocol.connection.ConnectionService
constexpr uint32_t kAuthServer = 0x0DECFC01; // bnet.protocol.authentication.AuthenticationServer
constexpr uint32_t kAuthClient = 0x71240E35; // bnet.protocol.authentication.AuthenticationClient
                                             // (the listener the server calls on the client)
constexpr uint32_t kAccount = 0x62DA0891;    // bnet.protocol.account.AccountService
constexpr uint32_t kSession = 0x1E688C05;    // bnet.protocol.session.SessionService
constexpr uint32_t kGameUtilities = 0x3FC1274D;       // bnet.protocol.game_utilities.GameUtilities
constexpr uint32_t kNotificationListener = 0xE1CB2EA8; // bnet.protocol.notification.NotificationListener
                                                       // (the listener the server pushes to on the client)
constexpr uint32_t kNotificationService = 0x0CBE3C43;  // bnet.protocol.notification.NotificationService
constexpr uint32_t kChallengeNotify = 0xBBDA171F;      // bnet.protocol.challenge.ChallengeNotify
                                                       // (the listener the retail client actually imports for the
                                                       //  web-auth challenge; OnExternalChallenge = method 3)
constexpr uint32_t kChallengeListener = 0x9431013E;    // bnet.protocol.challenge.ChallengeListener (unused by the
                                                       // retail client; kept for reference)
}

// A response carries this value in Header.service_id instead of a target service.
constexpr uint32_t kResponseServiceId = 0xFE;

struct Header {
    uint32_t service_id = 0;
    uint32_t method_id = 0;
    uint32_t token = 0;
    std::optional<uint64_t> object_id; // 4 (listener instance to call back on)
    uint32_t size = 0; // body length in bytes
    std::optional<uint32_t> status;
    std::optional<uint32_t> service_hash;

    std::vector<uint8_t> serialize() const {
        ProtoWriter w;
        w.varint_field(1, service_id);
        if (method_id) w.varint_field(2, method_id);
        w.varint_field(3, token);
        if (object_id) w.varint_field(4, *object_id);
        w.varint_field(5, size);
        if (status) w.varint_field(6, *status);
        if (service_hash) w.fixed32_field(11, *service_hash);
        return w.take();
    }

    static Header parse(const uint8_t *data, size_t n) {
        Header h;
        ProtoReader r(data, n);
        while (!r.done()) {
            WireType wt;
            uint32_t f = r.tag(wt);
            switch (f) {
                case 1: h.service_id = static_cast<uint32_t>(r.varint()); break;
                case 2: h.method_id = static_cast<uint32_t>(r.varint()); break;
                case 3: h.token = static_cast<uint32_t>(r.varint()); break;
                case 4: h.object_id = r.varint(); break;
                case 5: h.size = static_cast<uint32_t>(r.varint()); break;
                case 6: h.status = static_cast<uint32_t>(r.varint()); break;
                case 11: h.service_hash = r.fixed32(); break;
                default: r.skip(wt); break;
            }
        }
        return h;
    }
};

struct Message {
    Header header;
    std::vector<uint8_t> body;
};

// Parses one bgs message from a WebSocket frame payload. Throws on a malformed or
// truncated buffer.
inline Message parse_message(const std::vector<uint8_t> &frame) {
    if (frame.size() < 2) throw std::runtime_error("bgs: short frame");
    size_t hlen = (static_cast<size_t>(frame[0]) << 8) | frame[1];
    if (frame.size() < 2 + hlen) throw std::runtime_error("bgs: truncated header");
    Message m;
    m.header = Header::parse(frame.data() + 2, hlen);
    size_t body_off = 2 + hlen;
    size_t body_len = frame.size() - body_off;
    // Header.size, when present, is authoritative for the body length.
    if (m.header.size && m.header.size <= body_len) body_len = m.header.size;
    m.body.assign(frame.data() + body_off, frame.data() + body_off + body_len);
    return m;
}

// Serializes a bgs message (header length prefix + header + body). Sets the
// header's size field to the body length.
inline std::vector<uint8_t> build_message(Header header, const std::vector<uint8_t> &body) {
    header.size = static_cast<uint32_t>(body.size());
    std::vector<uint8_t> hdr = header.serialize();
    std::vector<uint8_t> out;
    out.push_back(static_cast<uint8_t>((hdr.size() >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>(hdr.size() & 0xff));
    out.insert(out.end(), hdr.begin(), hdr.end());
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// Builds a response message for a request: echoes the token, marks it a response,
// and carries an optional status (0 = ok).
inline std::vector<uint8_t> build_response(const Header &request,
                                           const std::vector<uint8_t> &body,
                                           uint32_t status = 0) {
    Header h;
    h.service_id = kResponseServiceId;
    h.token = request.token;
    h.status = status;
    return build_message(h, body);
}

// Builds a server-initiated request to a service on the client (service_id 0, as
// the client uses for its own requests), addressing the service by hash.
inline std::vector<uint8_t> build_request(uint32_t service_hash, uint32_t method,
                                          uint32_t token,
                                          const std::vector<uint8_t> &body) {
    Header h;
    h.service_id = 0;
    h.method_id = method;
    h.token = token;
    h.service_hash = service_hash;
    return build_message(h, body);
}

// --- bgs.protocol.ProcessId { uint32 label = 1; uint32 epoch = 2; } ---
// Both fields are plain varints (not fixed32); the client's parser rejects the
// message otherwise.
struct ProcessId {
    uint32_t label = 0;
    uint32_t epoch = 0;
    std::vector<uint8_t> serialize() const {
        ProtoWriter w;
        w.varint_field(1, label);
        w.varint_field(2, epoch);
        return w.take();
    }
};

// --- bgs.protocol.connection.v1.ConnectResponse ---
//   ProcessId server_id        = 1;  (required)
//   ProcessId client_id        = 2;
//   uint32    bind_result      = 3;
//   BindResponse bind_response = 4;  (a message: do not put a scalar here)
//   ...                        = 5;
//   uint64    server_time      = 6;
//   bool      use_bindless_rpc = 7;
// The field numbers and types follow the public Battle.net RPC design. The client
// uses bindless RPC (it addresses services by hash), so we confirm that and return
// our server id and time; we bind no services.
struct ConnectResponse {
    ProcessId server_id;
    ProcessId client_id;
    uint64_t server_time = 0; // milliseconds since the Unix epoch
    bool use_bindless_rpc = true;
    std::vector<uint8_t> serialize() const {
        ProtoWriter w;
        w.message_field(1, server_id.serialize());
        w.message_field(2, client_id.serialize());
        w.varint_field(6, server_time);
        w.varint_field(7, use_bindless_rpc ? 1 : 0);
        return w.take();
    }
};

// --- bgs.protocol.EntityId { fixed64 high = 1; fixed64 low = 2; } ---
struct EntityId {
    uint64_t high = 0;
    uint64_t low = 0;
    std::vector<uint8_t> serialize() const {
        ProtoWriter w;
        w.fixed64_field(1, high);
        w.fixed64_field(2, low);
        return w.take();
    }
};

// --- bgs.protocol.authentication.v1.LogonResult ---
//   uint32   error_code      = 1;  (required; 0 = success)
//   EntityId account_id       = 2;
//   EntityId game_account_id  = 3;  (repeated)
//   ...                          (email, regions, battle_tag, session_key: omitted)
// The server sends this to the client's AuthenticationListener.OnLogonComplete to
// report the result. For this private, offline server we report success with
// synthetic account ids: there is no real Blizzard account or credential check.
struct LogonResult {
    uint32_t error_code = 0;         // 1 (required; 0 = success)
    EntityId account_id;             // 2
    std::vector<EntityId> game_account_id; // 3 (repeated)
    std::string email;               // 4
    std::vector<uint32_t> available_region; // 5 (repeated)
    uint32_t connected_region = 0;   // 6
    std::string battle_tag;          // 7
    std::string geoip_country;       // 8
    std::vector<uint8_t> session_key; // 9 (bytes)
    bool restricted_mode = false;    // 10
    std::vector<uint8_t> serialize() const {
        ProtoWriter w;
        w.varint_field(1, error_code);
        w.message_field(2, account_id.serialize());
        for (const auto &g : game_account_id) w.message_field(3, g.serialize());
        if (!email.empty()) w.string_field(4, email);
        for (uint32_t r : available_region) w.varint_field(5, r);
        if (connected_region) w.varint_field(6, connected_region);
        if (!battle_tag.empty()) w.string_field(7, battle_tag);
        if (!geoip_country.empty()) w.string_field(8, geoip_country);
        if (!session_key.empty()) w.bytes_field(9, session_key);
        if (restricted_mode) w.varint_field(10, 1);
        return w.take();
    }
};

// --- bgs.protocol.challenge.v1.ChallengeExternalRequest ---
//   string payload_type = 1;  bytes payload = 2;
// The server pushes this to the client's ChallengeListener.OnExternalChallenge to
// drive web authentication: payload_type "web_auth_url" and payload a login URL
// the client opens. Here the URL points at a loopback page we serve ourselves.
struct ChallengeExternalRequest {
    std::string payload_type;
    std::string payload;
    // The 2.8 retail client reads the login URL from field 3, not the 2.7.4
    // `payload` (field 2). Set this to the same URL so the in-client web-auth
    // fetches our local login form. Left empty it is omitted.
    std::string challenge_url;
    std::vector<uint8_t> serialize() const {
        ProtoWriter w;
        w.string_field(1, payload_type);
        w.string_field(2, payload);
        if (!challenge_url.empty()) w.string_field(3, challenge_url);
        return w.take();
    }
};

// --- bgs.protocol.authentication.v1.GameAccountSelectedRequest ---
//   uint32   result       = 1;  (0 = ok)
//   EntityId game_account = 2;
// The server pushes this to the client's AuthenticationListener.OnGameAccountSelected
// after logon to say which game account is now active. Without it the client never
// starts asking for its heroes and stalls at "Retrieving Hero List".
struct GameAccountSelectedRequest {
    uint32_t result = 0;
    EntityId game_account;
    std::vector<uint8_t> serialize() const {
        ProtoWriter w;
        w.varint_field(1, result);
        w.message_field(2, game_account.serialize());
        return w.take();
    }
};

// --- bgs.protocol.session.v1.CreateSessionResponse { string session_id = 1; } ---
struct CreateSessionResponse {
    std::string session_id;
    std::vector<uint8_t> serialize() const {
        ProtoWriter w;
        w.string_field(1, session_id);
        return w.take();
    }
};

// --- bgs.protocol.account.v1.GameAccountHandle ---
//   fixed32 id = 1; fixed32 program = 2; uint32 region = 3;  (all required)
struct GameAccountHandle {
    uint32_t id = 0;
    uint32_t program = 0; // four-char program code, e.g. 'D3' (0x00003344)
    uint32_t region = 1;
    std::vector<uint8_t> serialize() const {
        ProtoWriter w;
        w.fixed32_field(1, id);
        w.fixed32_field(2, program);
        w.varint_field(3, region);
        return w.take();
    }
};

// Program code the Diablo III client identifies itself with ("D3").
constexpr uint32_t kProgramD3 = 0x00003344; // 'D','3' little-endian

// --- bgs.protocol.account.v1.GetAccountStateResponse { AccountState state = 1; } ---
// AccountState has no required fields. We return one game account so the client
// knows this account owns Diablo III and can go on to load its heroes; without a
// game account it stalls at "Retrieving Hero List". The ids are synthetic.
struct GetAccountStateResponse {
    std::vector<uint8_t> serialize() const {
        GameAccountHandle d3;
        d3.id = 1;
        d3.program = kProgramD3;
        d3.region = 1;
        // GameAccountList { region = 3; handle = 4 (repeated GameAccountHandle); }
        ProtoWriter list;
        list.varint_field(3, 1);
        list.message_field(4, d3.serialize());
        // AccountState { game_accounts = 7 (repeated GameAccountList); }
        ProtoWriter state;
        state.message_field(7, list.take());
        // GetAccountStateResponse { state = 1; }
        ProtoWriter w;
        w.message_field(1, state.take());
        return w.take();
    }
};

// --- GameUtilities.ProcessClientRequest plumbing ---
// The D3 client wraps a Diablo-specific request inside a generic bnet ClientRequest:
//   ClientRequest { repeated Attribute attribute = 1; ... }
//   Attribute     { string name = 1; Variant value = 2; }
//   Variant       { int64 int_value = 3; ...; bytes message_value = 7; ... }
// The D3 message id is the 2nd attribute's int_value; the D3 payload is the 3rd
// attribute's message_value (positional, names ignored). The reply is a
// ClientResponse carrying one Attribute { name="CustomMessage", value.message_value
// = <serialized D3 reply bytes> }.
struct D3ClientRequest {
    int64_t msg_id = -1;
    std::vector<uint8_t> payload;
};

inline D3ClientRequest parse_d3_client_request(const std::vector<uint8_t> &body) {
    D3ClientRequest out;
    ProtoReader r(body.data(), body.size());
    int attr_index = 0;
    while (!r.done()) {
        WireType wt;
        uint32_t f = r.tag(wt);
        if (f == 1 && wt == WireType::Bytes) {
            std::vector<uint8_t> attr = r.bytes();
            ProtoReader ar(attr.data(), attr.size());
            int64_t iv = 0;
            bool has_iv = false;
            std::vector<uint8_t> mv;
            bool has_mv = false;
            while (!ar.done()) {
                WireType awt;
                uint32_t af = ar.tag(awt);
                if (af == 2 && awt == WireType::Bytes) {
                    std::vector<uint8_t> var = ar.bytes();
                    ProtoReader vr(var.data(), var.size());
                    while (!vr.done()) {
                        WireType vwt;
                        uint32_t vf = vr.tag(vwt);
                        if (vf == 3 && vwt == WireType::Varint) {
                            iv = static_cast<int64_t>(vr.varint());
                            has_iv = true;
                        } else if (vf == 7 && vwt == WireType::Bytes) {
                            mv = vr.bytes();
                            has_mv = true;
                        } else {
                            vr.skip(vwt);
                        }
                    }
                } else {
                    ar.skip(awt);
                }
            }
            if (attr_index == 1 && has_iv) out.msg_id = iv;
            if (attr_index == 2 && has_mv) out.payload = mv;
            attr_index++;
        } else {
            r.skip(wt);
        }
    }
    return out;
}

// Builds a ClientResponse { Attribute attribute = 1 } with one
// Attribute { name="CustomMessage", value = Variant { message_value = reply } }.
inline std::vector<uint8_t> build_client_response(const std::vector<uint8_t> &d3_reply) {
    ProtoWriter variant;
    variant.bytes_field(7, d3_reply); // Variant.message_value
    ProtoWriter attr;
    attr.string_field(1, "CustomMessage"); // Attribute.name
    attr.message_field(2, variant.take()); // Attribute.value
    ProtoWriter resp;
    resp.message_field(1, attr.take()); // ClientResponse.attribute
    return resp.take();
}

// --- D3.GameMessage.HeroDigestListResponse { repeated Digest digest_list = 1; } ---
// An empty list is valid: the client shows the character screen with no heroes.
inline std::vector<uint8_t> empty_hero_digest_list() {
    ProtoWriter w; // no digest_list entries
    return w.take();
}

} // namespace bgs
