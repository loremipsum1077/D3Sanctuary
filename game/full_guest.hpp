#pragma once
// A synthetic guest. It speaks the recovered message format over an
// in-memory link that the original listener accepts. Nothing here opens a
// socket or reads a real save.
#include <cstdint>
#include <map>
#include <set>
#include <memory>
#include <string>

struct GuestLink;

class Guest {
public:
    ~Guest();
    void connect(int slot = 0);  // Queue a new connection for the party slot's hero.
    void join();             // Ask to join with the disposable hero.
    void finish_setup();     // Answer the setup message like the original client.
    void finish_loading();   // Until this arrives the server holds the hero still.
    void move(float x, float y, float z, unsigned server_tick);
    void leave();            // Ask the server to log the hero out.
    void drop();             // Close the link without asking.
    bool poll();             // Read everything the server sent. False on a bad stream.
    bool connected() const;

    // What the server told this guest, not what the host can see in memory.
    std::map<std::string, unsigned> received;
    bool setup = false, setup_done = false, quit = false;
    unsigned first_tick = 0, desyncs = 0, acknowledged = 0, actors = 0;
    std::string hero;
    std::set<std::string> players;  // Every hero the server introduced, this one too.
    int player = -1;
    unsigned actor = ~0u;
    bool placed = false;
    float x = 0, y = 0, z = 0;

private:
    void send(int type, void* message, unsigned size);
    template <class Value> void acknowledge(const Value& value);
    void receive(int type, const void* message);
    std::shared_ptr<GuestLink> link_;
    std::string pending_, name_;
};

// Use a hero from the saves in the data folder. Call it while nobody is in a game.
bool select_hero(const std::string& store, unsigned long long id);
// Seat a hero from the saves in a free party slot for a client that joins the
// running game. Returns the slot, or -1 with the reason in `why`.
int join_party(const std::string& store, unsigned long long id, std::string& why);
void leave_party(int slot);  // After its player has left the game.
int party_count();
// The weekly Challenge Rift cache: whether this player's account has not had week
// `number`'s yet, and noting that it has. The next save writes it.
bool challenge_reward_due(int index, uint32_t number);
void challenge_reward_given(int index, uint32_t number);
bool hero_is_hardcore();
bool hero_is_seasonal();
unsigned guest_hero_saves();  // How often the original save path stored the hero.
