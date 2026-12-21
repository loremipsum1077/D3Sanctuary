#include "full_heroes.hpp"
#include <cstdio>
#include <exception>
#include <memory>
#include "../src/storage/storage.hpp"

namespace {
namespace storage = sanctuary::storage;

std::unique_ptr<storage::InUse> in_use;
std::unique_ptr<storage::Saves> saves;
std::string opened;

storage::Saves* get(const std::string& data_dir) {
    if (!saves || data_dir != opened) {
        saves = std::make_unique<storage::Saves>(std::filesystem::u8path(data_dir));
        opened = data_dir;
    }
    return saves.get();
}
}  // namespace

bool open_saves(const std::string& data_dir) {
    try {
        const auto folder = std::filesystem::u8path(data_dir);
        if (!folder.is_absolute()) {
            std::fprintf(stderr, "heroes: D3_DATA_DIR must be an absolute path\n");
            return false;
        }
        std::filesystem::create_directories(folder);
        in_use = std::make_unique<storage::InUse>(folder, "game");
        if (!in_use->owned()) {
            std::fprintf(stderr, "heroes: another game server or a restore is using the saves\n");
            return false;
        }
        get(data_dir);
        return true;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "heroes: %s\n", error.what());
        return false;
    }
}

bool read_stored_hero(const std::string& data_dir, uint64_t id, StoredHero& out) {
    try {
        auto* store = get(data_dir);
        const auto hero = store->hero(static_cast<int64_t>(id));
        if (!hero) return false;
        out = {};
        out.id = static_cast<uint64_t>(hero->id);
        out.name = hero->name;
        out.type = hero->class_gbid;
        out.hardcore = hero->hardcore;
        out.female = hero->female;
        out.seasonal = hero->seasonal;
        out.progress = hero->progress;
        out.account = store->account_save(hero->account, hero->hardcore, hero->seasonal);
        return true;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "heroes: %s\n", error.what());
    }
    return false;
}

bool write_stored_hero(const std::string& data_dir, const StoredHero& hero) {
    try {
        get(data_dir)->save_progress(static_cast<int64_t>(hero.id), hero.progress, hero.account);
        return true;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "heroes: %s\n", error.what());
        return false;
    }
}
