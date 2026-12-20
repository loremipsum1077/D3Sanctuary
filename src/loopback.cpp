#include "guest.hpp"
#include "handoff.hpp"
#include <charconv>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
using Socket = SOCKET;
constexpr Socket invalid_socket = INVALID_SOCKET;
void close_socket(Socket socket) { closesocket(socket); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using Socket = int;
constexpr Socket invalid_socket = -1;
void close_socket(Socket socket) { close(socket); }
#endif

namespace {
constexpr std::uint32_t max_frame = 128;

struct SocketOwner {
    Socket value = invalid_socket;
    explicit SocketOwner(Socket socket = invalid_socket) : value(socket) {}
    ~SocketOwner() { if (value != invalid_socket) close_socket(value); }
    SocketOwner(const SocketOwner&) = delete;
    SocketOwner& operator=(const SocketOwner&) = delete;
};

bool receive_all(Socket socket, char* data, std::size_t size) {
    while (size) {
        const int count = recv(socket, data, static_cast<int>(size), 0);
        if (count <= 0) return false;
        data += count;
        size -= static_cast<std::size_t>(count);
    }
    return true;
}

bool send_all(Socket socket, const char* data, std::size_t size) {
    while (size) {
#ifdef MSG_NOSIGNAL
        const int count = send(socket, data, static_cast<int>(size), MSG_NOSIGNAL);
#else
        const int count = send(socket, data, static_cast<int>(size), 0);
#endif
        if (count <= 0) return false;
        data += count;
        size -= static_cast<std::size_t>(count);
    }
    return true;
}

bool receive_frame(Socket socket, std::string& frame) {
    std::uint32_t network_size = 0;
    if (!receive_all(socket, reinterpret_cast<char*>(&network_size), sizeof network_size)) return false;
    const auto size = ntohl(network_size);
    if (!size || size > max_frame) return false;
    frame.resize(size);
    return receive_all(socket, frame.data(), size);
}

bool send_frame(Socket socket, const std::string& frame) {
    const auto size = htonl(static_cast<std::uint32_t>(frame.size()));
    return send_all(socket, reinterpret_cast<const char*>(&size), sizeof size) &&
           send_all(socket, frame.data(), frame.size());
}

template <typename Number>
bool number(const std::string& text, Number& value) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}

std::vector<std::string> words(const std::string& frame) {
    if (frame.find('\0') != std::string::npos) return {};
    std::istringstream input(frame);
    std::vector<std::string> parts;
    for (std::string part; input >> part;) parts.push_back(part);
    return parts;
}

std::string state(const char* label, const sanctuary::Guest::State& value) {
    return std::string("v1 ") + label + " " + std::to_string(value.actor) + " " +
           std::to_string(value.tick) + " " + std::to_string(value.position.x) + " " +
           std::to_string(value.position.y);
}

const char* move_name(sanctuary::MoveResult result) {
    using sanctuary::MoveResult;
    switch (result) {
    case MoveResult::moved: return "moved";
    case MoveResult::unknown_player: return "unknown_player";
    case MoveResult::stale: return "stale";
    case MoveResult::rate_limited: return "rate_limited";
    case MoveResult::invalid_step: return "invalid_step";
    case MoveResult::outside: return "outside";
    case MoveResult::wall: return "wall";
    case MoveResult::occupied: return "occupied";
    }
    return "unknown";
}

std::string dispatch(const std::string& frame, sanctuary::World& world,
                     sanctuary::Guest& guest, sanctuary::Handoff& handoff) {
    const auto parts = words(frame);
    if (parts.size() < 2 || parts[0] != "v1") return "v1 error bad_version";
    if (parts[1] == "ticket" && parts.size() == 5) {
        unsigned version = 0;
        int x = 0, y = 0;
        if (!number(parts[2], version) || !number(parts[3], x) || !number(parts[4], y))
            return "v1 error bad_request";
        if (!world.running() || guest.state() || version != sanctuary::Guest::version)
            return "v1 error ticket_rejected";
        return "v1 ticket " + handoff.issue(version, {x, y});
    }
    if (parts[1] == "join" && parts.size() == 3) {
        const auto claim = handoff.redeem(parts[2]);
        if (!claim) return "v1 error ticket_rejected";
        const auto joined = guest.join(claim->version, claim->spawn);
        return joined ? state("joined", *joined) : "v1 error join_rejected";
    }
    if (parts[1] == "step" && parts.size() == 2) {
        if (!guest.state()) return "v1 error no_guest";
        world.step();
        return "v1 tick " + std::to_string(world.tick());
    }
    if (parts[1] == "state" && parts.size() == 2) {
        const auto current = guest.state();
        return current ? state("state", *current) : "v1 error no_guest";
    }
    if (parts[1] == "move" && parts.size() == 6) {
        sanctuary::Entity actor = 0;
        std::uint64_t sequence = 0;
        int dx = 0, dy = 0;
        if (!number(parts[2], actor) || !number(parts[3], sequence) ||
            !number(parts[4], dx) || !number(parts[5], dy)) return "v1 error bad_request";
        const auto result = guest.move(actor, sequence, {dx, dy});
        const auto current = guest.state();
        return std::string("v1 move ") + move_name(result) + " " +
               std::to_string(world.tick()) + " " +
               std::to_string(current ? current->position.x : -1) + " " +
               std::to_string(current ? current->position.y : -1);
    }
    if (parts[1] == "leave" && parts.size() == 3) {
        sanctuary::Entity actor = 0;
        if (!number(parts[2], actor)) return "v1 error bad_request";
        return guest.leave(actor) ? "v1 left" : "v1 error unknown_guest";
    }
    return "v1 error bad_request";
}

bool set_timeout(Socket socket) {
#ifdef _WIN32
    const DWORD milliseconds = 5000;
    return setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO,
                      reinterpret_cast<const char*>(&milliseconds), sizeof milliseconds) == 0;
#else
    const timeval timeout{5, 0};
    if (setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) != 0) return false;
