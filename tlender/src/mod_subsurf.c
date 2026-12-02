// Subdivision Surface: Catmull-Clark as Blender's OpenSubdiv setup does it. Creases become sharpness crease^2 * 10
// (10 = infinitely sharp), decreasing by 1 per level (Uniform creasing), boundaries infinitely sharp (Boundary Smooth
// "All": corners smoothed along the boundary; "Keep Corners": a boundary vertex of one face stays). With Use Limit
// Surface (Blender's default) every vertex of the last level goes to its limit position (the exact Catmull-Clark
// limit masks, after extra levels while a crease is still fractionally sharp): the points Blender evaluates on the
// limit surface. Each level is built from the previous one without hashing: the children of edge e are 2e and 2e+1,
// the face's inner edges follow the loops, the quads follow the corners.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod_mesh.h"
#include "mod_ops.h"
#include "platform.h"

#define SHARP_INF 10.0f

typedef struct SdLevel {
    uint32_t nv, nf, nl, ne;
    vec3* P;
    uint32_t *fstart, *fsize, *loops, *ledge; // ledge[l]: the edge from loops[l] to the next corner
    uint32_t (*edges)[2];
    float* sharp;                             // per edge
    uint8_t* eflag;                           // per edge: seam / sharp shading flags carried to the children
    float (*uv)[2];                           // per loop
    uint16_t* fmat;
    uint8_t* fflag;
    float** w;                                // per group, per vertex
    int ng;
} SdLevel;

static void lv_free(SdLevel* L) {
    free(L->P);
    free(L->fstart);
    free(L->fsize);
    free(L->loops);
    free(L->ledge);
    free(L->edges);
    free(L->sharp);
    free(L->eflag);
    free(L->uv);
    free(L->fmat);
    free(L->fflag);
    for (int g = 0; g < L->ng && L->w; g++) free(L->w[g]);
    free(L->w);
    memset(L, 0, sizeof *L);
}

// Level 0 from the mesh
static bool lv_from_mesh(SdLevel* L, const Mesh* m, const SubsurfSettings* ss, bool keep_groups) {
    memset(L, 0, sizeof *L);
    L->nv = m->vert_count;
    L->nf = m->face_count;
    L->nl = m->loop_count;
    L->ne = m->edge_count;
    L->P = malloc(sizeof *L->P * (L->nv ? L->nv : 1));
    L->fstart = malloc(sizeof *L->fstart * (L->nf ? L->nf : 1));
    L->fsize = malloc(sizeof *L->fsize * (L->nf ? L->nf : 1));
    L->loops = malloc(sizeof *L->loops * (L->nl ? L->nl : 1));
    L->ledge = mesh_loop_edges(m);
    L->edges = malloc(sizeof *L->edges * (L->ne ? L->ne : 1));
    L->sharp = malloc(sizeof *L->sharp * (L->ne ? L->ne : 1));
    L->eflag = calloc(L->ne ? L->ne : 1, 1);
    L->uv = malloc(sizeof *L->uv * (L->nl ? L->nl : 1));
    L->fmat = malloc(sizeof *L->fmat * (L->nf ? L->nf : 1));
    L->fflag = malloc(L->nf ? L->nf : 1);
    if (!L->P || !L->fstart || !L->fsize || !L->loops || !L->ledge || !L->edges || !L->sharp || !L->eflag || !L->uv ||
        !L->fmat || !L->fflag)
        return false;
    memcpy(L->P, m->co, sizeof *L->P * L->nv);
    memcpy(L->fstart, m->face_start, sizeof *L->fstart * L->nf);
    memcpy(L->fsize, m->face_size, sizeof *L->fsize * L->nf);
    memcpy(L->loops, m->loops, sizeof *L->loops * L->nl);
    memcpy(L->edges, m->edges, sizeof *L->edges * L->ne);
    for (uint32_t e = 0; e < L->ne; e++) {
        float c = ss->creases ? mesh_edge_crease(m, e) : 0.0f;
        L->sharp[e] = c >= 1.0f ? SHARP_INF : c * c * 10.0f;
        L->eflag[e] = m->eflag ? m->eflag[e] : 0;
    }
    for (uint32_t l = 0; l < L->nl; l++) {
        L->uv[l][0] = m->uv ? m->uv[l][0] : 0.0f;
        L->uv[l][1] = m->uv ? m->uv[l][1] : 0.0f;
    }
    for (uint32_t f = 0; f < L->nf; f++) {
        L->fmat[f] = m->face_mat ? m->face_mat[f] : 0;
        L->fflag[f] = m->fflag ? m->fflag[f] : 0;
    }
    if (keep_groups && m->vgroup_count) {
        L->w = calloc((size_t)m->vgroup_count, sizeof *L->w);
        if (!L->w) return false;
        L->ng = m->vgroup_count;
        for (int g = 0; g < L->ng; g++) {
            L->w[g] = malloc(sizeof(float) * (L->nv ? L->nv : 1));
            if (!L->w[g]) return false;
            memcpy(L->w[g], m->vgroups[g].w, sizeof(float) * L->nv);
        }
    }
    return true;
}

