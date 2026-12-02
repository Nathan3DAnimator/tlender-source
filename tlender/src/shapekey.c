#include "shapekey.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "platform.h"

// ---------------------------------------------------------------------------
// Sparse offsets
// ---------------------------------------------------------------------------

static void oom(void) {
    fprintf(stderr, "[Tlender] sem memória\n");
    abort();
}

// Copy on write: the offset arrays of a key may be shared with its copies (undo snapshots, duplicated meshes) through a
// count; a key writes to them only after taking its own (key_own).
static void key_own(ShapeKey* k) {
    if (!k->shared) return;
    if (*k->shared > 1) {
        uint32_t c = k->n ? k->n : 1;
        uint32_t* vi = malloc(sizeof *vi * c);
        vec3* d = malloc(sizeof *d * c);
        if (!vi || !d) oom();
        if (k->n) {
            memcpy(vi, k->vi, sizeof *vi * k->n);
            memcpy(d, k->d, sizeof *d * k->n);
        }
        (*k->shared)--;
        k->vi = vi;
        k->d = d;
        k->cap = c;
    } else {
        free(k->shared);
    }
    k->shared = NULL;
}

// Drops the arrays (freed unless shared with a copy).
static void key_release(ShapeKey* k) {
    if (k->shared && --*k->shared > 0) {
        k->shared = NULL;
    } else {
        free(k->shared);
        k->shared = NULL;
        free(k->vi);
        free(k->d);
    }
    k->vi = NULL;
    k->d = NULL;
    k->cap = 0;
}

static void key_reserve(ShapeKey* k, uint32_t need) {
    key_own(k);
    if (need <= k->cap) return;
    uint32_t c = k->cap ? k->cap : 16;
    while (c < need) c *= 2;
    uint32_t* vi = realloc(k->vi, sizeof *vi * c);
    if (vi) k->vi = vi;
    vec3* d = realloc(k->d, sizeof *d * c);
    if (d) k->d = d;
    if (!vi || !d) oom();
    k->cap = c;
}

static void key_clear(ShapeKey* k) { k->n = 0; }

static void key_free(ShapeKey* k) {
    key_release(k);
    k->n = 0;
}

