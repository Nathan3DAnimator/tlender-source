// A scene inside another (scene_embed.h): the embeds' data, their matrices, the views of the shown scenes and the
// render scene with them.
#include "scene_embed.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "platform.h"
#include "render.h"
#include "scene.h"
#include "scene_set.h"

// --- Names -----------------------------------------------------------------------------------------------------------

const char* embed_mode_name(int mode) {
    switch (mode) {
    case EMBED_INSTANCE: return N_("Instância");
    case EMBED_BACKGROUND: return N_("Fundo");
    case EMBED_OVERLAY: return N_("Sobreposição (UI)");
    case EMBED_SHADOW: return N_("Shadow catcher");
    default: return "?";
    }
}

const char* embed_mode_tip(int mode) {
    switch (mode) {
    case EMBED_INSTANCE: return N_("Os objetos da outra cena dentro desta, com uma transformação, iluminados por esta");
    case EMBED_BACKGROUND: return N_("A outra cena atrás desta, com o mundo e as luzes dela (uma camada sob esta no render)");
    case EMBED_OVERLAY: return N_("A outra cena por cima desta, como uma interface (HUD, logo), com o mundo e as luzes dela");
    case EMBED_SHADOW: return N_("Os objetos da outra cena recebem a sombra desta (shadow catcher para a composição)");
    default: return "";
    }
}

const char* embed_space_name(int space) {
    switch (space) {
    case EMBED_SPACE_WORLD: return N_("Origem do mundo");
    case EMBED_SPACE_OBJECT: return N_("Seguir um objeto");
    case EMBED_SPACE_CAMERA: return N_("Presa à câmera");
    default: return "?";
    }
}

// --- Data ------------------------------------------------------------------------------------------------------------

static int default_space(int mode) { return mode == EMBED_OVERLAY ? EMBED_SPACE_CAMERA : EMBED_SPACE_WORLD; }

void scene_embed_default(SceneEmbed* e, int mode) {
    memset(e, 0, sizeof *e);
    e->mode = (uint8_t)(mode >= 0 && mode < EMBED_MODE_COUNT ? mode : EMBED_INSTANCE);
    e->space = (uint8_t)default_space(e->mode);
    e->enabled = e->show_viewport = e->show_render = true;
    e->animate = true;
    e->scale = v3(1, 1, 1);
    e->opacity = 1.0f;
}

void scene_embed_set_mode(SceneEmbed* e, int mode) {
    if (mode < 0 || mode >= EMBED_MODE_COUNT || mode == e->mode) return;
    if (e->space == default_space(e->mode)) e->space = (uint8_t)default_space(mode);
    e->mode = (uint8_t)mode;
}

int scene_embed_count(const Scene* s) { return s->embeds ? s->embeds->count : 0; }

const Scene* scene_embed_source(const Scene* live, const SceneEmbed* e) {
    const SceneSet* set = live->scenes;
    if (!set || !e) return NULL;
    int k = scene_set_find_uid(set, e->scene_uid);
    if (k < 0) k = scene_set_find(set, e->scene_name);
    if (k < 0 || k == set->active || scene_set_same_content(set, k, set->active)) return NULL;
    return scene_set_content(live, k);
}

// Does the scene of slot k show the scene `target` (uid) through its embeds, up to the depth limit?
static bool shows(const SceneSet* set, int k, uint32_t target, int depth) {
    if (depth > TL_EMBED_DEPTH || k < 0 || k >= set->count) return false;
    int o = scene_set_owner(set, k);
    const Scene* s = set->slots[k].parked;
    if (!s) return false; // the live scene (k == active) is the one asking
    (void)o;
    for (int i = 0; s->embeds && i < s->embeds->count; i++) {
        const SceneEmbed* e = &s->embeds->items[i];
        int j = scene_set_find_uid(set, e->scene_uid);
        if (j < 0) continue;
        if (set->slots[j].uid == target || scene_set_same_content(set, j, scene_set_find_uid(set, target))) return true;
        if (shows(set, j, target, depth + 1)) return true;
    }
    return false;
}

bool scene_embed_allowed(const Scene* live, int slot) {
    const SceneSet* set = live->scenes;
    if (!set || slot < 0 || slot >= set->count || slot == set->active) return false;
    if (scene_set_same_content(set, slot, set->active)) return false;
    return !shows(set, slot, set->slots[set->active].uid, 0);
}

