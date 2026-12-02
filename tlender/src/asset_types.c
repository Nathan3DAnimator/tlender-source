// Tlender's asset types: objects (pieces of a scene, also loose .tlend files), materials, images, HDRIs, actions,
// poses and the files the importers read (models). See asset_types.h.
#include "asset_types.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "armature.h"
#include "asset_internal.h"
#include "blend_import.h"
#include "clipboard.h"
#include "fileio.h"
#include "i18n.h"
#include "icons_raster.h"
#include "image.h"
#include "imagelib.h"
#include "io_common.h"
#include "io_formats.h"
#include "material.h"
#include "nodes.h"
#include "platform.h"
#include "platform_files.h"
#include "scene.h"
#include "shgroup.h"
#include "view3d.h"

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

static uint8_t* read_file(const char* path, size_t* n) {
    uint64_t size = 0;
    if (!tl_file_stat(path, &size, NULL, NULL)) return NULL;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    uint8_t* d = malloc(size ? (size_t)size : 1);
    size_t got = d ? fread(d, 1, (size_t)size, f) : 0;
    fclose(f);
    if (!d || got != size) {
        free(d);
        return NULL;
    }
    *n = (size_t)size;
    return d;
}

static const char* leaf_of(const char* path) {
    const char* s = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') s = p + 1;
    return s;
}

// ---------------------------------------------------------------------------
// Scenes in an asset: the images their materials use travel inside it ("tex/<name>")
// ---------------------------------------------------------------------------

typedef struct Embed {
    char path[TL_IMAGE_PATH_LEN]; // original
    char rel[96];                 // "tex/brick.png"
    uint8_t* data;
    size_t size;
} Embed;

typedef struct Embeds {
    Embed* e;
    int count, cap;
} Embeds;

static void embeds_free(Embeds* m) {
    for (int i = 0; i < m->count; i++) free(m->e[i].data);
    free(m->e);
    memset(m, 0, sizeof *m);
}

// Every image file the scene's materials use: read and renamed to "tex/<name>" in the scene (UDIM and generated images
// keep their path).
static void embed_images(Scene* s, Embeds* m) {
    for (int mi = 0; mi < s->material_count; mi++) {
        NodeTree* t = s->materials[mi].tree;
        for (int ni = 0; t && ni < t->node_count; ni++) {
            Node* n = &t->nodes[ni];
            if (n->type != NODE_TEX_IMAGE || !n->image[0] || imagelib_is_generated(n->image) || image_key_is_tiled(n->image) || !strncmp(n->image, "tex/", 4))
                continue;
            int k = -1;
            for (int i = 0; i < m->count; i++)
                if (!strcmp(m->e[i].path, n->image)) k = i;
            if (k < 0) {
                size_t sz;
                uint8_t* d = read_file(n->image, &sz);
                if (!d) continue; // a missing file stays as it is (the importer reports it)
                if (m->count >= m->cap) {
                    int cap = m->cap ? m->cap * 2 : 8;
                    Embed* e = realloc(m->e, sizeof *e * (size_t)cap);
                    if (!e) {
                        free(d);
                        continue;
                    }
                    m->e = e;
                    m->cap = cap;
                }
                Embed* e = &m->e[m->count];
                snprintf(e->path, sizeof e->path, "%s", n->image);
                snprintf(e->rel, sizeof e->rel, "tex/%.80s", leaf_of(n->image));
                for (int dup = 2, again = 1; again; dup++) { // two files with the same name
                    again = 0;
                    for (int i = 0; i < m->count; i++)
                        if (!strcmp(m->e[i].rel, e->rel)) again = 1;
                    if (again) snprintf(e->rel, sizeof e->rel, "tex/%d_%.76s", dup, leaf_of(n->image));
                }
                e->data = d;
                e->size = sz;
                k = m->count++;
            }
            for (int i = 0; i < s->image_count; i++)
                if (!strcmp(s->images[i].path, n->image)) snprintf(s->images[i].path, sizeof s->images[i].path, "%s", m->e[k].rel);
            snprintf(n->image, sizeof n->image, "%s", m->e[k].rel);
        }
    }
}

// The "tex/..." paths of a loaded asset scene made absolute in its folder.
static void resolve_images(Scene* s, const char* dir) {
    for (int mi = 0; mi < s->material_count; mi++) {
        NodeTree* t = s->materials[mi].tree;
        for (int ni = 0; t && ni < t->node_count; ni++) {
            Node* n = &t->nodes[ni];
            if (strncmp(n->image, "tex/", 4)) continue;
            char abs[TL_IMAGE_PATH_LEN * 2];
            snprintf(abs, sizeof abs, "%s/%s", dir, n->image);
            snprintf(n->image, sizeof n->image, "%s", abs);
        }
    }
    for (int i = 0; i < s->image_count; i++)
        if (!strncmp(s->images[i].path, "tex/", 4)) {
            char abs[TL_IMAGE_PATH_LEN * 2];
            snprintf(abs, sizeof abs, "%s/%s", dir, s->images[i].path);
            snprintf(s->images[i].path, sizeof s->images[i].path, "%s", abs);
        }
}

// The scene as .tlend bytes (through a temporary file in the cache).
static uint8_t* scene_bytes(AssetDB* db, const Scene* s, size_t* n, char* err, size_t err_cap) {
    char tmp[1100];
    static int counter;
    tl_make_dirs(db->cache_dir[0] ? db->cache_dir : ".");
    snprintf(tmp, sizeof tmp, "%s/capture_%d_%u.tlend", db->cache_dir[0] ? db->cache_dir : ".", ++counter,
             (unsigned)(tl_time_seconds() * 1000.0));
    View3D v;
    view3d_init(&v);
    if (!scene_save_file(s, &v, tmp, err, err_cap)) return NULL;
    uint8_t* d = read_file(tmp, n);
    tl_remove_file(tmp);
    if (!d) set_err(err, err_cap, TR("Não foi possível ler o arquivo"));
    return d;
}

