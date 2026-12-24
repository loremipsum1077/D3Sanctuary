// Unpacks blocks from the PS3 game's CPK archives, in the server's own process.
//
// It stands in for the console's unpacking job and gives the same bytes as tools/cpk.py and
// research/ppu/cold_jobs.py. It uses no library: the zlib format (RFC 1950 and 1951) is read
// here. Blocks can hold anything, so every read and write is checked. See README.md.
//
// For little-endian machines. An Unpacker has no shared state: use one per thread.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>

namespace unpack {

// The key that some blocks are scrambled with, read from EBOOT.ELF (C1.0.1.18488). 0 if the
// file can't be read or isn't a big-endian ELF. Never write the key down or log it.
inline std::uint64_t read_key(const char* elf) {
    std::ifstream file(elf, std::ios::binary);
    unsigned char head[6] = {}, bytes[8] = {};
    if (!file.read(reinterpret_cast<char*>(head), 6) || std::memcmp(head, "\x7f" "ELF\x02\x02", 6)) return 0;
    if (!file.seekg(0xE07550) || !file.read(reinterpret_cast<char*>(bytes), 8)) return 0;
    std::uint64_t key = 0;
    for (unsigned char byte : bytes) key = key << 8 | byte;
    return key;
}

class Unpacker {
public:
    // The most that one job may unpack to. Real jobs stay far below it.
    static constexpr std::size_t LIMIT = 32 * 1024 * 1024;

    // With key 0, a scrambled block is an error.
    explicit Unpacker(std::uint64_t key) : key(key) {
        std::uint8_t lengths[288];
        for (unsigned i = 0; i < 288; i++) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        fixed_symbols.build(lengths, 288, symbol_entry);
        std::memset(lengths, 5, 32);
        fixed_distances.build(lengths, 32, distance_entry);
        out.reserve(256 * 1024);
    }

    // Unpacks one job: blocks one after another, then zeros or nothing. Returns null, or what
    // is wrong with the input. The results below hold until the next run, and are empty after
    // an error.
    const char* run(const void* input, std::size_t size) {
        out.clear();
        count = 0;
        const char* error = all(static_cast<const std::uint8_t*>(input), size);
        if (error) {
            out.clear();
            count = 0;
        }
        return error;
    }
    const std::uint8_t* data() const { return out.data(); }
    std::size_t size() const { return out.size(); }
    unsigned blocks() const { return count; }

private:
    // What a code stands for: value << 16 | kind << 8 | extra bits << 4 | length of the code
    enum Kind : std::uint32_t { INVALID, LITERAL, COPY, END, LONG, NO_INPUT };
    static std::uint32_t entry(unsigned value, Kind kind, unsigned extra = 0) {
        return value << 16 | kind << 8 | extra << 4;
    }
    static std::uint32_t length_entry(unsigned symbol) { return entry(symbol, LITERAL); }
    static std::uint32_t symbol_entry(unsigned symbol) {
        if (symbol < 256) return entry(symbol, LITERAL);
        if (symbol == 256) return entry(0, END);
        if (symbol < 265) return entry(symbol - 254, COPY);
        if (symbol == 285) return entry(258, COPY);
        if (symbol > 285) return entry(0, INVALID);
        unsigned extra = (symbol - 261) / 4;
        return entry(3 + ((4 + (symbol - 261) % 4) << extra), COPY, extra);
    }
    static std::uint32_t distance_entry(unsigned symbol) {
        if (symbol < 4) return entry(symbol + 1, COPY);
        if (symbol > 29) return entry(0, INVALID);
        unsigned extra = symbol / 2 - 1;
        return entry(1 + ((2 + symbol % 2) << extra), COPY, extra);
    }

    struct Bits {
        const std::uint8_t *at, *end;
        std::uint64_t value = 0;
        unsigned count = 0;

