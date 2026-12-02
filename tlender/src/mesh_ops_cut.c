// Cutting faces (mesh_ops.h): Loop Cut, ring Connect, Edge / Vertex Slide, Knife, Bisect and Connect Vertex Path.
// They share one mechanism: cut points (existing vertices, points on edges, points inside faces) and per face the
// paths of cut points that split it (a path joins two points of its boundary through points inside it; a closed path
// inside the face makes an inner face). Faces keep their attributes and get their UVs interpolated at the new corners;
// the halves of a split edge keep its flags.
#include "mesh_ops.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_ops_util.h"
#include "mesh_select.h"
#include "mesh_topo.h"

void loopcut_params_default(LoopCutParams* p) {
    memset(p, 0, sizeof *p);
    p->cuts = 1;
    p->smoothness = 0.0f;
    p->slide = 0.0f;
}

// ---------------------------------------------------------------------------
// Cut sets
// ---------------------------------------------------------------------------

typedef enum CutKind { CUT_VERT = 0, CUT_EDGE, CUT_FACE } CutKind;

typedef struct CutPt {
    int kind;      // CutKind
    uint32_t idx;  // vertex, edge or face
    float t;       // on an edge: from edges[idx][0]
    vec3 co;
    uint32_t out;  // output vertex (when built)
} CutPt;

typedef struct CutPath {
    uint32_t face;
    uint32_t start, count; // into CutSet.seq
    bool closed;           // a loop inside the face
} CutPath;

typedef struct CutSet {
    const Mesh* m;
    const MeshTopo* t;
    CutPt* pts;
    uint32_t npts, cap;
    uint32_t* seq; // point ids of the paths
    uint32_t nseq, seqcap;
    CutPath* paths;
    uint32_t npaths, pathcap;
} CutSet;

static void cs_free(CutSet* cs) {
    free(cs->pts);
    free(cs->seq);
    free(cs->paths);
    memset(cs, 0, sizeof *cs);
}

static bool cs_grow(void** p, uint32_t* cap, uint32_t need, size_t elem) {
    if (need <= *cap) return true;
    uint32_t c = *cap ? *cap * 2 : 64;
    while (c < need) c *= 2;
    void* q = realloc(*p, c * elem);
    if (!q) return false;
    *p = q;
    *cap = c;
    return true;
}

// The cut point at vertex v, on edge e at t (from edges[e][0]; ends become the vertices), or inside face f.
static uint32_t cs_vert(CutSet* cs, uint32_t v) {
    for (uint32_t i = 0; i < cs->npts; i++)
        if (cs->pts[i].kind == CUT_VERT && cs->pts[i].idx == v) return i;
    if (!cs_grow((void**)&cs->pts, &cs->cap, cs->npts + 1, sizeof *cs->pts)) return MT_NONE;
    CutPt* p = &cs->pts[cs->npts];
    p->kind = CUT_VERT;
    p->idx = v;
    p->t = 0.0f;
    p->co = cs->m->co[v];
    p->out = MT_NONE;
    return cs->npts++;
}

static uint32_t cs_edge(CutSet* cs, uint32_t e, float t) {
    const Mesh* m = cs->m;
    const float snap = 1e-4f;
    if (t <= snap) return cs_vert(cs, m->edges[e][0]);
    if (t >= 1.0f - snap) return cs_vert(cs, m->edges[e][1]);
    for (uint32_t i = 0; i < cs->npts; i++)
        if (cs->pts[i].kind == CUT_EDGE && cs->pts[i].idx == e && fabsf(cs->pts[i].t - t) < snap) return i;
    if (!cs_grow((void**)&cs->pts, &cs->cap, cs->npts + 1, sizeof *cs->pts)) return MT_NONE;
    CutPt* p = &cs->pts[cs->npts];
    p->kind = CUT_EDGE;
    p->idx = e;
    p->t = t;
    p->co = mo_lerp(m->co[m->edges[e][0]], m->co[m->edges[e][1]], t);
    p->out = MT_NONE;
    return cs->npts++;
}

static uint32_t cs_face(CutSet* cs, uint32_t f, vec3 co) {
    for (uint32_t i = 0; i < cs->npts; i++)
        if (cs->pts[i].kind == CUT_FACE && cs->pts[i].idx == f && mo_dist(cs->pts[i].co, co) < 1e-5f) return i;
    if (!cs_grow((void**)&cs->pts, &cs->cap, cs->npts + 1, sizeof *cs->pts)) return MT_NONE;
    CutPt* p = &cs->pts[cs->npts];
    p->kind = CUT_FACE;
    p->idx = f;
    p->t = 0.0f;
    p->co = co;
    p->out = MT_NONE;
    return cs->npts++;
}

// A path of points across face f (two boundary points with face-interior points between, or a closed interior loop).
static bool cs_path(CutSet* cs, uint32_t f, const uint32_t* pts, uint32_t n, bool closed) {
    if (n < 2) return false;
    for (uint32_t i = 0; i < n; i++)
        if (pts[i] == MT_NONE) return false;
    if (!cs_grow((void**)&cs->seq, &cs->seqcap, cs->nseq + n, sizeof *cs->seq)) return false;
    if (!cs_grow((void**)&cs->paths, &cs->pathcap, cs->npaths + 1, sizeof *cs->paths)) return false;
    memcpy(cs->seq + cs->nseq, pts, sizeof *pts * n);
    CutPath* p = &cs->paths[cs->npaths++];
    p->face = f;
    p->start = cs->nseq;
    p->count = n;
    p->closed = closed;
    cs->nseq += n;
    return true;
}

// Is point i on face f's boundary (a corner or on one of its edges)?
static bool cs_on_face(const CutSet* cs, uint32_t i, uint32_t f) {
    const Mesh* m = cs->m;
    const CutPt* p = &cs->pts[i];
    uint32_t s = m->face_start[f], n = m->face_size[f];
    if (p->kind == CUT_VERT) {
        for (uint32_t k = 0; k < n; k++)
            if (m->loops[s + k] == p->idx) return true;
        return false;
    }
    if (p->kind == CUT_EDGE) {
        for (uint32_t k = 0; k < n; k++)
            if (cs->t->le[s + k] == p->idx) return true;
        return false;
    }
    return false;
}

typedef struct Poly {
    uint32_t* v; // output vertices
    uint32_t n;
} Poly;

// The polygon list of one face, split by its paths.
static bool polys_split(Poly** polys, uint32_t* npolys, uint32_t* cap, const uint32_t* path, uint32_t plen) {
    uint32_t a = path[0], b = path[plen - 1];
    if (a == b) return false;
    for (uint32_t q = 0; q < *npolys; q++) {
        Poly* pl = &(*polys)[q];
        int ia = -1, ib = -1;
        for (uint32_t k = 0; k < pl->n; k++) {
            if (pl->v[k] == a) ia = (int)k;
            if (pl->v[k] == b) ib = (int)k;
        }
        if (ia < 0 || ib < 0) continue;
        uint32_t n = pl->n;
        bool adjacent = ((uint32_t)(ia + 1) % n == (uint32_t)ib) || ((uint32_t)(ib + 1) % n == (uint32_t)ia);
        if (adjacent && plen == 2) return false; // already an edge
        uint32_t inner = plen - 2;
        // A: ia .. ib along the polygon, then the path back (interior reversed)
        uint32_t na = ((uint32_t)(ib - ia + (int)n) % n) + 1 + inner;
        uint32_t nb = ((uint32_t)(ia - ib + (int)n) % n) + 1 + inner;
        uint32_t* va = malloc(sizeof *va * na);
        uint32_t* vb = malloc(sizeof *vb * nb);
        if (!va || !vb || !cs_grow((void**)polys, cap, *npolys + 1, sizeof **polys)) {
            free(va);
            free(vb);
            return false;
        }
        pl = &(*polys)[q];
        uint32_t k = 0;
        for (uint32_t i = (uint32_t)ia;; i = (i + 1) % n) {
            va[k++] = pl->v[i];
            if (i == (uint32_t)ib) break;
        }
        for (uint32_t i = 0; i < inner; i++) va[k++] = path[plen - 2 - i];
        k = 0;
        for (uint32_t i = (uint32_t)ib;; i = (i + 1) % n) {
            vb[k++] = pl->v[i];
            if (i == (uint32_t)ia) break;
        }
        for (uint32_t i = 0; i < inner; i++) vb[k++] = path[1 + i];
        free(pl->v);
        pl->v = va;
        pl->n = na;
        Poly* nw = &(*polys)[(*npolys)++];
        nw->v = vb;
        nw->n = nb;
        return true;
    }
    return false;
}

