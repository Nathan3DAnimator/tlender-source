// Destruction (destruction.h): fractured objects, glue, damage, activation, dynamic fracture, debris and the events.
#include "destruction.h"

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "collection.h"
#include "i18n.h"
#include "material.h"
#include "mesh.h"
#include "physics.h"
#include "platform.h"
#include "rigidbody.h"
#include "scene.h"
#include "sim.h"
#include "tasks.h"

// --- Settings ------------------------------------------------------------------------------------------------------

void destr_glue_defaults(DestrGlue* g) {
    memset(g, 0, sizeof *g);
    g->strength = 200.0f;
    g->cluster_strength = 4.0f;
    g->damage_spread = 0.35f;
    g->impact_damage = 0.5f;
    g->activate_on_hit = true;
    g->activate_impulse = 0.5f;
    g->dynamic_impulse = 5.0f;
    g->density = 2400.0f;
    g->friction = 0.6f;
    g->restitution = 0.1f;
    g->debris = true;
    g->debris_per_break = 6;
    g->debris_size = 0.15f;
    g->debris_life = 3.0f;
    g->debris_max = 2000;
}

void destr_glue_pattern(DestrGlue* g, int pattern) {
    switch (pattern) {
    case FRAC_PAT_GLASS: g->density = 2500.0f, g->strength = 60.0f, g->restitution = 0.05f, g->friction = 0.4f; break;
    case FRAC_PAT_WOOD: g->density = 700.0f, g->strength = 120.0f, g->restitution = 0.15f, g->friction = 0.7f; break;
    case FRAC_PAT_METAL: g->density = 7800.0f, g->strength = 900.0f, g->restitution = 0.2f, g->friction = 0.4f; break;
    default: g->density = 2400.0f, g->strength = 200.0f, g->restitution = 0.1f, g->friction = 0.6f; break;
    }
}

typedef struct GParam {
    const char* name;
    char type; // f float, i int, b bool
    size_t off;
} GParam;

#define GP(n, t, f) { n, t, offsetof(DestrGlue, f) }
static const GParam GPARAMS[] = {
    GP("strength", 'f', strength), GP("cluster_strength", 'f', cluster_strength), GP("clusters", 'i', clusters),
    GP("damage_spread", 'f', damage_spread), GP("damage_radius", 'f', damage_radius), GP("impact_damage", 'f', impact_damage),
    GP("activate_on_hit", 'b', activate_on_hit), GP("activate_impulse", 'f', activate_impulse),
    GP("anchor_height", 'f', anchor_height), GP("dynamic", 'b', dynamic), GP("dynamic_impulse", 'f', dynamic_impulse),
    GP("density", 'f', density), GP("friction", 'f', friction), GP("restitution", 'f', restitution), GP("debris", 'b', debris),
    GP("debris_per_break", 'i', debris_per_break), GP("debris_size", 'f', debris_size), GP("debris_life", 'f', debris_life),
    GP("debris_max", 'i', debris_max),
    GP("explode_speed", 'f', explode_speed),
};
#undef GP

int destr_glue_params(const DestrGlue* g, char* out, int cap) {
    int w = 0;
    if (cap > 0) out[0] = 0;
    for (size_t i = 0; i < sizeof GPARAMS / sizeof *GPARAMS; i++) {
        const GParam* p = &GPARAMS[i];
        const char* b = (const char*)g + p->off;
        char val[48];
        if (p->type == 'f') snprintf(val, sizeof val, "%.9g", *(const float*)b);
        else if (p->type == 'i') snprintf(val, sizeof val, "%d", *(const int*)b);
        else snprintf(val, sizeof val, "%d", *(const bool*)b ? 1 : 0);
        int k = snprintf(out + w, cap > w ? (size_t)(cap - w) : 0, "%s%s=%s", w ? ";" : "", p->name, val);
        if (k > 0) w += k;
    }
    return w;
}

void destr_glue_set_params(DestrGlue* g, const char* list) {
    const char* s = list;
    while (s && *s) {
        const char* e = strchr(s, ';');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        char item[128];
        if (len >= sizeof item) len = sizeof item - 1;
        memcpy(item, s, len);
        item[len] = 0;
        char* eq = strchr(item, '=');
        if (eq) {
            *eq = 0;
            for (size_t i = 0; i < sizeof GPARAMS / sizeof *GPARAMS; i++) {
                const GParam* p = &GPARAMS[i];
                if (strcmp(p->name, item) != 0) continue;
                char* b = (char*)g + p->off;
                if (p->type == 'f') *(float*)b = (float)atof(eq + 1);
                else if (p->type == 'i') *(int*)b = atoi(eq + 1);
                else *(bool*)b = atoi(eq + 1) != 0;
            }
        }
        s = e ? e + 1 : NULL;
    }
}

// --- Data -----------------------------------------------------------------------------------------------------------

static void destructible_free(Destructible* d) {
    free(d->pieces);
    free(d->glues);
    d->pieces = NULL;
    d->glues = NULL;
    d->piece_count = d->glue_count = 0;
}

static void runtime_free(struct DestructionRuntime* rt);

DestructionData* destruction_data(Scene* s) {
    if (!s->destruction) {
        s->destruction = calloc(1, sizeof *s->destruction);
        if (s->destruction) s->destruction->next_id = 1;
    }
    return s->destruction;
}

void destruction_data_free(DestructionData* d) {
    if (!d) return;
    for (int i = 0; i < d->count; i++) destructible_free(&d->items[i]);
    free(d->items);
    runtime_free(d->rt);
    free(d);
}

DestructionData* destruction_data_copy(const DestructionData* d) {
    if (!d) return NULL;
    DestructionData* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    *c = *d;
    c->rt = NULL;
    c->items = d->count ? malloc((size_t)d->count * sizeof *c->items) : NULL;
    c->cap = d->count;
    if (d->count && !c->items) {
        free(c);
        return NULL;
    }
    for (int i = 0; i < d->count; i++) {
        Destructible* t = &c->items[i];
        *t = d->items[i];
        t->pieces = t->piece_count ? malloc((size_t)t->piece_count * sizeof *t->pieces) : NULL;
        t->glues = t->glue_count ? malloc((size_t)t->glue_count * sizeof *t->glues) : NULL;
        if (t->pieces) memcpy(t->pieces, d->items[i].pieces, (size_t)t->piece_count * sizeof *t->pieces);
        else t->piece_count = 0;
        if (t->glues) memcpy(t->glues, d->items[i].glues, (size_t)t->glue_count * sizeof *t->glues);
        else t->glue_count = 0;
    }
    return c;
}

const Destructible* destruction_get(const Scene* s, int index) {
    const DestructionData* d = s->destruction;
    return d && index >= 0 && index < d->count ? &d->items[index] : NULL;
}

Destructible* destruction_get_mut(Scene* s, int index) {
    DestructionData* d = s->destruction;
    return d && index >= 0 && index < d->count ? &d->items[index] : NULL;
}

