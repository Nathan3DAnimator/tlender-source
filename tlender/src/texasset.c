// The texturing's assets in the asset database (texasset.h).
#include "texasset.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asset_pack.h"
#include "i18n.h"
#include "icons_raster.h"
#include "image.h"
#include "platform.h"
#include "platform_files.h"
#include "scene.h"
#include "texbrush.h"
#include "texcomp.h"
#include "texgen.h"
#include "texpbr.h"
#include "texpaint.h"
#include "texthumb.h"

typedef struct TypeDef {
    const char* id;
    const char* name;     // msgid
    const char* category; // shelf category id
    int lib_type;         // TexAssetType
    int icon;
    uint32_t color;       // ABGR
    const char* ext;      // loose files ("tlmat"), NULL: packed only
    const char* file;     // the main file's name when saved
} TypeDef;

static const TypeDef TYPES[] = {
    { TEXASSET_MATERIAL, N_("Material de textura"), "materials", TAT_MATERIAL, ICON_TP_LAYER_FILL, 0xFF50B050u, "tlmat", "material.tlmat" },
    { TEXASSET_SMART_MATERIAL, N_("Material inteligente"), "smart-materials", TAT_SMART_MATERIAL, ICON_TP_SMART_MATERIAL, 0xFF40A0E0u,
      "tlsmat", "smart.tlsmat" },
    { TEXASSET_SMART_MASK, N_("Máscara inteligente"), "smart-masks", TAT_SMART_MASK, ICON_TP_SMART_MASK, 0xFFC0C0C0u, "tlsmask",
      "mask.tlsmask" },
    { TEXASSET_BRUSH, N_("Pincel de textura"), "brushes", TAT_BRUSH, ICON_TP_PAINT, 0xFFD08040u, "tlbrush", "brush.tlbrush" },
    { TEXASSET_ALPHA, N_("Alpha"), "alphas", TAT_ALPHA, ICON_TP_ALPHA, 0xFF909090u, NULL, "alpha.png" },
    { TEXASSET_GENERATOR, N_("Gerador"), "generators", TAT_GENERATOR, ICON_TP_GENERATOR, 0xFF8040C0u, NULL, "builtin.txt" },
    { TEXASSET_PROCEDURAL, N_("Procedural"), "procedurals", TAT_PROCEDURAL, ICON_TP_EFFECT, 0xFF60A0A0u, NULL, "builtin.txt" },
    { TEXASSET_FILTER, N_("Filtro"), "filters", TAT_FILTER, ICON_TP_FILTER, 0xFFA06060u, NULL, "builtin.txt" },
};
#define NTYPES ((int)(sizeof TYPES / sizeof TYPES[0]))

static int g_index[NTYPES]; // asset type index of each, -1
static bool g_registered;
static TexBrush* (*g_brush_hook)(void);

void texasset_set_brush_hook(TexBrush* (*fn)(void)) { g_brush_hook = fn; }

static const TypeDef* typedef_of(int asset_type) {
    for (int k = 0; k < NTYPES; k++)
        if (g_index[k] >= 0 && g_index[k] == asset_type) return &TYPES[k];
    return NULL;
}

int texasset_lib_type(int asset_type) {
    const TypeDef* t = typedef_of(asset_type);
    if (t) return t->lib_type;
    int img = asset_type_find("image");
    return asset_type >= 0 && asset_type == img ? TAT_TEXTURE : -1;
}

uint64_t texasset_type_mask(void) {
    uint64_t m = 0;
    for (int k = 0; k < NTYPES; k++)
        if (g_index[k] >= 0 && g_index[k] < 64) m |= 1ull << g_index[k];
    int img = asset_type_find("image");
    if (img >= 0 && img < 64) m |= 1ull << img;
    return m;
}

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

static uint8_t* read_all(const char* path, size_t* n) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = len >= 0 ? malloc((size_t)len + 1) : NULL;
    if (d && fread(d, 1, (size_t)len, f) != (size_t)len) {
        free(d);
        d = NULL;
    }
    fclose(f);
    if (d) {
        d[len] = 0;
        *n = (size_t)len;
    }
    return d;
}

// --- Resolving an entry ----------------------------------------------------------------------------------------------

