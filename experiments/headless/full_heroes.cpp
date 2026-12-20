#include "full_heroes.hpp"
#include <cstdio>
#include <exception>
#include "../../bgs/heroes.hpp"

bool read_stored_hero(const std::string& store, uint64_t id, StoredHero& out) {
    try {
        const std::filesystem::path path = std::filesystem::u8path(store);
        for (const bgs::Hero& hero : bgs::HeroStore(path).list()) {
            if (hero.id != id) continue;
            out = {hero.id, hero.name, hero.gbid_class, hero.hardcore, hero.female,
                   bgs::read_save(bgs::hero_save_path(path, id)),
                   bgs::read_save(bgs::account_save_path(path, hero.hardcore))};
            return true;
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "heroes: %s\n", error.what());
    }
    return false;
}

bool write_stored_hero(const std::string& store, const StoredHero& hero) {
    try {
        const std::filesystem::path path = std::filesystem::u8path(store);
        bgs::write_save(bgs::account_save_path(path, hero.hardcore), hero.account);
        bgs::write_save(bgs::hero_save_path(path, hero.id), hero.progress);
        return true;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "heroes: %s\n", error.what());
        return false;
    }
}
