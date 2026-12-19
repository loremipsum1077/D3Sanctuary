#include "X/Common/ActorCommonData.h"
#include "X/Common/Definitions/ActorDefinition.h"
#include "X/Common/TagMaps/ActorTags.h"
#include "X/Server/Actors/Actors.h"
#include "X/Server/AI/ActorAI.h"
#include "X/Sigma/MemoryPools.h"
#include "X/Common/Definitions/SceneDefinition.h"
#include "X/Common/Definitions/MarkerSetDefinition.h"
#include "X/Common/Game.h"
#include "X/Common/GlobalSNO.h"
#include "X/Common/SceneCommon.h"
#include "X/Server/SWorld.h"
#include "X/Server/SGameManager.h"
#include <cmath>
#include "X/Common/TagMaps/MarkerTags.h"
#include <limits>
#include <stdexcept>

namespace {
void require(bool ok, const char* why) {
    if (!ok) throw std::logic_error(why);
}
[[noreturn]] void unsupported() { throw std::logic_error("unsupported world service"); }
BOOL DefinitionCurrentlyPreCaching() { return FALSE; }
}

const Vector3D cgwpNull(0, 0, 0);
#include "placement.inc"

BOOL ACDWithinDistance(const ActorCommonData&, const ActorCommonData&, float);
GBID GBIDExists(LPCSTR, int) { unsupported(); }
void SNOName::Set(SNOGroup, LPCSTR) { unsupported(); }
// Only world classification, index queries and portal selection run here.
extern "C" BOOL sub_71007d4af0(SNO);
extern "C" int32 sub_71007d4b90(SNO);
extern "C" SNO sub_71007d4d20();
extern "C" BOOL sub_71007d5020(SWorldID);
extern "C" BOOL sub_71007d5160();
void ActorFlagForDeletion(ActorID) { unsupported(); }
void SWorldRemovePlayersAndFlagForDeletion(SWorldID) { unsupported(); }
SGameGlobals& SGameGlobalsGet() { unsupported(); }

DesktopGroup* gptGroupDefScene = nullptr;
DesktopGroup* gptGroupDefMarkerSet = nullptr;
SWorld::SWorld() = default;
SWorld::~SWorld() = default;

namespace {
struct Fixture {
    DesktopGroup scenes, markers;
    GlobalSNOArray globals;
    SceneCommonData scene{};
    SceneDefinition definition{};
    MarkerSetDefinition marker{};
    NoSpawnCirclePool circles;
    NoSpawnNodePool nodes;
    SWorld& world;
    Vector3D candidate;
    bool blocked = false;
    ActorID recipient = ACTORID_INVALID;
    ACDID source = ACDID_INVALID;
    Fixture();
    ~Fixture();
    bool place(ActorCommonData&, const WorldPlace&);
    bool contains(const WorldPlace&) const;
};
Fixture* current = nullptr;
}

NoSpawnCirclePool* SWorldGetNoSpawnCirclePool() { return &current->circles; }
NoSpawnNodePool* SWorldGetNoSpawnNodePool() { return &current->nodes; }
SceneCommonData* SceneCommonDataArrayIterate(SceneCommonDataIterator& it, SceneCommonData*& out,
                                             CSceneDataArrayIterateMode) {
    if (it.wIndex != DATA_INDEX_INVALID) return out = nullptr;
    it.wIndex = 0;
    return out = &current->scene;
}

