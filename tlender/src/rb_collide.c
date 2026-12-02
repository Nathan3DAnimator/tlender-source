// Narrowphase of the rigid body solver (rb_engine.h): contact points between two shapes.
// - Hull vs hull (boxes, cylinders, cones, mesh hulls) and hull vs triangle: separating axis test over the face
//   normals of both and the edge pairs that make a face of the Minkowski difference (Gauss map pruning, Gregorius
//   2013), then the incident face clipped against the reference face (Sutherland-Hodgman) or one edge-edge point.
// - Spheres and capsules (a core point / segment with a radius) by closest points: analytic between themselves,
//   GJK against hulls and triangles, the face planes when the core is inside.
// - Meshes: the triangles under the other shape's bounds (BVH), with the normals of internal edges snapped to the
//   face normal (no bumps sliding over a tessellated floor). Compounds: their children.
#include <float.h>
#include <stdlib.h>
#include <string.h>

#include "rb_engine.h"

#define MAX_COLLECT 64

typedef struct Collect {
    int n;
    RbPoint p[MAX_COLLECT];
} Collect;

static void collect_add(Collect* c, vec3 pa, vec3 pb, vec3 n, uint32_t id) {
    if (c->n >= MAX_COLLECT) {
        // Full: replace the shallowest if this one is deeper
        float sep = v3_dot(n, v3_sub(pb, pa));
        int worst = 0;
        for (int i = 1; i < c->n; i++)
            if (c->p[i].sep > c->p[worst].sep) worst = i;
        if (sep >= c->p[worst].sep) return;
        c->p[worst] = (RbPoint){ pa, pb, n, sep, id };
        return;
    }
    c->p[c->n++] = (RbPoint){ pa, pb, n, v3_dot(n, v3_sub(pb, pa)), id };
}

// --- Closest points --------------------------------------------------------------------------------------------------
static void closest_segments(vec3 p1, vec3 q1, vec3 p2, vec3 q2, float* s, float* t) { // Ericson 5.1.9
    vec3 d1 = v3_sub(q1, p1), d2 = v3_sub(q2, p2), r = v3_sub(p1, p2);
    float a = v3_dot(d1, d1), e = v3_dot(d2, d2), f = v3_dot(d2, r);
    if (a <= 1e-12f && e <= 1e-12f) {
        *s = *t = 0.0f;
        return;
    }
    if (a <= 1e-12f) {
        *s = 0.0f;
        *t = rb_clampf(f / e, 0.0f, 1.0f);
        return;
    }
    float c = v3_dot(d1, r);
    if (e <= 1e-12f) {
        *t = 0.0f;
        *s = rb_clampf(-c / a, 0.0f, 1.0f);
        return;
    }
    float b = v3_dot(d1, d2), den = a * e - b * b;
    *s = den > 1e-12f ? rb_clampf((b * f - c * e) / den, 0.0f, 1.0f) : 0.0f;
    *t = (b * *s + f) / e;
    if (*t < 0.0f) {
        *t = 0.0f;
        *s = rb_clampf(-c / a, 0.0f, 1.0f);
    } else if (*t > 1.0f) {
        *t = 1.0f;
        *s = rb_clampf((b - c) / a, 0.0f, 1.0f);
    }
}

static vec3 lerp3(vec3 a, vec3 b, float t) { return v3_add(a, v3_scale(v3_sub(b, a), t)); }

// --- Convex cores for GJK --------------------------------------------------------------------------------------------
typedef struct Cvx {
    int kind;          // 0 point, 1 segment, 2 hull, 3 triangle
    vec3 p[3];         // point / segment / triangle (frame of the query)
    const RbHull* hull;
    rbx xf;            // hull's placement in the frame of the query
} Cvx;

static vec3 cvx_support(const Cvx* c, vec3 d) {
    switch (c->kind) {
    case 0: return c->p[0];
    case 1: return v3_dot(c->p[0], d) >= v3_dot(c->p[1], d) ? c->p[0] : c->p[1];
    case 3: {
        float a = v3_dot(c->p[0], d), b = v3_dot(c->p[1], d), e = v3_dot(c->p[2], d);
        return a >= b ? (a >= e ? c->p[0] : c->p[2]) : (b >= e ? c->p[1] : c->p[2]);
    }
    default: return rbx_point(c->xf, rb_hull_support(c->hull, rbq_irot(c->xf.q, d)));
    }
}

typedef struct SVert {
    vec3 w, a, b;
} SVert;

// Closest point of the simplex to the origin; keeps the vertices of its feature (barycentric weights in bc).
static vec3 simplex_closest(SVert* v, int* n, float* bc) {
    if (*n == 1) {
        bc[0] = 1.0f;
        return v[0].w;
    }
    if (*n == 2) {
        vec3 a = v[0].w, ab = v3_sub(v[1].w, a);
        float den = v3_dot(ab, ab), t = den > 1e-20f ? -v3_dot(a, ab) / den : 0.0f;
        if (t <= 0.0f) {
            *n = 1;
            bc[0] = 1.0f;
            return a;
        }
        if (t >= 1.0f) {
            v[0] = v[1];
            *n = 1;
            bc[0] = 1.0f;
            return v[0].w;
        }
        bc[0] = 1.0f - t, bc[1] = t;
        return v3_add(a, v3_scale(ab, t));
    }
    if (*n == 3) {
        vec3 a = v[0].w, b = v[1].w, c = v[2].w;
        vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_scale(a, -1.0f);
        float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
        if (d1 <= 0.0f && d2 <= 0.0f) {
            *n = 1;
            bc[0] = 1.0f;
            return a;
        }
        vec3 bp = v3_scale(b, -1.0f);
        float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) {
            v[0] = v[1];
            *n = 1;
            bc[0] = 1.0f;
            return b;
        }
        float vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
            float t = d1 / (d1 - d3);
            *n = 2;
            bc[0] = 1.0f - t, bc[1] = t;
            return v3_add(a, v3_scale(ab, t));
        }
        vec3 cp = v3_scale(c, -1.0f);
        float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
        if (d6 >= 0.0f && d5 <= d6) {
            v[0] = v[2];
            *n = 1;
            bc[0] = 1.0f;
            return c;
        }
        float vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
            float t = d2 / (d2 - d6);
            v[1] = v[2];
            *n = 2;
            bc[0] = 1.0f - t, bc[1] = t;
            return v3_add(a, v3_scale(ac, t));
        }
        float va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
            float t = (d4 - d3) / ((d4 - d3) + (d5 - d6));
            v[0] = v[1];
            v[1] = v[2];
            *n = 2;
            bc[0] = 1.0f - t, bc[1] = t;
            return v3_add(b, v3_scale(v3_sub(c, b), t));
        }
        float den = 1.0f / (va + vb + vc), sv = vb * den, sw = vc * den;
        bc[0] = 1.0f - sv - sw, bc[1] = sv, bc[2] = sw;
        return v3_add(a, v3_add(v3_scale(ab, sv), v3_scale(ac, sw)));
    }
    // Tetrahedron: the closest of the faces the origin is outside of (none: inside)
    static const int faces[4][4] = { { 0, 1, 2, 3 }, { 0, 2, 3, 1 }, { 0, 3, 1, 2 }, { 1, 3, 2, 0 } };
    float best = FLT_MAX;
    SVert bv[3];
    int bn = 0;
    float bbc[3] = { 0, 0, 0 };
    vec3 bp = v3(0, 0, 0);
    bool outside_any = false;
    for (int f = 0; f < 4; f++) {
        vec3 a = v[faces[f][0]].w, b = v[faces[f][1]].w, c = v[faces[f][2]].w, d = v[faces[f][3]].w;
        vec3 nrm = v3_cross(v3_sub(b, a), v3_sub(c, a));
        float sp = v3_dot(v3_scale(a, -1.0f), nrm), sd = v3_dot(v3_sub(d, a), nrm);
        if (!(sp * sd < 0.0f || fabsf(sd) < 1e-14f)) continue;
        outside_any = true;
        SVert t[3] = { v[faces[f][0]], v[faces[f][1]], v[faces[f][2]] };
        int tn = 3;
        float tbc[3];
        vec3 p = simplex_closest(t, &tn, tbc);
        float l = v3_dot(p, p);
        if (l < best) {
            best = l;
            bn = tn;
            memcpy(bv, t, sizeof bv);
            memcpy(bbc, tbc, sizeof bbc);
            bp = p;
        }
    }
    if (!outside_any) return v3(0, 0, 0); // inside: n stays 4
    memcpy(v, bv, sizeof(SVert) * (size_t)bn);
    *n = bn;
    memcpy(bc, bbc, sizeof bbc);
    return bp;
}

