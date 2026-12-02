// Topology tools of the market (mesh_ops.h, MR-C): Close Polygon Hole and Stitch and Sew (Cinema 4D), Target Weld
// (Maya) and Smart Extrude (3ds Max). The welds end in mesh_weld (mesh_merge.h), the fused extrusion in the exact
// Boolean of the modifiers (mod_boolean.c): the extrusion's prism is united with the mesh (outward) or taken from it
// (inward), so the plain extrusion comes out where nothing is crossed and the boolean where something is.
#include "mesh_ops.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_merge.h"
#include "mesh_ops_util.h"
#include "mesh_topo.h"
#include "mod_ops.h"

// ---------------------------------------------------------------------------
// Holes (open borders)
// ---------------------------------------------------------------------------

uint32_t mesh_hole_loop(const Mesh* m, const struct MeshTopo* topo, uint32_t edge, uint32_t* loop, uint32_t cap) {
    if (edge >= m->edge_count || cap < 3) return 0;
    MeshTopo own;
    const MeshTopo* t = topo;
    if (!t) {
        if (!mesh_topo_build(&own, m)) return 0;
        t = &own;
    }
    uint32_t n = 0;
    if (mt_ecount(t, edge) == 1) {
        uint32_t l = mt_eloop(t, edge, 0);
        uint32_t a = mt_lv(t, l), b = mt_lv(t, mt_lnext(t, l));
        // the hole's winding is the faces' reversed: b, a, then from each vertex the border edge that ends at it
        loop[n++] = b;
        uint32_t cur = a, came = edge;
        bool ok = false;
        while (n < cap) {
            if (cur == b) {
                ok = true;
                break;
            }
            loop[n++] = cur;
            uint32_t next = MT_NONE, next_e = MT_NONE;
            for (uint32_t q = t->vstart[cur]; q < t->vstart[cur + 1]; q++) {
                uint32_t lp = mt_lprev(t, t->vloops[q]), e = t->le[lp];
                if (e == came || mt_ecount(t, e) != 1) continue;
                next = mt_lv(t, lp);
                next_e = e;
                break;
            }
            if (next == MT_NONE) break;
            came = next_e;
            cur = next;
        }
        if (!ok) n = 0;
    }
    if (t == &own) mesh_topo_free(&own);
    return n >= 3 ? n : 0;
}

// The UV of vertex v at the hole: its corner in a face along the border.
static void hole_corner_uv(const Mesh* m, const MeshTopo* t, uint32_t v, float uv[2]) {
    uv[0] = uv[1] = 0.0f;
    if (!m->uv) return;
    uint32_t pick = MT_NONE;
    for (uint32_t q = t->vstart[v]; q < t->vstart[v + 1]; q++) {
        uint32_t l = t->vloops[q];
        if (mt_ecount(t, t->le[l]) == 1 || mt_ecount(t, t->le[mt_lprev(t, l)]) == 1) {
            pick = l;
            break;
        }
    }
    if (pick == MT_NONE && t->vstart[v] < t->vstart[v + 1]) pick = t->vloops[t->vstart[v]];
    if (pick != MT_NONE) uv[0] = m->uv[pick][0], uv[1] = m->uv[pick][1];
}

