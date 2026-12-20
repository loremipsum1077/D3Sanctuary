// The guest side of the in-memory link, the connection object for the original
// listener and the console party answers that describe the synthetic hero.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>
#include "full_guest.hpp"
#include "full_heroes.hpp"
#include "full_link.hpp"
#include "X/Common/Console/Networking/Connection.h"
#include "X/Common/Definitions/HeroDefinition.h"
#include "X/Common/GameBalance.h"
#include "X/Common/Definitions/GameBalanceDefinition.h"
#include "X/Common/GameSwig.h"
#include "X/Common/Movement/ActorMovement.h"
#include "X/Common/Networking/GameMessage.h"
#include "X/Common/Partition.h"
#include "X/Common/Player.h"
#include "X/Common/Protobuf/Account.pb.h"
#include "X/Common/Protobuf/Hero.pb.h"
#include "X/Sigma/Networking/XDecoder.h"
#include "X/Sigma/Networking/XEncoder.h"
#include "X/Sigma/Networking/XNetAddress.h"
#include "X/Sigma/UnicodeText.h"

void HeroDefinition_Init(D3::Hero::SavedDefinition& hero);
GBID PlayerClassToGBID(const PlayerClass type);
BOOL EncodeMessage(void* message, XEncoder& encoder);
XDecoder::Result DecodeMessage(GameMessageType type, void* out, uint32 size, XDecoder& decoder);
BOOL GetGameMessageTypeAndSize(GameMessageType type, const XTypeDescriptor*& descriptor, uint32& size,
                               const char*& label);

// The counted base of every connection object. The console library owned it.
bdReferencable::~bdReferencable() {}

namespace {
class MemoryConnection : public Console::GameNetwork::Connection {
public:
    explicit MemoryConnection(std::shared_ptr<GuestLink> link) : link_(std::move(link)) {}
    // The base class allocates from the console network library.
    static void* operator new(size_t size) { return std::malloc(size); }
    static void operator delete(void* memory) { std::free(memory); }
    BOOL IsConnected() const override { return locked([](GuestLink& link) { return link.open; }); }
    BOOL IsMigrated() const override { return FALSE; }
    void GetAddress(XNetAddress& address) const override { address.SetLoopback(0); }
    void Close() override { locked([](GuestLink& link) { link.open = false; return true; }); }
    void onDisconnect() override { Close(); }
    uint32 GetMaxSendBufferSize() const override {
        std::lock_guard lock(link_->mutex);
        return link_->open ? static_cast<uint32>(GuestLink::LIMIT - link_->to_guest.size()) : 0;
    }
    BOOL HasDataToSend() const override { return locked([](GuestLink& link) { return !link.to_guest.empty(); }); }
    BOOL Send(void* data, uint32 size) override {
        std::lock_guard lock(link_->mutex);
        if (!link_->open || size > GuestLink::LIMIT - link_->to_guest.size()) return FALSE;
        link_->to_guest.append(static_cast<const char*>(data), size);
        return TRUE;
    }
    BOOL Flush() override { return IsConnected(); }
    BOOL Receive(intptr handle, SocketMessageHandlerProc handler) override {
        {
            std::lock_guard lock(link_->mutex);
            incoming_ += link_->to_server;
            link_->to_server.clear();
        }
        if (incoming_.empty()) return TRUE;
        SocketReceivedData data;
        data.lpMsg = reinterpret_cast<uint8*>(incoming_.data());
        data.dwSize = static_cast<uint32>(incoming_.size());
        data.dwConsumed = 0;
        if (!handler(handle, SOCKETEVENT_RECEIVED_DATA, &data) || data.dwConsumed > incoming_.size()) return FALSE;
        incoming_.erase(0, data.dwConsumed);
        return TRUE;
    }

private:
    template <class Read> BOOL locked(Read read) const {
        std::lock_guard lock(link_->mutex);
        return read(*link_);
    }
    std::shared_ptr<GuestLink> link_;
    std::string incoming_;
};

std::mutex pending_mutex;
std::deque<std::shared_ptr<GuestLink>> pending_links;

struct LogoutContextMessage { RequiredMessageHeader header; int32 context; };

// The disposable hero. It exists only in this process.
StoredHero stored{1, "Synthetic"};  // A zero type means a barbarian.
std::string hero_store;
std::mutex hero_mutex;
D3::Account::SavedDefinition* account;
D3::Hero::SavedDefinition* hero;
unsigned hero_saves;

void create_hero() {
    if (hero) return;
    account = new D3::Account::SavedDefinition;
    if (stored.account.empty() ||
        !account->ParseFromArray(stored.account.data(), static_cast<int>(stored.account.size()))) {
        account->Clear();
        account->add_partitions()->set_partition_id(stored.hardcore ? ACCOUNT_PARTITION_HARDCORE
                                                                    : ACCOUNT_PARTITION_NORMAL);
    }
    hero = new D3::Hero::SavedDefinition;
    if (!stored.progress.empty() &&
        hero->ParseFromArray(stored.progress.data(), static_cast<int>(stored.progress.size()))) return;
    hero->Clear();
    HeroDefinition_Init(*hero);
    D3::Hero::Digest& digest = *hero->mutable_digest();
    const GBID type = stored.type ? static_cast<GBID>(stored.type) : PlayerClassToGBID(PLAYER_CLASS_BARBARIAN);
    digest.set_hero_name(stored.name.c_str());
    digest.set_gbid_class(type);
    digest.set_player_flags((stored.hardcore ? 1 : 0) | (stored.female ? 2 : 0));
    digest.mutable_hero_id()->set_id_high(0);
    digest.mutable_hero_id()->set_id_low(stored.id);
    GBHandle handle(GB_HEROS, type);
    handle.Export(*hero->mutable_saved_attributes()->mutable_gb_handle());
}
}  // namespace