// Builds the new mesh: every vertex copied, the cut points made, each face with its edge points inserted and split by
// its paths. Selection: the cut points (and paths' interior) selected when select_cut, the rest kept or cleared.
static uint32_t cs_apply(CutSet* cs, Mesh* m, bool select_cut, bool keep_selection) {
    const MeshTopo* t = cs->t;
    TopoBuild b;
    if (!tb_begin(&b, m)) return 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        uint32_t nv = tb_vert_copy_once(&b, v);
        b.out.vsel[nv] = keep_selection && m->vsel[v];
    }
    // only the points some path goes through are made (crossings found but not used leave the edges alone)
    uint8_t* used = calloc(cs->npts + 1, 1);
    if (!used) {
        tb_abort(&b);
        return 0;
    }
    for (uint32_t q = 0; q < cs->npaths; q++)
        for (uint32_t i = 0; i < cs->paths[q].count; i++) used[cs->seq[cs->paths[q].start + i]] = 1;
    for (uint32_t i = 0; i < cs->npts; i++) {
        CutPt* p = &cs->pts[i];
        if (p->kind != CUT_VERT && !used[i]) {
            p->kind = CUT_VERT + 3; // dropped
            p->out = MT_NONE;
            continue;
        }
        if (p->kind == CUT_VERT) {
            p->out = b.copy_of[p->idx];
        } else if (p->kind == CUT_EDGE) {
            uint32_t sv[2] = { m->edges[p->idx][0], m->edges[p->idx][1] };
            float w[2] = { 1.0f - p->t, p->t };
            p->out = tb_vert_new(&b, p->co, sv, w, 2);
        } else {
            uint32_t f = p->idx, s = m->face_start[f], n = m->face_size[f];
            float* w = malloc(sizeof *w * n);
            if (w) {
                mesh_face_interp_weights(m, f, p->co, w);
                p->out = tb_vert_new(&b, p->co, m->loops + s, w, n);
                free(w);
            } else {
                p->out = tb_vert_new(&b, p->co, m->loops + s, NULL, 1);
            }
        }
        if (select_cut && used[i]) b.out.vsel[p->out] = true;
    }
    // edge points of each edge, sorted by t
    uint32_t* estart = calloc(m->edge_count + 1, sizeof *estart);
    uint32_t* elist = malloc(sizeof *elist * (cs->npts + 1));
    if (!estart || !elist) {
        free(estart);
        free(elist);
        tb_abort(&b);
        return 0;
    }
    for (uint32_t i = 0; i < cs->npts; i++)
        if (cs->pts[i].kind == CUT_EDGE) estart[cs->pts[i].idx + 1]++;
    for (uint32_t e = 0; e < m->edge_count; e++) estart[e + 1] += estart[e];
    {
        uint32_t* at = malloc(sizeof *at * (m->edge_count + 1));
        if (!at) {
            free(estart);
            free(elist);
            tb_abort(&b);
            return 0;
        }
        memcpy(at, estart, sizeof *at * (m->edge_count + 1));
        for (uint32_t i = 0; i < cs->npts; i++)
            if (cs->pts[i].kind == CUT_EDGE) elist[at[cs->pts[i].idx]++] = i;
        free(at);
        for (uint32_t e = 0; e < m->edge_count; e++) // insertion sort (few points per edge)
            for (uint32_t i = estart[e] + 1; i < estart[e + 1]; i++)
                for (uint32_t j = i; j > estart[e] && cs->pts[elist[j]].t < cs->pts[elist[j - 1]].t; j--) {
                    uint32_t tmp = elist[j];
                    elist[j] = elist[j - 1];
                    elist[j - 1] = tmp;
                }
    }
    // paths per face
    uint32_t* pstart = calloc(m->face_count + 1, sizeof *pstart);
    uint32_t* plist = malloc(sizeof *plist * (cs->npaths + 1));
    if (!pstart || !plist) {
        free(estart);
        free(elist);
        free(pstart);
        free(plist);
        tb_abort(&b);
        return 0;
    }
    for (uint32_t i = 0; i < cs->npaths; i++) pstart[cs->paths[i].face + 1]++;
    for (uint32_t f = 0; f < m->face_count; f++) pstart[f + 1] += pstart[f];
    {
        uint32_t* at = malloc(sizeof *at * (m->face_count + 1));
        if (at) {
            memcpy(at, pstart, sizeof *at * (m->face_count + 1));
            for (uint32_t i = 0; i < cs->npaths; i++) plist[at[cs->paths[i].face]++] = i;
            free(at);
        }
    }
    uint32_t made = 0;
    Poly* polys = NULL;
    uint32_t polycap = 0;
    uint32_t* pathbuf = NULL;
    uint32_t pathcap = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        bool touched = pstart[f + 1] > pstart[f];
        for (uint32_t k = 0; k < n && !touched; k++) touched = estart[t->le[s + k] + 1] > estart[t->le[s + k]];
        if (!touched) {
            tb_face_copy(&b, f);
            continue;
        }
        // boundary with the edge points
        uint32_t total = n;
        for (uint32_t k = 0; k < n; k++) total += estart[t->le[s + k] + 1] - estart[t->le[s + k]];
        uint32_t npolys = 1;
        if (!cs_grow((void**)&polys, &polycap, 1, sizeof *polys)) break;
        polys[0].v = malloc(sizeof(uint32_t) * total);
        polys[0].n = 0;
        if (!polys[0].v) break;
        for (uint32_t k = 0; k < n; k++) {
            uint32_t v = m->loops[s + k], e = t->le[s + k];
            polys[0].v[polys[0].n++] = b.copy_of[v];
            uint32_t c = estart[e + 1] - estart[e];
            bool fwd = m->edges[e][0] == v;
            for (uint32_t j = 0; j < c; j++) {
                uint32_t pi = elist[fwd ? estart[e] + j : estart[e + 1] - 1 - j];
                polys[0].v[polys[0].n++] = cs->pts[pi].out;
            }
            // the halves of the edge keep its data
            uint32_t prev = b.copy_of[v];
            for (uint32_t j = 0; j < c; j++) {
                uint32_t pi = elist[fwd ? estart[e] + j : estart[e + 1] - 1 - j];
                tb_edge_from(&b, prev, cs->pts[pi].out, e);
                prev = cs->pts[pi].out;
            }
            if (c) tb_edge_from(&b, prev, b.copy_of[m->loops[s + (k + 1) % n]], e);
        }
        // split by the open paths first, then the closed loops (bridged to the boundary)
        for (uint32_t q = pstart[f]; q < pstart[f + 1]; q++) {
            const CutPath* cp = &cs->paths[plist[q]];
            if (cp->closed) continue;
            if (!cs_grow((void**)&pathbuf, &pathcap, cp->count, sizeof *pathbuf)) continue;
            for (uint32_t i = 0; i < cp->count; i++) pathbuf[i] = cs->pts[cs->seq[cp->start + i]].out;
            if (polys_split(&polys, &npolys, &polycap, pathbuf, cp->count)) made++;
        }
        for (uint32_t q = pstart[f]; q < pstart[f + 1]; q++) {
            const CutPath* cp = &cs->paths[plist[q]];
            if (!cp->closed || cp->count < 3) continue;
            // the polygon holding the loop (its first point's position, by the nearest corner)
            vec3 c0 = cs->pts[cs->seq[cp->start]].co;
            uint32_t best_poly = 0, best_k = 0;
            float best = 1e30f;
            for (uint32_t pq = 0; pq < npolys; pq++)
                for (uint32_t k = 0; k < polys[pq].n; k++) {
                    float d = mo_dist(b.out.co[polys[pq].v[k]], c0);
                    if (d < best) {
                        best = d;
                        best_poly = pq;
                        best_k = k;
                    }
                }
            Poly* pl = &polys[best_poly];
            uint32_t o1 = pl->v[best_k], o2 = pl->v[(best_k + pl->n / 2) % pl->n];
            // the loop point nearest o2
            uint32_t m2 = 0;
            float d2 = 1e30f;
            for (uint32_t i = 0; i < cp->count; i++) {
                float d = mo_dist(cs->pts[cs->seq[cp->start + i]].co, b.out.co[o2]);
                if (d < d2) {
                    d2 = d;
                    m2 = i;
                }
            }
            if (m2 == 0) m2 = cp->count / 2;
            // path o1 -> L0 .. Lm2 -> o2, then Lm2 .. L(count-1) L0 inside the half that holds them
            uint32_t need = cp->count + 3;
            if (!cs_grow((void**)&pathbuf, &pathcap, need, sizeof *pathbuf)) continue;
            uint32_t k = 0;
            pathbuf[k++] = o1;
            for (uint32_t i = 0; i <= m2; i++) pathbuf[k++] = cs->pts[cs->seq[cp->start + i]].out;
            pathbuf[k++] = o2;
            if (!polys_split(&polys, &npolys, &polycap, pathbuf, k)) continue;
            k = 0;
            for (uint32_t i = m2; i < cp->count; i++) pathbuf[k++] = cs->pts[cs->seq[cp->start + i]].out;
            pathbuf[k++] = cs->pts[cs->seq[cp->start]].out;
            if (polys_split(&polys, &npolys, &polycap, pathbuf, k)) made++;
        }
        for (uint32_t pq = 0; pq < npolys; pq++) {
            Poly* pl = &polys[pq];
            if (pl->n >= 3) {
                float (*uv)[2] = malloc(sizeof *uv * pl->n);
                if (uv) {
                    for (uint32_t i = 0; i < pl->n; i++) {
                        uint32_t ov = pl->v[i];
                        // a corner kept from this face keeps its own UV
                        uint32_t src = b.src_of[ov];
                        bool found = false;
                        if (src != MT_NONE && m->uv)
                            for (uint32_t k2 = 0; k2 < n && !found; k2++)
                                if (m->loops[s + k2] == src) {
                                    uv[i][0] = m->uv[s + k2][0];
                                    uv[i][1] = m->uv[s + k2][1];
                                    found = true;
                                }
                        if (!found) mesh_face_uv_at(m, f, b.out.co[ov], uv[i]);
                    }
                }
                tb_face(&b, f, pl->v, (const float(*)[2])uv, pl->n);
                free(uv);
            }
            free(pl->v);
            pl->v = NULL;
        }
    }
    free(polys);
    free(pathbuf);
    free(estart);
    free(elist);
    free(pstart);
    free(plist);
    free(used);
    tb_finish(&b, m);
    return made;
}

