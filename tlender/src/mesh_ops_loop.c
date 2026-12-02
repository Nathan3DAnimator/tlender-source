// LoopTools (Circle, Relax, Space, Flatten) and Set Edge Flow (mesh_ops.h), the two add-ons hard surface modelers
// install first. Each works on the chains of selected edges (loops), as the add-ons do.
#include "mesh_ops.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_ops_util.h"
#include "mesh_topo.h"

typedef struct Chains {
    uint32_t* v;      // vertices of all chains
    uint32_t* start;  // chain c: v[start[c] .. start[c+1])
    uint8_t* closed;
    uint32_t count;
} Chains;

static void chains_free(Chains* c) {
    free(c->v);
    free(c->start);
    free(c->closed);
    memset(c, 0, sizeof *c);
}

// The selected edges as ordered chains (open ones from an end, then the closed loops).
static bool chains_build(const Mesh* m, const MeshTopo* t, Chains* c) {
    memset(c, 0, sizeof *c);
    uint8_t* esel = mesh_selected_edges_mask(m);
    if (!esel) return false;
    uint32_t ne = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) ne += esel[e];
    c->v = malloc(sizeof *c->v * (ne * 2 + 2));
    c->start = malloc(sizeof *c->start * (ne + 2));
    c->closed = calloc(ne + 2, 1);
    uint8_t* used = calloc(m->edge_count + 1, 1);
    if (!c->v || !c->start || !c->closed || !used) {
        free(esel);
        free(used);
        chains_free(c);
        return false;
    }
    uint32_t nb = 0;
    for (int pass = 0; pass < 2; pass++)
        for (uint32_t e0 = 0; e0 < m->edge_count; e0++) {
            if (!esel[e0] || used[e0]) continue;
            uint32_t sv = MT_NONE;
            for (int k = 0; k < 2 && sv == MT_NONE; k++) {
                uint32_t v = m->edges[e0][k], cnt = 0;
                for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1]; i++) cnt += esel[t->vedges[i]];
                if (cnt != 2) sv = v;
            }
            if (pass == 0 && sv == MT_NONE) continue;
            if (sv == MT_NONE) sv = m->edges[e0][0];
            c->start[c->count] = nb;
            uint32_t v = sv, e = e0;
            c->v[nb++] = v;
            while (e != MT_NONE) {
                used[e] = 1;
                v = mt_eother(t, e, v);
                if (v == sv) {
                    c->closed[c->count] = 1;
                    break;
                }
                c->v[nb++] = v;
                uint32_t nx = MT_NONE, cnt = 0;
                for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1]; i++)
                    if (esel[t->vedges[i]]) {
                        cnt++;
                        if (!used[t->vedges[i]]) nx = t->vedges[i];
                    }
                if (cnt != 2) break; // a branch or an end
                e = nx;
            }
            c->count++;
        }
    c->start[c->count] = nb;
    free(used);
    free(esel);
    return true;
}

// Best-fit plane of points: center and normal (the smallest axis of the covariance, by power iteration on its
// inverse-free complement; Newell's normal for loops).
static void fit_plane(const vec3* p, uint32_t n, bool loop, vec3* center, vec3* normal) {
    vec3 c = v3(0, 0, 0);
    for (uint32_t i = 0; i < n; i++) c = v3_add(c, p[i]);
    c = v3_scale(c, 1.0f / (float)n);
    *center = c;
    vec3 nn = v3(0, 0, 0);
    if (loop) {
        for (uint32_t i = 0; i < n; i++) nn = v3_add(nn, v3_cross(v3_sub(p[i], c), v3_sub(p[(i + 1) % n], c)));
    }
    if (mo_normalize(&nn) < 1e-9f) {
        // covariance; the normal is the eigenvector of the smallest eigenvalue
        double cv[3][3] = { { 0 } };
        for (uint32_t i = 0; i < n; i++) {
            double d[3] = { p[i].x - c.x, p[i].y - c.y, p[i].z - c.z };
            for (int a = 0; a < 3; a++)
                for (int b = 0; b < 3; b++) cv[a][b] += d[a] * d[b];
        }
        double tr = cv[0][0] + cv[1][1] + cv[2][2] + 1e-12;
        double mm[3][3];
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++) mm[a][b] = (a == b ? tr : 0.0) - cv[a][b];
        double v[3] = { 0.577, 0.577, 0.577 };
        for (int it = 0; it < 64; it++) {
            double w[3] = { 0 };
            for (int a = 0; a < 3; a++)
                for (int b = 0; b < 3; b++) w[a] += mm[a][b] * v[b];
            double l = sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
            if (l < 1e-30) break;
            for (int a = 0; a < 3; a++) v[a] = w[a] / l;
        }
        nn = v3((float)v[0], (float)v[1], (float)v[2]);
        if (mo_normalize(&nn) < 1e-9f) nn = v3(0, 0, 1);
    }
    *normal = nn;
}

