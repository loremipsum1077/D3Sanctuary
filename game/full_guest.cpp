// The guest side of the in-memory link, the connection object for the original
// listener and the console party answers for the heroes in the game.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>
#include "full_challenge.hpp"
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
#include "X/Common/OnlineService/OnlineService.h"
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
    int slot() const { return link_->slot; }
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

// The party: up to four heroes in the one game of this process. Slot 0 leads,
// and the game resumes where its hero stopped. Without saves, slot 0 holds a
// disposable hero that exists only in this process.
struct Member {
    bool used = false;
    StoredHero stored;
    std::string store;  // The data folder its saves go to. Empty: none.
    D3::Account::SavedDefinition* account = nullptr;
    D3::Hero::SavedDefinition* hero = nullptr;
};
constexpr int kPartySize = 4;
Member party[kPartySize];
std::mutex hero_mutex;
unsigned hero_saves;

void clear(Member& member) {
    delete member.hero;
    delete member.account;
    member = Member();
}

// Build the definitions the server reads, from the save or from scratch.
void create_hero(Member& member) {
    if (member.hero) return;
    const StoredHero& stored = member.stored;
    member.account = new D3::Account::SavedDefinition;
    D3::Account::SavedDefinition* account = member.account;
    if (stored.account.empty() ||
        !account->ParseFromArray(stored.account.data(), static_cast<int>(stored.account.size()))) {
        account->Clear();
        // The game reads and writes the account's first partition, the one for this mode.
        const D3AccountPartition partition =
            stored.seasonal ? (stored.hardcore ? ACCOUNT_PARTITION_SEASON_HARDCORE : ACCOUNT_PARTITION_SEASON_NORMAL)
                            : (stored.hardcore ? ACCOUNT_PARTITION_HARDCORE : ACCOUNT_PARTITION_NORMAL);
        account->add_partitions()->set_partition_id(partition);
    }
    member.hero = new D3::Hero::SavedDefinition;
    D3::Hero::SavedDefinition* hero = member.hero;
    if (!stored.progress.empty() &&
        hero->ParseFromArray(stored.progress.data(), static_cast<int>(stored.progress.size()))) return;
    hero->Clear();
    HeroDefinition_Init(*hero);
    D3::Hero::Digest& digest = *hero->mutable_digest();
    const GBID type = stored.type ? static_cast<GBID>(stored.type) : PlayerClassToGBID(PLAYER_CLASS_BARBARIAN);
    digest.set_hero_name(stored.name.c_str());
    digest.set_gbid_class(type);
    digest.set_player_flags((stored.hardcore ? 1 : 0) | (stored.female ? 2 : 0));
    // A seasonal hero belongs to the season that is running when it first plays.
    if (stored.seasonal) digest.set_season_created(OnlineService::GetSeasonNum());
    digest.mutable_hero_id()->set_id_high(0);
    digest.mutable_hero_id()->set_id_low(stored.id);
    GBHandle handle(GB_HEROS, type);
    handle.Export(*hero->mutable_saved_attributes()->mutable_gb_handle());
}

// D3_SYNTHETIC_SEASONAL=1 checks a seasonal game without a client.
bool synthetic_seasonal() {
    const char* seasonal = std::getenv("D3_SYNTHETIC_SEASONAL");
    return seasonal && std::strcmp(seasonal, "1") == 0;
}

// A synthetic hero for the in-process guests, when no save fills the slot.
void ensure_synthetic(int slot) {
    Member& member = party[slot];
    if (member.used) return;
    member.used = true;
    member.stored = StoredHero{static_cast<uint64_t>(slot + 1), slot ? "Companion" : "Synthetic"};
    member.stored.seasonal = synthetic_seasonal();
    create_hero(member);
}

int slot_of(Console::GameNetwork::ConnectionRef connection);
}  // namespace

// The party used to know who sits behind a connection. Each connection here
// carries the slot it was given when its client named a hero.
namespace Console::Online {
GameNetwork::ConnectionRef GameGetServerPendingConnection() {
    std::lock_guard lock(pending_mutex);
    if (pending_links.empty()) return {};
    std::shared_ptr<GuestLink> link = std::move(pending_links.front());
    pending_links.pop_front();
    return GameNetwork::ConnectionRef(new MemoryConnection(std::move(link)));
}

int32 PartyFindPlayer(GameNetwork::ConnectionRef connection, int32, BOOL& primary, BOOL& guest, BOOL& local,
                      char* name, uint32 size) {
    const int slot = slot_of(connection);
    std::lock_guard lock(hero_mutex);
    if (slot < 0 || slot >= kPartySize || !party[slot].used) return -1;
    primary = TRUE;  // Every player signed in on their own computer.
    guest = FALSE;
    local = FALSE;   // A remote player gets the original movement checks.
    if (name) strcpy_s(name, size, party[slot].stored.name.c_str());
    return slot;
}

BOOL PartyGetPlayerAccountAndHero(int32 index, D3::Account::SavedDefinition* account_out,
                                  D3::Hero::SavedDefinition* hero_out) {
    std::lock_guard lock(hero_mutex);
    // The game asks for the hero it resumes with the number 255: the leader's.
    if (index == 0xff) index = 0;
    if (index < 0 || index >= kPartySize || !party[index].hero) return FALSE;
    if (account_out) *account_out = *party[index].account;
    if (hero_out) *hero_out = *party[index].hero;
    return TRUE;
}

// The original save path hands each hero back here. Keep it for the next join
// and write it to the saves.
void PartyUpdateCachedRemotePlayerAccountAndHero(int32 index, OnlineService::HeroId,
                                                 const D3::Account::SavedDefinition& account_in,
                                                 const D3::Hero::SavedDefinition& hero_in) {
    // A Challenge Rift plays a borrowed hero: nothing of it is the player's to keep.
    if (challenge_loaded()) return;
    std::lock_guard lock(hero_mutex);
    if (index < 0 || index >= kPartySize || !party[index].hero) return;
    Member& member = party[index];
    const uint32_t rewarded = member.account->digest().challenge_rift_account_data().last_challenge_reward_earned();
    *member.account = account_in;
    *member.hero = hero_in;
    // The game keeps this week only in Challenge Rifts, so an ordinary save would forget it.
    auto& challenge = *member.account->mutable_digest()->mutable_challenge_rift_account_data();
    if (challenge.last_challenge_reward_earned() < rewarded) challenge.set_last_challenge_reward_earned(rewarded);
    // The server writes the whole name buffer. Restore the stored identity.
    member.hero->mutable_digest()->set_hero_name(member.stored.name.c_str());
    member.hero->mutable_digest()->mutable_hero_id()->set_id_low(member.stored.id);
    ++hero_saves;
    if (member.store.empty()) return;
    StoredHero& stored = member.stored;
    stored.progress.resize(member.hero->ByteSize());
    stored.account.resize(member.account->ByteSize());
    const bool ok =
        member.hero->SerializeToArray(stored.progress.data(), static_cast<int>(stored.progress.size())) &&
        member.account->SerializeToArray(stored.account.data(), static_cast<int>(stored.account.size())) &&
        write_stored_hero(member.store, stored);
    std::printf("heroes: id=%llu level=%d saved=%d\n", static_cast<unsigned long long>(stored.id),
                member.hero->digest().level(), ok);
    std::fflush(stdout);
}

BOOL PartyIsPlayerAndHeroStillPresent(int32 index, OnlineService::HeroId) {
    std::lock_guard lock(hero_mutex);
    return index >= 0 && index < kPartySize && party[index].used;
}
}  // namespace Console::Online

