// Rigid body shapes (rb_engine.h): spheres and capsules (a core point or segment with a radius), convex hulls with
// polygon faces (boxes, cylinders, cones and mesh hulls by quickhull), triangle meshes with a BVH, compounds; and
// their mass properties with Bullet's formulas (what Blender's rigid bodies use).
#include <float.h>
#include <stdlib.h>
#include <string.h>

#include "rb_engine.h"

#define RB_HULL_MAX_VERTS 128

static RbShape* shape_new(int kind) {
    RbShape* s = calloc(1, sizeof *s);
    if (s) s->kind = kind;
    return s;
}

static void hull_free(RbHull* h) {
    free(h->verts);
    free(h->faces);
    free(h->fv);
    free(h->edges);
    free(h->edge_faces);
    free(h->adj);
    free(h->adj_start);
    memset(h, 0, sizeof *h);
}

void rb_shape_free(RbShape* s) {
    if (!s) return;
    hull_free(&s->hull);
    free(s->mesh.verts);
    free(s->mesh.tris);
    free(s->mesh.tri_n);
    free(s->mesh.tri_flags);
    free(s->mesh.nodes);
    free(s->mesh.items);
    for (int i = 0; i < s->child_count; i++) rb_shape_free(s->children[i].shape);
    free(s->children);
    free(s);
}

size_t rb_shape_memory(const RbShape* s) {
    if (!s) return 0;
    size_t m = sizeof *s;
    const RbHull* h = &s->hull;
    m += (size_t)h->vert_count * (sizeof(vec3) + sizeof(int)) + (size_t)h->face_count * sizeof(RbFace) +
         (size_t)h->edge_count * 2 * sizeof(int) * 3;
    const RbMesh* me = &s->mesh;
    m += (size_t)me->vert_count * sizeof(vec3) + (size_t)me->tri_count * (12 + sizeof(vec3) + 1 + sizeof(int)) +
         (size_t)me->node_count * sizeof(RbBvhNode);
    for (int i = 0; i < s->child_count; i++) m += rb_shape_memory(s->children[i].shape) + sizeof(RbChild);
    return m;
}

// --- Hull bookkeeping -----------------------------------------------------------------------------------------------
// Edges and the vertex adjacency from the faces; bounds.
static void face_plane(RbHull* h, RbFace* f);

static bool hull_finish(RbShape* s) {
    RbHull* h = &s->hull;
    // Every face wound counter-clockwise seen from outside (normals away from the centre)
    vec3 c = v3(0, 0, 0);
    for (int v = 0; v < h->vert_count; v++) c = v3_add(c, h->verts[v]);
    c = v3_scale(c, 1.0f / (float)(h->vert_count > 0 ? h->vert_count : 1));
    for (int f = 0; f < h->face_count; f++) {
        RbFace* F = &h->faces[f];
        face_plane(h, F);
        if (F->d - v3_dot(F->n, c) >= 0.0f) continue;
        for (int i = 0, j = F->count - 1; i < j; i++, j--) {
            int t = h->fv[F->first + i];
            h->fv[F->first + i] = h->fv[F->first + j];
            h->fv[F->first + j] = t;
        }
        face_plane(h, F);
    }
    int nfv = 0;
    for (int f = 0; f < h->face_count; f++) nfv += h->faces[f].count;
    h->edges = malloc(sizeof(int) * 2 * (size_t)(nfv > 0 ? nfv : 1));
    h->edge_faces = malloc(sizeof(int) * 2 * (size_t)(nfv > 0 ? nfv : 1));
    if (!h->edges || !h->edge_faces) return false;
    h->edge_count = 0;
    for (int f = 0; f < h->face_count; f++) {
        const RbFace* F = &h->faces[f];
        for (int k = 0; k < F->count; k++) {
            int a = h->fv[F->first + k], b = h->fv[F->first + (k + 1) % F->count];
            if (a < b) { // each undirected edge once (its other face has it as b -> a)
                h->edges[2 * h->edge_count] = a;
                h->edges[2 * h->edge_count + 1] = b;
                h->edge_faces[2 * h->edge_count] = f;
                h->edge_faces[2 * h->edge_count + 1] = -1;
                h->edge_count++;
            }
        }
    }
    // The other face of each edge (it goes b -> a)
    for (int f = 0; f < h->face_count; f++) {
        const RbFace* F = &h->faces[f];
        for (int k = 0; k < F->count; k++) {
            int a = h->fv[F->first + k], b = h->fv[F->first + (k + 1) % F->count];
            if (a < b) continue;
            for (int e = 0; e < h->edge_count; e++)
                if (h->edges[2 * e] == b && h->edges[2 * e + 1] == a) {
                    h->edge_faces[2 * e + 1] = f;
                    break;
                }
        }
    }
    h->adj_start = calloc((size_t)h->vert_count + 1, sizeof(int));
    h->adj = malloc(sizeof(int) * 2 * (size_t)(h->edge_count > 0 ? h->edge_count : 1));
    if (!h->adj_start || !h->adj) return false;
    for (int e = 0; e < h->edge_count; e++) {
        h->adj_start[h->edges[2 * e] + 1]++;
        h->adj_start[h->edges[2 * e + 1] + 1]++;
    }
    for (int v = 0; v < h->vert_count; v++) h->adj_start[v + 1] += h->adj_start[v];
    int* fill = calloc((size_t)h->vert_count, sizeof(int));
    if (!fill) return false;
    for (int e = 0; e < h->edge_count; e++) {
        int a = h->edges[2 * e], b = h->edges[2 * e + 1];
        h->adj[h->adj_start[a] + fill[a]++] = b;
        h->adj[h->adj_start[b] + fill[b]++] = a;
    }
    free(fill);
    s->lo = v3(FLT_MAX, FLT_MAX, FLT_MAX);
    s->hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int v = 0; v < h->vert_count; v++) {
        s->lo = rb_vmin(s->lo, h->verts[v]);
        s->hi = rb_vmax(s->hi, h->verts[v]);
    }
    vec3 r = v3(s->radius, s->radius, s->radius);
    s->lo = v3_sub(s->lo, r);
    s->hi = v3_add(s->hi, r);
    return true;
}

