// Procedural texture functions of the texture layers (texgen.c), in the common C/GLSL dialect (kernel_compat.h) so
// that a compute shader can run them too. Everything works in "cell" units: x, y = uv * cells; a period > 0 wraps
// the lattice (seamless tiling of the UV square: cells is an integer), 0 = no wrap (triplanar on the baked positions).
// Deterministic from the seed. Outputs are 0..1 unless said otherwise.
#ifndef TEXGEN_KERNEL_H
#define TEXGEN_KERNEL_H

#include "kernel_compat.h"

// floor / min / max without library calls (MSVC calls floorf, fminf and fmaxf as functions; GLSL has built-ins).
#ifdef KERNEL_GLSL
#define tg_floor(x) floor(x)
#define tg_min(a, b) min(a, b)
#define tg_max(a, b) max(a, b)
#else
static inline float tg_floor(float x) { // |x| < 2^31
    float t = (float)(int)x;
    return t > x ? t - 1.0f : t;
}
static inline float tg_min(float a, float b) { return a < b ? a : b; }
static inline float tg_max(float a, float b) { return a > b ? a : b; }
#endif

// --- Hashing ------------------------------------------------------------------------------------------------------

KFN kuint tg_hash1(kuint x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}
KFN kuint tg_hash3(kuint x, kuint y, kuint z) {
    kuint h = x * 0x8da6b343u + y * 0xd8163841u + z * 0xcb1ab31fu;
    h ^= h >> 16u;
    h *= 0x7feb352du;
    h ^= h >> 15u;
    h *= 0x846ca68bu;
    h ^= h >> 16u;
    return h;
}
KFN float tg_u01(kuint h) { return KFLOAT(h >> 8u) * (1.0f / 16777216.0f); }
KFN int tg_wrap(int i, int p) {
    if (p <= 0 || (i >= 0 && i < p)) return i;
    int r = i - (i / p) * p;
    return r < 0 ? r + p : r;
}
// The lattice index after a wrapped one (the next cell, back to 0 at the period).
KFN int tg_next(int i, int p) { return (p > 0 && i + 1 >= p) ? 0 : i + 1; }
KFN int tg_prev(int i, int p) { return (p > 0 && i == 0) ? p - 1 : i - 1; }
KFN float tg_fract(float x) { return x - tg_floor(x); }
KFN float tg_fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }
KFN float tg_saturate(float x) { return clampf(x, 0.0f, 1.0f); }
KFN float tg_smooth(float e0, float e1, float x) {
    float t = tg_saturate((x - e0) / (e1 - e0 != 0.0f ? e1 - e0 : 1e-6f));
    return t * t * (3.0f - 2.0f * t);
}
// Contrast around 0.5 and a brightness offset (the procedurals' "contrast" / "balance").
KFN float tg_contrast(float v, float contrast, float balance) {
    float k = contrast >= 0.0f ? 1.0f + contrast * 4.0f : 1.0f / (1.0f - contrast * 4.0f);
    return tg_saturate((v - 0.5f) * k + 0.5f + balance);
}
// A mask from a value: `level` 0..1 how much is kept (0 none, 1 all), `contrast` 0..1 how sharp the edge is.
KFN float tg_level(float x, float level, float contrast) {
    float t = 1.0f - level, w = (1.0f - tg_saturate(contrast)) * 0.5f + 0.002f;
    return tg_smooth(t - w, t + w, x);
}

