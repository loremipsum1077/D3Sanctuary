// All followers at once (game/full_rules.cpp): appended in memory to the server's
// hireling unit, where the open ground search and the stable loader are declared.
//
// Brings out one more follower of the given class on open ground beside the hero,
// with the gear, skills and level saved in the hero's stable. Only followers the
// hero has hired before have a stable entry; the caller checks that.
ACDID SanctuaryFollowerSpawn(ActorCommonData & tACDPlayer, HirelingClass eClass)
{
    PowerAPIChooseOpenGround tGround;
    SigmaMemoryClear(&tGround, sizeof(tGround));
    PowerGetNavPlaceFromACD(&tACDPlayer, tGround.tNavPlace);
    WorldPlace tPlace;
    NavMeshHandle tNavMesh;
    if (!PowerAPI_DoChooseOpenGround(HirelingGetSNO(eClass, HT_NORMAL), 1.0f, tGround, tPlace, tNavMesh))
        return ACDID_INVALID;
    return SHirelingLoadFromStable(tACDPlayer.id, eClass, tPlace, cgqIdentity, HT_NORMAL);
}
