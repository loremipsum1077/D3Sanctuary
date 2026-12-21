// See full_challenge.hpp.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include "full_challenge.hpp"
#include "full_utf8.hpp"
#include "X/Client/Console/Online.h"
#include "X/Common/Attributes/FastAttribConstants.h"
#include "X/Common/GameCommonData.h"
#include "X/Common/Protobuf/ChallengeRifts.pb.h"
#include "X/Common/Protobuf/Leaderboard.pb.h"
#include "X/Server/SWorld.h"

namespace {
std::mutex challenge_mutex;
bool loaded = false;
D3::ChallengeRifts::ChallengeData config;
D3::Leaderboard::WeeklyChallengeData data;
}  // namespace

bool load_challenge(const std::string& path, uint32_t number, int64_t end_time) {
    std::FILE* file = open_utf8(path.c_str(), "rb");
    if (!file) {
        std::printf("challenge: cannot open the challenge file\n");
        return false;
    }
    std::string bytes;
    char buffer[4096];
    size_t n = 0;
    while ((n = std::fread(buffer, 1, sizeof buffer, file)) > 0 && bytes.size() < (1u << 20)) bytes.append(buffer, n);
    std::fclose(file);
    D3::Leaderboard::WeeklyChallengeData parsed;
    if (bytes.empty() || !parsed.ParsePartialFromArray(bytes.data(), static_cast<int>(bytes.size())) ||
        !parsed.has_rift_snapshot() || !parsed.has_hero_snapshot() || !parsed.has_account_snapshot()) {
        std::printf("challenge: the file is not challenge rift data\n");
        return false;
    }
    std::lock_guard lock(challenge_mutex);
    data = parsed;
    config.Clear();
    config.set_challenge_number(number);
    config.set_challenge_start_unix_time(0);
    config.set_challenge_last_broadcast_unix_time(0);
    config.set_challenge_end_unix_time_console(end_time);
    loaded = true;
    std::printf("challenge: number=%u tier=%u floors=%d\n", number, data.rift_snapshot().rift_tier(),
                data.rift_snapshot().floors_size());
    return true;
}

bool challenge_loaded() {
    std::lock_guard lock(challenge_mutex);
    return loaded;
}

void apply_challenge(int32_t game) {
    std::lock_guard lock(challenge_mutex);
    if (!loaded) return;
    SWorldLoadRiftShapshot(static_cast<SGameID>(game), config.challenge_number(), data.rift_snapshot(),
                           static_cast<int32>(config.challenge_end_unix_time_console()), false, 1.0f);
}

namespace Console::Online {
// The original party's defaults (the class lives with the console client).
GameParams::GameParams()
    : m_snoDevWorld(-1), m_dwDevCreationFlags(0), m_eGameType(1), m_bIsHardcore(FALSE), m_bIsSeasonal(FALSE),
      unk_14(FALSE), m_bResumeFromSave(FALSE), m_uSeason(0), m_nLevel(0), m_eAct(0), m_snoQuest(-1),
      m_nQuestStep(-1), m_nHandicap(0), m_nTag(0), m_uEntranceGUIDOverride(static_cast<uint32>(-1)),
      m_ePreferredAdventureAct(0) {}

// The game reads the challenge's hero, account and rift from here.
BOOL PartyGetGameParams(GameParams& params) {
    std::lock_guard lock(challenge_mutex);
    params = GameParams();
    if (!loaded) return FALSE;
    params.m_eGameType = GT_CHALLENGE_RIFTS;
    params.m_nLevel = HERO_LEVEL_MAX;
    params.m_tWeeklyChallengeConfig = config;
    params.m_tWeeklyChallengeData = data;
    return TRUE;
}
}  // namespace Console::Online