namespace {
Fixture::Fixture() : world(*SWorldGet(SGameManager::GameGet().ptSWorlds->ElementNew())) {
    globals.resize(NUM_GLOBAL_SNOS, GlobalSNOEntry(BUCKET_MAIN, SNONAME_NONE, 0));
    globals[GLOBALSNO_UBER_BOSS_WORLD_01] = GlobalSNOEntry(BUCKET_MAIN, SNOName(WORLD_SNO, 401), 0);
    globals[GLOBALSNO_UNK_689] = GlobalSNOEntry(BUCKET_MAIN, SNOName(WORLD_SNO, 402), 0);
    for (int i = 0; i < 5; ++i)
        globals[GLOBALSNO_UNK_1231 + i] = GlobalSNOEntry(BUCKET_MAIN, SNOName(ACTOR_SNO, 410 + i), 0);
    world.tWCD.snoWorld = globals[GLOBALSNO_UNK_689].snoname.snoHandle;
    scene.idSWorld = world.tWCD.idSWorld = world.id;
    scene.idSScene = static_cast<SSceneID>(12);
    scene.snoScene = 501;
    scene.transformWorld.Set(Quaternion(Vector3D(0, 0, 0), 1), Vector3D(100, 200, 0));
    definition.tHeader.Initialize(scene.snoScene, FALSE, FALSE, FALSE, TRUE);
    definition.aabbBounds.wp.Set(0, 0, 0);
    definition.aabbBounds.wvExt.Set(128, 128, 8);
    scene.aabbBoundsLocalLogical = definition.aabbBounds;
    marker.tHeader.Initialize(601, FALSE, FALSE, FALSE, TRUE);
    marker.nLabel = -1;
    Circle circle;
    circle.Set(Vector2D(32, 32), 4);
    marker.tNoSpawnSet.Add_Tracked(circle);
    definition.arMarkerSets.Add_Tracked(marker.tHeader.snoHandle);
    require(scenes.insert(definition) && markers.insert(marker), "register definitions");
    circles.Initialize();
    nodes.Initialize();
    circles.SetBlockCount_Tracked(16);
    nodes.SetBlockCount_Tracked(16);
    current = this;
    sgtAppGlobals.ptGlobalSNOs = &globals;
    gptGroupDefScene = &scenes;
    gptGroupDefMarkerSet = &markers;
    world.tNoSpawnTree.Initialize();
}

Fixture::~Fixture() {
    world.tNoSpawnTree.Dispose();
    SGameManager::GameGet().ptSWorlds->ElementDeleteByID(world.id);
    nodes.Dispose();
    circles.Dispose();
    gptGroupDefMarkerSet = nullptr;
    gptGroupDefScene = nullptr;
    sgtAppGlobals.ptGlobalSNOs = nullptr;
    current = nullptr;
}

bool Fixture::contains(const WorldPlace& point) const {
    const auto& p = point.wp;
    if (point.idSWorld != world.id || world.dwDeleteTime || !std::isfinite(p.x) || !std::isfinite(p.y) ||
        !std::isfinite(p.z)) return false;
    AABB bounds;
    SceneGetLogicalAABBInWorldSpace(scene, bounds);
    Vector3D lo, hi;
    bounds.ComputeBounds(lo, hi);
    return p.x >= lo.x && p.x <= hi.x && p.y >= lo.y && p.y <= hi.y && p.z >= lo.z && p.z <= hi.z;
}

bool Fixture::place(ActorCommonData& actor, const WorldPlace& point) {
    if (!contains(point)) return false;
    const auto& p = point.wp;
    candidate = p;
    blocked = false;
    world.tNoSpawnTree.GetCirclesInRect(Rect2D(p.x, p.y, p.x, p.y), scene,
        [](SceneCommonData&, const Circle& circle) {
            const auto dx = current->candidate.x - circle.wpCenter.x;
            const auto dy = current->candidate.y - circle.wpCenter.y;
            if (dx*dx + dy*dy <= circle.wdRadius * circle.wdRadius) current->blocked = true;
        });
    if (blocked) return false;
    ActorLocationInit(actor.tLocation, point, scene.transformWorld.q, 1);
    return true;
}
}

SSceneID SceneCommonGetSceneIDFromWorldPlace(const WorldPlace& point, BOOL) {
    return current && current->contains(point) ? current->scene.idSScene : SSCENEID_INVALID;
}