// First entry at or after vertex v.
static uint32_t key_lower(const ShapeKey* k, uint32_t v) {
    uint32_t lo = 0, hi = k->n;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (k->vi[mid] < v) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static bool vzero(vec3 d) { return d.x == 0.0f && d.y == 0.0f && d.z == 0.0f; }

// dst = dst + a * w[v] * src, merged (w NULL: 1). Entries that become exactly zero are dropped.
static void key_axpy(ShapeKey* dst, const ShapeKey* src, float a, const float* w) {
    if (!src->n || a == 0.0f) return;
    uint32_t need = dst->n + src->n;
    uint32_t* vi = malloc(sizeof *vi * need);
    vec3* d = malloc(sizeof *d * need);
    if (!vi || !d) oom();
    uint32_t i = 0, j = 0, o = 0;
    while (i < dst->n || j < src->n) {
        uint32_t v;
        vec3 x;
        if (j >= src->n || (i < dst->n && dst->vi[i] < src->vi[j])) {
            v = dst->vi[i];
            x = dst->d[i++];
        } else {
            v = src->vi[j];
            float s = a * (w ? w[v] : 1.0f);
            vec3 y = v3_scale(src->d[j++], s);
            if (i < dst->n && dst->vi[i] == v) x = v3_add(dst->d[i++], y);
            else x = y;
        }
        if (vzero(x)) continue;
        vi[o] = v;
        d[o++] = x;
    }
    key_release(dst);
    dst->vi = vi;
    dst->d = d;
    dst->n = o;
    dst->cap = need;
}

// Every key i with src[i] != NULL: keys[i] += a[i] * src[i], the keys in parallel when there is much to merge.
typedef struct AxpyJob {
    ShapeKey* keys;
    const ShapeKey* const* src;
    const float* a;
} AxpyJob;

static void axpy_one(void* arg, int i) {
    AxpyJob* j = arg;
    if (j->src[i]) key_axpy(&j->keys[i], j->src[i], j->a[i], NULL);
}

static void keys_axpy(ShapeKey* keys, int count, const ShapeKey* const* src, const float* a) {
    AxpyJob j = { keys, src, a };
    size_t work = 0;
    for (int i = 0; i < count; i++) work += src[i] ? keys[i].n + src[i]->n : 0;
    if (count > 1 && work > 200000) tl_parallel_for(count, axpy_one, &j);
    else for (int i = 0; i < count; i++) axpy_one(&j, i);
}

// The same source and factor for every key (skip: a key left out, -1 none).
static void keys_axpy_all(ShapeKeys* sk, const ShapeKey* src, float a, int skip) {
    const ShapeKey* sb[64];
    float ab[64];
    const ShapeKey** s = sk->count <= 64 ? sb : malloc(sizeof *s * (size_t)sk->count);
    float* f = sk->count <= 64 ? ab : malloc(sizeof *f * (size_t)sk->count);
    if (!s || !f) oom();
    for (int i = 0; i < sk->count; i++) {
        s[i] = i == skip ? NULL : src;
        f[i] = a;
    }
    keys_axpy(sk->keys, sk->count, s, f);
    if (s != sb) free((void*)s);
    if (f != ab) free(f);
}

// Replaces the offsets with the non-zero ones of the dense d (nv vertices).
static void key_set_dense(ShapeKey* k, const vec3* d, uint32_t nv) {
    uint32_t n = 0;
    for (uint32_t v = 0; v < nv; v++) n += vzero(d[v]) ? 0 : 1;
    key_clear(k);
    key_reserve(k, n ? n : 1);
    for (uint32_t v = 0; v < nv; v++) {
        if (vzero(d[v])) continue;
        k->vi[k->n] = v;
        k->d[k->n++] = d[v];
    }
}

void shapekey_set_offsets(Mesh* m, int k, const vec3* d) {
    if (!m->sk || k < 0 || k >= m->sk->count) return;
    key_set_dense(&m->sk->keys[k], d, m->vert_count);
    m->sk->revision++;
}

static void key_copy_offsets(ShapeKey* dst, const ShapeKey* src) {
    key_clear(dst);
    if (!src->n) return;
    key_reserve(dst, src->n);
    memcpy(dst->vi, src->vi, sizeof *dst->vi * src->n);
    memcpy(dst->d, src->d, sizeof *dst->d * src->n);
    dst->n = src->n;
}

static void key_scatter(const ShapeKey* k, float a, const float* w, vec3* out) {
    for (uint32_t i = 0; i < k->n; i++) {
        uint32_t v = k->vi[i];
        float s = a * (w ? w[v] : 1.0f);
        out[v] = v3_add(out[v], v3_scale(k->d[i], s));
    }
}

static vec3 key_get(const ShapeKey* k, uint32_t v) {
    uint32_t i = key_lower(k, v);
    return i < k->n && k->vi[i] == v ? k->d[i] : v3(0, 0, 0);
}

// ---------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------

static void positions_changed(Mesh* m) {
    mesh_update_positions(m);
    m->gpu_dirty = true;
    m->overlay_dirty = true;
}

void shapekeys_touch(Mesh* m) {
    if (m->sk) m->sk->revision++;
}

ShapeKeys* shapekeys_ensure(Mesh* m) {
    if (m->sk) return m->sk;
    ShapeKeys* sk = calloc(1, sizeof *sk);
    if (!sk) return NULL;
    snprintf(sk->name, sizeof sk->name, "Key");
    sk->use_relative = true;
    sk->edit_key = -1;
    m->sk = sk;
    return sk;
}

void shapekeys_free(ShapeKeys* sk) {
    if (!sk) return;
    for (int i = 0; i < sk->count; i++) key_free(&sk->keys[i]);
    free(sk->keys);
    free(sk->orig);
    free(sk->orig_new);
    free(sk);
}

bool shapekeys_copy(ShapeKeys** dst, const ShapeKeys* src) {
    *dst = NULL;
    if (!src) return true;
    ShapeKeys* sk = malloc(sizeof *sk);
    if (!sk) return false;
    *sk = *src;
    sk->keys = NULL;
    sk->cap = 0;
    sk->orig = NULL;
    sk->orig_new = NULL;
    sk->orig_cap = 0;
    if (src->count) {
        sk->keys = calloc((size_t)src->count, sizeof *sk->keys);
        if (!sk->keys) {
            free(sk);
            return false;
        }
        sk->cap = src->count;
        for (int i = 0; i < src->count; i++) {
            // the offsets are shared (copy on write): an undo step costs nothing per offset
            ShapeKey* s = (ShapeKey*)&src->keys[i];
            if (s->vi && !s->shared) {
                s->shared = malloc(sizeof *s->shared);
                if (!s->shared) oom();
                *s->shared = 1;
            }
            if (s->shared) (*s->shared)++;
            sk->keys[i] = *s;
        }
    }
    if (src->orig && src->orig_cap) {
        sk->orig = malloc(sizeof *sk->orig * src->orig_cap);
        sk->orig_new = malloc(src->orig_cap);
        if (!sk->orig || !sk->orig_new) {
            shapekeys_free(sk);
            return false;
        }
        memcpy(sk->orig, src->orig, sizeof *sk->orig * src->orig_cap);
        memcpy(sk->orig_new, src->orig_new, src->orig_cap);
        sk->orig_cap = src->orig_cap;
    }
    *dst = sk;
    return true;
}

int shapekey_find(const Mesh* m, const char* name) {
    if (!m->sk || !name) return -1;
    for (int i = 0; i < m->sk->count; i++)
        if (strcmp(m->sk->keys[i].name, name) == 0) return i;
    return -1;
}

void shapekey_unique_name(const ShapeKeys* sk, int except, const char* base, char* out) {
    char stem[TL_SHAPEKEY_NAME_LEN];
    snprintf(stem, sizeof stem, "%.55s", base && base[0] ? base : "Key");
    snprintf(out, TL_SHAPEKEY_NAME_LEN, "%s", stem);
    for (int n = 1; sk && n <= sk->count + 1; n++) {
        bool taken = false;
        for (int i = 0; i < sk->count && !taken; i++) taken = i != except && strcmp(sk->keys[i].name, out) == 0;
        if (!taken) return;
        snprintf(out, TL_SHAPEKEY_NAME_LEN, "%s.%03d", stem, n);
    }
}

void shapekey_rename(Mesh* m, int k, const char* name, char* old_name) {
    if (!m->sk || k < 0 || k >= m->sk->count) return;
    if (old_name) memcpy(old_name, m->sk->keys[k].name, TL_SHAPEKEY_NAME_LEN);
    char out[TL_SHAPEKEY_NAME_LEN];
    shapekey_unique_name(m->sk, k, name, out);
    memcpy(m->sk->keys[k].name, out, sizeof out);
}

// The shape's base in the current mode: Mesh.co in Object Mode, where the vertices were when Edit Mode began.
static const vec3* key_base(const Mesh* m) {
    return m->sk && m->sk->edit_key >= 0 && m->sk->orig ? m->sk->orig : m->co;
}

static int add_key_slot(ShapeKeys* sk) {
    if (sk->count == sk->cap) {
        int cap = sk->cap ? sk->cap * 2 : 8;
        ShapeKey* nk = realloc(sk->keys, sizeof *nk * (size_t)cap);
        if (!nk) return -1;
        sk->keys = nk;
        sk->cap = cap;
    }
    ShapeKey* k = &sk->keys[sk->count];
    memset(k, 0, sizeof *k);
    k->slider_max = 1.0f;
    k->interp = SK_INTERP_LINEAR;
    k->pos = sk->count ? sk->keys[sk->count - 1].pos + 0.1f : 0.0f; // BKE_keyblock_add
    return sk->count++;
}

int shapekey_add(Mesh* m, const char* name, bool from_mix) {
    ShapeKeys* sk = shapekeys_ensure(m);
    if (!sk) return -1;
    bool first = sk->count == 0;
    vec3* mix = NULL;
    if (from_mix && !first && sk->edit_key < 0) {
        mix = malloc(sizeof *mix * (m->vert_count ? m->vert_count : 1));
        if (!mix) return -1;
        shapekeys_evaluate(m, mix);
    }
    int i = add_key_slot(sk);
    if (i < 0) {
        free(mix);
        return -1;
    }
    ShapeKey* k = &sk->keys[i];
    char base[TL_SHAPEKEY_NAME_LEN];
    if (name && name[0]) snprintf(base, sizeof base, "%s", name);
    else if (first) snprintf(base, sizeof base, "Basis");
    else snprintf(base, sizeof base, "Key %d", i);
    shapekey_unique_name(sk, i, base, k->name);
    k->value = 1.0f; // Blender 5.x: new keys start at 1
    if (mix) {
        for (uint32_t v = 0; v < m->vert_count; v++) mix[v] = v3_sub(mix[v], m->co[v]);
        key_set_dense(k, mix, m->vert_count);
        free(mix);
    } else if (!first) {
        key_copy_offsets(k, &sk->keys[0]); // the Basis' shape (in Edit Mode, its layer)
    }
    sk->active = i;
    sk->revision++;
    return i;
}

// Relative keys after removing key k (Blender's BKE_object_shapekey_remove).
static void remove_slot(ShapeKeys* sk, int k) {
    key_free(&sk->keys[k]);
    memmove(sk->keys + k, sk->keys + k + 1, sizeof *sk->keys * (size_t)(sk->count - k - 1));
    sk->count--;
    for (int i = 0; i < sk->count; i++) {
        ShapeKey* r = &sk->keys[i];
        if (r->relative == k) r->relative = 0;
        else if (r->relative >= k) r->relative--;
        if (r->relative < 0) r->relative = 0;
    }
    if (sk->active >= k && sk->active > 0) sk->active--;
    if (sk->active >= sk->count) sk->active = sk->count - 1;
    if (sk->active < 0) sk->active = 0;
}

// Object Mode: the reference moved to key 0's shape (its offsets go into Mesh.co).
static void rebase_to_first(Mesh* m) {
    ShapeKeys* sk = m->sk;
    if (!sk || !sk->count || !sk->keys[0].n) return;
    ShapeKey base = { 0 };
    key_copy_offsets(&base, &sk->keys[0]);
    key_scatter(&base, 1.0f, NULL, m->co);
    keys_axpy_all(sk, &base, -1.0f, -1);
    key_free(&base);
    positions_changed(m);
}

void shapekey_remove(Mesh* m, int k) {
    ShapeKeys* sk = m->sk;
    if (!sk || k < 0 || k >= sk->count) return;
    if (sk->edit_key >= 0 && (k == sk->edit_key || k == 0)) return; // Edit Mode: not the edited key nor the Basis
    if (sk->edit_key > k) sk->edit_key--;
    remove_slot(sk, k);
    if (k == 0 && sk->edit_key < 0) rebase_to_first(m);
    sk->revision++;
    if (sk->count == 0) {
        shapekeys_free(sk);
        m->sk = NULL;
    }
}

void shapekeys_clear_all(Mesh* m, bool apply_mix) {
    ShapeKeys* sk = m->sk;
    if (!sk || sk->edit_key >= 0) return;
    if (apply_mix && sk->count > 1) {
        vec3* mix = malloc(sizeof *mix * (m->vert_count ? m->vert_count : 1));
        if (!mix) return;
        shapekeys_evaluate(m, mix);
        memcpy(m->co, mix, sizeof *mix * m->vert_count);
        free(mix);
        positions_changed(m);
    }
    shapekeys_free(sk);
    m->sk = NULL;
}

int shapekey_duplicate(Mesh* m, int k) {
    ShapeKeys* sk = m->sk;
    if (!sk || k < 0 || k >= sk->count) return -1;
    int i = add_key_slot(sk);
    if (i < 0) return -1;
    ShapeKey* src = &sk->keys[k];
    ShapeKey* dst = &sk->keys[i];
    float pos = dst->pos;
    *dst = *src;
    dst->vi = NULL;
    dst->d = NULL;
    dst->shared = NULL;
    dst->n = dst->cap = 0;
    dst->pos = pos;
    key_copy_offsets(dst, src);
    shapekey_unique_name(sk, i, src->name, dst->name);
    sk->active = i;
    sk->revision++;
    return i;
}

// Blender's BKE_keyblock_move: swaps neighbors from org to dst (the positions too) and fixes the relative keys.
static int move_key(ShapeKeys* sk, int org, int dst) {
    if (dst < 0) dst = 0;
    if (dst > sk->count - 1) dst = sk->count - 1;
    if (org == dst) return org;
    int step = dst > org ? 1 : -1;
    for (int i = org; i != dst; i += step) {
        ShapeKey t = sk->keys[i];
        sk->keys[i] = sk->keys[i + step];
        sk->keys[i + step] = t;
        float p = sk->keys[i].pos;
        sk->keys[i].pos = sk->keys[i + step].pos;
        sk->keys[i + step].pos = p;
    }
    for (int i = 0; i < sk->count; i++) {
        int* r = &sk->keys[i].relative;
        if (*r == org) *r = dst;
        else if (*r < org && *r >= dst) (*r)++;
        else if (*r > org && *r <= dst) (*r)--;
    }
    int* a = &sk->active;
    if (*a == org) *a = dst;
    else if (*a < org && *a >= dst) (*a)++;
    else if (*a > org && *a <= dst) (*a)--;
    sk->revision++;
    return dst;
}

int shapekey_move(Mesh* m, int k, int dir) {
    ShapeKeys* sk = m->sk;
    if (!sk || k <= 0 || k >= sk->count || sk->edit_key >= 0) return k;
    int dst = dir == -1 ? k - 1 : dir == 1 ? k + 1 : dir == -2 ? 1 : sk->count - 1;
    if (dst < 1) return k; // the Basis stays the reference
    return move_key(sk, k, dst);
}

void shapekey_make_basis(Mesh* m, int k) {
    ShapeKeys* sk = m->sk;
    if (!sk || k <= 0 || k >= sk->count || sk->edit_key >= 0) return;
    move_key(sk, k, 0);
    sk->keys[0].relative = 0;
    sk->keys[1].relative = 0; // the old Basis
    rebase_to_first(m);
    sk->revision++;
}

// The key's evaluation weight in Relative mode (0: no effect).
static float key_weight(const ShapeKeys* sk, int k) {
    const ShapeKey* kb = &sk->keys[k];
    if (k == 0 || kb->mute || kb->relative < 0 || kb->relative >= sk->count || kb->relative == k) return 0.0f;
    return clampf(kb->value, kb->slider_min, kb->slider_max);
}

// The key's vertex group weights (NULL: none or a missing group: full weight).
static const float* key_vgroup(const Mesh* m, const ShapeKey* kb) {
    if (!kb->vgroup[0]) return NULL;
    int g = mesh_vgroup_find(m, kb->vgroup);
    return g >= 0 ? m->vgroups[g].w : NULL;
}

bool shapekeys_dependents(const ShapeKeys* sk, int k, bool* marked) {
    if (!sk || k < 0 || k >= sk->count || !sk->use_relative) return false;
    memset(marked, 0, (size_t)sk->count);
    marked[k] = true;
    bool updated, found = false;
    do {
        updated = false;
        for (int i = 0; i < sk->count; i++) {
            int r = sk->keys[i].relative;
            if (!marked[i] && r >= 0 && r < sk->count && marked[r]) {
                marked[i] = true;
                updated = found = true;
            }
        }
    } while (updated);
    marked[k] = false;
    return found;
}

void shapekey_apply_to_basis(Mesh* m, int k) {
    ShapeKeys* sk = m->sk;
    if (!sk || k <= 0 || k >= sk->count || sk->edit_key >= 0) return;
    ShapeKey eff = { 0 }; // the key's current effect
    float w = key_weight(sk, k);
    const float* vg = key_vgroup(m, &sk->keys[k]);
    if (w != 0.0f) {
        key_axpy(&eff, &sk->keys[k], w, vg);
        key_axpy(&eff, &sk->keys[sk->keys[k].relative], -w, vg);
    }
    if (eff.n) {
        bool* dep = calloc((size_t)sk->count, 1);
        if (!dep) oom();
        shapekeys_dependents(sk, 0, dep);
        key_scatter(&eff, 1.0f, NULL, m->co); // the Basis and every offset move along...
        const ShapeKey** src = malloc(sizeof *src * (size_t)sk->count); // ...except the keys that do not depend on it
        float* fa = malloc(sizeof *fa * (size_t)sk->count);
        if (!src || !fa) oom();
        for (int i = 0; i < sk->count; i++) {
            src[i] = i > 0 && i != k && !dep[i] ? &eff : NULL;
            fa[i] = -1.0f;
        }
        keys_axpy(sk->keys, sk->count, src, fa);
        free((void*)src);
        free(fa);
        free(dep);
        positions_changed(m);
    }
    key_free(&eff);
    remove_slot(sk, k);
    sk->active = 0;
    sk->revision++;
}

void shapekeys_clear_values(Mesh* m) {
    if (!m->sk) return;
    for (int i = 0; i < m->sk->count; i++) m->sk->keys[i].value = 0.0f; // the Basis too, as Blender
}

void shapekeys_retime(Mesh* m) {
    if (!m->sk) return;
    float pos = 0.0f;
    for (int i = 0; i < m->sk->count; i++) {
        m->sk->keys[i].pos = pos;
        pos += 0.1f;
    }
}

void shapekeys_lock_all(Mesh* m, bool lock) {
    if (!m->sk) return;
    for (int i = 0; i < m->sk->count; i++) m->sk->keys[i].lock_shape = lock;
}

void shapekey_set_value(Mesh* m, int k, float v) {
    if (!m->sk || k < 0 || k >= m->sk->count) return;
    ShapeKey* kb = &m->sk->keys[k];
    kb->value = clampf(v, kb->slider_min, kb->slider_max);
}

void shapekey_set_range(Mesh* m, int k, float lo, float hi) {
    if (!m->sk || k < 0 || k >= m->sk->count) return;
    ShapeKey* kb = &m->sk->keys[k];
    // Blender's rna_ShapeKey_slider_min/max_set: -10..10, min below max by at least 0.001
    kb->slider_min = clampf(lo, -10.0f, 9.999f);
    kb->slider_max = clampf(hi, kb->slider_min + 0.001f, 10.0f);
    kb->value = clampf(kb->value, kb->slider_min, kb->slider_max);
}

// --- X mirror pairs (Blender's spatial mirror table on the Basis positions) ---

#define MIRROR_THRESH 0.00002f

typedef struct MirrorCell {
    int64_t key;
    uint32_t v;
} MirrorCell;

static int64_t cell_key(int64_t x, int64_t y, int64_t z) {
    return ((x & 0x1FFFFF) << 42) | ((y & 0x1FFFFF) << 21) | (z & 0x1FFFFF);
}

static int cmp_cell(const void* a, const void* b) {
    const MirrorCell* x = a;
    const MirrorCell* y = b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return x->v < y->v ? -1 : (x->v > y->v ? 1 : 0);
}

// mirror[v]: the vertex at v's position mirrored in X (the closest within the threshold), -1.
static int32_t* mirror_table(const vec3* co, uint32_t nv) {
    int32_t* mir = malloc(sizeof *mir * (nv ? nv : 1));
    MirrorCell* cells = malloc(sizeof *cells * (nv ? nv : 1));
    if (!mir || !cells) {
        free(mir);
        free(cells);
        return NULL;
    }
    const float cs = 4.0f * MIRROR_THRESH;
    for (uint32_t v = 0; v < nv; v++) {
        cells[v].key = cell_key((int64_t)floorf(co[v].x / cs), (int64_t)floorf(co[v].y / cs), (int64_t)floorf(co[v].z / cs));
        cells[v].v = v;
    }
    qsort(cells, nv, sizeof *cells, cmp_cell);
    for (uint32_t v = 0; v < nv; v++) {
        vec3 p = v3(-co[v].x, co[v].y, co[v].z);
        int64_t cx = (int64_t)floorf(p.x / cs), cy = (int64_t)floorf(p.y / cs), cz = (int64_t)floorf(p.z / cs);
        float best = MIRROR_THRESH * MIRROR_THRESH;
        int32_t found = -1;
        for (int dx = -1; dx <= 1; dx++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dz = -1; dz <= 1; dz++) {
                    MirrorCell q = { cell_key(cx + dx, cy + dy, cz + dz), 0 };
                    uint32_t lo = 0, hi = nv;
                    while (lo < hi) {
                        uint32_t mid = (lo + hi) / 2;
                        if (cells[mid].key < q.key) lo = mid + 1;
                        else hi = mid;
                    }
                    for (uint32_t i = lo; i < nv && cells[i].key == q.key; i++) {
                        vec3 e = v3_sub(co[cells[i].v], p);
                        float d2 = v3_dot(e, e);
                        if (d2 <= best) {
                            best = d2;
                            found = (int32_t)cells[i].v;
                        }
                    }
                }
        mir[v] = found;
    }
    free(cells);
    return mir;
}

int shapekey_flip(Mesh* m, int k, int* failed) {
    ShapeKeys* sk = m->sk;
    if (failed) *failed = 0;
    if (!sk || k < 0 || k >= sk->count || sk->edit_key >= 0) return 0;
    uint32_t nv = m->vert_count;
    int32_t* mir = mirror_table(m->co, nv);
    vec3* p = malloc(sizeof *p * (nv ? nv : 1));
    uint8_t* tag = calloc(nv ? nv : 1, 1);
    if (!mir || !p || !tag) {
        free(mir);
        free(p);
        free(tag);
        return 0;
    }
    shapekey_positions(m, k, p);
    int mirrored = 0, fail = 0;
    for (uint32_t i1 = 0; i1 < nv; i1++) {
        int32_t i2 = mir[i1];
        if (i2 == (int32_t)i1) {
            p[i1].x = -p[i1].x;
            tag[i1] = 1;
            mirrored++;
        } else if (i2 >= 0) {
            if (!tag[i1] && !tag[i2]) {
                vec3 t = p[i1];
                p[i1] = p[i2];
                p[i2] = t;
                p[i1].x = -p[i1].x;
                p[i2].x = -p[i2].x;
                mirrored++;
            }
            tag[i1] = tag[i2] = 1;
        } else {
            fail++;
        }
    }
    shapekey_set_positions(m, k, p);
    free(mir);
    free(p);
    free(tag);
    if (failed) *failed = fail;
    sk->revision++;
    return mirrored;
}

int shapekey_transfer(Mesh* dst, const Mesh* src) {
    if (!src->sk || src->sk->count == 0 || src->vert_count != dst->vert_count || src->sk->edit_key >= 0) return -1;
    if (dst->sk && dst->sk->edit_key >= 0) return -1;
    int sa = src->sk->active;
    if (sa < 0 || sa >= src->sk->count) return -1;
    if (!dst->sk || dst->sk->count == 0) {
        if (shapekey_add(dst, "Basis", false) < 0) return -1;
    }
    int k = shapekey_add(dst, src->sk->keys[sa].name, false);
    if (k < 0) return -1;
    // offset mode: the target's Basis plus the source key's offset from its Basis (both are offsets from Mesh.co)
    ShapeKey* kb = &dst->sk->keys[k];
    key_clear(kb);
    key_axpy(kb, &src->sk->keys[sa], 1.0f, NULL);
    key_axpy(kb, &src->sk->keys[0], -1.0f, NULL);
    kb->value = 0.0f;
    dst->sk->show_only = true;
    dst->sk->revision++;
    return k;
}

// ---------------------------------------------------------------------------
// Positions
// ---------------------------------------------------------------------------

void shapekey_offsets(const Mesh* m, int k, vec3* out) {
    memset(out, 0, sizeof *out * m->vert_count);
    if (!m->sk || k < 0 || k >= m->sk->count) return;
    key_scatter(&m->sk->keys[k], 1.0f, NULL, out);
}

void shapekey_positions(const Mesh* m, int k, vec3* out) {
    const ShapeKeys* sk = m->sk;
    if (sk && sk->edit_key >= 0 && k == sk->edit_key) { // the edited key: Mesh.co
        memcpy(out, m->co, sizeof *out * m->vert_count);
        return;
    }
    memcpy(out, key_base(m), sizeof *out * m->vert_count);
    if (!sk || k < 0 || k >= sk->count) return;
    key_scatter(&sk->keys[k], 1.0f, NULL, out);
}

bool shapekey_set_positions(Mesh* m, int k, const vec3* pos) {
    ShapeKeys* sk = m->sk;
    if (!sk || k < 0 || k >= sk->count) return false;
    uint32_t nv = m->vert_count;
    vec3* d = malloc(sizeof *d * (nv ? nv : 1));
    if (!d) return false;
    const vec3* base = key_base(m);
    for (uint32_t v = 0; v < nv; v++) d[v] = v3_sub(pos[v], base[v]);
    key_set_dense(&sk->keys[k], d, nv);
    free(d);
    sk->revision++;
    return true;
}

uint32_t shapekey_basis_offsets(const Mesh* m, int k, uint32_t** vi, vec3** d) {
    *vi = NULL;
    *d = NULL;
    if (!m->sk || k < 0 || k >= m->sk->count) return 0;
    ShapeKey t = { 0 };
    key_copy_offsets(&t, &m->sk->keys[k]);
    if (m->sk->edit_key >= 0) key_axpy(&t, &m->sk->keys[0], -1.0f, NULL);
    *vi = t.vi;
    *d = t.d;
    return t.n;
}

size_t shapekeys_memory(const ShapeKeys* sk) {
    size_t b = 0;
    for (int i = 0; sk && i < sk->count; i++) b += (size_t)sk->keys[i].n * (sizeof(uint32_t) + sizeof(vec3));
    return b;
}

// ---------------------------------------------------------------------------
// Evaluation
// ---------------------------------------------------------------------------

bool shapekeys_active(const Mesh* m) {
    return m->sk && m->sk->count >= 2 && m->sk->edit_key < 0;
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* c = p;
    for (size_t i = 0; i < n; i++) h = (h ^ c[i]) * 1099511628211ull;
    return h;
}

// The key the Shape Key Lock shows: the active one, the Basis when it is muted.
static int lock_key(const ShapeKeys* sk) {
    int a = sk->active >= 0 && sk->active < sk->count ? sk->active : 0;
    return sk->keys[a].mute ? 0 : a;
}

static bool any_vgroup(const ShapeKeys* sk) {
    for (int i = 0; i < sk->count; i++)
        if (sk->keys[i].vgroup[0]) return true;
    return false;
}

uint64_t shapekeys_eval_hash(const Mesh* m) {
    const ShapeKeys* sk = m->sk;
    uint64_t h = 1469598103934665603ull;
    if (!sk) return h;
    uint32_t parts[6] = { sk->revision, (uint32_t)sk->count, (uint32_t)sk->active, m->revision, m->vert_count,
                          (sk->use_relative ? 1u : 0u) | (sk->show_only ? 2u : 0u) };
    h = fnv(h, parts, sizeof parts);
    h = fnv(h, &sk->eval_time, sizeof sk->eval_time);
    if (any_vgroup(sk)) h = fnv(h, &m->weight_revision, sizeof m->weight_revision);
    for (int i = 0; i < sk->count; i++) {
        const ShapeKey* k = &sk->keys[i];
        float v = clampf(k->value, k->slider_min, k->slider_max);
        h = fnv(h, &v, sizeof v);
        h = fnv(h, &k->pos, sizeof k->pos);
        uint8_t f = (uint8_t)((k->mute ? 1 : 0) | k->interp << 1);
        h = fnv(h, &f, 1);
    }
    return h;
}

void shapekey_curve_weights(float t, float data[4], int interp) {
    float t2 = t * t, t3 = t2 * t, fc;
    switch (interp) {
    case SK_INTERP_CARDINAL:
    case SK_INTERP_CATMULL_ROM:
        fc = interp == SK_INTERP_CARDINAL ? 0.71f : 0.5f;
        data[0] = -fc * t3 + 2.0f * fc * t2 - fc * t;
        data[1] = (2.0f - fc) * t3 + (fc - 3.0f) * t2 + 1.0f;
        data[2] = (fc - 2.0f) * t3 + (3.0f - 2.0f * fc) * t2 + fc * t;
        data[3] = fc * t3 - fc * t2;
        break;
    case SK_INTERP_BSPLINE:
        data[0] = -0.16666666f * t3 + 0.5f * t2 - 0.5f * t + 0.16666666f;
        data[1] = 0.5f * t3 - t2 + 0.66666666f;
        data[2] = -0.5f * t3 + 0.5f * t2 + 0.5f * t + 0.16666666f;
        data[3] = 0.16666666f * t3;
        break;
    default:
        data[0] = 0.0f;
        data[1] = -t + 1.0f;
        data[2] = t;
        data[3] = 0.0f;
        break;
    }
}

// Blender's setkeys (no cycles): the four keys around fac and their weights; true when key k[2] alone is the shape.
static bool set_keys(const ShapeKeys* sk, float fac, int k[4], float t[4]) {
    const ShapeKey* keys = sk->keys;
    int n = sk->count, first = 0, last = n - 1;
    if (fac < keys[first].pos) fac = keys[first].pos;
    else if (fac > keys[last].pos) fac = keys[last].pos;
    int k1 = first;
    k[0] = k[1] = k[2] = k[3] = first;
    t[0] = t[1] = t[2] = t[3] = keys[k1].pos;
    if (n == 1) return true;
    t[1] = t[0] = keys[k1].pos;
    k1++;
    t[2] = keys[k1].pos;
    k[2] = k1;
    k1 = k1 + 1 < n ? k1 + 1 : k[2];
    t[3] = keys[k1].pos;
    k[3] = k1;
    while (t[2] < fac) {
        if (k1 + 1 >= n) {
            if (t[2] == t[3]) break;
        } else {
            k1++;
        }
        t[0] = t[1];
        k[0] = k[1];
        t[1] = t[2];
        k[1] = k[2];
        t[2] = t[3];
        k[2] = k[3];
        t[3] = keys[k1].pos;
        k[3] = k1;
    }
    bool bspline = keys[k[1]].interp == SK_INTERP_BSPLINE || keys[k[2]].interp == SK_INTERP_BSPLINE;
    if (!bspline) {
        if (fac <= t[1]) {
            t[2] = t[1];
            k[2] = k[1];
            return true;
        }
        if (fac >= t[2]) return true;
    } else if (fac > t[2]) {
        fac = t[2];
        k[3] = k[2];
        t[3] = t[2];
    }
    float d = t[2] - t[1];
    if (d == 0.0f) {
        if (!bspline) return true;
    } else {
        d = (fac - t[1]) / d;
    }
    shapekey_curve_weights(d, t, keys[k[1]].interp);
    if (keys[k[1]].interp != keys[k[2]].interp) {
        float o[4];
        shapekey_curve_weights(d, o, keys[k[2]].interp);
        for (int i = 0; i < 4; i++) t[i] = t[i] + (o[i] - t[i]) * d; // interp_v4_v4v4
    }
    return false;
}

void shapekeys_slot_weights(const Mesh* m, float* w) {
    const ShapeKeys* sk = m->sk;
    if (!sk) return;
    memset(w, 0, sizeof *w * (size_t)sk->count);
    if (sk->show_only) {
        int kb = lock_key(sk);
        if (kb) w[kb] = 1.0f;
    } else if (sk->use_relative) {
        for (int i = 1; i < sk->count; i++) w[i] = key_weight(sk, i);
    } else {
        int k[4];
        float t[4];
        if (set_keys(sk, sk->eval_time / 100.0f, k, t)) w[k[2]] = 1.0f;
        else for (int i = 0; i < 4; i++) w[k[i]] += t[i];
    }
}

typedef struct EvalJob {
    const Mesh* m;
    vec3* out;
    const float* w;         // slot weights
    const float** vg;       // per key: vertex group weights (NULL: none)
    int mode;               // 0 relative, 1 lock, 2 absolute
    float tsum;             // absolute: the weights' sum (times Mesh.co)
    uint32_t chunk;
} EvalJob;

static void add_range(const ShapeKey* k, uint32_t v0, uint32_t v1, float a, const float* vg, vec3* out) {
    if (a == 0.0f) return;
    for (uint32_t i = key_lower(k, v0); i < k->n && k->vi[i] < v1; i++) {
        uint32_t v = k->vi[i];
        float s = vg ? a * vg[v] : a;
        out[v].x += s * k->d[i].x;
        out[v].y += s * k->d[i].y;
        out[v].z += s * k->d[i].z;
    }
}

static void eval_chunk(void* arg, int c) {
    EvalJob* j = arg;
    const Mesh* m = j->m;
    const ShapeKeys* sk = m->sk;
    uint32_t v0 = (uint32_t)c * j->chunk, v1 = v0 + j->chunk;
    if (v1 > m->vert_count) v1 = m->vert_count;
    if (j->mode == 2) {
        for (uint32_t v = v0; v < v1; v++) j->out[v] = v3_scale(m->co[v], j->tsum);
        for (int i = 0; i < sk->count; i++) add_range(&sk->keys[i], v0, v1, j->w[i], NULL, j->out);
        return;
    }
    memcpy(j->out + v0, m->co + v0, sizeof *j->out * (v1 - v0));
    if (j->mode == 1) {
        int kb = lock_key(sk);
        if (kb) add_range(&sk->keys[kb], v0, v1, 1.0f, j->vg[kb], j->out);
        return;
    }
    for (int i = 1; i < sk->count; i++) {
        float a = j->w[i];
        if (a == 0.0f) continue;
        add_range(&sk->keys[i], v0, v1, a, j->vg[i], j->out);
        int r = sk->keys[i].relative;
        if (r != 0) add_range(&sk->keys[r], v0, v1, -a, j->vg[i], j->out);
    }
}

#define EVAL_CHUNK 8192
#define EVAL_PARALLEL 40000

void shapekeys_evaluate(const Mesh* m, vec3* out) {
    const ShapeKeys* sk = m->sk;
    if (!sk || sk->count == 0 || sk->edit_key >= 0) {
        memcpy(out, m->co, sizeof *out * m->vert_count);
        return;
    }
    float wbuf[64];
    const float* vbuf[64];
    float* w = sk->count <= 64 ? wbuf : malloc(sizeof *w * (size_t)sk->count);
    const float** vg = sk->count <= 64 ? vbuf : malloc(sizeof *vg * (size_t)sk->count);
    if (!w || !vg) oom();
    shapekeys_slot_weights(m, w);
    for (int i = 0; i < sk->count; i++) vg[i] = key_vgroup(m, &sk->keys[i]);
    EvalJob j = { m, out, w, vg, sk->show_only ? 1 : (sk->use_relative ? 0 : 2), 0.0f, EVAL_CHUNK };
    for (int i = 0; i < sk->count && j.mode == 2; i++) j.tsum += w[i];
    int chunks = (int)((m->vert_count + EVAL_CHUNK - 1) / EVAL_CHUNK);
    size_t entries = 0;
    for (int i = 0; i < sk->count; i++) entries += sk->keys[i].n;
    if (m->vert_count + entries > EVAL_PARALLEL) tl_parallel_for(chunks, eval_chunk, &j);
    else for (int c = 0; c < chunks; c++) eval_chunk(&j, c);
    if (w != wbuf) free(w);
    if (vg != vbuf) free((void*)vg);
}

// --- GPU tables ---

uint64_t shapekeys_gpu_layout_key(const Mesh* m) {
    const ShapeKeys* sk = m->sk;
    uint64_t h = 0x9E3779B97F4A7C15ull;
    if (!sk) return h;
    int mode = sk->show_only ? 1 : (sk->use_relative ? 0 : 2);
    int lk = sk->show_only ? lock_key(sk) : -1;
    uint32_t parts[7] = { sk->revision, (uint32_t)sk->count, m->revision, m->vert_count, (uint32_t)mode, (uint32_t)lk,
                          any_vgroup(sk) ? m->weight_revision : 0 };
    return fnv(h, parts, sizeof parts);
}

void shapekeys_gpu_tables_free(ShapeGpuTables* t) {
    free(t->vstart);
    free(t->e);
    memset(t, 0, sizeof *t);
}

bool shapekeys_gpu_tables(const Mesh* m, ShapeGpuTables* t) {
    shapekeys_gpu_tables_free(t);
    const ShapeKeys* sk = m->sk;
    uint32_t nv = m->vert_count;
    t->vert_count = nv;
    t->slot_count = sk ? (uint32_t)sk->count : 0;
    t->vstart = calloc((size_t)nv + 1, sizeof *t->vstart);
    if (!t->vstart) return false;
    if (!sk || sk->edit_key >= 0) return true;
    // Per key slot: the offsets the slot weight scales (a merged list), then a CSR by vertex.
    ShapeKey* lists = calloc((size_t)sk->count, sizeof *lists);
    if (!lists) return false;
    int mode = sk->show_only ? 1 : (sk->use_relative ? 0 : 2);
    for (int i = 0; i < sk->count; i++) {
        const ShapeKey* kb = &sk->keys[i];
        if (mode == 2) {
            key_copy_offsets(&lists[i], kb);
        } else if (mode == 1) {
            if (i == lock_key(sk) && i != 0) key_axpy(&lists[i], kb, 1.0f, key_vgroup(m, kb));
        } else if (i != 0 && kb->relative >= 0 && kb->relative < sk->count && kb->relative != i) {
            const float* vg = key_vgroup(m, kb);
            key_axpy(&lists[i], kb, 1.0f, vg);
            if (kb->relative != 0) key_axpy(&lists[i], &sk->keys[kb->relative], -1.0f, vg);
        }
    }
    size_t total = 0;
    for (int i = 0; i < sk->count; i++) {
        total += lists[i].n;
        for (uint32_t e = 0; e < lists[i].n; e++) t->vstart[lists[i].vi[e] + 1]++;
    }
    for (uint32_t v = 0; v < nv; v++) t->vstart[v + 1] += t->vstart[v];
    t->e = malloc(sizeof *t->e * (total ? total : 1));
    uint32_t* fill = malloc(sizeof *fill * (nv ? nv : 1));
    if (!t->e || !fill) {
        free(fill);
        for (int i = 0; i < sk->count; i++) key_free(&lists[i]);
        free(lists);
        shapekeys_gpu_tables_free(t);
        return false;
    }
    memcpy(fill, t->vstart, sizeof *fill * nv);
    for (int i = 0; i < sk->count; i++) {
        for (uint32_t e = 0; e < lists[i].n; e++) {
            ShapeGpuEntry* g = &t->e[fill[lists[i].vi[e]]++];
            g->slot = (uint32_t)i;
            g->d[0] = lists[i].d[e].x;
            g->d[1] = lists[i].d[e].y;
            g->d[2] = lists[i].d[e].z;
        }
        key_free(&lists[i]);
    }
    free(fill);
    free(lists);
    t->entry_count = (uint32_t)total;
    return true;
}

// ---------------------------------------------------------------------------
// Edit Mode
// ---------------------------------------------------------------------------

static void orig_reserve(ShapeKeys* sk, uint32_t cap) {
    if (cap <= sk->orig_cap) return;
    vec3* o = realloc(sk->orig, sizeof *o * cap);
    if (o) sk->orig = o;
    uint8_t* n = realloc(sk->orig_new, cap);
    if (n) sk->orig_new = n;
    if (!o || !n) oom();
    memset(sk->orig_new + sk->orig_cap, 0, cap - sk->orig_cap);
    sk->orig_cap = cap;
}

bool shapekeys_edit_begin(Mesh* m) {
    ShapeKeys* sk = m->sk;
    if (!sk || sk->count == 0 || sk->edit_key >= 0) return false;
    int a = sk->active >= 0 && sk->active < sk->count ? sk->active : 0;
    sk->active = a;
    // The offsets stay as they are (from the Basis, which becomes the layers' origin); Mesh.co takes the active key.
    // Entering costs a copy of the vertices and the active key's offsets, whatever the other keys hold.
    orig_reserve(sk, m->vert_cap ? m->vert_cap : 1);
    memcpy(sk->orig, m->co, sizeof *sk->orig * m->vert_count);
    memset(sk->orig_new, 0, sk->orig_cap);
    if (sk->keys[a].n) {
        key_scatter(&sk->keys[a], 1.0f, NULL, m->co);
        positions_changed(m);
    }
    sk->edit_key = a;
    sk->revision++;
    return true;
}

void shapekeys_edit_end(Mesh* m) {
    ShapeKeys* sk = m->sk;
    if (!sk || sk->edit_key < 0) return;
    int a = sk->edit_key;
    uint32_t nv = m->vert_count;
    bool any_new = false;
    for (uint32_t v = 0; v < nv && !any_new; v++) any_new = sk->orig_new[v] != 0;
    bool* dep = calloc((size_t)sk->count + 1, 1);
    if (!dep) oom();
    bool has_dep = !any_new && shapekeys_dependents(sk, a, dep);
    // Every key's shape over the layers' origin (orig), as Blender's BM_mesh_bm_to_me writes it: the edited key is
    // Mesh.co (X = co - orig), a key depending on it takes the edit's offset (X + its offset - the edited key's), the
    // others keep their layer (their offset). The Basis' result C0 becomes Mesh.co and every key an offset from it.
    ShapeKey x = { 0 };
    for (uint32_t v = 0; v < nv; v++) { // only the vertices that moved
        vec3 d = v3_sub(m->co[v], sk->orig[v]);
        if (vzero(d)) continue;
        key_reserve(&x, x.n + 1);
        x.vi[x.n] = v;
        x.d[x.n++] = d;
    }
    ShapeKey da = { 0 }, c0 = { 0 };
    if (has_dep) key_copy_offsets(&da, &sk->keys[a]);
    // C0: the Basis' term
    if (a == 0) key_copy_offsets(&c0, &x);
    else {
        key_copy_offsets(&c0, &sk->keys[0]);
        if (has_dep && dep[0]) {
            key_axpy(&c0, &x, 1.0f, NULL);
            key_axpy(&c0, &da, -1.0f, NULL);
        }
    }
    const ShapeKey** src = malloc(sizeof *src * (size_t)sk->count);
    float* fa = malloc(sizeof *fa * (size_t)sk->count);
    if (!src || !fa) oom();
    // the edited key: X - C0
    key_clear(&sk->keys[a]);
    key_axpy(&sk->keys[a], &x, 1.0f, NULL);
    // dependent keys: + X - d_A (empty sources cost nothing)
    for (int i = 0; i < sk->count; i++) {
        src[i] = i != a && has_dep && dep[i] ? &x : NULL;
        fa[i] = 1.0f;
    }
    keys_axpy(sk->keys, sk->count, src, fa);
    for (int i = 0; i < sk->count; i++) {
        src[i] = i != a && has_dep && dep[i] ? &da : NULL;
        fa[i] = -1.0f;
    }
    keys_axpy(sk->keys, sk->count, src, fa);
    // every key - C0 (empty when the Basis kept its shape: nothing to do), the Basis ends without offsets
    for (int i = 0; i < sk->count; i++) {
        src[i] = i != 0 ? &c0 : NULL;
        fa[i] = -1.0f;
    }
    keys_axpy(sk->keys, sk->count, src, fa);
    key_clear(&sk->keys[0]);
    // Mesh.co = orig + C0 (when editing the Basis that is the edited Mesh.co, already there)
    if (a != 0) {
        memcpy(m->co, sk->orig, sizeof *m->co * nv);
        key_scatter(&c0, 1.0f, NULL, m->co);
    }
    free((void*)src);
    free(fa);
    key_free(&x);
    key_free(&da);
    key_free(&c0);
    free(dep);
    sk->edit_key = -1;
    free(sk->orig);
    free(sk->orig_new);
    sk->orig = NULL;
    sk->orig_new = NULL;
    sk->orig_cap = 0;
    if (a != 0) positions_changed(m);
    sk->revision++;
}

bool shapekeys_edit_locked(const Mesh* m) {
    const ShapeKeys* sk = m->sk;
    return sk && sk->edit_key >= 0 && sk->edit_key < sk->count && sk->keys[sk->edit_key].lock_shape;
}

uint32_t shapekeys_blend_from_shape(Mesh* m, int k, float blend, bool add) {
    ShapeKeys* sk = m->sk;
    if (!sk || sk->edit_key < 0 || k < 0 || k >= sk->count) return 0;
    const ShapeKey* kb = &sk->keys[k];
    int r = kb->relative >= 0 && kb->relative < sk->count ? kb->relative : 0;
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (!m->vsel[v]) continue;
        vec3 sco = v3_add(sk->orig[v], key_get(kb, v)); // the key's layer
        if (add) {
            vec3 rco = v3_add(sk->orig[v], key_get(&sk->keys[r], v));
            m->co[v] = v3_add(m->co[v], v3_scale(v3_sub(sco, rco), blend));
        } else {
            m->co[v] = v3_add(m->co[v], v3_scale(v3_sub(sco, m->co[v]), blend));
        }
        n++;
    }
    if (n) positions_changed(m);
    return n;
}

