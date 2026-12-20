#pragma once
// `d3sanctuary bugreport`: a zip of the newest play logs and the setup, with
// paths, user names and email addresses taken out, safe to attach to an issue.
#include "../environment.hpp"
#include "play.hpp"
#include <cstdlib>
#include <regex>

namespace sanctuary::play {

class Redactor {
public:
    explicit Redactor(const fs::path& root) {
        add(fs::absolute(root), "<data>");
        for (const char* name : {"USERPROFILE", "HOME", "LOCALAPPDATA", "APPDATA"})
            if (const auto value = environment_path(name); value.native().size() > 3) add(value, "<home>");
        for (const char* name : {"USERNAME", "USER", "COMPUTERNAME", "HOSTNAME", "LOGNAME"})
            if (const auto value = environment_utf8(name); value.size() >= 3) words_.push_back(value);
    }

    std::string operator()(std::string text) const {
        for (const auto& [from, to] : paths_) text = replace(text, from, to);
        static const std::regex users(R"(([A-Za-z]:[\\/]+(Users|Documents and Settings)[\\/]+|[/]home[/]|[/]Users[/])[^\\/"'\s]+)",
                                      std::regex::icase);
        text = std::regex_replace(text, users, "$1<user>");
        static const std::regex email(R"([A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,})");
        text = std::regex_replace(text, email, "<email>");
        for (const auto& word : words_) text = replace(text, word, "<user>");
        return text;
    }

private:
    void add(const fs::path& path, const char* to) {
        auto text = path.u8string();
        std::string value(text.begin(), text.end());
        while (value.size() > 1 && (value.back() == '/' || value.back() == '\\')) value.pop_back();
        paths_.emplace_back(value, to);
        std::string other = value;
        for (auto& c : other) c = c == '\\' ? '/' : c == '/' ? '\\' : c;
        if (other != value) paths_.emplace_back(other, to);
        std::string doubled;
        for (char c : value) doubled += c == '\\' ? std::string("\\\\") : std::string(1, c);
        if (doubled != value) paths_.emplace_back(doubled, to);
        std::sort(paths_.begin(), paths_.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
    }

    // Case-insensitive, since Windows paths and names are.
    static std::string replace(const std::string& text, const std::string& from, const std::string& to) {
        if (from.empty()) return text;
        auto lower = [](std::string value) {
            for (auto& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return value;
        };
        const auto haystack = lower(text), needle = lower(from);
        std::string out;
        size_t at = 0;
        for (size_t found; (found = haystack.find(needle, at)) != std::string::npos; at = found + from.size())
            out += text.substr(at, found - at) + to;
        return out + text.substr(at);
    }

    std::vector<std::pair<std::string, std::string>> paths_;
    std::vector<std::string> words_;
};

// A zip with stored (uncompressed) entries, which any unzip tool reads.
class Zip {
public:
    void add(const std::string& name, const std::string& data) {
        Entry entry{name, crc(data), static_cast<uint32_t>(data.size()), static_cast<uint32_t>(bytes_.size())};
        u32(0x04034b50); u16(20); u16(0x0800); u16(0); u16(0); u16(0x21);
        u32(entry.crc); u32(entry.size); u32(entry.size); u16(static_cast<uint16_t>(name.size())); u16(0);
        bytes_ += name;
        bytes_ += data;
        entries_.push_back(entry);
    }

    std::string finish() {
        const auto start = static_cast<uint32_t>(bytes_.size());
        for (const auto& e : entries_) {
            u32(0x02014b50); u16(20); u16(20); u16(0x0800); u16(0); u16(0); u16(0x21);
            u32(e.crc); u32(e.size); u32(e.size); u16(static_cast<uint16_t>(e.name.size()));
            u16(0); u16(0); u16(0); u16(0); u32(0); u32(e.offset);
            bytes_ += e.name;
        }
        const auto size = static_cast<uint32_t>(bytes_.size()) - start;
        u32(0x06054b50); u16(0); u16(0); u16(static_cast<uint16_t>(entries_.size()));
        u16(static_cast<uint16_t>(entries_.size())); u32(size); u32(start); u16(0);
        return std::move(bytes_);
    }

private:
    struct Entry {
        std::string name;
        uint32_t crc, size, offset;
    };

    static uint32_t crc(const std::string& data) {
        uint32_t value = 0xffffffffu;
        for (unsigned char byte : data) {
            value ^= byte;
            for (int i = 0; i < 8; ++i) value = (value >> 1) ^ (0xedb88320u & (0u - (value & 1u)));
        }
        return ~value;
    }
    void u16(uint16_t v) { bytes_ += static_cast<char>(v & 0xff); bytes_ += static_cast<char>(v >> 8); }
    void u32(uint32_t v) { u16(static_cast<uint16_t>(v & 0xffff)); u16(static_cast<uint16_t>(v >> 16)); }

    std::string bytes_;
    std::vector<Entry> entries_;
};

// Writes bugreports/<stamp>.zip and returns its name.
inline std::string write_bug_report(const fs::path& root, const std::string& about) {
    const Redactor redact(root);
    Zip zip;
    zip.add("about.txt", redact(about));
    // The setup, decoded first so escaped characters cannot hide a path.
    if (fs::is_regular_file(root / "play.json")) {
        std::string setup;
        try {
            const auto bytes = data::read_file(fs::absolute(root / "play.json"), 1 << 20);
            const auto json = data::JsonParser(bytes).parse();
            for (const char* key : {"Checkout", "Client", "GameData", "Decomp", "Python", "LoginServer", "GameServer",
                                    "Launcher"})
                if (json.has(key)) setup += std::string(key) + ": " + redact(json.text(key)) + "\n";
        } catch (const std::exception&) {
            setup = "play.json could not be read\n";
        }
        zip.add("play.txt", setup);
    }
    const auto logs = root / "logs";
    if (fs::is_directory(logs)) {
        std::vector<fs::path> runs;
        for (const auto& entry : fs::directory_iterator(logs))
            if (entry.is_directory()) runs.push_back(entry.path());
        std::sort(runs.begin(), runs.end());
        if (!runs.empty()) {
            const auto run = runs.back();
            std::vector<fs::path> files;
            for (const auto& entry : fs::directory_iterator(run))
                if (entry.is_regular_file() && entry.path().extension() == ".log") files.push_back(entry.path());
            std::sort(files.begin(), files.end());
            for (const auto& file : files) {
                // The end of each log matters most; keep the last 2 MiB.
                auto text = read_text(file);
                if (text.size() > (2u << 20)) text = text.substr(text.size() - (2u << 20));
                zip.add("logs/" + run.filename().string() + "/" + file.filename().string(), redact(text));
            }
        }
    }
    const auto folder = root / "bugreports";
    fs::create_directories(folder);
    auto name = utc_stamp();
    for (int i = 2; fs::exists(folder / (name + ".zip")); ++i) name = utc_stamp() + "-" + std::to_string(i);
    name += ".zip";
    std::ofstream out(folder / name, std::ios::binary | std::ios::trunc);
    const auto bytes = zip.finish();
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("cannot write the report");
    return name;
}

}  // namespace sanctuary::play
