#include "timer_host.hpp"
#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok, const char* stage) {
    if (!ok) throw std::runtime_error(stage);
}

void test_heap() {
    HostHeap heap;
    auto* p = static_cast<unsigned char*>(heap.MemAlloc(32, 32, TRUE));
    check(reinterpret_cast<std::uintptr_t>(p) % 32 == 0 && heap.ContainsMem(p), "alignment");
    for (int i = 0; i < 32; ++i) check(p[i] == 0, "clear");
    p[7] = 42;
    p = static_cast<unsigned char*>(heap.MemResize(p, 64, 16));
    check(p[7] == 42 && heap.outstanding() == 1, "resize");
    heap.MemFree(p);
    check(!heap.outstanding(), "free");
}

struct Event {
    int count = 0;
    uint32 time = 0;
    DataID owner = DATAID_INVALID;
    TimerID cancel = TIMERID_INVALID;
};

void record(TimerID id, DataID owner, void* data) {
    check(TimerExists(id), "callback lifetime");
    auto& event = *static_cast<Event*>(data);
    ++event.count;
    event.time = GameGetServerTime();
    event.owner = owner;
    if (event.cancel != TIMERID_INVALID) TimerUnregister(event.cancel);
}

void test_session() {
    Event first, removed, blocked, actor;
    TimerSession timers;
    check(timers.allocations() != 0 && GameGetServerTime() == 0, "initialization");
    auto& game = SGameManager::GameGet();
    game.owners.emplace(1, ActorCommonData{});
    game.owners.emplace(2, ActorCommonData{});
    game.actors.emplace(5, Actor{1});
    timers.advance(10);
    const auto a = TimerRegister(1, TIMER_OWNER_ACD, 3, &first, record);
    const auto b = TimerRegister(2, TIMER_OWNER_ACD, 3, &removed, record);
    const auto c = TimerRegister(5, TIMER_OWNER_ACTOR, 4, &actor, record);
    first.cancel = TimerRegister(DATAID_INVALID, TIMER_OWNER_NONE, 5, &blocked, record);
    check(ACDGet(1).dwTimerCount == 2 && ACDGet(2).dwTimerCount == 1, "ownership");
    game.owners.erase(2);
    timers.advance(12);
    check(!first.count && TimerGetTime(a) == 13, "early");
    timers.advance(13);
    check(first.count == 1 && first.time == 13 && first.owner == 1, "dispatch");
    check(!removed.count && !TimerExists(b), "missing common data");
    check(!TimerExists(a) && !TimerExists(first.cancel) && ACDGet(1).dwTimerCount == 1,
          "callback cancellation");
    timers.advance(14);
    check(actor.count == 1 && actor.owner == 5 && !TimerExists(c) &&
          ACDGet(1).dwTimerCount == 0, "actor dispatch");
    const auto retiring = TimerRegister(5, TIMER_OWNER_ACTOR, 1, &blocked, record);
    check(ACDGet(1).dwTimerCount == 1, "retiring actor");
    TimerUnregister(retiring);
    game.actors.erase(5);
    check(!TimerExists(retiring) && ACDGet(1).dwTimerCount == 0, "actor cancellation");
    const auto pending = TimerRegister(DATAID_INVALID, TIMER_OWNER_NONE, 20, &blocked, record);
    TimerUnregister(a);
    timers.advance(15);
    check(TimerExists(pending) && !blocked.count && first.count == 1, "stale ID");
    // Teardown must also free a world with pending work.
}
} // namespace

int main() try {
    test_heap();
    for (int i = 0; i < 16; ++i) {
        test_session();
        check(!gptTrackedDAList, "tracking list disposal");
    }
    std::cout << "timers: passed sessions=16\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "timers: failed " << e.what() << '\n';
    return 1;
}
