#pragma once
// Local saves in SQLite, in the server's data folder:
//
//   auth.db        local accounts
//   characters.db  heroes, their saved progress and each account's shared progress
//
// Each process that opens a database first brings it up to date from the SQL
// files in the repository's sql folder, which the build writes into
// sql_files.hpp. See docs/DATABASES.md.
#include "../lock.hpp"
#include "sql_files.hpp"
#include "sqlite3.h"
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace sanctuary::storage {

namespace fs = std::filesystem;

class Error : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

inline std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

class Statement {
public:
    Statement(sqlite3* db, const char* sql) : db_(db) {
        if (sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK)
            throw Error(std::string("cannot prepare a query: ") + sqlite3_errmsg(db));
    }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    ~Statement() { sqlite3_finalize(stmt_); }

    Statement& bind(int index, int64_t value) { return check(sqlite3_bind_int64(stmt_, index, value)); }
    Statement& bind(int index, const std::string& text) {
        return check(sqlite3_bind_text(stmt_, index, text.data(), static_cast<int>(text.size()), SQLITE_TRANSIENT));
    }
    Statement& bind_blob(int index, const std::string& data) {
        return check(sqlite3_bind_blob(stmt_, index, data.data(), static_cast<int>(data.size()), SQLITE_TRANSIENT));
    }
    Statement& bind_null(int index) { return check(sqlite3_bind_null(stmt_, index)); }

    // True while there is a row to read.
    bool step() {
        const int result = sqlite3_step(stmt_);
        if (result == SQLITE_ROW) return true;
        if (result == SQLITE_DONE) return false;
        throw Error(std::string("query failed: ") + sqlite3_errmsg(db_));
    }
    void run() {
        while (step()) {}
    }

    bool null(int column) const { return sqlite3_column_type(stmt_, column) == SQLITE_NULL; }
    int64_t integer(int column) const { return sqlite3_column_int64(stmt_, column); }
    std::string text(int column) const {
        const auto* data = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, column));
        return data ? std::string(data, static_cast<size_t>(sqlite3_column_bytes(stmt_, column))) : std::string();
    }
    std::string blob(int column) const {
        const auto* data = static_cast<const char*>(sqlite3_column_blob(stmt_, column));
        return data ? std::string(data, static_cast<size_t>(sqlite3_column_bytes(stmt_, column))) : std::string();
    }

private:
    Statement& check(int result) {
        if (result != SQLITE_OK) throw Error(std::string("cannot bind a value: ") + sqlite3_errmsg(db_));
        return *this;
    }

    sqlite3* db_;
    sqlite3_stmt* stmt_ = nullptr;
};