// Distance between the cores; witness points pa, pb. 0 when they overlap.
static float gjk(const Cvx* A, const Cvx* B, vec3* pa, vec3* pb) {
    SVert v[4];
    int n = 1;
    float bc[4] = { 1, 0, 0, 0 };
    vec3 d = v3_sub(cvx_support(A, v3(1, 0, 0)), cvx_support(B, v3(-1, 0, 0)));
    v[0].a = cvx_support(A, v3(1, 0, 0));
    v[0].b = cvx_support(B, v3(-1, 0, 0));
    v[0].w = d;
    vec3 c = d;
    for (int it = 0; it < 40; it++) {
        float c2 = v3_dot(c, c);
        if (c2 < 1e-14f) break;
        vec3 dir = v3_scale(c, -1.0f);
        SVert s;
        s.a = cvx_support(A, dir);
        s.b = cvx_support(B, v3_scale(dir, -1.0f));
        s.w = v3_sub(s.a, s.b);
        // No progress toward the origin: c is the closest point
        if (c2 - v3_dot(c, s.w) <= 1e-6f * c2 + 1e-12f) break;
        bool dup = false;
        for (int i = 0; i < n; i++) dup |= rb_len2(v3_sub(v[i].w, s.w)) < 1e-14f;
        if (dup || n == 4) break;
        v[n++] = s;
        vec3 nc = simplex_closest(v, &n, bc);
        if (n == 4) { // origin inside
            c = v3(0, 0, 0);
            break;
        }
        if (v3_dot(nc, nc) >= c2) break; // numerical stall
        c = nc;
    }
    vec3 a = v3(0, 0, 0), b = v3(0, 0, 0);
    if (n == 4) {
        *pa = *pb = v[0].a;
        return 0.0f;
    }
    // Weights of the final simplex (recomputed: the loop may have stopped before solving it again)
    SVert t[4];
    memcpy(t, v, sizeof(SVert) * (size_t)n);
    int tn = n;
    vec3 cc = simplex_closest(t, &tn, bc);
    if (tn == 4) {
        *pa = *pb = v[0].a;
        return 0.0f;
    }
    for (int i = 0; i < tn; i++) {
        a = v3_add(a, v3_scale(t[i].a, bc[i]));
        b = v3_add(b, v3_scale(t[i].b, bc[i]));
    }
    *pa = a;
    *pb = b;
    return v3_len(cc);
}

static Cvx shape_core(const RbShape* s, rbx xf) {
    Cvx c;
    memset(&c, 0, sizeof c);
    c.xf = xf;
    if (s->kind == RBK_SPHERE) {
        c.kind = 0;
        c.p[0] = xf.p;
    } else if (s->kind == RBK_CAPSULE) {
        c.kind = 1;
        vec3 ax = rbq_rot(xf.q, v3(0, 0, s->half_h));
        c.p[0] = v3_sub(xf.p, ax);
        c.p[1] = v3_add(xf.p, ax);
    } else {
        c.kind = 2;
        c.hull = &s->hull;
    }
    return c;
}

float rb_gjk_distance(const RbShape* a, rbx xa, const RbShape* b, rbx xb, vec3* pa, vec3* pb) {
    Cvx A = shape_core(a, xa), B = shape_core(b, xb);
    vec3 qa, qb;
    float d = gjk(&A, &B, &qa, &qb);
    if (pa) *pa = qa;
    if (pb) *pb = qb;
    return d;
}

// --- Hulls in a common frame (SAT) ----------------------------------------------------------------------------------
// A hull as seen in A's space: vertices, face planes and the edges' face normals, transformed once.
#define VIEW_MAX 256
typedef struct HView {
    const RbHull* h;
    int nv, nf;
    vec3 v[VIEW_MAX];
    vec3 fn[VIEW_MAX];
    float fd[VIEW_MAX];
    vec3 centre;
    rbx t;             // hull space to the common frame
    bool flat;         // a triangle: no Gauss map pruning
} HView;

static void hview_make(HView* hv, const RbHull* h, rbx t) {
    hv->h = h;
    hv->t = t;
    hv->flat = false;
    hv->nv = h->vert_count < VIEW_MAX ? h->vert_count : VIEW_MAX;
    hv->nf = h->face_count < VIEW_MAX ? h->face_count : VIEW_MAX;
    vec3 c = v3(0, 0, 0);
    for (int i = 0; i < hv->nv; i++) {
        hv->v[i] = rbx_point(t, h->verts[i]);
        c = v3_add(c, hv->v[i]);
    }
    hv->centre = v3_scale(c, 1.0f / (float)(hv->nv > 0 ? hv->nv : 1));
    for (int f = 0; f < hv->nf; f++) {
        hv->fn[f] = rbq_rot(t.q, h->faces[f].n);
        hv->fd[f] = h->faces[f].d + v3_dot(hv->fn[f], t.p);
    }
}

static vec3 hview_support(const HView* hv, vec3 d) {
    if (hv->h->vert_count > 32 && hv->h->adj) return rbx_point(hv->t, rb_hull_support(hv->h, rbq_irot(hv->t.q, d)));
    int best = 0;
    float bd = v3_dot(hv->v[0], d);
    for (int i = 1; i < hv->nv; i++) {
        float x = v3_dot(hv->v[i], d);
        if (x > bd) bd = x, best = i;
    }
    return hv->v[best];
}

typedef struct SatResult {
    float sep;
    int type;          // 0 face of A, 1 face of B, 2 edges
    int fa, fb;        // face (type 0/1) or edges (type 2)
    vec3 axis;         // edges: A to B
} SatResult;

static bool minkowski_face(vec3 a, vec3 b, vec3 c, vec3 d) {
    vec3 bxa = v3_cross(b, a), dxc = v3_cross(d, c);
    float cba = v3_dot(c, bxa), dba = v3_dot(d, bxa), adc = v3_dot(a, dxc), bdc = v3_dot(b, dxc);
    return cba * dba < 0.0f && adc * bdc < 0.0f && cba * bdc > 0.0f;
}

