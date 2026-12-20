// Console file and calendar services for the full server executable.
// "data:" is the player's own extracted game data and stays read-only.
// Every other mount maps to a folder below the private working directory.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <io.h>
#include <string>
#include <system_error>
#include <unordered_map>
#include "full_files.hpp"
#include "NintendoSDK/Include/nn/fs/fs_Directory.h"
#include "NintendoSDK/Include/nn/fs/fs_File.h"
#include "NintendoSDK/Include/nn/fs/fs_FileSystem.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef CreateDirectory
#undef CreateFile
#undef DeleteFile
#undef GetCurrentTime

// nn/time declarations as used by the recovered clock code.
namespace nn::time {
struct CalendarTime {
    int16_t year;
    int8_t month, day, hour, minute, second;
};
struct PosixTime { int64_t value; };
enum DayOfWeek { DayOfWeek_Sunday = 0 };
class StandardUserSystemClock {
public:
    static Result GetCurrentTime(PosixTime* out);
};
static_assert(sizeof(CalendarTime) == 8);
}

namespace files = std::filesystem;

namespace {
files::path data_root;
files::path private_root;
std::atomic<size_t> missing_files{0};
files::path replacement_root;
// Filled before the first definition loads. Only the marks change later.
std::unordered_map<uint64_t, std::atomic<bool>> replacements;
std::atomic<size_t> replaced{0};

nn::Result outcome(bool ok) {
    const uint32_t value = ok ? 0 : 1;
    nn::Result out;
    std::memcpy(&out, &value, sizeof value);
    return out;
}

struct Target {
    files::path path;
    bool writable = false;
};

// Reject parent references so that no mount can escape its folder.
Target resolve(const char* name) {
    const std::string text(name);
    const size_t colon = text.find(':');
    std::string mount = colon == std::string::npos ? "data" : text.substr(0, colon);
    std::string rest = colon == std::string::npos ? text : text.substr(colon + 1);
    while (!rest.empty() && (rest.front() == '/' || rest.front() == '\\')) rest.erase(0, 1);
    const files::path relative(rest);
    for (const auto& part : relative)
        if (part == "..") return {};
    if (relative.has_root_path() || mount.empty() ||
        mount.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos)
        return {};
    if (mount == "data") return {data_root.empty() ? files::path() : data_root / relative, false};
    if (mount == "replace") return {replacement_root.empty() ? files::path() : replacement_root / relative, false};
    return {private_root / mount / relative, true};
}

struct Directory {
    files::directory_iterator next;
    files::path path;
};

int64_t now_posix() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}
}  // namespace

void mount_files(const char* data, const char* work) {
    private_root = files::absolute(work);
    if (data && *data) data_root = files::absolute(data);
}
bool has_game_data() {
    std::error_code error;
    return !data_root.empty() && files::is_directory(data_root, error);
}
size_t missing_file_count() { return missing_files; }

int use_replacements(const char* folder) {
    std::error_code error;
    replacement_root = files::absolute(folder);
    for (files::directory_iterator it(replacement_root, error), end; !error && it != end; it.increment(error)) {
        int group = 0, id = 0;
        char rest = 0;
        if (sscanf_s(it->path().filename().string().c_str(), "%d_%d.bi%c", &group, &id, &rest, 1) == 3 && rest == 'n')
            replacements[static_cast<uint64_t>(group) << 32 | static_cast<uint32_t>(id)] = false;
    }
    return error ? -1 : static_cast<int>(replacements.size());
}
bool replacement_entry(size_t index, int& group, unsigned& id) {
    if (index >= replacements.size()) return false;
    const uint64_t key = std::next(replacements.begin(), index)->first;
    group = static_cast<int>(key >> 32);
    id = static_cast<unsigned>(key);
    return true;
}
bool replacement_file(int group, int id, char* path, size_t size) {
    const auto found = replacements.find(static_cast<uint64_t>(group) << 32 | static_cast<uint32_t>(id));
    if (found == replacements.end()) return false;
    std::snprintf(path, size, "replace:/%d_%d.bin", group, id);
    if (!found->second.exchange(true)) ++replaced;
    return true;
}
size_t replacements_used() { return replaced; }