class Database {
public:
    // An empty path opens a private database in memory.
    explicit Database(const fs::path& path, bool read_only = false) {
        const auto name = path.empty() ? std::string(":memory:") : utf8(path);
        const int flags = read_only ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
        if (sqlite3_open_v2(name.c_str(), &db_, flags | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
            const std::string message = db_ ? sqlite3_errmsg(db_) : "out of memory";
            sqlite3_close(db_);
            throw Error("cannot open a database: " + message);
        }
        sqlite3_busy_timeout(db_, 10000);
        sqlite3_extended_result_codes(db_, 1);
        exec("PRAGMA foreign_keys = ON");
        if (!path.empty() && !read_only) {
            // Several processes share the files. WAL lets them read while one writes.
            Statement(db_, "PRAGMA journal_mode = WAL").run();
            exec("PRAGMA synchronous = NORMAL");
        }
    }
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    ~Database() { sqlite3_close_v2(db_); }

    sqlite3* get() const { return db_; }

    void exec(const char* sql) {
        char* message = nullptr;
        if (sqlite3_exec(db_, sql, nullptr, nullptr, &message) != SQLITE_OK) {
            const std::string text = message ? message : sqlite3_errmsg(db_);
            sqlite3_free(message);
            throw Error(text);
        }
    }

private:
    sqlite3* db_ = nullptr;
};

// Commits on commit(), rolls back otherwise. IMMEDIATE takes the write lock at
// once, so two processes never both read and then both write.
class Transaction {
public:
    explicit Transaction(Database& db) : db_(db) { db_.exec("BEGIN IMMEDIATE"); }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ~Transaction() {
        if (open_) sqlite3_exec(db_.get(), "ROLLBACK", nullptr, nullptr, nullptr);
    }
    void commit() {
        db_.exec("COMMIT");
        open_ = false;
    }

private:
    Database& db_;
    bool open_ = true;
};

inline int64_t now() { return static_cast<int64_t>(std::time(nullptr)); }

// Apply every SQL file of this database that it has not run yet, each in its own
// transaction, and record it in the updates table. A file that fails stops the
// caller. A recorded file whose text has changed stops it too: merged files never
// change, so add a new update instead.
inline void update(Database& db, const std::string& database) {
    db.exec("CREATE TABLE IF NOT EXISTS updates (name TEXT PRIMARY KEY, hash TEXT NOT NULL, "
            "state TEXT NOT NULL, applied INTEGER NOT NULL, milliseconds INTEGER NOT NULL)");
    auto known = [&](const std::string& name) {
        for (const auto& file : sql_files)
            if (database == file.database && name == file.name) return true;
        return false;
    };
    for (const auto& file : sql_files) {
        if (database != file.database) continue;
        Transaction transaction(db);
        Statement recorded(db.get(), "SELECT hash FROM updates WHERE name = ?");
        recorded.bind(1, std::string(file.name));
        if (recorded.step()) {
            if (recorded.text(0) != file.hash)
                throw Error(std::string("the recorded update ") + file.name +
                            " has changed. Put it back and add a new update instead");
            continue;
        }
        // The same text under a new name, whose old file is gone, is a renamed
        // update: a pending file that became a dated one when it was merged.
        std::optional<std::string> renamed;
        Statement same(db.get(), "SELECT name FROM updates WHERE hash = ? ORDER BY name");
        same.bind(1, std::string(file.hash));
        while (!renamed && same.step())
            if (!known(same.text(0))) renamed = same.text(0);
        if (renamed) {
            Statement rename(db.get(), "UPDATE updates SET name = ?, state = ? WHERE name = ?");
            rename.bind(1, std::string(file.name)).bind(2, std::string(file.state)).bind(3, *renamed).run();
            transaction.commit();
            continue;
        }
        const auto start = std::chrono::steady_clock::now();
        try {
            db.exec(file.text);
        } catch (const Error& error) {
            throw Error(std::string("update ") + file.name + " failed: " + error.what());
        }
        const auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        Statement record(db.get(), "INSERT INTO updates (name, hash, state, applied, milliseconds) "
                                   "VALUES (?, ?, ?, ?, ?)");
        record.bind(1, std::string(file.name)).bind(2, std::string(file.hash))
            .bind(3, std::string(file.state)).bind(4, now()).bind(5, static_cast<int64_t>(spent)).run();
        transaction.commit();
    }
}

inline const char* const kDatabases[] = {"auth", "characters"};

inline fs::path database_path(const fs::path& folder, const std::string& name) {
    return folder / (name + ".db");
}

// The saved digest is field 2 of a saved hero, and its level is field 5, a
// zigzag-encoded sint32. The console and PC formats share these numbers.
inline std::optional<int64_t> saved_level(const std::string& progress) {
    struct Reader {
        const unsigned char* at;
        const unsigned char* end;
        bool varint(uint64_t& value) {
            value = 0;
            for (int shift = 0; shift < 64 && at < end; shift += 7) {
                const unsigned char byte = *at++;
                value |= static_cast<uint64_t>(byte & 0x7f) << shift;
                if (!(byte & 0x80)) return true;
            }
            return false;
        }
        bool skip(uint64_t type) {
            uint64_t size = 0;
            switch (type) {
            case 0: return varint(size);
            case 1: size = 8; break;
            case 2: if (!varint(size)) return false; break;
            case 5: size = 4; break;
            default: return false;
            }
            if (size > static_cast<uint64_t>(end - at)) return false;
            at += size;
            return true;
        }
    };
    auto find = [](Reader in, uint64_t wanted, uint64_t wanted_type, Reader& field) {
        uint64_t tag = 0;
        while (in.at < in.end && in.varint(tag)) {
            if (tag >> 3 == wanted && (tag & 7) == wanted_type) {
                field = in;
                return true;
            }
            if (!in.skip(tag & 7)) return false;
        }
        return false;
    };
    const auto* data = reinterpret_cast<const unsigned char*>(progress.data());
    Reader digest{nullptr, nullptr}, level{nullptr, nullptr};
    uint64_t size = 0, value = 0;
    if (!find(Reader{data, data + progress.size()}, 2, 2, digest) || !digest.varint(size) ||
        size > static_cast<uint64_t>(digest.end - digest.at))
        return std::nullopt;
    digest.end = digest.at + size;
    if (!find(digest, 5, 0, level) || !level.varint(value)) return std::nullopt;
    const auto decoded = static_cast<int64_t>(value >> 1) ^ -static_cast<int64_t>(value & 1);
    if (decoded < 1 || decoded > 1000) return std::nullopt;
    return decoded;
}

struct Hero {
    int64_t id = 0;
    int64_t account = 0;
    std::string name;
    uint32_t class_gbid = 0;
    bool hardcore = false, female = false, seasonal = false, solo = false;
    int64_t level = 1;
    int64_t created = 0;
    std::optional<int64_t> last_played;
    std::string progress;  // Empty until the game server first saves the hero.
};

// Accounts and heroes for one data folder. An empty folder keeps everything in
// memory, for tests. Safe to share between threads.
class Saves {
public:
    static constexpr size_t kHeroLimit = 15;  // Hero slots on the character screen (kContentLicenses in bgs/bgs.hpp).