// Separating axis test; stops early (returns false) when separated by more than margin.
static bool sat(const HView* A, const HView* B, float margin, SatResult* r) {
    r->sep = -FLT_MAX;
    float best_face = -FLT_MAX;
    for (int f = 0; f < A->nf; f++) {
        float s = v3_dot(A->fn[f], hview_support(B, v3_scale(A->fn[f], -1.0f))) - A->fd[f];
        if (s > margin) return false;
        if (s > r->sep) r->sep = s, r->type = 0, r->fa = f;
    }
    for (int f = 0; f < B->nf; f++) {
        float s = v3_dot(B->fn[f], hview_support(A, v3_scale(B->fn[f], -1.0f))) - B->fd[f];
        if (s > margin) return false;
        if (s > r->sep + 1e-5f) r->sep = s, r->type = 1, r->fb = f;
    }
    best_face = r->sep;
    const RbHull* ha = A->h;
    const RbHull* hb = B->h;
    float best_edge = -FLT_MAX;
    int bea = -1, beb = -1;
    vec3 bax = v3(0, 0, 0);
    for (int ea = 0; ea < ha->edge_count; ea++) {
        int a0 = ha->edges[2 * ea], a1 = ha->edges[2 * ea + 1];
        if (a0 >= A->nv || a1 >= A->nv) continue;
        int fa1 = ha->edge_faces[2 * ea], fa2 = ha->edge_faces[2 * ea + 1];
        if (fa1 < 0 || fa2 < 0 || fa1 >= A->nf || fa2 >= A->nf) continue;
        vec3 pa = A->v[a0], da = v3_sub(A->v[a1], pa);
        for (int eb = 0; eb < hb->edge_count; eb++) {
            int b0 = hb->edges[2 * eb], b1 = hb->edges[2 * eb + 1];
            if (b0 >= B->nv || b1 >= B->nv) continue;
            int fb1 = hb->edge_faces[2 * eb], fb2 = hb->edge_faces[2 * eb + 1];
            if (fb1 < 0 || fb2 < 0 || fb1 >= B->nf || fb2 >= B->nf) continue;
            if (!A->flat && !B->flat &&
                !minkowski_face(A->fn[fa1], A->fn[fa2], v3_scale(B->fn[fb1], -1.0f), v3_scale(B->fn[fb2], -1.0f)))
                continue;
            vec3 pb = B->v[b0], db = v3_sub(B->v[b1], pb);
            vec3 ax = v3_cross(da, db);
            float l = v3_len(ax);
            if (l < 1e-5f * sqrtf(v3_dot(da, da) * v3_dot(db, db))) continue; // parallel
            ax = v3_scale(ax, 1.0f / l);
            if (v3_dot(ax, v3_sub(pa, A->centre)) < 0.0f) ax = v3_scale(ax, -1.0f);
            float s = v3_dot(ax, v3_sub(pb, pa));
            if (A->flat || B->flat) {
                // Without the Gauss map the edge axis must also separate the whole shapes along it
                s = v3_dot(ax, hview_support(B, v3_scale(ax, -1.0f))) - v3_dot(ax, hview_support(A, ax));
            }
            if (s > margin) return false;
            if (s > best_edge) best_edge = s, bea = ea, beb = eb, bax = ax;
        }
    }
    // Faces win unless an edge pair is clearly better (stable manifolds)
    if (bea >= 0 && best_edge > best_face + 1e-3f + 0.05f * fabsf(best_face)) {
        r->sep = best_edge;
        r->type = 2;
        r->fa = bea;
        r->fb = beb;
        r->axis = bax;
    }
    return true;
}

// Clips poly (n points) by the plane dot(nrm, p) <= d.
static int clip_poly(const vec3* in, int n, vec3* out, vec3 nrm, float d) {
    int m = 0;
    if (n == 0) return 0;
    vec3 a = in[n - 1];
    float da = v3_dot(nrm, a) - d;
    for (int i = 0; i < n; i++) {
        vec3 b = in[i];
        float db = v3_dot(nrm, b) - d;
        if (da <= 0.0f && db <= 0.0f) {
            out[m++] = b;
        } else if (da <= 0.0f && db > 0.0f) {
            out[m++] = lerp3(a, b, da / (da - db));
        } else if (da > 0.0f && db <= 0.0f) {
            out[m++] = lerp3(a, b, da / (da - db));
            out[m++] = b;
        }
        if (m >= VIEW_MAX - 2) break;
        a = b;
        da = db;
    }
    return m;
}

// Contact points of a SAT result, in A's frame (the caller transforms), normals A to B.
static void sat_manifold(const HView* A, const HView* B, const SatResult* r, float margin, Collect* out, uint32_t id_base) {
    if (r->type == 2) {
        const RbHull* ha = A->h;
        const RbHull* hb = B->h;
        vec3 a0 = A->v[ha->edges[2 * r->fa]], a1 = A->v[ha->edges[2 * r->fa + 1]];
        vec3 b0 = B->v[hb->edges[2 * r->fb]], b1 = B->v[hb->edges[2 * r->fb + 1]];
        float s, t;
        closest_segments(a0, a1, b0, b1, &s, &t);
        vec3 pa = lerp3(a0, a1, s), pb = lerp3(b0, b1, t);
        collect_add(out, pa, pb, r->axis, id_base | 0x8000u | (uint32_t)(r->fa & 0x7f) << 7 | (uint32_t)(r->fb & 0x7f));
        return;
    }
    const HView* R = r->type == 0 ? A : B;
    const HView* I = r->type == 0 ? B : A;
    int rf = r->type == 0 ? r->fa : r->fb;
    vec3 rn = R->fn[rf];
    float rd = R->fd[rf];
    // Incident face: the most anti-parallel one
    int inc = 0;
    float bd = FLT_MAX;
    for (int f = 0; f < I->nf; f++) {
        float d = v3_dot(I->fn[f], rn);
        if (d < bd) bd = d, inc = f;
    }
    vec3 poly[VIEW_MAX], tmp[VIEW_MAX];
    const RbFace* IF = &I->h->faces[inc];
    int n = 0;
    for (int k = 0; k < IF->count && n < VIEW_MAX - 2; k++) {
        int vi = I->h->fv[IF->first + k];
        if (vi < I->nv) poly[n++] = I->v[vi];
    }
    const RbFace* RF = &R->h->faces[rf];
    for (int k = 0; k < RF->count && n > 0; k++) {
        int i0 = R->h->fv[RF->first + k], i1 = R->h->fv[RF->first + (k + 1) % RF->count];
        if (i0 >= R->nv || i1 >= R->nv) continue;
        vec3 e = v3_sub(R->v[i1], R->v[i0]);
        vec3 side = v3_norm(v3_cross(e, rn));
        n = clip_poly(poly, n, tmp, side, v3_dot(side, R->v[i0]));
        memcpy(poly, tmp, sizeof(vec3) * (size_t)n);
    }
    for (int k = 0; k < n; k++) {
        float dist = v3_dot(rn, poly[k]) - rd;
        if (dist > margin) continue;
        vec3 on_ref = v3_sub(poly[k], v3_scale(rn, dist));
        uint32_t id = id_base | (uint32_t)(r->type) << 14 | (uint32_t)(rf & 0x7f) << 7 | (uint32_t)(k & 0x7f);
        if (r->type == 0) collect_add(out, on_ref, poly[k], rn, id);
        else collect_add(out, poly[k], on_ref, v3_scale(rn, -1.0f), id);
    }
}

// --- Points to world, with the roundings ---------------------------------------------------------------------------
static void collect_to_world(Collect* c, int from, rbx t, float ra, float rb) {
    for (int i = from; i < c->n; i++) {
        RbPoint* p = &c->p[i];
        p->n = rbq_rot(t.q, p->n);
        p->pa = v3_add(rbx_point(t, p->pa), v3_scale(p->n, ra));
        p->pb = v3_sub(rbx_point(t, p->pb), v3_scale(p->n, rb));
        p->sep = v3_dot(p->n, v3_sub(p->pb, p->pa));
    }
}

static void collect_flip(Collect* c, int from) {
    for (int i = from; i < c->n; i++) {
        vec3 t = c->p[i].pa;
        c->p[i].pa = c->p[i].pb;
        c->p[i].pb = t;
        c->p[i].n = v3_scale(c->p[i].n, -1.0f);
    }
}

