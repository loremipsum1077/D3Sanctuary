#include "timer_host.hpp"
#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok, const char* step) {
    if (!ok) throw std::runtime_error(step);
}

void lifecycle() {
    TimerSession sim;
    const auto a = sim.spawn();
    const auto b = sim.spawn();
    const auto common = ActorGet(a)->idACD;
    check(ACDGetOwner(common) == a && !sim.attribute(a, 1, 0), "owner");
    check(!sim.set_attribute(a, 4096, 0, 1) && !sim.set_attribute(a, 1, -1, 1) &&
          !sim.set_attribute(a, 1, 0xfffff, 1), "invalid key");
    check(sim.set_attribute(a, 1, 0, 1) && sim.set_attribute(b, 1, 0, 2) &&
          sim.set_attribute(a, 1, 0, 3) && sim.set_attribute(a, 1, 7, 8),
          "schedule");
    check(ActorGet(a)->tAttrUpdateData.dwGameTime == 20 &&
          ActorGet(b)->tAttrUpdateData.dwGameTime == 21, "bucket balancing");
    sim.advance(19);
    check(!sim.attribute(a, 1, 0), "premature");
    sim.advance(20);
    check(sim.dispatched == std::vector<ActorID>{a} && sim.attribute(a, 1, 0) == 3 &&
          sim.attribute(a, 1, 7) == 8 && !sim.attribute(b, 1, 0),
          "coalesced value");
    check(sim.retire(b) && !sim.retire(b) && !sim.set_attribute(b, 1, 0, 4), "flagged");
    sim.advance(21);
    check(sim.dispatched.empty() && !ActorTryToGet(b), "cancel queued dispatch");
    check(sim.retire(a), "release");
    sim.advance(22);
    const auto replacement = sim.spawn();
    check(!ActorTryToGet(a) && ACDGetOwner(common) == DATAID_INVALID &&
          !sim.schedule(a, 1) && replacement != a, "generation");
    check(!sim.attribute(replacement, 1, 0), "fresh attributes");
    check(sim.set_attribute(replacement, 1, 0, 4), "pending at shutdown");
}

void queue_order() {
    TimerSession sim;
    const auto a = sim.spawn();
    const auto b = sim.spawn();
    sim.advance(126);
    check(!sim.schedule(a, -1) && !sim.schedule(a, 128), "range");
    check(sim.schedule(a, 127) && sim.schedule(b, 3) && sim.schedule(a, 3) &&
          sim.schedule(a, 5), "rescheduling");
    sim.advance(129);
    check(sim.dispatched == std::vector<ActorID>{b, a}, "ordered across wrap");
    check(sim.schedule(a, 0), "closed tick");
    sim.advance(130);
    check(sim.dispatched == std::vector<ActorID>{a}, "deferred");
    sim.advance(253);
    check(sim.dispatched.empty(), "old bucket");
    const auto immediate = [](TimerID, DataID actor, void* context) {
        check(static_cast<TimerSession*>(context)->schedule(actor, 0), "open tick");
    };
    sim.actor_timer(a, 1, &sim, immediate);
    sim.advance(254);
    check(sim.dispatched == std::vector<ActorID>{a}, "same tick after timer");
}

void grow_bucket() {
    TimerSession sim;
    std::vector<ActorID> ids;
    for (int i = 0; i < 100; ++i) {
        ids.push_back(sim.spawn());
        check(sim.schedule(ids.back(), 1), "batch");
    }
    sim.advance(1);
    check(sim.dispatched == ids, "bucket growth");
}
} // namespace

int main() try {
    lifecycle();
    queue_order();
    grow_bucket();
    std::cout << "actors: passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "actors: failed " << e.what() << '\n';
    return 1;
}