uint32_t shapekeys_propagate_to_all(Mesh* m) {
    ShapeKeys* sk = m->sk;
    if (!sk || sk->edit_key < 0) return 0;
    uint32_t nv = m->vert_count, n = 0;
    vec3* d = malloc(sizeof *d * (nv ? nv : 1));
    if (!d) return 0;
    // every layer (the edited key's too) takes Mesh.co at the selected vertices
    for (int i = 0; i < sk->count; i++) {
        shapekey_offsets(m, i, d);
        n = 0;
        for (uint32_t v = 0; v < nv; v++) {
            if (!m->vsel[v]) continue;
            d[v] = v3_sub(m->co[v], sk->orig[v]);
            n++;
        }
        key_set_dense(&sk->keys[i], d, nv);
    }
    free(d);
    sk->revision++;
    return n;
}

// ---------------------------------------------------------------------------
// Topology
// ---------------------------------------------------------------------------

void shapekeys_grow(Mesh* m, uint32_t old_cap, uint32_t new_cap) {
    (void)old_cap;
    ShapeKeys* sk = m->sk;
    if (sk && sk->edit_key >= 0) orig_reserve(sk, new_cap);
}

void shapekeys_vert_added(Mesh* m, uint32_t v) {
    ShapeKeys* sk = m->sk;
    if (!sk || sk->edit_key < 0) return;
    orig_reserve(sk, v + 1);
    sk->orig[v] = m->co[v];
    sk->orig_new[v] = 1;
}