// Per level: each loop's face, each edge's faces (count and the first two), each vertex's loops (CSR)
typedef struct SdTopo {
    uint32_t* lface;
    uint32_t (*ef)[2];
    uint32_t* efc;
    uint32_t* vstart; // [nv + 1]
    uint32_t* vloops;
    uint32_t* vedges_start; // [nv + 1]
    uint32_t* vedges;
} SdTopo;

static void topo_free(SdTopo* t) {
    free(t->lface);
    free(t->ef);
    free(t->efc);
    free(t->vstart);
    free(t->vloops);
    free(t->vedges_start);
    free(t->vedges);
    memset(t, 0, sizeof *t);
}

static bool topo_build(const SdLevel* L, SdTopo* t) {
    memset(t, 0, sizeof *t);
    t->lface = malloc(sizeof *t->lface * (L->nl ? L->nl : 1));
    t->ef = malloc(sizeof *t->ef * (L->ne ? L->ne : 1));
    t->efc = calloc(L->ne ? L->ne : 1, sizeof *t->efc);
    t->vstart = calloc((size_t)L->nv + 1, sizeof *t->vstart);
    t->vloops = malloc(sizeof *t->vloops * (L->nl ? L->nl : 1));
    t->vedges_start = calloc((size_t)L->nv + 1, sizeof *t->vedges_start);
    t->vedges = malloc(sizeof *t->vedges * (2 * (size_t)L->ne + 1));
    if (!t->lface || !t->ef || !t->efc || !t->vstart || !t->vloops || !t->vedges_start || !t->vedges) return false;
    for (uint32_t f = 0; f < L->nf; f++)
        for (uint32_t l = L->fstart[f]; l < L->fstart[f] + L->fsize[f]; l++) t->lface[l] = f;
    for (uint32_t l = 0; l < L->nl; l++) {
        uint32_t e = L->ledge[l];
        if (e >= L->ne) continue;
        if (t->efc[e] < 2) t->ef[e][t->efc[e]] = t->lface[l];
        t->efc[e]++;
        t->vstart[L->loops[l] + 1]++;
    }
    for (uint32_t v = 0; v < L->nv; v++) t->vstart[v + 1] += t->vstart[v];
    uint32_t* fill = malloc(sizeof *fill * (L->nv ? L->nv : 1));
    if (!fill) return false;
    memcpy(fill, t->vstart, sizeof *fill * L->nv);
    for (uint32_t l = 0; l < L->nl; l++) t->vloops[fill[L->loops[l]]++] = l;
    for (uint32_t e = 0; e < L->ne; e++) {
        t->vedges_start[L->edges[e][0] + 1]++;
        t->vedges_start[L->edges[e][1] + 1]++;
    }
    for (uint32_t v = 0; v < L->nv; v++) t->vedges_start[v + 1] += t->vedges_start[v];
    memcpy(fill, t->vedges_start, sizeof *fill * L->nv);
    for (uint32_t e = 0; e < L->ne; e++) {
        t->vedges[fill[L->edges[e][0]]++] = e;
        t->vedges[fill[L->edges[e][1]]++] = e;
    }
    free(fill);
    return true;
}

