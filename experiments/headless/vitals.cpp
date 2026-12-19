#include "timer_host.hpp"
#include "X/Common/Player.h"
#include "X/Common/GameConstants.h"
#include "X/Common/Powers/PowerAPISwig.h"
#include <cfloat>
#include <cmath>
#include <stdexcept>

namespace {
// The fixture has no account, player services, scripts or network sync.
constexpr int ACDMODIFIED_ATTRIBUTES = 0;
bool GameActiveGameCommonDataIsServer() { return true; }
bool ACDIsPlayer(ACDID) { return false; }
Player* PlayerGetByACD(ACDID) { return nullptr; }
void PlayerRecordHeal(ActorCommonData&, float) {}
void ScriptEventOnActorHealthEnteredRange(ACDID, float, float, float) {}
void PowerAPI_BuffApplyOnResourceGainEffects(ACDID, float) {}
namespace CombatLog {
void LogEvent(int, ACDID, ACDID, int, float, float, int) {}
}

// These branches require subsystems outside the probe. Fail if reached.
[[noreturn]] void unsupported() { throw std::logic_error("unsupported vitals service"); }
namespace Achievement {
enum { ACH_EVENT_MAXED_OUT_RESOURCE, ACH_EVENT_RESOURCE_NO_LONGER_MAXED,
       ACH_EVENT_PLAYER_GAINED_RESOURCE };
struct EvaluationData {
    void SetPlayer(Player*) { unsupported(); }
    Player* GetPlayer() { unsupported(); }
    void EvaluateEvent(Player*, int, int, int, uint32) { unsupported(); }
};
}
uint32 sub_71007b5e70() { unsupported(); }
SGameGlobals& SGameGlobalsGet() { return *SGameManager::GameGet().ptSGameGlobals; }
constexpr PowerID POWER_NONE = -1;
using SNO = int32;
constexpr SNO SNO_NONE = -1;
using HitSoundType = int32;
using DeathReplacementType = int32;
#include "damage.inc"

void PowerAPI_DoDamage(PowerAPIDamage& tDamage, BOOL fForceAllowDamage, float*) {
    // The recovered XPooledList destructor returns nodes even on early exits.
    if (tDamage.idPower != POWER_NONE || tDamage.listDamage.Count() != 1) unsupported();
    const auto& hit = tDamage.listDamage.GetHead();
    if (hit.nDuration || KeyGetAttrib(hit.tKey) != ATTRIBUTE_HITPOINTS_CUR ||
        !std::isfinite(hit.flValue) || hit.flValue >= 0) unsupported();
#include "damage_apply.inc"
    FastAttribGroupApplyDirty(tACDTarget.idFastAttrib);
    tACDTarget.AttributesUpdateCached();
}
} // namespace

#include "alive.inc"

std::optional<float> TimerSession::strike(ActorID source, ActorID target, float damage) {
    if (source == target || !std::isfinite(damage) || damage <= 0) return std::nullopt;
    auto* attacker = ActorTryToGet(source);
    auto* victim = ActorTryToGet(target);
    if (!attacker || !victim || attacker->retiring || victim->retiring) return std::nullopt;
    auto& data = ACDGet(victim->idACD);
    if (!ACDGet(attacker->idACD).IsAlive() || !data.IsAlive()) return std::nullopt;
    if (!PowerACDCanTakeDamage(data)) return 0.0f;
    // Synthetic melee hits use the physical channel. Regeneration damage
    // enters DoDamage directly and skips this attack-payload step.
    float channels[7] = {damage};
    sApplyDamageReduction(data, channels, SNO_NONE);
    if (channels[0] <= 0) return 0.0f;
    const float before = data.GetHitPointsCurrent();
    PowerAPIDamage payload;
    PowerHelper_DamageInit(payload, POWER_NONE, data.id);
    payload.idACDMainActor = payload.idACDSource = attacker->idACD;
    payload.eDeliveryMechanism = PDM_MELEE;
    PowerHelper_DamageAdd(payload, ATTRIBUTE_HITPOINTS_CUR, -channels[0], 0);
    PowerAPI_DoDamage(payload, FALSE, nullptr);
    return before - data.GetHitPointsCurrent();
}

