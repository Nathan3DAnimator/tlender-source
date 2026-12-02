// Export Textures: presets, channel packing, dilation and the files (texexport.h).
#include "texexport.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "imageout.h"
#include "platform.h"
#include "scene.h"
#include "texcomp.h"

// --- Presets ------------------------------------------------------------------------------------------------------

#define C_(ch, c) { TES_CHANNEL, (uint8_t)(ch), (uint8_t)(c), 0.0f }
#define V_(conv, c) { TES_CONVERT, (uint8_t)(conv), (uint8_t)(c), 0.0f }
#define M_(map, c) { TES_MESHMAP, (uint8_t)(map), (uint8_t)(c), 0.0f }
#define K_(v) { TES_CONSTANT, 0, 0, (v) }
#define RGB_CH(ch) { C_(ch, 0), C_(ch, 1), C_(ch, 2), K_(1) }
#define GRAY_CH(ch) { C_(ch, 0), K_(0), K_(0), K_(1) }
#define RGB_V(conv) { V_(conv, 0), V_(conv, 1), V_(conv, 2), K_(1) }
#define GRAY_V(conv) { V_(conv, 0), K_(0), K_(0), K_(1) }
#define RGB_M(map) { M_(map, 0), M_(map, 1), M_(map, 2), K_(1) }
#define GRAY_M(map) { M_(map, 0), K_(0), K_(0), K_(1) }

#define UDIM "(.$udim)"

