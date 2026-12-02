// Pipeline: the department's mesh data moved onto a library's new mesh (Blender's Data Transfer: same topology copied,
// else by the nearest surface point), how much a mesh changed, and the light proxies of the animation files.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "pipeline.h"
#include "platform.h"
#include "retopo.h"
#include "shapekey.h"

bool pipe_mesh_same_topology(const Mesh* a, const Mesh* b) {
    if (a->vert_count != b->vert_count || a->face_count != b->face_count || a->loop_count != b->loop_count) return false;
    if (a->face_count && memcmp(a->face_size, b->face_size, sizeof *a->face_size * a->face_count) != 0) return false;
    return !a->loop_count || memcmp(a->loops, b->loops, sizeof *a->loops * a->loop_count) == 0;
}

static float mesh_diag(const Mesh* m) {
    if (!m->vert_count) return 0.0f;
    vec3 lo = m->co[0], hi = m->co[0];
    for (uint32_t v = 1; v < m->vert_count; v++) {
        vec3 p = m->co[v];
        if (p.x < lo.x) lo.x = p.x;
        if (p.y < lo.y) lo.y = p.y;
        if (p.z < lo.z) lo.z = p.z;
        if (p.x > hi.x) hi.x = p.x;
        if (p.y > hi.y) hi.y = p.y;
        if (p.z > hi.z) hi.z = p.z;
    }
    return v3_len(v3_sub(hi, lo));
}

// Nearest point of src's surface for each of the points (in parallel): its triangle and barycentric weights.
typedef struct NearJob {
    const RetopoSurface* surf;
    const vec3* pts;
    uint32_t n, chunk;
    uint32_t* tri;
    float (*bary)[3];
    float* dist;
} NearJob;

static void bary_of(const RetopoSurface* s, uint32_t t, vec3 q, float out[3]) {
    vec3 a = s->p[s->tri[t][0]], b = s->p[s->tri[t][1]], c = s->p[s->tri[t][2]];
    vec3 v0 = v3_sub(b, a), v1 = v3_sub(c, a), v2 = v3_sub(q, a);
    float d00 = v3_dot(v0, v0), d01 = v3_dot(v0, v1), d11 = v3_dot(v1, v1), d20 = v3_dot(v2, v0), d21 = v3_dot(v2, v1);
    float den = d00 * d11 - d01 * d01;
    if (fabsf(den) < 1e-30f) {
        out[0] = 1.0f;
        out[1] = out[2] = 0.0f;
        return;
    }
    float v = (d11 * d20 - d01 * d21) / den, w = (d00 * d21 - d01 * d20) / den;
    if (v < 0) v = 0;
    if (w < 0) w = 0;
    if (v + w > 1) {
        float k = v + w;
        v /= k;
        w /= k;
    }
    out[0] = 1.0f - v - w;
    out[1] = v;
    out[2] = w;
}

static void near_job(void* arg, int c) {
    NearJob* j = arg;
    uint32_t a = (uint32_t)c * j->chunk, b = a + j->chunk < j->n ? a + j->chunk : j->n;
    for (uint32_t i = a; i < b; i++) {
        vec3 q, nrm;
        uint32_t t = 0;
        if (!retopo_surface_nearest(j->surf, j->pts[i], 1e30f, &q, &nrm, &t)) {
            j->tri[i] = UINT32_MAX;
            if (j->dist) j->dist[i] = 1e30f;
            continue;
        }
        j->tri[i] = t;
        if (j->bary) bary_of(j->surf, t, q, j->bary[i]);
        if (j->dist) j->dist[i] = v3_len(v3_sub(q, j->pts[i]));
    }
}

static void nearest_all(const RetopoSurface* s, const vec3* pts, uint32_t n, uint32_t* tri, float (*bary)[3], float* dist) {
    NearJob j = { s, pts, n, 2048, tri, bary, dist };
    if (n) tl_parallel_for((int)((n + j.chunk - 1) / j.chunk), near_job, &j);
}