// The texlib asset of a main file: "builtin:" / "texgen:" ids, else the file itself (texlib reads user files by path)
static bool resolve_file(const TypeDef* td, const char* main_file, const char* name, TexAsset* out) {
    size_t n = 0;
    uint8_t* d = read_all(main_file, &n);
    if (d && (strncmp((const char*)d, "builtin:", 8) == 0 || strncmp((const char*)d, "texgen:", 7) == 0)) {
        char id[96];
        snprintf(id, sizeof id, "%s", (const char*)d);
        id[strcspn(id, "\r\n")] = '\0';
        free(d);
        int i = texlib_find(id);
        if (i < 0) return false;
        *out = *texlib_get(i);
        return true;
    }
    free(d);
    memset(out, 0, sizeof *out);
    out->type = (uint8_t)td->lib_type;
    out->builtin = false;
    out->def = -1;
    snprintf(out->path, sizeof out->path, "%s", main_file);
    snprintf(out->name, sizeof out->name, "%s", name ? name : "");
    snprintf(out->id, sizeof out->id, "file:%s", name ? name : "");
    return true;
}

bool texasset_resolve(AssetDB* db, int entry, TexAsset* out, char* err, size_t err_cap) {
    if (!db || entry < 0 || entry >= db->entry_count) return false;
    const AssetEntry* e = &db->entries[entry];
    const TypeDef* td = typedef_of(e->type);
    bool image = td == NULL && texasset_lib_type(e->type) == TAT_TEXTURE;
    if (!td && !image) {
        set_err(err, err_cap, TR("Este asset não é da texturização"));
        return false;
    }
    char dir[1024], main_file[1400];
    if (!asset_extract(db, e, dir, sizeof dir, main_file, sizeof main_file, err, err_cap)) return false;
    if (image) {
        memset(out, 0, sizeof *out);
        out->type = TAT_TEXTURE;
        out->def = -1;
        snprintf(out->path, sizeof out->path, "%s", main_file);
        snprintf(out->name, sizeof out->name, "%s", asset_str(db, e->name));
        return true;
    }
    if (!resolve_file(td, main_file, asset_str(db, e->name), out)) {
        set_err(err, err_cap, TR("O asset não pôde ser lido"));
        return false;
    }
    if (out->type == TAT_ALPHA && !out->builtin) { // the brush keeps the asset's id
        char hex[33];
        asset_hash_hex(e->id, hex);
        snprintf(out->id, sizeof out->id, "asset:%s", hex);
    }
    return true;
}

const TexImage* texasset_alpha_image(AssetDB* db, const char* key) {
    if (!key || !key[0]) return NULL;
    if (strncmp(key, "asset:", 6) == 0) {
        AssetId id;
        if (!db || !asset_hash_from_hex(key + 6, &id)) return NULL;
        asset_db_index(db);
        int e = asset_db_find(db, id);
        if (e < 0) return NULL;
        char dir[1024], main_file[1400], err[160];
        if (!asset_extract(db, &db->entries[e], dir, sizeof dir, main_file, sizeof main_file, err, sizeof err)) return NULL;
        return texlib_alpha_file(main_file);
    }
    int i = texlib_find(key);
    return i >= 0 ? texlib_alpha_image(texlib_get(i)) : NULL;
}

// --- Applying ----------------------------------------------------------------------------------------------------------

