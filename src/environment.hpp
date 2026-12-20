#pragma once
// Environment variables as paths and UTF-8 text. Windows keeps the environment
// in UTF-16, and the narrow getenv would turn a non-ASCII folder name into the
// ANSI code page, which no longer names the folder.
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace sanctuary {

inline std::filesystem::path environment_path(const char* name) {
#ifdef _WIN32
    const std::wstring wide(name, name + std::strlen(name));
    std::wstring value(256, L'\0');
    for (;;) {
        const DWORD size = GetEnvironmentVariableW(wide.c_str(), value.data(), static_cast<DWORD>(value.size()));
        if (!size) return {};
        if (size < value.size()) {
            value.resize(size);
            return std::filesystem::path(value);
        }
        value.resize(size);
    }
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
