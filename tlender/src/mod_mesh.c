#include "mod_mesh.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

static bool grow(MeshBuild* b, void** p, uint32_t* cap, uint32_t need, size_t elem) {
    if (need <= *cap) return true;
    uint32_t n = *cap ? *cap : 16;
    while (n < need) n = n * 2 > n ? n * 2 : need;
    void* q = realloc(*p, elem * n);
    if (!q) {
        b->failed = true;
        return false;
    }
    *p = q;
    *cap = n;
    return true;
}

void mb_init(MeshBuild* b, const Mesh* like, bool keep_groups, uint32_t vhint, uint32_t fhint, uint32_t lhint) {
    memset(b, 0, sizeof *b);
    b->like = like;
    b->cv = vhint ? vhint : 16;
    b->cf = fhint ? fhint : 16;
    b->cl = lhint ? lhint : 16;
    b->co = malloc(sizeof *b->co * b->cv);
    b->loops = malloc(sizeof *b->loops * b->cl);
    b->uv = malloc(sizeof *b->uv * b->cl);
    b->fstart = malloc(sizeof *b->fstart * b->cf);
    b->fsize = malloc(sizeof *b->fsize * b->cf);
    b->fmat = malloc(sizeof *b->fmat * b->cf);
    b->fflag = malloc(b->cf);
    if (!b->co || !b->loops || !b->uv || !b->fstart || !b->fsize || !b->fmat || !b->fflag) b->failed = true;
    if (keep_groups && like && like->vgroup_count) {
        b->w = calloc((size_t)like->vgroup_count, sizeof *b->w);
        if (!b->w) {
            b->failed = true;
            return;
        }
        b->ngroups = like->vgroup_count;
        for (int g = 0; g < b->ngroups; g++) {
            b->w[g] = calloc(b->cv, sizeof(float));
            if (!b->w[g]) b->failed = true;
        }
    }
}

uint32_t mb_vert(MeshBuild* b, vec3 co) {
    if (b->nv + 1 > b->cv) {
        uint32_t old = b->cv, cap = b->cv;
        if (!grow(b, (void**)&b->co, &cap, b->nv + 1, sizeof *b->co)) return 0;
        for (int g = 0; g < b->ngroups; g++) {
            float* w = realloc(b->w[g], sizeof(float) * cap);
            if (!w) {
                b->failed = true;
                return 0;
            }
            memset(w + old, 0, sizeof(float) * (cap - old));
            b->w[g] = w;
        }
        b->cv = cap;
    }
    b->co[b->nv] = co;
    return b->nv++;
}

void mb_weights_copy(MeshBuild* b, uint32_t dst, const Mesh* src, uint32_t sv) {
    if (dst >= b->nv) return;
    for (int g = 0; g < b->ngroups && g < src->vgroup_count; g++) b->w[g][dst] = src->vgroups[g].w[sv];
}

void mb_weights_mix(MeshBuild* b, uint32_t dst, const Mesh* src, const uint32_t* sv, const float* f, int n) {
    if (dst >= b->nv) return;
    for (int g = 0; g < b->ngroups && g < src->vgroup_count; g++) {
        float w = 0.0f;
        for (int k = 0; k < n; k++) w += src->vgroups[g].w[sv[k]] * f[k];
        b->w[g][dst] = w;
    }
}

void mb_weight_set(MeshBuild* b, int group, uint32_t v, float w) {
    if (group >= 0 && group < b->ngroups && v < b->nv) b->w[group][v] = w;
}

