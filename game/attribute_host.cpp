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
#include <string>
#include "X/Common/BBEUtil.h"
using GameBalanceType = int32;
#include "formula_types.inc"

#include "attribute_types.inc"

static struct { FastAttribAppGlobals* ptFastAttribGlobals; } sgtAppGlobals;

// Local function indices are shared by compilation and evaluation in this
// process only. No external bytecode or expressions enter this fixture.
#include "formula_math.inc"
static const TFunctionEvaluateTable BBEFunctions[] = {
    {"Max", BBEFunctionMax, 2}, {"FLOOR", BBEFunctionFloor, 1},
    {"Min", BBEFunctionMin, 2}, {"Pin", BBEFunctionPin, 3}, {"", nullptr, 0}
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
    std::string token(name);
    const bool aggregate = token.ends_with(".Agg");
    const bool unparameterized = token.ends_with("#NONE");
    if (aggregate) token.resize(token.size() - 4);
    if (unparameterized) token.resize(token.size() - 5);
    const auto index = StringToAttrib(token.c_str());
    if (!index)
        throw std::logic_error("unsupported formula identifier");
    const auto type = cgarAttribDefs[index].eParameterType;
    if (type != -1 && type != 10) throw std::logic_error("unsupported parameter");
    // The evaluator substitutes the current resource type for an unspecified
    // parameter. #NONE addresses the shared level even from inside a pool.
    const int parameter = type == 10 && !unparameterized ? -2 : 0xfffff;
    const int source = aggregate ? ATTRIBVALUE_AGG : ATTRIBVALUE_TOTAL;
    *constant = FALSE;
    *wide = TRUE;
    const IdentifierResult result{BBE_IDENTIFIER_FAST_ATTRIB, {index, parameter, source << 16}};
    std::memcpy(dest, &result, sizeof(result));
    return TRUE;
}

#include "formula_engine.inc"
namespace recovered {
#include "formula_compile.inc"
}
static bool actor_formula(Attrib index) {
    switch (index) {
    case ATTRIBUTE_HITPOINTS_CUR:
    case ATTRIBUTE_HITPOINTS_TOTAL_FROM_LEVEL:
    case ATTRIBUTE_HITPOINTS_MAX_TOTAL:
    case ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND_SUBTOTAL:
    case ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND_TOTAL:
    case ATTRIBUTE_RESOURCE_CUR:
    case ATTRIBUTE_RESOURCE_MAX_TOTAL:
    case ATTRIBUTE_RESOURCE_MAX_PERCENT_BONUS:
    case ATTRIBUTE_RESOURCE_EFFECTIVE_MAX:
    case ATTRIBUTE_RESOURCE_REGEN_TOTAL:
        return true;
    }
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
    case ATTRIBUTE_HITPOINTS_FACTOR_LEVEL:
    case ATTRIBUTE_HITPOINTS_MAX:
    case ATTRIBUTE_HITPOINTS_MAX_BONUS:
    case ATTRIBUTE_HITPOINTS_MAX_PERCENT_BONUS:
    case ATTRIBUTE_HITPOINTS_MAX_PERCENT_BONUS_ITEM:
    case ATTRIBUTE_HITPOINTS_MAX_PERCENT_BONUS_MULTIPLICATIVE:
    case ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND:
    case ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND_BONUS:
    case ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND_BONUS_FROM_SKILLS:
    case ATTRIBUTE_HITPOINTS_REGEN_BONUS_PERCENT:
    case ATTRIBUTE_HITPOINTS_REGEN_REDUCTION_PERCENT:
    case ATTRIBUTE_HITPOINTS_REGEN_PER_SECOND_HEALTH_GLOBE:
    case ATTRIBUTE_BONUS_HEALING_RECEIVED_PERCENT:
    case ATTRIBUTE_REDUCED_HEALING_RECEIVED_PERCENT:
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
    if (cgarAttribDefs[index].eParameterType != -1) return std::nullopt;
    return published_pool(group, FastAttribKey(index));
}

float published_pool(AttribGroupID group, FastAttribKey key) {
    FastAttribValue value;
    if (sFastAttribGroupGetCacheValue(sFastAttribGroupGet(group), key, value))
        return value.flValue;
    return cgarAttribDefs[KeyGetAttrib(key)].tDefaultValue.flValue;
}
