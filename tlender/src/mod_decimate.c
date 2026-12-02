// Decimate modifier (plan item M7b), Blender's three modes:
//  - Collapse: edges collapsed by the quadric error of the planes around their ends (Garland & Heckbert's surface
//    simplification) until the triangle count is ratio * the input's; the borders are held by a plane through each
//    border edge. Quads no collapse touched come back as quads unless Triangulate is on.
//  - Un-Subdivide: each iteration takes every other vertex of the quad grid away (the vertices of one of the two
//    colors of the grid that have four quads around them become one quad through their four neighbours, the ones
//    on a border with two quads a triangle), so two iterations undo one level of subdivision.
//  - Planar: Limited Dissolve under the angle limit (mesh_dissolve_limited).
// Written from the published algorithm, not from Blender's code; the vertex choices differ from Blender's, the counts
// follow the same rule (tests/test_mod_f2.c compares both with Blender's numbers).
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_ops.h"
#include "mod_mesh.h"
#include "mod_ops.h"

// --- Collapse -------------------------------------------------------------------------------------------------------

typedef struct Quadric {
    double a2, ab, ac, ad, b2, bc, bd, c2, cd, d2;
} Quadric;

static void q_add_plane(Quadric* q, double a, double b, double c, double d, double w) {
    q->a2 += w * a * a, q->ab += w * a * b, q->ac += w * a * c, q->ad += w * a * d;
    q->b2 += w * b * b, q->bc += w * b * c, q->bd += w * b * d;
    q->c2 += w * c * c, q->cd += w * c * d, q->d2 += w * d * d;
}

static Quadric q_sum(const Quadric* a, const Quadric* b) {
    Quadric r = { a->a2 + b->a2, a->ab + b->ab, a->ac + b->ac, a->ad + b->ad, a->b2 + b->b2,
                  a->bc + b->bc, a->bd + b->bd, a->c2 + b->c2, a->cd + b->cd, a->d2 + b->d2 };
    return r;
}

static double q_eval(const Quadric* q, vec3 p) {
    double x = p.x, y = p.y, z = p.z;
    return q->a2 * x * x + 2 * q->ab * x * y + 2 * q->ac * x * z + 2 * q->ad * x + q->b2 * y * y + 2 * q->bc * y * z +
           2 * q->bd * y + q->c2 * z * z + 2 * q->cd * z + q->d2;
}

// The point of least error; false when the quadric is flat in some direction (the caller tries the ends and the middle).
static bool q_optimal(const Quadric* q, vec3* out) {
    double a = q->a2, b = q->ab, c = q->ac, d = q->b2, e = q->bc, f = q->c2;
    double det = a * (d * f - e * e) - b * (b * f - e * c) + c * (b * e - d * c);
    double scale = fabs(a) + fabs(d) + fabs(f);
    if (fabs(det) <= 1e-9 * scale * scale * scale || scale == 0.0) return false;
    double rx = -q->ad, ry = -q->bd, rz = -q->cd;
    double x = (rx * (d * f - e * e) - b * (ry * f - e * rz) + c * (ry * e - d * rz)) / det;
    double y = (a * (ry * f - rz * e) - rx * (b * f - e * c) + c * (b * rz - ry * c)) / det;
    double z = (a * (d * rz - e * ry) - b * (b * rz - ry * c) + rx * (b * e - d * c)) / det;
    *out = v3((float)x, (float)y, (float)z);
    return true;
}

typedef struct DTri {
    uint32_t v[3];
    float uv[3][2];
    uint32_t face;  // the input face
    uint32_t mate;  // the other triangle of the same input quad, UINT32_MAX
    bool alive;
} DTri;

typedef struct DVert {
    vec3 p;
    Quadric q;
    uint32_t* tris;
    uint32_t nt, ct;
    uint32_t stamp;
    bool alive, touched, border;
} DVert;

typedef struct DCand {
    double cost;
    uint32_t a, b, sa, sb;
    vec3 p;
} DCand;

typedef struct Decim {
    DTri* t;
    DVert* v;
    uint32_t nt, nv, live;
    DCand* heap;
    uint32_t nh, ch;
    uint32_t* mark;
    uint32_t token;
    bool failed;
} Decim;