// Image assets for the embedded images (made in the same library when missing, matched by content) as dependencies.
static int image_deps(AssetDB* db, int lib, const Embeds* m, AssetId* deps, int cap, const char* catalog) {
    int n = 0;
    AssetPack* p = db->libs[lib].pack;
    for (int i = 0; i < m->count && n < cap; i++) {
        AssetHash h = asset_hash128(m->e[i].data, m->e[i].size, 0);
        bool found = false;
        for (uint32_t a = 0; p && a < p->asset_count && !found; a++) {
            const PackAsset* pa = &p->assets[a];
            if (pa->deleted || pa->file_count != 1 || strcmp(pack_str(p, pa->type), ASSET_TYPE_IMAGE)) continue;
            const PackFile* f = &p->files[pa->file_first];
            if (f->size == m->e[i].size && f->chunk_count >= 1) {
                // compare the content: the chunk hashes of the file (one chunk for most textures)
                AssetHash ch = p->blocks[p->chunks[f->chunk_first]].hash;
                if (f->chunk_count == 1 && asset_hash_eq(ch, h)) {
                    deps[n++] = pa->id;
                    found = true;
                }
            }
        }
        if (found) continue;
        char name[96];
        snprintf(name, sizeof name, "%s", leaf_of(m->e[i].rel));
        char* dot = strrchr(name, '.');
        if (dot && dot != name) *dot = '\0';
        char ext[16];
        asset_path_ext(m->e[i].rel, ext, sizeof ext);
        AssetFileIn f = { leaf_of(m->e[i].rel), m->e[i].data, m->e[i].size, false };
        AssetMetaList meta = { 0 };
        int w = 0, hh = 0;
        uint8_t* px = png_decode_rgba(m->e[i].data, m->e[i].size, &w, &hh, NULL, 0);
        if (!px) px = jpeg_decode_rgba(m->e[i].data, m->e[i].size, &w, &hh, NULL, 0);
        if (px) {
            asset_meta_add(&meta, "width", "%d", w);
            asset_meta_add(&meta, "height", "%d", hh);
        }
        free(px);
        char tcat[1024];
        snprintf(tcat, sizeof tcat, "%s%s%s", catalog && catalog[0] ? catalog : "", catalog && catalog[0] ? "/" : "", TR("Texturas"));
        AssetNew a = { 0 };
        a.type = ASSET_TYPE_IMAGE;
        a.name = name;
        a.catalog = tcat;
        a.source = m->e[i].path;
        a.files = &f;
        a.file_count = 1;
        a.meta = &meta;
        AssetId id;
        char e[160];
        if (asset_add(db, lib, &a, &id, e, sizeof e) >= 0) deps[n++] = id;
        p = db->libs[lib].pack;
    }
    return n;
}

static int add_scene_asset(AssetDB* db, int lib, Scene* tmp, const char* type, const char* main_name, const char* name,
                           const char* catalog, const AssetMetaList* meta, char* err, size_t err_cap) {
    Embeds m = { 0 };
    embed_images(tmp, &m);
    size_t n = 0;
    uint8_t* bytes = scene_bytes(db, tmp, &n, err, err_cap);
    if (!bytes) {
        embeds_free(&m);
        return -1;
    }
    AssetFileIn* files = malloc(sizeof *files * (size_t)(m.count + 1));
    if (!files) {
        free(bytes);
        embeds_free(&m);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return -1;
    }
    files[0] = (AssetFileIn){ main_name, bytes, n, true };
    for (int i = 0; i < m.count; i++) {
        char ext[16];
        asset_path_ext(m.e[i].rel, ext, sizeof ext);
        files[i + 1] = (AssetFileIn){ m.e[i].rel, m.e[i].data, m.e[i].size, strcmp(ext, "png") && strcmp(ext, "jpg") && strcmp(ext, "jpeg") };
    }
    AssetId deps[64];
    int nd = image_deps(db, lib, &m, deps, 64, catalog);
    AssetNew a = { 0 };
    a.type = type;
    a.name = name;
    a.catalog = catalog;
    a.files = files;
    a.file_count = m.count + 1;
    a.deps = deps;
    a.dep_count = nd;
    a.meta = meta;
    int e = asset_add(db, lib, &a, NULL, err, err_cap);
    free(files);
    free(bytes);
    embeds_free(&m);
    return e;
}

// Loads an asset's .tlend with its image paths made absolute. False with a message.
static bool load_asset_scene(const AssetApplyCtx* c, Scene* tmp, char* err, size_t err_cap) {
    if (!scene_load_file(tmp, NULL, c->main_file, err, err_cap)) return false;
    resolve_images(tmp, c->dir);
    return true;
}

// --- Placement --------------------------------------------------------------------------------------------------------

// The new objects [first, s->object_count) moved so their combined bottom center lands on `at`.
static void place_objects(Scene* s, int first, const float at[3]) {
    if (first >= s->object_count) return;
    scene_update_world(s);
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    bool any = false;
    for (int i = first; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        vec3 a, b;
        if (object_has_mesh(o)) object_world_bounds(s, o, &a, &b);
        else a = b = object_world_pos(o);
        lo = v3(fminf(lo.x, a.x), fminf(lo.y, a.y), fminf(lo.z, a.z));
        hi = v3(fmaxf(hi.x, b.x), fmaxf(hi.y, b.y), fmaxf(hi.z, b.z));
        any = true;
    }
    if (!any) return;
    vec3 base = v3(0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y), lo.z);
    vec3 d = v3_sub(v3(at[0], at[1], at[2]), base);
    for (int i = first; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (o->parent >= first) continue; // goes with its parent
        mat4 w = object_matrix(o);
        w.m[12] += d.x;
        w.m[13] += d.y;
        w.m[14] += d.z;
        object_set_world_matrix(o, w);
    }
    scene_update_world(s);
}

// ---------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------

static bool object_apply(AssetApplyCtx* c, AssetApplyResult* r, char* err, size_t err_cap) {
    Scene tmp;
    if (!load_asset_scene(c, &tmp, err, err_cap)) return false;
    int first = c->scene->object_count;
    int n = tmp.object_count;
    if (!n) {
        scene_clear(&tmp);
        set_err(err, err_cap, TR("O asset não tem objetos"));
        return false;
    }
    IoImportOptions opt;
    io_import_options_default(&opt);
    opt.select_imported = true;
    if (!io_import_finish(c->scene, &tmp, &opt, NULL, err, err_cap)) return false;
    if (c->has_location) place_objects(c->scene, first, c->location);
    r->objects_added = c->scene->object_count - first;
    r->undo_label = N_("Adicionar asset");
    return true;
}

// The path traced previews render at this size (fitted down to ASSET_THUMB_SIZE): their cost stays the one of 256 px.
#define PREVIEW_RENDER_PX 256

