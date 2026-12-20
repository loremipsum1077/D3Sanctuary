#include "world.hpp"
#include <iostream>
#include <stdexcept>
#include "X/Server/System/EncounterTypes.h"
#include "timer_host.hpp"
#include "X/Common/Player.h"

void SNetworkStart();
void SNetworkStop();
BOOL SNetworkIsRunning();

struct Player {
    sanctuary::Entity entity;
    bool pending;
};

namespace {
Player* active = nullptr;
bool listening = false;
int stops = 0;

void check(bool condition, const char* stage) {
    if (!condition) throw std::runtime_error(stage);
}

class Encounter final : public EncounterState {
public:
    void ClearFlags(Player* player) override {
        check(player == active && player->pending, "participant");
        player->pending = false;
    }
};

// Unregister before the base destructor runs, including on a failed check.
struct RosterEntry {
    explicit RosterEntry(Player& player) { active = &player; }
    ~RosterEntry() { active = nullptr; }
    RosterEntry(const RosterEntry&) = delete;
    RosterEntry& operator=(const RosterEntry&) = delete;
};
} // namespace

// Provide only the host services needed by the two recovered translation units.
// No sockets, credentials, game data, or console runtime are involved.
BOOL XServerStartListener() {
    listening = true;
    return TRUE;
}
BOOL XServerIsListening() { return listening; }
void XServerStopListener() {
    listening = false;
    ++stops;
}

Player* PlayerGetFirstInGame() { return active; }
Player* PlayerGetNextInGame(const Player*) { return nullptr; }

int main() try {
    sanctuary::World world;
    check(world.load({4, 3, {{2, 1}}}), "load");
    SNetworkStart();
    check(SNetworkIsRunning(), "start");
    int callbacks = 0;
    {
        TimerSession timers;
        // Base construction and destruction must see an empty roster because
        // ClearFlags is virtual and only the derived type can service it.
        Encounter encounter;
        check(encounter.idTickTimer == TIMERID_INVALID && !encounter.dwFlags, "initial");
        Player guest{world.spawn_player({1, 1}).value(), true};
        const auto actor = timers.spawn();
        const auto common = ActorGet(actor)->idACD;
        check(ACDGetOwner(common) == actor && timers.set_attribute(actor, 1, 0, 42), "actor spawn");
        check(timers.set_stat(actor, ATTRIBUTE_VITALITY, 10) &&
              timers.set_stat(actor, ATTRIBUTE_HITPOINTS_FACTOR_VITALITY, 4), "base stats");
        check(timers.set_stat(actor, ATTRIBUTE_HITPOINTS_MAX, 100) &&
              timers.set_stat(actor, ATTRIBUTE_HITPOINTS_FACTOR_LEVEL, 5) &&
              timers.set_stat(actor, ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND, 6) &&
              timers.set_pool(actor, RESOURCE_TYPE_MANA, ATTRIBUTE_RESOURCE_MAX, 80) &&
              timers.set_pool(actor, RESOURCE_TYPE_MANA, ATTRIBUTE_RESOURCE_CUR, 10) &&
              timers.set_pool(actor, RESOURCE_TYPE_MANA, ATTRIBUTE_RESOURCE_REGEN_PER_SECOND, 12) &&
              timers.start_regeneration(actor, 5, 100, RESOURCE_TYPE_MANA), "vitals");
        const auto rival = timers.spawn();
        const auto rivalCommon = ActorGet(rival)->idACD;
        check(timers.set_stat(rival, ATTRIBUTE_HITPOINTS_MAX, 40) &&
              timers.set_stat(rival, ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND, 9) &&
              timers.start_regeneration(rival, 1, 40), "rival");
        RosterEntry membership(guest);
        const auto on_due = [](TimerID, DataID, void* data) {
            ++*static_cast<int*>(data);
        };
        const auto cancelled = TimerRegister(DATAID_INVALID, TIMER_OWNER_NONE, 80, &callbacks, on_due);
        encounter.idTickTimer = cancelled;
        const auto due = timers.actor_timer(actor, 90, &callbacks, on_due);
        check(TimerExists(cancelled) && TimerGetTime(due) == 90, "registration");
        encounter.dwFlags = 1;
        encounter.nStartPromptsOut = 1;
        encounter.nDeclinedInvites = 1;
        encounter.snoLastWaypointLevelArea = 42;
        for (int i = 0; i < 120; ++i) {
            world.step();
            timers.advance(static_cast<uint32>(world.tick()));
            check(callbacks == (world.tick() >= 90 ? 1 : 0), "dispatch");
            if (world.tick() == 20) {
                check(timers.attribute(actor, 1, 0) == 42 && timers.dispatched.size() == 1, "attributes");
                check(timers.stat(actor, ATTRIBUTE_HITPOINTS_TOTAL_FROM_VITALITY) == 40, "vitality");
            }
            if (world.tick() == 119)
                check(timers.retire(actor) && timers.retire(rival), "retire");
            if (world.tick() == 30)
                check(world.walk(guest.entity, 1, {1, 0}) == sanctuary::MoveResult::wall, "wall");
            if (world.tick() == 60) {
                check(timers.stat(actor, ATTRIBUTE_HITPOINTS_MAX_TOTAL) == 160 &&
                      timers.stat(actor, ATTRIBUTE_HITPOINTS_CUR) == 106 &&
                      timers.pool(actor, RESOURCE_TYPE_MANA, ATTRIBUTE_RESOURCE_CUR) == 22,
                      "one second of regeneration");
                check(timers.strike(actor, rival, 20) == 20 &&
                      timers.strike(rival, actor, 100) == 100, "exchange");
                encounter.ResetState();
                check(!guest.pending && !encounter.dwFlags && !encounter.nStartPromptsOut &&
                      !encounter.nDeclinedInvites && encounter.idTickTimer == TIMERID_INVALID &&
                      encounter.snoLastWaypointLevelArea == -1 && !TimerExists(cancelled), "reset");
            }
            if (world.tick() == 90) {
                check(world.walk(guest.entity, 2, {0, 1}) == sanctuary::MoveResult::moved, "walk");
                check(timers.stat(actor, ATTRIBUTE_HITPOINTS_CUR) == 8 &&
                      timers.stat(rival, ATTRIBUTE_HITPOINTS_CUR) == 26, "combat recovery");
                check(timers.strike(actor, rival, 30) == 26 && !ACDGet(rivalCommon).IsAlive(),
                      "lethal hit");
                check(timers.set_stat(actor, ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND, -24),
                      "ongoing damage");
            }
            if (world.tick() == 100)
                check(!ACDGet(common).IsAlive() && !ACDGet(rivalCommon).IsAlive(), "both dead");
        }
        check(!TimerExists(due) && !ActorTryToGet(actor) && !ACDTryToGet(common) &&
              !ActorTryToGet(rival) && !ACDTryToGet(rivalCommon) && world.despawn(guest.entity), "leave");
    }
    SNetworkStop();
    SNetworkStop();
    world.stop();
    check(world.tick() == 120 && !world.running() && !SNetworkIsRunning() &&
          stops == 1 && callbacks == 1, "shutdown");
    std::cout << "headless: passed ticks=" << world.tick()
              << " callbacks=" << callbacks << " cancelled=1 deaths=2 actors=retired listener=in-memory\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "headless: failed " << error.what() << '\n';
    return 1;
}
