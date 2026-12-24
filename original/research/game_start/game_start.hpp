// Starts and runs the PS3 server's games without the client's graphics, sound and loading
// screen, for a server that runs as native code. See docs/game-start-cuts.md.
//
// After the 49 start-up rows, the program that runs the server makes a GameStart. Then it
//  - calls enter() whenever one of addresses() or an is_client() address is entered, and does
//    what it says: run the game's function, return to the caller with regs.r3, or stop
//  - starts a game with the game's own function for it (3FFA1C)
// The entries are in game_start.inc. Each can be switched off, and each use is logged.
#pragma once
#ifndef D3_ACCESS
#define D3_ACCESS(address, size, write) ((void)0)
#endif
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iterator>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace game_start {

enum class Action { Original, Return, Stop };

struct Registers {
    uint64_t r3, r4, lr;
};

class GameStart {
public:
    // Runs the guest function at this address on the current guest thread. It takes no arguments.
    using GuestCall = std::function<void(uint32_t code)>;
    // Reports one use of an entry. Can come from any thread, one at a time.
    using Log = std::function<void(const std::string&)>;

    // memory is the host address of guest address 0. minutes is the time zone, ahead of UTC.
    GameStart(uint8_t* memory, GuestCall call, Log log, int minutes = 0)
        : memory_(memory), call_(std::move(call)), log_(std::move(log)), minutes_(minutes) {}

    void switch_off(const std::string& name) {
        for (const Entry& e : entries())
            if (name == e.name) {
                off_.insert(name);
                return;
            }
        if (name != "controller") throw std::invalid_argument("no entry named " + name);
        off_.insert(name);
    }

    // The functions that need enter(), besides the client's.
    static std::vector<uint32_t> addresses() {
        std::vector<uint32_t> all;
        for (const Entry& e : entries())
            if (e.address != CLIENT) all.push_back(e.address);
        return all;
    }

    // Client code that the server is not known to need. The preload code between the two
    // ranges loads the server's files too.
    static bool is_client(uint32_t address) {
        return address >= CLIENT && address < 0x3ab000 && !(address >= 0x313000 && address < 0x32b000) &&
               !std::binary_search(std::begin(ALLOW), std::end(ALLOW), address);
    }

    Action enter(uint32_t address, Registers& regs) {
        for (const Entry& e : entries())
            if (e.address == address && address != CLIENT)
                return off_.count(e.name) ? Action::Original : run(e, regs);
        if (is_client(address) && !off_.count("client")) {
            say("client", address, regs, "stopped: the client's code was called");
            return Action::Stop;
        }
        return Action::Original;
    }

private:
    struct Entry {
        const char* name;
        uint32_t address;
    };
    static const std::vector<Entry>& entries() {
        static const std::vector<Entry> all{
#define CUT(name, address) {#name, address},
#define TRAP CUT
#define SETTING(name, address, value)
#include "game_start.inc"
#undef CUT
#undef TRAP
#undef SETTING
        };
        return all;
    }
    enum Address : uint32_t {
#define CUT(name, address) name = address,
#define TRAP CUT
#define SETTING(name, address, value) name##_at = address, name##_value = value,
#include "game_start.inc"
#undef CUT
#undef TRAP
#undef SETTING
        CLIENT = client,
        BLOCK = 0xf3298c,         // pointer to the client's block, whose +7BC part has the drawing flags
        PRELOADED = 0xf1f20c,     // whether the file lists for games are loaded
        DATA_PATH = 0xea533c,     // where the game's files are, as text
        LOAD_LISTS = 0x327950,    // loads the file lists
        DROP_LISTS = 0x327978,    // drops them
        PURGE = 0x48d784,         // frees files that are no longer needed
    };
    static constexpr uint32_t ALLOW[] = {
#define ALLOWED(address) address,
#include "allowed.inc"
#undef ALLOWED
    };

    uint8_t* memory_;
    GuestCall call_;
    Log log_;
    int minutes_;
    std::set<std::string> off_;
    std::mutex lock_;

    uint32_t load(uint32_t at) const {
        D3_ACCESS(at, 4, false);
        const uint8_t* p = memory_ + at;
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }
    void store(uint32_t at, uint32_t value) {
        D3_ACCESS(at, 4, true);
        for (int i = 0; i < 4; ++i) memory_[at + i] = uint8_t(value >> (24 - 8 * i));
    }
    std::string text(uint32_t at) const {
        std::string out;
        while (at && out.size() < 0x3ff && (D3_ACCESS(at, 1, false), memory_[at])) out += char(memory_[at++]);
        return out;
    }
    static std::string hex(uint32_t value) {
        char out[9];
        snprintf(out, sizeof out, "%x", value);
        return out;
    }
    void say(const char* name, uint32_t address, const Registers& regs, const std::string& what) {
        std::lock_guard<std::mutex> hold(lock_);
        log_(std::string(name) + " " + hex(address) + " from " + hex(uint32_t(regs.lr) - 4) + ": " + what);
    }

    // The client's start sets flag 4. The loading screen then draws, unless flag 1000 is set.
    uint32_t client_flags() const {
        uint32_t block = load(BLOCK), part = block ? load(block + 0x7bc) : 0;
        return part ? load(part) : 0;
    }

    // Why a server can't start a game with these settings, or nothing.
    std::string refusal(uint32_t settings) const {
        uint32_t parts = load(settings + 0x30), mode = load(settings + 0x2c);
        if (parts != 4) return "game parts " + std::to_string(parts) + ", a server needs 4";
        if (mode != 1 && mode != 3 && mode != 4 && mode != 5) return "unknown game mode " + std::to_string(mode);
        if (load(settings + 4) == 0xffffffff) return "no world";
        if (load(settings + 0x20) & 0x40) return "a replay";
        if (!load(BLOCK)) return "start-up row 31 has not made the client's block";
        return {};
    }

    // r3 is in nanoseconds since 2000, in whole microseconds after this.
    uint64_t local(int64_t utc) const {
        constexpr int64_t MOST = INT64_MAX / 1000;
        int64_t time = utc / 1000 - (utc % 1000 < 0) + int64_t(minutes_) * 60000000;
        return uint64_t(std::clamp(time, -MOST, MOST) * 1000);
    }

    Action run(const Entry& e, Registers& regs) {
        auto done = [&](Action action, const std::string& what) {
            say(e.name, e.address, regs, what);
            return action;
        };
        uint32_t r3 = uint32_t(regs.r3), r4 = uint32_t(regs.r4);
        switch (e.address) {
        case client_start:
            if (load(r3 + 4) == 0xffffffff) return done(Action::Return, "no world, nothing to do");
            say(e.name, e.address, regs, "loading only the lists of files");
            call_(LOAD_LISTS);
            return Action::Return;
        case client_end:
            if (client_flags() & 4) return done(Action::Stop, "stopped: the client is running");
            if (load(PRELOADED)) {
                say(e.name, e.address, regs, "dropping the lists of files");
                call_(DROP_LISTS);
                call_(PURGE);
            }
            return Action::Original;
        case loading_parts:
            return done(Action::Return, "skipped");
        case system_messages:   // too frequent to log
            return Action::Return;
        case local_time:
            regs.r3 = local(int64_t(regs.r3));
            return done(Action::Return, "time zone " + std::to_string(minutes_) + " minutes");
        case error_report: {
            bool goes_on = r3 == 2 || r3 == 0x81 || r3 == 0x84 || r3 == 0x87 || r3 == 0x88;
            std::string what = "error " + hex(r3) + ": " + text(r4);
            return done(goes_on ? Action::Return : Action::Stop, (goes_on ? "" : "stopped, ") + what);
        }
        case start_settings: {
            std::string why = refusal(r3);
            if (!why.empty()) return done(Action::Stop, "stopped: " + why);
            if (!off_.count("controller")) store(controller_at, controller_value);
            return done(Action::Original, "starting a game");
        }
        case loading_screen:
            return (client_flags() & 0x1004) == 4 ? done(Action::Stop, "stopped: the loading screen would draw")
                                                  : Action::Original;
        case file_error:
            if (text(DATA_PATH).compare(0, 9, "/dev_bdvd")) return done(Action::Original, "a file failed, the game goes on");
            return done(Action::Stop, "stopped: a file failed");
        case party_message:
            return load(r3 + 0x18) ? done(Action::Stop, "stopped: the party has a network session") : Action::Original;
        case advertise:
            return done(Action::Stop, "stopped: the game would be offered on the network");
        case exit:
            return done(Action::Stop, "stopped: the game exits with " + hex(r3));
        }
        return Action::Original;
    }
};


}  // namespace game_start
