// Topology, builder and geometry swap for the mesh operators (mesh_topo.h).
#include "mesh_topo.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void* xrealloc(void* p, size_t n) {
    void* q = realloc(p, n ? n : 1);
    if (!q) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    return q;
}

// ---------------------------------------------------------------------------
// Topology
// ---------------------------------------------------------------------------

void mesh_topo_free(MeshTopo* t) {
    free(t->le);
    free(t->lf);
    free(t->estart);
    free(t->eloops);
    free(t->lpos);
    free(t->vstart);
    free(t->vloops);
    free(t->vestart);
    free(t->vedges);
    memset(t, 0, sizeof *t);
}

bool mesh_topo_build(MeshTopo* t, const Mesh* m) {
    memset(t, 0, sizeof *t);
    t->m = m;
    uint32_t L = m->loop_count, E = m->edge_count, V = m->vert_count;
    t->le = mesh_loop_edges(m);
    t->lf = mesh_loop_faces(m);
    t->estart = calloc((size_t)E + 1, sizeof *t->estart);
    t->eloops = malloc(sizeof *t->eloops * (L ? L : 1));
    t->lpos = malloc(sizeof *t->lpos * (L ? L : 1));
    t->vstart = calloc((size_t)V + 1, sizeof *t->vstart);
    t->vloops = malloc(sizeof *t->vloops * (L ? L : 1));
    t->vestart = calloc((size_t)V + 1, sizeof *t->vestart);
    t->vedges = malloc(sizeof *t->vedges * (2 * (size_t)E + 1));
    uint32_t* at = malloc(sizeof *at * ((size_t)(E > V ? E : V) + 1));
    if (!t->le || !t->lf || !t->estart || !t->eloops || !t->lpos || !t->vstart || !t->vloops || !t->vestart ||
        !t->vedges || !at) {
        free(at);
        mesh_topo_free(t);
        return false;
    }
    for (uint32_t l = 0; l < L; l++) {
        if (t->le[l] != MT_NONE) t->estart[t->le[l] + 1]++;
        t->vstart[m->loops[l] + 1]++;
    }
    for (uint32_t e = 0; e < E; e++) t->estart[e + 1] += t->estart[e];
    for (uint32_t v = 0; v < V; v++) t->vstart[v + 1] += t->vstart[v];
    memcpy(at, t->estart, sizeof *at * E);
    for (uint32_t l = 0; l < L; l++) {
        uint32_t e = t->le[l];
        if (e == MT_NONE) {
            t->lpos[l] = MT_NONE;
            continue;
        }
        t->lpos[l] = at[e] - t->estart[e];
        t->eloops[at[e]++] = l;
    }
    memcpy(at, t->vstart, sizeof *at * V);
    for (uint32_t l = 0; l < L; l++) t->vloops[at[m->loops[l]]++] = l;
    for (uint32_t e = 0; e < E; e++) {
        t->vestart[m->edges[e][0] + 1]++;
        t->vestart[m->edges[e][1] + 1]++;
    }
    for (uint32_t v = 0; v < V; v++) t->vestart[v + 1] += t->vestart[v];
    memcpy(at, t->vestart, sizeof *at * V);
    for (uint32_t e = 0; e < E; e++) {
        t->vedges[at[m->edges[e][0]]++] = e;
        t->vedges[at[m->edges[e][1]]++] = e;
    }
    free(at);
    return true;
}

uint32_t mesh_topo_find_edge(const MeshTopo* t, uint32_t a, uint32_t b) {
    if (a >= t->m->vert_count || b >= t->m->vert_count) return MT_NONE;
    for (uint32_t i = t->vestart[a]; i < t->vestart[a + 1]; i++) {
        uint32_t e = t->vedges[i];
        if (mt_eother(t, e, a) == b) return e;
    }
    return MT_NONE;
}

uint32_t mesh_topo_face_loop(const MeshTopo* t, uint32_t f, uint32_t v) {
    const Mesh* m = t->m;
    for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++)
        if (m->loops[l] == v) return l;
    return MT_NONE;
}

