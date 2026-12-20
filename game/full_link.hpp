#pragma once
// The byte queues between the original listener and one client.
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>

// Each side only appends to one queue and drains the other.
struct GuestLink {
    static constexpr size_t LIMIT = 32768;
    std::mutex mutex;
    std::string to_server, to_guest;
    bool open = true;
};

void queue_link(std::shared_ptr<GuestLink> link);  // Offer it to the original listener.

// Accept clients on 127.0.0.1 only. A client first sends its hero number in
// eight bytes, high byte first. Then both sides use the console message stream.
bool listen_loopback(unsigned short port);
bool accept_loopback(unsigned long long& hero);  // True once a client has named its hero.
std::shared_ptr<GuestLink> link_loopback();      // Start the stream of that client.
bool pump_loopback();                            // Move bytes. False when no client is left.
void close_loopback();