// --- Pairs -----------------------------------------------------------------------------------------------------------
// Hull a vs hull b (both rounded by their radius), points into out (world).
static void collide_hulls(const RbHull* ha, rbx xa, float ra, const RbHull* hb, rbx xb, float rb, float margin, Collect* out,
                          bool b_flat, uint32_t id) {
    HView A, B;
    hview_make(&A, ha, rbx_identity());
    hview_make(&B, hb, rbx_rel(xa, xb));
    B.flat = b_flat;
    SatResult r;
    float m = margin + ra + rb;
    if (!sat(&A, &B, m, &r)) return;
    int from = out->n;
    sat_manifold(&A, &B, &r, m, out, id);
    collect_to_world(out, from, xa, ra, rb);
}

// Face contact of two boxes (ODE's dBoxBox): the reference face of box P (half extents ph) on axis ax, its outward
// sign sg toward Q; the incident face of Q (axes = columns of Q, centre q, in P's frame) is the one most against the
// normal, clipped to the reference face's rectangle; the points within m above it count. back: P is B, and rel (B in
// A's frame) brings the points and the normal to A's frame (pa on A, pb on B, normal from A to B).
static void box_clip(const float ph[3], int ax, float sg, const rbm3* Q, vec3 q, const float qh[3], float m, const rbx* back,
                     Collect* out, uint32_t id) {
    vec3 n = v3(0, 0, 0);
    v3_set(&n, ax, sg);
    int k = 0;
    float best = -1.0f, dk = 0.0f;
    for (int j = 0; j < 3; j++) {
        float d = v3_dot(rbm3_col(Q, j), n);
        if (fabsf(d) > best) best = fabsf(d), k = j, dk = d;
    }
    vec3 c = v3_add(q, v3_scale(rbm3_col(Q, k), (dk > 0.0f ? -1.0f : 1.0f) * qh[k]));
    int u = (k + 1) % 3, v = (k + 2) % 3;
    vec3 U = v3_scale(rbm3_col(Q, u), qh[u]), V = v3_scale(rbm3_col(Q, v), qh[v]);
    vec3 poly[9] = { v3_add(c, v3_add(U, V)), v3_add(c, v3_sub(V, U)), v3_sub(c, v3_add(U, V)), v3_add(c, v3_sub(U, V)) };
    int np = 4;
    for (int a = 0; a < 3 && np; a++) {
        if (a == ax) continue;
        for (int sgn = -1; sgn <= 1 && np; sgn += 2) {
            vec3 tmp[9];
            int nt = 0;
            for (int i = 0; i < np; i++) {
                vec3 p0 = poly[i], p1 = poly[(i + 1) % np];
                float d0 = (float)sgn * v3_get(p0, a) - ph[a], d1 = (float)sgn * v3_get(p1, a) - ph[a];
                if (d0 <= 0.0f) tmp[nt++] = p0;
                if ((d0 <= 0.0f) != (d1 <= 0.0f) && nt < 9) tmp[nt++] = lerp3(p0, p1, d0 / (d0 - d1));
            }
            memcpy(poly, tmp, sizeof(vec3) * (size_t)nt);
            np = nt;
        }
    }
    for (int i = 0; i < np; i++) {
        vec3 p = poly[i];
        float s = sg * v3_get(p, ax) - ph[ax];
        if (s > m) continue;
        vec3 r = p;
        v3_set(&r, ax, sg * ph[ax]);
        uint32_t pid = id | 0x4000u | (uint32_t)((ax * 2 + (sg > 0.0f)) << 8) | (uint32_t)(k << 4) | (uint32_t)i;
        if (!back) collect_add(out, r, p, n, pid);
        else collect_add(out, rbx_point(*back, p), rbx_point(*back, r), rbq_rot(back->q, v3_scale(n, -1.0f)), pid);
    }
}

// Box vs box: the 15 axes in closed form (Gottschalk's OBB test) in A's frame, then the face clipping above.
// The box hull's faces are -x, +x, -y, +y, -z, +z (rb_shape_box).
static void collide_boxes(const RbShape* sa, rbx xa, const RbShape* sb, rbx xb, float margin, Collect* out, uint32_t id) {
    rbx rel = rbx_rel(xa, xb);
    rbm3 R = rbm3_from_q(rel.q), AR;
    vec3 t = rel.p, a = sa->box_half, b = sb->box_half;
    float ah[3] = { a.x, a.y, a.z }, bh[3] = { b.x, b.y, b.z }, tv[3] = { t.x, t.y, t.z };
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) AR.m[i][j] = fabsf(R.m[i][j]) + 1e-6f;
    float m = margin + sa->radius + sb->radius;
    SatResult r;
    r.sep = -FLT_MAX;
    // Faces of A
    for (int i = 0; i < 3; i++) {
        float rb = bh[0] * AR.m[i][0] + bh[1] * AR.m[i][1] + bh[2] * AR.m[i][2];
        float s = fabsf(tv[i]) - ah[i] - rb;
        if (s > m) return;
        if (s > r.sep) r.sep = s, r.type = 0, r.fa = 2 * i + (tv[i] > 0.0f);
    }
    // Faces of B (B's face that looks at A)
    for (int j = 0; j < 3; j++) {
        float d = tv[0] * R.m[0][j] + tv[1] * R.m[1][j] + tv[2] * R.m[2][j];
        float ra = ah[0] * AR.m[0][j] + ah[1] * AR.m[1][j] + ah[2] * AR.m[2][j];
        float s = fabsf(d) - ra - bh[j];
        if (s > m) return;
        if (s > r.sep + 1e-5f) r.sep = s, r.type = 1, r.fb = 2 * j + (d < 0.0f);
    }
    float best_face = r.sep;
    // Edges: L = e_i x b_j
    float best_edge = -FLT_MAX;
    int bi = -1, bj = -1;
    vec3 bl = v3(0, 0, 0);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            vec3 ei = v3((float)(i == 0), (float)(i == 1), (float)(i == 2)), bjv = rbm3_col(&R, j);
            vec3 L = v3_cross(ei, bjv);
            float len = v3_len(L);
            if (len < 1e-5f) continue;
            L = v3_scale(L, 1.0f / len);
            float ra = fabsf(L.x) * ah[0] + fabsf(L.y) * ah[1] + fabsf(L.z) * ah[2];
            float rbb = 0.0f;
            for (int k = 0; k < 3; k++) rbb += fabsf(v3_dot(L, rbm3_col(&R, k))) * bh[k];
            float d = v3_dot(t, L);
            float s = fabsf(d) - ra - rbb;
            if (s > m) return;
            if (s > best_edge) best_edge = s, bi = i, bj = j, bl = d < 0.0f ? v3_scale(L, -1.0f) : L;
        }
    int from = out->n;
    if (bi >= 0 && best_edge > best_face + 1e-3f + 0.05f * fabsf(best_face)) {
        // Supporting edges: A's along e_bi toward B, B's along b_bj toward A
        vec3 ca = v3(0, 0, 0), cb = t;
        for (int k = 0; k < 3; k++) {
            if (k != bi) v3_set(&ca, k, (v3_get(bl, k) > 0.0f ? 1.0f : -1.0f) * ah[k]);
            if (k != bj) {
                vec3 bk = rbm3_col(&R, k);
                cb = v3_add(cb, v3_scale(bk, (v3_dot(bk, bl) > 0.0f ? -1.0f : 1.0f) * bh[k]));
            }
        }
        vec3 ea = v3((float)(bi == 0), (float)(bi == 1), (float)(bi == 2)), eb = rbm3_col(&R, bj);
        vec3 a0 = v3_sub(ca, v3_scale(ea, ah[bi])), a1 = v3_add(ca, v3_scale(ea, ah[bi]));
        vec3 b0 = v3_sub(cb, v3_scale(eb, bh[bj])), b1 = v3_add(cb, v3_scale(eb, bh[bj]));
        float s, u;
        closest_segments(a0, a1, b0, b1, &s, &u);
        collect_add(out, lerp3(a0, a1, s), lerp3(b0, b1, u), bl, id | 0x8000u | (uint32_t)(bi * 3 + bj));
    } else if (r.type == 0) {
        box_clip(ah, r.fa / 2, (r.fa & 1) ? 1.0f : -1.0f, &R, t, bh, m, NULL, out, id);
    } else {
        rbm3 RT; // A in B's frame
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) RT.m[i][j] = R.m[j][i];
        vec3 ta = v3_scale(rbm3_mul(&RT, t), -1.0f);
        box_clip(bh, r.fb / 2, (r.fb & 1) ? 1.0f : -1.0f, &RT, ta, ah, m, &rel, out, id | 0x2000u);
    }
    collect_to_world(out, from, xa, sa->radius, sb->radius);
}

