// Volumetric fog and volumetric lights: defaults and the "key=value" lists of the .tlend (volumetrics.h).
#include "volumetrics.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void fog_settings_defaults(FogSettings* f) {
    memset(f, 0, sizeof *f);
    f->density = 0.02f;
    f->falloff = 0.2f;
    f->color[0] = f->color[1] = f->color[2] = 1.0f;
    f->anisotropy = 0.2f;
    f->distance = 1000.0f;
    f->noise_scale = 4.0f;
}

void light_volumetric_defaults(LightVolumetric* v) {
    memset(v, 0, sizeof *v);
    v->scatter = 1.0f;
    v->density = 0.1f;
    v->range = 10.0f;
    v->anisotropy = 0.3f;
    v->noise_scale = 0.5f;
    v->shadows = true;
    v->soft = 0.3f;
}

typedef struct VolKV {
    const char* name;
    int kind; // 0 float, 2 bool
    size_t off;
} VolKV;

#define FK(name, kind, field) { name, kind, offsetof(FogSettings, field) }
#define FK3(name, field) FK(name "_r", 0, field), { name "_g", 0, offsetof(FogSettings, field) + sizeof(float) }, \
    { name "_b", 0, offsetof(FogSettings, field) + 2 * sizeof(float) }
static const VolKV FOG_KV[] = {
    FK("enabled", 2, enabled),   FK("density", 0, density),   FK("height", 0, height),        FK("falloff", 0, falloff),
    FK3("color", color),         FK("anisotropy", 0, anisotropy), FK3("emission", emission),  FK("start", 0, start),
    FK("distance", 0, distance), FK("noise", 0, noise),       FK("noise_scale", 0, noise_scale), FK3("wind", wind),
};
#undef FK
#undef FK3
#define LK(name, kind, field) { name, kind, offsetof(LightVolumetric, field) }
static const VolKV LVOL_KV[] = {
    LK("scatter", 0, scatter), LK("enabled", 2, enabled), LK("density", 0, density), LK("range", 0, range),
    LK("anisotropy", 0, anisotropy), LK("noise", 0, noise), LK("noise_scale", 0, noise_scale), LK("shadows", 2, shadows),
    LK("soft", 0, soft),
};
#undef LK

static void kv_write(const VolKV* kv, int n, const void* data, char* out, unsigned cap) {
    unsigned at = 0;
    out[0] = '\0';
    for (int i = 0; i < n && at < cap; i++) {
        const char* p = (const char*)data + kv[i].off;
        int w = kv[i].kind == 0 ? snprintf(out + at, cap - at, "%s%s=%.9g", at ? ";" : "", kv[i].name, *(const float*)p)
                                : snprintf(out + at, cap - at, "%s%s=%d", at ? ";" : "", kv[i].name, *(const bool*)p ? 1 : 0);
        if (w < 0) break;
        at += (unsigned)w;
    }
}

static void kv_parse(const VolKV* kv, int n, void* data, const char* list) {
    const char* q = list;
    while (q && *q) {
        while (*q == ' ') q++;
        const char* end = strchr(q, ';');
        size_t len = end ? (size_t)(end - q) : strlen(q);
        char tok[96];
        if (len >= sizeof tok) len = sizeof tok - 1;
        memcpy(tok, q, len);
        tok[len] = 0;
        while (len > 0 && (tok[len - 1] == '\n' || tok[len - 1] == '\r' || tok[len - 1] == ' ')) tok[--len] = 0;
        char* eq = strchr(tok, '=');
        if (eq) {
            *eq = 0;
            for (int i = 0; i < n; i++) {
                if (strcmp(kv[i].name, tok) != 0) continue;
                char* p = (char*)data + kv[i].off;
                if (kv[i].kind == 0) *(float*)p = (float)atof(eq + 1);
                else *(bool*)p = atoi(eq + 1) != 0;
                break;
            }
        }
        q = end ? end + 1 : NULL;
    }
}

static float clampf_(float x, float lo, float hi) { return x != x ? lo : x < lo ? lo : x > hi ? hi : x; }

void fog_settings_params(const FogSettings* f, char* out, unsigned cap) { kv_write(FOG_KV, (int)(sizeof FOG_KV / sizeof *FOG_KV), f, out, cap); }

void fog_settings_parse(FogSettings* f, const char* params) {
    kv_parse(FOG_KV, (int)(sizeof FOG_KV / sizeof *FOG_KV), f, params);
    f->density = clampf_(f->density, 0.0f, 1e4f);
    f->falloff = clampf_(f->falloff, 0.0f, 100.0f);
    f->anisotropy = clampf_(f->anisotropy, -0.99f, 0.99f);
    f->start = clampf_(f->start, 0.0f, 1e7f);
    f->distance = clampf_(f->distance, 0.0f, 1e7f);
    f->noise = clampf_(f->noise, 0.0f, 1.0f);
    f->noise_scale = clampf_(f->noise_scale, 1e-3f, 1e5f);
    for (int k = 0; k < 3; k++) f->color[k] = clampf_(f->color[k], 0.0f, 1.0f);
}

void light_volumetric_params(const LightVolumetric* v, char* out, unsigned cap) {
    kv_write(LVOL_KV, (int)(sizeof LVOL_KV / sizeof *LVOL_KV), v, out, cap);
}

void light_volumetric_parse(LightVolumetric* v, const char* params) {
    kv_parse(LVOL_KV, (int)(sizeof LVOL_KV / sizeof *LVOL_KV), v, params);
    v->scatter = clampf_(v->scatter, 0.0f, 1e4f);
    v->density = clampf_(v->density, 0.0f, 1e4f);
    v->range = clampf_(v->range, 1e-3f, 1e6f);
    v->anisotropy = clampf_(v->anisotropy, -0.99f, 0.99f);
    v->noise = clampf_(v->noise, 0.0f, 1.0f);
    v->noise_scale = clampf_(v->noise_scale, 1e-3f, 1e5f);
    v->soft = clampf_(v->soft, 0.0f, 1.0f);
}

bool light_volumetric_is_default(const LightVolumetric* v) {
    LightVolumetric d;
    light_volumetric_defaults(&d);
    char a[512], b[512];
    light_volumetric_params(v, a, sizeof a);
    light_volumetric_params(&d, b, sizeof b);
    return strcmp(a, b) == 0;
}
