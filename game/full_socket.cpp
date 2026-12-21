// Loopback TCP in front of the in-memory links. The recovered code never sees a
// socket. The listener binds to 127.0.0.1, so no other machine can reach it.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <cstdio>
#include <map>
#include "full_link.hpp"

namespace {
struct Client {
    SOCKET socket = INVALID_SOCKET;
    std::string hello;                // The hero number, until all eight bytes arrived.
    bool named = false;               // Waiting for admit or refuse.
    std::shared_ptr<GuestLink> link;  // Set once admitted.
};

constexpr size_t kMaxClients = 8;  // Four players and a few still naming a hero.
SOCKET listener = INVALID_SOCKET;
std::map<int, Client> clients;
int next_client = 1;

bool would_block() { return WSAGetLastError() == WSAEWOULDBLOCK; }

void close_client(Client& client) {
    if (client.link) {
        std::lock_guard lock(client.link->mutex);
        client.link->open = false;  // The listener notices and saves the hero.
    }
    if (client.socket != INVALID_SOCKET) closesocket(client.socket);
    client.socket = INVALID_SOCKET;
}

// Return false when either side has closed.
bool pump(Client& client) {
    GuestLink& link = *client.link;
    std::lock_guard lock(link.mutex);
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

bool accept_loopback(Arrival& arrival) {
    if (clients.size() < kMaxClients) {
        const SOCKET socket = accept(listener, nullptr, nullptr);
        if (socket != INVALID_SOCKET) {
            u_long nonblocking = 1;
            ioctlsocket(socket, FIONBIO, &nonblocking);
            clients[next_client++].socket = socket;
        }
    }
    for (auto it = clients.begin(); it != clients.end();) {
        Client& client = it->second;
        if (client.link || client.named) {
            ++it;
            continue;
        }
        char bytes[8];
        const int size = recv(client.socket, bytes, static_cast<int>(8 - client.hello.size()), 0);
        if (size > 0) client.hello.append(bytes, size);
        else if (!size || !would_block()) {
            close_client(client);
            it = clients.erase(it);
            continue;
        }
        if (client.hello.size() == 8) {
            arrival.client = it->first;
            arrival.hero = 0;
            for (unsigned char byte : client.hello) arrival.hero = arrival.hero << 8 | byte;
            client.named = true;
            return true;
        }
        ++it;
    }
    return false;
}

std::shared_ptr<GuestLink> admit_loopback(int id, int slot) {
    Client& client = clients.at(id);
    client.link = std::make_shared<GuestLink>();
    client.link->slot = slot;
    return client.link;
}

void refuse_loopback(int id) {
    const auto found = clients.find(id);
    if (found == clients.end()) return;
    close_client(found->second);
    clients.erase(found);
}

std::vector<int> pump_loopback() {
    std::vector<int> left;
    for (auto it = clients.begin(); it != clients.end();) {
        Client& client = it->second;
        if (!client.link || pump(client)) {
            ++it;
            continue;
        }
        left.push_back(client.link->slot);
        close_client(client);
        it = clients.erase(it);
    }
    return left;
}

int loopback_clients() {
    int count = 0;
    for (const auto& [id, client] : clients) count += client.link != nullptr;
    return count;
}

void close_loopback() {
    for (auto& [id, client] : clients) close_client(client);
    clients.clear();
}
