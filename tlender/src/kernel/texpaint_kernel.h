// The texturing's per-texel math in the common C/GLSL dialect (kernel_compat.h): compiled into texcomp.c / texbrush.c
// (the CPU compositor and brush: the render, the export, the tests, a device without the GPU path) and into
// shaders/texcomp.comp / texpaint.comp (the viewport), so both give the same texels.
//
// - Texel formats (texstore.h's TexPlaneFormat) decoded from 32-bit words.
// - Substance Painter's blending modes (layerstack.BlendingMode), on values in their stored space (0..1, sRGB for the
//   color channels like Substance's sRGB8 channels, encoded normals for the normal channel).
// - The layer stack of one channel as a small program (TKO_* ops, texcomp.c builds it from the layer tree): a stack of
//   (value, alpha) for the folders, the layer's content (its fill / paint / levels effects) and its mask.
//
// Each side defines before including this file:
//   TK_BASE_T              what addresses a block's words (C: const kuint*, GLSL: uint, a word offset in the pool)
//   TK_WORD(base, i)       word i of a block
//   TK_SAMPLE(plane, x, y, tile)  the decoded texel (TK4) of plane `plane` (the program's plane table) at a texel
//   TK_OP(i)               word i of the program
//   TK_CTX_ARG / TK_CTX_PASS  (optional) a parameter carried by tk_run to TK_SAMPLE / TK_OP (C: the CPU context)
#ifndef TEXPAINT_KERNEL_H
#define TEXPAINT_KERNEL_H

#include "kernel_compat.h"

#ifdef KERNEL_GLSL
#define TK4 vec4
#define tk4(a, b, c, d) vec4(a, b, c, d)
#define tk4_rgb(t) (t).xyz
#else
KSTRUCT(TK4)
struct TK4 {
    float x, y, z, w;
};
KFN TK4 tk4(float a, float b, float c, float d) {
    TK4 r;
    r.x = a;
    r.y = b;
    r.z = c;
    r.w = d;
    return r;
}
#define tk4_rgb(t) v3((t).x, (t).y, (t).z)
#endif

// --- Formats ---------------------------------------------------------------------------------------------------

#define TKF_R8 0
#define TKF_RG8 1
#define TKF_RGBA8 2
#define TKF_R16F 3
#define TKF_RG16F 4
#define TKF_RGBA16F 5
#define TKF_R32F 6

