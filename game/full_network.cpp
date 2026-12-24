// Address helpers for the recovered network code. No socket call exists here:
// those stay generated stubs, so this process cannot reach another machine.
#define _SSIZE_T_DEFINED  // The console headers below bring their own ssize_t.
#include <cstdio>
#include <cstdlib>
#include "NintendoSDK/Include/nn/nifm/nifm_Api.h"
#include "NintendoSDK/Include/nn/socket/socket_Api.h"

namespace nn::nifm {
// Report no interface. The caller then falls back to the loopback address.
Result GetCurrentPrimaryIpAddress(in_addr*) {
    Result result;
    static_assert(sizeof result == 4);
    const unsigned failure = 1;
    __builtin_memcpy(static_cast<void*>(&result), &failure, sizeof failure);
    return result;
}
}

namespace nn::socket {
uint32_t InetHtonl(uint32_t value) { return __builtin_bswap32(value); }
uint32_t InetNtohl(uint32_t value) { return __builtin_bswap32(value); }
uint16_t InetHtons(uint16_t value) { return __builtin_bswap16(value); }
uint16_t InetNtohs(uint16_t value) { return __builtin_bswap16(value); }
// Accept a dotted address only. Never look up a name.
int InetPton(int, const char* text, void* output) {
    unsigned char bytes[4];
    for (int i = 0; i < 4; ++i) {
        char* end = nullptr;
        if (*text < '0' || *text > '9') return 0;
        const unsigned long value = std::strtoul(text, &end, 10);
        if (value > 255 || *end != (i < 3 ? '.' : '\0')) return 0;
        bytes[i] = static_cast<unsigned char>(value);
        text = end + 1;
    }
    __builtin_memcpy(output, bytes, sizeof bytes);
    return 1;
}
}