// Core point / segment (sphere, capsule) of radius rc vs a hull (with its rounding rh) at xh.
static void collide_core_hull(const Cvx* core, float rc, const RbHull* h, rbx xh, float rh, float margin, Collect* out,
                              uint32_t id) {
    Cvx H;
    memset(&H, 0, sizeof H);
    H.kind = 2;
    H.hull = h;
    H.xf = xh;
    vec3 pa, pb;
    float dist = gjk(core, &H, &pa, &pb);
    float m = margin + rc + rh;
    if (dist > m) return;
    if (dist > 1e-5f) {
        vec3 n = v3_scale(v3_sub(pb, pa), 1.0f / dist);
        if (core->kind == 1) {
            // A capsule lying on a face: both ends of the segment against that face
            vec3 axis = v3_norm(v3_sub(core->p[1], core->p[0]));
            vec3 nl = rbq_irot(xh.q, v3_scale(n, -1.0f));
            int bf = -1;
            float ba = 0.995f;
            for (int f = 0; f < h->face_count; f++) {
                float al = v3_dot(h->faces[f].n, nl);
                if (al > ba) ba = al, bf = f;
            }
            if (bf >= 0 && fabsf(v3_dot(axis, n)) < 0.05f) {
                vec3 seg[2] = { rbx_ipoint(xh, core->p[0]), rbx_ipoint(xh, core->p[1]) };
                const RbFace* F = &h->faces[bf];
                float t0 = 0.0f, t1 = 1.0f;
                vec3 d = v3_sub(seg[1], seg[0]);
                bool ok = true;
                for (int k = 0; k < F->count && ok; k++) {
                    vec3 v0 = h->verts[h->fv[F->first + k]], v1 = h->verts[h->fv[F->first + (k + 1) % F->count]];
                    vec3 side = v3_norm(v3_cross(v3_sub(v1, v0), F->n));
                    float s0 = v3_dot(side, v3_sub(seg[0], v0)), sd = v3_dot(side, d);
                    // keep s0 + t * sd <= 0
                    if (fabsf(sd) < 1e-12f) {
                        if (s0 > 0.0f) ok = false;
                    } else {
                        float t = -s0 / sd;
                        if (sd > 0.0f) t1 = rb_minf(t1, t);
                        else t0 = rb_maxf(t0, t);
                    }
                }
                if (ok && t1 > t0 + 1e-4f) {
                    int from = out->n;
                    float ts[2] = { t0, t1 };
                    for (int k = 0; k < 2; k++) {
                        vec3 p = lerp3(seg[0], seg[1], ts[k]);
                        float s = v3_dot(F->n, p) - F->d;
                        if (s - rc - rh > margin) continue;
                        vec3 q = v3_sub(p, v3_scale(F->n, s));
                        collect_add(out, p, q, v3_scale(F->n, -1.0f), id | (uint32_t)k);
                    }
                    collect_to_world(out, from, xh, rc, rh);
                    return;
                }
            }
        }
        int from = out->n;
        collect_add(out, pa, pb, n, id);
        // pa, pb are already in the world: only the roundings
        for (int i = from; i < out->n; i++) {
            out->p[i].pa = v3_add(out->p[i].pa, v3_scale(n, rc));
            out->p[i].pb = v3_sub(out->p[i].pb, v3_scale(n, rh));
            out->p[i].sep = v3_dot(n, v3_sub(out->p[i].pb, out->p[i].pa));
        }
        return;
    }
    // The core is inside the hull: the face it is least deep under
    vec3 lp[2];
    int np = core->kind == 1 ? 2 : 1;
    for (int i = 0; i < np; i++) lp[i] = rbx_ipoint(xh, core->p[i]);
    int bf = 0;
    float bs = -FLT_MAX;
    for (int f = 0; f < h->face_count; f++) {
        float s = v3_dot(h->faces[f].n, lp[0]) - h->faces[f].d;
        if (np == 2) s = rb_minf(s, v3_dot(h->faces[f].n, lp[1]) - h->faces[f].d);
        if (s > bs) bs = s, bf = f;
    }
    const RbFace* F = &h->faces[bf];
    int from = out->n;
    for (int i = 0; i < np; i++) {
        float s = v3_dot(F->n, lp[i]) - F->d;
        if (np == 2 && s - rc - rh > margin) continue;
        vec3 q = v3_sub(lp[i], v3_scale(F->n, s));
        collect_add(out, lp[i], q, v3_scale(F->n, -1.0f), id | (uint32_t)i);
    }
    collect_to_world(out, from, xh, rc, rh);
}

static void collide_cores(const Cvx* a, float ra, const Cvx* b, float rb, float margin, Collect* out, uint32_t id) {
    float m = margin + ra + rb;
    vec3 pa, pb;
    if (a->kind == 1 && b->kind == 1) {
        vec3 da = v3_sub(a->p[1], a->p[0]), db = v3_sub(b->p[1], b->p[0]);
        float la = v3_len(da), lb = v3_len(db);
        if (la > 1e-6f && lb > 1e-6f && fabsf(v3_dot(da, db)) > 0.995f * la * lb) {
            // Parallel capsules: the overlap of the segments, both ends
            vec3 u = v3_scale(da, 1.0f / la);
            float t0 = v3_dot(v3_sub(b->p[0], a->p[0]), u), t1 = v3_dot(v3_sub(b->p[1], a->p[0]), u);
            float lo = rb_maxf(0.0f, rb_minf(t0, t1)), hi = rb_minf(la, rb_maxf(t0, t1));
            if (hi > lo + 1e-4f) {
                int from = out->n;
                float ts[2] = { lo, hi };
                for (int k = 0; k < 2; k++) {
                    vec3 p = v3_add(a->p[0], v3_scale(u, ts[k]));
                    float s = rb_clampf(v3_dot(v3_sub(p, b->p[0]), db) / (lb * lb), 0.0f, 1.0f);
                    vec3 q = lerp3(b->p[0], b->p[1], s);
                    vec3 d = v3_sub(q, p);
                    float l = v3_len(d);
                    if (l - ra - rb > margin || l < 1e-6f) continue;
                    vec3 n = v3_scale(d, 1.0f / l);
                    collect_add(out, v3_add(p, v3_scale(n, ra)), v3_sub(q, v3_scale(n, rb)), n, id | (uint32_t)k);
                }
                if (out->n > from) return;
            }
        }
        float s, t;
        closest_segments(a->p[0], a->p[1], b->p[0], b->p[1], &s, &t);
        pa = lerp3(a->p[0], a->p[1], s);
        pb = lerp3(b->p[0], b->p[1], t);
    } else if (a->kind == 1 || b->kind == 1) {
        const Cvx* seg = a->kind == 1 ? a : b;
        vec3 c = a->kind == 1 ? b->p[0] : a->p[0];
        vec3 d = v3_sub(seg->p[1], seg->p[0]);
        float den = v3_dot(d, d), t = den > 1e-12f ? rb_clampf(v3_dot(v3_sub(c, seg->p[0]), d) / den, 0.0f, 1.0f) : 0.0f;
        vec3 q = v3_add(seg->p[0], v3_scale(d, t));
        if (a->kind == 1) pa = q, pb = c;
        else pa = c, pb = q;
    } else {
        pa = a->p[0];
        pb = b->p[0];
    }
    vec3 d = v3_sub(pb, pa);
    float l = v3_len(d);
    if (l > m) return;
    vec3 n = l > 1e-7f ? v3_scale(d, 1.0f / l) : v3(0, 0, 1);
    collect_add(out, v3_add(pa, v3_scale(n, ra)), v3_sub(pb, v3_scale(n, rb)), n, id);
}

