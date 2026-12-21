#pragma once
// Rift scores the game server posts. The console client sent them on to the
// leaderboard service itself; the PC client has no such message, so the
// gateway keeps them for the login server's leaderboards.
//
// The server sends CompressedPostScore (data 1) as console message 527. When
// data starts with a zero byte, CompressedMetadata (uncompressed_size 1, data 2,
// a zlib stream) follows it; otherwise data is the PostScore itself:
// category_id 1, scope_id 2, game_account_id 3, score 4 fixed64, timestamp 5
// fixed64, metadata 6, partition_id 8.
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

namespace sanctuary::gateway::scores {

constexpr int kPostScore = 527;
constexpr size_t kMaxSize = 1u << 20;

// A small inflate (RFC 1950 and 1951) for these messages, so the gateway needs
// no compression library. Throws std::runtime_error on bad input.
class Inflater {
public:
    static std::string zlib(const std::string& input, size_t limit = kMaxSize) {
        if (input.size() < 2) throw std::runtime_error("zlib stream too short");
        const auto cmf = static_cast<uint8_t>(input[0]), flg = static_cast<uint8_t>(input[1]);
        if ((cmf & 0x0f) != 8 || ((cmf << 8) | flg) % 31 != 0 || (flg & 0x20))
            throw std::runtime_error("not a zlib stream");
        Inflater in(input, 2, limit);
        in.run();
        return in.out_;
    }

private:
    struct Huffman {
        uint16_t count[16] = {};
        uint16_t symbol[320] = {};
    };

    Inflater(const std::string& input, size_t start, size_t limit) : in_(input), pos_(start), limit_(limit) {}

    int bit() {
        if (!left_) {
            if (pos_ >= in_.size()) throw std::runtime_error("zlib stream cut short");
            byte_ = static_cast<uint8_t>(in_[pos_++]);
            left_ = 8;
        }
        const int b = byte_ & 1;
        byte_ >>= 1;
        --left_;
        return b;
    }

    int bits(int n) {
        int value = 0;
        for (int i = 0; i < n; ++i) value |= bit() << i;
        return value;
    }

    static void build(Huffman& h, const uint8_t* lengths, int n) {
        for (auto& c : h.count) c = 0;
        for (int i = 0; i < n; ++i) ++h.count[lengths[i]];
        h.count[0] = 0;
        int left = 1;
        for (int len = 1; len < 16; ++len) {
            left <<= 1;
            left -= h.count[len];
            if (left < 0) throw std::runtime_error("bad code lengths");
        }
        uint16_t offs[16] = {};
        for (int len = 1; len < 15; ++len) offs[len + 1] = static_cast<uint16_t>(offs[len] + h.count[len]);
        for (int i = 0; i < n; ++i)
            if (lengths[i]) h.symbol[offs[lengths[i]]++] = static_cast<uint16_t>(i);
    }

    int decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= bit();
            const int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        throw std::runtime_error("bad code");
    }

    void put(char c) {
        if (out_.size() >= limit_) throw std::runtime_error("inflated data too large");
        out_.push_back(c);
    }

    void stored() {
        left_ = 0;  // Skip to the next byte.
        if (pos_ + 4 > in_.size()) throw std::runtime_error("zlib stream cut short");
        const unsigned len = static_cast<uint8_t>(in_[pos_]) | (static_cast<uint8_t>(in_[pos_ + 1]) << 8);
        const unsigned nlen = static_cast<uint8_t>(in_[pos_ + 2]) | (static_cast<uint8_t>(in_[pos_ + 3]) << 8);
        pos_ += 4;
        if (len != (~nlen & 0xffff)) throw std::runtime_error("bad stored block");
        if (pos_ + len > in_.size()) throw std::runtime_error("zlib stream cut short");
        for (unsigned i = 0; i < len; ++i) put(in_[pos_++]);
    }

    void codes(const Huffman& lit, const Huffman& dist) {
        static const uint16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
                                           31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const uint8_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const uint16_t dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                           193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static const uint8_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int symbol = decode(lit);
            if (symbol < 256) {
                put(static_cast<char>(symbol));
            } else if (symbol == 256) {
                return;
            } else {
                symbol -= 257;
                if (symbol >= 29) throw std::runtime_error("bad length code");
                const int len = lbase[symbol] + bits(lext[symbol]);
                const int d = decode(dist);
                if (d >= 30) throw std::runtime_error("bad distance code");
                const size_t distance = static_cast<size_t>(dbase[d] + bits(dext[d]));
                if (distance > out_.size()) throw std::runtime_error("distance too far back");
                for (int i = 0; i < len; ++i) put(out_[out_.size() - distance]);
            }
        }
    }

    void fixed() {
        uint8_t lengths[288];
        int i = 0;
        for (; i < 144; ++i) lengths[i] = 8;
        for (; i < 256; ++i) lengths[i] = 9;
        for (; i < 280; ++i) lengths[i] = 7;
        for (; i < 288; ++i) lengths[i] = 8;
        Huffman lit, dist;
        build(lit, lengths, 288);
        for (i = 0; i < 30; ++i) lengths[i] = 5;
        build(dist, lengths, 30);
        codes(lit, dist);
    }

    void dynamic() {
        static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (nlen > 286 || ndist > 30) throw std::runtime_error("bad dynamic block");
        uint8_t lengths[320] = {};
        for (int i = 0; i < ncode; ++i) lengths[order[i]] = static_cast<uint8_t>(bits(3));
        Huffman lencode;
        build(lencode, lengths, 19);
        int index = 0;
        while (index < nlen + ndist) {
            int symbol = decode(lencode);
            if (symbol < 16) {
                lengths[index++] = static_cast<uint8_t>(symbol);
                continue;
            }
            uint8_t len = 0;
            int repeat;
            if (symbol == 16) {
                if (!index) throw std::runtime_error("repeat with no first length");
                len = lengths[index - 1];
                repeat = 3 + bits(2);
            } else if (symbol == 17) {
                repeat = 3 + bits(3);
            } else {
                repeat = 11 + bits(7);
            }
            if (index + repeat > nlen + ndist) throw std::runtime_error("too many lengths");
            while (repeat--) lengths[index++] = len;
        }
        if (!lengths[256]) throw std::runtime_error("no end-of-block code");
        Huffman lit, dist;
        build(lit, lengths, nlen);
        build(dist, lengths + nlen, ndist);
        codes(lit, dist);
    }

    void run() {
        int last;
        do {
            last = bit();
            const int type = bits(2);
            if (type == 0) stored();
            else if (type == 1) fixed();
            else if (type == 2) dynamic();
            else throw std::runtime_error("bad block type");
        } while (!last);
    }

    const std::string& in_;
    size_t pos_;
    size_t limit_;
    uint8_t byte_ = 0;
    int left_ = 0;
    std::string out_;
};