static void vt_add(Decim* d, uint32_t v, uint32_t t) {
    DVert* dv = &d->v[v];
    if (dv->nt == dv->ct) {
        uint32_t nc = dv->ct ? dv->ct * 2 : 8;
        uint32_t* nt = realloc(dv->tris, sizeof *nt * nc);
        if (!nt) {
            d->failed = true;
            return;
        }
        dv->tris = nt;
        dv->ct = nc;
    }
    dv->tris[dv->nt++] = t;
}

static void heap_push(Decim* d, DCand c) {
    if (d->nh == d->ch) {
        uint32_t nc = d->ch ? d->ch * 2 : 1024;
        DCand* nh = realloc(d->heap, sizeof *nh * nc);
        if (!nh) {
            d->failed = true;
            return;
        }
        d->heap = nh;
        d->ch = nc;
    }
    uint32_t i = d->nh++;
    while (i > 0) {
        uint32_t p = (i - 1) / 2;
        if (d->heap[p].cost <= c.cost) break;
        d->heap[i] = d->heap[p];
        i = p;
    }
    d->heap[i] = c;
}

static DCand heap_pop(Decim* d) {
    DCand top = d->heap[0], last = d->heap[--d->nh];
    uint32_t i = 0;
    for (;;) {
        uint32_t l = 2 * i + 1, r = l + 1, m = i;
        double best = last.cost;
        if (l < d->nh && d->heap[l].cost < best) m = l, best = d->heap[l].cost;
        if (r < d->nh && d->heap[r].cost < best) m = r;
        if (m == i) break;
        d->heap[i] = d->heap[m];
        i = m;
    }
    if (d->nh) d->heap[i] = last;
    return top;
}

static void cand_push(Decim* d, uint32_t a, uint32_t b) {
    const DVert* va = &d->v[a];
    const DVert* vb = &d->v[b];
    Quadric q = q_sum(&va->q, &vb->q);
    DCand c = { 0 };
    c.a = a, c.b = b, c.sa = va->stamp, c.sb = vb->stamp;
    vec3 mid = v3_scale(v3_add(va->p, vb->p), 0.5f), opt;
    if (va->border != vb->border) { // an end on the border stays on it
        c.p = va->border ? va->p : vb->p;
        c.cost = q_eval(&q, c.p);
    } else if (q_optimal(&q, &opt) && v3_len(v3_sub(opt, mid)) <= 2.0f * v3_len(v3_sub(va->p, vb->p))) {
        c.p = opt;
        c.cost = q_eval(&q, opt);
    } else {
        double ca = q_eval(&q, va->p), cb = q_eval(&q, vb->p), cm = q_eval(&q, mid);
        c.p = cm <= ca && cm <= cb ? mid : ca <= cb ? va->p : vb->p;
        c.cost = cm <= ca && cm <= cb ? cm : ca <= cb ? ca : cb;
    }
    if (c.cost < 0.0) c.cost = 0.0;
    heap_push(d, c);
}

static bool tri_has(const DTri* t, uint32_t v) { return t->v[0] == v || t->v[1] == v || t->v[2] == v; }

