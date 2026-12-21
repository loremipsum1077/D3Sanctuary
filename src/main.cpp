#include "lock.hpp"
#include "play/bugreport.hpp"
#include "gateway/serve.hpp"
#include "tls/schannel.hpp"
#include "../bgs/server.hpp"
#include "storage/accounts.hpp"
#include "play/settings.hpp"
#include "storage/storage.hpp"
#include "definitions/registry.hpp"
#include "world.hpp"
#include <chrono>
#include <ctime>
#include <csignal>
#include <fstream>
#include <atomic>
#include <iostream>
#include <optional>
#include <string>
#include <thread>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {
volatile std::sig_atomic_t interrupted = 0;
void request_stop(int) { interrupted = 1; }

struct SimulationResult {
    sanctuary::Tick ticks;
    std::size_t moves;
    sanctuary::Cell final_cell;
    std::size_t players;
    std::size_t rejected = 0;
};

// Only catalog identifiers are exposed. Reject path-like or non-identifier
// values from legacy manifests rather than printing arbitrary local text.
std::string identifier(const std::string& value, bool key = false) {
    auto slash = value.find('/');
    if (key && (slash == 0 || slash == std::string::npos || value.find('/', slash + 1) != std::string::npos))
        return {};
    auto allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-";
    if (value.find_first_not_of(std::string(allowed) + (key ? "/@" : "")) != std::string::npos) return {};
    return value;
}

void print_issues(const sanctuary::definitions::Coverage& report) {
    std::cout << R"(,"blocked":)" << report.blocked << R"(,"unsupported":)" << report.unsupported
              << R"(,"inactive":)" << report.inactive << R"(,"issues":[)";
    bool first = true;
    for (const auto& issue : report.issues) {
        if (!first) std::cout << ',';
        first = false;
        std::cout << R"({"record":")" << identifier(issue.record, true)
                  << R"(","owner":")" << identifier(issue.owner)
                  << R"(","custom":)" << (issue.custom ? "true" : "false")
                  << R"(,"status":")" << status_name(issue.status)
                  << R"(","dependency":")" << identifier(issue.dependency, true)
                  << R"(","reason":")" << issue.reason << R"("})";
    }
    std::cout << ']';
}
struct Output {
    bool json = false;
    std::size_t bytes = 0, providers = 0;
    sanctuary::data::Counts counts;
    sanctuary::definitions::Coverage coverage;
    std::optional<sanctuary::definitions::Definition> definition;
    bool validate = false;
    std::string command = "unknown";
    std::string backup;  // The backup that backup made or restore used.
    std::string service; // The program a play failure belongs to.
    std::string bug_report; // The file name that bugreport wrote.
    std::string heroes;     // The accounts array that heroes lists, already JSON.
    int64_t account_id = 0; // The account an account command changed.
    std::string settings;   // The settings array that settings lists, already JSON.

