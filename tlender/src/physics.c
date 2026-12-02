#include "physics.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "kernel/particle_kernel.h"
#include "scene.h"

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

void phys_field_defaults(PhysField* f, int type) {
    memset(f, 0, sizeof *f);
    f->type = (uint8_t)(phys_field_type_valid(type) ? type : FIELD_NONE);
    f->shape = (type == FIELD_WIND || type == FIELD_VORTEX) ? FIELD_SHAPE_PLANE : FIELD_SHAPE_POINT;
    f->falloff = FIELD_FALL_SPHERE;
    f->z_dir = FIELD_Z_BOTH;
    f->strength = 1.0f;
    f->flow = type == FIELD_WIND ? 1.0f : 0.0f;
    f->seed = 46;
    f->damping = 1.0f;
    f->apply_to_location = f->apply_to_rotation = true;
}

void phys_collision_defaults(PhysCollision* c) {
    memset(c, 0, sizeof *c);
    c->cull = true;
    c->thickness_outer = 0.02f;
    c->thickness_inner = 0.2f;
    c->cloth_friction = 5.0f;
    c->cloth_damping = 0.1f;
}

void phys_weights_defaults(PhysWeights* w) {
    w->all = 1.0f;
    w->gravity = 1.0f;
    for (int i = 0; i < FIELD_TYPE_MAX; i++) w->type[i] = 1.0f;
}

static const struct {
    int type;
    const char* id;
    const char* name;
} FIELD_TYPES[] = {
    { FIELD_FORCE, "FORCE", N_("Força") },           { FIELD_WIND, "WIND", N_("Vento") },
    { FIELD_VORTEX, "VORTEX", N_("Vórtice") },       { FIELD_MAGNET, "MAGNET", N_("Magnético") },
    { FIELD_HARMONIC, "HARMONIC", N_("Harmônico") }, { FIELD_CHARGE, "CHARGE", N_("Carga") },
    { FIELD_LENNARDJ, "LENNARDJ", N_("Lennard-Jones") }, { FIELD_TURBULENCE, "TURBULENCE", N_("Turbulência") },
    { FIELD_DRAG, "DRAG", N_("Arrasto") },
};
#define FIELD_TYPE_LIST (int)(sizeof FIELD_TYPES / sizeof FIELD_TYPES[0])

bool phys_field_type_valid(int type) {
    for (int i = 0; i < FIELD_TYPE_LIST; i++)
        if (FIELD_TYPES[i].type == type) return true;
    return false;
}
const char* phys_field_type_name(int type) {
    for (int i = 0; i < FIELD_TYPE_LIST; i++)
        if (FIELD_TYPES[i].type == type) return FIELD_TYPES[i].name;
    return N_("Nenhum");
}
const char* phys_field_type_id(int type) {
    for (int i = 0; i < FIELD_TYPE_LIST; i++)
        if (FIELD_TYPES[i].type == type) return FIELD_TYPES[i].id;
    return NULL;
}
int phys_field_type_from_id(const char* id) {
    for (int i = 0; id && i < FIELD_TYPE_LIST; i++)
        if (strcmp(FIELD_TYPES[i].id, id) == 0) return FIELD_TYPES[i].type;
    return -1;
}

// "k=v;k=v" through a table of fields (float, int, uint8 or bool members)
typedef enum { KV_F, KV_I, KV_U8, KV_B } KvKind;
typedef struct KvField {
    const char* name;
    KvKind kind;
    size_t off;
} KvField;

static int kv_write(const void* base, const KvField* t, int n, char* out, int cap) {
    int len = 0;
    if (cap > 0) out[0] = 0;
    for (int i = 0; i < n; i++) {
        const char* p = (const char*)base + t[i].off;
        char v[64];
        switch (t[i].kind) {
        case KV_F: snprintf(v, sizeof v, "%.9g", *(const float*)p); break;
        case KV_I: snprintf(v, sizeof v, "%d", *(const int*)p); break;
        case KV_U8: snprintf(v, sizeof v, "%d", *(const uint8_t*)p); break;
        default: snprintf(v, sizeof v, "%d", *(const bool*)p ? 1 : 0); break;
        }
        int w = snprintf(out + len, len < cap ? (size_t)(cap - len) : 0, "%s%s=%s", i ? ";" : "", t[i].name, v);
        if (w > 0) len += w;
    }
    return len;
}

