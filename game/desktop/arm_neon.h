#pragma once
#include <intrin.h>
#define SIMDE_ARM_NEON_A32V7_ENABLE_NATIVE_ALIASES
#define SIMDE_ARM_NEON_A32V8_ENABLE_NATIVE_ALIASES
#define SIMDE_ARM_NEON_A64V8_ENABLE_NATIVE_ALIASES
#include <simde/arm/neon.h>
// Compound vector literals contain commas. Forward to the function directly.
#undef vcombine_f32
#define vcombine_f32 simde_vcombine_f32
static_assert(sizeof(float32x4_t) == 16 && alignof(float32x4_t) == 16);
