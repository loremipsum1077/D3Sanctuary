#pragma once
// Environment variables as paths and UTF-8 text. Windows keeps the environment
// in UTF-16, and the narrow getenv would turn a non-ASCII folder name into the
// ANSI code page, which no longer names the folder.
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

namespace sanctuary {

inline std::filesystem::path environment_path(const char* name) {
#ifdef _WIN32
    const std::wstring wide(name, name + std::strlen(name));
    wchar_t* value = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&value, &length, wide.c_str()) || !value) return {};
    std::filesystem::path path(value);
    std::free(value);
    return path;
#else
    const char* value = std::getenv(name);
    return value ? std::filesystem::u8path(value) : std::filesystem::path();
#endif
}

inline std::string environment_utf8(const char* name) {
    const auto text = environment_path(name).u8string();
    return std::string(text.begin(), text.end());
}

}  // namespace sanctuary