static void kv_read(void* base, const KvField* t, int n, const char* list) {
    const char* q = list;
    while (q && *q) {
        const char* end = strchr(q, ';');
        size_t len = end ? (size_t)(end - q) : strlen(q);
        char tok[128];
        if (len >= sizeof tok) len = sizeof tok - 1;
        memcpy(tok, q, len);
        tok[len] = 0;
        char* eq = strchr(tok, '=');
        if (eq) {
            *eq = 0;
            for (int i = 0; i < n; i++) {
                if (strcmp(t[i].name, tok) != 0) continue;
                char* p = (char*)base + t[i].off;
                switch (t[i].kind) {
                case KV_F: *(float*)p = (float)atof(eq + 1); break;
                case KV_I: *(int*)p = atoi(eq + 1); break;
                case KV_U8: *(uint8_t*)p = (uint8_t)atoi(eq + 1); break;
                default: *(bool*)p = atoi(eq + 1) != 0; break;
                }
                break;
            }
        }
        q = end ? end + 1 : NULL;
    }
}

#define FF(n, k, m) { n, k, offsetof(PhysField, m) }
static const KvField FIELD_KV[] = {
    FF("type", KV_U8, type), FF("shape", KV_U8, shape), FF("falloff_type", KV_U8, falloff), FF("z_direction", KV_U8, z_dir),
    FF("strength", KV_F, strength), FF("flow", KV_F, flow), FF("noise", KV_F, noise), FF("seed", KV_I, seed),
    FF("size", KV_F, size), FF("damping", KV_F, damping), FF("falloff_power", KV_F, falloff_power),
    FF("distance_min", KV_F, distance_min), FF("distance_max", KV_F, distance_max), FF("radial_min", KV_F, radial_min),
    FF("radial_max", KV_F, radial_max), FF("radial_falloff", KV_F, radial_falloff), FF("use_min_distance", KV_B, use_min_distance),
    FF("use_max_distance", KV_B, use_max_distance), FF("use_radial_min", KV_B, use_radial_min),
    FF("use_radial_max", KV_B, use_radial_max), FF("use_gravity_falloff", KV_B, use_gravitation),
    FF("use_global_coords", KV_B, use_global_coords), FF("apply_to_location", KV_B, apply_to_location),
    FF("apply_to_rotation", KV_B, apply_to_rotation),
};
#undef FF
#define CF(n, k, m) { n, k, offsetof(PhysCollision, m) }
static const KvField COLL_KV[] = {
    CF("use", KV_B, use), CF("use_particle_kill", KV_B, kill), CF("use_culling", KV_B, cull),
    CF("damping_factor", KV_F, damping), CF("damping_random", KV_F, damping_random), CF("friction_factor", KV_F, friction),
    CF("friction_random", KV_F, friction_random), CF("permeability", KV_F, permeability), CF("stickiness", KV_F, stickiness),
    CF("thickness_outer", KV_F, thickness_outer), CF("thickness_inner", KV_F, thickness_inner),
    CF("cloth_friction", KV_F, cloth_friction), CF("damping", KV_F, cloth_damping), CF("use_normal", KV_B, use_normal),
};
#undef CF

int phys_field_params(const PhysField* f, char* out, int cap) {
    return kv_write(f, FIELD_KV, (int)(sizeof FIELD_KV / sizeof FIELD_KV[0]), out, cap);
}
void phys_field_set_params(PhysField* f, const char* list) {
    kv_read(f, FIELD_KV, (int)(sizeof FIELD_KV / sizeof FIELD_KV[0]), list);
    if (!phys_field_type_valid(f->type)) f->type = FIELD_NONE;
}
int phys_collision_params(const PhysCollision* c, char* out, int cap) {
    return kv_write(c, COLL_KV, (int)(sizeof COLL_KV / sizeof COLL_KV[0]), out, cap);
}
void phys_collision_set_params(PhysCollision* c, const char* list) {
    kv_read(c, COLL_KV, (int)(sizeof COLL_KV / sizeof COLL_KV[0]), list);
}

