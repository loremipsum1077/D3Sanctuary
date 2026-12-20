#pragma once
#include <filesystem>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN  // Leaves out winsock.h, so winsock2.h can follow.
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

// Keep the file in place. The OS releases ownership even after a crash.
class InstanceLock {
#ifdef _WIN32
    HANDLE handle;
#else
    int fd;
#endif
public:
    InstanceLock(const InstanceLock&) = delete;
    InstanceLock& operator=(const InstanceLock&) = delete;

    explicit InstanceLock(const std::filesystem::path& path) {
#ifdef _WIN32
        handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                             nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (!owned() && GetLastError() != ERROR_SHARING_VIOLATION)
            throw std::runtime_error("lock");
#else
        fd = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd < 0) throw std::runtime_error("open");
        if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
            const int error = errno;
            close(fd);
            fd = -1;
            if (error != EWOULDBLOCK) throw std::runtime_error("lock");
        }
#endif
    }

    bool owned() const {
#ifdef _WIN32
        return handle != INVALID_HANDLE_VALUE;
#else
        return fd >= 0;
#endif
    }

    ~InstanceLock() {
        if (!owned()) return;
#ifdef _WIN32
        CloseHandle(handle);
#else
        close(fd);
#endif
    }
};
