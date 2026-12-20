#include "timer_host.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
void check(bool ok, const char* stage) {
    if (!ok) throw std::runtime_error(stage);
}

bool modified(AttribGroupID group, FastAttribKey key) {
    FastAttribModifiedIterator it(group);
    while (FastAttribModifiedIterate(it))
        if (it.tEntryBuffer.tKey == key) return true;
    return false;
}

void test_formulas() {
    TimerSession sim;
    const auto id = sim.spawn();
    const auto group = ACDGet(ActorGet(id)->idACD).idFastAttrib;
    check(!sim.set_stat(id, ATTRIBUTE_STRENGTH_TOTAL, 999) &&
          !sim.set_stat(id, ATTRIBUTE_STRENGTH, std::numeric_limits<float>::infinity()) &&
          !sim.set_attribute(id, 1485, 0, 2) &&
          !sim.set_attribute(id, ATTRIBUTE_ATTRIBUTE_TIMER, 13, 1), "input guard");
    check(sim.set_stat(id, ATTRIBUTE_STRENGTH, 80) &&
          sim.set_stat(id, ATTRIBUTE_STRENGTH_ITEM, 20) &&
          sim.set_stat(id, ATTRIBUTE_STRENGTH_BONUS_PERCENT, 0.5f) &&
          sim.set_stat(id, ATTRIBUTE_VITALITY, 10) &&
          sim.set_stat(id, ATTRIBUTE_HITPOINTS_FACTOR_VITALITY, 4), "base writes");
    sim.advance(19);
    check(sim.stat(id, ATTRIBUTE_STRENGTH_TOTAL) == 0, "early read");
    sim.advance(20);
    check(sim.stat(id, ATTRIBUTE_STRENGTH_TOTAL) == 150, "strength formula");
    check(sim.stat(id, ATTRIBUTE_VITALITY_TOTAL) == 10, "vitality formula");
    check(sim.stat(id, ATTRIBUTE_HITPOINTS_TOTAL_FROM_VITALITY) == 40, "nested formula");
    check(modified(group, ATTRIBUTE_STRENGTH_TOTAL), "changed key");
    FastAttribClearModified(group);
    check(!modified(group, ATTRIBUTE_STRENGTH_TOTAL), "clear changes");
    check(sim.set_stat(id, ATTRIBUTE_STATS_ALL_BONUS, 4), "shared bonus");
    check(sim.stat(id, ATTRIBUTE_STRENGTH_TOTAL) == 150, "previous snapshot");
    sim.advance(40);
    check(sim.stat(id, ATTRIBUTE_STRENGTH_TOTAL) == 156 &&
          sim.stat(id, ATTRIBUTE_HITPOINTS_TOTAL_FROM_VITALITY) == 56, "dependency propagation");
    FastAttribClearModified(group);
    sim.set_stat(id, ATTRIBUTE_STATS_ALL_BONUS, 4);
    sim.advance(60);
    check(!modified(group, ATTRIBUTE_STRENGTH_TOTAL), "unchanged value");
    check(sim.retire(id), "retire");
    sim.advance(61);
    check(!FastAttribGroupIsValid(group) && !sim.stat(id, ATTRIBUTE_STRENGTH), "release");
}