static inline bool edge_inf(const SdLevel* L, const SdTopo* t, uint32_t e) { return t->efc[e] != 2 || L->sharp[e] >= SHARP_INF; }
static inline float edge_s(const SdLevel* L, const SdTopo* t, uint32_t e) { return t->efc[e] != 2 ? SHARP_INF : L->sharp[e]; }
static inline uint32_t other_end(const SdLevel* L, uint32_t e, uint32_t v) { return L->edges[e][0] == v ? L->edges[e][1] : L->edges[e][0]; }

typedef struct SdJob {
    const SdLevel* L;
    const SdTopo* t;
    SdLevel* C;
    const SubsurfSettings* ss;
    vec3* F;
    int chunks;
} SdJob;

#define SD_CHUNK 8192

static void job_faces(void* arg, int c) {
    SdJob* j = arg;
    const SdLevel* L = j->L;
    uint32_t a = (uint32_t)c * SD_CHUNK, b = a + SD_CHUNK < L->nf ? a + SD_CHUNK : L->nf;
    for (uint32_t f = a; f < b; f++) {
        vec3 s = v3(0, 0, 0);
        for (uint32_t l = L->fstart[f]; l < L->fstart[f] + L->fsize[f]; l++) s = v3_add(s, L->P[L->loops[l]]);
        j->F[f] = v3_scale(s, 1.0f / (float)L->fsize[f]);
    }
}

static void job_edges(void* arg, int c) {
    SdJob* j = arg;
    const SdLevel* L = j->L;
    const SdTopo* t = j->t;
    uint32_t a = (uint32_t)c * SD_CHUNK, b = a + SD_CHUNK < L->ne ? a + SD_CHUNK : L->ne;
    for (uint32_t e = a; e < b; e++) {
        vec3 p0 = L->P[L->edges[e][0]], p1 = L->P[L->edges[e][1]];
        vec3 mid = v3_scale(v3_add(p0, p1), 0.5f);
        vec3 out = mid;
        float s = edge_s(L, t, e);
        if (!j->ss->simple && s < 1.0f) {
            vec3 smooth = v3_scale(v3_add(v3_add(p0, p1), v3_add(j->F[t->ef[e][0]], j->F[t->ef[e][1]])), 0.25f);
            out = s > 0.0f ? v3_add(v3_scale(smooth, 1.0f - s), v3_scale(mid, s)) : smooth;
        }
        j->C->P[L->nv + e] = out;
    }
}

