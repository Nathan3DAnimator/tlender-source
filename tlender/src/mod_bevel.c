// Bevel (edges), the way Blender's bmesh bevel builds it: around each vertex with beveled edges (a "BevVert") the faces
// and edges in fan order; between two beveled edges a boundary vertex (the meet of their offset lines in the face
// between them, or slid along the unbeveled edge between them); each beveled edge's end gets a profile (a superellipse
// from the profile value, 0.5 = a circle) from one boundary vertex to the next, bent toward the old corner; the edge
// becomes a strip of `segments` quads between its two end profiles; a vertex with 3 or more beveled edges gets a corner
// patch of concentric rings (a polygon with 1 segment; Blender's ADJ pattern: a center vertex with an even count, a
// center polygon with an odd one), relaxed and, when the profiles are arcs of one sphere, put on it. Clamp Overlap
// scales every offset by the largest factor that keeps every shrunk edge from turning around.
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_ops.h"
#include "mod_mesh.h"
#include "mod_ops.h"

// Quad Chamfer (MR-D): the edges this modifier picked go through the Bevel tool's mesh_bevel with its quad option
// (bevel weight 1 on them, or their own weight with the Weight limit, and use_weights). The output's bevel weights are
// the input's only where the input had none (the picked edges are gone, the others read 0).
static bool mod_bevel_quad(const Mesh* in, Mesh* out, const BevelSettings* bs, const bool* bev) {
    mesh_copy(out, in);
    if (!out->edge_count) mesh_rebuild(out);
    if (out->edge_count != in->edge_count) return false;
    float* w = mesh_edge_values(out, false);
    if (!w) return false;
    for (uint32_t e = 0; e < out->edge_count; e++)
        w[e] = bev[e] ? (bs->limit == BEVEL_LIMIT_WEIGHT ? mesh_edge_bweight(in, e) : 1.0f) : 0.0f;
    for (uint32_t v = 0; v < out->vert_count; v++) out->vsel[v] = true;
    BevelParams p;
    bevel_params_default(&p);
    p.offset_type = bs->offset_type;
    if (bs->offset_type == BEVEL_PERCENT) p.offset_pct = bs->width;
    else p.offset = bs->width;
    p.segments = bs->segments;
    p.profile = bs->profile;
    p.clamp_overlap = bs->clamp;
    p.loop_slide = bs->loop_slide;
    p.mark_seam = bs->mark_seam;
    p.mark_sharp = bs->mark_sharp;
    p.material = bs->material;
    p.harden_normals = bs->harden;
    p.use_weights = true;
    p.quad = true;
    p.flat = bs->flat;
    uint32_t made = mesh_bevel(out, &p);
    if (!in->ebweight) {
        free(out->ebweight);
        out->ebweight = NULL;
    }
    for (uint32_t v = 0; v < out->vert_count; v++) out->vsel[v] = false;
    return made > 0;
}

typedef struct BvFan {
    uint32_t v;
    uint32_t first, k;    // its fan in fan_loop / fan_edge: k faces (closed) or k faces + 1 edge (open)
    bool open;
    int m;                // beveled edges
} BvFan;

typedef struct BvCtx {
    const Mesh* m;
    const BevelSettings* bs;
    EdgeFaces t;
    uint32_t* vl_first;   // loops of each vertex (CSR)
    uint32_t* vl;
    vec3* fn;             // face normals
    bool* bev;            // per edge
    float* off;           // per edge: offset (the type converted, the weight applied)
    int32_t* bv_of;       // per vertex: its BvFan, -1
    BvFan* fans;
    uint32_t nfans;
    uint32_t* fan_loop;   // per fan face: the face's loop at v
    uint32_t* fan_edge;   // per fan slot: E_i (the e_out of F_i); open fans have k + 1 edges
    uint32_t nfan_slots;
    // per fan face: the chain replacing the face's corner at v (vertex ids into pos), from the e_in side to e_out
    uint32_t* chain_first; // [fan face + 1] into chain
    uint32_t* chain;
    // boundary vertices: base vertex (the BevVert) and direction at full offset
    vec3* pos;            // every output vertex position (scaled at the end for the boundary ones)
    vec3* dir;            // boundary vertices: the move at scale 1 (else 0)
    uint8_t* is_bv;
    uint32_t* src_v;      // each output vertex's source vertex (weights, UVs)
    uint32_t npos, cpos;
    // per fan face: its R (boundary vertex after E_i... see below) helpers
    uint32_t* bv_after;   // per fan slot i: the boundary vertex in face F_i next to E_i (R of E_i when beveled)
    uint32_t* bv_before;  // per fan slot i: the boundary vertex in face F_{i-1} next to E_i (L of E_i)
} BvCtx;

static uint32_t add_pos(BvCtx* c, vec3 p, vec3 d, bool bv, uint32_t src) {
    if (c->npos + 1 > c->cpos) {
        uint32_t n = c->cpos ? c->cpos * 2 : 256;
        vec3* a = realloc(c->pos, sizeof *a * n);
        if (a) c->pos = a;
        vec3* b = realloc(c->dir, sizeof *b * n);
        if (b) c->dir = b;
        uint8_t* e = realloc(c->is_bv, n);
        if (e) c->is_bv = e;
        uint32_t* s = realloc(c->src_v, sizeof *s * n);
        if (s) c->src_v = s;
        if (!a || !b || !e || !s) return 0;
        c->cpos = n;
    }
    c->pos[c->npos] = p;
    c->dir[c->npos] = d;
    c->is_bv[c->npos] = bv;
    c->src_v[c->npos] = src;
    return c->npos++;
}

static inline uint32_t loop_prev(const Mesh* m, uint32_t f, uint32_t l) {
    return l > m->face_start[f] ? l - 1 : m->face_start[f] + m->face_size[f] - 1;
}
static inline uint32_t other_v(const Mesh* m, uint32_t e, uint32_t v) { return m->edges[e][0] == v ? m->edges[e][1] : m->edges[e][0]; }
static inline vec3 edge_dir(const Mesh* m, uint32_t e, uint32_t v) { return v3_norm(v3_sub(m->co[other_v(m, e, v)], m->co[v])); }

// The loop of face f at vertex v
static uint32_t loop_at(const BvCtx* c, uint32_t v, uint32_t f) {
    for (uint32_t i = c->vl_first[v]; i < c->vl_first[v + 1]; i++)
        if (c->t.loop_face[c->vl[i]] == f) return c->vl[i];
    return UINT32_MAX;
}

static uint32_t other_face(const BvCtx* c, uint32_t e, uint32_t f) {
    if (c->t.uses[e] != 2) return UINT32_MAX;
    return c->t.ef[e][0] == f ? c->t.ef[e][1] : c->t.ef[e][0];
}

