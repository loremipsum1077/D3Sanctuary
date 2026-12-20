#include "timer_host.hpp"
#include <stdexcept>

namespace {
// The recovered tracking list is process-global. Run one world at a time.
SGame* current = nullptr;
} // namespace

SGame& SGameManager::GameGet() {
    if (!current) throw std::logic_error("no timer context");
    return *current;
}
GameCommonData& GameGetActiveGameCommonData() { return SGameManager::GameGet().common; }
XMemoryAllocatorInterface* AppGetCurrentMemoryInterface() {
    return SGameManager::GameGet().ptMemoryInterface;
}
uint32 GameGetServerTime() { return GameGetActiveGameCommonData().dwServerTime; }

TimerSession::TimerSession() {
    if (current) throw std::logic_error("nested timer context");
    game.ptMemoryInterface = &heap;
    current = &game;
    try {
        DataArrayTrackerInit();
        TimersInitializeForGame();
        initialize_actors();
    } catch (...) {
        if (gptTrackedDAList) DataArrayTrackerDispose();
        current = nullptr;
        throw;
    }
}
TimerSession::~TimerSession() {
    dispose_actors();
    TimersDisposeForGame();
    DataArrayTrackerDispose();
    current = nullptr;
    if (game.ptTimersGlobals || heap.outstanding() || tracker_allocations())
        std::terminate();
}
void TimerSession::advance(uint32 tick) {
    auto& now = game.common.dwServerTime;
    if (tick <= now) throw std::logic_error("non-increasing tick");
    while (now < tick) {
        ++now;
        globals.dwFlags &= ~(1u << SGAMEGLOBALS_NO_MORE_UPDATES_THIS_TICK);
        GameTimersUpdate();
        dispatch();
        globals.dwFlags |= 1u << SGAMEGLOBALS_NO_MORE_UPDATES_THIS_TICK;
    }
}
