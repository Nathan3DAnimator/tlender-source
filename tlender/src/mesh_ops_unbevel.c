// Unbevel / Unchamfer, measuring a bevel and Rebevel (mesh_ops.h; MESHmachine's Unchamfer, Unbevel, Chamfer <-> Fillet
// and Change Width). The selected faces are read as bevel strips (grids of quads: lines across the strip, the
// profiles, and lines along it, the rails) and corner patches (the faces that are not part of a strip's grid). Each
// line across a strip, and each corner patch with the lines that end on it, collapses to one vertex: the point where
// the planes of the faces beside it meet (least squares; where they leave it free, the line's middle). The rails then
// close up into the sharp edge.
#include "mesh_ops.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_ops_util.h"
#include "mesh_topo.h"

typedef struct Ub {
    const Mesh* m;
    MeshTopo t;
    uint8_t* fsel;    // per face: in the selection (R)
    uint8_t* corner;  // per face: a corner patch (in R, not part of a strip's grid)
    int8_t* lab;      // per strip quad: its local edges with (i % 2 == lab) run across the strip
    int32_t* comp;    // per strip quad: its strip
    uint32_t* group;  // per vertex: its collapse group (MT_NONE outside R)
    uint32_t ngroups;
    uint8_t* gcorner; // per group: has a corner patch
    uint32_t* gcross; // per group: edges across (segments of its line)
    uint32_t* cpar;   // union-find of the edges across only (each line across a strip on its own)
    uint8_t* cdeg;    // per vertex: edges across at it (1: the end of a line across)
} Ub;

static void ub_free(Ub* u) {
    mesh_topo_free(&u->t);
    free(u->fsel), free(u->corner), free(u->lab), free(u->comp), free(u->group), free(u->gcorner), free(u->gcross), free(u->cpar), free(u->cdeg);
    memset(u, 0, sizeof *u);
}