KFN float tk_unorm8(kuint w, int byte_index) {
    return KFLOAT((w >> KUINT(8 * byte_index)) & 255u) * (1.0f / 255.0f);
}
KFN kuint tk_pack_unorm8(float v) { return KUINT(clampf(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

#ifdef KERNEL_GLSL
KFN float tk_half(kuint w, int hi) {
    vec2 h = unpackHalf2x16(w);
    return hi != 0 ? h.y : h.x;
}
#else
KFN float tk_half(kuint w, int hi) {
    kuint h = hi != 0 ? (w >> 16u) : (w & 0xffffu);
    kuint sign = (h >> 15u) & 1u, e = (h >> 10u) & 31u, m = h & 1023u;
    float v;
    if (e == 0u) v = KFLOAT(m) * (1.0f / 16777216.0f); // 2^-24
    else if (e == 31u) v = m != 0u ? 0.0f : 65504.0f; // NaN -> 0, inf -> the largest half
    else v = ldexpf(1.0f + KFLOAT(m) * (1.0f / 1024.0f), KINT(e) - 15);
    return sign != 0u ? -v : v;
}
#endif

// Texel i (0 .. TEX_BLOCK_TEXELS - 1) of a block in format fmt, as (value rgb, coverage): R8 / R16F / R32F give
// (v, v, v, 1); RG8 / RG16F (v, v, v, coverage); RGBA (rgb, coverage).
KFN TK4 tk_decode(int fmt, TK_BASE_T base, int i) {
    if (fmt == TKF_R8) {
        float v = tk_unorm8(TK_WORD(base, i >> 2), i & 3);
        return tk4(v, v, v, 1.0f);
    }
    if (fmt == TKF_RG8) {
        kuint w = TK_WORD(base, i >> 1);
        int b = (i & 1) * 2;
        float v = tk_unorm8(w, b);
        return tk4(v, v, v, tk_unorm8(w, b + 1));
    }
    if (fmt == TKF_RGBA8) {
        kuint w = TK_WORD(base, i);
        return tk4(tk_unorm8(w, 0), tk_unorm8(w, 1), tk_unorm8(w, 2), tk_unorm8(w, 3));
    }
    if (fmt == TKF_R16F) {
        float v = tk_half(TK_WORD(base, i >> 1), i & 1);
        return tk4(v, v, v, 1.0f);
    }
    if (fmt == TKF_RG16F) {
        kuint w = TK_WORD(base, i);
        float v = tk_half(w, 0);
        return tk4(v, v, v, tk_half(w, 1));
    }
    if (fmt == TKF_RGBA16F) {
        kuint a = TK_WORD(base, 2 * i), b = TK_WORD(base, 2 * i + 1);
        return tk4(tk_half(a, 0), tk_half(a, 1), tk_half(b, 0), tk_half(b, 1));
    }
    float f = kint_as_float(KINT(TK_WORD(base, i)));
    return tk4(f, f, f, 1.0f);
}

#ifdef TK_SAMPLE_PROTO
TK_SAMPLE_PROTO;
#endif

// --- Color helpers ---------------------------------------------------------------------------------------------

KFN float tk_srgb_to_linear(float c) {
    return c <= 0.04045f ? c * (1.0f / 12.92f) : powf((c + 0.055f) * (1.0f / 1.055f), 2.4f);
}
KFN float tk_linear_to_srgb(float c) {
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(fmaxf(c, 0.0f), 1.0f / 2.4f) - 0.055f;
}
KFN vec3 tk_rgb_to_hsv(vec3 c) {
    float mx = fmaxf(c.x, fmaxf(c.y, c.z)), mn = fminf(c.x, fminf(c.y, c.z)), d = mx - mn;
    float h = 0.0f;
    if (d > 1e-8f) {
        if (mx == c.x) h = (c.y - c.z) / d;
        else if (mx == c.y) h = 2.0f + (c.z - c.x) / d;
        else h = 4.0f + (c.x - c.y) / d;
        h = h / 6.0f;
        if (h < 0.0f) h += 1.0f;
    }
    float s = mx > 1e-8f ? d / mx : 0.0f;
    return v3(h, s, mx);
}
KFN vec3 tk_hsv_to_rgb(vec3 hsv) {
    float h = (hsv.x - floorf(hsv.x)) * 6.0f, s = hsv.y, v = hsv.z;
    float f = h - floorf(h), p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
    int i = KINT(floorf(h));
    if (i == 0) return v3(v, t, p);
    if (i == 1) return v3(q, v, p);
    if (i == 2) return v3(p, v, t);
    if (i == 3) return v3(p, q, v);
    if (i == 4) return v3(t, p, v);
    return v3(v, p, q);
}

// --- Blending modes (texpaint.h's TexBlendMode, same numbers) ---------------------------------------------------

#define TKB_NORMAL 0
#define TKB_PASSTHROUGH 1
#define TKB_DISABLE 2
#define TKB_REPLACE 3
#define TKB_MULTIPLY 4
#define TKB_DIVIDE 5
#define TKB_INV_DIVIDE 6
#define TKB_DARKEN 7
#define TKB_LIGHTEN 8
#define TKB_LINEAR_DODGE 9
#define TKB_SUBTRACT 10
#define TKB_INV_SUBTRACT 11
#define TKB_DIFFERENCE 12
#define TKB_EXCLUSION 13
#define TKB_SIGNED_ADD 14
#define TKB_OVERLAY 15
#define TKB_SCREEN 16
#define TKB_LINEAR_BURN 17
#define TKB_COLOR_BURN 18
#define TKB_COLOR_DODGE 19
#define TKB_SOFT_LIGHT 20
#define TKB_HARD_LIGHT 21
#define TKB_VIVID_LIGHT 22
#define TKB_LINEAR_LIGHT 23
#define TKB_PIN_LIGHT 24
#define TKB_TINT 25
#define TKB_SATURATION 26
#define TKB_COLOR 27
#define TKB_VALUE 28
#define TKB_NORMAL_COMBINE 29
#define TKB_NORMAL_DETAIL 30
#define TKB_NORMAL_INV_DETAIL 31
#define TKB_COUNT 32

KFN float tk_color_burn(float b, float s) {
    if (b >= 1.0f) return 1.0f;
    if (s <= 0.0f) return 0.0f;
    return 1.0f - fminf(1.0f, (1.0f - b) / s);
}
KFN float tk_color_dodge(float b, float s) {
    if (b <= 0.0f) return 0.0f;
    if (s >= 1.0f) return 1.0f;
    return fminf(1.0f, b / (1.0f - s));
}
KFN float tk_soft_light(float b, float s) { // W3C compositing
    if (s <= 0.5f) return b - (1.0f - 2.0f * s) * b * (1.0f - b);
    float d = b <= 0.25f ? ((16.0f * b - 12.0f) * b + 4.0f) * b : sqrtf(fmaxf(b, 0.0f));
    return b + (2.0f * s - 1.0f) * (d - b);
}

// One component of a separable mode (b: below, s: the layer).
KFN float tk_blend1(int mode, float b, float s) {
    if (mode == TKB_MULTIPLY) return b * s;
    if (mode == TKB_DIVIDE) return b / fmaxf(s, 1e-6f);
    if (mode == TKB_INV_DIVIDE) return s / fmaxf(b, 1e-6f);
    if (mode == TKB_DARKEN) return fminf(b, s);
    if (mode == TKB_LIGHTEN) return fmaxf(b, s);
    if (mode == TKB_LINEAR_DODGE) return b + s;
    if (mode == TKB_SUBTRACT) return b - s;
    if (mode == TKB_INV_SUBTRACT) return s - b;
    if (mode == TKB_DIFFERENCE) return fabsf(b - s);
    if (mode == TKB_EXCLUSION) return b + s - 2.0f * b * s;
    if (mode == TKB_SIGNED_ADD) return b + (s - 0.5f) * 2.0f;
    if (mode == TKB_OVERLAY) return b < 0.5f ? 2.0f * b * s : 1.0f - 2.0f * (1.0f - b) * (1.0f - s);
    if (mode == TKB_SCREEN) return 1.0f - (1.0f - b) * (1.0f - s);
    if (mode == TKB_LINEAR_BURN) return b + s - 1.0f;
    if (mode == TKB_COLOR_BURN) return tk_color_burn(b, s);
    if (mode == TKB_COLOR_DODGE) return tk_color_dodge(b, s);
    if (mode == TKB_SOFT_LIGHT) return tk_soft_light(b, s);
    if (mode == TKB_HARD_LIGHT) return s < 0.5f ? 2.0f * b * s : 1.0f - 2.0f * (1.0f - b) * (1.0f - s);
    if (mode == TKB_VIVID_LIGHT) return s <= 0.5f ? tk_color_burn(b, 2.0f * s) : tk_color_dodge(b, 2.0f * s - 1.0f);
    if (mode == TKB_LINEAR_LIGHT) return b + 2.0f * s - 1.0f;
    if (mode == TKB_PIN_LIGHT) return s < 0.5f ? fminf(b, 2.0f * s) : fmaxf(b, 2.0f * s - 1.0f);
    return s; // Normal, Replace, Passthrough
}

KFN vec3 tk_normal_decode(vec3 c) { return v3(c.x * 2.0f - 1.0f, c.y * 2.0f - 1.0f, c.z * 2.0f - 1.0f); }
KFN vec3 tk_normal_encode(vec3 n) {
    vec3 u = v3_norm(n);
    if (v3_dot(u, u) < 0.5f) u = v3(0.0f, 0.0f, 1.0f);
    return v3(u.x * 0.5f + 0.5f, u.y * 0.5f + 0.5f, u.z * 0.5f + 0.5f);
}
// Whiteout (Normal Map Combine) and Reoriented Normal Mapping (Normal Map Detail; inverse: the roles swapped).
KFN vec3 tk_normal_whiteout(vec3 b, vec3 s) {
    vec3 n1 = tk_normal_decode(b), n2 = tk_normal_decode(s);
    return tk_normal_encode(v3(n1.x + n2.x, n1.y + n2.y, n1.z * n2.z));
}
KFN vec3 tk_normal_rnm(vec3 base, vec3 detail) {
    vec3 t = v3(base.x * 2.0f - 1.0f, base.y * 2.0f - 1.0f, base.z * 2.0f);
    vec3 u = v3(detail.x * -2.0f + 1.0f, detail.y * -2.0f + 1.0f, detail.z * 2.0f - 1.0f);
    vec3 r = v3_sub(v3_scale(t, v3_dot(t, u) / fmaxf(t.z, 1e-4f)), u);
    return tk_normal_encode(r);
}

// The blended value of the layer s over b, before the alpha (kind: 0 grayscale, 1 color, 2 normal).
KFN vec3 tk_blend(int mode, vec3 b, vec3 s, int kind) {
    if (mode == TKB_NORMAL_COMBINE) return kind == 2 ? tk_normal_whiteout(b, s) : s;
    if (mode == TKB_NORMAL_DETAIL) return kind == 2 ? tk_normal_rnm(b, s) : s;
    if (mode == TKB_NORMAL_INV_DETAIL) return kind == 2 ? tk_normal_rnm(s, b) : s;
    if (mode >= TKB_TINT && mode <= TKB_VALUE) {
        if (kind == 0) return mode == TKB_VALUE || mode == TKB_COLOR ? (mode == TKB_VALUE ? s : b) : b;
        vec3 hb = tk_rgb_to_hsv(b), hs = tk_rgb_to_hsv(s);
        if (mode == TKB_TINT) return tk_hsv_to_rgb(v3(hs.x, hb.y, hb.z));
        if (mode == TKB_SATURATION) return tk_hsv_to_rgb(v3(hb.x, hs.y, hb.z));
        if (mode == TKB_COLOR) return tk_hsv_to_rgb(v3(hs.x, hs.y, hb.z));
        return tk_hsv_to_rgb(v3(hb.x, hb.y, hs.z));
    }
    return v3(tk_blend1(mode, b.x, s.x), tk_blend1(mode, b.y, s.y), tk_blend1(mode, b.z, s.z));
}

// (value, alpha) of the layer folded over the stack below: `s` the layer's coverage (paint, content), `k` its opacity
// times its mask. Separable modes follow W3C compositing (a layer over transparency is the layer itself); Replace
// overwrites value and coverage; Disable leaves the stack.
KFN TK4 tk_fold(TK4 acc, vec3 v, float s, float k, int mode, int kind) {
    float a = s * k;
    if (mode == TKB_DISABLE || k <= 0.0f) return acc;
    vec3 b = tk4_rgb(acc);
    if (mode == TKB_REPLACE) {
        vec3 c = v3_mix(b, v, k);
        if (kind == 2) c = tk_normal_encode(tk_normal_decode(c));
        return tk4(c.x, c.y, c.z, kmix(acc.w, s, k));
    }
    if (a <= 0.0f) return acc;
    float ab = acc.w, ao = a + ab * (1.0f - a);
    vec3 bl = ab > 0.0f ? tk_blend(mode, b, v, kind) : v;
    vec3 c = v3_scale(v3_add(v3_add(v3_scale(v, a * (1.0f - ab)), v3_scale(bl, a * ab)), v3_scale(b, (1.0f - a) * ab)),
                      1.0f / fmaxf(ao, 1e-8f));
    if (kind == 2) c = tk_normal_encode(tk_normal_decode(c));
    return tk4(c.x, c.y, c.z, ao);
}

// A grayscale mask value folded over the mask below (a mask's effects; opacity k).
KFN float tk_fold_mask(float m, float v, float k, int mode) {
    if (mode == TKB_DISABLE || k <= 0.0f) return m;
    return kmix(m, tk_blend1(mode, m, v), ksaturate(k));
}

// Levels (Substance's Levels effect): input range, gamma (mid tone), output range.
KFN float tk_levels(float v, float in_lo, float in_hi, float gamma, float out_lo, float out_hi) {
    float t = ksaturate((v - in_lo) / fmaxf(in_hi - in_lo, 1e-6f));
    t = powf(t, 1.0f / fmaxf(gamma, 1e-3f));
    return kmix(out_lo, out_hi, t);
}

// --- The layer stack program -----------------------------------------------------------------------------------
// 8 words per op: code, a, b, c, f0, f1, f2, f3 (the f* are floats). A texel of one channel runs the whole program.

#define TKO_END 0
#define TKO_BASE 1          // the stack's bottom: f0..f2 the channel's default, alpha 1
#define TKO_GROUP_BEGIN 2   // a: 1 passthrough (the children blend on the stack), 0 isolated (start from nothing)
#define TKO_GROUP_END 3     // a blend, b use the mask, c passthrough; f0 opacity
#define TKO_CONTENT_BEGIN 4 // the layer's content starts empty
#define TKO_C_UNIFORM 5     // a blend; f0..f2 value, f3 opacity
#define TKO_C_PLANE 6       // a plane, b blend; f0 opacity, f1 value scale (multiplier), f2 1: invert
#define TKO_C_LEVELS 7      // f0 in min, f1 in max, f2 gamma, f3 out min, c (float bits) out max
#define TKO_MASK_BEGIN 8    // f0 the mask's background (0 black, 1 white)
#define TKO_M_UNIFORM 9     // a blend; f0 value, f1 opacity
#define TKO_M_PLANE 10      // a plane, b blend; f0 opacity, f1 1: invert, f2 channel (0 x, 3 w)
#define TKO_M_LEVELS 11     // as TKO_C_LEVELS on the mask
#define TKO_M_INVERT 12
#define TKO_LAYER 13        // a blend, b use the mask; f0 opacity
#define TKO_C_TINT 14       // the content times f0..f2 (a plane's value tinted, the color of a grayscale source)
#define TKO_OP_WORDS 8
#define TK_MAX_DEPTH 8

#ifndef TK_CTX_ARG
#define TK_CTX_ARG int tk_ctx_unused
#define TK_CTX_PASS 0
#endif

KFN float tk_opf(TK_CTX_ARG, int i) { return kint_as_float(KINT(TK_OP(i))); }

// The channel's texel (value, alpha) from the program at word `start` (kind: 0 grayscale, 1 color, 2 normal).
KFN TK4 tk_run(TK_CTX_ARG, int start, int x, int y, int tile, int kind) {
    TK4 st = tk4(0.0f, 0.0f, 0.0f, 0.0f);
    TK4 stack[TK_MAX_DEPTH];
    for (int i = 0; i < TK_MAX_DEPTH; i++) stack[i] = st;
    int sp = 0;
    TK4 ct = st;
    float m = 1.0f;
    int ip = start;
    for (int guard = 0; guard < 4096; guard++) {
        int code = KINT(TK_OP(ip));
        if (code == TKO_END) break;
        int a = KINT(TK_OP(ip + 1)), b = KINT(TK_OP(ip + 2));
        if (code == TKO_BASE) {
            st = tk4(tk_opf(TK_CTX_PASS, ip + 4), tk_opf(TK_CTX_PASS, ip + 5), tk_opf(TK_CTX_PASS, ip + 6), 1.0f);
        } else if (code == TKO_GROUP_BEGIN) {
            if (sp < TK_MAX_DEPTH) stack[sp] = st;
            sp++;
            if (a == 0) st = tk4(0.0f, 0.0f, 0.0f, 0.0f);
        } else if (code == TKO_GROUP_END) {
            sp--;
            TK4 below = stack[kmaxi(0, kmini(sp, TK_MAX_DEPTH - 1))];
            float k = tk_opf(TK_CTX_PASS, ip + 4) * (b != 0 ? m : 1.0f);
            int pass = KINT(TK_OP(ip + 3));
            if (pass != 0) { // passthrough: the children were blended on the stack; opacity and mask fade back to it
                vec3 c = v3_mix(tk4_rgb(below), tk4_rgb(st), ksaturate(k));
                if (kind == 2) c = tk_normal_encode(tk_normal_decode(c));
                st = tk4(c.x, c.y, c.z, kmix(below.w, st.w, ksaturate(k)));
            } else {
                st = tk_fold(below, tk4_rgb(st), st.w, k, a, kind);
            }
        } else if (code == TKO_CONTENT_BEGIN) {
            ct = tk4(0.0f, 0.0f, 0.0f, 0.0f);
        } else if (code == TKO_C_UNIFORM) {
            ct = tk_fold(ct, v3(tk_opf(TK_CTX_PASS, ip + 4), tk_opf(TK_CTX_PASS, ip + 5), tk_opf(TK_CTX_PASS, ip + 6)), 1.0f, tk_opf(TK_CTX_PASS, ip + 7), a, kind);
        } else if (code == TKO_C_PLANE) {
            TK4 s = TK_SAMPLE(a, x, y, tile);
            vec3 v = v3_scale(tk4_rgb(s), tk_opf(TK_CTX_PASS, ip + 5));
            if (tk_opf(TK_CTX_PASS, ip + 6) > 0.5f) v = v3_sub(v3_one(), v);
            ct = tk_fold(ct, v, s.w, tk_opf(TK_CTX_PASS, ip + 4), b, kind);
        } else if (code == TKO_C_TINT) {
            ct = tk4(ct.x * tk_opf(TK_CTX_PASS, ip + 4), ct.y * tk_opf(TK_CTX_PASS, ip + 5), ct.z * tk_opf(TK_CTX_PASS, ip + 6), ct.w);
        } else if (code == TKO_C_LEVELS || code == TKO_M_LEVELS) {
            float lo = tk_opf(TK_CTX_PASS, ip + 4), hi = tk_opf(TK_CTX_PASS, ip + 5), g = tk_opf(TK_CTX_PASS, ip + 6), olo = tk_opf(TK_CTX_PASS, ip + 7);
            float ohi = kint_as_float(KINT(TK_OP(ip + 3)));
            if (code == TKO_M_LEVELS) m = tk_levels(m, lo, hi, g, olo, ohi);
            else ct = tk4(tk_levels(ct.x, lo, hi, g, olo, ohi), tk_levels(ct.y, lo, hi, g, olo, ohi),
                          tk_levels(ct.z, lo, hi, g, olo, ohi), ct.w);
        } else if (code == TKO_MASK_BEGIN) {
            m = tk_opf(TK_CTX_PASS, ip + 4);
        } else if (code == TKO_M_UNIFORM) {
            m = tk_fold_mask(m, tk_opf(TK_CTX_PASS, ip + 4), tk_opf(TK_CTX_PASS, ip + 5), a);
        } else if (code == TKO_M_PLANE) {
            TK4 s = TK_SAMPLE(a, x, y, tile);
            float v = tk_opf(TK_CTX_PASS, ip + 6) > 2.5f ? s.w : s.x;
            if (tk_opf(TK_CTX_PASS, ip + 5) > 0.5f) v = 1.0f - v;
            m = tk_fold_mask(m, v, tk_opf(TK_CTX_PASS, ip + 4), b);
        } else if (code == TKO_M_INVERT) {
            m = 1.0f - m;
        } else if (code == TKO_LAYER) {
            float k = tk_opf(TK_CTX_PASS, ip + 4) * (b != 0 ? ksaturate(m) : 1.0f);
            st = tk_fold(st, tk4_rgb(ct), ct.w, k, a, kind);
        }
        ip += TKO_OP_WORDS;
    }
    return st;
}

// The tangent-space normal of a height field at a texel from its 4 neighbors (Substance's height -> normal: the
// slope in texels times the strength), encoded (OpenGL, +Y up).
KFN vec3 tk_height_normal(float hl, float hr, float hd, float hu, float strength) {
    vec3 n = v3((hl - hr) * strength, (hd - hu) * strength, 1.0f);
    return tk_normal_encode(n);
}

// --- Brushes ---------------------------------------------------------------------------------------------------

// The brush falloff at distance d (0 center .. 1 edge) for a hardness h (Substance's: 1 a hard disc, 0 a soft dot).
KFN float tk_falloff(float d, float hardness) {
    if (d >= 1.0f) return 0.0f;
    float h = clampf(hardness, 0.0f, 0.999f);
    if (d <= h) return 1.0f;
    float t = (d - h) / (1.0f - h);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

// The stroke's opacity at a texel after one more dab of weight w (flow times falloff times the alpha), capped by the
// stroke opacity (Substance's Flow and Stroke opacity).
KFN float tk_stroke_alpha(float before, float w, float cap) {
    return before >= cap ? before : before + ksaturate(w) * (cap - before);
}

#endif
