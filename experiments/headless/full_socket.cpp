// Loopback TCP in front of the in-memory links. The recovered code never sees a
// socket. The listener binds to 127.0.0.1, so no other machine can reach it.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <cstdio>
#include <vector>
#include "full_link.hpp"

namespace {
struct Client { SOCKET socket; std::shared_ptr<GuestLink> link; };
SOCKET listener = INVALID_SOCKET;
std::vector<Client> clients;

bool would_block() { return WSAGetLastError() == WSAEWOULDBLOCK; }

// Return false when either side has closed.
bool pump(Client& client) {
    std::lock_guard lock(client.link->mutex);
    GuestLink& link = *client.link;
    while (!link.to_guest.empty()) {
        const int sent = send(client.socket, link.to_guest.data(), static_cast<int>(link.to_guest.size()), 0);
        if (sent <= 0) {
            if (would_block()) break;
            return false;
        }
        link.to_guest.erase(0, sent);
    }
    if (!link.open) return false;
    char bytes[4096];
    while (link.to_server.size() + sizeof bytes <= GuestLink::LIMIT) {
        const int size = recv(client.socket, bytes, sizeof bytes, 0);
        if (size > 0) link.to_server.append(bytes, size);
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

void pump_loopback() {
    for (SOCKET accepted; (accepted = accept(listener, nullptr, nullptr)) != INVALID_SOCKET;) {
        u_long nonblocking = 1;
        ioctlsocket(accepted, FIONBIO, &nonblocking);
        clients.push_back({accepted, std::make_shared<GuestLink>()});
        queue_link(clients.back().link);
        std::puts("loopback: client connected");
        std::fflush(stdout);
    }
    for (size_t i = 0; i < clients.size();) {
        if (pump(clients[i])) { ++i; continue; }
        {
            std::lock_guard lock(clients[i].link->mutex);
            clients[i].link->open = false;  // The listener notices and saves the hero.
        }
        closesocket(clients[i].socket);
        clients.erase(clients.begin() + i);
        std::puts("loopback: client left");
        std::fflush(stdout);
    }
}