static int find_object(const Scene* s, const char* name) {
    if (!name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

int destruction_find_source(const Scene* s, int object) {
    const DestructionData* d = s->destruction;
    if (!d || object < 0 || object >= s->object_count) return -1;
    for (int i = 0; i < d->count; i++)
        if (strcmp(d->items[i].object, s->objects[object].name) == 0) return i;
    return -1;
}

int destruction_find_object(const Scene* s, int object) {
    const DestructionData* d = s->destruction;
    if (!d || object < 0 || object >= s->object_count) return -1;
    int src = destruction_find_source(s, object);
    if (src >= 0) return src;
    uint32_t c = s->objects[object].rigid.cluster;
    for (int i = 0; c && i < d->count; i++)
        if (d->items[i].id == c) return i;
    for (int i = 0; i < d->count; i++)
        if (strcmp(d->items[i].debris_object, s->objects[object].name) == 0) return i;
    return -1;
}

void destruction_object_renamed(Scene* s, const char* old_name, const char* new_name) {
    DestructionData* d = s->destruction;
    if (!d) return;
    for (int i = 0; i < d->count; i++) {
        Destructible* t = &d->items[i];
        if (strcmp(t->object, old_name) == 0) snprintf(t->object, sizeof t->object, "%s", new_name);
        if (strcmp(t->debris_object, old_name) == 0) snprintf(t->debris_object, sizeof t->debris_object, "%s", new_name);
        for (int k = 0; k < t->piece_count; k++)
            if (strcmp(t->pieces[k].name, old_name) == 0) snprintf(t->pieces[k].name, sizeof t->pieces[k].name, "%s", new_name);
    }
    d->revision++;
}

// --- Runtime (the simulation's state and cache) --------------------------------------------------------------------

typedef struct Chip {
    float p[3], v[3];
    float age;   // seconds, < 0: free
    float size;
    float spin;  // radians per second
    float ang;
} Chip;

typedef struct DFrame {
    int frame;
    uint8_t* blob;  // glue broken bits, glue scales, piece active bits, swapped, chips, events
    size_t size;
} DFrame;

typedef struct DItem {
    uint32_t id;
    uint64_t key;        // structure: pieces, glue, objects, constraints
    int* obj;            // piece -> object (-1)
    int* con;            // glue -> constraint (-1)
    int* pg_start;       // piece -> its glue (CSR)
    int* pg;
    int src_obj, debris_obj;
    // the live state
    float* scale;        // glue: threshold scale (damage)
    uint8_t* broken;     // glue
    uint8_t* active;     // piece: dynamic (woken)
    bool swapped;
    Chip* chips;
    int chip_cap, chip_next;
    uint64_t debris_drawn; // key of the chips the debris mesh shows (the same: nothing written, the Rendered viewport stays)
    int last_frame;      // the frame of the live state (INT32_MIN: none)
    // cache
    DFrame* frames;      // sorted by frame
    int nframes, cframes;
    size_t cache_bytes;
    bool baked;
    double ms_step;
    int broken_count, active_count;
} DItem;

struct DestructionRuntime {
    DItem* items;
    int count;
    DestrEvent* events;
    int nevents, cevents;
    int catching; // catch_up running (no nested jumps)
};

static void ditem_free(DItem* it) {
    free(it->obj);
    free(it->con);
    free(it->pg_start);
    free(it->pg);
    free(it->scale);
    free(it->broken);
    free(it->active);
    free(it->chips);
    for (int f = 0; f < it->nframes; f++) free(it->frames[f].blob);
    free(it->frames);
    memset(it, 0, sizeof *it);
}

static void runtime_free(struct DestructionRuntime* rt) {
    if (!rt) return;
    for (int i = 0; i < rt->count; i++) ditem_free(&rt->items[i]);
    free(rt->items);
    free(rt->events);
    free(rt);
}

static struct DestructionRuntime* runtime_of(Scene* s) {
    DestructionData* d = s->destruction;
    if (!d) return NULL;
    if (!d->rt) d->rt = calloc(1, sizeof *d->rt);
    return d->rt;
}

void destruction_push_event(Scene* s, const DestrEvent* e) {
    if (!destruction_data(s)) return;
    struct DestructionRuntime* rt = runtime_of(s);
    if (!rt) return;
    if (rt->nevents == rt->cevents) {
        int c = rt->cevents ? rt->cevents * 2 : 64;
        DestrEvent* n = realloc(rt->events, (size_t)c * sizeof *n);
        if (!n) return;
        rt->events = n;
        rt->cevents = c;
    }
    rt->events[rt->nevents++] = *e;
}

int destruction_frame_events(const Scene* s, const DestrEvent** out) {
    const DestructionData* d = s->destruction;
    if (!d || !d->rt) {
        if (out) *out = NULL;
        return 0;
    }
    if (out) *out = d->rt->events;
    return d->rt->nevents;
}

static DestrContactSource g_contact_src;
static DestrBreakSource g_break_src;

void destruction_set_event_sources(DestrContactSource contacts, DestrBreakSource breaks) {
    g_contact_src = contacts;
    g_break_src = breaks;
}

static int read_contacts(const Scene* s, const RigidContact** out) {
    return g_contact_src ? g_contact_src(s, out) : rigid_frame_contacts(s, out);
}
static int read_breaks(const Scene* s, const RigidBreak** out) { return g_break_src ? g_break_src(s, out) : rigid_frame_breaks(s, out); }

// --- Interior material ------------------------------------------------------------------------------------------------

static int interior_material(Scene* s, int pattern) {
    static const char* const names[FRAC_PAT_COUNT] = { "Interior pedra", "Interior vidro", "Interior madeira", "Interior metal",
                                                       "Interior" };
    const char* name = names[pattern >= 0 && pattern < FRAC_PAT_COUNT ? pattern : FRAC_PAT_PLAIN];
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    int m = scene_add_material(s, name);
    if (m < 0) return -1;
    NodeTree* t = s->materials[m].tree;
    int p = t ? nodetree_surface_principled(t) : -1;
    if (p >= 0) {
        Node* n = &t->nodes[p];
        static const float col[FRAC_PAT_COUNT][3] = {
            { 0.42f, 0.40f, 0.37f }, { 0.92f, 0.96f, 0.95f }, { 0.58f, 0.40f, 0.23f }, { 0.62f, 0.62f, 0.64f }, { 0.6f, 0.6f, 0.6f }
        };
        int k = pattern >= 0 && pattern < FRAC_PAT_COUNT ? pattern : FRAC_PAT_PLAIN;
        n->in[0][0] = col[k][0], n->in[0][1] = col[k][1], n->in[0][2] = col[k][2]; // Base Color
        n->in[2][0] = k == FRAC_PAT_GLASS ? 0.05f : (k == FRAC_PAT_METAL ? 0.35f : 0.9f); // Roughness
        if (k == FRAC_PAT_METAL) n->in[1][0] = 1.0f;                                     // Metallic
        if (k == FRAC_PAT_GLASS) n->in[17][0] = 1.0f;                                    // Transmission Weight
    }
    return m;
}

// --- Fracture ---------------------------------------------------------------------------------------------------------

typedef struct FreedList {
    int* idx;
    int count, cap;
} FreedList;
static FreedList g_freed; // meshes left without users by the destruction's deletions (the app releases them)

int destruction_take_freed_meshes(Scene* s, int* out, int cap) {
    (void)s;
    int n = g_freed.count < cap ? g_freed.count : cap;
    memcpy(out, g_freed.idx, (size_t)n * sizeof *out);
    memmove(g_freed.idx, g_freed.idx + n, (size_t)(g_freed.count - n) * sizeof *g_freed.idx);
    g_freed.count -= n;
    return n;
}

// Deletes the objects marked (selection kept on the others).
static void delete_objects(Scene* s, const uint8_t* mark) {
    int n = s->object_count, any = 0;
    bool* sel = malloc((size_t)(n ? n : 1) * sizeof *sel);
    if (!sel) return;
    for (int i = 0; i < n; i++) {
        sel[i] = s->objects[i].selected;
        s->objects[i].selected = mark[i] != 0;
        any += mark[i] != 0;
    }
    if (any) {
        int* freed = malloc((size_t)any * sizeof *freed);
        int nf = freed ? scene_delete_selected(s, freed, any) : 0;
        for (int k = 0; k < nf; k++) {
            if (g_freed.count == g_freed.cap) {
                int c = g_freed.cap ? g_freed.cap * 2 : 64;
                int* ni = realloc(g_freed.idx, (size_t)c * sizeof *ni);
                if (!ni) break;
                g_freed.idx = ni;
                g_freed.cap = c;
            }
            g_freed.idx[g_freed.count++] = freed[k];
        }
        free(freed);
    }
    // the survivors' selection (indices moved: walk both)
    for (int i = 0, w = 0; i < n; i++) {
        if (mark[i]) continue;
        if (w < s->object_count) s->objects[w].selected = sel[i];
        w++;
    }
    free(sel);
}

// The pieces, the debris object and the glue of a destructible go (the source stays).
static void clear_pieces(Scene* s, Destructible* t) {
    uint8_t* mark = calloc((size_t)(s->object_count ? s->object_count : 1), 1);
    if (!mark) return;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->rigid.cluster == t->id && strcmp(o->name, t->object) != 0) mark[i] = 1;
        if (t->debris_object[0] && strcmp(o->name, t->debris_object) == 0) mark[i] = 1;
    }
    // the glue first (by group), then the objects (rigid_objects_remapped drops their constraints too)
    RigidWorld* w = &s->rigid;
    int k = 0;
    for (int i = 0; i < w->constraint_count; i++)
        if (DESTR_GROUP_ID(w->constraints[i].group) != t->id) w->constraints[k++] = w->constraints[i];
    w->constraint_count = k;
    w->revision++;
    delete_objects(s, mark);
    free(mark);
    int c = scene_coll_find(s, t->collection);
    if (c > 0) scene_coll_remove(s, c);
    t->debris_object[0] = 0;
    destructible_free(t);
}

static int ensure_item(Scene* s, int object) {
    DestructionData* d = destruction_data(s);
    if (!d) return -1;
    int i = destruction_find_source(s, object);
    if (i >= 0) return i;
    if (d->count == d->cap) {
        int c = d->cap ? d->cap * 2 : 4;
        Destructible* n = realloc(d->items, (size_t)c * sizeof *n);
        if (!n) return -1;
        d->items = n;
        d->cap = c;
    }
    Destructible* t = &d->items[d->count];
    memset(t, 0, sizeof *t);
    t->id = d->next_id++;
    snprintf(t->object, sizeof t->object, "%s", s->objects[object].name);
    fracture_settings_defaults(&t->fracture);
    destr_glue_defaults(&t->glue);
    return d->count++;
}

// k-means of the piece centres (deterministic: the first k pieces start)
static void kmeans_clusters(const vec3* c, int n, int k, int* out) {
    if (k <= 0 || n <= 0) return;
    if (k > n) k = n;
    vec3* m = malloc((size_t)k * sizeof *m);
    if (!m) return;
    for (int j = 0; j < k; j++) m[j] = c[(int)((long long)j * n / k)];
    for (int it = 0; it < 12; it++) {
        for (int i = 0; i < n; i++) {
            float bd = FLT_MAX;
            for (int j = 0; j < k; j++) {
                vec3 dd = v3_sub(c[i], m[j]);
                float d2 = v3_dot(dd, dd);
                if (d2 < bd) {
                    bd = d2;
                    out[i] = j;
                }
            }
        }
        for (int j = 0; j < k; j++) {
            vec3 sum = v3(0, 0, 0);
            int cnt = 0;
            for (int i = 0; i < n; i++)
                if (out[i] == j) {
                    sum = v3_add(sum, c[i]);
                    cnt++;
                }
            if (cnt) m[j] = v3_scale(sum, 1.0f / cnt);
        }
    }
    free(m);
}

// The world matrix of the piece object from the source's current one.
static mat4 piece_world(const Scene* s, int src, const DestrPiece* p) { return mat4_mul(object_matrix(&s->objects[src]), p->rest); }

static float mat_scale3(mat4 m) {
    float d = fabsf(mat4_det3(m));
    return d > 1e-12f ? d : 1e-12f;
}