// The collapse of a and b into p keeps the surface a surface (the ends share exactly the third vertices of the
// triangles on the edge) and turns no triangle over.
static bool collapse_ok(Decim* d, uint32_t a, uint32_t b, vec3 p) {
    const DVert* va = &d->v[a];
    const DVert* vb = &d->v[b];
    uint32_t shared = 0, common = 0;
    d->token++;
    for (uint32_t i = 0; i < va->nt; i++) {
        const DTri* t = &d->t[va->tris[i]];
        if (!t->alive) continue;
        if (tri_has(t, b)) shared++;
        for (int k = 0; k < 3; k++)
            if (t->v[k] != a) d->mark[t->v[k]] = d->token;
    }
    if (shared == 0 || shared > 2) return false;
    d->token++;
    for (uint32_t i = 0; i < vb->nt; i++) {
        const DTri* t = &d->t[vb->tris[i]];
        if (!t->alive) continue;
        for (int k = 0; k < 3; k++) {
            uint32_t n = t->v[k];
            if (n == b || n == a) continue;
            if (d->mark[n] == d->token - 1) common++;
            d->mark[n] = d->token; // counted once
        }
    }
    if (common != shared) return false;
    for (int side = 0; side < 2; side++) {
        const DVert* vv = side ? vb : va;
        uint32_t self = side ? b : a, other = side ? a : b;
        for (uint32_t i = 0; i < vv->nt; i++) {
            const DTri* t = &d->t[vv->tris[i]];
            if (!t->alive || tri_has(t, other)) continue;
            vec3 q[3], r[3];
            for (int k = 0; k < 3; k++) {
                q[k] = d->v[t->v[k]].p;
                r[k] = t->v[k] == self ? p : q[k];
            }
            vec3 n0 = v3_cross(v3_sub(q[1], q[0]), v3_sub(q[2], q[0]));
            vec3 n1 = v3_cross(v3_sub(r[1], r[0]), v3_sub(r[2], r[0]));
            if (v3_dot(n0, n1) <= 0.05f * v3_len(n0) * v3_len(n1)) return false;
        }
    }
    return true;
}

static void collapse(Decim* d, uint32_t a, uint32_t b, vec3 p) {
    DVert* va = &d->v[a];
    DVert* vb = &d->v[b];
    for (uint32_t i = 0; i < vb->nt; i++) {
        uint32_t ti = vb->tris[i];
        DTri* t = &d->t[ti];
        if (!t->alive) continue;
        if (tri_has(t, a)) { // on the edge: gone
            t->alive = false;
            d->live--;
            continue;
        }
        for (int k = 0; k < 3; k++)
            if (t->v[k] == b) t->v[k] = a;
        vt_add(d, a, ti);
    }
    uint32_t w = 0; // a's list without the dead ones
    for (uint32_t i = 0; i < va->nt; i++)
        if (d->t[va->tris[i]].alive) va->tris[w++] = va->tris[i];
    va->nt = w;
    va->p = p;
    va->q = q_sum(&va->q, &vb->q);
    va->border = va->border || vb->border;
    va->touched = true;
    va->stamp++;
    vb->alive = false;
    vb->nt = 0;
    vb->stamp++;
    d->token++;
    for (uint32_t i = 0; i < va->nt; i++) {
        DTri* t = &d->t[va->tris[i]];
        for (int k = 0; k < 3; k++) {
            uint32_t n = t->v[k];
            if (n == a || d->mark[n] == d->token) continue;
            d->mark[n] = d->token;
            cand_push(d, a, n); // the edges of the merged vertex, with its new quadric
        }
    }
}

