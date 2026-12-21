#pragma once
// Addresses that friends may use to reach a host: the private ranges of a home
// network and of private overlay networks such as Tailscale. Real Blizzard
// servers are never on them, so allowing one of them keeps the client away
// from the live service. Header only and free of system headers, so the client
// guard and the launcher can share it.
#include <cstdint>
#include <string>

namespace sanctuary::address {

// Dotted IPv4 text, such as 192.168.1.20, in host byte order. Nothing else.
inline bool parse_ipv4(const std::string& text, uint32_t& out) {
    uint32_t value = 0;
    size_t at = 0;
    for (int part = 0; part < 4; ++part) {
        if (at >= text.size() || text[at] < '0' || text[at] > '9') return false;
        uint32_t number = 0;
        const size_t start = at;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
            number = number * 10 + static_cast<uint32_t>(text[at] - '0');
            if (number > 255 || at - start >= 3) return false;
            ++at;
        }
        if (at - start > 1 && text[start] == '0') return false;  // No octal-looking parts.
        value = value << 8 | number;
        if (part < 3) {
            if (at >= text.size() || text[at] != '.') return false;
            ++at;
        }
    }
    if (at != text.size()) return false;
    out = value;
    return true;
}

inline std::string format_ipv4(uint32_t value) {
    return std::to_string(value >> 24) + "." + std::to_string(value >> 16 & 255) + "." +
           std::to_string(value >> 8 & 255) + "." + std::to_string(value & 255);
}

// 10/8, 172.16/12 and 192.168/16 (home networks) and 100.64/10 (shared address
// space, which overlay networks such as Tailscale use).
inline bool is_private(uint32_t value) {
    return (value >> 24) == 10 || (value >> 20) == (172u << 4 | 1) || (value >> 16) == (192u << 8 | 168) ||
           (value >> 22) == (100u << 2 | 1);
}

inline bool is_loopback(uint32_t value) { return (value >> 24) == 127; }

// Text that names a private IPv4 address a friend's client may connect to.
inline bool private_host(const std::string& text, uint32_t& out) {
    return parse_ipv4(text, out) && is_private(out);
}

}  // namespace sanctuary::address
