// Pipeline: links between .tlend files by department (pipeline.h). The file side (block "pipeline", stubs) is in
// pipeline_io.c, the meshes' transfer and proxies in pipeline_transfer.c.
#include "pipeline.h"
#include "shgroup.h"

#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "clipboard.h"
#include "fileio.h"
#include "i18n.h"
#include "io_common.h"
#include "material.h"
#include "platform.h"
#include "platform_files.h"
#include "rig.h"
#include "scene.h"
#include "shapekey.h"
#include "tasks.h"

// ---------------------------------------------------------------------------
// Roles and categories
// ---------------------------------------------------------------------------

#define B(c) PIPE_BIT(PIPE_CAT_##c)

const char* pipe_role_name(int role) {
    static const char* names[PIPE_ROLE_COUNT] = { N_("Geral"), N_("Modelagem"), N_("Texturização"), N_("Rigging"),
                                                  N_("Animação"), N_("FX e simulação"), N_("Iluminação"), N_("Render e composição") };
    return role >= 0 && role < PIPE_ROLE_COUNT ? names[role] : names[0];
}

const char* pipe_role_label(int role) {
    static const char* names[PIPE_ROLE_COUNT] = { N_("Arquivo"), N_("Modelo"), N_("Textura"), N_("Rig"),
                                                  N_("Animação"), N_("FX"), N_("Lighting"), N_("Render") };
    return role >= 0 && role < PIPE_ROLE_COUNT ? names[role] : names[0];
}

const char* pipe_cat_name(int cat) {
    static const char* names[PIPE_CAT_COUNT] = { N_("Transformação"), N_("Visibilidade"), N_("Parentesco"), N_("Pose"),
                                                 N_("Animação"), N_("Propriedades do rig"), N_("Materiais"), N_("UVs"),
                                                 N_("Pesos"), N_("Shape keys"), N_("Geometria"), N_("Modificadores"),
                                                 N_("Física"), N_("Luz"), N_("Câmera") };
    return cat >= 0 && cat < PIPE_CAT_COUNT ? names[cat] : "";
}

const char* pipe_status_name(int status) {
    static const char* names[PIPE_STATUS_COUNT] = { N_("Atualizado"), N_("Desatualizado"), N_("Conflito"),
                                                    N_("Arquivo não encontrado"), N_("Erro") };
    return status >= 0 && status < PIPE_STATUS_COUNT ? names[status] : names[0];
}

uint32_t pipe_role_allow(int dep) {
    switch (dep) {
    case PIPE_ROLE_MODEL: return B(GEOMETRY) | B(UV) | B(MATERIALS) | B(TRANSFORM) | B(VISIBILITY) | B(MODIFIERS) | B(RELATIONS);
    case PIPE_ROLE_TEXTURE: return B(UV) | B(MATERIALS) | B(VISIBILITY);
    case PIPE_ROLE_RIG: return B(WEIGHTS) | B(SHAPEKEYS) | B(MODIFIERS) | B(PROPS) | B(TRANSFORM) | B(VISIBILITY) | B(RELATIONS) | B(POSE);
    case PIPE_ROLE_ANIM: return B(TRANSFORM) | B(POSE) | B(ANIM) | B(PROPS) | B(VISIBILITY);
    case PIPE_ROLE_FX: return B(MODIFIERS) | B(PHYSICS) | B(VISIBILITY);
    case PIPE_ROLE_LIGHTING: return B(MATERIALS) | B(LIGHT) | B(CAMERA) | B(VISIBILITY);
    case PIPE_ROLE_RENDER: return B(MATERIALS) | B(LIGHT) | B(CAMERA) | B(VISIBILITY) | B(MODIFIERS);
    default: return PIPE_ALL;
    }
}

uint32_t pipe_role_provides(int role) {
    switch (role) {
    case PIPE_ROLE_MODEL: return B(GEOMETRY) | B(UV) | B(MATERIALS);
    case PIPE_ROLE_TEXTURE: return B(UV) | B(MATERIALS);
    case PIPE_ROLE_RIG: return B(WEIGHTS) | B(SHAPEKEYS) | B(PROPS);
    case PIPE_ROLE_ANIM: return B(TRANSFORM) | B(POSE) | B(ANIM) | B(PROPS);
    case PIPE_ROLE_FX: return B(PHYSICS);
    case PIPE_ROLE_LIGHTING: return B(LIGHT) | B(CAMERA) | B(MATERIALS);
    case PIPE_ROLE_RENDER: return B(CAMERA) | B(MATERIALS);
    default: return B(TRANSFORM) | B(MATERIALS) | B(UV);
    }
}

int pipe_role_stage(int role) {
    static const int stage[PIPE_ROLE_COUNT] = { -1, 0, 1, 1, 2, 3, 4, 5 };
    return role >= 0 && role < PIPE_ROLE_COUNT ? stage[role] : -1;
}

// ---------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------

PipelineData* scene_pipeline(Scene* s) {
    if (!s->pipe) {
        s->pipe = calloc(1, sizeof *s->pipe);
        if (s->pipe) s->pipe->allow = PIPE_ALL;
    }
    return s->pipe;
}

void pipeline_free(PipelineData* p) {
    if (!p) return;
    free(p->libs);
    free(p->items);
    free(p);
}

PipelineData* pipeline_copy(const PipelineData* p) {
    if (!p) return NULL;
    PipelineData* c = malloc(sizeof *c);
    if (!c) return NULL;
    *c = *p;
    c->libs = p->lib_count ? malloc(sizeof *c->libs * (size_t)p->lib_count) : NULL;
    c->items = p->item_count ? malloc(sizeof *c->items * (size_t)p->item_count) : NULL;
    if ((p->lib_count && !c->libs) || (p->item_count && !c->items)) {
        free(c->libs);
        free(c->items);
        free(c);
        return NULL;
    }
    if (p->lib_count) memcpy(c->libs, p->libs, sizeof *c->libs * (size_t)p->lib_count);
    if (p->item_count) memcpy(c->items, p->items, sizeof *c->items * (size_t)p->item_count);
    c->lib_cap = p->lib_count;
    c->item_cap = p->item_count;
    return c;
}

void pipeline_set_department(Scene* s, int role) {
    PipelineData* p = scene_pipeline(s);
    if (!p) return;
    p->department = role >= 0 && role < PIPE_ROLE_COUNT ? role : 0;
    p->allow = pipe_role_allow(p->department);
    p->revision++;
}

uint32_t pipeline_allowed(const Scene* s) { return s->pipe ? s->pipe->allow : PIPE_ALL; }

static int find_item(const PipelineData* p, int kind, const char* name) {
    if (!p) return -1;
    for (int i = 0; i < p->item_count; i++)
        if (p->items[i].kind == kind && strcmp(p->items[i].name, name) == 0) return i;
    return -1;
}

static int find_item_lib(const PipelineData* p, int kind, int lib, const char* lib_name) {
    if (!p) return -1;
    for (int i = 0; i < p->item_count; i++)
        if (p->items[i].kind == kind && p->items[i].lib == lib && strcmp(p->items[i].lib_name, lib_name) == 0) return i;
    return -1;
}

int pipeline_object_item(const Scene* s, int object) {
    if (!s->pipe || object < 0 || object >= s->object_count) return -1;
    return find_item(s->pipe, PIPE_ITEM_OBJECT, s->objects[object].name);
}

int pipeline_object_lib(const Scene* s, int object) {
    int it = pipeline_object_item(s, object);
    return it >= 0 ? s->pipe->items[it].lib : -1;
}

bool pipeline_can_edit(const Scene* s, int object, int cat) {
    if (pipeline_object_item(s, object) < 0) return true;
    return (pipeline_allowed(s) & PIPE_BIT(cat)) != 0;
}

void pipeline_object_renamed(Scene* s, const char* old_name, const char* new_name) {
    if (!s->pipe) return;
    int it = find_item(s->pipe, PIPE_ITEM_OBJECT, old_name);
    if (it >= 0) snprintf(s->pipe->items[it].name, sizeof s->pipe->items[it].name, "%s", new_name);
}

static PipeItem* add_item(PipelineData* p, int kind, int lib, const char* name, const char* lib_name) {
    if (p->item_count == p->item_cap) {
        int cap = p->item_cap ? p->item_cap * 2 : 64;
        PipeItem* n = realloc(p->items, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        p->items = n;
        p->item_cap = cap;
    }
    PipeItem* it = &p->items[p->item_count++];
    memset(it, 0, sizeof *it);
    it->kind = (uint8_t)kind;
    it->lib = lib;
    snprintf(it->name, sizeof it->name, "%s", name);
    snprintf(it->lib_name, sizeof it->lib_name, "%s", lib_name);
    return it;
}

// ---------------------------------------------------------------------------
// Hashes of the library's state
// ---------------------------------------------------------------------------

#define H0 0xcbf29ce484222325ULL

static uint64_t hb(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) { // words first (the meshes' arrays are large)
        uint64_t w;
        memcpy(&w, b + i, 8);
        h = (h ^ w) * 0x100000001b3ULL;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ b[i]) * 0x100000001b3ULL;
    return h;
}
static uint64_t hs(uint64_t h, const char* s) { return hb(h, s, strlen(s) + 1); }
static uint64_t hi(uint64_t h, int64_t v) { return hb(h, &v, sizeof v); }
static uint64_t hf(uint64_t h, float v) { return hb(h, &v, sizeof v); }

static uint64_t hash_tree(uint64_t h, const NodeTree* t) {
    if (!t) return hi(h, -1);
    h = hi(h, t->node_count);
    for (int i = 0; i < t->node_count; i++) { // positions and selection aren't content
        Node n = t->nodes[i];
        n.x = n.y = 0.0f;
        n.selected = false;
        n.panels_open = 0;
        // a node group's type holds the process's uid: this hash is saved, so only its role (the content: below)
        if (node_type_is_shgroup(n.type)) n.type = SHG_NODE_FIRST + shgroup_type_role(n.type);
        h = hb(h, &n, sizeof n);
    }
    h = hi(h, t->link_count);
    h = hb(h, t->links, sizeof *t->links * (size_t)t->link_count);
    uint64_t groups = shgroup_tree_key(t); // 0 without node groups: the hash as it was
    return groups ? hi(h, (int64_t)groups) : h;
}

uint64_t pipe_material_hash(const Material* m) { return hash_tree(H0, m->tree); }

uint64_t pipe_action_hash(const Action* a) {
    uint64_t h = hi(H0, a->curve_count);
    for (int c = 0; c < a->curve_count; c++) {
        const FCurve* f = &a->curves[c];
        h = hs(hs(hi(h, f->channel), f->bone), f->prop);
        h = hi(hi(hi(h, f->pre), f->post), f->mute);
        h = hf(hf(h, f->noise_strength), f->noise_scale);
        for (int k = 0; k < f->count; k++) {
            BezKey key = f->keys[k];
            key.select = 0;
            h = hb(h, &key, sizeof key);
        }
    }
    h = hi(hi(h, a->manual_range), a->cyclic);
    return hf(hf(h, a->range_start), a->range_end);
}

static const char* obj_name_at(const Scene* s, int i) { return i >= 0 && i < s->object_count ? s->objects[i].name : ""; }
static const char* mat_name_at(const Scene* s, int i) { return i >= 0 && i < s->material_count ? s->materials[i].name : ""; }
static const char* act_name_at(const Scene* s, int i) {
    const Action* a = scene_action_c(s, i);
    return a ? a->name : "";
}

static const Mesh* obj_mesh_c(const Scene* s, const Object* o) {
    return o->type == OBJ_MESH && o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].used ? &s->meshes[o->mesh] : NULL;
}
static Mesh* obj_mesh(Scene* s, const Object* o) { return (Mesh*)obj_mesh_c(s, o); }

// The modifiers of an object with every object index made a place in a name table (stable across reloads, which move
// indices): table[0] is the owner. Uses mods_objects_removed on a scene holding only the copies.
typedef struct ModCap {
    Modifier* items;
    int n;
    char (*names)[TL_NAME_LEN];
    int name_n;
} ModCap;

static void modcap_free(ModCap* m) {
    free(m->items);
    free(m->names);
    memset(m, 0, sizeof *m);
}

