#pragma once

// Binary-only descriptor interface for reviewed in-memory table schemas.
// No instances cross into the engine's XML, network or editor interfaces.
namespace binary_tables {
struct XTypeDescriptor;
struct TypeDescriptorField {
    LPCSTR szFieldName;
    const XTypeDescriptor* ptDataType;
    int32 nDataOffset;
    uint32 dwFlags;
    const XTypeDescriptor* ptAuxDataType = nullptr;
    int32 nSerOffset = 0;
    TypeDescriptorField(LPCSTR name, const XTypeDescriptor* type, int32 offset, const void*, uint32 flags)
        : szFieldName(name), ptDataType(type), nDataOffset(offset), dwFlags(flags) {}
    TypeDescriptorField(const XTypeDescriptor* type, LPCSTR name)
        : TypeDescriptorField(name, type, 0, nullptr, 0) {}
    BOOL IsNull() const;
    const XTypeDescriptor* GetTypeDesc() const;
    const XTypeDescriptor* GetAuxTypeDesc() const;
    void* Offset(void*) const;
    SerializeData& GetSerializeData(void*) const;
};
struct VariableArrayTypeDescriptorField : TypeDescriptorField {
    VariableArrayTypeDescriptorField(LPCSTR, const XTypeDescriptor*, int32, uint32, int32);
};
struct FilterTypeDescriptorField : TypeDescriptorField {
    FilterTypeDescriptorField(LPCSTR name, const XTypeDescriptor* type, int32 offset, LPCSTR,
                              int, uint32 flags, int)
        : TypeDescriptorField(name, type, offset, nullptr, flags) {}
};

struct XTypeDescriptor {
    int32 bytes;
    explicit XTypeDescriptor(int32 size) : bytes(size) {}
    int32 SizeOf() const { return bytes; }
    virtual BOOL ContainsAllocationSubfields(const TypeDescriptorField&) const { return FALSE; }
    virtual void SerializeFromBinary(void*, const UnserializeData&, const TypeDescriptorField&) const {}
};
struct ComplexTypeDescriptor : XTypeDescriptor {
    const TypeDescriptorField* arFields;
    bool needsFixup = false;
    ComplexTypeDescriptor(LPCSTR, int, const TypeDescriptorField* fields, int count,
                          const void*, int, const void*, const void*, const void*, const void*)
        : XTypeDescriptor(fields[count - 1].nDataOffset), arFields(fields) {
        for (int i = 0; i < count - 1; ++i)
            if (fields[i].GetTypeDesc()->ContainsAllocationSubfields(fields[i])) needsFixup = true;
    }
    BOOL ContainsAllocationSubfields(const TypeDescriptorField&) const override { return needsFixup; }
    void SerializeFromBinary(void*, const UnserializeData&, const TypeDescriptorField&) const override;
};
struct TypeDescriptorClass_DT_VARIABLEARRAY : XTypeDescriptor {
    TypeDescriptorClass_DT_VARIABLEARRAY() : XTypeDescriptor(sizeof(void*)) {}
    BOOL ContainsAllocationSubfields(const TypeDescriptorField&) const override { return TRUE; }
    void SerializeFromBinary(void*, const UnserializeData&, const TypeDescriptorField&) const override;
};
static const XTypeDescriptor scalar(sizeof(int32)), serialized(sizeof(SerializeData));
static const XTypeDescriptor *const DT_INT = &scalar, *const DT_FLOAT = &scalar,
    *const DT_SNO = &scalar, *const DT_SERIALIZEDATA = &serialized, *const DT_NULL = nullptr;
static const TypeDescriptorClass_DT_VARIABLEARRAY arrayType;
static const XTypeDescriptor* const DT_VARIABLEARRAY = &arrayType;
static int32 s_nIgnoringFieldCount, s_nServerOnlyFieldCount;
#include "binary_tables.inc"
} // namespace binary_tables
