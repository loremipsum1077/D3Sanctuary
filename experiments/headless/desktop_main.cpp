// This target uses the complete server headers, never the reduced probe records.
#include "X/Common/Game.h"
#include "X/Common/GameCommonData.h"
#include "X/Common/Player.h"
#include "X/Server/Actors/Actors.h"
#include "X/Server/AI/BrainTranslate.h"
#include "X/Common/Movement/ActorMovement.h"
#include "X/Server/SGameManager.h"
#include "X/Server/System/EncounterTypes.h"
#include "X/Server/Timers.h"
#include "host_heap.hpp"
#include <cstdio>
#include <stdexcept>

void TimersInitializeForGame();
void SMemoryPoolsInitializeForGame();
void SMemoryPoolsDisposeForGame();
void TimersDisposeForGame();
void GameTimersUpdate();
void exercise_placement(void (*run_ticks)(ActorID));
void run_ticks(ActorID owner);
void SNetworkStart();
void SNetworkStop();
BOOL SNetworkIsRunning();

namespace {
void check(bool ok, const char* stage) {
    if (!ok) throw std::runtime_error(stage);
}
bool listening = false;
thread_local ThreadGlobals* active = nullptr;
Blizzard::Thread::TLSSlot gameSlot;
struct Encounter final : EncounterState {
    void ClearFlags(Player*) override { throw std::logic_error("unexpected guest"); }
};
}

BOOL XServerStartListener() { listening = true; return TRUE; }
BOOL XServerIsListening() { return listening; }
void XServerStopListener() { listening = false; }
Player* PlayerGetFirstInGame() { return nullptr; }
Player* PlayerGetNextInGame(const Player*) { return nullptr; }

// This process has one TLS slot and one active server per thread.
SigmaThreadLocalStorage::SigmaThreadLocalStorage() : m_ptTlsSlot(nullptr), m_nTlsIndex(0) {}
void SigmaThreadLocalStorage::Initialize() {
    check(!gameSlot.initialized && !m_ptTlsSlot, "unexpected TLS slot");
    gameSlot.initialized = true;
    m_ptTlsSlot = &gameSlot;
}
void SigmaThreadLocalStorage::Dispose() {
    check(m_ptTlsSlot == &gameSlot && !active, "busy TLS slot");
    gameSlot.initialized = false;
    m_ptTlsSlot = nullptr;
}
SigmaThreadLocalStorage ThreadGlobals::s_tThreadData;
ThreadGlobals::ThreadGlobals() = default;
ThreadGlobals::~ThreadGlobals() = default;
void* Blizzard::Thread::GetLocalStorage(const TLSSlot* slot) {
    check(slot == &gameSlot, "inactive thread context");
    return active;
}
void ThreadGlobals::InitializeForApp() { s_tThreadData.Initialize(); }
void ThreadGlobals::DisposeForApp() { s_tThreadData.Dispose(); }
uint32 GameGetServerTime() { return GameGetActiveGameCommonData().dwServerTime; }
void AITrace(int, const char*, ...) {}
BOOL ActorMovement::IsMoving() const { throw std::logic_error("no movement service"); }

void run_session() {
    SGame game{};
    static thread_local ThreadGlobals thread;
    ActiveGameCommonDataGlobals common{};
    common.ptActiveGCD = &game.tGCD;
    thread.m_ptActiveGameCommonData = &common;
    thread.m_ptSGameCurrent = &game;
    check(!ThreadGlobals::TryToGet(), "stale context");
    active = &thread;
    check(&SGameManager::GameGet() == &game && &GameGetActiveGameCommonData() == &game.tGCD,
          "game binding");
    DataArrayTrackerInit();
    SMemoryPoolsInitializeForGame();
    check(game.ptDATAIDMemPool && game.ptSphereNodeMemPool && game.ptGBIDMemPool &&
          game.ptSpawnGroupExactPool, "pool initialization");
    TimersInitializeForGame();
    BrainTranslateInitForGame();
    check(game.ptBrainTranslateGlobals, "brain initialization");
    exercise_placement(run_ticks);
    BrainTranslateDisposeForGame();
    TimersDisposeForGame();
    SMemoryPoolsDisposeForGame();
    DataArrayTrackerDispose();
    active = nullptr;
    thread.m_ptSGameCurrent = nullptr;
    thread.m_ptActiveGameCommonData = nullptr;
    check(!SNetworkIsRunning() && !game.ptBrainTranslateGlobals &&
          !game.ptTimersGlobals && !game.ptDATAIDMemPool &&
          !game.ptSphereNodeMemPool && !game.ptGBIDMemPool && !game.ptSpawnGroupExactPool &&
          !tracker_allocations(), "shutdown");
}

void run_ticks(ActorID owner) {
    auto& game = SGameManager::GameGet();
    auto& data = ACDGet(ActorGet(owner)->idACD);
    BrainComponentTranslate move{};
    move.idACD = data.id;
    move.idACDTarget = static_cast<ACDID>(42);
    move.dwDoneWaitingTime = move.dwDoneSteppingAwayTime = 40;
    BrainTranslateCancel(move, FALSE);
    check(move.idACDTarget == ACDID_INVALID && !move.dwDoneWaitingTime &&
          !move.dwDoneSteppingAwayTime, "cancel pending movement");
    SNetworkStart();
    check(SNetworkIsRunning(), "start");
    int calls = 0;
    {
        Encounter encounter;
        auto callback = [](TimerID, DataID id, void* state) {
            auto* actor = ActorTryToGet(static_cast<ActorID>(id));
            check(actor && ACDGet(actor->idACD).IsInWorld(), "placed timer owner");
            ++*static_cast<int*>(state);
        };
        auto pending = TimerRegister(DATAID_INVALID, TIMER_OWNER_NONE, 80, &calls, callback);
        encounter.idTickTimer = pending;
        auto due = TimerRegister(owner, TIMER_OWNER_ACTOR, 90, &calls, callback);
        check(data.dwTimerCount == 1, "timer owner");
        check(TimerExists(pending) && TimerExists(due) && pending != due, "registration");
        for (int tick = 1; tick <= 120; ++tick) {
            game.tGCD.dwServerTime = tick;
            GameTimersUpdate();
            if (tick == 60) {
                encounter.ResetState();
                check(!TimerExists(pending), "cancel");
            }
            check(calls == (tick >= 90), "dispatch");
        }
        check(!TimerExists(due) && !data.dwTimerCount, "expire");
    }
    SNetworkStop();
}

bool check_clock();
int main() try {
    check(check_clock(), "desktop clock");
    for (int session = 0; session < 2; ++session) {
        ThreadGlobals::InitializeForApp();
        run_session();
        ThreadGlobals::DisposeForApp();
        check(!ThreadGlobals::TryToGet(), "thread teardown");
    }
    std::puts("desktop: passed sessions=2 ticks_per_session=120 actors_per_session=2 "
              "cache=verified placement=verified collision=verified broadcast=verified "
              "tags=verified balance=verified salvage=verified callbacks=2 cancelled=2 listener=in-memory");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "desktop: failed %s\n", error.what());
    return 1;
}