    int report(const char* code, int result, const char* state = "unknown",
               const SimulationResult* run = nullptr) const {
        if (json) {
            std::cout << "{\"schema\":1,\"version\":\"" D3_VERSION "\",\"command\":\""
                      << command << "\",\"ok\":" << (result == 0 ? "true" : "false")
                      << ",\"code\":\"" << code << "\",\"state\":\"" << state
                      << "\",\"playable\":false";
            if (command == "data" || (command == "start" && result == 0))
                std::cout << R"(,"indexed":)" << counts.indexed << R"(,"missing":)" << counts.missing
                          << R"(,"loose":)" << counts.loose << R"(,"custom":)" << counts.custom
                          << R"(,"providers":)" << providers << R"(,"bytes":)" << bytes;
            if (definition || validate)
                std::cout << R"(,"checked":)" << coverage.checked << R"(,"available":)" << coverage.available
                          << R"(,"parsed":)" << coverage.parsed << R"(,"usable":)" << coverage.usable
                          << R"(,"invalid":)" << coverage.invalid;
            if (definition || validate) print_issues(coverage);
            if (definition)
                std::cout << R"(,"definitionStatus":")" << status_name(definition->status) << '"'
                          << R"(,"definition":")" << definition->type() << R"(","rows":)" << definition->rows()
                          << R"(,"references":)" << definition->references.size()
                          << R"(,"unresolved":)" << definition->unresolved.size();
            if (command == "doctor")
                std::cout << R"(,"nativeData":true,"capabilities":{"synthetic":true,"retail":false,"nsd3recomp":false,"saves":true,"play":true})";
            if (!backup.empty()) std::cout << R"(,"backup":")" << backup << '"';
            if (!service.empty()) std::cout << R"(,"service":")" << service << '"';
            if (!bug_report.empty()) std::cout << R"(,"report":")" << bug_report << '"';
            if (command == "heroes" && result == 0) std::cout << R"(,"accounts":)" << heroes;
            if (command == "settings" && result == 0) std::cout << R"(,"settings":)" << settings;
            if (account_id) std::cout << R"(,"accountId":)" << account_id;
            if (run)
                std::cout << ",\"ticks\":" << run->ticks << ",\"players\":" << run->players
                          << ",\"moves\":" << run->moves << ",\"rejected\":" << run->rejected
                          << ",\"finalCell\":[" << run->final_cell.x
                          << "," << run->final_cell.y << "]";
            std::cout << "}" << std::endl;
        } else {
            std::cout << command << ": " << code << " (" << state << ")";
            if (command == "data" || (command == "start" && result == 0))
                std::cout << " indexed=" << counts.indexed << " missing=" << counts.missing
                          << " loose=" << counts.loose << " custom=" << counts.custom << " bytes=" << bytes;
            if (definition || validate)
                std::cout << " checked=" << coverage.checked << " available=" << coverage.available
                          << " parsed=" << coverage.parsed << " usable=" << coverage.usable
                          << " invalid=" << coverage.invalid;
            if (!backup.empty()) std::cout << " backup=" << backup;
            if (!service.empty()) std::cout << " service=" << service;
            if (!bug_report.empty()) std::cout << " report=" << bug_report;
            if (definition)
                std::cout << " definition=" << definition->type() << " rows=" << definition->rows()
                          << " unresolved=" << definition->unresolved.size();
            if (run)
                std::cout << " ticks=" << run->ticks << " players=" << run->players
                          << " moves=" << run->moves << " rejected=" << run->rejected
                          << " finalCell=(" << run->final_cell.x << "," << run->final_cell.y << ")";
            std::cout << std::endl;
        }
        return result;
    }

    // A progress line from play. The terminal line is still report().
    void event(const std::string& fields, const std::string& text) const {
        if (json)
            std::cout << "{\"schema\":1,\"version\":\"" D3_VERSION "\",\"command\":\"" << command << "\","
                      << fields << ",\"text\":\"" << escape(text) << "\"}" << std::endl;
        else
            std::cout << command << ": " << text << std::endl;
    }

    static std::string escape(const std::string& text) {
        std::string out;
        for (char c : text) {
            if (c == '"' || c == '\\') out += '\\';
            if (static_cast<unsigned char>(c) < 0x20) continue;
            out += c;
        }
        return out;
    }
};

int finish(const Output& out, sanctuary::World& world, const SimulationResult& run) {
    world.stop();
    if (world.running() || world.entities() || world.players() || world.pending())
        return out.report("shutdown_failed", 6);
    return out.report("simulation_complete", 0, "stopped", &run);
}

int simulate_walk(const Output& out) {
    using Result = sanctuary::MoveResult;
    struct Input {
        sanctuary::Cell delta;
        Result expected;
    };
    constexpr Input route[] = {
        {{1, 0}, Result::wall}, {{2, 0}, Result::invalid_step},
        {{0, 1}, Result::moved}, {{1, 0}, Result::wall},
        {{0, 1}, Result::moved}, {{1, 0}, Result::moved},
        {{1, 0}, Result::moved}, {{0, -1}, Result::moved},
        {{0, -1}, Result::moved}, {{1, 0}, Result::occupied},
        {{0, -1}, Result::moved}, {{0, -1}, Result::outside}
    };
    sanctuary::World world;
    if (!world.load({6, 5, {{2, 1}, {2, 2}}})) return out.report("scene_failed", 6);
    const auto player = world.spawn_player({1, 1});
    if (!player || !world.spawn({4, 1})) return out.report("spawn_failed", 6);
    std::size_t moves = 0, rejected = 0;
    std::uint64_t sequence = 0;
    for (const auto& input : route) {
        for (int i = 0; i < 10; ++i) world.step();
        const auto before = world.position(*player);
        const auto result = world.walk(*player, ++sequence, input.delta);
        if (result != input.expected) return out.report("movement_failed", 6);
        if (result == Result::moved) {
            ++moves;
        } else {
            if (!(world.position(*player) == before)) return out.report("movement_failed", 6);
            ++rejected;
        }
    }
    const auto cell = world.position(*player);
    if (world.tick() != 120 || world.players() != 1 || !cell || cell->x != 3 || cell->y != 0)
        return out.report("simulation_failed", 6);
    return finish(out, world, {world.tick(), moves, *cell, world.players(), rejected});
}

