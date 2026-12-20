#pragma once
// Windows hands programs their environment in UTF-16. Reading it through the
// narrow functions turns a folder such as one below a user profile with an
// accented name into the ANSI code page, which no longer names the folder.
// These helpers keep paths in UTF-8 and open files through the wide API.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

inline std::string environment_utf8(const char* name) {
    const std::wstring wide(name, name + std::char_traits<char>::length(name));
    wchar_t* value = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&value, &length, wide.c_str()) || !value) return {};
    const auto text = std::filesystem::path(value).u8string();
    std::free(value);
    return std::string(text.begin(), text.end());
}

inline std::FILE* open_utf8(const char* path, const char* mode) {
    const std::wstring wide_mode(mode, mode + std::char_traits<char>::length(mode));
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, std::filesystem::u8path(path).c_str(), wide_mode.c_str())) return nullptr;
    return file;
}
