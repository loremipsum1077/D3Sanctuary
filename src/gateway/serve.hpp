#pragma once
// `d3sanctuary gateway`: listen for the PC client and connect each one to the
// game server, translating every message in both directions.
#include "../play/process.hpp"
#include "gateway.hpp"
#include "scores.hpp"
#include "../storage/storage.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#ifndef _WIN32
#include <netinet/tcp.h>
#endif

namespace sanctuary::gateway {

namespace fs = std::filesystem;
namespace storage = sanctuary::storage;
using play::Socket;

struct Options {
    fs::path console, pc, attributes, actors, saves;  // saves: the data folder, to know whose hero is whose.
    uint16_t port = 6665, server = 6666;
    uint32_t host = INADDR_LOOPBACK;  // Where clients reach it: this computer, or a private address of it.
};

// These attributes hold player numbers, and the PC allows more players.
inline const std::map<std::string, std::pair<int64_t, int64_t>> kPcRanges = {
    {"Pet_Owner", {-1, 8}}, {"Pet_Creator", {-1, 8}}, {"Heavens_Fury_Attacker", {-1, 7}}};

inline std::string read_all(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path.filename().string());
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

class Console {
public:
    void line(const std::string& text) {
        std::lock_guard<std::mutex> hold(mutex_);
        std::cout << text << std::endl;
    }

private:
    std::mutex mutex_;
};

inline bool send_all(Socket s, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        const auto n = ::send(s, data.data() + sent, static_cast<int>(std::min<size_t>(data.size() - sent, 1 << 20)), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

inline void shut(Socket s) {
#ifdef _WIN32
    shutdown(s, SD_BOTH);
#else
    shutdown(s, SHUT_RDWR);
#endif
}

inline void no_delay(Socket s) {
    int yes = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
}

// One client: two directions, one session. The session is shared, so a lock
// keeps one direction at a time.
inline void serve_client(Socket client, const Options& options, const Table& console, const Table& pc,
                         const std::optional<std::set<int64_t>>& actors, Console& out) {
    // Wait for the client's first bytes before calling the game server, so a
    // readiness check that connects and closes never reaches it.
    std::string first(65536, '\0');
    const auto got = recv(client, first.data(), static_cast<int>(first.size()), 0);
    if (got <= 0) {
        play::close_socket(client);
        return;
    }
    first.resize(static_cast<size_t>(got));
    const Socket server = socket(AF_INET, SOCK_STREAM, 0);
    const auto address = play::loopback(options.server);
    if (!play::valid(server) || connect(server, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
        out.line("closing: the game server does not answer");
        if (play::valid(server)) play::close_socket(server);
        play::close_socket(client);
        return;
    }
    no_delay(server);
    Session session(console, pc, [&](const std::string& text) { out.line(text); }, actors);
    if (!options.saves.empty())
        session.account_of = [&options](int64_t hero) -> int64_t {
            try {
                storage::Saves saves(options.saves);
                const auto found = saves.hero(hero);
                return found ? found->account : 0;
            } catch (const std::exception&) {
                return 0;
            }
        };
    session.score_posted = [&options, &out](int64_t hero, const std::string& data) {
        try {
            const auto posted = scores::parse(data);
            std::ostringstream text;
            text << "rift score: board=" << posted.leaderboard << " scope=" << posted.scope
                 << " partition=" << posted.partition << " score=" << posted.score << " hero=" << hero;
            out.line(text.str());
            if (options.saves.empty()) return;
            storage::Saves saves(options.saves);
            const auto found = saves.hero(hero);
            if (!found) {
                out.line("rift score: not kept, the hero is not in the saves");
                return;
            }
            storage::Saves::Score score;
            score.account = found->account;
            score.leaderboard = posted.leaderboard;
            score.scope = posted.scope;
            score.partition = posted.partition;
            score.score = posted.score;
            score.timestamp = posted.timestamp;
            score.metadata = posted.metadata;
            saves.post_score(score);
        } catch (const std::exception& error) {
            out.line(std::string("rift score: not kept: ") + error.what());
        }
    };
    std::mutex lock;
    std::atomic<bool> stopped{false};
    auto stop = [&] {
        if (!stopped.exchange(true)) {
            shut(client);
            shut(server);
        }
    };
    auto pump = [&](Socket from, bool up, std::string pending) {
        Frames frames;
        std::string buffer(65536, '\0');
        try {
            for (;;) {
                std::string data;
                if (!pending.empty()) {
                    data.swap(pending);
                } else {
                    const auto n = recv(from, buffer.data(), static_cast<int>(buffer.size()), 0);
                    if (n <= 0) break;
                    data = buffer.substr(0, static_cast<size_t>(n));
                }
                for (const auto& packet : frames.feed(data)) {
                    std::lock_guard<std::mutex> hold(lock);
                    if (up) {
                        const auto packets = session.from_client(packet);
                        std::string back, forward;
                        for (const auto& p : packets.back) back += p;
                        for (const auto& p : packets.out) forward += p;
                        if ((!back.empty() && !send_all(client, back)) || (!forward.empty() && !send_all(server, forward)))
                            throw FormatError("the connection closed");
                    } else {
                        std::string down;
                        for (const auto& p : session.from_server(packet)) down += p;
                        if (!down.empty() && !send_all(client, down)) throw FormatError("the connection closed");
                    }
                }
            }
        } catch (const std::exception& error) {
            out.line(std::string("closing: ") + error.what());
        }
        stop();
    };
    std::thread other(pump, server, false, std::string());
    pump(client, true, first);
    other.join();
    play::close_socket(client);
    play::close_socket(server);
    out.line("session ended: " + std::to_string(session.total()) + " messages");
}

inline int run(const Options& options) {
    play::Network network;
    Console out;
    const auto definitions = read_all(options.attributes);
    const Attributes console_attributes(definitions), pc_attributes(definitions, kPcRanges);
    if (!console_attributes.size()) throw std::runtime_error("no attributes found");
    const Table console(read_all(options.console), console_attributes), pc(read_all(options.pc), pc_attributes);
    std::optional<std::set<int64_t>> actors;
    if (!options.actors.empty()) {
        actors.emplace();
        std::istringstream lines(read_all(options.actors));
        for (int64_t number; lines >> number;) actors->insert(number);
    }
    const Socket listener = socket(AF_INET, SOCK_STREAM, 0);
    const auto address = play::loopback(options.port, options.host);
#ifndef _WIN32
    int reuse = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
#endif
    if (!play::valid(listener) || bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 ||
        listen(listener, 16) != 0)
        throw std::runtime_error("cannot listen on the gateway port");
    out.line("gateway: " + sanctuary::address::format_ipv4(options.host) + ":" + std::to_string(options.port) + " to 127.0.0.1:" + std::to_string(options.server));
    for (;;) {
        const Socket client = accept(listener, nullptr, nullptr);
        if (!play::valid(client)) continue;
        no_delay(client);
        std::thread(serve_client, client, std::cref(options), std::cref(console), std::cref(pc), std::cref(actors),
                    std::ref(out))
            .detach();
    }
}

}  // namespace sanctuary::gateway
