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
// A native TLS front is a follow-up; this build needs no external libraries.
//
// No game data and no third-party source.
#include "connection.hpp"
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
using Socket = SOCKET;
static constexpr Socket kInvalid = INVALID_SOCKET;
static void close_socket(Socket s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using Socket = int;
static constexpr Socket kInvalid = -1;
static void close_socket(Socket s) { close(s); }
#endif

namespace {

bool send_all(Socket s, const uint8_t *data, size_t n) {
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

struct Ports {
    unsigned short web = 40100, game = 6665;
};

void serve(Socket client, bgs::HeroStore& heroes, Ports ports) {
    bgs::Session session(&heroes);
    session.web_port = ports.web;
    session.game_port = ports.game;
    session.log = [](const std::string &m) { std::printf("[bgs] %s\n", m.c_str()); };
    // Opt-in body logging for a controlled local capture (set BGS_DUMP=1). Off
    // otherwise, since bodies can contain what a player typed.
    session.dump_bodies = std::getenv("BGS_DUMP") != nullptr;
    uint8_t buf[8192];
    while (!session.closed()) {
        int n = recv(client, reinterpret_cast<char *>(buf), sizeof(buf), 0);
        if (n <= 0) break;
        auto out = session.feed(buf, static_cast<size_t>(n));
        if (!out.empty() && !send_all(client, out.data(), out.size())) break;
    }
    std::printf("[bgs] connection closed\n");
}

} // namespace

int main(int argc, char **argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // bgs_server [port] [--web-port N] [--game-port N]
    unsigned short port = 1119;
    Ports ports;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        unsigned short* target = arg == "--web-port" ? &ports.web : arg == "--game-port" ? &ports.game : nullptr;
        const char* value = target ? (i + 1 < argc ? argv[++i] : "") : argv[i];
        const int number = std::atoi(value);
        if (number < 1 || number > 65535 || (!target && i != 1)) {
            std::fprintf(stderr, "usage: bgs_server [port] [--web-port N] [--game-port N]\n");
            return 2;
        }
        *(target ? target : &port) = static_cast<unsigned short>(number);
    }
    // Heroes are saved in D3_DATA_DIR (auth.db and characters.db). Without it
    // they live in memory and are gone when the server stops.
    const char* data_dir = std::getenv("D3_DATA_DIR");
    std::filesystem::path saves_dir;
    if (data_dir && *data_dir) {
        saves_dir = std::filesystem::u8path(data_dir);
        if (!saves_dir.is_absolute()) {
            std::fprintf(stderr, "D3_DATA_DIR must be an absolute path\n");
            return 1;
        }
    }
    std::unique_ptr<sanctuary::storage::InUse> in_use;
    std::unique_ptr<bgs::HeroStore> store;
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
    } catch (const std::exception& error) {
        std::fprintf(stderr, "cannot open the saves: %s\n", error.what());
        return 1;
    }
    bgs::HeroStore& heroes = *store;

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::fprintf(stderr, "WSAStartup failed\n");
        return 1;
    }
#endif

    Socket listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener == kInvalid) {
        std::fprintf(stderr, "socket() failed\n");
        return 1;
    }
    int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes), sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // local only
    addr.sin_port = htons(port);
    if (bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
        listen(listener, 8) != 0) {
        std::fprintf(stderr, "could not listen on 127.0.0.1:%u\n", port);
        close_socket(listener);
        return 1;
    }
    std::printf("bgs transport listening on 127.0.0.1:%u (plaintext; put TLS in front)\n", port);

    for (;;) {
        Socket client = accept(listener, nullptr, nullptr);
        if (client == kInvalid) continue;
        std::printf("[bgs] client connected\n");
        std::thread([client, &heroes, ports] {
            serve(client, heroes, ports);
            close_socket(client);
        }).detach();
    }
}
