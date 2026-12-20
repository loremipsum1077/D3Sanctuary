// Thread, lock, event and memory services for the full server executable.
// Objects live inside the recovered storage, so sizes stay as compiled.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include "BlizzardCore/Include/Blizzard/Lock.h"
#include "BlizzardCore/Include/Blizzard/Thread.h"
#include "NintendoSDK/Include/nn/nn_Result.h"
#include "NintendoSDK/Include/nn/os/os_DebugTypes.h"
#include "NintendoSDK/Include/nn/os/os_EventCommon.h"
#include "NintendoSDK/Include/nn/os/os_SemaphoreTypes.h"
#include "NintendoSDK/Include/nn/os/os_ThreadTypes.h"
#include "clock_types.inc"
#include "full_stubs.hpp"

namespace {
nn::Result outcome(bool ok) {
    const uint32_t value = ok ? 0 : 1;
    nn::Result out;
    static_assert(sizeof out == sizeof value);
    std::memcpy(&out, &value, sizeof value);
    return out;
}

// A recursive lock small enough for both console mutex types.
struct Recursive {
    SRWLOCK lock;
    DWORD owner;
    uint32_t depth;
    uint32_t recursive;

    bool enter(bool wait) {
        const DWORD self = GetCurrentThreadId();
        if (recursive && ReadNoFence(reinterpret_cast<volatile LONG*>(&owner)) == static_cast<LONG>(self)) {
            ++depth;
            return true;
        }
        if (wait) AcquireSRWLockExclusive(&lock);
        else if (!TryAcquireSRWLockExclusive(&lock)) return false;
        WriteNoFence(reinterpret_cast<volatile LONG*>(&owner), static_cast<LONG>(self));
        depth = 1;
        return true;
    }
    void leave() {
        if (--depth) return;
        WriteNoFence(reinterpret_cast<volatile LONG*>(&owner), 0);
        ReleaseSRWLockExclusive(&lock);
    }
};

template <typename T, typename Storage>
T& in(Storage* storage) {
    static_assert(sizeof(T) <= sizeof(Storage) && std::is_trivial_v<T>);
    return *reinterpret_cast<T*>(storage);
}

// Wait until take() succeeds. Return false when the deadline passes.
template <typename Take>
bool wait_for(volatile LONG& word, int64_t nanoseconds, Take take) {
    const ULONGLONG start = GetTickCount64();
    const ULONGLONG limit = nanoseconds < 0 ? ULLONG_MAX : static_cast<ULONGLONG>((nanoseconds + 999999) / 1000000);
    for (;;) {
        LONG observed = word;
        if (take(observed)) return true;
        const ULONGLONG spent = GetTickCount64() - start;
        if (spent >= limit) return false;
        const ULONGLONG left = limit - spent;
        WaitOnAddress(&word, &observed, sizeof observed,
                      limit == ULLONG_MAX ? INFINITE : static_cast<DWORD>(std::min<ULONGLONG>(left, 1000000)));
    }
}

struct Event {
    volatile LONG signaled;
    uint32_t automatic;
    bool wait(int64_t nanoseconds) {
        return wait_for(signaled, nanoseconds, [this](LONG& observed) {
            if (!observed) return false;
            return !automatic || InterlockedCompareExchange(&signaled, 0, 1) == 1;
        });
    }
};

struct Count {
    volatile LONG value;
    LONG maximum;
    bool wait(int64_t nanoseconds) {
        return wait_for(value, nanoseconds, [this](LONG& observed) {
            while (observed > 0) {
                const LONG seen = InterlockedCompareExchange(&value, observed - 1, observed);
                if (seen == observed) return true;
                observed = seen;
            }
            return false;
        });
    }
    void post() {
        if (InterlockedIncrement(&value) > maximum) stop_process();
        WakeByAddressSingle(const_cast<LONG*>(&value));
    }
};

struct Thread {
    HANDLE handle;
    void (*run)(void*);
    void* argument;
};

thread_local nn::os::ThreadType* current_thread = nullptr;

DWORD WINAPI start(void* parameter) {
    current_thread = static_cast<nn::os::ThreadType*>(parameter);
    auto& thread = in<Thread>(current_thread);
    thread.run(thread.argument);
    return 0;
}
}  // namespace