vec3 rb_hull_support(const RbHull* h, vec3 d) {
    const vec3* v = h->verts;
    if (h->vert_count <= 32 || !h->adj) {
        int best = 0;
        float bd = v3_dot(v[0], d);
        for (int i = 1; i < h->vert_count; i++) {
            float t = v3_dot(v[i], d);
            if (t > bd) bd = t, best = i;
        }
        return v[best];
    }
    // Hill climbing on the vertex graph (convex: a local maximum is the maximum).
    int cur = 0;
    float bd = v3_dot(v[0], d);
    for (;;) {
        int next = -1;
        for (int k = h->adj_start[cur]; k < h->adj_start[cur + 1]; k++) {
            float t = v3_dot(v[h->adj[k]], d);
            if (t > bd + 1e-7f) bd = t, next = h->adj[k];
        }
        if (next < 0) return v[cur];
        cur = next;
    }
}

static bool hull_alloc(RbHull* h, int nv, int nf, int nfv) {
    h->verts = malloc(sizeof(vec3) * (size_t)nv);
    h->faces = malloc(sizeof(RbFace) * (size_t)nf);
    h->fv = malloc(sizeof(int) * (size_t)nfv);
    h->vert_count = nv;
    h->face_count = nf;
    return h->verts && h->faces && h->fv;
}

static void face_plane(RbHull* h, RbFace* f) {
    vec3 n = v3(0, 0, 0); // Newell
    for (int k = 0; k < f->count; k++) {
        vec3 a = h->verts[h->fv[f->first + k]], b = h->verts[h->fv[f->first + (k + 1) % f->count]];
        n.x += (a.y - b.y) * (a.z + b.z);
        n.y += (a.z - b.z) * (a.x + b.x);
        n.z += (a.x - b.x) * (a.y + b.y);
    }
    f->n = v3_norm(n);
    float d = -FLT_MAX;
    for (int k = 0; k < f->count; k++) d = rb_maxf(d, v3_dot(f->n, h->verts[h->fv[f->first + k]]));
    f->d = d;
}

RbShape* rb_shape_box(vec3 half) {
    RbShape* s = shape_new(RBK_HULL);
    if (!s) return NULL;
    RbHull* h = &s->hull;
    if (!hull_alloc(h, 8, 6, 24)) {
        rb_shape_free(s);
        return NULL;
    }
    for (int i = 0; i < 8; i++)
        h->verts[i] = v3(i & 1 ? half.x : -half.x, i & 2 ? half.y : -half.y, i & 4 ? half.z : -half.z);
    static const int quads[6][4] = { { 0, 4, 6, 2 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 2, 3, 1 }, { 4, 5, 7, 6 } };
    for (int f = 0; f < 6; f++) {
        h->faces[f].first = f * 4;
        h->faces[f].count = 4;
        for (int k = 0; k < 4; k++) h->fv[f * 4 + k] = quads[f][k];
        face_plane(h, &h->faces[f]);
    }
    s->is_box = true;
    s->box_half = half;
    if (!hull_finish(s)) {
        rb_shape_free(s);
        return NULL;
    }
    s->volume = 8.0f * half.x * half.y * half.z;
    rb_shape_mass_props(s);
    return s;
}