// One synthetic tag and a point query stand in for asset tags and a sphere tree.
void AIBroadcastUpdate(Actor&);
void AIBroadcastSetActive(Actor&, BOOL);
SNO ActorGetInheritedTagMapValueSNO(const Actor*, uint32 tag, uint32) {
    return tag == TAG_ACTOR_AI_BROADCAST_SNO_0 ? 701 : SNO_NONE;
}
float ActorGetInheritedTagMapValueFloat(const Actor*, uint32 tag, uint32) {
    require(tag == TAG_ACTOR_AI_BROADCAST_RADIUS_0, "broadcast radius tag");
    return 5.0f;
}
void ACDsCylinderIntersectSphere(const WorldPlace& center, WorldDistance radius,
                                 ACDID ignore, XPooledDataIDList& hits, uint32 flags) {
    require(flags == 7, "query flags");
    auto* records = GameGetActiveGameCommonData().ptACDGlobals->ptACDs;
    TDataArrayIterator<ActorCommonData> it;
    while (auto* data = records->Iterate(it)) {
        if (data->id == ignore || !data->IsInSWorldID(center.idSWorld)) continue;
        if (Vector3D::DistanceSquared(center.wp, data->GetPlace().wp) <= radius * radius)
            hits.AddTail_Tracked(data->id);
    }
}
struct LooteeInfo;
BOOL ConditionEvaluate(SNO condition, const Player*, ACDID, const LooteeInfo*) {
    require(condition == SNO_NONE, "unsupported condition");
    return TRUE;
}
void AIStateMerge(ActorID target, SNO state, uint32 lifetime, ACDID source) {
    require(state == 701 && lifetime == 31 && current->recipient == ACTORID_INVALID,
            "unexpected AI merge");
    current->recipient = target;
    current->source = source;
}

static void placement_checks(void (*run_ticks)(ActorID)) {
    require(gnActorTagCount > 0 && gnMarkerTagCount > 0, "tag tables");
    Fixture fixture;
    auto id = fixture.world.id;
    require(WorldCommonFindBySNO(402, TRUE) == id && sub_71007d5020(id) &&
            sub_71007d5160() && !sub_71007d5020(SWORLDID_INVALID), "registered world");
    auto choice = sub_71007d4d20();
    require(choice >= 410 && choice < 415, "random SNO");
    require(GlobalSNOGet(GLOBALSNO_INVALID) == SNO_NONE &&
            GlobalSNOGet(GLOBALSNO_UBER_BOSS_WORLD_01) == 401 &&
            sub_71007d4af0(401) && sub_71007d4b90(401) == 1 &&
            !sub_71007d4af0(402) && sub_71007d4b90(SNO_NONE) == -1, "world lookup");
    require(!fixture.scenes.insert(fixture.definition) &&
            !fixture.scenes.LockR(601, TRUE), "duplicate and missing scene");
    bool missing = false;
    try {
        ScopedMarkerSetDefinitionLockR absent(501);
    } catch (const std::logic_error&) {
        missing = true;
    }
    require(missing, "missing required marker");
    {
        ScopedSceneDefinitionLockR first(501);
        ScopedSceneDefinitionLockR second(501);
        require(first->tHeader.nLockCount == 2 && second->tHeader.snoHandle == 501 &&
                fixture.scenes.locks() == 1, "nested scene lock");
    }
    fixture.world.tNoSpawnTree.Populate(fixture.world);
    require(!fixture.scenes.locks() && !fixture.markers.locks() &&
            !fixture.marker.tHeader.nLockCount && !fixture.definition.tHeader.nLockCount,
            "definition release");
    auto& game = SGameManager::GameGet();
    auto* actors = game.ptActorGlobals->ptActors;
    auto* records = game.tGCD.ptACDGlobals->ptACDs;
    auto spawn = [&]() -> ActorCommonData& {
        Actor* actor = ActorGet(actors->ElementNew());
        actor->idACD = records->ElementNew();
        auto& data = ACDGet(actor->idACD);
        data.idOwner = actor->id;
        data.fIsAlive = TRUE;
        data.eActorType = ACTORTYPE_MONSTER;
        return data;
    };
    auto& actor = spawn();
    auto& neighbor = spawn();
    WorldPlace target;
    target.idSWorld = fixture.world.id;
    target.wp.Set(103.5f, 201, 1);
    require(fixture.place(actor, target), "initial placement");
    require(actor.GetSWorldID() == id && actor.GetLocationType() == AL_WORLD &&
            actor.GetWorldLocation().idSScene == fixture.scene.idSScene, "scene mapping");
    target.wp.Set(132, 232, 0);
    require(!fixture.place(actor, target), "excluded center");
    target.wp.x += 4;
    require(!fixture.place(actor, target), "excluded edge");
    target.wp.x = 229;
    require(!fixture.place(actor, target), "scene bounds");
    target.wp.x = std::numeric_limits<float>::quiet_NaN();
    require(!fixture.place(actor, target), "invalid coordinate");
    target.wp.Set(100, 200, 0);
    target.idSWorld = SWORLDID_INVALID;
    require(!fixture.place(actor, target) && actor.GetPlace().wp.x == 103.5f, "preserve location");
    target.idSWorld = id;
    target.wp.Set(136, 236, 0);
    require(fixture.place(neighbor, target), "outside circle within bounding box");
    auto& sender = *ActorGet(static_cast<ActorID>(actor.idOwner));
    ActorAI ai{};
    sender.ptAI = &ai;
    AIBroadcastSetActive(sender, TRUE);
    require(ai.dwStatusFlags & (1u << ACTOR_AI_BROADCAST_BIT), "activate broadcast");
    AIBroadcastUpdate(sender);
    require(fixture.recipient == ACTORID_INVALID, "distant recipient");
    target.wp.Set(106.5f, 205, 1);
    require(fixture.place(neighbor, target) && ACDWithinDistance(actor, neighbor, 5) &&
            ACDGetDistanceSquared(actor, neighbor, FALSE) == 25, "neighbor distance");
    neighbor.fIsAlive = FALSE;
    AIBroadcastUpdate(sender);
    require(fixture.recipient == ACTORID_INVALID, "dead recipient");
    neighbor.fIsAlive = TRUE;
    AIBroadcastUpdate(sender);
    require(fixture.recipient == neighbor.idOwner && fixture.source == actor.id &&
            ai.dwNextBroadcastTime == GameGetServerTime() + 30, "nearby recipient");
    AIBroadcastSetActive(sender, FALSE);
    require(!(ai.dwStatusFlags & (1u << ACTOR_AI_BROADCAST_BIT)), "disable broadcast");
    sender.ptAI = nullptr;
    run_ticks(sender.id);
    fixture.world.dwDeleteTime = GameGetServerTime();
    require(!sub_71007d5160() && WorldCommonFindBySNO(402, TRUE) == SWORLDID_INVALID &&
            WorldCommonFindBySNO(402, FALSE) == id && !fixture.place(actor, target), "pending deletion");
    for (auto* data : {&actor, &neighbor}) {
        const auto owner = static_cast<ActorID>(data->idOwner);
        const auto common = data->id;
        records->ElementDeleteByID(common);
        actors->ElementDeleteByID(owner);
        require(!ActorTryToGet(owner) && !ACDTryToGet(common), "expired actor");
    }
}

