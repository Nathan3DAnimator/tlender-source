#include "studiolight.h"

#include <math.h>
#include <string.h>

#include "i18n.h"

static float sat(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }
static float smooth01(float x) {
    x = sat(x);
    return x * x * (3.0f - 2.0f * x);
}
static void mix3(const float* a, const float* b, float t, float* out) {
    for (int k = 0; k < 3; k++) out[k] = a[k] + (b[k] - a[k]) * t;
}
static uint32_t pack(const float c[3], float alpha) {
    uint32_t r = (uint32_t)(sat(c[0]) * 255.0f + 0.5f), g = (uint32_t)(sat(c[1]) * 255.0f + 0.5f);
    uint32_t b = (uint32_t)(sat(c[2]) * 255.0f + 0.5f), a = (uint32_t)(sat(alpha) * 255.0f + 0.5f);
    return r | (g << 8) | (b << 16) | (a << 24);
}

// ---------------------------------------------------------------------------
// MatCaps
// ---------------------------------------------------------------------------

typedef enum MatcapKind { MC_STANDARD = 0, MC_TOON, MC_NORMAL, MC_BRUSHED, MC_PEARL } MatcapKind;

typedef struct MatcapDef {
    const char* name;
    int kind;
    float albedo[3];
    float ambient, key, wrap;
    float spec[3], spec_power;
    float rim[3], rim_power;
    float sss[3];             // subsurface-like tint along the terminator
    float env;                // mirror reflection of a studio environment (metals), mixed over the diffuse
    float env_tint[3];
} MatcapDef;