// Catmull-Clark vertex point with OpenSubdiv's rules: Smooth (0 or 1 sharp edges), Crease (2), Corner (more); when
// the children's rule differs (semi-sharp edges reaching 0) the point blends both by the transitioning edges'
// average sharpness.
static vec3 vertex_point(const SdLevel* L, const SdTopo* t, const vec3* F, uint32_t v, const SubsurfSettings* ss) {
    vec3 p = L->P[v];
    if (ss->simple) return p;
    uint32_t e0 = t->vedges_start[v], e1 = t->vedges_start[v + 1];
    uint32_t n = e1 - e0;
    if (n == 0) return p;
    int k = 0, kc = 0, kinf = 0, tcount = 0;
    uint32_t pn[2] = { v, v }, cn[2] = { v, v };
    float tsum = 0.0f;
    for (uint32_t i = e0; i < e1; i++) {
        uint32_t e = t->vedges[i];
        float s = edge_s(L, t, e);
        if (s <= 0.0f) continue;
        if (k < 2) pn[k] = other_end(L, e, v);
        k++;
        if (s > 1.0f) {
            if (kc < 2) cn[kc] = other_end(L, e, v);
            kc++;
        } else {
            tsum += s;
            tcount++;
        }
        if (s >= SHARP_INF) kinf++;
    }
    uint32_t nfaces = t->vstart[v + 1] - t->vstart[v];
    bool keep_corner = ss->boundary == SUBSURF_BOUNDARY_KEEP_CORNERS && kinf >= 2 && nfaces == 1;
    int prule = keep_corner ? 2 : (k < 2 ? 0 : (k == 2 ? 1 : 2));
    int crule = keep_corner ? 2 : (kc < 2 ? 0 : (kc == 2 ? 1 : 2));
    vec3 smooth = p;
    if (prule == 0 || crule == 0) {
        vec3 Q = v3(0, 0, 0), R = v3(0, 0, 0);
        for (uint32_t i = t->vstart[v]; i < t->vstart[v + 1]; i++) Q = v3_add(Q, F[t->lface[t->vloops[i]]]);
        for (uint32_t i = e0; i < e1; i++) R = v3_add(R, v3_scale(v3_add(p, L->P[other_end(L, t->vedges[i], v)]), 0.5f));
        float fn = (float)n;
        if (nfaces)
            smooth = v3_scale(v3_add(v3_add(v3_scale(Q, 1.0f / (float)nfaces), v3_scale(R, 2.0f / fn)), v3_scale(p, fn - 3.0f)),
                              1.0f / fn);
    }
#define RULE(r, nb) ((r) == 0 ? smooth : ((r) == 1 ? v3_scale(v3_add(v3_add(L->P[(nb)[0]], L->P[(nb)[1]]), v3_scale(p, 6.0f)), 0.125f) : p))
    vec3 pp = RULE(prule, pn);
    if (prule == 0 || crule == prule) return pp;
    vec3 cp = RULE(crule, cn);
#undef RULE
    float frac = tcount ? tsum / (float)tcount : 0.0f;
    return v3_add(v3_scale(cp, 1.0f - frac), v3_scale(pp, frac));
}

static void job_verts(void* arg, int c) {
    SdJob* j = arg;
    const SdLevel* L = j->L;
    uint32_t a = (uint32_t)c * SD_CHUNK, b = a + SD_CHUNK < L->nv ? a + SD_CHUNK : L->nv;
    for (uint32_t v = a; v < b; v++) j->C->P[v] = vertex_point(L, j->t, j->F, v, j->ss);
}

