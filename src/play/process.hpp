#pragma once
// Child processes for `d3sanctuary play`. Each one writes its output to a log
// file. On Windows they share a job object that ends them all when the launcher
// ends, even after a crash, as LocalExile's launcher does.
#include "private_address.hpp"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
extern char** environ;
#endif

namespace sanctuary::play {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

struct Command {
    std::vector<fs::path> argv;  // argv[0] is a path, or a name looked up on PATH.
    fs::path cwd;
    std::map<std::string, std::string> env;  // Added to the launcher's environment.
    fs::path log;
};

#ifdef _WIN32
inline std::wstring quote(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') { ++slashes; continue; }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}

inline std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

class Job {
public:
    Job() : handle_(CreateJobObjectW(nullptr, nullptr)) {
        if (!handle_) throw std::runtime_error("job object");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(handle_, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    }
    Job(const Job&) = delete;
    Job& operator=(const Job&) = delete;
    ~Job() { CloseHandle(handle_); }
    HANDLE get() const { return handle_; }

private:
    HANDLE handle_;
};

class Child {
public:
    Child(const Command& command, Job& job) {
        std::wstring line;
        for (const auto& arg : command.argv) line += (line.empty() ? L"" : L" ") + quote(arg.wstring());
        // The environment block: ours, with the command's values added.
        std::map<std::wstring, std::wstring> values;
        if (wchar_t* block = GetEnvironmentStringsW()) {
            for (wchar_t* at = block; *at; at += wcslen(at) + 1) {
                std::wstring entry = at;
                const auto equals = entry.find(L'=', 1);
                if (equals != std::wstring::npos) values[entry.substr(0, equals)] = entry.substr(equals + 1);
            }
            FreeEnvironmentStringsW(block);
        }
        for (const auto& [name, value] : command.env) values[widen(name)] = widen(value);
        std::wstring environment;
        for (const auto& [name, value] : values) environment += name + L"=" + value + L'\0';
        environment += L'\0';

        SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
        HANDLE log = CreateFileW(command.log.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                                 OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log == INVALID_HANDLE_VALUE || input == INVALID_HANDLE_VALUE) {
            if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
            if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
            throw std::runtime_error("cannot open a log file");
        }
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = input;
        startup.hStdOutput = log;
        startup.hStdError = log;
        PROCESS_INFORMATION info{};
        const std::wstring cwd = command.cwd.wstring();
        const BOOL created = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                                            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
                                            environment.data(), cwd.empty() ? nullptr : cwd.c_str(), &startup, &info);
        CloseHandle(log);
        CloseHandle(input);
        if (!created) throw std::runtime_error("cannot start a program");
        AssignProcessToJobObject(job.get(), info.hProcess);
        ResumeThread(info.hThread);
        CloseHandle(info.hThread);
        process_ = info.hProcess;
        pid_ = info.dwProcessId;
    }
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    ~Child() {
        stop();
        CloseHandle(process_);
    }
    unsigned long pid() const { return pid_; }
    bool running() const { return WaitForSingleObject(process_, 0) == WAIT_TIMEOUT; }
    std::optional<int> wait(std::chrono::milliseconds limit) {
        if (WaitForSingleObject(process_, static_cast<DWORD>(limit.count())) != WAIT_OBJECT_0) return std::nullopt;
        DWORD code = 0;
        GetExitCodeProcess(process_, &code);
        return static_cast<int>(code);
    }
    void stop() {
        if (running()) TerminateProcess(process_, 1);
        WaitForSingleObject(process_, 5000);
    }

private:
    HANDLE process_ = nullptr;
    unsigned long pid_ = 0;
};

// A process that another program started, such as the client that the guarded
// launcher starts and leaves.
class Watched {
public:
    explicit Watched(unsigned long pid)
        : process_(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid)) {}
    Watched(const Watched&) = delete;
    Watched& operator=(const Watched&) = delete;
    ~Watched() { if (process_) CloseHandle(process_); }
    bool running() const { return process_ && WaitForSingleObject(process_, 0) == WAIT_TIMEOUT; }
    void stop() { if (running()) TerminateProcess(process_, 1); }

private:
    HANDLE process_;
};

class Network {
public:
    Network() {
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) throw std::runtime_error("sockets");
    }
    ~Network() { WSACleanup(); }
};
using Socket = SOCKET;
inline bool valid(Socket s) { return s != INVALID_SOCKET; }
inline void close_socket(Socket s) { closesocket(s); }
#else
class Job {};

