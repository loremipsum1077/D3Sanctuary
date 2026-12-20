#pragma once
#include <cstddef>
void mount_files(const char* data, const char* work);
bool has_game_data();
size_t missing_file_count();
// Use the converted definitions of a folder instead of the packed ones. Return their number.
int use_replacements(const char* folder);
// Walk the replacements. Return false after the last one.
bool replacement_entry(size_t index, int& group, unsigned& id);
bool replacement_file(int group, int id, char* path, size_t size);
size_t replacements_used();