void mb_face(MeshBuild* b, const uint32_t* v, const float (*uv)[2], uint32_t n, uint16_t mat, uint8_t flag) {
    if (n < 3) return;
    // loops and uv share the capacity: grow both through copies of it
    uint32_t cap = b->cl;
    if (b->nl + n > b->cl) {
        cap = b->cl;
        if (!grow(b, (void**)&b->loops, &cap, b->nl + n, sizeof *b->loops)) return;
        uint32_t cap2 = b->cl;
        if (!grow(b, (void**)&b->uv, &cap2, b->nl + n, sizeof *b->uv)) return;
        b->cl = cap < cap2 ? cap : cap2;
    }
    if (b->nf + 1 > b->cf) {
        uint32_t c1 = b->cf, c2 = b->cf, c3 = b->cf, c4 = b->cf;
        if (!grow(b, (void**)&b->fstart, &c1, b->nf + 1, sizeof *b->fstart) ||
            !grow(b, (void**)&b->fsize, &c2, b->nf + 1, sizeof *b->fsize) ||
            !grow(b, (void**)&b->fmat, &c3, b->nf + 1, sizeof *b->fmat) || !grow(b, (void**)&b->fflag, &c4, b->nf + 1, 1))
            return;
        b->cf = c1;
    }
    b->fstart[b->nf] = b->nl;
    b->fsize[b->nf] = n;
    b->fmat[b->nf] = mat;
    b->fflag[b->nf] = flag;
    for (uint32_t i = 0; i < n; i++) {
        b->loops[b->nl + i] = v[i];
        if (uv) {
            b->uv[b->nl + i][0] = uv[i][0];
            b->uv[b->nl + i][1] = uv[i][1];
        } else {
            b->uv[b->nl + i][0] = b->uv[b->nl + i][1] = 0.0f;
        }
    }
    b->nl += n;
    b->nf++;
}

void mb_edge_attr(MeshBuild* b, uint32_t a, uint32_t c, uint8_t flag, float crease, float bw) {
    if (a == c || (!flag && crease == 0.0f && bw == 0.0f)) return;
    if (b->ne + 1 > b->ce) {
        uint32_t c1 = b->ce, c2 = b->ce, c3 = b->ce, c4 = b->ce;
        if (!grow(b, (void**)&b->ep, &c1, b->ne + 1, sizeof *b->ep) || !grow(b, (void**)&b->eflag, &c2, b->ne + 1, 1) ||
            !grow(b, (void**)&b->ecrease, &c3, b->ne + 1, sizeof(float)) || !grow(b, (void**)&b->ebw, &c4, b->ne + 1, sizeof(float)))
            return;
        b->ce = c1;
    }
    b->ep[b->ne][0] = a;
    b->ep[b->ne][1] = c;
    b->eflag[b->ne] = flag;
    b->ecrease[b->ne] = crease;
    b->ebw[b->ne] = bw;
    b->any_crease |= crease != 0.0f;
    b->any_bw |= bw != 0.0f;
    b->ne++;
}

void mb_loose(MeshBuild* b, uint32_t a, uint32_t c) {
    if (a == c || !grow(b, (void**)&b->loose, &b->cloose, b->nloose + 1, sizeof *b->loose)) return;
    b->loose[b->nloose][0] = a;
    b->loose[b->nloose][1] = c;
    b->nloose++;
}

void mb_edge_attrs_from(MeshBuild* b, const Mesh* src, const uint32_t* map) {
    for (uint32_t e = 0; e < src->edge_count; e++) {
        uint8_t f = src->eflag ? src->eflag[e] : 0;
        float c = mesh_edge_crease(src, e), w = mesh_edge_bweight(src, e);
        if (!f && c == 0.0f && w == 0.0f) continue;
        uint32_t a = map[src->edges[e][0]], d = map[src->edges[e][1]];
        if (a != UINT32_MAX && d != UINT32_MAX) mb_edge_attr(b, a, d, f, c, w);
    }
}

void mb_free(MeshBuild* b) {
    free(b->co);
    for (int g = 0; g < b->ngroups && b->w; g++) free(b->w[g]);
    free(b->w);
    free(b->loops);
    free(b->uv);
    free(b->fstart);
    free(b->fsize);
    free(b->fmat);
    free(b->fflag);
    free(b->ep);
    free(b->eflag);
    free(b->ecrease);
    free(b->ebw);
    free(b->loose);
    memset(b, 0, sizeof *b);
}

// Pair -> edge index of a rebuilt mesh (open addressing)
typedef struct PairMap {
    uint64_t* keys;
    uint32_t* vals;
    uint32_t mask;
} PairMap;