uint32_t mesh_close_hole(Mesh* m, uint32_t edge, int fill) {
    if (!m->face_count || edge >= m->edge_count) return 0;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint32_t cap = m->vert_count + 1;
    uint32_t* loop = malloc(sizeof *loop * cap);
    uint32_t n = loop ? mesh_hole_loop(m, &t, edge, loop, cap) : 0;
    if (n < 3 || (fill == HOLE_GRID && (n < 4 || n % 2))) {
        free(loop);
        mesh_topo_free(&t);
        return 0;
    }
    if (fill == HOLE_GRID) { // Grid Fill over the border's selected loop
        bool* keep = malloc(sizeof *keep * (m->vert_count + 1));
        if (!keep) {
            free(loop);
            mesh_topo_free(&t);
            return 0;
        }
        memcpy(keep, m->vsel, sizeof *keep * m->vert_count);
        memset(m->vsel, 0, sizeof *m->vsel * m->vert_count);
        for (uint32_t i = 0; i < n; i++) m->vsel[loop[i]] = true;
        mesh_topo_free(&t);
        GridFillParams gp = { 0, 0 };
        uint32_t r = mesh_grid_fill(m, &gp);
        if (!r) memcpy(m->vsel, keep, sizeof *keep * m->vert_count);
        free(keep);
        free(loop);
        return r;
    }
    float(*uv)[2] = malloc(sizeof *uv * (n + 1));
    uint32_t* nv = malloc(sizeof *nv * (n + 1));
    TopoBuild b;
    if (!uv || !nv || !tb_begin(&b, m)) {
        free(uv), free(nv), free(loop);
        mesh_topo_free(&t);
        return 0;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) b.out.vsel[tb_vert_copy_once(&b, v)] = false;
    for (uint32_t f = 0; f < m->face_count; f++) tb_face_copy(&b, f);
    uint32_t sf = t.lf[mt_eloop(&t, edge, 0)]; // the new faces look like the face along the dragged edge
    float cu = 0.0f, cv = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        nv[i] = b.copy_of[loop[i]];
        b.out.vsel[nv[i]] = true;
        hole_corner_uv(m, &t, loop[i], uv[i]);
        cu += uv[i][0], cv += uv[i][1];
    }
    uint32_t made = 0;
    if (fill == HOLE_FAN) {
        vec3 c = v3(0, 0, 0);
        for (uint32_t i = 0; i < n; i++) c = v3_add(c, m->co[loop[i]]);
        c = v3_scale(c, 1.0f / (float)n);
        uint32_t cvx = tb_vert_new(&b, c, loop, NULL, n);
        b.out.vsel[cvx] = true;
        float cuv[2] = { cu / (float)n, cv / (float)n };
        for (uint32_t i = 0; i < n; i++) {
            uint32_t j = (i + 1) % n;
            uint32_t tri[3] = { nv[i], nv[j], cvx };
            float tuv[3][2] = { { uv[i][0], uv[i][1] }, { uv[j][0], uv[j][1] }, { cuv[0], cuv[1] } };
            tb_face(&b, sf, tri, (const float(*)[2])tuv, 3);
            made++;
        }
    } else {
        tb_face(&b, sf, nv, (const float(*)[2])uv, n);
        made = 1;
    }
    tb_finish(&b, m);
    free(uv), free(nv), free(loop);
    mesh_topo_free(&t);
    return made;
}

// ---------------------------------------------------------------------------
// Stitch and Sew, Target Weld
// ---------------------------------------------------------------------------

static uint32_t loop_index_of_edge(const Mesh* m, const uint32_t* L, uint32_t n, uint32_t e) {
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = L[i], b = L[(i + 1) % n];
        if ((m->edges[e][0] == a && m->edges[e][1] == b) || (m->edges[e][0] == b && m->edges[e][1] == a)) return i;
    }
    return MT_NONE;
}