// ---------------------------------------------------------------------------
// Loop cut, ring connect
// ---------------------------------------------------------------------------

uint32_t mesh_loopcut_ring(const Mesh* m, uint32_t edge, uint8_t* ring) {
    if (edge >= m->edge_count) return 0;
    memset(ring, 0, m->edge_count);
    return mesh_walk_edge_ring(m, edge, ring);
}

// The cut parameters of `cuts` evenly spaced cuts, with smoothness bending them along the vertex normals.
static vec3 cut_point(const Mesh* m, const vec3* vno, uint32_t e, float t, float smooth) {
    vec3 a = m->co[m->edges[e][0]], b = m->co[m->edges[e][1]];
    vec3 p = mo_lerp(a, b, t);
    if (smooth == 0.0f || !vno) return p;
    // a cubic through a and b whose tangents lie in the planes normal to the vertex normals (subdivide's smooth)
    vec3 d = v3_sub(b, a);
    float len = v3_len(d);
    vec3 ta = v3_sub(d, v3_scale(vno[m->edges[e][0]], v3_dot(d, vno[m->edges[e][0]])));
    vec3 tb = v3_sub(d, v3_scale(vno[m->edges[e][1]], v3_dot(d, vno[m->edges[e][1]])));
    mo_normalize(&ta);
    mo_normalize(&tb);
    ta = v3_scale(ta, len);
    tb = v3_scale(tb, len);
    float t2 = t * t, t3 = t2 * t;
    vec3 h = v3_add(v3_add(v3_scale(a, 2 * t3 - 3 * t2 + 1), v3_scale(ta, t3 - 2 * t2 + t)),
                    v3_add(v3_scale(b, -2 * t3 + 3 * t2), v3_scale(tb, t3 - t2)));
    return mo_lerp(p, h, smooth);
}

// Cuts the quads whose two opposite edges are both marked (ring), `cuts` times, joining the cut points.
static uint32_t cut_quads(Mesh* m, const uint8_t* ring, int cuts, float smooth, bool* made_any) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    vec3* vno = NULL;
    if (smooth != 0.0f) {
        vno = malloc(sizeof *vno * (m->vert_count + 1));
        if (vno) mesh_vertex_normals(m, vno);
    }
    CutSet cs = { m, &t };
    // points on every ring edge, from edges[e][0]
    uint32_t* epts = malloc(sizeof *epts * (size_t)(m->edge_count + 1) * (size_t)cuts);
    if (!epts) {
        free(vno);
        mesh_topo_free(&t);
        return 0;
    }
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (!ring[e]) continue;
        for (int k = 0; k < cuts; k++) {
            float tt = (float)(k + 1) / (float)(cuts + 1);
            uint32_t pi = cs_edge(&cs, e, tt);
            if (pi != MT_NONE) cs.pts[pi].co = cut_point(m, vno, e, tt, smooth);
            epts[(size_t)e * cuts + k] = pi;
        }
    }
    uint32_t quads = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (m->face_size[f] != 4) continue;
        uint32_t s = m->face_start[f];
        for (int pair = 0; pair < 2; pair++) {
            uint32_t e0 = t.le[s + pair], e1 = t.le[s + pair + 2];
            if (!ring[e0] || !ring[e1]) continue;
            // e0 runs corner pair -> pair+1, e1 runs pair+2 -> pair+3; point k from corner pair joins point k from
            // corner pair+3 (the side edge pair+3 -> pair)
            uint32_t c0 = m->loops[s + pair], c3 = m->loops[s + (pair + 3) % 4];
            for (int k = 0; k < cuts; k++) {
                int k0 = m->edges[e0][0] == c0 ? k : cuts - 1 - k;
                int k1 = m->edges[e1][0] == c3 ? k : cuts - 1 - k;
                uint32_t path[2] = { epts[(size_t)e0 * cuts + k0], epts[(size_t)e1 * cuts + k1] };
                cs_path(&cs, f, path, 2, false);
            }
            quads++;
            break; // a quad is cut along one direction only
        }
    }
    free(epts);
    free(vno);
    uint32_t r = 0;
    if (cs.npts) {
        r = cs_apply(&cs, m, true, false);
        *made_any = true;
    }
    cs_free(&cs);
    mesh_topo_free(&t);
    (void)quads;
    return r;
}

uint32_t mesh_loopcut(Mesh* m, const LoopCutParams* p) {
    if (p->edge >= m->edge_count || p->cuts < 1) return 0;
    uint8_t* ring = calloc(m->edge_count + 1, 1);
    if (!ring) return 0;
    uint32_t n = mesh_loopcut_ring(m, p->edge, ring);
    if (!n) {
        free(ring);
        return 0;
    }
    bool any = false;
    uint32_t r = cut_quads(m, ring, p->cuts, p->smoothness, &any);
    free(ring);
    if (!any) return 0;
    if (p->cuts == 1 && p->slide != 0.0f) {
        SlideParams sp = { p->slide, p->even, p->flip, true };
        mesh_edge_slide(m, &sp);
    }
    return r ? r : n;
}

uint32_t mesh_ring_connect(Mesh* m, int cuts) {
    uint8_t* sel = mesh_selected_edges_mask(m);
    if (!sel || cuts < 1) {
        free(sel);
        return 0;
    }
    bool any = false;
    uint32_t r = cut_quads(m, sel, cuts, 0.0f, &any);
    free(sel);
    return r;
}

// ---------------------------------------------------------------------------
// Edge and vertex slide
// ---------------------------------------------------------------------------

// The two sides of each selected vertex on a selected edge loop (side[k][v]: the edge across the faces of side k, the
// first unselected one at v; MT_NONE: none). Side 0 is the faces left of the first edge of each chain (in index
// order), so a positive factor moves that way; fside is freed here.
static bool slide_sides(const Mesh* m, const MeshTopo* tp, const uint8_t* esel, uint32_t* side[2]) {
    const MeshTopo* t = tp;
    uint32_t V = m->vert_count;
    for (uint32_t v = 0; v < V; v++) side[0][v] = side[1][v] = MT_NONE;
    // orient the loops: walk each chain of selected edges, giving each corner of a face on one side "side 0"
    uint8_t* fside = malloc(m->face_count + 1);
    if (!fside) return false;
    memset(fside, 0xff, m->face_count + 1);
    // a face next to a selected edge: side 0 if it runs the edge from edges[e][0] to [1] in the chain direction
    uint8_t* edone = calloc(m->edge_count + 1, 1);
    for (uint32_t e0 = 0; e0 < m->edge_count && edone; e0++) {
        if (!esel[e0] || edone[e0]) continue;
        // walk the chain through vertices with exactly two selected edges, keeping the direction
        for (int dir = 0; dir < 2; dir++) {
            uint32_t e = e0, a = dir == 0 ? m->edges[e0][0] : m->edges[e0][1];
            while (e != MT_NONE && (!edone[e] || e == e0)) {
                uint32_t b2 = mt_eother(t, e, a);
                if (!edone[e]) {
                    edone[e] = 1;
                    for (uint32_t k = 0; k < mt_ecount(t, e); k++) {
                        uint32_t l = mt_eloop(t, e, k);
                        bool runs_ab = mt_lv(t, l) == a; // the face runs a -> b
                        uint8_t sd = (uint8_t)((runs_ab ? 0 : 1) ^ dir);
                        if (fside[t->lf[l]] == 0xff) fside[t->lf[l]] = sd;
                    }
                }
                // next selected edge at b2
                uint32_t nx = MT_NONE, cnt = 0;
                for (uint32_t i = t->vestart[b2]; i < t->vestart[b2 + 1]; i++) {
                    uint32_t e2 = t->vedges[i];
                    if (esel[e2] && e2 != e) {
                        nx = e2;
                        cnt++;
                    }
                }
                if (cnt != 1) break;
                a = b2;
                e = nx;
                if (e == e0) break;
            }
        }
    }
    free(edone);
    for (uint32_t v = 0; v < V; v++) {
        if (!m->vsel[v]) continue;
        bool on_loop = false;
        for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1] && !on_loop; i++) on_loop = esel[t->vedges[i]];
        if (!on_loop) continue;
        for (uint32_t i = t->vstart[v]; i < t->vstart[v + 1]; i++) {
            uint32_t l = t->vloops[i], f = t->lf[l];
            uint32_t ein = t->le[mt_lprev(t, l)], eout = t->le[l];
            uint32_t cand = MT_NONE;
            if (esel[ein] && !esel[eout]) cand = eout;
            else if (esel[eout] && !esel[ein]) cand = ein;
            if (cand == MT_NONE) continue;
            uint8_t sd = fside[f] == 0xff ? 0 : fside[f];
            if (side[sd][v] == MT_NONE) side[sd][v] = cand;
        }
    }
    free(fside);
    return true;
}

