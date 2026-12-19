#include "timer_host.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string_view>

namespace {
// The recovered tracking list is process-global. Run one world at a time.
SGame* current = nullptr;
HostHeap tracker_heap;

XMemoryAllocatorInterface& allocator(XMemoryAllocatorInterface* owner) {
    if (owner) return *owner;
    return tracker_heap;
}
} // namespace

void* XMemoryAllocatorInterface::MemAllocTracked(size_t bytes, size_t alignment, BOOL clear,
                                                const char*, uint32) {
    return MemAlloc(bytes, alignment, clear);
}

HostHeap::~HostHeap() {
    // Recover raw blocks if the recovered initialization path threw midway.
    for (const auto& [ptr, block] : live)
        ::operator delete(ptr, std::align_val_t(block.alignment));
}

void* HostHeap::MemAlloc(size_t bytes, size_t alignment, BOOL clear) {
    if (!alignment || (alignment & (alignment - 1))) throw std::invalid_argument("alignment");
    alignment = std::max(alignment, alignof(std::max_align_t));
    void* p = ::operator new(bytes, std::align_val_t(alignment));
    try {
        live.emplace(p, Block{bytes, alignment});
    } catch (...) {
        ::operator delete(p, std::align_val_t(alignment));
        throw;
    }
    if (clear) std::memset(p, 0, bytes);
    return p;
}

void HostHeap::MemFree(void* p) {
    if (!p) return;
    const Block block = live.at(p);
    live.erase(p);
    ::operator delete(p, std::align_val_t(block.alignment));
}

void* HostHeap::MemResize(void* p, size_t bytes, size_t alignment) {
    if (!p) return MemAlloc(bytes, alignment, FALSE);
    const size_t keep = std::min(bytes, live.at(p).size);
    void* replacement = MemAlloc(bytes, alignment, FALSE);
    std::memcpy(replacement, p, keep);
    MemFree(p);
    return replacement;
}

void* SigmaMemoryNew(size_t bytes, size_t alignment, XMemoryAllocatorInterface* owner, BOOL clear) {
    return allocator(owner).MemAlloc(bytes, alignment, clear);
}
void SigmaMemoryFree(void* p, XMemoryAllocatorInterface* owner) {
    allocator(owner).MemFree(p);
}
void* SigmaMemoryResize(void* p, XMemoryAllocatorInterface* owner, size_t bytes, size_t alignment) {
    return allocator(owner).MemResize(p, bytes, alignment);
}
void SigmaMemoryClear(void* p, size_t bytes) { std::memset(p, 0, bytes); }

// Only the tracking label uses these services. Timer IDs are opaque to callers.
size_t Blizzard::String::Copy(char* dest, const char* src, size_t capacity) {
    const auto length = std::strlen(src);
    if (length >= capacity) throw std::length_error("array label");
    std::memcpy(dest, src, length + 1);
    return length;
}
template<> uint32 XHashKey<LPCSTR>(LPCSTR name) {
    return static_cast<uint32>(std::hash<std::string_view>{}(name));
}
void DisplayInternalError(LPCSTR, LPCSTR, int32, ErrorCode) {
    throw std::logic_error("recovered assertion");
}
void ExitProgram(ErrorCode) { throw std::logic_error("recovered exit"); }

SGame& SGameManager::GameGet() {
    if (!current) throw std::logic_error("no timer context");
    return *current;
}
uint32 GameGetServerTime() { return SGameManager::GameGet().tick; }

ActorCommonData* ACDTryToGet(ACDID id) {
    auto& owners = SGameManager::GameGet().owners;
    auto it = owners.find(id);
    return it == owners.end() ? nullptr : &it->second;
}
ActorCommonData& ACDGet(ACDID id) { return SGameManager::GameGet().owners.at(id); }
Actor* ActorTryToGet(ActorID id) {
    auto& actors = SGameManager::GameGet().actors;
    auto it = actors.find(id);
    return it == actors.end() ? nullptr : &it->second;
}
Actor* ActorGet(ActorID id) { return &SGameManager::GameGet().actors.at(id); }

TimerSession::TimerSession() {
    if (current) throw std::logic_error("nested timer context");
    game.ptMemoryInterface = &heap;
    current = &game;
    try {
        DataArrayTrackerInit();
        TimersInitializeForGame();
    } catch (...) {
        if (gptTrackedDAList) DataArrayTrackerDispose();
        current = nullptr;
        throw;
    }
}
TimerSession::~TimerSession() {
    TimersDisposeForGame();
    DataArrayTrackerDispose();
    current = nullptr;
    if (game.ptTimersGlobals || heap.outstanding() || tracker_heap.outstanding())
        std::terminate();
}
void TimerSession::advance(uint32 tick) {
    if (tick <= game.tick) throw std::logic_error("non-increasing tick");
    game.tick = tick;
    GameTimersUpdate();
}