// Close to Blender's bundled set (basic_1 first: the default).
static const MatcapDef MATCAPS[] = {
    { N_("Argila cinza"), MC_STANDARD, { 0.72f, 0.72f, 0.72f }, 0.30f, 0.72f, 0.35f, { 0.18f, 0.18f, 0.18f }, 18.0f,
      { 0.10f, 0.10f, 0.12f }, 3.0f, { 0, 0, 0 }, 0.0f, { 1, 1, 1 } },
    { N_("Argila clara"), MC_STANDARD, { 0.88f, 0.87f, 0.85f }, 0.38f, 0.65f, 0.5f, { 0.30f, 0.30f, 0.30f }, 40.0f,
      { 0.08f, 0.08f, 0.10f }, 2.5f, { 0, 0, 0 }, 0.0f, { 1, 1, 1 } },
    { N_("Argila escura"), MC_STANDARD, { 0.30f, 0.30f, 0.32f }, 0.25f, 0.75f, 0.2f, { 0.35f, 0.35f, 0.38f }, 30.0f,
      { 0.25f, 0.27f, 0.32f }, 2.5f, { 0, 0, 0 }, 0.0f, { 1, 1, 1 } },
    { N_("Argila marrom"), MC_STANDARD, { 0.62f, 0.40f, 0.27f }, 0.28f, 0.75f, 0.45f, { 0.15f, 0.12f, 0.10f }, 12.0f,
      { 0.18f, 0.10f, 0.06f }, 3.0f, { 0.10f, 0.03f, 0.0f }, 0.0f, { 1, 1, 1 } },
    { N_("Pele"), MC_STANDARD, { 0.86f, 0.60f, 0.50f }, 0.30f, 0.70f, 0.7f, { 0.20f, 0.17f, 0.15f }, 20.0f,
      { 0.20f, 0.10f, 0.08f }, 2.5f, { 0.30f, 0.06f, 0.02f }, 0.0f, { 1, 1, 1 } },
    { N_("Jade"), MC_STANDARD, { 0.30f, 0.62f, 0.42f }, 0.35f, 0.60f, 0.9f, { 0.70f, 0.80f, 0.75f }, 90.0f,
      { 0.30f, 0.55f, 0.40f }, 2.0f, { 0.05f, 0.20f, 0.10f }, 0.12f, { 0.6f, 0.9f, 0.7f } },
    { N_("Metal brilhante"), MC_STANDARD, { 0.80f, 0.80f, 0.82f }, 0.05f, 0.25f, 0.0f, { 1.0f, 1.0f, 1.0f }, 200.0f,
      { 0.30f, 0.30f, 0.32f }, 2.0f, { 0, 0, 0 }, 0.92f, { 1.0f, 1.0f, 1.0f } },
    { N_("Metal escovado"), MC_BRUSHED, { 0.70f, 0.70f, 0.72f }, 0.10f, 0.40f, 0.0f, { 0.90f, 0.90f, 0.92f }, 60.0f,
      { 0.20f, 0.20f, 0.22f }, 2.0f, { 0, 0, 0 }, 0.70f, { 0.95f, 0.95f, 1.0f } },
    { N_("Chumbo"), MC_STANDARD, { 0.40f, 0.41f, 0.44f }, 0.15f, 0.55f, 0.1f, { 0.40f, 0.42f, 0.45f }, 14.0f,
      { 0.15f, 0.16f, 0.18f }, 2.0f, { 0, 0, 0 }, 0.35f, { 0.55f, 0.57f, 0.62f } },
    { N_("Pintura de carro"), MC_STANDARD, { 0.65f, 0.06f, 0.06f }, 0.18f, 0.80f, 0.15f, { 1.0f, 1.0f, 1.0f }, 300.0f,
      { 0.45f, 0.10f, 0.12f }, 3.0f, { 0, 0, 0 }, 0.25f, { 1.0f, 0.95f, 0.95f } },
    { N_("Pérola"), MC_PEARL, { 0.90f, 0.88f, 0.86f }, 0.40f, 0.55f, 0.6f, { 0.60f, 0.60f, 0.60f }, 50.0f,
      { 0.35f, 0.30f, 0.45f }, 2.0f, { 0, 0, 0 }, 0.15f, { 1.0f, 0.95f, 1.0f } },
    { N_("Resina"), MC_STANDARD, { 0.95f, 0.55f, 0.12f }, 0.25f, 0.65f, 0.8f, { 1.0f, 0.95f, 0.85f }, 120.0f,
      { 0.60f, 0.30f, 0.05f }, 2.0f, { 0.25f, 0.08f, 0.0f }, 0.10f, { 1.0f, 0.8f, 0.5f } },
    { N_("Toon"), MC_TOON, { 0.80f, 0.80f, 0.80f }, 0.35f, 0.65f, 0.0f, { 1.0f, 1.0f, 1.0f }, 60.0f,
      { 0.0f, 0.0f, 0.0f }, 1.0f, { 0, 0, 0 }, 0.0f, { 1, 1, 1 } },
    { N_("Verificar normais"), MC_NORMAL, { 1, 1, 1 }, 0, 0, 0, { 0, 0, 0 }, 1.0f, { 0, 0, 0 }, 1.0f, { 0, 0, 0 }, 0.0f,
      { 1, 1, 1 } },
};
#define MATCAP_N ((int)(sizeof MATCAPS / sizeof MATCAPS[0]))

int matcap_count(void) { return MATCAP_N; }
const char* matcap_name(int i) { return MATCAPS[i < 0 ? 0 : i >= MATCAP_N ? MATCAP_N - 1 : i].name; }

static float wrapped(vec3 n, vec3 l, float wrap) { return sat((v3_dot(n, l) + wrap) / (1.0f + wrap)); }

// A studio environment for the mirror-like MatCaps: a bright sky band, two softboxes, a dark floor.
static void matcap_env(vec3 r, float out[3]) {
    float sky = smooth01(r.y * 1.6f + 0.25f);
    float base = 0.06f + 0.70f * sky + 0.18f * smooth01(-r.y * 2.0f - 0.6f);
    float box1 = expf(-18.0f * (1.0f - v3_dot(r, v3_norm(v3(-0.55f, 0.55f, 0.62f)))));
    float box2 = expf(-30.0f * (1.0f - v3_dot(r, v3_norm(v3(0.65f, 0.25f, 0.70f)))));
    float horizon = expf(-60.0f * r.y * r.y) * 0.25f;
    float v = base + 1.1f * box1 + 0.6f * box2 + horizon;
    out[0] = out[1] = out[2] = v;
}

