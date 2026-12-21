#pragma once
// The byte queues between the original listener and one client.
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Each side only appends to one queue and drains the other.
struct GuestLink {
    static constexpr size_t LIMIT = 32768;
    std::mutex mutex;
    std::string to_server, to_guest;
    bool open = true;
    int slot = -1;  // The party slot of its hero. Set before the link is queued.
};

void queue_link(std::shared_ptr<GuestLink> link);  // Offer it to the original listener.

// Accept clients on 127.0.0.1 only. A client first sends its hero number in
// eight bytes, high byte first. Then both sides use the console message stream.
// Up to four clients play at once, one per party slot.
struct Arrival {
    int client = -1;               // Pass it to admit_loopback or refuse_loopback.
    unsigned long long hero = 0;
};
bool listen_loopback(unsigned short port);
bool accept_loopback(Arrival& arrival);  // True once a new client has named its hero.
// Start the stream of that client on a link for the given party slot.
std::shared_ptr<GuestLink> admit_loopback(int client, int slot);
void refuse_loopback(int client);
// Move bytes for every admitted client. Returns the party slots of clients
// that left since the last call.
std::vector<int> pump_loopback();
int loopback_clients();  // Admitted clients still connected.
void close_loopback();   // Close every client.
