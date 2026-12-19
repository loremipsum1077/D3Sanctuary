#pragma once
#include "X/Server/Timers.h"
#include "X/Sigma/DataStructures/XMemoryAllocatorInterface.h"
#include <map>

class HostHeap final : public XMemoryAllocatorInterface {
    struct Block { size_t size, alignment; };
    std::map<void*, Block> live;
public:
    HostHeap() = default;
    HostHeap(const HostHeap&) = delete;
    HostHeap& operator=(const HostHeap&) = delete;
    ~HostHeap() override;
    void* MemAlloc(size_t, size_t, BOOL) override;
    void MemFree(void*) override;
    void* MemResize(void*, size_t, size_t) override;
    BOOL ContainsMem(void* ptr) override { return live.count(ptr) != 0; }
    void PrintUsage() override {}
    size_t outstanding() const { return live.size(); }
};

struct TimersGlobals;
struct ActorCommonData { uint32 dwTimerCount = 0; };
struct Actor { DataID idACD; };
struct SGame {
    TimersGlobals* ptTimersGlobals = nullptr;
    XMemoryAllocatorInterface* ptMemoryInterface = nullptr;
    uint32 tick = 0;
    std::map<DataID, ActorCommonData> owners;
    std::map<DataID, Actor> actors;
};
struct SGameManager {
    static SGame& GameGet();
};
uint32 GameGetServerTime();
using ACDID = DataID;
using ActorID = DataID;
ActorCommonData& ACDGet(ACDID);
ActorCommonData* ACDTryToGet(ACDID);
Actor* ActorGet(ActorID);
Actor* ActorTryToGet(ActorID);
void TimersInitializeForGame();
void TimersDisposeForGame();
void GameTimersUpdate();
uint32 TimerGetTime(TimerID);

class TimerSession {
    HostHeap heap;
    SGame game;
public:
    TimerSession();
    ~TimerSession();
    TimerSession(const TimerSession&) = delete;
    TimerSession& operator=(const TimerSession&) = delete;
    void advance(uint32 tick);
    size_t allocations() const { return heap.outstanding(); }
};
