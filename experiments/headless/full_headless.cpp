// Services that a dedicated server does not have. Add one only after the boot
// reaches it. Everything else stays a generated stub that stops the process.
#include "X/Sigma/DataStructures/XMemoryAllocatorInterface.h"

// Defaults of the heap interface. The recovered heaps override what they use.
void* XMemoryAllocatorInterface::MemAllocTracked(size_t size, size_t align, BOOL clear, const char*, uint32) {
    return MemAlloc(size, align, clear);
}
void XBaseHeap::Dump() {}
size_t XBaseHeap::GetHeapSize() const { return 0; }
size_t XBaseHeap::GetUsedSize() const { return 0; }

#include "NintendoSDK/Include/nn/ldn/ldn_Ipv4Address.h"
namespace nn::ldn {
// Static constants in many units call this before main.
Ipv4Address MakeIpv4Address(Bit8 a, Bit8 b, Bit8 c, Bit8 d) {
    Ipv4Address address;
    static_assert(sizeof address == 4);
    const uint32_t value = uint32_t(a) << 24 | uint32_t(b) << 16 | uint32_t(c) << 8 | d;
    __builtin_memcpy(&address, &value, sizeof value);
    return address;
}
}