// The party used to know who sits behind a connection. One guest is enough here.
namespace Console::Online {
GameNetwork::ConnectionRef GameGetServerPendingConnection() {
    std::lock_guard lock(pending_mutex);
    if (pending_links.empty()) return {};
    std::shared_ptr<GuestLink> link = std::move(pending_links.front());
    pending_links.pop_front();
    return GameNetwork::ConnectionRef(new MemoryConnection(std::move(link)));
}

int32 PartyFindPlayer(GameNetwork::ConnectionRef, int32, BOOL& primary, BOOL& guest, BOOL& local, char* name,
                      uint32 size) {
    primary = TRUE;
    guest = FALSE;
    local = FALSE;  // A remote player gets the original movement checks.
    if (name) strcpy_s(name, size, "Guest");
    return 0;
}

BOOL PartyGetPlayerAccountAndHero(int32 index, D3::Account::SavedDefinition* account_out,
                                  D3::Hero::SavedDefinition* hero_out) {
    std::lock_guard lock(hero_mutex);
    // The game asks for the hero it resumes with the number 255.
    if ((index && index != 0xff) || !hero) return FALSE;
    if (account_out) *account_out = *account;
    if (hero_out) *hero_out = *hero;
    return TRUE;
}

// The original save path hands the hero back here. Keep it for the next join.
void PartyUpdateCachedRemotePlayerAccountAndHero(int32, OnlineService::HeroId,
                                                 const D3::Account::SavedDefinition& account_in,
                                                 const D3::Hero::SavedDefinition& hero_in) {
    std::lock_guard lock(hero_mutex);
    if (!hero) return;
    *account = account_in;
    *hero = hero_in;
    // The server writes the whole name buffer. Restore the stored identity.
    hero->mutable_digest()->set_hero_name(stored.name.c_str());
    hero->mutable_digest()->mutable_hero_id()->set_id_low(stored.id);
    ++hero_saves;
    if (hero_store.empty()) return;
    stored.progress.resize(hero->ByteSize());
    stored.account.resize(account->ByteSize());
    const bool ok = hero->SerializeToArray(stored.progress.data(), static_cast<int>(stored.progress.size())) &&
                    account->SerializeToArray(stored.account.data(), static_cast<int>(stored.account.size())) &&
                    write_stored_hero(hero_store, stored);
    std::printf("heroes: id=%llu level=%d saved=%d\n", static_cast<unsigned long long>(stored.id),
                hero->digest().level(), ok);
    std::fflush(stdout);
}

BOOL PartyIsPlayerAndHeroStillPresent(int32, OnlineService::HeroId) { return TRUE; }
}  // namespace Console::Online

