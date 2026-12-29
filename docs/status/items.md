# Items, loot and vendors

## Works

- Gold and magic item drops, picking them up and equipping them.
- Buying and selling with vendors, and the healer.
- Two-square items in the bag and stash. Items that overlapped in an older save move to free squares when the hero loads. If the bag is full, an item keeps one square, so none is lost.
- The stash, in whole tabs of 70 squares as on PC: three from the start and five more for gold (100,000 to 500,000). Bought tabs and the items in them are kept after a restart.
- The Altar of Rites opens in New Tristram in Adventure Mode. No seal has been unlocked yet.
- The weekly Challenge Rift cache (`weeklyChallengeCache`) arrives in the bag, opens and drops its rewards; see [settings](../SETTINGS.md#server-rules).
- Server rules `experienceRate` (exactly 3x at 300%), `itemDropRate` (half of ordinary kills drop at 1000%, against about one in twenty) and `allFollowers` (all three out, dismissing and rejoining); see [settings](../SETTINGS.md#server-rules).
- Jewelry at the Jeweler: an amulet was crafted from gems and gold. Plans for rings and amulets add their recipes there (tried with the Hellfire amulet), and ones used up by an earlier version come back when the hero loads.
- Nephalem Glory globes drop from elites, show and can be picked up.
- Items that only the Switch has, such as its amiibo device, are removed from the bag and stash. The PC game cannot show them, so they blocked squares that looked empty.
- Gems go into an item straight from the open stash.
- Kadala's items and the legendaries Kanai's Cube picks when upgrading rares differ from session to session. The Cube was checked by running its roll on the server, not by using it in the game. Enchanting and reforging use the same change and have not been tried.

## Partly working

- Server rule `legendaryDropRate` loads, but a low-level hero rolls no legendaries, so its effect has not been seen ([settings](../SETTINGS.md#server-rules)).
- Embedded item and crafting data is passed through the gateway unchanged. Its fields have not been compared.

## Not working yet

- Crafting at the Blacksmith has not been tested.
- The Jeweler and Blacksmith can charge less gold than the PC game shows. The console data has lower prices for many recipes.
