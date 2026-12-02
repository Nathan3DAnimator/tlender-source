// Lookup tables of the shading kernel (energy compensation and layering), computed once by
// numerical integration with the kernel's own BSDF code.
#include "render_tables.h"

#include <stdbool.h>
#include <string.h>

#include "platform.h"

struct KernelGlobals {
    const float* f;
};
static inline float kfetch(const struct KernelGlobals* kg, int i) { return kg->f[i]; }

#include "kernel/kernel_bsdf.h"

static float g_tables[LUT_SIZE];
static volatile int32_t g_state; // 0 not built, 1 being built (another thread), 2 ready

#define STRATA 32 // STRATA^2 samples per table cell

static vec3 dir_from_cos(float mu) {
    mu = mu < 1e-3f ? 1e-3f : mu;
    return v3(sqrtf(1.0f - mu * mu), 0.0f, mu);
}

// Directional albedo of single-scattering GGX (F = 1) and the average of s(F) over it, where s is
// the dielectric Fresnel curve of eta remapped to 0..1 (eta <= 0: only the albedo).
static void ggx_albedo(float rough, float mu, float eta, float* E, float* S) {
    vec3 wo = dir_from_cos(mu);
    float a = rough * rough;
    if (a < 1e-4f) {
        *E = 1.0f;
        if (S) *S = eta > 0.0f ? kinverse_lerp(F0_from_ior(eta), 1.0f, fresnel_dielectric(wo.z, eta)) : 1.0f;
        return;
    }
    double e = 0.0, s = 0.0;
    float g1 = ggx_G1(wo, a, a);
    for (int i = 0; i < STRATA; i++)
        for (int j = 0; j < STRATA; j++) {
            vec3 m = ggx_sample_vndf(wo, a, a, (i + 0.5f) / STRATA, (j + 0.5f) / STRATA);
            vec3 wi = v3_reflect(wo, m);
            if (wi.z <= 0.0f) continue;
            float w = ggx_G2(wo, wi, a, a) / g1;
            e += w;
            if (S && eta > 0.0f) s += w * ksaturate(kinverse_lerp(F0_from_ior(eta), 1.0f, fresnel_dielectric(v3_dot(wo, m), eta)));
        }
    *E = (float)(e / (STRATA * STRATA));
    if (S) *S = e > 0.0 ? (float)(s / e) : 1.0f;
}

// Directional albedo of single-scattering GGX glass (reflection with F, refraction with 1 - F), the inverse of the energy
// compensation of the Huang hair model's cuticle (Cycles' ggx_glass_E / ggx_glass_inv_E).
static float glass_albedo(float rough, float mu, float eta) {
    vec3 wo = dir_from_cos(mu);
    float a = rough * rough;
    if (a < 1e-4f) return 1.0f;
    double e = 0.0;
    float g1 = ggx_G1(wo, a, a);
    for (int i = 0; i < STRATA; i++)
        for (int j = 0; j < STRATA; j++) {
            vec3 m = ggx_sample_vndf(wo, a, a, (i + 0.5f) / STRATA, (j + 0.5f) / STRATA);
            float F = fresnel_dielectric(v3_dot(wo, m), eta);
            vec3 wr = v3_reflect(wo, m);
            if (wr.z > 0.0f) e += F * ggx_G2(wo, wr, a, a) / g1;
            vec3 wt = refract_dir(wo, m, eta);
            if (wt.z < 0.0f) e += (1.0f - F) * ggx_G2(wo, wt, a, a) / g1;
        }
    return (float)(e / (STRATA * STRATA));
}

static float fon_albedo(float sigma, float mu) {
    vec3 wo = dir_from_cos(mu);
    double e = 0.0;
    for (int i = 0; i < STRATA; i++)
        for (int j = 0; j < STRATA; j++) {
            vec3 wi = sample_cos_hemisphere(make_float2((i + 0.5f) / STRATA, (j + 0.5f) / STRATA));
            if (wi.z <= 0.0f) continue;
            e += diffuse_fon(wo, wi, sigma) / (wi.z * K_1_PI);
        }
    return (float)(e / (STRATA * STRATA));
}