    explicit Saves(const fs::path& folder = {})
        : auth_(folder.empty() ? fs::path() : database_path(folder, "auth")),
          characters_(folder.empty() ? fs::path() : database_path(folder, "characters")) {
        update(auth_, "auth");
        update(characters_, "characters");
    }

    // The account that local play uses until accounts can be chosen at login.
    int64_t local_account() {
        std::lock_guard<std::mutex> lock(mutex_);
        Transaction transaction(auth_);
        Statement first(auth_.get(), "SELECT id FROM accounts ORDER BY id LIMIT 1");
        if (first.step()) return first.integer(0);
        Statement create(auth_.get(), "INSERT INTO accounts (name, created) VALUES ('Local', ?)");
        create.bind(1, now()).run();
        const auto id = sqlite3_last_insert_rowid(auth_.get());
        transaction.commit();
        return id;
    }

    std::vector<Hero> heroes(int64_t account, bool progress = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::string sql = std::string(progress ? kSelectWithProgress : kSelect) +
                                " WHERE account_id = ? ORDER BY id";
        Statement query(characters_.get(), sql.c_str());
        query.bind(1, account);
        std::vector<Hero> result;
        while (query.step()) result.push_back(read(query, progress));
        return result;
    }

    std::optional<Hero> hero(int64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::string sql = std::string(kSelectWithProgress) + " WHERE id = ?";
        Statement query(characters_.get(), sql.c_str());
        query.bind(1, id);
        if (!query.step()) return std::nullopt;
        return read(query, true);
    }

    // Returns the new hero's id. Refuses a duplicate name or a full account.
    int64_t create_hero(const Hero& hero) {
        std::lock_guard<std::mutex> lock(mutex_);
        Transaction transaction(characters_);
        Statement count(characters_.get(), "SELECT count(*) FROM heroes WHERE account_id = ?");
        count.bind(1, hero.account);
        if (!count.step() || count.integer(0) >= static_cast<int64_t>(kHeroLimit))
            throw Error("the account has no free hero slot");
        Statement same(characters_.get(), "SELECT 1 FROM heroes WHERE account_id = ? AND name = ?");
        same.bind(1, hero.account).bind(2, hero.name);
        if (same.step()) throw Error("the account already has a hero with this name");
        Statement insert(characters_.get(),
            "INSERT INTO heroes (account_id, name, class_gbid, hardcore, female, seasonal, solo, level, created) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, 1, ?)");
        insert.bind(1, hero.account).bind(2, hero.name).bind(3, static_cast<int64_t>(hero.class_gbid))
            .bind(4, hero.hardcore).bind(5, hero.female).bind(6, hero.seasonal).bind(7, hero.solo)
            .bind(8, now()).run();
        const auto id = sqlite3_last_insert_rowid(characters_.get());
        transaction.commit();
        return id;
    }

    // The saved account definition for normal or hardcore, seasonal or
    // non-seasonal heroes, empty if none.
    std::string account_save(int64_t account, bool hardcore, bool seasonal = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement query(characters_.get(),
            "SELECT data FROM account_saves WHERE account_id = ? AND hardcore = ? AND seasonal = ?");
        query.bind(1, account).bind(2, hardcore).bind(3, seasonal);
        return query.step() ? query.blob(0) : std::string();
    }