// A convex child shape (sphere, capsule, hull) vs a triangle (mesh space), rounded by rt. Points in mesh space.
static void collide_convex_tri(const RbShape* s, rbx xs, vec3 t0, vec3 t1, vec3 t2, float rt, float margin, Collect* out,
                               uint32_t id) {
    static int tri_fv[6] = { 0, 1, 2, 2, 1, 0 };
    static int tri_edges[6] = { 0, 1, 1, 2, 0, 2 };
    static int tri_ef[6] = { 0, 1, 0, 1, 1, 0 };
    RbHull th;
    vec3 tv[3] = { t0, t1, t2 };
    RbFace tf[2];
    vec3 n = v3_norm(v3_cross(v3_sub(t1, t0), v3_sub(t2, t0)));
    if (v3_dot(n, n) < 0.5f) return; // degenerate
    tf[0] = (RbFace){ n, v3_dot(n, t0), 0, 3 };
    tf[1] = (RbFace){ v3_scale(n, -1.0f), -v3_dot(n, t0), 3, 3 };
    memset(&th, 0, sizeof th);
    th.vert_count = 3;
    th.face_count = 2;
    th.edge_count = 3;
    th.verts = tv;
    th.faces = tf;
    th.fv = tri_fv;
    th.edges = tri_edges;
    th.edge_faces = tri_ef;
    if (s->kind == RBK_HULL) {
        collide_hulls(&s->hull, xs, s->radius, &th, rbx_identity(), rt, margin, out, true, id);
        return;
    }
    Cvx c = shape_core(s, xs);
    collide_core_hull(&c, s->radius, &th, rbx_identity(), rt, margin, out, id);
}

static bool aabb_overlap(vec3 alo, vec3 ahi, vec3 blo, vec3 bhi) {
    return alo.x <= bhi.x && ahi.x >= blo.x && alo.y <= bhi.y && ahi.y >= blo.y && alo.z <= bhi.z && ahi.z >= blo.z;
}

static void shape_bounds_in(const RbShape* s, rbx t, vec3* lo, vec3* hi) {
    vec3 c = v3_scale(v3_add(s->lo, s->hi), 0.5f), e = v3_scale(v3_sub(s->hi, s->lo), 0.5f);
    rbm3 r = rbm3_from_q(t.q);
    vec3 wc = rbx_point(t, c);
    vec3 we = v3(fabsf(r.m[0][0]) * e.x + fabsf(r.m[0][1]) * e.y + fabsf(r.m[0][2]) * e.z,
                 fabsf(r.m[1][0]) * e.x + fabsf(r.m[1][1]) * e.y + fabsf(r.m[1][2]) * e.z,
                 fabsf(r.m[2][0]) * e.x + fabsf(r.m[2][1]) * e.y + fabsf(r.m[2][2]) * e.z);
    *lo = v3_sub(wc, we);
    *hi = v3_add(wc, we);
}

// Convex s at xs vs mesh m at xm: points into out (world), normals from s to the mesh.
static void collide_convex_mesh(const RbShape* s, rbx xs, const RbShape* ms, rbx xm, float margin, Collect* out, uint32_t id) {
    const RbMesh* m = &ms->mesh;
    if (!m->node_count) return;
    rbx rel = rbx_rel(xm, xs); // s in mesh space
    vec3 lo, hi;
    shape_bounds_in(s, rel, &lo, &hi);
    float g = margin + ms->radius;
    lo = v3_sub(lo, v3(g, g, g));
    hi = v3_add(hi, v3(g, g, g));
    int stack[64], sp = 0;
    stack[sp++] = 0;
    int from = out->n;
    vec3 sc = rel.p;
    while (sp) {
        const RbBvhNode* nd = &m->nodes[stack[--sp]];
        if (!aabb_overlap(lo, hi, nd->lo, nd->hi)) continue;
        if (nd->left >= 0) {
            if (sp < 62) {
                stack[sp++] = nd->left;
                stack[sp++] = nd->left + 1;
            }
            continue;
        }
        for (int i = 0; i < nd->count; i++) {
            int t = m->items[-nd->left - 1 + i];
            const uint32_t* v = &m->tris[3 * t];
            vec3 a = m->verts[v[0]], b = m->verts[v[1]], c = m->verts[v[2]];
            vec3 tlo = rb_vmin(a, rb_vmin(b, c)), thi = rb_vmax(a, rb_vmax(b, c));
            if (!aabb_overlap(lo, hi, tlo, thi)) continue;
            int k0 = out->n;
            collide_convex_tri(s, rel, a, b, c, ms->radius, margin, out, id ^ (uint32_t)t * 2654435761u);
            // Internal edges: a normal off the face only from a boundary or a concave edge
            vec3 fnrm = m->tri_n[t];
            float side = v3_dot(fnrm, v3_sub(sc, a)) >= 0.0f ? 1.0f : -1.0f;
            vec3 face_out = v3_scale(fnrm, side); // toward the convex shape
            for (int k = k0; k < out->n; k++) {
                RbPoint* p = &out->p[k];
                float al = -v3_dot(p->n, face_out);
                if (al > 0.9999f) continue;
                // Where pb lies on the triangle (barycentric)
                vec3 q = v3_add(p->pb, v3_scale(p->n, ms->radius));
                vec3 v0 = v3_sub(b, a), v1 = v3_sub(c, a), v2 = v3_sub(q, a);
                float d00 = v3_dot(v0, v0), d01 = v3_dot(v0, v1), d11 = v3_dot(v1, v1), d20 = v3_dot(v2, v0),
                      d21 = v3_dot(v2, v1);
                float den = d00 * d11 - d01 * d01;
                if (den < 1e-20f) continue;
                float wv = (d11 * d20 - d01 * d21) / den, ww = (d00 * d21 - d01 * d20) / den, wu = 1.0f - wv - ww;
                const float eps = 1e-3f;
                uint8_t fl = m->tri_flags[t];
                // edge 0: a-b (ww ~ 0), edge 1: b-c (wu ~ 0), edge 2: c-a (wv ~ 0)
                bool e0 = ww < eps, e1 = wu < eps, e2 = wv < eps;
                bool snap = false;
                if (e0 && e1) snap = (fl & 1) && (fl & 2);
                else if (e1 && e2) snap = (fl & 2) && (fl & 4);
                else if (e0 && e2) snap = (fl & 1) && (fl & 4);
                else if (e0) snap = fl & 1;
                else if (e1) snap = fl & 2;
                else if (e2) snap = fl & 4;
                else snap = true; // inside the face: the face normal
                if (!snap) continue;
                vec3 nn = v3_scale(face_out, -1.0f);
                // Keep the deepest point of the shape along the face normal
                vec3 core_pa = v3_sub(p->pa, v3_scale(p->n, s->radius));
                p->n = nn;
                float d = v3_dot(face_out, v3_sub(core_pa, a)); // signed height of the core point over the face
                vec3 onf = v3_sub(core_pa, v3_scale(face_out, d));
                p->pa = v3_add(core_pa, v3_scale(nn, s->radius));
                p->pb = v3_sub(onf, v3_scale(nn, ms->radius));
                p->sep = v3_dot(nn, v3_sub(p->pb, p->pa));
            }
        }
    }
    // To world
    for (int i = from; i < out->n; i++) {
        RbPoint* p = &out->p[i];
        p->n = rbq_rot(xm.q, p->n);
        p->pa = rbx_point(xm, p->pa);
        p->pb = rbx_point(xm, p->pb);
        p->sep = v3_dot(p->n, v3_sub(p->pb, p->pa));
    }
}

