#pragma once
// Heroes in the data folder's databases (docs/DATABASES.md). The login server
// creates them. This process reads them and saves their progress.
#include <cstdint>
#include <string>

struct StoredHero {
    uint64_t id = 0;
    std::string name;
    uint32_t type = 0;
    bool hardcore = false, female = false, seasonal = false;
    std::string progress, account;  // Saved definitions. Empty until the first save.
};

// Mark the saves as in use for as long as this process runs. False if they cannot
// be opened, or a restore holds them.
bool open_saves(const std::string& data_dir);
bool read_stored_hero(const std::string& data_dir, uint64_t id, StoredHero& hero);
bool write_stored_hero(const std::string& data_dir, const StoredHero& hero);