// A fixed permutation of 0..255, twice: the lattice hash of the gradient noise (3 table reads per corner instead of
// multiplies).
#ifdef KERNEL_GLSL
// TG_PERM_SHARED: the shader keeps a copy in shared memory named tg_perm (an indexed constant array is per-thread
// local memory on some GPUs), filled from tg_perm_c
#ifdef TG_PERM_SHARED
const uint tg_perm_c[512] = uint[](
#else
const uint tg_perm[512] = uint[](
#endif
    235u,14u,65u,95u,162u,158u,108u,213u,232u,76u,187u,116u,90u,209u,96u,37u,204u,111u,7u,15u,159u,147u,64u,82u,
    120u,240u,164u,23u,165u,132u,149u,254u,63u,21u,119u,29u,244u,60u,97u,74u,52u,150u,1u,105u,157u,17u,200u,210u,
    78u,4u,24u,86u,247u,222u,104u,38u,245u,138u,237u,129u,92u,153u,118u,231u,91u,234u,142u,180u,226u,152u,0u,68u,
    32u,42u,94u,43u,115u,18u,242u,61u,202u,67u,212u,223u,57u,12u,85u,224u,214u,69u,106u,46u,177u,80u,28u,89u,
    190u,51u,203u,19u,243u,13u,173u,26u,161u,181u,205u,238u,172u,225u,192u,27u,99u,83u,114u,101u,113u,169u,56u,58u,
    211u,75u,117u,185u,143u,30u,174u,53u,33u,229u,9u,182u,253u,50u,249u,193u,133u,102u,255u,49u,236u,107u,93u,36u,
    10u,228u,167u,141u,206u,123u,70u,201u,241u,40u,189u,87u,195u,230u,127u,135u,41u,124u,59u,171u,44u,198u,155u,168u,
    72u,112u,25u,250u,134u,208u,218u,109u,144u,217u,233u,140u,77u,81u,154u,221u,239u,186u,220u,145u,48u,35u,227u,128u,
    183u,22u,197u,148u,188u,34u,71u,39u,136u,160u,176u,88u,5u,100u,3u,130u,54u,45u,121u,215u,194u,248u,216u,179u,
    146u,73u,31u,252u,166u,8u,98u,207u,126u,122u,251u,66u,139u,137u,110u,84u,219u,196u,47u,191u,6u,20u,79u,170u,
    199u,16u,11u,163u,184u,103u,125u,62u,2u,178u,246u,131u,55u,175u,156u,151u,235u,14u,65u,95u,162u,158u,108u,213u,
    232u,76u,187u,116u,90u,209u,96u,37u,204u,111u,7u,15u,159u,147u,64u,82u,120u,240u,164u,23u,165u,132u,149u,254u,
    63u,21u,119u,29u,244u,60u,97u,74u,52u,150u,1u,105u,157u,17u,200u,210u,78u,4u,24u,86u,247u,222u,104u,38u,
    245u,138u,237u,129u,92u,153u,118u,231u,91u,234u,142u,180u,226u,152u,0u,68u,32u,42u,94u,43u,115u,18u,242u,61u,
    202u,67u,212u,223u,57u,12u,85u,224u,214u,69u,106u,46u,177u,80u,28u,89u,190u,51u,203u,19u,243u,13u,173u,26u,
    161u,181u,205u,238u,172u,225u,192u,27u,99u,83u,114u,101u,113u,169u,56u,58u,211u,75u,117u,185u,143u,30u,174u,53u,
    33u,229u,9u,182u,253u,50u,249u,193u,133u,102u,255u,49u,236u,107u,93u,36u,10u,228u,167u,141u,206u,123u,70u,201u,
    241u,40u,189u,87u,195u,230u,127u,135u,41u,124u,59u,171u,44u,198u,155u,168u,72u,112u,25u,250u,134u,208u,218u,109u,
    144u,217u,233u,140u,77u,81u,154u,221u,239u,186u,220u,145u,48u,35u,227u,128u,183u,22u,197u,148u,188u,34u,71u,39u,
    136u,160u,176u,88u,5u,100u,3u,130u,54u,45u,121u,215u,194u,248u,216u,179u,146u,73u,31u,252u,166u,8u,98u,207u,
    126u,122u,251u,66u,139u,137u,110u,84u,219u,196u,47u,191u,6u,20u,79u,170u,199u,16u,11u,163u,184u,103u,125u,62u,
    2u,178u,246u,131u,55u,175u,156u,151u);
#else
static const kuint tg_perm[512] = {
    235u,14u,65u,95u,162u,158u,108u,213u,232u,76u,187u,116u,90u,209u,96u,37u,204u,111u,7u,15u,159u,147u,64u,82u,
    120u,240u,164u,23u,165u,132u,149u,254u,63u,21u,119u,29u,244u,60u,97u,74u,52u,150u,1u,105u,157u,17u,200u,210u,
    78u,4u,24u,86u,247u,222u,104u,38u,245u,138u,237u,129u,92u,153u,118u,231u,91u,234u,142u,180u,226u,152u,0u,68u,
    32u,42u,94u,43u,115u,18u,242u,61u,202u,67u,212u,223u,57u,12u,85u,224u,214u,69u,106u,46u,177u,80u,28u,89u,
    190u,51u,203u,19u,243u,13u,173u,26u,161u,181u,205u,238u,172u,225u,192u,27u,99u,83u,114u,101u,113u,169u,56u,58u,
    211u,75u,117u,185u,143u,30u,174u,53u,33u,229u,9u,182u,253u,50u,249u,193u,133u,102u,255u,49u,236u,107u,93u,36u,
    10u,228u,167u,141u,206u,123u,70u,201u,241u,40u,189u,87u,195u,230u,127u,135u,41u,124u,59u,171u,44u,198u,155u,168u,
    72u,112u,25u,250u,134u,208u,218u,109u,144u,217u,233u,140u,77u,81u,154u,221u,239u,186u,220u,145u,48u,35u,227u,128u,
    183u,22u,197u,148u,188u,34u,71u,39u,136u,160u,176u,88u,5u,100u,3u,130u,54u,45u,121u,215u,194u,248u,216u,179u,
    146u,73u,31u,252u,166u,8u,98u,207u,126u,122u,251u,66u,139u,137u,110u,84u,219u,196u,47u,191u,6u,20u,79u,170u,
    199u,16u,11u,163u,184u,103u,125u,62u,2u,178u,246u,131u,55u,175u,156u,151u,235u,14u,65u,95u,162u,158u,108u,213u,
    232u,76u,187u,116u,90u,209u,96u,37u,204u,111u,7u,15u,159u,147u,64u,82u,120u,240u,164u,23u,165u,132u,149u,254u,
    63u,21u,119u,29u,244u,60u,97u,74u,52u,150u,1u,105u,157u,17u,200u,210u,78u,4u,24u,86u,247u,222u,104u,38u,
    245u,138u,237u,129u,92u,153u,118u,231u,91u,234u,142u,180u,226u,152u,0u,68u,32u,42u,94u,43u,115u,18u,242u,61u,
    202u,67u,212u,223u,57u,12u,85u,224u,214u,69u,106u,46u,177u,80u,28u,89u,190u,51u,203u,19u,243u,13u,173u,26u,
    161u,181u,205u,238u,172u,225u,192u,27u,99u,83u,114u,101u,113u,169u,56u,58u,211u,75u,117u,185u,143u,30u,174u,53u,
    33u,229u,9u,182u,253u,50u,249u,193u,133u,102u,255u,49u,236u,107u,93u,36u,10u,228u,167u,141u,206u,123u,70u,201u,
    241u,40u,189u,87u,195u,230u,127u,135u,41u,124u,59u,171u,44u,198u,155u,168u,72u,112u,25u,250u,134u,208u,218u,109u,
    144u,217u,233u,140u,77u,81u,154u,221u,239u,186u,220u,145u,48u,35u,227u,128u,183u,22u,197u,148u,188u,34u,71u,39u,
    136u,160u,176u,88u,5u,100u,3u,130u,54u,45u,121u,215u,194u,248u,216u,179u,146u,73u,31u,252u,166u,8u,98u,207u,
    126u,122u,251u,66u,139u,137u,110u,84u,219u,196u,47u,191u,6u,20u,79u,170u,199u,16u,11u,163u,184u,103u,125u,62u,
    2u,178u,246u,131u,55u,175u,156u,151u };
#endif
KFN kuint tg_ph(kuint x, kuint y, kuint seed) {
    kuint a = tg_perm[((x & 255u) + (seed & 255u)) & 255u] + ((x >> 8u) & 255u);
    kuint b = tg_perm[(a + (y & 255u) + ((seed >> 8u) & 255u)) & 511u] + ((y >> 8u) & 255u);
    return tg_perm[(b + ((seed >> 16u) & 255u)) & 511u];
}

// --- Gradient noise (Perlin, the improved noise's gradients as Blender's noise_grad) -------------------------------

// The improved noise's 2D gradients (Blender's noise_grad for 2D: +-x +-2y, +-y +-2x) as a table: no branches on the
// hash (mispredicted, they cost more than the rest of an octave).
#ifdef KERNEL_GLSL
const float tg_g2x[8] = float[](1.0, -1.0, 1.0, -1.0, 2.0, 2.0, -2.0, -2.0);
const float tg_g2y[8] = float[](2.0, 2.0, -2.0, -2.0, 1.0, -1.0, 1.0, -1.0);
const float tg_g3x[16] = float[](1.0, -1.0, 1.0, -1.0, 1.0, -1.0, 1.0, -1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, -1.0, 0.0);
const float tg_g3y[16] = float[](1.0, 1.0, -1.0, -1.0, 0.0, 0.0, 0.0, 0.0, 1.0, -1.0, 1.0, -1.0, 1.0, -1.0, 1.0, -1.0);
const float tg_g3z[16] = float[](0.0, 0.0, 0.0, 0.0, 1.0, 1.0, -1.0, -1.0, 1.0, 1.0, -1.0, -1.0, 0.0, 1.0, 0.0, -1.0);
#else
static const float tg_g2x[8] = { 1, -1, 1, -1, 2, 2, -2, -2 };
static const float tg_g2y[8] = { 2, 2, -2, -2, 1, -1, 1, -1 };
static const float tg_g3x[16] = { 1, -1, 1, -1, 1, -1, 1, -1, 0, 0, 0, 0, 1, 0, -1, 0 };
static const float tg_g3y[16] = { 1, 1, -1, -1, 0, 0, 0, 0, 1, -1, 1, -1, 1, -1, 1, -1 };
static const float tg_g3z[16] = { 0, 0, 0, 0, 1, 1, -1, -1, 1, 1, -1, -1, 0, 1, 0, -1 };
#endif
KFN float tg_grad2(kuint h, float x, float y) { return tg_g2x[h & 7u] * x + tg_g2y[h & 7u] * y; }
KFN float tg_perlin2(float x, float y, int px, int py, kuint seed) {
    float fx = tg_floor(x), fy = tg_floor(y);
    int ix = KINT(fx), iy = KINT(fy);
    float tx = x - fx, ty = y - fy;
    int wx = tg_wrap(ix, px), wy = tg_wrap(iy, py);
    kuint x0 = KUINT(wx), x1 = KUINT(tg_next(wx, px));
    kuint y0 = KUINT(wy), y1 = KUINT(tg_next(wy, py));
    float g00 = tg_grad2(tg_ph(x0, y0, seed), tx, ty);
    float g10 = tg_grad2(tg_ph(x1, y0, seed), tx - 1.0f, ty);
    float g01 = tg_grad2(tg_ph(x0, y1, seed), tx, ty - 1.0f);
    float g11 = tg_grad2(tg_ph(x1, y1, seed), tx - 1.0f, ty - 1.0f);
    float u = tg_fade(tx), v = tg_fade(ty);
    return 0.6616f * kmix(kmix(g00, g10, u), kmix(g01, g11, u), v); // about -1..1
}
KFN float tg_grad3(kuint hash, float x, float y, float z) { // the improved noise's 12 (+4) gradients, by table
    kuint h = hash & 15u;
    return tg_g3x[h] * x + tg_g3y[h] * y + tg_g3z[h] * z;
}
KFN float tg_perlin3(vec3 p, kuint seed) {
    float fx = tg_floor(p.x), fy = tg_floor(p.y), fz = tg_floor(p.z);
    kuint X = KUINT(KINT(fx)), Y = KUINT(KINT(fy)), Z = KUINT(KINT(fz));
    float x = p.x - fx, y = p.y - fy, z = p.z - fz;
    float u = tg_fade(x), v = tg_fade(y), w = tg_fade(z);
    float a = kmix(tg_grad3(tg_hash3(X, Y, Z ^ seed), x, y, z), tg_grad3(tg_hash3(X + 1u, Y, Z ^ seed), x - 1.0f, y, z), u);
    float b = kmix(tg_grad3(tg_hash3(X, Y + 1u, Z ^ seed), x, y - 1.0f, z),
                   tg_grad3(tg_hash3(X + 1u, Y + 1u, Z ^ seed), x - 1.0f, y - 1.0f, z), u);
    float c = kmix(tg_grad3(tg_hash3(X, Y, (Z + 1u) ^ seed), x, y, z - 1.0f),
                   tg_grad3(tg_hash3(X + 1u, Y, (Z + 1u) ^ seed), x - 1.0f, y, z - 1.0f), u);
    float d = kmix(tg_grad3(tg_hash3(X, Y + 1u, (Z + 1u) ^ seed), x, y - 1.0f, z - 1.0f),
                   tg_grad3(tg_hash3(X + 1u, Y + 1u, (Z + 1u) ^ seed), x - 1.0f, y - 1.0f, z - 1.0f), u);
    return 0.982f * kmix(kmix(a, b, v), kmix(c, d, v), w);
}

// Fractal sum: each octave doubles the frequency (and the period, so it still tiles) and scales the amplitude by
// `roughness`; normalized to about -1..1.
KFN float tg_fbm2(float x, float y, int px, int py, int octaves, float roughness, kuint seed) {
    float sum = 0.0f, amp = 1.0f, norm = 0.0f, f = 1.0f;
    int ppx = px, ppy = py;
    for (int o = 0; o < octaves; o++) {
        sum += amp * tg_perlin2(x * f, y * f, ppx, ppy, seed + KUINT(o) * 0x51ed27u);
        norm += amp;
        amp *= roughness;
        f *= 2.0f;
        ppx *= 2;
        ppy *= 2;
    }
    return norm > 0.0f ? sum / norm : 0.0f;
}
KFN float tg_turb2(float x, float y, int px, int py, int octaves, float roughness, kuint seed) {
    float sum = 0.0f, amp = 1.0f, norm = 0.0f, f = 1.0f;
    int ppx = px, ppy = py;
    for (int o = 0; o < octaves; o++) {
        sum += amp * fabsf(tg_perlin2(x * f, y * f, ppx, ppy, seed + KUINT(o) * 0x51ed27u));
        norm += amp;
        amp *= roughness;
        f *= 2.0f;
        ppx *= 2;
        ppy *= 2;
    }
    return norm > 0.0f ? sum / norm : 0.0f;
}
KFN float tg_fbm3(vec3 p, int octaves, float roughness, kuint seed) {
    float sum = 0.0f, amp = 1.0f, norm = 0.0f;
    for (int o = 0; o < octaves; o++) {
        sum += amp * tg_perlin3(p, seed + KUINT(o) * 0x51ed27u);
        norm += amp;
        amp *= roughness;
        p = v3_scale(p, 2.0f);
    }
    return norm > 0.0f ? sum / norm : 0.0f;
}

// Value noise (smooth random values on the lattice).
KFN float tg_value2(float x, float y, int px, int py, kuint seed) {
    float fx = tg_floor(x), fy = tg_floor(y);
    int ix = KINT(fx), iy = KINT(fy);
    float u = tg_fade(x - fx), v = tg_fade(y - fy);
    int wx = tg_wrap(ix, px), wy = tg_wrap(iy, py);
    kuint x0 = KUINT(wx), x1 = KUINT(tg_next(wx, px));
    kuint y0 = KUINT(wy), y1 = KUINT(tg_next(wy, py));
    return kmix(kmix(tg_u01(tg_hash3(x0, y0, seed)), tg_u01(tg_hash3(x1, y0, seed)), u),
                kmix(tg_u01(tg_hash3(x0, y1, seed)), tg_u01(tg_hash3(x1, y1, seed)), u), v);
}

// --- Cellular (Worley) ---------------------------------------------------------------------------------------------

KSTRUCT(TgCell)
struct TgCell {
    float f1, f2; // distances to the nearest and second nearest feature points (cell units)
    kuint id;     // random id of the nearest one's cell
    float cx, cy; // the nearest feature point
};

KFN TgCell tg_cellular2(float x, float y, int px, int py, float jitter, kuint seed) {
    float fx = tg_floor(x), fy = tg_floor(y);
    int ix = KINT(fx), iy = KINT(fy);
    int cx0 = tg_wrap(ix, px), cy0 = tg_wrap(iy, py);
    int cxm = tg_prev(cx0, px), cxp = tg_next(cx0, px), cym = tg_prev(cy0, py), cyp = tg_next(cy0, py);
    float d1 = 1e18f, d2 = 1e18f, bx = 0.0f, by = 0.0f;
    kuint bh = 0u, sd = seed ^ 0x2c1b3c6du;
    for (int dy = -1; dy <= 1; dy++) {
        kuint wy = KUINT(dy < 0 ? cym : (dy == 0 ? cy0 : cyp));
        for (int dx = -1; dx <= 1; dx++) {
            kuint wx = KUINT(dx < 0 ? cxm : (dx == 0 ? cx0 : cxp));
            kuint h = tg_hash3(wx, wy, sd);
            float ox = fx + KFLOAT(dx) + 0.5f + (tg_u01(h) - 0.5f) * jitter;
            float oy = fy + KFLOAT(dy) + 0.5f + (KFLOAT(h & 0xFFFFu) * (1.0f / 65536.0f) - 0.5f) * jitter;
            float ddx = ox - x, ddy = oy - y;
            float d = ddx * ddx + ddy * ddy;
            bool nearer = d < d1; // selects, not branches (the order is random)
            d2 = nearer ? d1 : tg_min(d2, d);
            d1 = nearer ? d : d1;
            bh = nearer ? h : bh;
            bx = nearer ? ox : bx;
            by = nearer ? oy : by;
        }
    }
    TgCell c;
    c.f1 = sqrtf(d1);
    c.f2 = sqrtf(d2);
    c.id = tg_hash1(bh ^ 0x68e31da4u);
    c.cx = bx;
    c.cy = by;
    return c;
}

// --- Procedurals (cell units in, 0..1 out) -------------------------------------------------------------------------

KFN float tg_proc_perlin(float x, float y, int px, int py, int octaves, float roughness, kuint seed) {
    return tg_saturate(0.5f + 0.5f * tg_fbm2(x, y, px, py, octaves, roughness, seed));
}
KFN float tg_proc_clouds(float x, float y, int px, int py, int octaves, float roughness, kuint seed) {
    float v = 0.5f + 0.5f * tg_fbm2(x, y, px, py, octaves, roughness, seed);
    return tg_smooth(0.15f, 0.85f, v);
}
// mode 0 F1, 1 F2, 2 F2 - F1 (cell borders), 3 random gray per cell (Voronoi), 4 crystal (1 - F1 in the cell)
KFN float tg_proc_cellular(float x, float y, int px, int py, int mode, float jitter, kuint seed) {
    TgCell c = tg_cellular2(x, y, px, py, jitter, seed);
    if (mode == 0) return tg_saturate(c.f1);
    if (mode == 1) return tg_saturate(c.f2 * 0.8f);
    if (mode == 2) return tg_saturate((c.f2 - c.f1) * 2.0f);
    if (mode == 3) return tg_u01(c.id);
    return tg_saturate(1.0f - c.f1 * 1.4f);
}
// Soft gaussian spots on a jittered lattice.
KFN float tg_proc_gaussian(float x, float y, int px, int py, float size, kuint seed) {
    float fx = tg_floor(x), fy = tg_floor(y);
    int ix = KINT(fx), iy = KINT(fy);
    float s = 0.0f, sig = tg_max(size, 0.02f) * 0.5f;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            kuint h = tg_hash3(KUINT(tg_wrap(ix + dx, px)), KUINT(tg_wrap(iy + dy, py)), seed ^ 0x1b873593u);
            float ox = KFLOAT(ix + dx) + tg_u01(h), oy = KFLOAT(iy + dy) + tg_u01(tg_hash1(h));
            float a = 0.4f + 0.6f * tg_u01(tg_hash1(h + 7u));
            float d2 = (ox - x) * (ox - x) + (oy - y) * (oy - y);
            s += a * expf(-d2 / (2.0f * sig * sig));
        }
    return tg_saturate(s);
}
KFN float tg_proc_white(float x, float y, int px, int py, kuint seed) {
    int ix = tg_wrap(KINT(tg_floor(x)), px), iy = tg_wrap(KINT(tg_floor(y)), py);
    return tg_u01(tg_hash3(KUINT(ix), KUINT(iy), seed ^ 0x3c6ef372u));
}
KFN float tg_proc_bnw_spots(float x, float y, int px, int py, int octaves, float threshold, float softness, kuint seed) {
    float v = 0.5f + 0.5f * tg_fbm2(x, y, px, py, octaves, 0.55f, seed);
    float w = tg_max(softness, 0.001f) * 0.25f;
    return tg_smooth(threshold - w, threshold + w, v);
}
// Anisotropic noise: stretched along x by `ratio`.
KFN float tg_proc_aniso(float x, float y, int px, int py, int ratio, int octaves, kuint seed) {
    int r = kmaxi(ratio, 1);
    float v = tg_fbm2(x, y * KFLOAT(r), px, py * r, octaves, 0.5f, seed);
    return tg_saturate(0.5f + 0.6f * v);
}