bool mesh_edge_slide_sides(const Mesh* m, uint32_t v, vec3* far0, bool* has0, vec3* far1, bool* has1) {
    *has0 = *has1 = false;
    if (v >= m->vert_count || !m->vsel[v]) return false;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return false;
    uint8_t* esel = mesh_selected_edges_mask(m);
    uint32_t* side[2] = { malloc(sizeof(uint32_t) * (m->vert_count + 1)), malloc(sizeof(uint32_t) * (m->vert_count + 1)) };
    if (esel && side[0] && side[1] && slide_sides(m, &t, esel, side)) {
        if (side[0][v] != MT_NONE) *far0 = m->co[mt_eother(&t, side[0][v], v)], *has0 = true;
        if (side[1][v] != MT_NONE) *far1 = m->co[mt_eother(&t, side[1][v], v)], *has1 = true;
    }
    free(side[0]);
    free(side[1]);
    free(esel);
    mesh_topo_free(&t);
    return *has0 || *has1;
}

uint32_t mesh_edge_slide(Mesh* m, const SlideParams* p) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* esel = mesh_selected_edges_mask(m);
    if (!esel) {
        mesh_topo_free(&t);
        return 0;
    }
    uint32_t V = m->vert_count;
    uint32_t* side[2];
    side[0] = malloc(sizeof(uint32_t) * (V + 1));
    side[1] = malloc(sizeof(uint32_t) * (V + 1));
    if (!side[0] || !side[1] || !slide_sides(m, &t, esel, side)) {
        free(side[0]);
        free(side[1]);
        free(esel);
        mesh_topo_free(&t);
        return 0;
    }
    float fac = p->factor;
    if (p->clamp) fac = clampf(fac, -1.0f, 1.0f);
    int use = fac >= 0.0f ? 0 : 1;
    float af = fabsf(fac);
    // even: every vertex moves the distance of the shortest side edge times the factor (Blender's reference vertex)
    float ref_len = 1e30f;
    if (p->even)
        for (uint32_t v = 0; v < V; v++)
            if (side[use][v] != MT_NONE) {
                float l = mo_dist(m->co[v], m->co[mt_eother(&t, side[use][v], v)]);
                if (l < ref_len) ref_len = l;
            }
    vec3* nco = malloc(sizeof *nco * (V + 1));
    uint32_t moved = 0;
    if (nco) {
        memcpy(nco, m->co, sizeof *nco * V);
        for (uint32_t v = 0; v < V; v++) {
            uint32_t e = side[use][v];
            if (e == MT_NONE) continue;
            vec3 far = m->co[mt_eother(&t, e, v)];
            vec3 d = v3_sub(far, m->co[v]);
            float len = v3_len(d);
            if (len < 1e-9f) continue;
            if (p->even) {
                float dist = p->flip ? len - (1.0f - af) * ref_len : af * ref_len;
                if (p->flip) dist = len - (len < ref_len ? len : ref_len) * (1.0f - af);
                nco[v] = mo_madd(m->co[v], d, clampf(dist / len, 0.0f, 1.0f));
            } else {
                nco[v] = mo_lerp(m->co[v], far, af);
            }
            moved++;
        }
        memcpy(m->co, nco, sizeof *nco * V);
        free(nco);
    }
    free(side[0]);
    free(side[1]);
    free(esel);
    mesh_topo_free(&t);
    if (moved) mesh_update_positions(m);
    return moved;
}

uint32_t mesh_vertex_slide(Mesh* m, uint32_t target, float factor) {
    if (target >= m->vert_count) return 0;
    uint32_t moved = 0;
    vec3 tc = m->co[target];
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        uint32_t v = a == target ? b : (b == target ? a : MT_NONE);
        if (v == MT_NONE || !m->vsel[v]) continue;
        m->co[v] = mo_lerp(m->co[v], tc, clampf(factor, -1.0f, 1.0f));
        moved++;
    }
    if (moved) mesh_update_positions(m);
    return moved;
}

// ---------------------------------------------------------------------------
// Plane cuts: knife segments, bisect, connect path
// ---------------------------------------------------------------------------

// The crossings of the plane (co, no) with face f's boundary: cut points in boundary order (vertices on the plane
// once). Returns how many.
static uint32_t face_plane_crossings(CutSet* cs, uint32_t f, vec3 co, vec3 no, float eps, uint32_t* out, uint32_t cap) {
    const Mesh* m = cs->m;
    uint32_t s = m->face_start[f], n = m->face_size[f], c = 0;
    for (uint32_t k = 0; k < n && c < cap; k++) {
        uint32_t va = m->loops[s + k], vb = m->loops[s + (k + 1) % n];
        float da = v3_dot(v3_sub(m->co[va], co), no), db = v3_dot(v3_sub(m->co[vb], co), no);
        if (fabsf(da) <= eps) {
            uint32_t pi = cs_vert(cs, va);
            if (pi != MT_NONE && (c == 0 || out[c - 1] != pi)) out[c++] = pi;
            continue;
        }
        if (fabsf(db) <= eps) continue;
        if ((da < 0.0f) != (db < 0.0f)) {
            uint32_t e = cs->t->le[s + k];
            float tt = da / (da - db);
            if (m->edges[e][0] != va) tt = 1.0f - tt;
            uint32_t pi = cs_edge(cs, e, tt);
            if (pi != MT_NONE) out[c++] = pi;
        }
    }
    if (c > 1 && out[c - 1] == out[0]) c--;
    return c;
}

// The face's boundary crossings paired along the plane line (sorted by position along dir): chords (0,1), (2,3)...
static uint32_t pair_crossings(CutSet* cs, uint32_t* x, uint32_t n, vec3 dir) {
    for (uint32_t i = 1; i < n; i++)
        for (uint32_t j = i; j > 0 && v3_dot(cs->pts[x[j]].co, dir) < v3_dot(cs->pts[x[j - 1]].co, dir); j--) {
            uint32_t tmp = x[j];
            x[j] = x[j - 1];
            x[j - 1] = tmp;
        }
    return n;
}

// Is cut point i (on face f's plane line) inside the knife's segment wedge?
typedef struct Wedge {
    vec3 a, b;      // segment ends (mesh space)
    vec3 eye;       // perspective: the eye; ortho: unused
    vec3 dir;       // ortho: view direction
    bool ortho;
    vec3 n;         // the cutting plane's normal
    vec3 s;         // along the segment, across the view
    float len;      // |b - a| along s
} Wedge;

static void wedge_init(Wedge* w, vec3 a, vec3 b, vec3 eye_or_dir, bool ortho) {
    w->a = a;
    w->b = b;
    w->ortho = ortho;
    if (ortho) {
        w->dir = eye_or_dir;
        mo_normalize(&w->dir);
    } else {
        w->eye = eye_or_dir;
        w->dir = v3_sub(a, eye_or_dir);
        mo_normalize(&w->dir);
    }
    vec3 ab = v3_sub(b, a);
    w->n = v3_cross(ab, w->dir);
    mo_normalize(&w->n);
    w->s = v3_cross(w->dir, w->n);
    mo_normalize(&w->s);
    w->len = v3_dot(ab, w->s);
}