static uint64_t pair_key(uint32_t a, uint32_t b) { return a < b ? ((uint64_t)a << 32 | b) : ((uint64_t)b << 32 | a); }

static bool pm_init(PairMap* p, const Mesh* m) {
    uint32_t n = 16;
    while (n < m->edge_count * 2 + 2) n *= 2;
    p->keys = malloc(sizeof *p->keys * n);
    p->vals = malloc(sizeof *p->vals * n);
    p->mask = n - 1;
    if (!p->keys || !p->vals) return false;
    memset(p->keys, 0xff, sizeof *p->keys * n);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint64_t k = pair_key(m->edges[e][0], m->edges[e][1]);
        uint32_t i = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 40) & p->mask;
        while (p->keys[i] != UINT64_MAX && p->keys[i] != k) i = (i + 1) & p->mask;
        p->keys[i] = k;
        p->vals[i] = e;
    }
    return true;
}

static uint32_t pm_get(const PairMap* p, uint32_t a, uint32_t b) {
    uint64_t k = pair_key(a, b);
    uint32_t i = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 40) & p->mask;
    while (p->keys[i] != UINT64_MAX) {
        if (p->keys[i] == k) return p->vals[i];
        i = (i + 1) & p->mask;
    }
    return UINT32_MAX;
}

// The topology template of mb_finish (mb_set_template); the stack evaluation sets it around one stage at a time.
static __declspec(thread) const Mesh* g_mb_template; // per thread: stacks run on the pool (modifier_eval.c)
static volatile int32_t g_mb_template_hits;

void mb_set_template(const Mesh* t) { g_mb_template = t; }
const Mesh* mb_get_template(void) { return g_mb_template; }
uint32_t mb_template_hits(void) { return (uint32_t)tl_atomic_load(&g_mb_template_hits); }