static bool decimate_collapse(const Mesh* in, Mesh* out, const DecimateSettings* ds, bool keep_groups) {
    if (ds->ratio >= 1.0f || !in->face_count) return false;
    Decim d;
    memset(&d, 0, sizeof d);
    uint32_t tri_total = 0;
    for (uint32_t f = 0; f < in->face_count; f++)
        if (in->face_size[f] >= 3) tri_total += in->face_size[f] - 2;
    if (!tri_total) return false;
    d.nv = in->vert_count;
    d.t = calloc(tri_total, sizeof *d.t);
    d.v = calloc(d.nv, sizeof *d.v);
    d.mark = calloc(d.nv, sizeof *d.mark);
    bool ok = d.t && d.v && d.mark;
    for (uint32_t v = 0; ok && v < d.nv; v++) {
        d.v[v].p = in->co[v];
        d.v[v].alive = true;
    }
    for (uint32_t f = 0; ok && f < in->face_count; f++) {
        uint32_t s = in->face_start[f], n = in->face_size[f];
        if (n < 3) continue;
        // a quad by its shorter diagonal, the others as a fan
        uint32_t first = 0;
        if (n == 4) {
            float d02 = v3_len(v3_sub(in->co[in->loops[s]], in->co[in->loops[s + 2]]));
            float d13 = v3_len(v3_sub(in->co[in->loops[s + 1]], in->co[in->loops[s + 3]]));
            first = d13 < d02 ? 1 : 0;
        }
        for (uint32_t k = 1; k + 1 < n; k++) {
            uint32_t c[3] = { first, (first + k) % n, (first + k + 1) % n };
            DTri* t = &d.t[d.nt];
            for (int j = 0; j < 3; j++) {
                t->v[j] = in->loops[s + c[j]];
                if (in->uv) t->uv[j][0] = in->uv[s + c[j]][0], t->uv[j][1] = in->uv[s + c[j]][1];
            }
            t->face = f;
            t->mate = n == 4 ? (k == 1 ? d.nt + 1 : d.nt - 1) : UINT32_MAX;
            t->alive = t->v[0] != t->v[1] && t->v[1] != t->v[2] && t->v[0] != t->v[2];
            if (t->alive) {
                for (int j = 0; j < 3; j++) vt_add(&d, t->v[j], d.nt);
                d.live++;
            }
            d.nt++;
        }
    }
    ok = ok && !d.failed;
    // the planes of the triangles into their corners, weighted by area
    for (uint32_t i = 0; ok && i < d.nt; i++) {
        const DTri* t = &d.t[i];
        if (!t->alive) continue;
        vec3 a = d.v[t->v[0]].p, b = d.v[t->v[1]].p, c = d.v[t->v[2]].p;
        vec3 n = v3_cross(v3_sub(b, a), v3_sub(c, a));
        float len = v3_len(n);
        if (len <= 1e-20f) continue;
        n = v3_scale(n, 1.0f / len);
        double dd = -(double)v3_dot(n, a), w = 0.5 * len;
        for (int j = 0; j < 3; j++) q_add_plane(&d.v[t->v[j]].q, n.x, n.y, n.z, dd, w);
    }
    // border edges (one triangle): a plane through the edge, square to the triangle, holds the outline
    for (uint32_t i = 0; ok && i < d.nt; i++) {
        const DTri* t = &d.t[i];
        if (!t->alive) continue;
        for (int k = 0; k < 3; k++) {
            uint32_t a = t->v[k], b = t->v[(k + 1) % 3];
            uint32_t uses = 0;
            for (uint32_t j = 0; j < d.v[a].nt; j++) uses += d.t[d.v[a].tris[j]].alive && tri_has(&d.t[d.v[a].tris[j]], b);
            if (uses != 1) continue;
            vec3 pa = d.v[a].p, pb = d.v[b].p, pc = d.v[t->v[(k + 2) % 3]].p;
            vec3 tn = v3_cross(v3_sub(pb, pa), v3_sub(pc, pa));
            vec3 en = v3_cross(v3_sub(pb, pa), tn);
            float len = v3_len(en);
            if (len <= 1e-20f) continue;
            en = v3_scale(en, 1.0f / len);
            double el = v3_len(v3_sub(pb, pa)), w = 10.0 * el * el;
            q_add_plane(&d.v[a].q, en.x, en.y, en.z, -(double)v3_dot(en, pa), w);
            q_add_plane(&d.v[b].q, en.x, en.y, en.z, -(double)v3_dot(en, pa), w);
            d.v[a].border = d.v[b].border = true;
        }
    }
    for (uint32_t i = 0; ok && i < d.nt; i++) {
        const DTri* t = &d.t[i];
        if (!t->alive) continue;
        for (int k = 0; k < 3; k++) {
            uint32_t a = t->v[k], b = t->v[(k + 1) % 3];
            if (a < b || d.v[a].border || d.v[b].border) cand_push(&d, a < b ? a : b, a < b ? b : a);
        }
    }
    ok = ok && !d.failed;
    uint32_t target = (uint32_t)((double)tri_total * (ds->ratio < 0.0f ? 0.0f : ds->ratio));
    while (ok && d.live > target && d.nh) {
        DCand c = heap_pop(&d);
        if (!d.v[c.a].alive || !d.v[c.b].alive || d.v[c.a].stamp != c.sa || d.v[c.b].stamp != c.sb) continue;
        if (!collapse_ok(&d, c.a, c.b, c.p)) continue;
        collapse(&d, c.a, c.b, c.p);
        ok = !d.failed;
    }
    memset(out, 0, sizeof *out);
    bool done = false;
    if (ok && d.live < tri_total) {
        uint32_t* map = malloc(sizeof *map * (d.nv + 1));
        MeshBuild b;
        mb_init(&b, in, keep_groups, d.nv, d.live, d.live * 3);
        if (map) {
            d.token++;
            for (uint32_t i = 0; i < d.nt; i++)
                if (d.t[i].alive)
                    for (int k = 0; k < 3; k++) d.mark[d.t[i].v[k]] = d.token;
            for (uint32_t e = 0; e < in->loose_count; e++)
                for (int k = 0; k < 2; k++)
                    if (in->loose[e][k] < d.nv && d.v[in->loose[e][k]].alive) d.mark[in->loose[e][k]] = d.token;
            for (uint32_t v = 0; v < d.nv; v++) {
                map[v] = UINT32_MAX;
                if (!d.v[v].alive || d.mark[v] != d.token) continue;
                map[v] = mb_vert(&b, d.v[v].p);
                if (keep_groups) mb_weights_copy(&b, map[v], in, v);
            }
            for (uint32_t i = 0; i < d.nt; i++) {
                DTri* t = &d.t[i];
                if (!t->alive) continue;
                uint16_t mat = in->face_mat ? in->face_mat[t->face] : 0;
                uint8_t flag = in->fflag ? in->fflag[t->face] : 0;
                // the two halves of an input quad that still share their diagonal are one quad again (as Blender
                // joins them back), also when a collapse moved a corner
                DTri* m = !ds->triangulate && t->mate != UINT32_MAX ? &d.t[t->mate] : NULL;
                int apex = -1, mapex = -1, shared = 0;
                if (m && m->alive) {
                    for (int k = 0; k < 3; k++) {
                        if (tri_has(m, t->v[k])) shared++;
                        else apex = k;
                        if (!tri_has(t, m->v[k])) mapex = k;
                    }
                }
                if (m && m->alive && shared == 2 && apex >= 0 && mapex >= 0) {
                    if (t->mate < i) continue; // written with its first half
                    int a1 = (apex + 1) % 3, a2 = (apex + 2) % 3;
                    uint32_t q[4] = { map[t->v[apex]], map[t->v[a1]], map[m->v[mapex]], map[t->v[a2]] };
                    float quv[4][2] = { { t->uv[apex][0], t->uv[apex][1] }, { t->uv[a1][0], t->uv[a1][1] },
                                        { m->uv[mapex][0], m->uv[mapex][1] }, { t->uv[a2][0], t->uv[a2][1] } };
                    // only a quad that does not fold: its two halves face the same way as the other diagonal's
                    vec3 p0 = d.v[t->v[apex]].p, p1 = d.v[t->v[a1]].p, p2 = d.v[m->v[mapex]].p, p3 = d.v[t->v[a2]].p;
                    vec3 n1 = v3_cross(v3_sub(p1, p0), v3_sub(p2, p0)), n2 = v3_cross(v3_sub(p2, p0), v3_sub(p3, p0));
                    if (v3_dot(n1, n2) > 0.0f) {
                        mb_face(&b, q, in->uv ? (const float(*)[2])quv : NULL, 4, mat, flag);
                        continue;
                    }
                    uint32_t ta[3] = { map[t->v[0]], map[t->v[1]], map[t->v[2]] }, tb[3] = { map[m->v[0]], map[m->v[1]], map[m->v[2]] };
                    mb_face(&b, ta, in->uv ? (const float(*)[2])t->uv : NULL, 3, mat, flag);
                    mb_face(&b, tb, in->uv ? (const float(*)[2])m->uv : NULL, 3, mat, flag);
                    continue;
                }
                uint32_t q[3] = { map[t->v[0]], map[t->v[1]], map[t->v[2]] };
                mb_face(&b, q, in->uv ? (const float(*)[2])t->uv : NULL, 3, mat, flag);
            }
            for (uint32_t e = 0; e < in->loose_count; e++) {
                uint32_t a = in->loose[e][0], c = in->loose[e][1];
                if (a < d.nv && c < d.nv && map[a] != UINT32_MAX && map[c] != UINT32_MAX) mb_loose(&b, map[a], map[c]);
            }
            mb_edge_attrs_from(&b, in, map);
            done = mb_finish(&b, out);
        } else {
            mb_free(&b);
        }
        free(map);
    }
    for (uint32_t v = 0; d.v && v < d.nv; v++) free(d.v[v].tris);
    free(d.v);
    free(d.t);
    free(d.mark);
    free(d.heap);
    return done;
}