static void append_entry(ShapeKey* k, uint32_t v, vec3 d) {
    if (vzero(d)) return;
    key_own(k);
    if (k->n && k->vi[k->n - 1] >= v) { // not past the end: merge (rare)
        ShapeKey one = { 0 };
        key_reserve(&one, 1);
        one.vi[0] = v;
        one.d[0] = d;
        one.n = 1;
        uint32_t i = key_lower(k, v);
        if (i < k->n && k->vi[i] == v) k->d[i] = d;
        else key_axpy(k, &one, 1.0f, NULL);
        key_free(&one);
        return;
    }
    key_reserve(k, k->n + 1);
    k->vi[k->n] = v;
    k->d[k->n++] = d;
}

void shapekeys_vert_copy(Mesh* m, uint32_t dst, uint32_t src) {
    ShapeKeys* sk = m->sk;
    if (!sk) return;
    for (int i = 0; i < sk->count; i++) append_entry(&sk->keys[i], dst, key_get(&sk->keys[i], src));
    if (sk->edit_key >= 0) {
        orig_reserve(sk, dst + 1);
        sk->orig[dst] = sk->orig[src];
        sk->orig_new[dst] = 1; // Blender does not copy the original index
    }
    sk->revision++;
}

void shapekeys_vert_interp(Mesh* m, uint32_t dst, const uint32_t* src, const float* w, int n) {
    ShapeKeys* sk = m->sk;
    if (!sk) return;
    for (int i = 0; i < sk->count; i++) {
        vec3 d = v3(0, 0, 0);
        for (int j = 0; j < n; j++) d = v3_add(d, v3_scale(key_get(&sk->keys[i], src[j]), w[j]));
        append_entry(&sk->keys[i], dst, d);
    }
    if (sk->edit_key >= 0) {
        orig_reserve(sk, dst + 1);
        vec3 o = v3(0, 0, 0);
        for (int j = 0; j < n; j++) o = v3_add(o, v3_scale(sk->orig[src[j]], w[j]));
        sk->orig[dst] = o;
        sk->orig_new[dst] = 1;
    }
    sk->revision++;
}