void pipe_mesh_compare(const Mesh* a, const Mesh* b, PipeTransfer* out) {
    memset(out, 0, sizeof *out);
    out->count_ratio = a->vert_count ? (float)b->vert_count / (float)a->vert_count : (b->vert_count ? 1e9f : 1.0f);
    float diag = fmaxf(mesh_diag(a), mesh_diag(b));
    if (diag <= 0.0f) diag = 1.0f;
    if (pipe_mesh_same_topology(a, b)) {
        out->exact = true;
        uint32_t moved = 0;
        float worst = 0.0f;
        for (uint32_t v = 0; v < a->vert_count; v++) {
            float d = v3_len(v3_sub(a->co[v], b->co[v]));
            moved += d > 0.01f * diag;
            if (d > worst) worst = d;
        }
        out->moved = a->vert_count ? (float)moved / (float)a->vert_count : 0.0f;
        out->max_dist = worst / diag;
        return;
    }
    if (!a->face_count || !b->vert_count) {
        out->moved = 1.0f;
        out->max_dist = 1.0f;
        return;
    }
    RetopoSurface s;
    memset(&s, 0, sizeof s);
    if (!retopo_surface_build(&s, a, mat4_identity())) return;
    // a sample of b's vertices (every one up to 200 k)
    uint32_t step = b->vert_count > 200000 ? b->vert_count / 200000 + 1 : 1;
    uint32_t n = (b->vert_count + step - 1) / step;
    vec3* pts = malloc(sizeof *pts * n);
    uint32_t* tri = malloc(sizeof *tri * n);
    float* dist = malloc(sizeof *dist * n);
    if (pts && tri && dist) {
        for (uint32_t i = 0; i < n; i++) pts[i] = b->co[i * step];
        nearest_all(&s, pts, n, tri, NULL, dist);
        uint32_t moved = 0;
        float worst = 0.0f;
        for (uint32_t i = 0; i < n; i++) {
            moved += dist[i] > 0.01f * diag;
            if (dist[i] > worst) worst = dist[i];
        }
        out->moved = (float)moved / (float)n;
        out->max_dist = worst / diag;
    }
    free(pts);
    free(tri);
    free(dist);
    retopo_surface_free(&s);
}

bool pipe_change_is_large(const PipeTransfer* t) {
    if (t->exact) return t->max_dist > 0.25f;
    return t->moved > 0.25f || t->count_ratio < 0.5f || t->count_ratio > 2.0f || t->max_dist > 0.1f;
}

// --- Same topology --------------------------------------------------------------------------------------------------

static void copy_groups(Mesh* dst, const Mesh* src, const uint32_t* tri, const float (*bary)[3], const RetopoSurface* s) {
    while (dst->vgroup_count) mesh_vgroup_remove(dst, dst->vgroup_count - 1);
    for (int g = 0; g < src->vgroup_count; g++) {
        int dg = mesh_vgroup_add(dst, src->vgroups[g].name);
        if (dg < 0) continue;
        float* w = dst->vgroups[dg].w;
        const float* sw = src->vgroups[g].w;
        for (uint32_t v = 0; v < dst->vert_count; v++) {
            if (!tri) {
                w[v] = sw[v];
                continue;
            }
            if (tri[v] == UINT32_MAX) {
                w[v] = 0.0f;
                continue;
            }
            const uint32_t* t = s->tri[tri[v]];
            w[v] = bary[v][0] * sw[t[0]] + bary[v][1] * sw[t[1]] + bary[v][2] * sw[t[2]];
        }
    }
    dst->vgroup_active = src->vgroup_active < dst->vgroup_count ? src->vgroup_active : dst->vgroup_count - 1;
    mesh_weights_changed(dst);
}