// --- Un-Subdivide -----------------------------------------------------------------------------------------------------

// The neighbours around vertex v in the faces' winding, with the loop each one's UV comes from: 4 when its four quads
// close around it (it becomes a quad), 3 for a border vertex with two quads (a triangle), 0 when they do not chain.
static int unsub_ring(const Mesh* in, const uint32_t* start, const uint32_t* vf, const uint32_t* loop_face, uint32_t v,
                      uint32_t ring[4], uint32_t ring_loop[4]) {
    uint32_t nq = start[v + 1] - start[v];
    if (nq != 4 && nq != 2) return 0;
    uint32_t next[4], prev[4], nl[4], pl[4];
    for (uint32_t k = 0; k < nq; k++) {
        uint32_t l = vf[start[v] + k], f = loop_face[l], s = in->face_start[f], at = l - s;
        nl[k] = s + (at + 1) % 4;
        pl[k] = s + (at + 3) % 4;
        next[k] = in->loops[nl[k]];
        prev[k] = in->loops[pl[k]];
    }
    if (nq == 2) {
        int first = next[0] == prev[1] ? 1 : next[1] == prev[0] ? 0 : -1;
        if (first < 0) return 0;
        int second = 1 - first;
        ring[0] = next[first], ring_loop[0] = nl[first];
        ring[1] = next[second], ring_loop[1] = nl[second];
        ring[2] = prev[second], ring_loop[2] = pl[second];
        return ring[0] != ring[2] ? 3 : 0;
    }
    int cur = 0;
    for (int i = 0; i < 4; i++) {
        ring[i] = next[cur];
        ring_loop[i] = nl[cur];
        int nx = -1;
        for (int k = 0; k < 4; k++)
            if (next[k] == prev[cur]) nx = k;
        if (nx < 0) return 0;
        cur = nx;
    }
    return cur == 0 ? 4 : 0;
}