bool mb_finish(MeshBuild* b, Mesh* out) {
    mesh_reset(out);
    if (b->failed) {
        mb_free(b);
        return false;
    }
    const Mesh* like = b->like;
    uint32_t nv = b->nv, nl = b->nl, nf = b->nf;
    out->co = b->co;
    b->co = NULL;
    out->vert_count = nv;
    out->vert_cap = b->cv;
    out->vsel = calloc(b->cv ? b->cv : 1, sizeof *out->vsel);
    out->loops = b->loops;
    out->uv = b->uv;
    b->loops = NULL;
    b->uv = NULL;
    out->loop_count = nl;
    out->loop_cap = b->cl;
    out->lflag = calloc(b->cl ? b->cl : 1, 1);
    out->face_start = b->fstart;
    out->face_size = b->fsize;
    out->face_mat = b->fmat;
    out->fflag = b->fflag;
    b->fstart = b->fsize = NULL;
    b->fmat = NULL;
    b->fflag = NULL;
    out->face_count = nf;
    out->face_cap = b->cf;
    out->face_pick = calloc(b->cf ? b->cf : 1, sizeof *out->face_pick);
    out->loose = b->loose;
    out->loose_count = b->nloose;
    out->loose_cap = b->cloose;
    b->loose = NULL;
    if (like) {
        out->auto_smooth = like->auto_smooth;
        out->auto_smooth_angle = like->auto_smooth_angle;
        out->wn = like->wn;
        out->no_uv = like->no_uv;
        memcpy(out->uv_name, like->uv_name, sizeof out->uv_name);
    }
    if (b->ngroups) {
        out->vgroups = calloc((size_t)b->ngroups, sizeof *out->vgroups);
        if (out->vgroups) {
            for (int g = 0; g < b->ngroups; g++) {
                out->vgroups[g].w = b->w[g];
                b->w[g] = NULL;
                memcpy(out->vgroups[g].name, like->vgroups[g].name, sizeof out->vgroups[g].name);
            }
            out->vgroup_count = out->vgroup_cap = b->ngroups;
            out->vgroup_active = like->vgroup_active < b->ngroups ? like->vgroup_active : 0;
        }
    }
    if (!out->vsel || !out->lflag || !out->face_pick) {
        mb_free(b);
        mesh_free(out);
        mesh_reset(out);
        return false;
    }
    // Same faces, corners, UVs and materials as the template (the stage's output of the frame before, when only the
    // positions moved): its edges, triangles and render data are taken as they are and only the positions update.
    const Mesh* t = g_mb_template;
    if (t && t->vert_count == nv && t->loop_count == nl && t->face_count == nf && t->loose_count == out->loose_count &&
        t->rvert_count == nl && t->vgroup_count == out->vgroup_count && !t->uv == !out->uv && !t->face_mat == !out->face_mat &&
        !t->fflag == !out->fflag && memcmp(t->loops, out->loops, sizeof *out->loops * nl) == 0 &&
        memcmp(t->face_size, out->face_size, sizeof *out->face_size * nf) == 0 &&
        (!out->uv || memcmp(t->uv, out->uv, sizeof *out->uv * nl) == 0) &&
        (!out->face_mat || memcmp(t->face_mat, out->face_mat, sizeof *out->face_mat * nf) == 0) &&
        (!out->fflag || memcmp(t->fflag, out->fflag, nf) == 0)) {
        Mesh c;
        memset(&c, 0, sizeof c);
        mesh_copy(&c, t);
        if (c.co && c.vert_count == nv) {
            memcpy(c.co, out->co, sizeof *c.co * nv);
            for (int g = 0; g < c.vgroup_count; g++) memcpy(c.vgroups[g].w, out->vgroups[g].w, sizeof(float) * nv);
            c.refcount = 0;
            mesh_free(out);
            *out = c;
            mesh_update_positions(out);
            tl_atomic_add(&g_mb_template_hits, 1);
            mb_free(b);
            return true;
        }
        mesh_free(&c);
    }
    mesh_rebuild(out);
    if (b->ne) {
        PairMap pm = { 0 };
        if (pm_init(&pm, out)) {
            if (b->any_crease && !out->ecrease) out->ecrease = calloc(out->edge_count ? out->edge_count : 1, sizeof(float));
            if (b->any_bw && !out->ebweight) out->ebweight = calloc(out->edge_count ? out->edge_count : 1, sizeof(float));
            bool sharp = false;
            for (uint32_t i = 0; i < b->ne; i++) {
                uint32_t e = pm_get(&pm, b->ep[i][0], b->ep[i][1]);
                if (e == UINT32_MAX) continue;
                out->eflag[e] |= b->eflag[i];
                sharp |= (b->eflag[i] & MESH_EDGE_SHARP) != 0;
                if (out->ecrease) out->ecrease[e] = b->ecrease[i] > out->ecrease[e] ? b->ecrease[i] : out->ecrease[e];
                if (out->ebweight) out->ebweight[e] = b->ebw[i] > out->ebweight[e] ? b->ebw[i] : out->ebweight[e];
            }
            if (sharp) mesh_shading_changed(out);
        }
        free(pm.keys);
        free(pm.vals);
    }
    mb_free(b);
    return true;
}

void mod_copy_mesh(Mesh* out, const Mesh* in) {
    mesh_copy(out, in);
    out->refcount = 0;
}

static __declspec(thread) vec3* g_deform_into; // mod_deform_into (stacks run on the pool)
static __declspec(thread) uint32_t g_deform_into_n;

void mod_deform_into(vec3* co, uint32_t count) {
    g_deform_into = co;
    g_deform_into_n = co ? count : 0;
}

bool mod_deform_into_on(void) { return g_deform_into != NULL; }

bool mod_deform_begin(Mesh* out, const Mesh* in) {
    if (g_deform_into) {
        memset(out, 0, sizeof *out);
        if (g_deform_into_n != in->vert_count || !in->vert_count) return false;
        memcpy(g_deform_into, in->co, sizeof *g_deform_into * in->vert_count);
        out->co = g_deform_into;
        out->vert_count = in->vert_count;
        return true;
    }
    mod_copy_mesh(out, in);
    if (out->vert_count == in->vert_count && in->vert_count && out->co) return true;
    mesh_free(out);
    memset(out, 0, sizeof *out);
    return false;
}

