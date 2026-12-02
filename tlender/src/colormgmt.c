// Blender's view transforms as the OpenColorIO chain of its config (colormgmt.h). Each step names the OCIO transform
// it stands for.
#include "colormgmt.h"
#include "i18n.h"
#include "io_fbx_internal.h"
#include "platform.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

// --- The embedded LUTs (tools/colormgmt_ref.py -- luts) -----------------------------------------------------------
static const uint8_t g_lut_file[] = {
#include "colormgmt_luts.bin.inc"
};

typedef struct Lut {
    int kind;       // 3: 3D RGB, 1: 1D, 2: 1D RGB
    int size;
    float lo, hi;   // input domain (1D)
    float* v;       // values (3D: size^3 RGB, red fastest)
} Lut;

enum {
    L_AGX_SRGB, L_AGX_2020, L_FALSE_COLOR, L_LUM_COMP, L_PBR, L_FILMIC_DESAT, L_FILMIC_BASE, L_FILMIC_VHIGH,
    L_FILMIC_HIGH, L_FILMIC_MHIGH, L_FILMIC_MLOW, L_FILMIC_LOW, L_FILMIC_VLOW, L_PUNCHY, L_ACES13, L_ACES20, L_COUNT
};
static const char* const g_lut_names[L_COUNT] = {
    "agx_base_srgb", "agx_base_rec2020", "agx_false_color", "lum_comp_bt2020", "pbr_neutral", "filmic_desat",
    "filmic_base", "filmic_vhigh", "filmic_high", "filmic_mhigh", "filmic_mlow", "filmic_low", "filmic_vlow",
    "agx_punchy_tone",
    // The ACES views: scene linear Rec.709 to the sRGB display through OCIO's built-in ACES 1.3 and 2.0 output
    // transforms, baked by tools/colormgmt_ref.py on a 97^3 lattice over log2 of the value (AGX_LO..AGX_HI), unclamped
    // (clamping the result, not the lattice, keeps the saturated colors within 3 levels; mean 0.05 level)
    "aces13_srgb", "aces20_srgb",
};
static Lut g_luts[L_COUNT];
static volatile int32_t g_state; // 0 not loaded, 1 loading, 2 ready, 3 failed

static uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static float rdf(const uint8_t* p) {
    uint32_t u = rd32(p);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

static bool load_luts(void) {
    const uint8_t* f = g_lut_file;
    size_t flen = sizeof g_lut_file - 1; // embed_text.cmake appends a NUL
    if (flen < 8 || memcmp(f, "TLCL", 4) != 0) return false;
    size_t raw_len = rd32(f + 4);
    uint8_t* raw = malloc(raw_len);
    if (!raw || !fbx_inflate(f + 8, flen - 8, raw, raw_len)) {
        free(raw);
        return false;
    }
    const uint8_t* p = raw;
    const uint8_t* end = raw + raw_len;
    uint32_t count = rd32(p);
    p += 4;
    bool ok = true;
    for (uint32_t t = 0; t < count && ok; t++) {
        if (p + 1 > end) { ok = false; break; }
        int nl = *p++;
        if (p + nl + 21 > end) { ok = false; break; }
        char name[64] = "";
        memcpy(name, p, nl < 63 ? nl : 63);
        p += nl;
        int kind = p[0], size = (int)rd32(p + 1);
        float lo = rdf(p + 5), hi = rdf(p + 9), vmin = rdf(p + 13), vmax = rdf(p + 17);
        p += 21;
        size_t n = kind == 3 ? (size_t)size * size * size * 3 : kind == 2 ? (size_t)size * 3 : (size_t)size;
        if (size <= 1 || p + n * 2 > end) { ok = false; break; }
        int comps = kind == 1 ? 1 : 3;
        float* v = malloc(n * sizeof(float));
        if (!v) { ok = false; break; }
        uint16_t prev[3] = { 0, 0, 0 };
        float scale = (vmax - vmin) / 65535.0f;
        for (size_t i = 0; i < n; i++) {
            int c = (int)(i % comps);
            prev[c] = (uint16_t)(prev[c] + (p[i * 2] | p[i * 2 + 1] << 8));
            v[i] = vmin + prev[c] * scale;
        }
        p += n * 2;
        int slot = -1;
        for (int k = 0; k < L_COUNT; k++)
            if (strcmp(name, g_lut_names[k]) == 0) slot = k;
        if (slot < 0) { free(v); continue; }
        g_luts[slot] = (Lut){ kind, size, lo, hi, v };
    }
    free(raw);
    for (int k = 0; k < L_COUNT; k++) ok = ok && g_luts[k].v;
    return ok;
}

bool cm_ready(void) {
    for (;;) {
        int32_t s = tl_atomic_load(&g_state);
        if (s == 2) return true;
        if (s == 3) return false;
        if (s == 0 && tl_atomic_cas(&g_state, 0, 1)) {
            tl_atomic_store(&g_state, load_luts() ? 2 : 3);
            continue;
        }
        tl_yield();
    }
}

// --- OCIO building blocks ----------------------------------------------------------------------------------------
static inline float clamp01(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }

static inline void mat3_apply(const float m[9], const float in[3], float out[3]) {
    float r = in[0], g = in[1], b = in[2];
    out[0] = m[0] * r + m[1] * g + m[2] * b;
    out[1] = m[3] * r + m[4] * g + m[5] * b;
    out[2] = m[6] * r + m[7] * g + m[8] * b;
}

// AllocationTransform lg2 {vars: [lo, hi]}: log2 (of at least FLT_MIN, like OCIO's LogOp) fitted from lo..hi to 0..1
static inline float lg2(float x, float lo, float hi) {
    if (!(x > FLT_MIN)) x = FLT_MIN;
    return (log2f(x) - lo) / (hi - lo);
}
static inline float lg2_inv(float y, float lo, float hi) { return exp2f(y * (hi - lo) + lo); }

#define AGX_LO -12.47393f
#define AGX_HI 12.5260688117f
#define FILMIC_LO -12.473931188f
#define FILMIC_HI 12.526068812f
#define FILMIC_LOG_HI 4.026068812f // Filmic Log's to_scene_reference (16.5 stops: the 0.66 allocation)

// FileTransform of a 3D LUT, tetrahedral (OCIO's Lut3D: the input clamped to the domain)
static void lut3d(const Lut* L, const float in[3], float out[3]) {
    int n = L->size;
    float fx = clamp01(in[0]) * (n - 1), fy = clamp01(in[1]) * (n - 1), fz = clamp01(in[2]) * (n - 1);
    int x0 = (int)fx, y0 = (int)fy, z0 = (int)fz;
    if (x0 > n - 2) x0 = n - 2;
    if (y0 > n - 2) y0 = n - 2;
    if (z0 > n - 2) z0 = n - 2;
    float dx = fx - x0, dy = fy - y0, dz = fz - z0;
    // index (r, g, b) = r + n * (g + n * b), red fastest like the .cube files
    size_t sx = 3, sy = (size_t)3 * n, sz = (size_t)3 * n * n;
    const float* c000 = L->v + x0 * sx + y0 * sy + z0 * sz;
    const float* c111 = c000 + sx + sy + sz;
    const float *a, *b;
    float wa, wb, wc, w0;
    // the tetrahedron of the sorted fractions: c000 -> one corner -> two corners -> c111
    if (dx > dy) {
        if (dy > dz) { a = c000 + sx; b = c000 + sx + sy; w0 = 1 - dx; wa = dx - dy; wb = dy - dz; wc = dz; }
        else if (dx > dz) { a = c000 + sx; b = c000 + sx + sz; w0 = 1 - dx; wa = dx - dz; wb = dz - dy; wc = dy; }
        else { a = c000 + sz; b = c000 + sx + sz; w0 = 1 - dz; wa = dz - dx; wb = dx - dy; wc = dy; }
    } else {
        if (dz > dy) { a = c000 + sz; b = c000 + sy + sz; w0 = 1 - dz; wa = dz - dy; wb = dy - dx; wc = dx; }
        else if (dz > dx) { a = c000 + sy; b = c000 + sy + sz; w0 = 1 - dy; wa = dy - dz; wb = dz - dx; wc = dx; }
        else { a = c000 + sy; b = c000 + sx + sy; w0 = 1 - dy; wa = dy - dx; wb = dx - dz; wc = dz; }
    }
    for (int k = 0; k < 3; k++) out[k] = w0 * c000[k] + wa * a[k] + wb * b[k] + wc * c111[k];
}

// FileTransform of a 1D LUT, linear (component c of an RGB one)
static float lut1d(const Lut* L, float x, int c) {
    int n = L->size, comps = L->kind == 2 ? 3 : 1;
    float t = (x - L->lo) / (L->hi - L->lo);
    float f = clamp01(t) * (n - 1);
    int i = (int)f;
    if (i > n - 2) i = n - 2;
    float d = f - i;
    return L->v[i * comps + c] * (1.0f - d) + L->v[(i + 1) * comps + c] * d;
}

// The same FileTransform inverted (OCIO inverts a 1D LUT exactly: the input whose output is y, clamped to the range)
static float lut1d_inv(const Lut* L, float y) {
    int n = L->size;
    const float* v = L->v;
    if (y <= v[0]) return L->lo;
    if (y >= v[n - 1]) return L->hi;
    int lo = 0, hi = n - 1; // v[lo] < y <= v[hi]
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (v[mid] < y) lo = mid;
        else hi = mid;
    }
    float d = v[hi] > v[lo] ? (y - v[lo]) / (v[hi] - v[lo]) : 0.0f;
    return L->lo + (L->hi - L->lo) * ((float)lo + d) / (float)(n - 1);
}