// The fan of v: faces in the order the corners turn (F_i between E_i = its e_out and E_{i+1} = its e_in). False
// when v is not manifold (an edge with more than two faces, two fans).
static bool build_fan(BvCtx* c, uint32_t v, uint32_t* loops, uint32_t* edges, uint32_t* k, bool* open) {
    const Mesh* m = c->m;
    uint32_t n = c->vl_first[v + 1] - c->vl_first[v];
    if (!n) return false;
    for (uint32_t i = c->vl_first[v]; i < c->vl_first[v + 1]; i++) {
        uint32_t l = c->vl[i], f = c->t.loop_face[l];
        if (c->t.uses[c->t.loop_edge[l]] > 2 || c->t.uses[c->t.loop_edge[loop_prev(m, f, l)]] > 2) return false;
    }
    // start: a face whose e_out is a boundary edge (open fan) or any
    uint32_t start = c->vl[c->vl_first[v]];
    *open = false;
    for (uint32_t i = c->vl_first[v]; i < c->vl_first[v + 1]; i++) {
        uint32_t l = c->vl[i];
        if (c->t.uses[c->t.loop_edge[l]] == 1) {
            start = l;
            *open = true;
            break;
        }
    }
    uint32_t cnt = 0, l = start;
    for (;;) {
        if (cnt >= n) return false;
        uint32_t f = c->t.loop_face[l];
        loops[cnt] = l;
        edges[cnt] = c->t.loop_edge[l];
        cnt++;
        uint32_t ein = c->t.loop_edge[loop_prev(m, f, l)];
        uint32_t g = other_face(c, ein, f);
        if (g == UINT32_MAX) { // reached the boundary
            if (!*open) return false;
            edges[cnt] = ein;
            break;
        }
        uint32_t lg = loop_at(c, v, g);
        if (lg == UINT32_MAX) return false;
        if (lg == start) break;
        l = lg;
    }
    if (cnt != n) return false; // more than one fan around v (a bow tie)
    *k = cnt;
    return true;
}

// Superellipse r from Blender's profile value (0.5: circle, 0.25: straight)
static double profile_r(float p) {
    if (p >= 0.999f) return 1e4;
    if (p <= 0.001f) return 0.01;
    return -log(2.0) / log(sqrt((double)p));
}

// ns + 1 points from L to R bent toward the corner M (Blender's superellipse in the parallelogram L, M, R)
static void profile_points(vec3 L, vec3 R, vec3 M, double r, int ns, vec3* out) {
    vec3 C = v3_sub(v3_add(L, R), M);
    vec3 a = v3_sub(L, C), b = v3_sub(R, C);
    if (fabs(r - 2.0) < 1e-6) {
        for (int s = 0; s <= ns; s++) {
            double th = 0.5 * TL_PI * (double)s / ns;
            out[s] = v3_add(C, v3_add(v3_scale(a, (float)cos(th)), v3_scale(b, (float)sin(th))));
        }
        return;
    }
    if (fabs(r - 1.0) < 1e-6) {
        for (int s = 0; s <= ns; s++) out[s] = v3_add(L, v3_scale(v3_sub(R, L), (float)s / (float)ns));
        return;
    }
    // even chords over a dense sampling of x^r + y^r = 1
    enum { NS = 512 };
    static __declspec(thread) vec3 dense[NS + 1];
    static __declspec(thread) double len[NS + 1];
    for (int i = 0; i <= NS; i++) {
        double th = 0.5 * TL_PI * (double)i / NS;
        double x = pow(cos(th), 2.0 / r), y = pow(sin(th), 2.0 / r);
        if (i == NS) x = 0.0;
        if (i == 0) y = 0.0;
        dense[i] = v3_add(C, v3_add(v3_scale(a, (float)x), v3_scale(b, (float)y)));
        len[i] = i ? len[i - 1] + v3_len(v3_sub(dense[i], dense[i - 1])) : 0.0;
    }
    out[0] = L;
    out[ns] = R;
    int j = 0;
    for (int s = 1; s < ns; s++) {
        double target = len[NS] * s / ns;
        while (j < NS && len[j + 1] < target) j++;
        double seg = len[j + 1] - len[j];
        float f = seg > 0 ? (float)((target - len[j]) / seg) : 0.0f;
        out[s] = v3_add(dense[j], v3_scale(v3_sub(dense[j + 1], dense[j]), f));
    }
}

// The meet in face plane (normal n) of the lines parallel to e1 and e2 (directions from v) at offsets o1, o2 toward
// the inside of the angle between them.
static vec3 meet_point(vec3 v, vec3 d1, vec3 d2, vec3 n, float o1, float o2) {
    // inward normals of each line in the plane
    vec3 p1 = v3_norm(v3_cross(n, d1)), p2 = v3_norm(v3_cross(d2, n));
    if (v3_dot(p1, d2) < 0) p1 = v3_scale(p1, -1.0f);
    if (v3_dot(p2, d1) < 0) p2 = v3_scale(p2, -1.0f);
    // x = v + a d1 + b d2: dot(x - v, p1) = o1, dot(x - v, p2) = o2
    float a11 = v3_dot(d1, p1), a12 = v3_dot(d2, p1), a21 = v3_dot(d1, p2), a22 = v3_dot(d2, p2);
    float det = a11 * a22 - a12 * a21;
    if (fabsf(det) < 1e-8f) { // parallel edges (straight through): along the shared normal
        return v3_add(v3_add(v, v3_scale(p1, o1)), v3_scale(v3_norm(v3_add(d1, v3_scale(d2, -1.0f))), 0.0f));
    }
    float aa = (o1 * a22 - a12 * o2) / det, bb = (a11 * o2 - a21 * o1) / det;
    return v3_add(v, v3_add(v3_scale(d1, aa), v3_scale(d2, bb)));
}

// Slide along edge en (direction dn from v) to the offset o from the line of beveled edge direction db
static float slide_t(vec3 dn, vec3 db, float o) {
    float s = v3_len(v3_cross(dn, db));
    return s > 1e-4f ? o / s : o;
}

// The output vertex of position id (made on first use)
static uint32_t out_vert(const BvCtx* c, MeshBuild* b, const Mesh* in, uint32_t** omap, uint32_t* cap, uint32_t id) {
    if (id >= *cap) {
        uint32_t n = *cap;
        while (n <= id) n *= 2;
        uint32_t* m = realloc(*omap, sizeof *m * n);
        if (!m) return 0;
        for (uint32_t i = *cap; i < n; i++) m[i] = UINT32_MAX;
        *omap = m;
        *cap = n;
    }
    if ((*omap)[id] == UINT32_MAX) {
        (*omap)[id] = mb_vert(b, c->pos[id]);
        mb_weights_copy(b, (*omap)[id], in, c->src_v[id]);
    }
    return (*omap)[id];
}

bool mod_bevel(const Mesh* in, Mesh* out, const BevelSettings* bs, bool keep_groups) {
    return mod_bevel_sel(in, out, bs, keep_groups, NULL);
}

bool mod_bevel_sel(const Mesh* in, Mesh* out, const BevelSettings* bs, bool keep_groups, const float* vw) {
    return mod_bevel_ex(in, out, bs, keep_groups, vw, NULL);
}