static int name_slot(ModCap* m, const char* name, int cap) {
    for (int i = 0; i < m->name_n; i++)
        if (strcmp(m->names[i], name) == 0) return i;
    if (m->name_n >= cap) return -1;
    snprintf(m->names[m->name_n], TL_NAME_LEN, "%s", name);
    return m->name_n++;
}

static bool modcap_take(const Scene* s, int oi, ModCap* m) {
    memset(m, 0, sizeof *m);
    int idx[64];
    int n = mods_of_object(s, oi, idx, 64);
    m->items = malloc(sizeof *m->items * (size_t)(n + 1));
    m->names = malloc(sizeof *m->names * (size_t)(n * 4 + 1));
    int* remap = malloc(sizeof *remap * (size_t)(s->object_count + 1));
    if (!m->items || !m->names || !remap) {
        free(remap);
        modcap_free(m);
        return false;
    }
    for (int i = 0; i < s->object_count; i++) remap[i] = -1;
    remap[oi] = name_slot(m, s->objects[oi].name, n * 4 + 1);
    for (int k = 0; k < n; k++) {
        m->items[k] = s->mods.items[idx[k]];
        int refs[4];
        int nr = modifier_refs(&m->items[k], refs);
        for (int r = 0; r < nr; r++)
            if (refs[r] >= 0 && refs[r] < s->object_count && remap[refs[r]] < 0)
                remap[refs[r]] = name_slot(m, s->objects[refs[r]].name, n * 4 + 1);
    }
    Scene tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.mods.items = m->items;
    tmp.mods.count = tmp.mods.cap = n;
    mods_objects_removed(&tmp, remap, s->object_count);
    m->n = tmp.mods.count;
    free(remap);
    return true;
}

// The captured modifiers become the object's stack (its own removed first), names back to indices.
static void modcap_restore(Scene* s, int oi, const ModCap* m) {
    int idx[64];
    int n = mods_of_object(s, oi, idx, 64);
    for (int k = n - 1; k >= 0; k--) mods_remove(s, idx[k]);
    if (!m->n) return;
    int* remap = malloc(sizeof *remap * (size_t)(m->name_n + 1));
    Modifier* copy = malloc(sizeof *copy * (size_t)m->n);
    if (!remap || !copy || (s->mods.count + m->n > s->mods.cap && !(s->mods.cap = s->mods.count + m->n, 1))) {
        free(remap);
        free(copy);
        return;
    }
    Modifier* grown = realloc(s->mods.items, sizeof *grown * (size_t)(s->mods.count + m->n));
    if (!grown) {
        free(remap);
        free(copy);
        return;
    }
    s->mods.items = grown;
    s->mods.cap = s->mods.count + m->n;
    for (int i = 0; i < m->name_n; i++) {
        remap[i] = -1;
        for (int k = 0; k < s->object_count && remap[i] < 0; k++)
            if (strcmp(s->objects[k].name, m->names[i]) == 0) remap[i] = k;
    }
    remap[0] = oi;
    memcpy(copy, m->items, sizeof *copy * (size_t)m->n);
    Scene tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.mods.items = copy;
    tmp.mods.count = tmp.mods.cap = m->n;
    mods_objects_removed(&tmp, remap, m->name_n);
    for (int k = 0; k < tmp.mods.count; k++) s->mods.items[s->mods.count++] = copy[k];
    mods_touch(s);
    free(remap);
    free(copy);
}

static uint64_t hash_mesh_uv(const Mesh* m) {
    uint64_t h = hi(H0, m->no_uv);
    if (m->uv) h = hb(h, m->uv, sizeof *m->uv * m->loop_count);
    if (m->eflag)
        for (uint32_t e = 0; e < m->edge_count; e++)
            if (m->eflag[e] & MESH_EDGE_SEAM) h = hb(h, m->edges[e], sizeof m->edges[e]);
    return h;
}

static uint64_t hash_mesh_weights(const Mesh* m) {
    uint64_t h = hi(H0, m->vgroup_count);
    for (int g = 0; g < m->vgroup_count; g++) {
        h = hs(h, m->vgroups[g].name);
        h = hb(h, m->vgroups[g].w, sizeof(float) * m->vert_count);
    }
    return h;
}

static uint64_t hash_mesh_shapes(const Mesh* m) {
    if (!m->sk) return hi(H0, 0);
    uint64_t h = hi(hi(H0, m->sk->count), m->sk->use_relative);
    for (int k = 0; k < m->sk->count; k++) {
        const ShapeKey* key = &m->sk->keys[k];
        h = hs(hs(hi(h, key->relative), key->name), key->vgroup);
        h = hf(hf(h, key->slider_min), key->slider_max);
        h = hi(h, key->n);
        h = hb(h, key->vi, sizeof *key->vi * key->n);
        h = hb(h, key->d, sizeof *key->d * key->n);
    }
    return h;
}

static uint64_t hash_mesh_geometry(const Mesh* m) {
    uint64_t h = hi(hi(H0, m->vert_count), m->face_count);
    h = hb(h, m->co, sizeof *m->co * m->vert_count);
    h = hb(h, m->face_size, sizeof *m->face_size * m->face_count);
    return hb(h, m->loops, sizeof *m->loops * m->loop_count);
}

static uint64_t extra_hash(const Scene* s, int oi, int which);
uint64_t pipeline_hash_category(const Scene* s, int oi, int cat) {
    if (oi < 0 || oi >= s->object_count) return 0;
    const Object* o = &s->objects[oi];
    const Mesh* m = obj_mesh_c(s, o);
    uint64_t h = hi(H0, cat);
    switch (cat) {
    case PIPE_CAT_TRANSFORM: return hb(hb(hb(h, &o->loc, sizeof o->loc), &o->rot, sizeof o->rot), &o->scale, sizeof o->scale);
    case PIPE_CAT_VISIBILITY: return hi(hi(h, o->hide), o->hide_render);
    case PIPE_CAT_RELATIONS:
        h = hs(h, o->parent >= 0 ? obj_name_at(s, o->parent) : "");
        if (o->parent < 0) return h;
        h = hs(hi(h, o->parent_type), o->parent_type == PARENT_BONE ? o->parent_bone : "");
        return hb(h, &o->parent_inv, sizeof o->parent_inv);
    case PIPE_CAT_POSE: {
        const Armature* a = object_armature_c(s, o);
        if (!a) return h;
        for (int b = 0; b < a->bone_count; b++) {
            const Bone* bn = &a->bones[b];
            h = hs(h, bn->name);
            h = hb(hb(hb(h, &bn->loc, sizeof bn->loc), bn->quat, sizeof bn->quat), &bn->scale, sizeof bn->scale);
            h = hb(h, &bn->bbone_pose, sizeof bn->bbone_pose);
        }
        return h;
    }
    case PIPE_CAT_ANIM:
        for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) h = hs(h, act_name_at(s, o->layer_action[l]));
        return hi(hi(h, o->anim_graph), o->anim_graph_on);
    case PIPE_CAT_PROPS:
        for (int i = 0; i < s->rig.prop_count; i++) {
            const CustomProp* p = &s->rig.props[i];
            if (p->object != oi) continue;
            h = hf(hs(hs(h, p->bone), p->name), p->value);
        }
        if (m && m->sk)
            for (int k = 0; k < m->sk->count; k++) h = hf(hs(h, m->sk->keys[k].name), m->sk->keys[k].value);
        return h;
    case PIPE_CAT_MATERIALS:
        h = hi(hi(h, o->slot_count), o->active_slot);
        for (int k = 0; k < o->slot_count && k < TL_MAX_SLOTS; k++) h = hs(h, mat_name_at(s, o->mat_slots[k]));
        return hi(h, (int64_t)extra_hash(s, oi, PIPE_HASH_FACEMAT));
    case PIPE_CAT_UV: return m ? hash_mesh_uv(m) : h;
    case PIPE_CAT_WEIGHTS: return m ? hash_mesh_weights(m) : h;
    case PIPE_CAT_SHAPEKEYS: return m ? hash_mesh_shapes(m) : h;
    case PIPE_CAT_GEOMETRY: return m ? hash_mesh_geometry(m) : h;
    case PIPE_CAT_MODIFIERS: {
        h = hs(hi(h, o->deform_modifier), o->deform_modifier ? obj_name_at(s, o->deform_armature) : "");
        h = hs(hi(hi(h, o->cache_modifier), o->cache_on), o->cache_path);
        ModCap mc;
        if (!modcap_take(s, oi, &mc)) return h;
        for (int k = 0; k < mc.n; k++) h = hb(h, &mc.items[k], sizeof mc.items[k]);
        for (int k = 1; k < mc.name_n; k++) h = hs(h, mc.names[k]);
        modcap_free(&mc);
        return h;
    }
    case PIPE_CAT_PHYSICS:
        h = hb(hb(h, &o->rigid, sizeof o->rigid), &o->collision, sizeof o->collision);
        return hb(hb(h, &o->field, sizeof o->field), &o->smoke, sizeof o->smoke);
    case PIPE_CAT_LIGHT:
        if (o->type != OBJ_LIGHT) return h;
        h = hi(hi(h, o->light_type), o->light_shape);
        h = hf(hf(hf(hf(h, o->light_power_w), o->light_radius), o->light_spot_size), o->light_spot_blend);
        h = hf(hf(hf(h, o->light_angle), o->light_size), o->light_size_y);
        return hb(hb(h, o->light_color, sizeof o->light_color), &o->lx, sizeof o->lx);
    case PIPE_CAT_CAMERA:
        if (o->type != OBJ_CAMERA) return h;
        return hb(hf(h, o->cam_lens_mm), &o->cam, sizeof o->cam);
    default: return h;
    }
}

// The two parts of PROPS and MATERIALS that live in the mesh (a stub would lose them).
static uint64_t extra_hash(const Scene* s, int oi, int which) {
    const Mesh* m = obj_mesh_c(s, &s->objects[oi]);
    uint64_t h = hi(H0, which);
    if (!m) return h;
    if (which == PIPE_HASH_FACEMAT) return m->face_mat ? hb(h, m->face_mat, sizeof *m->face_mat * m->face_count) : h;
    if (m->sk)
        for (int k = 0; k < m->sk->count; k++) h = hf(hs(h, m->sk->keys[k].name), m->sk->keys[k].value);
    return h;
}

uint32_t pipeline_object_changes(const Scene* s, int object) {
    int it = pipeline_object_item(s, object);
    if (it < 0) return 0;
    const PipeItem* p = &s->pipe->items[it];
    uint32_t ch = 0;
    for (int c = 0; c < PIPE_CAT_COUNT; c++)
        if (pipeline_hash_category(s, object, c) != p->base[c]) ch |= PIPE_BIT(c);
    return ch;
}

// The library state of an object item, taken now (after a link or reload), for the categories of mask.
static void item_take_base_mask(const Scene* s, int oi, PipeItem* it, uint32_t mask) {
    for (int c = 0; c < PIPE_CAT_COUNT; c++)
        if (mask & PIPE_BIT(c)) it->base[c] = pipeline_hash_category(s, oi, c);
    if (mask & B(PROPS)) it->base[PIPE_HASH_SKVALUES] = extra_hash(s, oi, PIPE_HASH_SKVALUES);
    if (mask & B(MATERIALS)) it->base[PIPE_HASH_FACEMAT] = extra_hash(s, oi, PIPE_HASH_FACEMAT);
}
static void item_take_base(const Scene* s, int oi, PipeItem* it) { item_take_base_mask(s, oi, it, PIPE_ALL); }

// What the item overrides now: changed, permitted, not given back.
static uint32_t item_overrides(const Scene* s, int oi, const PipeItem* it) {
    uint32_t ch = 0;
    uint32_t want = pipeline_allowed(s) & ~it->revert;
    for (int c = 0; c < PIPE_CAT_COUNT; c++)
        if ((want & PIPE_BIT(c)) && pipeline_hash_category(s, oi, c) != it->base[c]) ch |= PIPE_BIT(c);
    return ch;
}

// The mesh of the object must be saved whole: its overrides live in it (geometry, UVs, weights, shape keys, the
// shape key values, the face materials).
static bool item_needs_mesh(const Scene* s, int oi, const PipeItem* it, uint32_t ov) {
    if (ov & PIPE_MESH_CATS) return true;
    if ((ov & B(PROPS)) && extra_hash(s, oi, PIPE_HASH_SKVALUES) != it->base[PIPE_HASH_SKVALUES]) return true;
    if ((ov & B(MATERIALS)) && extra_hash(s, oi, PIPE_HASH_FACEMAT) != it->base[PIPE_HASH_FACEMAT]) return true;
    return false;
}