void matcap_shade(int i, vec3 n, float out[3]) {
    const MatcapDef* d = &MATCAPS[i < 0 ? 0 : i >= MATCAP_N ? MATCAP_N - 1 : i];
    if (d->kind == MC_NORMAL) { // Blender's check_normal+y: the normal as a color
        out[0] = n.x * 0.5f + 0.5f;
        out[1] = n.y * 0.5f + 0.5f;
        out[2] = n.z * 0.5f + 0.5f;
        return;
    }
    vec3 key = v3_norm(v3(-0.45f, 0.55f, 0.70f)), fill = v3_norm(v3(0.70f, 0.10f, 0.40f)), bounce = v3_norm(v3(0.0f, -0.85f, 0.35f));
    vec3 view = v3(0, 0, 1);
    float dk = wrapped(n, key, d->wrap);
    if (d->kind == MC_TOON) dk = dk > 0.55f ? 1.0f : dk > 0.18f ? 0.55f : 0.12f;
    float diffuse = d->ambient + d->key * dk + 0.28f * d->key * wrapped(n, fill, d->wrap) + 0.12f * wrapped(n, bounce, 0.5f);
    float c[3];
    for (int k = 0; k < 3; k++) c[k] = d->albedo[k] * diffuse;
    float terminator = wrapped(n, key, 0.7f) - wrapped(n, key, 0.0f);
    for (int k = 0; k < 3; k++) c[k] += d->sss[k] * terminator;
    vec3 h1 = v3_norm(v3_add(key, view)), h2 = v3_norm(v3_add(fill, view));
    float s1 = powf(sat(v3_dot(n, h1)), d->spec_power), s2 = 0.35f * powf(sat(v3_dot(n, h2)), d->spec_power);
    if (d->kind == MC_TOON) s1 = s1 > 0.5f ? 1.0f : 0.0f, s2 = 0.0f;
    if (d->kind == MC_BRUSHED) { // stretched highlight across x (an anisotropic look)
        float ax = n.x * 0.35f, ay = (n.y - 0.45f);
        s1 = expf(-(ax * ax * 4.0f + ay * ay * 60.0f));
        s2 = 0.4f * expf(-(n.x * n.x * 3.0f + (n.y + 0.5f) * (n.y + 0.5f) * 80.0f));
    }
    for (int k = 0; k < 3; k++) c[k] += d->spec[k] * (s1 + s2);
    float rim = powf(1.0f - sat(n.z), d->rim_power);
    for (int k = 0; k < 3; k++) c[k] += d->rim[k] * rim;
    if (d->kind == MC_PEARL) { // a hue drift with the viewing angle
        float t = 1.0f - sat(n.z);
        c[0] += 0.10f * sinf(t * 6.0f) * t;
        c[1] += 0.06f * sinf(t * 6.0f + 2.0f) * t;
        c[2] += 0.12f * sinf(t * 6.0f + 4.0f) * t;
    }
    if (d->env > 0.0f) {
        vec3 r = v3(2.0f * n.z * n.x, 2.0f * n.z * n.y, 2.0f * n.z * n.z - 1.0f); // reflect(-view, n)
        float e[3];
        matcap_env(r, e);
        float fres = d->env + (1.0f - d->env) * powf(1.0f - sat(n.z), 5.0f) * 0.5f;
        for (int k = 0; k < 3; k++) c[k] = c[k] * (1.0f - fres) + e[k] * d->env_tint[k] * d->albedo[k] * 1.1f * fres;
        for (int k = 0; k < 3; k++) c[k] += d->spec[k] * s1 * 0.3f;
    }
    for (int k = 0; k < 3; k++) out[k] = sat(c[k]);
}

void matcap_render(int i, int size, uint32_t* texels) {
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float u = ((float)x + 0.5f) / (float)size * 2.0f - 1.0f, v = 1.0f - ((float)y + 0.5f) / (float)size * 2.0f;
            float r2 = u * u + v * v;
            if (r2 > 0.999f) { // extend the rim outward
                float s = 0.9995f / sqrtf(r2);
                u *= s;
                v *= s;
                r2 = u * u + v * v;
            }
            vec3 n = v3(u, v, sqrtf(1.0f - r2));
            float c[3];
            matcap_shade(i, n, c);
            texels[(size_t)y * size + x] = pack(c, 1.0f);
        }
}

