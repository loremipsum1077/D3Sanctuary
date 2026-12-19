// Minimal protobuf wire-format reader and writer.
//
// Just enough of the encoding to parse and build the Battle.net "bgs" RPC
// header and the connection/login message bodies the PC client exchanges. No
// external protobuf library and no generated code: the message shapes are
// described in our own structs (see bgs.hpp), and this file only knows the wire
// encoding (varints, length-delimited fields, fixed32/64).
//
// This contains no game data and no third-party code.
#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace bgs {

enum class WireType { Varint = 0, Fixed64 = 1, Bytes = 2, Fixed32 = 5 };

// Reads protobuf fields out of a byte buffer. Throws std::runtime_error on a
// malformed or truncated buffer so callers can reject bad input cleanly.
class ProtoReader {
public:
    ProtoReader(const uint8_t *data, size_t size) : p_(data), end_(data + size) {}
    explicit ProtoReader(const std::vector<uint8_t> &v)
        : p_(v.data()), end_(v.data() + v.size()) {}

    bool done() const { return p_ >= end_; }

    // Reads the next field's tag. Returns the field number; `type` gets the wire
    // type. Only call when !done().
    uint32_t tag(WireType &type) {
        uint64_t t = varint();
        type = static_cast<WireType>(t & 0x7);
        return static_cast<uint32_t>(t >> 3);
    }

    uint64_t varint() {
        uint64_t result = 0;
        int shift = 0;
        while (true) {
            if (p_ >= end_) throw std::runtime_error("proto: truncated varint");
            uint8_t b = *p_++;
            result |= static_cast<uint64_t>(b & 0x7f) << shift;
            if (!(b & 0x80)) break;
            shift += 7;
            if (shift > 63) throw std::runtime_error("proto: varint too long");
        }
        return result;
    }

    uint32_t fixed32() {
        if (end_ - p_ < 4) throw std::runtime_error("proto: truncated fixed32");
        uint32_t v = static_cast<uint32_t>(p_[0]) | (static_cast<uint32_t>(p_[1]) << 8) |
                     (static_cast<uint32_t>(p_[2]) << 16) |
                     (static_cast<uint32_t>(p_[3]) << 24);
        p_ += 4;
        return v;
    }

    uint64_t fixed64() {
        if (end_ - p_ < 8) throw std::runtime_error("proto: truncated fixed64");
        uint64_t v = 0;
        for (int i = 0; i < 8; i++) v |= static_cast<uint64_t>(p_[i]) << (8 * i);
        p_ += 8;
        return v;
    }

    std::vector<uint8_t> bytes() {
        uint64_t n = varint();
        if (static_cast<uint64_t>(end_ - p_) < n)
            throw std::runtime_error("proto: truncated length-delimited field");
        std::vector<uint8_t> out(p_, p_ + n);
        p_ += n;
        return out;
    }

    std::string str() {
        std::vector<uint8_t> b = bytes();
        return std::string(b.begin(), b.end());
    }

    // Skips a field of the given wire type (for fields we do not model).
    void skip(WireType type) {
        switch (type) {
            case WireType::Varint: varint(); break;
            case WireType::Fixed64: fixed64(); break;
            case WireType::Fixed32: fixed32(); break;
            case WireType::Bytes: bytes(); break;
            default: throw std::runtime_error("proto: unknown wire type");
        }
    }

private:
    const uint8_t *p_;
    const uint8_t *end_;
};

// Builds a protobuf message into a byte buffer.
class ProtoWriter {
public:
    void varint_field(uint32_t field, uint64_t value) {
        key(field, WireType::Varint);
        put_varint(value);
    }
    void fixed32_field(uint32_t field, uint32_t value) {
        key(field, WireType::Fixed32);
        for (int i = 0; i < 4; i++) buf_.push_back((value >> (8 * i)) & 0xff);
    }
    void fixed64_field(uint32_t field, uint64_t value) {
        key(field, WireType::Fixed64);
        for (int i = 0; i < 8; i++) buf_.push_back((value >> (8 * i)) & 0xff);
    }
    void bytes_field(uint32_t field, const uint8_t *data, size_t n) {
        key(field, WireType::Bytes);
        put_varint(n);
        buf_.insert(buf_.end(), data, data + n);
    }
    void bytes_field(uint32_t field, const std::vector<uint8_t> &v) {
        bytes_field(field, v.data(), v.size());
    }
    void string_field(uint32_t field, const std::string &s) {
        bytes_field(field, reinterpret_cast<const uint8_t *>(s.data()), s.size());
    }
    // Embeds an already-serialized sub-message as a length-delimited field.
    void message_field(uint32_t field, const std::vector<uint8_t> &msg) {
        bytes_field(field, msg);
    }

    const std::vector<uint8_t> &data() const { return buf_; }
    std::vector<uint8_t> take() { return std::move(buf_); }

private:
    void key(uint32_t field, WireType type) {
        put_varint((static_cast<uint64_t>(field) << 3) | static_cast<uint64_t>(type));
    }
    void put_varint(uint64_t v) {
        while (v >= 0x80) {
            buf_.push_back(static_cast<uint8_t>(v) | 0x80);
            v >>= 7;
        }
        buf_.push_back(static_cast<uint8_t>(v));
    }
    std::vector<uint8_t> buf_;
};

} // namespace bgs
