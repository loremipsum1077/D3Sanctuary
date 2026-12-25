# Items, loot and vendors

## Works

- Gold and magic item drops, picking them up and equipping them.
- Buying and selling with vendors, and the healer.
- Two-square items in the bag and stash. Items that overlapped in an older save move to free squares when the hero loads. If the bag is full, an item keeps one square, so none is lost.
- Server rules `experienceRate` (exactly 3x at 300%), `itemDropRate` (half of ordinary kills drop at 1000%, against about one in twenty) and `allFollowers` (all three out, dismissing and rejoining); see [settings](../SETTINGS.md#server-rules).

## Partly working

- Server rule `legendaryDropRate` loads, but a low-level hero rolls no legendaries, so its effect has not been seen ([settings](../SETTINGS.md#server-rules)).
- Embedded item and crafting data is passed through the gateway unchanged. Its fields have not been compared.

## Not working yet

- Crafting has not been tested. For the stash, only loading its items has.