// ---------------------------------------------------------------------------
// Studio lights (camera-relative)
// ---------------------------------------------------------------------------

#define SL3(x, y, z) { (x), (y), (z) }
static const StudioLight STUDIO[] = {
    { N_("Padrão"),
      { SL3(-0.42f, 0.55f, 0.72f), SL3(0.70f, -0.05f, 0.71f), SL3(0.0f, -0.98f, 0.20f), SL3(0.25f, 0.55f, -0.80f) },
      { SL3(0.60f, 0.60f, 0.60f), SL3(0.16f, 0.16f, 0.17f), SL3(0.07f, 0.07f, 0.07f), SL3(0.12f, 0.12f, 0.13f) },
      { SL3(0.80f, 0.80f, 0.80f), SL3(0.25f, 0.25f, 0.25f), SL3(0.0f, 0.0f, 0.0f), SL3(0.40f, 0.40f, 0.40f) },
      { 0.15f, 0.5f, 0.8f, 0.3f },
      SL3(0.38f, 0.38f, 0.39f) },
    { N_("Estúdio"),
      { SL3(-0.60f, 0.45f, 0.66f), SL3(0.75f, 0.20f, 0.62f), SL3(0.0f, 0.70f, -0.71f), SL3(0.0f, -0.90f, 0.43f) },
      { SL3(0.78f, 0.76f, 0.72f), SL3(0.28f, 0.30f, 0.34f), SL3(0.30f, 0.30f, 0.32f), SL3(0.08f, 0.08f, 0.08f) },
      { SL3(1.0f, 1.0f, 1.0f), SL3(0.30f, 0.30f, 0.32f), SL3(0.6f, 0.6f, 0.6f), SL3(0.0f, 0.0f, 0.0f) },
      { 0.1f, 0.4f, 0.2f, 0.9f },
      SL3(0.20f, 0.20f, 0.21f) },
    { N_("Ar livre"),
      { SL3(-0.30f, 0.80f, 0.52f), SL3(0.0f, 1.0f, 0.0f), SL3(0.0f, -1.0f, 0.10f), SL3(0.65f, 0.10f, 0.75f) },
      { SL3(0.85f, 0.75f, 0.58f), SL3(0.22f, 0.28f, 0.38f), SL3(0.12f, 0.10f, 0.07f), SL3(0.10f, 0.11f, 0.13f) },
      { SL3(1.0f, 0.92f, 0.80f), SL3(0.10f, 0.12f, 0.15f), SL3(0.0f, 0.0f, 0.0f), SL3(0.15f, 0.15f, 0.16f) },
      { 0.05f, 1.0f, 0.9f, 0.6f },
      SL3(0.22f, 0.25f, 0.30f) },
    { N_("Pintura"),
      { SL3(0.0f, 0.30f, 0.95f), SL3(-0.70f, 0.40f, 0.59f), SL3(0.70f, 0.40f, 0.59f), SL3(0.0f, -0.70f, 0.71f) },
      { SL3(0.35f, 0.35f, 0.35f), SL3(0.15f, 0.15f, 0.15f), SL3(0.15f, 0.15f, 0.15f), SL3(0.10f, 0.10f, 0.10f) },
      { SL3(0.20f, 0.20f, 0.20f), SL3(0.0f, 0.0f, 0.0f), SL3(0.0f, 0.0f, 0.0f), SL3(0.0f, 0.0f, 0.0f) },
      { 1.0f, 1.0f, 1.0f, 1.0f },
      SL3(0.55f, 0.55f, 0.55f) },
    { N_("Contorno"),
      { SL3(-0.30f, 0.40f, 0.87f), SL3(0.75f, 0.35f, -0.56f), SL3(-0.75f, 0.35f, -0.56f), SL3(0.0f, -0.90f, 0.43f) },
      { SL3(0.45f, 0.45f, 0.46f), SL3(0.55f, 0.55f, 0.58f), SL3(0.45f, 0.48f, 0.55f), SL3(0.06f, 0.06f, 0.06f) },
      { SL3(0.5f, 0.5f, 0.5f), SL3(0.9f, 0.9f, 0.9f), SL3(0.8f, 0.8f, 0.85f), SL3(0.0f, 0.0f, 0.0f) },
      { 0.2f, 0.1f, 0.1f, 0.8f },
      SL3(0.22f, 0.22f, 0.23f) },
};
#undef SL3
#define STUDIO_N ((int)(sizeof STUDIO / sizeof STUDIO[0]))