uint32_t mesh_stitch_pairs(const Mesh* m, const struct MeshTopo* topo, uint32_t edge_a, uint32_t edge_b, uint32_t* pa,
                           uint32_t* pb, uint32_t cap) {
    if (edge_a == edge_b || edge_a >= m->edge_count || edge_b >= m->edge_count || cap < 2) return 0;
    MeshTopo own;
    const MeshTopo* t = topo;
    if (!t) {
        if (!mesh_topo_build(&own, m)) return 0;
        t = &own;
    }
    uint32_t V = m->vert_count + 1, k = 0;
    uint32_t* LA = malloc(sizeof *LA * V);
    uint32_t* LB = malloc(sizeof *LB * V);
    uint8_t* used = calloc(V, 1);
    uint32_t na = LA ? mesh_hole_loop(m, t, edge_a, LA, V) : 0;
    uint32_t nb = LB ? mesh_hole_loop(m, t, edge_b, LB, V) : 0;
    uint32_t ia = na ? loop_index_of_edge(m, LA, na, edge_a) : MT_NONE;
    uint32_t ib = nb ? loop_index_of_edge(m, LB, nb, edge_b) : MT_NONE;
    if (!used || ia == MT_NONE || ib == MT_NONE) goto done;
    {
        vec3 u0 = m->co[LA[ia]], u1 = m->co[LA[(ia + 1) % na]];
        vec3 w0 = m->co[LB[ib]], w1 = m->co[LB[(ib + 1) % nb]];
        // facing borders run opposite ways (consistent normals); the other pairing when that is nearer (flipped)
        bool crossed = mo_dist(u0, w1) + mo_dist(u1, w0) <= mo_dist(u0, w0) + mo_dist(u1, w1);
        int sb = crossed ? -1 : 1; // B's step when A steps +1
        uint32_t a0 = ia, a1 = (ia + 1) % na;
        uint32_t b0 = crossed ? (ib + 1) % nb : ib, b1 = crossed ? ib : (ib + 1) % nb;
        float d0 = mo_dist(m->co[LA[a0]], m->co[LB[b0]]), d1 = mo_dist(m->co[LA[a1]], m->co[LB[b1]]);
        float elen = 0.5f * (mo_dist(u0, u1) + mo_dist(w0, w1));
        float limit = fmaxf(2.0f * fmaxf(d0, d1), fmaxf(d0, d1) + 0.5f * elen) + 1e-6f;
#define PAIR(x, y)                                                                                                     \
    do {                                                                                                               \
        if (k < cap && (x) != (y) && !used[x] && !used[y]) {                                                           \
            used[x] = used[y] = 1;                                                                                     \
            pa[k] = (x), pb[k] = (y), k++;                                                                             \
        }                                                                                                              \
    } while (0)
        PAIR(LA[a0], LB[b0]);
        PAIR(LA[a1], LB[b1]);
        // walk on from both ends of the dragged edges while the gap stays near the first pairs'
        for (int dir = 0; dir < 2; dir++) {
            uint32_t xa = dir ? a1 : a0, xb = dir ? b1 : b0;
            int step = dir ? 1 : -1;
            for (uint32_t g = 0; g < na && g < nb; g++) {
                xa = (uint32_t)(((int64_t)xa + step + na) % na);
                xb = (uint32_t)(((int64_t)xb + step * sb + nb) % nb);
                uint32_t va = LA[xa], vb = LB[xb];
                if (va == vb || used[va] || used[vb] || mo_dist(m->co[va], m->co[vb]) > limit) break;
                PAIR(va, vb);
            }
        }
#undef PAIR
    }
done:
    free(LA), free(LB), free(used);
    if (t == &own) mesh_topo_free(&own);
    return k;
}

// The welds of the pairs: src[i] into dst[i], at dst (center: the middle).
static uint32_t weld_pairs(Mesh* m, const uint32_t* src, const uint32_t* dst, uint32_t n, bool center) {
    if (!n) return 0;
    uint32_t* tgt = malloc(sizeof *tgt * (m->vert_count + 1));
    vec3* fin = center ? malloc(sizeof *fin * (m->vert_count + 1)) : NULL;
    if (!tgt || (center && !fin)) {
        free(tgt), free(fin);
        return 0;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) {
        tgt[v] = v;
        if (fin) fin[v] = m->co[v];
    }
    for (uint32_t i = 0; i < n; i++) {
        if (src[i] == dst[i] || src[i] >= m->vert_count || dst[i] >= m->vert_count) continue;
        tgt[src[i]] = dst[i];
        if (fin) fin[dst[i]] = mo_mid(m->co[src[i]], m->co[dst[i]]);
    }
    MergeWeldOptions w;
    memset(&w, 0, sizeof w);
    w.uv = MERGE_UV_KEEP;
    MergeStats st;
    memset(&st, 0, sizeof st);
    uint32_t r = mesh_weld(m, tgt, fin, &w, &st) ? st.verts_removed : 0;
    free(tgt), free(fin);
    return r;
}

