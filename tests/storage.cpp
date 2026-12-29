// Synthetic tests for the SQLite saves. Fictional heroes only.
#include "storage/accounts.hpp"
#include "storage/storage.hpp"
#include <atomic>
#include <cstdio>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace sanctuary::storage;

static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

template <typename F>
static bool throws(F&& f) {
    try {
        f();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

static fs::path scratch() {
    auto root = fs::temp_directory_path() / ("d3-storage-test-" + std::to_string(std::random_device{}()));
    fs::create_directories(root);
    return root;
}

static Hero hero(int64_t account, const std::string& name, bool hardcore = false) {
    Hero h;
    h.account = account;
    h.name = name;
    h.class_gbid = 0x4fb91ee2;
    h.hardcore = hardcore;
    return h;
}

// A saved hero whose digest (field 2) holds a level (field 5, zigzag).
static std::string progress(int level, const std::string& tag = "") {
    std::string digest;
    digest += static_cast<char>(5 << 3);
    digest += static_cast<char>(level * 2);
    std::string out;
    out += static_cast<char>((1 << 3) | 2);
    out += static_cast<char>(tag.size());
    out += tag;
    out += static_cast<char>((2 << 3) | 2);
    out += static_cast<char>(digest.size());
    out += digest;
    return out;
}

static int64_t count(Database& db, const char* sql) {
    Statement query(db.get(), sql);
    return query.step() ? query.integer(0) : -1;
}

static void updater() {
    const auto root = scratch();
    const auto path = database_path(root, "characters");
    {
        Database db(path);
        update(db, "characters");
        int64_t files = 0;
        for (const auto& file : sql_files) files += std::string("characters") == file.database;
        CHECK(count(db, "SELECT count(*) FROM updates") == files);
        CHECK(count(db, "SELECT count(*) FROM heroes") == 0);
        update(db, "characters");  // Nothing new runs a second time.
        CHECK(count(db, "SELECT count(*) FROM updates") == files);
    }
    {
        // A recorded file whose text changed stops the server.
        Database db(path);
        db.exec("UPDATE updates SET hash = 'changed' WHERE name = 'base/characters/heroes.sql'");
        CHECK(throws([&] { update(db, "characters"); }));
    }
    {
        // The same text under a name that no longer exists is a rename, not a new update.
        Database db(path);
        std::string hash;
        for (const auto& file : sql_files)
            if (std::string(file.name) == "base/characters/heroes.sql") hash = file.hash;
        Statement fix(db.get(), "UPDATE updates SET hash = ?, name = 'updates/pending_characters/old.sql', "
                                "state = 'PENDING' WHERE name = 'base/characters/heroes.sql'");
        fix.bind(1, hash).run();
        update(db, "characters");  // Would fail if it ran CREATE TABLE heroes again.
        CHECK(count(db, "SELECT count(*) FROM updates WHERE name = 'base/characters/heroes.sql' AND state = 'BASE'") == 1);
        CHECK(count(db, "SELECT count(*) FROM updates WHERE name LIKE '%old.sql'") == 0);
    }
    {
        // A failed file is rolled back and stops the caller.
        Database db(fs::path{});
        db.exec("CREATE TABLE heroes (id INTEGER)");
        CHECK(throws([&] { update(db, "characters"); }));
        CHECK(count(db, "SELECT count(*) FROM updates WHERE name = 'base/characters/heroes.sql'") == 0);
    }
    fs::remove_all(root);
}

static void heroes() {
    const auto root = scratch();
    int64_t account = 0, first = 0;
    {
        Saves saves(root);
        account = saves.local_account();
        CHECK(account == saves.local_account());
        first = saves.create_hero(hero(account, "Aldric"));
        CHECK(first == 1);
        CHECK(throws([&] { saves.create_hero(hero(account, "Aldric")); }));
        CHECK(saves.create_hero(hero(account + 1, "Aldric")) == 2);  // Names are per account.
        for (size_t i = 1; i < Saves::kHeroLimit; ++i) saves.create_hero(hero(account, "Hero" + std::to_string(i)));
        CHECK(saves.heroes(account).size() == Saves::kHeroLimit);
        CHECK(throws([&] { saves.create_hero(hero(account, "OneTooMany")); }));
        CHECK(saves.heroes(account)[0].name == "Aldric");
        CHECK(saves.heroes(account)[0].progress.empty());
        CHECK(!saves.heroes(account)[0].last_played);
    }
    {
        Saves saves(root);  // Everything is still there after reopening.
        CHECK(saves.local_account() == account);
        CHECK(saves.heroes(account).size() == Saves::kHeroLimit);
        CHECK(throws([&] { saves.save_progress(999, progress(3), "A"); }));
        CHECK(throws([&] { saves.save_progress(first, "", "A"); }));
        saves.save_progress(first, progress(7, "x"), "NORMAL");
        const auto stored = saves.hero(first);
        CHECK(stored && stored->level == 7 && stored->progress == progress(7, "x") && stored->last_played);
        CHECK(saves.account_save(account, false) == "NORMAL");
        CHECK(saves.account_save(account, true).empty());
        saves.save_progress(first, "\x12\x7f", "NORMAL2");  // An unreadable digest keeps the level.
        CHECK(saves.hero(first)->level == 7);
        CHECK(saves.account_save(account, false) == "NORMAL2");
        const auto hardcore = saves.create_hero(hero(account + 1, "Cain", true));
        saves.save_progress(hardcore, progress(2), "HARDCORE");
        CHECK(saves.account_save(account + 1, true) == "HARDCORE");
        CHECK(saves.account_save(account, false) == "NORMAL2");
        // The client's options are kept for each account and kind.
        CHECK(saves.client_setting(account, "preferences").empty());
        saves.save_client_setting(account, "preferences", std::string("a\0b", 3));
        saves.save_client_setting(account, "tutorials", "t");
        saves.save_client_setting(account, "preferences", std::string("c\0d", 3));
        CHECK(saves.client_setting(account, "preferences") == std::string("c\0d", 3));
        CHECK(saves.client_setting(account, "tutorials") == "t");
        CHECK(saves.client_setting(account + 1, "preferences").empty());
        // Seasonal heroes keep their own account progress.
        Hero seasonal_hero = hero(account + 1, "Leah");
        seasonal_hero.seasonal = true;
        const auto seasonal = saves.create_hero(seasonal_hero);
        saves.save_progress(seasonal, progress(1), "SEASON");
        CHECK(saves.account_save(account + 1, false, true) == "SEASON");
        CHECK(saves.account_save(account + 1, false).empty());
        CHECK(saves.account_save(account + 1, true) == "HARDCORE");
        // Leaderboards keep each account's best score, best first.
        saves.post_score({account, 6, 3, 1, 500, 10, "A"});
        saves.post_score({account, 6, 3, 1, 400, 11, "worse"});
        saves.post_score({account + 1, 6, 3, 1, 900, 12, "B"});
        saves.post_score({account, 6, 3, 2, 50, 13, ""});
        int64_t total = 0;
        auto board = saves.board(6, 3, 1, 0, 10, total);
        CHECK(total == 2 && board.size() == 2);
        CHECK(board[0].account == account + 1 && board[0].score == 900);
        CHECK(board[1].score == 500 && board[1].metadata == "A");
        CHECK(saves.board(6, 3, 1, 1, 10, total).size() == 1);
        CHECK(saves.score_of(account, 6, 3, 2)->score == 50);
        CHECK(!saves.score_of(account, 7, 3, 1));
    }
    {
        // An interrupted write leaves nothing behind.
        {
            Database db(database_path(root, "characters"));
            db.exec("BEGIN IMMEDIATE");
            db.exec("UPDATE heroes SET name = 'Broken' WHERE id = 1");
        }  // Closed without a commit, as after a crash.
        Saves saves(root);
        CHECK(saves.hero(first)->name == "Aldric");
    }
    CHECK(saved_level(progress(12)) == 12);
    CHECK(!saved_level(""));
    CHECK(!saved_level("\x12\x05\x28"));
    fs::remove_all(root);
}

// Two servers share the files: the login server creates heroes while the game
// server saves progress.
static void sharing() {
    const auto root = scratch();
    int64_t account = 0, saved = 0;
    {
        Saves setup(root);
        account = setup.local_account();
        saved = setup.create_hero(hero(account, "Shared"));
    }
    std::atomic<int> errors{0};
    std::thread login([&] {
        try {
            Saves saves(root);
            for (int i = 0; i < 8; ++i) saves.create_hero(hero(account, "Login" + std::to_string(i)));
        } catch (const std::exception& error) {
            std::printf("login: %s\n", error.what());
            ++errors;
        }
    });
    std::thread game([&] {
        try {
            Saves saves(root);
            for (int i = 1; i <= 50; ++i) saves.save_progress(saved, progress(i % 60 + 1), "ACCOUNT" + std::to_string(i));
        } catch (const std::exception& error) {
            std::printf("game: %s\n", error.what());
            ++errors;
        }
    });
    login.join();
    game.join();
    CHECK(errors == 0);
    {
        Saves saves(root);  // Closed before the folder is removed, as Windows requires.
        CHECK(saves.heroes(account).size() == 9);
        CHECK(saves.account_save(account, false) == "ACCOUNT50");
    }
    fs::remove_all(root);
}

static void backups() {
    const auto root = scratch();
    CHECK(!has_saves(root));
    CHECK(!in_use(root));
    int64_t account = 0, id = 0;
    {
        Saves saves(root);
        account = saves.local_account();
        id = saves.create_hero(hero(account, "Before"));
        saves.save_progress(id, progress(4), "OLD");
        // A backup is consistent while a server has the files open.
        backup_saves(root, root / "backups" / "one");
        saves.save_progress(id, progress(9), "NEW");
        saves.create_hero(hero(account, "After"));
    }
    CHECK(has_saves(root / "backups" / "one"));
    {
        InUse server(root, "game");
        CHECK(server.owned());
        CHECK(in_use(root));
        CHECK(!InUse(root, "game").owned());
    }
    CHECK(!in_use(root));
    restore_saves(root / "backups" / "one", root);
    {
        Saves saves(root);
        CHECK(saves.heroes(account).size() == 1);
        CHECK(saves.hero(id)->level == 4);
        CHECK(saves.account_save(account, false) == "OLD");
    }
    fs::create_directories(root / "backups" / "broken");
    {
        std::FILE* file = std::fopen((root / "backups" / "broken" / "characters.db").string().c_str(), "wb");
        std::fputs("not a database", file);
        std::fclose(file);
    }
    CHECK(throws([&] { restore_saves(root / "backups" / "broken", root); }));
    CHECK(throws([&] { restore_saves(root / "backups" / "missing", root); }));
    CHECK(Saves(root).heroes(account).size() == 1);
    fs::remove_all(root);
}

static void accounts() {
    namespace pw = sanctuary::storage::password;
    // PBKDF2-HMAC-SHA256 test vector (RFC 7914, section 11).
    const auto key = pw::pbkdf2("passwd", "salt", 1);
    CHECK(pw::hex(key.data(), key.size()) == "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc");
    const auto stored = pw::hash("open sesame", 1000);
    CHECK(pw::verify("open sesame", stored));
    CHECK(!pw::verify("open sesamE", stored));
    CHECK(!pw::verify("open sesame", "pbkdf2-sha256$x$00$00"));
    CHECK(pw::hash("open sesame", 1000) != stored);  // A new salt each time.

    const auto root = scratch();
    {
        Accounts book(root);
        // On its own PC any login opens the first account, made on demand.
        const auto local = book.login("", "", false);
        CHECK(local && book.get(*local)->name == "Local");
        CHECK(book.login("nobody", "x", false) == local);
        // Once friends may join, an account and its password are needed.
        CHECK(!book.login("", "", true));
        CHECK(!book.login("Local", "", true));  // No password yet.
        const auto bryn = book.create("Bryn", "hunter2!");
        CHECK(book.create("Cain") > 0);
        CHECK(throws([&] { book.create("bryn"); }));  // Names ignore case.
        CHECK(throws([&] { book.create(" Bryn"); }));
        CHECK(throws([&] { book.create("Dara", "abc"); }));  // Too short.
        CHECK(book.login("Bryn", "hunter2!", true) == bryn);
        CHECK(book.login("bryn", "hunter2!", false) == bryn);
        CHECK(!book.login("Bryn", "wrong", true));
        CHECK(!book.login("Bryn", "wrong", false));  // A password is always checked.
        CHECK(!book.login("Cain", "", true));
        CHECK(book.login("Cain", "", false));
        book.set_password(bryn, "");
        CHECK(!book.find("Bryn")->has_password);
        book.set_password(bryn, "newpass");
        CHECK(book.login("Bryn", "newpass", true) == bryn);
        book.rename(bryn, "Brynn");
        CHECK(!book.find("Bryn") && book.find("Brynn"));
        CHECK(throws([&] { book.rename(bryn, "Cain"); }));
        // Deleting an account takes its heroes with it.
        Saves saves(root);
        saves.create_hero(hero(bryn, "Aldric"));
        saves.create_hero(hero(*local, "Lyra"));
        book.remove(bryn);
        CHECK(!book.get(bryn));
        CHECK(saves.heroes(bryn).empty() && saves.heroes(*local).size() == 1);
        CHECK(book.list().size() == 2);
    }
    fs::remove_all(root);
}

int main() {
    accounts();
    updater();
    heroes();
    sharing();
    backups();
    if (failures) {
        std::printf("%d storage check(s) failed\n", failures);
        return 1;
    }
    std::puts("storage: all checks passed");
    return 0;
}
