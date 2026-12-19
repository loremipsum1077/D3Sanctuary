#include "lock.hpp"
#include "world.hpp"
#include <chrono>
#include <csignal>
#include <fstream>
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

// All string values in the wire format come from fixed literals.
struct Output {
    bool json = false;
    std::string command = "unknown";

    int report(const char* code, int result, const char* state = "unknown",
               const SimulationResult* run = nullptr) const {
        if (json) {
            std::cout << "{\"schema\":1,\"version\":\"" D3_VERSION "\",\"command\":\""
                      << command << "\",\"ok\":" << (result == 0 ? "true" : "false")
                      << ",\"code\":\"" << code << "\",\"state\":\"" << state
                      << "\",\"playable\":false";
            if (command == "doctor")
                std::cout << R"(,"capabilities":{"synthetic":true,"retail":false,"nsd3recomp":false,"saves":false})";
            if (run)
                std::cout << ",\"ticks\":" << run->ticks << ",\"players\":" << run->players
                          << ",\"moves\":" << run->moves << ",\"rejected\":" << run->rejected
                          << ",\"finalCell\":[" << run->final_cell.x
                          << "," << run->final_cell.y << "]";
            std::cout << "}" << std::endl;
        } else {
            std::cout << command << ": " << code << " (" << state << ")";
            if (run)
                std::cout << " ticks=" << run->ticks << " players=" << run->players
                          << " moves=" << run->moves << " rejected=" << run->rejected
                          << " finalCell=(" << run->final_cell.x << "," << run->final_cell.y << ")";
            std::cout << std::endl;
        }
        return result;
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

int manage(const Output& out, const fs::path& root, bool synthetic) {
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
        return out.report("saves_unavailable", 3);
    if (command == "start" && !synthetic)
        return out.report("runtime_unavailable", 3);

    std::optional<InstanceLock> process;
    {
        // Serialize requests so a delayed stop cannot reach a replacement process.
        InstanceLock control(root / "control.lock");
        if (!control.owned()) return out.report("busy", 4);
        process.emplace(instance);
        if (!process->owned()) {
            if (command == "start")
                return out.report("already_running", 4, "synthetic");
            if (command == "stop") {
                touch(stop);
                for (int i = 0; i < 100; ++i) {
                    std::this_thread::sleep_for(25ms);
                    if (InstanceLock(instance).owned())
                        return out.report("stopped", 0, "stopped");
                }
                return out.report("stop_timeout", 4, "synthetic");
            }
            using Clock = fs::file_time_type::clock;
            if (!fs::is_regular_file(pulse) || Clock::now() - fs::last_write_time(pulse) > 3s)
                return out.report("heartbeat_stale", 4, "synthetic");
            return out.report("running", 0, "synthetic");
        }
        if (command != "start")
            return out.report("stopped", 0, "stopped");

        clear_request(stop);
        touch(pulse);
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

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    Output out;
    try {
        fs::path root;
        bool synthetic = false;
        bool walk = false;
        bool invalid = false;
        for (int i = 1; i < argc; ++i) {
            const fs::path arg(argv[i]);
            if (arg == "--json" && !out.json) out.json = true;
            else if (arg == "--synthetic" && !synthetic) synthetic = true;
            else if (arg == "--walk" && !walk) walk = true;
            else if (arg == "--data-dir" && root.empty() && i + 1 < argc
                     && fs::path(argv[i + 1]).native().find(fs::path("--").native()) != 0)
                root = argv[++i];
            else if (out.command == "unknown" &&
                     (arg == "simulate" || arg == "doctor" || arg == "setup" || arg == "start" ||
                      arg == "status" || arg == "stop" || arg == "backup" || arg == "restore"))
                out.command = arg.string();
            else invalid = true;
        }
        if (out.command == "simulate" && !invalid && !synthetic && root.empty())
            return walk ? simulate_walk(out) : simulate(out);
        if (invalid || walk || root.empty() || out.command == "unknown" || out.command == "simulate" ||
            (synthetic && out.command != "start")) {
            if (!out.json)
                std::cout << "Usage: d3sanctuary simulate [--walk] [--json]\n"
                             "       d3sanctuary doctor|setup|start|status|stop|backup|restore "
                             "--data-dir DIR [--json] [--synthetic (start only)]\n";
            return out.report("invalid_arguments", 2);
        }
        return manage(out, root, synthetic);
    } catch (const std::exception&) {
        if (out.command == "simulate") return out.report("simulation_failed", 6);
        return out.report("storage_error", 5);
    }
}