namespace {
int slot_of(Console::GameNetwork::ConnectionRef connection) {
    Console::GameNetwork::Connection* base = connection;
    return base ? static_cast<MemoryConnection*>(base)->slot() : -1;
}
}  // namespace

unsigned guest_hero_saves() {
    std::lock_guard lock(hero_mutex);
    return hero_saves;
}

void queue_link(std::shared_ptr<GuestLink> link) {
    {
        std::lock_guard lock(hero_mutex);
        if (link->slot < 0) link->slot = 0;
        ensure_synthetic(link->slot);
    }
    std::lock_guard lock(pending_mutex);
    pending_links.push_back(std::move(link));
}

int join_party(const std::string& store, unsigned long long id, std::string& why) {
    StoredHero found;
    if (!read_stored_hero(store, id, found)) {
        why = "unknown hero";
        return -1;
    }
    std::lock_guard lock(hero_mutex);
    int free = -1;
    for (int slot = kPartySize - 1; slot >= 0; --slot) {
        const Member& member = party[slot];
        if (!member.used) {
            free = slot;
            continue;
        }
        if (member.stored.id == found.id) {
            why = "this hero is already in the game";
            return -1;
        }
        // The game's mode follows its first hero; the original refuses a mix.
        if (member.stored.hardcore != found.hardcore) {
            why = found.hardcore ? "a hardcore hero cannot join a normal game" : "only hardcore heroes can join this game";
            return -1;
        }
        if (member.stored.seasonal != found.seasonal) {
            why = found.seasonal ? "a seasonal hero cannot join a non-seasonal game"
                                 : "only seasonal heroes can join this game";
            return -1;
        }
    }
    if (free < 0) {
        why = "the game is full";
        return -1;
    }
    Member& member = party[free];
    member.used = true;
    member.stored = std::move(found);
    member.store = store;
    create_hero(member);
    return free;
}

void leave_party(int slot) {
    std::lock_guard lock(hero_mutex);
    if (slot >= 0 && slot < kPartySize) clear(party[slot]);
}

bool challenge_reward_due(int index, uint32_t number) {
    std::lock_guard lock(hero_mutex);
    return index >= 0 && index < kPartySize && party[index].account &&
           party[index].account->digest().challenge_rift_account_data().last_challenge_reward_earned() < number;
}

void challenge_reward_given(int index, uint32_t number) {
    std::lock_guard lock(hero_mutex);
    if (index < 0 || index >= kPartySize || !party[index].account) return;
    party[index].account->mutable_digest()->mutable_challenge_rift_account_data()->set_last_challenge_reward_earned(number);
}

int party_count() {
    std::lock_guard lock(hero_mutex);
    return static_cast<int>(std::count_if(std::begin(party), std::end(party), [](const Member& m) { return m.used; }));
}

bool select_hero(const std::string& store, unsigned long long id) {
    for (int slot = 0; slot < kPartySize; ++slot) leave_party(slot);
    std::string why;
    return join_party(store, id, why) == 0;
}

bool hero_is_hardcore() {
    std::lock_guard lock(hero_mutex);
    for (const Member& member : party)
        if (member.used) return member.stored.hardcore;
    return false;
}

bool hero_is_seasonal() {
    std::lock_guard lock(hero_mutex);
    for (const Member& member : party)
        if (member.used) return member.stored.seasonal;
    // The check creates its game before its synthetic heroes join.
    return synthetic_seasonal();
}

Guest::~Guest() { drop(); }

void Guest::connect(int slot) {
    drop();
    *this = Guest();
    link_ = std::make_shared<GuestLink>();
    link_->slot = slot;
    queue_link(link_);
    std::lock_guard lock(hero_mutex);
    name_ = party[slot].stored.name;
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
        const std::string name = added.usHeroName;
        players.insert(name);
        if (!name_.empty() && name != name_) break;  // Someone else in the game.
        hero = name;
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