    // Store a hero's progress and its account's shared progress together, so a
    // crash can never keep one without the other.
    void save_progress(int64_t hero, const std::string& progress, const std::string& account) {
        if (progress.empty() || account.empty()) throw Error("an empty save");
        std::lock_guard<std::mutex> lock(mutex_);
        Transaction transaction(characters_);
        Statement owner(characters_.get(), "SELECT account_id, hardcore, seasonal FROM heroes WHERE id = ?");
        owner.bind(1, hero);
        if (!owner.step()) throw Error("no such hero");
        const auto account_id = owner.integer(0);
        const bool hardcore = owner.integer(1) != 0;
        const bool seasonal = owner.integer(2) != 0;
        const auto stamp = now();
        Statement update_hero(characters_.get(),
            "UPDATE heroes SET progress = ?, level = coalesce(?, level), last_played = ? WHERE id = ?");
        update_hero.bind_blob(1, progress);
        if (const auto level = saved_level(progress)) update_hero.bind(2, *level);
        else update_hero.bind_null(2);
        update_hero.bind(3, stamp).bind(4, hero).run();
        Statement shared(characters_.get(),
            "INSERT INTO account_saves (account_id, hardcore, seasonal, data, saved) VALUES (?, ?, ?, ?, ?) "
            "ON CONFLICT (account_id, hardcore, seasonal) DO UPDATE SET data = excluded.data, saved = excluded.saved");
        shared.bind(1, account_id).bind(2, hardcore).bind(3, seasonal).bind_blob(4, account).bind(5, stamp).run();
        transaction.commit();
    }

    // Something the client keeps on the server for an account, empty if none.
    std::string client_setting(int64_t account, const std::string& kind) {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement query(characters_.get(), "SELECT data FROM client_settings WHERE account_id = ? AND kind = ?");
        query.bind(1, account).bind(2, kind);
        return query.step() ? query.blob(0) : std::string();
    }

    void save_client_setting(int64_t account, const std::string& kind, const std::string& data) {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement upsert(characters_.get(),
            "INSERT INTO client_settings (account_id, kind, data, saved) VALUES (?, ?, ?, ?) "
            "ON CONFLICT (account_id, kind) DO UPDATE SET data = excluded.data, saved = excluded.saved");
        upsert.bind(1, account).bind(2, kind).bind_blob(3, data).bind(4, now()).run();
    }

    // One account's score on one board.
    struct Score {
        int64_t account = 0, leaderboard = 0, scope = 0, partition = 0;
        uint64_t score = 0, timestamp = 0;
        std::string metadata;
    };

    // Keep the better of the stored score and this one (a higher score ranks higher).
    void post_score(const Score& posted) {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement upsert(characters_.get(),
            "INSERT INTO leaderboard_scores (account_id, leaderboard_id, scope_id, partition_id, score, timestamp, metadata) "
            "VALUES (?, ?, ?, ?, ?, ?, ?) ON CONFLICT (account_id, leaderboard_id, scope_id, partition_id) DO UPDATE SET "
            "score = excluded.score, timestamp = excluded.timestamp, metadata = excluded.metadata "
            "WHERE excluded.score > leaderboard_scores.score");
        upsert.bind(1, posted.account).bind(2, posted.leaderboard).bind(3, posted.scope).bind(4, posted.partition)
            .bind(5, static_cast<int64_t>(posted.score)).bind(6, static_cast<int64_t>(posted.timestamp))
            .bind_blob(7, posted.metadata).run();
    }

    // A board, best first. `total` is the number of scores on it.
    std::vector<Score> board(int64_t leaderboard, int64_t scope, int64_t partition, int64_t offset, int64_t limit,
                             int64_t& total) {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement count(characters_.get(),
            "SELECT count(*) FROM leaderboard_scores WHERE leaderboard_id = ? AND scope_id = ? AND partition_id = ?");
        count.bind(1, leaderboard).bind(2, scope).bind(3, partition);
        total = count.step() ? count.integer(0) : 0;
        Statement query(characters_.get(),
            "SELECT account_id, score, timestamp, metadata FROM leaderboard_scores "
            "WHERE leaderboard_id = ? AND scope_id = ? AND partition_id = ? "
            "ORDER BY score DESC, timestamp ASC LIMIT ? OFFSET ?");
        query.bind(1, leaderboard).bind(2, scope).bind(3, partition).bind(4, limit).bind(5, offset);
        std::vector<Score> out;
        while (query.step()) {
            Score score{query.integer(0), leaderboard, scope, partition, static_cast<uint64_t>(query.integer(1)),
                        static_cast<uint64_t>(query.integer(2)), query.blob(3)};
            out.push_back(std::move(score));
        }
        return out;
    }