static void copy_shapes(Mesh* dst, const Mesh* src, const uint32_t* tri, const float (*bary)[3], const RetopoSurface* s) {
    if (dst->sk) {
        shapekeys_free(dst->sk);
        free(dst->sk);
        dst->sk = NULL;
    }
    if (!src->sk || !src->sk->count) return;
    vec3* off = malloc(sizeof *off * (src->vert_count + 1));
    vec3* pos = malloc(sizeof *pos * (dst->vert_count + 1));
    if (!off || !pos) {
        free(off);
        free(pos);
        return;
    }
    for (int k = 0; k < src->sk->count; k++) {
        const ShapeKey* sk = &src->sk->keys[k];
        int nk = shapekey_add(dst, sk->name, false);
        if (nk < 0) break;
        ShapeKey* dk = &dst->sk->keys[nk];
        dk->value = sk->value;
        dk->slider_min = sk->slider_min;
        dk->slider_max = sk->slider_max;
        dk->relative = sk->relative;
        dk->mute = sk->mute;
        dk->lock_shape = sk->lock_shape;
        dk->interp = sk->interp;
        dk->pos = sk->pos;
        memcpy(dk->vgroup, sk->vgroup, sizeof dk->vgroup);
        if (k == 0) continue; // the Basis is the mesh itself
        shapekey_offsets(src, k, off);
        for (uint32_t v = 0; v < dst->vert_count; v++) {
            vec3 d = v3(0, 0, 0);
            if (!tri) d = off[v];
            else if (tri[v] != UINT32_MAX) {
                const uint32_t* t = s->tri[tri[v]];
                d = v3_add(v3_add(v3_scale(off[t[0]], bary[v][0]), v3_scale(off[t[1]], bary[v][1])), v3_scale(off[t[2]], bary[v][2]));
            }
            pos[v] = v3_add(dst->co[v], d);
        }
        shapekey_set_positions(dst, nk, pos);
    }
    dst->sk->use_relative = src->sk->use_relative;
    dst->sk->active = src->sk->active < dst->sk->count ? src->sk->active : 0;
    snprintf(dst->sk->name, sizeof dst->sk->name, "%s", src->sk->name);
    shapekeys_touch(dst);
    free(off);
    free(pos);
}

// Records that start with a vertex pair (a < b), sorted by it.
static int pair_cmp(const void* p, const void* q) {
    const uint32_t* a = p;
    const uint32_t* b = q;
    if (a[0] != b[0]) return a[0] < b[0] ? -1 : 1;
    return a[1] < b[1] ? -1 : a[1] > b[1];
}

// Seams where the UVs of the two faces of an edge differ.
static void seams_from_uv(Mesh* m) {
    uint32_t n = m->loop_count;
    typedef struct EdgeUv {
        uint32_t a, b;
        float ua[2], ub[2];
    } EdgeUv;
    EdgeUv* e = malloc(sizeof *e * (n + 1));
    if (!e) return;
    uint32_t k = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s0 = m->face_start[f], c = m->face_size[f];
        for (uint32_t i = 0; i < c; i++) {
            uint32_t l0 = s0 + i, l1 = s0 + (i + 1) % c;
            uint32_t va = m->loops[l0], vb = m->loops[l1];
            EdgeUv* x = &e[k++];
            bool sw = va > vb;
            x->a = sw ? vb : va;
            x->b = sw ? va : vb;
            memcpy(x->ua, m->uv[sw ? l1 : l0], sizeof x->ua);
            memcpy(x->ub, m->uv[sw ? l0 : l1], sizeof x->ub);
        }
    }
    qsort(e, k, sizeof *e, pair_cmp);
    uint32_t (*pairs)[2] = malloc(sizeof *pairs * (k + 1));
    uint32_t np = 0;
    for (uint32_t i = 0; pairs && i + 1 < k; i++) {
        if (e[i].a != e[i + 1].a || e[i].b != e[i + 1].b) continue;
        float d = fabsf(e[i].ua[0] - e[i + 1].ua[0]) + fabsf(e[i].ua[1] - e[i + 1].ua[1]) + fabsf(e[i].ub[0] - e[i + 1].ub[0]) +
                  fabsf(e[i].ub[1] - e[i + 1].ub[1]);
        if (d > 1e-4f) {
            pairs[np][0] = e[i].a;
            pairs[np][1] = e[i].b;
            np++;
        }
        i++;
    }
    mesh_mark_seams(m, false);
    if (pairs && np) mesh_set_seam_pairs(m, (const uint32_t(*)[2])pairs, np, true);
    free(pairs);
    free(e);
}


// --- UVs by nearest point, one source island per face ----------------------------------------------------------------

static int uf_find(int* p, int x) {
    while (p[x] != x) x = p[x] = p[p[x]];
    return x;
}