// Directional albedo of the sheen lobe (uniform hemisphere sampling, like lobe_sample_local).
static float sheen_albedo_integral(float rough, float mu) {
    vec3 wo = dir_from_cos(mu);
    double e = 0.0;
    for (int i = 0; i < STRATA; i++)
        for (int j = 0; j < STRATA; j++) {
            vec3 wi = sample_uniform_hemisphere(make_float2((i + 0.5f) / STRATA, (j + 0.5f) / STRATA));
            e += sheen_f(wo, wi, rough) * K_2PI;
        }
    return (float)(e / (STRATA * STRATA));
}

// Cycles' piecewise fit of the blackbody color (Rec.709, luminance 1), for 800 K .. 12000 K:
// R and G as a / t + b t + c, B as ((a t + b) t + c) t + d.
static const float BLACKBODY_R[7][3] = {
    { 1.61919106e+03f, -2.05010916e-03f, 5.02995757e+00f }, { 2.48845471e+03f, -1.11330907e-03f, 3.22621544e+00f },
    { 3.34143193e+03f, -4.86551192e-04f, 1.76486769e+00f }, { 4.09461742e+03f, -1.27446582e-04f, 7.25731635e-01f },
    { 4.67028036e+03f, 2.91258199e-05f, 1.26703442e-01f },  { 4.59509185e+03f, 2.87495649e-05f, 1.50345020e-01f },
    { 3.78717450e+03f, 9.35907826e-06f, 3.99075871e-01f } };
static const float BLACKBODY_G[7][3] = {
    { -4.88999748e+02f, 6.04330754e-04f, -7.55807526e-02f }, { -7.55994277e+02f, 3.16730098e-04f, 4.78306139e-01f },
    { -1.02363977e+03f, 1.20223470e-04f, 9.36662319e-01f },  { -1.26571316e+03f, 4.87340896e-06f, 1.27054498e+00f },
    { -1.42529332e+03f, -4.01150431e-05f, 1.43972784e+00f }, { -1.17554822e+03f, -2.16378048e-05f, 1.30408023e+00f },
    { -5.00799571e+02f, -4.59832026e-06f, 1.09098763e+00f } };
static const float BLACKBODY_B[7][4] = {
    { 5.96945309e-11f, -4.85742887e-08f, -9.70622247e-05f, -4.07936148e-03f },
    { 2.40430366e-11f, 5.55021075e-08f, -1.98503712e-04f, 2.89312858e-02f },
    { -1.40949732e-11f, 1.89878968e-07f, -3.56632824e-04f, 9.10767778e-02f },
    { -3.61460868e-11f, 2.84822009e-07f, -4.93211319e-04f, 1.56723440e-01f },
    { -1.97075738e-11f, 1.75359352e-07f, -2.50542825e-04f, -2.22783266e-02f },
    { -1.61997957e-13f, -1.64216008e-08f, 3.86216271e-04f, -7.38077418e-01f },
    { 6.72650283e-13f, -2.73078809e-08f, 4.24098264e-04f, -7.52335691e-01f } };

// The blackbody color without building the tables (their first build takes ~0.2 s: the startup's fire ramp only needs this).
void render_blackbody(float t, float out[3]) {
    if (t >= 12000.0f) {
        out[0] = 0.8262954810464208f, out[1] = 0.9945080501520986f, out[2] = 1.566307710274283f;
        return;
    }
    if (t < 800.0f) t = 800.0f;
    int i = t >= 6365.0f ? 6 : (t >= 3315.0f ? 5 : (t >= 1902.0f ? 4 : (t >= 1449.0f ? 3 : (t >= 1167.0f ? 2 : (t >= 965.0f ? 1 : 0)))));
    float ti = 1.0f / t;
    const float* r = BLACKBODY_R[i];
    const float* g = BLACKBODY_G[i];
    const float* b = BLACKBODY_B[i];
    out[0] = fmaxf(r[0] * ti + r[1] * t + r[2], 0.0f);
    out[1] = fmaxf(g[0] * ti + g[1] * t + g[2], 0.0f);
    out[2] = fmaxf(((b[0] * t + b[1]) * t + b[2]) * t + b[3], 0.0f);
}