void destruction_apply_glue(Scene* s, int index) {
    Destructible* t = destruction_get_mut(s, index);
    if (!t) return;
    int src = find_object(s, t->object);
    // the rigid bodies of the pieces
    float lowest = FLT_MAX;
    int* obj = malloc((size_t)(t->piece_count ? t->piece_count : 1) * sizeof *obj);
    if (!obj) return;
    for (int k = 0; k < t->piece_count; k++) {
        obj[k] = find_object(s, t->pieces[k].name);
        if (obj[k] < 0) continue;
        vec3 lo, hi;
        object_world_bounds(s, &s->objects[obj[k]], &lo, &hi);
        if (lo.z < lowest) lowest = lo.z;
    }
    t->floor_z = lowest < FLT_MAX ? lowest : 0.0f;
    for (int k = 0; k < t->piece_count; k++) {
        if (obj[k] < 0) continue;
        Object* o = &s->objects[obj[k]];
        DestrPiece* p = &t->pieces[k];
        vec3 lo, hi;
        object_world_bounds(s, o, &lo, &hi);
        p->anchor = t->glue.anchor_height > 0.0f && lo.z <= lowest + t->glue.anchor_height;
        RigidBodySettings rb;
        rigid_body_defaults(&rb, p->anchor ? RB_PASSIVE : RB_ACTIVE);
        rb.shape = RB_SHAPE_CONVEXH;
        rb.mass = t->glue.density * p->volume > 1e-6f ? t->glue.density * p->volume : 1e-6f;
        rb.density = t->glue.density;
        rb.friction = t->glue.friction;
        rb.restitution = t->glue.restitution;
        rb.cluster = t->id;
        rb.use_deactivation = true;
        // asleep until hit: Blender's Start Deactivated (a hit or a glue that breaks wakes the body and its island);
        // the pieces of a dynamic fracture come in moving
        rb.start_deactivated = !p->anchor && t->glue.activate_on_hit && !t->glue.dynamic;
        if (t->glue.dynamic) rb.type = RB_NONE; // swapped in at the impact
        o->rigid = rb;
    }
    // the source: hidden, or the whole rigid body of a dynamic fracture
    if (src >= 0) {
        Object* so = &s->objects[src];
        if (t->glue.dynamic) {
            if (so->rigid.type == RB_NONE) rigid_body_defaults(&so->rigid, RB_ACTIVE);
            vec3 lo, hi;
            object_world_bounds(s, so, &lo, &hi);
            float vol = 0.0f;
            for (int k = 0; k < t->piece_count; k++) vol += t->pieces[k].volume;
            so->rigid.mass = t->glue.density * vol > 1e-6f ? t->glue.density * vol : 1.0f;
            so->rigid.cluster = t->id;
            so->hide = false;
            for (int k = 0; k < t->piece_count; k++)
                if (obj[k] >= 0) s->objects[obj[k]].hide = true;
        } else {
            if (so->rigid.cluster == t->id) so->rigid.type = RB_NONE;
            so->hide = true;
            for (int k = 0; k < t->piece_count; k++)
                if (obj[k] >= 0) s->objects[obj[k]].hide = false;
        }
    }
    // the glue constraints from the records
    RigidWorld* w = &s->rigid;
    int k2 = 0;
    for (int i = 0; i < w->constraint_count; i++)
        if (DESTR_GROUP_ID(w->constraints[i].group) != t->id) w->constraints[k2++] = w->constraints[i];
    w->constraint_count = k2;
    float strength = t->glue.strength;
    mat4 sw = src >= 0 ? object_matrix(&s->objects[src]) : mat4_identity();
    float area_scale = powf(mat_scale3(sw), 2.0f / 3.0f);
    // slivers (cells touching at a near-degenerate corner) would be the weakest links: at least 1/4 of the mean area
    double mean_area = 0.0;
    for (int g = 0; g < t->glue_count; g++) mean_area += t->glues[g].area;
    float min_area = t->glue_count ? (float)(0.25 * mean_area / t->glue_count) : 0.0f;
    for (int g = 0; g < t->glue_count; g++) {
        DestrGlueRec* r = &t->glues[g];
        int a = obj[r->a], b = obj[r->b];
        if (a < 0 || b < 0) continue;
        float thr = strength * fmaxf(r->area, min_area) * area_scale * (r->intra ? t->glue.cluster_strength : 1.0f);
        r->threshold = thr;
        mat4 frame = mat4_translate(mat4_mul_point(sw, r->point));
        int ci = rigid_constraint_add(s, RBC_FIXED, a, b, frame);
        if (ci < 0) break;
        RigidConstraint* c = &w->constraints[ci];
        c->breakable = strength > 0.0f;
        c->breaking_threshold = thr > 0.0f ? thr : 1e30f;
        c->disable_collisions = true;
        c->group = DESTR_GROUP(t->id, r->level);
    }
    w->revision++;
    free(obj);
    scene_colls_update(s);
    s->destruction->revision++;
}

int destruction_fracture(Scene* s, int object, const FractureSettings* fs, const DestrGlue* glue, const vec3* points, int npoints,
                         int task_id, char* err, int cap) {
    if (err && cap > 0) err[0] = 0;
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH || s->objects[object].mesh < 0) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("Selecione um objeto de malha"));
        return -1;
    }
    // a piece of another destructible can't be the source
    if (s->objects[object].rigid.cluster && destruction_find_source(s, object) < 0 && destruction_find_object(s, object) >= 0) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("O objeto já é uma peça de uma fratura"));
        return -1;
    }
    int idx = ensure_item(s, object);
    if (idx < 0) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("Sem memória"));
        return -1;
    }
    Destructible* t = &s->destruction->items[idx];
    if (fs) t->fracture = *fs;
    if (glue) t->glue = *glue;
    clear_pieces(s, t);
    object = find_object(s, t->object); // indices may have moved
    if (object < 0) return -1;
    const Mesh* m = object_eval_mesh(s, &s->objects[object]);
    if (!m) m = &s->meshes[s->objects[object].mesh];
    FractureResult r;
    if (!fracture_mesh(m, &t->fracture, points, npoints, &r, task_id, err, cap)) return -1;
    t->fracture_ms = r.ms;
    t->failed_faces = r.failed_faces;
    // materials: the source's slots and the interior one
    int interior = interior_material(s, t->fracture.pattern);
    Object src_copy = s->objects[object];
    mat4 W = object_matrix(&src_copy);
    float vscale = mat_scale3(W);
    if (!scene_reserve_objects(s, s->object_count + r.count) || !scene_reserve_meshes(s, s->mesh_cap + r.count)) {
        fracture_result_free(&r);
        if (err) snprintf(err, (size_t)cap, "%s", N_("Sem memória"));
        return -1;
    }
    // the collection of the pieces, next to the source's
    int pc_parent = 0;
    {
        int cs[4];
        if (scene_object_colls(s, object, cs, 4) > 0) pc_parent = cs[0];
    }
    char cname[TL_DESTR_NAME_LEN];
    snprintf(cname, sizeof cname, "%.40s %s", t->object, TR("Fratura"));
    int coll = scene_coll_new(s, pc_parent, cname);
    snprintf(t->collection, sizeof t->collection, "%s", scene_coll_name(s, coll));
    t->pieces = calloc((size_t)(r.count ? r.count : 1), sizeof *t->pieces);
    if (!t->pieces) {
        fracture_result_free(&r);
        return -1;
    }
    char base[TL_NAME_LEN];
    snprintf(base, sizeof base, "%.50s_cell", t->object);
    vec3* centers = malloc((size_t)(r.count ? r.count : 1) * sizeof *centers);
    int* pobj = malloc((size_t)(r.count ? r.count : 1) * sizeof *pobj);
    float size_sum = 0.0f;
    scene_deselect_all(s);
    int made = 0;
    for (int i = 0; i < r.count; i++) {
        FracturePiece* fp = &r.pieces[i];
        int mi = scene_alloc_mesh(s);
        Object* o = mi >= 0 ? scene_new_object(s, OBJ_MESH, base, v3(0, 0, 0)) : NULL;
        if (!o) {
            if (mi >= 0) s->meshes[mi].used = false;
            pobj[i] = -1;
            continue;
        }
        s->meshes[mi] = fp->mesh;
        memset(&fp->mesh, 0, sizeof fp->mesh); // moved
        s->meshes[mi].used = true;
        s->meshes[mi].refcount = 1;
        o->mesh = mi;
        memcpy(o->color, src_copy.color, sizeof o->color);
        memcpy(o->mat_slots, src_copy.mat_slots, sizeof o->mat_slots);
        o->slot_count = src_copy.slot_count;
        if (r.interior_slot < TL_MAX_SLOTS) {
            o->mat_slots[r.interior_slot] = interior;
            if (o->slot_count < r.interior_slot + 1) o->slot_count = r.interior_slot + 1;
        }
        for (int k = 0; k < o->slot_count; k++)
            if (k != r.interior_slot && o->mat_slots[k] < 0 && src_copy.slot_count == 0) o->mat_slots[k] = -1;
        mat4 pw = mat4_mul(W, mat4_translate(fp->center));
        object_set_world_matrix(o, pw);
        o->selected = true;
        int oi = (int)(o - s->objects);
        scene_coll_move_object(s, oi, coll);
        DestrPiece* p = &t->pieces[made];
        snprintf(p->name, sizeof p->name, "%s", o->name);
        p->rest = mat4_translate(fp->center);
        p->volume = (float)(fp->volume * vscale);
        p->size = fp->size * cbrtf(vscale);
        p->cluster = fp->parent;
        p->level = fp->level;
        centers[made] = fp->center;
        size_sum += p->size;
        pobj[i] = made;
        made++;
    }
    t->piece_count = made;
    t->mean_size = made ? size_sum / made : 0.0f;
    // clusters: the recursion's, or k-means of the centres
    if (t->glue.clusters > 0 && made) {
        int* cl = malloc((size_t)made * sizeof *cl);
        if (cl) {
            kmeans_clusters(centers, made, t->glue.clusters, cl);
            for (int k = 0; k < made; k++) t->pieces[k].cluster = cl[k];
            free(cl);
        }
    }
    // the glue records from the contacts
    t->glues = calloc((size_t)(r.contact_count ? r.contact_count : 1), sizeof *t->glues);
    t->glue_count = 0;
    for (int i = 0; t->glues && i < r.contact_count; i++) {
        const FractureContact* c = &r.contacts[i];
        int a = c->a < r.count ? pobj[c->a] : -1, b = c->b < r.count ? pobj[c->b] : -1;
        if (a < 0 || b < 0) continue;
        DestrGlueRec* g = &t->glues[t->glue_count++];
        g->a = a;
        g->b = b;
        g->area = c->area;
        g->point = c->point;
        g->level = c->level;
        g->intra = t->pieces[a].cluster >= 0 && t->pieces[a].cluster == t->pieces[b].cluster;
    }
    free(centers);
    free(pobj);
    fracture_result_free(&r);
    destruction_apply_glue(s, idx);
    int src = find_object(s, t->object);
    s->active = -1;
    for (int k = 0; k < s->object_count && s->active < 0; k++)
        if (s->objects[k].selected) s->active = k;
    (void)src;
    // debris
    if (t->glue.debris) {
        int mi = scene_alloc_mesh(s);
        char dname[TL_NAME_LEN];
        snprintf(dname, sizeof dname, "%.48s_detritos", t->object);
        Object* o = mi >= 0 ? scene_new_object(s, OBJ_MESH, dname, v3(0, 0, 0)) : NULL;
        if (o) {
            Mesh* dm = &s->meshes[mi];
            dm->refcount = 1;
            int nchips = t->glue.debris_max > 0 ? t->glue.debris_max : 2000;
            for (int k = 0; k < nchips; k++) { // tetrahedra collapsed at the origin until thrown
                uint32_t v0 = mesh_add_vert(dm, v3(0, 0, 0)), v1 = mesh_add_vert(dm, v3(0, 0, 0));
                uint32_t v2 = mesh_add_vert(dm, v3(0, 0, 0)), v3i = mesh_add_vert(dm, v3(0, 0, 0));
                uint32_t f0[3] = { v0, v2, v1 }, f1[3] = { v0, v1, v3i }, f2[3] = { v1, v2, v3i }, f3[3] = { v2, v0, v3i };
                mesh_add_face(dm, f0, 3);
                mesh_add_face(dm, f1, 3);
                mesh_add_face(dm, f2, 3);
                mesh_add_face(dm, f3, 3);
            }
            mesh_rebuild(dm);
            o->mesh = mi;
            o->mat_slots[0] = interior;
            o->slot_count = 1;
            o->selected = false;
            snprintf(t->debris_object, sizeof t->debris_object, "%s", o->name);
            scene_coll_move_object(s, (int)(o - s->objects), coll);
        } else if (mi >= 0) s->meshes[mi].used = false;
    }
    scene_colls_update(s);
    scene_update_world(s);
    s->destruction->revision++;
    return idx;
}

