#include "timer_host.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void check(bool ok, const char* step) {
    if (!ok) throw std::runtime_error(step);
}

void expect(std::optional<float> actual, float expected, const char* step) {
    if (!actual || !std::isfinite(*actual) || std::abs(*actual - expected) > 0.001f) {
        std::cerr << "expected " << expected << " got " << actual.value_or(-1) << '\n';
        throw std::runtime_error(step);
    }
}

ActorID fighter(TimerSession& sim, float health, float regen) {
    auto id = sim.spawn();
    check(sim.set_stat(id, ATTRIBUTE_HITPOINTS_MAX, health) &&
          sim.set_stat(id, ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND, regen) &&
          sim.start_regeneration(id, 1, health), "spawn");
    return id;
}

void duel() {
    TimerSession sim;
    auto a = fighter(sim, 50, 6);
    auto b = fighter(sim, 40, 9);
    auto& first = ACDGet(ActorGet(a)->idACD);
    auto& second = ACDGet(ActorGet(b)->idACD);
    check(!sim.strike(a, b, 1), "unpublished actor");
    sim.advance(21);
    expect(sim.strike(a, b, 18), 18, "opening blow");
    expect(sim.strike(b, a, 24), 24, "counterattack");
    expect(sim.stat(a, ATTRIBUTE_HITPOINTS_CUR), 26, "first wounded");
    expect(sim.stat(b, ATTRIBUTE_HITPOINTS_CUR), 22, "second wounded");
    expect(second.AttributesGetFloat(ATTRIBUTE_LAST_DAMAGE_AMOUNT), -18, "damage recorded");
    sim.advance(41);
    expect(sim.stat(a, ATTRIBUTE_HITPOINTS_CUR), 28, "first recovers");
    expect(sim.stat(b, ATTRIBUTE_HITPOINTS_CUR), 25, "second recovers");
    expect(sim.strike(b, a, 23), 23, "second counter");
    // Synthetic ongoing damage uses the negative regeneration path.
    sim.set_stat(a, ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND, -9);
    expect(sim.strike(a, b, 30), 25, "overkill");
    check(!second.IsAlive() && first.IsAlive(), "direct death");
    check(!sim.strike(b, a, 5) && !sim.strike(a, b, 5), "dead combatant");
    sim.advance(60);
    expect(sim.stat(a, ATTRIBUTE_HITPOINTS_CUR), 2, "ongoing damage");
    expect(sim.stat(b, ATTRIBUTE_HITPOINTS_CUR), 0, "no resurrection");
    sim.advance(80);
    check(!first.IsAlive(), "ongoing death");
    expect(sim.stat(a, ATTRIBUTE_HITPOINTS_CUR), 0, "zero floor");
    sim.advance(100);
    check(sim.dispatched.empty(), "no recurring dead updates");
    check(sim.retire(a) && sim.retire(b), "retirement");
    sim.advance(120);
    check(!ActorTryToGet(a) && !ActorTryToGet(b), "cleanup");
    auto c = fighter(sim, 10, 0);
    sim.advance(140);
    check(!sim.strike(a, c, 1) && !sim.strike(c, b, 1), "expired handles");
}

void reduction() {
    TimerSession sim;
    auto a = fighter(sim, 100, 0);
    auto b = fighter(sim, 100, 0);
    sim.advance(30);
    auto& target = ACDGet(ActorGet(b)->idACD);
    target.AttributesSetFloat(MakeAttribKey(ATTRIBUTE_DAMAGE_REDUCTION_TOTAL, 0), 30);
    expect(sim.strike(a, b, 20), 0, "fully absorbed");
    expect(sim.strike(a, b, 15), 5, "remaining protection");
    sim.advance(45);
    expect(sim.strike(a, b, 20), 5, "half recharge");
    sim.advance(75);
    expect(sim.strike(a, b, 40), 10, "full recharge");
    expect(sim.stat(b, ATTRIBUTE_HITPOINTS_CUR), 80, "damage after reduction");
}

void defenses() {
    TimerSession sim;
    auto a = fighter(sim, 100, 0);
    auto b = fighter(sim, 100, 0);
    sim.advance(21);
    auto& source = ACDGet(ActorGet(a)->idACD);
    auto& target = ACDGet(ActorGet(b)->idACD);
    check(!sim.strike(a, a, 1) && !sim.strike(a, b, 0) && !sim.strike(a, b, -1) &&
          !sim.strike(a, b, std::numeric_limits<float>::infinity()) &&
          !sim.strike(a, b, std::numeric_limits<float>::quiet_NaN()), "invalid hit");
    for (auto flag : {ATTRIBUTE_INVULNERABLE, ATTRIBUTE_NO_DAMAGE, ATTRIBUTE_HITPOINTS_FROZEN}) {
        target.AttributesSetInt(flag, 1);
        expect(sim.strike(a, b, 100), 0, "protected");
        target.AttributesSetInt(flag, 0);
    }
    source.AttributesSetInt(ATTRIBUTE_DOES_FAKE_DAMAGE, 1);
    // Exceed the pool's block size to exercise early-return node reuse.
    for (int i = 0; i < 128; ++i)
        expect(sim.strike(a, b, 100), 0, "fake damage");
    source.AttributesSetInt(ATTRIBUTE_DOES_FAKE_DAMAGE, 0);
    target.AttributesSetFloat(ATTRIBUTE_DAMAGE_CAP_PERCENT, 0.25f);
    expect(sim.strike(a, b, 120), 75, "health floor");
    target.AttributesSetFloat(ATTRIBUTE_DAMAGE_CAP_PERCENT, 0);
    expect(sim.strike(a, b, 25), 25, "exact lethal");
    check(!target.IsAlive(), "dead");
}
} // namespace

int main() try {
    duel();
    defenses();
    reduction();
    std::cout << "combat: passed ticks=120 direct_deaths=1 ongoing_deaths=1\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "combat: failed " << error.what() << '\n';
    return 1;
}