static uint32_t uf_find(uint32_t* p, uint32_t x) {
    while (p[x] != x) {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}
static void uf_union(uint32_t* p, uint32_t a, uint32_t b) {
    a = uf_find(p, a);
    b = uf_find(p, b);
    if (a != b) p[a < b ? b : a] = a < b ? a : b;
}

static inline bool strip_quad(const Ub* u, uint32_t f) { return u->fsel[f] && !u->corner[f]; }

// The face across the corner l's edge (MT_NONE: open boundary or non-manifold).
static uint32_t across(const Ub* u, uint32_t l) {
    uint32_t r = mt_lradial(&u->t, l);
    return r == MT_NONE || mt_ecount(&u->t, u->t.le[l]) != 2 ? MT_NONE : u->t.lf[r];
}

// Labels the strip quads (which pair of opposite edges runs across) by a walk over the grid; a quad where the grid
// doesn't continue (a conflict) becomes part of a corner patch. False when it never settles.
static bool label_strips(Ub* u) {
    const Mesh* m = u->m;
    uint32_t* queue = malloc(sizeof *queue * (m->face_count + 1));
    if (!queue) return false;
    for (int attempt = 0; attempt < 64; attempt++) {
        bool conflict = false;
        for (uint32_t f = 0; f < m->face_count; f++) u->lab[f] = -1, u->comp[f] = -1;
        int32_t ncomp = 0;
        for (uint32_t f0 = 0; f0 < m->face_count && !conflict; f0++) {
            if (!strip_quad(u, f0) || u->lab[f0] >= 0) continue;
            u->lab[f0] = 0;
            u->comp[f0] = ncomp;
            uint32_t qh = 0, qt = 0;
            queue[qt++] = f0;
            while (qh < qt && !conflict) {
                uint32_t f = queue[qh++], s = m->face_start[f];
                for (uint32_t i = 0; i < 4; i++) {
                    uint32_t g = across(u, s + i);
                    if (g == MT_NONE || !strip_quad(u, g)) continue;
                    uint32_t r = mt_lradial(&u->t, s + i);
                    uint32_t ig = r - m->face_start[g];
                    bool cross = (int)(i % 2) == u->lab[f];
                    int8_t want = (int8_t)(cross ? ig % 2 : 1 - ig % 2);
                    if (u->lab[g] < 0) {
                        u->lab[g] = want;
                        u->comp[g] = ncomp;
                        queue[qt++] = g;
                    } else if (u->lab[g] != want) {
                        u->corner[g] = 1;
                        u->corner[f] = 1;
                        conflict = true;
                        break;
                    }
                }
            }
            ncomp++;
        }
        if (!conflict) {
            free(queue);
            return true;
        }
    }
    free(queue);
    return false;
}

// Per strip: which of its two edge classes runs along it (the rails). The rails are the edges beside unselected faces;
// when both classes touch unselected faces (a strip's ends meet caps), the rails are the ones whose faces beside lean
// least against the strip (the caps stand across it).
static void orient_strips(Ub* u) {
    const Mesh* m = u->m;
    int32_t ncomp = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (u->comp[f] + 1 > ncomp) ncomp = u->comp[f] + 1;
    if (!ncomp) return;
    double* ang = calloc((size_t)ncomp * 2, sizeof *ang); // per strip, class (0: lab edges, 1: the others)
    uint32_t* cnt = calloc((size_t)ncomp * 2, sizeof *cnt);
    if (!ang || !cnt) {
        free(ang), free(cnt);
        return;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!strip_quad(u, f)) continue;
        uint32_t s = m->face_start[f];
        vec3 nf = mesh_face_normal(m, f);
        for (uint32_t i = 0; i < 4; i++) {
            uint32_t g = across(u, s + i);
            if (g == MT_NONE || u->fsel[g]) continue;
            int cls = (int)(i % 2) == u->lab[f] ? 0 : 1;
            size_t k = (size_t)u->comp[f] * 2 + (size_t)cls;
            ang[k] += mo_angle(nf, mesh_face_normal(m, g));
            cnt[k]++;
        }
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!strip_quad(u, f)) continue;
        size_t k = (size_t)u->comp[f] * 2;
        bool cross_is_lab;
        if (cnt[k] && !cnt[k + 1]) cross_is_lab = false;      // class 0 touches the outside: it's the rails
        else if (!cnt[k] && cnt[k + 1]) cross_is_lab = true;  // class 1 is
        else if (!cnt[k] && !cnt[k + 1]) cross_is_lab = true;
        else cross_is_lab = ang[k] / cnt[k] > ang[k + 1] / cnt[k + 1]; // class 0 leans more: the caps
        if (!cross_is_lab) u->lab[f] = (int8_t)(1 - u->lab[f]);
    }
    free(ang), free(cnt);
}