bool mod_bevel_ex(const Mesh* in, Mesh* out, const BevelSettings* bs, bool keep_groups, const float* vw, const uint8_t* emask) {
    if (bs->width <= 0.0f || !in->face_count) return false;
    BvCtx c;
    memset(&c, 0, sizeof c);
    c.m = in;
    c.bs = bs;
    uint32_t nv = in->vert_count, ne = in->edge_count, nf = in->face_count;
    bool ok = false;
    if (!mod_edge_faces(in, &c.t)) return false;
    c.vl_first = calloc((size_t)nv + 1, sizeof *c.vl_first);
    c.vl = malloc(sizeof *c.vl * (in->loop_count ? in->loop_count : 1));
    c.fn = malloc(sizeof *c.fn * (nf ? nf : 1));
    c.bev = calloc(ne ? ne : 1, sizeof *c.bev);
    c.off = calloc(ne ? ne : 1, sizeof *c.off);
    c.bv_of = malloc(sizeof *c.bv_of * (nv ? nv : 1));
    if (!c.vl_first || !c.vl || !c.fn || !c.bev || !c.off || !c.bv_of) goto done;
    for (uint32_t l = 0; l < in->loop_count; l++) c.vl_first[in->loops[l] + 1]++;
    for (uint32_t v = 0; v < nv; v++) c.vl_first[v + 1] += c.vl_first[v];
    {
        uint32_t* fill = malloc(sizeof *fill * (nv ? nv : 1));
        if (!fill) goto done;
        memcpy(fill, c.vl_first, sizeof *fill * nv);
        for (uint32_t l = 0; l < in->loop_count; l++) c.vl[fill[in->loops[l]]++] = l;
        free(fill);
    }
    for (uint32_t f = 0; f < nf; f++) c.fn[f] = mesh_face_normal(in, f);
    // Which edges: two faces, and the limit
    float cos_lim = cosf(bs->angle);
    for (uint32_t e = 0; e < ne; e++) {
        if (c.t.uses[e] != 2) continue;
        uint32_t f0 = c.t.ef[e][0], f1 = c.t.ef[e][1];
        float d = v3_dot(c.fn[f0], c.fn[f1]);
        if (bs->limit == BEVEL_LIMIT_ANGLE && d > cos_lim) continue;
        if (bs->limit == BEVEL_LIMIT_WEIGHT && mesh_edge_bweight(in, e) <= 0.0f) continue;
        if (bs->limit == BEVEL_LIMIT_NONE && d > 0.99999f) continue; // flat: nothing to bevel
        if (vw && (vw[in->edges[e][0]] <= 0.5f || vw[in->edges[e][1]] <= 0.5f)) continue; // I26: out of the selection
        if (emask && !emask[e]) continue; // I27: not a seam of the boolean
        c.bev[e] = true;
    }
    // Fans; a beveled edge at a vertex that can't have one (not manifold, or open with two beveled edges) stays sharp
    c.fan_loop = malloc(sizeof *c.fan_loop * (in->loop_count ? in->loop_count : 1));
    c.fan_edge = malloc(sizeof *c.fan_edge * (in->loop_count + nv + 1));
    c.fans = malloc(sizeof *c.fans * (nv ? nv : 1));
    if (!c.fan_loop || !c.fan_edge || !c.fans) goto done;
    for (int pass = 0; pass < 4; pass++) {
        bool changed = false;
        c.nfans = 0;
        c.nfan_slots = 0;
        uint32_t nslot_e = 0;
        for (uint32_t v = 0; v < nv; v++) {
            c.bv_of[v] = -1;
            int mcount = 0;
            for (uint32_t i = c.vl_first[v]; i < c.vl_first[v + 1]; i++) {
                uint32_t l = c.vl[i];
                mcount += c.bev[c.t.loop_edge[l]];
                uint32_t f = c.t.loop_face[l];
                uint32_t ein = c.t.loop_edge[loop_prev(in, f, l)];
                if (c.t.uses[ein] == 1) mcount += 0;
            }
            // count beveled edges at v properly (each edge once)
            mcount = 0;
            for (uint32_t i = c.vl_first[v]; i < c.vl_first[v + 1]; i++) mcount += c.bev[c.t.loop_edge[c.vl[i]]];
            if (!mcount) continue;
            uint32_t k = 0;
            bool open = false;
            BvFan* F = &c.fans[c.nfans];
            F->first = c.nfan_slots;
            if (!build_fan(&c, v, &c.fan_loop[c.nfan_slots], &c.fan_edge[nslot_e], &k, &open)) {
                for (uint32_t i = c.vl_first[v]; i < c.vl_first[v + 1]; i++) {
                    uint32_t l = c.vl[i];
                    if (c.bev[c.t.loop_edge[l]]) c.bev[c.t.loop_edge[l]] = false, changed = true;
                    uint32_t ein = c.t.loop_edge[loop_prev(in, c.t.loop_face[l], l)];
                    if (c.bev[ein]) c.bev[ein] = false, changed = true;
                }
                continue;
            }
            int mm = 0;
            for (uint32_t i = 0; i < k + (open ? 1 : 0); i++) mm += c.bev[c.fan_edge[nslot_e + i]];
            if (open && mm >= 2) { // Tlender doesn't bevel two edges meeting at a boundary vertex
                for (uint32_t i = 0; i < k + 1; i++)
                    if (c.bev[c.fan_edge[nslot_e + i]]) c.bev[c.fan_edge[nslot_e + i]] = false, changed = true;
                continue;
            }
            if (!open && k < 3) {
                for (uint32_t i = 0; i < k; i++)
                    if (c.bev[c.fan_edge[nslot_e + i]]) c.bev[c.fan_edge[nslot_e + i]] = false, changed = true;
                continue;
            }
            F->v = v;
            F->k = k;
            F->open = open;
            F->m = mm;
            // fan_edge is indexed like fan_loop (slot i: E_i); an open fan has one more edge stored after: keep the
            // same base by giving every fan k + 1 edge slots
            c.bv_of[v] = (int32_t)c.nfans;
            c.nfans++;
            c.nfan_slots += k;
            nslot_e += k + 1;
        }
        if (!changed) break;
    }
    if (!c.nfans) goto done;
    if (bs->quad) {
        ok = mod_bevel_quad(in, out, bs, c.bev);
        goto done;
    }
    // fan_edge base of each fan: recompute (k + 1 slots each, in fan order)
    uint32_t* ebase = malloc(sizeof *ebase * (c.nfans + 1));
    if (!ebase) goto done;
    {
        uint32_t s = 0;
        for (uint32_t i = 0; i < c.nfans; i++) {
            ebase[i] = s;
            s += c.fans[i].k + 1;
        }
        ebase[c.nfans] = s;
    }
    // Offsets of the beveled edges
    float wscale = 1.0f;
    for (uint32_t e = 0; e < ne; e++) {
        if (!c.bev[e]) continue;
        float cosn = clampf(v3_dot(c.fn[c.t.ef[e][0]], c.fn[c.t.ef[e][1]]), -1.0f, 1.0f);
        float phi = TL_PI - acosf(cosn); // the angle between the faces
        float w = bs->width * (bs->limit == BEVEL_LIMIT_WEIGHT ? mesh_edge_bweight(in, e) : 1.0f);
        float o = w;
        switch (bs->offset_type) {
        case BEVEL_WIDTH: o = w / (2.0f * fmaxf(sinf(0.5f * phi), 1e-4f)); break;
        case BEVEL_DEPTH: o = w / fmaxf(cosf(0.5f * phi), 1e-4f); break;
        case BEVEL_PERCENT: {
            float sum = 0.0f;
            int n = 0;
            for (int end = 0; end < 2; end++) {
                uint32_t v = in->edges[e][end];
                for (uint32_t i = c.vl_first[v]; i < c.vl_first[v + 1]; i++) {
                    uint32_t ee = c.t.loop_edge[c.vl[i]];
                    if (ee == e) continue;
                    sum += v3_len(v3_sub(in->co[in->edges[ee][0]], in->co[in->edges[ee][1]]));
                    n++;
                }
            }
            o = n ? bs->width * 0.01f * sum / (float)n : 0.0f;
            break;
        }
        default: break;
        }
        c.off[e] = o * wscale;
    }
    // Boundary vertices of each fan. Slot i of a fan: bv_after[i] = the vertex in F_i on the E_i side (R of E_i),
    // bv_before[i] = the one in F_{i-1} on the E_i side (L of E_i).
    c.bv_after = malloc(sizeof *c.bv_after * (ebase[c.nfans] + 1));
    c.bv_before = malloc(sizeof *c.bv_before * (ebase[c.nfans] + 1));
    if (!c.bv_after || !c.bv_before) {
        free(ebase);
        goto done;
    }
    // output vertices: the originals that stay first (index = vertex), then the new ones
    c.cpos = nv + 256;
    c.pos = malloc(sizeof *c.pos * c.cpos);
    c.dir = malloc(sizeof *c.dir * c.cpos);
    c.is_bv = malloc(c.cpos);
    c.src_v = malloc(sizeof *c.src_v * c.cpos);
    if (!c.pos || !c.dir || !c.is_bv || !c.src_v) {
        free(ebase);
        goto done;
    }
    for (uint32_t v = 0; v < nv; v++) add_pos(&c, in->co[v], v3(0, 0, 0), false, v);
    // chain per fan face
    c.chain_first = calloc((size_t)c.nfan_slots + 1, sizeof *c.chain_first);
    uint32_t chain_cap = c.nfan_slots * 4 + 16, nchain = 0;
    c.chain = malloc(sizeof *c.chain * chain_cap);
    uint32_t* face_chain_start = malloc(sizeof *face_chain_start * (c.nfan_slots + 1));
    uint32_t* face_chain_len = calloc(c.nfan_slots + 1, sizeof *face_chain_len);
    if (!c.chain_first || !c.chain || !face_chain_start || !face_chain_len) {
        free(ebase);
        free(face_chain_start);
        free(face_chain_len);
        goto done;
    }
    int ns = bs->segments < 1 ? 1 : (bs->segments > 1000 ? 1000 : bs->segments); // Blender's hard limit (the slider: 100)
    for (uint32_t fi = 0; fi < c.nfans; fi++) {
        BvFan* F = &c.fans[fi];
        uint32_t v = F->v, k = F->k;
        const uint32_t* FL = &c.fan_loop[F->first];
        uint32_t* FE = &c.fan_edge[ebase[fi]];
        // rebuild the edges of this fan (the pass above may have written them for an earlier fan layout)
        for (uint32_t i = 0; i < k; i++) FE[i] = c.t.loop_edge[FL[i]];
        if (F->open) FE[k] = c.t.loop_edge[loop_prev(in, c.t.loop_face[FL[k - 1]], FL[k - 1])];
        uint32_t nE = F->open ? k + 1 : k;
        uint32_t* AF = &c.bv_after[ebase[fi]];
        uint32_t* BF = &c.bv_before[ebase[fi]];
        for (uint32_t i = 0; i < nE; i++) AF[i] = BF[i] = UINT32_MAX;
        vec3 pv = in->co[v];
        // beveled slots
        uint32_t bidx[256];
        uint32_t nb = 0;
        for (uint32_t i = 0; i < nE && nb < 256; i++)
            if (c.bev[FE[i]]) bidx[nb++] = i;
        if (F->m == 1) {
            uint32_t b = bidx[0];
            vec3 db = edge_dir(in, FE[b], v);
            float o = c.off[FE[b]];
            // R: on E_{b+1} (in F_b), L: on E_{b-1} (in F_{b-1}); an open fan uses its boundary edges
            uint32_t ia = F->open ? (b + 1 <= k ? b + 1 : UINT32_MAX) : (b + 1) % k;
            uint32_t ib = F->open ? (b >= 1 ? b - 1 : UINT32_MAX) : (b + k - 1) % k;
            if (ia != UINT32_MAX) {
                vec3 dn = edge_dir(in, FE[ia], v);
                float t = slide_t(dn, db, o);
                vec3 p = v3_add(pv, v3_scale(dn, t));
                AF[b] = add_pos(&c, p, v3_sub(p, pv), true, v);
            }
            if (ib != UINT32_MAX) {
                vec3 dn = edge_dir(in, FE[ib], v);
                float t = slide_t(dn, db, o);
                vec3 p = v3_add(pv, v3_scale(dn, t));
                BF[b] = add_pos(&c, p, v3_sub(p, pv), true, v);
            }
        } else {
            for (uint32_t j = 0; j < nb; j++) {
                uint32_t b0 = bidx[j], b1 = bidx[(j + 1) % nb];
                uint32_t gap = (b1 + nE - b0) % nE; // faces between: F_b0 .. F_{b1-1}
                if (F->open && b1 < b0) continue;
                vec3 d0 = edge_dir(in, FE[b0], v), d1 = edge_dir(in, FE[b1], v);
                float o0 = c.off[FE[b0]], o1 = c.off[FE[b1]];
                vec3 p;
                if (gap == 1) {
                    uint32_t f = c.t.loop_face[FL[b0]];
                    p = meet_point(pv, d0, d1, c.fn[f], o0, o1);
                } else {
                    uint32_t mid = (b0 + 1 + (gap - 2) / 2) % nE; // the middle unbeveled edge
                    vec3 dn = edge_dir(in, FE[mid], v);
                    float t = 0.5f * (slide_t(dn, d0, o0) + slide_t(dn, d1, o1));
                    p = v3_add(pv, v3_scale(dn, t));
                }
                uint32_t id = add_pos(&c, p, v3_sub(p, pv), true, v);
                AF[b0] = id;
                BF[b1] = id;
            }
        }
        // Chains of the fan's faces (from the e_in side = E_{i+1} to the e_out side = E_i)
        for (uint32_t i = 0; i < k; i++) {
            face_chain_start[F->first + i] = nchain;
            uint32_t ein = (i + 1) % nE, eout = i;
            uint32_t a = UINT32_MAX, z = UINT32_MAX; // the vertices next to e_in / e_out
            // the boundary vertex of this face: walk the gap the face is in
            if (c.bev[FE[eout]]) z = AF[eout];
            if (c.bev[FE[ein]] && (F->open ? ein <= k : true)) a = BF[ein];
            if (z == UINT32_MAX || a == UINT32_MAX) {
                // inside a gap: the gap's boundary vertex (or, with one beveled edge, the slide ones)
                uint32_t g = UINT32_MAX;
                for (uint32_t s = 0; s < nE && g == UINT32_MAX; s++) {
                    uint32_t q = (eout + nE - s) % nE; // the beveled edge before this face
                    if (F->open && q > eout) break;
                    if (c.bev[FE[q]]) g = AF[q];
                }
                if (F->m == 1) {
                    uint32_t b = bidx[0];
                    uint32_t R = AF[b], L = BF[b];
                    if (i == b) z = R, a = R;
                    else if ((i + 1) % nE == b && !F->open) a = L, z = L;
                    else if (F->open && i + 1 == b) a = L, z = L;
                    else {
                        // middle faces: the last one before F_{b-1} carries the profile, the others R
                        uint32_t last_mid = (b + nE - 2) % nE;
                        if (!F->open && i == last_mid) {
                            a = L;
                            z = R;
                        } else {
                            a = z = R != UINT32_MAX ? R : L;
                        }
                    }
                } else {
                    if (z == UINT32_MAX) z = g;
                    if (a == UINT32_MAX) a = g;
                }
            }
            if (nchain + 2 > chain_cap) {
                chain_cap *= 2;
                uint32_t* nc2 = realloc(c.chain, sizeof *c.chain * chain_cap);
                if (!nc2) {
                    free(ebase);
                    free(face_chain_start);
                    free(face_chain_len);
                    goto done;
                }
                c.chain = nc2;
            }
            if (a != UINT32_MAX) c.chain[nchain++] = a;
            if (z != UINT32_MAX && z != a) c.chain[nchain++] = z;
            face_chain_len[F->first + i] = nchain - face_chain_start[F->first + i];
        }
    }
    // Clamp Overlap: the largest scale that keeps each shrunk face edge pointing the same way
    float scale = 1.0f;
    if (bs->clamp) {
        for (uint32_t f = 0; f < nf; f++) {
            uint32_t s = in->face_start[f], n = in->face_size[f];
            for (uint32_t i = 0; i < n; i++) {
                uint32_t l = s + i, ln = s + (i + 1) % n;
                uint32_t v = in->loops[l], u = in->loops[ln];
                vec3 pv = in->co[v], pu = in->co[u], dv = v3(0, 0, 0), du = v3(0, 0, 0);
                // the chain end at v on the e_out side, the chain start at u on the e_in side
                int32_t fv = c.bv_of[v], fu = c.bv_of[u];
                if (fv >= 0) {
                    BvFan* F = &c.fans[fv];
                    for (uint32_t q = 0; q < F->k; q++)
                        if (c.fan_loop[F->first + q] == l && face_chain_len[F->first + q]) {
                            uint32_t id = c.chain[face_chain_start[F->first + q] + face_chain_len[F->first + q] - 1];
                            dv = c.dir[id];
                        }
                }
                if (fu >= 0) {
                    BvFan* F = &c.fans[fu];
                    for (uint32_t q = 0; q < F->k; q++)
                        if (c.fan_loop[F->first + q] == ln && face_chain_len[F->first + q]) {
                            uint32_t id = c.chain[face_chain_start[F->first + q]];
                            du = c.dir[id];
                        }
                }
                vec3 e = v3_sub(pu, pv);
                float shrink = -v3_dot(v3_sub(du, dv), e);
                if (shrink > 1e-12f) {
                    float lim = v3_dot(e, e) / shrink;
                    if (lim < scale) scale = lim;
                }
            }
        }
    }
    for (uint32_t i = nv; i < c.npos; i++)
        if (c.is_bv[i]) c.pos[i] = v3_add(c.pos[i], v3_scale(c.dir[i], scale - 1.0f));
    // Profiles of each beveled edge end: ns + 1 vertices from L (bv_before) to R (bv_after)
    double r = profile_r(bs->profile);
    uint32_t* prof = malloc(sizeof *prof * (size_t)(ebase[c.nfans] + 1) * (size_t)(ns + 1));
    vec3* tmp = malloc(sizeof *tmp * (size_t)(ns + 1));
    if (!prof || !tmp) {
        free(prof);
        free(tmp);
        free(ebase);
        free(face_chain_start);
        free(face_chain_len);
        goto done;
    }
    for (uint32_t fi = 0; fi < c.nfans; fi++) {
        BvFan* F = &c.fans[fi];
        uint32_t nE = F->open ? F->k + 1 : F->k;
        uint32_t* FE = &c.fan_edge[ebase[fi]];
        for (uint32_t i = 0; i < nE; i++) {
            uint32_t* P = &prof[(size_t)(ebase[fi] + i) * (ns + 1)];
            if (!c.bev[FE[i]]) continue;
            uint32_t L = c.bv_before[ebase[fi] + i], R = c.bv_after[ebase[fi] + i];
            if (L == UINT32_MAX || R == UINT32_MAX) {
                for (int s = 0; s <= ns; s++) P[s] = L != UINT32_MAX ? L : R;
                continue;
            }
            // with two beveled edges straight through, the second edge's profile is the first's reversed
            bool reuse = false;
            if (F->m == 2) {
                for (uint32_t j = 0; j < i && !reuse; j++) {
                    if (!c.bev[FE[j]]) continue;
                    uint32_t Lj = c.bv_before[ebase[fi] + j], Rj = c.bv_after[ebase[fi] + j];
                    if (Lj == R && Rj == L) {
                        uint32_t* Q = &prof[(size_t)(ebase[fi] + j) * (ns + 1)];
                        for (int s = 0; s <= ns; s++) P[s] = Q[ns - s];
                        reuse = true;
                    }
                }
            }
            if (reuse) continue;
            vec3 pv = in->co[F->v], pL = c.pos[L], pR = c.pos[R];
            vec3 d = edge_dir(in, FE[i], F->v);
            vec3 M = v3_add(pv, v3_scale(d, v3_dot(v3_sub(v3_scale(v3_add(pL, pR), 0.5f), pv), d)));
            if (F->m == 2) { // two beveled edges that turn: one profile between them, toward the corner itself
                uint32_t other = UINT32_MAX;
                for (uint32_t j = 0; j < nE; j++)
                    if (j != i && c.bev[FE[j]]) other = j;
                if (other != UINT32_MAX && v3_dot(d, edge_dir(in, FE[other], F->v)) > -0.999f) M = pv;
            }
            profile_points(pL, pR, M, r, ns, tmp);
            P[0] = L;
            P[ns] = R;
            for (int s = 1; s < ns; s++) P[s] = add_pos(&c, tmp[s], v3(0, 0, 0), false, F->v);
        }
    }
    free(tmp);
    // Output
    MeshBuild b;
    mb_init(&b, in, keep_groups, c.npos + 16, nf * 2, in->loop_count * 2);
    uint32_t omap_cap = c.npos * 2 + 1024; // the corner patches add vertices after this
    uint32_t* omap = malloc(sizeof *omap * omap_cap);
    if (!omap) {
        mb_free(&b);
        free(prof);
        free(ebase);
        free(face_chain_start);
        free(face_chain_len);
        goto done;
    }
    for (uint32_t i = 0; i < omap_cap; i++) omap[i] = UINT32_MAX;
#define OUTV(id) out_vert(&c, &b, in, &omap, &omap_cap, (id))
    uint8_t new_flag_base = 0;
    (void)new_flag_base;
    // 1. the original faces with their corners replaced
    uint32_t vbuf[1024];
    float ubuf[1024][2];
    for (uint32_t f = 0; f < nf; f++) {
        uint32_t s = in->face_start[f], n = in->face_size[f], q = 0;
        for (uint32_t i = 0; i < n && q < 1000; i++) {
            uint32_t l = s + i, v = in->loops[l];
            int32_t fv = c.bv_of[v];
            if (fv < 0) {
                vbuf[q] = OUTV(v);
                ubuf[q][0] = in->uv ? in->uv[l][0] : 0.0f;
                ubuf[q][1] = in->uv ? in->uv[l][1] : 0.0f;
                q++;
                continue;
            }
            BvFan* F = &c.fans[fv];
            for (uint32_t qq = 0; qq < F->k; qq++) {
                if (c.fan_loop[F->first + qq] != l) continue;
                uint32_t cs = face_chain_start[F->first + qq], cl = face_chain_len[F->first + qq];
                // with one beveled edge, the face carrying the profile gets its inner points too
                if (F->m == 1 && cl == 2) {
                    uint32_t nE = F->open ? F->k + 1 : F->k, bi = UINT32_MAX;
                    for (uint32_t e2 = 0; e2 < nE; e2++)
                        if (c.bev[c.fan_edge[ebase[fv] + e2]]) bi = e2;
                    const uint32_t* P = &prof[(size_t)(ebase[fv] + bi) * (ns + 1)];
                    for (int si = 0; si <= ns && q < 1000; si++) {
                        uint32_t id = P[si];
                        vbuf[q] = OUTV(id);
                        mod_face_uv_at(in, f, c.pos[id], ubuf[q]);
                        q++;
                    }
                } else {
                    for (uint32_t x = 0; x < cl && q < 1000; x++) {
                        uint32_t id = c.chain[cs + x];
                        vbuf[q] = OUTV(id);
                        mod_face_uv_at(in, f, c.pos[id], ubuf[q]);
                        q++;
                    }
                }
                break;
            }
        }
        // collapse repeats
        uint32_t w = 0;
        for (uint32_t i = 0; i < q; i++)
            if (!w || vbuf[w - 1] != vbuf[i]) vbuf[w] = vbuf[i], ubuf[w][0] = ubuf[i][0], ubuf[w][1] = ubuf[i][1], w++;
        while (w > 1 && vbuf[w - 1] == vbuf[0]) w--;
        uint8_t fl = in->fflag ? in->fflag[f] : 0;
        if (bs->harden) fl = (uint8_t)((fl & ~MESH_FACE_STRENGTH_MASK) | (2 << MESH_FACE_STRENGTH_SHIFT) | MESH_FACE_SMOOTH);
        mb_face(&b, vbuf, (const float(*)[2])ubuf, w, in->face_mat ? in->face_mat[f] : 0, fl);
    }
    // 2. strips
    for (uint32_t e = 0; e < ne; e++) {
        if (!c.bev[e]) continue;
        uint32_t v = in->edges[e][0], u = in->edges[e][1];
        int32_t fv = c.bv_of[v], fu = c.bv_of[u];
        if (fv < 0 || fu < 0) continue;
        const uint32_t *Pv = NULL, *Pu = NULL;
        BvFan* F = &c.fans[fv];
        uint32_t nE = F->open ? F->k + 1 : F->k;
        for (uint32_t i = 0; i < nE; i++)
            if (c.fan_edge[ebase[fv] + i] == e) Pv = &prof[(size_t)(ebase[fv] + i) * (ns + 1)];
        F = &c.fans[fu];
        nE = F->open ? F->k + 1 : F->k;
        for (uint32_t i = 0; i < nE; i++)
            if (c.fan_edge[ebase[fu] + i] == e) Pu = &prof[(size_t)(ebase[fu] + i) * (ns + 1)];
        if (!Pv || !Pu) continue;
        uint32_t f0 = c.t.ef[e][0];
        uint16_t mat = bs->material >= 0 ? (uint16_t)bs->material : (in->face_mat ? in->face_mat[f0] : 0);
        uint8_t fl = (in->fflag && (in->fflag[f0] & MESH_FACE_SMOOTH)) || bs->harden ? MESH_FACE_SMOOTH : 0;
        for (int s = 0; s < ns; s++) {
            uint32_t q[4] = { OUTV(Pv[s + 1]), OUTV(Pv[s]), OUTV(Pu[ns - s]), OUTV(Pu[ns - s - 1]) };
            float uv[4][2];
            for (int k2 = 0; k2 < 4; k2++) {
                uint32_t id = k2 == 0 ? Pv[s + 1] : (k2 == 1 ? Pv[s] : (k2 == 2 ? Pu[ns - s] : Pu[ns - s - 1]));
                mod_face_uv_at(in, f0, c.pos[id], uv[k2]);
            }
            mb_face(&b, q, (const float(*)[2])uv, 4, mat, fl);
            if (bs->mark_sharp && (s == 0 || s == ns - 1)) {
                if (s == ns - 1) mb_edge_attr(&b, q[0], q[3], MESH_EDGE_SHARP, 0, 0);
                if (s == 0) mb_edge_attr(&b, q[1], q[2], MESH_EDGE_SHARP, 0, 0);
            }
            if (bs->mark_seam && (s == 0 || s == ns - 1)) {
                if (s == ns - 1) mb_edge_attr(&b, q[0], q[3], MESH_EDGE_SEAM, 0, 0);
                if (s == 0) mb_edge_attr(&b, q[1], q[2], MESH_EDGE_SEAM, 0, 0);
            }
        }
    }
    // 3. corner patches (3 or more beveled edges, closed fan)
    for (uint32_t fi = 0; fi < c.nfans; fi++) {
        BvFan* F = &c.fans[fi];
        if (F->open || F->m < 3) continue;
        uint32_t nE = F->k;
        uint32_t bidx[256], m = 0;
        for (uint32_t i = 0; i < nE && m < 256; i++)
            if (c.bev[c.fan_edge[ebase[fi] + i]]) bidx[m++] = i;
        uint32_t f0 = c.t.loop_face[c.fan_loop[F->first]];
        uint16_t mat = bs->material >= 0 ? (uint16_t)bs->material : (in->face_mat ? in->face_mat[f0] : 0);
        uint8_t fl = (in->fflag && (in->fflag[f0] & MESH_FACE_SMOOTH)) || bs->harden ? MESH_FACE_SMOOTH : 0;
        // the ring: profile j from L_j to R_j (R_j == L_{j+1}), in fan order
        uint32_t ringn = m * (uint32_t)ns;
        uint32_t* ring = malloc(sizeof *ring * ringn);
        if (!ring) continue;
        for (uint32_t j = 0; j < m; j++) {
            const uint32_t* P = &prof[(size_t)(ebase[fi] + bidx[j]) * (ns + 1)];
            for (int s = 0; s < ns; s++) ring[j * ns + s] = P[s];
        }
        if (ns == 1) {
            uint32_t vv[256];
            for (uint32_t j = 0; j < m; j++) vv[j] = OUTV(ring[j]);
            mb_face(&b, vv, NULL, m, mat, fl);
            free(ring);
            continue;
        }
        // Concentric rings: ring t has m sides of ns - 2t segments; the last is a center vertex (even) or polygon (odd)
        int R = ns / 2;
        uint32_t** rings = calloc((size_t)R + 1, sizeof *rings);
        uint32_t* rcount = calloc((size_t)R + 1, sizeof *rcount);
        if (!rings || !rcount) {
            free(rings);
            free(rcount);
            free(ring);
            continue;
        }
        rings[0] = ring;
        rcount[0] = ringn;
        // center and the sphere test
        vec3 cen = v3(0, 0, 0);
        for (uint32_t j = 0; j < ringn; j++) cen = v3_add(cen, c.pos[ring[j]]);
        cen = v3_scale(cen, 1.0f / (float)ringn);
        for (int t = 1; t <= R; t++) {
            uint32_t side = (uint32_t)(ns - 2 * t);
            rcount[t] = side ? m * side : 1;
            rings[t] = malloc(sizeof **rings * rcount[t]);
            if (!rings[t]) break;
            float f = (float)t / (float)(R + (ns % 2 ? 1 : 0));
            for (uint32_t q = 0; q < rcount[t]; q++) {
                // the matching point of the outer ring (same side, proportional place) pulled toward the center
                vec3 p = cen;
                if (side) {
                    uint32_t j = q / side, s = q % side;
                    uint32_t oidx = j * (uint32_t)ns + (uint32_t)t + s;
                    p = v3_add(c.pos[ring[oidx % ringn]], v3_scale(v3_sub(cen, c.pos[ring[oidx % ringn]]), f));
                }
                rings[t][q] = add_pos(&c, p, v3(0, 0, 0), false, F->v);
            }
        }
        // relax the inner points (harmonic: the mean of the quad neighbors), then onto the profiles' sphere if one
        // carries them all
        vec3 S = v3(0, 0, 0);
        float rad = 0.0f;
        bool sphere = fabs(r - 2.0) < 1e-6;
        if (sphere) {
            // the profiles' circle centers coincide at a cube-like corner: C = L + R - M of each
            vec3 cs[256];
            for (uint32_t j = 0; j < m; j++) {
                const uint32_t* P = &prof[(size_t)(ebase[fi] + bidx[j]) * (ns + 1)];
                vec3 pL = c.pos[P[0]], pR = c.pos[P[ns]], pv = in->co[F->v];
                vec3 d = edge_dir(in, c.fan_edge[ebase[fi] + bidx[j]], F->v);
                vec3 M = v3_add(pv, v3_scale(d, v3_dot(v3_sub(v3_scale(v3_add(pL, pR), 0.5f), pv), d)));
                cs[j] = v3_sub(v3_add(pL, pR), M);
            }
            S = cs[0];
            rad = v3_len(v3_sub(c.pos[ring[0]], S));
            for (uint32_t j = 1; j < m && sphere; j++) sphere = v3_len(v3_sub(cs[j], S)) < 1e-4f * (rad + 1e-6f);
            for (uint32_t j = 0; j < ringn && sphere; j++)
                sphere = fabsf(v3_len(v3_sub(c.pos[ring[j]], S)) - rad) < 1e-3f * (rad + 1e-6f);
        }
        // A three-edge corner whose profiles share their center: the superellipsoid |x|^r + |y|^r + |z|^r = 1 in the
        // frame of the profiles' half axes (Blender snaps its corner pattern onto it); the circle case is the sphere
        bool sellip = false;
        mat4 Ab = mat4_identity(), Ai = mat4_identity();
        vec3 S3 = v3(0, 0, 0);
        if (m == 3) {
            vec3 cs3[3], ax[3];
            bool same = true;
            for (uint32_t j = 0; j < 3; j++) {
                const uint32_t* P = &prof[(size_t)(ebase[fi] + bidx[j]) * (ns + 1)];
                vec3 pL = c.pos[P[0]], pR = c.pos[P[ns]], pv = in->co[F->v];
                vec3 d = edge_dir(in, c.fan_edge[ebase[fi] + bidx[j]], F->v);
                vec3 M = v3_add(pv, v3_scale(d, v3_dot(v3_sub(v3_scale(v3_add(pL, pR), 0.5f), pv), d)));
                cs3[j] = v3_sub(v3_add(pL, pR), M);
            }
            S3 = cs3[0];
            float sz = v3_len(v3_sub(c.pos[ring[0]], S3)) + 1e-9f;
            for (uint32_t j = 1; j < 3; j++) same &= v3_len(v3_sub(cs3[j], S3)) < 1e-4f * sz;
            if (same) {
                // half axes: from the center to each boundary vertex's... the profile ends: L_0 - S, R_0 - S, R_1 - S
                const uint32_t* P0 = &prof[(size_t)(ebase[fi] + bidx[0]) * (ns + 1)];
                const uint32_t* P1 = &prof[(size_t)(ebase[fi] + bidx[1]) * (ns + 1)];
                ax[0] = v3_sub(c.pos[P0[0]], S3);
                ax[1] = v3_sub(c.pos[P0[ns]], S3);
                ax[2] = v3_sub(c.pos[P1[ns]], S3);
                Ab = mat4_identity();
                for (int k2 = 0; k2 < 3; k2++) {
                    Ab.m[k2 * 4 + 0] = ax[k2].x;
                    Ab.m[k2 * 4 + 1] = ax[k2].y;
                    Ab.m[k2 * 4 + 2] = ax[k2].z;
                }
                sellip = mat4_inverse(Ab, &Ai) && fabsf(mat4_det3(Ab)) > 1e-12f * sz * sz * sz;
            }
        }
        if (sellip) sphere = false;
        // faces between ring t and t + 1, built as quads (and the center)
        uint32_t (*quads)[4] = malloc(sizeof *quads * (size_t)m * (size_t)(ns * ns + 4));
        uint32_t nq = 0;
        for (int t = 0; t < R && quads; t++) {
            uint32_t so = (uint32_t)(ns - 2 * t), si = (uint32_t)(ns - 2 * t - 2);
            uint32_t *O = rings[t], *I = rings[t + 1];
            for (uint32_t j = 0; j < m; j++) {
                // corner quad at the corner of side j + 1 (outer index (j + 1) * so), inner corner (j + 1) * si
                uint32_t oc = ((j + 1) * so) % rcount[t];
                uint32_t ic = si ? ((j + 1) * si) % rcount[t + 1] : 0;
                quads[nq][0] = O[(oc + rcount[t] - 1) % rcount[t]];
                quads[nq][1] = O[oc];
                quads[nq][2] = O[(oc + 1) % rcount[t]];
                quads[nq][3] = I[ic];
                nq++;
                // side quads along side j + 1: outer points oc + 1 .. oc + so - 1, inner ic .. ic + si
                for (uint32_t s = 1; s + 1 < so; s++) {
                    uint32_t o1 = (oc + s) % rcount[t], o2 = (oc + s + 1) % rcount[t];
                    uint32_t i1 = si ? (ic + s - 1) % rcount[t + 1] : 0, i2 = si ? (ic + s) % rcount[t + 1] : 0;
                    quads[nq][0] = O[o1];
                    quads[nq][1] = O[o2];
                    quads[nq][2] = I[i2];
                    quads[nq][3] = I[i1];
                    nq++;
                }
            }
        }
        // relaxation
        for (int it = 0; it < 30 && quads; it++) {
            for (int t = 1; t <= R; t++)
                for (uint32_t q = 0; q < rcount[t]; q++) {
                    uint32_t id = rings[t][q];
                    vec3 sum = v3(0, 0, 0);
                    int n = 0;
                    for (uint32_t k2 = 0; k2 < nq; k2++)
                        for (int a = 0; a < 4; a++)
                            if (quads[k2][a] == id) {
                                sum = v3_add(sum, c.pos[quads[k2][(a + 1) % 4]]);
                                sum = v3_add(sum, c.pos[quads[k2][(a + 3) % 4]]);
                                n += 2;
                            }
                    if (ns % 2 && t == R) { // the center polygon's neighbors
                        sum = v3_add(sum, c.pos[rings[t][(q + 1) % rcount[t]]]);
                        sum = v3_add(sum, c.pos[rings[t][(q + rcount[t] - 1) % rcount[t]]]);
                        n += 2;
                    }
                    if (n) c.pos[id] = v3_scale(sum, 1.0f / (float)n);
                    if (sphere) c.pos[id] = v3_add(S, v3_scale(v3_norm(v3_sub(c.pos[id], S)), rad));
                    if (sellip) {
                        vec3 q3 = mat4_mul_dir(Ai, v3_sub(c.pos[id], S3));
                        double sum = pow(fabs(q3.x), r) + pow(fabs(q3.y), r) + pow(fabs(q3.z), r);
                        if (sum > 1e-20) q3 = v3_scale(q3, (float)pow(sum, -1.0 / r));
                        c.pos[id] = v3_add(S3, mat4_mul_dir(Ab, q3));
                    }
                }
        }
        if (!sphere && !sellip) { // bulge the relaxed (flat) patch toward the corner like the profiles bulge
            vec3 pv = in->co[F->v];
            const uint32_t* P = &prof[(size_t)(ebase[fi] + bidx[0]) * (ns + 1)];
            vec3 chord = v3_scale(v3_add(c.pos[P[0]], c.pos[P[ns]]), 0.5f);
            vec3 mid = c.pos[P[ns / 2]];
            if (ns % 2) mid = v3_scale(v3_add(c.pos[P[ns / 2]], c.pos[P[ns / 2 + 1]]), 0.5f);
            float denom = v3_len(v3_sub(pv, chord));
            float beta = denom > 1e-9f ? v3_len(v3_sub(mid, chord)) / denom : 0.0f;
            vec3 bc = v3(0, 0, 0);
            for (uint32_t j = 0; j < m; j++) bc = v3_add(bc, c.pos[ring[j * ns]]);
            bc = v3_scale(bc, 1.0f / (float)m);
            for (int t = 1; t <= R; t++) {
                float w = (float)t / (float)(R + (ns % 2 ? 1 : 0));
                w = 1.0f - (1.0f - w) * (1.0f - w);
                for (uint32_t q = 0; q < rcount[t]; q++) {
                    uint32_t id = rings[t][q];
                    c.pos[id] = v3_add(c.pos[id], v3_scale(v3_sub(pv, bc), beta * w * 0.5f));
                }
            }
        }
        for (uint32_t k2 = 0; quads && k2 < nq; k2++) {
            uint32_t q[4], qn = 0;
            for (int a = 0; a < 4; a++) {
                uint32_t o = OUTV(quads[k2][a]);
                if (!qn || q[qn - 1] != o) q[qn++] = o;
            }
            while (qn > 1 && q[qn - 1] == q[0]) qn--;
            if (qn >= 3) mb_face(&b, q, NULL, qn, mat, fl);
        }
        if (ns % 2 && rings[R]) { // center polygon
            uint32_t vv[256];
            for (uint32_t q = 0; q < rcount[R] && q < 256; q++) vv[q] = OUTV(rings[R][q]);
            mb_face(&b, vv, NULL, rcount[R], mat, fl);
        }
        free(quads);
        for (int t = 0; t <= R; t++) free(rings[t]);
        free(rings);
        free(rcount);
    }
#undef OUTV
    // edge attributes of the edges that stay (unbeveled, both ends kept)
    {
        uint32_t* amap = malloc(sizeof *amap * (nv ? nv : 1));
        if (amap) {
            for (uint32_t v = 0; v < nv; v++) amap[v] = c.bv_of[v] < 0 ? omap[v] : UINT32_MAX;
            mb_edge_attrs_from(&b, in, amap);
            free(amap);
        }
    }
    free(omap);
    free(prof);
    free(ebase);
    free(face_chain_start);
    free(face_chain_len);
    ok = mb_finish(&b, out);
    if (ok && bs->harden && !out->wn.on) { // Harden Normals: the new faces take the normals of the faces beside them
        MeshWeightedNormal wn;
        mesh_wnormal_defaults(&wn);
        wn.on = true;
        wn.face_influence = true;
        mesh_set_wnormal(out, &wn);
    }
done:
    mod_edge_faces_free(&c.t);
    free(c.vl_first);
    free(c.vl);
    free(c.fn);
    free(c.bev);
    free(c.off);
    free(c.bv_of);
    free(c.fans);
    free(c.fan_loop);
    free(c.fan_edge);
    free(c.chain_first);
    free(c.chain);
    free(c.pos);
    free(c.dir);
    free(c.is_bv);
    free(c.src_v);
    free(c.bv_after);
    free(c.bv_before);
    return ok;
}