// Prism or pyramid around Z: a ring of `seg` vertices at z0 (and z1 for the prism, apex otherwise).
static RbShape* make_round(float r, float half_h, int seg, bool cone) {
    if (seg < 3) seg = 3;
    if (seg > 60) seg = 60;
    RbShape* s = shape_new(RBK_HULL);
    if (!s) return NULL;
    RbHull* h = &s->hull;
    int nv = cone ? seg + 1 : 2 * seg, nf = seg + (cone ? 1 : 2), nfv = cone ? seg + 3 * seg : 2 * seg + 4 * seg;
    if (!hull_alloc(h, nv, nf, nfv)) {
        rb_shape_free(s);
        return NULL;
    }
    // Circumscribed ring: the flat sides touch the true circle at their middles (inscribed would roll lower).
    float rr = r / cosf(TL_PI / (float)seg);
    for (int i = 0; i < seg; i++) {
        float a = 2.0f * TL_PI * ((float)i + 0.5f) / (float)seg;
        h->verts[i] = v3(rr * cosf(a), rr * sinf(a), -half_h);
        if (!cone) h->verts[seg + i] = v3(rr * cosf(a), rr * sinf(a), half_h);
    }
    if (cone) h->verts[seg] = v3(0, 0, half_h);
    int k = 0, f = 0;
    h->faces[f].first = k; // bottom (seen from below: clockwise in XY)
    h->faces[f].count = seg;
    for (int i = 0; i < seg; i++) h->fv[k++] = seg - 1 - i;
    f++;
    if (!cone) {
        h->faces[f].first = k;
        h->faces[f].count = seg;
        for (int i = 0; i < seg; i++) h->fv[k++] = seg + i;
        f++;
    }
    for (int i = 0; i < seg; i++) {
        int j = (i + 1) % seg;
        h->faces[f].first = k;
        if (cone) {
            h->faces[f].count = 3;
            h->fv[k++] = i;
            h->fv[k++] = j;
            h->fv[k++] = seg;
        } else {
            h->faces[f].count = 4;
            h->fv[k++] = i;
            h->fv[k++] = j;
            h->fv[k++] = seg + j;
            h->fv[k++] = seg + i;
        }
        f++;
    }
    h->face_count = f;
    for (int i = 0; i < f; i++) face_plane(h, &h->faces[i]);
    if (!hull_finish(s)) {
        rb_shape_free(s);
        return NULL;
    }
    return s;
}

RbShape* rb_shape_cylinder(float r, float half_h, int segments) {
    RbShape* s = make_round(r, half_h, segments, false);
    if (!s) return NULL;
    s->volume = TL_PI * r * r * 2.0f * half_h;
    // Bullet's btCylinderShapeZ inertia (exact cylinder)
    float m = 1.0f, r2 = r * r, h2 = 4.0f * half_h * half_h;
    float t1 = m / 12.0f * h2 + m / 4.0f * r2, t2 = m / 2.0f * r2;
    s->inertia = v3(t1, t1, t2);
    s->box_half = v3(r, r, half_h);
    return s;
}

RbShape* rb_shape_cone(float r, float half_h, int segments, float margin) {
    RbShape* s = make_round(r, half_h, segments, true);
    if (!s) return NULL;
    s->radius = margin; // Bullet's btConeShape keeps its margin outside
    s->lo = v3_sub(s->lo, v3(margin, margin, margin));
    s->hi = v3_add(s->hi, v3(margin, margin, margin));
    s->volume = TL_PI * r * r * 2.0f * half_h / 3.0f;
    s->box_half = v3(r + 2.0f * margin, r + 2.0f * margin, half_h + 2.0f * margin);
    vec3 b = s->box_half; // Bullet: box of the bounds (with the margin added once more)
    s->inertia = v3((b.y * b.y + b.z * b.z) / 3.0f, (b.x * b.x + b.z * b.z) / 3.0f, (b.x * b.x + b.y * b.y) / 3.0f);
    return s;
}

RbShape* rb_shape_sphere(float r) {
    RbShape* s = shape_new(RBK_SPHERE);
    if (!s) return NULL;
    s->radius = r;
    s->lo = v3(-r, -r, -r);
    s->hi = v3(r, r, r);
    s->volume = 4.0f / 3.0f * TL_PI * r * r * r;
    s->inertia = v3(0.4f * r * r, 0.4f * r * r, 0.4f * r * r);
    return s;
}

RbShape* rb_shape_capsule(float r, float half_h) {
    RbShape* s = shape_new(RBK_CAPSULE);
    if (!s) return NULL;
    s->radius = r;
    s->half_h = half_h;
    s->lo = v3(-r, -r, -r - half_h);
    s->hi = v3(r, r, r + half_h);
    s->volume = TL_PI * r * r * (2.0f * half_h + 4.0f / 3.0f * r);
    vec3 b = v3(r, r, r + half_h); // Bullet's btCapsuleShape: box of the bounds
    s->inertia = v3((b.y * b.y + b.z * b.z) / 3.0f, (b.x * b.x + b.z * b.z) / 3.0f, (b.x * b.x + b.y * b.y) / 3.0f);
    return s;
}

void rb_shape_mass_props(RbShape* s) {
    vec3 b;
    if (s->kind == RBK_SPHERE || s->kind == RBK_CAPSULE) return; // set at creation
    if (s->is_box) b = s->box_half;
    else b = v3_scale(v3_sub(s->hi, s->lo), 0.5f);
    s->inertia = v3((b.y * b.y + b.z * b.z) / 3.0f, (b.x * b.x + b.z * b.z) / 3.0f, (b.x * b.x + b.y * b.y) / 3.0f);
}

// --- Quickhull -------------------------------------------------------------------------------------------------------
typedef struct QFace {
    int v[3];
    vec3 n;
    float d;
    int head;   // first outside point (-1)
    bool alive;
} QFace;

typedef struct QH {
    const vec3* p;
    int n;
    QFace* f;
    int fn, fcap;
    int* next;  // outside point lists
    float eps;
} QH;