void destruction_remove(Scene* s, int index, bool keep_pieces) {
    DestructionData* d = s->destruction;
    if (!d || index < 0 || index >= d->count) return;
    Destructible* t = &d->items[index];
    int src = find_object(s, t->object);
    if (keep_pieces) {
        RigidWorld* w = &s->rigid;
        int k = 0;
        for (int i = 0; i < w->constraint_count; i++)
            if (DESTR_GROUP_ID(w->constraints[i].group) != t->id) w->constraints[k++] = w->constraints[i];
        w->constraint_count = k;
        w->revision++;
        for (int k2 = 0; k2 < t->piece_count; k2++) { // the pieces asleep become plain active bodies
            int o = find_object(s, t->pieces[k2].name);
            if (o >= 0 && s->objects[o].rigid.cluster == t->id && s->objects[o].rigid.type != RB_NONE)
                s->objects[o].rigid.type = t->pieces[k2].anchor ? RB_PASSIVE : RB_ACTIVE;
        }
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].rigid.cluster == t->id) s->objects[i].rigid.cluster = 0;
        destructible_free(t);
    } else {
        clear_pieces(s, t);
    }
    src = find_object(s, t->object);
    if (src >= 0) {
        s->objects[src].hide = false;
        if (s->objects[src].rigid.cluster == t->id) s->objects[src].rigid.cluster = 0;
    }
    destructible_free(t);
    memmove(&d->items[index], &d->items[index + 1], (size_t)(d->count - index - 1) * sizeof *d->items);
    d->count--;
    runtime_free(d->rt);
    d->rt = NULL;
    d->revision++;
    scene_colls_update(s);
}


// A box mesh centred at the origin (6 quads, planar UVs).
static void box_mesh(Mesh* m, vec3 half) {
    for (int i = 0; i < 8; i++) mesh_add_vert(m, v3(i & 1 ? half.x : -half.x, i & 2 ? half.y : -half.y, i & 4 ? half.z : -half.z));
    static const uint32_t F[6][4] = { { 0, 4, 6, 2 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 2, 3, 1 }, { 4, 5, 7, 6 } };
    static const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    for (int f = 0; f < 6; f++) mesh_add_face_uv(m, F[f], uv, 4);
    mesh_rebuild(m);
}

int destruction_add_bricks(Scene* s, vec3 at, float width, float height, float thick, float brick_l, float brick_h, const DestrGlue* glue) {
    if (width <= 0 || height <= 0 || thick <= 0 || brick_l <= 0 || brick_h <= 0) return -1;
    int rows = (int)(height / brick_h + 0.5f), cols = (int)(width / brick_l + 0.5f);
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    if ((long)rows * (cols + 1) > 20000) return -1;
    brick_h = height / rows;
    brick_l = width / cols;
    float gap = 0.004f;
    // the source: the whole wall (hidden; the pieces replace it)
    int mi = scene_alloc_mesh(s);
    Object* so = mi >= 0 ? scene_new_object(s, OBJ_MESH, "Parede", v3_add(at, v3(0, 0, height * 0.5f))) : NULL;
    if (!so) {
        if (mi >= 0) s->meshes[mi].used = false;
        return -1;
    }
    int src = (int)(so - s->objects);
    so->mesh = mi;
    s->meshes[mi].refcount = 1;
    box_mesh(&s->meshes[mi], v3(width * 0.5f, thick * 0.5f, height * 0.5f));
    int brick_mat = -1;
    for (int i = 0; i < s->material_count && brick_mat < 0; i++)
        if (strcmp(s->materials[i].name, "Tijolo") == 0) brick_mat = i;
    if (brick_mat < 0 && (brick_mat = scene_add_material(s, "Tijolo")) >= 0) {
        NodeTree* t = s->materials[brick_mat].tree;
        int p = t ? nodetree_surface_principled(t) : -1;
        if (p >= 0) {
            t->nodes[p].in[0][0] = 0.55f, t->nodes[p].in[0][1] = 0.22f, t->nodes[p].in[0][2] = 0.14f;
            t->nodes[p].in[2][0] = 0.9f;
        }
    }
    s->objects[src].mat_slots[0] = brick_mat;
    s->objects[src].slot_count = 1;
    int idx = ensure_item(s, src);
    if (idx < 0) return -1;
    Destructible* t = &s->destruction->items[idx];
    clear_pieces(s, t);
    src = find_object(s, t->object);
    fracture_settings_defaults(&t->fracture);
    fracture_settings_pattern(&t->fracture, FRAC_PAT_PLAIN);
    if (glue) t->glue = *glue;
    // the bricks: running bond (every other row shifted by half a brick, half bricks at its ends)
    int max = rows * (cols + 1);
    t->pieces = calloc((size_t)max, sizeof *t->pieces);
    t->glues = calloc((size_t)max * 3, sizeof *t->glues);
    int* row_first = malloc((size_t)(rows + 1) * sizeof *row_first);
    float* x0s = malloc((size_t)max * sizeof *x0s);
    float* x1s = malloc((size_t)max * sizeof *x1s);
    if (!t->pieces || !t->glues || !row_first || !x0s || !x1s) {
        free(row_first), free(x0s), free(x1s);
        return -1;
    }
    char cname[TL_DESTR_NAME_LEN];
    snprintf(cname, sizeof cname, "%.40s %s", t->object, TR("Tijolos"));
    int coll = scene_coll_new(s, 0, cname);
    snprintf(t->collection, sizeof t->collection, "%s", scene_coll_name(s, coll));
    mat4 W = object_matrix(&s->objects[src]), Winv;
    if (!mat4_inverse(W, &Winv)) Winv = mat4_identity();
    int n = 0;
    float size_sum = 0;
    for (int r = 0; r < rows; r++) {
        row_first[r] = n;
        float shift = (r & 1) ? brick_l * 0.5f : 0.0f;
        float x = -width * 0.5f;
        while (x < width * 0.5f - 1e-4f) {
            float len = (x == -width * 0.5f && shift > 0) ? shift : brick_l;
            float xe = x + len > width * 0.5f ? width * 0.5f : x + len;
            float cx = (x + xe) * 0.5f, cz = -height * 0.5f + (r + 0.5f) * brick_h;
            int bm = scene_alloc_mesh(s);
            Object* o = bm >= 0 ? scene_new_object(s, OBJ_MESH, "Tijolo", v3(0, 0, 0)) : NULL;
            if (!o) break;
            o->mesh = bm;
            s->meshes[bm].refcount = 1;
            box_mesh(&s->meshes[bm], v3((xe - x) * 0.5f - gap * 0.5f, thick * 0.5f, brick_h * 0.5f - gap * 0.5f));
            o->mat_slots[0] = brick_mat;
            o->slot_count = 1;
            object_set_world_matrix(o, mat4_mul(W, mat4_translate(v3(cx, 0, cz))));
            scene_coll_move_object(s, (int)(o - s->objects), coll);
            DestrPiece* p = &t->pieces[n];
            snprintf(p->name, sizeof p->name, "%s", o->name);
            p->rest = mat4_translate(v3(cx, 0, cz));
            p->volume = (xe - x) * thick * brick_h;
            p->size = sqrtf((xe - x) * (xe - x) + thick * thick + brick_h * brick_h);
            p->cluster = -1;
            size_sum += p->size;
            x0s[n] = x;
            x1s[n] = xe;
            n++;
            x = xe;
        }
    }
    row_first[rows] = n;
    t->piece_count = n;
    t->mean_size = n ? size_sum / n : 0.0f;
    // glue: the brick beside in its row, the bricks above it that overlap
    int ng = 0;
    for (int r = 0; r < rows; r++)
        for (int k = row_first[r]; k < row_first[r + 1]; k++) {
            float cz = -height * 0.5f + (r + 0.5f) * brick_h;
            if (k + 1 < row_first[r + 1]) {
                DestrGlueRec* g = &t->glues[ng++];
                g->a = k, g->b = k + 1, g->area = brick_h * thick, g->point = v3(x1s[k], 0, cz);
            }
            if (r + 1 < rows)
                for (int q = row_first[r + 1]; q < row_first[r + 2]; q++) {
                    float o0 = x0s[k] > x0s[q] ? x0s[k] : x0s[q], o1 = x1s[k] < x1s[q] ? x1s[k] : x1s[q];
                    if (o1 - o0 <= 1e-4f) continue;
                    DestrGlueRec* g = &t->glues[ng++];
                    g->a = k, g->b = q, g->area = (o1 - o0) * thick, g->point = v3((o0 + o1) * 0.5f, 0, cz + brick_h * 0.5f);
                }
        }
    t->glue_count = ng;
    free(row_first), free(x0s), free(x1s);
    scene_deselect_all(s);
    destruction_apply_glue(s, idx);
    scene_colls_update(s);
    scene_update_world(s);
    s->destruction->revision++;
    return idx;
}
// --- Simulation ------------------------------------------------------------------------------------------------------

#define DESTR_CACHE_BUDGET ((size_t)256 << 20)

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static int sim_start_frame(const Scene* s) { return s->rigid.frame_start; }

static void item_reset_cache(DItem* it) {
    for (int f = 0; f < it->nframes; f++) free(it->frames[f].blob);
    it->nframes = 0;
    it->cache_bytes = 0;
    it->baked = false;
    it->last_frame = INT32_MIN;
}