        // Leaves at least 56 bits, or all that remain.
        void fill() {
            if (end - at >= 8) {
                std::uint64_t next;
                std::memcpy(&next, at, 8);
                value |= next << count;
                at += (63 - count) / 8;
                count |= 56;
            } else {
                while (count < 56 && at < end) {
                    value |= std::uint64_t(*at++) << count;
                    count += 8;
                }
            }
        }
        bool take(unsigned bits, unsigned& result) {
            if (bits > count) return false;
            result = unsigned(value & ((std::uint64_t(1) << bits) - 1));
            value >>= bits;
            count -= bits;
            return true;
        }
        // Drops the rest of the current byte and gives back whole bytes read ahead.
        void align() {
            at -= count / 8;
            value = 0;
            count = 0;
        }
    };

    // Codes of up to FAST bits are looked up at once, longer ones bit by bit.
    struct Codes {
        static constexpr unsigned FAST = 10;
        std::uint32_t fast[1 << FAST], sorted[288];
        std::uint16_t counts[16];

        // False if the lengths don't describe a proper set of codes. As in zlib, one single
        // code of one bit may stand alone, and there may be no codes at all.
        bool build(const std::uint8_t* lengths, unsigned total, std::uint32_t (*meaning)(unsigned)) {
            std::memset(counts, 0, sizeof counts);
            for (unsigned i = 0; i < total; i++) counts[lengths[i]]++;
            unsigned used = total - counts[0];
            counts[0] = 0;
            int left = 1;
            std::uint16_t place[16] = {};
            for (unsigned length = 1; length < 16; length++) {
                left = left * 2 - counts[length];
                if (left < 0) return false;
                place[length] = std::uint16_t(place[length - 1] + counts[length - 1]);
            }
            if (left && used && !(used == 1 && counts[1])) return false;
            for (unsigned i = 0; i < total; i++)
                if (lengths[i]) sorted[place[lengths[i]]++] = meaning(i) | lengths[i];

            std::memset(fast, 0, sizeof fast);
            unsigned code = 0;  // with its first bit lowest, as it is read
            for (unsigned i = 0; i < used; i++) {
                unsigned length = sorted[i] & 15;
                if (length <= FAST)
                    for (unsigned j = code; j < 1u << FAST; j += 1u << length) fast[j] = sorted[i];
                else
                    fast[code & ((1u << FAST) - 1)] = LONG << 8;
                unsigned bit = 1u << (length - 1);
                while (code & bit) {
                    code ^= bit;
                    bit >>= 1;
                }
                code |= bit;
            }
            return true;
        }
        // The next code's entry, with the code taken from bits. An INVALID one if no code fits,
        // and NO_INPUT if the input ends within the code.
        std::uint32_t next(Bits& bits) const {
            std::uint32_t found = fast[bits.value & ((1u << FAST) - 1)];
            if ((found >> 8 & 15) == LONG) found = search(bits.value);
            unsigned length = found & 15;
            if (std::max(length, 1u) > bits.count) return NO_INPUT << 8;
            bits.value >>= length;
            bits.count -= length;
            return found;
        }
        std::uint32_t search(std::uint64_t value) const {
            unsigned code = 0, first = 0, index = 0;
            for (unsigned length = 1; length < 16; length++, value >>= 1) {
                code |= unsigned(value & 1);
                if (code - first < counts[length]) return sorted[index + code - first];
                index += counts[length];
                first = (first + counts[length]) << 1;
                code <<= 1;
            }
            return 0;
        }
    };

    static constexpr const char* DAMAGED = "the block's data is damaged";
    static constexpr const char* CUT = "the block's data is cut short";  // the input ended too early

    const char* all(const std::uint8_t* input, std::size_t size) {
        std::size_t at = 0;
        while (size - at >= 6) {
            const std::uint8_t* head = input + at;
            std::size_t length = std::size_t(head[0]) << 8 | head[1] | std::size_t(head[2]) << 24 | std::size_t(head[3]) << 16;
            unsigned flags = head[4] << 8 | head[5];
            if (!flags && std::all_of(head, input + size, [](std::uint8_t byte) { return !byte; })) break;
            at += 6;
            std::size_t packed = flags & 0x7fff;
            if (!packed || packed > size - at) return "a block runs past the end of the input";
            // Deflate can't shrink data more than 1032 times, so check before making room.
            if (length > LIMIT - out.size() || length > packed * 1032) return "a block claims too much data";
            const std::uint8_t* block = input + at;
            if (flags >> 15) {
                if (!key) return "a block is scrambled and there is no key";
                block = unscramble(block, packed);
            }
            std::size_t start = out.size();
            out.resize(start + length);
            if (const char* error = inflate({block, block + packed}, out.data() + start, length)) return error;
            at += packed;
            count++;
        }
        return count ? nullptr : "there are no blocks";
    }

