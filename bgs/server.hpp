#pragma once
// Battle.net "bgs" transport listener for the PC Diablo III client.
//
// Accepts a connection, runs the WebSocket upgrade, then speaks the bgs RPC and
// answers ConnectionService.Connect (logging every other call so the login
// sequence can be mapped). The per-connection logic is in connection.hpp and is
// unit-tested separately; this file is only the socket plumbing and a loop.
//
// TLS: the retail client connects with wss:// (TLS) on port 1119. This listener
// speaks plaintext WebSocket, so for a real-client test put a TLS terminator in
// front of it on 1119 that forwards cleartext here (the project's Python test
// listener already terminates TLS and can forward, or use a local stunnel with a
// self-signed cert generated into ignored scratch - never commit the cert/key).
// On Windows, `d3sanctuary tls` is the native TLS front. The login server also
// serves the local web page on --web-port (web.hpp).
//
// No game data and no third-party source.
#include "connection.hpp"
#include "environment.hpp"
#include "web.hpp"
#include "../src/play/private_address.hpp"
#include "../src/storage/accounts.hpp"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace bgs::server {

#ifdef _WIN32
using Socket = SOCKET;
inline constexpr Socket kInvalid = INVALID_SOCKET;
inline void close_socket(Socket s) { closesocket(s); }
#else
using Socket = int;
inline constexpr Socket kInvalid = -1;
inline void close_socket(Socket s) { close(s); }
#endif

inline bool send_all(Socket s, const uint8_t *data, size_t n) {
    while (n) {
#ifdef MSG_NOSIGNAL
        int c = send(s, reinterpret_cast<const char *>(data), static_cast<int>(n), MSG_NOSIGNAL);
#else
        int c = send(s, reinterpret_cast<const char *>(data), static_cast<int>(n), 0);
#endif
        if (c <= 0) return false;
        data += c;
        n -= static_cast<size_t>(c);
    }
    return true;
}

// How logins are checked: the accounts, the tickets the form hands out, and
// whether every login needs an account and its password (friends may join).
struct Auth {
    sanctuary::storage::Accounts* accounts = nullptr;
    bgs::web::Tickets tickets;
    bgs::web::Achievements achievements;
    bool required = false;
};

// One HTTP request on the web port: read the head and any body, answer, close.
inline void serve_web(Socket client, Auth& auth) {
    std::string request;
    char chunk[4096];
    size_t head = std::string::npos;
    while ((head = request.find("\r\n\r\n")) == std::string::npos) {
        if (request.size() > 16384) return;
        const int n = recv(client, chunk, sizeof chunk, 0);
        if (n <= 0) return;
        request.append(chunk, static_cast<size_t>(n));
    }
    const auto line_end = request.find("\r\n");
    const auto first = request.substr(0, line_end);
    const auto space = first.find(' '), second = first.find(' ', space + 1);
    if (space == std::string::npos || second == std::string::npos) return;
    const auto method = first.substr(0, space), path = first.substr(space + 1, second - space - 1);
    // Read the whole body: a login post carries the account typed on the page.
    size_t length = 0;
    for (size_t at = line_end + 2; at < head;) {
        const auto end = request.find("\r\n", at);
        auto header = request.substr(at, end - at);
        for (auto& c : header) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (header.rfind("content-length:", 0) == 0) length = std::strtoul(header.c_str() + 15, nullptr, 10);
        at = end + 2;
    }
    std::string reply;
    if (length > 65536) {
        reply = bgs::web::response(413, "", "text/plain");
    } else {
        size_t have = request.size() - head - 4;
        while (have < length) {
            const int n = recv(client, chunk, sizeof chunk, 0);
            if (n <= 0) return;
            request.append(chunk, static_cast<size_t>(n));
            have += static_cast<size_t>(n);
        }
        const auto body = request.substr(head + 4, length);
        bgs::web::Login login;
        if (auth.accounts)
            login = [&auth](const bgs::web::Typed& typed) {
                try {
                    return auth.accounts->login(typed.name, typed.secret, auth.required);
                } catch (const std::exception&) {
                    return std::optional<int64_t>();
                }
            };
        reply = bgs::web::answer(method, path, body, login, &auth.tickets, &auth.achievements);
    }
    send_all(client, reinterpret_cast<const uint8_t*>(reply.data()), reply.size());
}

