#pragma once
#include "definitions/registry.hpp"
#include <chrono>
#include <memory>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace sanctuary::data {
// Resolve the trusted sibling of this executable, never a tool named by the
// instance, a pack, the current directory or a PATH entry.
inline fs::path tool_path() {
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    auto n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n == path.size()) throw std::runtime_error("server location");
    path.resize(n);
    return fs::path(path).parent_path() / "d3data.exe";
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> path(size);
    if (_NSGetExecutablePath(path.data(), &size)) throw std::runtime_error("server location");
    return fs::canonical(path.data()).parent_path() / "d3data";
#else
    return fs::read_symlink("/proc/self/exe").parent_path() / "d3data";
#endif
}

inline bool build_snapshot(const fs::path& root, const fs::path& snapshot) {
    auto tool = tool_path();
#ifdef _WIN32
    std::wstring command = L"\"" + tool.wstring() + L"\" mount \"" +
        (root / ".").wstring() + L"\" \"" + snapshot.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION proc{};
    if (!CreateProcessW(tool.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, tool.parent_path().c_str(), &startup, &proc)) return false;
    CloseHandle(proc.hThread);
    auto wait = WaitForSingleObject(proc.hProcess, INFINITE);
    DWORD code = 1;
    bool ok = wait == WAIT_OBJECT_0 && GetExitCodeProcess(proc.hProcess, &code) && code == 0;
    CloseHandle(proc.hProcess);
    return ok;
#else
    auto pid = fork();
    if (pid < 0) return false;
    if (!pid) {
        execl(tool.c_str(), tool.c_str(), "mount", root.c_str(), snapshot.c_str(),
              static_cast<char*>(nullptr));
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}

// Each process owns its tables. Diagnostics and a running server can use
// different saved selections without replacing an open pack stream.
class Session {
    fs::path snapshot;
    std::unique_ptr<Provider> provider;
    std::unique_ptr<definitions::Registry> registry;
public:
    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session() {
        registry.reset();
        provider.reset();
        if (snapshot.empty()) return;
        std::error_code ignored;
        fs::remove(snapshot / "console.d3p", ignored);
        fs::remove(snapshot / "packs.d3p", ignored);
        fs::remove(snapshot, ignored);
    }

    void open(const fs::path& folder) {
        auto root = fs::absolute(folder);
        if (fs::exists(root / "data-sources.json")) {
            auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
            auto path = root / ("provider-" + std::to_string(suffix));
            if (!fs::create_directory(path)) throw std::runtime_error("snapshot unavailable");
            snapshot = path;
            if (!build_snapshot(root, snapshot) || !fs::is_regular_file(snapshot / "packs.d3p")
                || !fs::is_regular_file(snapshot / "console.d3p"))
                throw std::runtime_error("invalid sources");
            root = snapshot;
        }
        provider = std::make_unique<Provider>(root);
        registry = std::make_unique<definitions::Registry>(*provider);
    }

    definitions::Registry& definitions() { return *registry; }
    const Provider& records() const { return *provider; }
};
} // namespace sanctuary::data
