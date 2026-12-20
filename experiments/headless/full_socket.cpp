// Loopback TCP in front of the in-memory links. The recovered code never sees a
// socket. The listener binds to 127.0.0.1, so no other machine can reach it.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <cstdio>
#include "full_link.hpp"

namespace {
SOCKET listener = INVALID_SOCKET, client = INVALID_SOCKET;  // One client at a time.
std::shared_ptr<GuestLink> link;
std::string hello;

bool would_block() { return WSAGetLastError() == WSAEWOULDBLOCK; }

// Return false when either side has closed.
bool pump() {
    std::lock_guard lock(link->mutex);
    while (!link->to_guest.empty()) {
        const int sent = send(client, link->to_guest.data(), static_cast<int>(link->to_guest.size()), 0);
        if (sent <= 0) {
            if (would_block()) break;
            return false;
        }
        link->to_guest.erase(0, sent);
    }
    if (!link->open) return false;
    char bytes[4096];
    while (link->to_server.size() + sizeof bytes <= GuestLink::LIMIT) {
        const int size = recv(client, bytes, sizeof bytes, 0);
        if (size > 0) link->to_server.append(bytes, size);
        else return size < 0 && would_block();
    }
    return true;
}
}  // namespace

bool listen_loopback(unsigned short port) {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) return false;
    listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    u_long nonblocking = 1;
    return listener != INVALID_SOCKET && !ioctlsocket(listener, FIONBIO, &nonblocking) &&
           !bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof address) && !::listen(listener, 4);
}

bool accept_loopback(unsigned long long& hero) {
    if (client == INVALID_SOCKET) {
        client = accept(listener, nullptr, nullptr);
        if (client == INVALID_SOCKET) return false;
        u_long nonblocking = 1;
        ioctlsocket(client, FIONBIO, &nonblocking);
        hello.clear();
    }
    char bytes[8];
    const int size = recv(client, bytes, static_cast<int>(8 - hello.size()), 0);
    if (size > 0) hello.append(bytes, size);
    else if (!size || !would_block()) close_loopback();
    if (hello.size() < 8) return false;
    hero = 0;
    for (unsigned char byte : hello) hero = hero << 8 | byte;
    hello.clear();
    return true;
}

std::shared_ptr<GuestLink> link_loopback() { return link = std::make_shared<GuestLink>(); }

bool pump_loopback() {
    if (client == INVALID_SOCKET || !link) return false;
    if (pump()) return true;
    close_loopback();
    return false;
}

void close_loopback() {
    if (link) {
        std::lock_guard lock(link->mutex);
        link->open = false;  // The listener notices and saves the hero.
    }
    link.reset();
    if (client != INVALID_SOCKET) closesocket(client);
    client = INVALID_SOCKET;
}
