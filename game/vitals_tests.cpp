#include "timer_host.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void check(bool ok, const char* step) {
    if (!ok) throw std::runtime_error(step);
}
void expect(std::optional<float> result, float expected, const char* step) {
    if (!result || !std::isfinite(*result) || std::abs(*result - expected) > 0.001f) {
        std::cerr << "expected " << expected << " got " << result.value_or(-9999) << '\n';
        throw std::runtime_error(step);
    }
}

void health() {
    TimerSession sim;
    const auto id = sim.spawn();
    auto& actor = ACDGet(ActorGet(id)->idACD);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_MAX, 100);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_FACTOR_LEVEL, 5);
    sim.set_stat(id, ATTRIBUTE_VITALITY, 10);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_FACTOR_VITALITY, 4);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_MAX_PERCENT_BONUS, 0.25f);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_MAX_PERCENT_BONUS_MULTIPLICATIVE, 1.5f);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND, 12);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND_BONUS, 4);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND_BONUS_FROM_SKILLS, 4);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_REGEN_BONUS_PERCENT, 0.5f);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_REGEN_REDUCTION_PERCENT, 0.5f);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND_HEALTH_GLOBE, 3);
    check(sim.start_regeneration(id, 5, 100), "start");
    sim.advance(20);
    expect(sim.stat(id, ATTRIBUTE_HITPOINTS_TOTAL_FROM_LEVEL), 20, "level bonus");
    expect(actor.GetHitPointsMaxTotal(), 300, "max health");
    expect(sim.stat(id, ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND_TOTAL), 18, "rate");
    expect(actor.GetHitPointsCurrent(), 106, "first update");
    sim.advance(60);
    expect(actor.GetHitPointsCurrent(), 118, "one second");
    actor.AttributesSetInt(ATTRIBUTE_HEALING_SUPPRESSED, 1);
    sim.advance(80);
    expect(actor.GetHitPointsCurrent(), 118, "healing suppressed");
    actor.AttributesSetInt(ATTRIBUTE_HEALING_SUPPRESSED, 0);
    actor.AttributesSetInt(ATTRIBUTE_HITPOINTS_FROZEN, 1);
    sim.advance(100);
    expect(actor.GetHitPointsCurrent(), 118, "frozen");
    actor.AttributesSetInt(ATTRIBUTE_HITPOINTS_FROZEN, 0);
    sim.set_stat(id, ATTRIBUTE_BONUS_HEALING_RECEIVED_PERCENT, 0.5f);
    sim.advance(120);
    expect(actor.GetHitPointsCurrent(), 127, "healing multiplier");
    actor.SetHitPoints(299, FALSE, TRUE);
    sim.advance(140);
    expect(actor.GetHitPointsCurrent(), 300, "heal cap");
    expect(actor.GetHitpointPercent(), 1, "full health");
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_MAX, 20);
    sim.advance(160);
    expect(actor.GetHitPointsCurrent(), 150, "lower maximum");
    actor.SetHitPoints(0, FALSE, FALSE);
    sim.advance(200);
    expect(actor.GetHitPointsCurrent(), 0, "dead actor");
}

