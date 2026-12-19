// Boot the recovered server code as far as it goes. No window, no sockets.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "X/Common/Game.h"
#include "X/Common/Shell/CmdLine.h"
#include "X/Server/SGame.h"
#include "X/Server/SGameManager.h"
#include "X/Sigma/Sigma.h"
#include "full_files.hpp"
#include "full_stubs.hpp"

void CmdLineParse(LPCSTR commandLine);
void InitializeFilesNX64(const char* mount, bool readOnly);
void InitializeTimeNX64();
BOOL AppInitialize();
void SNetworkStart();
void SNetworkStop();
BOOL SNetworkIsRunning();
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

bool boot(int ticks) {
    stage("clock");
    InitializeTimeNX64();
    stage("files");
    InitializeFilesNX64("data", true);
    CmdLineParse("");
    stage("SigmaInit");
    SigmaInit("D3Sanctuary", 0);
    stage("AppInitialize");
    if (!AppInitialize()) return fail("application initialization returned false");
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
    const SGameID game = SGameInitializeGame(params, nullptr);
    if (game == SGAMEID_INVALID) return fail("no game");
    stage("ticks");
    for (int tick = 0; tick < ticks; ++tick) {
        SGameManager::QueueGameFrameUpdate(1);
        SGameManager::UpdateGames(50);
        pause_milliseconds(17);
    }
    stage("shutdown");
    SGameManager::DisposeGames();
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