// Island of each src face: faces joined across edges whose two corners have the same UVs.
static int* uv_islands(const Mesh* m) {
    int* p = malloc(sizeof *p * (m->face_count + 1));
    uint32_t n = m->loop_count;
    typedef struct EF {
        uint32_t a, b, f;
        float ua[2], ub[2];
    } EF;
    EF* e = malloc(sizeof *e * (n + 1));
    if (!p || !e) {
        free(p);
        free(e);
        return NULL;
    }
    for (uint32_t f = 0; f < m->face_count; f++) p[f] = (int)f;
    uint32_t k = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s0 = m->face_start[f], c = m->face_size[f];
        for (uint32_t i = 0; i < c; i++) {
            uint32_t l0 = s0 + i, l1 = s0 + (i + 1) % c;
            uint32_t va = m->loops[l0], vb = m->loops[l1];
            bool sw = va > vb;
            EF* x = &e[k++];
            x->a = sw ? vb : va;
            x->b = sw ? va : vb;
            x->f = f;
            memcpy(x->ua, m->uv[sw ? l1 : l0], sizeof x->ua);
            memcpy(x->ub, m->uv[sw ? l0 : l1], sizeof x->ub);
        }
    }
    qsort(e, k, sizeof *e, pair_cmp);
    for (uint32_t i = 0; i + 1 < k; i++) {
        if (e[i].a != e[i + 1].a || e[i].b != e[i + 1].b) continue;
        float d = fabsf(e[i].ua[0] - e[i + 1].ua[0]) + fabsf(e[i].ua[1] - e[i + 1].ua[1]) + fabsf(e[i].ub[0] - e[i + 1].ub[0]) +
                  fabsf(e[i].ub[1] - e[i + 1].ub[1]);
        if (d <= 1e-4f) {
            int ra = uf_find(p, (int)e[i].f), rb = uf_find(p, (int)e[i + 1].f);
            if (ra != rb) p[ra] = rb;
        }
    }
    for (uint32_t f = 0; f < m->face_count; f++) p[f] = uf_find(p, (int)f);
    free(e);
    return p;
}

// The UV at point q (barycentric b) of src triangle t: from its face's corners.
static void uv_at(const Mesh* src, const RetopoSurface* s, uint32_t t, const float b[3], float out[2]) {
    uint32_t f = s->tri_face[t];
    float u = 0, v = 0;
    for (int k = 0; k < 3; k++) {
        uint32_t vert = s->tri[t][k];
        for (uint32_t c = 0; c < src->face_size[f]; c++) {
            uint32_t l = src->face_start[f] + c;
            if (src->loops[l] == vert) {
                u += b[k] * src->uv[l][0];
                v += b[k] * src->uv[l][1];
                break;
            }
        }
    }
    out[0] = u;
    out[1] = v;
}

// Closest point of a face's own triangles (a fallback when the global nearest lies on another island).
static void nearest_on_face(const Mesh* src, const RetopoSurface* s, const uint32_t* face_tri0, uint32_t f, vec3 p, uint32_t* t_out,
                            float b_out[3]) {
    float best = 1e30f;
    uint32_t nt = src->face_size[f] >= 3 ? src->face_size[f] - 2 : 0;
    for (uint32_t k = 0; k < nt; k++) {
        uint32_t t = face_tri0[f] + k;
        float b[3];
        bary_of(s, t, p, b);
        vec3 q = v3_add(v3_add(v3_scale(s->p[s->tri[t][0]], b[0]), v3_scale(s->p[s->tri[t][1]], b[1])), v3_scale(s->p[s->tri[t][2]], b[2]));
        float d = v3_len(v3_sub(q, p));
        if (d < best) {
            best = d;
            *t_out = t;
            memcpy(b_out, b, sizeof b);
        }
    }
}