// ---------------------------------------------------------------------------
// World buffer
// ---------------------------------------------------------------------------

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

static bool wgrow(PhysWorld* w, int need) {
    if (need <= w->cap) return true;
    int cap = w->cap ? w->cap : 1024;
    while (cap < need) cap = cap < (1 << 29) ? cap * 2 : need;
    float* d = realloc(w->data, sizeof *d * (size_t)cap);
    if (!d) return false;
    w->data = d;
    w->cap = cap;
    return true;
}
static void wint(PhysWorld* w, int i, int v) { memcpy(&w->data[i], &v, sizeof v); }

void phys_world_free(PhysWorld* w) {
    free(w->data);
    memset(w, 0, sizeof *w);
}

static bool object_shown(const Scene* s, const Object* o) { return o->visible; }

// S2: colliders left out of the worlds built while the filter is set (they reach the solver as signed distance grids
// made on the GPU instead: sim_sdf.h).
static bool (*g_skip_fn)(void* user, int object);
static void* g_skip_user;
void phys_world_set_collider_skip(bool (*fn)(void* user, int object), void* user) {
    g_skip_fn = fn;
    g_skip_user = user;
}
static bool collider_skipped(int object) { return g_skip_fn && g_skip_fn(g_skip_user, object); }

// BVH over the triangle centroids: median split along the widest axis, leaves of up to 4 triangles. tris: PKT_SIZE
// floats each (reordered in place); nodes written to w at noff. Returns the node count.
typedef struct BvhItem {
    float c[3];
    float bmin[3], bmax[3];
    int tri;
} BvhItem;

static void item_bounds(const BvhItem* it, int n, float* bmin, float* bmax) {
    for (int k = 0; k < 3; k++) {
        bmin[k] = 1e30f;
        bmax[k] = -1e30f;
    }
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 3; k++) {
            if (it[i].bmin[k] < bmin[k]) bmin[k] = it[i].bmin[k];
            if (it[i].bmax[k] > bmax[k]) bmax[k] = it[i].bmax[k];
        }
}

static void select_nth(BvhItem* it, int n, int k, int axis) {
    int lo = 0, hi = n - 1;
    while (lo < hi) {
        float pivot = it[(lo + hi) / 2].c[axis];
        int i = lo, j = hi;
        while (i <= j) {
            while (it[i].c[axis] < pivot) i++;
            while (it[j].c[axis] > pivot) j--;
            if (i <= j) {
                BvhItem t = it[i];
                it[i] = it[j];
                it[j] = t;
                i++;
                j--;
            }
        }
        if (k <= j) hi = j;
        else if (k >= i) lo = i;
        else break;
    }
}

static int bvh_build(PhysWorld* w, int noff, BvhItem* items, int n) {
    if (n <= 0) return 0;
    int max_nodes = 2 * n;
    // explicit stack of (node, first item, count)
    int* st = malloc(sizeof *st * 3 * (size_t)(64 + 2 * 64));
    int sp = 0, nodes = 1;
    st[sp++] = 0;
    st[sp++] = 0;
    st[sp++] = n;
    while (sp) {
        int count = st[--sp], first = st[--sp], node = st[--sp];
        float bmin[3], bmax[3];
        item_bounds(items + first, count, bmin, bmax);
        int b = noff + node * PKN_SIZE;
        for (int k = 0; k < 3; k++) {
            w->data[b + k] = bmin[k];
            w->data[b + 3 + k] = bmax[k];
        }
        if (count <= 4 || nodes + 2 > max_nodes || sp + 6 > 3 * 128) {
            wint(w, b + 6, first);
            wint(w, b + 7, count);
            continue;
        }
        float cmin[3] = { 1e30f, 1e30f, 1e30f }, cmax[3] = { -1e30f, -1e30f, -1e30f };
        for (int i = first; i < first + count; i++)
            for (int k = 0; k < 3; k++) {
                if (items[i].c[k] < cmin[k]) cmin[k] = items[i].c[k];
                if (items[i].c[k] > cmax[k]) cmax[k] = items[i].c[k];
            }
        int axis = 0;
        for (int k = 1; k < 3; k++)
            if (cmax[k] - cmin[k] > cmax[axis] - cmin[axis]) axis = k;
        int half = count / 2;
        select_nth(items + first, count, half, axis);
        int left = nodes;
        nodes += 2;
        wint(w, b + 6, left);
        wint(w, b + 7, 0);
        st[sp++] = left;
        st[sp++] = first;
        st[sp++] = half;
        st[sp++] = left + 1;
        st[sp++] = first + half;
        st[sp++] = count - half;
    }
    free(st);
    return nodes;
}