// What the item overrides now, as the file saves it (objects: categories; materials and actions: bit 0, content).
static uint32_t item_overrides_now(const Scene* s, const PipeItem* it) {
    if (it->kind == PIPE_ITEM_MATERIAL) {
        int i = 0;
        for (; i < s->material_count && strcmp(s->materials[i].name, it->name) != 0; i++) {}
        return i < s->material_count && (pipeline_allowed(s) & B(MATERIALS)) && pipe_material_hash(&s->materials[i]) != it->base[0];
    }
    if (it->kind == PIPE_ITEM_ACTION) {
        for (int i = 0; i < s->action_cap; i++)
            if (s->actions[i].used && strcmp(s->actions[i].name, it->name) == 0)
                return (pipeline_allowed(s) & B(ANIM)) && pipe_action_hash(&s->actions[i]) != it->base[0];
        return 0;
    }
    if (it->kind != PIPE_ITEM_OBJECT) return 0;
    const PipelineData* p = s->pipe; // a library not read: its objects are as the file saved them, overrides too
    if (it->lib >= 0 && it->lib < p->lib_count && (p->libs[it->lib].status == PIPE_STATUS_MISSING || p->libs[it->lib].status == PIPE_STATUS_ERROR))
        return it->ov;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, it->name) == 0) return item_overrides(s, i, it);
    return it->ov;
}

// ---------------------------------------------------------------------------
// Paths and files
// ---------------------------------------------------------------------------

static bool is_sep(char c) { return c == '/' || c == '\\'; }
static char lower_c(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

void pipe_abs_path(const char* scene_path, const char* stored, char* out, size_t cap) {
    if (stored[0] == '/' && stored[1] == '/' && scene_path && scene_path[0]) {
        char dir[TL_PIPE_PATH_LEN];
        io_dirname(scene_path, dir, sizeof dir);
        io_resolve_path(dir, stored, out, cap);
    } else {
        snprintf(out, cap, "%s", stored);
    }
    for (char* p = out; *p; p++)
        if (*p == '/') *p = '\\';
    // "a\\b\\..\\c" -> "a\\c", "a\\.\\c" -> "a\\c" (comparisons and the UI see one spelling)
    char* w = out;
    for (const char* r = out; *r;) {
        if (r[0] == '\\' && r[1] == '.' && (r[2] == '\\' || !r[2])) {
            r += 2;
            continue;
        }
        if (r[0] == '\\' && r[1] == '.' && r[2] == '.' && (r[3] == '\\' || !r[3])) {
            char* back = w;
            while (back > out && back[-1] != '\\') back--; // the previous component
            if (back > out && !(w - back == 2 && back[0] == '.' && back[1] == '.') && w > out && w[-1] != ':') {
                w = back - 1;
                r += 3;
                continue;
            }
        }
        *w++ = *r++;
    }
    *w = 0;
}

// "//..\\lib\\x.tlend" from the folder of scene_path to abs; abs when on another drive (or no scene path).
void pipe_rel_path(const char* scene_path, const char* abs, char* out, size_t cap) {
    if (!scene_path || !scene_path[0] || !abs[0] || abs[0] == '/') {
        snprintf(out, cap, "%s", abs);
        return;
    }
    char dir[TL_PIPE_PATH_LEN], a[TL_PIPE_PATH_LEN];
    io_dirname(scene_path, dir, sizeof dir);
    snprintf(a, sizeof a, "%s", abs);
    if (lower_c(dir[0]) != lower_c(a[0]) || dir[1] != ':' || a[1] != ':') {
        snprintf(out, cap, "%s", abs);
        return;
    }
    // common prefix by components (case-insensitive, either separator)
    size_t i = 0, last = 0;
    for (;; i++) {
        char x = dir[i], y = a[i];
        bool sx = is_sep(x) || x == 0, sy = is_sep(y) || y == 0;
        if (sx && sy) {
            last = i;
            if (!x || !y) break;
            continue;
        }
        if (lower_c(x) != lower_c(y) || sx != sy) break;
    }
    int ups = 0;
    if (dir[last]) {
        ups = 1;
        for (size_t k = last + 1; dir[k]; k++) ups += is_sep(dir[k]) && dir[k + 1];
    }
    size_t n = (size_t)snprintf(out, cap, "//");
    for (int u = 0; u < ups && n < cap; u++) n += (size_t)snprintf(out + n, cap - n, "..\\");
    const char* rest = a + last + (a[last] ? 1 : 0);
    if (n < cap) snprintf(out + n, cap - n, "%s", rest);
}

// Where the library is now: its path (relative to the scene's file), else where it was last read.
static bool lib_locate(const PipeLib* L, const char* scene_path, char* out, size_t cap) {
    uint64_t size;
    int64_t mt;
    bool dir;
    pipe_abs_path(scene_path, L->path, out, cap);
    if (tl_file_stat(out, &size, &mt, &dir) && !dir) return true;
    if (L->abs_path[0] && tl_file_stat(L->abs_path, &size, &mt, &dir) && !dir) {
        snprintf(out, cap, "%s", L->abs_path);
        return true;
    }
    return false;
}

// Libraries being read (nested links), to catch cycles and record every file a library depends on.
#define PIPE_MAX_DEPTH 8
static __declspec(thread) struct {
    char path[TL_PIPE_PATH_LEN];
    PipeLib* deps; // where the files read below go
} s_stack[PIPE_MAX_DEPTH];
static __declspec(thread) int s_depth;
static __declspec(thread) bool s_cycle; // a cycle was found below the outermost read

static bool same_path(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        char x = is_sep(*a) ? '\\' : lower_c(*a), y = is_sep(*b) ? '\\' : lower_c(*b);
        if (x != y) return false;
    }
    return *a == *b;
}

static void dep_add(PipeLib* L, const char* path) {
    for (int i = 0; i < L->dep_count; i++)
        if (same_path(L->deps[i].path, path)) return;
    if (L->dep_count >= TL_PIPE_MAX_DEPS) return;
    PipeDep* d = &L->deps[L->dep_count++];
    snprintf(d->path, sizeof d->path, "%s", path);
    bool dir;
    if (!tl_file_stat(path, &d->size, &d->mtime, &dir)) d->size = 0, d->mtime = 0;
}

// Reads a library's file (its own libraries resolved inside scene_load_file). The files read go to deps.
static bool lib_read(const char* abs, PipeLib* deps, Scene* out, char* err, size_t err_cap) {
    if (!s_depth) s_cycle = false;
    for (int i = 0; i < s_depth; i++)
        if (same_path(s_stack[i].path, abs)) {
            snprintf(err, err_cap, "%s", TR("Ciclo de links: o arquivo liga a si mesmo."));
            s_cycle = true;
            return false;
        }
    if (s_depth >= PIPE_MAX_DEPTH) {
        snprintf(err, err_cap, "%s", TR("Links aninhados demais."));
        return false;
    }
    for (int i = 0; i < s_depth; i++)
        if (s_stack[i].deps) dep_add(s_stack[i].deps, abs);
    if (deps) {
        deps->dep_count = 0;
        dep_add(deps, abs);
    }
    snprintf(s_stack[s_depth].path, sizeof s_stack[s_depth].path, "%s", abs);
    s_stack[s_depth].deps = deps;
    s_depth++;
    bool ok = scene_load_file(out, NULL, abs, err, err_cap);
    s_depth--;
    if (ok && s_cycle) { // a library below linked one of the files being read
        scene_clear(out);
        snprintf(err, err_cap, "%s", TR("Ciclo de links: o arquivo liga a si mesmo."));
        ok = false;
    }
    return ok;
}

bool pipe_reading_library(void) { return s_depth > 0; }

int pipeline_check_files(Scene* s, const char* scene_path) {
    PipelineData* p = s->pipe;
    if (!p) return 0;
    int changed = 0;
    for (int i = 0; i < p->lib_count; i++) {
        PipeLib* L = &p->libs[i];
        L->checked = tl_time_seconds();
        char abs[TL_PIPE_PATH_LEN];
        if (!lib_locate(L, scene_path, abs, sizeof abs)) {
            if (L->status != PIPE_STATUS_MISSING) {
                L->status = PIPE_STATUS_MISSING;
                p->revision++;
                changed++;
            }
            continue;
        }
        if (L->status == PIPE_STATUS_MISSING) { // back: read it again
            L->status = PIPE_STATUS_OUTDATED;
            p->revision++;
            changed++;
            continue;
        }
        if (L->status == PIPE_STATUS_OUTDATED || L->status == PIPE_STATUS_ERROR) continue;
        bool diff = false;
        for (int d = 0; d < L->dep_count && !diff; d++) {
            uint64_t size = 0;
            int64_t mt = 0;
            bool dir;
            const char* path = d == 0 ? abs : L->deps[d].path;
            if (!tl_file_stat(path, &size, &mt, &dir)) size = 0, mt = 0;
            diff = size != L->deps[d].size || mt != L->deps[d].mtime;
        }
        if (diff) {
            L->status = PIPE_STATUS_OUTDATED;
            snprintf(L->message, sizeof L->message, "%s", N_("O arquivo foi salvo de novo."));
            p->revision++;
            changed++;
        }
    }
    return changed;
}

// ---------------------------------------------------------------------------
// Materials: removal keeping the slots right
// ---------------------------------------------------------------------------

static void remove_materials(Scene* s, const bool* del) {
    int n = s->material_count;
    int* map = malloc(sizeof *map * (size_t)(n + 1));
    if (!map) return;
    int w = 0;
    for (int i = 0; i < n; i++) {
        if (del[i]) {
            material_free(&s->materials[i]);
            map[i] = -1;
            continue;
        }
        map[i] = w;
        if (w != i) s->materials[w] = s->materials[i];
        w++;
    }
    s->material_count = w;
    for (int o = 0; o < s->object_count; o++)
        for (int k = 0; k < TL_MAX_SLOTS; k++) {
            int* m = &s->objects[o].mat_slots[k];
            if (*m >= 0) *m = *m < n ? map[*m] : -1;
        }
    int* wv = &s->render.world_volume;
    if (*wv >= 0) *wv = *wv < n ? map[*wv] : -1;
    free(map);
}