int simulate(const Output& out) {
    sanctuary::World world;
    if (!world.load({8, 8})) return out.report("scene_failed", 6);
    const auto marker = world.spawn({1, 1});
    if (!marker) return out.report("spawn_failed", 6);
    for (int i = 1; i <= 4; ++i) {
        if (!world.schedule_move(*marker, i * 30, {1 + i, 1}))
            return out.report("schedule_failed", 6);
    }
    std::size_t moves = 0;
    for (int i = 0; i < 120; ++i) moves += world.step();
    const auto cell = world.position(*marker);
    if (world.tick() != 120 || moves != 4 || world.pending() || !cell ||
        cell->x != 5 || cell->y != 1)
        return out.report("simulation_failed", 6);
    return finish(out, world, {world.tick(), moves, *cell, world.players()});
}

void describe(Output& out, const sanctuary::data::Provider& provider) {
    for (const auto& pair : provider.categories()) {
        out.counts.indexed += pair.second.indexed;
        out.counts.missing += pair.second.missing;
        out.counts.custom += pair.second.custom;
        out.counts.loose += pair.second.loose;
    }
}

int inspect_data(Output& out, const fs::path& root, const std::string& key) {
    using namespace sanctuary::data;
    if (!fs::exists(root / "data-sources.json") && !fs::is_regular_file(root / "console.d3p") && !fs::is_regular_file(root / "packs.d3p"))
        return out.report("data_unprepared", 3);
    Provider provider(root);
    sanctuary::definitions::Registry registry(provider);
    describe(out, provider);
    if (key.empty()) {
        if (out.validate) out.coverage = registry.audit();
        return out.report("data_ready", 0, "catalog");
    }
    out.providers = provider.sources(key).size();
    const auto& record = registry.inspect(key);
    out.definition = record;
    registry.summarize(out.coverage, key);
    using sanctuary::definitions::Status;
    if (record.status == Status::unreadable) return out.report("record_unreadable", 5);
    if (!record.bytes) return out.report(provider.indexed(key) ? "indexed_only" : "record_missing", 3);
    out.bytes = record.bytes;
    return out.report("record_loaded", 0, record.source == Kind::loose ? "loose" :
        record.source == Kind::json ? "pack_json" : "pack_file");
}

void touch(const fs::path& file) {
    std::ofstream stream;
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream.open(file, std::ios::app);
    stream.close();
}

void clear_request(const fs::path& path) {
    if (fs::is_regular_file(path)) fs::remove(path);
    else if (fs::exists(path)) throw std::runtime_error("invalid stop request");
}

// A new folder name below backups, from the current UTC time.
std::string backup_name(const fs::path& backups, const std::string& suffix) {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &utc);
    std::string name = stamp + suffix;
    for (int i = 2; fs::exists(backups / name); ++i) name = stamp + suffix + "-" + std::to_string(i);
    return name;
}

// Backups are consistent copies of auth.db and characters.db, made with SQLite's
// online backup, so a backup is safe while the servers run. A restore is not: it
// waits until no server holds the saves, and keeps the current saves first.
int saves(Output& out, const fs::path& root, const std::string& wanted) {
    namespace storage = sanctuary::storage;
    const auto backups = root / "backups";
    if (out.command == "backup") {
        if (!storage::has_saves(root)) return out.report("saves_unavailable", 3);
        const auto name = backup_name(backups, "");
        storage::backup_saves(root, backups / name);
        out.backup = name;
        return out.report("backed_up", 0);
    }
    if (!fs::is_directory(backups / wanted)) return out.report("backup_missing", 3);
    if (storage::in_use(root)) return out.report("saves_in_use", 4);
    for (const char* name : storage::kDatabases) {
        const auto file = storage::database_path(backups / wanted, name);
        if (!fs::is_regular_file(file)) continue;
        try {
            storage::check_database(file);
        } catch (const storage::Error&) {
            return out.report("backup_invalid", 5);
        }
    }
    if (!storage::has_saves(backups / wanted)) return out.report("backup_invalid", 5);
    if (storage::has_saves(root)) storage::backup_saves(root, backups / backup_name(backups, "-before-restore"));
    storage::restore_saves(backups / wanted, root);
    out.backup = wanted;
    return out.report("restored", 0);
}

// What the running instance does, from its heartbeat: "synthetic" or "playing".
std::string running_state(const fs::path& pulse) {
    std::ifstream in(pulse);
    std::string state;
    std::getline(in, state);
    return state == "playing" ? state : "synthetic";
}

// Starts every program, then the client, and stops them all when the client
// closes or stop is asked. A thread keeps the heartbeat fresh meanwhile.
int play(Output& out, const fs::path& root, const fs::path& pulse, const fs::path& stop,
         const sanctuary::play::Options& options) {
    std::atomic<bool> done{false};
    std::thread heartbeat([&] {
        while (!done) {
            std::error_code ignored;
            fs::last_write_time(pulse, fs::file_time_type::clock::now(), ignored);
            std::this_thread::sleep_for(250ms);
        }
    });
    sanctuary::play::Result result{"stopped", 0, {}};
    try {
        result = sanctuary::play::run(
            options, [&](const std::string& fields, const std::string& text) { out.event(fields, text); },
            [&] { return interrupted || fs::exists(stop); });
    } catch (...) {
        done = true;
        heartbeat.join();
        throw;
    }
    done = true;
    heartbeat.join();
    clear_request(stop);
    out.service = result.service;
    return out.report(result.code, result.exit, "stopped");
}