namespace nn::os {
void InitializeMutex(MutexType* mutex, bool recursive, int) {
    in<Recursive>(mutex) = {SRWLOCK_INIT, 0, 0, recursive};
}
void FinalizeMutex(MutexType*) {}
void LockMutex(MutexType* mutex) { in<Recursive>(mutex).enter(true); }
bool TryLockMutex(MutexType* mutex) { return in<Recursive>(mutex).enter(false); }
void UnlockMutex(MutexType* mutex) { in<Recursive>(mutex).leave(); }

void InitializeLightEvent(LightEventType* event, bool signaled, EventClearMode mode) {
    auto& state = in<Event>(event);
    state.signaled = signaled;
    state.automatic = mode == EventClearMode_AutoClear;
}
void FinalizeLightEvent(LightEventType*) {}
void SignalLightEvent(LightEventType* event) {
    auto& state = in<Event>(event);
    InterlockedExchange(&state.signaled, 1);
    WakeByAddressAll(const_cast<LONG*>(&state.signaled));
}
void WaitLightEvent(LightEventType* event) { in<Event>(event).wait(-1); }
bool TimedWaitLightEvent(LightEventType* event, TimeSpan timeout) {
    return in<Event>(event).wait(std::max<int64_t>(timeout.GetNanoSeconds(), 0));
}

void InitializeSemaphore(SemaphoreType* semaphore, int initial, int maximum) {
    auto& count = in<Count>(semaphore);
    count.value = initial;
    count.maximum = maximum;
}
void FinalizeSemaphore(SemaphoreType*) {}
void AcquireSemaphore(SemaphoreType* semaphore) { in<Count>(semaphore).wait(-1); }
bool TimedAcquireSemaphore(SemaphoreType* semaphore, TimeSpan timeout) {
    return in<Count>(semaphore).wait(std::max<int64_t>(timeout.GetNanoSeconds(), 0));
}
void ReleaseSemaphore(SemaphoreType* semaphore) { in<Count>(semaphore).post(); }

// Windows owns the stack. Unoptimized x64 frames need more than the console size.
Result CreateThread(ThreadType* thread, void (*function)(void*), void* argument, void*, size_t stack, int) {
    auto& state = in<Thread>(thread);
    state = {nullptr, function, argument};
    state.handle = ::CreateThread(nullptr, std::max<size_t>(stack * 4, 4 << 20), start, thread,
                                  CREATE_SUSPENDED | STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    return outcome(state.handle != nullptr);
}
void StartThread(ThreadType* thread) { ResumeThread(in<Thread>(thread).handle); }
void WaitThread(ThreadType* thread) { WaitForSingleObject(in<Thread>(thread).handle, INFINITE); }
void DestroyThread(ThreadType* thread) {
    auto& state = in<Thread>(thread);
    if (state.handle) {
        WaitForSingleObject(state.handle, INFINITE);
        CloseHandle(state.handle);
    }
    state.handle = nullptr;
}
ThreadType* GetCurrentThread() {
    if (!current_thread) {
        thread_local ThreadType adopted{};
        current_thread = &adopted;
    }
    return current_thread;
}
// Windows schedules these threads. Core masks and priorities describe the console.
int ChangeThreadPriority(ThreadType*, int) { return 0; }
void SetThreadCoreMask(ThreadType*, int, uint64_t) {}
void SetThreadName(ThreadType*, const char*) {}

Result AllocateTlsSlot(TlsSlot* slot, void (*destructor)(uintptr_t)) {
    const DWORD index = FlsAlloc(reinterpret_cast<PFLS_CALLBACK_FUNCTION>(destructor));
    static_assert(sizeof *slot == sizeof index);
    std::memcpy(slot, &index, sizeof index);
    return outcome(index != FLS_OUT_OF_INDEXES);
}
void FreeTlsSlot(TlsSlot slot) { FlsFree(*reinterpret_cast<DWORD*>(&slot)); }
uintptr_t GetTlsValue(TlsSlot slot) {
    return reinterpret_cast<uintptr_t>(FlsGetValue(*reinterpret_cast<DWORD*>(&slot)));
}
void SetTlsValue(TlsSlot slot, uintptr_t value) {
    FlsSetValue(*reinterpret_cast<DWORD*>(&slot), reinterpret_cast<void*>(value));
}

// Reserve and commit separately, as the recovered heaps expect. Windows backs
// a committed page only when it is first used.
Result AllocateAddressRegion(uintptr_t* address, size_t size) {
    *address = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_READWRITE));
    return outcome(*address != 0);
}
Result AllocateMemoryPages(uintptr_t address, size_t size) {
    return outcome(VirtualAlloc(reinterpret_cast<void*>(address), size, MEM_COMMIT, PAGE_READWRITE) != nullptr);
}
Result FreeMemoryPages(uintptr_t address, size_t size) {
    return outcome(VirtualFree(reinterpret_cast<void*>(address), size, MEM_DECOMMIT));
}
Result FreeAddressRegion(uintptr_t address) {
    return outcome(VirtualFree(reinterpret_cast<void*>(address), 0, MEM_RELEASE));
}
void QueryMemoryInfo(MemoryInfo* info) {
    *info = {};
    MEMORYSTATUSEX status{sizeof status};
    if (GlobalMemoryStatusEx(&status)) info->totalAvailableMemorySize = status.ullAvailPhys;
}
}  // namespace nn::os

// musl entry points used by blz and Domino. Both reserve 32 bytes or more.
extern "C" {
int pthread_mutexattr_init(uint32_t* attributes) { attributes[0] = 0; return 0; }
int pthread_mutexattr_settype(uint32_t* attributes, int type) { attributes[0] = type; return 0; }
int pthread_mutexattr_destroy(uint32_t*) { return 0; }
int pthread_mutex_init(Recursive* mutex, const uint32_t* attributes) {
    *mutex = {SRWLOCK_INIT, 0, 0, attributes && attributes[0] == 1};
    return 0;
}
int pthread_mutex_destroy(Recursive*) { return 0; }
int pthread_mutex_lock(Recursive* mutex) { mutex->enter(true); return 0; }
int pthread_mutex_unlock(Recursive* mutex) { mutex->leave(); return 0; }
int sem_init(Count* count, int, unsigned initial) {
    count->value = static_cast<LONG>(initial);
    count->maximum = LONG_MAX;
    return 0;
}
int sem_destroy(Count*) { return 0; }
int sem_post(Count* count) { count->post(); return 0; }
}