int studio_light_count(void) { return STUDIO_N; }
const StudioLight* studio_light_get(int i) { return &STUDIO[i < 0 ? 0 : i >= STUDIO_N ? STUDIO_N - 1 : i]; }

void studio_light_shade(const StudioLight* l, vec3 n, const float base[3], const float spec[3], float roughness, float out[3]) {
    float shininess = exp2f(10.0f * (1.0f - sat(roughness)) + 1.0f), norm = shininess * 0.125f + 1.0f;
    float diff[3] = { l->ambient[0], l->ambient[1], l->ambient[2] }, sp[3] = { 0, 0, 0 };
    vec3 view = v3(0, 0, 1);
    for (int i = 0; i < 4; i++) {
        vec3 L = v3_norm(v3(l->dir[i][0], l->dir[i][1], l->dir[i][2]));
        float nl = v3_dot(n, L), w = l->smooth[i];
        float wrap = sat((nl + w) / ((1.0f + w) * (1.0f + w)));
        vec3 h = v3_norm(v3_add(L, view));
        float s = powf(sat(v3_dot(n, h)), shininess) * sat(nl) * norm;
        for (int k = 0; k < 3; k++) {
            diff[k] += l->diffuse[i][k] * wrap;
            sp[k] += l->specular[i][k] * s;
        }
    }
    for (int k = 0; k < 3; k++) out[k] = base[k] * diff[k] + spec[k] * sp[k];
}

// ---------------------------------------------------------------------------
// World HDRIs (Material Preview)
// ---------------------------------------------------------------------------