// Reads the selected bevel: strips, corners and the collapse groups. False when there is nothing to undo.
static bool ub_analyze(Ub* u, const Mesh* m) {
    memset(u, 0, sizeof *u);
    u->m = m;
    if (!m->face_count || !mesh_topo_build(&u->t, m)) return false;
    u->fsel = mesh_selected_faces_mask(m);
    u->corner = calloc(m->face_count, 1);
    u->lab = malloc(m->face_count);
    u->comp = malloc(sizeof *u->comp * m->face_count);
    u->group = malloc(sizeof *u->group * (m->vert_count + 1));
    uint32_t* rf = calloc(m->vert_count + 1, sizeof *rf);
    uint8_t* bnd = calloc(m->vert_count + 1, 1);
    if (!u->fsel || !u->corner || !u->lab || !u->comp || !u->group || !rf || !bnd) {
        free(rf), free(bnd);
        ub_free(u);
        return false;
    }
    // faces made by the Bevel tool among the selected ones: only they are the bevel (the faces beside a bevel all
    // around may have all their vertices selected too)
    bool flagged = false;
    for (uint32_t f = 0; f < m->face_count && m->fflag && !flagged; f++) flagged = u->fsel[f] && (m->fflag[f] & MESH_FACE_BEVEL);
    if (flagged)
        for (uint32_t f = 0; f < m->face_count; f++)
            if (!(m->fflag[f] & MESH_FACE_BEVEL)) u->fsel[f] = 0;
    uint32_t nsel = 0, nout = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f];
        if (u->fsel[f]) nsel++;
        else nout++;
        for (uint32_t i = 0; i < m->face_size[f]; i++) {
            uint32_t v = m->loops[s + i];
            if (u->fsel[f]) rf[v]++;
            else bnd[v] = 1;
            if (u->fsel[f] && mt_ecount(&u->t, u->t.le[s + i]) != 2) bnd[v] = bnd[m->loops[s + (i + 1) % m->face_size[f]]] = 1;
        }
    }
    if (!nsel || !nout) {
        free(rf), free(bnd);
        ub_free(u);
        return false;
    }
    // corner patches: the bevel's own marks; without them, not quads or around an inner vertex that isn't a grid's (4
    // faces)
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!u->fsel[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        bool c = n != 4;
        if (flagged) {
            c = c || (m->fflag[f] & MESH_FACE_BEVEL_CORNER);
        } else {
            for (uint32_t i = 0; i < n && !c; i++) {
                uint32_t v = m->loops[s + i];
                c = !bnd[v] && rf[v] != 4;
            }
        }
        u->corner[f] = c;
    }
    free(rf);
    if (!label_strips(u)) {
        free(bnd);
        ub_free(u);
        return false;
    }
    orient_strips(u);
    // groups: the edges across the strips and every corner patch join their vertices
    uint32_t* par = u->group;
    for (uint32_t v = 0; v < m->vert_count; v++) par[v] = v;
    uint32_t* ecount = calloc(m->vert_count + 1, sizeof *ecount); // per vertex: cross edges (counted from one side)
    if (!ecount) {
        free(bnd);
        ub_free(u);
        return false;
    }
    uint8_t* inr = calloc(m->vert_count + 1, 1);
    u->cpar = malloc(sizeof *u->cpar * (m->vert_count + 1));
    u->cdeg = calloc(m->vert_count + 1, 1);
    if (u->cpar)
        for (uint32_t v = 0; v < m->vert_count; v++) u->cpar[v] = v;
    if (!inr || !u->cpar || !u->cdeg) {
        free(bnd), free(ecount);
        ub_free(u);
        return false;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!u->fsel[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) inr[m->loops[s + i]] = 1;
        if (u->corner[f]) {
            for (uint32_t i = 1; i < n; i++) uf_union(par, m->loops[s], m->loops[s + i]);
            continue;
        }
        for (uint32_t i = 0; i < 4; i++) {
            if ((int)(i % 2) != u->lab[f]) continue;
            uint32_t a = m->loops[s + i], b = m->loops[s + (i + 1) % 4];
            // counted once per edge: from the face with the lower index (or the only one in the strip)
            uint32_t g = across(u, s + i);
            if (g != MT_NONE && strip_quad(u, g) && g < f) {
                uf_union(par, a, b);
                continue;
            }
            uf_union(par, a, b);
            ecount[a]++;
            uf_union(u->cpar, a, b);
            if (u->cdeg[a] < 255) u->cdeg[a]++;
            if (u->cdeg[b] < 255) u->cdeg[b]++;
        }
    }
    free(bnd);
    uint32_t* gid = malloc(sizeof *gid * (m->vert_count + 1));
    if (!gid) {
        free(ecount), free(inr);
        ub_free(u);
        return false;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) gid[v] = MT_NONE;
    uint32_t ng = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (!inr[v]) continue;
        uint32_t r = uf_find(par, v);
        if (gid[r] == MT_NONE) gid[r] = ng++;
    }
    uint32_t* grp = malloc(sizeof *grp * (m->vert_count + 1));
    u->gcorner = calloc(ng + 1, 1);
    u->gcross = calloc(ng + 1, sizeof *u->gcross);
    if (!grp || !u->gcorner || !u->gcross) {
        free(gid), free(grp), free(ecount), free(inr);
        ub_free(u);
        return false;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) grp[v] = inr[v] ? gid[uf_find(par, v)] : MT_NONE;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (grp[v] != MT_NONE) u->gcross[grp[v]] += ecount[v];
    for (uint32_t f = 0; f < m->face_count; f++)
        if (u->fsel[f] && u->corner[f]) u->gcorner[grp[m->loops[m->face_start[f]]]] = 1;
    free(u->group);
    u->group = grp;
    u->ngroups = ng;
    free(gid), free(ecount), free(inr);
    return ng > 0;
}