static int find_material(const Scene* s, const char* name) {
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

static int find_action(const Scene* s, const char* name) {
    if (!name[0]) return -1;
    for (int i = 0; i < s->action_cap; i++)
        if (s->actions[i].used && strcmp(s->actions[i].name, name) == 0) return i;
    return -1;
}

static int find_object(const Scene* s, const char* name) {
    if (!name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

// ---------------------------------------------------------------------------
// Capture and restore of the overrides
// ---------------------------------------------------------------------------

typedef struct PoseCh {
    char name[TL_BONE_NAME_LEN];
    vec3 loc, scale;
    float quat[4];
    BBoneCurve bb;
} PoseCh;

typedef struct PropVal {
    char bone[TL_BONE_NAME_LEN];
    char name[TL_CURVE_PROP_LEN];
    float value;
} PropVal;

typedef struct Cap {
    int item;                  // index in items (before they are rebuilt: only to find it again by lib_name)
    char name[TL_NAME_LEN];
    char lib_name[TL_NAME_LEN];
    uint32_t ov;
    Object o;
    bool selected;
    PoseCh* pose;
    int pose_n;
    PropVal* props;
    int prop_n;
    PropVal* skv;              // shape key values (name)
    int skv_n;
    char acts[TL_MAX_ANIM_LAYERS][TL_ACTION_NAME_LEN];
    char (*mats)[TL_MAT_NAME_LEN];
    char parent[TL_NAME_LEN];
    char deform[TL_NAME_LEN];
    ModCap mods;
    Mesh* mesh;                // the object's mesh as it was (mesh categories, face materials)
    int colls[8];              // local collections holding it (by name)
    char coll_names[8][TL_COLL_NAME_LEN];
    int coll_n;
} Cap;

static void cap_free(Cap* c) {
    free(c->pose);
    free(c->props);
    free(c->skv);
    free(c->mats);
    modcap_free(&c->mods);
    if (c->mesh) {
        mesh_free(c->mesh);
        free(c->mesh);
    }
    memset(c, 0, sizeof *c);
}

static bool coll_owned(const PipelineData* p, int lib, const char* name) {
    for (int i = 0; i < p->item_count; i++)
        if (p->items[i].kind == PIPE_ITEM_COLLECTION && p->items[i].lib == lib && strcmp(p->items[i].name, name) == 0) return true;
    return false;
}

static void cap_take(const Scene* s, int lib, int oi, uint32_t ov, Cap* c) {
    const Object* o = &s->objects[oi];
    c->ov = ov;
    c->o = *o;
    c->selected = o->selected;
    snprintf(c->name, sizeof c->name, "%s", o->name);
    if (ov & B(POSE)) {
        const Armature* a = object_armature_c(s, o);
        if (a && a->bone_count) {
            c->pose = malloc(sizeof *c->pose * (size_t)a->bone_count);
            for (int b = 0; c->pose && b < a->bone_count; b++) {
                PoseCh* p = &c->pose[c->pose_n++];
                snprintf(p->name, sizeof p->name, "%s", a->bones[b].name);
                p->loc = a->bones[b].loc;
                p->scale = a->bones[b].scale;
                memcpy(p->quat, a->bones[b].quat, sizeof p->quat);
                p->bb = a->bones[b].bbone_pose;
            }
        }
    }
    const Mesh* m = obj_mesh_c(s, o);
    if (ov & B(PROPS)) {
        int n = 0;
        for (int i = 0; i < s->rig.prop_count; i++) n += s->rig.props[i].object == oi;
        c->props = n ? malloc(sizeof *c->props * (size_t)n) : NULL;
        for (int i = 0; c->props && i < s->rig.prop_count; i++) {
            const CustomProp* p = &s->rig.props[i];
            if (p->object != oi) continue;
            PropVal* v = &c->props[c->prop_n++];
            snprintf(v->bone, sizeof v->bone, "%s", p->bone);
            snprintf(v->name, sizeof v->name, "%s", p->name);
            v->value = p->value;
        }
        if (m && m->sk && m->sk->count) {
            c->skv = malloc(sizeof *c->skv * (size_t)m->sk->count);
            for (int k = 0; c->skv && k < m->sk->count; k++) {
                PropVal* v = &c->skv[c->skv_n++];
                v->bone[0] = 0;
                snprintf(v->name, sizeof v->name, "%s", m->sk->keys[k].name);
                v->value = m->sk->keys[k].value;
            }
        }
    }
    if (ov & B(ANIM))
        for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) snprintf(c->acts[l], sizeof c->acts[l], "%s", act_name_at(s, o->layer_action[l]));
    if (ov & B(MATERIALS)) {
        c->mats = calloc(TL_MAX_SLOTS, sizeof *c->mats);
        for (int k = 0; c->mats && k < TL_MAX_SLOTS; k++) snprintf(c->mats[k], sizeof c->mats[k], "%s", mat_name_at(s, o->mat_slots[k]));
    }
    if (ov & B(RELATIONS)) snprintf(c->parent, sizeof c->parent, "%s", o->parent >= 0 ? obj_name_at(s, o->parent) : "");
    if (ov & B(MODIFIERS)) {
        snprintf(c->deform, sizeof c->deform, "%s", o->deform_armature >= 0 ? obj_name_at(s, o->deform_armature) : "");
        modcap_take(s, oi, &c->mods);
    }
    if (m && (ov & (PIPE_MESH_CATS | B(MATERIALS)))) {
        c->mesh = calloc(1, sizeof *c->mesh);
        if (c->mesh) mesh_copy(c->mesh, m);
    }
    // the local collections it was put in (the library's own ones come back with it)
    int cs[8];
    int nc = scene_object_colls(s, oi, cs, 8);
    for (int k = 0; k < nc; k++) {
        const char* cn = scene_coll_name(s, cs[k]);
        if (!cs[k] || coll_owned(s->pipe, lib, cn)) continue;
        snprintf(c->coll_names[c->coll_n++], TL_COLL_NAME_LEN, "%s", cn);
    }
}

static void set_mesh_from(Scene* s, int slot, const Mesh* src) {
    Mesh* nm = &s->meshes[slot];
    int rc = nm->refcount;
    mesh_free(nm);
    memset(nm, 0, sizeof *nm);
    mesh_copy(nm, src);
    nm->used = true;
    nm->refcount = rc;
    mesh_rebuild(nm);
}

// The overrides of c back on the rebuilt object oi; returns the mesh's change (for the report).
static void cap_restore(Scene* s, int oi, const Cap* c, PipeTransfer* tr, bool* compared) {
    Object* o = &s->objects[oi];
    uint32_t ov = c->ov;
    *compared = false;
    if (ov & B(TRANSFORM)) {
        o->loc = c->o.loc;
        o->rot = c->o.rot;
        o->scale = c->o.scale;
    }
    if (ov & B(VISIBILITY)) {
        o->hide = c->o.hide;
        o->hide_render = c->o.hide_render;
    }
    if (ov & B(LIGHT) && o->type == OBJ_LIGHT && c->o.type == OBJ_LIGHT) {
        o->light_type = c->o.light_type;
        o->light_power_w = c->o.light_power_w;
        memcpy(o->light_color, c->o.light_color, sizeof o->light_color);
        o->light_radius = c->o.light_radius;
        o->light_spot_size = c->o.light_spot_size;
        o->light_spot_blend = c->o.light_spot_blend;
        o->light_angle = c->o.light_angle;
        o->light_shape = c->o.light_shape;
        o->light_size = c->o.light_size;
        o->light_size_y = c->o.light_size_y;
        o->lx = c->o.lx;
    }
    if (ov & B(CAMERA) && o->type == OBJ_CAMERA && c->o.type == OBJ_CAMERA) {
        o->cam_lens_mm = c->o.cam_lens_mm;
        o->cam = c->o.cam;
    }
    if (ov & B(PHYSICS)) {
        o->rigid = c->o.rigid;
        o->collision = c->o.collision;
        o->field = c->o.field;
        o->smoke = c->o.smoke;
    }
    if (ov & B(POSE)) {
        Armature* a = object_armature(s, o);
        for (int b = 0; a && b < a->bone_count; b++)
            for (int k = 0; k < c->pose_n; k++)
                if (strcmp(c->pose[k].name, a->bones[b].name) == 0) {
                    a->bones[b].loc = c->pose[k].loc;
                    a->bones[b].scale = c->pose[k].scale;
                    memcpy(a->bones[b].quat, c->pose[k].quat, sizeof a->bones[b].quat);
                    a->bones[b].bbone_pose = c->pose[k].bb;
                    break;
                }
    }
    if (ov & B(ANIM)) {
        for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) o->layer_action[l] = find_action(s, c->acts[l]);
        o->anim_graph = c->o.anim_graph >= 0 && c->o.anim_graph < s->graph_cap ? c->o.anim_graph : -1;
        o->anim_graph_on = c->o.anim_graph_on;
    }
    if (ov & B(PROPS)) {
        for (int i = 0; i < s->rig.prop_count; i++) {
            CustomProp* p = &s->rig.props[i];
            if (p->object != oi) continue;
            for (int k = 0; k < c->prop_n && !p->group[0]; k++)
                if (strcmp(c->props[k].name, p->name) == 0 && strcmp(c->props[k].bone, p->bone) == 0) {
                    p->value = c->props[k].value;
                    break;
                }
        }
    }
    if (ov & B(MATERIALS) && c->mats) {
        o->slot_count = c->o.slot_count;
        o->active_slot = c->o.active_slot;
        for (int k = 0; k < TL_MAX_SLOTS; k++) o->mat_slots[k] = c->mats[k][0] ? find_material(s, c->mats[k]) : -1;
    }
    if (ov & B(RELATIONS)) {
        int p = find_object(s, c->parent);
        o->parent = p != oi ? p : -1;
        o->parent_type = o->parent >= 0 ? c->o.parent_type : PARENT_OBJECT;
        memcpy(o->parent_bone, c->o.parent_bone, sizeof o->parent_bone);
        o->parent_inv = o->parent >= 0 ? c->o.parent_inv : mat4_identity();
    }
    if (ov & B(MODIFIERS)) {
        o->deform_modifier = c->o.deform_modifier;
        o->deform_armature = find_object(s, c->deform);
        memcpy(o->deform_name, c->o.deform_name, sizeof o->deform_name);
        o->cache_modifier = c->o.cache_modifier;
        o->cache_on = c->o.cache_on;
        modcap_restore(s, oi, &c->mods);
        o = &s->objects[oi];
    }
    Mesh* m = obj_mesh(s, o);
    if (m && c->mesh) {
        *compared = true;
        pipe_mesh_compare(c->mesh, m, tr);
        if (ov & B(GEOMETRY)) {
            set_mesh_from(s, o->mesh, c->mesh); // the department's own geometry wins (the library's is ignored)
            memset(tr, 0, sizeof *tr);
            tr->exact = true;
        } else {
            uint32_t cats = ov & (B(UV) | B(WEIGHTS) | B(SHAPEKEYS) | B(MATERIALS));
            if (cats) {
                PipeTransfer t2;
                pipe_transfer_mesh(m, c->mesh, cats, &t2);
                mesh_rebuild(m);
            }
        }
    }
    if ((ov & B(PROPS)) && m && m->sk)
        for (int k = 0; k < c->skv_n; k++) {
            int key = shapekey_find(m, c->skv[k].name);
            if (key >= 0) shapekey_set_value(m, key, c->skv[k].value);
        }
}

// ---------------------------------------------------------------------------
// Proxy: reduced meshes and simple materials (in the library scene, before it comes in)
// ---------------------------------------------------------------------------

static void make_proxy(Scene* ls, float ratio) {
    if (ratio <= 0.0f || ratio >= 1.0f) ratio = 0.25f;
    for (int i = 0; i < ls->mesh_cap; i++) {
        Mesh* m = &ls->meshes[i];
        if (!m->used || m->tri_count < 2000) continue;
        bool curve = false; // a curve's evaluated mesh is made again from the curve
        for (int k = 0; k < ls->object_count && !curve; k++) curve = ls->objects[k].mesh == i && ls->objects[k].type != OBJ_MESH;
        if (curve) continue;
        Mesh px;
        memset(&px, 0, sizeof px);
        if (!pipe_proxy_mesh(&px, m, ratio)) continue;
        int rc = m->refcount;
        mesh_free(m);
        *m = px;
        m->used = true;
        m->refcount = rc;
    }
    for (int i = 0; i < ls->material_count; i++) { // the viewport color on a plain Principled
        Material* mat = &ls->materials[i];
        float col[3];
        material_viewport_color(mat, col);
        char name[TL_MAT_NAME_LEN];
        memcpy(name, mat->name, sizeof name);
        material_free(mat);
        if (!material_init(mat, name)) continue;
        for (int n = 0; n < mat->tree->node_count; n++)
            if (mat->tree->nodes[n].type == NODE_BSDF_PRINCIPLED) {
                mat->tree->nodes[n].in[0][0] = col[0];
                mat->tree->nodes[n].in[0][1] = col[1];
                mat->tree->nodes[n].in[0][2] = col[2];
            }
    }
}

// ---------------------------------------------------------------------------
// Applying a library
// ---------------------------------------------------------------------------

static void release(const PipeEnv* env, Mesh* m) {
    if (env && env->release_mesh) env->release_mesh(env->user, m);
    mesh_free(m);
}

static void delete_selected_objects(Scene* s, const PipeEnv* env) {
    int n = scene_selected_count(s);
    if (!n) return;
    int* freed = malloc(sizeof *freed * (size_t)n);
    if (!freed) return;
    int f = scene_delete_selected(s, freed, n);
    for (int i = 0; i < f; i++) release(env, &s->meshes[freed[i]]);
    free(freed);
}

static void remove_items_of(PipelineData* p, int lib, int kind) {
    int w = 0;
    for (int i = 0; i < p->item_count; i++) {
        if (p->items[i].lib == lib && (kind < 0 || p->items[i].kind == kind) && !(p->items[i].flags & PIPE_ITEM_MISSING)) continue;
        p->items[w++] = p->items[i];
    }
    p->item_count = w;
}

typedef struct DataCap { // a library material or action: its local name, and its content when the file changed it
    int kind;
    bool content;
    char lib_name[TL_PIPE_NAME_LEN];
    char name[TL_PIPE_NAME_LEN];
    Material mat;
    Action act;
} DataCap;

typedef struct RefCap { // a local object pointing at the library's data
    char obj[TL_NAME_LEN];
    int what;                 // 0 parent, 1 deform armature, 2 material slot, 3 action layer
    int index;                // slot or layer
    char target[TL_NAME_LEN]; // the object, material or action name
    Object o;                 // parent: the child as it was (the deletion moves it to the world)
} RefCap;

// Removes everything of library `lib` from s (objects, materials, actions, collections), except the objects in `keep`
// (missing from the library). Collects what must come back: object overrides (caps), changed library data, local
// references.
static void lib_strip(Scene* s, const PipeEnv* env, int lib, const bool* keep, bool fresh, Cap** caps_out, int* ncap,
                      DataCap** data_out, int* ndata, RefCap** refs_out, int* nref, char* active_out) {
    PipelineData* p = s->pipe;
    int n = s->object_count;
    bool* of_lib = calloc((size_t)n + 1, 1);
    Cap* caps = calloc((size_t)p->item_count + 1, sizeof *caps);
    DataCap* data = calloc((size_t)p->item_count + 1, sizeof *data);
    int nc = 0, nd = 0;
    for (int i = 0; i < p->item_count && of_lib && caps && data; i++) {
        PipeItem* it = &p->items[i];
        if (it->lib != lib) continue;
        if (it->kind == PIPE_ITEM_OBJECT) {
            int oi = find_object(s, it->name);
            if (oi < 0 || (keep && keep[i])) continue;
            of_lib[oi] = true;
            uint32_t ov = fresh ? item_overrides(s, oi, it) : it->ov & ~it->revert;
            caps[nc].item = i;
            snprintf(caps[nc].lib_name, sizeof caps[nc].lib_name, "%s", it->lib_name);
            cap_take(s, lib, oi, ov, &caps[nc]);
            nc++;
        } else if (it->kind == PIPE_ITEM_MATERIAL) {
            int mi = find_material(s, it->name);
            if (mi < 0) continue;
            bool changed = fresh ? pipe_material_hash(&s->materials[mi]) != it->base[0] : (it->ov & 1);
            DataCap* d = &data[nd++]; // every one: its local name comes back; the content when the file changed it
            d->kind = PIPE_ITEM_MATERIAL;
            snprintf(d->lib_name, sizeof d->lib_name, "%s", it->lib_name);
            snprintf(d->name, sizeof d->name, "%s", it->name);
            d->content = changed && (pipeline_allowed(s) & B(MATERIALS)) && !it->revert && material_copy(&d->mat, &s->materials[mi]);
        } else if (it->kind == PIPE_ITEM_ACTION) {
            int ai = find_action(s, it->name);
            if (ai < 0) continue;
            bool changed = fresh ? pipe_action_hash(&s->actions[ai]) != it->base[0] : (it->ov & 1);
            DataCap* d = &data[nd++];
            d->kind = PIPE_ITEM_ACTION;
            snprintf(d->lib_name, sizeof d->lib_name, "%s", it->lib_name);
            snprintf(d->name, sizeof d->name, "%s", it->name);
            d->content = changed && (pipeline_allowed(s) & B(ANIM)) && !it->revert && action_copy(&d->act, &s->actions[ai]);
        }
    }
    // Local objects pointing into the library (by name, the names come back)
    int rcap = 64, nr = 0;
    RefCap* refs = malloc(sizeof *refs * (size_t)rcap);
    bool* lib_mat = calloc((size_t)s->material_count + 1, 1);
    bool* lib_act = calloc((size_t)s->action_cap + 1, 1);
    for (int i = 0; i < p->item_count && lib_mat && lib_act; i++) {
        const PipeItem* it = &p->items[i];
        if (it->lib != lib) continue;
        if (it->kind == PIPE_ITEM_MATERIAL) {
            int mi = find_material(s, it->name);
            if (mi >= 0) lib_mat[mi] = true;
        } else if (it->kind == PIPE_ITEM_ACTION) {
            int ai = find_action(s, it->name);
            if (ai >= 0) lib_act[ai] = true;
        }
    }
#define REF(o_, w_, i_, t_)                                                                                              \
    do {                                                                                                                 \
        if (nr == rcap) {                                                                                                \
            RefCap* g = realloc(refs, sizeof *refs * (size_t)(rcap * 2));                                                \
            if (!g) break;                                                                                               \
            refs = g;                                                                                                    \
            rcap *= 2;                                                                                                   \
        }                                                                                                                \
        RefCap* r_ = &refs[nr++];                                                                                        \
        snprintf(r_->obj, sizeof r_->obj, "%s", (o_));                                                                   \
        r_->what = (w_);                                                                                                 \
        r_->index = (i_);                                                                                                \
        snprintf(r_->target, sizeof r_->target, "%s", (t_));                                                             \
    } while (0)
    for (int i = 0; i < n && refs && of_lib && lib_mat && lib_act; i++) {
        const Object* o = &s->objects[i];
        if (of_lib[i]) continue;
        if (o->parent >= 0 && o->parent < n && of_lib[o->parent]) {
            REF(o->name, 0, 0, s->objects[o->parent].name);
            if (nr && refs[nr - 1].what == 0) refs[nr - 1].o = *o; // its transform relative to the parent
        }
        if (o->deform_armature >= 0 && o->deform_armature < n && of_lib[o->deform_armature])
            REF(o->name, 1, 0, s->objects[o->deform_armature].name);
        for (int k = 0; k < TL_MAX_SLOTS; k++)
            if (o->mat_slots[k] >= 0 && o->mat_slots[k] < s->material_count && lib_mat[o->mat_slots[k]])
                REF(o->name, 2, k, s->materials[o->mat_slots[k]].name);
        for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++)
            if (o->layer_action[l] >= 0 && o->layer_action[l] < s->action_cap && lib_act[o->layer_action[l]])
                REF(o->name, 3, l, s->actions[o->layer_action[l]].name);
    }
#undef REF
    // Away: the objects (their meshes, armatures, curves...), then the library's materials, actions and collections
    bool* sel = malloc((size_t)n + 1);
    for (int i = 0; i < n && sel; i++) {
        sel[i] = s->objects[i].selected;
        s->objects[i].selected = of_lib && of_lib[i];
    }
    char active[TL_NAME_LEN] = "";
    if (s->active >= 0 && s->active < n) snprintf(active, sizeof active, "%s", s->objects[s->active].name);
    char (*selnames)[TL_NAME_LEN] = calloc((size_t)n + 1, TL_NAME_LEN);
    for (int i = 0; i < n && sel && selnames; i++)
        if (sel[i] && !(of_lib && of_lib[i])) snprintf(selnames[i], TL_NAME_LEN, "%s", s->objects[i].name);
    delete_selected_objects(s, env);
    for (int i = 0; i < s->object_count; i++) s->objects[i].selected = false;
    for (int i = 0; i < n && selnames; i++) {
        int k = selnames[i][0] ? find_object(s, selnames[i]) : -1;
        if (k >= 0) s->objects[k].selected = true;
    }
    s->active = find_object(s, active);
    if (active_out) snprintf(active_out, TL_NAME_LEN, "%s", active);
    free(selnames);
    free(sel);
    if (lib_mat) {
        bool* del = calloc((size_t)s->material_count + 1, 1);
        for (int i = 0; del && i < p->item_count; i++)
            if (p->items[i].lib == lib && p->items[i].kind == PIPE_ITEM_MATERIAL) {
                int mi = find_material(s, p->items[i].name);
                if (mi >= 0) del[mi] = true;
            }
        if (del) remove_materials(s, del);
        free(del);
    }
    for (int i = 0; i < p->item_count; i++)
        if (p->items[i].lib == lib && p->items[i].kind == PIPE_ITEM_ACTION) {
            int ai = find_action(s, p->items[i].name);
            if (ai >= 0) scene_remove_action(s, ai);
        }
    for (int i = p->item_count - 1; i >= 0; i--)
        if (p->items[i].lib == lib && p->items[i].kind == PIPE_ITEM_COLLECTION) {
            int c = scene_coll_find(s, p->items[i].name);
            if (c > 0) scene_coll_remove(s, c);
        }
    // keep the items of the missing objects (and of the objects kept)
    int w = 0;
    for (int i = 0; i < p->item_count; i++) {
        bool drop = p->items[i].lib == lib && !(keep && keep[i] && p->items[i].kind == PIPE_ITEM_OBJECT);
        if (!drop) p->items[w++] = p->items[i];
    }
    p->item_count = w;
    free(of_lib);
    free(lib_mat);
    free(lib_act);
    *caps_out = caps;
    *ncap = nc;
    *data_out = data;
    *ndata = nd;
    *refs_out = refs;
    *nref = nr;
}