// A texlib asset onto the active texture set (or into a brush). r->undo_label set.
static bool apply_texlib(struct Scene* s, int object, TexBrush* brush, const TexAsset* a, AssetApplyResult* r, char* err,
                         size_t err_cap) {
    if (a->type == TAT_BRUSH || a->type == TAT_ALPHA) {
        if (!brush) {
            set_err(err, err_cap, TR("Use pincéis e alphas na aba Texturing"));
            return false;
        }
        if (a->type == TAT_ALPHA) {
            snprintf(brush->alpha, sizeof brush->alpha, "%s", a->id);
            brush->alpha_img = a->builtin ? texlib_alpha_image(a) : texlib_alpha_file(a->path);
        } else {
            TexBrush nb = *brush;
            if (!texlib_load_brush(a, &nb)) {
                set_err(err, err_cap, TR("O pincel não pôde ser lido"));
                return false;
            }
            *brush = nb;
        }
        r->undo_label = NULL;
        return true;
    }
    if (object < 0) object = s->active;
    TexProject* p = object >= 0 && object < s->object_count ? texproject_of(s, &s->objects[object]) : NULL;
    TexSet* t = p && p->set_count ? &p->sets[p->active_set >= 0 && p->active_set < p->set_count ? p->active_set : 0] : NULL;
    TexPaintData* d = texpaint_data(s);
    if (!t || !d) {
        set_err(err, err_cap, TR("O objeto não tem projeto de texturização (aba Texturing)"));
        return false;
    }
    switch (a->type) {
    case TAT_MATERIAL: {
        int i = texlib_apply_material(d, t, a);
        if (i < 0) break;
        t->active = i;
        r->undo_label = N_("Aplicar material");
        return true;
    }
    case TAT_TEXTURE: {
        TexFill f;
        texfill_default(&f);
        TexSource* bc = &f.src[TCH_BASE_COLOR];
        bc->kind = TSRC_IMAGE;
        snprintf(bc->image, sizeof bc->image, "%s", a->path);
        bc->value[0] = bc->value[1] = bc->value[2] = 1.0f;
        int i = texset_add_fill(d, t, &f, a->name);
        if (i < 0) break;
        t->active = i;
        r->undo_label = N_("Aplicar material");
        return true;
    }
    case TAT_SMART_MATERIAL: {
        int i = texlib_apply_smart_material(d, t, a);
        if (i < 0) break;
        t->active = i;
        r->undo_label = N_("Aplicar material inteligente");
        return true;
    }
    case TAT_SMART_MASK:
        if (t->active < 0) {
            set_err(err, err_cap, TR("Escolha uma camada para a máscara inteligente"));
            return false;
        }
        if (!texlib_apply_smart_mask(d, t, t->active, a)) break;
        t->active_mask = true;
        r->undo_label = N_("Aplicar máscara inteligente");
        return true;
    case TAT_GENERATOR:
    case TAT_PROCEDURAL:
    case TAT_FILTER: {
        if (t->active < 0) {
            set_err(err, err_cap, TR("Escolha uma camada para o efeito"));
            return false;
        }
        const TexGenDef* g = texpaint_gen_find(strncmp(a->id, "texgen:", 7) == 0 ? a->id + 7 : a->id);
        if (!g) break;
        TexLayer* l = &t->layers[t->active];
        if (!l->has_mask) texlayer_add_mask(d, l, a->type == TAT_FILTER ? 1 : 0);
        TexEffect* e = texlayer_add_effect(d, l, true, a->type == TAT_PROCEDURAL ? TFX_FILL : a->type == TAT_FILTER ? TFX_FILTER : TFX_GENERATOR);
        if (!e) break;
        if (a->type == TAT_PROCEDURAL) {
            TexSource* src = &e->fill.src[0];
            src->kind = TSRC_PROCEDURAL;
            snprintf(src->gen, sizeof src->gen, "%s", g->id);
            texgen_params_default(g, &src->params[0][0]);
            src->value[0] = src->value[1] = src->value[2] = 1.0f;
        } else {
            snprintf(e->gen, sizeof e->gen, "%s", g->id);
            texgen_params_default(g, &e->params[0][0]);
        }
        snprintf(e->name, sizeof e->name, "%s", TR(g->name_msgid));
        texlayer_touch(l);
        t->active_mask = true;
        t->active_effect = l->mask_count - 1;
        r->undo_label = N_("Adicionar efeito");
        texset_touch(t);
        return true;
    }
    default: break;
    }
    set_err(err, err_cap, TR("O asset não pôde ser aplicado"));
    return false;
}

static bool type_apply(AssetApplyCtx* c, AssetApplyResult* r, char* err, size_t err_cap) {
    const TypeDef* td = c->entry ? typedef_of(c->entry->type) : NULL;
    if (!td) return false;
    TexAsset a;
    if (!resolve_file(td, c->main_file, c->entry && c->db ? asset_str(c->db, c->entry->name) : "", &a)) {
        set_err(err, err_cap, TR("O asset não pôde ser lido"));
        return false;
    }
    if (a.type == TAT_ALPHA && !a.builtin && c->entry) {
        char hex[33];
        asset_hash_hex(c->entry->id, hex);
        snprintf(a.id, sizeof a.id, "asset:%s", hex);
    }
    TexBrush* brush = c->target == ASSET_TARGET_CUSTOM && c->custom ? ((TexAssetTarget*)c->custom)->brush
                                                                    : (g_brush_hook ? g_brush_hook() : NULL);
    int object = c->target == ASSET_TARGET_OBJECT || c->target == ASSET_TARGET_SLOT ? c->object : -1;
    bool ok = apply_texlib(c->scene, object, brush, &a, r, err, err_cap);
    if (ok && a.type != TAT_BRUSH && a.type != TAT_ALPHA) texpaint_images_stale(c->scene);
    if (ok && r->undo_label == NULL && a.type != TAT_BRUSH && a.type != TAT_ALPHA) r->undo_label = td->name;
    return ok;
}