namespace nn::fs {
Result OpenFile(FileHandle* out, const char* name, int mode) {
    out->handle = nullptr;
    const auto target = resolve(name);
    const bool write = mode & OpenMode_Write;
    if (target.path.empty() || (write && !target.writable)) return outcome(false);
    const DWORD access = GENERIC_READ | (write ? GENERIC_WRITE : 0);
    HANDLE file = CreateFileW(target.path.c_str(), access, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        ++missing_files;
        return outcome(false);
    }
    out->handle = file;
    return outcome(true);
}
void CloseFile(FileHandle handle) { CloseHandle(handle.handle); }
Result GetFileSize(int64_t* out, FileHandle handle) {
    LARGE_INTEGER size{};
    const bool ok = GetFileSizeEx(handle.handle, &size);
    *out = size.QuadPart;
    return outcome(ok);
}
Result ReadFile(size_t* out, FileHandle handle, int64_t offset, void* buffer, size_t size) {
    *out = 0;
    while (size) {
        OVERLAPPED at{};
        at.Offset = static_cast<DWORD>(offset);
        at.OffsetHigh = static_cast<DWORD>(offset >> 32);
        DWORD got = 0;
        const DWORD part = static_cast<DWORD>(size < (1u << 30) ? size : (1u << 30));
        if (!::ReadFile(handle.handle, buffer, part, &got, &at))
            return outcome(GetLastError() == ERROR_HANDLE_EOF);
        if (!got) break;
        *out += got;
        offset += got;
        size -= got;
        buffer = static_cast<char*>(buffer) + got;
    }
    return outcome(true);
}
Result WriteFile(FileHandle handle, int64_t offset, const void* buffer, size_t size, const WriteOption&) {
    OVERLAPPED at{};
    at.Offset = static_cast<DWORD>(offset);
    at.OffsetHigh = static_cast<DWORD>(offset >> 32);
    DWORD wrote = 0;
    return outcome(size < MAXDWORD && ::WriteFile(handle.handle, buffer, static_cast<DWORD>(size), &wrote, &at) &&
                  wrote == size);
}
Result CreateFile(const char* name, int64_t size) {
    const auto target = resolve(name);
    std::error_code error;
    if (!target.writable || files::exists(target.path, error)) return outcome(false);
    files::create_directories(target.path.parent_path(), error);
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, target.path.c_str(), L"wb") || !file) return outcome(false);
    const bool ok = !size || !_chsize_s(_fileno(file), size);
    std::fclose(file);
    return outcome(ok);
}
Result DeleteFile(const char* name) {
    const auto target = resolve(name);
    std::error_code error;
    return outcome(target.writable && files::is_regular_file(target.path, error) &&
                  files::remove(target.path, error));
}
Result RenameFile(const char* from, const char* to) {
    const auto source = resolve(from), target = resolve(to);
    std::error_code error;
    if (!source.writable || !target.writable || files::exists(target.path, error)) return outcome(false);
    files::rename(source.path, target.path, error);
    return outcome(!error);
}
Result CreateDirectory(const char* name) {
    const auto target = resolve(name);
    std::error_code error;
    return outcome(target.writable && files::create_directories(target.path, error));
}
// Nothing on the boot path removes directories. Refuse until a caller needs it.
Result DeleteDirectory(const char*) { return outcome(false); }
Result DeleteDirectoryRecursively(const char*) { return outcome(false); }

Result OpenDirectory(DirectoryHandle* out, const char* name, int) {
    out->handle = nullptr;
    const auto target = resolve(name);
    std::error_code error;
    if (target.path.empty() || !files::is_directory(target.path, error)) return outcome(false);
    files::directory_iterator first(target.path, error);
    if (error) return outcome(false);
    out->handle = new Directory{first, target.path};
    return outcome(true);
}
void CloseDirectory(DirectoryHandle handle) { delete static_cast<Directory*>(handle.handle); }
Result GetDirectoryEntryCount(int64_t* out, DirectoryHandle handle) {
    std::error_code error;
    files::directory_iterator at(static_cast<Directory*>(handle.handle)->path, error);
    *out = error ? 0 : static_cast<int64_t>(std::distance(at, files::directory_iterator()));
    return outcome(!error);
}
Result ReadDirectory(int64_t* out, DirectoryEntry* entries, DirectoryHandle handle, int64_t count) {
    auto& directory = *static_cast<Directory*>(handle.handle);
    std::error_code error;
    for (*out = 0; *out < count && directory.next != files::directory_iterator(); directory.next.increment(error)) {
        if (error) return outcome(false);
        const auto name = directory.next->path().filename().u8string();
        auto& entry = entries[(*out)++];
        entry = {};
        std::memcpy(entry.name, name.c_str(), name.size() < sizeof entry.name ? name.size() : sizeof entry.name - 1);
        const bool folder = directory.next->is_directory(error);
        entry.directoryEntryType = folder ? DirectoryEntryType_Directory : DirectoryEntryType_File;
        entry.fileSize = folder ? 0 : static_cast<int64_t>(directory.next->file_size(error));
    }
    return outcome(true);
}
void Unmount(const char*) {}
}  // namespace nn::fs

namespace nn::time {
Result StandardUserSystemClock::GetCurrentTime(PosixTime* out) {
    out->value = now_posix();
    return outcome(true);
}
CalendarTime ToCalendarTimeInUtc(const PosixTime& time) {
    const time_t value = time.value;
    std::tm utc{};
    _gmtime64_s(&utc, &value);
    return {static_cast<int16_t>(utc.tm_year + 1900), static_cast<int8_t>(utc.tm_mon + 1),
            static_cast<int8_t>(utc.tm_mday), static_cast<int8_t>(utc.tm_hour),
            static_cast<int8_t>(utc.tm_min), static_cast<int8_t>(utc.tm_sec)};
}
PosixTime ToPosixTimeFromUtc(const CalendarTime& time) {
    std::tm utc{};
    utc.tm_year = time.year - 1900;
    utc.tm_mon = time.month - 1;
    utc.tm_mday = time.day;
    utc.tm_hour = time.hour;
    utc.tm_min = time.minute;
    utc.tm_sec = time.second;
    return {_mkgmtime64(&utc)};
}
DayOfWeek GetDayOfWeek(int year, int month, int day) {
    std::tm utc{};
    utc.tm_year = year - 1900;
    utc.tm_mon = month - 1;
    utc.tm_mday = day;
    _mkgmtime64(&utc);
    return static_cast<DayOfWeek>(utc.tm_wday);
}
}  // namespace nn::time
