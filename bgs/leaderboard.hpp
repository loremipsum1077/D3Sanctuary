#pragma once
// Leaderboards kept on this computer. The PC client asks for a board with
// GameUtilities custom messages (200 LeaderboardList, 201 LeaderboardFetchScores,
// 202 LeaderboardGetHeroSnapshot); the scores come from the client's own posts.
#include "proto.hpp"
#include "../src/storage/storage.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace bgs::leaderboard {

constexpr int64_t kList = 200, kFetchScores = 201, kHeroSnapshot = 202;
constexpr uint32_t kMaxRows = 1000;

struct ListRequest {
    int64_t leaderboard = 0, scope = 0, partition = 0;
    uint32_t offset = 0, limit = 0;
    uint64_t version = 0;
};

// LeaderboardList: leaderboard_id 1, scope_id 2, offset 3, limit 4, version 6, partition_id 7.
inline ListRequest parse_list(const std::vector<uint8_t>& payload) {
    ListRequest request;
    ProtoReader in(payload.data(), payload.size());
    while (!in.done()) {
        WireType type;
        const auto field = in.tag(type);
        if (type != WireType::Varint) { in.skip(type); continue; }
        const auto value = in.varint();
        if (field == 1) request.leaderboard = static_cast<int64_t>(value);
        else if (field == 2) request.scope = static_cast<int64_t>(value);
        else if (field == 3) request.offset = static_cast<uint32_t>(value);
        else if (field == 4) request.limit = static_cast<uint32_t>(value);
        else if (field == 6) request.version = value;
        else if (field == 7) request.partition = static_cast<int64_t>(value);
    }
    return request;
}

// LeaderboardListResponse: offset 1, limit 2, entry 3 (Slot: game_account_id 1,
// score 2 fixed64, timestamp 3 fixed64, metadata 4), total_leaderboard_entries 4,
// own_rank 5 (1-based, when the asking account is on the board), version 6.
inline std::vector<uint8_t> list(sanctuary::storage::Saves& saves, const std::vector<uint8_t>& payload,
                                 int64_t account) {
    const auto request = parse_list(payload);
    const uint32_t limit = request.limit > kMaxRows ? kMaxRows : request.limit;
    int64_t total = 0;
    const auto rows = saves.board(request.leaderboard, request.scope, request.partition, request.offset, limit, total);
    ProtoWriter out;
    out.varint_field(1, request.offset);
    out.varint_field(2, limit);
    uint32_t rank = 0, own_rank = 0;
    for (const auto& row : rows) {
        ++rank;
        if (row.account == account) own_rank = request.offset + rank;
        ProtoWriter slot;
        slot.varint_field(1, static_cast<uint64_t>(row.account));
        slot.fixed64_field(2, row.score);
        slot.fixed64_field(3, row.timestamp);
        if (!row.metadata.empty())
            slot.bytes_field(4, std::vector<uint8_t>(row.metadata.begin(), row.metadata.end()));
        out.message_field(3, slot.take());
    }
    out.varint_field(4, static_cast<uint64_t>(total));
    if (own_rank) out.varint_field(5, own_rank);
    out.varint_field(6, request.version);
    return out.take();
}

// LeaderboardFetchScores: partition_type 1, partition_id 2, game_account_ids 3
// (repeated), leaderboard_id 4, scope_id 5. The response lists each account's
// Score: leaderboard_id 1, scope_id 2, score 3 fixed64, timestamp 4 fixed64,
// metadata 5, game_account_id 6.
inline std::vector<uint8_t> fetch_scores(sanctuary::storage::Saves& saves, const std::vector<uint8_t>& payload) {
    int64_t partition = 0, leaderboard = 0, scope = 0;
    std::vector<int64_t> accounts;
    ProtoReader in(payload.data(), payload.size());
    while (!in.done()) {
        WireType type;
        const auto field = in.tag(type);
        if (field == 3 && type == WireType::Bytes) {  // Packed.
            const auto packed = in.bytes();
            ProtoReader list(packed.data(), packed.size());
            while (!list.done()) accounts.push_back(static_cast<int64_t>(list.varint()));
            continue;
        }
        if (type != WireType::Varint) { in.skip(type); continue; }
        const auto value = in.varint();
        if (field == 2) partition = static_cast<int64_t>(value);
        else if (field == 3) accounts.push_back(static_cast<int64_t>(value));
        else if (field == 4) leaderboard = static_cast<int64_t>(value);
        else if (field == 5) scope = static_cast<int64_t>(value);
    }
    ProtoWriter out;
    for (const auto account : accounts) {
        const auto found = saves.score_of(account, leaderboard, scope, partition);
        if (!found) continue;
        ProtoWriter score;
        score.varint_field(1, static_cast<uint64_t>(leaderboard));
        score.varint_field(2, static_cast<uint64_t>(scope));
        score.fixed64_field(3, found->score);
        score.fixed64_field(4, found->timestamp);
        if (!found->metadata.empty())
            score.bytes_field(5, std::vector<uint8_t>(found->metadata.begin(), found->metadata.end()));
        score.varint_field(6, static_cast<uint64_t>(account));
        out.message_field(1, score.take());
    }
    return out.take();
}

} // namespace bgs::leaderboard