void ActorCommonData::ModifiedMark(int) { unsupported(); }
#include "actor_attributes.inc"
#include "actor_vitals.inc"
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 5055) // Recovered code divides by the game tick-rate enum.
#endif
#include "regeneration.inc"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace {
bool valid_type(ResourceType type) {
    return type >= 0 && type < RESOURCE_TYPE_COUNT;
}
bool pool_input(Attrib index) {
    switch (index) {
    case ATTRIBUTE_RESOURCE_CUR:
    case ATTRIBUTE_RESOURCE_MAX:
    case ATTRIBUTE_RESOURCE_MAX_BONUS:
    case ATTRIBUTE_RESOURCE_PERCENT:
    case ATTRIBUTE_RESOURCE_FACTOR_LEVEL:
    case ATTRIBUTE_RESOURCE_CAPACITY_USED:
    case ATTRIBUTE_RESOURCE_REGEN_PER_SECOND:
    case ATTRIBUTE_RESOURCE_REGEN_BONUS_PERCENT:
    case ATTRIBUTE_RESOURCE_REGEN_PERCENT_PER_SECOND:
    case ATTRIBUTE_RESOURCE_GAIN_BONUS_PERCENT:
        return true;
    default:
        return false;
    }
}
} // namespace

bool TimerSession::start_regeneration(ActorID id, int level, float hp,
                                      ResourceType primary, ResourceType secondary) {
    auto* actor = ActorTryToGet(id);
    if (!actor || actor->retiring || level < 1 || !std::isfinite(hp) || hp < 0 ||
        (primary != RESOURCE_TYPE_INVALID && !valid_type(primary)) ||
        (secondary != RESOURCE_TYPE_INVALID &&
         (!valid_type(primary) || !valid_type(secondary) || primary == secondary))) return false;
    auto& data = ACDGet(actor->idACD);
    if (data.regenerating) return false;
    data.AttributesSetInt(ATTRIBUTE_LEVEL, level);
    data.AttributesSetInt(ATTRIBUTE_RESOURCE_TYPE_PRIMARY, primary);
    data.AttributesSetInt(ATTRIBUTE_RESOURCE_TYPE_SECONDARY, secondary);
    data.AttributesSetFloat(ATTRIBUTE_HITPOINTS_CUR, hp);
    data.lastRegenTick = GameGetServerTime();
    data.regenerating = true;
    ActorTriggerAttributeUpdate(id);
    return true;
}

bool TimerSession::set_pool(ActorID id, ResourceType type, Attrib index, float value) {
    auto* actor = ActorTryToGet(id);
    if (!actor || actor->retiring || !valid_type(type) || !pool_input(index) ||
        !std::isfinite(value)) return false;
    FastAttribSetValueFloat(ACDGet(actor->idACD).idFastAttrib, MakeAttribKey(index, type), value);
    ActorTriggerAttributeUpdate(id);
    return true;
}

std::optional<float> TimerSession::pool(ActorID id, ResourceType type, Attrib index) const {
    auto* actor = ActorTryToGet(id);
    if (!actor || actor->retiring || !valid_type(type)) return std::nullopt;
    if (!pool_input(index) && index != ATTRIBUTE_RESOURCE_MAX_TOTAL &&
        index != ATTRIBUTE_RESOURCE_EFFECTIVE_MAX && index != ATTRIBUTE_RESOURCE_REGEN_TOTAL &&
        index != ATTRIBUTE_RESOURCE_MAX_PERCENT_BONUS) return std::nullopt;
    return published_pool(ACDGet(actor->idACD).idFastAttrib, MakeAttribKey(index, type));
}

void ActorCommonData::regenerate(uint32 now) {
    const auto elapsed = now - lastRegenTick;
    lastRegenTick = now;
    AttributesUpdateCached();
    if (!fIsAlive) return;
    for (auto type : {GetPrimaryResourceType(), GetSecondaryResourceType()}) {
        if (valid_type(type)) sRegenResourceForACD(*this, type, elapsed);
    }
    const float rate = AttributesGetFloat(ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND_TOTAL);
    PowerAPI_DoHitpointRegen(*this, rate, elapsed);
    AttributesUpdateCached();
}
