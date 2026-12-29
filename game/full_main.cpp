// Boot the recovered server code as far as it goes. No window. The only socket
// is the loopback listener, which opens when D3_SERVE_PORT is set.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <initializer_list>
#include <map>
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
#include "X/Sigma/DataStructures/XVar.h"
#include "X/Common/OnlineService/OnlineService.h"
#include "full_challenge.hpp"
#include "full_files.hpp"
#include "full_guest.hpp"
#include "full_heroes.hpp"
#include "full_layouts.hpp"
#include "full_link.hpp"
#include "full_messages.hpp"
#include "full_stubs.hpp"
#include "full_utf8.hpp"

void CmdLineParse(LPCSTR commandLine);
XVarRegistry* XVarGetDefaultRegistry();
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
// UTF-8, so data folders with non-ASCII names work.
std::string environment(const char* name) { return environment_utf8(name); }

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

int players_in_game(SGameID game) {
    return inside(game, [] {
        int count = 0;
        for (const Player* player = PlayerGetFirstInGame(); player; player = PlayerGetNextInGame(player)) ++count;
        return count;
    });
}

// Poll every guest, so that no link fills up while another one is awaited.
template <class Done>
bool wait_all(std::initializer_list<Guest*> guests, Done done, int milliseconds = 30000) {
    for (int waited = 0; waited < milliseconds; waited += 5) {
        for (Guest* guest : guests)
            if (guest->connected() && !guest->poll()) return fail("a guest could not read a message");
        if (done()) return true;
        pump_loading();
    }
    return false;
}

// Two heroes in one game: the second joins while the first plays, each sees
// the other, then one asks to leave and the other drops its connection.
bool visit_together(SGameID game) {
    Guest first, second;
    stage("pair first");
    first.connect(0);
    first.join();
    if (!wait_all({&first}, [&] { return first.setup || first.quit; }) || !first.setup)
        return fail("the first guest was not admitted");
    first.finish_setup();
    if (!wait_all({&first}, [&] { return first.setup_done && first.placed; }))
        return fail("the first guest was not placed in the world");
    first.finish_loading();
    stage("pair second");
    second.connect(1);
    second.join();
    if (!wait_all({&first, &second}, [&] { return second.setup || second.quit; }) || !second.setup)
        return fail("the second guest was not admitted");
    second.finish_setup();
    if (!wait_all({&first, &second}, [&] { return second.setup_done && second.placed; }))
        return fail("the second guest was not placed in the world");
    second.finish_loading();
    const bool met = wait_all({&first, &second}, [&] {
        return first.players.size() >= 2 && second.players.size() >= 2;
    }, 5000);
    std::printf("pair: players=%d first=%s#%d sees=%zu second=%s#%d sees=%zu\n", players_in_game(game),
                first.hero.c_str(), first.player, first.players.size(), second.hero.c_str(), second.player,
                second.players.size());
    if (players_in_game(game) != 2) return fail("the game does not hold both heroes");
    if (first.player == second.player) return fail("both heroes got the same player slot");
    if (!met) return fail("the guests did not see each other");
    stage("pair leave");
    first.leave();
    second.drop();
    if (!wait_all({&first, &second}, [&] { return players_in_game(game) == 0; }))
        return fail("a hero stayed behind");
    std::printf("pair: left saves=%u\n", guest_hero_saves());
    return true;
}

// Create a game and wait until its starting world runs.
// The game the client asked for, which the login server leaves in the data folder
// (bgs/game_request.hpp): Campaign or Adventure Mode, act, quest and difficulty.
struct GameRequest {
    long long act = ACT_1, quest = -1, step = -1, handicap = 0, monster_level = -1, resume_hero = 0;
    long long game_type = 0, challenge_number = 0, challenge_end = 0;
    std::string challenge_file;
};
std::string request_folder;

bool read_request(GameRequest& request) {
    if (request_folder.empty()) return false;
    std::ifstream in(request_folder + "/game-request.txt");
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        const auto equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string name = line.substr(0, equals);
        if (name == "challenge_file") {
            request.challenge_file = line.substr(equals + 1);
            continue;
        }
        const long long value = std::atoll(line.c_str() + equals + 1);
        if (name == "act") request.act = value;
        else if (name == "quest") request.quest = value;
        else if (name == "step") request.step = value;
        else if (name == "handicap") request.handicap = value;
        else if (name == "monster_level") request.monster_level = value;
        else if (name == "resume_hero") request.resume_hero = value;
        else if (name == "game_type") request.game_type = value;
        else if (name == "challenge_number") request.challenge_number = value;
        else if (name == "challenge_end") request.challenge_end = value;
    }
    return true;
}