int bug_report(Output& out, const fs::path& root) {
    std::string about = "d3sanctuary " D3_VERSION "\n";
#ifdef _WIN32
    about += "platform: windows\n";
#elif defined(__APPLE__)
    about += "platform: macos\n";
#else
    about += "platform: linux\n";
#endif
    try {
        const auto config = sanctuary::play::read_config(root);
        if (fs::is_regular_file(config.client)) {
            const auto* build = sanctuary::play::find_client_build(sanctuary::play::sha256_file(config.client));
            about += std::string("client: ") + (build ? build->version : "unsupported") + "\n";
        } else {
            about += "client: missing\n";
        }
    } catch (const sanctuary::play::Failure& failure) {
        about += std::string("play: ") + failure.what() + "\n";
    }
    about += std::string("saves: ") + (sanctuary::storage::has_saves(root) ? "yes" : "no") + "\n";
    out.bug_report = sanctuary::play::write_bug_report(root, about);
    return out.report("report_written", 0);
}

// The game's class GBID is the lower-case class name hashed this way.
uint32_t class_hash(const char* name) {
    uint32_t hash = 0;
    for (; *name; ++name)
        hash = hash * 33 + static_cast<unsigned char>(*name >= 'A' && *name <= 'Z' ? *name - 'A' + 'a' : *name);
    return hash;
}

const char* class_name(uint32_t gbid) {
    for (const char* name : {"Barbarian", "Crusader", "DemonHunter", "Monk", "Necromancer", "WitchDoctor", "Wizard"})
        if (class_hash(name) == gbid) return name;
    return "Unknown";
}

// Lists the accounts and their heroes, read only, so it is safe while the
// servers run. Never creates the databases.
int list_heroes(Output& out, const fs::path& root) {
    namespace storage = sanctuary::storage;
    struct Account {
        int64_t id;
        std::string name;
        std::string heroes;
        bool password = false;
    };
    std::vector<Account> accounts;
    auto find = [&](int64_t id) -> Account& {
        for (auto& account : accounts)
            if (account.id == id) return account;
        accounts.push_back({id, "Local", {}, false});
        return accounts.back();
    };
    const auto auth = storage::database_path(root, "auth");
    if (fs::is_regular_file(auth)) {
        storage::Database db(auth, true);
        // Saves made before passwords existed have no password column yet.
        bool passwords = true;
        try {
            storage::Statement probe(db.get(), "SELECT password FROM accounts LIMIT 0");
        } catch (const storage::Error&) {
            passwords = false;
        }
        storage::Statement query(db.get(), passwords
            ? "SELECT id, name, password IS NOT NULL FROM accounts ORDER BY id"
            : "SELECT id, name, 0 FROM accounts ORDER BY id");
        while (query.step()) {
            auto& account = find(query.integer(0));
            account.name = query.text(1);
            account.password = query.integer(2) != 0;
        }
    }
    const auto characters = storage::database_path(root, "characters");
    if (fs::is_regular_file(characters)) {
        storage::Database db(characters, true);
        storage::Statement query(db.get(),
            "SELECT account_id, id, name, class_gbid, level, hardcore, seasonal, female, created, last_played "
            "FROM heroes ORDER BY account_id, id");
        while (query.step()) {
            auto& account = find(query.integer(0));
            if (!account.heroes.empty()) account.heroes += ',';
            auto flag = [&](int column) { return query.integer(column) ? "true" : "false"; };
            account.heroes += "{\"id\":" + std::to_string(query.integer(1)) + ",\"name\":\"" +
                Output::escape(query.text(2)) + "\",\"class\":\"" +
                class_name(static_cast<uint32_t>(query.integer(3))) + "\",\"level\":" +
                std::to_string(query.integer(4)) + ",\"hardcore\":" + flag(5) + ",\"seasonal\":" + flag(6) +
                ",\"female\":" + flag(7) + ",\"created\":" + std::to_string(query.integer(8)) +
                ",\"lastPlayed\":" + (query.null(9) ? std::string("null") : std::to_string(query.integer(9))) + "}";
        }
    }
    out.heroes = "[";
    for (size_t i = 0; i < accounts.size(); ++i) {
        if (i) out.heroes += ',';
        out.heroes += "{\"id\":" + std::to_string(accounts[i].id) + ",\"name\":\"" +
                      Output::escape(accounts[i].name) + "\",\"hasPassword\":" +
                      (accounts[i].password ? "true" : "false") + ",\"heroes\":[" + accounts[i].heroes + "]}";
    }
    out.heroes += "]";
    if (!out.json) {
        out.report("heroes_listed", 0);
        std::cout << out.heroes << std::endl;
        return 0;
    }
    return out.report("heroes_listed", 0);
}