bool mod_deform_end(Mesh* out, bool moved) {
    if (g_deform_into) { // a view: nothing of it is owned
        if (!moved) memset(out, 0, sizeof *out);
        return moved;
    }
    if (!moved) {
        mesh_free(out);
        memset(out, 0, sizeof *out);
        return false;
    }
    mesh_update_positions(out);
    return true;
}

// mod_vertex_normals on the pool, for large meshes: the face normals by chunks of faces, then each vertex sums its
// corners by its faces in face order (mesh_adjacency) and, inside a face, in corner order: the serial loop's order,
// so the same bits.
#define VN_CHUNK 4096
#define VN_PARALLEL 20000 // vertices
typedef struct VnJob {
    const Mesh* m;
    const MeshAdjacency* adj;
    vec3* fn;
    vec3* n;
} VnJob;

static void vn_faces(void* arg, int c) {
    VnJob* j = arg;
    uint32_t f0 = (uint32_t)c * VN_CHUNK, f1 = f0 + VN_CHUNK < j->m->face_count ? f0 + VN_CHUNK : j->m->face_count;
    for (uint32_t f = f0; f < f1; f++) j->fn[f] = mesh_face_normal(j->m, f);
}

static void vn_verts(void* arg, int c) {
    VnJob* j = arg;
    const Mesh* m = j->m;
    uint32_t v0 = (uint32_t)c * VN_CHUNK, v1 = v0 + VN_CHUNK < m->vert_count ? v0 + VN_CHUNK : m->vert_count;
    for (uint32_t v = v0; v < v1; v++) {
        vec3 acc = v3(0, 0, 0);
        uint32_t prev = UINT32_MAX;
        for (uint32_t a = j->adj->start[v]; a < j->adj->start[v + 1]; a++) {
            uint32_t f = j->adj->face[a];
            if (f == prev) continue; // a face with the vertex at two corners: both done below
            prev = f;
            uint32_t s = m->face_start[f], k = m->face_size[f];
            vec3 fn = j->fn[f];
            for (uint32_t i = 0; i < k; i++) {
                if (m->loops[s + i] != v) continue;
                uint32_t vp = m->loops[s + (i + k - 1) % k], vn = m->loops[s + (i + 1) % k];
                vec3 pa = v3_sub(m->co[vp], m->co[v]), pc = v3_sub(m->co[vn], m->co[v]);
                float la = v3_len(pa), lc = v3_len(pc);
                if (la < 1e-20f || lc < 1e-20f) continue;
                float ang = mesh_acos_approx(clampf(v3_dot(pa, pc) / (la * lc), -1.0f, 1.0f));
                acc = v3_add(acc, v3_scale(fn, ang));
            }
        }
        float l = v3_len(acc);
        acc = l > 1e-20f ? v3_scale(acc, 1.0f / l) : v3_norm(m->co[v]);
        if (l <= 1e-20f && v3_len(m->co[v]) < 1e-20f) acc = v3(0, 0, 1);
        j->n[v] = acc;
    }
}