// Maps the pieces to objects and the glue to constraints; false when the destructible has nothing to simulate.
static bool item_sync(Scene* s, const Destructible* t, DItem* it) {
    uint64_t key = 1469598103934665603ull;
    key = fnv(key, &t->id, sizeof t->id);
    key = fnv(key, &s->destruction->revision, sizeof s->destruction->revision);
    key = fnv(key, &s->object_count, sizeof s->object_count);
    key = fnv(key, &s->rigid.constraint_count, sizeof s->rigid.constraint_count);
    key = fnv(key, &t->glue, sizeof t->glue);
    if (it->key == key && it->obj) return true;
    item_reset_cache(it);
    free(it->obj);
    free(it->con);
    free(it->pg_start);
    free(it->pg);
    free(it->scale);
    free(it->broken);
    free(it->active);
    it->id = t->id;
    it->key = key;
    int np = t->piece_count, ng = t->glue_count;
    it->obj = malloc((size_t)(np ? np : 1) * sizeof *it->obj);
    it->con = malloc((size_t)(ng ? ng : 1) * sizeof *it->con);
    it->pg_start = calloc((size_t)np + 1, sizeof *it->pg_start);
    it->pg = malloc((size_t)(ng ? ng * 2 : 1) * sizeof *it->pg);
    it->scale = malloc((size_t)(ng ? ng : 1) * sizeof *it->scale);
    it->broken = calloc((size_t)(ng ? ng : 1), 1);
    it->active = calloc((size_t)(np ? np : 1), 1);
    if (!it->obj || !it->con || !it->pg_start || !it->pg || !it->scale || !it->broken || !it->active) {
        it->key = 0;
        return false;
    }
    for (int k = 0; k < np; k++) it->obj[k] = find_object(s, t->pieces[k].name);
    it->src_obj = find_object(s, t->object);
    it->debris_obj = find_object(s, t->debris_object);
    // constraints by their object pair (the glue's group)
    for (int g = 0; g < ng; g++) it->con[g] = -1;
    const RigidWorld* w = &s->rigid;
    for (int c = 0; c < w->constraint_count; c++) {
        const RigidConstraint* rc = &w->constraints[c];
        if (DESTR_GROUP_ID(rc->group) != t->id) continue;
        // the records are in the order the constraints were made: walk them together
        for (int g = 0; g < ng; g++) {
            if (it->con[g] >= 0) continue;
            int a = it->obj[t->glues[g].a], b = it->obj[t->glues[g].b];
            if ((rc->object1 == a && rc->object2 == b) || (rc->object1 == b && rc->object2 == a)) {
                it->con[g] = c;
                break;
            }
        }
    }
    for (int g = 0; g < ng; g++) {
        it->pg_start[t->glues[g].a + 1]++;
        it->pg_start[t->glues[g].b + 1]++;
    }
    for (int k = 0; k < np; k++) it->pg_start[k + 1] += it->pg_start[k];
    int* fill = malloc((size_t)(np ? np : 1) * sizeof *fill);
    if (fill) {
        memcpy(fill, it->pg_start, (size_t)np * sizeof *fill);
        for (int g = 0; g < ng; g++) {
            it->pg[fill[t->glues[g].a]++] = g;
            it->pg[fill[t->glues[g].b]++] = g;
        }
        free(fill);
    }
    int cap = t->glue.debris ? (t->glue.debris_max > 0 ? t->glue.debris_max : 2000) : 0;
    if (cap != it->chip_cap) {
        free(it->chips);
        it->chips = cap ? malloc((size_t)cap * sizeof *it->chips) : NULL;
        it->chip_cap = it->chips ? cap : 0;
    }
    return true;
}

static mat4 item_source_matrix(const Scene* s, const DItem* it) {
    return it->src_obj >= 0 ? object_matrix(&s->objects[it->src_obj]) : mat4_identity();
}

// The live state written into the scene: glue on/off and thresholds, pieces woken, the dynamic swap.
static void item_apply(Scene* s, const Destructible* t, DItem* it) {
    RigidWorld* w = &s->rigid;
    for (int g = 0; g < t->glue_count; g++) {
        int c = it->con[g];
        if (c < 0 || c >= w->constraint_count) continue;
        w->constraints[c].enabled = !it->broken[g];
        w->constraints[c].breaking_threshold = t->glues[g].threshold * it->scale[g];
    }
    bool dyn = t->glue.dynamic;
    for (int k = 0; k < t->piece_count; k++) {
        int o = it->obj[k];
        if (o < 0) continue;
        Object* ob = &s->objects[o];
        const DestrPiece* p = &t->pieces[k];
        int type = p->anchor ? RB_PASSIVE : RB_ACTIVE; // asleep or awake is the solver's (it->active: the bookkeeping)
        if (dyn) {
            ob->hide = !it->swapped;
            if (!it->swapped) type = RB_NONE;
        }
        ob->rigid.type = type;
    }
    if (dyn && it->src_obj >= 0) {
        Object* so = &s->objects[it->src_obj];
        so->hide = it->swapped;
        so->rigid.type = it->swapped ? RB_NONE : RB_ACTIVE;
    }
}

static uint32_t hash_u32(uint32_t x);
static float rnd01(uint32_t* st);

static void item_reset_state(Scene* s, const Destructible* t, DItem* it) {
    for (int g = 0; g < t->glue_count; g++) {
        it->broken[g] = 0;
        it->scale[g] = 1.0f;
    }
    for (int k = 0; k < t->piece_count; k++) it->active[k] = !t->glue.activate_on_hit;
    it->swapped = false;
    for (int c = 0; c < it->chip_cap; c++) it->chips[c].age = -1.0f;
    it->chip_next = 0;
    it->broken_count = 0;
    if (t->glue.dynamic) { // the pieces wait where the whole object is
        mat4 W = item_source_matrix(s, it);
        for (int k = 0; k < t->piece_count; k++)
            if (it->obj[k] >= 0) object_set_world_matrix(&s->objects[it->obj[k]], mat4_mul(W, t->pieces[k].rest));
    }
    if (t->glue.explode_speed > 0.0f && !t->glue.dynamic) { // Quick Explode: every piece flies out from the centre
        mat4 W = item_source_matrix(s, it);
        vec3 c = mat4_mul_point(W, v3(0, 0, 0));
        for (int k = 0; k < t->piece_count; k++) {
            int o = it->obj[k];
            if (o < 0) continue;
            vec3 d = v3_sub(object_world_pos(&s->objects[o]), c);
            float l = v3_len(d);
            uint32_t st = hash_u32((uint32_t)k * 7919u + t->id);
            float f = t->glue.explode_speed * (0.6f + 0.8f * rnd01(&st));
            vec3 v = l > 1e-6f ? v3_scale(d, f / l) : v3(0, 0, f);
            rigid_body_set_initial_velocity(s, o, v, v3((rnd01(&st) - 0.5f) * 6.0f, (rnd01(&st) - 0.5f) * 6.0f, (rnd01(&st) - 0.5f) * 6.0f));
            it->active[k] = 1;
        }
    }
    item_apply(s, t, it);
}

static uint32_t hash_u32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static float rnd01(uint32_t* st) {
    *st = hash_u32(*st + 0x9E3779B9u);
    return (float)(*st >> 8) * (1.0f / 16777216.0f);
}

static void spawn_debris(const Destructible* t, DItem* it, vec3 p, vec3 n, vec3 v0, int count, uint32_t seed) {
    if (!it->chip_cap || count <= 0) return;
    uint32_t st = seed;
    float size = t->glue.debris_size * (t->mean_size > 0 ? t->mean_size : 0.1f);
    for (int k = 0; k < count; k++) {
        Chip* c = &it->chips[it->chip_next];
        it->chip_next = (it->chip_next + 1) % it->chip_cap;
        float r = size * 0.5f;
        c->p[0] = p.x + (rnd01(&st) - 0.5f) * r;
        c->p[1] = p.y + (rnd01(&st) - 0.5f) * r;
        c->p[2] = p.z + (rnd01(&st) - 0.5f) * r;
        float sp = 1.0f + 2.5f * rnd01(&st);
        vec3 d = v3_norm(v3_add(n, v3(rnd01(&st) - 0.5f, rnd01(&st) - 0.5f, rnd01(&st) * 0.8f)));
        c->v[0] = v0.x + d.x * sp;
        c->v[1] = v0.y + d.y * sp;
        c->v[2] = v0.z + d.z * sp;
        c->age = 0.0f;
        c->size = size * (0.4f + 0.6f * rnd01(&st));
        c->spin = (rnd01(&st) - 0.5f) * 20.0f;
        c->ang = rnd01(&st) * 6.2831853f;
    }
}

static void push_glue_event(Scene* s, int item, int obj, const Destructible* t, vec3 p, vec3 n, float j, float size) {
    DestrEvent e;
    memset(&e, 0, sizeof e);
    e.kind = DESTR_EV_GLUE_BREAK;
    e.source = item;
    e.object = obj;
    e.point = p;
    e.normal = n;
    e.impulse = j;
    e.size = size;
    e.density = t->glue.density;
    destruction_push_event(s, &e);
}

static void break_glue(Scene* s, int item, const Destructible* t, DItem* it, int g, float impulse, int frame) {
    if (it->broken[g]) return;
    it->broken[g] = 1;
    it->broken_count++;
    const DestrGlueRec* r = &t->glues[g];
    mat4 W = item_source_matrix(s, it);
    int oa = it->obj[r->a], ob = it->obj[r->b];
    // the point now: on piece a (the glue's place in its rest frame)
    vec3 p = mat4_mul_point(W, r->point);
    if (oa >= 0) {
        mat4 inv;
        mat4 rest_world = mat4_mul(W, t->pieces[r->a].rest);
        if (mat4_inverse(rest_world, &inv)) p = mat4_mul_point(object_matrix(&s->objects[oa]), mat4_mul_point(inv, p));
    }
    vec3 va = v3(0, 0, 0), wa;
    if (oa >= 0) rigid_body_velocity(s, oa, &va, &wa);
    vec3 n = oa >= 0 && ob >= 0 ? v3_norm(v3_sub(object_world_pos(&s->objects[ob]), object_world_pos(&s->objects[oa]))) : v3(0, 0, 1);
    push_glue_event(s, item, oa, t, p, n, impulse, t->pieces[r->a].size);
    // both pieces wake
    it->active[r->a] = it->active[r->b] = 1;
    // the glue around weakens
    float R = t->glue.damage_radius > 0 ? t->glue.damage_radius : 2.0f * t->mean_size;
    if (t->glue.damage_spread > 0.0f && R > 0.0f) {
        for (int side = 0; side < 2; side++) {
            int piece = side ? r->b : r->a;
            for (int q = it->pg_start[piece]; q < it->pg_start[piece + 1]; q++) {
                int h = it->pg[q];
                if (h == g || it->broken[h]) continue;
                float d = v3_len(v3_sub(t->glues[h].point, r->point));
                if (d >= R) continue;
                it->scale[h] *= 1.0f - t->glue.damage_spread * (1.0f - d / R);
            }
        }
    }
    if (t->glue.debris) spawn_debris(t, it, p, n, va, t->glue.debris_per_break, hash_u32((uint32_t)g * 2654435761u ^ (uint32_t)frame));
}