bool pipe_transfer_mesh(Mesh* dst, const Mesh* src, uint32_t cats, PipeTransfer* rep) {
    PipeTransfer local;
    if (!rep) rep = &local;
    pipe_mesh_compare(src, dst, rep);
    bool want_uv = (cats & PIPE_BIT(PIPE_CAT_UV)) != 0, want_w = (cats & PIPE_BIT(PIPE_CAT_WEIGHTS)) != 0;
    bool want_sk = (cats & PIPE_BIT(PIPE_CAT_SHAPEKEYS)) != 0, want_mat = (cats & PIPE_BIT(PIPE_CAT_MATERIALS)) != 0;
    if (rep->exact) {
        if (want_uv && src->uv && dst->uv) {
            memcpy(dst->uv, src->uv, sizeof *dst->uv * dst->loop_count);
            dst->no_uv = src->no_uv;
            memcpy(dst->uv_name, src->uv_name, sizeof dst->uv_name);
            seams_from_uv(dst);
            mesh_uv_changed(dst);
        }
        if (want_w) copy_groups(dst, src, NULL, NULL, NULL);
        if (want_sk) copy_shapes(dst, src, NULL, NULL, NULL);
        if (want_mat && src->face_mat && dst->face_mat)
            memcpy(dst->face_mat, src->face_mat, sizeof *dst->face_mat * dst->face_count);
        return true;
    }
    if (!src->face_count || !dst->vert_count) return true;
    RetopoSurface s;
    memset(&s, 0, sizeof s);
    if (!retopo_surface_build(&s, src, mat4_identity())) return false;
    bool ok = true;
    uint32_t* tri = malloc(sizeof *tri * dst->vert_count);
    float(*bary)[3] = malloc(sizeof *bary * dst->vert_count);
    if (!tri || !bary) ok = false;
    if (ok && (want_w || want_sk)) {
        nearest_all(&s, dst->co, dst->vert_count, tri, bary, NULL);
        if (want_w) copy_groups(dst, src, tri, (const float(*)[3])bary, &s);
        if (want_sk) copy_shapes(dst, src, tri, (const float(*)[3])bary, &s);
    }
    // per face: its nearest source face (by the center) gives the face material and the UV island
    uint32_t* face_src = NULL;
    if (ok && (want_uv || want_mat)) {
        face_src = malloc(sizeof *face_src * (dst->face_count + 1));
        vec3* cent = malloc(sizeof *cent * (dst->face_count + 1));
        uint32_t* ftri = malloc(sizeof *ftri * (dst->face_count + 1));
        if (face_src && cent && ftri) {
            for (uint32_t f = 0; f < dst->face_count; f++) cent[f] = mesh_face_center(dst, f);
            nearest_all(&s, cent, dst->face_count, ftri, NULL, NULL);
            for (uint32_t f = 0; f < dst->face_count; f++) face_src[f] = ftri[f] == UINT32_MAX ? 0 : s.tri_face[ftri[f]];
        } else {
            ok = false;
        }
        free(cent);
        free(ftri);
    }
    if (ok && want_mat && src->face_mat && dst->face_mat)
        for (uint32_t f = 0; f < dst->face_count; f++) dst->face_mat[f] = src->face_mat[face_src[f]];
    if (ok && want_uv && src->uv && dst->uv && !src->no_uv) {
        int* island = uv_islands(src);
        uint32_t* face_tri0 = malloc(sizeof *face_tri0 * (src->face_count + 1)); // first triangle of each src face
        vec3* corner_p = malloc(sizeof *corner_p * (dst->loop_count + 1));
        uint32_t* ctri = malloc(sizeof *ctri * (dst->loop_count + 1));
        float(*cb)[3] = malloc(sizeof *cb * (dst->loop_count + 1));
        if (island && face_tri0 && corner_p && ctri && cb) {
            uint32_t acc = 0;
            for (uint32_t f = 0; f < src->face_count; f++) {
                face_tri0[f] = acc;
                acc += src->face_size[f] >= 3 ? src->face_size[f] - 2 : 0;
            }
            for (uint32_t l = 0; l < dst->loop_count; l++) corner_p[l] = dst->co[dst->loops[l]];
            nearest_all(&s, corner_p, dst->loop_count, ctri, cb, NULL);
            for (uint32_t f = 0; f < dst->face_count; f++) {
                uint32_t F = face_src[f];
                for (uint32_t c = 0; c < dst->face_size[f]; c++) {
                    uint32_t l = dst->face_start[f] + c;
                    uint32_t t = ctri[l];
                    float b[3] = { cb[l][0], cb[l][1], cb[l][2] };
                    if (t == UINT32_MAX || island[s.tri_face[t]] != island[F]) nearest_on_face(src, &s, face_tri0, F, corner_p[l], &t, b);
                    if (t != UINT32_MAX) uv_at(src, &s, t, b, dst->uv[l]);
                }
            }
            dst->no_uv = false;
            memcpy(dst->uv_name, src->uv_name, sizeof dst->uv_name);
            seams_from_uv(dst);
            mesh_uv_changed(dst);
        } else {
            ok = false;
        }
        free(island);
        free(face_tri0);
        free(corner_p);
        free(ctri);
        free(cb);
    }
    free(face_src);
    free(tri);
    free(bary);
    retopo_surface_free(&s);
    return ok;
}

// --- Light proxy -----------------------------------------------------------------------------------------------------

typedef struct CellKey {
    int32_t x, y, z;
    uint32_t id;
} CellKey;

