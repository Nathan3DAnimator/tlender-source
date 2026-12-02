// Image textures (Cycles' svm_image_texture and its CPU image lookups): texel addressing with the
// extension modes, Closest / Linear interpolation, alpha unassociation and sRGB decoding, both done
// after interpolation as Cycles does for byte images.
#ifndef KERNEL_IMAGE_H
#define KERNEL_IMAGE_H

#include "kernel_globals.h"
#include "kernel_svm_types.h"

KSTRUCT(KTexel)
struct KTexel {
    vec3 rgb;
    float a;
};

KFN KTexel texel_make(vec3 rgb, float a) {
    KTexel t;
    t.rgb = rgb;
    t.a = a;
    return t;
}

KFN KTexel texel_unpack(kuint p) {
    float s = 1.0f / 255.0f;
    return texel_make(v3(KFLOAT(p & 255u) * s, KFLOAT((p >> 8u) & 255u) * s, KFLOAT((p >> 16u) & 255u) * s),
                      KFLOAT(p >> 24u) * s);
}

// Radiance's RGBE (KIMG_FORMAT_RGBE): mantissas in the three low bytes, the shared exponent in the high one.
KFN KTexel texel_unpack_rgbe(kuint p) {
    kuint e = p >> 24u;
    if (e == 0u) return texel_make(v3_zero(), 1.0f);
    float f = exp2f(KFLOAT(KINT(e) - (128 + 8)));
    return texel_make(v3((KFLOAT(p & 255u) + 0.5f) * f, (KFLOAT((p >> 8u) & 255u) + 0.5f) * f, (KFLOAT((p >> 16u) & 255u) + 0.5f) * f), 1.0f);
}

KFN KTexel texel_lerp(KTexel a, KTexel b, float t) {
    return texel_make(v3_mix(a.rgb, b.rgb, t), kmix(a.a, b.a, t));
}

// Texel index along one axis for the extension mode, -1 outside the image (Clip). Done in floats:
// GLSL leaves % and / of negative integers undefined.
KFN int image_wrap(float i, float n, int ext) {
    if (ext == IMAGE_EXT_REPEAT) {
        i = i - n * floorf(i / n);
    } else if (ext == IMAGE_EXT_MIRROR) {
        i = i - 2.0f * n * floorf(i / (2.0f * n));
        if (i >= n) i = 2.0f * n - 1.0f - i;
    } else if (ext == IMAGE_EXT_EXTEND) {
        i = clampf(i, 0.0f, n - 1.0f);
    } else if (i < 0.0f || i >= n) {
        return -1;
    }
    return kmini(kmaxi(KINT(i), 0), KINT(n) - 1);
}

KFN KTexel image_texel(KG_ARG, int base, int w, float x, float y, float fw, float fh, int ext, int fmt) {
    int ix = image_wrap(x, fw, ext), iy = image_wrap(y, fh, ext);
    if (ix < 0 || iy < 0) return texel_make(v3_zero(), 0.0f);
    if (fmt == KIMG_FORMAT_RGBA16) {
        int at = base + (iy * w + ix) * 2;
        kuint a = ktex_fetch(kg, at), b = ktex_fetch(kg, at + 1);
        float s = 1.0f / 65535.0f;
        return texel_make(v3(KFLOAT(a & 65535u) * s, KFLOAT(a >> 16u) * s, KFLOAT(b & 65535u) * s), KFLOAT(b >> 16u) * s);
    }
    kuint p = ktex_fetch(kg, base + iy * w + ix);
    return fmt == KIMG_FORMAT_RGBE ? texel_unpack_rgbe(p) : texel_unpack(p);
}

KFN float srgb_to_linear(float c) {
    if (c < 0.04045f) return c < 0.0f ? 0.0f : c * (1.0f / 12.92f);
    return powf((c + 0.055f) * (1.0f / 1.055f), 2.4f);
}

// Color and alpha of image `id` at (u, v), with v = 0 at the bottom row.
KFN KTexel image_lookup(KG_ARG, int id, float u, float v, int interp, int ext, int flags) {
    if (id < 0 || id >= kd_int(kg, KD_NUM_IMAGES)) return texel_make(v3(1.0f, 0.0f, 1.0f), 1.0f); // missing: magenta
    int rec = kd_int(kg, KD_IMAGE_OFFSET) + id * KIMG_SIZE;
    int ntiles = kfetch_int(kg, rec + KIMG_TILES);
    if (ntiles > 0) {
        // UDIM (Cycles' svm_node_tex_image): the tile under the UVs, whose corner becomes the origin. The integer parts
        // are truncated like Cycles' (int) casts, so (-1, 0) still reads the first column and row; outside every tile:
        // magenta.
        int first = kfetch_int(kg, rec + KIMG_OFFSET);
        rec = -1;
        if (u > -1.0f && v > -1.0f && u < 10.0f && v < 100.0f) {
            int tx = KINT(u), ty = KINT(v);
            int tile = 1001 + tx + 10 * ty, lo = 0, hi = ntiles - 1;
            while (lo <= hi) {
                int mid = (lo + hi) / 2;
                int n = kfetch_int(kg, first + mid * KIMG_SIZE + KIMG_TILES);
                if (n == tile) {
                    rec = first + mid * KIMG_SIZE;
                    break;
                }
                if (n < tile) lo = mid + 1;
                else hi = mid - 1;
            }
            u -= KFLOAT(tx);
            v -= KFLOAT(ty);
        }
        if (rec < 0) return texel_make(v3(1.0f, 0.0f, 1.0f), 1.0f);
    }
    int base = kfetch_int(kg, rec + KIMG_OFFSET), w = kfetch_int(kg, rec + KIMG_WIDTH), h = kfetch_int(kg, rec + KIMG_HEIGHT);
    int fmt = kfetch_int(kg, rec + KIMG_FORMAT);
    float fw = KFLOAT(w), fh = KFLOAT(h);
    KTexel r;
    if (ext == IMAGE_EXT_CLIP && (u < 0.0f || v < 0.0f || u > 1.0f || v > 1.0f)) {
        r = texel_make(v3_zero(), 0.0f);
    } else if (interp == IMAGE_INTERP_CLOSEST) {
        r = image_texel(kg, base, w, floorf(u * fw), floorf(v * fh), fw, fh, ext, fmt);
    } else {
        float x = u * fw - 0.5f, y = v * fh - 0.5f;
        float x0 = floorf(x), y0 = floorf(y), tx = x - x0, ty = y - y0;
        KTexel a = texel_lerp(image_texel(kg, base, w, x0, y0, fw, fh, ext, fmt), image_texel(kg, base, w, x0 + 1.0f, y0, fw, fh, ext, fmt), tx);
        KTexel b = texel_lerp(image_texel(kg, base, w, x0, y0 + 1.0f, fw, fh, ext, fmt),
                              image_texel(kg, base, w, x0 + 1.0f, y0 + 1.0f, fw, fh, ext, fmt), tx);
        r = texel_lerp(a, b, ty);
    }
    if ((flags & IMAGE_FLAG_UNASSOCIATE) != 0 && r.a != 1.0f && r.a != 0.0f) r.rgb = v3_scale(r.rgb, 1.0f / r.a);
    if ((flags & IMAGE_FLAG_SRGB) != 0) r.rgb = v3(srgb_to_linear(r.rgb.x), srgb_to_linear(r.rgb.y), srgb_to_linear(r.rgb.z));
    return r;
}

#endif