static int qh_face(QH* q, int a, int b, int c) {
    if (q->fn == q->fcap) {
        int cap = q->fcap ? q->fcap * 2 : 64;
        QFace* n = realloc(q->f, sizeof *n * (size_t)cap);
        if (!n) return -1;
        q->f = n;
        q->fcap = cap;
    }
    QFace* f = &q->f[q->fn];
    f->v[0] = a, f->v[1] = b, f->v[2] = c;
    f->n = v3_norm(v3_cross(v3_sub(q->p[b], q->p[a]), v3_sub(q->p[c], q->p[a])));
    f->d = v3_dot(f->n, q->p[a]);
    f->head = -1;
    f->alive = true;
    return q->fn++;
}

// Assigns point i to the first of faces [f0, f1) it is outside of (the farthest goes first in each list).
static void qh_assign(QH* q, int i, int f0, int f1) {
    int best = -1;
    float bd = q->eps;
    for (int f = f0; f < f1; f++) {
        if (!q->f[f].alive) continue;
        float d = v3_dot(q->f[f].n, q->p[i]) - q->f[f].d;
        if (d > bd) bd = d, best = f;
    }
    if (best < 0) return;
    QFace* F = &q->f[best];
    if (F->head >= 0 && v3_dot(F->n, q->p[F->head]) - F->d < bd) {
        q->next[i] = F->head;
        F->head = i;
    } else if (F->head >= 0) {
        q->next[i] = q->next[F->head];
        q->next[F->head] = i;
    } else {
        q->next[i] = -1;
        F->head = i;
    }
}

// Triangles of the hull of pts (indices into pts); returns the count or -1 (flat / no memory).
static int quickhull(const vec3* pts, int n, int** tris_out) {
    *tris_out = NULL;
    if (n < 4) return -1;
    vec3 lo = pts[0], hi = pts[0];
    for (int i = 1; i < n; i++) lo = rb_vmin(lo, pts[i]), hi = rb_vmax(hi, pts[i]);
    float ext = rb_maxf(hi.x - lo.x, rb_maxf(hi.y - lo.y, hi.z - lo.z));
    if (ext <= 0.0f) return -1;
    QH q = { pts, n, NULL, 0, 0, malloc(sizeof(int) * (size_t)n), 1e-5f * ext };
    if (!q.next) return -1;
    // Initial tetrahedron: the farthest pair among the axis extremes, then the farthest from its line and plane.
    int ext_i[6] = { 0, 0, 0, 0, 0, 0 };
    for (int i = 1; i < n; i++)
        for (int a = 0; a < 3; a++) {
            if (v3_get(pts[i], a) < v3_get(pts[ext_i[2 * a]], a)) ext_i[2 * a] = i;
            if (v3_get(pts[i], a) > v3_get(pts[ext_i[2 * a + 1]], a)) ext_i[2 * a + 1] = i;
        }
    int i0 = 0, i1 = 0;
    float bd = -1.0f;
    for (int a = 0; a < 6; a++)
        for (int b = a + 1; b < 6; b++) {
            float d = rb_len2(v3_sub(pts[ext_i[a]], pts[ext_i[b]]));
            if (d > bd) bd = d, i0 = ext_i[a], i1 = ext_i[b];
        }
    vec3 dir = v3_norm(v3_sub(pts[i1], pts[i0]));
    int i2 = -1;
    bd = q.eps * q.eps;
    for (int i = 0; i < n; i++) {
        vec3 r = v3_sub(pts[i], pts[i0]);
        vec3 perp = v3_sub(r, v3_scale(dir, v3_dot(r, dir)));
        float d = rb_len2(perp);
        if (d > bd) bd = d, i2 = i;
    }
    if (i2 < 0) {
        free(q.next);
        return -1;
    }
    vec3 pn = v3_norm(v3_cross(v3_sub(pts[i1], pts[i0]), v3_sub(pts[i2], pts[i0])));
    int i3 = -1;
    bd = q.eps;
    for (int i = 0; i < n; i++) {
        float d = fabsf(v3_dot(pn, v3_sub(pts[i], pts[i0])));
        if (d > bd) bd = d, i3 = i;
    }
    if (i3 < 0) {
        free(q.next);
        return -1;
    }
    if (v3_dot(pn, v3_sub(pts[i3], pts[i0])) > 0.0f) { // i3 above (i0 i1 i2): flip that face
        int t = i1;
        i1 = i2;
        i2 = t;
    }
    qh_face(&q, i0, i1, i2);
    qh_face(&q, i0, i3, i1);
    qh_face(&q, i1, i3, i2);
    qh_face(&q, i2, i3, i0);
    if (q.fn < 4) {
        free(q.f);
        free(q.next);
        return -1;
    }
    for (int i = 0; i < n; i++)
        if (i != i0 && i != i1 && i != i2 && i != i3) qh_assign(&q, i, 0, 4);
    int* vis = NULL;
    int vis_cap = 0;
    int* horizon = NULL;
    int hor_cap = 0;
    int* pending = NULL;
    int pend_cap = 0;
    for (int iter = 0; iter < 4 * n + 64; iter++) {
        // The face with the farthest outside point
        int fbest = -1;
        float fd = 0.0f;
        for (int f = 0; f < q.fn; f++) {
            if (!q.f[f].alive || q.f[f].head < 0) continue;
            float d = v3_dot(q.f[f].n, pts[q.f[f].head]) - q.f[f].d;
            if (d > fd) fd = d, fbest = f;
        }
        if (fbest < 0) break;
        int eye = q.f[fbest].head;
        vec3 e = pts[eye];
        // Visible faces
        int nvis = 0;
        for (int f = 0; f < q.fn; f++) {
            if (!q.f[f].alive || v3_dot(q.f[f].n, e) - q.f[f].d <= q.eps) continue;
            if (nvis == vis_cap) {
                vis_cap = vis_cap ? vis_cap * 2 : 64;
                int* nn = realloc(vis, sizeof(int) * (size_t)vis_cap);
                if (!nn) goto fail;
                vis = nn;
            }
            vis[nvis++] = f;
        }
        // Horizon: edges of visible faces whose reverse is not in a visible face
        int nh = 0;
        for (int a = 0; a < nvis; a++) {
            const QFace* F = &q.f[vis[a]];
            for (int k = 0; k < 3; k++) {
                int u = F->v[k], w = F->v[(k + 1) % 3];
                bool inner = false;
                for (int b = 0; b < nvis && !inner; b++) {
                    const QFace* G = &q.f[vis[b]];
                    for (int j = 0; j < 3; j++)
                        if (G->v[j] == w && G->v[(j + 1) % 3] == u) inner = true;
                }
                if (inner) continue;
                if (nh + 2 > hor_cap) {
                    hor_cap = hor_cap ? hor_cap * 2 : 64;
                    int* nn = realloc(horizon, sizeof(int) * (size_t)hor_cap);
                    if (!nn) goto fail;
                    horizon = nn;
                }
                horizon[nh++] = u;
                horizon[nh++] = w;
            }
        }
        // Points of the visible faces wait for the new faces
        int np = 0;
        for (int a = 0; a < nvis; a++) {
            QFace* F = &q.f[vis[a]];
            for (int i = F->head; i >= 0; i = q.next[i]) {
                if (i == eye) continue;
                if (np == pend_cap) {
                    pend_cap = pend_cap ? pend_cap * 2 : 256;
                    int* nn = realloc(pending, sizeof(int) * (size_t)pend_cap);
                    if (!nn) goto fail;
                    pending = nn;
                }
                pending[np++] = i;
            }
            F->alive = false;
            F->head = -1;
        }
        int first_new = q.fn;
        for (int h = 0; h < nh; h += 2)
            if (qh_face(&q, horizon[h], horizon[h + 1], eye) < 0) goto fail;
        for (int i = 0; i < np; i++) qh_assign(&q, pending[i], first_new, q.fn);
    }
    free(vis);
    free(horizon);
    free(pending);
    int alive = 0;
    for (int f = 0; f < q.fn; f++) alive += q.f[f].alive;
    int* tris = malloc(sizeof(int) * 3 * (size_t)alive);
    if (!tris) {
        free(q.f);
        free(q.next);
        return -1;
    }
    int k = 0;
    for (int f = 0; f < q.fn; f++)
        if (q.f[f].alive) memcpy(&tris[3 * k++], q.f[f].v, sizeof(int) * 3);
    free(q.f);
    free(q.next);
    *tris_out = tris;
    return alive;
fail:
    free(vis);
    free(horizon);
    free(pending);
    free(q.f);
    free(q.next);
    return -1;
}