// --- Thumbnails --------------------------------------------------------------------------------------------------------

static void gray_thumb(const TexImage* im, uint8_t* rgba, int size) {
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            int sx = x * im->width / size, sy = (size - 1 - y) * im->height / size;
            float v = im->data[((size_t)sy * im->width + sx) * im->channels];
            v = v < 0 ? 0 : v > 1 ? 1 : v;
            float bg = (((x / 12) + (y / 12)) & 1) ? 0.16f : 0.12f;
            float c = bg + (0.92f - bg) * v;
            uint8_t* o = rgba + ((size_t)y * size + x) * 4;
            o[0] = o[1] = o[2] = (uint8_t)(c * 255.0f + 0.5f);
            o[3] = 255;
        }
}

// Alphas, brushes, generators, procedurals and filters: their image (the main thread: texlib's caches)
static bool type_thumbnail(const AssetThumbCtx* c, uint8_t* rgba, char* err, size_t err_cap) {
    const TypeDef* td = c->entry ? typedef_of(c->entry->type) : NULL;
    TexAsset a;
    if (!td || !resolve_file(td, c->main_file, "", &a)) {
        set_err(err, err_cap, TR("O asset não pôde ser lido"));
        return false;
    }
    const TexImage* im = NULL;
    TexImage tmp;
    memset(&tmp, 0, sizeof tmp);
    if (a.type == TAT_ALPHA) im = a.builtin ? texlib_alpha_image(&a) : texlib_alpha_file(a.path);
    if (a.type == TAT_BRUSH) {
        TexBrush b;
        texbrush_default(&b);
        texlib_load_brush(&a, &b);
        int ai = b.alpha[0] ? texlib_find(b.alpha) : -1;
        if (ai >= 0) im = texlib_alpha_image(texlib_get(ai));
        if (!im && teximage_alloc(&tmp, 64, 64, 1)) { // the round falloff
            float h = b.hardness > 0.99f ? 0.99f : b.hardness;
            for (int y = 0; y < 64; y++)
                for (int x = 0; x < 64; x++) {
                    float dx = (x + .5f) / 32 - 1, dy = (y + .5f) / 32 - 1, r = sqrtf(dx * dx + dy * dy) / 0.85f;
                    tmp.data[y * 64 + x] = r >= 1 ? 0 : r <= h ? 1 : 1 - (r - h) / (1 - h);
                }
            im = &tmp;
        }
    }
    if (a.type == TAT_GENERATOR || a.type == TAT_PROCEDURAL || a.type == TAT_FILTER) {
        const TexGenDef* d = texpaint_gen_find(strncmp(a.id, "texgen:", 7) == 0 ? a.id + 7 : a.id);
        float params[TEX_MAX_PARAMS * 4 * 4];
        if (d && d->kind != TEXGEN_FILTER && d->param_count <= TEX_MAX_PARAMS * 4) {
            texgen_params_default(d, params);
            TexGenInput in;
            memset(&in, 0, sizeof in);
            in.width = in.height = 128;
            in.uv_scale = 1;
            char e2[64];
            if (texgen_eval(d, params, &in, &tmp, e2, sizeof e2) && tmp.data) im = &tmp;
        }
        if (!im && teximage_alloc(&tmp, 8, 8, 1)) {
            for (int k = 0; k < 64; k++) tmp.data[k] = 0.35f;
            im = &tmp;
        }
    }
    if (!im) {
        teximage_free(&tmp);
        set_err(err, err_cap, TR("Sem miniatura"));
        return false;
    }
    gray_thumb(im, rgba, c->size);
    teximage_free(&tmp);
    return true;
}

