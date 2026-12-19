#pragma once
#include <map>
#include <stdexcept>

// A single-threaded group of caller-owned definitions. No file loads or eviction.
class DesktopGroup {
    std::map<SNO, DefDataElement> entries;
    uint32 dwFlags = 0;
    int32 dwNumUniqueLocks = 0;
    const void* LockR(void* definition);
    template<bool ThreadSafe, bool Read>
    DefDataElement* sGet(SNO sno, BOOL, BOOL optional, BOOL) {
        static_assert(!ThreadSafe && Read);
        auto it = entries.find(sno);
        if (it != entries.end()) return &it->second;
        if (!optional) throw std::logic_error("missing required definition");
        return nullptr;
    }
public:
    template<class Record>
    bool insert(Record& record) {
        const auto sno = record.tHeader.snoHandle;
        if (sno < 0 || record.tHeader.nLockCount || record.tHeader.dwFlags & (1u << DH_IS_BAD_DATA_BIT))
            return false;
        DefDataElement entry{};
        entry.lpDefinitionBase = &record;
        return entries.emplace(sno, entry).second;
    }
    int locks() const { return dwNumUniqueLocks; }
    const void* LockR(SNO sno, BOOL optional);
    void UnlockR(void*& definition);
};