int scene_embed_add(Scene* s, int slot, int mode) {
    if (!scene_embed_allowed(s, slot)) return -1;
    if (!s->embeds) {
        s->embeds = calloc(1, sizeof *s->embeds);
        if (!s->embeds) return -1;
    }
    SceneEmbeds* l = s->embeds;
    if (l->count >= TL_MAX_EMBEDS) return -1;
    SceneEmbed* e = &l->items[l->count];
    scene_embed_default(e, mode);
    const SceneSlot* sl = &s->scenes->slots[slot];
    e->scene_uid = sl->uid;
    snprintf(e->scene_name, sizeof e->scene_name, "%s", sl->name);
    snprintf(e->name, sizeof e->name, "%s", sl->name);
    l->active = l->count;
    return l->count++;
}

void scene_embed_remove(Scene* s, int index) {
    SceneEmbeds* l = s->embeds;
    if (!l || index < 0 || index >= l->count) return;
    scene_embed_runtime_free(s); // its views go (the rest are made again)
    memmove(&l->items[index], &l->items[index + 1], sizeof l->items[0] * (size_t)(l->count - index - 1));
    l->count--;
    if (l->active >= l->count) l->active = l->count - 1;
    if (l->active < 0) l->active = 0;
}

static int find_object(const Scene* s, const char* name) {
    for (int i = 0; name && name[0] && i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

bool scene_embed_matrix(const Scene* live, const SceneEmbed* e, mat4* out) {
    mat4 t = mat4_trs(e->loc, e->rot, e->scale);
    mat4 base = mat4_identity();
    bool ok = true;
    if (e->space == EMBED_SPACE_OBJECT) {
        int o = find_object(live, e->follow);
        if (o >= 0) base = object_matrix(&live->objects[o]);
        else ok = false;
    } else if (e->space == EMBED_SPACE_CAMERA) {
        int ca = render_find_camera(live);
        if (ca >= 0) {
            base = object_matrix(&live->objects[ca]);
            const Scene* b = scene_embed_source(live, e);
            int cb = b ? render_find_camera(b) : -1;
            mat4 inv;
            if (cb >= 0 && mat4_inverse(object_matrix(&b->objects[cb]), &inv)) base = mat4_mul(base, inv);
        } else ok = false;
    }
    *out = mat4_mul(base, t);
    return ok;
}

static uint64_t hash_bytes(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

uint64_t scene_embed_hash(const Scene* live) {
    const SceneEmbeds* l = live->embeds;
    if (!l || !l->count) return 0;
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < l->count; i++) {
        const SceneEmbed* e = &l->items[i];
        h = hash_bytes(h, e, sizeof *e);
        mat4 m;
        scene_embed_matrix(live, e, &m);
        h = hash_bytes(h, m.m, sizeof m.m);
        const Scene* b = scene_embed_source(live, e);
        uintptr_t bp = (uintptr_t)b;
        h = hash_bytes(h, &bp, sizeof bp);
        if (b) h = hash_bytes(h, &b->frame_current, sizeof b->frame_current);
    }
    return h;
}

// --- Runtime ---------------------------------------------------------------------------------------------------------

static void (*g_release)(void* user, Mesh* m);
static void* g_release_user;

void scene_embed_set_release(void (*release)(void* user, Mesh* m), void* user) {
    g_release = release;
    g_release_user = user;
}

typedef struct ViewSrc {
    const Mesh* src;  // the evaluated mesh of B the view shows
    uint64_t key;     // what it was made from (revision, deformation)
} ViewSrc;

typedef struct EmbedView {
    bool used;
    const Scene* b;   // the scene shown (parked: stable while A is live)
    uint64_t key;     // what the view scene was made from
    int frame;        // B's frame it shows
    Scene x;          // B's objects at their matrix in A: objects, mesh views, materials (shallow); no other data
    ViewSrc* src;     // per mesh slot of x
    uint32_t tris;
} EmbedView;

typedef struct EmbedRuntime {
    EmbedView views[TL_MAX_EMBEDS];
    int render_depth; // scene_embed_begin_render nesting
    // the live scene's own arrays while the render scene is in its place
    Object* objects;
    int object_count, object_cap;
    Mesh* meshes;
    int mesh_cap, mesh_hint;
    Material* materials;
    int material_count, material_cap;
    // the render scene's arrays (kept between builds)
    Object* r_objects;
    int r_object_cap;
    Mesh* r_meshes;
    int r_mesh_cap;
    Material* r_materials;
    int r_material_cap;
    double update_ms;
    uint32_t rebuilds;
} EmbedRuntime;

static EmbedRuntime* runtime(Scene* s) {
    if (!s->embed_rt) s->embed_rt = calloc(1, sizeof(EmbedRuntime));
    return s->embed_rt;
}

static void view_release_meshes(EmbedView* v, int from) {
    for (int i = from; i < v->x.mesh_cap; i++) {
        if (!v->x.meshes[i].used) continue;
        if (g_release) g_release(g_release_user, &v->x.meshes[i]);
        memset(&v->x.meshes[i], 0, sizeof v->x.meshes[i]);
    }
}

static void view_free(EmbedView* v) {
    if (!v->used) return;
    view_release_meshes(v, 0);
    free(v->x.objects);
    free(v->x.meshes);
    free(v->x.materials); // shallow copies: the trees are B's
    free(v->src);
    memset(v, 0, sizeof *v);
}

void scene_embed_runtime_free(Scene* s) {
    EmbedRuntime* rt = s->embed_rt;
    if (!rt) return;
    if (rt->render_depth > 0) { // freed inside a render build: the scene's own arrays first
        rt->render_depth = 1;
        scene_embed_end_render(s);
    }
    for (int i = 0; i < TL_MAX_EMBEDS; i++) view_free(&rt->views[i]);
    free(rt->r_objects);
    free(rt->r_meshes);
    free(rt->r_materials);
    free(rt);
    s->embed_rt = NULL;
}

// A view of a mesh: its data shared (B can't change while A is live), its GPU state its own (none yet)
static void mesh_view(Mesh* v, const Mesh* src) {
    *v = *src;
    memset(&v->ov_cw_pos, 0, sizeof v->ov_cw_pos);
    memset(&v->ov_cw_sel, 0, sizeof v->ov_cw_sel);
    memset(&v->ov_cw_tri, 0, sizeof v->ov_cw_tri);
    memset(&v->ov_vis_eidx, 0, sizeof v->ov_vis_eidx);
    memset(&v->ov_vis_tri, 0, sizeof v->ov_vis_tri);
    memset(&v->wp_vbo, 0, sizeof v->wp_vbo);
    memset(&v->tex_vbo, 0, sizeof v->tex_vbo);
    memset(&v->tex_ibo, 0, sizeof v->tex_ibo);
    memset(&v->pick_ibo, 0, sizeof v->pick_ibo);
    memset(&v->proxy_ibo, 0, sizeof v->proxy_ibo);
    memset(&v->vbo, 0, sizeof v->vbo);
    memset(&v->ibo, 0, sizeof v->ibo);
    memset(&v->ebo, 0, sizeof v->ebo);
    memset(&v->ov_pos, 0, sizeof v->ov_pos);
    memset(&v->ov_sel, 0, sizeof v->ov_sel);
    memset(&v->ov_eidx, 0, sizeof v->ov_eidx);
    memset(&v->ov_tri, 0, sizeof v->ov_tri);
    memset(&v->ov_seam, 0, sizeof v->ov_seam);
    memset(&v->ov_dot_pos, 0, sizeof v->ov_dot_pos);
    memset(&v->ov_dot_sel, 0, sizeof v->ov_dot_sel);
    memset(&v->ov_sharp, 0, sizeof v->ov_sharp);
    memset(&v->ov_crease, 0, sizeof v->ov_crease);
    memset(&v->ov_bevel, 0, sizeof v->ov_bevel);
    v->wp_key = v->tex_key = v->pick_ibo_key = 0;
    v->proxy_count = v->proxy_rev = 0;
    v->ov_cw_count = v->ov_cw_tri_count = v->ov_cw_serial = 0;
    v->ov_topo = v->ov_tri_topo = 0;
    v->ov_sel_last = v->ov_dot_last = NULL;
    v->skin = NULL;
    v->skin_serial = v->skin_lines_serial = 0;
    v->dirty = NULL;
    v->deformed = NULL; // the view is of the evaluated mesh itself
    v->deform_on = false;
    v->mod_cache = NULL;
    v->gpu_dirty = true;
    v->gpu_moved_only = v->gpu_partial_dirty = false;
    v->ebo_stale = true;
    v->overlay_dirty = true;
    v->refcount = 1;
    v->used = true;
}

static uint64_t mesh_key(const Mesh* base, const Mesh* m) {
    uint64_t h = 1469598103934665603ull;
    uintptr_t p = (uintptr_t)m;
    h = hash_bytes(h, &p, sizeof p);
    h = hash_bytes(h, &m->revision, sizeof m->revision);
    h = hash_bytes(h, &m->rvert_count, sizeof m->rvert_count);
    h = hash_bytes(h, &base->deform_key, sizeof base->deform_key);
    uintptr_t co = (uintptr_t)m->co;
    h = hash_bytes(h, &co, sizeof co);
    return h;
}

static bool shown(const SceneEmbed* e) { return e->enabled && (e->show_viewport || e->show_render); }

// B's objects at the matrix into the view scene x. The mesh views whose source did not change keep their GPU buffers.
static bool view_build(EmbedView* v, const Scene* b, mat4 m) {
    Scene* x = &v->x;
    // the old mesh views by source, to keep
    int old_cap = x->mesh_cap;
    Mesh* old_meshes = x->meshes;
    ViewSrc* old_src = v->src;
    x->meshes = NULL;
    x->mesh_cap = 0;
    v->src = NULL;
    int n = 0, nm = 0;
    for (int i = 0; i < b->object_count; i++) {
        const Object* o = &b->objects[i];
        if (!(o->visible || object_renders(o))) continue;
        if (object_has_mesh(o) || o->type == OBJ_LIGHT) n++;
        if (object_has_mesh(o)) nm++;
    }
    if (n > x->object_cap) {
        Object* no = realloc(x->objects, sizeof *no * (size_t)n);
        if (!no) goto fail;
        x->objects = no;
        x->object_cap = n;
    }
    x->meshes = calloc((size_t)(nm ? nm : 1), sizeof *x->meshes);
    v->src = calloc((size_t)(nm ? nm : 1), sizeof *v->src);
    if (!x->meshes || !v->src) goto fail;
    x->mesh_cap = nm;
    if (b->material_count > x->material_cap) {
        Material* nmat = realloc(x->materials, sizeof *nmat * (size_t)b->material_count);
        if (!nmat) goto fail;
        x->materials = nmat;
        x->material_cap = b->material_count;
    }
    if (b->material_count) memcpy(x->materials, b->materials, sizeof *x->materials * (size_t)b->material_count);
    x->material_count = b->material_count;
    x->render = b->render;
    x->frame_current = b->frame_current;
    x->active = -1;
    int k = 0, km = 0;
    v->tris = 0;
    for (int i = 0; i < b->object_count; i++) {
        const Object* o = &b->objects[i];
        if (!(o->visible || object_renders(o))) continue;
        if (!object_has_mesh(o) && o->type != OBJ_LIGHT) continue;
        Object* xo = &x->objects[k++];
        *xo = *o;
        mat4 w = mat4_mul(m, object_matrix(o));
        xo->parent = -1;
        xo->parent_type = PARENT_OBJECT;
        xo->parent_bone[0] = '\0';
        xo->parent_inv = xo->parent_mat = mat4_identity();
        xo->rot_pivot = xo->rot_pivot_t = xo->scale_pivot = xo->scale_pivot_t = v3(0, 0, 0);
        object_set_world_matrix(xo, w);
        xo->selected = xo->in_edit = false;
        xo->local_views = 0;
        xo->hide = false;
        xo->visible = o->visible;
        xo->hide_render = !object_renders(o);
        xo->coll_hide_render = xo->coll_hide_select = false;
        xo->rl_excluded = xo->rl_holdout = false;
        for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) xo->layer_action[l] = -1;
        xo->anim_graph = -1;
        xo->anim_graph_on = false;
        xo->deform_armature = -1;
        xo->deform_modifier = false;
        xo->cache_modifier = xo->cache_on = false;
        xo->instance_type = OBJ_INSTANCE_NONE;
        xo->instance_collection = -1;
        xo->armature = xo->curve = xo->hair = xo->volume = -1;
        xo->curve_key = 0;
        memset(&xo->rigid, 0, sizeof xo->rigid);
        memset(&xo->field, 0, sizeof xo->field);
        memset(&xo->collision, 0, sizeof xo->collision);
        memset(&xo->smoke, 0, sizeof xo->smoke);
        xo->lx.group = xo->lx.receivers = xo->lx.blockers = 0;
        xo->lx.ies = xo->lx.gobo = 0;
        xo->lx.solo = xo->lx.has_target = false;
        xo->lattice_u = xo->lattice_v = xo->lattice_w = 0;
        xo->show_splats = false;
        if (object_has_mesh(o)) {
            const Mesh* base = &b->meshes[o->mesh];
            const Mesh* em = object_eval_mesh(b, o);
            if (!em) em = base;
            uint64_t key = mesh_key(base, em);
            int keep = -1;
            for (int j = 0; old_src && j < old_cap && keep < 0; j++)
                if (old_meshes[j].used && old_src[j].src == em && old_src[j].key == key) keep = j;
            if (keep >= 0) { // the same mesh: its view and GPU buffers move over
                x->meshes[km] = old_meshes[keep];
                memset(&old_meshes[keep], 0, sizeof old_meshes[keep]);
            } else {
                mesh_view(&x->meshes[km], em);
            }
            v->src[km].src = em;
            v->src[km].key = key;
            v->tris += em->rindex_count / 3;
            xo->type = OBJ_MESH; // a curve shows its evaluated mesh
            xo->mesh = km++;
        } else {
            xo->mesh = -1;
        }
    }
    x->object_count = k;
    for (int j = 0; old_meshes && j < old_cap; j++) // the views no object shows any more
        if (old_meshes[j].used && g_release) g_release(g_release_user, &old_meshes[j]);
    free(old_meshes);
    free(old_src);
    return true;
fail:
    for (int j = 0; old_meshes && j < old_cap; j++)
        if (old_meshes[j].used && g_release) g_release(g_release_user, &old_meshes[j]);
    free(old_meshes);
    free(old_src);
    x->object_count = 0;
    return false;
}

void scene_embed_update(Scene* live) {
    const SceneEmbeds* l = live->embeds;
    if (!l || !l->count) {
        if (live->embed_rt && !live->embed_rt->render_depth) scene_embed_runtime_free(live);
        return;
    }
    EmbedRuntime* rt = runtime(live);
    if (!rt || rt->render_depth) return;
    double t0 = tl_time_seconds();
    for (int i = 0; i < TL_MAX_EMBEDS; i++) {
        EmbedView* v = &rt->views[i];
        const SceneEmbed* e = i < l->count ? &l->items[i] : NULL;
        Scene* b = e && shown(e) ? (Scene*)scene_embed_source(live, e) : NULL;
        if (!b) {
            view_free(v);
            continue;
        }
        if (v->used && v->b != b) view_free(v);
        // B plays with A: evaluated at A's frame (only while shown)
        int frame = e->animate ? live->frame_current + e->frame_offset : b->frame_current;
        if (e->animate && (b->frame_current != frame || !v->used)) {
            b->frame_current = frame;
            anim_evaluate_scene(b, (float)frame);
            scene_update_world(b);
            scene_evaluate(b, -1);
        } else if (!v->used) {
            scene_update_world(b);
            scene_evaluate(b, -1);
        }
        mat4 m;
        scene_embed_matrix(live, e, &m);
        uint64_t key = hash_bytes(1469598103934665603ull, m.m, sizeof m.m);
        key = hash_bytes(key, &frame, sizeof frame);
        key = hash_bytes(key, &b->object_count, sizeof b->object_count);
        if (v->used && v->key == key) continue;
        if (!v->used) {
            memset(v, 0, sizeof *v);
            scene_init_empty(&v->x);
            v->used = true;
        }
        v->b = b;
        v->frame = frame;
        if (!view_build(v, b, m)) {
            view_free(v);
            continue;
        }
        v->key = key;
        rt->rebuilds++;
    }
    rt->update_ms = (tl_time_seconds() - t0) * 1000.0;
}

int scene_embed_view_scenes(Scene* live, Scene** out, int cap) {
    const SceneEmbeds* l = live->embeds;
    EmbedRuntime* rt = live->embed_rt;
    if (!l || !rt) return 0;
    int n = 0;
    for (int i = 0; i < l->count && i < TL_MAX_EMBEDS && n < cap; i++) {
        const SceneEmbed* e = &l->items[i];
        if (!e->enabled || !e->show_viewport || !rt->views[i].used || !rt->views[i].x.object_count) continue;
        out[n++] = &rt->views[i].x;
    }
    return n;
}

static bool grow(void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int c = need + need / 2 + 4;
    void* q = realloc(*p, elem * (size_t)c);
    if (!q) return false;
    *p = q;
    *cap = c;
    return true;
}

static bool joins(const SceneEmbed* e, bool final) {
    if (!e->enabled) return false;
    if (final) return e->show_render && (e->mode == EMBED_INSTANCE || e->mode == EMBED_SHADOW);
    return e->show_viewport;
}

bool scene_embed_begin_render(Scene* live, bool final) {
    const SceneEmbeds* l = live->embeds;
    if (!l || !l->count) return false;
    EmbedRuntime* rt = live->embed_rt;
    if (rt && rt->render_depth) { // nested: already in
        rt->render_depth++;
        return true;
    }
    scene_embed_update(live);
    rt = live->embed_rt;
    if (!rt) return false;
    int add_o = 0, add_m = 0, add_mat = 0;
    for (int i = 0; i < l->count && i < TL_MAX_EMBEDS; i++) {
        const EmbedView* v = &rt->views[i];
        if (!v->used || !joins(&l->items[i], final)) continue;
        add_o += v->x.object_count;
        add_m += v->x.mesh_cap;
        add_mat += v->x.material_count;
    }
    if (!add_o) return false;
    int no = live->object_count + add_o, nm = live->mesh_cap + add_m, nmat = live->material_count + add_mat;
    if (!grow((void**)&rt->r_objects, &rt->r_object_cap, no, sizeof(Object)) ||
        !grow((void**)&rt->r_meshes, &rt->r_mesh_cap, nm, sizeof(Mesh)) ||
        !grow((void**)&rt->r_materials, &rt->r_material_cap, nmat ? nmat : 1, sizeof(Material)))
        return false;
    if (live->object_count) memcpy(rt->r_objects, live->objects, sizeof(Object) * (size_t)live->object_count);
    if (live->mesh_cap) memcpy(rt->r_meshes, live->meshes, sizeof(Mesh) * (size_t)live->mesh_cap);
    if (live->material_count) memcpy(rt->r_materials, live->materials, sizeof(Material) * (size_t)live->material_count);
    int o = live->object_count, mb = live->mesh_cap, ma = live->material_count;
    for (int i = 0; i < l->count && i < TL_MAX_EMBEDS; i++) {
        const SceneEmbed* e = &l->items[i];
        const EmbedView* v = &rt->views[i];
        if (!v->used || !joins(e, final)) continue;
        const Scene* x = &v->x;
        for (int k = 0; k < x->mesh_cap; k++) rt->r_meshes[mb + k] = x->meshes[k];
        for (int k = 0; k < x->material_count; k++) rt->r_materials[ma + k] = x->materials[k];
        for (int k = 0; k < x->object_count; k++) {
            Object* ro = &rt->r_objects[o++];
            *ro = x->objects[k];
            if (ro->mesh >= 0) ro->mesh += mb;
            for (int s = 0; s < TL_MAX_SLOTS; s++)
                if (ro->mat_slots[s] >= 0) ro->mat_slots[s] += ma;
            bool vis = final ? !ro->hide_render : ro->visible;
            ro->visible = vis;
            ro->hide_render = !vis;
            if (e->mode == EMBED_SHADOW && ro->type == OBJ_MESH) ro->is_shadow_catcher = true;
        }
        mb += x->mesh_cap;
        ma += x->material_count;
    }
    rt->objects = live->objects;
    rt->object_count = live->object_count;
    rt->object_cap = live->object_cap;
    rt->meshes = live->meshes;
    rt->mesh_cap = live->mesh_cap;
    rt->mesh_hint = live->mesh_hint;
    rt->materials = live->materials;
    rt->material_count = live->material_count;
    rt->material_cap = live->material_cap;
    live->objects = rt->r_objects;
    live->object_count = o;
    live->object_cap = rt->r_object_cap;
    live->meshes = rt->r_meshes;
    live->mesh_cap = mb;
    live->mesh_hint = mb; // nothing is allocated meanwhile; if it is, past the views
    live->materials = rt->r_materials;
    live->material_count = ma;
    live->material_cap = rt->r_material_cap;
    rt->render_depth = 1;
    return true;
}

void scene_embed_end_render(Scene* live) {
    EmbedRuntime* rt = live->embed_rt;
    if (!rt || rt->render_depth <= 0) return;
    if (--rt->render_depth > 0) return;
    // the arrays may have grown meanwhile (a build reserving room): kept as the render scene's
    rt->r_objects = live->objects;
    rt->r_object_cap = live->object_cap;
    rt->r_meshes = live->meshes;
    rt->r_mesh_cap = live->mesh_cap > rt->r_mesh_cap ? live->mesh_cap : rt->r_mesh_cap;
    rt->r_materials = live->materials;
    rt->r_material_cap = live->material_cap;
    // what the live scene's own objects and meshes got during the build (evaluations write into them) goes back
    if (rt->object_count) memcpy(rt->objects, live->objects, sizeof(Object) * (size_t)rt->object_count);
    if (rt->mesh_cap) memcpy(rt->meshes, live->meshes, sizeof(Mesh) * (size_t)rt->mesh_cap);
    live->objects = rt->objects;
    live->object_count = rt->object_count;
    live->object_cap = rt->object_cap;
    live->meshes = rt->meshes;
    live->mesh_cap = rt->mesh_cap;
    live->mesh_hint = rt->mesh_hint;
    live->materials = rt->materials;
    live->material_count = rt->material_count;
    live->material_cap = rt->material_cap;
}

int scene_embed_layers(const Scene* live, int* out, int cap) {
    const SceneEmbeds* l = live->embeds;
    int n = 0;
    for (int i = 0; l && i < l->count && n < cap; i++) {
        const SceneEmbed* e = &l->items[i];
        if (!e->enabled || !e->show_render || (e->mode != EMBED_BACKGROUND && e->mode != EMBED_OVERLAY)) continue;
        if (!scene_embed_source(live, e)) continue;
        out[n++] = i;
    }
    return n;
}

bool scene_embed_layer_camera(const Scene* live, int embed, int w, int h, RenderCamera* out) {
    const SceneEmbeds* l = live->embeds;
    if (!l || embed < 0 || embed >= l->count) return false;
    const SceneEmbed* e = &l->items[embed];
    int cam = render_find_camera(live);
    render_camera_from_scene(live, cam, w, h, out);
    mat4 m, inv;
    scene_embed_matrix(live, e, &m);
    if (!mat4_inverse(m, &inv)) return false;
    // B's space: positions through the inverse, the axes rotated (their lengths: the scale)
    vec3 x = mat4_mul_dir(inv, v3(1, 0, 0));
    float s = v3_len(x) > 1e-12f ? v3_len(x) : 1.0f;
    out->pos = mat4_mul_point(inv, out->pos);
    out->fwd = v3_norm(mat4_mul_dir(inv, out->fwd));
    out->right = v3_norm(mat4_mul_dir(inv, out->right));
    out->up = v3_norm(mat4_mul_dir(inv, out->up));
    if (out->ortho) out->half_w *= s, out->half_h *= s, out->off_x *= s, out->off_y *= s;
    out->aperture *= s;
    out->focus *= s;
    out->clip_start *= s;
    out->clip_end *= s;
    return true;
}

void scene_embed_composite(int mode, float opacity, float* a_rgb, float* a_alpha, const float* b_rgba, int w, int h) {
    if (!a_rgb || !b_rgba) return;
    float k = opacity < 0.0f ? 0.0f : opacity > 1.0f ? 1.0f : opacity;
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) {
        const float* b = b_rgba + i * 4;
        float* a = a_rgb + i * 3;
        float aa = a_alpha ? a_alpha[i] : 1.0f;
        float ba = b[3] * k;
        if (mode == EMBED_OVERLAY) { // B over A (premultiplied)
            for (int c = 0; c < 3; c++) a[c] = b[c] * k + a[c] * (1.0f - ba);
            if (a_alpha) a_alpha[i] = ba + aa * (1.0f - ba);
        } else { // Background: A over B
            for (int c = 0; c < 3; c++) a[c] = a[c] + b[c] * k * (1.0f - aa);
            if (a_alpha) a_alpha[i] = aa + ba * (1.0f - aa);
        }
    }
}

void scene_embed_stats(const Scene* live, EmbedStats* out) {
    memset(out, 0, sizeof *out);
    const EmbedRuntime* rt = live->embed_rt;
    if (!rt) return;
    for (int i = 0; i < TL_MAX_EMBEDS; i++) {
        const EmbedView* v = &rt->views[i];
        if (!v->used) continue;
        out->embeds_shown++;
        out->objects += v->x.object_count;
        out->meshes += v->x.mesh_cap;
        out->tris += v->tris;
    }
    out->update_ms = rt->update_ms;
    out->rebuilds = rt->rebuilds;
}
