#pragma once
// A Challenge Rift from a file the player supplied (bgs/challenge.hpp picks it;
// the login server names it in the game request). The original party code
// handed the game its challenge through Console::Online::PartyGetGameParams;
// here that comes from the loaded file.
#include <cstdint>
#include <string>

// Reads a WeeklyChallengeData file. False, and nothing loaded, when it does not
// hold a rift, a hero and an account.
bool load_challenge(const std::string& path, uint32_t number, int64_t end_time);
bool challenge_loaded();
// Gives a new game the loaded rift: its seed, boss, floors and pylons.
void apply_challenge(int32_t game);