mat4 phys_object_matrix_at(const Scene* s, int object, float frame) {
    if (object < 0 || object >= s->object_count) return mat4_identity();
    const Object* o = &s->objects[object];
    float v[10];
    anim_target_values(s, object, -1, frame, v);
    Object tmp = *o;
    tmp.loc = v3(v[0], v[1], v[2]);
    tmp.rot = v3(v[3], v[4], v[5]);
    tmp.scale = v3(v[6], v[7], v[8]);
    return object_matrix(&tmp);
}

static bool world_build(PhysWorld* w, const Scene* s, float frame, int what, bool at);
bool phys_world_build(PhysWorld* w, const Scene* s, float frame, int what) { return world_build(w, s, frame, what, false); }
bool phys_world_build_at(PhysWorld* w, const Scene* s, float frame, int what) { return world_build(w, s, frame, what, true); }

static bool world_build(PhysWorld* w, const Scene* s, float frame, int what, bool at) {
    // key: everything the buffer reads
    uint64_t key = 1469598103934665603ull;
    key = fnv(key, &what, sizeof what);
    key = fnv(key, &s->gravity, sizeof s->gravity);
    key = fnv(key, &s->use_gravity, sizeof s->use_gravity);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        bool field = (what & PHYS_WORLD_FIELDS) && o->field.type != FIELD_NONE && object_shown(s, o);
        bool coll = (what & PHYS_WORLD_COLLIDERS) && o->collision.use && !collider_skipped(i) && object_has_mesh(o) && object_shown(s, o);
        if (!field && !coll) continue;
        mat4 m = at ? phys_object_matrix_at(s, i, frame) : object_matrix(o);
        key = fnv(key, &i, sizeof i);
        key = fnv(key, &m, sizeof m);
        if (field) key = fnv(key, &o->field, sizeof o->field);
        if (coll) {
            key = fnv(key, &o->collision, sizeof o->collision);
            const Mesh* me = object_eval_mesh(s, o);
            if (me) {
                key = fnv(key, &me, sizeof me);
                key = fnv(key, &me->revision, sizeof me->revision);
                key = fnv(key, &me->deform_serial, sizeof me->deform_serial);
                key = fnv(key, &me->tri_count, sizeof me->tri_count);
            }
        }
    }
    w->gravity = s->use_gravity ? s->gravity : v3(0, 0, 0);
    if (w->data && w->key == key) {
        w->data[PKW_FRAME] = frame;
        return true;
    }
    w->key = 0;
    w->fields = w->tris = w->nodes = w->colliders = 0;
    // sizes
    int nfield = 0, ntri = 0, ncol = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if ((what & PHYS_WORLD_FIELDS) && o->field.type != FIELD_NONE && object_shown(s, o)) nfield++;
        if ((what & PHYS_WORLD_COLLIDERS) && o->collision.use && !collider_skipped(i) && object_has_mesh(o) && object_shown(s, o)) {
            const Mesh* me = object_eval_mesh(s, o);
            if (me && me->tri_count) {
                ntri += (int)me->tri_count;
                ncol++;
            }
        }
    }
    int eff_off = PKW_HEADER, tri_off = eff_off + nfield * PKE_SIZE;
    int node_off = tri_off + ntri * PKT_SIZE, col_off = node_off + 2 * ntri * PKN_SIZE;
    int total = col_off + ncol * PKC_SIZE + (ncol ? 0 : 0);
    // the collider -> object table follows the colliders (one int per collider)
    total += ncol;
    if (!wgrow(w, total)) {
        w->count = 0;
        return false;
    }
    memset(w->data, 0, sizeof *w->data * (size_t)total);
    w->count = total;
    int fi = 0, ti = 0, ci = 0;
    BvhItem* items = ntri ? malloc(sizeof *items * (size_t)ntri) : NULL;
    if (ntri && !items) {
        w->count = 0;
        return false;
    }
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        bool any = ((what & PHYS_WORLD_FIELDS) && o->field.type != FIELD_NONE && object_shown(s, o)) ||
                   ((what & PHYS_WORLD_COLLIDERS) && o->collision.use && !collider_skipped(i) && object_has_mesh(o) && object_shown(s, o));
        if (!any) continue;
        mat4 m = at ? phys_object_matrix_at(s, i, frame) : object_matrix(o);
        if ((what & PHYS_WORLD_FIELDS) && o->field.type != FIELD_NONE && object_shown(s, o)) {
            const PhysField* f = &o->field;
            int b = eff_off + fi * PKE_SIZE;
            int flags = (f->use_min_distance ? PKE_USEMIN : 0) | (f->use_max_distance ? PKE_USEMAX : 0) |
                        (f->use_radial_min ? PKE_USEMINR : 0) | (f->use_radial_max ? PKE_USEMAXR : 0) |
                        (f->use_gravitation ? PKE_GRAVITATION : 0) | (f->use_global_coords ? PKE_GLOBAL_CO : 0) |
                        (f->apply_to_location ? PKE_DO_LOCATION : 0);
            wint(w, b + PKE_TYPE, f->type);
            wint(w, b + PKE_SHAPE, f->shape);
            wint(w, b + PKE_FALLOFF, f->falloff);
            wint(w, b + PKE_ZDIR, f->z_dir);
            wint(w, b + PKE_FLAGS, flags);
            // a field whose object is scaled to nothing does nothing (S29: the velocity brush keys the scale to zero
            // outside its stroke)
            w->data[b + PKE_STRENGTH] = v3_len(v3(m.m[8], m.m[9], m.m[10])) > 1e-12f ? f->strength : 0.0f;
            w->data[b + PKE_FLOW] = f->flow;
            w->data[b + PKE_NOISE] = f->noise;
            wint(w, b + PKE_SEED, f->seed);
            w->data[b + PKE_FSIZE] = f->size;
            w->data[b + PKE_DAMP] = f->damping;
            w->data[b + PKE_POWER] = f->falloff_power;
            w->data[b + PKE_MINDIST] = f->distance_min;
            w->data[b + PKE_MAXDIST] = f->distance_max;
            w->data[b + PKE_MINRAD] = f->radial_min;
            w->data[b + PKE_MAXRAD] = f->radial_max;
            w->data[b + PKE_POWER_R] = f->radial_falloff;
            vec3 z = v3_norm(v3(m.m[8], m.m[9], m.m[10]));
            w->data[b + PKE_LOC] = m.m[12];
            w->data[b + PKE_LOC + 1] = m.m[13];
            w->data[b + PKE_LOC + 2] = m.m[14];
            w->data[b + PKE_NOR] = z.x;
            w->data[b + PKE_NOR + 1] = z.y;
            w->data[b + PKE_NOR + 2] = z.z;
            fi++;
        }
        if ((what & PHYS_WORLD_COLLIDERS) && o->collision.use && !collider_skipped(i) && object_has_mesh(o) && object_shown(s, o)) {
            const Mesh* me = object_eval_mesh(s, o);
            if (!me || !me->tri_count) continue;
            const PhysCollision* c = &o->collision;
            int cb = col_off + ci * PKC_SIZE;
            w->data[cb] = c->damping;
            w->data[cb + 1] = c->damping_random;
            w->data[cb + 2] = c->friction;
            w->data[cb + 3] = c->friction_random;
            w->data[cb + 4] = c->permeability;
            w->data[cb + 5] = c->stickiness;
            wint(w, cb + 6, (c->kill ? PKC_KILL : 0) | (c->cull ? PKC_CULL : 0));
            wint(w, col_off + ncol * PKC_SIZE + ci, i);
            for (uint32_t t = 0; t < me->tri_count; t++) {
                BvhItem* it = &items[ti];
                it->tri = ti;
                int tb = tri_off + ti * PKT_SIZE;
                for (int k = 0; k < 3; k++) {
                    const float* pp = me->rverts[me->rindices[t * 3 + k]].pos;
                    vec3 wp = mat4_mul_point(m, v3(pp[0], pp[1], pp[2]));
                    w->data[tb + k * 3] = wp.x;
                    w->data[tb + k * 3 + 1] = wp.y;
                    w->data[tb + k * 3 + 2] = wp.z;
                }
                wint(w, tb + 9, ci);
                for (int a = 0; a < 3; a++) {
                    float v0 = w->data[tb + a], v1 = w->data[tb + 3 + a], v2 = w->data[tb + 6 + a];
                    it->bmin[a] = fminf(v0, fminf(v1, v2));
                    it->bmax[a] = fmaxf(v0, fmaxf(v1, v2));
                    it->c[a] = (it->bmin[a] + it->bmax[a]) * 0.5f;
                }
                ti++;
            }
            ci++;
        }
    }
    int nodes = 0;
    if (ntri) {
        nodes = bvh_build(w, node_off, items, ntri);
        // the triangles in BVH order
        float* tmp = malloc(sizeof *tmp * (size_t)ntri * PKT_SIZE);
        if (tmp) {
            for (int i = 0; i < ntri; i++) memcpy(tmp + (size_t)i * PKT_SIZE, w->data + tri_off + items[i].tri * PKT_SIZE, sizeof *tmp * PKT_SIZE);
            memcpy(w->data + tri_off, tmp, sizeof *tmp * (size_t)ntri * PKT_SIZE);
            free(tmp);
        } else {
            nodes = 0;
        }
    }
    free(items);
    wint(w, PKW_EFF_COUNT, nfield);
    wint(w, PKW_EFF_OFF, eff_off);
    wint(w, PKW_TRI_COUNT, ntri);
    wint(w, PKW_TRI_OFF, tri_off);
    wint(w, PKW_NODE_COUNT, nodes);
    wint(w, PKW_NODE_OFF, node_off);
    wint(w, PKW_COL_COUNT, ncol);
    wint(w, PKW_COL_OFF, col_off);
    w->data[PKW_FRAME] = frame;
    w->fields = nfield;
    w->tris = ntri;
    w->nodes = nodes;
    w->colliders = ncol;
    w->key = key;
    return true;
}

