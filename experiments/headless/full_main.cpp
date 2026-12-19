// Boot the recovered server code as far as it goes. No window, no sockets.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "BlizzardCore/Include/Blizzard/Lock.h"
#include "X/Common/ActorCommonData.h"
#include "X/Common/Game.h"
#include "X/Common/Shell/CmdLine.h"
#include "X/Client/Prefetch.h"
#include "X/Client/SNOPreload.h"
#include "X/Server/SGame.h"
#include "X/Server/SScene.h"
#include "X/Server/SWorld.h"
#include "X/Server/SGameManager.h"
#include "X/Sigma/Sigma.h"
#include "full_files.hpp"
#include "full_stubs.hpp"

void CmdLineParse(LPCSTR commandLine);
void InitializeFilesNX64(const char* mount, bool readOnly);
void InitializeTimeNX64();
BOOL AppInitialize();
void SNOFilesUpdate();
namespace Console::IO { void Update(); }
BOOL SNOFilesAsyncHasPending();
void SNetworkStart();
void SNetworkStop();
BOOL SNetworkIsRunning();
extern Blizzard::Lock::RMutex sgtServerIdleMutex;
SGameID SGameInitializeGame(GameParams& params, const OnlineService::PlayerResolveData* player);

namespace {
std::string environment(const char* name) {
    char* value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, name) || !value) return {};
    std::string copy(value);
    std::free(value);
    return copy;
}

bool fail(const char* reason) {
    std::fprintf(stderr, "boot: stopped stage=%s reason=%s missing_files=%zu\n", current_stage(), reason,
                 missing_file_count());
    return false;
}

uint32 server_time(SGameID game) {
    Blizzard::Lock::ScopedMutex lock(sgtServerIdleMutex);
    return SGameManager::GameGet(game).tGCD.dwServerTime;
}

bool world_created(SGameID id) {
    Blizzard::Lock::ScopedMutex lock(sgtServerIdleMutex);
    TDataArrayIterator<SWorld> it;
    while (SGameManager::GameGet(id).ptSWorlds->Iterate(it))
        if (SWorldIsCreated(*it.ptElement)) return true;
    return false;
}

// The client frame loop used to complete asynchronous loads. World creation on
// the server thread waits for them, so this loop takes over that part.
void pump_loading() {
    Console::IO::Update();
    SNOFilesUpdate();
    Prefetch::Update(FALSE);
    pause_milliseconds(5);
}

// Startup waits only for the urgent definitions. Fast locks return blank
// fallback data, without an error, for anything that is still in the queue.
bool finish_preload() {
    constexpr int PRIORITIES = 3;
    for (int wait = 0; wait < 24000; ++wait) {
        bool busy = SNOFilesAsyncHasPending();
        for (int priority = 0; priority < PRIORITIES; ++priority)
            busy |= Prefetch::HasPriorityPending(priority) != 0;
        if (!busy) return true;
        pump_loading();
    }
    return false;
}

// A game that ticks but holds nothing is not a success.
struct Population { uint32 worlds, scenes, actors; };
Population population(SGameID id) {
    Blizzard::Lock::ScopedMutex lock(sgtServerIdleMutex);
    SGame& game = SGameManager::GameGet(id);
    const Population found{game.ptSWorlds->GetTotalCount(), game.ptSScenes->GetTotalCount(),
                           game.tGCD.ptACDGlobals->ptACDs->GetTotalCount()};
    std::printf("population: worlds=%u scenes=%u actors=%u\n", found.worlds, found.scenes, found.actors);
    return found;
}

bool boot(uint32 ticks) {
    stage("clock");
    InitializeTimeNX64();
    stage("files");
    InitializeFilesNX64("data", true);
    CmdLineParse("");
    stage("SigmaInit");
    SigmaInit("D3Sanctuary", 0);
    stage("AppInitialize");
    if (!AppInitialize()) return fail("application initialization returned false");
    stage("preload");
    if (!finish_preload()) return fail("definitions are still loading");
    SNOPreload::InitializeForGame();
    if (!finish_preload()) return fail("game definitions are still loading");
    stage("SNetworkStart");
    SNetworkStart();
    if (!SNetworkIsRunning()) return fail("listener did not start");
    stage("SGameInitializeGame");
    GameParams params;
    GameParamsSetDefault(params, GT_DIABLO3);
    params.bValid = TRUE;
    params.dwSeed = 1;
    params.eMode = GAMEMODE_PLAYING;
    params.nGameParts = GAME_PARTS_BATTLENET_NETWORK;
    params.dwInitialUpdateCount = 0;
    params.dwMaxGameTime = static_cast<uint32>(-1);
    strcpy_s(params.szGameName, "Sanctuary");
    SGameID game;
    {
        // The application's own server thread updates games. Hold its lock, as
        // the original start and dispose paths do.
        Blizzard::Lock::ScopedMutex lock(sgtServerIdleMutex);
        game = SGameInitializeGame(params, nullptr);
        // Scenes sleep until a player comes near. Nobody can join yet, so use
        // the original game option that keeps them awake.
        if (game != SGAMEID_INVALID)
            SGameManager::GameGet(game).tGCD.tTemplate.uFlags |= 1ull << GPF_KEEP_ALL_SCENES_ACTIVE;
    }
    if (game == SGAMEID_INVALID) return fail("no game");
    stage("ticks");
    const uint32 first = server_time(game);
    uint32 elapsed = 0;
    uint32 created = 0;
    for (int wait = 0; wait < 12000 && (!created || elapsed < created + ticks); ++wait) {
        pump_loading();
        elapsed = server_time(game) - first;
        if (!created && world_created(game)) {
            created = elapsed;
            std::printf("starting world: created at tick %u\n", created);
        }
    }
    std::printf("game time: first=%u advanced=%u\n", first, elapsed);
    if (!created) return fail("the starting world was not created");
    if (elapsed < created + ticks) return fail("game time did not advance");
    const Population found = population(game);
    if (!found.worlds || !found.scenes || !found.actors) return fail("the starting world is empty");
    stage("shutdown");
    {
        Blizzard::Lock::ScopedMutex lock(sgtServerIdleMutex);
        SGameManager::DisposeGames();
    }
    SNetworkStop();
    if (SNetworkIsRunning()) return fail("listener still running");
    return true;
}
}  // namespace

int main(int argc, char** argv) {
    watch_crashes();
    const std::string data = argc > 1 ? argv[1] : environment("D3_GAME_DATA");
    mount_files(data.c_str(), "run");
    list_stub_data();
    std::printf("game data: %s\n", has_game_data() ? "provided" : "none");
    const bool passed = boot(120);
    if (passed) std::puts("full: passed");
    std::fflush(nullptr);
    // Server threads may still run after an early stop.
    end_process(passed ? 0 : 2);
}