void test_armor() {
    TimerSession sim;
    const auto id = sim.spawn();
    const auto actor = ACDGet(ActorGet(id)->idACD).idFastAttrib;
    sim.set_stat(id, ATTRIBUTE_STRENGTH, 10);
    sim.set_stat(id, ATTRIBUTE_DEXTERITY, 6);
    sim.set_stat(id, ATTRIBUTE_INTELLIGENCE, 9);
    sim.set_stat(id, ATTRIBUTE_ARMOR, 5);
    sim.set_stat(id, ATTRIBUTE_ARMOR_BONUS_PERCENT, 0.25f);
    sim.advance(20);
    check(sim.stat(id, ATTRIBUTE_DEXTERITY_TOTAL) == 6 &&
          sim.stat(id, ATTRIBUTE_INTELLIGENCE_TOTAL) == 9, "primary stats");
    check(sim.stat(id, ATTRIBUTE_ARMOR_TOTAL) == 26, "base armor");
    const auto item = FastAttribGroupCreate(FAT_ITEM, -1);
    FastAttribSetValueFloat(item, ATTRIBUTE_ARMOR_ITEM, 0.5f);
    FastAttribGroupApplyDirty(item);
    check(FastAttribGetValueFloat(item, ATTRIBUTE_ARMOR_ITEM_TOTAL) == 1, "minimum armor");
    FastAttribSetValueFloat(item, ATTRIBUTE_ARMOR_ITEM, 8);
    FastAttribSetValueFloat(item, ATTRIBUTE_ARMOR_BONUS_ITEM, 2);
    FastAttribSetValueFloat(item, ATTRIBUTE_ARMOR_ITEM_PERCENT, 0.25f);
    FastAttribMerge(actor, item);
    FastAttribGroupApplyDirty(actor);
    check(FastAttribGetValueFloat(item, ATTRIBUTE_ARMOR_ITEM_SUBTOTAL) == 12 &&
          FastAttribGetValueFloat(item, ATTRIBUTE_ARMOR_ITEM_TOTAL) == 12, "item armor");
    check(sim.stat(id, ATTRIBUTE_ARMOR_TOTAL) == 41, "equipped armor");
    FastAttribGroupDelete(item);
    FastAttribGroupApplyDirty(actor);
    check(sim.stat(id, ATTRIBUTE_ARMOR_TOTAL) == 26, "unequipped armor");
}

void test_pool_growth() {
    TimerSession sim;
    std::vector<AttribGroupID> groups;
    // Cross the first chained block and leave both blocks populated at shutdown.
    for (int i = 0; i < 1025; ++i) {
        auto group = FastAttribGroupCreate(FAT_SIMPLE, -1);
        check(FastAttribGroupIsValid(group), "allocate group");
        groups.push_back(group);
        FastAttribSetValueInt(group, ATTRIBUTE_DEATH_COUNT, i + 1);
    }
    check(FastAttribGetValueInt(groups.front(), ATTRIBUTE_DEATH_COUNT) == 1 &&
          FastAttribGetValueInt(groups.back(), ATTRIBUTE_DEATH_COUNT) == 1025, "block lookup");
    const auto old = groups[17];
    FastAttribGroupDelete(old);
    const auto fresh = FastAttribGroupCreate(FAT_SIMPLE, -1);
    check(!FastAttribGroupIsValid(old) && FastAttribGroupIsValid(fresh) &&
          FastAttribGetValueInt(fresh, ATTRIBUTE_DEATH_COUNT) == 0, "group reuse");
}

void test_groups() {
    TimerSession sim;
    const auto parent = FastAttribGroupCreate(FAT_SIMPLE, -1);
    const auto child = FastAttribGroupCreate(FAT_SIMPLE, -1);
    const FastAttribKey count(ATTRIBUTE_DEATH_COUNT);
    const FastAttribKey level(ATTRIBUTE_HIGHEST_UNLOCKED_RIFT_LEVEL);
    check(FastAttribGetValueInt(parent, level) == 13, "nonzero default");
    FastAttribSetValueInt(parent, count, 3);
    FastAttribSetValueInt(child, count, 5);
    FastAttribSetValueInt(parent, level, 30);
    FastAttribSetValueInt(child, level, 22);
    FastAttribMerge(parent, child);
    check(FastAttribGetValueInt(parent, count) == 8 &&
          FastAttribGetValueInt(parent, level) == 30, "sum and maximum");
    FastAttribSetValueInt(child, count, 7);
    check(FastAttribGetValueInt(parent, count) == 10, "dirty parent");
    FastAttribUnmerge(parent, child);
    check(FastAttribGetValueInt(parent, count) == 3, "unmerge");
    FastAttribSetValueInt(parent, count, 0);
    check(!FastAttribExists(parent, count), "return to default");
    FastAttribGroupDelete(child);
    FastAttribGroupDelete(parent);
}
} // namespace

int main() try {
    test_formulas();
    test_armor();
    test_groups();
    test_pool_growth();
    std::cout << "attributes: passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "attributes: failed " << e.what() << '\n';
    return 1;
}