// Matrices of the config (OCIO's composition of its MatrixTransforms; tools/colormgmt_ref.py printed them)
static const float M709_EGAMUT[9] = { 0.55937111377716064f, 0.30478334426879883f, 0.13584555685520172f,
                                      0.076220706105232239f, 0.78797179460525513f, 0.13580746948719025f,
                                      0.065526708960533142f, 0.16454675793647766f, 0.76992648839950562f };
static const float MEGAMUT_2020[9] = { 1.1375807523727417f, 0.0083504077047109604f, -0.14593116939067841f,
                                       -0.019087472930550575f, 1.2153352499008179f, -0.19624786078929901f,
                                       -0.097311057150363922f, -0.10087315738201141f, 1.1981842517852783f };
static const float M2020_EGAMUT[9] = { 0.88840413093566895f, 0.0029163283761590719f, 0.10867958515882492f,
                                       0.025956578552722931f, 0.83424335718154907f, 0.13980014622211456f,
                                       0.074337393045425415f, 0.070470422506332397f, 0.85519212484359741f };
// AgX Log's inset (MatrixTransform of the "AgX Log" color space, applied to linear Rec.2020)
static const double AGX_INSET[9] = { 0.856627153315983, 0.0951212405381588, 0.0482516061458583,
                                     0.137318972929847, 0.761241990602591, 0.101439036467562,
                                     0.11189821299995, 0.0767994186031903, 0.811302368396859 };
// The luminance of the Greyscale look and of False Color (rows of its MatrixTransform)
static const float AGX_GREY[3] = { 0.2589235355689848f, 0.6104985346066525f, 0.13057792982436284f };
// The config's luma (GradingPrimaryTransform's saturation)
static const float LUMA709[3] = { 0.2126f, 0.7152f, 0.0722f };

static float g_inset[9], g_outset_e[9]; // inset; Rec.2020 -> E-Gamut times the inverse inset
static volatile int32_t g_mats;

static void init_mats(void) {
    if (tl_atomic_load(&g_mats) == 2) return;
    if (tl_atomic_cas(&g_mats, 0, 1)) {
        const double* m = AGX_INSET;
        double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
                     m[2] * (m[3] * m[7] - m[4] * m[6]);
        double inv[9] = {
            (m[4] * m[8] - m[5] * m[7]) / det, (m[2] * m[7] - m[1] * m[8]) / det, (m[1] * m[5] - m[2] * m[4]) / det,
            (m[5] * m[6] - m[3] * m[8]) / det, (m[0] * m[8] - m[2] * m[6]) / det, (m[2] * m[3] - m[0] * m[5]) / det,
            (m[3] * m[7] - m[4] * m[6]) / det, (m[1] * m[6] - m[0] * m[7]) / det, (m[0] * m[4] - m[1] * m[3]) / det,
        };
        for (int i = 0; i < 9; i++) g_inset[i] = (float)m[i];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) {
                double s = 0;
                for (int k = 0; k < 3; k++) s += (double)M2020_EGAMUT[r * 3 + k] * inv[k * 3 + c];
                g_outset_e[r * 3 + c] = (float)s;
            }
        tl_atomic_store(&g_mats, 2);
    }
    while (tl_atomic_load(&g_mats) != 2) tl_yield();
}

// sRGB display: ExponentWithLinearTransform {gamma: 2.4, offset: 0.055} inverse (the linear part also below 0)
static inline float srgb_encode(float x) {
    return x <= 0.0031308f ? 12.92f * x : 1.055f * powf(x, 1.0f / 2.4f) - 0.055f;
}