// Hull shape from triangles: coplanar neighbours merged into polygons, vertices renumbered.
static RbShape* hull_from_tris(const vec3* pts, const int* tris, int nt, float radius) {
    vec3* tn = malloc(sizeof(vec3) * (size_t)nt);
    int* group = malloc(sizeof(int) * (size_t)nt);
    int* stack = malloc(sizeof(int) * (size_t)nt);
    int* bnd = malloc(sizeof(int) * 6 * (size_t)nt); // boundary edges (pairs) of a group
    int* remap = NULL;
    RbShape* s = NULL;
    if (!tn || !group || !stack || !bnd) goto done;
    for (int t = 0; t < nt; t++) {
        const int* v = &tris[3 * t];
        tn[t] = v3_norm(v3_cross(v3_sub(pts[v[1]], pts[v[0]]), v3_sub(pts[v[2]], pts[v[0]])));
        group[t] = -1;
    }
    int max_v = 0;
    for (int i = 0; i < 3 * nt; i++) max_v = tris[i] > max_v ? tris[i] : max_v;
    remap = malloc(sizeof(int) * (size_t)(max_v + 1));
    if (!remap) goto done;
    for (int i = 0; i <= max_v; i++) remap[i] = -1;
    int nv = 0;
    for (int i = 0; i < 3 * nt; i++)
        if (remap[tris[i]] < 0) remap[tris[i]] = nv++;
    s = shape_new(RBK_HULL);
    if (!s || !hull_alloc(&s->hull, nv, nt, 3 * nt)) goto fail;
    s->radius = radius;
    RbHull* h = &s->hull;
    for (int i = 0; i <= max_v; i++)
        if (remap[i] >= 0) h->verts[remap[i]] = pts[i];
    int nf = 0, nfv = 0;
    for (int t0 = 0; t0 < nt; t0++) {
        if (group[t0] >= 0) continue;
        // Flood fill of the coplanar neighbours (shared edge, same normal)
        int sp = 0, members = 0;
        stack[sp++] = t0;
        group[t0] = nf;
        int nb = 0;
        while (sp) {
            int t = stack[--sp];
            members++;
            for (int k = 0; k < 3; k++) {
                int u = tris[3 * t + k], w = tris[3 * t + (k + 1) % 3];
                int twin = -1;
                for (int o = 0; o < nt && twin < 0; o++) {
                    if (o == t) continue;
                    for (int j = 0; j < 3; j++)
                        if (tris[3 * o + j] == w && tris[3 * o + (j + 1) % 3] == u) twin = o;
                }
                if (twin >= 0 && v3_dot(tn[twin], tn[t0]) > 0.99995f) {
                    if (group[twin] < 0) {
                        group[twin] = nf;
                        stack[sp++] = twin;
                    }
                    if (group[twin] == nf) continue;
                }
                bnd[2 * nb] = u;
                bnd[2 * nb + 1] = w;
                nb++;
            }
        }
        // Chain the boundary into a loop
        RbFace* F = &h->faces[nf];
        F->first = nfv;
        F->count = 0;
        int start = bnd[0], cur = bnd[1];
        h->fv[nfv++] = remap[start];
        F->count++;
        for (int guard = 0; cur != start && guard < nb; guard++) {
            h->fv[nfv++] = remap[cur];
            F->count++;
            int nx = -1;
            for (int e = 0; e < nb; e++)
                if (bnd[2 * e] == cur) {
                    nx = bnd[2 * e + 1];
                    break;
                }
            if (nx < 0) break;
            cur = nx;
        }
        (void)members;
        face_plane(h, F);
        nf++;
    }
    h->face_count = nf;
    if (!hull_finish(s)) goto fail;
    goto done;
fail:
    rb_shape_free(s);
    s = NULL;
done:
    free(tn);
    free(group);
    free(stack);
    free(bnd);
    free(remap);
    return s;
}

