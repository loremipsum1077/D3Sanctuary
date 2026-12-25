// Added to the item code by rules_overlay.py, just before the function that restores a saved item.
// Saves from before the PC bag grid can hold tall items that cover each other, and the original
// restore deletes an item whose square is taken. This finds free squares first. If the bag has no
// room left for a tall item, that item keeps one square, as it had in the older save.
extern BOOL gfSanctuaryOneSquare;

struct SanctuaryRestoreSquares
{
    SanctuaryRestoreSquares(const ActorCommonData & tACDItem, InventoryLocation & tInvLoc)
    {
        if (tInvLoc.eSlot != SLOT_PLAYER_BACKPACK && tInvLoc.eSlot != SLOT_PLAYER_SHARED_STASH)
            return;
        if (Free(tACDItem, tInvLoc) || Find(tACDItem, tInvLoc))
            return;
        gfSanctuaryOneSquare = TRUE;
        if (!Free(tACDItem, tInvLoc))
            Find(tACDItem, tInvLoc);
    }
    ~SanctuaryRestoreSquares() { gfSanctuaryOneSquare = FALSE; }

    static bool Free(const ActorCommonData & tACDItem, const InventoryLocation & tInvLoc)
    {
        if (!sDoesItemFitAtThisLocation(tACDItem, tInvLoc))
            return false;
        InventoryOverlapList tList;
        ACDInventoryTestOverlap(tACDItem, tInvLoc, tList);
        return tList.Count() == 0;
    }
    static bool Find(const ActorCommonData & tACDItem, InventoryLocation & tInvLoc)
    {
        InventoryLocation tFound = tInvLoc;
        if (!sACDInventoryFindBestLocation(tACDItem, tFound, NULL))
            return false;
        tInvLoc = tFound;
        return true;
    }
};