unsigned guest_hero_saves() {
    std::lock_guard lock(hero_mutex);
    return hero_saves;
}

void queue_link(std::shared_ptr<GuestLink> link) {
    {
        std::lock_guard lock(hero_mutex);
        create_hero();
    }
    std::lock_guard lock(pending_mutex);
    pending_links.push_back(std::move(link));
}

bool select_hero(const std::string& store, unsigned long long id) {
    std::lock_guard lock(hero_mutex);
    StoredHero found;
    if (!read_stored_hero(store, id, found)) return false;
    stored = std::move(found);
    hero_store = store;
    delete hero;
    delete account;
    hero = nullptr;
    account = nullptr;
    create_hero();
    return true;
}

bool hero_is_hardcore() {
    std::lock_guard lock(hero_mutex);
    return stored.hardcore;
}

Guest::~Guest() { drop(); }

void Guest::connect() {
    drop();
    *this = Guest();
    link_ = std::make_shared<GuestLink>();
    queue_link(link_);
}

void Guest::drop() {
    if (!link_) return;
    std::lock_guard lock(link_->mutex);
    link_->open = false;
}

bool Guest::connected() const {
    if (!link_) return false;
    std::lock_guard lock(link_->mutex);
    return link_->open;
}

void Guest::send(int type, void* message, unsigned size) {
    auto* header = static_cast<RequiredMessageHeader*>(message);
    header->eType = static_cast<GameMessageType>(type);
    header->dwSize = static_cast<uint16>(size);
    header->nControllerIndex = 0;
    // A packet is a 32-bit length followed by the encoded messages.
    uint8 packet[4096] = {};
    XEncoder encoder(packet, sizeof packet);
    encoder.SetUsed(32);
    if (!EncodeMessage(message, encoder)) return;
    const uint32 used = static_cast<uint32>(encoder.UsedBytes());
    encoder.SetUsed(0);
    encoder.Put(used, 32);
    std::lock_guard lock(link_->mutex);
    link_->to_server.append(reinterpret_cast<const char*>(packet), used);
}

void Guest::join() {
    JoinConsoleGameMessage message{};
    message.eXLocale = XLOCALE_ENGLISH_US;
    send(CMSG_JOIN_CONSOLE_GAME, &message, sizeof message);
}

void Guest::finish_setup() {
    SimpleMessage message{};
    send(CMSG_FINISHED_GAME_SETUP, &message, sizeof message);
}

void Guest::finish_loading() {
    SimpleMessage message{};
    send(CMSG_LOAD_COMPLETE, &message, sizeof message);
}

void Guest::move(float to_x, float to_y, float to_z, unsigned server_tick) {
    ACDClientTranslateMessage message{};
    message.uTickBase = server_tick;
    message.uTicksAhead = 6;
    message.vDest = Vector3D(to_x, to_y, to_z);
    message.flMovementSpeed = 0.2f;
    message.eAnimTag = static_cast<uint32>(-1);
    send(CMSG_ACD_TRANSLATE_NORMAL, &message, sizeof message);
}

void Guest::leave() {
    // The original client starts a timer first. The server ignores a lone logout.
    LogoutContextMessage timer{};
    timer.context = LOGOUT_CONTEXT_SOLO;
    send(CMSG_START_LOGOUT_TIMER, &timer, sizeof timer);
    SimpleMessage message{};
    send(CMSG_LOGOUT_NOW, &message, sizeof message);
}