// The children's topology, UVs and attributes from each loop of the parent
static void job_loops(void* arg, int c) {
    SdJob* j = arg;
    const SdLevel* L = j->L;
    const SdTopo* t = j->t;
    SdLevel* C = j->C;
    uint32_t a = (uint32_t)c * SD_CHUNK, b = a + SD_CHUNK < L->nl ? a + SD_CHUNK : L->nl;
    for (uint32_t l = a; l < b; l++) {
        uint32_t f = t->lface[l];
        uint32_t s = L->fstart[f], n = L->fsize[f];
        uint32_t ln = l + 1 < s + n ? l + 1 : s, lp = l > s ? l - 1 : s + n - 1;
        uint32_t v = L->loops[l], en = L->ledge[l], ep = L->ledge[lp];
        uint32_t cl = 4 * l;
        C->fstart[l] = cl;
        C->fsize[l] = 4;
        C->fmat[l] = L->fmat[f];
        C->fflag[l] = L->fflag[f];
        C->loops[cl + 0] = v;
        C->loops[cl + 1] = L->nv + en;
        C->loops[cl + 2] = L->nv + L->ne + f;
        C->loops[cl + 3] = L->nv + ep;
        C->ledge[cl + 0] = L->edges[en][0] == v ? 2 * en : 2 * en + 1;
        C->ledge[cl + 1] = 2 * L->ne + l;
        C->ledge[cl + 2] = 2 * L->ne + lp;
        C->ledge[cl + 3] = L->edges[ep][0] == v ? 2 * ep : 2 * ep + 1;
        // inner edge of this loop: from the edge point of en to the face point
        C->edges[2 * L->ne + l][0] = L->nv + en;
        C->edges[2 * L->ne + l][1] = L->nv + L->ne + f;
        C->sharp[2 * L->ne + l] = 0.0f;
        C->eflag[2 * L->ne + l] = 0;
        float fu = 0.0f, fv = 0.0f;
        for (uint32_t k = s; k < s + n; k++) fu += L->uv[k][0], fv += L->uv[k][1];
        fu /= (float)n;
        fv /= (float)n;
        C->uv[cl + 0][0] = L->uv[l][0];
        C->uv[cl + 0][1] = L->uv[l][1];
        C->uv[cl + 1][0] = 0.5f * (L->uv[l][0] + L->uv[ln][0]);
        C->uv[cl + 1][1] = 0.5f * (L->uv[l][1] + L->uv[ln][1]);
        C->uv[cl + 2][0] = fu;
        C->uv[cl + 2][1] = fv;
        C->uv[cl + 3][0] = 0.5f * (L->uv[lp][0] + L->uv[l][0]);
        C->uv[cl + 3][1] = 0.5f * (L->uv[lp][1] + L->uv[l][1]);
    }
}

static bool lv_subdivide(const SdLevel* L, SdLevel* C, const SubsurfSettings* ss) {
    memset(C, 0, sizeof *C);
    SdTopo t;
    if (!topo_build(L, &t)) {
        topo_free(&t);
        return false;
    }
    C->nv = L->nv + L->ne + L->nf;
    C->nf = L->nl;
    C->nl = 4 * L->nl;
    C->ne = 2 * L->ne + L->nl;
    C->P = malloc(sizeof *C->P * C->nv);
    C->fstart = malloc(sizeof *C->fstart * (C->nf ? C->nf : 1));
    C->fsize = malloc(sizeof *C->fsize * (C->nf ? C->nf : 1));
    C->loops = malloc(sizeof *C->loops * (C->nl ? C->nl : 1));
    C->ledge = malloc(sizeof *C->ledge * (C->nl ? C->nl : 1));
    C->edges = malloc(sizeof *C->edges * (C->ne ? C->ne : 1));
    C->sharp = malloc(sizeof *C->sharp * (C->ne ? C->ne : 1));
    C->eflag = malloc(C->ne ? C->ne : 1);
    C->uv = malloc(sizeof *C->uv * (C->nl ? C->nl : 1));
    C->fmat = malloc(sizeof *C->fmat * (C->nf ? C->nf : 1));
    C->fflag = malloc(C->nf ? C->nf : 1);
    vec3* F = malloc(sizeof *F * (L->nf ? L->nf : 1));
    bool ok = C->P && C->fstart && C->fsize && C->loops && C->ledge && C->edges && C->sharp && C->eflag && C->uv &&
              C->fmat && C->fflag && F;
    if (ok && L->ng) {
        C->w = calloc((size_t)L->ng, sizeof *C->w);
        ok = C->w != NULL;
        if (ok) C->ng = L->ng;
        for (int g = 0; ok && g < L->ng; g++) ok = (C->w[g] = malloc(sizeof(float) * C->nv)) != NULL;
    }
    if (!ok) {
        free(F);
        topo_free(&t);
        lv_free(C);
        return false;
    }
    SdJob j = { L, &t, C, ss, F, 0 };
    int fc = (int)((L->nf + SD_CHUNK - 1) / SD_CHUNK), ec = (int)((L->ne + SD_CHUNK - 1) / SD_CHUNK);
    int vc = (int)((L->nv + SD_CHUNK - 1) / SD_CHUNK), lc = (int)((L->nl + SD_CHUNK - 1) / SD_CHUNK);
    bool par = L->nl > 4 * SD_CHUNK;
    if (par) {
        tl_parallel_for(fc, job_faces, &j);
        tl_parallel_for(ec, job_edges, &j);
        tl_parallel_for(vc, job_verts, &j);
        tl_parallel_for(lc, job_loops, &j);
    } else {
        for (int c = 0; c < fc; c++) job_faces(&j, c);
        for (int c = 0; c < ec; c++) job_edges(&j, c);
        for (int c = 0; c < vc; c++) job_verts(&j, c);
        for (int c = 0; c < lc; c++) job_loops(&j, c);
    }
    for (uint32_t f = 0; f < L->nf; f++) C->P[L->nv + L->ne + f] = F[f];
    // Children of each edge: the halves keep a sharpness one less (infinitely sharp stays), and the flags
    for (uint32_t e = 0; e < L->ne; e++) {
        uint32_t a = L->edges[e][0], b = L->edges[e][1], ep = L->nv + e;
        C->edges[2 * e][0] = a;
        C->edges[2 * e][1] = ep;
        C->edges[2 * e + 1][0] = ep;
        C->edges[2 * e + 1][1] = b;
        float s = L->sharp[e];
        float cs = s >= SHARP_INF ? SHARP_INF : (s > 1.0f ? s - 1.0f : 0.0f);
        C->sharp[2 * e] = C->sharp[2 * e + 1] = cs;
        C->eflag[2 * e] = C->eflag[2 * e + 1] = L->eflag[e];
    }
    // Weights: linear (vertex, edge midpoints, face centers)
    for (int g = 0; g < L->ng; g++) {
        float* w = L->w[g];
        float* cw = C->w[g];
        memcpy(cw, w, sizeof(float) * L->nv);
        for (uint32_t e = 0; e < L->ne; e++) cw[L->nv + e] = 0.5f * (w[L->edges[e][0]] + w[L->edges[e][1]]);
        for (uint32_t f = 0; f < L->nf; f++) {
            float s = 0.0f;
            for (uint32_t l = L->fstart[f]; l < L->fstart[f] + L->fsize[f]; l++) s += w[L->loops[l]];
            cw[L->nv + L->ne + f] = s / (float)L->fsize[f];
        }
    }
    free(F);
    topo_free(&t);
    return true;
}

