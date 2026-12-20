#pragma once
#include "X/Sigma/DataStructures/XMemoryAllocatorInterface.h"
#include <map>

class HostHeap final : public XMemoryAllocatorInterface {
    struct Block { size_t size, alignment; };
    std::map<void*, Block> live;
public:
    HostHeap() = default;
    HostHeap(const HostHeap&) = delete;
    HostHeap& operator=(const HostHeap&) = delete;
    ~HostHeap() override;
    void* MemAlloc(size_t, size_t, BOOL) override;
    void MemFree(void*) override;
    void* MemResize(void*, size_t, size_t) override;
    BOOL ContainsMem(void* ptr) override { return live.count(ptr) != 0; }
    void PrintUsage() override {}
    size_t outstanding() const { return live.size(); }
};
size_t tracker_allocations();