// Listen on this computer only, or on one private address of it (host order).
inline Socket listen_on(uint16_t port, uint32_t address = INADDR_LOOPBACK) {
    Socket listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener == kInvalid) return kInvalid;
    int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes), sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(address);
    addr.sin_port = htons(port);
    if (bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || listen(listener, 8) != 0) {
        close_socket(listener);
        return kInvalid;
    }
    return listener;
}

struct Ports {
    unsigned short web = 40100, game = 6665;
    uint32_t host = INADDR_LOOPBACK;  // Where friends reach the web page and the gateway.
};

inline void serve(Socket client, bgs::HeroStore& heroes, bgs::Social& social, Ports ports, Auth& auth) {
    bgs::Session session(&heroes, &social);
    if (auth.accounts) {
        session.redeem = [&auth](const std::string& ticket) { return auth.tickets.redeem(ticket); };
        session.account_name = [&auth](int64_t id) {
            try {
                if (const auto account = auth.accounts->get(id)) return account->name;
            } catch (const std::exception&) {}
            return std::string();
        };
    }
    session.web_port = ports.web;
    session.achievements = &auth.achievements;
    session.game_port = ports.game;
    session.host = sanctuary::address::format_ipv4(ports.host);
    session.log = [](const std::string &m) { std::printf("[bgs] %s\n", m.c_str()); };
    // Opt-in body logging for a controlled local capture (set BGS_DUMP=1). Off
    // otherwise, since bodies can contain what a player typed.
    session.dump_bodies = std::getenv("BGS_DUMP") != nullptr;
    // Other players' calls for this client (friend requests, chat, invitations)
    // arrive in its outbox while this thread waits for the client; a second
    // thread sends them. Each lock is held alone: the session's while it makes
    // frames, the socket's while it sends.
    std::mutex session_lock, send_lock;
    auto send = [&](const std::vector<uint8_t>& bytes) {
        std::lock_guard<std::mutex> lock(send_lock);
        return bytes.empty() || send_all(client, bytes.data(), bytes.size());
    };
    const auto outbox = session.outbox();
    std::thread writer([&] {
        while (outbox->wait()) {
            std::vector<uint8_t> out;
            {
                std::lock_guard<std::mutex> lock(session_lock);
                out = session.drain();
            }
            if (!send(out)) break;
        }
    });
    uint8_t buf[8192];
    while (!session.closed()) {
        int n = recv(client, reinterpret_cast<char *>(buf), sizeof(buf), 0);
        if (n <= 0) break;
        std::vector<uint8_t> out;
        {
            std::lock_guard<std::mutex> lock(session_lock);
            out = session.feed(buf, static_cast<size_t>(n));
        }
        if (!send(out)) break;
    }
    {
        std::lock_guard<std::mutex> lock(session_lock);
        session.close_social();
    }
    outbox->stop();
    writer.join();
    std::printf("[bgs] connection closed\n");
}