// Account changes for the launcher. The password, if any, comes on standard
// input, so it never shows in a process list.
struct AccountRequest {
    std::string action, name, new_name;
    bool password_stdin = false;
};

int change_account(Output& out, const fs::path& root, const AccountRequest& request) {
    namespace storage = sanctuary::storage;
    std::string secret;
    if (request.password_stdin) {
        std::getline(std::cin, secret);
        if (!secret.empty() && secret.back() == '\r') secret.pop_back();
        if (!secret.empty() && !storage::password::acceptable(secret)) return out.report("invalid_password", 2);
    }
    storage::Accounts accounts(root);
    if (request.action == "create") {
        if (!storage::Accounts::valid_name(request.name)) return out.report("invalid_name", 2);
        if (accounts.find(request.name)) return out.report("account_exists", 4);
        out.account_id = accounts.create(request.name, secret);
        return out.report("account_created", 0);
    }
    const auto account = accounts.find(request.name);
    if (!account) return out.report("account_missing", 3);
    out.account_id = account->id;
    if (request.action == "password") {
        accounts.set_password(account->id, secret);
        return out.report(secret.empty() ? "password_removed" : "password_set", 0);
    }
    if (request.action == "rename") {
        if (!storage::Accounts::valid_name(request.new_name)) return out.report("invalid_name", 2);
        if (auto other = accounts.find(request.new_name); other && other->id != account->id)
            return out.report("account_exists", 4);
        accounts.rename(account->id, request.new_name);
        return out.report("account_renamed", 0);
    }
    // delete: never while a server holds the saves.
    if (storage::in_use(root)) return out.report("saves_in_use", 4);
    accounts.remove(account->id);
    return out.report("account_deleted", 0);
}

// Seasons and events: list the allowed settings, or change some of them. They
// take effect the next time the game server starts.
struct SettingsRequest {
    std::vector<std::pair<std::string, std::string>> set;  // --set id=value
    std::vector<std::string> reset;                        // --reset id
    bool flags = false;
};

int change_settings(Output& out, const fs::path& root, const SettingsRequest& request) {
    namespace settings = sanctuary::settings;
    settings::Values values;
    try {
        values = settings::load(root);
    } catch (const settings::Invalid&) {
        if (request.reset.empty() || request.reset.front() != "all") return out.report("settings_invalid", 5);
    }
    for (const auto& id : request.reset) {
        if (id == "all") {
            values.clear();
            continue;
        }
        if (!settings::find(id)) return out.report("unknown_setting", 2);
        values.erase(id);
    }
    for (const auto& [id, text] : request.set) {
        const auto* setting = settings::find(id);
        if (!setting) return out.report("unknown_setting", 2);
        const auto value = settings::parse_value(*setting, text);
        if (!value) return out.report("invalid_setting_value", 2);
        if (*value == setting->fallback) values.erase(id);
        else values[id] = *value;
    }
    if (request.flags) {
        try {
            settings::save(root, values);
        } catch (const std::exception&) {
            return out.report("storage_error", 5);
        }
    }
    out.settings = "[";
    bool first = true;
    for (const auto& setting : settings::kSettings) {
        const auto found = values.find(setting.id);
        const int value = found == values.end() ? setting.fallback : found->second;
        const char* kind = setting.kind == settings::Kind::Toggle ? "toggle"
                           : setting.kind == settings::Kind::Percent ? "percent" : "number";
        if (!first) out.settings += ',';
        first = false;
        out.settings += std::string("{\"id\":\"") + setting.id + "\",\"group\":\"" + setting.group +
                        "\",\"kind\":\"" + kind + "\",\"value\":" + std::to_string(value) + ",\"default\":" +
                        std::to_string(setting.fallback) + ",\"low\":" + std::to_string(setting.low) +
                        ",\"high\":" + std::to_string(setting.high) + ",\"label\":\"" +
                        Output::escape(setting.label) + "\"}";
    }
    out.settings += "]";
    const char* code = request.flags ? "settings_saved" : "settings_listed";
    if (!out.json) {
        out.report(code, 0);
        std::cout << out.settings << std::endl;
        return 0;
    }
    return out.report(code, 0);
}