uint32_t mesh_stitch(Mesh* m, uint32_t edge_a, uint32_t edge_b, int mode) {
    uint32_t cap = m->vert_count + 1;
    uint32_t* pa = malloc(sizeof *pa * cap);
    uint32_t* pb = malloc(sizeof *pb * cap);
    uint32_t n = pa && pb ? mesh_stitch_pairs(m, NULL, edge_a, edge_b, pa, pb, cap) : 0;
    uint32_t r = n ? weld_pairs(m, pa, pb, n, mode == STITCH_MIDDLE) : 0;
    free(pa), free(pb);
    return r;
}

uint32_t mesh_target_weld(Mesh* m, int kind, uint32_t src, uint32_t dst, bool center) {
    if (src == dst) return 0;
    if (kind == TWELD_VERT) {
        if (src >= m->vert_count || dst >= m->vert_count) return 0;
        return weld_pairs(m, &src, &dst, 1, center);
    }
    uint32_t a, b, c, d;
    if (!mesh_edge_verts(m, src, &a, &b) || !mesh_edge_verts(m, dst, &c, &d)) return 0;
    uint32_t s2[2], d2[2], n = 0;
    if (a == c) s2[n] = b, d2[n++] = d;       // a shared end stays: the other end onto the other end
    else if (a == d) s2[n] = b, d2[n++] = c;
    else if (b == c) s2[n] = a, d2[n++] = d;
    else if (b == d) s2[n] = a, d2[n++] = c;
    else { // the nearer pairing
        bool straight = mo_dist(m->co[a], m->co[c]) + mo_dist(m->co[b], m->co[d]) <=
                        mo_dist(m->co[a], m->co[d]) + mo_dist(m->co[b], m->co[c]);
        s2[0] = a, d2[0] = straight ? c : d;
        s2[1] = b, d2[1] = straight ? d : c;
        n = 2;
    }
    return weld_pairs(m, s2, d2, n, center);
}

// ---------------------------------------------------------------------------
// Smart Extrude
// ---------------------------------------------------------------------------

// The extrusion's direction (dir, or the selected faces' area-weighted normal) and whether faces are selected.
static bool smart_dir(const Mesh* m, const uint8_t* fsel, const SmartExtrudeParams* p, vec3* dir) {
    vec3 d = p->dir, sum = v3(0, 0, 0);
    bool any = false;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!fsel[f]) continue;
        any = true;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 nn = v3(0, 0, 0); // Newell: twice the area along the normal
        for (uint32_t i = 0; i < n; i++) {
            vec3 a = m->co[m->loops[s + i]], b = m->co[m->loops[s + (i + 1) % n]];
            nn.x += (a.y - b.y) * (a.z + b.z);
            nn.y += (a.z - b.z) * (a.x + b.x);
            nn.z += (a.x - b.x) * (a.y + b.y);
        }
        sum = v3_add(sum, nn);
    }
    if (mo_normalize(&d) < 1e-9f) {
        d = sum;
        if (mo_normalize(&d) < 1e-12f) return false;
    }
    *dir = d;
    return any;
}