// --- Views and looks ---------------------------------------------------------------------------------------------
static const char* const g_view_names[VIEW_COUNT] = { "Standard", "Filmic", "AgX", "Khronos PBR Neutral", "Raw",
                                                      "Filmic Log", "False Color", "ACES 1.3", "ACES 2.0" };
static bool aces_family(int transform) { return transform == VIEW_ACES13 || transform == VIEW_ACES20; }
static const char* const g_filmic_looks[LOOK_COUNT] = { "None", "Very High Contrast", "High Contrast",
                                                        "Medium High Contrast", "Medium Contrast",
                                                        "Medium Low Contrast", "Low Contrast", "Very Low Contrast",
                                                        NULL, NULL };
static const char* const g_agx_looks[LOOK_COUNT] = { "None", "AgX - Very High Contrast", "AgX - High Contrast",
                                                     "AgX - Medium High Contrast", "AgX - Base Contrast",
                                                     "AgX - Medium Low Contrast", "AgX - Low Contrast",
                                                     "AgX - Very Low Contrast", "AgX - Punchy", "AgX - Greyscale" };
static const char* const g_fc_looks[LOOK_COUNT] = { "None", "False Color - Very High Contrast",
                                                    "False Color - High Contrast", "False Color - Medium High Contrast",
                                                    "False Color - Base Contrast", "False Color - Medium Low Contrast",
                                                    "False Color - Low Contrast", "False Color - Very Low Contrast",
                                                    "False Color - Punchy", "False Color - Greyscale" };

static bool agx_family(int transform) { return transform == VIEW_AGX || transform == VIEW_FALSE_COLOR; }

const char* cm_view_name(int transform) {
    return transform >= 0 && transform < VIEW_COUNT ? g_view_names[transform] : "Standard";
}

int cm_view_from_name(const char* name) {
    for (int i = 0; i < VIEW_COUNT; i++)
        if (strcmp(name, g_view_names[i]) == 0) return i;
    return -1;
}

bool cm_view_has_look(int transform, int look) {
    if (look <= LOOK_NONE || look >= LOOK_COUNT || transform < 0 || transform >= VIEW_COUNT) return look == LOOK_NONE;
    if (aces_family(transform)) return false; // Blender offers the ACES views no contrast looks
    return agx_family(transform) || look < LOOK_PUNCHY;
}

const char* cm_look_name(int transform, int look) {
    if (!cm_view_has_look(transform, look)) return "None";
    return transform == VIEW_AGX ? g_agx_looks[look] : transform == VIEW_FALSE_COLOR ? g_fc_looks[look]
                                                                                    : g_filmic_looks[look];
}

int cm_look_from_name(const char* name) {
    if (strncmp(name, "Filmic - ", 9) == 0) { // Blender 2.8x-3.x: "Filmic - High Contrast", "Filmic - Base Contrast"
        name += 9;
        if (strcmp(name, "Base Contrast") == 0) return LOOK_MEDIUM;
    }
    for (int i = 0; i < LOOK_COUNT; i++)
        if ((g_filmic_looks[i] && strcmp(name, g_filmic_looks[i]) == 0) || strcmp(name, g_agx_looks[i]) == 0 ||
            strcmp(name, g_fc_looks[i]) == 0)
            return i;
    return -1;
}

const char* cm_look_label(int transform, int look) {
    static const char* const labels[LOOK_COUNT] = {
        N_("Nenhum"), N_("Contraste muito alto"), N_("Contraste alto"), N_("Contraste médio-alto"),
        N_("Contraste médio"), N_("Contraste médio-baixo"), N_("Contraste baixo"), N_("Contraste muito baixo"),
        N_("Punchy"), N_("Escala de cinza"),
    };
    if (look == LOOK_MEDIUM && agx_family(transform)) return N_("Contraste base");
    return look >= 0 && look < LOOK_COUNT ? labels[look] : labels[0];
}

static const float AGX_CONTRAST[LOOK_COUNT] = { 1, 1.57f, 1.4f, 1.2f, 1.0f, 0.9f, 0.8f, 0.7f, 1, 1 };
static const float AGX_SATURATION[LOOK_COUNT] = { 1, 0.9f, 0.95f, 1.0f, 1.0f, 1.05f, 1.1f, 1.15f, 1, 1 };
static const int FILMIC_LOOK_LUT[LOOK_COUNT] = { -1, L_FILMIC_VHIGH, L_FILMIC_HIGH, L_FILMIC_MHIGH, -1,
                                                 L_FILMIC_MLOW, L_FILMIC_LOW, L_FILMIC_VLOW, -1, -1 };