int manage(Output& out, const fs::path& root, bool synthetic, const std::string& backup,
           const sanctuary::play::Options& options, const AccountRequest& account,
           const SettingsRequest& settings_request) {
    const auto& command = out.command;
    const auto marker = root / "management-v1";
    const auto instance = root / "instance.lock";
    const auto stop = root / "stop.request";
    const auto pulse = root / "heartbeat";
    if (command == "setup") {
        fs::create_directories(root);
        touch(marker);
        return out.report("configured", 0);
    }
    if (!fs::is_regular_file(marker))
        return out.report("setup_required", 3, "unconfigured");
    if (command == "backup" || command == "restore")
        return saves(out, root, backup);
    if (command == "bugreport")
        return bug_report(out, root);
    if (command == "heroes")
        return list_heroes(out, root);
    if (command == "account")
        return change_account(out, root, account);
    if (command == "settings")
        return change_settings(out, root, settings_request);
    if (command == "start" && !synthetic)
        return out.report("runtime_unavailable", 3);

    std::optional<InstanceLock> process;
    std::optional<sanctuary::data::Provider> provider;
    {
        // Serialize requests so a delayed stop cannot reach a replacement process.
        InstanceLock control(root / "control.lock");
        if (!control.owned()) return out.report("busy", 4);
        process.emplace(instance);
        if (!process->owned()) {
            const auto state = running_state(pulse);
            if (command == "start" || command == "play")
                return out.report("already_running", 4, state.c_str());
            if (command == "stop") {
                touch(stop);
                // play stops the client, waits for its save, then each program.
                const int tries = state == "playing" ? 2400 : 100;
                for (int i = 0; i < tries; ++i) {
                    std::this_thread::sleep_for(25ms);
                    if (InstanceLock(instance).owned())
                        return out.report("stopped", 0, "stopped");
                }
                return out.report("stop_timeout", 4, state.c_str());
            }
            using Clock = fs::file_time_type::clock;
            if (!fs::is_regular_file(pulse) || Clock::now() - fs::last_write_time(pulse) > 3s)
                return out.report("heartbeat_stale", 4, state.c_str());
            return out.report("running", 0, state.c_str());
        }
        if (command == "play") {
            clear_request(stop);
            std::ofstream(pulse, std::ios::trunc) << "playing\n";
            std::signal(SIGINT, request_stop);
            std::signal(SIGTERM, request_stop);
        }
        if (command != "start" && command != "play")
            return out.report("stopped", 0, "stopped");
    }
    if (command == "play") return play(out, root, pulse, stop, options);
    {

        try {
            provider.emplace(root);
            describe(out, *provider);
        } catch (const std::exception&) {
            return out.report("data_setup_failed", 5);
        }
        clear_request(stop);
        std::ofstream(pulse, std::ios::trunc) << "synthetic\n";
        fs::last_write_time(pulse, fs::file_time_type::clock::now());
        std::signal(SIGINT, request_stop);
        std::signal(SIGTERM, request_stop);
    }
    out.report("started", 0, "synthetic");
    while (!interrupted && !fs::exists(stop)) {
        std::this_thread::sleep_for(100ms);
        fs::last_write_time(pulse, fs::file_time_type::clock::now());
    }
    clear_request(stop);
    return out.report("stopped", 0, "stopped");
}
} // namespace

template <typename Char>
int gateway_main(int argc, Char** argv) {
    sanctuary::gateway::Options options;
    auto port = [](const fs::path& value, uint16_t& target) {
        const auto text = value.u8string();
        const std::string digits(text.begin(), text.end());
        if (digits.empty() || digits.size() > 5 || digits.find_first_not_of("0123456789") != std::string::npos)
            return false;
        const int number = std::stoi(digits);
        if (number < 1 || number > 65535) return false;
        target = static_cast<uint16_t>(number);
        return true;
    };
    bool valid = true;
    for (int i = 2; i < argc; ++i) {
        const fs::path arg(argv[i]);
        if (i + 1 >= argc) { valid = false; break; }
        const fs::path value(argv[++i]);
        if (arg == "--console") options.console = value;
        else if (arg == "--pc") options.pc = value;
        else if (arg == "--attributes") options.attributes = value;
        else if (arg == "--actors") options.actors = value;
        else if (arg == "--data-dir" && value.is_absolute()) options.saves = value;
        else if (arg == "--host") {
            const auto text = value.u8string();
            valid = valid && sanctuary::address::private_host(std::string(text.begin(), text.end()), options.host);
        }
        else if (arg == "--port") valid = valid && port(value, options.port);
        else if (arg == "--server") valid = valid && port(value, options.server);
        else valid = false;
    }
    if (!valid || options.console.empty() || options.pc.empty() || options.attributes.empty()) {
        std::cout << "Usage: d3sanctuary gateway --console TABLE --pc TABLE --attributes FastAttributeDefs.inc "
                     "[--actors FILE] [--data-dir ABSOLUTE_DIR] [--port 6665] [--server 6666] [--host ADDRESS]" << std::endl;
        return 2;
    }
    try {
        return sanctuary::gateway::run(options);
    } catch (const std::exception& error) {
        std::cout << "gateway: " << error.what() << std::endl;
        return 6;
    }
}

