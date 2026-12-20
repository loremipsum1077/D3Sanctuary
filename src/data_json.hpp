#pragma once
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <type_traits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace sanctuary::data {
inline void require(bool ok) {
    if (!ok) throw std::runtime_error("invalid data source");
}

inline std::string read_file(const std::filesystem::path& path, std::size_t limit) {
    require(path.is_absolute() && std::filesystem::is_regular_file(path));
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    std::streamoff size = file.tellg();
    require(size > 0 && static_cast<std::uintmax_t>(size) <= limit);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    file.seekg(0);
    require(bool(file.read(bytes.data(), size)));
    return bytes;
}

template<class T> T numeric(std::string_view s) {
    T value{};
#ifdef __APPLE__
    // Older libc++ versions only implement integer from_chars.
    if constexpr (std::is_floating_point_v<T>) {
        std::istringstream stream{std::string(s)};
        stream.imbue(std::locale::classic());
        stream >> std::noskipws >> value;
        require(bool(stream) && stream.eof() && std::isfinite(value));
        return value;
    } else
#endif
    {
        auto end = s.data() + s.size();
        auto parsed = std::from_chars(s.data(), end, value);
        require(parsed.ec == std::errc{} && parsed.ptr == end);
        return value;
    }
}

// Views borrow the input buffer so inline values retain their exact JSON.
struct Json {
    std::string_view raw;
    std::string decoded;
    std::map<std::string, Json> members;
    std::vector<Json> elements;

    const auto& object() const { require(raw.front() == '{'); return members; }
    const Json& at(const char* key) const { return object().at(key); }
    bool has(const char* key) const { return object().count(key) != 0; }
    const auto& list(std::size_t max = 1024) const {
        require(raw.front() == '[' && elements.size() <= max);
        return elements;
    }
    const std::vector<Json>& list(const char* key, std::size_t max) const {
        static const std::vector<Json> empty;
        return has(key) ? at(key).list(max) : empty;
    }
    const std::string& str() const {
        require(raw.front() == '"' && decoded.find('\0') == std::string::npos);
        return decoded;
    }
    std::string text(const char* key, std::string fallback = {}) const {
        return has(key) ? at(key).str() : fallback;
    }
    int id(const char* key, int fallback = -1) const {
        return has(key) ? numeric<int>(at(key).raw) : fallback;
    }
    std::uint32_t word(const char* key, unsigned fallback = 0) const {
        return has(key) ? numeric<std::uint32_t>(at(key).raw) : fallback;
    }
    float real(const char* key, float fallback = 0) const {
        return has(key) ? numeric<float>(at(key).raw) : fallback;
    }
};

class JsonParser {
    std::string_view input;
    std::size_t pos = 0, nodes = 0;
    char peek() const { return pos < input.size() ? input[pos] : '\0'; }
    bool take(char c) {
        if (peek() != c) return false;
        ++pos;
        return true;
    }
    void space() { while (take(' ') || take('\n') || take('\r') || take('\t')) {} }
    unsigned hex() {
        unsigned n = 0;
        for (int i = 0; i < 4; ++i) {
            auto digit = std::string_view("0123456789abcdefABCDEF").find(input.at(pos++));
            require(digit != std::string_view::npos);
            n = n * 16 + unsigned(digit > 15 ? digit - 6 : digit);
        }
        return n;
    }
    std::string string() {
        require(take('"'));
        std::string out;
        while (!take('"')) {
            auto c = static_cast<unsigned char>(input.at(pos++));
            require(c >= 32);
            if (c == '\\') {
                if (!take('u')) {
                    auto i = std::string_view("\"\\/bfnrt").find(input.at(pos++));
                    require(i != std::string_view::npos);
                    out += "\"\\/\b\f\n\r\t"[i];
                    continue;
                }
                unsigned u = hex();
                if (u >= 0xd800 && u < 0xdc00) {
                    require(take('\\') && take('u'));
                    auto low = hex();
                    require(low >= 0xdc00 && low <= 0xdfff);
                    u = 0x10000 + (u - 0xd800) * 1024 + low - 0xdc00;
                }
                require(u < 0xd800 || u > 0xdfff);
                if (u < 128) out += char(u);
                else {
                    if (u >= 65536) out += char(240 | (u >> 18));
                    if (u >= 2048) out += char((u >= 65536 ? 128 : 224) | ((u >> 12) & 63));
                    out += char((u >= 2048 ? 128 : 192) | ((u >> 6) & 63));
                    out += char(128 | (u & 63));
                }
            } else {
                out += char(c);
                if (c < 128) continue;
                require(c >= 194 && c <= 244);
                unsigned next = static_cast<unsigned char>(peek());
                require((c != 224 || next >= 160) && (c != 237 || next < 160) &&
                        (c != 240 || next >= 144) && (c != 244 || next < 144));
                for (int i = c < 224 ? 1 : c < 240 ? 2 : 3; i; --i) {
                    require((peek() & 192) == 128);
                    out += input[pos++];
                }
            }
        }
        return out;
    }
    void digits() {
        auto start = pos;
        while (peek() >= '0' && peek() <= '9') ++pos;
        require(pos > start);
    }
    Json value(unsigned depth) {
        require(depth <= 64 && ++nodes <= 1000000);
        space();
        auto start = pos;
        Json v;
        if (peek() == '"') v.decoded = string();
        else if (take('{')) {
            space();
            if (!take('}')) {
                do {
                    space();
                    auto key = string();
                    space();
                    require(take(':'));
                    require(v.members.emplace(std::move(key), value(depth + 1)).second);
                    space();
                } while (take(','));
                require(take('}'));
            }
        } else if (take('[')) {
            space();
            if (!take(']')) {
                do {
                    v.elements.push_back(value(depth + 1));
                    space();
                } while (take(','));
                require(take(']'));
            }
        } else if (input.substr(pos, 4) == "true" || input.substr(pos, 4) == "null") pos += 4;
        else if (input.substr(pos, 5) == "false") pos += 5;
        else {
            take('-');
            if (!take('0')) digits();
            if (take('.')) digits();
            if (take('e') || take('E')) {
                if (!take('+')) take('-');
                digits();
            }
            require(std::isfinite(numeric<double>(input.substr(start, pos - start))));
        }
        v.raw = input.substr(start, pos - start);
        return v;
    }
public:
    explicit JsonParser(std::string_view bytes) : input(bytes) {}
    Json parse() {
        if (input.substr(0, 3) == "\xef\xbb\xbf") pos = 3;
        auto root = value(0);
        space();
        require(pos == input.size());
        return root;
    }
};
} // namespace sanctuary::data