uint32_t mesh_topo_vert_fan(const MeshTopo* t, uint32_t v, uint32_t* edges, uint32_t* faces, uint32_t cap) {
    uint32_t deg = mt_vdegree(t, v);
    if (!deg || !cap) return 0;
    // Start at a boundary edge whose face corner leaves v along it (so the walk covers the whole fan), else any edge.
    uint32_t start = t->vedges[t->vestart[v]];
    for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1]; i++) {
        uint32_t e = t->vedges[i];
        if (mt_ecount(t, e) == 1) {
            uint32_t l = mt_eloop(t, e, 0);
            if (mt_lv(t, l) == v) { // the face runs v -> other along e: walking backwards from e covers the fan
                start = e;
                break;
            }
            start = e;
        }
    }
    uint32_t n = 0;
    uint8_t stack_used[64];
    uint8_t* used = deg <= 64 ? stack_used : calloc(deg, 1);
    if (!used) return 0;
    memset(used, 0, deg <= 64 ? 64 : 0);
    uint32_t e = start;
    while (n < cap) {
        edges[n] = e;
        faces[n] = MT_NONE;
        for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1]; i++)
            if (t->vedges[i] == e) used[i - t->vestart[v]] = 1;
        // the face whose corner at v leaves along e (corner l at v with le[l] == e): its previous edge is the next
        uint32_t next = MT_NONE;
        for (uint32_t k = 0; k < mt_ecount(t, e) && next == MT_NONE; k++) {
            uint32_t l = mt_eloop(t, e, k);
            if (mt_lv(t, l) != v) continue;
            uint32_t pe = t->le[mt_lprev(t, l)];
            faces[n] = t->lf[l];
            next = pe;
        }
        n++;
        if (next == MT_NONE || next == start) break;
        bool seen = false;
        for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1]; i++)
            if (t->vedges[i] == next && used[i - t->vestart[v]]) seen = true;
        if (seen) break;
        e = next;
    }
    // edges not reached (non-manifold or a second boundary gap): appended
    for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1] && n < cap; i++)
        if (!used[i - t->vestart[v]]) {
            used[i - t->vestart[v]] = 1;
            edges[n] = t->vedges[i];
            faces[n++] = MT_NONE;
        }
    if (used != stack_used) free(used);
    return n;
}

uint8_t* mesh_selected_edges_mask(const Mesh* m) {
    uint8_t* s = calloc(m->edge_count ? m->edge_count : 1, 1);
    if (!s) return NULL;
    for (uint32_t e = 0; e < m->edge_count; e++) s[e] = m->vsel[m->edges[e][0]] && m->vsel[m->edges[e][1]];
    return s;
}

uint8_t* mesh_selected_faces_mask(const Mesh* m) {
    uint8_t* s = calloc(m->face_count ? m->face_count : 1, 1);
    if (!s) return NULL;
    for (uint32_t f = 0; f < m->face_count; f++) s[f] = mesh_face_selected(m, f);
    return s;
}

// ---------------------------------------------------------------------------
// Interpolation inside a face
// ---------------------------------------------------------------------------

