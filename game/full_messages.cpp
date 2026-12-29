#include <cstdio>
#include <vector>

#include "full_messages.hpp"
#include "full_utf8.hpp"
#include "X/Sigma/UnicodeText.h"
#include "X/Common/FileIO/FileIO.h"
#include "X/Common/Networking/GameMessage.h"
#include "X/Sigma/TypeDescriptor/TypeDescriptor.h"

BOOL GetGameMessageTypeAndSize(GameMessageType type, const XTypeDescriptor*& descriptor, uint32& size,
                               const char*& label);
uint32 NetworkGetProtocolHash();

namespace {
const XTypeDescriptor* console_type(int number) {
    const XTypeDescriptor* descriptor = nullptr;
    uint32 size = 0;
    const char* label = nullptr;
    return GetGameMessageTypeAndSize(static_cast<GameMessageType>(number), descriptor, size, label) ? descriptor
                                                                                                    : nullptr;
}
}  // namespace

bool write_messages(const char* path) {
    std::FILE* out = nullptr;
    if (!(out = open_utf8(path, "wb"))) return false;
    std::vector<const XTypeDescriptor*> types;
    auto number = [&](const XTypeDescriptor* type) {
        for (size_t i = 0; i < types.size(); ++i)
            if (types[i] == type) return static_cast<int>(i);
        types.push_back(type);
        return static_cast<int>(types.size() - 1);
    };
    std::fprintf(out, "hash\t%u\n", NetworkGetProtocolHash());
    for (int i = 1; i < MSG_NUM_MESSAGES; ++i)
        if (const XTypeDescriptor* type = console_type(i)) std::fprintf(out, "message\t%d\t%d\n", i, number(type));
    for (size_t i = 0; i < types.size(); ++i) {
        const XTypeDescriptor* type = types[i];
        const bool complex = type->dwFlags & (1 << TD_IS_COMPLEX_TYPE);
        std::fprintf(out, "type\t%zu\t%s\t%d\n", i, type->GetName(), complex);
        for (uint32 f = 0; complex && f < type->nFieldCount; ++f) {
            const TypeDescriptorField& field = type->arFields[f];
            std::fprintf(out, "field\t%d\t%d\t%d\t%lld\t%lld\t%u\t%d\t%d\t%u\n", number(field.ptDataType),
                         number(field.ptAuxDataType), field.nDataOffset,
                         static_cast<long long>(reinterpret_cast<intptr_t>(field.vMinFieldValue)),
                         static_cast<long long>(reinterpret_cast<intptr_t>(field.vMaxFieldValue)), field.dwFlags,
                         field.nCount, field.nUsedElementsOffset, field.dwFilter);
        }
    }
    const bool ok = !std::ferror(out);
    return !std::fclose(out) && ok;
}

// The Switch game's achievement definitions, as they are. The PC client asks its
// login server for them (bgs/web.hpp).
bool write_achievements(const char* path) {
    constexpr const char* kName = "d3.achievements_console.pb.bin.achu";
    FileIO::File file(XLOCALE_GLOBAL);
    if (!file.Open(kName, kName)) return false;
    const int64 size = file.GetFileSize();
    if (size <= 0 || size > 1 << 26) return false;
    std::vector<unsigned char> data(static_cast<size_t>(size));
    if (!file.ReadFile(data.data(), data.size(), nullptr)) return false;
    std::FILE* out = open_utf8(path, "wb");
    if (!out) return false;
    const bool ok = std::fwrite(data.data(), 1, data.size(), out) == data.size();
    return !std::fclose(out) && ok;
}