static uint64_t cell_hash(int32_t x, int32_t y, int32_t z) {
    uint64_t h = (uint64_t)(uint32_t)x * 0x9E3779B97F4A7C15ULL ^ (uint64_t)(uint32_t)y * 0xC2B2AE3D27D4EB4FULL ^
                 (uint64_t)(uint32_t)z * 0x165667B19E3779F9ULL;
    return h ^ (h >> 31);
}

// Cluster of each vertex for a cell size; returns the cluster count (UINT32_MAX without memory).
static uint32_t cluster(const Mesh* m, vec3 lo, float cell, uint32_t* of) {
    uint32_t cap = 1;
    while (cap < m->vert_count * 2 + 16) cap <<= 1;
    CellKey* t = malloc(sizeof *t * cap);
    if (!t) return UINT32_MAX;
    for (uint32_t i = 0; i < cap; i++) t[i].id = UINT32_MAX;
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = v3_sub(m->co[v], lo);
        int32_t x = (int32_t)floorf(p.x / cell), y = (int32_t)floorf(p.y / cell), z = (int32_t)floorf(p.z / cell);
        uint32_t h = (uint32_t)cell_hash(x, y, z) & (cap - 1);
        while (t[h].id != UINT32_MAX && (t[h].x != x || t[h].y != y || t[h].z != z)) h = (h + 1) & (cap - 1);
        if (t[h].id == UINT32_MAX) {
            t[h].x = x;
            t[h].y = y;
            t[h].z = z;
            t[h].id = n++;
        }
        of[v] = t[h].id;
    }
    free(t);
    return n;
}

typedef struct TriKey {
    uint32_t a, b, c;
} TriKey;

static int tri_cmp(const void* p, const void* q) {
    const TriKey* x = p;
    const TriKey* y = q;
    if (x->a != y->a) return x->a < y->a ? -1 : 1;
    if (x->b != y->b) return x->b < y->b ? -1 : 1;
    return x->c < y->c ? -1 : x->c > y->c;
}

