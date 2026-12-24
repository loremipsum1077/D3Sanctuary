// Fixes in the PS3 server for play with the PC game, for a server that runs as native code.
//
// In RPCS3 these are patches of single instructions: "PC item sizes" and the guard for broken
// contacts, both in tools/bridge_patch.py. A native program can only step in where a function
// begins, so each of these acts there. See docs/native-connection.md.
//
// When the game enters one of addresses(), call enter(). If it is true, return to the caller
// with the new r3. If not, run the game's function. The guest call below has to come through
// here as well, like any other call.
#pragma once
#ifndef D3_ACCESS
#define D3_ACCESS(address, size, write) ((void)0)
#endif
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace pc_v1 {

class Fixes {
public:
    static constexpr uint32_t ITEM_SIZE = 0x425704, CONTACTS = 0xB1193C;

    // Runs the guest function at this code address on the current guest thread, with these
    // values in r2, r1, r3 and r4, and returns its r3.
    using GuestCall = std::function<uint64_t(uint32_t code, uint32_t r2, uint64_t r1, uint64_t r3, uint64_t r4)>;
    // Reports a broken contact. Can come from any thread, one at a time.
    using Log = std::function<void(const std::string&)>;

    // memory is the host address of guest address 0.
    Fixes(uint8_t* memory, GuestCall call, Log log)
        : memory(memory), guest(std::move(call)), log(std::move(log)) {}

    static std::vector<uint32_t> addresses() { return {ITEM_SIZE, CONTACTS}; }

    // Before the server runs: "item_sizes" or "contacts".
    void switch_off(const std::string& name) {
        if (name == "item_sizes") off.insert(ITEM_SIZE);
        else if (name == "contacts") off.insert(CONTACTS);
        else throw std::invalid_argument("no fix named " + name);
    }

    bool enter(uint32_t address, uint64_t r1, uint64_t& r3) {
        if (off.count(address)) return false;
        if (address == ITEM_SIZE) {
            r3 = guest(DRAWN_SIZE, TOC, r1, r3, 0);
            return true;
        }
        if (address == CONTACTS) {
            return leave_out_broken(r1, uint32_t(r3));
        }
        return false;
    }

private:
    static constexpr uint32_t TOC = 0xE92780;
    // This function always says no on PS3, where every item takes one square. The game
    // still has the PC's rule, for weapons and armor two squares tall, in the function after it.
    static constexpr uint32_t DRAWN_SIZE = 0x42570C;

    uint8_t* memory;
    GuestCall guest;
    Log log;
    std::set<uint32_t> off;
    std::mutex lock;
    std::set<uint32_t> single;      // worlds whose next call goes to the game's function
    uint32_t left_out = 0;

    uint32_t read32(uint32_t at) const {
        D3_ACCESS(at, 4, false);
        const uint8_t* p = memory + at;
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }
    void write32(uint32_t at, uint32_t value) {
        D3_ACCESS(at, 4, true);
        for (int i = 0; i < 4; ++i) memory[at + i] = uint8_t(value >> (24 - 8 * i));
    }

    // B1193C goes through a world's contacts between bodies. It has room on the stack for four
    // points of each. Once in RPCS3 a contact had a count over 100, for an unknown reason, and
    // the game wrote over its stack. If there is such a contact, the game's own function runs
    // once for each of the good ones, with a list that holds only that one.
    bool leave_out_broken(uint64_t stack, uint32_t world) {
        constexpr uint32_t LIST = 0xFC, LENGTH = 0x114, CONTACT = 0x1F0, POINTS = 0x1EC, MOST = 4;
        {
            std::lock_guard<std::mutex> hold(lock);
            if (single.erase(world)) return false;      // the call from below
        }
        const uint32_t list = read32(world + LIST), length = read32(world + LENGTH);
        std::vector<uint32_t> good;
        for (uint32_t i = 0; int32_t(i) < int32_t(length); ++i) {
            const uint32_t contact = list + i * CONTACT, points = read32(contact + POINTS);
            if (points <= MOST) {
                good.push_back(contact);
                continue;
            }
            std::lock_guard<std::mutex> hold(lock);
            log("contact with " + std::to_string(points) + " points left out, number " +
                std::to_string(++left_out));
        }
        if (int32_t(length) <= 0 || good.size() == length) return false;
        write32(world + LENGTH, 1);
        for (uint32_t contact : good) {
            write32(world + LIST, contact);
            {
                std::lock_guard<std::mutex> hold(lock);
                single.insert(world);
            }
            guest(CONTACTS, TOC, stack, world, 0);
        }
        write32(world + LIST, list);
        write32(world + LENGTH, length);
        return true;
    }
};

}  // namespace pc_v1
