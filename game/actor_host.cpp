#include "timer_host.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
GameCommonData& SGameGetGameCommonData() { return GameGetActiveGameCommonData(); }
SGameGlobals& SGameGlobalsGet() { return *SGameManager::GameGet().ptSGameGlobals; }
TimerSession& session() { return *SGameManager::GameGet().host; }
} // namespace

#include "queue_operations.inc"

namespace probe_queue {
// The selected queue driver also calls services outside this fixture.
// Logging is disabled. No inventory, buffs, crowd control or spawn scripts run.
using Stopwatch = ProbeClock;
struct CRefString {};
CRefString sUpdateFunctionItemToString(UpdateFunctionItem&) { return {}; }
void PowerAPI_BuffDeleteAllFlagged() {}
void ActorsFireSpawnEvents() {}
void ACDInventoryHandleEquipmentOrSkillChanges() {}
void sCheckForPendingCCMessages() {}
void ActorsDeleteAllFlagged() { session().remove_flagged(); }

void sServerProcessUpdate(UpdateFunctionItem& item) {
    if (item.nUpdateFunctionType != UPDATE_ACTOR_ATTRIBUTES)
        throw std::logic_error("unexpected update kind");
    auto* actor = ActorTryToGet(item.idUpdate);
    if (!actor || actor->tAttrUpdateData.dwGameTime != GameGetServerTime())
        throw std::logic_error("stale queued actor");
    ServerUpdateWasCalled(actor->tAttrUpdateData);
    actor->dwLastAttributeUpdateTime = GameGetServerTime();
    ActorGlobalsDecrementAttributeUpdateBucketValue(actor->nAttributeUpdateBucketIndex);
    actor->nAttributeUpdateBucketIndex = -1;
    session().apply_attributes(actor->id);
    ++SGameGlobalsGet().ptSGamePrivate->tUpdateCounters[UPDATE_ACTOR_ATTRIBUTES].nCurCallCount;
    session().dispatched.push_back(actor->id);
}

#include "queue_dispatch.inc"
} // namespace probe_queue

void TimerSession::initialize_actors() {
    game.host = this;
    game.ptPowerGlobals = &powers;
    powers.tDamageAttributePool.Initialize();
    powers.tDamageAttributePool.SetMemoryInterface(&heap);
    powers.tDamageAttributePool.SetBlockCount_Tracked(32);
    game.ptSGameGlobals = &globals;
    game.ptActorGlobals = &actors;
    game.common.ptACDGlobals = &acds;
    globals.ptSGamePrivate = &queues;
    for (auto& bucket : queues.tUpdateFunctionQueue) {
        bucket.Initialize(&heap);
        bucket.SetBlockCount_Tracked(64);
        bucket.SetGrow(XALLOC_GROW_LINEAR, 64);
        bucket.SetShrinkable(TRUE);
    }
    actors.ptActors = TDataArrayCreateTracked<Actor, ActorID>("Actors", &heap, 256);
    acds.ptACDs = TDataArrayCreateTracked<ActorCommonData, ACDID>("Common", &heap, 256);
    initialize_attributes();
}

ActorID TimerSession::spawn() {
    if (!actors.ptActors->AvailableCount() || !acds.ptACDs->AvailableCount())
        throw std::length_error("actor capacity");
    const auto id = actors.ptActors->ElementNew();
    auto* actor = ActorGet(id);
    actor->idACD = acds.ptACDs->ElementNew();
    ACDGet(actor->idACD).idOwner = id;
    ACDGet(actor->idACD).SetAttributeGroup(FastAttribGroupCreate(FAT_ACTOR, -1));
    UpdateFunctionInitialize(UPDATE_ACTOR_ATTRIBUTES, id, actor->tAttrUpdateData);
    return id;
}

bool TimerSession::set_attribute(ActorID id, Attrib index, int parameter, int value) {
    auto* actor = ActorTryToGet(id);
    if (!actor || actor->retiring || !valid_integer_key(index, parameter)) return false;
    const auto key = MakeAttribKey(index, parameter);
    if (KeyGetAttrib(key) != index || KeyGetParam(key) != parameter)
        throw std::logic_error("attribute key mismatch");
    FastAttribSetValueInt(ACDGet(actor->idACD).idFastAttrib, key, value);
    ActorTriggerAttributeUpdate(id);
    return true;
}