static float hull_volume(const RbHull* h) {
    vec3 c = v3(0, 0, 0);
    for (int i = 0; i < h->vert_count; i++) c = v3_add(c, h->verts[i]);
    c = v3_scale(c, 1.0f / (float)(h->vert_count > 0 ? h->vert_count : 1));
    float vol = 0.0f;
    for (int f = 0; f < h->face_count; f++) {
        const RbFace* F = &h->faces[f];
        vec3 a = h->verts[h->fv[F->first]];
        for (int k = 1; k + 1 < F->count; k++) {
            vec3 b = h->verts[h->fv[F->first + k]], d = h->verts[h->fv[F->first + k + 1]];
            vol += v3_dot(v3_sub(a, c), v3_cross(v3_sub(b, c), v3_sub(d, c))) / 6.0f;
        }
    }
    return fabsf(vol);
}

RbShape* rb_shape_hull(const vec3* pts, int n, float radius) {
    int* tris = NULL;
    int nt = quickhull(pts, n, &tris);
    if (nt < 4) {
        free(tris);
        return NULL;
    }
    // Too many vertices: the supports along a Fibonacci sphere of directions, hulled again.
    int used = 0;
    {
        int max_v = 0;
        for (int i = 0; i < 3 * nt; i++) max_v = tris[i] > max_v ? tris[i] : max_v;
        uint8_t* mark = calloc((size_t)max_v + 1, 1);
        if (mark) {
            for (int i = 0; i < 3 * nt; i++) used += !mark[tris[i]], mark[tris[i]] = 1;
            free(mark);
        }
    }
    if (used > RB_HULL_MAX_VERTS) {
        int nd = RB_HULL_MAX_VERTS;
        vec3* sp = malloc(sizeof(vec3) * (size_t)nd);
        if (!sp) {
            free(tris);
            return NULL;
        }
        for (int k = 0; k < nd; k++) {
            float z = 1.0f - 2.0f * ((float)k + 0.5f) / (float)nd, r = sqrtf(rb_maxf(0.0f, 1.0f - z * z));
            float a = (float)k * 2.39996323f;
            vec3 d = v3(r * cosf(a), r * sinf(a), z);
            int best = tris[0];
            float bd = v3_dot(pts[best], d);
            for (int i = 0; i < 3 * nt; i++) {
                float t = v3_dot(pts[tris[i]], d);
                if (t > bd) bd = t, best = tris[i];
            }
            sp[k] = pts[best];
        }
        free(tris);
        RbShape* s = rb_shape_hull(sp, nd, radius);
        free(sp);
        return s;
    }
    RbShape* s = hull_from_tris(pts, tris, nt, radius);
    free(tris);
    if (!s) return NULL;
    s->volume = hull_volume(&s->hull);
    rb_shape_mass_props(s);
    return s;
}

