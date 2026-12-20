#pragma once
// The hero store that the login server creates. Progress is kept in separate
// files beside it, so this process never changes the list itself.
#include <cstdint>
#include <string>

struct StoredHero {
    uint64_t id = 0;
    std::string name;
    uint32_t type = 0;
    bool hardcore = false, female = false;
    std::string progress, account;  // Saved definitions. Empty until the first save.
};

bool read_stored_hero(const std::string& store, uint64_t id, StoredHero& hero);
bool write_stored_hero(const std::string& store, const StoredHero& hero);
