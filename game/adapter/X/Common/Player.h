#pragma once
// EncounterTypes.cpp only iterates opaque pointers. This fixture has no
// binary compatibility with the game's player object.
struct Player;
Player* PlayerGetFirstInGame();
Player* PlayerGetNextInGame(const Player* current);
