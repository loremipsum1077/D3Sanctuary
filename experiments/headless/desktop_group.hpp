#pragma once
#include <map>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

using DefinitionBytes = std::vector<uint8>;
using DefinitionLoader = std::shared_ptr<void> (*)(SNO, const DefinitionBytes&);
std::shared_ptr<void> load_actor(SNO, const DefinitionBytes&);
DefinitionBytes actor_bytes(SNO actor, float height, float radius);
std::shared_ptr<void> load_scene(SNO, const DefinitionBytes&);
std::shared_ptr<void> load_markers(SNO, const DefinitionBytes&);
DefinitionBytes scene_bytes(SNO scene, SNO marker);
DefinitionBytes marker_bytes(SNO marker, float radius);

// Single-threaded. Cache ownership outlives all scoped read locks.
class DesktopGroup {
    struct Resident {
        std::shared_ptr<void> record;
        DefDataElement data{};
    };
    DefinitionLoader load;
    std::map<SNO, DefinitionBytes> sources;
    std::map<SNO, Resident> entries;
    unsigned loads = 0;
    uint32 dwFlags = 0;
    int32 dwNumUniqueLocks = 0;
    const void* LockR(void* definition);
    template<bool ThreadSafe, bool Read>
    DefDataElement* sGet(SNO sno, BOOL, BOOL optional, BOOL) {
        static_assert(!ThreadSafe && Read);
        auto hit = entries.find(sno);
        if (hit != entries.end()) return &hit->second.data;
        auto source = sources.find(sno);
        if (source == sources.end()) {
            if (optional) return nullptr;
            throw std::logic_error("missing required definition");
        }
        Resident next;
        next.record = load(sno, source->second);
        next.data.lpDefinitionBase = next.record.get();
        auto& result = entries.emplace(sno, std::move(next)).first->second.data;
        ++loads;
        return &result;
    }
public:
    explicit DesktopGroup(DefinitionLoader loader) : load(loader) {}
    bool insert(SNO sno, DefinitionBytes bytes) {
        return sno >= 0 && sources.emplace(sno, std::move(bytes)).second;
    }
    bool evict(SNO sno) {
        auto it = entries.find(sno);
        if (it == entries.end() ||
            static_cast<RequiredDefinitionHeader*>(it->second.record.get())->nLockCount) return false;
        entries.erase(it);
        return true;
    }
    unsigned load_count() const { return loads; }
    int locks() const { return dwNumUniqueLocks; }
    const void* LockR(SNO sno, BOOL optional);
    void UnlockR(void*& definition);
};