void exercise_placement(void (*run_ticks)(ActorID)) {
    auto& game = SGameManager::GameGet();
    ActorGlobals actors{};
    ACDGlobals records{};
    MemoryPoolsInitialize();
    actors.ptActors = TChainedDataArrayCreateTracked<Actor, ActorID>("Actors", nullptr, 16);
    records.ptACDs = TChainedDataArrayCreateTracked<ActorCommonData, ACDID>("ACDs", nullptr, 16);
    game.ptActorGlobals = &actors;
    game.tGCD.ptACDGlobals = &records;
    auto& worlds = game.ptSWorlds;
    worlds = TDataArrayCreateTracked<SWorld, int>("Worlds", nullptr, 4);
    placement_checks(run_ticks);
    require(!current && !gptGroupDefScene && !gptGroupDefMarkerSet &&
            !sgtAppGlobals.ptGlobalSNOs && WorldCommonFindBySNO(402, FALSE) == SWORLDID_INVALID,
            "world teardown");
    TDataArrayDispose(worlds);
    worlds = nullptr;
    TChainedDataArrayDispose(records.ptACDs);
    TChainedDataArrayDispose(actors.ptActors);
    game.ptActorGlobals = nullptr;
    game.tGCD.ptACDGlobals = nullptr;
    MemoryPoolsDispose();
    gtSigmaGlobals.ptMemoryPools = nullptr;
}