// --- Triangle mesh ---------------------------------------------------------------------------------------------------
static void mesh_tri_bounds(const RbMesh* m, int t, vec3* lo, vec3* hi) {
    const uint32_t* v = &m->tris[3 * t];
    *lo = rb_vmin(m->verts[v[0]], rb_vmin(m->verts[v[1]], m->verts[v[2]]));
    *hi = rb_vmax(m->verts[v[0]], rb_vmax(m->verts[v[1]], m->verts[v[2]]));
}

typedef struct BvhTask {
    int node, first, count;
} BvhTask;

static bool mesh_build_bvh(RbMesh* m) {
    int nt = m->tri_count;
    free(m->nodes);
    free(m->items);
    m->nodes = malloc(sizeof(RbBvhNode) * (size_t)(2 * nt + 1));
    m->items = malloc(sizeof(int) * (size_t)(nt > 0 ? nt : 1));
    vec3* cen = malloc(sizeof(vec3) * (size_t)(nt > 0 ? nt : 1));
    BvhTask* stack = malloc(sizeof(BvhTask) * 128);
    if (!m->nodes || !m->items || !cen || !stack) {
        free(cen);
        free(stack);
        return false;
    }
    for (int t = 0; t < nt; t++) {
        m->items[t] = t;
        vec3 lo, hi;
        mesh_tri_bounds(m, t, &lo, &hi);
        cen[t] = v3_scale(v3_add(lo, hi), 0.5f);
    }
    m->node_count = 1;
    int sp = 0;
    stack[sp++] = (BvhTask){ 0, 0, nt };
    while (sp) {
        BvhTask tk = stack[--sp];
        RbBvhNode* nd = &m->nodes[tk.node];
        vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
        vec3 clo = lo, chi = hi;
        for (int i = tk.first; i < tk.first + tk.count; i++) {
            vec3 a, b;
            mesh_tri_bounds(m, m->items[i], &a, &b);
            lo = rb_vmin(lo, a), hi = rb_vmax(hi, b);
            clo = rb_vmin(clo, cen[m->items[i]]), chi = rb_vmax(chi, cen[m->items[i]]);
        }
        nd->lo = lo, nd->hi = hi;
        if (tk.count <= 4 || sp >= 120) {
            nd->left = -tk.first - 1;
            nd->count = tk.count;
            continue;
        }
        vec3 e = v3_sub(chi, clo);
        int ax = e.x > e.y ? (e.x > e.z ? 0 : 2) : (e.y > e.z ? 1 : 2);
        float mid = 0.5f * (v3_get(clo, ax) + v3_get(chi, ax));
        int i = tk.first, j = tk.first + tk.count - 1;
        while (i <= j) {
            if (v3_get(cen[m->items[i]], ax) < mid) i++;
            else {
                int t = m->items[i];
                m->items[i] = m->items[j];
                m->items[j--] = t;
            }
        }
        int nl = i - tk.first;
        if (nl == 0 || nl == tk.count) nl = tk.count / 2;
        nd->left = m->node_count;
        nd->count = 0;
        m->node_count += 2;
        stack[sp++] = (BvhTask){ nd->left, tk.first, nl };
        stack[sp++] = (BvhTask){ nd->left + 1, tk.first + nl, tk.count - nl };
    }
    free(cen);
    free(stack);
    return true;
}

static void mesh_refit(RbMesh* m) {
    for (int n = m->node_count - 1; n >= 0; n--) { // children come after their parent
        RbBvhNode* nd = &m->nodes[n];
        if (nd->left < 0) {
            vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
            for (int i = 0; i < nd->count; i++) {
                vec3 a, b;
                mesh_tri_bounds(m, m->items[-nd->left - 1 + i], &a, &b);
                lo = rb_vmin(lo, a), hi = rb_vmax(hi, b);
            }
            nd->lo = lo, nd->hi = hi;
        } else {
            nd->lo = rb_vmin(m->nodes[nd->left].lo, m->nodes[nd->left + 1].lo);
            nd->hi = rb_vmax(m->nodes[nd->left].hi, m->nodes[nd->left + 1].hi);
        }
    }
}

typedef struct EdgeRec {
    uint64_t key;
    int tri, e;
} EdgeRec;

static int cmp_edge(const void* a, const void* b) {
    const EdgeRec* x = a;
    const EdgeRec* y = b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return x->tri - y->tri;
}

