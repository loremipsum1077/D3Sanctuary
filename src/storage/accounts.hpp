#pragma once
// Local accounts in auth.db, with optional passwords. On its own PC a player
// can log in with any name (or none) and plays the first account; once friends
// may join, every login needs an account name and its password.
#include "password.hpp"
#include "storage.hpp"
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace sanctuary::storage {

struct Account {
    int64_t id = 0;
    std::string name;
    bool has_password = false;
    int64_t created = 0;
};

class Accounts {
public:
    // An empty folder keeps everything in memory, for tests.
    explicit Accounts(const fs::path& folder = {})
        : folder_(folder), auth_(folder.empty() ? fs::path() : database_path(folder, "auth")) {
        update(auth_, "auth");
    }

    // A name for an account: 1 to 32 characters, no control characters, and
    // no leading or trailing space.
    static bool valid_name(const std::string& name) {
        if (name.empty() || name.size() > 32 || name.front() == ' ' || name.back() == ' ') return false;
        for (unsigned char c : name)
            if (c < 0x20 || c == 0x7f) return false;
        return true;
    }

    std::vector<Account> list() {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement query(auth_.get(), "SELECT id, name, password IS NOT NULL, created FROM accounts ORDER BY id");
        std::vector<Account> out;
        while (query.step()) out.push_back(read(query));
        return out;
    }

    std::optional<Account> find(const std::string& name) {
        std::lock_guard<std::mutex> lock(mutex_);
        return find_locked(name);
    }

    std::optional<Account> get(int64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement query(auth_.get(), "SELECT id, name, password IS NOT NULL, created FROM accounts WHERE id = ?");
        query.bind(1, id);
        if (!query.step()) return std::nullopt;
        return read(query);
    }

    // The first account, made as "Local" when there is none yet.
    int64_t first() {
        std::lock_guard<std::mutex> lock(mutex_);
        Transaction transaction(auth_);
        Statement query(auth_.get(), "SELECT id FROM accounts ORDER BY id LIMIT 1");
        if (query.step()) return query.integer(0);
        Statement create(auth_.get(), "INSERT INTO accounts (name, created) VALUES ('Local', ?)");
        create.bind(1, now()).run();
        const auto id = sqlite3_last_insert_rowid(auth_.get());
        transaction.commit();
        return id;
    }

    // Returns the new account's id. An empty password leaves it without one.
    int64_t create(const std::string& name, const std::string& secret = {}) {
        if (!valid_name(name)) throw Error("invalid account name");
        if (!secret.empty() && !password::acceptable(secret)) throw Error("invalid password");
        const auto stored = secret.empty() ? std::string() : password::hash(secret);
        std::lock_guard<std::mutex> lock(mutex_);
        Transaction transaction(auth_);
        if (find_locked(name)) throw Error("an account with this name exists");
        Statement insert(auth_.get(), "INSERT INTO accounts (name, created, password) VALUES (?, ?, ?)");
        insert.bind(1, name).bind(2, now());
        if (stored.empty()) insert.bind_null(3);
        else insert.bind(3, stored);
        insert.run();
        const auto id = sqlite3_last_insert_rowid(auth_.get());
        transaction.commit();
        return id;
    }

    // An empty password removes it.
    void set_password(int64_t id, const std::string& secret) {
        if (!secret.empty() && !password::acceptable(secret)) throw Error("invalid password");
        const auto stored = secret.empty() ? std::string() : password::hash(secret);
        std::lock_guard<std::mutex> lock(mutex_);
        Statement change(auth_.get(), "UPDATE accounts SET password = ? WHERE id = ?");
        if (stored.empty()) change.bind_null(1);
        else change.bind(1, stored);
        change.bind(2, id).run();
        if (sqlite3_changes(auth_.get()) != 1) throw Error("no such account");
    }

    void rename(int64_t id, const std::string& name) {
        if (!valid_name(name)) throw Error("invalid account name");
        std::lock_guard<std::mutex> lock(mutex_);
        Transaction transaction(auth_);
        if (auto same = find_locked(name); same && same->id != id) throw Error("an account with this name exists");
        Statement change(auth_.get(), "UPDATE accounts SET name = ? WHERE id = ?");
        change.bind(1, name).bind(2, id).run();
        if (sqlite3_changes(auth_.get()) != 1) throw Error("no such account");
        transaction.commit();
    }

    // Deletes the account with its heroes and its shared progress.
    void remove(int64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!folder_.empty() && fs::is_regular_file(database_path(folder_, "characters"))) {
            Database characters(database_path(folder_, "characters"));
            update(characters, "characters");
            Transaction transaction(characters);
            Statement heroes(characters.get(), "DELETE FROM heroes WHERE account_id = ?");
            heroes.bind(1, id).run();
            Statement shared(characters.get(), "DELETE FROM account_saves WHERE account_id = ?");
            shared.bind(1, id).run();
            transaction.commit();
        }
        Statement account(auth_.get(), "DELETE FROM accounts WHERE id = ?");
        account.bind(1, id).run();
        if (sqlite3_changes(auth_.get()) != 1) throw Error("no such account");
    }

    // The account a login opens, or none. With `required`, the name must name
    // an account that has a password, and the password must match it. Without
    // it, an account that has a password still needs it, and any other name,
    // or none, opens the first account.
    std::optional<int64_t> login(const std::string& name, const std::string& secret, bool required) {
        std::string stored;
        std::optional<int64_t> id;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            Statement query(auth_.get(), "SELECT id, password FROM accounts WHERE name = ?");
            query.bind(1, name);
            if (query.step()) {
                id = query.integer(0);
                if (!query.null(1)) stored = query.text(1);
            }
        }
        if (id) {
            if (!stored.empty()) return password::verify(secret, stored) ? id : std::nullopt;
            return required ? std::nullopt : id;
        }
        if (required) return std::nullopt;
        return first();
    }

private:
    static Account read(const Statement& row) {
        return {row.integer(0), row.text(1), row.integer(2) != 0, row.integer(3)};
    }

    std::optional<Account> find_locked(const std::string& name) {
        Statement query(auth_.get(), "SELECT id, name, password IS NOT NULL, created FROM accounts WHERE name = ?");
        query.bind(1, name);
        if (!query.step()) return std::nullopt;
        return read(query);
    }

    fs::path folder_;
    std::mutex mutex_;
    Database auth_;
};

}  // namespace sanctuary::storage