// Domain warp of a point by fbm (cracks, marble, rust).
KFN float tg_warp_x(float x, float y, int px, int py, float amount, kuint seed) {
    return x + amount * tg_fbm2(x, y, px, py, 3, 0.5f, seed ^ 0x7f4a7c15u);
}
KFN float tg_warp_y(float x, float y, int px, int py, float amount, kuint seed) {
    return y + amount * tg_fbm2(x + 17.3f, y + 9.1f, px, py, 3, 0.5f, seed ^ 0x9e3779b9u);
}

// --- Grunges --------------------------------------------------------------------------------------------------------

// cos and sin of a in [-pi, pi] by parabolas (error ~1e-3): the scratches' random directions without trigonometry.
KFN float tg_fast_sin(float a) {
    float s = 1.27323954f * a - 0.405284735f * a * fabsf(a);
    return 0.225f * (s * fabsf(s) - s) + s;
}
KFN float tg_fast_cos(float a) {
    float b = a + 1.5707963f;
    if (b > 3.1415927f) b -= 6.2831853f;
    return tg_fast_sin(b);
}
// Scratches: in each cell a few random thin segments (length, width, angle and its randomness).
KFN float tg_grunge_scratches(float x, float y, int px, int py, float density, float len, float width, float angle,
                              float angle_rand, kuint seed) {
    float fx = tg_floor(x), fy = tg_floor(y);
    int ix = KINT(fx), iy = KINT(fy);
    int cx0 = tg_wrap(ix, px), cy0 = tg_wrap(iy, py);
    int cxm = tg_prev(cx0, px), cxp = tg_next(cx0, px), cym = tg_prev(cy0, py), cyp = tg_next(cy0, py);
    float ca0 = cosf(angle), sa0 = sinf(angle);
    float best = 0.0f;
    int per = 1 + KINT(density * 5.0f);
    for (int dy = -1; dy <= 1; dy++) {
        kuint wy = KUINT(dy < 0 ? cym : (dy == 0 ? cy0 : cyp));
        for (int dx = -1; dx <= 1; dx++) {
            kuint wx = KUINT(dx < 0 ? cxm : (dx == 0 ? cx0 : cxp));
            kuint h = tg_hash3(wx, wy, seed ^ 0x85ebca6bu);
            for (int k = 0; k < per; k++) {
                kuint h1 = tg_hash1(h + KUINT(k) * 0x27d4eb2fu), h2 = tg_hash1(h1 ^ 0x9e3779b9u);
                float ox = fx + KFLOAT(dx) + KFLOAT(h1 >> 16u) * (1.0f / 65536.0f);
                float oy = fy + KFLOAT(dy) + KFLOAT(h1 & 0xFFFFu) * (1.0f / 65536.0f);
                float l = len * (0.4f + 0.6f * KFLOAT(h2 & 0xFFFFu) * (1.0f / 65536.0f));
                float rx = x - ox, ry = y - oy;
                if (rx * rx + ry * ry > l * l) continue;
                float ra = (KFLOAT(h2 >> 16u) * (1.0f / 65536.0f) - 0.5f) * 6.2831853f * angle_rand;
                float cr = tg_fast_cos(ra), sr = tg_fast_sin(ra);
                float ca = ca0 * cr - sa0 * sr, sa = sa0 * cr + ca0 * sr;
                float along = rx * ca + ry * sa, across = -rx * sa + ry * ca;
                float taper = 1.0f - (along / l) * (along / l);
                float w = width * 0.02f * taper + 1e-4f;
                float v = 1.0f - tg_smooth(0.0f, w, fabsf(across));
                v *= 0.5f + 0.5f * tg_u01(h2 * 0x2c1b3c6du);
                best = tg_max(best, v);
            }
        }
    }
    return best;
}
// Stains: soft blobs from thresholded noise, darker at the rim.
KFN float tg_grunge_stains(float x, float y, int px, int py, float coverage, float softness, float ring, kuint seed) {
    float v = 0.5f + 0.5f * tg_fbm2(x, y, px, py, 5, 0.5f, seed);
    float t = 1.0f - coverage * 0.8f - 0.1f, w = 0.01f + softness * 0.15f;
    float m = tg_smooth(t - w, t + w, v);
    float rim = 1.0f - fabsf(m - 0.5f) * 2.0f;
    return tg_saturate(m * (1.0f - ring * 0.5f) + rim * ring * 0.8f);
}
KFN float tg_grunge_concrete(float x, float y, int px, int py, float roughness, float pits, kuint seed) {
    float base = 0.5f + 0.35f * tg_fbm2(x, y, px, py, 7, 0.45f + roughness * 0.3f, seed);
    TgCell c = tg_cellular2(x * 4.0f, y * 4.0f, px * 4, py * 4, 1.0f, seed ^ 0x165667b1u);
    float pit = (tg_u01(c.id) < pits * 0.6f) ? tg_smooth(0.05f, 0.25f, c.f1) : 1.0f;
    return tg_saturate(base * (0.4f + 0.6f * pit));
}
KFN float tg_grunge_rust(float x, float y, int px, int py, float coverage, int octaves, kuint seed) {
    float wx = tg_warp_x(x, y, px, py, 0.6f, seed), wy = tg_warp_y(x, y, px, py, 0.6f, seed);
    float v = 0.5f + 0.5f * tg_fbm2(wx, wy, px, py, octaves, 0.6f, seed ^ 0xd3a2646cu);
    float spots = tg_proc_cellular(x * 2.0f, y * 2.0f, px * 2, py * 2, 0, 1.0f, seed);
    float t = 1.0f - coverage;
    return tg_saturate(tg_smooth(t - 0.15f, t + 0.15f, v * 0.8f + (1.0f - spots) * 0.25f));
}
// Leaks: vertical streaks (along -v), each with its own length.
KFN float tg_grunge_leaks(float x, float y, int px, int py, float density, float len, kuint seed) {
    float col = x * 8.0f;
    int ic = KINT(tg_floor(col));
    float s = 0.0f;
    for (int k = -1; k <= 1; k++) {
        kuint h = tg_hash3(KUINT(tg_wrap(ic + k, px * 8)), 0u, seed ^ 0x6c8e9cf5u);
        if (tg_u01(h) > density) continue;
        float cx = KFLOAT(ic + k) + tg_u01(tg_hash1(h));
        float w = 0.15f + 0.35f * tg_u01(tg_hash1(h ^ 9u));
        float top = tg_u01(tg_hash1(h ^ 5u)) * KFLOAT(kmaxi(py, 1));
        float l = len * (0.3f + 0.7f * tg_u01(tg_hash1(h ^ 6u))) * KFLOAT(kmaxi(py, 1)) * 0.7f;
        float d = top - y; // below the start
        if (py > 0) d = d - tg_floor(d / KFLOAT(py)) * KFLOAT(py);
        if (d < 0.0f || d > l) continue;
        float fade = 1.0f - d / l;
        float across = fabsf(col - cx) / w;
        float wig = 0.15f * tg_perlin2(col * 0.5f, y * 3.0f, px * 4, py * 3, seed);
        s = tg_max(s, (1.0f - tg_smooth(0.6f, 1.0f, across + wig)) * fade);
    }
    return tg_saturate(s);
}
KFN float tg_grunge_dirt(float x, float y, int px, int py, float coverage, kuint seed) {
    float a = 0.5f + 0.5f * tg_fbm2(x, y, px, py, 6, 0.6f, seed);
    float b = tg_turb2(x * 3.0f, y * 3.0f, px * 3, py * 3, 4, 0.5f, seed ^ 0x2545f491u);
    float t = 1.0f - coverage;
    return tg_saturate(tg_smooth(t - 0.2f, t + 0.2f, a * 0.75f + b * 0.4f));
}
// Spatter / spots: round drops of random sizes.
KFN float tg_grunge_spots(float x, float y, int px, int py, float density, float size, kuint seed) {
    TgCell c = tg_cellular2(x, y, px, py, 1.0f, seed ^ 0x1f83d9abu);
    float r = size * 0.45f * (0.3f + 0.7f * tg_u01(c.id));
    if (tg_u01(tg_hash1(c.id)) > density) return 0.0f;
    float edge = 0.6f * tg_perlin2(x * 6.0f, y * 6.0f, px * 6, py * 6, seed) * r * 0.4f;
    return 1.0f - tg_smooth(r * 0.85f, r, c.f1 + edge);
}
KFN float tg_grunge_cracks(float x, float y, int px, int py, float width, float warp, kuint seed) {
    float wx = tg_warp_x(x, y, px, py, warp * 0.5f, seed), wy = tg_warp_y(x, y, px, py, warp * 0.5f, seed);
    TgCell c = tg_cellular2(wx, wy, px, py, 1.0f, seed ^ 0x5bd1e995u);
    float w = width * 0.12f + 0.005f;
    return 1.0f - tg_smooth(0.0f, w, c.f2 - c.f1);
}
// Leaves: ellipses with a central vein, one per occupied cell, random angle.
KFN float tg_grunge_leaves(float x, float y, int px, int py, float density, float size, kuint seed) {
    float fx = tg_floor(x), fy = tg_floor(y);
    int ix = KINT(fx), iy = KINT(fy);
    float best = 0.0f;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            kuint h = tg_hash3(KUINT(tg_wrap(ix + dx, px)), KUINT(tg_wrap(iy + dy, py)), seed ^ 0xe6546b64u);
            if (tg_u01(h) > density) continue;
            float ox = KFLOAT(ix + dx) + tg_u01(tg_hash1(h)), oy = KFLOAT(iy + dy) + tg_u01(tg_hash1(h ^ 1u));
            float a = tg_u01(tg_hash1(h ^ 2u)) * 6.2831853f, ca = cosf(a), sa = sinf(a);
            float s = size * (0.5f + 0.5f * tg_u01(tg_hash1(h ^ 3u)));
            float rx = x - ox, ry = y - oy;
            float u = (rx * ca + ry * sa) / s, v = (-rx * sa + ry * ca) / (s * 0.45f);
            float d = u * u + v * v * (1.0f + 0.6f * u); // a slightly pointed ellipse
            if (d > 1.0f) continue;
            float vein = tg_smooth(0.0f, 0.06f, fabsf(v * 0.45f));
            float shade = 0.55f + 0.45f * tg_u01(tg_hash1(h ^ 4u));
            best = tg_max(best, (1.0f - tg_smooth(0.8f, 1.0f, d)) * shade * (0.7f + 0.3f * vein));
        }
    return best;
}
KFN float tg_grunge_fingerprints(float x, float y, int px, int py, float density, kuint seed) {
    TgCell c = tg_cellular2(x, y, px, py, 0.8f, seed ^ 0xcc9e2d51u);
    if (tg_u01(c.id) > density) return 0.0f;
    float r = 0.42f;
    float ex = (x - c.cx) * 1.25f, ey = y - c.cy;
    float d = sqrtf(ex * ex + ey * ey) + 0.02f * tg_perlin2(x * 8.0f, y * 8.0f, px * 8, py * 8, seed);
    if (d > r) return 0.0f;
    float rings = 0.5f + 0.5f * cosf(d * 120.0f);
    return rings * (1.0f - tg_smooth(r * 0.7f, r, d)) * 0.8f;
}
// Chipped / scratched paint: warped thresholded noise with sharp, broken edges.
KFN float tg_grunge_chipped(float x, float y, int px, int py, float coverage, kuint seed) {
    float wx = tg_warp_x(x, y, px, py, 0.35f, seed), wy = tg_warp_y(x, y, px, py, 0.35f, seed);
    float v = 0.5f + 0.5f * tg_fbm2(wx, wy, px, py, 6, 0.65f, seed ^ 0x4cf5ad43u);
    float t = 1.0f - coverage * 0.7f - 0.15f;
    return tg_smooth(t - 0.01f, t + 0.01f, v);
}
// Galvanized metal: random gray spangles with a faint grain.
KFN float tg_grunge_galvanic(float x, float y, int px, int py, kuint seed) {
    float wx = tg_warp_x(x, y, px, py, 0.25f, seed), wy = tg_warp_y(x, y, px, py, 0.25f, seed);
    TgCell c = tg_cellular2(wx, wy, px, py, 1.0f, seed ^ 0x9a3c5e21u);
    float g = tg_u01(c.id);
    float grain = tg_proc_aniso(x * 4.0f, y * 4.0f, px * 4, py * 4, 6, 3, seed);
    return tg_saturate(0.25f + 0.55f * g + 0.2f * (grain - 0.5f));
}