static void swap_in(Scene* s, int item, const Destructible* t, DItem* it, vec3 at, float impulse, int frame) {
    if (it->swapped) return;
    it->swapped = true;
    mat4 W = item_source_matrix(s, it);
    vec3 v = v3(0, 0, 0), wv = v3(0, 0, 0);
    if (it->src_obj >= 0) rigid_body_velocity(s, it->src_obj, &v, &wv);
    vec3 c = it->src_obj >= 0 ? object_world_pos(&s->objects[it->src_obj]) : v3(0, 0, 0);
    for (int k = 0; k < t->piece_count; k++) {
        int o = it->obj[k];
        if (o < 0) continue;
        object_set_world_matrix(&s->objects[o], mat4_mul(W, t->pieces[k].rest));
        vec3 pc = object_world_pos(&s->objects[o]);
        rigid_body_set_initial_velocity(s, o, v3_add(v, v3_cross(wv, v3_sub(pc, c))), wv);
        it->active[k] = 1;
    }
    DestrEvent e;
    memset(&e, 0, sizeof e);
    e.kind = DESTR_EV_SWAP;
    e.source = item;
    e.object = it->src_obj;
    e.point = at;
    e.impulse = impulse;
    e.velocity = v;
    e.size = t->mean_size;
    e.density = t->glue.density;
    destruction_push_event(s, &e);
    // the impact breaks the glue near it
    float R = t->glue.damage_radius > 0 ? t->glue.damage_radius : 2.0f * t->mean_size;
    mat4 inv;
    vec3 local = mat4_inverse(W, &inv) ? mat4_mul_point(inv, at) : at;
    for (int g = 0; g < t->glue_count; g++)
        if (v3_len(v3_sub(t->glues[g].point, local)) < R) break_glue(s, item, t, it, g, impulse, frame);
}

static void step_debris(Scene* s, const Destructible* t, DItem* it, float dt) {
    if (!it->chip_cap) return;
    vec3 g = s->use_gravity ? s->gravity : v3(0, 0, 0);
    float life = t->glue.debris_life > 0 ? t->glue.debris_life : 3.0f;
    for (int k = 0; k < it->chip_cap; k++) {
        Chip* c = &it->chips[k];
        if (c->age < 0.0f) continue;
        c->age += dt;
        if (c->age > life) {
            c->age = -1.0f;
            continue;
        }
        for (int a = 0; a < 3; a++) {
            c->v[a] += v3_get(g, a) * dt;
            c->v[a] *= 1.0f - 0.3f * dt; // air
            c->p[a] += c->v[a] * dt;
        }
        c->ang += c->spin * dt;
        if (c->p[2] < t->floor_z + c->size * 0.3f) { // the ground (where the object stood)
            c->p[2] = t->floor_z + c->size * 0.3f;
            if (c->v[2] < 0) c->v[2] = -c->v[2] * 0.3f;
            c->v[0] *= 0.7f;
            c->v[1] *= 0.7f;
            c->spin *= 0.7f;
        }
    }
}

// One frame forward: the solver's breaks and contacts of the step that just ran turn into damage, wakes, swaps.
static void item_step(Scene* s, int item, const Destructible* t, DItem* it, int frame, const int* owner_item, const int* owner_piece) {
    double t0 = tl_time_seconds();
    float dt = 1.0f / (s->fps > 0 ? s->fps : 24.0f);
    const RigidBreak* br = NULL;
    int nb = read_breaks(s, &br);
    for (int i = 0; i < nb; i++) {
        int c = br[i].constraint;
        for (int g = 0; g < t->glue_count; g++)
            if (it->con[g] == c) {
                break_glue(s, item, t, it, g, br[i].impulse, frame);
                break;
            }
    }
    const RigidContact* ct = NULL;
    int nc = read_contacts(s, &ct);
    for (int i = 0; i < nc; i++) {
        const RigidContact* c = &ct[i];
        for (int side = 0; side < 2; side++) {
            int o = side ? c->b : c->a;
            if (o < 0 || o >= s->object_count) continue;
            if (t->glue.dynamic && o == it->src_obj && !it->swapped && c->impulse >= t->glue.dynamic_impulse) {
                swap_in(s, item, t, it, c->point, c->impulse, frame);
                continue;
            }
            if (owner_item[o] != item) continue;
            int k = owner_piece[o];
            if (c->impulse >= t->glue.activate_impulse) it->active[k] = 1;
            for (int q = it->pg_start[k]; q < it->pg_start[k + 1]; q++) {
                int h = it->pg[q];
                if (it->broken[h]) continue;
                float thr = t->glues[h].threshold * it->scale[h];
                if (thr <= 0.0f) continue;
                float d = c->impulse / thr;
                if (d >= 1.0f) break_glue(s, item, t, it, h, c->impulse, frame);
                else it->scale[h] *= 1.0f - t->glue.impact_damage * d;
            }
            if (c->impulse >= 4.0f * t->glue.activate_impulse) {
                DestrEvent e;
                memset(&e, 0, sizeof e);
                e.kind = DESTR_EV_IMPACT;
                e.source = item;
                e.object = o;
                e.point = c->point;
                e.normal = c->normal;
                e.impulse = c->impulse;
                e.size = t->pieces[k].size;
                e.density = t->glue.density;
                destruction_push_event(s, &e);
            }
        }
    }
    step_debris(s, t, it, dt);
    item_apply(s, t, it);
    it->active_count = 0;
    for (int k = 0; k < t->piece_count; k++) it->active_count += it->active[k];
    it->ms_step = (tl_time_seconds() - t0) * 1000.0;
}

// --- The cache ---------------------------------------------------------------------------------------------------------

typedef struct BlobHead {
    int glues, pieces, swapped, chips, events, broken_count;
} BlobHead;

static void item_store(Scene* s, const Destructible* t, DItem* it, int frame, int ev_first) {
    if (it->cache_bytes > DESTR_CACHE_BUDGET && !it->baked) return;
    struct DestructionRuntime* rt = s->destruction->rt;
    int alive = 0;
    for (int k = 0; k < it->chip_cap; k++) alive += it->chips[k].age >= 0.0f;
    int nev = 0;
    for (int e = ev_first; e < rt->nevents; e++) nev++;
    BlobHead h = { t->glue_count, t->piece_count, it->swapped, alive, nev, it->broken_count };
    size_t sz = sizeof h + (size_t)t->glue_count * (1 + sizeof(float)) + (size_t)t->piece_count + (size_t)alive * sizeof(Chip) +
                (size_t)nev * sizeof(DestrEvent);
    uint8_t* b = malloc(sz);
    if (!b) return;
    uint8_t* w = b;
    memcpy(w, &h, sizeof h);
    w += sizeof h;
    memcpy(w, it->broken, (size_t)t->glue_count);
    w += t->glue_count;
    memcpy(w, it->scale, (size_t)t->glue_count * sizeof(float));
    w += (size_t)t->glue_count * sizeof(float);
    memcpy(w, it->active, (size_t)t->piece_count);
    w += t->piece_count;
    for (int k = 0; k < it->chip_cap; k++)
        if (it->chips[k].age >= 0.0f) {
            memcpy(w, &it->chips[k], sizeof(Chip));
            w += sizeof(Chip);
        }
    if (nev) memcpy(w, &rt->events[ev_first], (size_t)nev * sizeof(DestrEvent));
    // sorted insert (replace the same frame)
    int pos = it->nframes;
    while (pos > 0 && it->frames[pos - 1].frame > frame) pos--;
    if (pos > 0 && it->frames[pos - 1].frame == frame) {
        it->cache_bytes -= it->frames[pos - 1].size;
        free(it->frames[pos - 1].blob);
        it->frames[pos - 1].blob = b;
        it->frames[pos - 1].size = sz;
        it->cache_bytes += sz;
        return;
    }
    if (it->nframes == it->cframes) {
        int c = it->cframes ? it->cframes * 2 : 64;
        DFrame* n = realloc(it->frames, (size_t)c * sizeof *n);
        if (!n) {
            free(b);
            return;
        }
        it->frames = n;
        it->cframes = c;
    }
    memmove(&it->frames[pos + 1], &it->frames[pos], (size_t)(it->nframes - pos) * sizeof *it->frames);
    it->frames[pos].frame = frame;
    it->frames[pos].blob = b;
    it->frames[pos].size = sz;
    it->nframes++;
    it->cache_bytes += sz;
}

static const DFrame* item_cached(const DItem* it, int frame) {
    int lo = 0, hi = it->nframes - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (it->frames[m].frame == frame) return &it->frames[m];
        if (it->frames[m].frame < frame) lo = m + 1;
        else hi = m - 1;
    }
    return NULL;
}