// Lobe colors are given as the energy they bring (irradiance on a surface facing them, like a sun's strength); the
// amplitude of the spherical Gaussian is energy * sharpness / (2 pi).
#define V3(x, y, z) { (x), (y), (z) }
static const StudioHdri HDRI_DEFS[] = {
    { N_("Floresta"), V3(0.32f, 0.42f, 0.55f), V3(0.36f, 0.40f, 0.33f), V3(0.07f, 0.10f, 0.05f), 3,
      { V3(0.40f, 0.30f, 0.866f), V3(-0.30f, -0.20f, 0.933f), V3(0.0f, 0.95f, 0.31f) },
      { V3(2.2f, 2.0f, 1.7f), V3(0.35f, 0.42f, 0.50f), V3(0.10f, 0.16f, 0.06f) },
      { 300.0f, 5.0f, 3.0f } },
    { N_("Estúdio"), V3(0.05f, 0.05f, 0.055f), V3(0.07f, 0.07f, 0.075f), V3(0.025f, 0.025f, 0.025f), 4,
      { V3(-0.60f, 0.50f, 0.62f), V3(0.70f, 0.35f, 0.62f), V3(0.0f, -0.80f, 0.60f), V3(0.0f, 0.0f, 1.0f) },
      { V3(1.6f, 1.6f, 1.6f), V3(0.8f, 0.8f, 0.85f), V3(0.4f, 0.4f, 0.4f), V3(0.6f, 0.6f, 0.6f) },
      { 40.0f, 30.0f, 25.0f, 18.0f } },
    { N_("Cidade"), V3(0.40f, 0.50f, 0.65f), V3(0.48f, 0.48f, 0.48f), V3(0.18f, 0.18f, 0.20f), 2,
      { V3(-0.50f, 0.60f, 0.62f), V3(0.70f, -0.70f, 0.10f) },
      { V3(2.4f, 2.3f, 2.1f), V3(0.20f, 0.20f, 0.22f) },
      { 500.0f, 3.0f } },
    { N_("Pátio"), V3(0.38f, 0.52f, 0.78f), V3(0.52f, 0.47f, 0.40f), V3(0.24f, 0.19f, 0.14f), 2,
      { V3(0.30f, -0.70f, 0.65f), V3(-0.80f, 0.40f, 0.20f) },
      { V3(2.8f, 2.6f, 2.3f), V3(0.30f, 0.25f, 0.18f) },
      { 700.0f, 4.0f } },
    { N_("Interior"), V3(0.28f, 0.25f, 0.22f), V3(0.33f, 0.29f, 0.24f), V3(0.13f, 0.11f, 0.09f), 3,
      { V3(0.96f, 0.0f, 0.28f), V3(-0.40f, 0.60f, 0.69f), V3(0.0f, -0.95f, 0.31f) },
      { V3(1.6f, 1.7f, 1.8f), V3(0.9f, 0.7f, 0.45f), V3(0.25f, 0.24f, 0.22f) },
      { 12.0f, 60.0f, 6.0f } },
    { N_("Noite"), V3(0.02f, 0.03f, 0.07f), V3(0.045f, 0.05f, 0.09f), V3(0.01f, 0.01f, 0.012f), 2,
      { V3(-0.30f, 0.50f, 0.81f), V3(0.80f, -0.58f, 0.10f) },
      { V3(0.55f, 0.60f, 0.75f), V3(0.20f, 0.13f, 0.06f) },
      { 1500.0f, 4.0f } },
    { N_("Nascer do sol"), V3(0.30f, 0.40f, 0.62f), V3(0.90f, 0.60f, 0.40f), V3(0.14f, 0.10f, 0.08f), 2,
      { V3(0.98f, 0.10f, 0.15f), V3(0.70f, 0.0f, 0.70f) },
      { V3(2.6f, 1.8f, 1.1f), V3(0.35f, 0.30f, 0.30f) },
      { 450.0f, 4.0f } },
    { N_("Pôr do sol"), V3(0.18f, 0.24f, 0.45f), V3(1.0f, 0.45f, 0.20f), V3(0.09f, 0.06f, 0.05f), 2,
      { V3(-0.85f, 0.52f, 0.06f), V3(-0.70f, 0.40f, 0.60f) },
      { V3(3.0f, 1.4f, 0.5f), V3(0.30f, 0.18f, 0.15f) },
      { 380.0f, 3.0f } },
};
#undef V3
#define HDRI_N ((int)(sizeof HDRI_DEFS / sizeof HDRI_DEFS[0]))

int studio_hdri_count(void) { return HDRI_N; }
const StudioHdri* studio_hdri_get(int i) { return &HDRI_DEFS[i < 0 ? 0 : i >= HDRI_N ? HDRI_N - 1 : i]; }

void studio_hdri_rotate(const StudioHdri* h, float rotation, StudioHdri* out) {
    *out = *h;
    float c = cosf(rotation), s = sinf(rotation);
    for (int i = 0; i < h->lobe_count; i++) {
        float x = h->lobe_dir[i][0], y = h->lobe_dir[i][1];
        out->lobe_dir[i][0] = c * x - s * y;
        out->lobe_dir[i][1] = s * x + c * y;
    }
}

static void gradient(const StudioHdri* h, float z, float blur, float out[3]) {
    float t = z / (0.15f + 0.85f * sat(blur));
    if (t >= 0.0f) mix3(h->horizon, h->sky, smooth01(t), out);
    else mix3(h->horizon, h->ground, smooth01(-t), out);
}