uint32_t mesh_looptools_flatten(Mesh* m, float influence) {
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) n += m->vsel[v];
    if (n < 3) return 0;
    vec3* p = malloc(sizeof *p * n);
    if (!p) return 0;
    uint32_t k = 0;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vsel[v]) p[k++] = m->co[v];
    vec3 c, no;
    fit_plane(p, n, false, &c, &no);
    free(p);
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vsel[v]) m->co[v] = mo_lerp(m->co[v], mo_closest_to_plane(m->co[v], c, no), influence);
    mesh_update_positions(m);
    return n;
}

uint32_t mesh_looptools_circle(Mesh* m, float influence, bool regular, float radius, bool flatten) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    Chains ch;
    if (!chains_build(m, &t, &ch)) {
        mesh_topo_free(&t);
        return 0;
    }
    uint32_t moved = 0;
    for (uint32_t c = 0; c < ch.count; c++) {
        uint32_t s = ch.start[c], n = ch.start[c + 1] - s;
        if (n < 3) continue;
        vec3* p = malloc(sizeof *p * n);
        if (!p) continue;
        for (uint32_t i = 0; i < n; i++) p[i] = m->co[ch.v[s + i]];
        vec3 ctr, no;
        fit_plane(p, n, ch.closed[c] != 0, &ctr, &no);
        // 2D circle fit (Kasa's least squares) in the plane
        vec3 ax = v3_sub(p[0], ctr);
        ax = v3_sub(ax, v3_scale(no, v3_dot(ax, no)));
        if (mo_normalize(&ax) < 1e-9f) ax = fabsf(no.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0);
        vec3 ay = v3_cross(no, ax);
        double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, sxz = 0, syz = 0, sz = 0;
        for (uint32_t i = 0; i < n; i++) {
            vec3 d = v3_sub(p[i], ctr);
            double x = v3_dot(d, ax), y = v3_dot(d, ay), z = x * x + y * y;
            sx += x;
            sy += y;
            sxx += x * x;
            syy += y * y;
            sxy += x * y;
            sxz += x * z;
            syz += y * z;
            sz += z;
        }
        // solve [sxx sxy sx; sxy syy sy; sx sy n] [a b c] = [sxz syz sz]: center (a/2, b/2)
        double A[3][4] = { { sxx, sxy, sx, sxz }, { sxy, syy, sy, syz }, { sx, sy, (double)n, sz } };
        for (int i = 0; i < 3; i++) {
            int piv = i;
            for (int r = i + 1; r < 3; r++)
                if (fabs(A[r][i]) > fabs(A[piv][i])) piv = r;
            for (int k = 0; k < 4; k++) {
                double tmp = A[i][k];
                A[i][k] = A[piv][k];
                A[piv][k] = tmp;
            }
            if (fabs(A[i][i]) < 1e-30) continue;
            for (int r = 0; r < 3; r++) {
                if (r == i) continue;
                double f = A[r][i] / A[i][i];
                for (int k = i; k < 4; k++) A[r][k] -= f * A[i][k];
            }
        }
        double a = fabs(A[0][0]) > 1e-30 ? A[0][3] / A[0][0] : 0.0, b = fabs(A[1][1]) > 1e-30 ? A[1][3] / A[1][1] : 0.0;
        vec3 cc = v3_add(ctr, v3_add(v3_scale(ax, (float)(a * 0.5)), v3_scale(ay, (float)(b * 0.5))));
        float r = 0.0f;
        for (uint32_t i = 0; i < n; i++) {
            vec3 d = v3_sub(p[i], cc);
            d = v3_sub(d, v3_scale(no, v3_dot(d, no)));
            r += v3_len(d);
        }
        r /= (float)n;
        if (radius > 0.0f) r = radius;
        // angles of each vertex; regular: evenly from the first vertex, in the loop's turning direction
        vec3 d0 = v3_sub(p[0], cc);
        d0 = v3_sub(d0, v3_scale(no, v3_dot(d0, no)));
        mo_normalize(&d0);
        vec3 e1 = d0, e2 = v3_cross(no, d0);
        float turn = 0.0f;
        for (uint32_t i = 0; i < n; i++) {
            vec3 di = v3_sub(p[i], cc), dj = v3_sub(p[(i + 1) % n], cc);
            turn += atan2f(v3_dot(v3_cross(di, dj), no), v3_dot(di, dj));
        }
        float sign = turn >= 0.0f ? 1.0f : -1.0f;
        uint32_t segs = ch.closed[c] ? n : n - 1;
        float span = ch.closed[c] ? 2.0f * TL_PI : fabsf(turn) - 0.0f;
        for (uint32_t i = 0; i < n; i++) {
            vec3 q;
            if (regular) {
                float ang = sign * span * (float)i / (float)segs;
                q = v3_add(cc, v3_add(v3_scale(e1, r * cosf(ang)), v3_scale(e2, r * sinf(ang))));
            } else {
                vec3 d = v3_sub(p[i], cc);
                d = v3_sub(d, v3_scale(no, v3_dot(d, no)));
                mo_normalize(&d);
                q = mo_madd(cc, d, r);
            }
            if (!flatten) q = v3_add(q, v3_scale(no, v3_dot(v3_sub(p[i], cc), no)));
            m->co[ch.v[s + i]] = mo_lerp(p[i], q, influence);
            moved++;
        }
        free(p);
    }
    chains_free(&ch);
    mesh_topo_free(&t);
    if (moved) mesh_update_positions(m);
    return moved;
}

