#pragma once
#include "X/Server/Timers.h"
#include "X/Sigma/DataStructures/XMemoryAllocatorInterface.h"
#include <map>
#include <vector>
#include <optional>
#include "X/Common/Attributes/FastAttributeStructs.h"
#include "X/Server/SGameConstants.h"
#include "queue_types.inc"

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
using ACDID = DataID;
using ActorID = DataID;
constexpr ACDID ACDID_INVALID = DATAID_INVALID;
struct ActorCommonData {
    ACDID id;
    ActorID idOwner;
    uint32 dwTimerCount = 0;
    bool IsItem() const { return false; }
};
struct Actor {
    ActorID id;
    ACDID idACD;
    UpdateData tAttrUpdateData;
    uint32 dwLastAttributeUpdateTime = 0;
    int32 nAttributeUpdateBucketIndex = -1;
    bool retiring = false;
};
struct ActorGlobals {
    TDataArray<Actor, ActorID>* ptActors = nullptr;
    uint32 arAttributeUpdateBuckets[20]{};
};
struct ACDGlobals { TDataArray<ActorCommonData, ACDID>* ptACDs = nullptr; };
struct GameCommonData {
    uint32 dwServerTime = 0;
    ACDGlobals* ptACDGlobals = nullptr;
};
struct ProbeClock {
    void Reset() {}
    float Check() const { return 0; }
};
struct SGameGlobals {
    SGamePrivateGlobals* ptSGamePrivate = nullptr;
    uint32 dwFlags = 1u << SGAMEGLOBALS_NO_MORE_UPDATES_THIS_TICK;
    uint32 dwFlags2 = 0;
    ProbeClock tStopwatch;
};
struct SGame {
    class TimerSession* host = nullptr;
    TimersGlobals* ptTimersGlobals = nullptr;
    XMemoryAllocatorInterface* ptMemoryInterface = nullptr;
    GameCommonData common;
    ActorGlobals* ptActorGlobals = nullptr;
    SGameGlobals* ptSGameGlobals = nullptr;
};
struct SGameManager {
    static SGame& GameGet();
};
uint32 GameGetServerTime();
GameCommonData& GameGetActiveGameCommonData();
#include "acd_lookup.inc"
Actor* ActorGet(ActorID);
Actor* ActorTryToGet(ActorID);
void TimersInitializeForGame();
void TimersDisposeForGame();
void GameTimersUpdate();
uint32 TimerGetTime(TimerID);

class TimerSession {
    HostHeap heap;
    SGame game;
    ActorGlobals actors;
    ACDGlobals acds;
    SGameGlobals globals;
    SGamePrivateGlobals queues{};
    std::map<ActorID, std::vector<TimerID>> owned;
    std::vector<ActorID> retiring;
    struct AttributeGroup {
        std::map<int32, int> pending, applied;
    };
    std::map<ACDID, AttributeGroup> attributes;
    void initialize_actors();
    void dispose_actors();
    void dispatch();
public:
    TimerSession();
    ~TimerSession();
    TimerSession(const TimerSession&) = delete;
    TimerSession& operator=(const TimerSession&) = delete;
    void advance(uint32 tick);
    ActorID spawn();
    bool retire(ActorID id);
    void remove_flagged();
    bool set_attribute(ActorID id, Attrib index, int parameter, int value);
    std::optional<int> attribute(ActorID id, Attrib index, int parameter) const;
    void apply_attributes(ActorID id);
    bool schedule(ActorID id, int delay);
    TimerID actor_timer(ActorID id, uint32 delay, void* data, TimerFunc callback);
    std::vector<ActorID> dispatched; // order within the most recent tick
    size_t allocations() const { return heap.outstanding(); }
};