// Spherical Gaussian a * exp(lambda * (dot(mu, v) - 1)) blurred by a normalized one of sharpness lb: sharpness
// lambda * lb / (lambda + lb), amplitude a * lb / (lambda + lb).
void studio_hdri_eval(const StudioHdri* h, vec3 d, float blur, float out[3]) {
    gradient(h, d.z, blur, out);
    float b = blur < 0.01f ? 0.01f : blur, lb = 2.0f / (b * b);
    for (int i = 0; i < h->lobe_count; i++) {
        float l = h->lobe_sharp[i];
        float l2 = l * lb / (l + lb), scale = lb / (l + lb);
        vec3 mu = v3_norm(v3(h->lobe_dir[i][0], h->lobe_dir[i][1], h->lobe_dir[i][2]));
        float g = expf(l2 * (v3_dot(mu, d) - 1.0f)) * scale * l / (2.0f * TL_PI);
        for (int k = 0; k < 3; k++) out[k] += h->lobe_col[i][k] * g;
    }
}

// The exact integral of two spherical Gaussians over the sphere: 4 pi a1 a2 e^-(l1 + l2) sinh(|l1 mu1 + l2 mu2|) / |.|
static float sg_inner(vec3 m1, float l1, vec3 m2, float l2) {
    vec3 v = v3_add(v3_scale(m1, l1), v3_scale(m2, l2));
    float dm = v3_len(v);
    float e1 = expf(dm - l1 - l2), e2 = expf(-dm - l1 - l2);
    if (dm < 1e-4f) return 4.0f * TL_PI * expf(-l1 - l2);
    return 2.0f * TL_PI * (e1 - e2) / dm;
}

void studio_hdri_irradiance(const StudioHdri* h, vec3 n, float out[3]) {
    gradient(h, n.z * 0.75f, 1.0f, out); // the gradient seen through the cosine lobe: a softer version of itself
    // The clamped cosine as a spherical Gaussian (sharpness 2.133, amplitude 1.17); divided by pi: radiance of white
    for (int i = 0; i < h->lobe_count; i++) {
        float l = h->lobe_sharp[i], a = l / (2.0f * TL_PI);
        vec3 mu = v3_norm(v3(h->lobe_dir[i][0], h->lobe_dir[i][1], h->lobe_dir[i][2]));
        float e = a * 1.17f * sg_inner(mu, l, n, 2.133f) / TL_PI;
        for (int k = 0; k < 3; k++) out[k] += h->lobe_col[i][k] * e;
    }
}

// ---------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------

static float tonemap(float x) { // what the Material Preview shader does: a soft shoulder, then sRGB
    x = x < 0.0f ? 0.0f : x;
    float t = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
    t = sat(t);
    return t <= 0.0031308f ? 12.92f * t : 1.055f * powf(t, 1.0f / 2.4f) - 0.055f;
}

void studio_preview_render(int kind, int index, int size, uint32_t* texels) {
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float u = ((float)x + 0.5f) / (float)size * 2.0f - 1.0f, v = 1.0f - ((float)y + 0.5f) / (float)size * 2.0f;
            float r2 = u * u + v * v, cover = sat((1.0f - sqrtf(r2)) * (float)size * 0.5f + 0.5f);
            if (cover <= 0.0f) {
                texels[(size_t)y * size + x] = 0;
                continue;
            }
            if (r2 > 0.999f) r2 = 0.999f;
            vec3 n = v3(u, v, sqrtf(1.0f - r2));
            float c[3];
            if (kind == 0) {
                matcap_shade(index, n, c);
            } else if (kind == 1) {
                static const float gray[3] = { 0.8f, 0.8f, 0.8f }, spec[3] = { 0.05f, 0.05f, 0.05f };
                studio_light_shade(studio_light_get(index), n, gray, spec, 0.4f, c);
            } else { // a chrome ball: the reflection, the world seen from the front (x right, z up, looking +y)
                vec3 r = v3(2.0f * n.z * n.x, 2.0f * n.z * n.y, 2.0f * n.z * n.z - 1.0f);
                vec3 w = v3(r.x, -r.z, r.y); // view space -> world: the camera looks along +Y
                studio_hdri_eval(studio_hdri_get(index), w, 0.02f, c);
                for (int k = 0; k < 3; k++) c[k] = tonemap(c[k] * 0.9f);
            }
            texels[(size_t)y * size + x] = pack(c, cover);
        }
}