vec3* mod_vertex_normals(const Mesh* m) {
    vec3* n = calloc(m->vert_count ? m->vert_count : 1, sizeof *n);
    if (!n) return NULL;
    if (m->vert_count >= VN_PARALLEL && tl_pool_threads() > 1) {
        // the mesh's cached lists when valid (only read: the stages pass shell copies of meshes), else built here
        MeshAdjacency local;
        const MeshAdjacency* adj = mesh_adjacency_peek(m);
        if (!adj && mesh_adjacency_build(m, &local)) adj = &local;
        vec3* fn = adj ? malloc(sizeof *fn * (m->face_count ? m->face_count : 1)) : NULL;
        if (fn) {
            VnJob j = { m, adj, fn, n };
            tl_parallel_for((int)((m->face_count + VN_CHUNK - 1) / VN_CHUNK), vn_faces, &j);
            tl_parallel_for((int)((m->vert_count + VN_CHUNK - 1) / VN_CHUNK), vn_verts, &j);
        }
        free(fn);
        if (adj == &local) mesh_adjacency_release(&local);
        if (fn) return n;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], k = m->face_size[f];
        vec3 fn = mesh_face_normal(m, f);
        for (uint32_t i = 0; i < k; i++) {
            uint32_t v = m->loops[s + i], vp = m->loops[s + (i + k - 1) % k], vn = m->loops[s + (i + 1) % k];
            vec3 a = v3_sub(m->co[vp], m->co[v]), c = v3_sub(m->co[vn], m->co[v]);
            float la = v3_len(a), lc = v3_len(c);
            if (la < 1e-20f || lc < 1e-20f) continue;
            float ang = mesh_acos_approx(clampf(v3_dot(a, c) / (la * lc), -1.0f, 1.0f));
            n[v] = v3_add(n[v], v3_scale(fn, ang));
        }
    }
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float l = v3_len(n[v]);
        n[v] = l > 1e-20f ? v3_scale(n[v], 1.0f / l) : v3_norm(m->co[v]);
        if (l <= 1e-20f && v3_len(m->co[v]) < 1e-20f) n[v] = v3(0, 0, 1);
    }
    return n;
}

bool mod_edge_faces(const Mesh* m, EdgeFaces* t) {
    memset(t, 0, sizeof *t);
    t->loop_edge = mesh_loop_edges(m);
    t->loop_face = mesh_loop_faces(m);
    t->ef = malloc(sizeof *t->ef * (m->edge_count ? m->edge_count : 1));
    t->uses = calloc(m->edge_count ? m->edge_count : 1, 1);
    if (!t->loop_edge || !t->loop_face || !t->ef || !t->uses) {
        mod_edge_faces_free(t);
        return false;
    }
    for (uint32_t e = 0; e < m->edge_count; e++) t->ef[e][0] = t->ef[e][1] = UINT32_MAX;
    for (uint32_t l = 0; l < m->loop_count; l++) {
        uint32_t e = t->loop_edge[l];
        if (e >= m->edge_count) continue;
        if (t->uses[e] < 2) t->ef[e][t->uses[e]] = t->loop_face[l];
        if (t->uses[e] < 255) t->uses[e]++;
    }
    return true;
}

void mod_edge_faces_free(EdgeFaces* t) {
    free(t->loop_edge);
    free(t->loop_face);
    free(t->ef);
    free(t->uses);
    memset(t, 0, sizeof *t);
}

void mod_face_uv_at(const Mesh* m, uint32_t f, vec3 p, float out[2]) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    out[0] = out[1] = 0.0f;
    if (!m->uv || n == 0) return;
    // Mean value coordinates (Floater), with the corners and edges handled exactly
    double wsum = 0.0, u = 0.0, v = 0.0;
    double w_stack[64];
    double* w = n <= 64 ? w_stack : malloc(sizeof *w * n);
    if (!w) return;
    vec3 d[64];
    vec3* dd = n <= 64 ? d : malloc(sizeof *dd * n);
    if (!dd) {
        if (w != w_stack) free(w);
        return;
    }
    float r_stack[64];
    float* r = n <= 64 ? r_stack : malloc(sizeof *r * n);
    if (!r) {
        if (w != w_stack) free(w);
        if (dd != d) free(dd);
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        dd[i] = v3_sub(m->co[m->loops[s + i]], p);
        r[i] = v3_len(dd[i]);
        if (r[i] < 1e-9f) { // on a corner
            out[0] = m->uv[s + i][0];
            out[1] = m->uv[s + i][1];
            goto done;
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t j = (i + 1) % n;
        float c = v3_dot(dd[i], dd[j]) / (r[i] * r[j]);
        float sn = v3_len(v3_cross(dd[i], dd[j])) / (r[i] * r[j]);
        if (sn < 1e-7f && c < 0.0f) { // on an edge: the two corners blended
            float t = r[i] / (r[i] + r[j]);
            out[0] = m->uv[s + i][0] * (1.0f - t) + m->uv[s + j][0] * t;
            out[1] = m->uv[s + i][1] * (1.0f - t) + m->uv[s + j][1] * t;
            goto done;
        }
        w[i] = sn > 1e-12f ? (1.0f - c) / sn : 0.0f; // tan(alpha_i / 2)
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t ip = (i + n - 1) % n;
        double wi = (w[ip] + w[i]) / r[i];
        wsum += wi;
        u += wi * m->uv[s + i][0];
        v += wi * m->uv[s + i][1];
    }
    if (wsum > 0.0) {
        out[0] = (float)(u / wsum);
        out[1] = (float)(v / wsum);
    }
done:
    if (w != w_stack) free(w);
    if (dd != d) free(dd);
    if (r != r_stack) free(r);
}