static float hemi_average(const float* table, int n) { // 2 * integral of f(mu) mu dmu, trapezoid
    double sum = 0.0;
    for (int i = 0; i + 1 < n; i++) {
        float m0 = (float)i / (n - 1), m1 = (float)(i + 1) / (n - 1);
        sum += 0.5 * (table[i] * m0 + table[i + 1] * m1) * (m1 - m0);
    }
    return (float)(2.0 * sum);
}

static float z_to_ior(float z) {
    z = z > 0.99f ? 0.99f : z;
    return (1.0f + z * z) / (1.0f - z * z);
}

// The dielectric and glass tables of one (roughness, cosine) pair: independent cells, the same values on any thread
static void glass_cells(void* arg, int i) {
    float* t = arg;
    int r = i / 16, m = i % 16;
    for (int z = 0; z < 16; z++) {
        float E, S;
        ggx_albedo(r / 15.0f, m / 15.0f, z_to_ior(z / 15.0f), &E, &S);
        t[LUT_DIEL_S + (r * 16 + m) * 16 + z] = S;
        float eta = z_to_ior(z / 15.0f);
        t[LUT_GLASS_E + (r * 16 + m) * 16 + z] = glass_albedo(r / 15.0f, m / 15.0f, eta);
        t[LUT_GLASS_INV_E + (r * 16 + m) * 16 + z] = glass_albedo(r / 15.0f, m / 15.0f, 1.0f / eta);
    }
}

static void compute(void) {
    float* t = g_tables;
    for (int i = 0; i < LUT_SIZE; i++) t[i] = 1.0f; // unused tables stay neutral
    for (int r = 0; r < 32; r++) {
        float rough = r / 31.0f, row[32];
        for (int m = 0; m < 32; m++) {
            ggx_albedo(rough, m / 31.0f, 0.0f, &row[m], NULL);
            t[LUT_GGX_E + r * 32 + m] = row[m];
        }
        t[LUT_GGX_EAVG + r] = hemi_average(row, 32);
        float sigma = r / 31.0f;
        for (int m = 0; m < 32; m++) row[m] = t[LUT_ON_E + r * 32 + m] = fon_albedo(sigma, m / 31.0f);
        t[LUT_ON_EAVG + r] = hemi_average(row, 32);
        for (int m = 0; m < 32; m++) t[LUT_SHEEN_E + r * 32 + m] = sheen_albedo_integral(r / 31.0f, m / 31.0f);
    }
    for (int i = 0; i < 7; i++) {
        float* b = t + LUT_BLACKBODY + i * 10;
        memcpy(b, BLACKBODY_R[i], sizeof BLACKBODY_R[i]);
        memcpy(b + 3, BLACKBODY_G[i], sizeof BLACKBODY_G[i]);
        memcpy(b + 6, BLACKBODY_B[i], sizeof BLACKBODY_B[i]);
    }
    tl_parallel_for(16 * 16, glass_cells, t); // ~4 s on one thread: the first render of every session waited for it
    for (int z = 0; z < 32; z++) {
        float eta = z_to_ior(z / 31.0f), F[256];
        for (int m = 0; m < 256; m++) F[m] = fresnel_dielectric(m / 255.0f, eta);
        float f0 = F0_from_ior(eta);
        t[LUT_DIEL_SAVG + z] = z == 0 ? 0.0f : ksaturate(kinverse_lerp(f0, 1.0f, hemi_average(F, 256)));
    }
}

const float* render_tables(void) {
    if (tl_atomic_load(&g_state) == 2) return g_tables;
    if (tl_atomic_cas(&g_state, 0, 1)) {
        compute();
        tl_atomic_store(&g_state, 2);
        return g_tables;
    }
    while (tl_atomic_load(&g_state) != 2) tl_sleep_seconds(0.0005); // the prefetch is building them
    return g_tables;
}

static int prefetch_main(void* arg) {
    (void)arg;
    render_tables();
    return 0;
}

void render_tables_prefetch(void) {
    static TlThread* t;
    if (!t && tl_atomic_load(&g_state) == 0) t = tl_thread_start(prefetch_main, NULL);
}
