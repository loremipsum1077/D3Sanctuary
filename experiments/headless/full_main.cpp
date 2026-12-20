// Boot the recovered server code as far as it goes. No window. The only socket
// is the loopback listener, which opens when D3_SERVE_PORT is set.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include "BlizzardCore/Include/Blizzard/Lock.h"
#include "X/Common/ActorCommon.h"
#include "X/Common/ActorCommonData.h"
#include "X/Common/Game.h"
#include "X/Common/Shell/CmdLine.h"
#include "X/Common/Player.h"
#include "X/Client/Prefetch.h"
#include "X/Client/SNOPreload.h"
#include "X/Server/SGame.h"
#include "X/Server/SHero.h"
#include "X/Server/SScene.h"
#include "X/Server/SWorld.h"
#include "X/Server/SGameManager.h"
#include "X/Sigma/Sigma.h"
#include "full_files.hpp"
#include "full_guest.hpp"
#include "full_heroes.hpp"
#include "full_layouts.hpp"
#include "full_link.hpp"
#include "full_messages.hpp"
#include "full_stubs.hpp"

void CmdLineParse(LPCSTR commandLine);
void InitializeFilesNX64(const char* mount, bool readOnly);
void InitializeTimeNX64();
BOOL AppInitialize();
void SNOFilesUpdate();
namespace Console::IO { void Update(); }
namespace Console::Online {
void PartyUpdateCachedRemotePlayerAccountAndHero(int32, OnlineService::HeroId, const D3::Account::SavedDefinition&,
                                                 const D3::Hero::SavedDefinition&);
}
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

// Two threads change a game. The listener thread holds the mutex and the game
// worker holds the semaphore. Stop both before looking at game data.
class ServerPause {
public:
    ServerPause() : lock_(sgtServerIdleMutex) { sgtAppGlobals.tGlobalServerSemaphore.WaitForever(); }
    ~ServerPause() { sgtAppGlobals.tGlobalServerSemaphore.Set(); }
    ServerPause(const ServerPause&) = delete;
    ServerPause& operator=(const ServerPause&) = delete;

private:
    Blizzard::Lock::ScopedMutex lock_;
};

uint32 server_time(SGameID game) {
    const ServerPause pause;
    return SGameManager::GameGet(game).tGCD.dwServerTime;
}

bool world_created(SGameID id) {
    const ServerPause pause;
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
    const ServerPause pause;
    SGame& game = SGameManager::GameGet(id);
    const Population found{game.ptSWorlds->GetTotalCount(), game.ptSScenes->GetTotalCount(),
                           game.tGCD.ptACDGlobals->ptACDs->GetTotalCount()};
    std::printf("population: worlds=%u scenes=%u actors=%u\n", found.worlds, found.scenes, found.actors);
    return found;
}

// Run a check inside the game context, as the server thread does.
template <class Check>
auto inside(SGameID id, Check check) {
    const ServerPause pause;
    const BOOL back = GameServerCodeEnter_Track() || _GameServerCodeEnter(id);
    auto result = check();
    GameServerCodeLeave_Tracked(back);
    return result;
}

struct Standing { bool present; float x, y, z; };
Standing standing(SGameID id) {
    return inside(id, [] {
        const Player* player = PlayerGetFirstInGame();
        ActorCommonData* actor = player ? ACDTryToGet(player->idPlayerACD) : nullptr;
        if (!actor) return Standing{};
        const WorldPlace place = actor->GetPlace();
        return Standing{true, place.wp.x, place.wp.y, place.wp.z};
    });
}

template <class Done>
bool wait_for(Guest& guest, Done done, int milliseconds = 30000) {
    for (int waited = 0; waited < milliseconds; waited += 5) {
        if (!guest.poll()) return fail("the guest could not read a message");
        if (done()) return true;
        pump_loading();
    }
    return false;
}