// Local objects pointing into the library, back on its rebuilt data (by name).
static void restore_refs(Scene* s, const RefCap* refs, int nr) {
    for (int i = 0; i < nr; i++) {
        int oi = find_object(s, refs[i].obj);
        if (oi < 0) continue;
        Object* o = &s->objects[oi];
        switch (refs[i].what) {
        case 0: {
            int p = find_object(s, refs[i].target);
            if (p < 0 || p == oi) break;
            o->parent = p;
            o->parent_type = refs[i].o.parent_type;
            memcpy(o->parent_bone, refs[i].o.parent_bone, sizeof o->parent_bone);
            o->parent_inv = refs[i].o.parent_inv;
            o->loc = refs[i].o.loc;
            o->rot = refs[i].o.rot;
            o->scale = refs[i].o.scale;
            break;
        }
        case 1: o->deform_armature = find_object(s, refs[i].target); break;
        case 2: o->mat_slots[refs[i].index] = find_material(s, refs[i].target); break;
        case 3: o->layer_action[refs[i].index] = find_action(s, refs[i].target); break;
        default: break;
        }
    }
}

// The library scene ls comes into s as library `lib`: base (new objects) or layer (onto existing objects). ls is
// cleared. caps: the overrides to put back on the objects with those library names; data: the library's materials
// and actions as the file had them (names, changed content).
static int data_find(const DataCap* data, int ndata, int kind, const char* lib_name) {
    for (int k = 0; k < ndata; k++)
        if (data[k].kind == kind && strcmp(data[k].lib_name, lib_name) == 0) return k;
    return -1;
}

static void ns_name(const PipeLib* L, const char* name, char* out, size_t cap); // "ns:name" (I46)

const char* pipe_lib_file_name(const PipeLib* L) {
    const char* p = L->abs_path[0] ? L->abs_path : L->path;
    const char* a = strrchr(p, '\\');
    const char* b = strrchr(p, '/');
    const char* n = a > b ? a : b;
    return n ? n + 1 : p;
}