// Look of the Filmic family: scene linear -> Filmic Log (process space) -> look -> back to scene linear
static void filmic_look(int look, float c[3]) {
    float l[3], fl[3];
    for (int k = 0; k < 3; k++) l[k] = lg2(c[k], FILMIC_LO, FILMIC_HI);
    lut3d(&g_luts[L_FILMIC_DESAT], l, fl);
    int lut = FILMIC_LOOK_LUT[look];
    for (int k = 0; k < 3; k++) {
        float y = fl[k] / 0.66f; // AllocationTransform uniform [0, 0.66]
        if (lut >= 0) y = lut1d_inv(&g_luts[L_FILMIC_BASE], lut1d(&g_luts[lut], y, 0));
        c[k] = lg2_inv(y, FILMIC_LO, FILMIC_LOG_HI); // to_scene_reference: the desaturation is not undone
    }
}

// Look of the AgX family: scene linear -> AgX Log -> look -> back, ending in linear E-Gamut (what the view reads)
static void agx_look(int look, const float c[3], float e[3]) {
    float t[3], lc[3], lin[3], al[3];
    // "Luminance Compensation Rec.2020": E-Gamut log2, the guard rail LUT, back to linear, Rec.2020
    mat3_apply(M709_EGAMUT, c, t);
    for (int k = 0; k < 3; k++) t[k] = lg2(t[k], AGX_LO, AGX_HI);
    lut3d(&g_luts[L_LUM_COMP], t, lc);
    for (int k = 0; k < 3; k++) lc[k] = lg2_inv(lc[k], AGX_LO, AGX_HI);
    mat3_apply(MEGAMUT_2020, lc, lin);
    mat3_apply(g_inset, lin, t);
    for (int k = 0; k < 3; k++) al[k] = lg2(t[k], AGX_LO, AGX_HI);
    if (look == LOOK_PUNCHY) { // GradingToneTransform (shadows) + CDL power 1.0912 (negatives pass through)
        for (int k = 0; k < 3; k++)
            al[k] = al[k] >= 0.4f ? (al[k] > 0.0f ? powf(al[k], 1.0912f) : al[k])
                                  : lut1d(&g_luts[L_PUNCHY], al[k], 0);
    } else if (look == LOOK_GREYSCALE) {
        float y = 0.0f;
        for (int k = 0; k < 3; k++) y += AGX_GREY[k] * lg2_inv(al[k], AGX_LO, AGX_HI);
        float g = lg2(y, AGX_LO, AGX_HI);
        al[0] = al[1] = al[2] = g;
    } else { // GradingPrimaryTransform, log style: contrast around the pivot (0.5 + 0.5 * -0.2), then saturation
        float con = AGX_CONTRAST[look], sat = AGX_SATURATION[look];
        for (int k = 0; k < 3; k++) al[k] = (al[k] - 0.4f) * con + 0.4f;
        float y = LUMA709[0] * al[0] + LUMA709[1] * al[1] + LUMA709[2] * al[2];
        for (int k = 0; k < 3; k++) al[k] = y + sat * (al[k] - y);
    }
    for (int k = 0; k < 3; k++) t[k] = lg2_inv(al[k], AGX_LO, AGX_HI);
    mat3_apply(g_outset_e, t, e);
}

// Display decoding of the AgX LUTs' output (Rec.1886: power 2.4) re-encoded for the sRGB display
static inline float rec1886_to_srgb(float v) { return srgb_encode(powf(v > 0.0f ? v : 0.0f, 2.4f)); }

#define LOG2_BITS 10
static float g_log2_tab[(1 << LOG2_BITS) + 1]; // log2 of the mantissa 1..2 (fast_log2)

// Tables of the final encodes (the fast path): [0, 1] in ENC_N steps, linear interpolation
#define ENC_N 4096
static float g_enc_srgb[ENC_N + 1], g_enc_1886[ENC_N + 1];
static volatile int32_t g_enc_state;