    // Each byte is mixed with the scrambled byte 8 places before it, and the first 8 with the key.
    const std::uint8_t* unscramble(const std::uint8_t* block, std::size_t size) {
        for (std::size_t i = 0; i < size && i < 8; i++) plain[i] = std::uint8_t(block[i] ^ key >> 8 * i);
        std::size_t i = 8;
        for (; i + 8 <= size; i += 8) {
            std::uint64_t now, before;
            std::memcpy(&now, block + i, 8);
            std::memcpy(&before, block + i - 8, 8);
            now ^= before;
            std::memcpy(plain + i, &now, 8);
        }
        for (; i < size; i++) plain[i] = std::uint8_t(block[i] ^ block[i - 8]);
        return plain;
    }

    // Fills exactly `size` bytes at `start`. The game's archives cut the last block of most
    // sectors at the sector's end, after its data but before the end code and checksum. So a
    // block may end early once it has given everything it claims.
    const char* inflate(const Bits& bits, std::uint8_t* start, std::size_t size) {
        std::uint8_t *to = start, *end = start + size;
        const char* error = stream(bits, start, to, end);
        if (error == CUT && to == end) return nullptr;
        return error;
    }

    const char* stream(Bits bits, const std::uint8_t* start, std::uint8_t*& to, std::uint8_t* end) {
        if (bits.end - bits.at < 2) return CUT;
        unsigned method = bits.at[0], flags = bits.at[1];
        if ((method & 15) != 8 || method >> 4 > 7 || (method << 8 | flags) % 31 || flags & 32)
            return "the block is not zlib data";
        bits.at += 2;
        for (unsigned last = 0; !last;) {
            unsigned type;
            bits.fill();
            if (!bits.take(1, last) || !bits.take(2, type)) return CUT;
            const char* error;
            if (type == 0) error = stored(bits, to, end);
            else if (type == 1) error = coded(bits, start, to, end, fixed_symbols, fixed_distances);
            else if (type == 3) error = DAMAGED;
            else if ((error = tables(bits)) == nullptr) error = coded(bits, start, to, end, symbols, distances);
            if (error) return error;
        }
        if (to != end) return "a block holds less data than it claims";
        bits.align();
        if (bits.end - bits.at < 4) return CUT;
        std::uint32_t sum = 0;
        for (int i = 0; i < 4; i++) sum = sum << 8 | bits.at[i];
        return sum == adler(start, std::size_t(end - start)) ? nullptr : "a block's checksum is wrong";
    }

    static const char* stored(Bits& bits, std::uint8_t*& to, std::uint8_t* end) {
        bits.align();
        if (bits.end - bits.at < 4) return CUT;
        unsigned length = bits.at[0] | bits.at[1] << 8, inverse = bits.at[2] | bits.at[3] << 8;
        bits.at += 4;
        if ((length ^ inverse) != 0xffff) return DAMAGED;
        std::size_t here = std::min<std::size_t>(length, std::size_t(bits.end - bits.at));
        if (here > std::size_t(end - to)) return "a block holds more data than it claims";
        if (here) std::memcpy(to, bits.at, here);
        bits.at += here;
        to += here;
        return here == length ? nullptr : CUT;
    }