// What a layer gives an object that already exists (the categories the object overrides stay as they are).
static void layer_onto(Scene* s, int lib, const Scene* ls, int si, int t, uint32_t give, float* worst, int* big) {
    PipelineData* p = s->pipe;
    int it = pipeline_object_item(s, t);
    if (it >= 0) give &= ~item_overrides(s, t, &p->items[it]);
    const Object* src = &ls->objects[si];
    Object* o = &s->objects[t];
    if (give & B(TRANSFORM)) {
        o->loc = src->loc;
        o->rot = src->rot;
        o->scale = src->scale;
    }
    if ((give & B(LIGHT)) && o->type == OBJ_LIGHT) {
        o->light_power_w = src->light_power_w;
        memcpy(o->light_color, src->light_color, sizeof o->light_color);
        o->lx = src->lx;
    }
    if ((give & B(CAMERA)) && o->type == OBJ_CAMERA) {
        o->cam_lens_mm = src->cam_lens_mm;
        o->cam = src->cam;
    }
    if (give & B(PHYSICS)) {
        o->rigid = src->rigid;
        o->collision = src->collision;
        o->field = src->field;
    }
    if (give & B(POSE)) {
        Armature* a = object_armature(s, o);
        const Armature* sa = object_armature_c(ls, src);
        for (int b = 0; a && sa && b < a->bone_count; b++)
            for (int k = 0; k < sa->bone_count; k++)
                if (strcmp(sa->bones[k].name, a->bones[b].name) == 0) {
                    a->bones[b].loc = sa->bones[k].loc;
                    a->bones[b].scale = sa->bones[k].scale;
                    memcpy(a->bones[b].quat, sa->bones[k].quat, sizeof a->bones[b].quat);
                    break;
                }
    }
    if (give & B(MATERIALS)) { // the layer's materials come in (once each) and take the slots
        o->slot_count = src->slot_count;
        o->active_slot = src->active_slot;
        for (int k = 0; k < TL_MAX_SLOTS; k++) {
            int mi = src->mat_slots[k];
            if (mi < 0 || mi >= ls->material_count) {
                o->mat_slots[k] = -1;
                continue;
            }
            int pi = find_item_lib(p, PIPE_ITEM_MATERIAL, lib, ls->materials[mi].name);
            int dst = pi >= 0 ? find_material(s, p->items[pi].name) : -1;
            if (dst < 0 && scene_reserve_materials(s, s->material_count + 1) &&
                material_copy(&s->materials[s->material_count], &ls->materials[mi])) {
                material_detach_instance(&s->materials[s->material_count]);
                dst = s->material_count++;
                shgroups_bring(s, &s->materials[dst].tree, 1); // its node groups come along (one just like it: reused)
                char unique[TL_MAT_NAME_LEN];
                snprintf(unique, sizeof unique, "%s", ls->materials[mi].name);
                for (int sfx = 1; sfx < 1000; sfx++) {
                    int f = find_material(s, unique);
                    if (f < 0 || f == dst) break;
                    snprintf(unique, sizeof unique, "%.58s.%03d", ls->materials[mi].name, sfx);
                }
                memcpy(s->materials[dst].name, unique, sizeof unique);
                PipeItem* ni = add_item(s->pipe, PIPE_ITEM_MATERIAL, lib, unique, ls->materials[mi].name);
                p = s->pipe;
                if (ni) ni->base[0] = pipe_material_hash(&s->materials[dst]);
            }
            o->mat_slots[k] = dst;
        }
    }
    Mesh* m = obj_mesh(s, o);
    const Mesh* sm = obj_mesh_c(ls, src);
    uint32_t mcats = give & (B(UV) | B(WEIGHTS) | B(SHAPEKEYS) | B(MATERIALS));
    if (m && sm && mcats) {
        PipeTransfer tr;
        pipe_transfer_mesh(m, sm, mcats, &tr);
        mesh_rebuild(m);
        if (tr.max_dist > *worst) *worst = tr.max_dist;
        if (pipe_change_is_large(&tr)) (*big)++;
    }
    it = pipeline_object_item(s, t); // what the layer gave is library state now
    if (it >= 0) item_take_base_mask(s, t, &s->pipe->items[it], give);
}

static bool lib_merge(Scene* s, int lib, Scene* ls, Cap* caps, int ncap, DataCap* data, int ndata, const char* active) {
    PipelineData* p = s->pipe;
    PipeLib* L = &p->libs[lib];
    int nobj = ls->object_count;
    bool* add = malloc((size_t)nobj + 1);
    int* target = malloc(sizeof *target * (size_t)(nobj + 1));
    if (!add || !target) {
        free(add);
        free(target);
        scene_clear(ls);
        return false;
    }
    // Layer: the objects that exist get what the role provides; only the others come in
    int nadd = 0;
    for (int i = 0; i < nobj; i++) {
        target[i] = -1;
        if (L->layer) {
            const char* nm = ls->objects[i].name;
            for (int k = 0; k < p->item_count && target[i] < 0; k++)
                if (p->items[k].kind == PIPE_ITEM_OBJECT && p->items[k].lib != lib && strcmp(p->items[k].lib_name, nm) == 0)
                    target[i] = find_object(s, p->items[k].name);
            if (target[i] < 0) target[i] = find_object(s, nm);
            if (target[i] >= 0 && ls->objects[i].type != s->objects[target[i]].type) target[i] = -1;
        }
        add[i] = target[i] < 0;
        nadd += add[i];
    }
    float worst = 0.0f;
    int big = 0;
    if (L->layer) {
        uint32_t give = pipe_role_provides(L->role);
        for (int i = 0; i < nobj; i++)
            if (target[i] >= 0) layer_onto(s, lib, ls, i, target[i], give, &worst, &big);
        p = s->pipe;
        L = &p->libs[lib];
    }
    Scene sub;
    Scene* in = ls;
    if (nadd < nobj) { // only the new objects come in
        bool ok = scene_extract_objects(ls, add, &sub);
        scene_clear(ls);
        if (!ok) {
            free(add);
            free(target);
            return false;
        }
        in = &sub;
    }
    int nin = in->object_count;
    bool ok = true;
    if (nin) {
        // the library's collection holds its objects (and its own collections)
        int cbase = s->colls.count;
        int prev_active = s->colls.active;
        if (scene_colls_ensure(s)) {
            cbase = s->colls.count;
            int c = scene_coll_new(s, 0, L->ns[0] ? L->ns : pipe_lib_file_name(L));
            if (c >= 0) s->colls.active = c;
        }
        int base = s->object_count;
        char (*names)[TL_NAME_LEN] = calloc((size_t)nin + 1, TL_NAME_LEN);
        int nmat = in->material_count, nact = 0;
        char (*mat_names)[TL_MAT_NAME_LEN] = calloc((size_t)nmat + 1, TL_MAT_NAME_LEN);
        char (*act_names)[TL_ACTION_NAME_LEN] = calloc((size_t)in->action_cap + 1, TL_ACTION_NAME_LEN);
        bool* act_used = calloc((size_t)s->action_cap + 1, 1);
        int act_cap0 = s->action_cap;
        ok = names && mat_names && act_names && act_used;
        for (int i = 0; ok && i < nin; i++) memcpy(names[i], in->objects[i].name, TL_NAME_LEN);
        for (int i = 0; ok && i < nmat; i++) memcpy(mat_names[i], in->materials[i].name, TL_MAT_NAME_LEN);
        for (int i = 0; ok && i < in->action_cap; i++) // the merge takes the used slots in order
            if (in->actions[i].used) memcpy(act_names[nact++], in->actions[i].name, TL_ACTION_NAME_LEN);
        for (int i = 0; ok && i < act_cap0; i++) act_used[i] = s->actions[i].used;
        IoMergeMap map;
        memset(&map, 0, sizeof map);
        if (ok && shgroup_count(in)) {
            // The node groups: the ones the scene already has are used again (a reload of the library does not pile up
            // copies); only the ones the materials use come
            NodeTree** trees = malloc(sizeof *trees * (size_t)(in->material_count + 1));
            for (int i = 0; trees && i < in->material_count; i++) trees[i] = in->materials[i].tree;
            ok = trees && shgroups_bring(s, trees, in->material_count);
            free(trees);
            if (ok) shgroups_free(in);
        }
        ok = ok && io_scene_merge(s, in, &map);
        scene_clear(in);
        s->colls.active = prev_active >= 0 && prev_active < s->colls.count ? prev_active : 0;
        if (ok) {
            for (int c = cbase; c < s->colls.count; c++)
                add_item(s->pipe, PIPE_ITEM_COLLECTION, lib, s->colls.items[c].name, s->colls.items[c].name);
            // objects: their old local names back, unselected (the selection is the file's)
            for (int i = 0; i < nin; i++) {
                int oi = base + i;
                s->objects[oi].selected = false;
                bool had_name = false;
                for (int k = 0; k < ncap; k++)
                    if (strcmp(caps[k].lib_name, names[i]) == 0) {
                        if (strcmp(s->objects[oi].name, caps[k].name) != 0) scene_rename_object(s, oi, caps[k].name);
                        had_name = true;
                        break;
                    }
                if (!had_name && s->pipe->libs[lib].ns[0]) { // I46: the reference's namespace
                    char nn[TL_NAME_LEN];
                    ns_name(&s->pipe->libs[lib], names[i], nn, sizeof nn);
                    if (strcmp(s->objects[oi].name, nn) != 0) scene_rename_object(s, oi, nn);
                }
                add_item(s->pipe, PIPE_ITEM_OBJECT, lib, s->objects[oi].name, names[i]);
            }
            for (int i = 0; i < nmat; i++) {
                int mi = map.material_of ? map.material_of[i] : -1;
                if (mi < 0 || mi >= s->material_count) continue;
                int d = data_find(data, ndata, PIPE_ITEM_MATERIAL, mat_names[i]);
                if (d >= 0 && find_material(s, data[d].name) < 0)
                    snprintf(s->materials[mi].name, sizeof s->materials[mi].name, "%s", data[d].name);
                else if (d < 0 && s->pipe->libs[lib].ns[0]) { // I46
                    char nn[TL_MAT_NAME_LEN];
                    ns_name(&s->pipe->libs[lib], mat_names[i], nn, sizeof nn);
                    if (find_material(s, nn) < 0) snprintf(s->materials[mi].name, sizeof s->materials[mi].name, "%s", nn);
                }
                PipeItem* it = add_item(s->pipe, PIPE_ITEM_MATERIAL, lib, s->materials[mi].name, mat_names[i]);
                if (it) it->base[0] = pipe_material_hash(&s->materials[mi]);
                if (it && d >= 0 && data[d].content) { // the file's nodes over the library's
                    free(s->materials[mi].tree);
                    s->materials[mi].tree = data[d].mat.tree;
                    data[d].mat.tree = NULL;
                    it->ov = 1;
                }
            }
            int ka = 0;
            for (int i = 0; i < s->action_cap; i++) {
                if (!s->actions[i].used || (i < act_cap0 && act_used[i])) continue;
                const char* ln = ka < nact ? act_names[ka] : s->actions[i].name;
                ka++;
                int d = data_find(data, ndata, PIPE_ITEM_ACTION, ln);
                if (d >= 0 && find_action(s, data[d].name) < 0)
                    snprintf(s->actions[i].name, sizeof s->actions[i].name, "%s", data[d].name);
                else if (d < 0 && s->pipe->libs[lib].ns[0]) { // I46
                    char nn[TL_ACTION_NAME_LEN];
                    ns_name(&s->pipe->libs[lib], ln, nn, sizeof nn);
                    if (find_action(s, nn) < 0) snprintf(s->actions[i].name, sizeof s->actions[i].name, "%s", nn);
                }
                PipeItem* it = add_item(s->pipe, PIPE_ITEM_ACTION, lib, s->actions[i].name, ln);
                if (it) it->base[0] = pipe_action_hash(&s->actions[i]);
                if (it && d >= 0 && data[d].content) { // the file's keys over the library's
                    char nm[TL_ACTION_NAME_LEN];
                    memcpy(nm, s->actions[i].name, sizeof nm);
                    action_free(&s->actions[i]);
                    s->actions[i] = data[d].act;
                    s->actions[i].used = true;
                    memcpy(s->actions[i].name, nm, sizeof nm);
                    memset(&data[d].act, 0, sizeof data[d].act);
                    it->ov = 1;
                }
            }
            p = s->pipe;
            // the library's state, then the file's overrides back on it
            for (int i = 0; i < nin; i++) {
                int it = pipeline_object_item(s, base + i);
                if (it >= 0) item_take_base(s, base + i, &p->items[it]);
            }
            for (int k = 0; k < ncap; k++) {
                int oi = find_object(s, caps[k].name);
                int it = oi >= 0 ? pipeline_object_item(s, oi) : -1;
                if (it < 0 || p->items[it].lib != lib) continue;
                PipeTransfer tr;
                bool cmp = false;
                cap_restore(s, oi, &caps[k], &tr, &cmp);
                p = s->pipe;
                if (cmp) {
                    if (tr.max_dist > worst) worst = tr.max_dist;
                    if (pipe_change_is_large(&tr)) {
                        big++;
                        p->items[it].flags |= PIPE_ITEM_CHANGED;
                    }
                }
                p->items[it].ov = caps[k].ov;
                for (int c = 0; c < caps[k].coll_n; c++) {
                    int ci = scene_coll_find(s, caps[k].coll_names[c]);
                    if (ci >= 0) scene_coll_link(s, ci, oi);
                }
                if (caps[k].selected) s->objects[oi].selected = true;
            }
        }
        free(map.mesh_of);
        free(map.material_of);
        free(names);
        free(mat_names);
        free(act_names);
        free(act_used);
    } else if (in == &sub) {
        scene_clear(in);
    } else {
        scene_clear(ls);
    }
    free(add);
    free(target);
    p = s->pipe;
    L = &p->libs[lib];
    int a = find_object(s, active);
    if (a >= 0) s->active = a;
    L->objects = 0;
    for (int i = 0; i < p->item_count; i++) L->objects += p->items[i].kind == PIPE_ITEM_OBJECT && p->items[i].lib == lib;
    L->change = worst;
    if (big) {
        L->status = PIPE_STATUS_CONFLICT;
        snprintf(L->message, sizeof L->message, "%s", N_("Malhas mudaram muito: confira UVs, pesos e materiais."));
    }
    return ok;
}