static const TexExportPreset PRESETS[] = {
    { "pbr_metal_rough", N_("PBR Metálico/Rugosidade"), IMF_PNG, 8, {
        { "$mesh_$textureSet_BaseColor" UDIM, 3, RGB_CH(TCH_BASE_COLOR), true },
        { "$mesh_$textureSet_Metallic" UDIM, 1, GRAY_CH(TCH_METALLIC), false },
        { "$mesh_$textureSet_Roughness" UDIM, 1, GRAY_CH(TCH_ROUGHNESS), false },
        { "$mesh_$textureSet_Normal" UDIM, 3, RGB_V(TEC_NORMAL_OPENGL), false },
        { "$mesh_$textureSet_Height" UDIM, 1, GRAY_V(TEC_HEIGHT_01), false },
        { "$mesh_$textureSet_Emissive" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
      }, 6 },
    { "blender", N_("Blender (Principled BSDF)"), IMF_PNG, 8, {
        { "$textureSet_BaseColor" UDIM, 3, RGB_CH(TCH_BASE_COLOR), true },
        { "$textureSet_Metallic" UDIM, 1, GRAY_CH(TCH_METALLIC), false },
        { "$textureSet_Roughness" UDIM, 1, GRAY_CH(TCH_ROUGHNESS), false },
        { "$textureSet_Normal" UDIM, 3, RGB_V(TEC_NORMAL_OPENGL), false },
        { "$textureSet_Height" UDIM, 1, GRAY_V(TEC_HEIGHT_01), false },
        { "$textureSet_Emission" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
        { "$textureSet_Alpha" UDIM, 1, GRAY_CH(TCH_OPACITY), false },
        { "$textureSet_Subsurface" UDIM, 1, GRAY_CH(TCH_SCATTERING), false },
      }, 8 },
    { "unreal_packed", N_("Unreal Engine (empacotado)"), IMF_PNG, 8, {
        { "$mesh_$textureSet_BaseColor" UDIM, 3, RGB_CH(TCH_BASE_COLOR), true },
        { "$mesh_$textureSet_OcclusionRoughnessMetallic" UDIM, 3, { V_(TEC_AO_MIXED, 0), C_(TCH_ROUGHNESS, 0), C_(TCH_METALLIC, 0), K_(1) }, false },
        { "$mesh_$textureSet_Normal" UDIM, 3, RGB_V(TEC_NORMAL_DIRECTX), false },
        { "$mesh_$textureSet_Emissive" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
      }, 4 },
    { "unity_hdrp", N_("Unity HD Render Pipeline (Metallic Standard)"), IMF_PNG, 8, {
        { "$mesh_$textureSet_BaseMap" UDIM, 4, { C_(TCH_BASE_COLOR, 0), C_(TCH_BASE_COLOR, 1), C_(TCH_BASE_COLOR, 2), C_(TCH_OPACITY, 0) }, true },
        { "$mesh_$textureSet_MaskMap" UDIM, 4, { C_(TCH_METALLIC, 0), V_(TEC_AO_MIXED, 0), K_(0), V_(TEC_GLOSSINESS, 0) }, false },
        { "$mesh_$textureSet_Normal" UDIM, 3, RGB_V(TEC_NORMAL_OPENGL), false },
        { "$mesh_$textureSet_Emissive" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
      }, 4 },
    { "unity_urp", N_("Unity Universal Render Pipeline (Metallic Standard)"), IMF_PNG, 8, {
        { "$mesh_$textureSet_BaseMap" UDIM, 4, { C_(TCH_BASE_COLOR, 0), C_(TCH_BASE_COLOR, 1), C_(TCH_BASE_COLOR, 2), C_(TCH_OPACITY, 0) }, true },
        { "$mesh_$textureSet_MetallicSmoothness" UDIM, 4, { C_(TCH_METALLIC, 0), K_(0), K_(0), V_(TEC_GLOSSINESS, 0) }, false },
        { "$mesh_$textureSet_Normal" UDIM, 3, RGB_V(TEC_NORMAL_OPENGL), false },
        { "$mesh_$textureSet_Occlusion" UDIM, 1, GRAY_V(TEC_AO_MIXED), false },
        { "$mesh_$textureSet_Emission" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
      }, 5 },
    { "gltf", N_("glTF PBR Metálico/Rugosidade"), IMF_PNG, 8, {
        { "$mesh_$textureSet_baseColor" UDIM, 4, { C_(TCH_BASE_COLOR, 0), C_(TCH_BASE_COLOR, 1), C_(TCH_BASE_COLOR, 2), C_(TCH_OPACITY, 0) }, true },
        { "$mesh_$textureSet_occlusionRoughnessMetallic" UDIM, 3, { V_(TEC_AO_MIXED, 0), C_(TCH_ROUGHNESS, 0), C_(TCH_METALLIC, 0), K_(1) }, false },
        { "$mesh_$textureSet_normal" UDIM, 3, RGB_V(TEC_NORMAL_OPENGL), false },
        { "$mesh_$textureSet_emissive" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
      }, 4 },
    { "arnold", N_("Arnold (aiStandardSurface)"), IMF_PNG, 8, {
        { "$mesh_$textureSet_BaseColor" UDIM, 3, RGB_CH(TCH_BASE_COLOR), true },
        { "$mesh_$textureSet_Metalness" UDIM, 1, GRAY_CH(TCH_METALLIC), false },
        { "$mesh_$textureSet_Roughness" UDIM, 1, GRAY_CH(TCH_ROUGHNESS), false },
        { "$mesh_$textureSet_Normal" UDIM, 3, RGB_V(TEC_NORMAL_OPENGL), false },
        { "$mesh_$textureSet_Height" UDIM, 1, GRAY_V(TEC_HEIGHT_01), false },
        { "$mesh_$textureSet_Emissive" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
        { "$mesh_$textureSet_Opacity" UDIM, 1, GRAY_CH(TCH_OPACITY), false },
        { "$mesh_$textureSet_SSS" UDIM, 1, GRAY_CH(TCH_SCATTERING), false },
      }, 8 },
    { "redshift", N_("Redshift (rsMaterial)"), IMF_PNG, 8, {
        { "$mesh_$textureSet_Diffuse" UDIM, 3, RGB_CH(TCH_BASE_COLOR), true },
        { "$mesh_$textureSet_Metalness" UDIM, 1, GRAY_CH(TCH_METALLIC), false },
        { "$mesh_$textureSet_Roughness" UDIM, 1, GRAY_CH(TCH_ROUGHNESS), false },
        { "$mesh_$textureSet_Normal" UDIM, 3, RGB_V(TEC_NORMAL_OPENGL), false },
        { "$mesh_$textureSet_Height" UDIM, 1, GRAY_V(TEC_HEIGHT_01), false },
        { "$mesh_$textureSet_Emissive" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
      }, 6 },
    { "vray", N_("V-Ray (Metálico/Rugosidade)"), IMF_PNG, 8, {
        { "$mesh_$textureSet_Diffuse" UDIM, 3, RGB_CH(TCH_BASE_COLOR), true },
        { "$mesh_$textureSet_Metalness" UDIM, 1, GRAY_CH(TCH_METALLIC), false },
        { "$mesh_$textureSet_Reflection" UDIM, 1, GRAY_CH(TCH_SPECULAR), false },
        { "$mesh_$textureSet_Glossiness" UDIM, 1, GRAY_V(TEC_GLOSSINESS), false },
        { "$mesh_$textureSet_Normal" UDIM, 3, RGB_V(TEC_NORMAL_DIRECTX), false },
        { "$mesh_$textureSet_Height" UDIM, 1, GRAY_V(TEC_HEIGHT_01), false },
      }, 6 },
    { "spec_gloss", N_("PBR Especular/Brilho (convertido)"), IMF_PNG, 8, {
        { "$mesh_$textureSet_Diffuse" UDIM, 3, RGB_V(TEC_DIFFUSE), true },
        { "$mesh_$textureSet_Specular" UDIM, 3, RGB_V(TEC_SPECULAR), true },
        { "$mesh_$textureSet_Glossiness" UDIM, 1, GRAY_V(TEC_GLOSSINESS), false },
        { "$mesh_$textureSet_Normal" UDIM, 3, RGB_V(TEC_NORMAL_OPENGL), false },
        { "$mesh_$textureSet_Height" UDIM, 1, GRAY_V(TEC_HEIGHT_01), false },
      }, 5 },
    { "godot", N_("Godot (ORM)"), IMF_PNG, 8, {
        { "$mesh_$textureSet_albedo" UDIM, 4, { C_(TCH_BASE_COLOR, 0), C_(TCH_BASE_COLOR, 1), C_(TCH_BASE_COLOR, 2), C_(TCH_OPACITY, 0) }, true },
        { "$mesh_$textureSet_orm" UDIM, 3, { V_(TEC_AO_MIXED, 0), C_(TCH_ROUGHNESS, 0), C_(TCH_METALLIC, 0), K_(1) }, false },
        { "$mesh_$textureSet_normal" UDIM, 3, RGB_V(TEC_NORMAL_OPENGL), false },
        { "$mesh_$textureSet_emission" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
      }, 4 },
    { "exr_linear", N_("OpenEXR de 32 bits (todos os canais)"), IMF_OPEN_EXR, 32, {
        { "$mesh_$textureSet_BaseColor" UDIM, 3, RGB_CH(TCH_BASE_COLOR), true },
        { "$mesh_$textureSet_Metallic" UDIM, 1, GRAY_CH(TCH_METALLIC), false },
        { "$mesh_$textureSet_Roughness" UDIM, 1, GRAY_CH(TCH_ROUGHNESS), false },
        { "$mesh_$textureSet_Normal" UDIM, 3, RGB_V(TEC_NORMAL_OPENGL), false },
        { "$mesh_$textureSet_Height" UDIM, 1, GRAY_CH(TCH_HEIGHT), false },
        { "$mesh_$textureSet_Emissive" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
      }, 6 },
    { "mesh_maps", N_("Mapas da malha"), IMF_PNG, 16, {
        { "$mesh_$textureSet_normal_base" UDIM, 3, RGB_M(MESHMAP_NORMAL), false },
        { "$mesh_$textureSet_world_space_normals" UDIM, 3, RGB_M(MESHMAP_WORLD_NORMAL), false },
        { "$mesh_$textureSet_id" UDIM, 3, RGB_M(MESHMAP_ID), false },
        { "$mesh_$textureSet_ambient_occlusion" UDIM, 1, GRAY_M(MESHMAP_AO), false },
        { "$mesh_$textureSet_curvature" UDIM, 1, GRAY_M(MESHMAP_CURVATURE), false },
        { "$mesh_$textureSet_position" UDIM, 3, RGB_M(MESHMAP_POSITION), false },
        { "$mesh_$textureSet_thickness" UDIM, 1, GRAY_M(MESHMAP_THICKNESS), false },
        { "$mesh_$textureSet_height" UDIM, 1, GRAY_M(MESHMAP_HEIGHT), false },
        { "$mesh_$textureSet_bent_normals" UDIM, 3, RGB_M(MESHMAP_BENT_NORMAL), false },
        { "$mesh_$textureSet_opacity" UDIM, 1, GRAY_M(MESHMAP_OPACITY), false },
      }, 10 },
    // I34: the Rivora Engine's own baked layout (its material_bake.comp): the base color in sRGB with the alpha, and one
    // RGBA8 map with the tangent normal's X and Y (OpenGL, 0.5 + n / 2), the roughness and the metallic; the emission
    { "realengine", N_("Rivora Engine (empacotado)"), IMF_PNG, 8, {
        { "$mesh_$textureSet_BaseColor" UDIM, 4, { C_(TCH_BASE_COLOR, 0), C_(TCH_BASE_COLOR, 1), C_(TCH_BASE_COLOR, 2), C_(TCH_OPACITY, 0) }, true },
        { "$mesh_$textureSet_NormalRoughnessMetallic" UDIM, 4, { V_(TEC_NORMAL_OPENGL, 0), V_(TEC_NORMAL_OPENGL, 1), C_(TCH_ROUGHNESS, 0), C_(TCH_METALLIC, 0) }, false },
        { "$mesh_$textureSet_Emissive" UDIM, 3, RGB_CH(TCH_EMISSIVE), true },
      }, 3 },
};

int texexport_preset_count(void) { return (int)(sizeof PRESETS / sizeof PRESETS[0]); }
const TexExportPreset* texexport_preset(int i) { return i >= 0 && i < texexport_preset_count() ? &PRESETS[i] : NULL; }
const TexExportPreset* texexport_preset_find(const char* id) {
    for (int i = 0; id && i < texexport_preset_count(); i++)
        if (strcmp(PRESETS[i].id, id) == 0) return &PRESETS[i];
    return NULL;
}

void texexport_options_default(TexExportOptions* o) {
    memset(o, 0, sizeof *o);
    o->format = -1;
    o->padding = -1; // Substance's default: infinite dilation
}

// --- Names --------------------------------------------------------------------------------------------------------

static const char* var_value(const char* name, size_t n, const char* mesh, const char* set, const char* udim) {
    if (n == 4 && strncmp(name, "mesh", 4) == 0) return mesh;
    if (n == 10 && strncmp(name, "textureSet", 10) == 0) return set;
    if (n == 4 && strncmp(name, "udim", 4) == 0) return udim;
    return "";
}

// Expands $vars of [s, e) into out; returns whether every variable met was non-empty.
static bool expand(const char* s, const char* e, const char* mesh, const char* set, const char* udim, char* out, size_t cap,
                   size_t* len) {
    bool all = true;
    while (s < e) {
        if (*s == '(') { // an optional group: only when its variables are not empty
            int depth = 1;
            const char* q = s + 1;
            while (q < e && depth) {
                if (*q == '(') depth++;
                else if (*q == ')') depth--;
                if (depth) q++;
            }
            char tmp[256];
            size_t tl = 0;
            tmp[0] = '\0';
            if (expand(s + 1, q, mesh, set, udim, tmp, sizeof tmp, &tl)) {
                size_t n = strlen(tmp);
                if (*len + n < cap) {
                    memcpy(out + *len, tmp, n);
                    *len += n;
                    out[*len] = '\0';
                }
            }
            s = q < e ? q + 1 : q;
            continue;
        }
        if (*s == '$') {
            const char* q = s + 1;
            while (q < e && ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9'))) q++;
            const char* v = var_value(s + 1, (size_t)(q - s - 1), mesh, set, udim);
            if (!v[0]) all = false;
            size_t n = strlen(v);
            if (*len + n < cap) {
                memcpy(out + *len, v, n);
                *len += n;
                out[*len] = '\0';
            }
            s = q;
            continue;
        }
        if (*len + 1 < cap) {
            out[(*len)++] = *s;
            out[*len] = '\0';
        }
        s++;
    }
    return all;
}

void texexport_name(const char* pattern, const char* mesh, const char* set, int udim, char* out, size_t cap) {
    char u[16] = "";
    if (udim > 0) snprintf(u, sizeof u, "%d", udim);
    size_t len = 0;
    if (cap) out[0] = '\0';
    expand(pattern, pattern + strlen(pattern), mesh, set, u, out, cap, &len);
    for (char* c = out; *c; c++) // no folders or characters Windows refuses
        if (*c == '/' || *c == '\\' || *c == ':' || *c == '*' || *c == '?' || *c == '"' || *c == '<' || *c == '>' || *c == '|')
            *c = '_';
}

// --- Dilation (jump flooding) ---------------------------------------------------------------------------------------

typedef struct JfaCtx {
    const int32_t* in;
    int32_t* out;
    int w, h, step;
} JfaCtx;

static void jfa_row(void* arg, int y) {
    JfaCtx* c = arg;
    for (int x = 0; x < c->w; x++) {
        int32_t best = c->in[(size_t)y * c->w + x];
        float bd = 1e30f;
        if (best >= 0) {
            int bx = best % c->w, by = best / c->w;
            bd = (float)((bx - x) * (bx - x) + (by - y) * (by - y));
        }
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int nx = x + dx * c->step, ny = y + dy * c->step;
                if (nx < 0 || ny < 0 || nx >= c->w || ny >= c->h) continue;
                int32_t s = c->in[(size_t)ny * c->w + nx];
                if (s < 0) continue;
                int sx = s % c->w, sy = s / c->w;
                float d = (float)((sx - x) * (sx - x) + (sy - y) * (sy - y));
                if (d < bd) {
                    bd = d;
                    best = s;
                }
            }
        c->out[(size_t)y * c->w + x] = best;
    }
}

void texexport_dilate(float* data, int w, int h, int comps, const unsigned char* cov, int padding) {
    if (padding == 0 || !cov) return;
    size_t n = (size_t)w * h;
    int32_t* a = malloc(sizeof(int32_t) * n);
    int32_t* b = malloc(sizeof(int32_t) * n);
    if (!a || !b) {
        free(a);
        free(b);
        return;
    }
    bool any = false;
    for (size_t i = 0; i < n; i++) {
        a[i] = cov[i] ? (int32_t)i : -1;
        any |= cov[i] != 0;
    }
    if (any) {
        int step = 1;
        while (step < (w > h ? w : h)) step <<= 1;
        for (step >>= 1; step >= 1; step >>= 1) {
            JfaCtx c = { a, b, w, h, step };
            tl_parallel_for(h, jfa_row, &c);
            int32_t* t = a;
            a = b;
            b = t;
        }
        float lim = padding < 0 ? 1e30f : (float)padding * padding;
        for (size_t i = 0; i < n; i++) {
            if (cov[i] || a[i] < 0) continue;
            int x = (int)(i % w), y = (int)(i / w), sx = a[i] % w, sy = a[i] / w;
            if ((float)((sx - x) * (sx - x) + (sy - y) * (sy - y)) > lim) continue;
            memcpy(data + i * comps, data + (size_t)a[i] * comps, sizeof(float) * (size_t)comps);
        }
    }
    free(a);
    free(b);
}

// --- Maps ---------------------------------------------------------------------------------------------------------

typedef struct MapCache {
    TexImage ch[TCH_COUNT];
    bool have[TCH_COUNT];
    TexImage normal;
    bool have_normal;
} MapCache;

static const TexImage* cached_channel(Scene* s, TexProject* p, TexSet* t, int tile, MapCache* mc, int ch) {
    if (ch == TCH_NORMAL) {
        if (!mc->have_normal) mc->have_normal = texcomp_channel_float(s, p, t, TCH_NORMAL, tile, &mc->normal);
        return mc->have_normal ? &mc->normal : NULL;
    }
    if (!t->ch[ch].on) return NULL;
    if (!mc->have[ch]) mc->have[ch] = texcomp_channel_float(s, p, t, ch, tile, &mc->ch[ch]);
    return mc->have[ch] ? &mc->ch[ch] : NULL;
}

static float img_at(const TexImage* im, size_t i, int c, float def) {
    if (!im || !im->data) return def;
    return im->data[i * im->channels + (c < im->channels ? c : 0)];
}

static float srgb_to_lin(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

static float comp_value(Scene* s, TexProject* p, TexSet* t, int tile, MapCache* mc, const TexExportComp* k, size_t i, int x,
                        int y) {
    switch (k->src) {
    case TES_CONSTANT: return k->value;
    case TES_CHANNEL: {
        const TexImage* im = cached_channel(s, p, t, tile, mc, k->id);
        float def = k->id < TCH_COUNT ? texchannel_def(k->id)->def[k->comp < 3 ? k->comp : 0] : 0.0f;
        return img_at(im, i, k->comp, def);
    }
    case TES_MESHMAP: {
        if (!t->maps || tile >= t->maps->tile_count || k->id >= MESHMAP_COUNT) return 0.0f;
        const TexImage* im = &t->maps->tiles[tile].map[k->id];
        if (!im->data) return 0.0f;
        int sx = x * im->width / t->width, sy = y * im->height / t->height;
        return im->data[((size_t)sy * im->width + sx) * im->channels + (k->comp < im->channels ? k->comp : 0)];
    }
    case TES_CONVERT: {
        switch (k->id) {
        case TEC_NORMAL_OPENGL:
        case TEC_NORMAL_DIRECTX: {
            const TexImage* im = cached_channel(s, p, t, tile, mc, TCH_NORMAL);
            float v = img_at(im, i, k->comp, k->comp == 2 ? 1.0f : 0.5f);
            return k->id == TEC_NORMAL_DIRECTX && k->comp == 1 ? 1.0f - v : v;
        }
        case TEC_GLOSSINESS: return 1.0f - img_at(cached_channel(s, p, t, tile, mc, TCH_ROUGHNESS), i, 0, 0.5f);
        case TEC_DIFFUSE:
        case TEC_SPECULAR: {
            float b = img_at(cached_channel(s, p, t, tile, mc, TCH_BASE_COLOR), i, k->comp, 0.5f);
            float m = img_at(cached_channel(s, p, t, tile, mc, TCH_METALLIC), i, 0, 0.0f);
            bool srgb = t->ch[TCH_BASE_COLOR].format == TCF_SRGB8;
            float lin = srgb ? srgb_to_lin(b) : b;
            float r = k->id == TEC_DIFFUSE ? lin * (1.0f - m) : 0.04f + (lin - 0.04f) * m;
            return srgb ? (r <= 0.0031308f ? r * 12.92f : 1.055f * powf(r, 1.0f / 2.4f) - 0.055f) : r;
        }
        case TEC_AO_MIXED: {
            float a = img_at(cached_channel(s, p, t, tile, mc, TCH_AO), i, 0, 1.0f);
            if (t->maps && tile < t->maps->tile_count) {
                const TexImage* im = &t->maps->tiles[tile].map[MESHMAP_AO];
                if (im->data) {
                    int sx = x * im->width / t->width, sy = y * im->height / t->height;
                    a *= im->data[((size_t)sy * im->width + sx) * im->channels];
                }
            }
            return a;
        }
        case TEC_HEIGHT_01: return 0.5f + 0.5f * img_at(cached_channel(s, p, t, tile, mc, TCH_HEIGHT), i, 0, 0.0f);
        default: return 0.0f;
        }
    }
    default: return 0.0f;
    }
}

static void cache_free(MapCache* mc) {
    for (int c = 0; c < TCH_COUNT; c++)
        if (mc->have[c]) teximage_free(&mc->ch[c]);
    if (mc->have_normal) teximage_free(&mc->normal);
    memset(mc, 0, sizeof *mc);
}

static bool map_image(Scene* s, TexProject* p, TexSet* t, int tile, const TexExportMap* m, int padding, MapCache* mc,
                      float** out) {
    size_t n = (size_t)t->width * t->height;
    float* d = malloc(sizeof(float) * n * (size_t)m->components);
    if (!d) return false;
    for (int y = 0; y < t->height; y++)
        for (int x = 0; x < t->width; x++) {
            size_t i = (size_t)y * t->width + x;
            for (int c = 0; c < m->components; c++) d[i * m->components + c] = comp_value(s, p, t, tile, mc, &m->comp[c], i, x, y);
        }
    if (padding != 0) {
        TexPosMap* pm = texcomp_posmap(s, p, t);
        unsigned char* cov = pm ? malloc(n) : NULL;
        if (cov) {
            for (int y = 0; y < t->height; y++)
                for (int x = 0; x < t->width; x++) cov[(size_t)y * t->width + x] = texposmap_point(pm, tile, x, y, NULL, NULL);
            texexport_dilate(d, t->width, t->height, m->components, cov, padding);
            free(cov);
        }
    }
    *out = d;
    return true;
}

bool texexport_map_image(Scene* s, TexProject* p, TexSet* t, int tile, const TexExportMap* m, int padding, int res, float** out,
                         int* w, int* h) {
    (void)res;
    MapCache mc;
    memset(&mc, 0, sizeof mc);
    bool ok = map_image(s, p, t, tile, m, padding, &mc, out);
    cache_free(&mc);
    *w = t->width;
    *h = t->height;
    return ok;
}

// Resampled by area average (down) or bilinear (up), components kept.
static float* resample(const float* src, int sw, int sh, int comps, int dw, int dh) {
    float* d = malloc(sizeof(float) * (size_t)dw * dh * comps);
    if (!d) return NULL;
    for (int y = 0; y < dh; y++)
        for (int x = 0; x < dw; x++) {
            float acc[4] = { 0 }, wsum = 0;
            int x0 = x * sw / dw, x1 = (x + 1) * sw / dw, y0 = y * sh / dh, y1 = (y + 1) * sh / dh;
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            for (int sy = y0; sy < y1 && sy < sh; sy++)
                for (int sx = x0; sx < x1 && sx < sw; sx++) {
                    for (int c = 0; c < comps; c++) acc[c] += src[((size_t)sy * sw + sx) * comps + c];
                    wsum += 1;
                }
            for (int c = 0; c < comps; c++) d[((size_t)y * dw + x) * comps + c] = wsum > 0 ? acc[c] / wsum : 0;
        }
    return d;
}

static bool write_map(const char* path, const float* d, int w, int h, int comps, bool srgb, int format, int depth, char* err,
                      size_t err_cap) {
    size_t n = (size_t)w * h;
    float* rgb_disp = malloc(sizeof(float) * n * 3);
    float* rgb_lin = malloc(sizeof(float) * n * 3);
    float* alpha = comps == 4 ? malloc(sizeof(float) * n) : NULL;
    if (!rgb_disp || !rgb_lin || (comps == 4 && !alpha)) {
        free(rgb_disp);
        free(rgb_lin);
        free(alpha);
        snprintf(err, err_cap, "%s", tr("Memória insuficiente para a imagem."));
        return false;
    }
    // top row first (imageout), stored bottom first
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t src = ((size_t)(h - 1 - y) * w + x) * comps, dst = (size_t)y * w + x;
            for (int c = 0; c < 3; c++) {
                float v = comps == 1 ? d[src] : d[src + c];
                rgb_disp[dst * 3 + c] = v < 0 ? 0 : v > 1 ? 1 : v;
                rgb_lin[dst * 3 + c] = srgb ? srgb_to_lin(v) : v;
            }
            if (alpha) alpha[dst] = d[src + 3];
        }
    OutImage im = { w, h, rgb_lin, rgb_disp, alpha, NULL };
    OutputSettings o;
    output_settings_default(&o);
    o.file_format = format;
    o.color_mode = comps == 1 ? IMC_BW : comps == 4 ? IMC_RGBA : IMC_RGB;
    o.color_depth = depth;
    o.quality = 95;
    o.compression = 15;
    output_settings_validate(&o);
    if (comps == 1 && !imf_has_color_mode(format, IMC_BW)) o.color_mode = IMC_RGB;
    bool ok = image_write(path, &im, &o, err, err_cap);
    free(rgb_disp);
    free(rgb_lin);
    free(alpha);
    return ok;
}

bool texexport_project(Scene* s, TexProject* p, const TexExportPreset* preset, const TexExportOptions* o, int* files, char* err,
                       size_t err_cap) {
    int count = 0;
    int format = o->format >= 0 ? o->format : preset->format;
    int depth = o->depth > 0 ? o->depth : preset->depth;
    OutputSettings tmp;
    output_settings_default(&tmp);
    tmp.file_format = format;
    tmp.color_depth = depth;
    output_settings_validate(&tmp);
    depth = tmp.color_depth;
    const char* ext = imf_extension(format, &tmp);
    for (int si = 0; si < p->set_count; si++) {
        if (o->set_mask && !((o->set_mask >> si) & 1u)) continue;
        TexSet* t = &p->sets[si];
        for (int tile = 0; tile < t->tile_count; tile++) {
            MapCache mc;
            memset(&mc, 0, sizeof mc);
            for (int m = 0; m < preset->count; m++) {
                const TexExportMap* mp = &preset->maps[m];
                // a map of channels the set does not have is left out (Substance skips them too)
                bool any = false;
                for (int c = 0; c < mp->components; c++) {
                    const TexExportComp* k = &mp->comp[c];
                    if (k->src == TES_CHANNEL && k->id < TCH_COUNT && t->ch[k->id].on) any = true;
                    if (k->src == TES_CONVERT) any = true;
                    if (k->src == TES_MESHMAP && t->maps) any = true;
                }
                if (!any) continue;
                float* d = NULL;
                if (!map_image(s, p, t, tile, mp, o->padding, &mc, &d)) {
                    cache_free(&mc);
                    snprintf(err, err_cap, "%s", tr("Memória insuficiente para a imagem."));
                    return false;
                }
                int w = t->width, h = t->height;
                if (o->resolution >= TEX_MIN_RES && o->resolution != t->width) {
                    float* r = resample(d, w, h, mp->components, o->resolution, o->resolution * h / w);
                    if (r) {
                        free(d);
                        d = r;
                        h = o->resolution * h / w;
                        w = o->resolution;
                    }
                }
                char name[512], path[1600];
                texexport_name(mp->pattern, p->object, t->name, t->udim ? t->tiles[tile] : 0, name, sizeof name);
                size_t fl = strlen(o->folder);
                snprintf(path, sizeof path, "%s%s%s%s", o->folder,
                         fl && o->folder[fl - 1] != '\\' && o->folder[fl - 1] != '/' ? "\\" : "", name, ext);
                bool ok = write_map(path, d, w, h, mp->components, mp->srgb, format, depth, err, err_cap);
                free(d);
                if (!ok) {
                    cache_free(&mc);
                    return false;
                }
                count++;
            }
            cache_free(&mc);
        }
    }
    if (files) *files = count;
    return true;
}