static bool item_restore(Scene* s, const Destructible* t, DItem* it, const DFrame* f) {
    BlobHead h;
    memcpy(&h, f->blob, sizeof h);
    if (h.glues != t->glue_count || h.pieces != t->piece_count) return false;
    const uint8_t* r = f->blob + sizeof h;
    memcpy(it->broken, r, (size_t)h.glues);
    r += h.glues;
    memcpy(it->scale, r, (size_t)h.glues * sizeof(float));
    r += (size_t)h.glues * sizeof(float);
    memcpy(it->active, r, (size_t)h.pieces);
    r += h.pieces;
    for (int k = 0; k < it->chip_cap; k++) it->chips[k].age = -1.0f;
    for (int k = 0; k < h.chips && k < it->chip_cap; k++) memcpy(&it->chips[k], r + (size_t)k * sizeof(Chip), sizeof(Chip));
    it->chip_next = it->chip_cap ? h.chips % it->chip_cap : 0;
    r += (size_t)h.chips * sizeof(Chip);
    for (int e = 0; e < h.events; e++) {
        DestrEvent ev;
        memcpy(&ev, r + (size_t)e * sizeof ev, sizeof ev);
        destruction_push_event(s, &ev);
    }
    bool was = it->swapped;
    it->swapped = h.swapped != 0;
    it->broken_count = h.broken_count;
    if (t->glue.dynamic && was != it->swapped && !it->swapped) { // back before the swap: the pieces wait again
        mat4 W = item_source_matrix(s, it);
        for (int k = 0; k < t->piece_count; k++)
            if (it->obj[k] >= 0) object_set_world_matrix(&s->objects[it->obj[k]], mat4_mul(W, t->pieces[k].rest));
    }
    item_apply(s, t, it);
    it->active_count = 0;
    for (int k = 0; k < t->piece_count; k++) it->active_count += it->active[k];
    return true;
}

// --- SimType callbacks ---------------------------------------------------------------------------------------------------

static int g_events_frame = INT32_MIN;
static const Scene* g_events_scene;

static bool runtime_sync(Scene* s, int** owner_item, int** owner_piece) {
    DestructionData* d = s->destruction;
    struct DestructionRuntime* rt = runtime_of(s);
    if (!rt) return false;
    if (rt->count != d->count) {
        for (int i = d->count; i < rt->count; i++) ditem_free(&rt->items[i]);
        DItem* n = realloc(rt->items, (size_t)(d->count ? d->count : 1) * sizeof *n);
        if (!n) return false;
        for (int i = rt->count; i < d->count; i++) {
            memset(&n[i], 0, sizeof n[i]);
            n[i].last_frame = INT32_MIN;
        }
        rt->items = n;
        rt->count = d->count;
    }
    *owner_item = malloc((size_t)(s->object_count ? s->object_count : 1) * sizeof **owner_item);
    *owner_piece = malloc((size_t)(s->object_count ? s->object_count : 1) * sizeof **owner_piece);
    if (!*owner_item || !*owner_piece) {
        free(*owner_item);
        free(*owner_piece);
        return false;
    }
    for (int i = 0; i < s->object_count; i++) (*owner_item)[i] = (*owner_piece)[i] = -1;
    for (int i = 0; i < d->count; i++) {
        if (!item_sync(s, &d->items[i], &rt->items[i])) continue;
        for (int k = 0; k < d->items[i].piece_count; k++) {
            int o = rt->items[i].obj[k];
            if (o >= 0) {
                (*owner_item)[o] = i;
                (*owner_piece)[o] = k;
            }
        }
    }
    return true;
}

static void destruction_evaluate(Scene* s) {
    DestructionData* d = s->destruction;
    if (!d || !d->count) {
        if (d && d->rt) d->rt->nevents = 0;
        return;
    }
    int frame = s->frame_current;
    struct DestructionRuntime* rt = runtime_of(s);
    if (!rt) return;
    bool new_frame = g_events_frame != frame || g_events_scene != s;
    int* owner_item;
    int* owner_piece;
    if (!runtime_sync(s, &owner_item, &owner_piece)) return;
    if (new_frame) rt->nevents = 0;
    g_events_frame = frame;
    g_events_scene = s;
    int start = sim_start_frame(s);
    for (int i = 0; i < d->count; i++) {
        const Destructible* t = &d->items[i];
        DItem* it = &rt->items[i];
        if (!it->obj) continue;
        if (it->last_frame == frame) continue; // already there (another evaluation of the same frame)
        int ev0 = rt->nevents;
        const DFrame* cf = item_cached(it, frame);
        if (cf && item_restore(s, t, it, cf)) {
            it->last_frame = frame;
            continue;
        }
        if (frame <= start) {
            item_reset_state(s, t, it);
            it->last_frame = frame;
            item_store(s, t, it, frame, ev0);
            continue;
        }
        if (it->last_frame == frame - 1) {
            item_step(s, i, t, it, frame, owner_item, owner_piece);
            it->last_frame = frame;
            item_store(s, t, it, frame, ev0);
            continue;
        }
        // a jump without catch_up: the nearest cached frame before (or the start); playing on simulates from there
        const DFrame* best = NULL;
        for (int k = it->nframes - 1; k >= 0 && !best; k--)
            if (it->frames[k].frame < frame) best = &it->frames[k];
        if (best && item_restore(s, t, it, best)) it->last_frame = best->frame;
        else {
            item_reset_state(s, t, it);
            it->last_frame = start;
        }
        rt->nevents = ev0;
    }
    free(owner_item);
    free(owner_piece);
}

// A jump: evaluates the scene frame by frame from the last valid state (the rigid bodies step, then this).
static int destruction_catch_up(Scene* s, int frame) {
    DestructionData* d = s->destruction;
    if (!d || !d->count || !d->rt) return 0;
    struct DestructionRuntime* rt = d->rt;
    if (rt->catching) return 0;
    int from = INT32_MAX, start = sim_start_frame(s);
    for (int i = 0; i < rt->count && i < d->count; i++) {
        DItem* it = &rt->items[i];
        if (item_cached(it, frame)) continue;
        int last = start;
        for (int k = it->nframes - 1; k >= 0; k--)
            if (it->frames[k].frame < frame) {
                last = it->frames[k].frame;
                break;
            }
        if (last < from) from = last;
    }
    if (from == INT32_MAX || from >= frame - 1) return 0;
    rt->catching = 1;
    int keep = s->frame_current, n = 0;
    for (int f = from; f < frame; f++) {
        s->frame_current = f;
        anim_evaluate_scene(s, (float)f);
        scene_evaluate(s, -1);
        n++;
    }
    s->frame_current = keep;
    rt->catching = 0;
    return n;
}

static int destruction_count(const Scene* s) { return s->destruction ? s->destruction->count : 0; }

static void destruction_instance(const Scene* s, int i, char* name, int cap, int* object) {
    const Destructible* t = destruction_get(s, i);
    if (!t) return;
    snprintf(name, (size_t)cap, "%s", t->object);
    if (object) *object = find_object(s, t->object);
}

static void destruction_reset(Scene* s, int i) {
    DestructionData* d = s->destruction;
    if (!d || !d->rt) return;
    for (int k = 0; k < d->rt->count; k++)
        if ((i < 0 || k == i) && !d->rt->items[k].baked) item_reset_cache(&d->rt->items[k]);
}

static bool destruction_bake(Scene* s, int i, int task_id, char* err, int cap) {
    DestructionData* d = s->destruction;
    if (!d || i < 0 || i >= d->count) return true;
    int keep = s->frame_current;
    int start = s->rigid.frame_start, end = s->rigid.frame_end;
    if (d->rt && i < d->rt->count) item_reset_cache(&d->rt->items[i]);
    for (int f = start; f <= end; f++) {
        if (task_id && task_cancel_requested(task_id)) {
            if (err) snprintf(err, (size_t)cap, "%s", N_("Cancelado"));
            s->frame_current = keep;
            return false;
        }
        s->frame_current = f;
        anim_evaluate_scene(s, (float)f);
        scene_evaluate(s, -1);
        if (task_id) task_set_progress(task_id, (float)(f - start + 1) / (float)(end - start + 1));
    }
    if (d->rt && i < d->rt->count) d->rt->items[i].baked = true;
    s->frame_current = keep;
    anim_evaluate_scene(s, (float)keep);
    scene_evaluate(s, -1);
    return true;
}

static void destruction_free_bake(Scene* s, int i) {
    DestructionData* d = s->destruction;
    if (!d || !d->rt || i < 0 || i >= d->rt->count) return;
    d->rt->items[i].baked = false;
    item_reset_cache(&d->rt->items[i]);
}

static int destruction_frame_states(const Scene* s, int i, int start, int count, uint8_t* out) {
    const DestructionData* d = s->destruction;
    memset(out, SIM_FRAME_NONE, (size_t)count);
    if (!d || !d->rt || i < 0 || i >= d->rt->count) return count;
    const DItem* it = &d->rt->items[i];
    for (int k = 0; k < it->nframes; k++) {
        int f = it->frames[k].frame - start;
        if (f >= 0 && f < count) out[f] = it->baked ? SIM_FRAME_BAKED : SIM_FRAME_CACHED;
    }
    return count;
}

void destruction_stats(const Scene* s, int index, DestrStats* out) {
    memset(out, 0, sizeof *out);
    const Destructible* t = destruction_get(s, index);
    if (!t) return;
    out->pieces = t->piece_count;
    out->glue = t->glue_count;
    const DestructionData* d = s->destruction;
    if (!d->rt || index >= d->rt->count) return;
    const DItem* it = &d->rt->items[index];
    out->active = it->active_count;
    out->broken = it->broken_count;
    out->swapped = it->swapped;
    out->frames_cached = it->nframes;
    out->memory = it->cache_bytes + (size_t)t->glue_count * 8 + (size_t)it->chip_cap * sizeof(Chip);
    for (int k = 0; k < it->chip_cap; k++) out->debris += it->chips[k].age >= 0.0f;
}

int destruction_glue_left(const Scene* s, int index) {
    const Destructible* t = destruction_get(s, index);
    if (!t) return 0;
    const DestructionData* d = s->destruction;
    if (!d->rt || index >= d->rt->count || !d->rt->items[index].broken) return t->glue_count;
    int n = 0;
    for (int g = 0; g < t->glue_count; g++) n += !d->rt->items[index].broken[g];
    return n;
}

static void destruction_sim_stats(const Scene* s, int i, SimStats* out) {
    DestrStats st;
    destruction_stats(s, i, &st);
    out->elements = st.pieces;
    out->frames_cached = st.frames_cached;
    out->memory = st.memory;
    const DestructionData* d = s->destruction;
    if (d && d->rt && i < d->rt->count) {
        out->ms_step = d->rt->items[i].ms_step;
        out->baked = d->rt->items[i].baked;
    }
    snprintf(out->info, sizeof out->info, TR("%d peças, %d ativas, %d de %d colas quebradas, %d detritos"), st.pieces, st.active,
             st.broken, st.glue, st.debris);
}

static void destruction_scene_freed(Scene* s) {
    destruction_data_free(s->destruction);
    s->destruction = NULL;
    g_events_frame = INT32_MIN;
    g_events_scene = NULL;
}