// One iteration. False when nothing could be taken away.
static bool unsubdivide_once(const Mesh* in, Mesh* out, bool keep_groups) {
    memset(out, 0, sizeof *out);
    uint32_t nv = in->vert_count, nf = in->face_count;
    if (!nv || !nf) return false;
    // faces around each vertex (CSR), the vertex's edge count
    uint32_t* start = calloc((size_t)nv + 2, sizeof *start);
    uint32_t* vf = malloc(sizeof *vf * (in->loop_count + 1));   // the loop index of each use
    uint32_t* valence = calloc((size_t)nv + 1, sizeof *valence);
    uint8_t* color = malloc((size_t)nv + 1);                    // 0, 1; 2: not reached
    uint32_t* queue = malloc(sizeof *queue * (nv + 1));
    uint8_t* gone = calloc((size_t)nv + 1, 1);
    uint32_t* map = malloc(sizeof *map * (nv + 1));
    uint32_t* loop_face = malloc(sizeof *loop_face * (in->loop_count + 1));
    uint32_t* estart = calloc((size_t)nv + 2, sizeof *estart);
    uint32_t* eadj = malloc(sizeof *eadj * (2 * (size_t)in->edge_count + 1));
    // the grid's colors run along the edges between quads only: an edge of a triangle (the border of an earlier
    // iteration) would close an odd ring and no two colors could be given
    uint8_t* mixed = calloc((size_t)in->edge_count + 1, 1);
    EdgeFaces ef;
    memset(&ef, 0, sizeof ef);
    bool ok = start && vf && valence && color && queue && gone && map && loop_face && estart && eadj && mixed && mod_edge_faces(in, &ef);
    bool done = false;
    if (ok) {
        for (uint32_t f = 0; f < nf; f++)
            if (in->face_size[f] != 4)
                for (uint32_t k = 0; k < in->face_size[f]; k++) mixed[ef.loop_edge[in->face_start[f] + k]] = 1;
        for (uint32_t l = 0; l < in->loop_count; l++) start[in->loops[l] + 1]++;
        for (uint32_t v = 0; v < nv; v++) start[v + 1] += start[v];
        uint32_t* fill = queue; // scratch
        memset(fill, 0, sizeof *fill * nv);
        for (uint32_t f = 0; f < nf; f++)
            for (uint32_t k = 0; k < in->face_size[f]; k++) {
                uint32_t l = in->face_start[f] + k, v = in->loops[l];
                vf[start[v] + fill[v]++] = l;
                loop_face[l] = f;
            }
        for (uint32_t e = 0; e < in->edge_count; e++) {
            valence[in->edges[e][0]]++, valence[in->edges[e][1]]++;
            if (!mixed[e]) estart[in->edges[e][0] + 1]++, estart[in->edges[e][1] + 1]++;
        }
        for (uint32_t v = 0; v < nv; v++) estart[v + 1] += estart[v];
        memset(fill, 0, sizeof *fill * nv);
        for (uint32_t e = 0; e < in->edge_count; e++) {
            uint32_t a = in->edges[e][0], b = in->edges[e][1];
            if (mixed[e]) continue;
            eadj[estart[a] + fill[a]++] = b;
            eadj[estart[b] + fill[b]++] = a;
        }
        // the two colors of each connected piece (the distance from its first vertex, odd or even); a piece that is
        // not a grid of two colors (an odd ring of edges) is left as it is
        memset(color, 2, nv);
        for (uint32_t seed = 0; seed < nv; seed++) {
            if (color[seed] != 2 || !valence[seed]) continue;
            uint32_t head = 0, tail = 0;
            bool grid = true;
            queue[tail++] = seed;
            color[seed] = 0;
            while (head < tail) {
                uint32_t v = queue[head++];
                for (uint32_t i = estart[v]; i < estart[v + 1]; i++) {
                    uint32_t n = eadj[i];
                    if (color[n] == 2) {
                        color[n] = (uint8_t)(1 - color[v]);
                        queue[tail++] = n;
                    } else if (color[n] == color[v]) {
                        grid = false;
                    }
                }
            }
            // the color to take away: the one with more vertices that can go (four quads around); a tie keeps the
            // color of the piece's first vertex
            uint32_t can[2] = { 0, 0 };
            for (uint32_t i = 0; grid && i < tail; i++) {
                uint32_t v = queue[i];
                uint32_t nq = start[v + 1] - start[v]; // four quads around it, or two on a border
                bool quads = (valence[v] == 4 && nq == 4) || (valence[v] == 3 && nq == 2);
                for (uint32_t k = start[v]; quads && k < start[v + 1]; k++) quads = in->face_size[loop_face[vf[k]]] == 4;
                if (quads) can[color[v]]++, gone[v] = 1;
            }
            uint8_t take = can[0] > can[1] ? 0 : 1;
            for (uint32_t i = 0; i < tail; i++)
                if (!grid || color[queue[i]] != take) gone[queue[i]] = 0;
        }
        // the ring around each vertex that goes: its four neighbours in the faces' winding; one that does not close is kept
        uint32_t removed = 0;
        for (uint32_t v = 0; v < nv; v++) {
            if (!gone[v]) continue;
            uint32_t ring[4], ring_loop[4];
            if (!unsub_ring(in, start, vf, loop_face, v, ring, ring_loop)) gone[v] = 0;
            else removed++;
        }
        if (removed) {
            MeshBuild b;
            mb_init(&b, in, keep_groups, nv - removed, nf, in->loop_count);
            for (uint32_t v = 0; v < nv; v++) {
                map[v] = UINT32_MAX;
                if (gone[v]) continue;
                map[v] = mb_vert(&b, in->co[v]);
                if (keep_groups) mb_weights_copy(&b, map[v], in, v);
            }
            uint32_t tmp[256];
            float tuv[256][2];
            for (uint32_t f = 0; f < nf; f++) { // the faces left: whole, or the half of a quad whose other corner stays
                uint32_t s = in->face_start[f], n = in->face_size[f];
                if (n > 256) continue;
                uint32_t k2 = 0, dropped = 0;
                for (uint32_t k = 0; k < n; k++) {
                    uint32_t v = in->loops[s + k];
                    if (gone[v]) {
                        dropped++;
                        continue;
                    }
                    tmp[k2] = map[v];
                    tuv[k2][0] = in->uv ? in->uv[s + k][0] : 0.0f;
                    tuv[k2][1] = in->uv ? in->uv[s + k][1] : 0.0f;
                    k2++;
                }
                if (dropped >= 2 || k2 < 3) continue; // both halves went to the new quads
                mb_face(&b, tmp, in->uv ? (const float(*)[2])tuv : NULL, k2, in->face_mat ? in->face_mat[f] : 0,
                        in->fflag ? in->fflag[f] : 0);
            }
            for (uint32_t v = 0; v < nv; v++) { // the quad through the four neighbours of each vertex taken away
                if (!gone[v]) continue;
                uint32_t ring[4], ring_loop[4];
                int rn = unsub_ring(in, start, vf, loop_face, v, ring, ring_loop);
                uint32_t f0 = loop_face[vf[start[v]]];
                bool all = rn >= 3;
                for (int i = 0; i < rn; i++) {
                    tmp[i] = map[ring[i]];
                    all = all && tmp[i] != UINT32_MAX;
                    tuv[i][0] = in->uv ? in->uv[ring_loop[i]][0] : 0.0f;
                    tuv[i][1] = in->uv ? in->uv[ring_loop[i]][1] : 0.0f;
                }
                if (!all) continue;
                mb_face(&b, tmp, in->uv ? (const float(*)[2])tuv : NULL, (uint32_t)rn, in->face_mat ? in->face_mat[f0] : 0,
                        in->fflag ? in->fflag[f0] : 0);
            }
            for (uint32_t e = 0; e < in->loose_count; e++) {
                uint32_t a = in->loose[e][0], c = in->loose[e][1];
                if (a < nv && c < nv && map[a] != UINT32_MAX && map[c] != UINT32_MAX) mb_loose(&b, map[a], map[c]);
            }
            mb_edge_attrs_from(&b, in, map);
            done = mb_finish(&b, out);
        }
    }
    free(start), free(vf), free(valence), free(color), free(queue), free(gone), free(map), free(loop_face), free(estart), free(eadj);
    free(mixed);
    mod_edge_faces_free(&ef);
    return done;
}