// bgs_server [port] [--web-port N] [--game-port N] [--host A] [--require-accounts], with
// D3_DATA_DIR for the saves. The same entry runs as `d3sanctuary login`.
// --require-accounts makes every login name an account and give its password.
inline int main_entry(int argc, char **argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // bgs_server [port] [--web-port N] [--game-port N]
    unsigned short port = 1119;
    Ports ports;
    auto auth = std::make_unique<Auth>();
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--require-accounts") {
            auth->required = true;
            continue;
        }
        // --host A: friends on a private network reach this computer at A. The
        // web page listens there; the transport stays behind the TLS front.
        if (arg == "--host") {
            uint32_t host = 0;
            if (i + 1 >= argc || !sanctuary::address::private_host(argv[++i], host)) {
                std::fprintf(stderr, "--host needs a private IPv4 address of this computer\n");
                return 2;
            }
            ports.host = host;
            continue;
        }
        unsigned short* target = arg == "--web-port" ? &ports.web : arg == "--game-port" ? &ports.game : nullptr;
        const char* value = target ? (i + 1 < argc ? argv[++i] : "") : argv[i];
        const int number = std::atoi(value);
        if (number < 1 || number > 65535 || (!target && i != 1)) {
            std::fprintf(stderr, "usage: bgs_server [port] [--web-port N] [--game-port N] [--host A] [--require-accounts]\n");
            return 2;
        }
        *(target ? target : &port) = static_cast<unsigned short>(number);
    }
    // Heroes are saved in D3_DATA_DIR (auth.db and characters.db). Without it
    // they live in memory and are gone when the server stops.
    const std::filesystem::path saves_dir = sanctuary::environment_path("D3_DATA_DIR");
    if (!saves_dir.empty()) {
        if (!saves_dir.is_absolute()) {
            std::fprintf(stderr, "D3_DATA_DIR must be an absolute path\n");
            return 1;
        }
    }
    std::unique_ptr<sanctuary::storage::InUse> in_use;
    std::unique_ptr<bgs::HeroStore> store;
    std::unique_ptr<sanctuary::storage::Accounts> accounts;
    try {
        if (!saves_dir.empty()) {
            std::filesystem::create_directories(saves_dir);
            in_use = std::make_unique<sanctuary::storage::InUse>(saves_dir, "login");
            if (!in_use->owned()) {
                std::fprintf(stderr, "another login server or a restore is using the saves\n");
                return 1;
            }
        }
        store = std::make_unique<bgs::HeroStore>(saves_dir);
        accounts = std::make_unique<sanctuary::storage::Accounts>(saves_dir);
        auth->accounts = accounts.get();
        if (!saves_dir.empty())
            auth->achievements = bgs::web::Achievements::load(saves_dir / "generated" / "achievements.bin");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "cannot open the saves: %s\n", error.what());
        return 1;
    }
    bgs::HeroStore& heroes = *store;
    std::unique_ptr<bgs::Social> social_store;
    try {
        social_store = std::make_unique<bgs::Social>(saves_dir);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "cannot open the saves: %s\n", error.what());
        return 1;
    }
    bgs::Social& social = *social_store;

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::fprintf(stderr, "WSAStartup failed\n");
        return 1;
    }
#endif

    // The web page first: the client opens it as soon as it logs on.
    const std::string host = sanctuary::address::format_ipv4(ports.host);
    const Socket web = listen_on(ports.web, ports.host);
    if (web == kInvalid) {
        std::fprintf(stderr, "could not listen on %s:%u\n", host.c_str(), ports.web);
        return 1;
    }
    Auth& shared = *auth;
    std::thread([web, &shared] {
        for (;;) {
            const Socket client = accept(web, nullptr, nullptr);
            if (client == kInvalid) continue;
            std::thread([client, &shared] {
                serve_web(client, shared);
                close_socket(client);
            }).detach();
        }
    }).detach();
    std::printf("web page on http://%s:%u\n", host.c_str(), ports.web);

    const Socket listener = listen_on(port);
    if (listener == kInvalid) {
        std::fprintf(stderr, "could not listen on 127.0.0.1:%u\n", port);
        return 1;
    }
    std::printf("bgs transport listening on 127.0.0.1:%u (plaintext; put TLS in front)\n", port);
    std::fflush(stdout);

    for (;;) {
        Socket client = accept(listener, nullptr, nullptr);
        if (client == kInvalid) continue;
        std::printf("[bgs] client connected\n");
        std::thread([client, &heroes, &social, ports, &shared] {
            serve(client, heroes, social, ports, shared);
            close_socket(client);
        }).detach();
    }
}

}  // namespace bgs::server