// the position of p along the segment, 0 at a and 1 at b (perspective: by angle seen from the eye)
static float wedge_u(const Wedge* w, vec3 p) {
    if (w->ortho) return w->len != 0.0f ? v3_dot(v3_sub(p, w->a), w->s) / w->len : 0.0f;
    vec3 da = v3_sub(w->a, w->eye), db = v3_sub(w->b, w->eye), dp = v3_sub(p, w->eye);
    float tot = mo_angle(da, db), ang = mo_angle(da, dp);
    float side = v3_dot(v3_cross(da, dp), w->n);
    if (side < 0.0f) ang = -ang;
    return tot > 1e-9f ? ang / tot : 0.0f;
}

uint32_t mesh_knife_cut(Mesh* m, const KnifePoint* pts, int count, bool closed, vec3 view_dir, bool through) {
    // view_dir: the view direction in mesh space (orthographic cutting planes through each segment)
    if (count < 2 || !m->face_count) return 0;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    CutSet cs = { m, &t };
    int nseg = closed ? count : count - 1;
    // per segment and face: the chord pieces; collected as (face, p0, p1) and chained into paths afterwards
    typedef struct Piece {
        uint32_t f, p0, p1;
    } Piece;
    Piece* pieces = NULL;
    uint32_t npieces = 0, piecap = 0;
    uint32_t xbuf[64];
    // the point ids of the polyline vertices (snapped kinds)
    uint32_t* kp = malloc(sizeof *kp * (size_t)count);
    if (!kp) {
        mesh_topo_free(&t);
        return 0;
    }
    for (int i = 0; i < count; i++) {
        const KnifePoint* k = &pts[i];
        if (k->kind == KNIFE_HIT_VERT && k->index < m->vert_count) kp[i] = cs_vert(&cs, k->index);
        else if (k->kind == KNIFE_HIT_EDGE && k->index < m->edge_count) {
            vec3 a = m->co[m->edges[k->index][0]], b = m->co[m->edges[k->index][1]], q;
            float tt = clampf(mo_closest_to_line(k->co, a, b, &q), 0.0f, 1.0f);
            kp[i] = cs_edge(&cs, k->index, tt);
        } else if (k->index < m->face_count) {
            kp[i] = cs_face(&cs, k->index, k->co);
        } else {
            kp[i] = MT_NONE;
        }
    }
    for (int sgi = 0; sgi < nseg; sgi++) {
        int ia = sgi, ib = (sgi + 1) % count;
        if (kp[ia] == MT_NONE || kp[ib] == MT_NONE) continue;
        Wedge w;
        wedge_init(&w, cs.pts[kp[ia]].co, cs.pts[kp[ib]].co, view_dir, true);
        if (fabsf(w.len) < 1e-7f) continue;
        // faces the segment's ends lie in or on
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], n = m->face_size[f];
            // quick reject: the face's corners all on one side of the plane
            float dmin = 1e30f, dmax = -1e30f;
            for (uint32_t k = 0; k < n; k++) {
                float d = v3_dot(v3_sub(m->co[m->loops[s + k]], w.a), w.n);
                dmin = d < dmin ? d : dmin;
                dmax = d > dmax ? d : dmax;
            }
            if (dmin > 1e-6f || dmax < -1e-6f) continue;
            uint32_t nx = face_plane_crossings(&cs, f, w.a, w.n, 1e-6f, xbuf, 64);
            // the ends: inside this face (or on its boundary)
            bool a_here = (cs.pts[kp[ia]].kind == CUT_FACE && cs.pts[kp[ia]].idx == f) || cs_on_face(&cs, kp[ia], f);
            bool b_here = (cs.pts[kp[ib]].kind == CUT_FACE && cs.pts[kp[ib]].idx == f) || cs_on_face(&cs, kp[ib], f);
            uint32_t list[66], nl = 0;
            for (uint32_t k = 0; k < nx; k++) {
                float u = wedge_u(&w, cs.pts[xbuf[k]].co);
                if (u < -1e-5f || u > 1.0f + 1e-5f) continue;
                if (xbuf[k] == kp[ia] || xbuf[k] == kp[ib]) continue;
                list[nl++] = xbuf[k];
            }
            if (a_here) list[nl++] = kp[ia];
            if (b_here) list[nl++] = kp[ib];
            if (nl < 2) continue;
            pair_crossings(&cs, list, nl, w.s);
            // consecutive pairs along the line inside the face: chords where the face lies between them
            for (uint32_t k = 0; k + 1 < nl; k++) {
                vec3 mid = mo_mid(cs.pts[list[k]].co, cs.pts[list[k + 1]].co);
                // is the middle inside the face? (projected point in polygon)
                vec3 fn = mesh_face_normal(m, f);
                bool inside = false;
                for (uint32_t q = 0, r = n - 1; q < n; r = q++) {
                    vec3 pq = m->co[m->loops[s + q]], pr = m->co[m->loops[s + r]];
                    vec3 c1 = v3_cross(v3_sub(pq, pr), v3_sub(mid, pr));
                    (void)c1;
                    // ray-casting in the face plane along an in-plane axis
                    vec3 ax = fabsf(fn.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0);
                    vec3 u = v3_cross(fn, ax);
                    mo_normalize(&u);
                    vec3 vv = v3_cross(fn, u);
                    float qx = v3_dot(pq, u), qy = v3_dot(pq, vv), rx = v3_dot(pr, u), ry = v3_dot(pr, vv);
                    float mx = v3_dot(mid, u), my = v3_dot(mid, vv);
                    if ((qy > my) != (ry > my) && mx < (rx - qx) * (my - qy) / (ry - qy) + qx) inside = !inside;
                }
                if (!inside) continue;
                // a chord seen end-on (along the view: a face seen edge-on at the segment's end) cuts nothing
                if (fabsf(wedge_u(&w, cs.pts[list[k]].co) - wedge_u(&w, cs.pts[list[k + 1]].co)) < 1e-4f) continue;
                // only the visible side: the face must face the viewer
                if (!through && v3_dot(fn, view_dir) > -1e-4f) continue;
                if (!cs_grow((void**)&pieces, &piecap, npieces + 1, sizeof *pieces)) continue;
                pieces[npieces].f = f;
                pieces[npieces].p0 = list[k];
                pieces[npieces].p1 = list[k + 1];
                npieces++;
            }
        }
    }
    free(kp);
    // per face: chain the pieces sharing interior (face) points into paths
    uint8_t* used = calloc(npieces + 1, 1);
    uint32_t* chain = malloc(sizeof *chain * (npieces * 2 + 4));
    for (uint32_t i = 0; i < npieces && used && chain; i++) {
        if (used[i]) continue;
        used[i] = 1;
        uint32_t f = pieces[i].f, n = 0;
        chain[n++] = pieces[i].p0;
        chain[n++] = pieces[i].p1;
        // extend both ends through face-interior points
        for (int end = 0; end < 2; end++) {
            for (bool grew = true; grew;) {
                grew = false;
                uint32_t tip = end == 0 ? chain[n - 1] : chain[0];
                if (cs.pts[tip].kind != CUT_FACE) break;
                for (uint32_t j = 0; j < npieces; j++) {
                    if (used[j] || pieces[j].f != f) continue;
                    uint32_t nxt = MT_NONE;
                    if (pieces[j].p0 == tip) nxt = pieces[j].p1;
                    else if (pieces[j].p1 == tip) nxt = pieces[j].p0;
                    if (nxt == MT_NONE) continue;
                    used[j] = 1;
                    if (end == 0) {
                        chain[n++] = nxt;
                    } else {
                        memmove(chain + 1, chain, sizeof *chain * n);
                        chain[0] = nxt;
                        n++;
                    }
                    grew = true;
                    break;
                }
            }
        }
        bool closed_loop = n > 3 && chain[0] == chain[n - 1];
        if (closed_loop) {
            cs_path(&cs, f, chain, n - 1, true);
        } else if (cs.pts[chain[0]].kind != CUT_FACE && cs.pts[chain[n - 1]].kind != CUT_FACE) {
            cs_path(&cs, f, chain, n, false);
        }
    }
    free(used);
    free(chain);
    free(pieces);
    uint32_t r = 0;
    if (cs.npaths) {
        // the knife leaves the cut selected
        mesh_select_all(m, false);
        r = cs_apply(&cs, m, true, false);
    }
    cs_free(&cs);
    mesh_topo_free(&t);
    return r;
}