// Reads library `lib` and rebuilds it in s (fresh: the overrides measured now; else the ones the file saved).
static bool lib_apply_in(Scene* s, const PipeEnv* env, int lib, bool fresh, char* err, size_t err_cap) {
    PipelineData* p = s->pipe;
    PipeLib* L = &p->libs[lib];
    char abs[TL_PIPE_PATH_LEN];
    const char* sp = env ? env->scene_path : NULL;
    if (!lib_locate(L, sp, abs, sizeof abs)) {
        L->status = PIPE_STATUS_MISSING;
        snprintf(L->message, sizeof L->message, "%s", N_("Arquivo não encontrado."));
        snprintf(err, err_cap, TR("Arquivo não encontrado: %s"), L->path);
        p->revision++;
        return false;
    }
    Scene ls;
    char e[256] = "";
    PipeLib deps;
    memset(&deps, 0, sizeof deps);
    task_step(0.05f);
    if (!lib_read(abs, &deps, &ls, e, sizeof e)) {
        p = s->pipe;
        L = &p->libs[lib];
        L->status = PIPE_STATUS_ERROR;
        snprintf(L->message, sizeof L->message, "%s", e);
        snprintf(err, err_cap, "%s", e);
        p->revision++;
        return false;
    }
    task_step(0.5f);
    p = s->pipe;
    L = &p->libs[lib];
    snprintf(L->abs_path, sizeof L->abs_path, "%s", abs);
    memcpy(L->deps, deps.deps, sizeof L->deps);
    L->dep_count = deps.dep_count;
    if (L->proxy) make_proxy(&ls, L->proxy_ratio);
    // Objects of the library gone from the file: kept, marked missing
    int missing = 0;
    bool* keep = calloc((size_t)p->item_count + 1, 1);
    for (int i = 0; keep && i < p->item_count; i++) {
        PipeItem* it = &p->items[i];
        if (it->lib != lib || it->kind != PIPE_ITEM_OBJECT) continue;
        bool there = false;
        for (int k = 0; k < ls.object_count && !there; k++) there = strcmp(ls.objects[k].name, it->lib_name) == 0;
        if (!there) {
            keep[i] = true;
            it->flags |= PIPE_ITEM_MISSING;
            missing++;
        }
        it->flags &= (uint8_t)~PIPE_ITEM_CHANGED;
    }
    Cap* caps = NULL;
    DataCap* data = NULL;
    RefCap* refs = NULL;
    int ncap = 0, ndata = 0, nref = 0;
    char active[TL_NAME_LEN] = "";
    lib_strip(s, env, lib, keep, fresh, &caps, &ncap, &data, &ndata, &refs, &nref, active);
    free(keep);
    p = s->pipe;
    L = &p->libs[lib];
    L->status = PIPE_STATUS_OK;
    L->message[0] = 0;
    task_step(0.7f);
    bool ok = lib_merge(s, lib, &ls, caps, ncap, data, ndata, active);
    restore_refs(s, refs, nref);
    for (int k = 0; k < ncap; k++) cap_free(&caps[k]);
    for (int k = 0; k < ndata; k++) {
        material_free(&data[k].mat);
        action_free(&data[k].act);
    }
    free(caps);
    free(data);
    free(refs);
    p = s->pipe;
    L = &p->libs[lib];
    if (missing && L->status == PIPE_STATUS_OK) {
        L->status = PIPE_STATUS_CONFLICT;
        snprintf(L->message, sizeof L->message, TR("%d objeto(s) saíram da biblioteca (mantidos)."), missing);
    }
    for (int i = 0; i < p->item_count; i++) p->items[i].revert = 0;
    p->revision++;
    mods_sync(s);
    rig_touch(s);
    rig_invalidate(s);
    scene_update_world(s);
    task_step(0.95f);
    if (!ok) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    return ok;
}

// The scene being linked into is on the stack of files being read too: a library that links it back is a cycle.
static bool lib_apply(Scene* s, const PipeEnv* env, int lib, bool fresh, char* err, size_t err_cap) {
    const char* sp = env ? env->scene_path : NULL;
    bool pushed = false;
    if (sp && sp[0] && s_depth < PIPE_MAX_DEPTH) {
        bool on = false;
        for (int i = 0; i < s_depth && !on; i++) on = same_path(s_stack[i].path, sp);
        if (!on) {
            snprintf(s_stack[s_depth].path, sizeof s_stack[s_depth].path, "%s", sp);
            s_stack[s_depth].deps = NULL;
            s_depth++;
            pushed = true;
            if (s_depth == 1) s_cycle = false; // the outermost read
        }
    }
    bool ok = lib_apply_in(s, env, lib, fresh, err, err_cap);
    if (pushed) s_depth--;
    return ok;
}

// A namespace as it is kept: letters, digits and _ (anything else is dropped)
static void ns_clean(const char* in, char* out, size_t cap) {
    size_t n = 0;
    for (const unsigned char* q = (const unsigned char*)(in ? in : ""); *q && n + 1 < cap; q++)
        if ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9') || *q == '_') out[n++] = (char)*q;
    out[n] = '\0';
}

// "ns:name" for a library with a namespace, else the name
static void ns_name(const PipeLib* L, const char* name, char* out, size_t cap) {
    if (L->ns[0]) snprintf(out, cap, "%s:%s", L->ns, name);
    else snprintf(out, cap, "%s", name);
}

static int lib_new(PipelineData* p, const char* path, const char* scene_path, const PipeLinkOptions* opt) {
    if (p->lib_count >= TL_PIPE_MAX_LIBS) return -1;
    if (p->lib_count == p->lib_cap) {
        int cap = p->lib_cap ? p->lib_cap * 2 : 4;
        PipeLib* n = realloc(p->libs, sizeof *n * (size_t)cap);
        if (!n) return -1;
        p->libs = n;
        p->lib_cap = cap;
    }
    PipeLib* L = &p->libs[p->lib_count];
    memset(L, 0, sizeof *L);
    char abs[TL_PIPE_PATH_LEN];
    pipe_abs_path(scene_path, path, abs, sizeof abs);
    snprintf(L->abs_path, sizeof L->abs_path, "%s", abs);
    L->relative = opt->relative;
    if (opt->relative && scene_path && scene_path[0]) pipe_rel_path(scene_path, abs, L->path, sizeof L->path);
    else snprintf(L->path, sizeof L->path, "%s", abs);
    L->role = opt->role;
    L->layer = opt->layer;
    L->proxy = opt->proxy;
    L->proxy_ratio = opt->proxy_ratio > 0.0f ? opt->proxy_ratio : 0.25f;
    ns_clean(opt->ns, L->ns, sizeof L->ns);
    return p->lib_count++;
}

void pipe_link_options_default(PipeLinkOptions* o, int department, int role) {
    memset(o, 0, sizeof *o);
    o->role = role;
    o->relative = true;
    o->proxy_ratio = 0.25f;
    o->proxy = department == PIPE_ROLE_ANIM && (role == PIPE_ROLE_RIG || role == PIPE_ROLE_MODEL);
    o->layer = pipe_role_stage(role) >= 0 && pipe_role_stage(role) <= pipe_role_stage(PIPE_ROLE_RIG) &&
               (department == PIPE_ROLE_LIGHTING || department == PIPE_ROLE_RENDER) && role == PIPE_ROLE_TEXTURE;
}

int pipeline_link(Scene* s, const PipeEnv* env, const char* path, const PipeLinkOptions* opt, char* err, size_t err_cap) {
    if (err && err_cap) err[0] = 0;
    PipelineData* p = scene_pipeline(s);
    if (!p) {
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return -1;
    }
    const char* sp = env ? env->scene_path : NULL;
    char abs[TL_PIPE_PATH_LEN];
    pipe_abs_path(sp, path, abs, sizeof abs);
    if (sp && sp[0] && same_path(abs, sp)) {
        snprintf(err, err_cap, "%s", TR("Ciclo de links: o arquivo liga a si mesmo."));
        return -1;
    }
    char ns[TL_PIPE_NS_LEN];
    ns_clean(opt->ns, ns, sizeof ns);
    for (int i = 0; i < p->lib_count; i++) {
        if (!same_path(p->libs[i].abs_path, abs)) continue;
        if (!ns[0]) { // I46: a second reference of a file needs a namespace of its own
            snprintf(err, err_cap, "%s", TR("Este arquivo já está ligado: para referenciar de novo, dê um namespace (ou use Recarregar)."));
            return -1;
        }
        if (strcmp(p->libs[i].ns, ns) == 0) {
            snprintf(err, err_cap, TR("Este arquivo já está ligado com o namespace \"%s\": escolha outro."), ns);
            return -1;
        }
    }
    int lib = lib_new(p, path, sp, opt);
    if (lib < 0) {
        snprintf(err, err_cap, "%s", TR("Links demais neste arquivo."));
        return -1;
    }
    if (!lib_apply(s, env, lib, true, err, err_cap)) {
        p = s->pipe;
        memmove(&p->libs[lib], &p->libs[lib + 1], sizeof *p->libs * (size_t)(p->lib_count - lib - 1));
        p->lib_count--;
        return -1;
    }
    scene_evaluate(s, -1);
    return lib;
}

void pipeline_free_namespace(const Scene* s, const char* scene_path, const char* path, const char* base, char* out, size_t cap) {
    char abs[TL_PIPE_PATH_LEN], stem[TL_PIPE_NS_LEN], want[TL_PIPE_NS_LEN];
    pipe_abs_path(scene_path, path, abs, sizeof abs);
    ns_clean(base, stem, sizeof stem);
    if (!stem[0]) { // the file's name without its extension
        const char* a = strrchr(abs, '\\');
        const char* b = strrchr(abs, '/');
        const char* n = a > b ? a + 1 : b ? b + 1 : abs;
        char file[TL_PIPE_NAME_LEN];
        snprintf(file, sizeof file, "%s", n);
        char* dot = strrchr(file, '.');
        if (dot) *dot = '\0';
        ns_clean(file, stem, sizeof stem);
        if (!stem[0]) snprintf(stem, sizeof stem, "ref");
    }
    const PipelineData* p = s->pipe;
    for (int k = 1; k < 1000; k++) {
        if (k == 1) snprintf(want, sizeof want, "%s", stem);
        else snprintf(want, sizeof want, "%.*s%d", (int)sizeof stem - 5, stem, k);
        bool taken = false;
        for (int i = 0; p && i < p->lib_count && !taken; i++) taken = strcmp(p->libs[i].ns, want) == 0;
        if (!taken) break;
    }
    snprintf(out, cap, "%s", want);
}

int pipeline_append(Scene* s, const PipeEnv* env, const char* path, char* err, size_t err_cap) {
    char abs[TL_PIPE_PATH_LEN];
    pipe_abs_path(env ? env->scene_path : NULL, path, abs, sizeof abs);
    Scene ls;
    if (!lib_read(abs, NULL, &ls, err, err_cap)) return -1;
    int n = ls.object_count;
    if (!io_import_finish(s, &ls, NULL, NULL, err, err_cap)) return -1;
    return n;
}

bool pipeline_reload(Scene* s, const PipeEnv* env, int lib, char* err, size_t err_cap) {
    PipelineData* p = s->pipe;
    if (!p || lib < 0 || lib >= p->lib_count) return false;
    bool ok = lib_apply(s, env, lib, true, err, err_cap);
    p = s->pipe;
    if (ok && !p->libs[lib].layer) // what the layers gave the rebuilt objects
        for (int i = 0; i < p->lib_count; i++)
            if (i != lib && p->libs[i].layer) {
                char e[256];
                lib_apply(s, env, i, true, e, sizeof e);
                p = s->pipe;
            }
    if (ok) p->libs[lib].version++;
    scene_evaluate(s, -1);
    return ok;
}