// Materials, smart materials and smart masks: the asset applied to a preview shape's texture set on the main thread
// (the library, the image cache), composited and drawn by texthumb.h on the worker thread.
static void* type_thumb_prepare(const AssetThumbCtx* c, char* err, size_t err_cap) {
    const TypeDef* td = c->entry ? typedef_of(c->entry->type) : NULL;
    TexAsset a;
    if (!td || !resolve_file(td, c->main_file, "", &a)) {
        set_err(err, err_cap, TR("O asset não pôde ser lido"));
        return NULL;
    }
    TexThumb* th = malloc(sizeof *th);
    if (!th || !texthumb_begin(th, texthumb_shape_for(a.type), TEXTHUMB_RES, err, err_cap)) {
        if (th) texthumb_end(th);
        free(th);
        return NULL;
    }
    TexPaintData* d = texpaint_data(&th->scene);
    TexSet* t = th->set;
    AssetApplyResult r;
    memset(&r, 0, sizeof r);
    if (a.type == TAT_SMART_MASK) { // a light coat revealed by the mask over a dark one
        TexFill* base = &t->layers[0].content[0].fill;
        texsource_uniform(&base->src[TCH_BASE_COLOR], 0.30f, 0.31f, 0.33f);
        texsource_uniform(&base->src[TCH_ROUGHNESS], 0.85f, 0.85f, 0.85f);
        TexFill light;
        texfill_default(&light);
        texsource_uniform(&light.src[TCH_BASE_COLOR], 0.86f, 0.84f, 0.80f);
        texsource_uniform(&light.src[TCH_ROUGHNESS], 0.4f, 0.4f, 0.4f);
        int l = texset_add_fill(d, t, &light, "mask");
        if (l >= 0) texlib_apply_smart_mask(d, t, l, &a);
    } else {
        char e2[160];
        apply_texlib(&th->scene, th->object, NULL, &a, &r, e2, sizeof e2);
    }
    if (texthumb_reads_images(th)) texthumb_composite(th); // images come from the main thread's cache
    return th;
}

static bool type_thumb_finish(void* state, uint8_t* rgba, int size) { return texthumb_render(state, size, rgba); }

static void type_thumb_free(void* state) {
    texthumb_end(state);
    free(state);
}

// --- Registration and the built-in library ---------------------------------------------------------------------------

void texasset_register(void) {
    if (g_registered) return;
    g_registered = true;
    asset_category_register("generators", N_("Geradores"), ICON_TP_GENERATOR);
    for (int k = 0; k < NTYPES; k++) {
        AssetType t;
        memset(&t, 0, sizeof t);
        snprintf(t.id, sizeof t.id, "%s", TYPES[k].id);
        t.name = TYPES[k].name;
        t.category = TYPES[k].category;
        t.icon = TYPES[k].icon;
        t.color = TYPES[k].color;
        t.extensions = TYPES[k].ext;
        t.flags = ASSET_TYPE_DROP_OBJECT | ASSET_TYPE_DROP_VIEWPORT;
        t.apply = type_apply;
        bool sphere = TYPES[k].lib_type == TAT_MATERIAL || TYPES[k].lib_type == TAT_SMART_MATERIAL || TYPES[k].lib_type == TAT_SMART_MASK;
        if (sphere) {
            t.thumb_prepare = type_thumb_prepare;
            t.thumb_finish = type_thumb_finish;
            t.thumb_free = type_thumb_free;
        } else {
            t.thumbnail = type_thumbnail;
        }
        g_index[k] = asset_type_register(&t);
    }
}

static AssetId builtin_id(const char* type, const char* key) { // an alpha and a brush can share a texlib id
    char k[160];
    int n = snprintf(k, sizeof k, "tlender-texturing:%s:%s", type, key);
    return asset_hash128(k, (size_t)n, 0x746578747572ull);
}

int texasset_add_builtin_library(AssetDB* db) {
    texasset_register();
    AssetPack* p = asset_pack_new_memory();
    if (!p) return -1;
    for (int i = 0; i < texlib_count(); i++) {
        const TexAsset* a = texlib_get(i);
        if (!a->builtin) continue;
        const TypeDef* td = NULL;
        for (int k = 0; k < NTYPES && !td; k++)
            if (TYPES[k].lib_type == a->type) td = &TYPES[k];
        if (!td) continue;
        int ai = asset_pack_add_asset(p, builtin_id(td->id, a->id), td->id, TR(a->name));
        if (ai < 0) continue;
        char catalog[160];
        snprintf(catalog, sizeof catalog, "%s/%s", TR(td->name), TR(a->category));
        asset_pack_set_str(p, ai, &p->assets[ai].catalog, catalog);
        asset_pack_set_str(p, ai, &p->assets[ai].tags, a->tags);
        asset_pack_set_str(p, ai, &p->assets[ai].author, "Tlender");
        asset_pack_add_file(p, ai, "builtin.txt", a->id, strlen(a->id), false);
        // the previews' look version: a new one makes the thumbnails again (another stamp, another cache key)
        if (a->type == TAT_MATERIAL || a->type == TAT_SMART_MATERIAL || a->type == TAT_SMART_MASK) {
            char v[32];
            int vn = snprintf(v, sizeof v, "texthumb %d", TEXTHUMB_VERSION);
            asset_pack_add_file(p, ai, "thumb.txt", v, (size_t)vn, false);
        }
        p->assets[ai].created = p->assets[ai].modified = 1792800000; // fixed: the content never changes
    }
    char err[160];
    asset_pack_commit(p, err, sizeof err);
    p->writable = false;
    return asset_db_add_pack_library(db, TR("Texturização (embutida)"), p, ASSET_LIB_BUILTIN);
}

