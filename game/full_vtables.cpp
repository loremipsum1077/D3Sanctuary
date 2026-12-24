// LLVM places a class's virtual table beside its first virtual method. Without
// that method the whole table is missing, even the parts that do exist.
#ifndef _MSC_VER
#include "X/Server/LuaScript/ScriptEventParams.h"
#include "Contrib/Contrib/BlizzardProtoBuf/2.6.0/src/src/google/protobuf/wire_format_lite.h"

extern "C" void* d3_unimplemented(const char* name, void* self, int constructor);

BOOL ScriptEventReturnValue::HandleScriptReturnValues(lua_State*) {
    d3_unimplemented("ScriptEventReturnValue::HandleScriptReturnValues", this, 0);
    return FALSE;
}

namespace google::protobuf::internal {
bool FieldSkipper::SkipField(io::CodedInputStream*, uint32) {
    d3_unimplemented("FieldSkipper::SkipField", this, 0);
    return false;
}
bool FieldSkipper::SkipMessage(io::CodedInputStream*) {
    d3_unimplemented("FieldSkipper::SkipMessage", this, 0);
    return false;
}
void FieldSkipper::SkipUnknownEnum(int, int) { d3_unimplemented("FieldSkipper::SkipUnknownEnum", this, 0); }
}
#endif