// Solves (A + eps I) x = b + eps c (3x3, symmetric).
static vec3 solve3(const double A[3][3], const double b[3], vec3 c, double eps) {
    double M[3][3], r[3] = { b[0] + eps * c.x, b[1] + eps * c.y, b[2] + eps * c.z };
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) M[i][j] = A[i][j] + (i == j ? eps : 0.0);
    double det = M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0]) +
                 M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0]);
    if (fabs(det) < 1e-30) return c;
    double x[3];
    for (int k = 0; k < 3; k++) {
        double N[3][3];
        memcpy(N, M, sizeof N);
        for (int i = 0; i < 3; i++) N[i][k] = r[i];
        x[k] = (N[0][0] * (N[1][1] * N[2][2] - N[1][2] * N[2][1]) - N[0][1] * (N[1][0] * N[2][2] - N[1][2] * N[2][0]) +
                N[0][2] * (N[1][0] * N[2][1] - N[1][1] * N[2][0])) / det;
    }
    return v3((float)x[0], (float)x[1], (float)x[2]);
}

uint32_t mesh_unbevel(Mesh* m) {
    Ub u;
    if (!ub_analyze(&u, m)) return 0;
    uint32_t ng = u.ngroups;
    double (*A)[3][3] = calloc(ng, sizeof *A);
    double (*bb)[3] = calloc(ng, sizeof *bb);
    vec3* cen = calloc(ng, sizeof *cen);
    uint32_t* cn = calloc(ng, sizeof *cn);
    uint32_t* stamp = malloc(sizeof *stamp * ng);
    uint32_t* gv = malloc(sizeof *gv * ng);
    uint32_t* mstart = calloc(ng + 1, sizeof *mstart);
    uint32_t* mem = malloc(sizeof *mem * (m->vert_count + 1));
    TopoBuild b;
    bool have_b = false;
    uint32_t made = 0;
    if (!A || !bb || !cen || !cn || !stamp || !gv || !mstart || !mem) goto done;
    for (uint32_t g = 0; g < ng; g++) stamp[g] = MT_NONE;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        uint32_t g = u.group[v];
        if (g == MT_NONE) continue;
        cen[g] = v3_add(cen[g], m->co[v]);
        cn[g]++;
        mstart[g + 1]++;
    }
    for (uint32_t g = 0; g < ng; g++) mstart[g + 1] += mstart[g];
    {
        uint32_t* fill = malloc(sizeof *fill * (ng + 1));
        if (!fill) goto done;
        memcpy(fill, mstart, sizeof *fill * ng);
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (u.group[v] != MT_NONE) mem[fill[u.group[v]]++] = v;
        free(fill);
    }
    // the planes of the unselected faces touching each group
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (u.fsel[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 no = mesh_face_normal(m, f), c = mesh_face_center(m, f);
        if (mo_len_sq(no) < 0.5f) continue;
        double d = v3_dot(no, c), nn[3] = { no.x, no.y, no.z };
        for (uint32_t i = 0; i < n; i++) {
            uint32_t g = u.group[m->loops[s + i]];
            if (g == MT_NONE || stamp[g] == f) continue;
            stamp[g] = f;
            for (int r = 0; r < 3; r++) {
                for (int k = 0; k < 3; k++) A[g][r][k] += nn[r] * nn[k];
                bb[g][r] += nn[r] * d;
            }
        }
    }
    if (!tb_begin(&b, m)) goto done;
    have_b = true;
    for (uint32_t g = 0; g < ng; g++) {
        vec3 c = v3_scale(cen[g], 1.0f / (float)(cn[g] ? cn[g] : 1));
        vec3 x = solve3((const double(*)[3])A[g], bb[g], c, 1e-6);
        gv[g] = tb_vert_new(&b, x, &mem[mstart[g]], NULL, mstart[g + 1] - mstart[g]);
        b.out.vsel[gv[g]] = true;
        made++;
    }
    {
        uint32_t cap = 16, *vl = malloc(sizeof *vl * cap);
        float (*uv)[2] = malloc(sizeof *uv * cap);
        for (uint32_t f = 0; f < m->face_count && vl && uv; f++) {
            if (u.fsel[f]) continue;
            uint32_t s = m->face_start[f], n = m->face_size[f];
            if (n > cap) {
                uint32_t* nv = realloc(vl, sizeof *nv * n);
                float (*nu)[2] = realloc(uv, sizeof *nu * n);
                if (nv) vl = nv;
                if (nu) uv = nu;
                if (!nv || !nu) break;
                cap = n;
            }
            uint32_t cnt = 0;
            bool touched = false;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t v = m->loops[s + i], g = u.group[v];
                uint32_t o = g != MT_NONE ? gv[g] : tb_vert_copy_once(&b, v);
                touched |= g != MT_NONE;
                if (cnt && vl[cnt - 1] == o) continue;
                vl[cnt] = o;
                uv[cnt][0] = m->uv ? m->uv[s + i][0] : 0.0f;
                uv[cnt][1] = m->uv ? m->uv[s + i][1] : 0.0f;
                cnt++;
            }
            while (cnt > 1 && vl[cnt - 1] == vl[0]) cnt--;
            if (cnt < 3) continue;
            if (!touched) tb_face_copy(&b, f);
            else tb_face(&b, f, vl, (const float(*)[2])uv, cnt);
        }
        free(vl), free(uv);
    }
    tb_finish(&b, m);
    have_b = false;