static void init_enc(void) {
    if (tl_atomic_load(&g_enc_state) == 2) return;
    if (tl_atomic_cas(&g_enc_state, 0, 1)) {
        for (int i = 0; i <= ENC_N; i++) {
            float x = (float)i / ENC_N;
            g_enc_srgb[i] = srgb_encode(x);
            g_enc_1886[i] = rec1886_to_srgb(x);
        }
        for (int i = 0; i <= (1 << LOG2_BITS); i++) g_log2_tab[i] = log2f(1.0f + (float)i / (1 << LOG2_BITS));
        tl_atomic_store(&g_enc_state, 2);
    }
    while (tl_atomic_load(&g_enc_state) != 2) tl_yield();
}

static inline float enc_table(const float* t, float x) {
    // the sRGB curve is steep near 0: values below one step go through the exact linear segment
    if (!(x > 0.0f)) return t == g_enc_srgb ? 12.92f * (x < 0.0f ? x : 0.0f) : 0.0f;
    if (x >= 1.0f) return t == g_enc_srgb ? srgb_encode(x) : t[ENC_N];
    float f = x * ENC_N;
    int i = (int)f;
    float d = f - i;
    return t[i] * (1.0f - d) + t[i + 1] * d;
}

// A view prepared for many pixels: the exposure factor, the resolved view and look, the gamma exponent
typedef struct Pv {
    float k;
    int view, look;
    float gamma_ex; // 1 = none
    bool fast;
} Pv;

static Pv prep_view(const ColorView* v, bool fast) {
    Pv p;
    bool ready = cm_ready();
    init_mats();
    if (fast) init_enc();
    p.k = exp2f(v->exposure);
    p.view = ready && v->transform >= 0 && v->transform < VIEW_COUNT ? v->transform : VIEW_STANDARD;
    p.look = ready && cm_view_has_look(p.view, v->look) ? v->look : LOOK_NONE;
    p.gamma_ex = v->gamma == 1.0f ? 1.0f : 1.0f / (v->gamma > 1e-5f ? v->gamma : 1e-5f);
    p.fast = fast;
    return p;
}

// log2 through a table of the mantissa (the fast path: within 3e-6, 1e-7 of a LUT coordinate)

static inline float fast_log2(float x) {
    uint32_t u;
    memcpy(&u, &x, 4);
    int e = (int)(u >> 23) - 127;
    uint32_t mant = u & 0x7FFFFF;
    uint32_t i = mant >> (23 - LOG2_BITS);
    float d = (float)(mant & ((1u << (23 - LOG2_BITS)) - 1)) * (1.0f / (1u << (23 - LOG2_BITS)));
    return (float)e + g_log2_tab[i] + (g_log2_tab[i + 1] - g_log2_tab[i]) * d;
}

static inline float lg2_px(const Pv* p, float x, float lo, float hi) {
    if (!p->fast) return lg2(x, lo, hi);
    if (!(x > FLT_MIN)) x = FLT_MIN;
    return (fast_log2(x) - lo) / (hi - lo);
}