typedef struct LimitJob {
    const SdLevel* L;
    const SdTopo* t;
    const SubsurfSettings* ss;
    vec3* out;
    uint32_t count; // the vertices to place (the first ones)
    const vec3* ctrl; // the control points at the quality level (smooth boundary corners), NULL
} LimitJob;

static void job_limit(void* arg, int c) {
    LimitJob* j = arg;
    const SdLevel* L = j->L;
    const SdTopo* t = j->t;
    uint32_t a = (uint32_t)c * SD_CHUNK, b = a + SD_CHUNK < j->count ? a + SD_CHUNK : j->count;
    for (uint32_t v = a; v < b; v++) {
        vec3 p = L->P[v];
        uint32_t e0 = t->vedges_start[v], e1 = t->vedges_start[v + 1];
        int k = 0, kinf = 0;
        uint32_t nb[2] = { v, v };
        for (uint32_t i = e0; i < e1; i++) {
            uint32_t e = t->vedges[i];
            if (edge_s(L, t, e) > 0.0f) {
                if (k < 2) nb[k] = other_end(L, e, v);
                k++;
                if (edge_inf(L, t, e)) kinf++;
            }
        }
        uint32_t nfaces = t->vstart[v + 1] - t->vstart[v];
        bool corner = k > 2 || (j->ss->boundary == SUBSURF_BOUNDARY_KEEP_CORNERS && kinf >= 2 && nfaces == 1) || e1 == e0;
        if (j->ctrl && kinf == 2 && nfaces == 1 && k == 2 && j->ss->boundary == SUBSURF_BOUNDARY_ALL) {
            // A smooth boundary corner: OpenSubdiv's patch there (isolated to the quality level) puts it at that level's
            // control point, not at the limit (measured in Blender: 57/64 of the way after 3 levels)
            j->out[v] = j->ctrl[v];
        } else if (corner) {
            j->out[v] = p;
        } else if (k == 2) {
            j->out[v] = v3_scale(v3_add(v3_add(L->P[nb[0]], L->P[nb[1]]), v3_scale(p, 4.0f)), 1.0f / 6.0f);
        } else {
            // Smooth: (n^2 v + 4 sum(edge neighbors) + sum(diagonals)) / (n (n + 5)), over the quads around v
            float n = (float)nfaces;
            vec3 se = v3(0, 0, 0), sf = v3(0, 0, 0);
            for (uint32_t i = t->vstart[v]; i < t->vstart[v + 1]; i++) {
                uint32_t l = t->vloops[i], f = t->lface[l], s = L->fstart[f], m = L->fsize[f];
                uint32_t li = l - s;
                se = v3_add(se, L->P[L->loops[s + (li + 1) % m]]);
                sf = v3_add(sf, L->P[L->loops[s + (li + 2) % m]]);
            }
            j->out[v] = n > 0 ? v3_scale(v3_add(v3_add(v3_scale(p, n * n), v3_scale(se, 4.0f)), sf), 1.0f / (n * (n + 5.0f))) : p;
        }
    }
}