    const char* tables(Bits& bits) {
        static constexpr std::uint8_t ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        unsigned literals, others, first;
        bits.fill();
        if (!bits.take(5, literals) || !bits.take(5, others) || !bits.take(4, first)) return CUT;
        literals += 257;
        others += 1;
        if (literals > 286 || others > 30) return DAMAGED;
        std::uint8_t lengths[286 + 30] = {};
        for (unsigned i = 0; i < first + 4; i++) {
            unsigned length;
            bits.fill();
            if (!bits.take(3, length)) return CUT;
            lengths[ORDER[i]] = std::uint8_t(length);
        }
        // This set may not be incomplete, not even with one code.
        unsigned space = 0;
        for (unsigned i = 0; i < 19; i++)
            if (lengths[i]) space += 128u >> lengths[i];
        if (space != 128 || !symbols.build(lengths, 19, length_entry)) return DAMAGED;

        for (unsigned at = 0; at < literals + others;) {
            bits.fill();
            std::uint32_t found = symbols.next(bits);
            if ((found >> 8 & 15) != LITERAL) return CUT;  // every code is in use, so none is invalid
            unsigned symbol = found >> 16, repeat = 0, value = 0;
            if (symbol < 16) {
                lengths[at++] = std::uint8_t(symbol);
                continue;
            }
            if (!bits.take(symbol == 16 ? 2 : symbol == 17 ? 3 : 7, repeat)) return CUT;
            if (symbol == 16) {
                if (!at) return DAMAGED;
                value = lengths[at - 1];
            }
            repeat += symbol == 18 ? 11 : 3;
            if (repeat > literals + others - at) return DAMAGED;
            std::memset(lengths + at, int(value), repeat);
            at += repeat;
        }
        // A block that can't end is damaged.
        if (!lengths[256] || !symbols.build(lengths, literals, symbol_entry)
            || !distances.build(lengths + literals, others, distance_entry)) return DAMAGED;
        return nullptr;
    }

    static const char* coded(Bits& input, const std::uint8_t* start, std::uint8_t*& output, std::uint8_t* end,
                             const Codes& symbols, const Codes& distances) {
        Bits bits = input;  // copies, so that they can stay in registers
        std::uint8_t* to = output;
        const char* error = nullptr;
        for (;;) {
            if (bits.count < 48) bits.fill();  // enough for a length and a distance
            std::uint32_t found = symbols.next(bits);
            unsigned kind = found >> 8 & 15;
            if (kind == LITERAL) {
                if (to == end) {
                    error = "a block holds more data than it claims";
                    break;
                }
                *to++ = std::uint8_t(found >> 16);
                continue;
            }
            if (kind == END) break;
            unsigned length, distance;
            if ((error = copy_part(bits, found, length)) != nullptr) break;
            if ((error = copy_part(bits, distances.next(bits), distance)) != nullptr) break;
            if (distance > std::size_t(to - start)) {
                error = "a block refers to data before its start";
                break;
            }
            if (length > std::size_t(end - to)) {
                error = "a block holds more data than it claims";
                break;
            }
            const std::uint8_t* from = to - distance;
            if (distance >= 8 && std::size_t(end - to) >= length + 8) {
                for (unsigned i = 0; i < length; i += 8) std::memcpy(to + i, from + i, 8);
            } else {
                for (unsigned i = 0; i < length; i++) to[i] = from[i];
            }
            to += length;
        }
        input = bits;
        output = to;
        return error;
    }

    // The length or distance that an entry stands for, with its extra bits.
    static const char* copy_part(Bits& bits, std::uint32_t found, unsigned& result) {
        unsigned kind = found >> 8 & 15;
        if (kind != COPY) return kind == NO_INPUT ? CUT : DAMAGED;
        if (!bits.take(found >> 4 & 15, result)) return CUT;
        result += found >> 16;
        return nullptr;
    }

    static std::uint32_t adler(const std::uint8_t* data, std::size_t size) {
        std::uint32_t a = 1, b = 0;
        while (size) {
            std::size_t part = std::min<std::size_t>(size, 5552);  // the most that can't overflow
            for (std::size_t i = 0; i < part; i++) b += a += data[i];
            a %= 65521;
            b %= 65521;
            data += part;
            size -= part;
        }
        return b << 16 | a;
    }

    std::uint64_t key;
    std::vector<std::uint8_t> out;
    unsigned count = 0;
    Codes fixed_symbols, fixed_distances, symbols, distances;
    std::uint8_t plain[0x8000];
};

}  // namespace unpack
