// The player's hero and account, for a PS3 server that runs as native code.
//
// A joining player gets both from the console's party, and the server puts what it saves back
// there. This makes a party of one from the file that play.py writes, and writes a numbered
// file each time the server saves. See docs/player-setup.md.
//
// It needs three things from the program that runs the server:
//  - load() after the server's start-up and before a game starts
//  - at each address in HOOKS, call enter() and return if it says so instead of running the
//    game's code
//  - BLOCK_SIZE bytes of zeroed guest memory that nothing else uses
#pragma once
#ifndef D3_ACCESS
#define D3_ACCESS(address, size, write) ((void)0)
#endif
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace player {

constexpr uint32_t PARTY = 0xE8EF7C;            // pointer to the party
constexpr uint32_t PARSE = 0x9950DC;            // reads a message from bytes
constexpr uint32_t SERIALIZE = 0x995834;        // writes a message as bytes
constexpr uint32_t HANDICAP = 0x40011C;         // the difficulty setting, needs the game's thread
constexpr uint32_t SEND = 0x4EBC5C;             // sends a message: (list, number, data, size)
constexpr uint32_t SAVE = 0x69C570;             // saves each player in a list
constexpr uint32_t HOOKS[] = {SEND, SAVE};

class Player {
public:
    // Runs the guest function at a code address with r3 to r6, and returns its r3. It must
    // pass through the program's hooks like any other call.
    using GuestCall = std::function<uint64_t(uint32_t code, uint64_t, uint64_t, uint64_t, uint64_t)>;

private:
    struct Kind { uint32_t constructor, offset, limit; };   // offset in the block, largest size
    static constexpr uint32_t PARTY_SIZE = 0x3DC, MEMBER = 0xA4, MEMBER_SIZE = 0xA0, NAME_SIZE = 0x44;
    static constexpr uint32_t USER = 0x3E0, LISTS = 0x540, BUFFER = 0x600, BUFFER_SIZE = 0x10000;
    static constexpr Kind HERO{0x58F49C, 0x420, 0x10000}, ACCOUNT{0x518220, 0x4A0, 0x8000};
    static constexpr uint32_t FIRST_COUNTER = 351, SAVED = 343;     // message numbers

public:
    static constexpr uint32_t BLOCK_SIZE = BUFFER + BUFFER_SIZE;

    // memory is the host address of guest address 0. session is the folder play.py made.
    Player(uint8_t* memory, uint32_t block, GuestCall call, std::filesystem::path session)
        : memory(memory), block(block), guest(std::move(call)), session(std::move(session)) {
        if (block % 16) throw std::invalid_argument("the block must start at a multiple of 16");
    }

    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    // The party member's user, for Connections::set_user.
    uint32_t user() const { return block + USER; }

    // Optional session clock for deterministic comparisons.
    std::function<uint32_t()> timestamp = [] { return uint32_t(std::time(nullptr)); };

    // Makes the party. Call it once, on a thread that can run guest code.
    void load(bool host = false) {
        if (read32(PARTY)) throw std::runtime_error("there is a party already");
        if (std::filesystem::exists(record(1)))
            throw std::runtime_error("this session was already played, make a new one");
        std::string name, hero, account;
        read_player(name, hero, account);
        make(HERO, hero);
        make(ACCOUNT, account);

        // The values that the game's own constructor (3E0C4) gives a party. That one also joins
        // the console's network list, which a server without a console must stay out of.
        write32(block + 0x14, 4);
        D3_ACCESS(block + 0x48, 1, true);
        memory[block + 0x48] = 0xFF;
        for (uint32_t offset : {0x74, 0x8C, 0x90, 0x9C}) write32(block + offset, 0xFFFFFFFF);
        D3_ACCESS(block + 0xA0, 1, true);
        memory[block + 0xA0] = 4;
        write32(block + 0x3C4, 4);
        write32(block + 0x3D0, 4);
        write32(block + 0x10, block + LISTS);       // three lists with room for four words
        write32(block + 0x3C0, block + LISTS + 0x10);
        write32(block + 0x3CC, block + LISTS + 0x20);
        for (uint32_t slot = 0; slot < 4; ++slot) {
            D3_ACCESS(block + MEMBER + slot * MEMBER_SIZE, 1, true);
            memory[block + MEMBER + slot * MEMBER_SIZE] = 0xFF;     // free
        }
        write32(block + 0x44, 1);       // without these two the game sees no party
        write32(block + 0x58, 1);

        // One member. The user's byte 24 stays 0: not on this console, so the game takes the
        // hero from here and not from a console profile.
        write32(user() + 4, 1);         // uses: ours, so the game never deletes it
        uint32_t member = block + MEMBER;
        D3_ACCESS(member, 1, true);
        memory[member] = 0;             // slot
        write32(member + 4, user());
        write32(member + 0xC, host ? 1 : 2);  // 5D00C and 5D024
        D3_ACCESS(member + 0x12, name.size(), true);
        std::memcpy(memory + member + 0x12, name.data(), name.size());
        write32(member + 0x88, block + ACCOUNT.offset);
        write32(member + 0x8C, block + HERO.offset);
        write32(PARTY, block);
    }

    // Call this where the game enters a function in HOOKS, with its r3 to r6. True means that
    // the function is done: return to its caller.
    bool enter(uint32_t address, uint64_t r3, uint64_t r4, uint64_t r5, uint64_t r6) {
        if (address == SEND) {
            uint32_t number = uint32_t(r4), index = number - FIRST_COUNTER;
            if (index < 3) counters[index] += read32(uint32_t(r5) + 8);
            if (number == SAVED) stored = true;
            return false;
        }
        if (address != SAVE || saving) return false;
        saving = true;
        guest(SAVE, r3, r4, r5, r6);
        saving = false;
        if (stored) write_record();     // else nobody was saved
        return true;
    }

private:
    std::filesystem::path record(int number) const {
        char name[32];
        std::snprintf(name, sizeof name, "saved-%06d.bin", number);
        return session / name;
    }

    // "D3PLAYER", then the name, hero and account, each after its size.
    void read_player(std::string& name, std::string& hero, std::string& account) const {
        std::ifstream file(session / "player.bin", std::ios::binary);
        std::string all{std::istreambuf_iterator<char>(file), {}};
        if (all.compare(0, 8, "D3PLAYER")) throw std::runtime_error("no player.bin made by play.py");
        size_t at = 8;
        for (std::string* part : {&name, &hero, &account}) {
            if (all.size() - at < 4) throw std::runtime_error("player.bin is cut off");
            uint32_t size = get32(all.data() + at);
            at += 4;
            if (all.size() - at < size) throw std::runtime_error("player.bin is cut off");
            *part = all.substr(at, size);
            at += size;
        }
        if (at != all.size() || name.size() >= NAME_SIZE || hero.size() > HERO.limit
            || account.size() > ACCOUNT.limit)
            throw std::runtime_error("player.bin holds too much");
    }

    // A message as the game's own object, so that the game can copy to and from it.
    void make(const Kind& kind, const std::string& data) {
        uint32_t message = block + kind.offset;
        guest(kind.constructor, message, 0, 0, 0);
        D3_ACCESS(block + BUFFER, data.size(), true);
        std::memcpy(memory + block + BUFFER, data.data(), data.size());
        if (uint32_t(guest(PARSE, message, block + BUFFER, data.size(), 0)) != 1)
            throw std::runtime_error("the game refuses the hero or account");
    }

    std::string bytes(uint32_t offset) {
        uint32_t message = read32(block + MEMBER + offset);
        // The game's function gets the size the same way, but does not return it.
        uint32_t size = uint32_t(guest(read32(read32(read32(message) + 0x24)), message, 0, 0, 0));
        if (size > BUFFER_SIZE
            || uint32_t(guest(SERIALIZE, message, block + BUFFER, BUFFER_SIZE, 0)) != 1)
            throw std::runtime_error("the game cannot write the hero or account");
        D3_ACCESS(block + BUFFER, size, false);
        return {reinterpret_cast<char*>(memory) + block + BUFFER, size};
    }

    // "D3SAVED1", the time, the difficulty setting and what the three counters went up since the
    // last file, then the hero and account, each after its size.
    void write_record() {
        std::string hero = bytes(0x8C), account = bytes(0x88), out = "D3SAVED1";
        for (uint32_t value : {timestamp(), uint32_t(guest(HANDICAP, 0, 0, 0, 0)),
                               counters[0], counters[1], counters[2]})
            put32(out, value);
        for (const std::string* part : {&hero, &account}) {
            put32(out, uint32_t(part->size()));
            out += *part;
        }
        auto temporary = session / "saved.tmp";
        std::ofstream file(temporary, std::ios::binary);
        file << out;
        file.close();
        if (!file) throw std::runtime_error("cannot write to the session folder");
        std::filesystem::rename(temporary, record(records + 1));
        ++records;
        stored = false;
        std::fill_n(counters, 3, 0);
    }

    static uint32_t get32(const char* p) {
        auto b = reinterpret_cast<const uint8_t*>(p);
        return uint32_t(b[0]) << 24 | b[1] << 16 | b[2] << 8 | b[3];
    }
    static void put32(std::string& out, uint32_t v) {
        for (int shift : {24, 16, 8, 0}) out += char(v >> shift);
    }
    uint32_t read32(uint32_t a) const { D3_ACCESS(a, 4, false); return get32(reinterpret_cast<char*>(memory) + a); }
    void write32(uint32_t a, uint32_t v) {
        D3_ACCESS(a, 4, true);
        for (int i = 0; i < 4; ++i) memory[a + i] = uint8_t(v >> (24 - 8 * i));
    }

    uint8_t* memory;
    uint32_t block;
    GuestCall guest;
    std::filesystem::path session;
    uint32_t counters[3] = {};      // monsters, elites, gold
    int records = 0;
    bool saving = false, stored = false;
};

static_assert(Player::BLOCK_SIZE % 16 == 0);

}  // namespace player