uint32_t mesh_bisect(Mesh* m, const BisectParams* p) {
    vec3 no = p->no;
    if (mo_normalize(&no) < 1e-9f || !m->face_count) return 0;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* fsel = mesh_selected_faces_mask(m);
    if (!fsel) {
        mesh_topo_free(&t);
        return 0;
    }
    float eps = p->threshold > 0.0f ? p->threshold : 1e-4f;
    CutSet cs = { m, &t };
    uint32_t xbuf[64];
    vec3 axis = fabsf(no.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0);
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!fsel[f]) continue;
        uint32_t nx = face_plane_crossings(&cs, f, p->co, no, eps, xbuf, 64);
        if (nx < 2) continue;
        vec3 fn = mesh_face_normal(m, f);
        vec3 dir = v3_cross(no, fn);
        if (mo_normalize(&dir) < 1e-6f) dir = v3_cross(no, axis);
        pair_crossings(&cs, xbuf, nx, dir);
        for (uint32_t k = 0; k + 1 < nx; k += 2) {
            uint32_t path[2] = { xbuf[k], xbuf[k + 1] };
            cs_path(&cs, f, path, 2, false);
        }
    }
    uint32_t r = 0;
    if (cs.npaths || cs.npts) r = cs_apply(&cs, m, true, true);
    cs_free(&cs);
    mesh_topo_free(&t);
    free(fsel);
    // the cut loop becomes the selection; clear a side and fill
    uint32_t V = m->vert_count;
    uint8_t* on = calloc(V + 1, 1);
    if (!on) return r;
    for (uint32_t v = 0; v < V; v++) on[v] = fabsf(v3_dot(v3_sub(m->co[v], p->co), no)) <= eps;
    if (p->clear_inner || p->clear_outer) {
        bool* remove = calloc(m->face_count + 1, sizeof *remove);
        uint8_t* fsel2 = mesh_selected_faces_mask(m);
        if (remove && fsel2) {
            for (uint32_t f = 0; f < m->face_count; f++) {
                if (!fsel2[f]) continue;
                uint32_t s = m->face_start[f], n = m->face_size[f];
                float side = 0.0f;
                for (uint32_t k = 0; k < n; k++) {
                    float d = v3_dot(v3_sub(m->co[m->loops[s + k]], p->co), no);
                    if (fabsf(d) > eps) side += d;
                }
                if ((side < 0.0f && p->clear_inner) || (side > 0.0f && p->clear_outer)) remove[f] = true;
            }
            // remove those faces (vertices no face keeps are dropped)
            mesh_select_all(m, false);
            for (uint32_t f = 0; f < m->face_count; f++)
                if (remove[f]) mesh_select_face(m, f, true);
            // keep the cut vertices: they stay with the faces on the other side
            uint32_t s0 = 0;
            for (uint32_t f = 0; f < m->face_count; f++) s0 += remove[f];
            if (s0) {
                // delete only faces: vertices on the cut stay used by the kept faces
                TopoBuild b;
                if (tb_begin(&b, m)) {
                    for (uint32_t f = 0; f < m->face_count; f++)
                        if (!remove[f]) tb_face_copy(&b, f);
                    tb_finish(&b, m);
                }
            }
        }
        free(remove);
        free(fsel2);
        free(on);
        V = m->vert_count;
        on = calloc(V + 1, 1);
        if (!on) return r;
        for (uint32_t v = 0; v < V; v++) on[v] = fabsf(v3_dot(v3_sub(m->co[v], p->co), no)) <= eps;
    }
    mesh_select_all(m, false);
    for (uint32_t v = 0; v < V; v++) m->vsel[v] = on[v];
    free(on);
    if (p->fill) mesh_fill(m);
    m->overlay_dirty = true;
    return r ? r : 1;
}

uint32_t mesh_connect_vert_path(Mesh* m, const uint32_t* order, uint32_t n) {
    uint32_t* list = NULL;
    if (!order) {
        list = malloc(sizeof *list * (m->vert_count + 1));
        if (!list) return 0;
        n = 0;
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (m->vsel[v]) list[n++] = v;
        order = list;
    }
    if (n < 2) {
        free(list);
        return 0;
    }
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) {
        free(list);
        return 0;
    }
    CutSet cs = { m, &t };
    vec3* vno = malloc(sizeof *vno * (m->vert_count + 1));
    if (vno) mesh_vertex_normals(m, vno);
    uint32_t xbuf[64];
    // Walking the plane visits every face for a pair: with all of a big mesh selected (A, then J) that was hours. The
    // walks stop after CONNECT_MAX_WALKS pairs (Blender's operator refuses anything but a selection path); the faces
    // visited are only those crossing the plane inside the segment (no cut points made off it). Found by the UI fuzz.
    enum { CONNECT_MAX_WALKS = 512 };
    uint32_t walks = 0;
    for (uint32_t i = 0; i + 1 < n; i++) {
        uint32_t va = order[i], vb = order[i + 1];
        // a face holding both: split it directly
        uint32_t shared = MT_NONE;
        for (uint32_t q = t.vstart[va]; q < t.vstart[va + 1] && shared == MT_NONE; q++) {
            uint32_t f = t.lf[t.vloops[q]];
            if (mesh_topo_face_loop(&t, f, vb) != MT_NONE) shared = f;
        }
        uint32_t pa = cs_vert(&cs, va), pb = cs_vert(&cs, vb);
        if (shared != MT_NONE) {
            uint32_t path[2] = { pa, pb };
            cs_path(&cs, shared, path, 2, false);
            continue;
        }
        // otherwise walk the faces between along the plane through both vertices and their mean normal
        vec3 a = m->co[va], b = m->co[vb];
        vec3 nn = vno ? v3_add(vno[va], vno[vb]) : v3(0, 0, 1);
        vec3 ab = v3_sub(b, a);
        vec3 pn = v3_cross(ab, nn);
        if (mo_normalize(&pn) < 1e-9f) continue;
        if (walks++ >= CONNECT_MAX_WALKS) continue;
        vec3 sdir = ab;
        mo_normalize(&sdir);
        float len = v3_dot(ab, sdir);
        for (uint32_t f = 0; f < m->face_count; f++) {
            float dmin = INFINITY, dmax = -INFINITY, umin = INFINITY, umax = -INFINITY;
            for (uint32_t k = 0; k < m->face_size[f]; k++) {
                vec3 d = v3_sub(m->co[m->loops[m->face_start[f] + k]], a);
                float sd = v3_dot(d, pn), su = v3_dot(d, sdir);
                dmin = fminf(dmin, sd), dmax = fmaxf(dmax, sd);
                umin = fminf(umin, su), umax = fmaxf(umax, su);
            }
            if (dmin > 1e-6f || dmax < -1e-6f || umax < -1e-5f * len || umin > len * (1.0f + 1e-5f)) continue;
            uint32_t nx = face_plane_crossings(&cs, f, a, pn, 1e-6f, xbuf, 64);
            if (nx < 2) continue;
            uint32_t keep[64], nk = 0;
            for (uint32_t k = 0; k < nx; k++) {
                float u = v3_dot(v3_sub(cs.pts[xbuf[k]].co, a), sdir) / len;
                if (u >= -1e-5f && u <= 1.0f + 1e-5f) keep[nk++] = xbuf[k];
            }
            if (nk < 2) continue;
            // only faces on the near side (facing like the vertices' normals)
            if (v3_dot(mesh_face_normal(m, f), nn) <= 0.0f) continue;
            pair_crossings(&cs, keep, nk, sdir);
            for (uint32_t k = 0; k + 1 < nk; k += 2) {
                uint32_t path[2] = { keep[k], keep[k + 1] };
                cs_path(&cs, f, path, 2, false);
            }
        }
    }
    free(vno);
    uint32_t r = 0;
    if (cs.npaths) r = cs_apply(&cs, m, true, true);
    cs_free(&cs);
    mesh_topo_free(&t);
    free(list);
    return r;
}

// Offset Edge Loop Cut (Blender's offset_edge_loops + the slide): every face along the selected edges gets a cut from
// the edge beside the first vertex of each run of selected edges to the edge beside its last one, `factor` along those
// rail edges from the loop; faces touching the loop only at a vertex get a cut around it (not at an open loop's ends
// unless cap_endpoint). The new loops become the selection.
uint32_t mesh_offset_edge_loops(Mesh* m, float factor, bool cap_endpoint) {
    if (!m->face_count) return 0;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint32_t E = m->edge_count, V = m->vert_count;
    uint8_t* tag = calloc(E + 1, 1);
    uint32_t* ntag = calloc(V + 1, sizeof *ntag);
    uint32_t* nun = calloc(V + 1, sizeof *nun);
    if (!tag || !ntag || !nun) {
        free(tag), free(ntag), free(nun);
        mesh_topo_free(&t);
        return 0;
    }
    for (uint32_t e = 0; e < E; e++) {
        tag[e] = m->vsel[m->edges[e][0]] && m->vsel[m->edges[e][1]];
        for (int k = 0; k < 2; k++) (tag[e] ? ntag : nun)[m->edges[e][k]]++;
    }
    float f = factor < 0.001f ? 0.001f : (factor > 0.999f ? 0.999f : factor);
    CutSet cs = { m, &t };
    // the point on edge e at `f` from its end v
#define RAIL_PT(e, v) cs_edge(&cs, (e), m->edges[(e)][0] == (v) ? f : 1.0f - f)
    for (uint32_t fc = 0; fc < m->face_count; fc++) {
        uint32_t s = m->face_start[fc], n = m->face_size[fc];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t eprev = t.le[s + (i + n - 1) % n], ecur = t.le[s + i], v = m->loops[s + i];
            if (!tag[eprev] && tag[ecur]) { // a run of loop edges starts at corner i
                uint32_t j = i, steps = 0;
                while (tag[t.le[s + j]] && steps < n) j = (j + 1) % n, steps++;
                uint32_t eafter = t.le[s + j];
                if (steps >= n || eafter == eprev) continue;
                uint32_t path[2] = { RAIL_PT(eprev, v), RAIL_PT(eafter, m->loops[s + j]) };
                cs_path(&cs, fc, path, 2, false);
            } else if (!tag[eprev] && !tag[ecur] && ntag[v] && nun[v] && n != 3 && (cap_endpoint || ntag[v] != 1)) {
                uint32_t path[2] = { RAIL_PT(eprev, v), RAIL_PT(ecur, v) }; // a cap around a loop vertex
                cs_path(&cs, fc, path, 2, false);
            }
        }
    }