uint32_t mesh_looptools_relax(Mesh* m, int iterations, bool regular) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    Chains ch;
    if (!chains_build(m, &t, &ch)) {
        mesh_topo_free(&t);
        return 0;
    }
    uint32_t moved = 0;
    for (uint32_t c = 0; c < ch.count; c++) {
        uint32_t s = ch.start[c], n = ch.start[c + 1] - s;
        bool cl = ch.closed[c] != 0;
        if (n < 3) continue;
        vec3* p = malloc(sizeof *p * n);
        vec3* q = malloc(sizeof *q * n);
        if (!p || !q) {
            free(p);
            free(q);
            continue;
        }
        for (uint32_t i = 0; i < n; i++) p[i] = m->co[ch.v[s + i]];
        for (int it = 0; it < (iterations < 1 ? 1 : iterations); it++) {
            for (uint32_t i = 0; i < n; i++) {
                if (!cl && (i == 0 || i == n - 1)) {
                    q[i] = p[i];
                    continue;
                }
                vec3 a = p[(i + n - 1) % n], b = p[(i + 1) % n];
                q[i] = mo_mid(p[i], mo_mid(a, b)); // halfway to the neighbors' middle (LoopTools' relax step)
            }
            memcpy(p, q, sizeof *p * n);
        }
        if (regular) {
            // spaced evenly along the relaxed loop
            float* len = malloc(sizeof *len * (n + 1));
            if (len) {
                len[0] = 0.0f;
                uint32_t segs = cl ? n : n - 1;
                for (uint32_t i = 0; i < segs; i++) len[i + 1] = len[i] + mo_dist(p[i], p[(i + 1) % n]);
                float total = len[segs];
                for (uint32_t i = 1; i < (cl ? n : n - 1); i++) {
                    float want = total * (float)i / (float)segs;
                    uint32_t k = 0;
                    while (k + 1 < segs && len[k + 1] < want) k++;
                    float seg = len[k + 1] - len[k];
                    float tt = seg > 0.0f ? (want - len[k]) / seg : 0.0f;
                    q[i] = mo_lerp(p[k], p[(k + 1) % n], tt);
                }
                for (uint32_t i = 1; i < (cl ? n : n - 1); i++) p[i] = q[i];
                free(len);
            }
        }
        for (uint32_t i = 0; i < n; i++) {
            m->co[ch.v[s + i]] = p[i];
            moved++;
        }
        free(p);
        free(q);
    }
    chains_free(&ch);
    mesh_topo_free(&t);
    if (moved) mesh_update_positions(m);
    return moved;
}

uint32_t mesh_looptools_space(Mesh* m, float influence) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    Chains ch;
    if (!chains_build(m, &t, &ch)) {
        mesh_topo_free(&t);
        return 0;
    }
    uint32_t moved = 0;
    for (uint32_t c = 0; c < ch.count; c++) {
        uint32_t s = ch.start[c], n = ch.start[c + 1] - s;
        bool cl = ch.closed[c] != 0;
        if (n < 3) continue;
        uint32_t segs = cl ? n : n - 1;
        vec3* p = malloc(sizeof *p * n);
        float* len = malloc(sizeof *len * (n + 1));
        if (!p || !len) {
            free(p);
            free(len);
            continue;
        }
        for (uint32_t i = 0; i < n; i++) p[i] = m->co[ch.v[s + i]];
        len[0] = 0.0f;
        for (uint32_t i = 0; i < segs; i++) len[i + 1] = len[i] + mo_dist(p[i], p[(i + 1) % n]);
        float total = len[segs];
        for (uint32_t i = 1; i < (cl ? n : n - 1); i++) {
            float want = total * (float)i / (float)segs;
            uint32_t k = 0;
            while (k + 1 < segs && len[k + 1] < want) k++;
            float seg = len[k + 1] - len[k];
            float tt = seg > 0.0f ? (want - len[k]) / seg : 0.0f;
            vec3 q = mo_lerp(p[k], p[(k + 1) % n], tt);
            m->co[ch.v[s + i]] = mo_lerp(p[i], q, influence);
            moved++;
        }
        free(p);
        free(len);
    }
    chains_free(&ch);
    mesh_topo_free(&t);
    if (moved) mesh_update_positions(m);
    return moved;
}