static void display_px(const Pv* p, const float in[3], float out[3]) {
    float c[3] = { in[0] * p->k, in[1] * p->k, in[2] * p->k };
    int view = p->view, look = p->look;
    bool fast = p->fast;
    float e[3], t[3];
    bool have_e = false; // c already in E-Gamut (AgX looks end there)
    if (look != LOOK_NONE) {
        if (agx_family(view)) {
            agx_look(look, c, e);
            have_e = true;
        } else {
            filmic_look(look, c);
        }
    }
    switch (view) {
    case VIEW_FILMIC:
    case VIEW_FILMIC_LOG:
        for (int i = 0; i < 3; i++) t[i] = lg2_px(p, c[i], FILMIC_LO, FILMIC_HI);
        lut3d(&g_luts[L_FILMIC_DESAT], t, out);
        for (int i = 0; i < 3; i++) {
            out[i] /= 0.66f;
            if (view == VIEW_FILMIC) out[i] = lut1d(&g_luts[L_FILMIC_BASE], out[i], 0);
        }
        break;
    case VIEW_AGX:
    case VIEW_FALSE_COLOR: {
        if (!have_e) mat3_apply(M709_EGAMUT, c, e);
        for (int i = 0; i < 3; i++) t[i] = lg2_px(p, e[i], AGX_LO, AGX_HI);
        if (view == VIEW_AGX) {
            lut3d(&g_luts[L_AGX_SRGB], t, out);
            for (int i = 0; i < 3; i++) out[i] = fast ? enc_table(g_enc_1886, out[i]) : rec1886_to_srgb(out[i]);
        } else { // the Rec.2020 formation, its luminance (power 2.5 inverse) through the false color ramp
            float r[3];
            lut3d(&g_luts[L_AGX_2020], t, r);
            float y = 0.0f;
            for (int i = 0; i < 3; i++) y += AGX_GREY[i] * powf(r[i] > 0.0f ? r[i] : 0.0f, 2.4f);
            y = powf(y > 0.0f ? y : 0.0f, 1.0f / 2.5f);
            for (int i = 0; i < 3; i++) {
                float fc = lut1d(&g_luts[L_FALSE_COLOR], y, i);
                out[i] = fast ? enc_table(g_enc_1886, fc) : rec1886_to_srgb(fc);
            }
        }
        break;
    }
    case VIEW_KHRONOS:
        for (int i = 0; i < 3; i++) t[i] = lg2_px(p, c[i], -9.0f, 10.0f);
        lut3d(&g_luts[L_PBR], t, out);
        for (int i = 0; i < 3; i++) out[i] = fast ? enc_table(g_enc_srgb, out[i]) : srgb_encode(out[i]);
        break;
    case VIEW_ACES13:
    case VIEW_ACES20: // the baked output transform: display-encoded already (negative inputs count as the lattice's floor)
        for (int i = 0; i < 3; i++) t[i] = lg2_px(p, c[i], AGX_LO, AGX_HI);
        lut3d(&g_luts[view == VIEW_ACES13 ? L_ACES13 : L_ACES20], t, out);
        break;
    case VIEW_RAW:
        for (int i = 0; i < 3; i++) out[i] = c[i];
        break;
    default:
        for (int i = 0; i < 3; i++) out[i] = fast ? enc_table(g_enc_srgb, c[i]) : srgb_encode(c[i]);
        break;
    }
    if (p->gamma_ex != 1.0f) // ExponentTransform 1/gamma (negatives clamp to 0)
        for (int i = 0; i < 3; i++) out[i] = out[i] > 0.0f ? powf(out[i], p->gamma_ex) : 0.0f;
    for (int i = 0; i < 3; i++) out[i] = clamp01(out[i]);
}

void cm_display(const ColorView* v, const float in[3], float out[3]) {
    Pv p = prep_view(v, false);
    display_px(&p, in, out);
}

// --- Images --------------------------------------------------------------------------------------------------------
typedef struct ImgJob {
    Pv p;
    const float* rgb;
    int w, h, stride;
    uint8_t* rgba;
    float* out;
} ImgJob;

#define ROWS_PER_ITEM 8

static void img_row_fn(void* arg, int item) {
    ImgJob* j = arg;
    int y0 = item * ROWS_PER_ITEM, y1 = y0 + ROWS_PER_ITEM < j->h ? y0 + ROWS_PER_ITEM : j->h;
    for (int y = y0; y < y1; y++) {
        const float* src = j->rgb + (size_t)y * j->w * 3;
        for (int x = 0; x < j->w; x++) {
            float o[3];
            display_px(&j->p, src + x * 3, o);
            if (j->rgba) {
                uint8_t* d = j->rgba + ((size_t)y * j->stride + x) * 4;
                d[0] = (uint8_t)(o[0] * 255.0f + 0.5f);
                d[1] = (uint8_t)(o[1] * 255.0f + 0.5f);
                d[2] = (uint8_t)(o[2] * 255.0f + 0.5f);
                d[3] = 255;
            } else {
                float* d = j->out + ((size_t)y * j->w + x) * 3;
                d[0] = o[0];
                d[1] = o[1];
                d[2] = o[2];
            }
        }
    }
}

void cm_display_image_u8(const ColorView* v, const float* rgb, int w, int h, uint8_t* rgba, int stride, bool fast) {
    if (w <= 0 || h <= 0) return;
    ImgJob j = { prep_view(v, fast), rgb, w, h, stride, rgba, NULL };
    tl_parallel_for((h + ROWS_PER_ITEM - 1) / ROWS_PER_ITEM, img_row_fn, &j);
}

void cm_display_image_f(const ColorView* v, const float* rgb, int w, int h, float* out) {
    if (w <= 0 || h <= 0) return;
    ImgJob j = { prep_view(v, false), rgb, w, h, w, NULL, out };
    tl_parallel_for((h + ROWS_PER_ITEM - 1) / ROWS_PER_ITEM, img_row_fn, &j);
}
