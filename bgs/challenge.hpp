#pragma once
// Challenge Rifts from files the player supplies. Blizzard's servers handed out
// one challenge a week: challengerift_config.dat (D3::ChallengeRifts::ChallengeData)
// and challengerift_<n>.dat (D3::Leaderboard::WeeklyChallengeData: the rift, and
// the hero and account to play it with). No challenge data ships with this
// project; players put their own copies in <data folder>/rift_data
// (docs/SETTINGS.md).
//
// Each week takes the next distinct file in turn, and its challenge number counts
// the weeks since kFirstWeek, so a new number (and its reward) comes every week.
#include "proto.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace bgs::challenge {

constexpr int64_t kFirstWeek = 1767571200;  // Monday 2026-01-05 00:00 UTC: challenge 1.
constexpr int64_t kWeek = 7 * 24 * 60 * 60;
constexpr size_t kMaxFile = 1u << 20;
constexpr int64_t kFetchHeroData = 32;  // ChallengeRiftFetchHeroData, a GameUtilities custom message.

struct Challenge {
    uint32_t number = 0;
    std::filesystem::path file;
    std::vector<uint8_t> data;  // WeeklyChallengeData, as the file holds it.
    int64_t end_time = 0;       // Unix seconds, the end of this week.
};

inline std::filesystem::path folder(const std::filesystem::path& data_dir) { return data_dir / "rift_data"; }

inline bool read_file(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error || size == 0 || size > kMaxFile) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return static_cast<bool>(in) || in.eof();
}

// The bytes of the first length-delimited field `wanted`, or empty.
inline std::vector<uint8_t> field(const std::vector<uint8_t>& bytes, uint32_t wanted) {
    try {
        ProtoReader in(bytes.data(), bytes.size());
        while (!in.done()) {
            WireType type;
            if (in.tag(type) == wanted && type == WireType::Bytes) return in.bytes();
            in.skip(type);
        }
    } catch (const std::exception&) {}
    return {};
}

inline uint64_t varint(const std::vector<uint8_t>& bytes, uint32_t wanted, uint64_t fallback = 0) {
    try {
        ProtoReader in(bytes.data(), bytes.size());
        while (!in.done()) {
            WireType type;
            const auto f = in.tag(type);
            if (f == wanted && type == WireType::Varint) return in.varint();
            in.skip(type);
        }
    } catch (const std::exception&) {}
    return fallback;
}

// WeeklyChallengeData: rift_snapshot 1, hero_snapshot 2, account_snapshot 3,
// bnet_account_id 4. The files keep the numbering the PC client uses.
constexpr uint32_t kRiftSnapshot = 1, kHeroSnapshot = 2, kAccountSnapshot = 3;

inline bool valid(const std::vector<uint8_t>& data) {
    return !field(data, kRiftSnapshot).empty() && !field(data, kHeroSnapshot).empty() &&
           !field(data, kAccountSnapshot).empty();
}

// challengerift_<n>.dat files in number order, identical ones once, and only
// those that hold a challenge.
inline std::vector<std::filesystem::path> files(const std::filesystem::path& data_dir) {
    std::vector<std::pair<int, std::filesystem::path>> numbered;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder(data_dir), error)) {
        const auto name = entry.path().filename().string();
        int number = 0;
        char tail[8] = {};
        if (std::sscanf(name.c_str(), "challengerift_%d.%4s", &number, tail) == 2 && std::string(tail) == "dat")
            numbered.emplace_back(number, entry.path());
    }
    std::sort(numbered.begin(), numbered.end());
    std::vector<std::filesystem::path> out;
    std::vector<std::vector<uint8_t>> seen;
    for (const auto& [number, path] : numbered) {
        std::vector<uint8_t> data;
        if (!read_file(path, data) || !valid(data) || std::find(seen.begin(), seen.end(), data) != seen.end())
            continue;
        seen.push_back(std::move(data));
        out.push_back(path);
    }
    return out;
}

// This week's challenge, when the folder holds any.
inline std::optional<Challenge> current(const std::filesystem::path& data_dir, int64_t now = std::time(nullptr)) {
    if (data_dir.empty()) return std::nullopt;
    const auto list = files(data_dir);
    if (list.empty()) return std::nullopt;
    const int64_t week = now > kFirstWeek ? (now - kFirstWeek) / kWeek : 0;
    Challenge challenge;
    challenge.number = static_cast<uint32_t>(week + 1);
    challenge.file = list[static_cast<size_t>(week) % list.size()];
    challenge.end_time = kFirstWeek + (week + 1) * kWeek;
    if (!read_file(challenge.file, challenge.data) || !valid(challenge.data)) return std::nullopt;
    return challenge;
}

// ChallengeRiftFetchHeroDataResponse: alt_level 1, hero_digest 2, hero_profile 3,
// reward_gbid 4, target_millisecond 5, battle_tag 6, challenge_end_time_unix_seconds 7.
// The hero and the time to beat come from the challenge file; RiftSnapshot keeps
// completion_milliseconds in 9 (older files: seconds in 7).
inline std::vector<uint8_t> fetch_hero_data(const Challenge& challenge) {
    const auto hero = field(challenge.data, kHeroSnapshot);
    const auto account = field(challenge.data, kAccountSnapshot);
    const auto rift = field(challenge.data, kRiftSnapshot);
    // Hero.SavedDefinition keeps its digest in 2. The account snapshots carry
    // no digest, so the alt level is 0 unless one does.
    const auto hero_digest = field(hero, 2);
    const auto account_digest = field(account, 2);
    uint64_t target = varint(rift, 9);
    if (!target) target = varint(rift, 7) * 1000;
    ProtoWriter out;
    out.varint_field(1, varint(account_digest, 9));  // alt_level, as the snapshot's account had it
    out.message_field(2, hero_digest);
    out.message_field(3, {});
    out.varint_field(5, target);
    out.varint_field(7, static_cast<uint64_t>(challenge.end_time));
    return out.take();
}

// The game the client starts for a challenge: the server reads these lines from
// the game request (game/full_main.cpp).
inline std::string request_lines(const Challenge& challenge) {
    return "challenge_number=" + std::to_string(challenge.number) + "\nchallenge_end=" +
           std::to_string(challenge.end_time) + "\nchallenge_file=" + challenge.file.u8string() + "\n";
}

}  // namespace bgs::challenge