// The prism the extrusion sweeps (closed, outward normals), as a mesh: the selected faces at the base and moved by
// off, joined by a quad along each border edge of the selection. UVs and slots of the faces they come from.
static bool smart_prism(const Mesh* m, const uint8_t* fsel, vec3 off, bool flip, Mesh* P) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return false;
    uint32_t* base = malloc(sizeof *base * (m->vert_count + 1));
    if (!base) {
        mesh_topo_free(&t);
        return false;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) base[v] = MT_NONE;
    mesh_reset(P);
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!fsel[f]) continue;
        for (uint32_t i = 0; i < m->face_size[f]; i++) {
            uint32_t v = m->loops[m->face_start[f] + i];
            if (base[v] != MT_NONE) continue;
            base[v] = mesh_add_vert(P, m->co[v]);
            mesh_add_vert(P, v3_add(m->co[v], off)); // its cap twin right after it
        }
    }
    uint32_t buf[256];
    float uvb[256][2];
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!fsel[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f] < 256 ? m->face_size[f] : 256;
        uint16_t mat = m->face_mat ? m->face_mat[f] : 0;
        for (int cap = 0; cap < 2; cap++) { // base reversed, cap as the face (both turned for an inward prism)
            bool rev = cap ? flip : !flip;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t k = rev ? (n - i) % n : i;
                buf[i] = base[m->loops[s + k]] + (uint32_t)cap;
                uvb[i][0] = m->uv ? m->uv[s + k][0] : 0.0f;
                uvb[i][1] = m->uv ? m->uv[s + k][1] : 0.0f;
            }
            mesh_add_face_uv(P, buf, (const float(*)[2])uvb, n);
            P->face_mat[P->face_count - 1] = mat;
        }
        for (uint32_t i = 0; i < n; i++) { // a side where the edge's other face is not selected
            uint32_t l = s + i, e = t.le[l], inside = 0;
            for (uint32_t q = 0; q < mt_ecount(&t, e); q++) inside += fsel[t.lf[mt_eloop(&t, e, q)]] ? 1 : 0;
            if (inside != 1) continue;
            uint32_t a = base[m->loops[l]], b = base[m->loops[mt_lnext(&t, l)]];
            uint32_t q4[4] = { a, b, b + 1, a + 1 };
            if (flip) {
                uint32_t tmp = q4[1];
                q4[1] = q4[3], q4[3] = tmp;
            }
            float u4[4][2];
            uint32_t ln = mt_lnext(&t, l);
            for (int j = 0; j < 4; j++) {
                uint32_t src = (q4[j] == a || q4[j] == a + 1) ? l : ln;
                u4[j][0] = m->uv ? m->uv[src][0] : 0.0f;
                u4[j][1] = m->uv ? m->uv[src][1] : 0.0f;
            }
            mesh_add_face_uv(P, q4, (const float(*)[2])u4, 4);
            P->face_mat[P->face_count - 1] = mat;
        }
    }
    free(base);
    mesh_topo_free(&t);
    mesh_rebuild(P);
    return P->face_count > 0;
}

// Segment p-q against triangle a b c (inclusive, within eps).
static bool seg_tri(vec3 p, vec3 q, vec3 a, vec3 b, vec3 c, float eps) {
    vec3 d = v3_sub(q, p), e1 = v3_sub(b, a), e2 = v3_sub(c, a);
    vec3 h = v3_cross(d, e2);
    float det = v3_dot(e1, h);
    if (fabsf(det) < 1e-12f) return false;
    float inv = 1.0f / det;
    vec3 s = v3_sub(p, a);
    float u = v3_dot(s, h) * inv;
    if (u < -eps || u > 1.0f + eps) return false;
    vec3 qq = v3_cross(s, e1);
    float v = v3_dot(d, qq) * inv;
    if (v < -eps || u + v > 1.0f + eps) return false;
    float t = v3_dot(e2, qq) * inv;
    return t >= -eps && t <= 1.0f + eps;
}