class Child {
public:
    Child(const Command& command, Job&) {
        std::vector<std::string> args;
        for (const auto& arg : command.argv) args.push_back(arg.string());
        std::vector<char*> argv;
        for (auto& arg : args) argv.push_back(arg.data());
        argv.push_back(nullptr);
        const int log = open(command.log.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        if (log < 0) throw std::runtime_error("cannot open a log file");
        const pid_t parent = getpid();
        pid_ = fork();
        if (pid_ < 0) {
            close(log);
            throw std::runtime_error("cannot start a program");
        }
        if (pid_ == 0) {
            setpgid(0, 0);
#ifdef __linux__
            prctl(PR_SET_PDEATHSIG, SIGTERM);
            if (getppid() != parent) _exit(127);
#endif
            const int input = open("/dev/null", O_RDONLY);
            dup2(input, 0);
            dup2(log, 1);
            dup2(log, 2);
            if (!command.cwd.empty() && chdir(command.cwd.c_str()) != 0) _exit(127);
            for (const auto& [name, value] : command.env) setenv(name.c_str(), value.c_str(), 1);
            execvp(argv[0], argv.data());
            _exit(127);
        }
        close(log);
        (void)parent;
    }
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    ~Child() { stop(); }
    unsigned long pid() const { return static_cast<unsigned long>(pid_); }
    bool running() {
        if (exit_) return false;
        int status = 0;
        if (waitpid(pid_, &status, WNOHANG) != pid_) return true;
        exit_ = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
        return false;
    }
    std::optional<int> wait(std::chrono::milliseconds limit) {
        const auto end = std::chrono::steady_clock::now() + limit;
        while (running()) {
            if (std::chrono::steady_clock::now() >= end) return std::nullopt;
            std::this_thread::sleep_for(20ms);
        }
        return exit_;
    }
    void stop() {
        if (!running()) return;
        kill(-pid_, SIGTERM);
        if (!wait(3s)) {
            kill(-pid_, SIGKILL);
            wait(2s);
        }
    }

private:
    pid_t pid_ = -1;
    std::optional<int> exit_;
};

class Watched {
public:
    explicit Watched(unsigned long pid) : pid_(static_cast<pid_t>(pid)) {}
    bool running() const { return pid_ > 0 && kill(pid_, 0) == 0; }
    void stop() { if (running()) kill(pid_, SIGTERM); }

private:
    pid_t pid_;
};

class Network {};
using Socket = int;
inline bool valid(Socket s) { return s >= 0; }
inline void close_socket(Socket s) { close(s); }
#endif

// A port on an IPv4 address in host byte order: this computer only by default,
// or one of its private addresses when friends join.
inline sockaddr_in loopback(uint16_t port, uint32_t host = INADDR_LOOPBACK) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(host);
    address.sin_port = htons(port);
    return address;
}

// The path of this program, to start it again in another mode.
inline fs::path self_path() {
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path;
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) throw std::runtime_error("cannot find this program");
    return fs::canonical(path.c_str());
#else
    return fs::read_symlink("/proc/self/exe");
#endif
}

// True when something accepts connections on the port.
inline bool listening(uint16_t port, uint32_t host = INADDR_LOOPBACK) {
    const Socket s = socket(AF_INET, SOCK_STREAM, 0);
    if (!valid(s)) return false;
    const auto address = loopback(port, host);
    const bool ok = connect(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
    close_socket(s);
    return ok;
}

// True when the port is free to listen on.
inline bool port_free(uint16_t port, uint32_t host = INADDR_LOOPBACK) {
    const Socket s = socket(AF_INET, SOCK_STREAM, 0);
    if (!valid(s)) return false;
#ifdef _WIN32
    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof exclusive);
#else
    // As the servers do, so connections from the last run that linger in
    // TIME_WAIT do not count as the port being taken.
    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
#endif
    const auto address = loopback(port, host);
    const bool ok = bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
    close_socket(s);
    return ok;
}

}  // namespace sanctuary::play