void mesh_face_interp_weights(const Mesh* m, uint32_t f, vec3 p, float* w) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    vec3 nrm = mesh_face_normal(m, f);
    // project on the plane through the first corner, in 2D
    vec3 ax = fabsf(nrm.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0);
    vec3 u = v3_norm(v3_cross(nrm, ax)), vv = v3_cross(nrm, u);
    double px = v3_dot(p, u), py = v3_dot(p, vv);
    enum { STACK = 32 };
    double sx[STACK], sy[STACK], sr[STACK];
    double* dx = n <= STACK ? sx : malloc(sizeof(double) * n * 3);
    if (!dx) {
        for (uint32_t i = 0; i < n; i++) w[i] = 1.0f / (float)n;
        return;
    }
    double* dy = n <= STACK ? sy : dx + n;
    double* r = n <= STACK ? sr : dx + 2 * n;
    for (uint32_t i = 0; i < n; i++) {
        vec3 c = m->co[m->loops[s + i]];
        dx[i] = v3_dot(c, u) - px;
        dy[i] = v3_dot(c, vv) - py;
        r[i] = sqrt(dx[i] * dx[i] + dy[i] * dy[i]);
    }
    const double eps = 1e-9;
    for (uint32_t i = 0; i < n; i++) // on a corner
        if (r[i] < eps) {
            for (uint32_t k = 0; k < n; k++) w[k] = k == i ? 1.0f : 0.0f;
            goto done;
        }
    for (uint32_t i = 0; i < n; i++) { // on an edge
        uint32_t j = (i + 1) % n;
        double cr = dx[i] * dy[j] - dx[j] * dy[i], dt = dx[i] * dx[j] + dy[i] * dy[j];
        if (fabs(cr) < eps * (r[i] + r[j]) && dt < 0.0) {
            for (uint32_t k = 0; k < n; k++) w[k] = 0.0f;
            w[i] = (float)(r[j] / (r[i] + r[j]));
            w[j] = (float)(r[i] / (r[i] + r[j]));
            goto done;
        }
    }
    {
        double total = 0.0;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t ip = (i + n - 1) % n, in = (i + 1) % n;
            // tan(a/2) = (r0 r1 - dot) / cross for the angles at p of edges (ip, i) and (i, in)
            double c0 = dx[ip] * dy[i] - dx[i] * dy[ip], d0 = dx[ip] * dx[i] + dy[ip] * dy[i];
            double c1 = dx[i] * dy[in] - dx[in] * dy[i], d1 = dx[i] * dx[in] + dy[i] * dy[in];
            double t0 = fabs(c0) > 1e-30 ? (r[ip] * r[i] - d0) / c0 : 0.0;
            double t1 = fabs(c1) > 1e-30 ? (r[i] * r[in] - d1) / c1 : 0.0;
            double wi = (t0 + t1) / r[i];
            w[i] = (float)wi;
            total += wi;
        }
        if (fabs(total) > 1e-30) {
            for (uint32_t i = 0; i < n; i++) w[i] = (float)(w[i] / total);
        } else {
            for (uint32_t i = 0; i < n; i++) w[i] = 1.0f / (float)n;
        }
    }
done:
    if (dx != sx) free(dx);
}

void mesh_face_uv_at(const Mesh* m, uint32_t f, vec3 p, float uv[2]) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    float stack[32];
    float* w = n <= 32 ? stack : malloc(sizeof *w * n);
    uv[0] = uv[1] = 0.0f;
    if (!w || !m->uv) {
        if (w && w != stack) free(w);
        return;
    }
    mesh_face_interp_weights(m, f, p, w);
    for (uint32_t i = 0; i < n; i++) {
        uv[0] += w[i] * m->uv[s + i][0];
        uv[1] += w[i] * m->uv[s + i][1];
    }
    if (w != stack) free(w);
}

// ---------------------------------------------------------------------------
// Builder
// ---------------------------------------------------------------------------

bool tb_begin(TopoBuild* b, const Mesh* src) {
    memset(b, 0, sizeof *b);
    b->src = src;
    mesh_reset(&b->out);
    Mesh* o = &b->out;
    o->auto_smooth = src->auto_smooth;
    o->auto_smooth_angle = src->auto_smooth_angle;
    o->wn = src->wn;
    o->no_uv = src->no_uv;
    memcpy(o->uv_name, src->uv_name, sizeof o->uv_name);
    for (int g = 0; g < src->vgroup_count; g++)
        if (mesh_vgroup_add(o, src->vgroups[g].name) < 0) {
            tb_abort(b);
            return false;
        }
    o->vgroup_active = src->vgroup_active;
    if (src->pick_name_count) {
        o->pick_names = malloc(sizeof *o->pick_names * (size_t)src->pick_name_count);
        if (o->pick_names) {
            memcpy(o->pick_names, src->pick_names, sizeof *o->pick_names * (size_t)src->pick_name_count);
            o->pick_name_count = src->pick_name_count;
        }
    }
    b->copy_of = malloc(sizeof *b->copy_of * (src->vert_count ? src->vert_count : 1));
    if (!b->copy_of) {
        tb_abort(b);
        return false;
    }
    for (uint32_t v = 0; v < src->vert_count; v++) b->copy_of[v] = MT_NONE;
    b->any_crease = src->ecrease != NULL;
    b->any_bw = src->ebweight != NULL;
    return true;
}

