#pragma once
// The game the client asks for when it starts one: Campaign or Adventure Mode,
// the act and quest, the difficulty. The login server reads it from
// QueueMatchmaking and leaves it in the data folder for the game server, which
// creates the game from it (docs/PLAY.md).
#include "proto.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace bgs {

struct GameRequest {
    int64_t game_type = 0;
    uint64_t creation_flags = 0;
    int64_t act = 0;            // 0, 100, ... 400 for Acts I-V, 3000 for Adventure Mode.
    int64_t sno_quest = -1;
    int64_t quest_step = -1;
    int64_t handicap = 0;       // The difficulty: Normal 0, Hard 1, ... Torment XVI.
    int64_t monster_level = -1;
    uint64_t resume_hero = 0;   // The hero whose save the game resumes, or 0.
    std::string game_tag;
    std::string extra;          // More "name=value" lines, such as the challenge to play.
};

inline int64_t zigzag(uint64_t v) { return static_cast<int64_t>(v >> 1) ^ -static_cast<int64_t>(v & 1); }

// The PC client's D3.OnlineService.GameCreateParams:
//   game_type 1 (sint32), creation_flags 2, campaign_or_adventure_mode 3
// and CampaignOrAdventureModeCreateParams:
//   act 1 (sint32), sno_quest 2 (sfixed32), quest_step_id 3, resume_from_save_hero_id 4
//   (EntityId: id_high 1, id_low 2), handicap_level 7, game_tag 8, monster_level 9.
inline std::optional<GameRequest> parse_game_request(const std::vector<uint8_t>& bytes) {
    if (bytes.empty()) return std::nullopt;
    try {
        GameRequest request;
        ProtoReader in(bytes.data(), bytes.size());
        while (!in.done()) {
            WireType type;
            const auto field = in.tag(type);
            if (field == 1 && type == WireType::Varint) request.game_type = zigzag(in.varint());
            else if (field == 2 && type == WireType::Varint) request.creation_flags = in.varint();
            else if (field == 3 && type == WireType::Bytes) {
                const auto coop = in.bytes();
                ProtoReader c(coop.data(), coop.size());
                while (!c.done()) {
                    WireType t;
                    const auto f = c.tag(t);
                    if (f == 1 && t == WireType::Varint) request.act = zigzag(c.varint());
                    else if (f == 2 && t == WireType::Fixed32) request.sno_quest = static_cast<int32_t>(c.fixed32());
                    else if (f == 3 && t == WireType::Varint) request.quest_step = static_cast<int32_t>(c.varint());
                    else if (f == 4 && t == WireType::Bytes) {
                        const auto id = c.bytes();
                        ProtoReader e(id.data(), id.size());
                        while (!e.done()) {
                            WireType w;
                            if (e.tag(w) == 2 && w == WireType::Varint) request.resume_hero = e.varint();
                            else e.skip(w);
                        }
                    } else if (f == 7 && t == WireType::Varint) request.handicap = static_cast<int32_t>(c.varint());
                    else if (f == 8 && t == WireType::Bytes) request.game_tag = c.str();
                    else if (f == 9 && t == WireType::Varint) request.monster_level = static_cast<int32_t>(c.varint());
                    else c.skip(t);
                }
            } else in.skip(type);
        }
        return request;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// "name=value" lines, which the game server reads (game/full_main.cpp).
inline std::string game_request_text(const GameRequest& r) {
    std::ostringstream out;
    out << "act=" << r.act << "\nquest=" << r.sno_quest << "\nstep=" << r.quest_step << "\nhandicap=" << r.handicap
        << "\nmonster_level=" << r.monster_level << "\nresume_hero=" << r.resume_hero << "\nflags=" << r.creation_flags
        << "\ngame_type=" << r.game_type << "\n" << r.extra;
    return out.str();
}

inline std::filesystem::path game_request_path(const std::filesystem::path& data_dir) {
    return data_dir / "game-request.txt";
}

// Replace the request in one step, so the game server never reads half of one.
inline bool save_game_request(const std::filesystem::path& data_dir, const GameRequest& request) {
    if (data_dir.empty()) return false;
    std::error_code error;
    const auto path = game_request_path(data_dir);
    const auto temporary = path.string() + ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << game_request_text(request);
        if (!out) return false;
    }
    std::filesystem::rename(temporary, path, error);
    return !error;
}

} // namespace bgs