// A camera and two lights framing everything visible (the preview scenes of objects, models and materials).
static void preview_setup(Scene* s, int size) {
    scene_update_world(s);
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    bool any = false;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible || !object_has_mesh(o)) continue;
        vec3 a, b;
        object_world_bounds(s, o, &a, &b);
        lo = v3(fminf(lo.x, a.x), fminf(lo.y, a.y), fminf(lo.z, a.z));
        hi = v3(fmaxf(hi.x, b.x), fmaxf(hi.y, b.y), fmaxf(hi.z, b.z));
        any = true;
    }
    if (!any) lo = v3(-1, -1, -1), hi = v3(1, 1, 1);
    vec3 c = v3_scale(v3_add(lo, hi), 0.5f);
    float r = 0.5f * v3_len(v3_sub(hi, lo));
    if (r < 1e-4f) r = 1.0f;
    // Blender's default camera direction (63.6 degrees down from up, 46.7 around Z)
    vec3 rot = v3(1.1093f, 0.0f, 0.8149f);
    int ci = scene_add_camera(s, v3(0, 0, 0), rot);
    if (ci >= 0) {
        Object* cam = &s->objects[ci];
        cam->cam_lens_mm = 50.0f;
        mat4 m = object_matrix(cam);
        vec3 fwd = v3(-m.m[8], -m.m[9], -m.m[10]);
        float half = atanf(18.0f / 50.0f); // 36 mm sensor, square image
        float dist = r / sinf(half) * 1.05f;
        cam->loc = v3_sub(c, v3_scale(fwd, dist));
        s->active = ci;
    }
    int si = scene_add_light_type(s, v3(c.x + 4 * r, c.y - 3 * r, c.z + 6 * r), LIGHT_SUN);
    if (si >= 0) {
        s->objects[si].rot = v3(0.65f, 0.15f, 0.55f);
        s->objects[si].light_power_w = 3.5f;
        s->objects[si].light_angle = 0.2f;
    }
    s->render.res_x = s->render.res_y = size;
    s->render.res_percent = 100;
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.22f;
    s->render.world_strength = 1.0f;
    s->render.denoise = 0;
    s->render.max_bounces = 4;
    s->render.engine = 0;
    s->render.samples = 16;
    scene_update_world(s);
}

static bool object_thumb_scene(const AssetThumbCtx* c, Scene* out, char* err, size_t err_cap) {
    if (!scene_load_file(out, NULL, c->main_file, err, err_cap)) return false;
    resolve_images(out, c->dir);
    for (int i = 0; i < out->object_count; i++) // the asset's own cameras and lights stay out of the preview
        if (out->objects[i].type == OBJ_CAMERA || out->objects[i].type == OBJ_LIGHT) out->objects[i].visible = false;
    scene_evaluate(out, 0);
    preview_setup(out, PREVIEW_RENDER_PX);
    return true;
}

int asset_capture_objects(AssetDB* db, int lib, const Scene* s, const bool* mask, const char* name, const char* catalog,
                          char* err, size_t err_cap) {
    bool* m = NULL;
    if (!mask) {
        m = malloc(sizeof(bool) * (size_t)(s->object_count ? s->object_count : 1));
        if (!m) return -1;
        for (int i = 0; i < s->object_count; i++) m[i] = s->objects[i].selected;
        mask = m;
    }
    int count = 0, first = -1;
    for (int i = 0; i < s->object_count; i++)
        if (mask[i]) {
            count++;
            if (first < 0 || i == s->active) first = i;
        }
    if (!count) {
        free(m);
        set_err(err, err_cap, TR("Nada selecionado"));
        return -1;
    }
    Scene tmp;
    bool ok = scene_extract_objects(s, mask, &tmp);
    free(m);
    if (!ok) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return -1;
    }
    // The bottom center of the objects at the origin (asset_apply puts it where it lands)
    float zero[3] = { 0, 0, 0 };
    place_objects(&tmp, 0, zero);
    AssetMetaList meta = { 0 };
    int tris = 0, verts = 0;
    for (int i = 0; i < tmp.object_count; i++) {
        const Object* o = &tmp.objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0) continue;
        const Mesh* me = &tmp.meshes[o->mesh];
        verts += (int)me->vert_count;
        for (uint32_t f = 0; f < me->face_count; f++) tris += (int)me->face_size[f] - 2;
    }
    asset_meta_add(&meta, "objects", "%d", tmp.object_count);
    asset_meta_add(&meta, "triangles", "%d", tris);
    asset_meta_add(&meta, "vertices", "%d", verts);
    const char* nm = name && name[0] ? name : s->objects[first].name;
    int e = add_scene_asset(db, lib, &tmp, ASSET_TYPE_OBJECT, "scene.tlend", nm, catalog, &meta, err, err_cap);
    scene_clear(&tmp);
    return e;
}

// ---------------------------------------------------------------------------
// Materials
// ---------------------------------------------------------------------------

static bool same_tree(const NodeTree* a, const NodeTree* b) {
    if (!a || !b || a->node_count != b->node_count || a->link_count != b->link_count) return false;
    if (memcmp(a->links, b->links, sizeof a->links[0] * (size_t)a->link_count)) return false;
    for (int i = 0; i < a->node_count; i++) {
        const Node* x = &a->nodes[i];
        const Node* y = &b->nodes[i];
        // node groups: another scene's types, so by role and content
        bool group = node_type_is_shgroup(x->type) && node_type_is_shgroup(y->type) &&
                     shgroup_type_role(x->type) == shgroup_type_role(y->type) &&
                     shgroup_node_key(x->type) == shgroup_node_key(y->type);
        if ((x->type != y->type && !group) || strcmp(x->image, y->image) || memcmp(x->in, y->in, sizeof x->in) ||
            memcmp(x->prop, y->prop, sizeof x->prop) || memcmp(x->value, y->value, sizeof x->value))
            return false;
    }
    return true;
}

// The material of `object` / `slot` set to m (a new slot when the object has none).
static void assign_material(Scene* s, int object, int slot, int m) {
    if (object < 0 || object >= s->object_count) return;
    Object* o = &s->objects[object];
    if (slot >= 0 && slot < TL_MAX_SLOTS) {
        if (slot >= o->slot_count) {
            for (int k = o->slot_count; k <= slot; k++) o->mat_slots[k] = -1;
            o->slot_count = slot + 1;
        }
        o->mat_slots[slot] = m;
        o->active_slot = slot;
    } else {
        object_set_material(o, m);
    }
}

