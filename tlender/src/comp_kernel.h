// The shared kernel's color and math functions (svm_mix_color, svm_math, svm_map_range, hash_uint3...) for the
// compositor's CPU code: the shader nodes the compositor shares compute the same values.
#pragma once
#include "kernel/kernel_types.h"
struct KernelGlobals {
    const float* f;
};
static inline float kfetch(const KernelGlobals* kg, int i) { return kg->f[i]; }
#include "kernel/kernel_svm_tex.h"