void shapekeys_remap(Mesh* m, const uint32_t* remap, uint32_t old_count) {
    ShapeKeys* sk = m->sk;
    if (!sk) return;
    for (int i = 0; i < sk->count; i++) {
        ShapeKey* k = &sk->keys[i];
        key_own(k);
        uint32_t o = 0;
        for (uint32_t e = 0; e < k->n; e++) {
            uint32_t v = k->vi[e];
            uint32_t nv = v < old_count ? remap[v] : UINT32_MAX;
            if (nv == UINT32_MAX) continue;
            k->vi[o] = nv;
            k->d[o++] = k->d[e];
        }
        k->n = o;
    }
    if (sk->edit_key >= 0 && sk->orig) {
        for (uint32_t v = 0; v < old_count && v < sk->orig_cap; v++) {
            uint32_t nv = remap[v];
            if (nv == UINT32_MAX || nv == v) continue;
            sk->orig[nv] = sk->orig[v];
            sk->orig_new[nv] = sk->orig_new[v];
        }
    }
    sk->revision++;
}

// ---------------------------------------------------------------------------
// Paths
// ---------------------------------------------------------------------------

void shapekey_value_path(const char* name, char* out, int cap) { snprintf(out, (size_t)cap, "key_blocks[\"%s\"].value", name); }