static bool material_apply(AssetApplyCtx* c, AssetApplyResult* r, char* err, size_t err_cap) {
    Scene* s = c->scene;
    int obj = c->object >= 0 ? c->object : s->active;
    if (c->target != ASSET_TARGET_SCENE && c->target != ASSET_TARGET_NODES &&
        (obj < 0 || obj >= s->object_count || !object_has_mesh(&s->objects[obj]))) {
        set_err(err, err_cap, TR("Solte o material sobre uma malha"));
        return false;
    }
    Scene tmp;
    if (!load_asset_scene(c, &tmp, err, err_cap)) return false;
    if (!tmp.material_count) {
        scene_clear(&tmp);
        set_err(err, err_cap, TR("O asset não tem material"));
        return false;
    }
    // Blender's Append (Reuse Data): a material of the scene with the same name and the same nodes is used again
    int m = -1;
    for (int i = 0; i < s->material_count && m < 0; i++) {
        const char* base = s->materials[i].name;
        size_t bn = strlen(tmp.materials[0].name);
        if (!strncmp(base, tmp.materials[0].name, bn) && (base[bn] == '\0' || base[bn] == '.') &&
            same_tree(s->materials[i].tree, tmp.materials[0].tree))
            m = i;
    }
    if (m < 0) {
        IoMergeMap map = { NULL, malloc(sizeof(int) * (size_t)tmp.material_count) };
        if (!map.material_of) {
            scene_clear(&tmp);
            set_err(err, err_cap, TR("Memória insuficiente."));
            return false;
        }
        bool ok = io_scene_merge(s, &tmp, &map);
        m = ok ? map.material_of[0] : -1;
        free(map.material_of);
        if (!ok) {
            scene_clear(&tmp);
            set_err(err, err_cap, TR("Memória insuficiente."));
            return false;
        }
        imagelib_sync(s);
    }
    scene_clear(&tmp);
    r->material = m;
    // On the object it was dropped on (or the active one: the Shader Editor and a double click show its material)
    if (obj >= 0 && obj < s->object_count && object_has_mesh(&s->objects[obj]))
        assign_material(s, obj, c->target == ASSET_TARGET_SLOT ? c->slot : -1, m);
    r->undo_label = N_("Aplicar material");
    return true;
}

static bool material_thumb_scene(const AssetThumbCtx* c, Scene* out, char* err, size_t err_cap) {
    if (!scene_load_file(out, NULL, c->main_file, err, err_cap)) return false;
    resolve_images(out, c->dir);
    if (!out->material_count) {
        set_err(err, err_cap, TR("O asset não tem material"));
        return false;
    }
    int si = scene_add_uv_sphere(out, 48, 24, 1.0f, v3(0, 0, 0));
    if (si < 0) return false;
    object_set_material(&out->objects[si], 0);
    Object* sp = &out->objects[si];
    if (sp->mesh >= 0) mesh_set_smooth(&out->meshes[sp->mesh], true);
    scene_evaluate(out, 0);
    preview_setup(out, PREVIEW_RENDER_PX);
    return true;
}

int asset_capture_material(AssetDB* db, int lib, const Scene* s, int material, const char* catalog, char* err,
                           size_t err_cap) {
    if (material < 0 || material >= s->material_count) {
        set_err(err, err_cap, TR("Nenhum material"));
        return -1;
    }
    Scene tmp;
    scene_init_empty(&tmp);
    if (!scene_reserve_materials(&tmp, 1) || !material_copy(&tmp.materials[0], &s->materials[material])) {
        scene_clear(&tmp);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return -1;
    }
    tmp.material_count = 1;
    material_detach_instance(&tmp.materials[0]); // the asset is a whole material
    if (!shgroups_bring(&tmp, &tmp.materials[0].tree, 1)) {
        scene_clear(&tmp);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return -1;
    }
    if (s->image_count && imagelib_copy(&tmp.images, &tmp.image_count, s->images, s->image_count)) tmp.image_cap = tmp.image_count;
    AssetMetaList meta = { 0 };
    asset_meta_add(&meta, "nodes", "%d", tmp.materials[0].tree ? tmp.materials[0].tree->node_count : 0);
    int e = add_scene_asset(db, lib, &tmp, ASSET_TYPE_MATERIAL, "material.tlend", s->materials[material].name, catalog, &meta,
                            err, err_cap);
    scene_clear(&tmp);
    return e;
}

// ---------------------------------------------------------------------------
// Images
// ---------------------------------------------------------------------------

static int find_input(const NodeDef* d, const char* name) {
    for (int i = 0; d && i < d->nin; i++)
        if (!strcmp(d->in[i].name, name)) return i;
    return -1;
}

// An Image Texture node with the image at (x, y); its index, -1.
static int add_image_node(Scene* s, NodeTree* t, int image, float x, float y) {
    const NodeDef* d = node_def_by_idname("ShaderNodeTexImage");
    if (!d || !t) return -1;
    int n = nodetree_add_node(t, d->type, x, y);
    if (n < 0) return -1;
    imagelib_assign(s, &t->nodes[n], image);
    t->active = n;
    return n;
}

static bool image_apply(AssetApplyCtx* c, AssetApplyResult* r, char* err, size_t err_cap) {
    Scene* s = c->scene;
    bool data = c->entry && strstr(asset_str(c->db, c->entry->tags), "non-color") != NULL;
    int img = imagelib_find(s, c->main_file);
    if (img < 0) img = imagelib_open(s, c->main_file, data ? 1 : 0);
    if (img < 0) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    r->image = img;
    r->undo_label = N_("Adicionar imagem");
    if (c->target == ASSET_TARGET_NODES && c->nodes) {
        add_image_node(s, c->nodes, img, c->node_pos[0], c->node_pos[1]);
        imagelib_sync(s);
        return true;
    }
    int obj = c->object >= 0 ? c->object : (c->target == ASSET_TARGET_SCENE ? -1 : s->active);
    if (obj < 0 || obj >= s->object_count || !object_has_mesh(&s->objects[obj])) return true; // just added to the list
    // On an object: the texture goes to its material's Base Color (a material is made when it has none)
    Object* o = &s->objects[obj];
    int mi = object_active_material(s, o);
    if (mi < 0) {
        mi = scene_add_material(s, leaf_of(c->main_file));
        if (mi < 0) return true;
        o = &s->objects[obj];
        object_set_material(o, mi);
    }
    NodeTree* tree = s->materials[mi].tree;
    int p = nodetree_surface_principled(tree);
    int existing = -1;
    if (p >= 0) {
        int sock = find_input(node_def(tree->nodes[p].type), "Base Color");
        int l = sock >= 0 ? nodetree_input_link(tree, p, sock) : -1;
        if (l >= 0 && tree->nodes[tree->links[l].from].type == node_def_by_idname("ShaderNodeTexImage")->type)
            existing = tree->links[l].from;
        if (existing >= 0) imagelib_assign(s, &tree->nodes[existing], img);
        else {
            int n = add_image_node(s, tree, img, tree->nodes[p].x - 320.0f, tree->nodes[p].y);
            if (n >= 0 && sock >= 0) nodetree_link(tree, n, 0, p, sock);
        }
    }
    r->material = mi;
    r->undo_label = N_("Aplicar textura");
    imagelib_sync(s);
    return true;
}