// The debris meshes (GEOMETRY stage: after the deformations, which leave a plain mesh undeformed): the live chips.
static void debris_evaluate(Scene* s) {
    DestructionData* d = s->destruction;
    if (!d || !d->rt) return;
    for (int i = 0; i < d->count && i < d->rt->count; i++) {
        DItem* it = &d->rt->items[i];
        int o = it->debris_obj;
        if (o < 0 || o >= s->object_count || !it->chip_cap || s->objects[o].mesh < 0) continue;
        Mesh* m = &s->meshes[s->objects[o].mesh];
        if (m->vert_count != (uint32_t)it->chip_cap * 4u || !scene_deformed_topology(m)) continue;
        Mesh* dm = m->deformed;
        static const float T[4][3] = { { 1, 1, 1 }, { 1, -1, -1 }, { -1, 1, -1 }, { -1, -1, 1 } };
        // free chips collapse to a point where the object stands (flat: nothing drawn, the bounds stay near)
        vec3 home = it->src_obj >= 0 ? object_world_pos(&s->objects[it->src_obj]) : v3(0, 0, 0);
        // The same chips as last time (a frame evaluated again, a paused playback): nothing to write, and the serial
        // stays (it bumped on every evaluation, so the Rendered viewport restarted on every UI frame)
        uint64_t key = fnv(1469598103934665603ull, &home, sizeof home);
        key = fnv(key, it->chips, sizeof *it->chips * (size_t)it->chip_cap);
        key = fnv(key, &m->revision, sizeof m->revision);
        if (key == it->debris_drawn && m->deform_rev == m->revision) {
            m->deform_on = true; // the deformations' loop of scene_evaluate clears it on every evaluation
            m->deform_arm = -1;
            m->deform_pending = false;
            continue;
        }
        it->debris_drawn = key;
        for (int k = 0; k < it->chip_cap; k++) {
            const Chip* c = &it->chips[k];
            vec3* v = &dm->co[k * 4];
            if (c->age < 0.0f) {
                for (int q = 0; q < 4; q++) v[q] = home;
                continue;
            }
            float cs = cosf(c->ang), sn = sinf(c->ang), r = c->size * 0.5f;
            for (int q = 0; q < 4; q++) {
                float x = T[q][0] * r, y = T[q][1] * r, z = T[q][2] * r * 0.6f;
                v[q] = v3(c->p[0] + x * cs - y * sn, c->p[1] + x * sn + y * cs, c->p[2] + z);
            }
        }
        mesh_update_positions(dm);
        m->deform_on = true;
        m->deform_arm = -1;
        m->deform_pending = false;
        m->deform_rev = m->revision;
        m->deform_serial++;
    }
}

void destruction_sim_register(void) {
    SimType t;
    memset(&t, 0, sizeof t);
    t.id = "DESTRUCTION";
    t.name = N_("Destruição");
    t.icon = 0;
    t.stage = SIM_STAGE_TRANSFORMS;
    t.order = 20;
    t.count = destruction_count;
    t.instance = destruction_instance;
    t.evaluate = destruction_evaluate;
    t.catch_up = destruction_catch_up;
    t.reset = destruction_reset;
    t.bake = destruction_bake;
    t.free_bake = destruction_free_bake;
    t.frame_states = destruction_frame_states;
    t.stats = destruction_sim_stats;
    t.scene_freed = destruction_scene_freed;
    sim_type_register(&t);
    SimType db;
    memset(&db, 0, sizeof db);
    db.id = "DESTRUCTION_DEBRIS";
    db.name = N_("Detritos");
    db.stage = SIM_STAGE_GEOMETRY;
    db.order = 25;
    db.evaluate = debris_evaluate;
    sim_type_register(&db);
}

// --- .tlend v43 ----------------------------------------------------------------------------------------------------------

static void save_name(FILE* f, const char* tag, const char* name) { fprintf(f, "%s %s\n", tag, name); }

void destruction_save(FILE* f, const Scene* s) {
    const DestructionData* d = s->destruction;
    if (!d || !d->count) return;
    fprintf(f, "destruction %d %u\n", d->count, d->next_id);
    char buf[4096];
    for (int i = 0; i < d->count; i++) {
        const Destructible* t = &d->items[i];
        fprintf(f, "dst %u %d %d %.9g %.9g %d\n", t->id, t->piece_count, t->glue_count, t->mean_size, t->floor_z, t->failed_faces);
        save_name(f, "dsto", t->object);
        save_name(f, "dstc", t->collection);
        save_name(f, "dstd", t->debris_object);
        fracture_settings_params(&t->fracture, buf, sizeof buf);
        fprintf(f, "dfs %s\n", buf);
        destr_glue_params(&t->glue, buf, sizeof buf);
        fprintf(f, "dgl %s\n", buf);
        for (int k = 0; k < t->piece_count; k++) {
            const DestrPiece* p = &t->pieces[k];
            fprintf(f, "dp %.9g %.9g %d %d %d", p->volume, p->size, p->cluster, p->level, p->anchor ? 1 : 0);
            for (int e = 0; e < 16; e++) fprintf(f, " %.9g", p->rest.m[e]);
            fprintf(f, " %s\n", p->name);
        }
        for (int g = 0; g < t->glue_count; g++) {
            const DestrGlueRec* r = &t->glues[g];
            fprintf(f, "dg %d %d %.9g %.9g %.9g %.9g %.9g %d %d\n", r->a, r->b, r->threshold, r->area, r->point.x, r->point.y,
                    r->point.z, r->level, r->intra ? 1 : 0);
        }
    }
    fprintf(f, "dend\n");
}

static bool dline(FILE* f, char** line, size_t* cap) {
    size_t len = 0;
    if (!*line || *cap < 256) {
        char* n = realloc(*line, 4096);
        if (!n) return false;
        *line = n;
        *cap = 4096;
    }
    (*line)[0] = 0;
    for (;;) {
        if (!fgets(*line + len, (int)(*cap - len), f)) break;
        len += strlen(*line + len);
        if (len && (*line)[len - 1] == '\n') break;
        if (len + 1 >= *cap) {
            char* n = realloc(*line, *cap * 2);
            if (!n) return false;
            *line = n;
            *cap *= 2;
        }
    }
    while (len && ((*line)[len - 1] == '\n' || (*line)[len - 1] == '\r')) (*line)[--len] = 0;
    return len > 0 || !feof(f);
}

static void read_tail_name(const char* line, const char* tag, char* out, size_t cap) {
    size_t tl = strlen(tag);
    const char* p = line + tl;
    if (*p == ' ') p++;
    snprintf(out, cap, "%s", p);
}

bool destruction_load(FILE* f, char** line, size_t* cap, Scene* s) {
    int count = 0;
    unsigned next = 1;
    if (sscanf(*line, "destruction %d %u", &count, &next) != 2 || count < 0 || count > 100000) return false;
    DestructionData* d = destruction_data(s);
    if (!d) return false;
    for (int i = 0; i < count; i++) {
        Destructible t;
        memset(&t, 0, sizeof t);
        fracture_settings_defaults(&t.fracture);
        destr_glue_defaults(&t.glue);
        unsigned id = 0;
        if (!dline(f, line, cap) ||
            sscanf(*line, "dst %u %d %d %f %f %d", &id, &t.piece_count, &t.glue_count, &t.mean_size, &t.floor_z, &t.failed_faces) != 6 ||
            t.piece_count < 0 || t.glue_count < 0 || t.piece_count > 10000000 || t.glue_count > 100000000)
            return false;
        t.id = id;
        if (!dline(f, line, cap) || strncmp(*line, "dsto", 4) != 0) return false;
        read_tail_name(*line, "dsto", t.object, sizeof t.object);
        if (!dline(f, line, cap) || strncmp(*line, "dstc", 4) != 0) return false;
        read_tail_name(*line, "dstc", t.collection, sizeof t.collection);
        if (!dline(f, line, cap) || strncmp(*line, "dstd", 4) != 0) return false;
        read_tail_name(*line, "dstd", t.debris_object, sizeof t.debris_object);
        if (!dline(f, line, cap) || strncmp(*line, "dfs", 3) != 0) return false;
        fracture_settings_set_params(&t.fracture, *line + 4);
        if (!dline(f, line, cap) || strncmp(*line, "dgl", 3) != 0) return false;
        destr_glue_set_params(&t.glue, *line + 4);
        t.pieces = calloc((size_t)(t.piece_count ? t.piece_count : 1), sizeof *t.pieces);
        t.glues = calloc((size_t)(t.glue_count ? t.glue_count : 1), sizeof *t.glues);
        if (!t.pieces || !t.glues) {
            destructible_free(&t);
            return false;
        }
        for (int k = 0; k < t.piece_count; k++) {
            DestrPiece* p = &t.pieces[k];
            if (!dline(f, line, cap)) {
                destructible_free(&t);
                return false;
            }
            int anchor = 0, used = 0;
            if (sscanf(*line, "dp %f %f %d %d %d%n", &p->volume, &p->size, &p->cluster, &p->level, &anchor, &used) != 5) {
                destructible_free(&t);
                return false;
            }
            const char* q = *line + used;
            for (int e = 0; e < 16; e++) {
                char* end;
                p->rest.m[e] = strtof(q, &end);
                q = end;
            }
            if (*q == ' ') q++;
            snprintf(p->name, sizeof p->name, "%s", q);
            p->anchor = anchor != 0;
        }
        for (int g = 0; g < t.glue_count; g++) {
            DestrGlueRec* r = &t.glues[g];
            int intra = 0;
            if (!dline(f, line, cap) || sscanf(*line, "dg %d %d %f %f %f %f %f %d %d", &r->a, &r->b, &r->threshold, &r->area, &r->point.x,
                                               &r->point.y, &r->point.z, &r->level, &intra) != 9 ||
                r->a < 0 || r->b < 0 || r->a >= t.piece_count || r->b >= t.piece_count) {
                destructible_free(&t);
                return false;
            }
            r->intra = intra != 0;
        }
        if (d->count == d->cap) {
            int c = d->cap ? d->cap * 2 : 4;
            Destructible* n = realloc(d->items, (size_t)c * sizeof *n);
            if (!n) {
                destructible_free(&t);
                return false;
            }
            d->items = n;
            d->cap = c;
        }
        d->items[d->count++] = t;
    }
    d->next_id = next;
    if (!dline(f, line, cap) || strcmp(*line, "dend") != 0) return false;
    d->revision++;
    return true;
}
