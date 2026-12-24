// The PS3 server's connection to the PC game, for a server that runs as native code.
//
// The PS3 server takes each connection from 0x6066C and uses it only through a table of
// functions. This makes such an object in guest memory and carries its bytes over TCP to
// native_bridge.py, which converts them for the PC game. See docs/native-connection.md.
//
// It needs three things from the program that runs the server:
//  - at 0x6066C, call accept(r3) and return instead of running the game's code
//  - when the game calls an address for which handles() is true, call run() and put the
//    result in r3
//  - BLOCK_SIZE bytes of zeroed guest memory that nothing else uses
#pragma once
#ifndef D3_ACCESS
#define D3_ACCESS(address, size, write) ((void)0)
#endif
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX        // else the system's headers break std::min and std::max in what follows
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace pc_v1 {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket NO_SOCKET = INVALID_SOCKET;
inline void close_socket(Socket s) { closesocket(s); }
inline bool would_block() { return WSAGetLastError() == WSAEWOULDBLOCK; }
inline bool stop_blocking(Socket s) { u_long on = 1; return !ioctlsocket(s, FIONBIO, &on); }
constexpr int STOP_SENDING = SD_SEND, SEND_FLAGS = 0;
#else
using Socket = int;
constexpr Socket NO_SOCKET = -1;
inline void close_socket(Socket s) { close(s); }
inline bool would_block() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
inline bool stop_blocking(Socket s) { return !fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK); }
constexpr int STOP_SENDING = SHUT_WR, SEND_FLAGS = MSG_NOSIGNAL;
#endif

constexpr uint16_t DEFAULT_PORT = 28013;

class Connections {
public:
    static constexpr uint32_t ROOM = 0x8000;    // the longest packet, and what the game can queue
    static constexpr uint32_t COUNT = 8;        // the server's own socket table starts with 8

    // Calls a guest function through its descriptor and returns its r3.
    using GuestCall = std::function<uint64_t(uint32_t descriptor, uint64_t, uint64_t, uint64_t)>;

private:
    // The table's order. Destroy and Connecting were not seen in use by the server.
    enum Slot { Destroy, Release, Connected, Connecting, PeerAddress, Close,
                MaxSend, HasData, Send, Flush, Receive, SLOTS };

    // Guest memory: the table, its descriptors, then one entry for each connection.
    // The addresses of the descriptors serve as code addresses, since no code can be there.
    static constexpr uint32_t DESCRIPTORS = 4 * SLOTS, ENTRIES = 0x100;
    // An entry. The game reads +0, the use count at +4 and +C, the network handle. That is 0 for
    // a player on this console. Else the game finds the player in its party by the user at the
    // handle's +8. Our handle is in the entry too. It has a use count at +4 like the others.
    static constexpr uint32_t USES = 4, NETWORK = 0xC, HANDLE = 0x10, USER = 8, EVENT = 0x20, INPUT = 0x40;
    static constexpr uint32_t ENTRY_SIZE = INPUT + ROOM;
    static constexpr uint32_t RECEIVED = 2;     // the event that the game's handler reads

public:
    static constexpr uint32_t BLOCK_SIZE = ENTRIES + COUNT * ENTRY_SIZE;

    // memory is the host address of guest address 0. Port 0 picks a free one, see port().
    Connections(uint8_t* memory, uint32_t block, GuestCall call, uint16_t port = DEFAULT_PORT)
        : memory(memory), block(block), guest(std::move(call)) {
        if (block % 16) throw std::invalid_argument("the block must start at a multiple of 16");
        for (uint32_t i = 0; i < SLOTS; ++i) {
            write32(block + 4 * i, descriptor(i));
            write32(descriptor(i), descriptor(i));
        }
        listen_on(port);
    }

    ~Connections() {
        if (!replay) for (auto& link : links) drop(link.socket);
        for (auto& rest : leaving) drop(rest.socket);
        drop(listener);
#ifdef _WIN32
        WSACleanup();
#endif
    }

    Connections(const Connections&) = delete;
    Connections& operator=(const Connections&) = delete;

    uint16_t port() const { return bound; }

    // The party member that new connections belong to: the guest address of their user, or 0
    // for the player on this console. The game itself counts the uses of the user.
    void set_user(uint32_t address) {
        std::lock_guard<std::mutex> lock(mutex);
        user = address;
    }

    // Optional checked-run transport. A poll records or supplies the peer port
    // (zero if absent), or the byte count and input (-1 would block, 0 EOF).
    using Poll = std::function<int(bool accepting, int result, char* data, int capacity)>;
    Poll poll;
    bool replay = false;

    // In place of 0x6066C: stores a new connection, or 0, at the guest address in r3.
    void accept(uint32_t result) {
        std::lock_guard<std::mutex> lock(mutex);
        finish_leaving();
        write32(result, take_waiting());
    }