// Sphere (A) vs box (B) in closed form: the closest point of the box to the centre, or the nearest face from inside.
static void collide_sphere_box(const RbShape* sp, rbx xs, const RbShape* bx, rbx xb, float margin, Collect* out, uint32_t id) {
    vec3 c = rbx_ipoint(xb, xs.p), h = bx->box_half;
    vec3 q = v3(rb_clampf(c.x, -h.x, h.x), rb_clampf(c.y, -h.y, h.y), rb_clampf(c.z, -h.z, h.z));
    vec3 d = v3_sub(c, q), n;
    float dist2 = rb_len2(d);
    if (dist2 > 1e-12f) {
        float dist = sqrtf(dist2);
        if (dist - sp->radius - bx->radius > margin) return;
        n = v3_scale(d, -1.0f / dist);
    } else { // the centre inside: out through the nearest face
        float hv[3] = { h.x, h.y, h.z }, cv[3] = { c.x, c.y, c.z }, best = FLT_MAX;
        int ax = 0;
        for (int i = 0; i < 3; i++) {
            float g = hv[i] - fabsf(cv[i]);
            if (g < best) best = g, ax = i;
        }
        float s = cv[ax] >= 0.0f ? 1.0f : -1.0f;
        q = c;
        v3_set(&q, ax, s * hv[ax]);
        n = v3(0, 0, 0);
        v3_set(&n, ax, -s);
    }
    int from = out->n;
    collect_add(out, c, q, n, id);
    collect_to_world(out, from, xb, sp->radius, bx->radius);
}

static void collide_convex(const RbShape* a, rbx xa, const RbShape* b, rbx xb, float margin, Collect* out, uint32_t id) {
    if (a->is_box && b->is_box) {
        collide_boxes(a, xa, b, xb, margin, out, id);
    } else if (a->kind == RBK_SPHERE && b->is_box) {
        collide_sphere_box(a, xa, b, xb, margin, out, id);
    } else if (a->is_box && b->kind == RBK_SPHERE) {
        int from = out->n;
        collide_sphere_box(b, xb, a, xa, margin, out, id);
        collect_flip(out, from);
    } else if (a->kind == RBK_HULL && b->kind == RBK_HULL) {
        collide_hulls(&a->hull, xa, a->radius, &b->hull, xb, b->radius, margin, out, false, id);
    } else if (a->kind == RBK_HULL) {
        Cvx cb = shape_core(b, xb);
        int from = out->n;
        collide_core_hull(&cb, b->radius, &a->hull, xa, a->radius, margin, out, id);
        collect_flip(out, from);
    } else if (b->kind == RBK_HULL) {
        Cvx ca = shape_core(a, xa);
        collide_core_hull(&ca, a->radius, &b->hull, xb, b->radius, margin, out, id);
    } else {
        Cvx ca = shape_core(a, xa), cb = shape_core(b, xb);
        collide_cores(&ca, a->radius, &cb, b->radius, margin, out, id);
    }
}

static void collide_any(const RbShape* a, rbx xa, const RbShape* b, rbx xb, float margin, Collect* out, uint32_t id, int depth) {
    if (depth > 4) return;
    if (a->kind == RBK_COMPOUND) {
        vec3 blo, bhi;
        shape_bounds_in(b, xb, &blo, &bhi);
        blo = v3_sub(blo, v3(margin, margin, margin));
        bhi = v3_add(bhi, v3(margin, margin, margin));
        for (int i = 0; i < a->child_count; i++) {
            rbx cx = rbx_mul(xa, a->children[i].xf);
            vec3 lo, hi;
            shape_bounds_in(a->children[i].shape, cx, &lo, &hi);
            if (!aabb_overlap(lo, hi, blo, bhi)) continue;
            collide_any(a->children[i].shape, cx, b, xb, margin, out, (id * 0x01000193u) ^ (uint32_t)(i + 1) * 0x9E3779B9u, depth + 1);
        }
        return;
    }
    if (b->kind == RBK_COMPOUND) {
        int from = out->n;
        collide_any(b, xb, a, xa, margin, out, id, depth);
        collect_flip(out, from);
        return;
    }
    if (a->kind == RBK_MESH && b->kind == RBK_MESH) return;
    if (a->kind == RBK_MESH) {
        int from = out->n;
        collide_convex_mesh(b, xb, a, xa, margin, out, id);
        collect_flip(out, from);
        return;
    }
    if (b->kind == RBK_MESH) {
        collide_convex_mesh(a, xa, b, xb, margin, out, id);
        return;
    }
    collide_convex(a, xa, b, xb, margin, out, id);
}

static int cmp_point_sep(const void* a, const void* b) {
    float x = ((const RbPoint*)a)->sep, y = ((const RbPoint*)b)->sep;
    return x < y ? -1 : x > y;
}

int rb_reduce_points(RbPoint* p, int n) {
    if (n <= RB_MAX_POINTS) return n;
    // The touching ones first: only the points within 2 cm of the deepest compete for the spread (with a large
    // speculative margin, far points would push out the real contact of a compound: chain links slipped through)
    qsort(p, (size_t)n, sizeof *p, cmp_point_sep);
    int band = 1;
    while (band < n && p[band].sep <= p[0].sep + 0.02f) band++;
    if (band <= RB_MAX_POINTS) return RB_MAX_POINTS; // the band and the nearest after it
    n = band;
    RbPoint keep[RB_MAX_POINTS];
    bool used[MAX_COLLECT] = { 0 };
    int k0 = 0;
    for (int i = 1; i < n; i++)
        if (p[i].sep < p[k0].sep) k0 = i;
    used[k0] = true;
    keep[0] = p[k0];
    vec3 a = p[k0].pa;
    int k1 = -1;
    float bd = -1.0f;
    for (int i = 0; i < n; i++) {
        if (used[i]) continue;
        float d = rb_len2(v3_sub(p[i].pa, a));
        if (d > bd) bd = d, k1 = i;
    }
    used[k1] = true;
    keep[1] = p[k1];
    vec3 b = p[k1].pa;
    int k2 = -1;
    bd = -1.0f;
    for (int i = 0; i < n; i++) {
        if (used[i]) continue;
        float d = rb_len2(v3_cross(v3_sub(b, a), v3_sub(p[i].pa, a)));
        if (d > bd) bd = d, k2 = i;
    }
    used[k2] = true;
    keep[2] = p[k2];
    vec3 c = p[k2].pa;
    // The fourth: the largest area added to the triangle (farthest outside one of its edges)
    vec3 nrm = v3_cross(v3_sub(b, a), v3_sub(c, a));
    int k3 = -1;
    bd = -FLT_MAX;
    vec3 tri[3] = { a, b, c };
    for (int i = 0; i < n; i++) {
        if (used[i]) continue;
        float best = -FLT_MAX;
        for (int e = 0; e < 3; e++) {
            vec3 e0 = tri[e], e1 = tri[(e + 1) % 3];
            float area = -v3_dot(v3_cross(v3_sub(e1, e0), v3_sub(p[i].pa, e0)), nrm);
            best = rb_maxf(best, area);
        }
        if (best > bd) bd = best, k3 = i;
    }
    keep[3] = p[k3];
    memcpy(p, keep, sizeof keep);
    return RB_MAX_POINTS;
}

