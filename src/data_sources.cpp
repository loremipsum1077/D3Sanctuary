#include "data_provider.hpp"
#include "pack_definition.hpp"
#include <algorithm>
#include <set>
#include <regex>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace sanctuary::data {
namespace {
std::string lower(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}
bool linked(const fs::path& p) {
#ifdef _WIN32
    return (GetFileAttributesW(p.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return fs::is_symlink(p);
#endif
}
std::string name(const std::string& s) {
    static const std::regex valid("[A-Za-z0-9][A-Za-z0-9_.-]{0,127}");
    require(s.size() <= 128 && std::regex_match(s, valid));
    return s;
}
fs::path resource(fs::path folder, const std::string& relative) {
    std::size_t start = 0;
    for (;;) {
        auto end = relative.find('/', start);
        folder /= name(relative.substr(start, end - start));
        require(!linked(folder));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    require(fs::is_regular_file(folder) && fs::file_size(folder) > 0);
    return folder;
}
std::vector<fs::path> priority(const Json& config) {
    auto root = fs::u8path(config.text("Packs"));
    std::map<std::string, fs::path, std::greater<>> files;
    if (!root.empty()) {
        require(root.is_absolute());
        for (const auto& f : fs::directory_iterator(root))
            if (lower(f.path().extension().u8string()) == ".json" && f.is_regular_file())
                files.emplace(f.path().filename().u8string(), f.path());
    }
    std::vector<fs::path> paths;
    std::set<std::string> seen;
    for (const auto& choice : config.list("PackOrder", 100000)) {
        auto file = choice.text("File");
        require(file.find_first_not_of(" \n\r\t") != std::string::npos && seen.insert(file).second);
        auto flag = choice.at("Enabled").raw;
        require(flag == "true" || flag == "false");
        if (flag == "true" && !root.empty()) paths.push_back(files.at(file));
    }
    if (!root.empty() && seen.empty()) {
        require(!files.empty());
        for (const auto& pair : files) paths.push_back(pair.second);
    }
    return paths;
}

std::uint32_t word(std::string_view bytes, std::size_t at) {
    require(at <= bytes.size() && bytes.size() - at >= 4);
    auto p = reinterpret_cast<const unsigned char*>(bytes.data() + at);
    return p[0] | p[1] << 8 | p[2] << 16 | std::uint32_t(p[3]) << 24;
}
std::string sno(unsigned group, unsigned id) {
    return "sno." + std::to_string(group) + "/" + std::to_string(id);
}
template<class Add> void read_index(const fs::path& path, Add add) {
    constexpr std::size_t header = 844;
    auto bytes = read_file(path, 64 << 20);
    require(bytes.size() >= header);
    std::map<std::size_t, unsigned> ranges;
    for (unsigned group = 0; group < 70; ++group) {
        auto count = word(bytes, 4 * group), total = word(bytes, 560 + 4 * group);
        require(total <= 1000000 && (!total || total >= count));
        if (!count) continue;
        auto offset = word(bytes, 280 + 4 * group);
        require(offset < bytes.size() - header && ranges.emplace(header + offset, group).second);
    }
    require(!ranges.empty());
    std::size_t records = 0;
    for (auto it = ranges.begin(); it != ranges.end(); ++it) {
        auto [start, group] = *it;
        auto end = std::next(it) == ranges.end() ? bytes.size() : std::next(it)->first;
        auto count = word(bytes, 4 * group);
        require(count <= (end - start) / 12 && (records += count) <= 1000000);
        auto names = start + count * 12;
        for (auto at = start; at < names; at += 12) {
            auto id = word(bytes, at + 4), offset = word(bytes, at + 8);
            require(word(bytes, at) == group && id <= INT32_MAX && offset < end - names);
            auto label = std::string_view(bytes).substr(names + offset, std::min<std::size_t>(512, end - names - offset));
            require(label.front() && label.find('\0') != std::string_view::npos);
            add(sno(group,id));
        }
    }
}

const std::map<std::string, unsigned> groups = [] {
    const char* names[] = {"","actor","adventure","aibehavior","aistate","ambientsound","animation",
        "2danimation","animationset","appearance","hero","cloth","conversation","conversationlist",
        "effectgroup","encounter","group16","explosion","flagset","font","gamebalance","globals",
        "levelarea","light","markerset","monster","observer","particle","physics","power","group30",
        "quest","rope","scene","scenegroup","script","shadermap","shaders","shakes","skillkit",
        "sound","soundbank","stringlist","surface","texture","trail","ui","weather","world","recipe",
        "group50","condition","treasureclass","account","conductor","timedevent","act","material",
        "questrange","lore","reverb","physicsmesh","music","tutorial","bossencounter","controlscheme",
        "accolade","animationtree","vibrations","dungeonfinder"};
    static_assert(std::size(names) == 70);
    std::map<std::string, unsigned> result{{"worlds",48},{"textures",44},{"anim",6},
        {"anim2d",7},{"animset",8},{"physmesh",61}};
    for (unsigned i = 1; i < std::size(names); ++i) result.emplace(names[i],i);
    return result;
}();

using Files = std::map<std::string, fs::path>;
void scan(Files& files, const fs::path& folder, unsigned group, const std::string& suffix) {
    static const std::map<unsigned,std::string> media{{9,".app"},{19,".fnt"},{27,".prt"},{37,".shd"},
        {41,".sbk"},{42,".stl"},{44,".tex"},{46,".ui"},{57,".mat"}};
    for (const auto& f : fs::directory_iterator(folder)) {
        if (linked(f.path()) || !f.is_regular_file() || f.file_size() < 20) continue;
        std::uint32_t id = UINT32_MAX;
        auto ext = media.find(group);
        if (ext != media.end() && lower(f.path().extension().u8string()) == ext->second) {
            auto stem = f.path().stem().u8string();
            auto end = stem.data() + stem.size();
            auto parsed = std::from_chars(stem.data(), end, id);
            if (parsed.ptr != end || parsed.ec != std::errc{}) id = UINT32_MAX;
        }
        if (id == UINT32_MAX) {
            std::ifstream input(f.path(), std::ios::binary);
            std::string header(20, '\0');
            require(bool(input.read(header.data(), 20)));
            if (word(header,0) != 0xdeadbeef) continue;
            id = word(header,16);
        }
        if (id > INT32_MAX) continue;
        auto& prior = files[sno(group,id) + suffix];
        require(prior.empty() || prior.parent_path() != folder);
        prior = f.path();
    }
}
void scan_root(Files& files, const fs::path& root) {
    static const std::regex locale("[a-z]{2}[A-Z]{2}");
    if (!fs::is_directory(root) || linked(root)) return;
    for (const auto& dir : fs::directory_iterator(root)) {
        auto group = groups.find(lower(dir.path().filename().u8string()));
        if (group == groups.end() || linked(dir.path()) || !dir.is_directory()) continue;
        scan(files, dir.path(), group->second, "");
        for (const auto& sub : fs::directory_iterator(dir)) {
            auto tag = sub.path().filename().u8string();
            if (tag.size() == 4 && std::regex_match(tag, locale) && !linked(sub.path()) && sub.is_directory())
                scan(files, sub.path(), group->second, "@" + tag);
        }
    }
}
void archives(const fs::path& path, std::string required = {}) {
    std::set<std::string> names;
    for (const auto& f : fs::directory_iterator(path)) {
        if (!f.is_regular_file() || lower(f.path().extension().u8string()) != ".cpk") continue;
        require(f.file_size() && names.insert(lower(f.path().filename().u8string())).second);
    }
    require(!names.empty() && (required.empty() || names.count(required)));
}
Files discover(const Json& config, const std::string& platform, fs::path& index) {
    auto base = fs::u8path(config.text("Base"));
    auto update = fs::u8path(config.text("Update"));
    if (platform == "None") return {};
    bool ps4 = platform == "PS4";
    require((platform == "Loose" || platform == "Switch" || ps4) && base.is_absolute() && fs::is_directory(base));
    if (base.filename().empty()) base = base.parent_path();
    fs::path root;
    auto game = [](const fs::path& dir) { return fs::is_regular_file(dir / "CPKs/Common.cpk"); };
    if (platform != "Loose") {
        for (auto dir : {base, base / "romfs", base / "game/romfs"})
            if (game(dir)) { root = dir; break; }
        if (ps4 && root.empty()) {
            const std::regex title("CUSA[0-9]{5}", std::regex::icase);
            for (const auto& dir : fs::directory_iterator(base))
                if (std::regex_match(dir.path().filename().u8string(), title) && game(dir.path())) {
                    require(root.empty());
                    root = dir.path();
                }
        }
    }
    Files files;
    auto find_index = [&](const fs::path& dir) {
        if (index.empty() && fs::is_regular_file(dir / "coretoc.dat")) index = dir / "coretoc.dat";
    };
    if (root.empty()) {
        require(platform == "Loose" || !fs::is_directory(base / "CPKs"));
        for (auto layout : {"","metadata","definitions","pack","loose","2.7.7/loose","save/2.7.7/loose"}) {
            auto dir = *layout ? base / layout : base;
            find_index(dir);
            scan_root(files,dir);
        }
        require(!files.empty());
        return files;
    }
    archives(root / "CPKs", "common.cpk");
    auto patched = [](const fs::path& dir) { return fs::is_regular_file(dir / "Update/CPKs/Patch2_7_7.cpk"); };
    if (!ps4) update.clear();
    if (ps4 && update.empty() && !patched(root)) {
        for (auto suffix : {"-patch","-UPDATE"}) {
            auto path = fs::u8path(root.u8string() + suffix);
            if (patched(path)) { update = path; break; }
        }
    }
    if (update.empty()) update = root;
    else {
        require(update.is_absolute() && !fs::equivalent(root, update));
        auto title = [](const fs::path& dir) {
            static const std::regex code("cusa[0-9]{5}");
            auto s = lower(dir.filename().u8string());
            std::smatch match;
            return std::regex_search(s, match, code) ? match.str() : std::string{};
        };
        auto id = title(root).empty() ? title(base) : title(root);
        require(id.empty() || title(update).empty() || id == title(update));
        archives(update / "CPKs");
    }
    archives(update / "Update/CPKs", "patch2_7_7.cpk");
    for (const auto& dir : {update, root, base}) {
        find_index(dir);
        find_index(dir / "metadata");
    }
    std::set<fs::path> visited;
    for (const auto& dir : {base, root, update})
        if (visited.insert(dir).second)
            for (auto sub : {"metadata","definitions"}) scan_root(files, dir / sub);
    return files;
}
} // namespace

void Provider::configure(const fs::path& path) {
    auto bytes = read_file(path, 4 << 20);
    auto doc = JsonParser(bytes).parse();
    require(doc.id("Schema") == 1);
    const auto& config = doc.at("Sources");
    auto platform = config.text("Platform","None");
    auto index = fs::u8path(config.text("ConsoleIndex"));
    auto files = discover(config, platform, index);
    if (!index.empty()) read_index(index, [&](const std::string& key) {
        auto& slot = slots[key];
        require(!slot.indexed);
        slot.indexed = true;
    });

    bool strict = config.list("PackOrder", 100000).empty();
    std::set<std::string> owners;
    std::map<std::string,std::string> expected;
    for (const auto& file : priority(config)) {
        require(!linked(file));
        auto content = read_file(file, 64 << 20);
        auto pack = JsonParser(content).parse();
        auto owner = name(pack.text("pack"));
        require(owners.insert(owner).second && pack.id("schema") == 1 && pack.object().size() == 3);
        auto& datasets = pack.at("datasets").object();
        require(!datasets.empty());
        for (const auto& [category, records] : datasets) {
            require(!records.object().empty());
            for (const auto& [id, record] : records.members) {
                auto key = name(category) + "/" + name(id);
                bool replaces = record.has("replaces");
                require(record.object().size() == (replaces ? 2u : 1u));
                auto prior = replaces ? name(record.text("replaces")) : "";
                auto& layers = slots[key].layers;
                if (strict) {
                    if (!layers.empty()) require(expected.at(key) == owner);
                    expected[key] = prior;
                }
                if (record.has("value")) {
                    const auto& value = record.at("value");
                    auto compiled = compile_definition(key, value);
                    Entry entry{Kind::json, owner, {}};
                    entry.payload = std::make_shared<Record>(Record{Kind::json, owner,
                        {value.raw.begin(), value.raw.end()}, std::move(compiled)});
                    layers.push_back(std::move(entry));
                } else {
                    layers.push_back(Entry{Kind::resource, owner, resource(file.parent_path(),record.text("file"))});
                }
            }
        }
    }
    for (const auto& pair : expected) require(pair.second.empty());
    for (const auto& pair : files)
        slots[pair.first].layers.push_back(Entry{Kind::loose, platform, pair.second});
}
} // namespace sanctuary::data