static uint8_t* decode_image(const char* path, int* w, int* h) {
    size_t n;
    uint8_t* d = read_file(path, &n);
    if (!d) return NULL;
    uint8_t* px = png_decode_rgba(d, n, w, h, NULL, 0);
    if (!px) px = jpeg_decode_rgba(d, n, w, h, NULL, 0);
    free(d);
    return px;
}

static bool image_thumbnail(const AssetThumbCtx* c, uint8_t* rgba, char* err, size_t err_cap) {
    int w, h;
    uint8_t* px = decode_image(c->main_file, &w, &h);
    if (!px) {
        set_err(err, err_cap, TR("Não foi possível ler a imagem"));
        return false;
    }
    asset_thumb_fit(px, w, h, rgba, c->size);
    free(px);
    return true;
}

static void image_describe(const char* path, const uint8_t* data, size_t n, AssetMetaList* out) {
    int w = 0, h = 0;
    uint8_t* px = data ? png_decode_rgba(data, n, &w, &h, NULL, 0) : NULL;
    if (!px && data) px = jpeg_decode_rgba(data, n, &w, &h, NULL, 0);
    if (!px && !data) px = decode_image(path, &w, &h);
    if (px) {
        asset_meta_add(out, "width", "%d", w);
        asset_meta_add(out, "height", "%d", h);
    }
    free(px);
}

int asset_capture_image(AssetDB* db, int lib, const char* path, const char* catalog, char* err, size_t err_cap) {
    const char* paths[1] = { path };
    asset_db_index(db);
    int before = db->entry_count;
    if (asset_import_paths(db, lib, paths, 1, catalog, err, err_cap) <= 0) return -1;
    asset_db_index(db);
    // the newest entry of the library with this source
    for (int i = db->entry_count - 1; i >= 0; i--) {
        int k;
        AssetPack* p = asset_entry_record(db, &db->entries[i], &k);
        if (p && db->entries[i].library == lib && !strcmp(pack_str(p, p->assets[k].source), path)) return i;
    }
    return before < db->entry_count ? db->entry_count - 1 : -1;
}

// ---------------------------------------------------------------------------
// HDRIs (Radiance .hdr; OpenEXR is listed, its pixels can't be read yet)
// ---------------------------------------------------------------------------

float* asset_hdr_decode(const uint8_t* d, size_t n, int* w, int* h) {
    if (n < 11 || (memcmp(d, "#?RADIANCE", 10) && memcmp(d, "#?RGBE", 6))) return NULL;
    size_t at = 0;
    while (at + 1 < n && !(d[at] == '\n' && d[at + 1] == '\n')) at++; // header ends with an empty line
    at += 2;
    char line[128];
    size_t k = 0;
    while (at < n && d[at] != '\n' && k + 1 < sizeof line) line[k++] = (char)d[at++];
    line[k] = '\0';
    at++;
    int H = 0, W = 0;
    if (sscanf(line, "-Y %d +X %d", &H, &W) != 2 || W <= 0 || H <= 0 || W > 32768 || H > 32768) return NULL;
    float* out = malloc(sizeof(float) * 3 * (size_t)W * H);
    uint8_t* row = malloc((size_t)W * 4);
    if (!out || !row) {
        free(out);
        free(row);
        return NULL;
    }
    for (int y = 0; y < H; y++) {
        if (W >= 8 && W < 32768 && at + 4 <= n && d[at] == 2 && d[at + 1] == 2 && ((d[at + 2] << 8) | d[at + 3]) == W) {
            at += 4; // new RLE: each channel apart
            for (int ch = 0; ch < 4; ch++)
                for (int x = 0; x < W;) {
                    if (at >= n) goto bad;
                    int c = d[at++];
                    if (c > 128) {
                        c -= 128;
                        if (at >= n || x + c > W) goto bad;
                        for (int i = 0; i < c; i++) row[(x + i) * 4 + ch] = d[at];
                        at++;
                    } else {
                        if (!c || at + (size_t)c > n || x + c > W) goto bad;
                        for (int i = 0; i < c; i++) row[(x + i) * 4 + ch] = d[at++];
                    }
                    x += c;
                }
        } else {
            if (at + (size_t)W * 4 > n) goto bad;
            memcpy(row, d + at, (size_t)W * 4); // flat
            at += (size_t)W * 4;
        }
        for (int x = 0; x < W; x++) {
            const uint8_t* p = row + x * 4;
            float f = p[3] ? ldexpf(1.0f, p[3] - 136) : 0.0f;
            float* o = out + ((size_t)y * W + x) * 3;
            o[0] = p[0] * f;
            o[1] = p[1] * f;
            o[2] = p[2] * f;
        }
    }
    free(row);
    *w = W;
    *h = H;
    return out;
bad:
    free(row);
    free(out);
    return NULL;
}

static float to_srgb(float v) {
    v = v < 0 ? 0 : v;
    return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
}

// The image's average color weighted by solid angle (an equirectangular map: cos(latitude)).
static void hdr_average(const float* px, int w, int h, float out[3]) {
    double acc[3] = { 0, 0, 0 }, wsum = 0;
    int step = w * h > 1 << 20 ? 4 : 1;
    for (int y = 0; y < h; y += step) {
        double wt = cos(((y + 0.5) / h - 0.5) * 3.14159265358979);
        for (int x = 0; x < w; x += step) {
            const float* p = px + ((size_t)y * w + x) * 3;
            for (int k = 0; k < 3; k++) acc[k] += p[k] * wt;
            wsum += wt;
        }
    }
    for (int k = 0; k < 3; k++) out[k] = wsum > 0 ? (float)(acc[k] / wsum) : 0.0f;
}

static bool hdri_thumbnail(const AssetThumbCtx* c, uint8_t* rgba, char* err, size_t err_cap) {
    size_t n;
    uint8_t* d = read_file(c->main_file, &n);
    int w = 0, h = 0;
    float* px = d ? asset_hdr_decode(d, n, &w, &h) : NULL;
    free(d);
    if (!px) {
        set_err(err, err_cap, TR("Só arquivos Radiance .hdr podem ser lidos"));
        return false;
    }
    float avg[3];
    hdr_average(px, w, h, avg);
    float lum = 0.2126f * avg[0] + 0.7152f * avg[1] + 0.0722f * avg[2];
    float ex = lum > 1e-6f ? 0.3f / lum : 1.0f;
    uint8_t* img = malloc((size_t)w * h * 4);
    if (!img) {
        free(px);
        return false;
    }
    for (size_t i = 0; i < (size_t)w * h; i++)
        for (int k = 0; k < 4; k++) {
            float v = k < 3 ? px[i * 3 + k] * ex : 1.0f;
            if (k < 3) v = to_srgb(v / (1.0f + v));
            img[i * 4 + k] = (uint8_t)(fminf(fmaxf(v, 0.0f), 1.0f) * 255.0f + 0.5f);
        }
    asset_thumb_fit(img, w, h, rgba, c->size);
    free(img);
    free(px);
    return true;
}

