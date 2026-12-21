#pragma once
// Friends between local accounts (auth.db). Requests wait here until the other
// player answers, so they also reach a player who was offline.
#include "storage.hpp"
#include <mutex>
#include <optional>
#include <vector>

namespace sanctuary::storage {

struct FriendRequest {
    int64_t id = 0, inviter = 0, invitee = 0, created = 0;
};

struct Friend {
    int64_t account = 0, created = 0;
};

class Friends {
public:
    // An empty folder keeps everything in memory, for tests.
    explicit Friends(const fs::path& folder = {})
        : auth_(folder.empty() ? fs::path() : database_path(folder, "auth")) {
        update(auth_, "auth");
    }

    std::vector<Friend> of(int64_t account) {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement query(auth_.get(), "SELECT friend_id, created FROM friends WHERE account_id = ? ORDER BY friend_id");
        query.bind(1, account);
        std::vector<Friend> out;
        while (query.step()) out.push_back({query.integer(0), query.integer(1)});
        return out;
    }

    bool are_friends(int64_t a, int64_t b) {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement query(auth_.get(), "SELECT 1 FROM friends WHERE account_id = ? AND friend_id = ?");
        query.bind(1, a).bind(2, b);
        return query.step();
    }

    // A new request, or the one already waiting between the two. Empty when
    // they are friends already or it would be a request to oneself.
    std::optional<FriendRequest> request(int64_t inviter, int64_t invitee) {
        if (inviter == invitee) return std::nullopt;
        std::lock_guard<std::mutex> lock(mutex_);
        Transaction transaction(auth_);
        Statement known(auth_.get(), "SELECT 1 FROM friends WHERE account_id = ? AND friend_id = ?");
        known.bind(1, inviter).bind(2, invitee);
        if (known.step()) return std::nullopt;
        Statement insert(auth_.get(),
                         "INSERT INTO friend_requests (inviter_id, invitee_id, created) VALUES (?, ?, ?) "
                         "ON CONFLICT (inviter_id, invitee_id) DO NOTHING");
        insert.bind(1, inviter).bind(2, invitee).bind(3, now()).run();
        Statement query(auth_.get(),
                        "SELECT id, inviter_id, invitee_id, created FROM friend_requests "
                        "WHERE inviter_id = ? AND invitee_id = ?");
        query.bind(1, inviter).bind(2, invitee);
        if (!query.step()) return std::nullopt;
        FriendRequest found = read(query);
        transaction.commit();
        return found;
    }

    std::optional<FriendRequest> find(int64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement query(auth_.get(), "SELECT id, inviter_id, invitee_id, created FROM friend_requests WHERE id = ?");
        query.bind(1, id);
        if (!query.step()) return std::nullopt;
        return read(query);
    }

    // Requests sent to (received) or by (sent) this account.
    std::vector<FriendRequest> received(int64_t account) { return requests("invitee_id", account); }
    std::vector<FriendRequest> sent(int64_t account) { return requests("inviter_id", account); }

    // Removes the request and, when accepted, makes the two friends.
    std::optional<FriendRequest> answer(int64_t id, bool accept) {
        std::lock_guard<std::mutex> lock(mutex_);
        Transaction transaction(auth_);
        Statement query(auth_.get(), "SELECT id, inviter_id, invitee_id, created FROM friend_requests WHERE id = ?");
        query.bind(1, id);
        if (!query.step()) return std::nullopt;
        const FriendRequest found = read(query);
        Statement remove(auth_.get(), "DELETE FROM friend_requests WHERE id = ?");
        remove.bind(1, id).run();
        if (accept) {
            const auto when = now();
            for (const auto& [a, b] : {std::pair{found.inviter, found.invitee}, std::pair{found.invitee, found.inviter}}) {
                Statement insert(auth_.get(),
                                 "INSERT OR IGNORE INTO friends (account_id, friend_id, created) VALUES (?, ?, ?)");
                insert.bind(1, a).bind(2, b).bind(3, when).run();
            }
            // A request the other way is answered too.
            Statement other(auth_.get(), "DELETE FROM friend_requests WHERE inviter_id = ? AND invitee_id = ?");
            other.bind(1, found.invitee).bind(2, found.inviter).run();
        }
        transaction.commit();
        return found;
    }

    // True when they were friends.
    bool remove(int64_t a, int64_t b) {
        std::lock_guard<std::mutex> lock(mutex_);
        Transaction transaction(auth_);
        Statement remove(auth_.get(),
                         "DELETE FROM friends WHERE (account_id = ? AND friend_id = ?) OR (account_id = ? AND friend_id = ?)");
        remove.bind(1, a).bind(2, b).bind(3, b).bind(4, a).run();
        const bool removed = sqlite3_changes(auth_.get()) > 0;
        transaction.commit();
        return removed;
    }

private:
    std::vector<FriendRequest> requests(const char* column, int64_t account) {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::string sql =
            std::string("SELECT id, inviter_id, invitee_id, created FROM friend_requests WHERE ") + column + " = ? ORDER BY id";
        Statement query(auth_.get(), sql.c_str());
        query.bind(1, account);
        std::vector<FriendRequest> out;
        while (query.step()) out.push_back(read(query));
        return out;
    }

    static FriendRequest read(const Statement& row) {
        return {row.integer(0), row.integer(1), row.integer(2), row.integer(3)};
    }

    Database auth_;
    std::mutex mutex_;
};

}  // namespace sanctuary::storage