bool shapekey_parse_value_path(const char* path, char* name, int cap) {
    static const char pre[] = "key_blocks[\"", post[] = "\"].value";
    size_t lp = sizeof pre - 1, ls = sizeof post - 1, n = path ? strlen(path) : 0;
    if (n < lp + ls || strncmp(path, pre, lp) != 0 || strcmp(path + n - ls, post) != 0) return false;
    size_t len = n - lp - ls;
    if ((int)len >= cap) return false;
    memcpy(name, path + lp, len);
    name[len] = '\0';
    return true;
}

// ---------------------------------------------------------------------------
// Copy / paste of geometry (Ctrl+C / Ctrl+V, Shift+D)
// ---------------------------------------------------------------------------

// A vertex's shape in key k as an offset from Mesh.co (in Edit Mode the layer minus the edited shape).
static vec3 offset_from_co(const Mesh* m, int k, uint32_t v) {
    const ShapeKeys* sk = m->sk;
    if (sk->edit_key < 0) return key_get(&sk->keys[k], v);
    if (k == sk->edit_key) return v3(0, 0, 0);
    return v3_sub(v3_add(sk->orig[v], key_get(&sk->keys[k], v)), m->co[v]);
}

bool shapekeys_extract(const Mesh* src, Mesh* dst, const uint32_t* remap) {
    const ShapeKeys* ss = src->sk;
    if (!ss || !ss->count) return true;
    ShapeKeys* ds = shapekeys_ensure(dst);
    if (!ds) return false;
    snprintf(ds->name, sizeof ds->name, "%s", ss->name);
    ds->use_relative = ss->use_relative;
    ds->eval_time = ss->eval_time;
    for (int k = 0; k < ss->count; k++) {
        int i = add_key_slot(ds);
        if (i < 0) return false;
        ShapeKey* kb = &ds->keys[i];
        *kb = ss->keys[k];
        kb->vi = NULL;
        kb->d = NULL;
        kb->shared = NULL;
        kb->n = kb->cap = 0;
        for (uint32_t v = 0; v < src->vert_count; v++) // remap is monotone over the kept vertices: sorted appends
            if (remap[v] != UINT32_MAX) append_entry(kb, remap[v], offset_from_co(src, k, v));
    }
    ds->active = ss->active;
    ds->revision++;
    return true;
}

