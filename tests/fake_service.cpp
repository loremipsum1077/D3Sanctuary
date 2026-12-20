// A stand-in for the programs `d3sanctuary play` starts, for tests only. It
// listens on the port it is given, writes the message table when asked, or acts
// as the guarded launcher.
#include "environment.hpp"
#include "play/process.hpp"
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#endif

using namespace sanctuary::play;

void serve_port(int port);

int main(int argc, char** argv) {
    if (const auto file = sanctuary::environment_path("D3_WRITE_MESSAGES"); !file.empty()) {
        // The smallest message table the gateway accepts.
        std::ofstream(file) << "hash\t1\ntype\t0\tDT_INT\t0\ntype\t1\tRequiredMessageHeader\t1\n"
                               "field\t0\t1\t0\t0\t10\t17\t-1\t0\t0\nfield\t0\t1\t0\t0\t0\t0\t-1\t0\t0\n";
        return 0;
    }
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--exe") == 0) {
            // The real launcher starts the client and leaves; this one is the client.
            std::cout << "d3-local-launch: launched pid " << getpid() << std::endl;
            return 0;
        }
    const char* serve = std::getenv("D3_SERVE_PORT");
    const int port = std::atoi(serve ? serve : argc > 1 ? argv[1] : "0");
    if (port <= 0) return 2;
    if (const char* fail = std::getenv("FAKE_FAIL_PORT"); fail && std::atoi(fail) == port) {
        // As the game server does when it reaches a generated stub.
        std::cerr << "unimplemented: public: void __cdecl SGame::Fixture(int) stage=SGameUpdate" << std::endl;
        std::this_thread::sleep_for(300ms);
        return 1;
    }
    Network network;
    // The login server also serves its web page on --web-port.
    for (int i = 1; i + 1 < argc; ++i)
        if (std::strcmp(argv[i], "--web-port") == 0) std::thread(serve_port, std::atoi(argv[i + 1])).detach();
    serve_port(port);
}

void serve_port(int port) {
    const Socket s = socket(AF_INET, SOCK_STREAM, 0);
    const auto address = loopback(static_cast<uint16_t>(port));
#ifndef _WIN32
    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
#endif
    if (!valid(s) || bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 || listen(s, 8) != 0)
        std::exit(3);
    std::cout << "listening" << std::endl;
    for (;;) {
        const Socket client = accept(s, nullptr, nullptr);
        if (valid(client)) close_socket(client);
    }
}