#undef RAIL_PT
    uint32_t r = cs.npaths ? cs_apply(&cs, m, true, false) : 0;
    cs_free(&cs);
    mesh_topo_free(&t);
    free(tag), free(ntag), free(nun);
    return r;
}

// ---------------------------------------------------------------------------
// Multi-Cut and the inserted edge loop (MR-C)
// ---------------------------------------------------------------------------

// The cut point of a knife point (a vertex, a point on an edge at its projection, a point inside face f).
static uint32_t mc_point(CutSet* cs, const KnifePoint* p) {
    const Mesh* m = cs->m;
    if (p->kind == KNIFE_HIT_VERT) return p->index < m->vert_count ? cs_vert(cs, p->index) : MT_NONE;
    if (p->kind == KNIFE_HIT_EDGE) {
        if (p->index >= m->edge_count) return MT_NONE;
        vec3 pr;
        float t = mo_closest_to_line(p->co, m->co[m->edges[p->index][0]], m->co[m->edges[p->index][1]], &pr);
        return cs_edge(cs, p->index, t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t));
    }
    return p->index < m->face_count ? cs_face(cs, p->index, p->co) : MT_NONE;
}

// Do the two cut points lie on one edge of face f (neighbor corners, a corner and a point of its edge, one edge)?
static bool mc_same_edge(const CutSet* cs, uint32_t a, uint32_t b, uint32_t f) {
    const Mesh* m = cs->m;
    const CutPt *pa = &cs->pts[a], *pb = &cs->pts[b];
    uint32_t s = m->face_start[f], n = m->face_size[f];
    for (uint32_t k = 0; k < n; k++) {
        uint32_t e = cs->t->le[s + k], v0 = m->loops[s + k], v1 = m->loops[s + (k + 1) % n];
        bool ia = (pa->kind == CUT_VERT && (pa->idx == v0 || pa->idx == v1)) || (pa->kind == CUT_EDGE && pa->idx == e);
        bool ib = (pb->kind == CUT_VERT && (pb->idx == v0 || pb->idx == v1)) || (pb->kind == CUT_EDGE && pb->idx == e);
        if (ia && ib) return true;
    }
    return false;
}

uint32_t mesh_multicut(Mesh* m, const KnifePoint* pts, int count, vec3 view_dir) {
    if (count < 2 || !m->face_count) return 0;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    CutSet cs = { m, &t };
    bool direct = true;
    for (int i = 0; i + 1 < count && direct;) {
        const KnifePoint* a = &pts[i];
        uint32_t pa = a->kind == KNIFE_HIT_FACE ? MT_NONE : mc_point(&cs, a);
        if (pa == MT_NONE) {
            direct = false;
            break;
        }
        // the faces around the first point: one holding the next boundary point (with face points of it between)
        uint32_t faces[64], nf = 0;
        if (cs.pts[pa].kind == CUT_VERT) {
            uint32_t v = cs.pts[pa].idx;
            for (uint32_t q = t.vstart[v]; q < t.vstart[v + 1] && nf < 64; q++) faces[nf++] = t.lf[t.vloops[q]];
        } else {
            uint32_t e = cs.pts[pa].idx;
            for (uint32_t k = 0; k < mt_ecount(&t, e) && nf < 64; k++) faces[nf++] = t.lf[mt_eloop(&t, e, k)];
        }
        bool found = false, skip = false;
        for (uint32_t q = 0; q < nf && !found; q++) {
            uint32_t f = faces[q];
            int j = i + 1;
            while (j < count && pts[j].kind == KNIFE_HIT_FACE && pts[j].index == f) j++;
            if (j >= count || pts[j].kind == KNIFE_HIT_FACE) continue;
            uint32_t pb = mc_point(&cs, &pts[j]);
            if (pb == MT_NONE || pb == pa || !cs_on_face(&cs, pb, f)) continue;
            if (j == i + 1 && mc_same_edge(&cs, pa, pb, f)) { // along an edge: nothing to cut, go on from there
                skip = true;
                i = j;
                found = true;
                break;
            }
            uint32_t path[66], np = 0;
            path[np++] = pa;
            for (int k = i + 1; k < j && np < 65; k++) path[np++] = cs_face(&cs, f, pts[k].co);
            path[np++] = pb;
            if (!cs_path(&cs, f, path, np, false)) continue;
            i = j;
            found = true;
        }
        (void)skip;
        if (!found) direct = false;
    }
    uint32_t r = 0;
    if (direct && cs.npaths) r = cs_apply(&cs, m, true, false);
    cs_free(&cs);
    mesh_topo_free(&t);
    if (!direct) r = mesh_knife_cut(m, pts, count, false, view_dir, false); // across faces it doesn't share: the Knife
    return r;
}

// The quad ring of edge e0 walked both ways keeping a side: each step is a quad with the edge in, the end `from` of it
// the cut is measured from, the opposite edge and its matching end. Stops at a non-quad, a border or back at e0.
typedef struct RingStep {
    uint32_t f, e_in, a_in, e_out, a_out;
} RingStep;

static uint32_t ring_steps(const Mesh* m, const MeshTopo* t, uint32_t e0, uint32_t a0, RingStep** out) {
    *out = NULL;
    if (e0 >= m->edge_count || (m->edges[e0][0] != a0 && m->edges[e0][1] != a0)) return 0;
    uint8_t* seen = calloc(m->face_count + 1, 1);
    uint32_t cap = 64, n = 0;
    RingStep* st = malloc(sizeof *st * cap);
    if (!seen || !st) {
        free(seen), free(st);
        return 0;
    }
    uint32_t ways = mt_ecount(t, e0) < 2 ? mt_ecount(t, e0) : 2;
    for (uint32_t k = 0; k < ways; k++) {
        uint32_t e = e0, a = a0, l = mt_eloop(t, e0, k);
        for (;;) {
            uint32_t f = t->lf[l];
            if (seen[f] || m->face_size[f] != 4) break;
            seen[f] = 1;
            uint32_t l2 = mt_lnext(t, mt_lnext(t, l)), e2 = t->le[l2];
            // the end of the opposite edge next to `a` (the quad's side edge joins them)
            uint32_t a2 = a == mt_lv(t, l) ? mt_lv(t, mt_lnext(t, l2)) : mt_lv(t, l2);
            if (n == cap) {
                RingStep* ns = realloc(st, sizeof *st * cap * 2);
                if (!ns) break;
                st = ns, cap *= 2;
            }
            st[n++] = (RingStep){ f, e, a, e2, a2 };
            if (e2 == e0 || mt_ecount(t, e2) != 2) break;
            uint32_t r = mt_lradial(t, l2);
            if (r == MT_NONE) break;
            l = r, e = e2, a = a2;
        }
    }
    free(seen);
    *out = st;
    return n;
}

static float loop_t(const Mesh* m, uint32_t e, uint32_t from, float t) {
    t = t < 0.001f ? 0.001f : (t > 0.999f ? 0.999f : t);
    return m->edges[e][0] == from ? t : 1.0f - t;
}

uint32_t mesh_insert_loop(Mesh* m, uint32_t edge, uint32_t from, float t) {
    if (!m->face_count || edge >= m->edge_count) return 0;
    MeshTopo tp;
    if (!mesh_topo_build(&tp, m)) return 0;
    RingStep* st;
    uint32_t n = ring_steps(m, &tp, edge, from, &st), r = 0;
    CutSet cs = { m, &tp };
    for (uint32_t i = 0; i < n; i++) {
        uint32_t path[2] = { cs_edge(&cs, st[i].e_in, loop_t(m, st[i].e_in, st[i].a_in, t)),
                             cs_edge(&cs, st[i].e_out, loop_t(m, st[i].e_out, st[i].a_out, t)) };
        cs_path(&cs, st[i].f, path, 2, false);
    }
    if (cs.npaths) r = cs_apply(&cs, m, true, false);
    cs_free(&cs);
    free(st);
    mesh_topo_free(&tp);
    return r;
}