// --- Patterns (count = cells per UV unit, set by the caller) -------------------------------------------------------

// Bricks: rows of `x/y` cells in [0, 1) each; offset of every other row; gap and bevel in cell units; gray per brick.
KFN float tg_pattern_bricks(float x, float y, int px, int py, float offset, float gap, float bevel, float random_gray,
                            kuint seed) {
    float row = tg_floor(y);
    float xo = x + (tg_fract(row * 0.5f) > 0.25f ? offset : 0.0f);
    float col = tg_floor(xo);
    float u = xo - col, v = y - row;
    float d = tg_min(tg_min(u, 1.0f - u), tg_min(v, 1.0f - v) * 2.0f) * 0.5f; // distance to the border (cells)
    float m = tg_smooth(gap * 0.5f, gap * 0.5f + bevel + 1e-4f, d);
    kuint h = tg_hash3(KUINT(tg_wrap(KINT(col), px)), KUINT(tg_wrap(KINT(row), py)), seed);
    return m * (1.0f - random_gray * tg_u01(h));
}
KFN float tg_pattern_checker(float x, float y) {
    int a = KINT(tg_floor(x)) + KINT(tg_floor(y));
    return (a & 1) != 0 ? 1.0f : 0.0f;
}
// profile 0 sine, 1 saw, 2 triangle; direction 0 along u, 1 along v, 2 diagonal, 3 rings around the center
KFN float tg_pattern_waves(float x, float y, int dir, int profile, float distortion, int px, int py, kuint seed) {
    float t = dir == 0 ? x : (dir == 1 ? y : (dir == 2 ? x + y : sqrtf((x - KFLOAT(px) * 0.5f) * (x - KFLOAT(px) * 0.5f) +
                                                                       (y - KFLOAT(py) * 0.5f) * (y - KFLOAT(py) * 0.5f))));
    t += distortion * tg_fbm2(x, y, px, py, 3, 0.5f, seed);
    float f = tg_fract(t);
    if (profile == 1) return f;
    if (profile == 2) return 1.0f - fabsf(f * 2.0f - 1.0f);
    return 0.5f + 0.5f * sinf(t * 6.2831853f);
}
// Hexagons with vertical sides, 1 wide: centers on two offset grids of period (1, sqrt(3)); y is given in units of
// sqrt(3) (so an integer count of y cells tiles). 1 inside, the gap and bevel at the edges (cell units).
KFN float tg_pattern_hexagon(float x, float y, float gap, float bevel) {
    float py = y * 1.7320508f;
    float ax = x - tg_floor(x) - 0.5f, ay = py - tg_floor(py / 1.7320508f) * 1.7320508f - 0.8660254f;
    float qx = x - 0.5f, qy = py - 0.8660254f;
    float bx = qx - tg_floor(qx) - 0.5f, by = qy - tg_floor(qy / 1.7320508f) * 1.7320508f - 0.8660254f;
    bool first = ax * ax + ay * ay < bx * bx + by * by;
    float gx = fabsf(first ? ax : bx), gy = fabsf(first ? ay : by);
    float e = 0.5f - tg_max(gx, gx * 0.5f + gy * 0.8660254f);
    return tg_smooth(gap * 0.5f, gap * 0.5f + bevel + 1e-4f, e);
}
// Weave (fabric): over-under threads, `width` of the cell, `bend` the shading across a thread.
KFN float tg_pattern_weave(float x, float y, float width, float bend) {
    float cx = tg_floor(x), cy = tg_floor(y);
    float u = x - cx, v = y - cy;
    bool horiz_on_top = ((KINT(cx) + KINT(cy)) & 1) == 0;
    float hw = width * 0.5f;
    float th = 1.0f - tg_smooth(hw - 0.05f, hw, fabsf(v - 0.5f)); // horizontal thread coverage
    float tv = 1.0f - tg_smooth(hw - 0.05f, hw, fabsf(u - 0.5f));
    float sh_h = 1.0f - bend * (1.0f - cosf((u - 0.5f) * 3.1415927f)) * 0.5f - bend * ksqr(fabsf(v - 0.5f) / tg_max(hw, 0.01f)) * 0.4f;
    float sh_v = 1.0f - bend * (1.0f - cosf((v - 0.5f) * 3.1415927f)) * 0.5f - bend * ksqr(fabsf(u - 0.5f) / tg_max(hw, 0.01f)) * 0.4f;
    float top = horiz_on_top ? th * sh_h : tv * sh_v;
    float bottom = horiz_on_top ? tv * sh_v * 0.6f : th * sh_h * 0.6f;
    float covered_top = horiz_on_top ? th : tv;
    return tg_saturate(kmix(bottom, top, covered_top));
}
KFN float tg_pattern_leather(float x, float y, int px, int py, float pores, float wrinkles, kuint seed) {
    float wx = tg_warp_x(x, y, px, py, 0.3f, seed), wy = tg_warp_y(x, y, px, py, 0.3f, seed);
    TgCell c = tg_cellular2(wx, wy, px, py, 1.0f, seed ^ 0x52dce729u);
    float cell = tg_smooth(0.0f, 0.18f, c.f2 - c.f1); // grooves between the bumps
    float bump = 1.0f - c.f1 * 0.5f;
    TgCell p = tg_cellular2(x * 5.0f, y * 5.0f, px * 5, py * 5, 1.0f, seed ^ 0x38495ab5u);
    float pore = (tg_u01(p.id) < pores) ? tg_smooth(0.05f, 0.18f, p.f1) : 1.0f;
    float wr = tg_turb2(x, y, px, py, 4, 0.5f, seed ^ 0xbe5466cfu);
    return tg_saturate((cell * 0.6f + bump * 0.4f) * pore * (1.0f - wrinkles * 0.5f * (1.0f - wr)));
}
// Wood: rings around a far axis, distorted by noise, with grain. dir 0: grain along u, 1: along v
KFN float tg_pattern_wood(float x, float y, int px, int py, int dir, float distortion, float grain, kuint seed) {
    float a = dir == 0 ? y : x, b = dir == 0 ? x : y;
    int pa = dir == 0 ? py : px, pb = dir == 0 ? px : py;
    float n = tg_fbm2(b, a, pb, pa, 4, 0.5f, seed);
    float r = a + distortion * n * 2.0f;
    float ring = tg_fract(r);
    ring = tg_smooth(0.0f, 0.75f, ring) * (1.0f - tg_smooth(0.75f, 1.0f, ring));
    float g = tg_proc_aniso(b, a * 8.0f, pb, pa * 8, 8, 4, seed ^ 0x1234567u);
    return tg_saturate(0.25f + 0.6f * ring + grain * 0.3f * (g - 0.5f));
}
KFN float tg_pattern_marble(float x, float y, int px, int py, float turbulence, float veins, kuint seed) {
    float t = tg_turb2(x, y, px, py, 6, 0.55f, seed);
    float s = 0.5f + 0.5f * sinf((x + y) * 6.2831853f + t * turbulence * 6.0f);
    float v = powf(s, 1.0f + (1.0f - veins) * 12.0f);
    return tg_saturate(1.0f - v);
}
KFN float tg_pattern_stripes(float x, float width, float softness) {
    float f = tg_fract(x);
    float d = fabsf(f - 0.5f);
    float hw = width * 0.5f, w = softness * 0.25f + 1e-4f;
    return 1.0f - tg_smooth(hw - w, hw + w, d);
}
KFN float tg_pattern_dots(float x, float y, float radius, float softness) {
    float u = tg_fract(x) - 0.5f, v = tg_fract(y) - 0.5f;
    float d = sqrtf(u * u + v * v);
    float w = softness * 0.25f + 1e-4f;
    return 1.0f - tg_smooth(radius * 0.5f - w, radius * 0.5f + w, d);
}

#endif
