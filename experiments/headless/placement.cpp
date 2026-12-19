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
#include "X/Common/Actors/ActorCollision.h"
#include <cmath>
#include "X/Common/TagMaps/MarkerTags.h"
#include <limits>
#include <stdexcept>

void ActorCollisionInitializeForGame();
void ActorCollisionDisposeForGame();
void ActorCollisionInitializeForWorld(WorldCommonData&);
void ActorCollisionDisposeForWorld(WorldCommonData&);
void LocationSetBounds(SNO, WorldLocation&, const ActorDefinition*);
void ACDsIntersectLineSeg(const WorldPlace&, const WorldPlace&, XPooledDataIDList&, uint32);
void ACDsIntersectSphere(const WorldPlace&, WorldDistance, ACDID, XPooledDataIDList&, uint32);
void ACDsCylinderIntersectCylinder(const WorldPlace&, WorldDistance, WorldDistance, ACDID,
                                  XPooledDataIDList&, uint32);
void ACDSetBoundingSphere(ActorCommonData&, const Sphere&);
namespace {
void require(bool ok, const char* why) {
    if (!ok) throw std::logic_error(why);
}
[[noreturn]] void unsupported() { throw std::logic_error("unsupported world service"); }
BOOL DefinitionCurrentlyPreCaching() { return FALSE; }
}

const Vector3D cgwpNull(0, 0, 0);
int32 TagMapGetInt(const CTagMap*, uint32) { unsupported(); }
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

DesktopGroup* gptGroupDefActor = nullptr;
DesktopGroup* gptGroupDefScene = nullptr;
DesktopGroup* gptGroupDefMarkerSet = nullptr;
SWorld::SWorld() = default;
SWorld::~SWorld() = default;

namespace {
struct Fixture {
    DesktopGroup monsters{load_actor};
    DesktopGroup scenes{load_scene}, markers{load_markers};
    GlobalSNOArray globals;
    SceneCommonData scene{};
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
    require(monsters.insert(801, actor_bytes(801, 1, 0.5f)) &&
            scenes.insert(501, scene_bytes(501, 601)) &&
            markers.insert(601, marker_bytes(601, 4)), "register definitions");
    circles.Initialize();
    nodes.Initialize();
    circles.SetBlockCount_Tracked(16);
    nodes.SetBlockCount_Tracked(16);
    current = this;
    sgtAppGlobals.ptGlobalSNOs = &globals;
    gptGroupDefActor = &monsters;
    gptGroupDefScene = &scenes;
    gptGroupDefMarkerSet = &markers;
    ActorCollisionInitializeForWorld(world.tWCD);
    world.tNoSpawnTree.Initialize();
}

Fixture::~Fixture() {
    ActorCollisionDisposeForWorld(world.tWCD);
    world.tNoSpawnTree.Dispose();
    SGameManager::GameGet().ptSWorlds->ElementDeleteByID(world.id);
    nodes.Dispose();
    circles.Dispose();
    gptGroupDefMarkerSet = nullptr;
    gptGroupDefActor = nullptr;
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
    if (!actor.IsInWorld()) {
        ActorLocationInit(actor.tLocation, point, scene.transformWorld.q, 1);
        auto& loc = actor.GetWorldLocation();
        LocationSetBounds(actor.snoActor, loc, nullptr);
        ActorCollisionInitialize(actor);
        require(loc.ptSphereNode, "index actor");
    } else {
        auto& loc = actor.GetWorldLocation();
        Sphere old = loc.wsBounds;
        loc.transform.Set(scene.transformWorld.q, p);
        LocationSetBounds(actor.snoActor, loc, nullptr);
        ACDSetBoundingSphere(actor, old);
    }
    return true;
}
}

SSceneID SceneCommonGetSceneIDFromWorldPlace(const WorldPlace& point, BOOL) {
    return current && current->contains(point) ? current->scene.idSScene : SSCENEID_INVALID;
}