static bool any_fractional(const SdLevel* L) {
    for (uint32_t e = 0; e < L->ne; e++)
        if (L->sharp[e] > 0.0f && L->sharp[e] < SHARP_INF) return true;
    return false;
}

// The levels and the limit positions: a holds the last level (its P the control points), *final_p the limit
// positions when the settings ask for them (else NULL). False without memory.
static bool subsurf_levels(const Mesh* in, const SubsurfSettings* ss, int levels, bool keep_groups, SdLevel* out_a, vec3** out_p) {
    SdLevel a, b;
    *out_p = NULL;
    if (!lv_from_mesh(&a, in, ss, keep_groups)) {
        lv_free(&a);
        return false;
    }
    for (int i = 0; i < levels; i++) {
        if (!lv_subdivide(&a, &b, ss)) {
            lv_free(&a);
            return false;
        }
        lv_free(&a);
        a = b;
    }
    // The limit positions of the last level's vertices (they keep their indices through extra levels, needed while
    // a crease is still fractionally sharp)
    uint32_t count = a.nv;
    vec3* final_p = NULL;
    if (ss->limit_surface && !ss->simple) {
        SdLevel x = a, y;
        bool own_x = false;
        // Extra levels: while a crease is fractionally sharp, and up to the quality level (smooth boundary corners)
        // only a mesh with a smooth boundary corner (a vertex of one face, Boundary Smooth All) needs them
        bool corners = false;
        if (ss->boundary == SUBSURF_BOUNDARY_ALL) {
            uint32_t* nfv = calloc(in->vert_count ? in->vert_count : 1, sizeof *nfv);
            for (uint32_t l = 0; nfv && l < in->loop_count; l++) nfv[in->loops[l]]++;
            for (uint32_t v = 0; nfv && v < in->vert_count && !corners; v++) corners = nfv[v] == 1;
            if (!nfv) corners = true;
            free(nfv);
        }
        int want = corners && ss->quality > levels ? ss->quality - levels : 0;
        if (want > 3) want = 3;
        vec3* ctrl = NULL;
        for (int extra = 0; extra < 4 && (any_fractional(&x) || extra < want); extra++) {
            if (!lv_subdivide(&x, &y, ss)) break;
            if (own_x) lv_free(&x);
            x = y;
            own_x = true;
            if (extra + 1 == want) {
                ctrl = malloc(sizeof *ctrl * (count ? count : 1));
                if (ctrl) memcpy(ctrl, x.P, sizeof *ctrl * count);
            }
        }
        if (!want) {
            ctrl = malloc(sizeof *ctrl * (count ? count : 1));
            if (ctrl) memcpy(ctrl, a.P, sizeof *ctrl * count);
        }
        SdTopo t;
        final_p = malloc(sizeof *final_p * (count ? count : 1));
        if (final_p && topo_build(&x, &t)) {
            LimitJob j = { &x, &t, ss, final_p, count, ctrl };
            int chunks = (int)((count + SD_CHUNK - 1) / SD_CHUNK);
            if (count > 4 * SD_CHUNK) tl_parallel_for(chunks, job_limit, &j);
            else for (int c = 0; c < chunks; c++) job_limit(&j, c);
        } else {
            free(final_p);
            final_p = NULL;
        }
        topo_free(&t);
        if (own_x) lv_free(&x);
        free(ctrl);
    }
    *out_a = a;
    *out_p = final_p;
    return true;
}