void tb_abort(TopoBuild* b) {
    mesh_free(&b->out);
    free(b->src_of);
    free(b->copy_of);
    free(b->epairs);
    free(b->eflag);
    free(b->ecrease);
    free(b->ebw);
    memset(b, 0, sizeof *b);
}

static uint32_t add_vert(TopoBuild* b, vec3 p, uint32_t src) {
    uint32_t v = mesh_add_vert(&b->out, p);
    b->out.vsel[v] = false;
    if (v >= b->src_cap) {
        uint32_t c = b->src_cap ? b->src_cap * 2 : 256;
        while (c <= v) c *= 2;
        b->src_of = xrealloc(b->src_of, sizeof *b->src_of * c);
        b->src_cap = c;
    }
    b->src_of[v] = src;
    return v;
}

uint32_t tb_vert_copy(TopoBuild* b, uint32_t sv) {
    const Mesh* s = b->src;
    uint32_t v = add_vert(b, s->co[sv], sv);
    for (int g = 0; g < s->vgroup_count && g < b->out.vgroup_count; g++) b->out.vgroups[g].w[v] = s->vgroups[g].w[sv];
    if (b->copy_of[sv] == MT_NONE) b->copy_of[sv] = v;
    return v;
}

uint32_t tb_vert_copy_once(TopoBuild* b, uint32_t sv) {
    return b->copy_of[sv] != MT_NONE ? b->copy_of[sv] : tb_vert_copy(b, sv);
}

uint32_t tb_vert_new(TopoBuild* b, vec3 p, const uint32_t* sv, const float* w, uint32_t n) {
    const Mesh* s = b->src;
    uint32_t v = add_vert(b, p, MT_NONE);
    for (int g = 0; g < s->vgroup_count && g < b->out.vgroup_count; g++) {
        float sum = 0.0f;
        for (uint32_t i = 0; i < n; i++) sum += (w ? w[i] : 1.0f / (float)n) * s->vgroups[g].w[sv[i]];
        b->out.vgroups[g].w[v] = clampf(sum, 0.0f, 1.0f);
    }
    return v;
}

void tb_face(TopoBuild* b, uint32_t sf, const uint32_t* v, const float (*uv)[2], uint32_t n) {
    Mesh* o = &b->out;
    mesh_add_face_uv(o, v, uv, n);
    if (sf != MT_NONE && sf < b->src->face_count) {
        const Mesh* s = b->src;
        uint32_t f = o->face_count - 1;
        o->face_mat[f] = s->face_mat ? s->face_mat[sf] : 0;
        o->fflag[f] = s->fflag ? s->fflag[sf] : 0;
        o->face_pick[f] = s->face_pick ? s->face_pick[sf] : 0;
    }
}

void tb_face_copy(TopoBuild* b, uint32_t sf) {
    const Mesh* s = b->src;
    uint32_t st = s->face_start[sf], n = s->face_size[sf];
    uint32_t stack[64];
    uint32_t* v = n <= 64 ? stack : malloc(sizeof *v * n);
    if (!v) return;
    for (uint32_t i = 0; i < n; i++) v[i] = tb_vert_copy_once(b, s->loops[st + i]);
    tb_face(b, sf, v, s->uv ? (const float(*)[2])(s->uv + st) : NULL, n);
    uint32_t nl = b->out.loop_count - n;
    if (s->lflag) memcpy(b->out.lflag + nl, s->lflag + st, n); // pins and UV selection follow the corner
    if (v != stack) free(v);
}