// The synthetic sender has one active broadcast slot.
void AIBroadcastUpdate(Actor&);
void AIBroadcastSetActive(Actor&, BOOL);
SNO ActorGetInheritedTagMapValueSNO(const Actor*, uint32 tag, uint32) {
    return tag == TAG_ACTOR_AI_BROADCAST_SNO_0 ? 701 : SNO_NONE;
}
float ActorGetInheritedTagMapValueFloat(const Actor*, uint32 tag, uint32) {
    require(tag == TAG_ACTOR_AI_BROADCAST_RADIUS_0, "broadcast radius tag");
    return 5.0f;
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

static void malformed_checks() {
    auto reject = [](DefinitionBytes bytes) {
        DesktopGroup group(load_markers);
        require(group.insert(601, std::move(bytes)), "stage malformed input");
        try {
            group.LockR(601, FALSE);
        } catch (const std::logic_error&) {
            require(!group.load_count() && !group.locks() && !group.evict(601), "failed load cached");
            return;
        }
        throw std::logic_error("accepted malformed definition");
    };
    reject({});
    reject(scene_bytes(601, 701));
    reject(marker_bytes(602, 4));
    reject(marker_bytes(601, -1));
    reject(marker_bytes(601, std::numeric_limits<float>::quiet_NaN()));
    auto bad = marker_bytes(601, 4);
    bad[0] = 2;
    reject(bad);
    bad = marker_bytes(601, 4);
    bad[15] = 255; // high byte of the block offset
    reject(bad);
    bad = marker_bytes(601, 4);
    bad.pop_back();
    reject(bad);
    --bad[16]; // matching length, fractional circle
    reject(bad);
}

static void collision_checks(const ActorCommonData& actor, const ActorCommonData& neighbor) {
    WorldPlace probe = neighbor.GetPlace();
    auto query = [&](ACDID ignore, uint32 mask, bool broad = false) {
        XPooledDataIDList hits(MemoryPoolsGetDATAIDListPool());
        auto fn = broad ? ACDsIntersectSphere : ACDsCylinderIntersectSphere;
        fn(probe, 0.25f, ignore, hits, mask);
        auto pos = hits.GetHeadPosition();
        if (!pos) return ACDID_INVALID;
        auto hit = static_cast<ACDID>(hits.GetNext(pos));
        require(!pos, "duplicate hit");
        return hit;
    };
    constexpr uint32 normal = 1u << ACTOR_SPHERE_TREE_NORMAL;
    probe.wp.z += 0.5f;
    probe.wp.x += 0.875f;
    require(query(actor.id, normal, true) == neighbor.id &&
            query(actor.id, normal) == ACDID_INVALID, "sphere candidate outside cylinder");
    probe.wp.x -= 0.25f;
    require(query(actor.id, normal) == neighbor.id &&
            query(neighbor.id, normal) == ACDID_INVALID &&
            query(actor.id, ACTOR_SPHERE_TREE_FLAGS_ALL ^ normal) == ACDID_INVALID, "collision filters");
    XPooledDataIDList cylinders(MemoryPoolsGetDATAIDListPool());
    ACDsCylinderIntersectCylinder(probe, 0.25f, 1, actor.id, cylinders, normal);
    auto pos = cylinders.GetHeadPosition();
    require(pos && cylinders.GetNext(pos) == neighbor.id && !pos, "cylinder overlap");
    WorldPlace start = probe, end = probe;
    start.wp.x -= 2;
    end.wp.x += 2;
    XPooledDataIDList line(MemoryPoolsGetDATAIDListPool());
    ACDsIntersectLineSeg(start, end, line, normal);
    pos = line.GetHeadPosition();
    require(pos && line.GetNext(pos) == neighbor.id && !pos, "line through cylinder");
    start.wp.z += 2;
    end.wp.z += 2;
    XPooledDataIDList above(MemoryPoolsGetDATAIDListPool());
    ACDsIntersectLineSeg(start, end, above, normal);
    require(above.IsEmpty(), "line above cylinder");
    auto* worlds = SGameManager::GameGet().ptSWorlds;
    auto other = worlds->ElementNew();
    auto& empty = SWorldGet(other)->tWCD;
    empty.idSWorld = other;
    ActorCollisionInitializeForWorld(empty);
    probe.idSWorld = other;
    require(query(actor.id, normal) == ACDID_INVALID, "cross-world collision");
    ActorCollisionDisposeForWorld(empty);
    worlds->ElementDeleteByID(other);
    require(query(actor.id, normal) == ACDID_INVALID, "expired world collision");
    probe = neighbor.GetPlace();
    probe.wp.Set(136, 236, 0);
    require(query(actor.id, normal) == ACDID_INVALID, "stale sphere after move");
}

static void placement_checks(void (*run_ticks)(ActorID)) {
    require(gnActorTagCount > 0 && gnMarkerTagCount > 0, "tag tables");
    malformed_checks();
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
    require(!fixture.scenes.insert(501, scene_bytes(501, 602)) &&
            !fixture.scenes.LockR(601, TRUE), "duplicate and missing scene");
    DesktopGroup invalidScene(load_scene);
    require(invalidScene.insert(502, scene_bytes(502, 699)), "stage missing dependency");
    bool dangling = false;
    try {
        invalidScene.LockR(502, FALSE);
    } catch (const std::logic_error&) {
        dangling = true;
    }
    require(dangling && !invalidScene.load_count() && !fixture.markers.locks(), "dangling marker");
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
        fixture.scene.aabbBoundsLocalLogical = first->aabbBounds;
        require(!fixture.scenes.evict(501) && fixture.scenes.load_count() == 1, "pinned scene");
        require(first->tHeader.nLockCount == 2 && second->tHeader.snoHandle == 501 &&
                fixture.scenes.locks() == 1, "nested scene lock");
    }
    require(fixture.scenes.evict(501), "evict released scene");
    fixture.world.tNoSpawnTree.Populate(fixture.world);
    require(!fixture.scenes.locks() && !fixture.markers.locks() &&
            fixture.scenes.load_count() == 2 && fixture.markers.load_count() == 1,
            "definition release");
    auto& game = SGameManager::GameGet();
    auto* actors = game.ptActorGlobals->ptActors;
    auto* records = game.tGCD.ptACDGlobals->ptACDs;
    auto spawn = [&]() -> ActorCommonData& {
        Actor* actor = ActorGet(actors->ElementNew());
        actor->idACD = records->ElementNew();
        auto& data = ACDGet(actor->idACD);
        data.idOwner = actor->id;
        data.tLocation.eActorLocation = AL_NONE;
        data.fIsAlive = TRUE;
        data.snoActor = 801;
        ScopedActorDefinitionLockR definition(data.snoActor);
        data.eActorType = definition->eType;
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
    require(fixture.monsters.load_count() == 1 && !fixture.monsters.locks(), "shared actor bounds");
    collision_checks(actor, neighbor);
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
        ActorCollisionDispose(*data);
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
    ActorCollisionInitializeForGame();
    placement_checks(run_ticks);
    ActorCollisionDisposeForGame();
    require(!current && !gptGroupDefActor && !gptGroupDefScene && !gptGroupDefMarkerSet &&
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
