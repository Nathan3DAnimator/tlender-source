// Four floats at a time for the F12's pixel loop (gpencil_render.c, its only user): SSE2 on the PC, NEON on 64-bit ARM
// (Tlender Mobile), plain C elsewhere. Every operation is the IEEE one per lane, so a pixel's value does not depend on
// the lane it falls in. Masks come from gp4_ge / gp4_gt and go through gp4_and / gp4_select / gp4_bits only.
#pragma once

#if defined(_M_X64) || defined(__x86_64__) || defined(__SSE2__)
#include <emmintrin.h>
typedef __m128 Gp4;
static inline Gp4 gp4_set1(float a) { return _mm_set1_ps(a); }
static inline Gp4 gp4_set(float a, float b, float c, float d) { return _mm_setr_ps(a, b, c, d); }
static inline void gp4_store(float out[4], Gp4 a) { _mm_storeu_ps(out, a); }
static inline Gp4 gp4_add(Gp4 a, Gp4 b) { return _mm_add_ps(a, b); }
static inline Gp4 gp4_sub(Gp4 a, Gp4 b) { return _mm_sub_ps(a, b); }
static inline Gp4 gp4_mul(Gp4 a, Gp4 b) { return _mm_mul_ps(a, b); }
static inline Gp4 gp4_div(Gp4 a, Gp4 b) { return _mm_div_ps(a, b); }
static inline Gp4 gp4_min(Gp4 a, Gp4 b) { return _mm_min_ps(a, b); }
static inline Gp4 gp4_max(Gp4 a, Gp4 b) { return _mm_max_ps(a, b); }
static inline Gp4 gp4_sqrt(Gp4 a) { return _mm_sqrt_ps(a); }
static inline Gp4 gp4_ge(Gp4 a, Gp4 b) { return _mm_cmpge_ps(a, b); }
static inline Gp4 gp4_gt(Gp4 a, Gp4 b) { return _mm_cmpgt_ps(a, b); }
static inline Gp4 gp4_and(Gp4 a, Gp4 b) { return _mm_and_ps(a, b); }
static inline Gp4 gp4_select(Gp4 mask, Gp4 yes, Gp4 no) { return _mm_or_ps(_mm_and_ps(mask, yes), _mm_andnot_ps(mask, no)); }
static inline int gp4_bits(Gp4 mask) { return _mm_movemask_ps(mask); }

#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
typedef float32x4_t Gp4;
static inline Gp4 gp4_set1(float a) { return vdupq_n_f32(a); }
static inline Gp4 gp4_set(float a, float b, float c, float d) {
    const float v[4] = { a, b, c, d };
    return vld1q_f32(v);
}
static inline void gp4_store(float out[4], Gp4 a) { vst1q_f32(out, a); }
static inline Gp4 gp4_add(Gp4 a, Gp4 b) { return vaddq_f32(a, b); }
static inline Gp4 gp4_sub(Gp4 a, Gp4 b) { return vsubq_f32(a, b); }
static inline Gp4 gp4_mul(Gp4 a, Gp4 b) { return vmulq_f32(a, b); }
static inline Gp4 gp4_div(Gp4 a, Gp4 b) { return vdivq_f32(a, b); }
static inline Gp4 gp4_min(Gp4 a, Gp4 b) { return vminq_f32(a, b); }
static inline Gp4 gp4_max(Gp4 a, Gp4 b) { return vmaxq_f32(a, b); }
static inline Gp4 gp4_sqrt(Gp4 a) { return vsqrtq_f32(a); }
static inline Gp4 gp4_ge(Gp4 a, Gp4 b) { return vreinterpretq_f32_u32(vcgeq_f32(a, b)); }
static inline Gp4 gp4_gt(Gp4 a, Gp4 b) { return vreinterpretq_f32_u32(vcgtq_f32(a, b)); }
static inline Gp4 gp4_and(Gp4 a, Gp4 b) {
    return vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(a), vreinterpretq_u32_f32(b)));
}
static inline Gp4 gp4_select(Gp4 mask, Gp4 yes, Gp4 no) { return vbslq_f32(vreinterpretq_u32_f32(mask), yes, no); }
static inline int gp4_bits(Gp4 mask) {
    static const uint32_t bit[4] = { 1, 2, 4, 8 };
    return (int)vaddvq_u32(vandq_u32(vreinterpretq_u32_f32(mask), vld1q_u32(bit)));
}

#else
#include <math.h>
typedef struct Gp4 {
    float v[4];
} Gp4; // a mask: 1 or 0 per lane
#define GP4_EACH(expr) \
    do { \
        Gp4 r; \
        for (int i = 0; i < 4; i++) r.v[i] = (expr); \
        return r; \
    } while (0)
static inline Gp4 gp4_set1(float a) { GP4_EACH(a); }
static inline Gp4 gp4_set(float a, float b, float c, float d) {
    Gp4 r = { { a, b, c, d } };
    return r;
}
static inline void gp4_store(float out[4], Gp4 a) {
    for (int i = 0; i < 4; i++) out[i] = a.v[i];
}
static inline Gp4 gp4_add(Gp4 a, Gp4 b) { GP4_EACH(a.v[i] + b.v[i]); }
static inline Gp4 gp4_sub(Gp4 a, Gp4 b) { GP4_EACH(a.v[i] - b.v[i]); }
static inline Gp4 gp4_mul(Gp4 a, Gp4 b) { GP4_EACH(a.v[i] * b.v[i]); }
static inline Gp4 gp4_div(Gp4 a, Gp4 b) { GP4_EACH(a.v[i] / b.v[i]); }
static inline Gp4 gp4_min(Gp4 a, Gp4 b) { GP4_EACH(a.v[i] < b.v[i] ? a.v[i] : b.v[i]); }
static inline Gp4 gp4_max(Gp4 a, Gp4 b) { GP4_EACH(a.v[i] > b.v[i] ? a.v[i] : b.v[i]); }
static inline Gp4 gp4_sqrt(Gp4 a) { GP4_EACH(sqrtf(a.v[i])); }
static inline Gp4 gp4_ge(Gp4 a, Gp4 b) { GP4_EACH(a.v[i] >= b.v[i] ? 1.0f : 0.0f); }
static inline Gp4 gp4_gt(Gp4 a, Gp4 b) { GP4_EACH(a.v[i] > b.v[i] ? 1.0f : 0.0f); }
static inline Gp4 gp4_and(Gp4 a, Gp4 b) { GP4_EACH(a.v[i] != 0.0f && b.v[i] != 0.0f ? 1.0f : 0.0f); }
static inline Gp4 gp4_select(Gp4 m, Gp4 yes, Gp4 no) { GP4_EACH(m.v[i] != 0.0f ? yes.v[i] : no.v[i]); }
static inline int gp4_bits(Gp4 m) {
    return (m.v[0] != 0.0f) | (m.v[1] != 0.0f) << 1 | (m.v[2] != 0.0f) << 2 | (m.v[3] != 0.0f) << 3;
}
#undef GP4_EACH
#endif