uint32_t mesh_insert_loop_preview(const Mesh* m, const struct MeshTopo* topo, uint32_t edge, uint32_t from, float t,
                                  vec3 (*seg)[2], uint32_t cap) {
    MeshTopo own;
    const MeshTopo* tp = topo;
    if (!tp) {
        if (!mesh_topo_build(&own, m)) return 0;
        tp = &own;
    }
    RingStep* st;
    uint32_t n = ring_steps(m, tp, edge, from, &st), k = 0;
    for (uint32_t i = 0; i < n && k < cap; i++) {
        const uint32_t* ea = m->edges[st[i].e_in];
        const uint32_t* eb = m->edges[st[i].e_out];
        seg[k][0] = mo_lerp(m->co[ea[0]], m->co[ea[1]], loop_t(m, st[i].e_in, st[i].a_in, t));
        seg[k][1] = mo_lerp(m->co[eb[0]], m->co[eb[1]], loop_t(m, st[i].e_out, st[i].a_out, t));
        k++;
    }
    free(st);
    if (tp == &own) mesh_topo_free(&own);
    return k;
}

// ---------------------------------------------------------------------------
// Connect (Maya / 3ds Max)
// ---------------------------------------------------------------------------

void connect_params_default(ConnectParams* p) {
    p->segments = 1;
    p->slide = 0.0f;
    p->pinch = 0.0f;
    p->mode = CONNECT_AUTO;
    p->active_edge = MT_NONE;
}

// The corner of face f whose edge (corner -> next) is e, MT_NONE.
static uint32_t face_corner_of_edge(const Mesh* m, const MeshTopo* t, uint32_t f, uint32_t e) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    for (uint32_t i = 0; i < n; i++)
        if (t->le[s + i] == e) return i;
    return MT_NONE;
}

// The two selected edges of face f to connect (corners ci and cj): entered through edge `ein` (a quad: its opposite
// edge, when selected), or the face's only two selected edges that don't touch, or (quads, no ein, allow_any) the first
// selected opposite pair.
static bool connect_face_edges(const Mesh* m, const MeshTopo* t, const uint8_t* esel, uint32_t f, uint32_t ein,
                               bool allow_any, uint32_t* ci, uint32_t* cj) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    if (ein != MT_NONE && n == 4) {
        uint32_t i = face_corner_of_edge(m, t, f, ein);
        if (i == MT_NONE || !esel[t->le[s + (i + 2) % 4]]) return false;
        *ci = i, *cj = (i + 2) % 4;
        return true;
    }
    uint32_t c[3], k = 0;
    for (uint32_t i = 0; i < n; i++)
        if (esel[t->le[s + i]]) {
            if (k == 2) {
                k = 3;
                break;
            }
            c[k++] = i;
        }
    if (k == 2 && (c[0] + 1) % n != c[1] && (c[1] + 1) % n != c[0]) {
        if (ein != MT_NONE && t->le[s + c[0]] != ein && t->le[s + c[1]] != ein) return false;
        *ci = c[0], *cj = c[1];
        return true;
    }
    if (n == 4 && allow_any && ein == MT_NONE)
        for (uint32_t i = 0; i < 2; i++)
            if (esel[t->le[s + i]] && esel[t->le[s + i + 2]]) {
                *ci = i, *cj = i + 2;
                return true;
            }
    return false;
}

uint32_t mesh_connect(Mesh* m, const ConnectParams* p) {
    if (!m->face_count) return 0;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* esel = mesh_selected_edges_mask(m);
    uint32_t* ori = esel ? malloc(sizeof *ori * (m->edge_count + 1)) : NULL;
    uint32_t* queue = ori ? malloc(sizeof *queue * (m->face_count + 1) * 2) : NULL;
    uint8_t* done = queue ? calloc(m->face_count + 1, 1) : NULL;
    if (!done) {
        free(esel), free(ori), free(queue), free(done);
        mesh_topo_free(&t);
        return 0;
    }
    CutSet cs = { m, &t };
    int segs = p->segments < 1 ? 1 : (p->segments > 64 ? 64 : p->segments);
    float pinch = p->pinch < -0.9f ? -0.9f : (p->pinch > 1.0f ? 1.0f : p->pinch); // -1 would stack the cuts
    for (uint32_t e = 0; e < m->edge_count; e++) ori[e] = MT_NONE;
    bool edge_mode = false;
    // seeds in order: the active edge's faces, faces with exactly two such edges, any quad with an opposite pair
    for (int pass = 0; pass < 3 && p->mode != CONNECT_VERTS && !(pass > 0 && edge_mode); pass++) {
        uint32_t nseed = pass == 0 ? (p->active_edge < m->edge_count && esel[p->active_edge] ? mt_ecount(&t, p->active_edge) : 0)
                                   : m->face_count;
        for (uint32_t si = 0; si < nseed; si++) {
            uint32_t f0 = pass == 0 ? t.lf[mt_eloop(&t, p->active_edge, si)] : si;
            uint32_t ein0 = pass == 0 ? p->active_edge : MT_NONE, ci, cj;
            if (done[f0] || !connect_face_edges(m, &t, esel, f0, ein0, pass == 2, &ci, &cj)) continue;
            uint32_t qh = 0, qt = 0;
            queue[qt++] = f0, queue[qt++] = ein0;
            done[f0] = 1;
            while (qh < qt) {
                uint32_t f = queue[qh++], ein = queue[qh++], s = m->face_start[f], n = m->face_size[f];
                if (!connect_face_edges(m, &t, esel, f, ein, f == f0 && pass == 2, &ci, &cj)) continue;
                edge_mode = true;
                uint32_t e1 = t.le[s + ci], e2 = t.le[s + cj];
                // along e1 from corner ci matches along e2 from the corner after cj (the side joining them)
                uint32_t a1 = m->loops[s + ci], b1 = m->loops[s + (ci + 1) % n];
                uint32_t a2 = m->loops[s + (cj + 1) % n], b2 = m->loops[s + cj];
                if (ori[e1] == MT_NONE && ori[e2] == MT_NONE) ori[e1] = a1, ori[e2] = a2;
                else if (ori[e1] != MT_NONE) ori[e2] = ori[e1] == a1 ? a2 : b2;
                else ori[e1] = ori[e2] == a2 ? a1 : b1;
                bool from_a = ori[e1] == a1;
                for (int k = 1; k <= segs; k++) {
                    float tk = (float)k / (float)(segs + 1);
                    tk = 0.5f + (tk - 0.5f) * (1.0f + pinch);
                    tk += p->slide * 0.5f;
                    tk = tk < 0.02f ? 0.02f : (tk > 0.98f ? 0.98f : tk);
                    uint32_t s1 = from_a ? a1 : b1, s2 = from_a ? a2 : b2; // where t is measured from on each edge
                    uint32_t path[2] = { cs_edge(&cs, e1, m->edges[e1][0] == s1 ? tk : 1.0f - tk),
                                         cs_edge(&cs, e2, m->edges[e2][0] == s2 ? tk : 1.0f - tk) };
                    cs_path(&cs, f, path, 2, false);
                }
                for (int w = 0; w < 2; w++) { // on across the two edges
                    uint32_t e = w ? e2 : e1;
                    for (uint32_t q = 0; q < mt_ecount(&t, e); q++) {
                        uint32_t g = t.lf[mt_eloop(&t, e, q)];
                        if (!done[g]) done[g] = 1, queue[qt++] = g, queue[qt++] = e;
                    }
                }
            }
        }
    }
    if (!edge_mode && p->mode != CONNECT_EDGES) { // vertices: the selected corners that are not neighbors, in face order
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], n = m->face_size[f], c[64], k = 0;
            for (uint32_t i = 0; i < n && k < 64; i++)
                if (m->vsel[m->loops[s + i]]) c[k++] = i;
            if (k < 2 || k == n) continue;
            for (uint32_t i = 0; i < k; i++) {
                if (k == 2 && i == 1) break;
                uint32_t x = c[i], y = c[(i + 1) % k];
                if ((x + 1) % n == y || (y + 1) % n == x) continue;
                uint32_t path[2] = { cs_vert(&cs, m->loops[s + x]), cs_vert(&cs, m->loops[s + y]) };
                cs_path(&cs, f, path, 2, false);
            }
        }
    }
    uint32_t r = cs.npaths ? cs_apply(&cs, m, true, false) : 0;
    cs_free(&cs);
    free(esel), free(ori), free(queue), free(done);
    mesh_topo_free(&t);
    return r;
}