done:
    if (have_b) tb_abort(&b);
    free(A), free(bb), free(cen), free(cn), free(stamp), free(gv), free(mstart), free(mem);
    ub_free(&u);
    return made;
}

bool mesh_bevel_measure(const Mesh* m, float* width, int* segments) {
    Ub u;
    if (!ub_analyze(&u, m)) return false;
    // from every strip quad on a rail (an edge along the strip beside an unselected face), across the strip through
    // the quads to the other rail: the width is the distance between the two rails, the segments the quads crossed
    double wsum = 0.0, ssum = 0.0;
    uint32_t wn = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!strip_quad(&u, f)) continue;
        for (uint32_t la = (uint32_t)(1 - u.lab[f]); la < 4; la += 2) {
            uint32_t s0 = m->face_start[f];
            uint32_t g0 = across(&u, s0 + la);
            if (g0 != MT_NONE && u.fsel[g0]) continue; // not a rail
            vec3 a0 = m->co[m->loops[s0 + la]], a1 = m->co[m->loops[s0 + (la + 1) % 4]];
            uint32_t cur = f, lo = (la + 2) % 4;
            int count = 1;
            bool rail = false;
            for (int guard = 0; guard < 100000; guard++) {
                uint32_t sc = m->face_start[cur];
                uint32_t h = across(&u, sc + lo);
                if (h == MT_NONE || !u.fsel[h]) {
                    rail = true;
                    break;
                }
                if (!strip_quad(&u, h)) break; // ends on a corner patch
                uint32_t r = mt_lradial(&u.t, sc + lo);
                uint32_t li = r - m->face_start[h];
                cur = h;
                lo = (li + 2) % 4;
                count++;
            }
            if (!rail) continue;
            uint32_t sc = m->face_start[cur];
            vec3 b0 = m->co[m->loops[sc + lo]], b1 = m->co[m->loops[sc + (lo + 1) % 4]];
            vec3 bm = mo_mid(b0, b1), q;
            mo_closest_to_line(bm, a0, a1, &q);
            wsum += mo_dist(bm, q);
            ssum += count;
            wn++;
        }
    }
    ub_free(&u);
    if (!wn) return false;
    if (width) *width = (float)(wsum / wn);
    if (segments) *segments = (int)lround(ssum / wn);
    return true;
}

uint32_t mesh_rebevel(Mesh* m, const BevelParams* p) {
    float w = 0.0f;
    int seg = 0;
    if (!mesh_bevel_measure(m, &w, &seg)) return 0;
    BevelParams q = *p;
    if (q.offset <= 0.0f) {
        q.offset_type = BEVEL_WIDTH;
        q.offset = w;
    }
    if (q.segments <= 0) q.segments = seg > 0 ? seg : 1;
    q.vertices = false;
    if (!mesh_unbevel(m)) return 0;
    return mesh_bevel(m, &q);
}