// --- Saving ------------------------------------------------------------------------------------------------------------

// Saves through texlib into a temporary file, then into the library as an asset of type `type_id`
static int add_saved(AssetDB* db, int lib, const char* type_id, const char* tmp, const char* name, const char* catalog, char* err,
                     size_t err_cap) {
    size_t n = 0;
    uint8_t* data = read_all(tmp, &n);
    tl_remove_file(tmp);
    if (!data) {
        set_err(err, err_cap, TR("Não foi possível gravar na biblioteca."));
        return -1;
    }
    const TypeDef* td = NULL;
    for (int k = 0; k < NTYPES && !td; k++)
        if (strcmp(TYPES[k].id, type_id) == 0) td = &TYPES[k];
    AssetFileIn f = { td ? td->file : "asset.txt", data, n, true };
    AssetNew a;
    memset(&a, 0, sizeof a);
    a.type = type_id;
    a.name = name;
    a.catalog = catalog ? catalog : "";
    a.author = "";
    a.files = &f;
    a.file_count = 1;
    AssetId id;
    int e = asset_add(db, lib, &a, &id, err, err_cap);
    free(data);
    return e;
}

static void tmp_path(AssetDB* db, char* out, size_t cap) {
    static unsigned counter;
    snprintf(out, cap, "%s/texsave_%u.txt", db && db->cache_dir[0] ? db->cache_dir : ".", ++counter);
    if (db && db->cache_dir[0]) tl_make_dirs(db->cache_dir);
}

int texasset_save_smart_material(AssetDB* db, int lib, const TexSet* t, int layer, const char* name, const char* catalog,
                                 char* err, size_t err_cap) {
    char tmp[1200];
    tmp_path(db, tmp, sizeof tmp);
    texlib_save_target(tmp);
    if (!texlib_save_smart_material(t, layer, name, err, err_cap)) {
        texlib_save_target(NULL);
        return -1;
    }
    return add_saved(db, lib, TEXASSET_SMART_MATERIAL, tmp, name, catalog, err, err_cap);
}

int texasset_save_smart_mask(AssetDB* db, int lib, const TexLayer* l, const char* name, const char* catalog, char* err,
                             size_t err_cap) {
    char tmp[1200];
    tmp_path(db, tmp, sizeof tmp);
    texlib_save_target(tmp);
    if (!texlib_save_smart_mask(l, name, err, err_cap)) {
        texlib_save_target(NULL);
        return -1;
    }
    return add_saved(db, lib, TEXASSET_SMART_MASK, tmp, name, catalog, err, err_cap);
}

int texasset_save_material(AssetDB* db, int lib, const TexFill* fill, const char* name, const char* catalog, char* err,
                           size_t err_cap) {
    char tmp[1200];
    tmp_path(db, tmp, sizeof tmp);
    texlib_save_target(tmp);
    if (!texlib_save_material(fill, name, err, err_cap)) {
        texlib_save_target(NULL);
        return -1;
    }
    return add_saved(db, lib, TEXASSET_MATERIAL, tmp, name, catalog, err, err_cap);
}

int texasset_save_brush(AssetDB* db, int lib, const TexBrush* b, const char* name, const char* catalog, char* err,
                        size_t err_cap) {
    char tmp[1200];
    tmp_path(db, tmp, sizeof tmp);
    texlib_save_target(tmp);
    if (!texlib_save_brush(b, name, err, err_cap)) {
        texlib_save_target(NULL);
        return -1;
    }
    return add_saved(db, lib, TEXASSET_BRUSH, tmp, name, catalog, err, err_cap);
}