// Join, appear in the world, take some steps, then go.
bool visit(SGameID game, bool ask) {
    Guest guest;
    stage("guest join");
    guest.connect();
    guest.join();
    if (!wait_for(guest, [&] { return guest.setup || guest.quit || !guest.connected(); }) || !guest.setup)
        return fail("the guest was not admitted");
    stage("guest setup");
    guest.finish_setup();
    if (!wait_for(guest, [&] { return guest.setup_done && guest.placed; }))
        return fail("the guest was not placed in the world");
    const Standing start = standing(game);
    if (!start.present) return fail("the server has no hero for the guest");
    std::printf("guest: hero=%s player=%d actors=%u x=%.1f y=%.1f z=%.1f\n", guest.hero.c_str(), guest.player,
                guest.actors, guest.x, guest.y, guest.z);
    // Scenes sleep until a player comes near, so their actors appear only now.
    if (!population(game).actors || !guest.actors) return fail("no scene woke up around the guest");
    stage("guest movement");
    guest.finish_loading();
    if (!wait_for(guest, [&] { return inside(game, [] {
            const Player* player = PlayerGetFirstInGame();
            const ActorCommonData* actor = player ? ACDTryToGet(player->idPlayerACD) : nullptr;
            return actor && !actor->IsImmobilized();
        }); }))
        return fail("the server never released the hero");
    bool moved = false;
    // The spawn point may face a wall, so try the four directions.
    for (int side = 0; side < 4 && !moved; ++side) {
        const float step = 1.0f, dx = side == 0 ? step : side == 1 ? -step : 0, dy = side == 2 ? step : side == 3 ? -step : 0;
        guest.move(start.x + dx, start.y + dy, start.z, server_time(game));
        moved = wait_for(guest, [&] {
            const Standing now = standing(game);
            return now.present && (now.x - start.x) * dx + (now.y - start.y) * dy > 0.5f;
        }, 2000);
    }
    const Standing end = standing(game);
    std::printf("guest: moved=%d x=%.1f y=%.1f corrections=%u acknowledged=%u\n", moved, end.x, end.y, guest.desyncs,
                guest.acknowledged);
    if (!moved) return fail("the server did not accept a movement");
    stage("guest leave");
    if (ask) guest.leave();
    else guest.drop();
    if (!wait_for(guest, [&] { return !standing(game).present; })) return fail("the hero stayed behind");
    unsigned messages = 0;
    for (const auto& [name, count] : guest.received) messages += count;
    std::printf("guest: left asked=%d messages=%u kinds=%zu saves=%u\n", ask, messages, guest.received.size(),
                guest_hero_saves());
    return true;
}

