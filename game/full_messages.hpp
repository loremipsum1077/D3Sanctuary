#pragma once
// Write the console's own message types in the table format of
// tools/pc_messages.py, so that both can be compared. The output is generated.
// Do not commit it.
bool write_messages(const char* path);
// The achievement definitions of the player's own Switch data.
bool write_achievements(const char* path);
