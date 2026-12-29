#pragma once
// `d3sanctuary play`: one command that starts every program the PC client needs,
// waits for each, starts the guarded client and ends everything when the client
// closes. Modelled on LocalExile's launcher. See docs/PLAY.md.
#include "../data_json.hpp"
#include "client_builds.hpp"
#include "process.hpp"
#include "settings.hpp"
#include "sha256.hpp"
#include <algorithm>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <regex>
#include <sstream>

namespace sanctuary::play {

struct Options {
    fs::path root;          // The data folder (--data-dir).
    bool client = true;     // --no-client runs only the servers.
    int port_base = 0;      // --port-base N: N, N+1, ... instead of the default ports.
    bool any_client = false; // --any-client accepts a client build that is not on the list.
    // --host A: friends on a private network (home network or an overlay such as
    // Tailscale) join at A, a private IPv4 address of this computer. Accounts
    // then need their password.
    std::string host;
    // --join A: start only the guarded client, for the game a friend hosts at A.
    std::string join;
};

struct Ports {
    uint16_t tls = 1119, login = 11190, web = 40100, gateway = 6665, game = 6666;
};

struct Result {
    const char* code;
    int exit;
    std::string service;  // The program a failure belongs to, if any.
};

// Each event is a JSON fragment such as "event":"step","id":"login". It never
// holds a path or anything else from the player's computer.
using Emit = std::function<void(const std::string& fields, const std::string& text)>;
using Stop = std::function<bool()>;

// A JSON string. Control characters are dropped.
inline std::string json_string(const std::string& text) {
    std::string out = "\"";
    for (char c : text) {
        if (static_cast<unsigned char>(c) < 0x20) continue;
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

struct Config {
    fs::path checkout, client, game_data, decomp, python = "python";
    fs::path game_server, launcher;
    bool own_game_server = false;  // GameServer names a program, so its age is the player's business.
};

class Failure : public std::runtime_error {
public:
    Failure(const char* code, int exit, std::string service = {})
        : std::runtime_error(code), code_(code), exit_(exit), service_(std::move(service)) {}
    Result result() const { return {code_, exit_, service_}; }

private:
    const char* code_;
    int exit_;
    std::string service_;
};

inline fs::path exe(fs::path path) {
#ifdef _WIN32
    path += ".exe";
#endif
    return path;
}

// play.json in the data folder, schema 1. Paths are absolute.
// Joining a friend needs only the client and the launcher.
inline Config read_config(const fs::path& root, bool joining = false) {
    const auto file = root / "play.json";
    if (!fs::is_regular_file(file)) throw Failure("play_unconfigured", 3);
    std::string bytes;
    data::Json json;
    try {
        bytes = data::read_file(fs::absolute(file), 1 << 20);
        json = data::JsonParser(bytes).parse();
        if (json.id("Schema", 0) != 1) throw std::runtime_error("schema");
    } catch (const std::exception&) {
        throw Failure("play_config_invalid", 3);
    }
    auto path = [&](const char* key, bool required) -> fs::path {
        fs::path value;
        try {
            value = fs::u8path(json.text(key));
        } catch (const std::exception&) {
            throw Failure("play_config_invalid", 3);
        }
        if (value.empty() && required) throw Failure("play_config_invalid", 3);
        if (!value.empty() && !value.is_absolute()) throw Failure("play_config_invalid", 3);
        return value;
    };
    Config config;
    config.checkout = path("Checkout", true);
    config.client = path("Client", true);
    config.game_data = path("GameData", !joining);
    config.decomp = path("Decomp", !joining);
    if (json.has("Python")) {
        try {
            config.python = fs::u8path(json.text("Python"));
        } catch (const std::exception&) {
            throw Failure("play_config_invalid", 3);
        }
    }
    auto first = [](std::initializer_list<fs::path> candidates) {
        for (const auto& candidate : candidates)
            if (fs::is_regular_file(candidate)) return candidate;
        return *candidates.begin();
    };
    const auto& c = config.checkout;
    config.game_server = path("GameServer", false);
    config.own_game_server = !config.game_server.empty();
    if (!config.own_game_server) config.game_server = exe(c / "build/desktop/full/d3_full_server");
    config.launcher = path("Launcher", false);
    if (config.launcher.empty())
        config.launcher = first({exe(c / "build/local-launch/Release/d3-local-launch"),
                                 exe(c / "build/local-launch/d3-local-launch"),
                                 exe(c / "bin/d3-local-launch")});  // A release package.
    return config;
}

// The build lists the files it used in built-from.txt beside the game server
// (game/link_full.py). A server without the list, or whose files have changed
// since, is out of date: an older one may not even serve players.
inline bool game_server_current(const Config& config) {
    std::ifstream list(config.game_server.parent_path() / "built-from.txt", std::ios::binary);
    std::string line;
    bool any = false;
    while (std::getline(list, line)) {
        const auto file = line.size() > 65 ? config.checkout / fs::u8path(line.substr(65)) : fs::path();
        if (file.empty() || !fs::is_regular_file(file) || sha256_file(file) != line.substr(0, 64)) return false;
        any = true;
    }
    return any;
}

inline std::string utc_stamp() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%Y%m%d-%H%M%S", &utc);
    return text;
}

// A new folder below logs for this run. Keeps the ten newest runs.
inline fs::path new_log_folder(const fs::path& root) {
    const auto logs = root / "logs";
    fs::create_directories(logs);
    std::vector<fs::path> runs;
    for (const auto& entry : fs::directory_iterator(logs))
        if (entry.is_directory()) runs.push_back(entry.path());
    std::sort(runs.begin(), runs.end());
    while (runs.size() >= 10) {
        std::error_code ignored;
        fs::remove_all(runs.front(), ignored);
        runs.erase(runs.begin());
    }
    auto name = utc_stamp();
    for (int i = 2; fs::exists(logs / name); ++i) name = utc_stamp() + "-" + std::to_string(i);
    fs::create_directories(logs / name);
    return logs / name;
}

inline std::string read_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

class Launch {
public:
    Launch(const Options& options, const Emit& emit, const Stop& stop)
        : options_(options), emit_(emit), stop_(stop) {
        if (!options.host.empty() && !address::private_host(options.host, host_)) throw Failure("invalid_arguments", 2);
        if (!options.join.empty() && !address::private_host(options.join, host_)) throw Failure("invalid_arguments", 2);
        if (!options.host.empty() && !options.join.empty()) throw Failure("invalid_arguments", 2);
        if (options.port_base) {
            if (options.port_base < 1024 || options.port_base > 65530) throw Failure("invalid_arguments", 2);
            const auto base = static_cast<uint16_t>(options.port_base);
            ports_ = {base, static_cast<uint16_t>(base + 1), static_cast<uint16_t>(base + 2),
                      static_cast<uint16_t>(base + 3), static_cast<uint16_t>(base + 4)};
        }
    }

    Result run() {
        try {
            return start_all();
        } catch (const Failure& failure) {
            if (failure.result().service == "game") report_stub();
            throw;
        }
    }

    ~Launch() { shutdown(); }

private:
    // The game server stops at the first generated stub it reaches and names it
    // in its log. Recovering that function is the next step for that path.
    void report_stub() {
        if (logs_.empty()) return;
        const auto text = read_text(logs_ / "game.log");
        static const std::regex found("unimplemented: ([^\\r\\n]{1,400}?) stage=([A-Za-z0-9_.-]{1,64})");
        std::smatch match;
        std::string name, stage;
        for (auto at = text.cbegin(); std::regex_search(at, text.cend(), match, found); at = match[0].second) {
            name = match[1].str();
            stage = match[2].str();
        }
        if (name.empty()) return;
        emit_("\"event\":\"stub\",\"name\":" + json_string(name) + ",\"stage\":" + json_string(stage),
              "The game server reached a function that is not recovered yet: " + name);
        // Keep a list of every stub reached, for the status page.
        std::ofstream(options_.root / "stubs-reached.txt", std::ios::app) << utc_stamp() << '\t' << name << '\t'
                                                                           << stage << '\n';
    }

    Result start_all() {
        step("check", "Checking the setup");
        config_ = read_config(options_.root, !options_.join.empty());
        if (!options_.join.empty()) return join_friend();
        check();
        logs_ = new_log_folder(options_.root);
        prepare_tables();

        const auto scripts = config_.checkout;
        const auto data = options_.root;
        // The login server is this program, started again in login mode.
        std::vector<fs::path> login{self_path(), "login", number(ports_.login), "--web-port", number(ports_.web),
                                    "--game-port", number(ports_.gateway)};
        if (sharing()) login.insert(login.end(), {"--host", options_.host, "--require-accounts"});
        start("login", login, {{"D3_DATA_DIR", utf8(data)}}, ports_.login, 30s);
        // The login server also serves the web page the client opens at logon.
        wait_for_port(ports_.web, 10s, "login", host_);
#ifdef _WIN32
        // On Windows the TLS front is this program, through the system's SChannel.
        std::vector<fs::path> tls{self_path(), "tls", "--listen", number(ports_.tls), "--forward", number(ports_.login),
                                  "--certdir", fs::absolute(data / "tls")};
        if (sharing()) tls.insert(tls.end(), {"--host", options_.host});
        start("tls", tls, {}, ports_.tls, 60s, {}, host_);
#else
        if (sharing()) throw Failure("invalid_arguments", 2);  // The Python TLS front listens on loopback only.
        start("tls", {config_.python, scripts / "bgs/tls_front.py", "--listen", number(ports_.tls), "--forward",
                      number(ports_.login), "--certdir", data / "tls"},
              {}, ports_.tls, 60s);
#endif
        // Seasons and events chosen for this data folder (settings.json).
        std::map<std::string, std::string> game_env{{"D3_DATA_DIR", utf8(data)}, {"D3_SERVE_PORT", number(ports_.game)}};
        if (!game_settings_.empty()) game_env["D3_SETTINGS"] = game_settings_;
        start("game", {config_.game_server, config_.game_data}, game_env, ports_.game, 600s,
              config_.game_server.parent_path());
        // The gateway is this program, started again in gateway mode.
        std::vector<fs::path> gateway{self_path(), "gateway", "--console", tables_ / "console-messages.tsv", "--pc",
                                      tables_ / "messages.tsv", "--attributes", attributes(), "--actors",
                                      tables_ / "pc-actors.txt", "--port", number(ports_.gateway), "--server",
                                      number(ports_.game), "--data-dir", fs::absolute(data)};
        if (sharing()) gateway.insert(gateway.end(), {"--host", options_.host});
        start("gateway", gateway, {}, ports_.gateway, 120s, {}, host_);

        std::optional<Watched> client;
        unsigned long client_pid = 0;
        if (options_.client) {
            step("client", "Starting the game");
            client_pid = start_client();
            client.emplace(client_pid);
        }
        std::string fields = "\"event\":\"ready\",\"ports\":{\"tls\":" + number(ports_.tls) +
                             ",\"login\":" + number(ports_.login) + ",\"web\":" + number(ports_.web) +
                             ",\"gateway\":" + number(ports_.gateway) + ",\"game\":" + number(ports_.game) + "}";
        if (client_pid) fields += ",\"clientPid\":" + std::to_string(client_pid);
        if (sharing()) fields += ",\"host\":" + json_string(options_.host);
        emit_(fields, sharing() ? "Ready. Friends can join at " + options_.host + "."
                      : options_.client ? "Ready. The game is running." : "Ready. The servers are running.");

        for (;;) {
            for (auto& service : services_)
                if (!service.child->running()) throw Failure("service_failed", 6, service.id);
            if (client && !client->running()) {
                emit_("\"event\":\"client_exited\"", "The game closed");
                // The game server saves the hero when the connection closes.
                std::this_thread::sleep_for(5s);
                return finish("stopped", 0);
            }
            if (stop_()) {
                if (client) client->stop();
                std::this_thread::sleep_for(client ? 5s : 0s);
                return finish("stopped", 0);
            }
            std::this_thread::sleep_for(200ms);
        }
    }

    struct Service {
        std::string id;
        std::unique_ptr<Child> child;
    };

    bool sharing() const { return !options_.host.empty(); }

    // Only the guarded client, pointed at a friend's computer. It ends when the
    // client closes.
    Result join_friend() {
        if (!options_.client) throw Failure("invalid_arguments", 2);
        check_client();
        logs_ = new_log_folder(options_.root);
        step("client", "Starting the game");
        const auto client_pid = start_client();
        Watched client(client_pid);
        emit_("\"event\":\"ready\",\"join\":" + json_string(options_.join) + ",\"clientPid\":" +
                  std::to_string(client_pid),
              "Ready. Joining the game at " + options_.join + ".");
        for (;;) {
            if (!client.running()) {
                emit_("\"event\":\"client_exited\"", "The game closed");
                return finish("stopped", 0);
            }
            if (stop_()) {
                client.stop();
                return finish("stopped", 0);
            }
            std::this_thread::sleep_for(200ms);
        }
    }

    static std::string number(int value) { return std::to_string(value); }
    static std::string utf8(const fs::path& path) {
        const auto text = path.u8string();
        return std::string(text.begin(), text.end());
    }

    void step(const char* id, const char* text) {
        emit_("\"event\":\"step\",\"id\":" + json_string(id), text);
    }

    fs::path attributes() const { return config_.decomp / "src/X/Common/Attributes/FastAttributeDefs.inc"; }

    // The PC game folder: the client's folder, or its parent for the x64 folder.
    fs::path install() const {
        const auto folder = config_.client.parent_path();
        return folder.filename() == "x64" ? folder.parent_path() : folder;
    }

    void check() {
        auto need = [](const fs::path& path, const char* code, const char* service) {
            if (!fs::is_regular_file(path)) throw Failure(code, 3, service);
        };
        need(config_.game_server, "program_missing", "game");
        if (!config_.own_game_server && !game_server_current(config_)) throw Failure("game_server_outdated", 3, "game");
        for (const char* script : {"tools/pc_messages.py", "tools/pc_actors.py"})
            need(config_.checkout / script, "program_missing", "scripts");
#ifndef _WIN32
        need(config_.checkout / "bgs/tls_front.py", "program_missing", "tls");
#endif
        need(attributes(), "decomp_missing", "gateway");
        try {
            game_settings_ = settings::environment(settings::load(options_.root));
        } catch (const settings::Invalid&) {
            throw Failure("settings_invalid", 3);
        }
        if (!fs::is_directory(config_.game_data)) throw Failure("game_data_missing", 3, "game");
        check_client();
        // The address must belong to this computer, or nothing could listen on it.
        if (sharing() && !port_free(0, host_)) throw Failure("host_unavailable", 3);
        const int ports[] = {ports_.tls, ports_.login, ports_.web, ports_.gateway, ports_.game};
        const char* names[] = {"tls", "login", "web", "gateway", "game"};
        const bool shared[] = {true, false, true, true, false};
        for (int i = 0; i < 5; ++i)
            if (!port_free(static_cast<uint16_t>(ports[i]), shared[i] ? host_ : INADDR_LOOPBACK))
                throw Failure("port_in_use", 4, names[i]);
    }

    void check_client() {
        if (!fs::is_regular_file(config_.client)) throw Failure("client_missing", 3, "client");
        if (options_.client && !fs::is_regular_file(config_.launcher)) throw Failure("program_missing", 3, "launcher");
        step("client-build", "Checking the client build");
        const auto hash = sha256_file(config_.client);
        const auto* build = find_client_build(hash);
        if (!build && options_.any_client) {
            emit_("\"event\":\"warning\",\"id\":\"client-build\"",
                  "This client build is not on the supported list. Continuing because of --any-client.");
        } else if (!build) {
            std::string supported;
            for (const auto& known : kClientBuilds) supported += (supported.empty() ? "" : ", ") + std::string(known.version);
            emit_("\"event\":\"warning\",\"id\":\"client-build\"",
                  "This client build is not supported. Supported: " + supported);
            throw Failure("client_unsupported", 3, "client");
        }
        client_hash_ = hash;
        if (build)
            emit_("\"event\":\"info\",\"id\":\"client-build\",\"build\":" + json_string(build->version),
                  std::string("Client ") + build->version);
    }

    // The message tables come from the player's own game server and client. They
    // are made once, and again when either program changes.
    void prepare_tables() {
        tables_ = options_.root / "generated";
        fs::create_directories(tables_);
        const auto console = tables_ / "console-messages.tsv", pc = tables_ / "messages.tsv";
        const auto stamp_file = tables_ / "tables.stamp";
        const auto server_size = fs::file_size(config_.game_server);
        const auto server_time = static_cast<long long>(fs::last_write_time(config_.game_server).time_since_epoch().count());
        const std::string stamp = "achievements " + client_hash_ + " " + std::to_string(static_cast<unsigned long long>(server_size)) + " " + std::to_string(server_time);
        const auto actors = tables_ / "pc-actors.txt";
        if (fs::is_regular_file(console) && fs::is_regular_file(pc) && fs::is_regular_file(actors) &&
            read_text(stamp_file) == stamp)
            return;
        step("tables", "Preparing the message tables (first run, takes a few minutes)");
        fs::remove(console);
        fs::remove(pc);
        fs::remove(actors);
        Job job;
        {
            Child writer({{config_.game_server, config_.game_data}, config_.game_server.parent_path(),
                          {{"D3_WRITE_MESSAGES", utf8(console)}, {"D3_WRITE_ACHIEVEMENTS", utf8(tables_ / "achievements.bin")}}, logs_ / "tables-console.log"},
                         job);
            wait_out(writer, 900s, "tables");
        }
        Child reader({{config_.python, config_.checkout / "tools/pc_messages.py", config_.client, pc},
                      config_.checkout / "tools", {}, logs_ / "tables-pc.log"},
                     job);
        wait_out(reader, 300s, "tables");
        Child lister({{config_.python, config_.checkout / "tools/pc_actors.py", install(), actors},
                      config_.checkout / "tools", {}, logs_ / "tables-actors.log"},
                     job);
        wait_out(lister, 300s, "tables");
        if (!fs::is_regular_file(console) || !fs::is_regular_file(pc) || !fs::is_regular_file(actors))
            throw Failure("tables_failed", 6, "tables");
        std::ofstream(stamp_file, std::ios::binary | std::ios::trunc) << stamp;
    }

    void wait_out(Child& child, std::chrono::seconds limit, const char* service) {
        const auto end = std::chrono::steady_clock::now() + limit;
        auto next = std::chrono::steady_clock::now() + 10s;
        while (child.running()) {
            if (stop_()) throw Failure("stopped", 0);
            if (std::chrono::steady_clock::now() > end) throw Failure("service_timeout", 6, service);
            if (std::chrono::steady_clock::now() > next) {
                emit_("\"event\":\"progress\",\"id\":" + json_string(service), "Still working");
                next += 10s;
            }
            std::this_thread::sleep_for(100ms);
        }
    }

    void wait_for_port(uint16_t port, std::chrono::seconds limit, const char* id, uint32_t host = INADDR_LOOPBACK) {
        const auto end = std::chrono::steady_clock::now() + limit;
        while (!listening(port, host)) {
            if (stop_()) throw Failure("stopped", 0);
            if (std::chrono::steady_clock::now() > end) throw Failure("service_timeout", 6, id);
            std::this_thread::sleep_for(100ms);
        }
    }

    void start(const char* id, std::vector<fs::path> argv, std::map<std::string, std::string> env, uint16_t port,
               std::chrono::seconds limit, fs::path cwd = {}, uint32_t host = INADDR_LOOPBACK) {
        step(id, (std::string("Starting ") + id).c_str());
        Command command{std::move(argv), cwd.empty() ? config_.checkout : cwd, std::move(env),
                        logs_ / (std::string(id) + ".log")};
        services_.push_back({id, std::make_unique<Child>(command, job_)});
        auto& child = *services_.back().child;
        const auto end = std::chrono::steady_clock::now() + limit;
        auto next = std::chrono::steady_clock::now() + 10s;
        while (!listening(port, host)) {
            if (!child.running()) throw Failure("service_failed", 6, id);
            if (stop_()) throw Failure("stopped", 0);
            if (std::chrono::steady_clock::now() > end) throw Failure("service_timeout", 6, id);
            if (std::chrono::steady_clock::now() > next) {
                emit_("\"event\":\"progress\",\"id\":" + json_string(id), "Still starting");
                next += 10s;
            }
            std::this_thread::sleep_for(100ms);
        }
    }

    // The guarded launcher starts the client in the job and leaves. Its output
    // names the client's process.
    unsigned long start_client() {
        const auto log = logs_ / "launcher.log";
        // The client reaches this computer, or the host it joins, and nothing else.
        const std::string server = host_ == INADDR_LOOPBACK ? "127.0.0.1" : address::format_ipv4(host_);
        Child launcher({{config_.launcher, "--server", server, "--guard", "--login-gate", "--exe", config_.client},
                        config_.launcher.parent_path(), {}, log},
                       job_);
        const auto end = std::chrono::steady_clock::now() + 60s;
        std::optional<int> code;
        while (!(code = launcher.wait(200ms))) {
            if (stop_()) throw Failure("stopped", 0);
            if (std::chrono::steady_clock::now() > end) throw Failure("client_failed", 6, "client");
        }
        if (*code != 0) throw Failure("client_failed", 6, "client");
        std::smatch match;
        const auto text = read_text(log);
        if (!std::regex_search(text, match, std::regex("launched pid ([0-9]+)"))) throw Failure("client_failed", 6, "client");
        return std::stoul(match[1].str());
    }

    Result finish(const char* code, int exit) {
        shutdown();
        return {code, exit, {}};
    }

    void shutdown() {
        for (auto it = services_.rbegin(); it != services_.rend(); ++it) it->child->stop();
        services_.clear();
    }

    Options options_;
    Emit emit_;
    Stop stop_;
    Ports ports_;
    uint32_t host_ = INADDR_LOOPBACK;  // Where clients reach the servers.
    Config config_;
    fs::path logs_, tables_;
    std::string client_hash_, game_settings_;
    Job job_;
    Network network_;
    std::vector<Service> services_;
};

inline Result run(const Options& options, const Emit& emit, const Stop& stop) {
    try {
        Launch launch(options, emit, stop);
        return launch.run();
    } catch (const Failure& failure) {
        return failure.result();
    }
}

}  // namespace sanctuary::play