int texasset_import_alpha(AssetDB* db, int lib, const char* png_path, const char* catalog, char* err, size_t err_cap) {
    size_t n = 0;
    uint8_t* data = read_all(png_path, &n);
    if (!data) {
        set_err(err, err_cap, TR("Não foi possível ler a imagem"));
        return -1;
    }
    const char* nm = strrchr(png_path, '\\');
    const char* nm2 = strrchr(png_path, '/');
    if (nm2 > nm) nm = nm2;
    nm = nm ? nm + 1 : png_path;
    char name[128];
    snprintf(name, sizeof name, "%s", nm);
    char* dot = strrchr(name, '.');
    if (dot) *dot = '\0';
    AssetFileIn f = { "alpha.png", data, n, false };
    AssetNew a;
    memset(&a, 0, sizeof a);
    a.type = TEXASSET_ALPHA;
    a.name = name;
    a.catalog = catalog ? catalog : "";
    a.author = "";
    a.files = &f;
    a.file_count = 1;
    AssetId id;
    int e = asset_add(db, lib, &a, &id, err, err_cap);
    free(data);
    return e;
}

const char* texasset_alpha_name(AssetDB* db, const char* key) {
    if (!key || !key[0]) return NULL;
    if (strncmp(key, "asset:", 6) == 0) {
        AssetId id;
        if (!db || !asset_hash_from_hex(key + 6, &id)) return NULL;
        asset_db_index(db);
        int e = asset_db_find(db, id);
        return e >= 0 ? asset_str(db, db->entries[e].name) : NULL;
    }
    int i = texlib_find(key);
    return i >= 0 ? TR(texlib_get(i)->name) : NULL;
}

int texasset_import_pbr(AssetDB* db, int lib, const char* const* files, int count, const char* name, const char* catalog,
                        char* err, size_t err_cap) {
    TexFill fill;
    if (count < 1 || texpbr_fill(files, count, true, &fill) < 1) {
        set_err(err, err_cap, TR("Nenhuma textura com nome de canal (BaseColor, Roughness, Normal...)"));
        return -1;
    }
    char nm[64];
    snprintf(nm, sizeof nm, "%s", name && name[0] ? name : fill.material);
    snprintf(fill.material, sizeof fill.material, "%s", nm);
    char tmp[1200];
    tmp_path(db, tmp, sizeof tmp);
    texlib_save_target(tmp);
    if (!texlib_save_material(&fill, nm, err, err_cap)) {
        texlib_save_target(NULL);
        return -1;
    }
    size_t n = 0;
    uint8_t* mat = read_all(tmp, &n);
    tl_remove_file(tmp);
    if (!mat) {
        set_err(err, err_cap, TR("Não foi possível gravar na biblioteca."));
        return -1;
    }
    // the material's file first (the entry's main file), then the images it names, packed with it
    AssetFileIn in[TCH_COUNT + 1];
    uint8_t* blobs[TCH_COUNT];
    int nin = 0, nb = 0;
    in[nin++] = (AssetFileIn){ "material.tlmat", mat, n, true };
    for (int c = 0; c < TCH_COUNT; c++) {
        const TexSource* s = &fill.src[c];
        if (s->kind != TSRC_IMAGE) continue;
        bool dup = false;
        for (int k = 1; k < nin && !dup; k++) dup = strcmp(in[k].name, s->image) == 0;
        if (dup) continue;
        const char* full = NULL;
        for (int i = 0; i < count && !full; i++) {
            const char* b = files[i];
            for (const char* q = files[i]; *q; q++)
                if (*q == '/' || *q == '\\') b = q + 1;
            if (strcmp(b, s->image) == 0) full = files[i];
        }
        size_t len = 0;
        uint8_t* d = full ? read_all(full, &len) : NULL;
        if (!d) continue;
        blobs[nb++] = d;
        in[nin++] = (AssetFileIn){ s->image, d, len, false };
    }
    AssetNew a;
    memset(&a, 0, sizeof a);
    a.type = TEXASSET_MATERIAL;
    a.name = nm;
    a.catalog = catalog ? catalog : "";
    a.author = "";
    a.tags = "pbr imported";
    a.files = in;
    a.file_count = nin;
    AssetId id;
    int e = asset_add(db, lib, &a, &id, err, err_cap);
    free(mat);
    for (int k = 0; k < nb; k++) free(blobs[k]);
    return e;
}