// Create a game and wait until its starting world runs.
bool start_game(SGameID& game, uint32 seed, uint32 ticks) {
    stage("SGameInitializeGame");
    GameParams params;
    GameParamsSetDefault(params, GT_DIABLO3);
    params.bValid = TRUE;
    params.dwSeed = seed;
    params.eMode = GAMEMODE_PLAYING;
    params.nGameParts = GAME_PARTS_BATTLENET_NETWORK;
    params.dwInitialUpdateCount = 0;
    params.dwMaxGameTime = static_cast<uint32>(-1);
    strcpy_s(params.szGameName, "Sanctuary");
    if (hero_is_hardcore()) params.dwCreationFlags |= 1 << GAMECREATEPARAM_HARDCORE;
    sgtAppGlobals.nGameParts = params.nGameParts;  // Otherwise the server refuses to send anything.
    {
        // The application's own server thread updates games. Hold its lock, as
        // the original start and dispose paths do.
        Blizzard::Lock::ScopedMutex lock(sgtServerIdleMutex);
        game = SGameInitializeGame(params, nullptr);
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
    const Population empty = population(game);
    if (!empty.worlds || !empty.scenes) return fail("the starting world is empty");
    return true;
}

void end_game() {
    Blizzard::Lock::ScopedMutex lock(sgtServerIdleMutex);
    SGameManager::DisposeGames();
}

// Keep a recent save, in case this process stops during a game.
void save_players(SGameID game) {
    inside(game, [] {
        if (Player* player = PlayerGetFirstInGame(); player && ACDTryToGet(player->idPlayerACD)) {
            SHero::PlayerSaveData data;
            if (SHero::Save(*player, data, 0))
                Console::Online::PartyUpdateCachedRemotePlayerAccountAndHero(
                    player->nPlayerIndex, player->uHeroId, data.tAccountDefinition, data.tHeroDefinition);
        }
        return true;
    });
}

// Each client gets a new game, which resumes where its hero stopped.
bool serve(int port, const std::string& store) {
    stage("serve");
    if (store.empty()) return fail("set D3_DATA_DIR to the folder of the saves, as for the login server");
    if (!open_saves(store)) return fail("cannot open the saves");
    if (port < 1024 || port > 65535 || !listen_loopback(static_cast<unsigned short>(port)))
        return fail("cannot listen on the loopback port");
    std::printf("loopback: listening port=%d\n", port);
    std::fflush(nullptr);
    for (;;) {
        unsigned long long hero = 0;
        pump_loading();
        if (!accept_loopback(hero)) continue;
        std::printf("loopback: client connected hero=%llu\n", hero);
        std::fflush(nullptr);
        if (!select_hero(store, hero)) {
            std::puts("loopback: unknown hero");
            close_loopback();
            continue;
        }
        SGameID game;
        if (!start_game(game, static_cast<uint32>(_time64(nullptr)), 1)) return false;
        stage("serve");
        queue_link(link_loopback());
        const auto minute = std::chrono::minutes(1);
        auto next_save = std::chrono::steady_clock::now() + minute;
        while (pump_loopback()) {
            pump_loading();
            if (std::chrono::steady_clock::now() < next_save) continue;
            save_players(game);
            next_save += minute;
        }
        // The server saves the hero after it notices the lost connection.
        for (int wait = 0; wait < 4000 && standing(game).present; ++wait) pump_loading();
        if (standing(game).present) return fail("the hero stayed behind");
        end_game();
        std::puts("loopback: client left");
        std::fflush(nullptr);
    }
}

bool boot(uint32 ticks) {
    stage("clock");
    InitializeTimeNX64();
    stage("files");
    InitializeFilesNX64("data", true);
    CmdLineParse("");
    const std::string replace = environment("D3_REPLACE");
    if (!replace.empty()) {
        const int count = use_replacements(replace.c_str());
        std::printf("replacements: files=%d\n", count);
        if (count <= 0) return fail("no converted definitions in D3_REPLACE");
    }
    stage("SigmaInit");
    SigmaInit("D3Sanctuary", 0);
    stage("AppInitialize");
    if (!AppInitialize()) return fail("application initialization returned false");
    const std::string layouts = environment("D3_WRITE_LAYOUTS");
    if (!layouts.empty() && !write_layouts(layouts.c_str())) return fail("could not write the layouts");
    const std::string formats = environment("D3_WRITE_MESSAGES");
    if (!formats.empty() && !write_messages(formats.c_str())) return fail("could not write the message formats");
    const std::string list = environment("D3_EXPORT_LIST"), folder = environment("D3_EXPORT_FOLDER");
    if (!list.empty() && !folder.empty()) {
        const int written = export_definitions(list.c_str(), folder.c_str());
        std::printf("export: files=%d\n", written);
        std::fflush(nullptr);
        end_process(written > 0 ? 0 : 2);
    }
    stage("preload");
    if (!finish_preload()) return fail("definitions are still loading");
    SNOPreload::InitializeForGame();
    if (!finish_preload()) return fail("game definitions are still loading");
    if (!replace.empty()) {  // Show that the running server sees the merged balance.
        std::printf("monster health by level:");
        for (int level = 0; level < 4; ++level) std::printf(" %.2f", ActorGetHandicapHealthScalar(level));
        std::puts("");
    }
    stage("SNetworkStart");
    SNetworkStart();
    if (!SNetworkIsRunning()) return fail("listener did not start");
    const int port = std::atoi(environment("D3_SERVE_PORT").c_str());
    if (port) return serve(port, environment("D3_DATA_DIR"));
    SGameID game;
    if (!start_game(game, 1, ticks)) return false;
    // Alternate between a requested logout and a lost connection.
    const int visits = std::max(2, std::atoi(environment("D3_GUEST_VISITS").c_str()));
    for (int i = 0; i < visits; ++i)
        if (!visit(game, i % 2 == 0)) return false;
    if (!replace.empty()) std::printf("replacements: used=%zu\n", replacements_used());
    stage("shutdown");
    end_game();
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