bool Guest::poll() {
    if (link_) {
        std::lock_guard lock(link_->mutex);
        pending_ += link_->to_guest;
        link_->to_guest.clear();
    }
    static std::vector<uint64> storage(65536 / sizeof(uint64));
    while (pending_.size() >= 4) {
        XDecoder length(pending_.data(), pending_.size());
        uint32 size = 0;
        if (length.Get(size, 32) != XDecoder::RESULT_VALID || size < 4 || size > GuestLink::LIMIT) return false;
        if (size > pending_.size()) break;
        // Copy it so that the decoder reads from an aligned buffer.
        std::vector<uint8> packet(pending_.begin() + 4, pending_.begin() + size);
        pending_.erase(0, size);
        XDecoder decoder(packet.data(), packet.size());
        while (decoder.Size() - decoder.Used() >= 8) {
            const size_t start = decoder.Used();
            RequiredMessageHeader header;
            TypeDescriptorField field(DT_REQUIRED_MESSAGE_HEADER, nullptr);
            if (DT_REQUIRED_MESSAGE_HEADER->Decode(&header, field, decoder) != XDecoder::RESULT_VALID) return false;
            if (!header.eType) break;
            decoder.SetUsed(start);
            std::fill(storage.begin(), storage.end(), 0);
            if (DecodeMessage(header.eType, storage.data(), static_cast<uint32>(storage.size() * sizeof(uint64)),
                              decoder) != XDecoder::RESULT_VALID) {
                std::fprintf(stderr, "guest: cannot decode message type=%d\n", static_cast<int>(header.eType));
                return false;
            }
            receive(header.eType, storage.data());
        }
    }
    return true;
}

template <class Value>
void Guest::acknowledge(const Value& value) {
    if (!value.Exists()) return;
    ACDTranslateAckMessage message{};
    message.uAckValue = value.Get();
    ++acknowledged;
    send(CMSG_ACD_TRANSLATE_ACK, &message, sizeof message);
}

void Guest::receive(int type, const void* message) {
    const XTypeDescriptor* descriptor = nullptr;
    uint32 size = 0;
    const char* label = nullptr;
    GetGameMessageTypeAndSize(static_cast<GameMessageType>(type), descriptor, size, label);
    ++received[label ? label : std::to_string(type)];
    switch (type) {
    case SMSG_QUIT: quit = true; break;
    case SMSG_GAME_SETUP:
        setup = true;
        first_tick = static_cast<const GameSetupMessage*>(message)->dwFirstHeartbeat;
        break;
    case SMSG_FINISHED_GAME_SETUP_DONE: setup_done = true; break;
    case SMSG_NEW_PLAYER: {
        const auto& added = *static_cast<const NewPlayerMessage*>(message);
        hero = added.usHeroName;
        player = added.nPlayerIndex;
        actor = static_cast<unsigned>(added.ann);
        break;
    }
    case SMSG_ACD_ENTER_KNOWN: {
        const auto& known = *static_cast<const ACDEnterKnownMessage*>(message);
        ++actors;
        if (static_cast<unsigned>(known.ann) == actor && known.tWorldLocationData.Exists()) {
            const Vector3D& at = known.tWorldLocationData.Get().transform.wp;
            placed = true;
            x = at.x, y = at.y, z = at.z;
        }
        break;
    }
    case SMSG_PLAYER_DESYNC_SNAP: ++desyncs; break;
    // The server ignores steps until the client has answered a forced position.
    case SMSG_ACD_TRANSLATE_NORMAL: acknowledge(static_cast<const ACDTranslateNormalMessage*>(message)->uAckValue); break;
    case SMSG_ACD_TRANSLATE_SNAPPED: acknowledge(static_cast<const ACDTranslateSnappedMessage*>(message)->uAckValue); break;
    case SMSG_ACD_TRANSLATE_SYNC: acknowledge(static_cast<const ACDTranslateSyncMessage*>(message)->uAckValue); break;
    }
}