// Just enough protobuf reading for these two messages.
class Fields {
public:
    explicit Fields(const std::string& data) : data_(data) {}
    bool done() const { return pos_ >= data_.size(); }
    uint64_t varint() {
        uint64_t value = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (pos_ >= data_.size()) throw std::runtime_error("message cut short");
            const auto b = static_cast<uint8_t>(data_[pos_++]);
            value |= static_cast<uint64_t>(b & 0x7f) << shift;
            if (!(b & 0x80)) return value;
        }
        throw std::runtime_error("varint too long");
    }
    uint64_t fixed64() {
        if (pos_ + 8 > data_.size()) throw std::runtime_error("message cut short");
        uint64_t value = 0;
        for (int i = 7; i >= 0; --i) value = (value << 8) | static_cast<uint8_t>(data_[pos_ + static_cast<size_t>(i)]);
        pos_ += 8;
        return value;
    }
    std::string bytes() {
        const auto size = varint();
        if (size > data_.size() - pos_) throw std::runtime_error("message cut short");
        std::string value = data_.substr(pos_, static_cast<size_t>(size));
        pos_ += static_cast<size_t>(size);
        return value;
    }
    void skip(int type) {
        if (type == 0) varint();
        else if (type == 1) fixed64();
        else if (type == 2) bytes();
        else if (type == 5) {
            if (pos_ + 4 > data_.size()) throw std::runtime_error("message cut short");
            pos_ += 4;
        } else throw std::runtime_error("unknown wire type");
    }

private:
    const std::string& data_;
    size_t pos_ = 0;
};

struct Posted {
    int64_t leaderboard = 0, scope = 0, partition = 0, game_account = 0;
    uint64_t score = 0, timestamp = 0;
    std::string metadata;  // Leaderboard.Metadata, as sent.
};

// The PostScore inside a CompressedPostScore message.
inline std::string post_score_bytes(const std::string& compressed_post_score) {
    std::string data;
    Fields in(compressed_post_score);
    while (!in.done()) {
        const auto tag = in.varint();
        if (tag >> 3 == 1 && (tag & 7) == 2) data = in.bytes();
        else in.skip(static_cast<int>(tag & 7));
    }
    if (data.empty() || data[0] != '\0') return data;
    const std::string meta = data.substr(1);
    uint64_t size = 0;
    std::string stream;
    Fields m(meta);
    while (!m.done()) {
        const auto tag = m.varint();
        if (tag >> 3 == 1 && (tag & 7) == 0) size = m.varint();
        else if (tag >> 3 == 2 && (tag & 7) == 2) stream = m.bytes();
        else m.skip(static_cast<int>(tag & 7));
    }
    if (size > kMaxSize) throw std::runtime_error("post score too large");
    std::string plain = Inflater::zlib(stream, static_cast<size_t>(size ? size : kMaxSize));
    if (size && plain.size() != size) throw std::runtime_error("post score has the wrong size");
    return plain;
}

inline Posted parse(const std::string& compressed_post_score) {
    const std::string data = post_score_bytes(compressed_post_score);
    Posted posted;
    Fields in(data);
    while (!in.done()) {
        const auto tag = in.varint();
        const int field = static_cast<int>(tag >> 3), type = static_cast<int>(tag & 7);
        if (type == 0 && field == 1) posted.leaderboard = static_cast<int64_t>(in.varint());
        else if (type == 0 && field == 2) posted.scope = static_cast<int64_t>(in.varint());
        else if (type == 0 && field == 3) posted.game_account = static_cast<int64_t>(in.varint());
        else if (type == 1 && field == 4) posted.score = in.fixed64();
        else if (type == 1 && field == 5) posted.timestamp = in.fixed64();
        else if (type == 2 && field == 6) posted.metadata = in.bytes();
        else if (type == 0 && field == 8) posted.partition = static_cast<int64_t>(in.varint());
        else in.skip(type);
    }
    return posted;
}

}  // namespace sanctuary::gateway::scores
