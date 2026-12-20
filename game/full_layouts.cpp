// Write the recovered definition layouts, so that a converter can match them
// with the layouts of another release. The output is generated. Do not commit it.
#include <cstdio>
#include <cstring>
#include <vector>

#include "X/Common/SNO/SNOFiles.h"
#include "X/Common/SNO/SNOGroups.h"
#include "X/Sigma/TypeDescriptor/TypeDescriptor.h"
#include "full_layouts.hpp"
#include "full_utf8.hpp"

const XTypeDescriptor* SNOMLGetTypeFromSNOGroup(SNOGroup group);
int32 SNOGroupGetGroups(SNOGroup* groups);
const SNOGroupInfo* SNOGroupGetInfo(const SNOGroup group);
SNOElement* SNOFileLookup(const SNOName& name);
SNOElement* SNOFileOpenForRead(const SNOName& name);
void SNOFileClose(SNOElement* element);
uint32 SNOFileGetDataSize(SNOElement* element, const BOOL uncompressed);
void SNOFileRead(SNOElement* element, const uint32 offset, const uint32 size, void* buffer);

namespace {
struct Variant : VariantTypeDescriptor {
    Variant(const TypeDescriptorField* fields)
        : VariantTypeDescriptor("", 0, fields, 1, nullptr, 0, nullptr, nullptr, nullptr, 0) {}
    static int32 selector(const XTypeDescriptor* type) {
        return static_cast<const Variant*>(type)->nVariantOffset;
    }
};

// The descriptor classes have no runtime type information. Compare the table.
bool is_variant(const XTypeDescriptor* type) {
    static const TypeDescriptorField fields[1];
    static const VariantTypeDescriptor sample("", 0, fields, 1, nullptr, 0, nullptr, nullptr, nullptr, 0);
    return !std::memcmp(type, &sample, sizeof(void*));
}

std::vector<const XTypeDescriptor*> types;

int number(const XTypeDescriptor* type) {
    if (!type) return -1;
    for (size_t i = 0; i < types.size(); ++i)
        if (types[i] == type) return static_cast<int>(i);
    types.push_back(type);
    return static_cast<int>(types.size() - 1);
}
}  // namespace

bool write_layouts(const char* path) {
    std::FILE* out = nullptr;
    if (!(out = open_utf8(path, "wb"))) return false;
    SNOGroup groups[128];
    const int32 count = SNOGroupGetGroups(groups);
    for (int32 i = 0; i < count; ++i) {
        const SNOGroupInfo* info = SNOGroupGetInfo(groups[i]);
        const XTypeDescriptor* type = SNOMLGetTypeFromSNOGroup(groups[i]);
        std::fprintf(out, "group\t%d\t%s\t%d", groups[i], info->szName, number(type));
        for (const uint32 version : info->tVersions.dwVersions) std::fprintf(out, "\t%u", version);
        std::fputc('\n', out);
    }
    // Reading a type can add the types of its fields to the end of the list.
    for (size_t i = 0; i < types.size(); ++i) {
        const XTypeDescriptor* type = types[i];
        std::fprintf(out, "type\t%zu\t%s\t%d\t%d\n", i, type->szClassName ? type->szClassName : "",
                     type->arFields ? type->SizeOf() : -1,  // Some basic types refuse to answer.
                     type->arFields && is_variant(type) ? Variant::selector(type) : -1);
        for (uint32 f = 0; type->arFields && f + 1 < type->nFieldCount; ++f) {
            const TypeDescriptorField& field = type->arFields[f];
            std::fprintf(out, "field\t%d\t%d\t%d\t%d\t%d\t%u\t%d\t%d\n", number(field.ptDataType),
                         number(field.ptAuxDataType), field.nDataOffset, field.nSerOffset, field.nCount, field.dwFlags,
                         field.nVariantTypeValue, field.nUsedElementsOffset);
        }
    }
    // List every definition that exists, so that a converter can check references.
    constexpr int LAST = 1 << 20;
    for (int32 i = 0; i < count; ++i)
        for (int id = 1; id < LAST; ++id) {
            const SNOElement* element = SNOFileLookup(SNOName(groups[i], id));
            if (element && element->tEntry.snoGroup == groups[i]) std::fprintf(out, "asset\t%d\t%d\n", groups[i], id);
        }
    const bool ok = !std::ferror(out);
    return !std::fclose(out) && ok;
}

// Each line of the list holds a group number and a definition number. The files
// go to the given folder. Use a folder below build, which git ignores.
int export_definitions(const char* list, const char* folder) {
    std::FILE* in = nullptr;
    if (!(in = open_utf8(list, "rb"))) return -1;
    int written = 0, group = 0, id = 0;
    std::vector<unsigned char> data;
    while (fscanf_s(in, "%d %d", &group, &id) == 2) {
        SNOElement* element = SNOFileOpenForRead(SNOName(group, id));
        if (!element) continue;
        data.resize(SNOFileGetDataSize(element, TRUE));
        SNOFileRead(element, 0, static_cast<uint32>(data.size()), data.data());
        SNOFileClose(element);
        char path[1024];
        std::snprintf(path, sizeof path, "%s\\%d_%d.bin", folder, group, id);
        std::FILE* out = nullptr;
        if (!(out = open_utf8(path, "wb"))) break;
        std::fwrite(data.data(), 1, data.size(), out);
        std::fclose(out);
        ++written;
    }
    std::fclose(in);
    return written;
}