// Apply the request where it names something the game knows; anything else keeps
// the default, a Campaign game that resumes the hero's save.
void apply_request(GameParams& params) {
    GameRequest request;
    if (!read_request(request)) return;
    // A Challenge Rift: the hero, account and rift all come from the challenge file.
    if (request.game_type == GT_CHALLENGE_RIFTS && !request.challenge_file.empty() && request.challenge_number > 0 &&
        load_challenge(request.challenge_file, static_cast<uint32_t>(request.challenge_number), request.challenge_end)) {
        params.eGameType = GT_CHALLENGE_RIFTS;
        // Only a Diablo III game finds its start from the act; any other type
        // starts in its template's world, as the original start path sets it.
        params.snoInitialWorld = GetSNOWorldFromGameType(GT_CHALLENGE_RIFTS);
        params.eAct = ACT_1;
        params.nHandicapLevel = 0;
        params.bResumeFromSave = FALSE;
        std::printf("game request: challenge rift %lld start_world=%d\n", request.challenge_number,
                    static_cast<int>(params.snoInitialWorld));
        return;
    }
    const bool campaign_act = request.act >= ACT_1 && request.act <= ACT_MAX_CAMPAIGN && request.act % 100 == 0;
    if (campaign_act || request.act == ACT_OPEN_WORLD) params.eAct = static_cast<Act>(request.act);
    if (request.handicap >= 0 && request.handicap <= 32) params.nHandicapLevel = static_cast<int32>(request.handicap);
    if (request.monster_level >= 1 && request.monster_level <= 200)
        params.nMonsterLevel = static_cast<int32>(request.monster_level);
    // Resuming a save puts the hero back at its last campaign quest, which would turn
    // an Adventure Mode game into a campaign one. The client names the hero to resume.
    params.bResumeFromSave = params.eAct != ACT_OPEN_WORLD && request.resume_hero != 0 ? TRUE : FALSE;
    if (params.eAct != ACT_OPEN_WORLD && request.quest != -1) {
        params.snoInitialQuest = static_cast<SNO>(request.quest);
        params.nInitialQuestStepUID = static_cast<int32>(request.step);
    }
    std::printf("game request: act=%d quest=%d step=%d handicap=%d monster_level=%d\n", params.eAct,
                params.snoInitialQuest, params.nInitialQuestStepUID, params.nHandicapLevel, params.nMonsterLevel);
}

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
    if (hero_is_seasonal()) params.dwCreationFlags |= 1 << GAMECREATEPARAM_SEASON;
    apply_request(params);
    std::printf("game mode: hardcore=%d seasonal=%d season=%u\n", hero_is_hardcore() ? 1 : 0,
                hero_is_seasonal() ? 1 : 0, OnlineService::GetSeasonNum());
    sgtAppGlobals.nGameParts = params.nGameParts;  // Otherwise the server refuses to send anything.
    {
        // The application's own server thread updates games. Hold its lock, as
        // the original start and dispose paths do.
        Blizzard::Lock::ScopedMutex lock(sgtServerIdleMutex);
        game = SGameInitializeGame(params, nullptr);
        if (game != SGAMEID_INVALID && params.eGameType == GT_CHALLENGE_RIFTS) apply_challenge(game);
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

// Keep a recent save of every hero, in case this process stops during a game.
void save_players(SGameID game) {
    inside(game, [] {
        for (Player* player = PlayerGetFirstInGame(); player; player = PlayerGetNextInGame(player)) {
            if (!ACDTryToGet(player->idPlayerACD)) continue;
            SHero::PlayerSaveData data;
            if (SHero::Save(*player, data, 1u << SHero::HSO_ENCODE_ITEM_DATA))
                Console::Online::PartyUpdateCachedRemotePlayerAccountAndHero(
                    player->nPlayerIndex, player->uHeroId, data.tAccountDefinition, data.tHeroDefinition);
        }
        return true;
    });
}

// Whether the player of a party slot is still in the game.
bool seated(SGameID game, int slot) {
    return inside(game, [slot] {
        for (const Player* player = PlayerGetFirstInGame(); player; player = PlayerGetNextInGame(player))
            if (player->nPlayerIndex == slot) return true;
        return false;
    });
}

// Up to four clients share one game. It starts with the first client, resumes
// where that hero stopped and ends when the last one has left.
bool serve(int port, const std::string& store) {
    stage("serve");
    if (store.empty()) return fail("set D3_DATA_DIR to the folder of the saves, as for the login server");
    if (!open_saves(store)) return fail("cannot open the saves");
    if (port < 1024 || port > 65535 || !listen_loopback(static_cast<unsigned short>(port)))
        return fail("cannot listen on the loopback port");
    std::printf("loopback: listening port=%d\n", port);
    std::fflush(nullptr);
    using clock = std::chrono::steady_clock;
    const auto minute = std::chrono::minutes(1);
    SGameID game{};
    bool running = false;
    auto next_save = clock::now();
    std::map<int, clock::time_point> leaving;  // Slots whose client left, until their hero is out.
    for (;;) {
        pump_loading();
        Arrival arrival;
        while (accept_loopback(arrival)) {
            std::printf("loopback: client connected hero=%llu\n", arrival.hero);
            std::string why;
            const int slot = join_party(store, arrival.hero, why);
            if (slot < 0) {
                std::printf("loopback: refused hero=%llu: %s\n", arrival.hero, why.c_str());
                std::fflush(nullptr);
                refuse_loopback(arrival.client);
                continue;
            }
            if (!running) {
                if (!start_game(game, static_cast<uint32>(_time64(nullptr)), 1)) return false;
                stage("serve");
                running = true;
                next_save = clock::now() + minute;
            }
            queue_link(admit_loopback(arrival.client, slot));
            std::printf("loopback: joined hero=%llu slot=%d players=%d\n", arrival.hero, slot, party_count());
            std::fflush(nullptr);
        }
        for (const int slot : pump_loopback()) {
            std::printf("loopback: client left slot=%d\n", slot);
            std::fflush(nullptr);
            leaving[slot] = clock::now();
        }
        // The server saves a hero after it notices the lost connection.
        for (auto it = leaving.begin(); it != leaving.end();) {
            if (running && seated(game, it->first)) {
                if (clock::now() - it->second > minute) return fail("the hero stayed behind");
                ++it;
                continue;
            }
            leave_party(it->first);
            it = leaving.erase(it);
        }
        if (!running) continue;
        if (!loopback_clients() && leaving.empty()) {
            end_game();
            running = false;
            for (int slot = 0; slot < 4; ++slot) leave_party(slot);
            std::puts("loopback: game ended, everyone left");
            std::fflush(nullptr);
            continue;
        }
        if (clock::now() >= next_save) {
            save_players(game);
            next_save += minute;
        }
    }
}

// Print each setting as the game now holds it. False when a name is unknown.
bool report_settings(const std::string& settings) {
    XVarRegistry* registry = XVarGetDefaultRegistry();
    bool known = true;
    size_t at = 0;
    while (at < settings.size()) {
        size_t end = settings.find(' ', at);
        if (end == std::string::npos) end = settings.size();
        const std::string pair = settings.substr(at, end - at);
        at = end + 1;
        const size_t equal = pair.find('=');
        if (pair.empty() || equal == std::string::npos) continue;
        const std::string name = pair.substr(0, equal);
        XVarBase* var = registry ? registry->FindVar(name.c_str()) : nullptr;
        if (!var) {
            std::printf("settings: unknown %s\n", name.c_str());
            known = false;
            continue;
        }
        std::printf("settings: %s=%s\n", name.c_str(), var->ToString().c_str());
    }
    std::fflush(stdout);
    return known;
}

bool boot(uint32 ticks) {
    stage("clock");
    InitializeTimeNX64();
    stage("files");
    InitializeFilesNX64("data", true);
    // D3_SETTINGS holds the game's own settings as "Name=value" pairs separated
    // by spaces, such as "OnlineService.Season.Num=30 Perk.CommunityEventEnabled=1".
    // The original read the same form from its command line. d3sanctuary builds
    // it from an allow list (src/play/settings.hpp).
    const std::string settings = environment("D3_SETTINGS");
    CmdLineParse(settings.c_str());
    if (!report_settings(settings)) return fail("an unknown setting in D3_SETTINGS");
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
    const std::string achievements = environment("D3_WRITE_ACHIEVEMENTS");
    if (!achievements.empty() && !write_achievements(achievements.c_str()))
        std::puts("achievements: could not write the definitions");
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
    request_folder = environment("D3_DATA_DIR");
    if (port) return serve(port, request_folder);
    SGameID game;
    if (!start_game(game, 1, ticks)) return false;
    // Alternate between a requested logout and a lost connection.
    const int visits = std::max(2, std::atoi(environment("D3_GUEST_VISITS").c_str()));
    for (int i = 0; i < visits; ++i)
        if (!visit(game, i % 2 == 0)) return false;
    if (!visit_together(game)) return false;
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
