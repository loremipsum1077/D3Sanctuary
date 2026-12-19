#include "world.hpp"
#include <iostream>
#include <stdexcept>
#include "X/Server/System/EncounterTypes.h"
#include "X/Server/Timers.h"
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
TimerID registered = TIMERID_INVALID;
bool listening = false;
int cancellations = 0;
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

BOOL TimerExists(TimerID id) {
    return id != TIMERID_INVALID && id == registered;
}
void TimerUnregister(TimerID id) {
    check(TimerExists(id), "timer");
    registered = TIMERID_INVALID;
    ++cancellations;
}

int main() try {
    sanctuary::World world;
    check(world.load({4, 3, {{2, 1}}}), "load");
    SNetworkStart();
    check(SNetworkIsRunning(), "start");
    {
        // Base construction and destruction must see an empty roster because
        // ClearFlags is virtual and only the derived type can service it.
        Encounter encounter;
        check(encounter.idTickTimer == TIMERID_INVALID && !encounter.dwFlags, "initial");
        Player guest{world.spawn_player({1, 1}).value(), true};
        RosterEntry membership(guest);
        registered = 7;
        encounter.idTickTimer = registered;
        encounter.dwFlags = 1;
        encounter.nStartPromptsOut = 1;
        encounter.nDeclinedInvites = 1;
        encounter.snoLastWaypointLevelArea = 42;
        for (int i = 0; i < 120; ++i) {
            world.step();
            if (world.tick() == 30)
                check(world.walk(guest.entity, 1, {1, 0}) == sanctuary::MoveResult::wall, "wall");
            if (world.tick() == 60) {
                encounter.ResetState();
                check(!guest.pending && !encounter.dwFlags && !encounter.nStartPromptsOut &&
                      !encounter.nDeclinedInvites && encounter.idTickTimer == TIMERID_INVALID &&
                      encounter.snoLastWaypointLevelArea == -1 && cancellations == 1, "reset");
            }
            if (world.tick() == 90)
                check(world.walk(guest.entity, 2, {0, 1}) == sanctuary::MoveResult::moved, "walk");
        }
        check(world.despawn(guest.entity), "leave");
    }
    SNetworkStop();
    SNetworkStop();
    world.stop();
    check(world.tick() == 120 && !world.running() && !SNetworkIsRunning() &&
          stops == 1 && cancellations == 1, "shutdown");
    std::cout << "headless: passed ticks=" << world.tick()
              << " timer_cancellations=" << cancellations << " listener=in-memory\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "headless: failed " << error.what() << '\n';
    return 1;
}