    // Called on the server thread when the owner requests a clean shutdown.
    void disconnect() {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& link: links) if (link.used) leave(link);
    }

    bool handles(uint32_t address) const {
        uint32_t offset = address - descriptor(0);
        return offset < 8 * SLOTS && offset % 8 == 0;
    }

    // Runs the function at an address for which handles() is true.
    uint64_t run(uint32_t address, uint64_t r3, uint64_t r4, uint64_t r5) {
        uint32_t object = uint32_t(r3), index = (object - block - ENTRIES) / ENTRY_SIZE;
        if (object < block + ENTRIES || index >= COUNT || object != entry(index))
            throw std::runtime_error("not a connection to the PC game");
        Link& link = links[index];
        auto slot = Slot((address - descriptor(0)) / 8);
        if (slot == Receive) return receive(link, object, r4, uint32_t(r5));

        std::lock_guard<std::mutex> lock(mutex);
        switch (slot) {
        case Destroy:
        case Release:
            leave(link);
            link.used = false;
            return 0;
        case Connected: return connected(link);
        case PeerAddress:       // the port, then the address, 127.0.0.1
            write16(uint32_t(r4) + 2, link.peer_port);
            write32(uint32_t(r4) + 4, INADDR_LOOPBACK);
            return 0;
        case Close: leave(link); return 0;
        // With 4 or less the server sends nothing, and drops a player who has not joined yet.
        case MaxSend: return connected(link) ? ROOM - link.output.size() : 0;
        case HasData: return !link.output.empty();
        case Send: return send(link, uint32_t(r4), uint32_t(r5));
        case Flush: if (replay) { link.output.clear(); return connected(link); }
                    return connected(link) && flush(link.socket, link.output);
        default: return 0;      // Connecting: never
        }
    }

private:
    using Clock = std::chrono::steady_clock;
    struct Link {
        bool used = false;
        bool ended = false;             // the bridge will send nothing more
        Socket socket = NO_SOCKET;
        uint16_t peer_port = 0;
        uint32_t filled = 0;            // bytes in the entry's input
        uint64_t turn = 0;              // which of all connections this is
        std::vector<uint8_t> output;
    };
    struct Leaving {                    // closed by the server, with bytes still on their way
        Socket socket;
        std::vector<uint8_t> output;
        Clock::time_point until;
    };

    uint8_t* memory;
    uint32_t block;
    uint32_t user = 0;
    GuestCall guest;
    std::mutex mutex;                   // the server sends and receives on different threads
    Socket listener = NO_SOCKET;
    uint16_t bound = 0;
    Link links[COUNT];
    std::vector<Leaving> leaving;
    uint64_t turns = 0;

    uint32_t descriptor(uint32_t slot) const { return block + DESCRIPTORS + 8 * slot; }
    uint32_t entry(uint32_t index) const { return block + ENTRIES + index * ENTRY_SIZE; }

    void write16(uint32_t at, uint16_t value) {
        D3_ACCESS(at, 2, true);
        memory[at] = uint8_t(value >> 8);
        memory[at + 1] = uint8_t(value);
    }
    void write32(uint32_t at, uint32_t value) {
        write16(at, uint16_t(value >> 16));
        write16(at + 2, uint16_t(value));
    }
    uint32_t read32(uint32_t at) const {
        D3_ACCESS(at, 4, false);
        return uint32_t(memory[at]) << 24 | memory[at + 1] << 16 | memory[at + 2] << 8 | memory[at + 3];
    }

    static void drop(Socket& socket) {
        if (socket != NO_SOCKET) close_socket(socket);
        socket = NO_SOCKET;
    }

    void listen_on(uint16_t port) {
#ifdef _WIN32
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data)) throw std::runtime_error("no network");
#endif
        listener = ::socket(AF_INET, SOCK_STREAM, 0);
        int on = 1;
#ifdef _WIN32
        int option = SO_EXCLUSIVEADDRUSE;
#else
        int option = SO_REUSEADDR;