#ifdef SO_NOSIGPIPE
    const int enabled = 1;
    return setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof enabled) == 0;
#else
    return true;
#endif
#endif
}

int run(unsigned port, unsigned sessions) {
#ifdef _WIN32
    WSADATA winsock{};
    if (WSAStartup(MAKEWORD(2, 2), &winsock) != 0) return 1;
#endif
    int result = 1;
    {
        SocketOwner listener(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        if (listener.value == invalid_socket) goto done;
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(static_cast<unsigned short>(port));
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(listener.value, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 ||
            listen(listener.value, 1) != 0) goto done;
        sockaddr_in bound{};
#ifdef _WIN32
        int bound_size = sizeof bound;
#else
        socklen_t bound_size = sizeof bound;
#endif
        if (getsockname(listener.value, reinterpret_cast<sockaddr*>(&bound), &bound_size) != 0)
            goto done;
        sanctuary::World world;
        if (!world.load({6, 5, {{2, 1}, {2, 2}}})) goto done;
        sanctuary::Handoff handoff;
        std::cout << "READY " << ntohs(bound.sin_port) << std::endl;
        for (unsigned i = 0; i < sessions; ++i) {
            SocketOwner client(accept(listener.value, nullptr, nullptr));
            if (client.value == invalid_socket) goto done;
            if (!set_timeout(client.value)) goto done;
            sanctuary::Guest guest(world);
            for (std::string frame; receive_frame(client.value, frame);) {
                if (!send_frame(client.value, dispatch(frame, world, guest, handoff))) break;
            }
        }
        world.stop();
        result = 0;
    }
done:
#ifdef _WIN32
    WSACleanup();
#endif
    return result;
}
} // namespace

int main(int argc, char** argv) {
    unsigned port = 0, sessions = 0;
    if (argc != 5 || std::string(argv[1]) != "--port" ||
        std::string(argv[3]) != "--sessions" || !number(argv[2], port) ||
        !number(argv[4], sessions) || port > 65535 || !sessions || sessions > 100) {
        std::cerr << "Usage: d3_loopback --port 0..65535 --sessions 1..100\n";
        return 2;
    }
    const int result = run(port, sessions);
    if (result) std::cerr << "loopback: failed\n";
    return result;
}