bool pipe_proxy_mesh(Mesh* out, const Mesh* in, float ratio) {
    if (!in->vert_count || !in->face_count) return false;
    if (ratio <= 0.0f || ratio >= 1.0f) ratio = 0.25f;
    uint32_t target = (uint32_t)((float)in->vert_count * ratio);
    if (target < 64) target = 64;
    vec3 lo = in->co[0], hi = in->co[0];
    for (uint32_t v = 1; v < in->vert_count; v++) {
        vec3 p = in->co[v];
        lo = v3(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z));
        hi = v3(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
    }
    vec3 d = v3_sub(hi, lo);
    float diag = v3_len(d);
    if (diag <= 0.0f) return false;
    uint32_t* of = malloc(sizeof *of * in->vert_count);
    if (!of) return false;
    // the cell size for about `target` clusters: a surface's clusters grow as 1 / cell^2
    float cell = diag / sqrtf((float)target);
    uint32_t n = 0;
    for (int it = 0; it < 6; it++) {
        n = cluster(in, lo, cell, of);
        if (n == UINT32_MAX) {
            free(of);
            return false;
        }
        float r = (float)n / (float)target;
        if (r > 0.8f && r < 1.25f) break;
        cell *= sqrtf(r);
    }
    if (n >= in->vert_count) { // nothing to gain
        free(of);
        return false;
    }
    // positions: the average of each cluster; weights and shape keys follow the same average
    vec3* sum = calloc(n, sizeof *sum);
    uint32_t* cnt = calloc(n, sizeof *cnt);
    if (!sum || !cnt) {
        free(of);
        free(sum);
        free(cnt);
        return false;
    }
    for (uint32_t v = 0; v < in->vert_count; v++) {
        sum[of[v]] = v3_add(sum[of[v]], in->co[v]);
        cnt[of[v]]++;
    }
    mesh_reset(out);
    for (uint32_t c = 0; c < n; c++) mesh_add_vert(out, v3_scale(sum[c], 1.0f / (float)(cnt[c] ? cnt[c] : 1)));
    // triangles between three different clusters, each once
    uint32_t nt = 0;
    for (uint32_t f = 0; f < in->face_count; f++) nt += in->face_size[f] >= 3 ? in->face_size[f] - 2 : 0;
    TriKey* keys = malloc(sizeof *keys * (nt + 1));
    uint32_t* tf = malloc(sizeof *tf * (nt + 1));
    uint32_t* tri = malloc(sizeof *tri * 3 * (nt + 1));
    uint32_t k = 0;
    uint32_t smooth = 0;
    for (uint32_t f = 0; keys && tf && tri && f < in->face_count; f++) {
        uint32_t c = in->face_size[f];
        if (c < 3) continue;
        smooth += mesh_face_smooth(in, f);
        mesh_face_triangles(in, f, in->face_start[f], tri);
        for (uint32_t t = 0; t < c - 2; t++) {
            uint32_t a = of[in->loops[tri[3 * t]]], b = of[in->loops[tri[3 * t + 1]]], cc = of[in->loops[tri[3 * t + 2]]];
            if (a == b || b == cc || a == cc) continue;
            // canonical order keeps the winding: rotate the smallest first
            TriKey key = { a, b, cc };
            if (b < a && b < cc) key = (TriKey){ b, cc, a };
            else if (cc < a && cc < b) key = (TriKey){ cc, a, b };
            keys[k] = key;
            tf[k] = f;
            k++;
        }
    }
    // sort an index array to drop duplicates while keeping each one's face
    uint32_t* order = malloc(sizeof *order * (k + 1));
    if (keys && tf && tri && order) {
        for (uint32_t i = 0; i < k; i++) order[i] = i;
        // pack (key, index) for qsort
        typedef struct KI {
            TriKey t;
            uint32_t i;
        } KI;
        KI* ki = malloc(sizeof *ki * (k + 1));
        if (ki) {
            for (uint32_t i = 0; i < k; i++) {
                ki[i].t = keys[i];
                ki[i].i = i;
            }
            qsort(ki, k, sizeof *ki, tri_cmp);
            for (uint32_t i = 0; i < k; i++) {
                if (i && tri_cmp(&ki[i].t, &ki[i - 1].t) == 0) continue;
                uint32_t vv[3] = { ki[i].t.a, ki[i].t.b, ki[i].t.c };
                mesh_add_face(out, vv, 3);
                if (out->face_mat && in->face_mat) out->face_mat[out->face_count - 1] = in->face_mat[tf[ki[i].i]];
            }
            free(ki);
        }
    }
    free(order);
    free(keys);
    free(tf);
    free(tri);
    out->no_uv = true;
    // vertex groups: averaged per cluster
    for (int g = 0; g < in->vgroup_count; g++) {
        int dg = mesh_vgroup_add(out, in->vgroups[g].name);
        if (dg < 0) continue;
        float* w = out->vgroups[dg].w;
        memset(w, 0, sizeof(float) * out->vert_count);
        for (uint32_t v = 0; v < in->vert_count; v++) w[of[v]] += in->vgroups[g].w[v];
        for (uint32_t c = 0; c < n; c++) w[c] /= (float)(cnt[c] ? cnt[c] : 1);
    }
    out->vgroup_active = in->vgroup_active < out->vgroup_count ? in->vgroup_active : out->vgroup_count - 1;
    // shape keys: the average offset of each cluster
    if (in->sk && in->sk->count) {
        vec3* off = malloc(sizeof *off * in->vert_count);
        vec3* acc = malloc(sizeof *acc * n);
        for (int key = 0; off && acc && key < in->sk->count; key++) {
            const ShapeKey* sk = &in->sk->keys[key];
            int nk = shapekey_add(out, sk->name, false);
            if (nk < 0) break;
            ShapeKey* dk = &out->sk->keys[nk];
            dk->value = sk->value;
            dk->slider_min = sk->slider_min;
            dk->slider_max = sk->slider_max;
            dk->relative = sk->relative;
            dk->mute = sk->mute;
            memcpy(dk->vgroup, sk->vgroup, sizeof dk->vgroup);
            if (key == 0) continue;
            shapekey_offsets(in, key, off);
            memset(acc, 0, sizeof *acc * n);
            for (uint32_t v = 0; v < in->vert_count; v++) acc[of[v]] = v3_add(acc[of[v]], off[v]);
            for (uint32_t c = 0; c < n; c++) acc[c] = v3_add(out->co[c], v3_scale(acc[c], 1.0f / (float)(cnt[c] ? cnt[c] : 1)));
            shapekey_set_positions(out, nk, acc);
        }
        free(off);
        free(acc);
    }
    mesh_rebuild(out);
    if (smooth * 2 >= in->face_count) mesh_set_smooth(out, true);
    mesh_weights_changed(out);
    free(of);
    free(sum);
    free(cnt);
    return out->face_count > 0;
}