#endif
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // this computer only
        socklen_t size = sizeof address;
        bool good = listener != NO_SOCKET &&
            !setsockopt(listener, SOL_SOCKET, option, reinterpret_cast<const char*>(&on), sizeof on) &&
            !bind(listener, reinterpret_cast<sockaddr*>(&address), size) &&
            !listen(listener, COUNT) && stop_blocking(listener) &&
            !getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size);
        if (!good) {
            drop(listener);
#ifdef _WIN32
            WSACleanup();
#endif
            throw std::runtime_error("cannot listen for the bridge: is the port in use?");
        }
        bound = ntohs(address.sin_port);
    }

    uint32_t take_waiting() {
        for (uint32_t i = 0; i < COUNT; ++i) {
            if (links[i].used) continue;
            sockaddr_in peer{};
            socklen_t size = sizeof peer;
            Socket socket = listener;
            int port = 0;
            if (!replay) {
                socket = ::accept(listener, reinterpret_cast<sockaddr*>(&peer), &size);
                if (socket != NO_SOCKET) {
                    int on = 1;
                    setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
                    if (stop_blocking(socket)) port = ntohs(peer.sin_port);
                    else close_socket(socket);
                }
            }
            if (poll) port = poll(true, port, nullptr, 0);
            if (!port) return 0;
            links[i] = Link{};
            links[i].used = true;
            links[i].socket = socket;
            links[i].turn = ++turns;
            links[i].peer_port = uint16_t(port);
            uint32_t object = entry(i);
            write32(object, block);
            write32(object + USES, 1);          // the caller's
            write32(object + HANDLE, block);
            write32(object + HANDLE + USES, 1);     // ours, so that the game never releases it
            write32(object + HANDLE + USER, user);
            write32(object + NETWORK, user ? object + HANDLE : 0);
            return object;
        }
        return 0;       // it waits until one is free
    }

    // What has arrived is still read after the bridge has left: it can be the player's goodbye.
    static bool connected(const Link& link) {
        return link.socket != NO_SOCKET && (!link.ended || link.filled);
    }

    static bool flush(Socket socket, std::vector<uint8_t>& output) {
        size_t sent = 0;
        bool good = true;
        while (sent < output.size()) {
            auto n = ::send(socket, reinterpret_cast<const char*>(output.data()) + sent,
                            int(output.size() - sent), SEND_FLAGS);
            if (n <= 0) {
                good = would_block();
                break;
            }
            sent += size_t(n);
        }
        output.erase(output.begin(), output.begin() + sent);
        return good;
    }

    bool send(Link& link, uint32_t data, uint32_t size) {
        if (!connected(link)) return false;
        if (size > ROOM - link.output.size()) {
            leave(link);        // going on without these messages would confuse the PC game
            return false;
        }
        D3_ACCESS(data, size, false);
        link.output.insert(link.output.end(), memory + data, memory + data + size);
        return true;
    }

    void fill(Link& link, uint32_t object) {
        while (!link.ended && link.filled < ROOM) {
            auto data = reinterpret_cast<char*>(memory + object + INPUT + link.filled);
            int space = int(ROOM - link.filled);
            int n = replay ? -1 : int(recv(link.socket, data, space, 0));
            if (n < 0 && !replay && !would_block()) n = 0;
            if (poll) n = poll(false, n, data, space);
            if (n > 0) {
                D3_ACCESS(object + INPUT + link.filled, n, true);
                link.filled += uint32_t(n);
            }
            else if (n < 0) return;
            else link.ended = true;
        }
    }

    // Hands what has arrived to the game's handler. 0 makes the server drop the connection.
    uint64_t receive(Link& link, uint32_t object, uint64_t id, uint32_t handler) {
        const uint32_t event = object + EVENT, input = object + INPUT;
        uint64_t turn;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (link.socket == NO_SOCKET) return 0;
            fill(link, object);
            if (!link.filled) return 1;
            turn = link.turn;
            write32(event, input);
            write32(event + 4, link.filled);
            write32(event + 8, 0);              // the handler says how much it has read
        }
        // Not locked: the handler can answer, and can close this connection. Then another player
        // can have its place already.
        if (!uint32_t(guest(handler, id, RECEIVED, event))) return 0;

        std::lock_guard<std::mutex> lock(mutex);
        uint32_t used = read32(event + 8);
        if (link.turn != turn || link.socket == NO_SOCKET || used > link.filled) return 0;
        link.filled -= used;
        D3_ACCESS(input + used, link.filled, false);
        D3_ACCESS(input, link.filled, true);
        std::memmove(memory + input, memory + input + used, link.filled);
        if (link.ended && !used) link.filled = 0;       // half a packet, and no more to come
        return 1;
    }

    void leave(Link& link) {
        if (link.socket == NO_SOCKET) return;
        if (!replay) leaving.push_back({link.socket, std::move(link.output), Clock::now() + LEAVE_TIME});
        link.socket = NO_SOCKET;
        link.output.clear();
        link.filled = 0;
        finish_leaving();
    }

    // Closing with unread input would throw away what the bridge has not received yet, such as
    // the message that the game is over. So send the rest, then wait for the bridge to close.
    // accept() comes here at every update of the server, however often that is.
    static constexpr std::chrono::seconds LEAVE_TIME{10};
    void finish_leaving() {
        auto done = [](Leaving& rest) {
            bool good = flush(rest.socket, rest.output);
            if (good && rest.output.empty()) shutdown(rest.socket, STOP_SENDING);
            char unread[4096];
            long n = 1;
            while (good && (n = long(recv(rest.socket, unread, sizeof unread, 0))) > 0) {}
            if (good && n < 0 && would_block() && Clock::now() < rest.until) return false;
            drop(rest.socket);
            return true;
        };
        leaving.erase(std::remove_if(leaving.begin(), leaving.end(), done), leaving.end());
    }
};

}  // namespace pc_v1