static bool seg2(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy) {
    float d1 = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax), d2 = (bx - ax) * (dy - ay) - (by - ay) * (dx - ax);
    float d3 = (dx - cx) * (ay - cy) - (dy - cy) * (ax - cx), d4 = (dx - cx) * (by - cy) - (dy - cy) * (bx - cx);
    return ((d1 > 0) != (d2 > 0)) && ((d3 > 0) != (d4 > 0));
}
static bool in_tri2(float px, float py, const float* t) {
    float d1 = (t[2] - t[0]) * (py - t[1]) - (t[3] - t[1]) * (px - t[0]);
    float d2 = (t[4] - t[2]) * (py - t[3]) - (t[5] - t[3]) * (px - t[2]);
    float d3 = (t[0] - t[4]) * (py - t[5]) - (t[1] - t[5]) * (px - t[4]);
    bool neg = d1 < 0 || d2 < 0 || d3 < 0, pos = d1 > 0 || d2 > 0 || d3 > 0;
    return !(neg && pos);
}

// Do triangles A and B meet (cross, or overlap lying on one plane)?
static bool tri_tri(const vec3* A, const vec3* B, float eps) {
    for (int i = 0; i < 3; i++) {
        if (seg_tri(A[i], A[(i + 1) % 3], B[0], B[1], B[2], 1e-5f)) return true;
        if (seg_tri(B[i], B[(i + 1) % 3], A[0], A[1], A[2], 1e-5f)) return true;
    }
    vec3 n = v3_cross(v3_sub(A[1], A[0]), v3_sub(A[2], A[0]));
    float ln = mo_normalize(&n);
    if (ln < 1e-12f) return false;
    for (int i = 0; i < 3; i++)
        if (fabsf(v3_dot(v3_sub(B[i], A[0]), n)) > eps) return false;
    // coplanar: in 2D on the dominant plane
    int ax = fabsf(n.x) > fabsf(n.y) ? (fabsf(n.x) > fabsf(n.z) ? 0 : 2) : (fabsf(n.y) > fabsf(n.z) ? 1 : 2);
    int i0 = ax == 0 ? 1 : 0, i1 = ax == 2 ? 1 : 2;
    float a2[6], b2[6];
    for (int i = 0; i < 3; i++) {
        const float* pa = &A[i].x;
        const float* pb = &B[i].x;
        a2[i * 2] = pa[i0], a2[i * 2 + 1] = pa[i1];
        b2[i * 2] = pb[i0], b2[i * 2 + 1] = pb[i1];
    }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            if (seg2(a2[i * 2], a2[i * 2 + 1], a2[(i + 1) % 3 * 2], a2[(i + 1) % 3 * 2 + 1], b2[j * 2], b2[j * 2 + 1],
                     b2[(j + 1) % 3 * 2], b2[(j + 1) % 3 * 2 + 1]))
                return true;
    return in_tri2(a2[0], a2[1], b2) || in_tri2(b2[0], b2[1], a2);
}

