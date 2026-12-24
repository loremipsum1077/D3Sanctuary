// What a server without the PS3 client replaces or guards from the game's start (3FFA1C) on.
// Read by game_start.hpp and the tests, like research/ppu/test_console.inc.
// Each entry has a name, to switch it off by, and the address of a whole function.
// docs/game-start-cuts.md has the evidence for each.

// CUT(name, address): runs instead of the game's function, except where noted.
CUT(client_start, 0x01d9f8)     // the client's start: keeps only 327950, the file lists that server code relies on
CUT(client_end, 0x01dbb8)       // the client's end: undoes client_start, then the game's function runs
CUT(loading_parts, 0x0211e4)    // sets which parts the client still loads, in EC3DF8
CUT(system_messages, 0x619f5c)  // cellSysutilCheckCallback under a lock. To quit, write 2 to FE5568 as the game does
CUT(local_time, 0x01aa10)       // UTC to local time, with the host's time zone
CUT(error_report, 0x8d7ff4)     // the error window: returns for the codes that the game goes on after, else stops

// TRAP(name, address): the game's function runs, unless the note's case comes up. Then the server stops.
TRAP(start_settings, 0x3ffa1c)  // a game's start with settings that need the client, a network or a replay
TRAP(loading_screen, 0x0200a8)  // the loading screen, when it would draw
TRAP(file_error, 0x400d28)      // disc error, when it would wait for the disc and exit
TRAP(party_message, 0x040080)   // party state to other consoles, when the party has a network session
TRAP(advertise, 0x80c45c)       // offers the game on the local network. Always
TRAP(exit, 0x8d9ff0)            // the program's end. Always
TRAP(client, 0x01b000)          // a function in the client's range that is not in allowed.inc. Always

// SETTING(name, address, value): written when a game starts.
SETTING(controller, 0xf0fc5c, 1)  // a controller is connected: 5 units more reach (4087E0). 0 is keyboard and mouse