int phys_world_collider_object(const PhysWorld* w, int collider) {
    if (!w->data || collider < 0 || collider >= w->colliders) return -1;
    int off;
    int col_off;
    memcpy(&col_off, &w->data[PKW_COL_OFF], sizeof col_off);
    off = col_off + w->colliders * PKC_SIZE + collider;
    int v;
    memcpy(&v, &w->data[off], sizeof v);
    return v;
}

// A system buffer with only what pk_effectors reads (the weights and the charge)
static void weights_buffer(float* sys, const PhysWeights* wt) {
    memset(sys, 0, sizeof(float) * PKS_HEADER);
    PhysWeights def;
    if (!wt) {
        phys_weights_defaults(&def);
        wt = &def;
    }
    sys[PKS_WEIGHTS] = wt->all;
    for (int i = 1; i < FIELD_TYPE_MAX; i++) sys[PKS_WEIGHTS + i] = wt->type[i];
}

vec3 phys_world_force(const PhysWorld* w, const PhysWeights* weights, vec3 pos, vec3 vel, float size, float charge, int index,
                      int step) {
    if (!w->data || w->fields == 0) return v3(0, 0, 0);
    float sys[PKS_HEADER];
    weights_buffer(sys, weights);
    PKGlobals g = { sys, w->data };
    return pk_effectors(&g, pos, vel, size, charge, index, step);
}