static void hdri_describe(const char* path, const uint8_t* data, size_t n, AssetMetaList* out) {
    (void)path;
    if (!data || n < 11 || (memcmp(data, "#?RADIANCE", 10) && memcmp(data, "#?RGBE", 6))) return;
    const char* p = memchr(data, '\n', n);
    for (size_t at = 0; p && at + 3 < n; at++) // the resolution line after the header's empty line
        if (data[at] == '\n' && data[at + 1] == '\n') {
            int H = 0, W = 0;
            char line[64];
            size_t k = 0;
            for (size_t i = at + 2; i < n && data[i] != '\n' && k + 1 < sizeof line; i++) line[k++] = (char)data[i];
            line[k] = '\0';
            if (sscanf(line, "-Y %d +X %d", &H, &W) == 2) {
                asset_meta_add(out, "width", "%d", W);
                asset_meta_add(out, "height", "%d", H);
            }
            break;
        }
}

static bool hdri_apply(AssetApplyCtx* c, AssetApplyResult* r, char* err, size_t err_cap) {
    size_t n;
    uint8_t* d = read_file(c->main_file, &n);
    int w = 0, h = 0;
    float* px = d ? asset_hdr_decode(d, n, &w, &h) : NULL;
    free(d);
    if (!px) {
        set_err(err, err_cap, TR("Só arquivos Radiance .hdr podem ser lidos"));
        return false;
    }
    // Tlender's world is one color: the HDRI's average radiance (lighting stays the same on average)
    float avg[3];
    hdr_average(px, w, h, avg);
    free(px);
    float m = fmaxf(avg[0], fmaxf(avg[1], avg[2]));
    float strength = m > 1.0f ? m : 1.0f;
    for (int k = 0; k < 3; k++) c->scene->render.world_color[k] = avg[k] / strength;
    c->scene->render.world_strength = strength;
    r->undo_label = N_("Mundo a partir do HDRI");
    return true;
}

// ---------------------------------------------------------------------------
// Actions and poses
// ---------------------------------------------------------------------------

int asset_capture_action(AssetDB* db, int lib, const Scene* s, int action, bool as_pose, const char* catalog, char* err,
                         size_t err_cap) {
    const Action* a = scene_action_c(s, action);
    if (!a) {
        set_err(err, err_cap, TR("Nenhuma action"));
        return -1;
    }
    Scene tmp;
    scene_init_empty(&tmp);
    int slot = scene_add_action(&tmp, a->name);
    if (slot < 0) {
        scene_clear(&tmp);
        return -1;
    }
    action_free(&tmp.actions[slot]);
    if (!action_copy(&tmp.actions[slot], a)) {
        scene_clear(&tmp);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return -1;
    }
    tmp.actions[slot].is_pose = as_pose || a->is_pose;
    AssetMetaList meta = { 0 };
    asset_meta_add(&meta, "curves", "%d", a->curve_count);
    int e = add_scene_asset(db, lib, &tmp, tmp.actions[slot].is_pose ? ASSET_TYPE_POSE : ASSET_TYPE_ACTION, "action.tlend",
                            a->name, catalog, &meta, err, err_cap);
    scene_clear(&tmp);
    return e;
}

int asset_capture_pose(AssetDB* db, int lib, const Scene* s, int object, const char* name, const char* catalog, char* err,
                       size_t err_cap) {
    const Object* o = object >= 0 && object < s->object_count ? &s->objects[object] : NULL;
    const Armature* a = o ? object_armature_c(s, o) : NULL;
    if (!a) {
        set_err(err, err_cap, TR("Escolha uma armature"));
        return -1;
    }
    Scene tmp;
    scene_init_empty(&tmp);
    int slot = scene_add_action(&tmp, name && name[0] ? name : "Pose");
    if (slot < 0) {
        scene_clear(&tmp);
        return -1;
    }
    Action* act = &tmp.actions[slot];
    act->is_pose = true;
    bool any_sel = armature_selected_count(a) > 0;
    for (int b = 0; b < a->bone_count; b++) { // as the pose library stores a pose (app_pose_library_add)
        const Bone* bone = &a->bones[b];
        if (any_sel && !bone->select) continue;
        const float v[10] = { bone->loc.x,   bone->loc.y,   bone->loc.z,   bone->quat[1], bone->quat[2],
                              bone->quat[3], bone->scale.x, bone->scale.y, bone->scale.z, bone->quat[0] };
        for (int ch = 0; ch < 10; ch++) {
            FCurve* c = action_ensure_curve(act, bone->name, ch, NULL);
            if (c) fcurve_insert(c, 1.0f, v[ch]);
        }
    }
    AssetMetaList meta = { 0 };
    asset_meta_add(&meta, "bones", "%d", any_sel ? armature_selected_count(a) : a->bone_count);
    int e = add_scene_asset(db, lib, &tmp, ASSET_TYPE_POSE, "action.tlend", act->name, catalog, &meta, err, err_cap);
    scene_clear(&tmp);
    return e;
}

// The action of the asset added to the scene (a pose's is not kept). Returns its slot, -1.
static int load_action(AssetApplyCtx* c, Scene* tmp, char* err, size_t err_cap) {
    if (!load_asset_scene(c, tmp, err, err_cap)) return -1;
    for (int i = 0; i < tmp->action_cap; i++)
        if (tmp->actions[i].used) return i;
    scene_clear(tmp);
    set_err(err, err_cap, TR("O asset não tem action"));
    return -1;
}

static int target_object(const AssetApplyCtx* c) {
    int obj = c->object >= 0 ? c->object : c->scene->active;
    return obj >= 0 && obj < c->scene->object_count ? obj : -1;
}

static bool action_apply(AssetApplyCtx* c, AssetApplyResult* r, char* err, size_t err_cap) {
    int obj = target_object(c);
    if (obj < 0) {
        set_err(err, err_cap, TR("Escolha um objeto para receber a action"));
        return false;
    }
    Scene tmp;
    int ai = load_action(c, &tmp, err, err_cap);
    if (ai < 0) return false;
    Scene* s = c->scene;
    int slot = scene_add_action(s, tmp.actions[ai].name);
    bool ok = slot >= 0;
    if (ok) {
        char name[TL_ACTION_NAME_LEN];
        snprintf(name, sizeof name, "%s", s->actions[slot].name); // the unique name
        action_free(&s->actions[slot]);
        ok = action_copy(&s->actions[slot], &tmp.actions[ai]);
        snprintf(s->actions[slot].name, sizeof s->actions[slot].name, "%s", name);
        s->actions[slot].used = true;
    }
    scene_clear(&tmp);
    if (!ok) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    s->objects[obj].layer_action[0] = slot;
    r->action = slot;
    r->undo_label = N_("Aplicar action");
    return true;
}