void tb_edge_data(TopoBuild* b, uint32_t a, uint32_t c, uint8_t flag, float crease, float bw) {
    if (a == c) return;
    if (b->ecount == b->ecap) {
        b->ecap = b->ecap ? b->ecap * 2 : 64;
        b->epairs = xrealloc(b->epairs, sizeof *b->epairs * b->ecap);
        b->eflag = xrealloc(b->eflag, b->ecap);
        b->ecrease = xrealloc(b->ecrease, sizeof *b->ecrease * b->ecap);
        b->ebw = xrealloc(b->ebw, sizeof *b->ebw * b->ecap);
    }
    b->epairs[b->ecount][0] = a < c ? a : c;
    b->epairs[b->ecount][1] = a < c ? c : a;
    b->eflag[b->ecount] = flag;
    b->ecrease[b->ecount] = crease;
    b->ebw[b->ecount] = bw;
    b->any_crease = b->any_crease || crease != 0.0f;
    b->any_bw = b->any_bw || bw != 0.0f;
    b->ecount++;
}

void tb_edge_from(TopoBuild* b, uint32_t a, uint32_t c, uint32_t src_edge) {
    const Mesh* s = b->src;
    if (src_edge == MT_NONE || src_edge >= s->edge_count) return;
    uint8_t fl = s->eflag ? s->eflag[src_edge] : 0;
    float cr = mesh_edge_crease(s, src_edge), bw = mesh_edge_bweight(s, src_edge);
    if (fl || cr != 0.0f || bw != 0.0f) tb_edge_data(b, a, c, fl, cr, bw);
}

// Hash of vertex pairs -> value (open addressing).
typedef struct PairMap {
    uint64_t* keys;
    uint32_t* vals;
    uint32_t cap;
} PairMap;

static uint64_t pair_key(uint32_t a, uint32_t b) {
    return a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
}

static bool pm_init(PairMap* p, uint32_t n) {
    p->cap = 16;
    while (p->cap < n * 2 + 2) p->cap *= 2;
    p->keys = malloc(sizeof *p->keys * p->cap);
    p->vals = malloc(sizeof *p->vals * p->cap);
    if (!p->keys || !p->vals) return false;
    memset(p->keys, 0xff, sizeof *p->keys * p->cap);
    return true;
}

static uint32_t pm_slot(const PairMap* p, uint64_t k) {
    uint32_t i = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 32) & (p->cap - 1);
    while (p->keys[i] != UINT64_MAX && p->keys[i] != k) i = (i + 1) & (p->cap - 1);
    return i;
}

static void pm_set(PairMap* p, uint32_t a, uint32_t b, uint32_t v) {
    uint64_t k = pair_key(a, b);
    uint32_t i = pm_slot(p, k);
    p->keys[i] = k;
    p->vals[i] = v;
}

static uint32_t pm_get(const PairMap* p, uint32_t a, uint32_t b) {
    uint64_t k = pair_key(a, b);
    uint32_t i = pm_slot(p, k);
    return p->keys[i] == k ? p->vals[i] : MT_NONE;
}