bool mesh_smart_extrude_hits(const Mesh* m, const SmartExtrudeParams* p) {
    if (!m->face_count || fabsf(p->distance) < 1e-9f) return false;
    uint8_t* fsel = mesh_selected_faces_mask(m);
    uint8_t* touch = calloc(m->vert_count + 1, 1);
    vec3 dir;
    bool hit = false;
    Mesh P;
    memset(&P, 0, sizeof P);
    if (!fsel || !touch || !smart_dir(m, fsel, p, &dir)) goto out;
    if (!smart_prism(m, fsel, v3_scale(dir, p->distance), p->distance < 0.0f, &P)) goto out;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (fsel[f])
            for (uint32_t i = 0; i < m->face_size[f]; i++) touch[m->loops[m->face_start[f] + i]] = 1;
    vec3 lo = P.co[0], hi = P.co[0];
    for (uint32_t v = 1; v < P.vert_count; v++) lo = v3_min(lo, P.co[v]), hi = v3_max(hi, P.co[v]);
    float size = mo_dist(lo, hi), eps = 1e-5f * (size > 1.0f ? size : 1.0f);
    lo = v3_sub(lo, v3(eps, eps, eps));
    hi = v3_add(hi, v3(eps, eps, eps));
    for (uint32_t f = 0; f < m->face_count && !hit; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        bool near = false;
        vec3 flo = m->co[m->loops[s]], fhi = flo;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = m->loops[s + i];
            near = near || touch[v];
            flo = v3_min(flo, m->co[v]), fhi = v3_max(fhi, m->co[v]);
        }
        if (fsel[f] || near) continue; // the selection itself and what touches it (the prism's base meets those)
        if (flo.x > hi.x || fhi.x < lo.x || flo.y > hi.y || fhi.y < lo.y || flo.z > hi.z || fhi.z < lo.z) continue;
        for (uint32_t i = 1; i + 1 < n && !hit; i++) {
            vec3 A[3] = { m->co[m->loops[s]], m->co[m->loops[s + i]], m->co[m->loops[s + i + 1]] };
            for (uint32_t g = 0; g < P.face_count && !hit; g++) {
                uint32_t ps = P.face_start[g], pn = P.face_size[g];
                for (uint32_t j = 1; j + 1 < pn && !hit; j++) {
                    vec3 B[3] = { P.co[P.loops[ps]], P.co[P.loops[ps + j]], P.co[P.loops[ps + j + 1]] };
                    hit = tri_tri(A, B, eps);
                }
            }
        }
    }
out:
    free(fsel), free(touch);
    mesh_free(&P);
    return hit;
}

uint32_t mesh_smart_extrude(Mesh* m, const SmartExtrudeParams* p) {
    if (!m->face_count || fabsf(p->distance) < 1e-9f) return 0;
    uint8_t* fsel = mesh_selected_faces_mask(m);
    vec3 dir;
    if (!fsel || !smart_dir(m, fsel, p, &dir)) {
        free(fsel);
        return 0;
    }
    vec3 off = v3_scale(dir, p->distance);
    if (p->fuse && mesh_smart_extrude_hits(m, p)) {
        Mesh P, out;
        memset(&P, 0, sizeof P);
        mesh_reset(&out);
        bool ok = smart_prism(m, fsel, off, p->distance < 0.0f, &P);
        BooleanSettings bs;
        memset(&bs, 0, sizeof bs);
        bs.op = p->distance > 0.0f ? BOOL_UNION : BOOL_DIFFERENCE;
        bs.solver = BOOL_EXACT;
        bs.object = -1;
        ok = ok && mod_boolean(m, &out, &bs, &P, mat4_identity(), true) && out.face_count;
        if (ok) {
            // the cap's vertices (where the prism's were moved to) become the selection
            vec3 lo = P.co[1], hi = lo;
            for (uint32_t v = 1; v < P.vert_count; v += 2) lo = v3_min(lo, P.co[v]), hi = v3_max(hi, P.co[v]);
            const float e = 1e-6f;
            for (uint32_t v = 0; v < out.vert_count; v++) {
                vec3 q = out.co[v];
                bool s = false;
                if (q.x >= lo.x - e && q.x <= hi.x + e && q.y >= lo.y - e && q.y <= hi.y + e && q.z >= lo.z - e && q.z <= hi.z + e)
                    for (uint32_t k = 1; k < P.vert_count && !s; k += 2) s = mo_dist(q, P.co[k]) < e;
                out.vsel[v] = s;
            }
            uint32_t r = out.face_count;
            mesh_rebuild(&out);
            mesh_replace_geometry(m, &out);
            mesh_free(&out);
            mesh_free(&P);
            free(fsel);
            return r ? r : 1;
        }
        mesh_free(&out);
        mesh_free(&P);
    }
    free(fsel);
    // the plain extrusion (E on faces), the new cap moved along dir
    vec3 n;
    if (mesh_extrude_mode(m, SELECT_FACE, &n) == EXTRUDE_NONE) return 0;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vsel[v]) m->co[v] = v3_add(m->co[v], off);
    mesh_rebuild(m);
    return m->face_count;
}