static bool decimate_unsubdivide(const Mesh* in, Mesh* out, const DecimateSettings* ds, bool keep_groups) {
    memset(out, 0, sizeof *out);
    const Mesh* cur = in;
    Mesh a, b;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    bool any = false;
    for (int i = 0; i < ds->iterations && i < 32; i++) {
        Mesh* next = cur == &a ? &b : &a;
        if (!unsubdivide_once(cur, next, keep_groups)) {
            mesh_free(next);
            memset(next, 0, sizeof *next);
            break;
        }
        if (cur != in) {
            mesh_free((Mesh*)cur);
            memset((Mesh*)cur, 0, sizeof *cur);
        }
        cur = next;
        any = true;
    }
    if (any) *out = *cur; // the last result is the output (its storage moves with it)
    return any;
}

// --- Planar ---------------------------------------------------------------------------------------------------------

static bool decimate_planar(const Mesh* in, Mesh* out, const DecimateSettings* ds) {
    memset(out, 0, sizeof *out);
    if (!in->face_count) return false;
    mod_copy_mesh(out, in);
    if (!out->vert_count) return false;
    mesh_select_all(out, true);
    uint32_t n = mesh_dissolve_limited(out, ds->angle_limit, ds->dissolve_boundaries);
    mesh_select_all(out, false);
    if (!n) {
        mesh_free(out);
        memset(out, 0, sizeof *out);
        return false;
    }
    return true;
}

bool mod_decimate(const Mesh* in, Mesh* out, const DecimateSettings* ds, bool keep_groups) {
    memset(out, 0, sizeof *out);
    switch (ds->mode) {
    case DECIM_COLLAPSE: return decimate_collapse(in, out, ds, keep_groups);
    case DECIM_UNSUBDIV: return ds->iterations > 0 && decimate_unsubdivide(in, out, ds, keep_groups);
    case DECIM_DISSOLVE: return decimate_planar(in, out, ds);
    default: return false;
    }
}