bool pipeline_reload_all(Scene* s, const PipeEnv* env, char* err, size_t err_cap) {
    PipelineData* p = s->pipe;
    if (!p) return true;
    bool ok = true;
    for (int pass = 0; pass < 2; pass++) // base libraries first, then the layers
        for (int i = 0; i < s->pipe->lib_count; i++) {
            if (s->pipe->libs[i].layer != (pass == 1)) continue;
            char e[256] = "";
            if (lib_apply(s, env, i, true, e, sizeof e)) s->pipe->libs[i].version++;
            else if (ok) {
                ok = false;
                snprintf(err, err_cap, "%s", e);
            }
        }
    scene_evaluate(s, -1);
    return ok;
}

bool pipeline_relocate(Scene* s, const PipeEnv* env, int lib, const char* path, char* err, size_t err_cap) {
    PipelineData* p = s->pipe;
    if (!p || lib < 0 || lib >= p->lib_count) return false;
    PipeLib* L = &p->libs[lib];
    const char* sp = env ? env->scene_path : NULL;
    char abs[TL_PIPE_PATH_LEN];
    pipe_abs_path(sp, path, abs, sizeof abs);
    snprintf(L->abs_path, sizeof L->abs_path, "%s", abs);
    if (L->relative && sp && sp[0]) pipe_rel_path(sp, abs, L->path, sizeof L->path);
    else snprintf(L->path, sizeof L->path, "%s", abs);
    return pipeline_reload(s, env, lib, err, err_cap);
}

void pipeline_unlink(Scene* s, const PipeEnv* env, int lib, bool make_local) {
    PipelineData* p = s->pipe;
    if (!p || lib < 0 || lib >= p->lib_count) return;
    if (!make_local) {
        Cap* caps = NULL;
        DataCap* data = NULL;
        RefCap* refs = NULL;
        int nc = 0, nd = 0, nr = 0;
        lib_strip(s, env, lib, NULL, false, &caps, &nc, &data, &nd, &refs, &nr, NULL);
        for (int k = 0; k < nc; k++) cap_free(&caps[k]);
        for (int k = 0; k < nd; k++) {
            material_free(&data[k].mat);
            action_free(&data[k].act);
        }
        free(caps);
        free(data);
        free(refs);
        p = s->pipe;
    }
    remove_items_of(p, lib, -1);
    int w = 0; // the missing ones too
    for (int i = 0; i < p->item_count; i++)
        if (p->items[i].lib != lib) p->items[w++] = p->items[i];
    p->item_count = w;
    for (int i = 0; i < p->item_count; i++)
        if (p->items[i].lib > lib) p->items[i].lib--;
    memmove(&p->libs[lib], &p->libs[lib + 1], sizeof *p->libs * (size_t)(p->lib_count - lib - 1));
    p->lib_count--;
    p->revision++;
    rig_touch(s);
    scene_update_world(s);
}

bool pipeline_revert(Scene* s, const PipeEnv* env, int object, uint32_t cats, char* err, size_t err_cap) {
    int it = pipeline_object_item(s, object);
    if (it < 0) {
        snprintf(err, err_cap, "%s", TR("O objeto não é ligado."));
        return false;
    }
    s->pipe->items[it].revert |= cats;
    return pipeline_reload(s, env, s->pipe->items[it].lib, err, err_cap);
}

// After a file is read: its libraries, base ones first, with the overrides it saved.
void pipeline_resolve_loaded(Scene* s, const char* path) {
    PipelineData* p = s->pipe;
    if (!p || !p->lib_count) return;
    PipeEnv env = { .scene_path = path };
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < s->pipe->lib_count; i++) {
            if (s->pipe->libs[i].layer != (pass == 1)) continue;
            char e[256];
            lib_apply(s, &env, i, false, e, sizeof e);
        }
    // what the file saved as overrides is the state measured from now on
    for (int i = 0; i < s->object_count; i++) {
        int it = pipeline_object_item(s, i);
        if (it >= 0) s->pipe->items[it].revert = 0;
    }
    scene_update_curves(s);
    scene_update_world(s);
}

// ---------------------------------------------------------------------------
// File (fileio.c)
// ---------------------------------------------------------------------------

bool pipeline_mesh_stub(const Scene* s, int slot) {
    const PipelineData* p = s->pipe;
    if (!p || !p->item_count || slot < 0 || slot >= s->mesh_cap) return false;
    bool any = false;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->mesh != slot) continue;
        if (o->type != OBJ_MESH) return false;
        int it = find_item(p, PIPE_ITEM_OBJECT, o->name);
        if (it < 0 || (p->items[it].flags & PIPE_ITEM_MISSING)) return false; // local, or no library to read it again
        const PipeItem* pi = &p->items[it];
        if (pi->lib < 0 || pi->lib >= p->lib_count) return false;
        if (p->libs[pi->lib].status == PIPE_STATUS_MISSING || p->libs[pi->lib].status == PIPE_STATUS_ERROR) return false;
        if (!p->libs[pi->lib].proxy && item_needs_mesh(s, i, pi, item_overrides(s, i, pi))) return false;
        any = true;
    }
    return any;
}

static void clean_line(char* dst, size_t cap, const char* src) {
    snprintf(dst, cap, "%s", src);
    for (char* c = dst; *c; c++)
        if (*c == '\n' || *c == '\r') *c = ' ';
}

void pipeline_save_tlend(FILE* f, const Scene* s, const char* path) {
    const PipelineData* p = s->pipe;
    if (!p || (!p->lib_count && !p->department && p->allow == PIPE_ALL)) return;
    fprintf(f, "pipeline %d %u %d %d %d\n", p->department, p->allow, p->auto_reload ? 1 : 0, p->lib_count, p->item_count);
    for (int i = 0; i < p->lib_count; i++) {
        const PipeLib* L = &p->libs[i];
        fprintf(f, "plib %d %d %d %.6g %d %d %d %d %.6g %d", L->role, L->layer ? 1 : 0, L->proxy ? 1 : 0, L->proxy_ratio,
                L->relative ? 1 : 0, L->version, L->status, L->objects, L->change, L->dep_count);
        if (L->ns[0]) fprintf(f, " ns %s", L->ns); // I46: only when the reference has a namespace
        fputc('\n', f);
        char stored[TL_PIPE_PATH_LEN];
        if (L->relative && path && path[0] && L->abs_path[0]) pipe_rel_path(path, L->abs_path, stored, sizeof stored);
        else snprintf(stored, sizeof stored, "%s", L->abs_path[0] ? L->abs_path : L->path);
        char line[TL_PIPE_PATH_LEN];
        clean_line(line, sizeof line, stored);
        fprintf(f, "plibpath %s\n", line);
        clean_line(line, sizeof line, L->abs_path);
        fprintf(f, "plibabs %s\n", line);
        for (int d = 0; d < L->dep_count; d++) {
            clean_line(line, sizeof line, L->deps[d].path);
            fprintf(f, "pdep %lld %llu %s\n", (long long)L->deps[d].mtime, (unsigned long long)L->deps[d].size, line);
        }
    }
    for (int i = 0; i < p->item_count; i++) {
        const PipeItem* it = &p->items[i];
        uint32_t ov = item_overrides_now(s, it);
        fprintf(f, "pitem %d %d %d %u", it->kind, it->flags, it->lib, ov);
        for (int c = 0; c < PIPE_CAT_COUNT + 2; c++) fprintf(f, " %016llx", (unsigned long long)it->base[c]);
        char line[TL_PIPE_NAME_LEN];
        clean_line(line, sizeof line, it->name);
        fprintf(f, "\npiname %s\n", line);
        clean_line(line, sizeof line, it->lib_name);
        fprintf(f, "pilib %s\n", line);
    }
    fprintf(f, "pend\n");
}

static bool pline(FILE* f, char** line, size_t* cap) {
    size_t n = 0;
    int c;
    if (!*line) {
        *cap = 256;
        *line = malloc(*cap);
        if (!*line) return false;
    }
    while ((c = fgetc(f)) != EOF && c != '\n') {
        if (n + 1 >= *cap) {
            char* nl = realloc(*line, *cap * 2);
            if (!nl) return false;
            *line = nl;
            *cap *= 2;
        }
        (*line)[n++] = (char)c;
    }
    if (n && (*line)[n - 1] == '\r') n--;
    (*line)[n] = 0;
    return c != EOF || n > 0;
}

static bool tail_after(const char* line, const char* tag, char* out, size_t cap) {
    size_t n = strlen(tag);
    if (strncmp(line, tag, n) != 0 || (line[n] != ' ' && line[n] != 0)) return false;
    snprintf(out, cap, "%s", line[n] ? line + n + 1 : "");
    return true;
}

bool pipeline_load_tlend(FILE* f, char** line, size_t* cap, Scene* s, const char* path) {
    (void)path;
    int dep = 0, aut = 0, nl = 0, ni = 0;
    unsigned allow = PIPE_ALL;
    if (sscanf(*line, "pipeline %d %u %d %d %d", &dep, &allow, &aut, &nl, &ni) != 5 || nl < 0 || nl > TL_PIPE_MAX_LIBS ||
        ni < 0 || ni > 10000000)
        return false;
    PipelineData* p = scene_pipeline(s);
    if (!p) return false;
    p->department = dep >= 0 && dep < PIPE_ROLE_COUNT ? dep : 0;
    p->allow = allow & PIPE_ALL;
    p->auto_reload = aut != 0;
    p->libs = nl ? calloc((size_t)nl, sizeof *p->libs) : NULL;
    p->items = ni ? calloc((size_t)ni, sizeof *p->items) : NULL;
    if ((nl && !p->libs) || (ni && !p->items)) return false;
    p->lib_cap = nl;
    p->item_cap = ni;
    for (int i = 0; i < nl; i++) {
        PipeLib* L = &p->libs[i];
        int layer, proxy, rel, nd;
        if (!pline(f, line, cap) ||
            sscanf(*line, "plib %d %d %d %f %d %d %d %d %f %d", &L->role, &layer, &proxy, &L->proxy_ratio, &rel, &L->version,
                   &L->status, &L->objects, &L->change, &nd) != 10 ||
            nd < 0 || nd > TL_PIPE_MAX_DEPS)
            return false;
        L->layer = layer != 0;
        L->proxy = proxy != 0;
        L->relative = rel != 0;
        const char* nst = strstr(*line, " ns ");
        if (nst) ns_clean(nst + 4, L->ns, sizeof L->ns); // I46
        if (L->role < 0 || L->role >= PIPE_ROLE_COUNT) L->role = 0;
        if (!pline(f, line, cap) || !tail_after(*line, "plibpath", L->path, sizeof L->path)) return false;
        if (!pline(f, line, cap) || !tail_after(*line, "plibabs", L->abs_path, sizeof L->abs_path)) return false;
        for (int d = 0; d < nd; d++) {
            long long mt;
            unsigned long long sz;
            int off = 0;
            if (!pline(f, line, cap) || sscanf(*line, "pdep %lld %llu %n", &mt, &sz, &off) != 2 || !off) return false;
            PipeDep* D = &L->deps[L->dep_count++];
            D->mtime = mt;
            D->size = sz;
            snprintf(D->path, sizeof D->path, "%s", *line + off);
        }
        p->lib_count++;
    }
    for (int i = 0; i < ni; i++) {
        PipeItem* it = &p->items[i];
        int kind, flags, lib;
        unsigned ov;
        int off = 0;
        if (!pline(f, line, cap) || sscanf(*line, "pitem %d %d %d %u%n", &kind, &flags, &lib, &ov, &off) != 4) return false;
        const char* q = *line + off;
        for (int c = 0; c < PIPE_CAT_COUNT + 2; c++) {
            char* end;
            it->base[c] = strtoull(q, &end, 16);
            if (end == q) break; // older lists: fewer hashes
            q = end;
        }
        it->kind = (uint8_t)kind;
        it->flags = (uint8_t)flags;
        it->lib = lib >= 0 && lib < p->lib_count ? lib : 0;
        it->ov = ov & PIPE_ALL;
        if (!pline(f, line, cap) || !tail_after(*line, "piname", it->name, sizeof it->name)) return false;
        if (!pline(f, line, cap) || !tail_after(*line, "pilib", it->lib_name, sizeof it->lib_name)) return false;
        p->item_count++;
    }
    if (!pline(f, line, cap) || strcmp(*line, "pend") != 0) return false;
    return true;
}
