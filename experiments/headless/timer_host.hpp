#pragma once
#include "common_host.hpp"
#include "X/Server/Timers.h"
#include "X/Sigma/DataStructures/XMemoryAllocatorInterface.h"
#include <map>
#include <vector>
#include <optional>
#include "attribute_host.hpp"
#include "X/Common/ActorCommonDataSwig.h"
#include "X/Server/SGameConstants.h"
#include "queue_types.inc"
#include "X/Sigma/DataStructures/XPooledList.h"
#include "damage_types.inc"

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
void ActorTriggerAttributeUpdate(ActorID);
struct ActorCommonData {
    ACDID id;
    ActorID idOwner;
    AttribGroupID idFastAttrib = ATTRIBGROUPID_INVALID;
    FastAttribGroup* ptFastAttribGroup = nullptr;
    uint32 uAttributeSyncMask = 0;
    int32 eTeamOverride{}, eTeam{}, nPetOwner{}, eHirelingClass{};
    BOOL fIsAlive{}, fIsUntargetable{}, fIsStealthed{}, fIsNPC{}, fIsDisabled{};
    BOOL fIsCharmed{}, fIsStunned{}, fHasAssignedHeroID{};
    float flHitPointsCurrent{};
    bool regenerating = false;
    bool inCombat = true;
    uint32 lastRegenTick = 0;
    void SetAttributeGroup(AttribGroupID);
    void AttributesUpdateCached();
    float AttributesGetFloat(FastAttribKey) const;
    int32 AttributesGetInt(FastAttribKey) const;
    float AttributesSetFloat(FastAttribKey, float);
    void AttributesSetInt(FastAttribKey, int32);
    BOOL AttributesAttributeExists(FastAttribKey) const;
    uint64 GetAssignedHeroIDLow() const { return 0; }
    void ModifiedMark(int);
    float GetHitPointsCurrent() const;
    float GetHitPointsMaxTotal() const;
    float GetHitpointPercent() const;
    BOOL SetHitPoints(float, BOOL, BOOL);
    void SetHitPointsMax(float);
    void Heal(float, BOOL);
    void HealFromResourceSpent(float, ResourceType);
    ResourceType GetPrimaryResourceType() const;
    ResourceType GetSecondaryResourceType() const;
    ResourceType sResolveResourceType(Attrib, ResourceType) const;
    float ResourceAttributeGetFloat(Attrib, ResourceType) const;
    void ResourceAttributeSetFloat(Attrib, float, ResourceType);
    float AddResource(ResourceType, float, BOOL);
    bool IsInCombat() const { return inCombat; }
    BOOL IsAlive() const;
    bool IsGizmo() const { return false; }
    bool IsWreckableObject() const { return false; }
    void regenerate(uint32 now);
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
struct PowerGlobals { XListMemoryPool<DamageAttribute> tDamageAttributePool; };
struct SGame {
    PowerGlobals* ptPowerGlobals = nullptr;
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
    PowerGlobals powers;
    ACDGlobals acds;
    SGameGlobals globals;
    SGamePrivateGlobals queues{};
    std::map<ActorID, std::vector<TimerID>> owned;
    std::vector<ActorID> retiring;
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
    // Returns actual health lost, or no value for an invalid attack.
    std::optional<float> strike(ActorID source, ActorID target, float damage);
    bool retire(ActorID id);
    void remove_flagged();
    bool set_attribute(ActorID id, Attrib index, int parameter, int value);
    bool set_stat(ActorID id, Attrib index, float value);
    bool start_regeneration(ActorID id, int level, float hp,
                            ResourceType primary = RESOURCE_TYPE_INVALID,
                            ResourceType secondary = RESOURCE_TYPE_INVALID);
    bool set_pool(ActorID id, ResourceType type, Attrib index, float value);
    std::optional<float> pool(ActorID id, ResourceType type, Attrib index) const;
    std::optional<float> stat(ActorID id, Attrib index) const;
    std::optional<int> attribute(ActorID id, Attrib index, int parameter) const;
    void apply_attributes(ActorID id);
    bool schedule(ActorID id, int delay);
    TimerID actor_timer(ActorID id, uint32 delay, void* data, TimerFunc callback);
    std::vector<ActorID> dispatched; // order within the most recent tick
    size_t allocations() const { return heap.outstanding(); }
};