static void mesh_normals_flags(RbMesh* m) {
    int nt = m->tri_count;
    for (int t = 0; t < nt; t++) {
        const uint32_t* v = &m->tris[3 * t];
        m->tri_n[t] = v3_norm(v3_cross(v3_sub(m->verts[v[1]], m->verts[v[0]]), v3_sub(m->verts[v[2]], m->verts[v[0]])));
        m->tri_flags[t] = 0;
    }
    EdgeRec* er = malloc(sizeof(EdgeRec) * 3 * (size_t)(nt > 0 ? nt : 1));
    if (!er) return;
    for (int t = 0; t < nt; t++)
        for (int e = 0; e < 3; e++) {
            uint32_t a = m->tris[3 * t + e], b = m->tris[3 * t + (e + 1) % 3];
            uint64_t lo = a < b ? a : b, hi = a < b ? b : a;
            er[3 * t + e] = (EdgeRec){ lo << 32 | hi, t, e };
        }
    qsort(er, 3 * (size_t)nt, sizeof *er, cmp_edge);
    for (int i = 0; i + 1 < 3 * nt; i++) {
        if (er[i].key != er[i + 1].key || (i + 2 < 3 * nt && er[i + 2].key == er[i].key)) continue;
        int t0 = er[i].tri, t1 = er[i + 1].tri;
        // Opposite vertex of each triangle below the other's plane: convex or flat edge
        uint32_t o1 = m->tris[3 * t1 + (er[i + 1].e + 2) % 3], o0 = m->tris[3 * t0 + (er[i].e + 2) % 3];
        vec3 p0 = m->verts[m->tris[3 * t0]], p1 = m->verts[m->tris[3 * t1]];
        bool ok0 = v3_dot(m->tri_n[t0], v3_sub(m->verts[o1], p0)) <= 1e-4f;
        bool ok1 = v3_dot(m->tri_n[t1], v3_sub(m->verts[o0], p1)) <= 1e-4f;
        if (ok0 && ok1) {
            m->tri_flags[t0] |= (uint8_t)(1u << er[i].e);
            m->tri_flags[t1] |= (uint8_t)(1u << er[i + 1].e);
        }
    }
    free(er);
}

static float mesh_volume(const RbMesh* m) {
    float vol = 0.0f;
    for (int t = 0; t < m->tri_count; t++) {
        const uint32_t* v = &m->tris[3 * t];
        vol += v3_dot(m->verts[v[0]], v3_cross(m->verts[v[1]], m->verts[v[2]])) / 6.0f;
    }
    return fabsf(vol);
}

RbShape* rb_shape_mesh(const vec3* verts, int nv, const uint32_t* tris, int nt, float margin) {
    RbShape* s = shape_new(RBK_MESH);
    if (!s) return NULL;
    RbMesh* m = &s->mesh;
    s->radius = margin;
    m->vert_count = nv;
    m->tri_count = nt;
    m->verts = malloc(sizeof(vec3) * (size_t)(nv > 0 ? nv : 1));
    m->tris = malloc(sizeof(uint32_t) * 3 * (size_t)(nt > 0 ? nt : 1));
    m->tri_n = malloc(sizeof(vec3) * (size_t)(nt > 0 ? nt : 1));
    m->tri_flags = malloc((size_t)(nt > 0 ? nt : 1));
    if (!m->verts || !m->tris || !m->tri_n || !m->tri_flags) {
        rb_shape_free(s);
        return NULL;
    }
    memcpy(m->verts, verts, sizeof(vec3) * (size_t)nv);
    memcpy(m->tris, tris, sizeof(uint32_t) * 3 * (size_t)nt);
    mesh_normals_flags(m);
    if (!mesh_build_bvh(m)) {
        rb_shape_free(s);
        return NULL;
    }
    s->lo = nt ? v3_sub(m->nodes[0].lo, v3(margin, margin, margin)) : v3(0, 0, 0);
    s->hi = nt ? v3_add(m->nodes[0].hi, v3(margin, margin, margin)) : v3(0, 0, 0);
    s->volume = mesh_volume(m);
    rb_shape_mass_props(s);
    return s;
}

void rb_shape_mesh_update(RbShape* s, const vec3* verts) {
    if (!s || s->kind != RBK_MESH) return;
    RbMesh* m = &s->mesh;
    memcpy(m->verts, verts, sizeof(vec3) * (size_t)m->vert_count);
    for (int t = 0; t < m->tri_count; t++) {
        const uint32_t* v = &m->tris[3 * t];
        m->tri_n[t] = v3_norm(v3_cross(v3_sub(m->verts[v[1]], m->verts[v[0]]), v3_sub(m->verts[v[2]], m->verts[v[0]])));
    }
    mesh_refit(m);
    float r = s->radius;
    if (m->tri_count) {
        s->lo = v3_sub(m->nodes[0].lo, v3(r, r, r));
        s->hi = v3_add(m->nodes[0].hi, v3(r, r, r));
    }
}

RbShape* rb_shape_compound(const RbChild* children, int n) {
    RbShape* s = shape_new(RBK_COMPOUND);
    if (!s) return NULL;
    s->children = malloc(sizeof(RbChild) * (size_t)(n > 0 ? n : 1));
    if (!s->children) {
        free(s);
        return NULL;
    }
    memcpy(s->children, children, sizeof(RbChild) * (size_t)n);
    s->child_count = n;
    s->lo = v3(FLT_MAX, FLT_MAX, FLT_MAX);
    s->hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int i = 0; i < n; i++) {
        const RbShape* c = children[i].shape;
        for (int k = 0; k < 8; k++) {
            vec3 p = v3(k & 1 ? c->hi.x : c->lo.x, k & 2 ? c->hi.y : c->lo.y, k & 4 ? c->hi.z : c->lo.z);
            p = rbx_point(children[i].xf, p);
            s->lo = rb_vmin(s->lo, p);
            s->hi = rb_vmax(s->hi, p);
        }
        s->volume += c->volume;
    }
    if (n == 0) s->lo = s->hi = v3(0, 0, 0);
    rb_shape_mass_props(s);
    return s;
}