int rb_collide(const RbShape* a, rbx xa, const RbShape* b, rbx xb, float margin, RbManifoldOut* out) {
    Collect c;
    c.n = 0;
    collide_any(a, xa, b, xb, margin, &c, 0, 0);
    int n = rb_reduce_points(c.p, c.n);
    out->count = n;
    memcpy(out->p, c.p, sizeof(RbPoint) * (size_t)n);
    return n;
}

// --- Rays ------------------------------------------------------------------------------------------------------------
static float ray_sphere(vec3 o, vec3 d, vec3 c, float r) {
    vec3 m = v3_sub(o, c);
    float b = v3_dot(m, d), cc = v3_dot(m, m) - r * r;
    if (cc > 0.0f && b > 0.0f) return -1.0f;
    float disc = b * b - cc;
    if (disc < 0.0f) return -1.0f;
    float t = -b - sqrtf(disc);
    return t < 0.0f ? 0.0f : t;
}

static float ray_shape_local(const RbShape* s, vec3 o, vec3 d, float maxt, vec3* nrm) {
    switch (s->kind) {
    case RBK_SPHERE: {
        float t = ray_sphere(o, d, v3(0, 0, 0), s->radius);
        if (t < 0.0f || t > maxt) return -1.0f;
        *nrm = v3_norm(v3_add(o, v3_scale(d, t)));
        return t;
    }
    case RBK_CAPSULE: {
        // Approximation: the closest of the two end spheres and the cylinder (sampled by the segment)
        float best = -1.0f;
        vec3 ends[2] = { v3(0, 0, -s->half_h), v3(0, 0, s->half_h) };
        for (int k = 0; k < 2; k++) {
            float t = ray_sphere(o, d, ends[k], s->radius);
            if (t >= 0.0f && t <= maxt && (best < 0.0f || t < best)) {
                best = t;
                *nrm = v3_norm(v3_sub(v3_add(o, v3_scale(d, t)), ends[k]));
            }
        }
        // Infinite cylinder around Z
        float a = d.x * d.x + d.y * d.y, b = o.x * d.x + o.y * d.y, c = o.x * o.x + o.y * o.y - s->radius * s->radius;
        if (a > 1e-12f) {
            float disc = b * b - a * c;
            if (disc >= 0.0f) {
                float t = (-b - sqrtf(disc)) / a;
                if (t >= 0.0f && t <= maxt) {
                    vec3 p = v3_add(o, v3_scale(d, t));
                    if (fabsf(p.z) <= s->half_h && (best < 0.0f || t < best)) {
                        best = t;
                        *nrm = v3_norm(v3(p.x, p.y, 0.0f));
                    }
                }
            }
        }
        return best;
    }
    case RBK_HULL: {
        float t0 = 0.0f, t1 = maxt;
        vec3 n0 = v3(0, 0, 1);
        for (int f = 0; f < s->hull.face_count; f++) {
            const RbFace* F = &s->hull.faces[f];
            float den = v3_dot(F->n, d), dist = F->d + s->radius - v3_dot(F->n, o);
            if (fabsf(den) < 1e-12f) {
                if (dist < 0.0f) return -1.0f;
                continue;
            }
            float t = dist / den;
            if (den < 0.0f) {
                if (t > t0) t0 = t, n0 = F->n;
            } else if (t < t1) {
                t1 = t;
            }
            if (t0 > t1) return -1.0f;
        }
        *nrm = n0;
        return t0;
    }
    case RBK_MESH: {
        const RbMesh* m = &s->mesh;
        float best = -1.0f;
        int stack[64], sp = 0;
        if (!m->node_count) return -1.0f;
        stack[sp++] = 0;
        vec3 inv = v3(fabsf(d.x) > 1e-12f ? 1.0f / d.x : 1e12f, fabsf(d.y) > 1e-12f ? 1.0f / d.y : 1e12f,
                      fabsf(d.z) > 1e-12f ? 1.0f / d.z : 1e12f);
        float lim = maxt;
        while (sp) {
            const RbBvhNode* nd = &m->nodes[stack[--sp]];
            float tx0 = (nd->lo.x - o.x) * inv.x, tx1 = (nd->hi.x - o.x) * inv.x;
            float ty0 = (nd->lo.y - o.y) * inv.y, ty1 = (nd->hi.y - o.y) * inv.y;
            float tz0 = (nd->lo.z - o.z) * inv.z, tz1 = (nd->hi.z - o.z) * inv.z;
            float tn = rb_maxf(rb_maxf(rb_minf(tx0, tx1), rb_minf(ty0, ty1)), rb_minf(tz0, tz1));
            float tf = rb_minf(rb_minf(rb_maxf(tx0, tx1), rb_maxf(ty0, ty1)), rb_maxf(tz0, tz1));
            if (tf < 0.0f || tn > tf || tn > lim) continue;
            if (nd->left >= 0) {
                if (sp < 62) {
                    stack[sp++] = nd->left;
                    stack[sp++] = nd->left + 1;
                }
                continue;
            }
            for (int i = 0; i < nd->count; i++) {
                int t = m->items[-nd->left - 1 + i];
                const uint32_t* v = &m->tris[3 * t];
                vec3 a = m->verts[v[0]], e1 = v3_sub(m->verts[v[1]], a), e2 = v3_sub(m->verts[v[2]], a);
                vec3 p = v3_cross(d, e2);
                float det = v3_dot(e1, p);
                if (fabsf(det) < 1e-14f) continue;
                float id = 1.0f / det;
                vec3 tv = v3_sub(o, a);
                float u = v3_dot(tv, p) * id;
                if (u < 0.0f || u > 1.0f) continue;
                vec3 q = v3_cross(tv, e1);
                float w = v3_dot(d, q) * id;
                if (w < 0.0f || u + w > 1.0f) continue;
                float tt = v3_dot(e2, q) * id;
                if (tt >= 0.0f && tt <= lim) {
                    lim = tt;
                    best = tt;
                    *nrm = m->tri_n[t];
                    if (v3_dot(*nrm, d) > 0.0f) *nrm = v3_scale(*nrm, -1.0f);
                }
            }
        }
        return best;
    }
    case RBK_COMPOUND: {
        float best = -1.0f;
        for (int i = 0; i < s->child_count; i++) {
            rbx cx = s->children[i].xf;
            vec3 lo = rbx_ipoint(cx, o), ld = rbq_irot(cx.q, d), n;
            float t = ray_shape_local(s->children[i].shape, lo, ld, best >= 0.0f ? best : maxt, &n);
            if (t >= 0.0f && (best < 0.0f || t < best)) {
                best = t;
                *nrm = rbq_rot(cx.q, n);
            }
        }
        return best;
    }
    }
    return -1.0f;
}

float rb_raycast(const RbShape* s, rbx xf, vec3 o, vec3 d, float maxt, vec3* normal) {
    vec3 n = v3(0, 0, 1);
    float t = ray_shape_local(s, rbx_ipoint(xf, o), rbq_irot(xf.q, d), maxt, &n);
    if (t >= 0.0f && normal) *normal = rbq_rot(xf.q, n);
    return t;
}
