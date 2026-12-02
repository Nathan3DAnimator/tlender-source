// Texturing data: channels, templates, projects, texture sets, layers and effects, the material binding (texpaint.h).
#include "texpaint.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "imagelib.h"
#include "nodes.h"
#include "scene.h"
#include "texcomp.h"
#include "texgen.h"

// --- Channels ---------------------------------------------------------------------------------------------------

static const TexChannelDef CHANNELS[TCH_COUNT] = {
    { "basecolor", N_("Cor base"), TCK_COLOR, { 0.5f, 0.5f, 0.5f }, TCF_SRGB8, "Base Color", false },
    { "metallic", N_("Metálico"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, "Metallic", true },
    { "roughness", N_("Rugosidade"), TCK_GRAY, { 0.5f, 0.5f, 0.5f }, TCF_L8, "Roughness", true },
    { "normal", N_("Normal"), TCK_NORMAL, { 0.5f, 0.5f, 1.0f }, TCF_RGB16F, NULL, true },
    { "height", N_("Altura"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L16F, NULL, true },
    { "emissive", N_("Emissão"), TCK_COLOR, { 0.0f, 0.0f, 0.0f }, TCF_SRGB8, "Emission Color", false },
    { "opacity", N_("Opacidade"), TCK_GRAY, { 1.0f, 1.0f, 1.0f }, TCF_L8, "Alpha", true },
    { "ao", N_("Oclusão de ambiente"), TCK_GRAY, { 1.0f, 1.0f, 1.0f }, TCF_L8, NULL, true },
    { "specular", N_("Nível especular"), TCK_GRAY, { 0.5f, 0.5f, 0.5f }, TCF_L8, "Specular IOR Level", true },
    { "coat", N_("Revestimento"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, "Coat Weight", true },
    { "coatroughness", N_("Rugosidade do revestimento"), TCK_GRAY, { 0.03f, 0.03f, 0.03f }, TCF_L8, "Coat Roughness", true },
    { "sheen", N_("Aveludado"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, "Sheen Weight", true },
    { "sheencolor", N_("Cor do aveludado"), TCK_COLOR, { 1.0f, 1.0f, 1.0f }, TCF_SRGB8, "Sheen Tint", false },
    { "scattering", N_("Subsuperfície"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, "Subsurface Weight", true },
    { "anisotropylevel", N_("Anisotropia"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, "Anisotropic", true },
    { "anisotropyangle", N_("Ângulo da anisotropia"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, "Anisotropic Rotation", true },
    { "transmission", N_("Transmissão"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, "Transmission Weight", true },
    { "user0", N_("Usuário 0"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, NULL, true },
    { "user1", N_("Usuário 1"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, NULL, true },
    { "user2", N_("Usuário 2"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, NULL, true },
    { "user3", N_("Usuário 3"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, NULL, true },
    { "user4", N_("Usuário 4"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, NULL, true },
    { "user5", N_("Usuário 5"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, NULL, true },
    { "user6", N_("Usuário 6"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, NULL, true },
    { "user7", N_("Usuário 7"), TCK_GRAY, { 0.0f, 0.0f, 0.0f }, TCF_L8, NULL, true },
};

const TexChannelDef* texchannel_def(int ch) { return ch >= 0 && ch < TCH_COUNT ? &CHANNELS[ch] : &CHANNELS[0]; }

int texchannel_find(const char* id) {
    for (int i = 0; id && i < TCH_COUNT; i++)
        if (strcmp(CHANNELS[i].id, id) == 0) return i;
    return -1;
}

static const char* FORMAT_NAMES[TCF_COUNT] = { "sRGB8", "L8", "RGB8", "L16", "RGB16", "L16F", "RGB16F", "L32F", "RGB32F" };
const char* texformat_name(int fmt) { return fmt >= 0 && fmt < TCF_COUNT ? FORMAT_NAMES[fmt] : "?"; }
bool texformat_color(int fmt) {
    return fmt == TCF_SRGB8 || fmt == TCF_RGB8 || fmt == TCF_RGB16 || fmt == TCF_RGB16F || fmt == TCF_RGB32F;
}
bool texformat_8bit(int fmt) { return fmt == TCF_SRGB8 || fmt == TCF_L8 || fmt == TCF_RGB8; }
int texformat_plane(int fmt) {
    bool c = texformat_color(fmt);
    if (texformat_8bit(fmt)) return c ? TPF_RGBA8 : TPF_RG8;
    return c ? TPF_RGBA16F : TPF_RG16F;
}

// --- Blending modes -----------------------------------------------------------------------------------------------

static const char* BLEND_IDS[TBM_COUNT] = {
    "normal", "passthrough", "disable", "replace", "multiply", "divide", "inverse_divide", "darken", "lighten",
    "linear_dodge", "subtract", "inverse_subtract", "difference", "exclusion", "signed_addition", "overlay", "screen",
    "linear_burn", "color_burn", "color_dodge", "soft_light", "hard_light", "vivid_light", "linear_light", "pin_light",
    "tint", "saturation", "color", "value", "normal_map_combine", "normal_map_detail", "normal_map_inverse_detail",
};
static const char* BLEND_NAMES[TBM_COUNT] = {
    N_("Normal"), N_("Atravessar"), N_("Desativar"), N_("Substituir"), N_("Multiplicar"), N_("Dividir"),
    N_("Dividir inverso"), N_("Escurecer"), N_("Clarear"), N_("Subexposição linear (somar)"), N_("Subtrair"),
    N_("Subtrair inverso"), N_("Diferença"), N_("Exclusão"), N_("Adição com sinal"), N_("Sobrepor"), N_("Tela"),
    N_("Superexposição linear"), N_("Superexposição de cor"), N_("Subexposição de cor"), N_("Luz suave"),
    N_("Luz forte"), N_("Luz intensa"), N_("Luz linear"), N_("Luz pontual"), N_("Matiz (tingir)"), N_("Saturação"),
    N_("Cor"), N_("Valor"), N_("Combinar mapas normais"), N_("Detalhe de mapa normal"),
    N_("Detalhe de mapa normal inverso"),
};
const char* texblend_name(int mode) { return mode >= 0 && mode < TBM_COUNT ? BLEND_NAMES[mode] : BLEND_NAMES[0]; }
const char* texblend_id(int mode) { return mode >= 0 && mode < TBM_COUNT ? BLEND_IDS[mode] : BLEND_IDS[0]; }
int texblend_find(const char* id) {
    for (int i = 0; id && i < TBM_COUNT; i++)
        if (strcmp(BLEND_IDS[i], id) == 0) return i;
    return -1;
}

static const char* EFFECT_NAMES[TFX_COUNT] = { N_("Pintura"), N_("Preenchimento"), N_("Gerador"), N_("Filtro"),
                                               N_("Níveis"), N_("Seleção de cor"), N_("Ponto de âncora") };
const char* texeffect_name(int type) { return type >= 0 && type < TFX_COUNT ? EFFECT_NAMES[type] : EFFECT_NAMES[0]; }

// --- Templates ----------------------------------------------------------------------------------------------------

#define CB(c) (1u << (c))
#define PBR_MR (CB(TCH_BASE_COLOR) | CB(TCH_METALLIC) | CB(TCH_ROUGHNESS) | CB(TCH_NORMAL) | CB(TCH_HEIGHT))
#define FF 0xff
#define NOFMT { FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF, FF }

static const TexTemplate TEMPLATES[] = {
    { "pbr_metal_rough", N_("PBR - Metálico/Rugosidade"), PBR_MR, NOFMT },
    { "pbr_metal_rough_alpha_blend", N_("PBR - Metálico/Rugosidade com alfa (mistura)"), PBR_MR | CB(TCH_OPACITY), NOFMT },
    { "pbr_metal_rough_alpha_test", N_("PBR - Metálico/Rugosidade com alfa (corte)"), PBR_MR | CB(TCH_OPACITY), NOFMT },
    { "pbr_metal_rough_emissive", N_("PBR - Metálico/Rugosidade com emissão"), PBR_MR | CB(TCH_EMISSIVE), NOFMT },
    { "blender", N_("Blender (Principled BSDF)"), PBR_MR | CB(TCH_EMISSIVE) | CB(TCH_OPACITY), NOFMT },
    { "unreal", N_("Unreal Engine"), PBR_MR | CB(TCH_EMISSIVE) | CB(TCH_OPACITY) | CB(TCH_AO), NOFMT },
    { "unity_hdrp", N_("Unity HD Render Pipeline (Metallic Standard)"),
      PBR_MR | CB(TCH_EMISSIVE) | CB(TCH_OPACITY) | CB(TCH_AO), NOFMT },
    { "pbr_coated", N_("PBR - Metálico/Rugosidade com revestimento"), PBR_MR | CB(TCH_COAT) | CB(TCH_COAT_ROUGHNESS), NOFMT },
    { "pbr_sheen", N_("PBR - Metálico/Rugosidade com aveludado"), PBR_MR | CB(TCH_SHEEN) | CB(TCH_SHEEN_COLOR), NOFMT },
    { "pbr_sss", N_("PBR - Metálico/Rugosidade com subsuperfície"), PBR_MR | CB(TCH_SCATTERING), NOFMT },
    { "pbr_anisotropy", N_("PBR - Metálico/Rugosidade com anisotropia"),
      PBR_MR | CB(TCH_ANISO_LEVEL) | CB(TCH_ANISO_ANGLE), NOFMT },
    { "full", N_("Completo (todos os canais do Principled)"),
      PBR_MR | CB(TCH_EMISSIVE) | CB(TCH_OPACITY) | CB(TCH_AO) | CB(TCH_SPECULAR) | CB(TCH_COAT) |
          CB(TCH_COAT_ROUGHNESS) | CB(TCH_SHEEN) | CB(TCH_SHEEN_COLOR) | CB(TCH_SCATTERING) | CB(TCH_TRANSMISSION),
      NOFMT },
};
int textemplate_count(void) { return (int)(sizeof TEMPLATES / sizeof TEMPLATES[0]); }
const TexTemplate* textemplate_get(int i) {
    return i >= 0 && i < textemplate_count() ? &TEMPLATES[i] : &TEMPLATES[0];
}
const TexTemplate* textemplate_find(const char* id) {
    for (int i = 0; id && i < textemplate_count(); i++)
        if (strcmp(TEMPLATES[i].id, id) == 0) return &TEMPLATES[i];
    return &TEMPLATES[0];
}

// --- Blend reference ----------------------------------------------------------------------------------------------

#define TK_BASE_T const uint32_t*
#define TK_WORD(base, i) ((base)[i])
#define TK_SAMPLE(plane, x, y, tile) tk4(0.0f, 0.0f, 0.0f, 0.0f)
#define TK_OP(i) 0u
#include "kernel/texpaint_kernel.h"

void texblend_eval(int mode, const float below[3], const float top[3], int kind, float out[3]) {
    vec3 r = tk_blend(mode, v3(below[0], below[1], below[2]), v3(top[0], top[1], top[2]), kind);
    out[0] = r.x;
    out[1] = r.y;
    out[2] = r.z;
}

// --- Data ---------------------------------------------------------------------------------------------------------

TexPaintData* texpaint_data(Scene* s) {
    if (!s->tex) s->tex = calloc(1, sizeof *s->tex);
    if (s->tex && !s->tex->next_uid) s->tex->next_uid = 1;
    return s->tex;
}

uint32_t texpaint_new_uid(TexPaintData* d) {
    if (!d->next_uid) d->next_uid = 1;
    return d->next_uid++;
}

void texpaint_data_free(TexPaintData* d) {
    if (!d) return;
    for (int i = 0; i < d->count; i++) texproject_free(&d->projects[i]);
    free(d->projects);
    texcomp_runtime_free(d->rt);
    free(d);
}

TexPaintData* texpaint_data_copy(const TexPaintData* d) {
    if (!d) return NULL;
    TexPaintData* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->next_uid = d->next_uid;
    c->projects = calloc(d->count ? (size_t)d->count : 1, sizeof *c->projects);
    if (!c->projects) {
        free(c);
        return NULL;
    }
    c->cap = d->count;
    for (int i = 0; i < d->count; i++) {
        if (!texproject_copy(&c->projects[i], &d->projects[i])) {
            c->count = i;
            texpaint_data_free(c);
            return NULL;
        }
        c->count = i + 1;
    }
    return c;
}

void texpaint_data_restore(Scene* s, TexPaintData* copy) {
    struct TexRuntime* rt = s->tex ? s->tex->rt : NULL;
    if (s->tex) {
        s->tex->rt = NULL;
        texpaint_data_free(s->tex);
    }
    s->tex = copy;
    if (s->tex) s->tex->rt = rt;
    else texcomp_runtime_free(rt);
}

void texsource_uniform(TexSource* s, float r, float g, float b) {
    memset(s, 0, sizeof *s);
    s->kind = TSRC_UNIFORM;
    s->value[0] = r;
    s->value[1] = g;
    s->value[2] = b;
}

void texfill_default(TexFill* f) {
    memset(f, 0, sizeof *f);
    f->projection = TPROJ_UV;
    f->scale[0] = f->scale[1] = 1.0f;
    f->tri_hardness = 0.5f;
    for (int c = 0; c < TCH_COUNT; c++) {
        const TexChannelDef* d = texchannel_def(c);
        f->src[c].kind = TSRC_NONE;
        memcpy(f->src[c].value, d->def, sizeof d->def);
    }
    // Substance's new fill layer: a mid gray base color, roughness 0.3, not metallic, flat height
    texsource_uniform(&f->src[TCH_BASE_COLOR], 0.5f, 0.5f, 0.5f);
    texsource_uniform(&f->src[TCH_ROUGHNESS], 0.3f, 0.3f, 0.3f);
    texsource_uniform(&f->src[TCH_METALLIC], 0.0f, 0.0f, 0.0f);
}

void texeffect_init(TexEffect* e, int type, uint32_t uid) {
    memset(e, 0, sizeof *e);
    e->uid = uid;
    e->type = (uint8_t)type;
    e->on = true;
    e->blend = TBM_NORMAL;
    e->opacity = 1.0f;
    texfill_default(&e->fill);
    e->levels[0] = 0.0f;
    e->levels[1] = 1.0f;
    e->levels[2] = 1.0f;
    e->levels[3] = 0.0f;
    e->levels[4] = 1.0f;
    e->pick_tolerance = 0.1f;
    snprintf(e->name, sizeof e->name, "%s", tr(texeffect_name(type)));
}

void texeffect_free(TexEffect* e) {
    for (int c = 0; c < TCH_COUNT; c++) {
        texplane_free(e->paint[c]);
        e->paint[c] = NULL;
    }
}

bool texeffect_copy(TexEffect* dst, const TexEffect* src) {
    *dst = *src;
    for (int c = 0; c < TCH_COUNT; c++) {
        dst->paint[c] = NULL;
        if (src->paint[c] && !(dst->paint[c] = texplane_copy(src->paint[c]))) {
            texeffect_free(dst);
            return false;
        }
    }
    return true;
}

void texlayer_init(TexLayer* l, int type, uint32_t uid, const char* name) {
    memset(l, 0, sizeof *l);
    l->uid = uid;
    l->type = (uint8_t)type;
    l->visible = true;
    l->expanded = true;
    l->mask_on = true;
    l->ch_on = 0xffffffffu;
    for (int c = 0; c < TCH_COUNT; c++) {
        l->blend[c] = c == TCH_NORMAL ? TBM_NORMAL_COMBINE : TBM_NORMAL;
        l->opacity[c] = 1.0f;
    }
    if (type == TLT_FOLDER) for (int c = 0; c < TCH_COUNT; c++) l->blend[c] = TBM_PASSTHROUGH;
    snprintf(l->name, sizeof l->name, "%s", name ? name : "");
    l->revision = 1;
}

void texlayer_touch(TexLayer* l) { l->revision++; }

void texlayer_free(TexLayer* l) {
    for (int i = 0; i < l->content_count; i++) texeffect_free(&l->content[i]);
    for (int i = 0; i < l->mask_count; i++) texeffect_free(&l->mask[i]);
    free(l->content);
    free(l->mask);
    l->content = l->mask = NULL;
    l->content_count = l->mask_count = 0;
}

static bool copy_effects(TexEffect** dst, int* dst_count, const TexEffect* src, int count) {
    *dst = NULL;
    *dst_count = 0;
    if (!count) return true;
    TexEffect* e = calloc((size_t)count, sizeof *e);
    if (!e) return false;
    for (int i = 0; i < count; i++)
        if (!texeffect_copy(&e[i], &src[i])) {
            for (int k = 0; k < i; k++) texeffect_free(&e[k]);
            free(e);
            return false;
        }
    *dst = e;
    *dst_count = count;
    return true;
}

bool texlayer_copy(TexLayer* dst, const TexLayer* src) {
    *dst = *src;
    dst->content = dst->mask = NULL;
    dst->content_count = dst->mask_count = 0;
    if (!copy_effects(&dst->content, &dst->content_count, src->content, src->content_count)) return false;
    if (!copy_effects(&dst->mask, &dst->mask_count, src->mask, src->mask_count)) {
        texlayer_free(dst);
        return false;
    }
    return true;
}

TexMaps* texmaps_ref(TexMaps* m) {
    if (m) m->refs++;
    return m;
}

void texmaps_unref(TexMaps* m) {
    if (!m || --m->refs > 0) return;
    for (int i = 0; i < m->tile_count; i++) meshmaps_free(&m->tiles[i]);
    free(m->tiles);
    free(m);
}

void texset_free(TexSet* t) {
    for (int i = 0; i < t->layer_count; i++) texlayer_free(&t->layers[i]);
    free(t->layers);
    free(t->tiles);
    texmaps_unref(t->maps);
    memset(t, 0, sizeof *t);
}

bool texset_copy(TexSet* dst, const TexSet* src) {
    *dst = *src;
    dst->layers = NULL;
    dst->tiles = NULL;
    dst->layer_count = dst->layer_cap = 0;
    dst->maps = texmaps_ref(src->maps);
    dst->tiles = malloc(sizeof(int) * (size_t)(src->tile_count ? src->tile_count : 1));
    if (!dst->tiles) goto fail;
    memcpy(dst->tiles, src->tiles, sizeof(int) * (size_t)src->tile_count);
    if (src->layer_count) {
        dst->layers = calloc((size_t)src->layer_count, sizeof *dst->layers);
        if (!dst->layers) goto fail;
        dst->layer_cap = src->layer_count;
        for (int i = 0; i < src->layer_count; i++) {
            if (!texlayer_copy(&dst->layers[i], &src->layers[i])) goto fail;
            dst->layer_count = i + 1;
        }
    }
    return true;
fail:
    texset_free(dst);
    return false;
}

void texproject_free(TexProject* p) {
    for (int i = 0; i < p->set_count; i++) texset_free(&p->sets[i]);
    free(p->sets);
    memset(p, 0, sizeof *p);
}

bool texproject_copy(TexProject* dst, const TexProject* src) {
    *dst = *src;
    dst->sets = calloc(src->set_count ? (size_t)src->set_count : 1, sizeof *dst->sets);
    dst->set_count = 0;
    if (!dst->sets) return false;
    for (int i = 0; i < src->set_count; i++) {
        if (!texset_copy(&dst->sets[i], &src->sets[i])) {
            texproject_free(dst);
            return false;
        }
        dst->set_count = i + 1;
    }
    return true;
}

// --- Projects -----------------------------------------------------------------------------------------------------

TexProject* texproject_find(Scene* s, const char* object) {
    if (!s->tex || !object) return NULL;
    for (int i = 0; i < s->tex->count; i++)
        if (strcmp(s->tex->projects[i].object, object) == 0) return &s->tex->projects[i];
    return NULL;
}

TexProject* texproject_of(Scene* s, const Object* o) { return o ? texproject_find(s, o->name) : NULL; }

TexProject* texproject_by_uid(Scene* s, uint32_t uid) {
    if (!s->tex) return NULL;
    for (int i = 0; i < s->tex->count; i++)
        if (s->tex->projects[i].uid == uid) return &s->tex->projects[i];
    return NULL;
}

TexSet* texproject_set_by_uid(TexProject* p, uint32_t uid) {
    for (int i = 0; p && i < p->set_count; i++)
        if (p->sets[i].uid == uid) return &p->sets[i];
    return NULL;
}

void texset_touch(TexSet* t) { t->revision++; }

int texset_tile_index(const TexSet* t, int number) {
    for (int i = 0; i < t->tile_count; i++)
        if (t->tiles[i] == number) return i;
    return -1;
}

static int cmp_int(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }

int texset_detect_tiles(const Scene* s, const Object* o, int slot, int* tiles, int cap) {
    int n = 0;
    const Mesh* m = o && o->mesh >= 0 && o->mesh < s->mesh_cap ? &s->meshes[o->mesh] : NULL;
    if (m && m->uv && !m->no_uv) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            int fs = m->face_mat ? m->face_mat[f] : 0;
            if (fs >= o->slot_count && o->slot_count > 0) fs = o->slot_count - 1;
            if (slot >= 0 && fs != slot) continue;
            float u = 0, v = 0;
            uint32_t st = m->face_start[f], sz = m->face_size[f];
            for (uint32_t k = 0; k < sz; k++) {
                u += m->uv[st + k][0];
                v += m->uv[st + k][1];
            }
            u /= (float)(sz ? sz : 1);
            v /= (float)(sz ? sz : 1);
            int tu = (int)floorf(u), tv = (int)floorf(v);
            if (tu < 0 || tu > 9 || tv < 0 || tv > 99) continue;
            int num = IMAGE_UDIM_FIRST + tu + 10 * tv;
            bool have = false;
            for (int i = 0; i < n && !have; i++) have = tiles[i] == num;
            if (!have && n < cap) tiles[n++] = num;
        }
    }
    if (!n && cap > 0) tiles[n++] = IMAGE_UDIM_FIRST;
    qsort(tiles, (size_t)n, sizeof *tiles, cmp_int);
    return n;
}

static int clamp_res(int r) {
    int v = TEX_MIN_RES;
    while (v < r && v < TEX_MAX_RES) v *= 2;
    return v;
}

static bool set_grow_layers(TexSet* t, int need) {
    if (need <= t->layer_cap) return true;
    int cap = t->layer_cap ? t->layer_cap * 2 : 8;
    while (cap < need) cap *= 2;
    TexLayer* l = realloc(t->layers, sizeof *l * (size_t)cap);
    if (!l) return false;
    t->layers = l;
    t->layer_cap = cap;
    return true;
}

static bool set_init(TexPaintData* d, TexSet* t, const char* name, int slot, int res, const TexTemplate* tpl,
                     const int* tiles, int tile_count, bool udim) {
    memset(t, 0, sizeof *t);
    t->uid = texpaint_new_uid(d);
    snprintf(t->name, sizeof t->name, "%s", name);
    t->slot = slot;
    t->width = t->height = clamp_res(res);
    t->tile_count = tile_count > 0 ? tile_count : 1;
    t->tiles = malloc(sizeof(int) * (size_t)t->tile_count);
    if (!t->tiles) return false;
    if (tile_count > 0) memcpy(t->tiles, tiles, sizeof(int) * (size_t)tile_count);
    else t->tiles[0] = IMAGE_UDIM_FIRST;
    t->udim = udim;
    for (int c = 0; c < TCH_COUNT; c++) {
        t->ch[c].on = (tpl->channels >> c) & 1u;
        t->ch[c].format = (uint8_t)(tpl->formats[c] != 0xff ? tpl->formats[c] : texchannel_def(c)->format);
    }
    t->active = -1;
    t->active_effect = -1;
    t->height_strength = 1.0f;
    t->revision = 1;
    return true;
}

TexProject* texproject_create(Scene* s, int object, const char* template_id, int resolution, bool udim) {
    if (object < 0 || object >= s->object_count) return NULL;
    Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return NULL;
    TexPaintData* d = texpaint_data(s);
    if (!d) return NULL;
    TexProject* old = texproject_find(s, o->name);
    if (old) texproject_remove(s, old);
    if (d->count == d->cap) {
        int cap = d->cap ? d->cap * 2 : 4;
        TexProject* p = realloc(d->projects, sizeof *p * (size_t)cap);
        if (!p) return NULL;
        d->projects = p;
        d->cap = cap;
    }
    o = &s->objects[object];
    if (o->slot_count == 0) { // Substance's DefaultMaterial: a material for the object without one
        int mi = scene_add_material(s, "DefaultMaterial");
        if (mi < 0) return NULL;
        o = &s->objects[object];
        object_set_material(o, mi);
    }
    TexProject* p = &d->projects[d->count];
    memset(p, 0, sizeof *p);
    p->uid = texpaint_new_uid(d);
    snprintf(p->object, sizeof p->object, "%s", o->name);
    const TexTemplate* tpl = textemplate_find(template_id);
    snprintf(p->template_id, sizeof p->template_id, "%s", tpl->id);
    p->sets = calloc((size_t)o->slot_count, sizeof *p->sets);
    if (!p->sets) return NULL;
    for (int k = 0; k < o->slot_count; k++) {
        int mi = object_material(o, k);
        char name[TEX_NAME_LEN];
        if (mi >= 0) snprintf(name, sizeof name, "%s", s->materials[mi].name);
        else snprintf(name, sizeof name, "TextureSet_%d", k + 1);
        int tiles[1000];
        int tc = udim ? texset_detect_tiles(s, o, k, tiles, 1000) : 0;
        TexSet* t = &p->sets[p->set_count];
        if (!set_init(d, t, name, k, resolution, tpl, tiles, tc, udim)) {
            texproject_free(p);
            return NULL;
        }
        p->set_count++;
        texset_add_fill(d, t, NULL, tr("Camada de preenchimento 1"));
    }
    d->count++;
    texpaint_bind_all(s, p);
    return p;
}

void texproject_remove(Scene* s, TexProject* p) {
    TexPaintData* d = s->tex;
    if (!d || !p) return;
    int i = (int)(p - d->projects);
    if (i < 0 || i >= d->count) return;
    texproject_free(p);
    memmove(&d->projects[i], &d->projects[i + 1], sizeof *p * (size_t)(d->count - i - 1));
    d->count--;
}

void texpaint_object_renamed(Scene* s, const char* old_name, const char* new_name) {
    TexProject* p = texproject_find(s, old_name);
    if (p) snprintf(p->object, sizeof p->object, "%s", new_name);
}

// --- Texture sets -------------------------------------------------------------------------------------------------

static TexPlane* resample_plane(const TexPlane* p, int w, int h) {
    TexPlane* n = texplane_create(p->fmt, w, h, p->tiles, p->def);
    if (!n) return NULL;
    float* src = malloc(sizeof(float) * 4 * (size_t)p->width * p->height);
    float* dst = malloc(sizeof(float) * 4 * (size_t)w * h);
    bool ok = src && dst;
    for (int t = 0; ok && t < p->tiles; t++) {
        if (!texplane_block_count(p)) break;
        texplane_read_dense(p, t, src);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                // area average down, bilinear up
                float fx0 = (float)x * p->width / w, fx1 = (float)(x + 1) * p->width / w;
                float fy0 = (float)y * p->height / h, fy1 = (float)(y + 1) * p->height / h;
                float acc[4] = { 0 }, wsum = 0;
                if (fx1 - fx0 >= 1.0f) {
                    for (int sy = (int)fy0; sy < (int)ceilf(fy1) && sy < p->height; sy++)
                        for (int sx = (int)fx0; sx < (int)ceilf(fx1) && sx < p->width; sx++) {
                            const float* v = src + ((size_t)sy * p->width + sx) * 4;
                            for (int k = 0; k < 4; k++) acc[k] += v[k];
                            wsum += 1.0f;
                        }
                } else {
                    float cx = (x + 0.5f) * p->width / w - 0.5f, cy = (y + 0.5f) * p->height / h - 0.5f;
                    int x0 = (int)floorf(cx), y0 = (int)floorf(cy);
                    float tx = cx - x0, ty = cy - y0;
                    for (int j = 0; j < 2; j++)
                        for (int i = 0; i < 2; i++) {
                            int sx = x0 + i < 0 ? 0 : (x0 + i >= p->width ? p->width - 1 : x0 + i);
                            int sy = y0 + j < 0 ? 0 : (y0 + j >= p->height ? p->height - 1 : y0 + j);
                            float wt = (i ? tx : 1 - tx) * (j ? ty : 1 - ty);
                            const float* v = src + ((size_t)sy * p->width + sx) * 4;
                            for (int k = 0; k < 4; k++) acc[k] += v[k] * wt;
                            wsum += wt;
                        }
                }
                float* o = dst + ((size_t)y * w + x) * 4;
                for (int k = 0; k < 4; k++) o[k] = wsum > 0 ? acc[k] / wsum : p->def[k];
            }
        ok = texplane_write_dense(n, t, dst);
    }
    free(src);
    free(dst);
    if (!ok) {
        texplane_free(n);
        return NULL;
    }
    return n;
}

static bool resample_effects(TexEffect* e, int count, int w, int h) {
    for (int i = 0; i < count; i++)
        for (int c = 0; c < TCH_COUNT; c++) {
            if (!e[i].paint[c]) continue;
            TexPlane* n = resample_plane(e[i].paint[c], w, h);
            if (!n) return false;
            texplane_free(e[i].paint[c]);
            e[i].paint[c] = n;
        }
    return true;
}

bool texset_set_resolution(TexSet* t, int width, int height) {
    width = clamp_res(width);
    height = clamp_res(height);
    if (width == t->width && height == t->height) return true;
    for (int i = 0; i < t->layer_count; i++) {
        TexLayer* l = &t->layers[i];
        if (!resample_effects(l->content, l->content_count, width, height) ||
            !resample_effects(l->mask, l->mask_count, width, height))
            return false;
        texlayer_touch(l);
    }
    t->width = width;
    t->height = height;
    texset_touch(t);
    return true;
}

void texset_channel_add(TexSet* t, int ch, int format) {
    if (ch < 0 || ch >= TCH_COUNT) return;
    t->ch[ch].on = true;
    if (format >= 0 && format < TCF_COUNT) t->ch[ch].format = (uint8_t)format;
    texset_touch(t);
}

void texset_channel_remove(TexSet* t, int ch) {
    if (ch < 0 || ch >= TCH_COUNT) return;
    t->ch[ch].on = false;
    texset_touch(t);
}

void texset_channel_format(TexSet* t, int ch, int format) {
    if (ch < 0 || ch >= TCH_COUNT || format < 0 || format >= TCF_COUNT || t->ch[ch].format == format) return;
    int pf = texformat_plane(format);
    for (int i = 0; i < t->layer_count; i++) {
        TexLayer* l = &t->layers[i];
        for (int e = 0; e < l->content_count; e++) {
            TexPlane* p = l->content[e].paint[ch];
            if (!p || p->fmt == pf) continue;
            TexPlane* n = texplane_create(pf, p->width, p->height, p->tiles, p->def);
            float* buf = n ? malloc(sizeof(float) * 4 * (size_t)p->width * p->height) : NULL;
            if (!buf) {
                texplane_free(n);
                continue;
            }
            for (int tl = 0; tl < p->tiles; tl++) {
                texplane_read_dense(p, tl, buf);
                if (texfmt_channels(pf) == 2) // color -> gray: the luminance; coverage stays in .w
                    for (size_t k = 0; k < (size_t)p->width * p->height; k++)
                        buf[4 * k] = 0.2126f * buf[4 * k] + 0.7152f * buf[4 * k + 1] + 0.0722f * buf[4 * k + 2];
                texplane_write_dense(n, tl, buf);
            }
            free(buf);
            texplane_free(p);
            l->content[e].paint[ch] = n;
        }
        texlayer_touch(l);
    }
    t->ch[ch].format = (uint8_t)format;
    texset_touch(t);
}

// --- Layers -------------------------------------------------------------------------------------------------------

int texset_layer_end(const TexSet* t, int index) {
    if (index < 0 || index >= t->layer_count) return index;
    int d = t->layers[index].depth, i = index + 1;
    while (i < t->layer_count && t->layers[i].depth > d) i++;
    return i;
}

int texset_layer_parent(const TexSet* t, int index) {
    if (index <= 0 || index >= t->layer_count) return -1;
    int d = t->layers[index].depth;
    for (int i = index - 1; i >= 0; i--)
        if (t->layers[i].depth < d) return i;
    return -1;
}

int texset_find_layer(const TexSet* t, uint32_t uid) {
    for (int i = 0; i < t->layer_count; i++)
        if (t->layers[i].uid == uid) return i;
    return -1;
}

TexLayer* texset_layer_uid(TexProject* p, uint32_t uid, TexSet** set) {
    for (int s = 0; p && s < p->set_count; s++) {
        int i = texset_find_layer(&p->sets[s], uid);
        if (i >= 0) {
            if (set) *set = &p->sets[s];
            return &p->sets[s].layers[i];
        }
    }
    return NULL;
}

// Where a new layer goes: above the active one, in its folder (into a selected folder: its first child).
static int insert_point(const TexSet* t, int* depth) {
    *depth = 0;
    if (t->active < 0 || t->active >= t->layer_count) return 0;
    const TexLayer* a = &t->layers[t->active];
    if (a->type == TLT_FOLDER && a->expanded) {
        *depth = a->depth + 1;
        return t->active + 1;
    }
    *depth = a->depth;
    return t->active;
}

static int insert_layer(TexSet* t, int at, const TexLayer* l) {
    if (!set_grow_layers(t, t->layer_count + 1)) return -1;
    memmove(&t->layers[at + 1], &t->layers[at], sizeof *l * (size_t)(t->layer_count - at));
    t->layers[at] = *l;
    t->layer_count++;
    t->active = at;
    t->active_mask = false;
    t->active_effect = -1;
    texset_touch(t);
    return at;
}

static const char* default_layer_name(int type) {
    return type == TLT_FILL ? N_("Camada de preenchimento") : type == TLT_FOLDER ? N_("Pasta") :
           type == TLT_INSTANCE ? N_("Instância") : N_("Camada");
}

static void unique_layer_name(const TexSet* t, const char* base, char* out, size_t cap) {
    for (int n = 1; n < 10000; n++) {
        snprintf(out, cap, "%s %d", base, n);
        bool used = false;
        for (int i = 0; i < t->layer_count && !used; i++) used = strcmp(t->layers[i].name, out) == 0;
        if (!used) return;
    }
}

int texset_add_layer(TexPaintData* d, TexSet* t, int type, const char* name) {
    TexLayer l;
    char nm[TEX_NAME_LEN];
    if (name && name[0]) snprintf(nm, sizeof nm, "%s", name);
    else unique_layer_name(t, tr(default_layer_name(type)), nm, sizeof nm);
    texlayer_init(&l, type, texpaint_new_uid(d), nm);
    if (type == TLT_PAINT || type == TLT_FILL) {
        l.content = calloc(1, sizeof *l.content);
        if (!l.content) return -1;
        texeffect_init(&l.content[0], type == TLT_PAINT ? TFX_PAINT : TFX_FILL, texpaint_new_uid(d));
        l.content_count = 1;
    }
    int depth;
    int at = insert_point(t, &depth);
    l.depth = (uint8_t)depth;
    int r = insert_layer(t, at, &l);
    if (r < 0) texlayer_free(&l);
    return r;
}

int texset_add_fill(TexPaintData* d, TexSet* t, const TexFill* fill, const char* name) {
    int i = texset_add_layer(d, t, TLT_FILL, name);
    if (i < 0) return -1;
    if (fill) {
        t->layers[i].content[0].fill = *fill;
        if (fill->material[0]) snprintf(t->layers[i].source, sizeof t->layers[i].source, "%s", fill->material);
    }
    return i;
}

void texset_delete_layer(TexSet* t, int index) {
    if (index < 0 || index >= t->layer_count) return;
    int end = texset_layer_end(t, index);
    for (int i = index; i < end; i++) texlayer_free(&t->layers[i]);
    memmove(&t->layers[index], &t->layers[end], sizeof *t->layers * (size_t)(t->layer_count - end));
    t->layer_count -= end - index;
    if (t->active >= t->layer_count) t->active = t->layer_count - 1;
    else if (t->active >= end) t->active -= end - index;
    else if (t->active >= index) t->active = index < t->layer_count ? index : t->layer_count - 1;
    t->active_mask = false;
    t->active_effect = -1;
    texset_touch(t);
}

static void renew_uids(TexPaintData* d, TexLayer* l) {
    l->uid = texpaint_new_uid(d);
    for (int i = 0; i < l->content_count; i++) l->content[i].uid = texpaint_new_uid(d);
    for (int i = 0; i < l->mask_count; i++) l->mask[i].uid = texpaint_new_uid(d);
    l->revision = 1;
}

int texset_duplicate_layer(TexPaintData* d, TexSet* t, int index) {
    if (index < 0 || index >= t->layer_count) return -1;
    int end = texset_layer_end(t, index), n = end - index;
    if (!set_grow_layers(t, t->layer_count + n)) return -1;
    TexLayer* copies = calloc((size_t)n, sizeof *copies);
    if (!copies) return -1;
    for (int i = 0; i < n; i++) {
        if (!texlayer_copy(&copies[i], &t->layers[index + i])) {
            for (int k = 0; k < i; k++) texlayer_free(&copies[k]);
            free(copies);
            return -1;
        }
        renew_uids(d, &copies[i]);
    }
    char nm[TEX_NAME_LEN];
    snprintf(nm, sizeof nm, "%s %s", copies[0].name, tr("cópia"));
    snprintf(copies[0].name, sizeof copies[0].name, "%s", nm);
    memmove(&t->layers[index + n], &t->layers[index], sizeof *t->layers * (size_t)(t->layer_count - index));
    memcpy(&t->layers[index], copies, sizeof *copies * (size_t)n);
    free(copies);
    t->layer_count += n;
    t->active = index;
    texset_touch(t);
    return index;
}

bool texset_move_layer(TexSet* t, int index, int target, int depth) {
    if (index < 0 || index >= t->layer_count || target < 0 || target > t->layer_count) return false;
    int end = texset_layer_end(t, index), n = end - index;
    if (target > index && target < end) return false; // into itself
    if (depth < 0) depth = 0;
    if (depth > 200) depth = 200;
    TexLayer* tmp = malloc(sizeof *tmp * (size_t)n);
    if (!tmp) return false;
    memcpy(tmp, &t->layers[index], sizeof *tmp * (size_t)n);
    int shift = depth - tmp[0].depth;
    for (int i = 0; i < n; i++) tmp[i].depth = (uint8_t)(tmp[i].depth + shift);
    memmove(&t->layers[index], &t->layers[end], sizeof *tmp * (size_t)(t->layer_count - end));
    int at = target > index ? target - n : target;
    memmove(&t->layers[at + n], &t->layers[at], sizeof *tmp * (size_t)(t->layer_count - n - at));
    memcpy(&t->layers[at], tmp, sizeof *tmp * (size_t)n);
    free(tmp);
    t->active = at;
    texset_touch(t);
    return true;
}

int texset_group_layers(TexPaintData* d, TexSet* t, int first, int last) {
    if (first < 0 || last < first || last >= t->layer_count) return -1;
    int end = texset_layer_end(t, last);
    int depth = t->layers[first].depth;
    for (int i = first; i < end; i++) {
        if (t->layers[i].depth < depth) return -1; // not siblings
        t->layers[i].depth++;
    }
    TexLayer f;
    char nm[TEX_NAME_LEN];
    unique_layer_name(t, tr("Pasta"), nm, sizeof nm);
    texlayer_init(&f, TLT_FOLDER, texpaint_new_uid(d), nm);
    f.depth = (uint8_t)depth;
    return insert_layer(t, first, &f);
}

void texlayer_set_blend(TexLayer* l, int ch, int mode) {
    if (mode < 0 || mode >= TBM_COUNT) return;
    for (int c = 0; c < TCH_COUNT; c++)
        if (ch < 0 || c == ch) l->blend[c] = (uint8_t)mode;
    texlayer_touch(l);
}

void texlayer_set_opacity(TexLayer* l, int ch, float opacity) {
    opacity = opacity < 0 ? 0 : opacity > 1 ? 1 : opacity;
    for (int c = 0; c < TCH_COUNT; c++)
        if (ch < 0 || c == ch) l->opacity[c] = opacity;
    texlayer_touch(l);
}

static TexEffect* push_effect(TexEffect** arr, int* count, int at) {
    TexEffect* e = realloc(*arr, sizeof **arr * (size_t)(*count + 1));
    if (!e) return NULL;
    *arr = e;
    if (at < 0 || at > *count) at = *count;
    memmove(&e[at + 1], &e[at], sizeof *e * (size_t)(*count - at));
    (*count)++;
    return &e[at];
}

void texlayer_add_mask(TexPaintData* d, TexLayer* l, int bg) {
    l->has_mask = true;
    l->mask_on = true;
    l->mask_bg = (uint8_t)(bg ? 1 : 0);
    if (l->mask_count == 0) {
        TexEffect* e = push_effect(&l->mask, &l->mask_count, 0);
        if (e) texeffect_init(e, TFX_PAINT, texpaint_new_uid(d));
    }
    texlayer_touch(l);
}

void texlayer_remove_mask(TexLayer* l) {
    for (int i = 0; i < l->mask_count; i++) texeffect_free(&l->mask[i]);
    free(l->mask);
    l->mask = NULL;
    l->mask_count = 0;
    l->has_mask = false;
    texlayer_touch(l);
}

TexEffect* texlayer_add_effect(TexPaintData* d, TexLayer* l, bool mask, int type) {
    if (mask && !l->has_mask) {
        l->has_mask = true;
        l->mask_on = true;
    }
    TexEffect* e = mask ? push_effect(&l->mask, &l->mask_count, -1) : push_effect(&l->content, &l->content_count, -1);
    if (!e) return NULL;
    texeffect_init(e, type, texpaint_new_uid(d));
    if (type == TFX_FILTER || type == TFX_GENERATOR) e->blend = mask && type == TFX_GENERATOR ? TBM_NORMAL : TBM_NORMAL;
    texlayer_touch(l);
    return e;
}

void texlayer_remove_effect(TexLayer* l, bool mask, int index) {
    TexEffect* arr = mask ? l->mask : l->content;
    int* count = mask ? &l->mask_count : &l->content_count;
    if (index < 0 || index >= *count) return;
    texeffect_free(&arr[index]);
    memmove(&arr[index], &arr[index + 1], sizeof *arr * (size_t)(*count - index - 1));
    (*count)--;
    texlayer_touch(l);
}

bool texlayer_move_effect(TexLayer* l, bool mask, int index, int to) {
    TexEffect* arr = mask ? l->mask : l->content;
    int count = mask ? l->mask_count : l->content_count;
    if (index < 0 || index >= count || to < 0 || to >= count || index == to) return false;
    TexEffect e = arr[index];
    if (to > index) memmove(&arr[index], &arr[index + 1], sizeof e * (size_t)(to - index));
    else memmove(&arr[to + 1], &arr[to], sizeof e * (size_t)(index - to));
    arr[to] = e;
    texlayer_touch(l);
    return true;
}

TexPlane* texlayer_paint_plane(TexLayer* l, const TexSet* t, bool mask, int effect, int ch) {
    TexEffect* arr = mask ? l->mask : l->content;
    int count = mask ? l->mask_count : l->content_count;
    int e = effect;
    if (e < 0 || e >= count || arr[e].type != TFX_PAINT) { // the topmost paint effect
        e = -1;
        for (int i = count - 1; i >= 0 && e < 0; i--)
            if (arr[i].type == TFX_PAINT) e = i;
    }
    if (e < 0) return NULL;
    int c = mask ? 0 : ch;
    if (c < 0 || c >= TCH_COUNT) return NULL;
    TexPlane** pp = &arr[e].paint[c];
    if (*pp && ((*pp)->width != t->width || (*pp)->height != t->height || (*pp)->tiles != t->tile_count)) {
        texplane_free(*pp);
        *pp = NULL;
    }
    if (!*pp) {
        float def[4] = { 0, 0, 0, 0 };
        int fmt = mask ? TPF_R8 : texformat_plane(t->ch[c].format);
        if (mask) def[0] = def[1] = def[2] = 0.0f;
        else memcpy(def, texchannel_def(c)->def, sizeof(float) * 3);
        *pp = texplane_create(fmt, t->width, t->height, t->tile_count, def);
    }
    return *pp;
}

// --- Material binding ---------------------------------------------------------------------------------------------

void texpaint_image_key(const TexProject* p, const TexSet* t, int ch, char* out, size_t cap) {
    snprintf(out, cap, TEX_KEY_PREFIX "%u:%u:%s%s", p->uid, t->uid, texchannel_def(ch)->id, t->udim ? ".<UDIM>" : "");
}

static int sock_in(int type, const char* name) {
    const NodeDef* d = node_def(type);
    if (d)
        for (int i = 0; i < d->nin; i++)
            if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

static int find_labeled(const NodeTree* nt, const char* label) {
    for (int i = 0; i < nt->node_count; i++)
        if (strcmp(nt->nodes[i].label, label) == 0) return i;
    return -1;
}

static void node_label_for(int ch, char* out, size_t cap) { snprintf(out, cap, "Texturing: %s", texchannel_def(ch)->id); }

static void tile_sources_set(Scene* s, const TexProject* p, const TexSet* t, int ch, int colorspace) {
    char key[TL_IMAGE_PATH_LEN], name[TL_NAME_LEN];
    texpaint_image_key(p, t, ch, key, sizeof key);
    snprintf(name, sizeof name, "%s_%s", t->name, texchannel_def(ch)->id);
    int idx = imagelib_find(s, key);
    if (idx < 0) idx = imagelib_add(s, key, name, colorspace);
    if (!t->udim) return;
    if (idx >= 0) { // the list's tiles (imagelib_sync gives them to the cache): one per tile of the set
        SceneImageTile* lt = calloc((size_t)t->tile_count, sizeof *lt);
        if (lt) {
            for (int i = 0; i < t->tile_count; i++) lt[i].number = t->tiles[i];
            imagelib_set_tiles(s, idx, lt, t->tile_count, 0);
            free(lt);
        }
    }
    ImageTileSource* src = calloc((size_t)t->tile_count, sizeof *src);
    if (!src) return;
    for (int i = 0; i < t->tile_count; i++) {
        src[i].number = t->tiles[i];
        image_tile_key(key, t->tiles[i], src[i].key, sizeof src[i].key);
    }
    image_cache_set_tiles(key, src, t->tile_count);
    free(src);
}

bool texpaint_bind_material(Scene* s, TexProject* p, TexSet* t) {
    int oi = -1;
    for (int i = 0; i < s->object_count && oi < 0; i++)
        if (strcmp(s->objects[i].name, p->object) == 0) oi = i;
    if (oi < 0) return false;
    Object* o = &s->objects[oi];
    int mi = object_material(o, t->slot);
    if (mi < 0) {
        mi = scene_add_material(s, t->name);
        if (mi < 0) return false;
        o = &s->objects[oi];
        while (o->slot_count <= t->slot) object_add_slot(o);
        o->mat_slots[t->slot] = mi;
    }
    NodeTree* nt = s->materials[mi].tree;
    int bsdf = nodetree_surface_principled(nt);
    if (bsdf < 0) { // the surface is something else: Substance's material takes over with a Principled BSDF
        nodetree_init(nt);
        nodetree_default_material(nt);
        bsdf = nodetree_surface_principled(nt);
        if (bsdf < 0) return false;
    }
    float x = nt->nodes[bsdf].x - 620.0f, y = nt->nodes[bsdf].y - 120.0f;
    for (int c = 0; c < TCH_COUNT; c++) {
        char label[NODE_LABEL_LEN];
        node_label_for(c, label, sizeof label);
        int img = find_labeled(nt, label);
        const TexChannelDef* d = texchannel_def(c);
        bool want = t->ch[c].on && (d->socket || c == TCH_NORMAL);
        if (!want) {
            if (img >= 0) nodetree_remove_node(nt, img);
            continue;
        }
        if (img < 0) {
            img = nodetree_add_node(nt, NODE_TEX_IMAGE, x, y);
            if (img < 0) return false;
            snprintf(nt->nodes[img].label, sizeof nt->nodes[img].label, "%s", label);
        }
        y += 280.0f;
        Node* n = &nt->nodes[img];
        texpaint_image_key(p, t, c, n->image, sizeof n->image);
        n->prop[0] = IMAGE_INTERP_LINEAR;
        n->prop[1] = IMAGE_EXT_REPEAT;
        // sRGB8 color channels hold display values (Substance's sRGB8): the node decodes them; the rest is data
        n->prop[2] = d->kind == TCK_COLOR && t->ch[c].format == TCF_SRGB8 ? IMAGE_COLORSPACE_SRGB : IMAGE_COLORSPACE_NONCOLOR;
        tile_sources_set(s, p, t, c, n->prop[2]);
        if (c == TCH_NORMAL) { // Image Texture -> Normal Map -> Normal
            char nl[NODE_LABEL_LEN];
            snprintf(nl, sizeof nl, "Texturing: normal map");
            int nm = find_labeled(nt, nl);
            if (nm < 0) {
                nm = nodetree_add_node(nt, NODE_NORMAL_MAP, x + 300.0f, nt->nodes[img].y);
                if (nm < 0) continue;
                snprintf(nt->nodes[nm].label, sizeof nt->nodes[nm].label, "%s", nl);
            }
            nodetree_link(nt, img, 0, nm, sock_in(NODE_NORMAL_MAP, "Color"));
            nodetree_link(nt, nm, 0, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Normal"));
        } else {
            nodetree_link(nt, img, 0, bsdf, sock_in(NODE_BSDF_PRINCIPLED, d->socket));
            if (c == TCH_EMISSIVE) nt->nodes[bsdf].in[sock_in(NODE_BSDF_PRINCIPLED, "Emission Strength")][0] = 1.0f;
        }
    }
    p->bound = true;
    return true;
}

Node* texpaint_set_principled(Scene* s, const TexProject* p, const TexSet* t) {
    for (int i = 0; i < s->object_count; i++) {
        if (strcmp(s->objects[i].name, p->object) != 0) continue;
        int mi = object_material(&s->objects[i], t->slot);
        if (mi < 0 || !s->materials[mi].tree) return NULL;
        int b = nodetree_surface_principled(s->materials[mi].tree);
        return b >= 0 ? &s->materials[mi].tree->nodes[b] : NULL;
    }
    return NULL;
}

void texpaint_bind_all(Scene* s, TexProject* p) {
    for (int i = 0; i < p->set_count; i++) texpaint_bind_material(s, p, &p->sets[i]);
    imagelib_sync(s);
}

// --- Image provider -----------------------------------------------------------------------------------------------

static Scene* g_provider_scene;
void texpaint_set_provider_scene(Scene* s) { g_provider_scene = s; }

// "texset:<project>:<set>:<channel>[.<tile>]"
static bool parse_key(const char* key, uint32_t* proj, uint32_t* set, int* ch, int* tile) {
    if (strncmp(key, TEX_KEY_PREFIX, strlen(TEX_KEY_PREFIX)) != 0) return false;
    const char* k = key + strlen(TEX_KEY_PREFIX);
    unsigned a = 0, b = 0;
    char rest[64] = "";
    if (sscanf(k, "%u:%u:%63s", &a, &b, rest) != 3) return false;
    *proj = a;
    *set = b;
    *tile = 0;
    char* dot = strchr(rest, '.');
    if (dot) {
        *tile = atoi(dot + 1);
        *dot = '\0';
    }
    *ch = texchannel_find(rest);
    return *ch >= 0;
}

uint8_t* texpaint_image_provider(const char* key, int* w, int* h, char* err, size_t err_cap) {
    uint32_t pu, su;
    int ch, tile;
    if (!parse_key(key, &pu, &su, &ch, &tile) || !g_provider_scene) {
        snprintf(err, err_cap, "%s", tr("Texture set não encontrado."));
        return NULL;
    }
    TexProject* p = texproject_by_uid(g_provider_scene, pu);
    TexSet* t = texproject_set_by_uid(p, su);
    if (!t) {
        snprintf(err, err_cap, "%s", tr("Texture set não encontrado."));
        return NULL;
    }
    int ti = tile ? texset_tile_index(t, tile) : 0;
    if (ti < 0) ti = 0;
    uint8_t* rgba = texcomp_channel_rgba8(g_provider_scene, p, t, ch, ti, w, h);
    if (!rgba) snprintf(err, err_cap, "%s", tr("Memória insuficiente para a imagem."));
    return rgba;
}

void texpaint_image_provider_install(void) { image_set_key_provider(TEX_KEY_PREFIX, texpaint_image_provider); }

void texpaint_images_reload(const TexProject* p, const TexSet* t) {
    for (int c = 0; c < TCH_COUNT; c++) {
        if (!t->ch[c].on) continue;
        char key[TL_IMAGE_PATH_LEN];
        texpaint_image_key(p, t, c, key, sizeof key);
        image_cache_reload(key);
    }
}

void texset_stats(const TexSet* t, int* layers, int* blocks, size_t* bytes) {
    int nb = 0;
    size_t by = 0;
    for (int i = 0; i < t->layer_count; i++) {
        const TexLayer* l = &t->layers[i];
        for (int e = 0; e < l->content_count; e++)
            for (int c = 0; c < TCH_COUNT; c++)
                if (l->content[e].paint[c]) {
                    nb += texplane_block_count(l->content[e].paint[c]);
                    by += texplane_bytes(l->content[e].paint[c], false);
                }
        for (int e = 0; e < l->mask_count; e++)
            if (l->mask[e].paint[0]) {
                nb += texplane_block_count(l->mask[e].paint[0]);
                by += texplane_bytes(l->mask[e].paint[0], false);
            }
    }
    if (layers) *layers = t->layer_count;
    if (blocks) *blocks = nb;
    if (bytes) *bytes = by;
}

void texpaint_images_stale(Scene* s) {
    if (s->tex) s->tex->images_stale = true;
}

void texpaint_images_refresh(Scene* s) {
    if (!s->tex || !s->tex->images_stale) return;
    s->tex->images_stale = false;
    image_cache_reload_prefix(TEX_KEY_PREFIX);
}
Scene* texpaint_get_provider_scene(void) { return g_provider_scene; }

// The ids the texturing used before texgen.c existed (its stub) and the ones that replaced them
static const char* const GEN_ALIASES[][2] = {
    { "noise_fbm", "fractal_sum" },        { "noise_perlin", "perlin_noise" },   { "noise_cellular", "cellular" },
    { "noise_white", "white_noise" },      { "wood_fibers", "pattern_wood" },    { "fabric_weave", "pattern_weave" },
    { "leather_grain", "pattern_leather" }, { "marble_veins", "pattern_marble" }, { "ao", "ambient_occlusion" },
    { "rust_drips", "dripping_rust" },     { "height_to_normal", "normal_from_height" }, { "highpass", "sharpen" },
    { "contrast", "levels" },              { "invert", "levels" },
};

const TexGenDef* texpaint_gen_find(const char* id) {
    if (!id || !id[0]) return NULL;
    const TexGenDef* d = texgen_find(id);
    for (size_t i = 0; !d && i < sizeof GEN_ALIASES / sizeof GEN_ALIASES[0]; i++)
        if (strcmp(id, GEN_ALIASES[i][0]) == 0) d = texgen_find(GEN_ALIASES[i][1]);
    return d;
}