void pools() {
    TimerSession sim;
    const auto id = sim.spawn();
    const auto primary = RESOURCE_TYPE_HATRED;
    const auto secondary = RESOURCE_TYPE_DISCIPLINE;
    check(!sim.start_regeneration(id, 1, 1, primary, primary), "duplicate pool");
    check(!sim.start_regeneration(id, 1, 1, RESOURCE_TYPE_COUNT), "invalid pool");
    check(!sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_MAX_TOTAL, 9), "derived write");
    check(!sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_MAX,
                        std::numeric_limits<float>::quiet_NaN()), "invalid value");
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_MAX, 100);
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_MAX, 100);
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_FACTOR_LEVEL, 5);
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_MAX_BONUS, 8);
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_PERCENT, 0.25f);
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_CAPACITY_USED, 20);
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_CUR, 10);
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_REGEN_PER_SECOND, 8);
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_REGEN_BONUS_PERCENT, 0.5f);
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_REGEN_PERCENT_PER_SECOND, 0.125f);
    sim.set_pool(id, secondary, ATTRIBUTE_RESOURCE_MAX, 60);
    sim.set_pool(id, secondary, ATTRIBUTE_RESOURCE_REGEN_PER_SECOND, 6);
    check(sim.start_regeneration(id, 5, 50, primary, secondary), "start dual pools");
    sim.advance(60);
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_MAX_TOTAL), 160, "pool max");
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_EFFECTIVE_MAX), 140, "reserve");
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_REGEN_TOTAL), 32, "pool rate");
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_CUR), 42, "primary");
    expect(sim.pool(id, secondary, ATTRIBUTE_RESOURCE_CUR), 6, "secondary");
    check(sim.set_attribute(id, ATTRIBUTE_RESOURCE_REGEN_STOP_REGEN, primary, 1), "stop");
    sim.advance(120);
    // BBE pops the ternary before multiplication. Only the flat term stops.
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_REGEN_TOTAL), 20, "percentage only");
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_CUR), 62, "percentage gain");
    expect(sim.pool(id, secondary, ATTRIBUTE_RESOURCE_CUR), 12, "independent");
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_REGEN_PERCENT_PER_SECOND, 0);
    sim.advance(140);
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_CUR), 62, "flat stopped");
    sim.set_attribute(id, ATTRIBUTE_RESOURCE_REGEN_STOP_REGEN, primary, 0);
    auto& actor = ACDGet(ActorGet(id)->idACD);
    actor.AttributesSetInt(ATTRIBUTE_RESOURCE_REGEN_STOP_REGEN, 1);
    sim.advance(160);
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_REGEN_TOTAL), 12, "flat restored");
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_CUR), 62, "global stop primary");
    expect(sim.pool(id, secondary, ATTRIBUTE_RESOURCE_CUR), 14, "global stop secondary");
    actor.AttributesSetInt(ATTRIBUTE_RESOURCE_REGEN_STOP_REGEN, 0);
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_CUR, 139);
    sim.advance(180);
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_CUR), 140, "cap");
    sim.set_pool(id, primary, ATTRIBUTE_RESOURCE_CAPACITY_USED, 50);
    sim.advance(200);
    expect(sim.pool(id, primary, ATTRIBUTE_RESOURCE_CUR), 110, "reduced cap");
    check(sim.retire(id), "retire");
    sim.advance(240);
    check(!sim.pool(id, secondary, ATTRIBUTE_RESOURCE_CUR), "retired pool");
}

void mana() {
    TimerSession sim;
    auto id = sim.spawn();
    auto& actor = ACDGet(ActorGet(id)->idACD);
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_MAX, 50);
    sim.set_pool(id, RESOURCE_TYPE_MANA, ATTRIBUTE_RESOURCE_MAX, 120);
    sim.set_pool(id, RESOURCE_TYPE_MANA, ATTRIBUTE_RESOURCE_GAIN_BONUS_PERCENT, 0.5f);
    actor.AttributesSetFloat(ATTRIBUTE_OOC_MANA_REGEN_PERCENT, 0.1f);
    check(sim.start_regeneration(id, 1, 50, RESOURCE_TYPE_MANA), "mana start");
    sim.advance(20);
    expect(sim.pool(id, RESOURCE_TYPE_MANA, ATTRIBUTE_RESOURCE_CUR), 0, "in combat");
    actor.inCombat = false;
    sim.advance(80);
    expect(sim.pool(id, RESOURCE_TYPE_MANA, ATTRIBUTE_RESOURCE_CUR), 18, "mana recovery with bonus");
    actor.inCombat = true;
    actor.AddResource(RESOURCE_TYPE_MANA, -8, FALSE);
    sim.advance(100);
    expect(sim.pool(id, RESOURCE_TYPE_MANA, ATTRIBUTE_RESOURCE_CUR), 10, "spend without bonus");
}

void decay() {
    TimerSession sim;
    sim.advance(80);
    auto id = sim.spawn();
    sim.set_stat(id, ATTRIBUTE_HITPOINTS_MAX, 50);
    sim.set_pool(id, RESOURCE_TYPE_FURY, ATTRIBUTE_RESOURCE_MAX, 100);
    sim.set_pool(id, RESOURCE_TYPE_FURY, ATTRIBUTE_RESOURCE_CUR, 12);
    sim.set_pool(id, RESOURCE_TYPE_FURY, ATTRIBUTE_RESOURCE_REGEN_PER_SECOND, -9);
    check(sim.start_regeneration(id, 1, 100, RESOURCE_TYPE_FURY), "late spawn");
    sim.advance(100);
    expect(sim.stat(id, ATTRIBUTE_HITPOINTS_CUR), 50, "initial hp cap");
    expect(sim.pool(id, RESOURCE_TYPE_FURY, ATTRIBUTE_RESOURCE_CUR), 9, "elapsed decay");
    sim.advance(180);
    expect(sim.pool(id, RESOURCE_TYPE_FURY, ATTRIBUTE_RESOURCE_CUR), 0, "zero floor");
}
} // namespace

int main() try {
    health();
    pools();
    mana();
    decay();
    std::cout << "vitals: passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "vitals: failed " << error.what() << '\n';
    return 1;
}