// The vertex across from v over the edge ring direction: the far end of the edge at v that leaves the loop on the side
// of face f (the edge of f at v that is not a selected edge).
static uint32_t side_neighbor(const Mesh* m, const MeshTopo* t, const uint8_t* esel, uint32_t v, uint32_t f) {
    uint32_t l = mesh_topo_face_loop(t, f, v);
    if (l == MT_NONE) return MT_NONE;
    uint32_t ein = t->le[mt_lprev(t, l)], eout = t->le[l];
    if (esel[ein] && !esel[eout]) return mt_eother(t, eout, v);
    if (esel[eout] && !esel[ein]) return mt_eother(t, ein, v);
    (void)m;
    return MT_NONE;
}

// The next vertex beyond `b` continuing away from `a` across a quad fan (the edge at b opposite to b-a), MT_NONE.
static uint32_t continue_ring(const MeshTopo* t, uint32_t a, uint32_t b) {
    if (mt_vdegree(t, b) != 4) return MT_NONE;
    uint32_t e = mesh_topo_find_edge(t, a, b);
    if (e == MT_NONE) return MT_NONE;
    // the edge at b sharing no face with e
    for (uint32_t i = t->vestart[b]; i < t->vestart[b + 1]; i++) {
        uint32_t e2 = t->vedges[i];
        if (e2 == e) continue;
        bool shares = false;
        for (uint32_t k = 0; k < mt_ecount(t, e) && !shares; k++)
            for (uint32_t k2 = 0; k2 < mt_ecount(t, e2) && !shares; k2++)
                shares = t->lf[mt_eloop(t, e, k)] == t->lf[mt_eloop(t, e2, k2)];
        if (!shares) return mt_eother(t, e2, b);
    }
    return MT_NONE;
}

uint32_t mesh_set_edge_flow(Mesh* m, float tension, int iterations) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* esel = mesh_selected_edges_mask(m);
    if (!esel) {
        mesh_topo_free(&t);
        return 0;
    }
    uint32_t moved = 0;
    float k = tension / 180.0f;
    vec3* nco = malloc(sizeof *nco * (m->vert_count + 1));
    for (int it = 0; nco && it < (iterations < 1 ? 1 : iterations); it++) {
        memcpy(nco, m->co, sizeof *nco * m->vert_count);
        for (uint32_t v = 0; v < m->vert_count; v++) {
            if (!m->vsel[v]) continue;
            bool on = false;
            for (uint32_t i = t.vestart[v]; i < t.vestart[v + 1] && !on; i++) on = esel[t.vedges[i]];
            if (!on || mt_vdegree(&t, v) != 4) continue;
            // the two side neighbors across the loop (one in a face on each side)
            uint32_t sa = MT_NONE, sb = MT_NONE;
            for (uint32_t i = t.vstart[v]; i < t.vstart[v + 1]; i++) {
                uint32_t nb = side_neighbor(m, &t, esel, v, t.lf[t.vloops[i]]);
                if (nb == MT_NONE) continue;
                if (sa == MT_NONE) sa = nb;
                else if (nb != sa) sb = nb;
            }
            if (sa == MT_NONE || sb == MT_NONE) continue;
            uint32_t a2 = continue_ring(&t, v, sa), b2 = continue_ring(&t, v, sb);
            vec3 A = m->co[sa], B = m->co[sb];
            vec3 ta = a2 != MT_NONE ? v3_sub(A, m->co[a2]) : v3_sub(B, A);
            vec3 tb = b2 != MT_NONE ? v3_sub(m->co[b2], B) : v3_sub(B, A);
            float d = mo_dist(A, B);
            mo_normalize(&ta);
            mo_normalize(&tb);
            ta = v3_scale(ta, d * k);
            tb = v3_scale(tb, d * k);
            // keep the vertex's place along the ring
            float da = mo_dist(m->co[v], A), db = mo_dist(m->co[v], B);
            float tt = da + db > 0.0f ? da / (da + db) : 0.5f;
            float t2 = tt * tt, t3 = t2 * tt;
            nco[v] = v3_add(v3_add(v3_scale(A, 2 * t3 - 3 * t2 + 1), v3_scale(ta, t3 - 2 * t2 + tt)),
                            v3_add(v3_scale(B, -2 * t3 + 3 * t2), v3_scale(tb, t3 - t2)));
            if (it == 0) moved++;
        }
        memcpy(m->co, nco, sizeof *nco * m->vert_count);
    }
    free(nco);
    free(esel);
    mesh_topo_free(&t);
    if (moved) mesh_update_positions(m);
    return moved;
}
