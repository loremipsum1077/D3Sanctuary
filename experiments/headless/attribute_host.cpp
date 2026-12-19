#include "common_host.hpp"
#include "X/Sigma/DataStructures/DataArraysTemplated.h"
#include "attribute_host.hpp"
#include "X/Common/Attributes/AttributeCompressor.h"
#include "X/Sigma/DataStructures/XPooledMap.h"
#include "X/Sigma/DataStructures/ChainedDataArrayTemplated.h"
#include <stdexcept>
#include <cstring>
#include <cctype>
#include <iterator>
#include "X/Common/BBEUtil.h"
using GameBalanceType = int32;
#include "formula_types.inc"

#include "attribute_types.inc"

static struct { FastAttribAppGlobals* ptFastAttribGlobals; } sgtAppGlobals;

// Local function indices are shared by compilation and evaluation in this
// process only. No external bytecode or expressions enter this fixture.
#include "formula_math.inc"
static const TFunctionEvaluateTable BBEFunctions[] = {
    {"Max", BBEFunctionMax, 2}, {"FLOOR", BBEFunctionFloor, 1}, {"", nullptr, 0}
};
static constexpr int NUM_BBEFUNCTIONS = std::size(BBEFunctions) - 1;
#ifdef _MSC_VER
#define strcasecmp _stricmp
#endif
#include "formula_lookup.inc"
#ifdef _MSC_VER
#undef strcasecmp
#endif
static BOOL BBEIdentifierTranslate(const BBETranslationData&, const char* name,
                                   BOOL* constant, BOOL* wide, uint8* dest) {
    const auto index = StringToAttrib(name);
    if (!index || cgarAttribDefs[index].eParameterType != -1)
        throw std::logic_error("unsupported formula identifier");
    *constant = FALSE;
    *wide = TRUE;
    const IdentifierResult result{BBE_IDENTIFIER_FAST_ATTRIB, {index, 0xfffff, ATTRIBVALUE_TOTAL << 16}};
    std::memcpy(dest, &result, sizeof(result));
    return TRUE;
}

#include "formula_engine.inc"
namespace recovered {
#include "formula_compile.inc"
}
static bool actor_formula(Attrib index) {
    return index == ATTRIBUTE_STRENGTH_TOTAL || index == ATTRIBUTE_VITALITY_TOTAL ||
           index == ATTRIBUTE_DEXTERITY_TOTAL || index == ATTRIBUTE_INTELLIGENCE_TOTAL ||
           index == ATTRIBUTE_ARMOR_TOTAL || index == ATTRIBUTE_HITPOINTS_TOTAL_FROM_VITALITY;
}

static void sCompileFormula(LPCSTR formula, Attrib index, uint8*& program, int32& size,
                            AttribList& dependencies) {
    program = nullptr;
    size = 0;
    const bool item = index == ATTRIBUTE_ARMOR_ITEM_SUBTOTAL || index == ATTRIBUTE_ARMOR_ITEM_TOTAL;
    if (!item && !actor_formula(index)) return;
    const auto& def = cgarAttribDefs[index];
    if (formula != (item ? def.pszFormulaItem : def.pszFormulaCharacter)) return;
    recovered::sCompileFormula(formula, index, program, size, dependencies);
    if (!program || !size) throw std::logic_error("formula compilation");
}
#include "attribute_engine.inc"

BOOL BBEIdentifierEvaluate(int32 kind, int32 a, int32 b, int32 c, void* data, float& value) {
    if (kind != BBE_IDENTIFIER_FAST_ATTRIB) throw std::logic_error("formula kind");
    value = FastAttributeEvaluateBBEIdentifier(kind, a, b, c, *static_cast<BBECallbackData*>(data));
    return TRUE;
}

// The recovered definition table registers codecs during static initialization.
// No wire serializers are available in this local-only build.
void AttributeCompressor::Dispose() {}
const AttributeCompressor* AttributeCompressorUncompressed::Register() { return nullptr; }
const AttributeCompressor* AttributeCompressorBoundedInt::Register(int32, int32) { return nullptr; }
const AttributeCompressor* AttributeCompressorLinearFloat::Register(float, float, uint32) { return nullptr; }
const AttributeCompressor* AttributeCompressorFloat16::Register() { return nullptr; }
const AttributeCompressor* AttributeCompressorFloatVariable::Register() { return nullptr; }

void initialize_attributes() {
    FastAttribInitializeForApp();
    FastAttribInitializeForGame();
}

void dispose_attributes() {
    FastAttribDisposeForGame();
    GameGetActiveGameCommonData().ptFastAttribGameGlobals = nullptr;
    FastAttribDisposeForApp();
    sgtAppGlobals.ptFastAttribGlobals = nullptr;
}

bool valid_integer_key(Attrib index, int parameter) {
    if (index < 0 || index >= cgnAttribDefs || parameter < 0 || parameter >= 0xfffff)
        return false;
    const auto& def = cgarAttribDefs[index];
    if (def.eAttributeDataType != ATTRIBUTEDT_INT || *def.pszFormulaCharacter ||
        *def.pszFormulaItem) return false;
    const int type = def.eParameterType;
    if (type < 0 || type >= static_cast<int>(std::size(cgarAttribParamLimits))) return false;
    const auto& range = cgarAttribParamLimits[type];
    return range.nMinValue == ATTRIB_PARAM_LIMIT_INVALID ||
           (parameter >= range.nMinValue && parameter < range.nUpperLimit);
}

std::optional<int> published_integer(AttribGroupID group, FastAttribKey key) {
    // The normal getter can recalculate dirty values before the scheduled tick.
    FastAttribValue value;
    if (!sFastAttribGroupGetCacheValue(sFastAttribGroupGet(group), key, value))
        return std::nullopt;
    return value.nValue;
}

bool writable_stat(Attrib index) {
    switch (index) {
    case ATTRIBUTE_STRENGTH:
    case ATTRIBUTE_STRENGTH_BONUS:
    case ATTRIBUTE_STRENGTH_BONUS_PERCENT:
    case ATTRIBUTE_STRENGTH_REDUCTION_PERCENT:
    case ATTRIBUTE_STRENGTH_ITEM:
    case ATTRIBUTE_VITALITY:
    case ATTRIBUTE_DEXTERITY:
    case ATTRIBUTE_INTELLIGENCE:
    case ATTRIBUTE_ARMOR:
    case ATTRIBUTE_ARMOR_BONUS_PERCENT:
    case ATTRIBUTE_STATS_ALL_BONUS:
    case ATTRIBUTE_HITPOINTS_FACTOR_VITALITY:
        return true;
    default:
        return false;
    }
}

std::optional<float> published_stat(AttribGroupID group, Attrib index) {
    if (!writable_stat(index) && !actor_formula(index)) return std::nullopt;
    FastAttribValue value;
    if (sFastAttribGroupGetCacheValue(sFastAttribGroupGet(group), FastAttribKey(index), value))
        return value.flValue;
    return cgarAttribDefs[index].tDefaultValue.flValue;
}