static bool pose_apply(AssetApplyCtx* c, AssetApplyResult* r, char* err, size_t err_cap) {
    int obj = target_object(c);
    Scene* s = c->scene;
    Armature* a = obj >= 0 ? object_armature(s, &s->objects[obj]) : NULL;
    if (!a) {
        set_err(err, err_cap, TR("Solte a pose sobre uma armature"));
        return false;
    }
    Scene tmp;
    int ai = load_action(c, &tmp, err, err_cap);
    if (ai < 0) return false;
    const Action* act = &tmp.actions[ai];
    bool any_sel = armature_selected_count(a) > 0;
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) { // as app_pose_library_apply (blend 1)
        Bone* bone = &a->bones[b];
        if (any_sel && !bone->select) continue;
        float v[10] = { bone->loc.x,   bone->loc.y,   bone->loc.z,   bone->quat[1], bone->quat[2],
                        bone->quat[3], bone->scale.x, bone->scale.y, bone->scale.z, bone->quat[0] };
        bool found = false;
        for (int ch = 0; ch < 10; ch++) {
            const FCurve* fc = action_find_curve_c(act, bone->name, ch, NULL);
            if (!fc || !fc->count) continue;
            v[ch] = fcurve_eval(fc, fc->keys[0].frame);
            found = true;
        }
        if (!found) continue;
        bone->loc = v3(v[0], v[1], v[2]);
        bone->scale = v3(v[6], v[7], v[8]);
        float q[4] = { v[9], v[3], v[4], v[5] };
        quat_normalize(q);
        memcpy(bone->quat, q, sizeof q);
        n++;
    }
    scene_clear(&tmp);
    if (!n) {
        set_err(err, err_cap, TR("A pose não tem ossos desta armature"));
        return false;
    }
    armature_update(a);
    scene_update_world(s);
    r->undo_label = N_("Aplicar pose");
    return true;
}

// ---------------------------------------------------------------------------
// Model files (the importers)
// ---------------------------------------------------------------------------

static bool import_model(Scene* s, const char* path, char* err, size_t err_cap) {
    char ext[16];
    asset_path_ext(path, ext, sizeof ext);
    if (!strcmp(ext, "blend")) {
        BlendImportOptions o;
        blend_import_options_default(&o);
        o.append = true;
        BlendImport imp;
        memset(&imp, 0, sizeof imp);
        bool ok = blend_import_file(s, path, &o, &imp, err, err_cap);
        blend_import_free(&imp);
        return ok;
    }
    if (!strcmp(ext, "tlend")) {
        Scene tmp;
        if (!scene_load_file(&tmp, NULL, path, err, err_cap)) return false;
        IoImportOptions o;
        io_import_options_default(&o);
        return io_import_finish(s, &tmp, &o, NULL, err, err_cap);
    }
    const IoFormat* f = io_format_for_path(path);
    if (!f || !f->import_file) {
        set_err(err, err_cap, TR("Formato sem importador"));
        return false;
    }
    IoImportOptions o;
    io_format_defaults(f, &o, NULL);
    o.select_imported = true;
    return f->import_file(s, path, &o, NULL, err, err_cap);
}

static bool model_apply(AssetApplyCtx* c, AssetApplyResult* r, char* err, size_t err_cap) {
    int first = c->scene->object_count;
    if (!import_model(c->scene, c->main_file, err, err_cap)) return false;
    if (c->has_location) place_objects(c->scene, first, c->location);
    r->objects_added = c->scene->object_count - first;
    r->undo_label = N_("Importar asset");
    return true;
}

static bool model_thumb_scene(const AssetThumbCtx* c, Scene* out, char* err, size_t err_cap) {
    scene_init_empty(out);
    if (!import_model(out, c->main_file, err, err_cap)) {
        scene_clear(out);
        return false;
    }
    for (int i = 0; i < out->object_count; i++)
        if (out->objects[i].type == OBJ_CAMERA || out->objects[i].type == OBJ_LIGHT) out->objects[i].visible = false;
    scene_evaluate(out, 0);
    preview_setup(out, PREVIEW_RENDER_PX);
    return true;
}

// The files a .gltf or an .obj needs beside it: the "uri" of buffers and images (not data: URIs), the .mtl files and
// the maps they name.
static int add_unique(char (*out)[ASSET_MAIN_FILE_LEN], int n, int cap, const char* s, size_t len) {
    if (!len || len >= ASSET_MAIN_FILE_LEN || n >= cap) return n;
    char v[ASSET_MAIN_FILE_LEN];
    memcpy(v, s, len);
    v[len] = '\0';
    if (strstr(v, "..") || v[0] == '/' || strchr(v, ':') || !strncmp(v, "data:", 5)) return n;
    for (int i = 0; i < n; i++)
        if (!strcmp(out[i], v)) return n;
    memcpy(out[n], v, len + 1);
    return n + 1;
}

