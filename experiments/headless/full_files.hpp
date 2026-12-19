#pragma once
#include <cstddef>
void mount_files(const char* data, const char* work);
bool has_game_data();
size_t missing_file_count();