#ifdef _WIN32
int tls_main(int argc, wchar_t** argv) {
    sanctuary::tls::Options options;
    bool valid = true;
    for (int i = 2; i < argc; ++i) {
        const fs::path arg(argv[i]);
        if (i + 1 >= argc) { valid = false; break; }
        const fs::path value(argv[++i]);
        const auto text = value.u8string();
        const std::string digits(text.begin(), text.end());
        const bool number = !digits.empty() && digits.size() <= 5 &&
                            digits.find_first_not_of("0123456789") == std::string::npos &&
                            std::stoi(digits) >= 1 && std::stoi(digits) <= 65535;
        if (arg == "--listen" && number) options.listen = static_cast<uint16_t>(std::stoi(digits));
        else if (arg == "--forward" && number) options.forward = static_cast<uint16_t>(std::stoi(digits));
        else if (arg == "--host" && sanctuary::address::private_host(digits, options.host)) {}
        else if (arg == "--certdir" && value.is_absolute()) options.certdir = value;
        else valid = false;
    }
    if (!valid || options.certdir.empty()) {
        std::cout << "Usage: d3sanctuary tls --certdir ABSOLUTE_DIR [--listen 1119] [--forward 11190] [--host ADDRESS]" << std::endl;
        return 2;
    }
    try {
        return sanctuary::tls::run(options);
    } catch (const std::exception& error) {
        std::cout << "tls_front: " << error.what() << std::endl;
        return 6;
    }
}

int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    // Internal: play starts this program again as the PC gateway.
    if (argc > 1 && fs::path(argv[1]) == "gateway") return gateway_main(argc, argv);
    // Internal: play starts this program again as the login server.
    if (argc > 1 && fs::path(argv[1]) == "login") {
        std::vector<std::string> args{"d3sanctuary login"};
        for (int i = 2; i < argc; ++i) {
            const auto text = fs::path(argv[i]).u8string();
            args.emplace_back(text.begin(), text.end());
        }
        std::vector<char*> pointers;
        for (auto& arg : args) pointers.push_back(arg.data());
        pointers.push_back(nullptr);
        return bgs::server::main_entry(static_cast<int>(args.size()), pointers.data());
    }
#ifdef _WIN32
    // Internal: play starts this program again as the TLS front.
    if (argc > 1 && fs::path(argv[1]) == "tls") return tls_main(argc, argv);