// --- Ear clipping --------------------------------------------------------------------------------------------------

static double cross2(const double* a, const double* b, const double* c) {
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

uint32_t mod_polyfill(const vec3* pts, uint32_t n, uint32_t* tris) {
    if (n < 3) return 0;
    if (n == 3) {
        tris[0] = 0, tris[1] = 1, tris[2] = 2;
        return 1;
    }
    // Newell normal, projected on its dominant plane (counter-clockwise seen from the normal)
    vec3 nr = v3(0, 0, 0);
    for (uint32_t i = 0; i < n; i++) {
        vec3 a = pts[i], b = pts[(i + 1) % n];
        nr.x += (a.y - b.y) * (a.z + b.z);
        nr.y += (a.z - b.z) * (a.x + b.x);
        nr.z += (a.x - b.x) * (a.y + b.y);
    }
    int ax = fabsf(nr.x) > fabsf(nr.y) ? (fabsf(nr.x) > fabsf(nr.z) ? 0 : 2) : (fabsf(nr.y) > fabsf(nr.z) ? 1 : 2);
    int i0 = (ax + 1) % 3, i1 = (ax + 2) % 3;
    bool flip = v3_get(nr, ax) < 0.0f;
    double (*p)[2] = malloc(sizeof *p * n);
    uint32_t* idx = malloc(sizeof *idx * n);
    if (!p || !idx) {
        free(p);
        free(idx);
        for (uint32_t i = 0; i + 2 < n; i++) tris[3 * i] = 0, tris[3 * i + 1] = i + 1, tris[3 * i + 2] = i + 2;
        return n - 2;
    }
    for (uint32_t i = 0; i < n; i++) {
        p[i][0] = v3_get(pts[i], i0);
        p[i][1] = flip ? -v3_get(pts[i], i1) : v3_get(pts[i], i1);
        idx[i] = i;
    }
    uint32_t m = n, t = 0, guard = 0;
    uint32_t i = 0;
    while (m > 3 && guard < 4 * n * n) {
        guard++;
        uint32_t a = idx[(i + m - 1) % m], b = idx[i % m], c = idx[(i + 1) % m];
        bool ear = cross2(p[a], p[b], p[c]) > 0.0;
        for (uint32_t k = 0; ear && k < m; k++) {
            uint32_t q = idx[k];
            if (q == a || q == b || q == c) continue;
            // a copy of a corner (a bridged hole repeats its bridge points) does not block the ear
            if ((p[q][0] == p[a][0] && p[q][1] == p[a][1]) || (p[q][0] == p[b][0] && p[q][1] == p[b][1]) ||
                (p[q][0] == p[c][0] && p[q][1] == p[c][1]))
                continue;
            if (cross2(p[a], p[b], p[q]) >= 0.0 && cross2(p[b], p[c], p[q]) >= 0.0 && cross2(p[c], p[a], p[q]) >= 0.0) ear = false;
        }
        if (ear || guard > 2 * n * n) {
            tris[3 * t] = a, tris[3 * t + 1] = b, tris[3 * t + 2] = c;
            t++;
            memmove(&idx[i % m], &idx[i % m + 1], sizeof *idx * (m - i % m - 1));
            m--;
            if (i >= m) i = 0;
        } else {
            i = (i + 1) % m;
        }
    }
    if (m == 3) {
        tris[3 * t] = idx[0], tris[3 * t + 1] = idx[1], tris[3 * t + 2] = idx[2];
        t++;
    }
    free(p);
    free(idx);
    return t;
}