bool mod_subsurf_positions(const Mesh* in, const vec3* co, const SubsurfSettings* ss, int levels, vec3* out, uint32_t count) {
    if (levels <= 0 || !in->face_count) return false;
    if (levels > 6) levels = 6;
    Mesh shell = *in; // read only: the same topology with other positions
    shell.co = (vec3*)co;
    SdLevel a;
    vec3* final_p;
    if (!subsurf_levels(&shell, ss, levels, false, &a, &final_p)) return false;
    bool ok = a.nv == count;
    if (ok) memcpy(out, final_p ? final_p : a.P, sizeof *out * count);
    free(final_p);
    lv_free(&a);
    return ok;
}

bool mod_subsurf(const Mesh* in, Mesh* out, const SubsurfSettings* ss, int levels, bool keep_groups) {
    if (levels <= 0 || !in->face_count) return false;
    if (levels > 6) levels = 6;
    double tp0 = tl_time_seconds();
    bool prof = getenv("TLENDER_MODS_PROFILE") != NULL;
    SdLevel a;
    vec3* final_p;
    if (!subsurf_levels(in, ss, levels, keep_groups, &a, &final_p)) return false;
    double tp1 = tl_time_seconds();
    // Into a mesh
    MeshBuild mb;
    memset(&mb, 0, sizeof mb);
    mb.like = in;
    mb.co = final_p ? final_p : a.P;
    if (final_p) free(a.P);
    a.P = NULL;
    mb.nv = mb.cv = a.nv;
    mb.loops = a.loops;
    mb.uv = a.uv;
    mb.nl = mb.cl = a.nl;
    mb.fstart = a.fstart;
    mb.fsize = a.fsize;
    mb.fmat = a.fmat;
    mb.fflag = a.fflag;
    mb.nf = mb.cf = a.nf;
    if (a.ng) {
        mb.w = a.w;
        mb.ngroups = a.ng;
        a.w = NULL;
        a.ng = 0;
    }
    a.loops = NULL;
    a.uv = NULL;
    a.fstart = a.fsize = NULL;
    a.fmat = NULL;
    a.fflag = NULL;
    for (uint32_t e = 0; e < a.ne; e++)
        if (a.eflag[e]) mb_edge_attr(&mb, a.edges[e][0], a.edges[e][1], a.eflag[e], 0.0f, 0.0f);
    // loose edges of the input stay (their vertices are the first ones)
    for (uint32_t e = 0; e < in->loose_count; e++) mb_loose(&mb, in->loose[e][0], in->loose[e][1]);
    lv_free(&a);
    double tp2 = tl_time_seconds();
    bool ok = mb_finish(&mb, out);
    if (prof)
        printf("subsurf: níveis+limite %.1f ms, montagem %.1f ms, mb_finish %.1f ms\n", (tp1 - tp0) * 1e3, (tp2 - tp1) * 1e3,
               (tl_time_seconds() - tp2) * 1e3);
    return ok;
}