#endif
    Output out;
    try {
        fs::path root;
        std::string key;
        std::string backup;
        bool synthetic = false;
        bool walk = false;
        bool invalid = false;
        sanctuary::play::Options options;
        bool play_flags = false;
        AccountRequest account;
        bool account_flags = false;
        SettingsRequest settings_request;
        for (int i = 1; i < argc; ++i) {
            const fs::path arg(argv[i]);
            if (arg == "--json" && !out.json) out.json = true;
            else if (arg == "--validate" && !out.validate) out.validate = true;
            else if (arg == "--synthetic" && !synthetic) synthetic = true;
            else if (arg == "--record" && key.empty() && i + 1 < argc) {
                key = fs::path(argv[++i]).u8string();
                if (key.empty() || key.size() > 512 || key.find('/') == std::string::npos) invalid = true;
            }
            else if (arg == "--walk" && !walk) walk = true;
            else if (arg == "--no-client" && options.client) options.client = false, play_flags = true;
            else if (arg == "--any-client" && !options.any_client) options.any_client = true, play_flags = true;
            else if ((arg == "--host" || arg == "--join") && i + 1 < argc) {
                const auto text = fs::path(argv[++i]).u8string();
                std::string& target = arg == "--host" ? options.host : options.join;
                uint32_t parsed = 0;
                if (!target.empty() || !sanctuary::address::private_host(std::string(text.begin(), text.end()), parsed))
                    invalid = true;
                target.assign(text.begin(), text.end());
                play_flags = true;
            }
            else if (arg == "--port-base" && !options.port_base && i + 1 < argc) {
                const auto value = fs::path(argv[++i]).u8string();
                play_flags = true;
                if (value.empty() || value.size() > 5 ||
                    value.find_first_not_of("0123456789") != std::string::npos)
                    invalid = true;
                else
                    options.port_base = std::stoi(std::string(value.begin(), value.end()));
                if (options.port_base < 1024 || options.port_base > 65530) invalid = true;
            }
            else if (arg == "--backup" && backup.empty() && i + 1 < argc) {
                backup = fs::path(argv[++i]).u8string();
                // A folder name below backups, never a path.
                if (backup.empty() || backup.size() > 64 ||
                    backup.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
                        std::string::npos)
                    invalid = true;
            }
            else if (out.command == "account" && account.action.empty() &&
                     (arg == "create" || arg == "password" || arg == "rename" || arg == "delete"))
                account.action = arg.string();
            else if (arg == "--name" && account.name.empty() && i + 1 < argc) {
                const auto value = fs::path(argv[++i]).u8string();
                account.name.assign(value.begin(), value.end());
                account_flags = true;
            }
            else if (arg == "--new-name" && account.new_name.empty() && i + 1 < argc) {
                const auto value = fs::path(argv[++i]).u8string();
                account.new_name.assign(value.begin(), value.end());
                account_flags = true;
            }
            else if (arg == "--password-stdin" && !account.password_stdin)
                account.password_stdin = account_flags = true;
            else if ((arg == "--set" || arg == "--reset") && i + 1 < argc) {
                const auto u8 = fs::path(argv[++i]).u8string();
                const std::string value(u8.begin(), u8.end());
                settings_request.flags = true;
                if (arg == "--reset") settings_request.reset.push_back(value);
                else if (const auto equal = value.find('='); equal != std::string::npos && equal > 0)
                    settings_request.set.emplace_back(value.substr(0, equal), value.substr(equal + 1));
                else invalid = true;
            }
            else if (arg == "--data-dir" && root.empty() && i + 1 < argc
                     && fs::path(argv[i + 1]).native().find(fs::path("--").native()) != 0)
                root = argv[++i];
            else if (out.command == "unknown" &&
                     (arg == "data" || arg == "simulate" || arg == "doctor" || arg == "setup" || arg == "start" ||
                      arg == "status" || arg == "stop" || arg == "backup" || arg == "restore" || arg == "play" || arg == "bugreport" ||
                      arg == "heroes" || arg == "account" || arg == "settings"))
                out.command = arg.string();
            else invalid = true;
        }
        if ((!key.empty() || out.validate) && out.command != "data") invalid = true;
        if (!key.empty() && out.validate) invalid = true;
        if ((out.command == "restore") != !backup.empty()) invalid = true;
        if (play_flags && out.command != "play") invalid = true;
        if (account_flags && out.command != "account") invalid = true;
        if (settings_request.flags && out.command != "settings") invalid = true;
        if (out.command == "account") {
            const auto& a = account.action;
            if (a.empty() || account.name.empty() || (a == "rename") != !account.new_name.empty() ||
                (account.password_stdin && a != "create" && a != "password") || (a == "password" && !account.password_stdin))
                invalid = true;
        }
        // Other ports only make sense without the client, which always uses 1119.
        if (options.port_base && options.client) invalid = true;
        // Friends need the default ports, and joining needs the client.
        if ((!options.host.empty() || !options.join.empty()) && options.port_base) invalid = true;
        if (!options.host.empty() && !options.join.empty()) invalid = true;
        if (!options.join.empty() && !options.client) invalid = true;
        if (out.command == "simulate" && !invalid && !synthetic && root.empty())
            return walk ? simulate_walk(out) : simulate(out);
        if (invalid || walk || root.empty() || out.command == "unknown" || out.command == "simulate" ||
            (synthetic && out.command != "start")) {
            if (!out.json)
                std::cout << "Usage: d3sanctuary data --data-dir DIR [--record KEY | --validate] [--json]\n"
                             "       d3sanctuary simulate [--walk] [--json]\n"
                             "       d3sanctuary doctor|setup|start|status|stop|backup "
                             "--data-dir DIR [--json] [--synthetic (start only)]\n"
                             "       d3sanctuary restore --data-dir DIR --backup NAME [--json]\n"
                             "       d3sanctuary play --data-dir DIR [--json] [--no-client [--port-base N]] "
                             "[--any-client] [--host ADDRESS | --join ADDRESS]\n"
                             "       d3sanctuary bugreport|heroes --data-dir DIR [--json]\n"
                             "       d3sanctuary account create|password|rename|delete --data-dir DIR --name NAME "
                             "[--new-name NAME] [--password-stdin] [--json]\n"
                             "       d3sanctuary settings --data-dir DIR [--set ID=VALUE]... [--reset ID|all]... [--json]\n";
            return out.report("invalid_arguments", 2);
        }
        if (out.command == "data") return inspect_data(out, root, key);
        options.root = root;
        return manage(out, root, synthetic, backup, options, account, settings_request);
    } catch (const std::exception&) {
        if (out.command == "data") return out.report("invalid_provider", 5);
        if (out.command == "simulate") return out.report("simulation_failed", 6);
        return out.report("storage_error", 5);
    }
}
