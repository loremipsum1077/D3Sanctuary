#pragma once
// What the players logged in to one login server share: who is online, their
// presence, friends, the general chat channel and parties.
//
// Each connection has an Outbox. Social puts calls for a player's client in it;
// the connection turns them into frames with its own tokens and sends them. A
// connection that handles a request holds its own lock, then Social's, then an
// outbox's, always in that order, so two players never wait on each other.
#include "../src/storage/friends.hpp"
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace bgs {

// A call to a client: listener service, method, the client object it is for
// (0 when none) and the body.
struct Push {
    uint32_t service_hash = 0, method = 0;
    uint64_t object = 0;
    std::vector<uint8_t> body;
};

class Outbox {
public:
    void put(Push push) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            queue_.push_back(std::move(push));
        }
        ready_.notify_all();
    }
    std::vector<Push> take() {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Push> out(std::make_move_iterator(queue_.begin()), std::make_move_iterator(queue_.end()));
        queue_.clear();
        return out;
    }
    // Waits until there is something to send or stop() was called; false once stopped.
    bool wait() {
        std::unique_lock<std::mutex> lock(mutex_);
        ready_.wait(lock, [&] { return stopped_ || !queue_.empty(); });
        return !stopped_;
    }
    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopped_ = true;
        }
        ready_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<Push> queue_;
    bool stopped_ = false;
};

class Social {
public:
    // A member of a channel: the account and the object its client listens on.
    struct Member {
        int64_t account = 0;
        uint64_t object = 0;
        uint32_t role = 0;
    };
    struct Channel {
        std::vector<uint8_t> state;  // ChannelState as the client last set it.
        std::vector<Member> members;
        // GameCreateParams of the game a party member last started, so the others can follow.
        std::vector<uint8_t> game_params;
        int64_t game_starter = 0;
    };
    struct PartyInvitation {
        uint64_t id = 0;
        int64_t inviter = 0, invitee = 0, party = 0;
        uint32_t service_type = 0;
        bool reserved = false, rejoin = false;
        int64_t created = 0;
    };

    // An empty folder keeps friends in memory, for tests.
    explicit Social(const std::filesystem::path& folder = {}) : friends_(folder) {}

    sanctuary::storage::Friends& friends() { return friends_; }
    std::mutex& mutex() { return mutex_; }

    // Everything below expects mutex() to be held.
    void attach(int64_t account, const std::string& battle_tag, std::shared_ptr<Outbox> outbox) {
        online_[account] = Online{battle_tag, std::move(outbox)};
    }
    void detach(int64_t account, const Outbox* outbox) {
        auto found = online_.find(account);
        if (found != online_.end() && found->second.outbox.get() == outbox) {
            online_.erase(found);
            in_game_.erase(account);
        }
    }
    // Whether the player's client says it is in a game (party member state D3.PartyMember.GameId).
    void set_in_game(int64_t account, bool in_game) {
        if (in_game) in_game_.insert(account);
        else in_game_.erase(account);
    }
    bool in_game(int64_t account) const { return in_game_.count(account) != 0; }
    bool online(int64_t account) const { return online_.count(account) != 0; }
    std::optional<std::string> battle_tag(int64_t account) const {
        auto found = online_.find(account);
        if (found == online_.end()) return std::nullopt;
        return found->second.battle_tag;
    }
    void post(int64_t account, Push push) {
        auto found = online_.find(account);
        if (found != online_.end() && found->second.outbox) found->second.outbox->put(std::move(push));
    }

    // The object a client registered for a service's notifications.
    void set_object(int64_t account, uint32_t service, uint64_t object) { objects_[{account, service}] = object; }
    uint64_t object(int64_t account, uint32_t service) const {
        auto found = objects_.find({account, service});
        return found == objects_.end() ? 0 : found->second;
    }

    // Presence: the fields last set for each entity, and who listens to which.
    struct Listener {
        int64_t account = 0;
        uint64_t object = 0;
    };
    std::map<std::string, std::vector<uint8_t>>& presence(const std::vector<uint8_t>& entity) {
        return presence_[entity];
    }
    std::vector<Listener> presence_listeners(const std::vector<uint8_t>& entity) const {
        std::vector<Listener> out;
        for (const auto& [key, value] : listeners_)
            if (value == entity) out.push_back(Listener{key.account, key.object});
        return out;
    }
    void listen(int64_t account, uint64_t object, const std::vector<uint8_t>& entity) {
        listeners_[ListenerKey{account, object}] = entity;
    }
    void unlisten(int64_t account, std::optional<uint64_t> object = std::nullopt) {
        for (auto it = listeners_.begin(); it != listeners_.end();) {
            if (it->first.account == account && (!object || it->first.object == *object)) it = listeners_.erase(it);
            else ++it;
        }
    }
    void forget_presence(const std::vector<uint8_t>& entity) { presence_.erase(entity); }

    // Channels by number: parties use the founder's account, the general chat kGeneralChat.
    static constexpr int64_t kGeneralChat = 0x7fffffff;
    Channel& channel(int64_t number) { return channels_[number]; }
    Channel* find_channel(int64_t number) {
        auto found = channels_.find(number);
        return found == channels_.end() ? nullptr : &found->second;
    }
    void erase_channel(int64_t number) { channels_.erase(number); }
    std::vector<int64_t> channels_of(int64_t account) const {
        std::vector<int64_t> out;
        for (const auto& [number, channel] : channels_)
            for (const auto& member : channel.members)
                if (member.account == account) out.push_back(number);
        return out;
    }

    uint64_t add_party_invitation(PartyInvitation invitation) {
        invitation.id = ++last_invitation_;
        party_invitations_[invitation.id] = invitation;
        return invitation.id;
    }
    std::optional<PartyInvitation> take_party_invitation(uint64_t id) {
        auto found = party_invitations_.find(id);
        if (found == party_invitations_.end()) return std::nullopt;
        auto invitation = found->second;
        party_invitations_.erase(found);
        return invitation;
    }
    std::vector<PartyInvitation> party_invitations_for(int64_t account) const {
        std::vector<PartyInvitation> out;
        for (const auto& [id, invitation] : party_invitations_)
            if (invitation.invitee == account) out.push_back(invitation);
        return out;
    }
    void drop_party_invitations(int64_t account) {
        for (auto it = party_invitations_.begin(); it != party_invitations_.end();) {
            if (it->second.inviter == account || it->second.invitee == account) it = party_invitations_.erase(it);
            else ++it;
        }
    }

private:
    struct Online {
        std::string battle_tag;
        std::shared_ptr<Outbox> outbox;
    };
    struct ListenerKey {
        int64_t account;
        uint64_t object;
        bool operator<(const ListenerKey& o) const {
            return account != o.account ? account < o.account : object < o.object;
        }
    };

    sanctuary::storage::Friends friends_;
    std::mutex mutex_;
    std::map<int64_t, Online> online_;
    std::set<int64_t> in_game_;
    std::map<std::vector<uint8_t>, std::map<std::string, std::vector<uint8_t>>> presence_;
    std::map<ListenerKey, std::vector<uint8_t>> listeners_;
    std::map<int64_t, Channel> channels_;
    std::map<uint64_t, PartyInvitation> party_invitations_;
    std::map<std::pair<int64_t, uint32_t>, uint64_t> objects_;
    uint64_t last_invitation_ = 0;
};

}  // namespace bgs