void tb_finish(TopoBuild* b, Mesh* dst) {
    const Mesh* s = b->src;
    Mesh* o = &b->out;
    // loose edges between copies
    for (uint32_t e = 0; e < s->loose_count; e++) {
        uint32_t a = b->copy_of[s->loose[e][0]], c = b->copy_of[s->loose[e][1]];
        if (a != MT_NONE && c != MT_NONE) mesh_add_loose_edge(o, a, c);
    }
    mesh_rebuild(o);
    // edge data: kept from the source edge between the copied ends, then the explicit ones
    PairMap src_edges = { 0 }, explicit_edges = { 0 };
    bool have_src = s->edge_count && pm_init(&src_edges, s->edge_count);
    if (have_src)
        for (uint32_t e = 0; e < s->edge_count; e++) pm_set(&src_edges, s->edges[e][0], s->edges[e][1], e);
    bool have_exp = b->ecount && pm_init(&explicit_edges, b->ecount);
    if (have_exp)
        for (uint32_t i = 0; i < b->ecount; i++) pm_set(&explicit_edges, b->epairs[i][0], b->epairs[i][1], i);
    if (b->any_crease) mesh_edge_values(o, true);
    if (b->any_bw) mesh_edge_values(o, false);
    for (uint32_t e = 0; e < o->edge_count; e++) {
        uint32_t a = o->edges[e][0], c = o->edges[e][1];
        uint32_t x = have_exp ? pm_get(&explicit_edges, a, c) : MT_NONE;
        if (x != MT_NONE) {
            o->eflag[e] = b->eflag[x];
            if (o->ecrease) o->ecrease[e] = b->ecrease[x];
            if (o->ebweight) o->ebweight[e] = b->ebw[x];
            continue;
        }
        uint32_t sa = b->src_of[a], sc = b->src_of[c];
        if (!have_src || sa == MT_NONE || sc == MT_NONE) continue;
        uint32_t se = pm_get(&src_edges, sa, sc);
        if (se == MT_NONE) continue;
        o->eflag[e] = s->eflag ? s->eflag[se] : 0;
        if (o->ecrease) o->ecrease[e] = mesh_edge_crease(s, se);
        if (o->ebweight) o->ebweight[e] = mesh_edge_bweight(s, se);
    }
    free(src_edges.keys);
    free(src_edges.vals);
    free(explicit_edges.keys);
    free(explicit_edges.vals);
    o->uv_revision = s->uv_revision;
    o->weight_revision = s->weight_revision;
    o->pick_revision = s->pick_revision;
    o->shade_revision = s->shade_revision;
    mesh_shading_changed(o);
    Mesh tmp = *o;
    memset(o, 0, sizeof *o);
    free(b->src_of);
    free(b->copy_of);
    free(b->epairs);
    free(b->eflag);
    free(b->ecrease);
    free(b->ebw);
    memset(b, 0, sizeof *b);
    mesh_replace_geometry(dst, &tmp);
}

// ---------------------------------------------------------------------------
// Geometry swap
// ---------------------------------------------------------------------------

void mesh_replace_geometry(Mesh* dst, Mesh* src) {
    const size_t cpu = offsetof(Mesh, infl_start);
    bool used = dst->used;
    int refcount = dst->refcount;
    uint32_t rev = dst->revision, uvr = dst->uv_revision, wr = dst->weight_revision, pr = dst->pick_revision,
             sr = dst->shade_revision;
    // free dst's geometry only: a shallow copy with the runtime part cleared
    Mesh old = *dst;
    memset((char*)&old + cpu, 0, sizeof old - cpu);
    mesh_free(&old);
    memcpy(dst, src, cpu);
    // what src had at runtime is dropped (a fresh build has none)
    Mesh rest = *src;
    memset(&rest, 0, cpu);
    rest.used = true;
    memset(src, 0, sizeof *src);
    mesh_free(&rest);
    mesh_reset(src);
    dst->used = used;
    dst->refcount = refcount;
    dst->revision = (rev > dst->revision ? rev : dst->revision) + 1;
    dst->uv_revision = (uvr > dst->uv_revision ? uvr : dst->uv_revision) + 1;
    dst->weight_revision = (wr > dst->weight_revision ? wr : dst->weight_revision) + 1;
    dst->pick_revision = (pr > dst->pick_revision ? pr : dst->pick_revision) + 1;
    dst->shade_revision = (sr > dst->shade_revision ? sr : dst->shade_revision) + 1;
    dst->infl_valid = false;
    dst->deform_on = false; // the deformed copy has the old topology: made again (deform_key)
    dst->deform_key = 0;
    dst->tex_key = 0;
    dst->gpu_dirty = true;
    dst->gpu_moved_only = false;
    dst->overlay_dirty = true;
    dst->ebo_stale = true;
}