bool phys_world_raycast(const PhysWorld* w, vec3 a, vec3 b, float radius, int skip_object, PhysHit* hit) {
    if (!w->data || w->nodes == 0) return false;
    int skip = -1;
    for (int c = 0; skip_object >= 0 && c < w->colliders; c++)
        if (phys_world_collider_object(w, c) == skip_object) skip = c;
    float sys[PKS_HEADER];
    weights_buffer(sys, NULL);
    PKGlobals g = { sys, w->data };
    PKHit h = pk_collide_segment(&g, a, b, radius, skip);
    if (!h.hit) return false;
    if (hit) {
        hit->t = h.t;
        hit->normal = h.n;
        hit->object = phys_world_collider_object(w, h.collider);
    }
    return true;
}

// ---------------------------------------------------------------------------
// Solvers
// ---------------------------------------------------------------------------

#define MAX_SOLVERS 16
static PhysSolver g_solvers[MAX_SOLVERS];
static int g_solver_count;

bool phys_newton_step(const PhysStepContext* ctx, PhysBodies* b) {
    if (!ctx || !b || !b->pos || !b->vel || ctx->dt <= 0.0f) return false;
    PhysWeights def;
    const PhysWeights* wt = ctx->weights;
    if (!wt) {
        phys_weights_defaults(&def);
        wt = &def;
    }
    vec3 g = ctx->world ? v3_scale(ctx->world->gravity, wt->gravity) : v3(0, 0, 0);
    int stride = b->stride > 0 ? b->stride : 1;
    for (int i = 0; i < b->count; i++) {
        vec3* p = &b->pos[(size_t)i * stride];
        vec3* v = &b->vel[(size_t)i * stride];
        float mass = b->mass ? fmaxf(b->mass[i], 1e-6f) : 1.0f;
        float r = b->radius ? b->radius[i] : 0.001f;
        vec3 p0 = *p, v0 = *v;
        vec3 f0 = ctx->world ? phys_world_force(ctx->world, wt, p0, v0, r, 0.0f, i, ctx->step) : v3(0, 0, 0);
        vec3 a0 = v3_add(v3_scale(f0, 1.0f / mass), g);
        if (ctx->integrator == PHYS_INT_EULER || ctx->integrator == PHYS_INT_VERLET) {
            *p = v3_add(p0, v3_scale(v0, ctx->dt));
            *v = v3_add(v0, v3_scale(a0, ctx->dt));
        } else { // midpoint (RK4 falls back to it here)
            vec3 pm = v3_add(p0, v3_scale(v0, ctx->dt * 0.5f)), vm = v3_add(v0, v3_scale(a0, ctx->dt * 0.5f));
            vec3 f1 = ctx->world ? phys_world_force(ctx->world, wt, pm, vm, r, 0.0f, i, ctx->step) : v3(0, 0, 0);
            vec3 a1 = v3_add(v3_scale(f1, 1.0f / mass), g);
            *p = v3_add(p0, v3_scale(vm, ctx->dt));
            *v = v3_add(v0, v3_scale(a1, ctx->dt));
        }
        PhysHit h;
        if (ctx->collide && ctx->world && phys_world_raycast(ctx->world, p0, *p, r, -1, &h)) {
            vec3 c = v3_add(p0, v3_scale(v3_sub(*p, p0), h.t));
            float vn = v3_dot(*v, h.normal);
            if (vn < 0.0f) *v = v3_sub(*v, v3_scale(h.normal, 2.0f * vn));
            *p = v3_add(c, v3_scale(h.normal, r + 1e-4f));
        }
    }
    return true;
}

static void solvers_init(void) {
    if (g_solver_count) return;
    g_solvers[0] = (PhysSolver){ "NEWTON", N_("Newtoniana"), phys_newton_step };
    g_solver_count = 1;
}

bool phys_solver_register(const PhysSolver* s) {
    solvers_init();
    if (!s || !s->id || phys_solver_find(s->id) || g_solver_count >= MAX_SOLVERS) return false;
    g_solvers[g_solver_count++] = *s;
    return true;
}
const PhysSolver* phys_solver_find(const char* id) {
    solvers_init();
    for (int i = 0; id && i < g_solver_count; i++)
        if (strcmp(g_solvers[i].id, id) == 0) return &g_solvers[i];
    return NULL;
}
int phys_solver_count(void) {
    solvers_init();
    return g_solver_count;
}
const PhysSolver* phys_solver_at(int i) {
    solvers_init();
    return i >= 0 && i < g_solver_count ? &g_solvers[i] : NULL;
}