void shapekeys_append(Mesh* dst, const Mesh* src, uint32_t base, mat4 xf) {
    const ShapeKeys* ss = src->sk;
    if (!ss || !ss->count) return;
    if (!shapekeys_ensure(dst)) return;
    ShapeKeys* ds = dst->sk;
    // Object Mode keeps no Basis offsets: the source's Basis goes into the new vertices and the keys measure from it
    bool fold = ds->edit_key < 0;
    if (fold)
        for (uint32_t v = 0; v < src->vert_count; v++)
            dst->co[base + v] = v3_add(dst->co[base + v], mat4_mul_dir(xf, offset_from_co(src, 0, v)));
    for (int k = 0; k < ss->count; k++) {
        int i = shapekey_find(dst, ss->keys[k].name);
        if (i < 0 && k == 0 && ds->count) i = 0; // the source's Basis is the destination's
        if (i < 0) { // a key the destination lacks: added (the old vertices stay on themselves in it)
            ShapeKey copy = ss->keys[k];
            i = add_key_slot(ds);
            if (i < 0) return;
            float pos = ds->keys[i].pos;
            ds->keys[i] = copy;
            ds->keys[i].vi = NULL;
            ds->keys[i].d = NULL;
            ds->keys[i].shared = NULL;
            ds->keys[i].n = ds->keys[i].cap = 0;
            ds->keys[i].pos = pos;
            ds->keys[i].relative = 0;
            key_copy_offsets(&ds->keys[i], &ds->keys[0]); // the Basis' layer for the existing vertices
        }
        for (uint32_t v = 0; v < src->vert_count; v++) {
            vec3 d = offset_from_co(src, k, v);
            if (fold) d = v3_sub(d, offset_from_co(src, 0, v));
            if (!vzero(d)) append_entry(&ds->keys[i], base + v, mat4_mul_dir(xf, d));
        }
    }
    ds->revision++;
}