std::optional<int> TimerSession::attribute(ActorID id, Attrib index, int parameter) const {
    auto* actor = ActorTryToGet(id);
    if (!actor || actor->retiring || !valid_integer_key(index, parameter)) return std::nullopt;
    return published_integer(ACDGet(actor->idACD).idFastAttrib, MakeAttribKey(index, parameter));
}

bool TimerSession::set_stat(ActorID id, Attrib index, float value) {
    auto* actor = ActorTryToGet(id);
    if (!actor || actor->retiring || !writable_stat(index) || !std::isfinite(value)) return false;
    FastAttribSetValueFloat(ACDGet(actor->idACD).idFastAttrib, FastAttribKey(index), value);
    ActorTriggerAttributeUpdate(id);
    return true;
}

std::optional<float> TimerSession::stat(ActorID id, Attrib index) const {
    auto* actor = ActorTryToGet(id);
    if (!actor || actor->retiring) return std::nullopt;
    return published_stat(ACDGet(actor->idACD).idFastAttrib, index);
}

void TimerSession::apply_attributes(ActorID id) {
    auto& data = ACDGet(ActorGet(id)->idACD);
    FastAttribGroupApplyDirty(data.idFastAttrib);
    if (data.regenerating) {
        data.regenerate(GameGetServerTime());
        FastAttribGroupApplyDirty(data.idFastAttrib);
        if (data.fIsAlive) ActorTriggerAttributeUpdate(id);
    }
}

bool TimerSession::schedule(ActorID id, int delay) {
    auto* actor = ActorTryToGet(id);
    if (!actor || actor->retiring || delay < 0 || delay > MAX_TICKS_UPDATE_DELAY) return false;
    ServerQueueUpdateFunction(delay, actor->tAttrUpdateData);
    return true;
}

TimerID TimerSession::actor_timer(ActorID id, uint32 delay, void* data, TimerFunc callback) {
    auto* actor = ActorTryToGet(id);
    if (!actor || actor->retiring || !callback) return TIMERID_INVALID;
    auto& timers = owned[id];
    timers.erase(std::remove_if(timers.begin(), timers.end(),
                                [](TimerID t) { return !TimerExists(t); }), timers.end());
    timers.push_back(TIMERID_INVALID);
    timers.back() = TimerRegister(id, TIMER_OWNER_ACTOR, delay, data, callback);
    return timers.back();
}

bool TimerSession::retire(ActorID id) {
    auto* actor = ActorTryToGet(id);
    if (!actor || actor->retiring) return false;
    retiring.push_back(id);
    actor->retiring = true;
    // Timer dispatch precedes the queue's deletion pass.
    if (auto it = owned.find(id); it != owned.end()) {
        for (auto timer : it->second) TimerUnregister(timer);
        owned.erase(it);
    }
    ServerRemoveUpdateFunction(actor->tAttrUpdateData);
    ActorGlobalsDecrementAttributeUpdateBucketValue(actor->nAttributeUpdateBucketIndex);
    return true;
}

void TimerSession::remove_flagged() {
    for (auto id : retiring) {
        const auto common = ActorGet(id)->idACD;
        FastAttribGroupDelete(ACDGet(common).idFastAttrib);
        acds.ptACDs->ElementDeleteByID(common);
        actors.ptActors->ElementDeleteByID(id);
    }
    retiring.clear();
}

void TimerSession::dispatch() {
    dispatched.clear();
    probe_queue::sServerProcessUpdateFunctions(FALSE, 1);
}

void TimerSession::dispose_actors() {
    TDataArrayIterator<Actor> it;
    while (actors.ptActors->Iterate(it)) retire(it.ptElement->id);
    remove_flagged();
    for (auto& bucket : queues.tUpdateFunctionQueue) bucket.Dispose();
    dispose_attributes();
    powers.tDamageAttributePool.Dispose();
    TDataArrayDispose(acds.ptACDs);
    TDataArrayDispose(actors.ptActors);
}