static int model_companions(const char* path, char (*out)[ASSET_MAIN_FILE_LEN], int cap) {
    char ext[16];
    asset_path_ext(path, ext, sizeof ext);
    size_t n;
    int count = 0;
    if (!strcmp(ext, "gltf")) {
        uint8_t* d = read_file(path, &n);
        if (!d) return 0;
        const char* s = (const char*)d;
        for (size_t i = 0; i + 6 < n && count < cap; i++) {
            if (memcmp(s + i, "\"uri\"", 5)) continue;
            size_t j = i + 5;
            while (j < n && (s[j] == ' ' || s[j] == ':' || s[j] == '\t')) j++;
            if (j >= n || s[j] != '"') continue;
            size_t k = ++j;
            while (k < n && s[k] != '"') k++;
            count = add_unique(out, count, cap, s + j, k - j);
            i = k;
        }
        free(d);
        return count;
    }
    if (strcmp(ext, "obj")) return 0;
    uint8_t* d = read_file(path, &n);
    if (!d) return 0;
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    char* sl = strrchr(dir, '/');
    char* bs = strrchr(dir, '\\');
    if (bs > sl) sl = bs;
    if (sl) *sl = '\0';
    // mtllib lines, then the maps of each .mtl (the file name is the line's last word)
    for (size_t i = 0; i < n && count < cap;) {
        size_t e = i;
        while (e < n && d[e] != '\n' && d[e] != '\r') e++;
        if (e - i > 7 && !memcmp(d + i, "mtllib ", 7)) {
            size_t a = i + 7, b = e;
            while (b > a && (d[b - 1] == ' ' || d[b - 1] == '\t')) b--;
            int before = count;
            count = add_unique(out, count, cap, (const char*)d + a, b - a);
            if (count > before) {
                char mp[1300];
                snprintf(mp, sizeof mp, "%s/%s", sl ? dir : ".", out[count - 1]);
                size_t mn;
                uint8_t* m = read_file(mp, &mn);
                for (size_t p = 0; m && p < mn && count < cap;) {
                    size_t q = p;
                    while (q < mn && m[q] != '\n' && m[q] != '\r') q++;
                    while (p < q && (m[p] == ' ' || m[p] == '\t')) p++;
                    if ((q - p > 4 && !memcmp(m + p, "map_", 4)) || (q - p > 5 && (!memcmp(m + p, "bump ", 5) || !memcmp(m + p, "norm ", 5)))) {
                        size_t b2 = q;
                        while (b2 > p && (m[b2 - 1] == ' ' || m[b2 - 1] == '\t')) b2--;
                        size_t a2 = b2;
                        while (a2 > p && m[a2 - 1] != ' ' && m[a2 - 1] != '\t') a2--;
                        count = add_unique(out, count, cap, (const char*)m + a2, b2 - a2);
                    }
                    p = q + 1;
                }
                free(m);
            }
        }
        i = e + 1;
    }
    free(d);
    return count;
}

// ---------------------------------------------------------------------------
// Registration
// ---------------------------------------------------------------------------

void asset_types_register_builtin(void) {
    // The Shelf categories (Substance Painter's shelf order; the texturing module fills the ones Tlender's types don't)
    asset_category_register("materials", N_("Materiais"), ICON_MATERIAL);
    asset_category_register("smart-materials", N_("Materiais inteligentes"), ICON_MATERIAL);
    asset_category_register("smart-masks", N_("Máscaras inteligentes"), ICON_PALETTE);
    asset_category_register("brushes", N_("Pincéis"), ICON_BRUSH);
    asset_category_register("alphas", N_("Alphas"), ICON_SC_DRAW);
    asset_category_register("textures", N_("Texturas"), ICON_EDITOR_IMAGE);
    asset_category_register("procedurals", N_("Procedurais"), ICON_GRID);
    asset_category_register("filters", N_("Filtros"), ICON_MODIFIER);
    asset_category_register("environments", N_("Ambientes"), ICON_WORLD);
    asset_category_register("models", N_("Modelos"), ICON_MESH);
    asset_category_register("animation", N_("Animação"), ICON_POSE);

    AssetType t;
    memset(&t, 0, sizeof t);
    snprintf(t.id, sizeof t.id, "%s", ASSET_TYPE_OBJECT);
    t.name = N_("Objeto");
    t.category = "models";
    t.icon = ICON_OBJECT;
    t.color = 0xFFE09040u; // Unreal: static meshes are cyan-blue (ABGR here)
    t.extensions = "tlend";
    t.flags = ASSET_TYPE_DROP_VIEWPORT;
    t.apply = object_apply;
    t.thumb_scene = object_thumb_scene;
    asset_type_register(&t);

    memset(&t, 0, sizeof t);
    snprintf(t.id, sizeof t.id, "%s", ASSET_TYPE_MATERIAL);
    t.name = N_("Material");
    t.category = "materials";
    t.icon = ICON_MATERIAL;
    t.color = 0xFF40C060u; // Unreal: materials are green
    t.flags = ASSET_TYPE_DROP_OBJECT | ASSET_TYPE_DROP_SLOT | ASSET_TYPE_DROP_NODES;
    t.apply = material_apply;
    t.thumb_scene = material_thumb_scene;
    asset_type_register(&t);

    memset(&t, 0, sizeof t);
    snprintf(t.id, sizeof t.id, "%s", ASSET_TYPE_IMAGE);
    t.name = N_("Textura");
    t.category = "textures";
    t.icon = ICON_EDITOR_IMAGE;
    t.color = 0xFF4040D0u; // Unreal: textures are red
    t.extensions = "png;jpg;jpeg";
    t.flags = ASSET_TYPE_DROP_OBJECT | ASSET_TYPE_DROP_NODES | ASSET_TYPE_THUMB_THREAD;
    t.apply = image_apply;
    t.thumbnail = image_thumbnail;
    t.describe = image_describe;
    asset_type_register(&t);

    memset(&t, 0, sizeof t);
    snprintf(t.id, sizeof t.id, "%s", ASSET_TYPE_HDRI);
    t.name = N_("HDRI");
    t.category = "environments";
    t.icon = ICON_WORLD;
    t.color = 0xFF30A0E0u;
    t.extensions = "hdr;exr";
    t.flags = ASSET_TYPE_DROP_VIEWPORT | ASSET_TYPE_THUMB_THREAD;
    t.apply = hdri_apply;
    t.thumbnail = hdri_thumbnail;
    t.describe = hdri_describe;
    asset_type_register(&t);

    memset(&t, 0, sizeof t);
    snprintf(t.id, sizeof t.id, "%s", ASSET_TYPE_ACTION);
    t.name = N_("Action");
    t.category = "animation";
    t.icon = ICON_EDITOR_DOPESHEET;
    t.color = 0xFF2080F0u;
    t.flags = ASSET_TYPE_DROP_OBJECT;
    t.apply = action_apply;
    asset_type_register(&t);

    memset(&t, 0, sizeof t);
    snprintf(t.id, sizeof t.id, "%s", ASSET_TYPE_POSE);
    t.name = N_("Pose");
    t.category = "animation";
    t.icon = ICON_POSE;
    t.color = 0xFFD06AB0u;
    t.flags = ASSET_TYPE_DROP_OBJECT;
    t.apply = pose_apply;
    asset_type_register(&t);

    memset(&t, 0, sizeof t);
    snprintf(t.id, sizeof t.id, "%s", ASSET_TYPE_MODEL);
    t.name = N_("Modelo 3D");
    t.category = "models";
    t.icon = ICON_MESH;
    t.color = 0xFFC08030u;
    t.extensions = "blend;fbx;glb;gltf;usd;usda;usdc;usdz;abc;obj;ply;stl";
    t.flags = ASSET_TYPE_DROP_VIEWPORT;
    t.apply = model_apply;
    t.thumb_scene = model_thumb_scene;
    t.companions = model_companions;
    asset_type_register(&t);
}