    // One account's score on a board, if it has one.
    std::optional<Score> score_of(int64_t account, int64_t leaderboard, int64_t scope, int64_t partition) {
        std::lock_guard<std::mutex> lock(mutex_);
        Statement query(characters_.get(),
            "SELECT score, timestamp, metadata FROM leaderboard_scores "
            "WHERE account_id = ? AND leaderboard_id = ? AND scope_id = ? AND partition_id = ?");
        query.bind(1, account).bind(2, leaderboard).bind(3, scope).bind(4, partition);
        if (!query.step()) return std::nullopt;
        return Score{account, leaderboard, scope, partition, static_cast<uint64_t>(query.integer(0)),
                     static_cast<uint64_t>(query.integer(1)), query.blob(2)};
    }

private:
    static constexpr const char* kSelect =
        "SELECT id, account_id, name, class_gbid, hardcore, female, seasonal, solo, level, created, "
        "last_played FROM heroes";
    static constexpr const char* kSelectWithProgress =
        "SELECT id, account_id, name, class_gbid, hardcore, female, seasonal, solo, level, created, "
        "last_played, progress FROM heroes";

    static Hero read(const Statement& row, bool progress) {
        Hero hero;
        hero.id = row.integer(0);
        hero.account = row.integer(1);
        hero.name = row.text(2);
        hero.class_gbid = static_cast<uint32_t>(row.integer(3));
        hero.hardcore = row.integer(4) != 0;
        hero.female = row.integer(5) != 0;
        hero.seasonal = row.integer(6) != 0;
        hero.solo = row.integer(7) != 0;
        hero.level = row.integer(8);
        hero.created = row.integer(9);
        if (!row.null(10)) hero.last_played = row.integer(10);
        if (progress) hero.progress = row.blob(11);
        return hero;
    }

    std::mutex mutex_;
    Database auth_;
    Database characters_;
};

// A server holds one of these while it has the saves open, so that a restore
// can tell that the saves are in use. The OS releases it even after a crash.
class InUse {
public:
    InUse(const fs::path& folder, const std::string& name)
        : lock_((fs::create_directories(folder / "in-use"), folder / "in-use" / (name + ".lock"))) {}
    bool owned() const { return lock_.owned(); }

private:
    InstanceLock lock_;
};

inline bool in_use(const fs::path& folder) {
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder / "in-use", error)) {
        if (entry.path().extension() != ".lock") continue;
        if (!InstanceLock(entry.path()).owned()) return true;
    }
    return false;
}

inline bool has_saves(const fs::path& folder) {
    for (const char* name : kDatabases)
        if (fs::is_regular_file(database_path(folder, name))) return true;
    return false;
}

// Copy one database with SQLite's online backup, which gives a consistent copy
// even while another process writes to the source.
inline void copy_database(const fs::path& from, const fs::path& to) {
    Database source(from, true);
    Database target(to);
    sqlite3_backup* backup = sqlite3_backup_init(target.get(), "main", source.get(), "main");
    if (!backup) throw Error(std::string("cannot start a backup: ") + sqlite3_errmsg(target.get()));
    int result;
    while ((result = sqlite3_backup_step(backup, 256)) == SQLITE_OK || result == SQLITE_BUSY ||
           result == SQLITE_LOCKED)
        if (result != SQLITE_OK) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    sqlite3_backup_finish(backup);
    if (result != SQLITE_DONE) throw Error(std::string("backup failed: ") + sqlite3_errmsg(target.get()));
}

// Check that a file is an intact database made by this server.
inline void check_database(const fs::path& path) {
    Database db(path, true);
    Statement check(db.get(), "PRAGMA quick_check");
    if (!check.step() || check.text(0) != "ok") throw Error("a damaged database");
    Statement updates(db.get(), "SELECT count(*) FROM updates");
    if (!updates.step() || updates.integer(0) == 0) throw Error("not a server database");
}

// Copy every database of the folder into a new folder.
inline void backup_saves(const fs::path& folder, const fs::path& target) {
    fs::create_directories(target);
    for (const char* name : kDatabases) {
        const auto source = database_path(folder, name);
        if (fs::is_regular_file(source)) copy_database(source, database_path(target, name));
    }
}

// Replace the folder's databases with the ones in a backup. The caller makes
// sure that no server has them open.
inline void restore_saves(const fs::path& backup, const fs::path& folder) {
    bool any = false;
    for (const char* name : kDatabases) {
        const auto source = database_path(backup, name);
        if (!fs::is_regular_file(source)) continue;
        check_database(source);
        any = true;
    }
    if (!any) throw Error("the backup holds no databases");
    for (const char* name : kDatabases) {
        const auto source = database_path(backup, name);
        if (fs::is_regular_file(source)) copy_database(source, database_path(folder, name));
    }
}

}  // namespace sanctuary::storage
