// The meshes and curves of the geometry nodes of plan item M2d (geonodes_mesh.h). The primitives follow the nodes'
// sockets (sizes centered on the origin, Z up); the UV and ico spheres are the Add menu's builders (scene.c) with the
// node's parameters. Faces wind counterclockwise seen from outside (their normals point out).
#include "geonodes_mesh.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "scene.h"

#define GN_PI 3.14159265358979323846f

Mesh* gnm_new(void) {
    Mesh* m = calloc(1, sizeof *m);
    if (m) mesh_reset(m);
    return m;
}

static Mesh* done(Mesh* m) {
    if (m) mesh_rebuild(m);
    return m;
}

Mesh* gnm_grid(float sx, float sy, int nx, int ny) {
    Mesh* m = gnm_new();
    if (!m) return NULL;
    if (nx < 1 || ny < 1) return done(m);
    for (int i = 0; i < nx; i++)
        for (int j = 0; j < ny; j++)
            mesh_add_vert(m, v3(nx > 1 ? -sx * 0.5f + sx * (float)i / (float)(nx - 1) : 0.0f, ny > 1 ? -sy * 0.5f + sy * (float)j / (float)(ny - 1) : 0.0f, 0.0f));
    for (int i = 0; i + 1 < nx; i++)
        for (int j = 0; j + 1 < ny; j++) {
            uint32_t a = (uint32_t)(i * ny + j), q[4] = { a, a + (uint32_t)ny, a + (uint32_t)ny + 1, a + 1 };
            mesh_add_face(m, q, 4);
        }
    if (nx == 1 || ny == 1) // one row: a line of loose edges (Blender's grid of one vertex wide)
        for (int k = 0; k + 1 < nx * ny; k++) mesh_add_loose_edge(m, (uint32_t)k, (uint32_t)k + 1);
    return done(m);
}

Mesh* gnm_cube(vec3 size, int nx, int ny, int nz) {
    Mesh* m = gnm_new();
    if (!m) return NULL;
    int n[3] = { nx < 2 ? 2 : nx, ny < 2 ? 2 : ny, nz < 2 ? 2 : nz };
    float s[3] = { size.x, size.y, size.z };
    size_t total = (size_t)n[0] * n[1] * n[2];
    uint32_t* idx = malloc(sizeof *idx * total);
    if (!idx) return done(m);
#define LAT(i, j, k) idx[((size_t)(i) * n[1] + (j)) * n[2] + (k)]
    for (int i = 0; i < n[0]; i++)
        for (int j = 0; j < n[1]; j++)
            for (int k = 0; k < n[2]; k++) {
                bool surface = i == 0 || j == 0 || k == 0 || i == n[0] - 1 || j == n[1] - 1 || k == n[2] - 1;
                LAT(i, j, k) = surface ? mesh_add_vert(m, v3(-s[0] * 0.5f + s[0] * (float)i / (float)(n[0] - 1), -s[1] * 0.5f + s[1] * (float)j / (float)(n[1] - 1),
                                                             -s[2] * 0.5f + s[2] * (float)k / (float)(n[2] - 1)))
                                   : UINT32_MAX;
            }
    for (int a = 0; a < 3; a++) // each axis, both sides: a grid over the two other axes (u, v with u x v = +a)
        for (int side = 0; side < 2; side++) {
            int u = (a + 1) % 3, v = (a + 2) % 3;
            for (int p = 0; p + 1 < n[u]; p++)
                for (int q = 0; q + 1 < n[v]; q++) {
                    int c[4][3];
                    int uv[4][2] = { { p, q }, { p + 1, q }, { p + 1, q + 1 }, { p, q + 1 } };
                    uint32_t f[4];
                    for (int k = 0; k < 4; k++) {
                        c[k][a] = side ? n[a] - 1 : 0;
                        c[k][u] = uv[k][0];
                        c[k][v] = uv[k][1];
                        f[side ? k : 3 - k] = LAT(c[k][0], c[k][1], c[k][2]);
                    }
                    mesh_add_face(m, f, 4);
                }
        }
#undef LAT
    free(idx);
    return done(m);
}

Mesh* gnm_uv_sphere(int segments, int rings, float radius) {
    Mesh* m = gnm_new();
    if (!m) return NULL;
    PrimParams p;
    prim_params_default(PRIM_UV_SPHERE, &p);
    p.segments = segments, p.rings = rings, p.radius = radius;
    prim_params_clamp(PRIM_UV_SPHERE, &p);
    mesh_build_primitive_params(m, PRIM_UV_SPHERE, &p);
    return m;
}

// The node's icosahedron stands on a vertex: poles at z = -1 and +1, a ring of five at z = -1/sqrt(5) (at 36 + 72k
// degrees) and one at +1/sqrt(5) (at 72k degrees); each subdivision splits every triangle in four at the edges'
// midpoints pushed out to the sphere. (The Add menu's ico sphere keeps its own orientation.)
Mesh* gnm_ico_sphere(float radius, int subdivisions) {
    Mesh* m = gnm_new();
    if (!m) return NULL;
    if (subdivisions < 1) subdivisions = 1;
    if (subdivisions > 7) subdivisions = 7;
    uint32_t nv = 12, nt = 20;
    for (int s = 1; s < subdivisions; s++) nv = nv + nt * 3 / 2, nt *= 4;
    vec3* co = malloc(sizeof *co * nv);
    uint32_t(*tr)[3] = malloc(sizeof *tr * nt);
    uint32_t(*nx)[3] = malloc(sizeof *nx * nt);
    if (!co || !tr || !nx) {
        free(co), free(tr), free(nx);
        return done(m);
    }
    float zr = 1.0f / sqrtf(5.0f), rr = 2.0f / sqrtf(5.0f);
    co[0] = v3(0, 0, -1);
    co[11] = v3(0, 0, 1);
    for (int k = 0; k < 5; k++) {
        float al = (36.0f + 72.0f * (float)k) * GN_PI / 180.0f, au = (72.0f * (float)k) * GN_PI / 180.0f;
        co[1 + k] = v3(rr * cosf(al), rr * sinf(al), -zr); // lower ring
        co[6 + k] = v3(rr * cosf(au), rr * sinf(au), zr);  // upper ring
    }
    uint32_t n = 0, v = 12;
    for (uint32_t k = 0; k < 5; k++) {
        uint32_t L0 = 1 + k, L1 = 1 + (k + 1) % 5, U0 = 6 + k, U1 = 6 + (k + 1) % 5, U2 = 6 + (k + 2) % 5;
        uint32_t f[4][3] = { { 0, L0, L1 }, { 11, U0, U1 }, { L0, U1, L1 }, { L1, U1, U2 } };
        for (int q = 0; q < 4; q++) memcpy(tr[n++], f[q], sizeof f[q]);
    }
    for (int s = 1; s < subdivisions; s++) { // split every triangle in four (the midpoints shared by edge)
        uint32_t cap = 1;
        while (cap < n * 3) cap <<= 1;
        uint32_t(*mk)[3] = calloc(cap, sizeof *mk); // (lo + 1, hi, mid)
        if (!mk) break;
        uint32_t nn = 0;
        for (uint32_t t = 0; t < n; t++) {
            uint32_t mid[3];
            for (int e = 0; e < 3; e++) {
                uint32_t a = tr[t][e], b = tr[t][(e + 1) % 3], lo = a < b ? a : b, hi = a < b ? b : a;
                uint32_t h = (lo * 73856093u ^ hi * 19349663u) & (cap - 1);
                while (mk[h][0] && (mk[h][0] != lo + 1 || mk[h][1] != hi)) h = (h + 1) & (cap - 1);
                if (!mk[h][0]) {
                    mk[h][0] = lo + 1, mk[h][1] = hi, mk[h][2] = v;
                    co[v++] = v3_norm(v3_scale(v3_add(co[lo], co[hi]), 0.5f));
                }
                mid[e] = mk[h][2];
            }
            uint32_t q[4][3] = { { tr[t][0], mid[0], mid[2] }, { tr[t][1], mid[1], mid[0] }, { tr[t][2], mid[2], mid[1] }, { mid[0], mid[1], mid[2] } };
            for (int k = 0; k < 4; k++) memcpy(nx[nn++], q[k], sizeof q[k]);
        }
        free(mk);
        uint32_t(*sw)[3] = tr;
        tr = nx, nx = sw, n = nn;
    }
    for (uint32_t i = 0; i < v; i++) mesh_add_vert(m, v3_scale(co[i], radius));
    for (uint32_t t = 0; t < n; t++) { // wound to face out
        vec3 a = co[tr[t][0]], b = co[tr[t][1]], c = co[tr[t][2]];
        uint32_t f[3] = { tr[t][0], tr[t][1], tr[t][2] };
        if (v3_dot(v3_cross(v3_sub(b, a), v3_sub(c, a)), v3_add(v3_add(a, b), c)) < 0.0f) f[1] = tr[t][2], f[2] = tr[t][1];
        mesh_add_face(m, f, 3);
    }
    free(co), free(tr), free(nx);
    return done(m);
}

Mesh* gnm_cone(int verts, int side, float r_top, float r_bottom, float depth, int fill, float z0) {
    Mesh* m = gnm_new();
    if (!m) return NULL;
    if (verts < 3) verts = 3;
    if (side < 1) side = 1;
    uint32_t* ring = malloc(sizeof *ring * (size_t)(side + 1));
    bool* tip = malloc(sizeof *tip * (size_t)(side + 1));
    if (!ring || !tip) {
        free(ring), free(tip);
        return done(m);
    }
    for (int k = 0; k <= side; k++) { // from the bottom (z = -depth / 2) up
        float t = (float)k / (float)side, r = r_bottom + (r_top - r_bottom) * t, z = z0 + depth * t;
        tip[k] = r == 0.0f && (k == 0 || k == side);
        ring[k] = m->vert_count;
        if (tip[k]) {
            mesh_add_vert(m, v3(0, 0, z));
            continue;
        }
        for (int i = 0; i < verts; i++) {
            float a = 2.0f * GN_PI * (float)i / (float)verts;
            mesh_add_vert(m, v3(r * cosf(a), r * sinf(a), z));
        }
    }
    for (int k = 0; k < side; k++)
        for (int i = 0; i < verts; i++) {
            uint32_t i1 = (uint32_t)((i + 1) % verts);
            uint32_t a = tip[k] ? ring[k] : ring[k] + (uint32_t)i, b = tip[k] ? ring[k] : ring[k] + i1;
            uint32_t c = tip[k + 1] ? ring[k + 1] : ring[k + 1] + i1, d = tip[k + 1] ? ring[k + 1] : ring[k + 1] + (uint32_t)i;
            if (tip[k]) {
                uint32_t f[3] = { a, c, d };
                mesh_add_face(m, f, 3);
            } else if (tip[k + 1]) {
                uint32_t f[3] = { a, b, c };
                mesh_add_face(m, f, 3);
            } else {
                uint32_t f[4] = { a, b, c, d };
                mesh_add_face(m, f, 4);
            }
        }
    for (int end = 0; end < 2 && fill; end++) { // the caps (none on a tip)
        int k = end ? side : 0;
        if (tip[k]) continue;
        uint32_t* f = malloc(sizeof *f * (size_t)verts);
        if (!f) break;
        if (fill == 1) {
            for (int i = 0; i < verts; i++) f[i] = ring[k] + (uint32_t)(end ? i : verts - 1 - i); // top counterclockwise from above, bottom from below
            mesh_add_face(m, f, (uint32_t)verts);
        } else {
            uint32_t c = mesh_add_vert(m, v3(0, 0, end ? z0 + depth : z0));
            for (int i = 0; i < verts; i++) {
                uint32_t i0 = ring[k] + (uint32_t)i, i1 = ring[k] + (uint32_t)((i + 1) % verts);
                uint32_t t[3] = { c, end ? i0 : i1, end ? i1 : i0 };
                mesh_add_face(m, t, 3);
            }
        }
        free(f);
    }
    free(ring), free(tip);
    return done(m);
}

Mesh* gnm_line(int count, vec3 start, vec3 offset) {
    Mesh* m = gnm_new();
    if (!m) return NULL;
    for (int i = 0; i < count; i++) mesh_add_vert(m, v3_add(start, v3_scale(offset, (float)i)));
    for (int i = 0; i + 1 < count; i++) mesh_add_loose_edge(m, (uint32_t)i, (uint32_t)i + 1);
    return done(m);
}

Mesh* gnm_circle(int verts, float radius, int fill) {
    Mesh* m = gnm_new();
    if (!m) return NULL;
    if (verts < 3) verts = 3;
    for (int i = 0; i < verts; i++) {
        float a = 2.0f * GN_PI * (float)i / (float)verts;
        mesh_add_vert(m, v3(radius * cosf(a), radius * sinf(a), 0.0f));
    }
    if (fill == 1) {
        uint32_t* f = malloc(sizeof *f * (size_t)verts);
        for (int i = 0; f && i < verts; i++) f[i] = (uint32_t)i;
        if (f) mesh_add_face(m, f, (uint32_t)verts);
        free(f);
    } else if (fill == 2) {
        uint32_t c = mesh_add_vert(m, v3(0, 0, 0));
        for (int i = 0; i < verts; i++) {
            uint32_t t[3] = { c, (uint32_t)i, (uint32_t)((i + 1) % verts) };
            mesh_add_face(m, t, 3);
        }
    } else {
        for (int i = 0; i < verts; i++) mesh_add_loose_edge(m, (uint32_t)i, (uint32_t)((i + 1) % verts));
    }
    return done(m);
}

bool gnc_line(Geometry* g, vec3 a, vec3 b) {
    GeoCurves* c = geometry_curves_ensure(g);
    if (!c || !geo_curves_resize(c, 1, 2)) return false;
    c->offsets[0] = 0, c->offsets[1] = 2;
    c->co[0] = a, c->co[1] = b;
    c->cyclic[0] = 0;
    return true;
}

bool gnc_circle(Geometry* g, int res, float r) {
    if (res < 3) res = 3;
    GeoCurves* c = geometry_curves_ensure(g);
    if (!c || !geo_curves_resize(c, 1, (uint32_t)res)) return false;
    c->offsets[0] = 0, c->offsets[1] = (uint32_t)res;
    for (int i = 0; i < res; i++) {
        float a = 2.0f * GN_PI * (float)i / (float)res;
        c->co[i] = v3(r * cosf(a), r * sinf(a), 0.0f);
    }
    c->cyclic[0] = 1;
    return true;
}

// --- Curve to Mesh ----------------------------------------------------------------------------------------------

// The frame at each point of a curve: the tangent (the direction between the neighbors) and a normal carried from point
// to point with the least turn (no twist added), its binormal tangent x normal.
static void curve_frames(const vec3* p, uint32_t n, bool cyclic, vec3* t, vec3* nrm) {
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = i > 0 ? i - 1 : cyclic ? n - 1 : i, b = i + 1 < n ? i + 1 : cyclic ? 0 : i;
        vec3 d = v3_sub(p[b], p[a]);
        t[i] = v3_len(d) > 0.0f ? v3_norm(d) : (i > 0 ? t[i - 1] : v3(0, 0, 1));
    }
    vec3 ref = fabsf(t[0].z) < 0.999f ? v3(0, 0, 1) : v3(1, 0, 0);
    vec3 n0 = v3_cross(ref, t[0]);
    nrm[0] = v3_len(n0) > 0.0f ? v3_norm(n0) : v3(1, 0, 0);
    for (uint32_t i = 1; i < n; i++) {
        vec3 q = v3_sub(nrm[i - 1], v3_scale(t[i], v3_dot(nrm[i - 1], t[i])));
        nrm[i] = v3_len(q) > 1e-8f ? v3_norm(q) : nrm[i - 1];
    }
}

Mesh* gnm_curve_to_mesh(const GeoCurves* c, const GeoCurves* profile, const float* scale, bool caps) {
    Mesh* m = gnm_new();
    if (!m || !c) return done(m);
    bool has_profile = profile && profile->curve_count && profile->point_count;
    uint32_t np_curves = has_profile ? profile->curve_count : 1;
    for (uint32_t ci = 0; ci < c->curve_count; ci++) {
        uint32_t s = c->offsets[ci], n = c->offsets[ci + 1] - s;
        bool cyc = c->cyclic[ci] && n > 2;
        if (!n) continue;
        if (!has_profile) { // the curve's own points and edges
            uint32_t v0 = m->vert_count;
            for (uint32_t i = 0; i < n; i++) mesh_add_vert(m, c->co[s + i]);
            for (uint32_t i = 0; i + 1 < n; i++) mesh_add_loose_edge(m, v0 + i, v0 + i + 1);
            if (cyc) mesh_add_loose_edge(m, v0 + n - 1, v0);
            continue;
        }
        vec3* t = malloc(sizeof *t * n);
        vec3* nr = malloc(sizeof *nr * n);
        if (!t || !nr) {
            free(t), free(nr);
            break;
        }
        curve_frames(c->co + s, n, cyc, t, nr);
        for (uint32_t pj = 0; pj < np_curves; pj++) {
            uint32_t ps = profile->offsets[pj], P = profile->offsets[pj + 1] - ps;
            bool pcyc = profile->cyclic[pj] && P > 2;
            if (!P) continue;
            uint32_t v0 = m->vert_count;
            for (uint32_t i = 0; i < n; i++) {
                vec3 b = v3_cross(t[i], nr[i]);
                float sc = scale ? scale[s + i] : 1.0f;
                for (uint32_t j = 0; j < P; j++) {
                    vec3 q = profile->co[ps + j]; // profile X along the normal, Y along the binormal, Z along the tangent
                    vec3 w = v3_add(c->co[s + i], v3_scale(v3_add(v3_add(v3_scale(nr[i], q.x), v3_scale(b, q.y)), v3_scale(t[i], q.z)), sc));
                    mesh_add_vert(m, w);
                }
            }
            uint32_t segs_c = cyc ? n : n - 1, segs_p = pcyc ? P : P - 1;
            if (P == 1) { // a one point profile: the curve's edges through it
                for (uint32_t i = 0; i < segs_c; i++) mesh_add_loose_edge(m, v0 + i, v0 + (i + 1) % n);
                continue;
            }
            if (n == 1) { // a one point curve: the profile's edges
                for (uint32_t j = 0; j < segs_p; j++) mesh_add_loose_edge(m, v0 + j, v0 + (j + 1) % P);
                continue;
            }
            for (uint32_t i = 0; i < segs_c; i++)
                for (uint32_t j = 0; j < segs_p; j++) {
                    uint32_t i1 = (i + 1) % n, j1 = (j + 1) % P;
                    uint32_t q[4] = { v0 + i * P + j, v0 + i * P + j1, v0 + i1 * P + j1, v0 + i1 * P + j };
                    mesh_add_face(m, q, 4);
                }
            if (caps && pcyc && !cyc) {
                uint32_t* f = malloc(sizeof *f * P);
                for (uint32_t j = 0; f && j < P; j++) f[j] = v0 + (P - 1 - j); // the start faces back along the curve
                if (f) mesh_add_face(m, f, P);
                for (uint32_t j = 0; f && j < P; j++) f[j] = v0 + (n - 1) * P + j;
                if (f) mesh_add_face(m, f, P);
                free(f);
            }
        }
        free(t), free(nr);
    }
    return done(m);
}

// --- Extrude Mesh -----------------------------------------------------------------------------------------------

typedef struct EdgeKey {
    uint32_t a, b; // a < b
    int sel, all;  // selected faces / faces using it
    uint32_t face, corner; // a selected face using it and its corner where the edge starts (a -> b order of that face)
} EdgeKey;

typedef struct EdgeSet {
    EdgeKey* k;
    uint32_t cap, n;
} EdgeSet;

static uint32_t ehash(uint32_t a, uint32_t b) { return (a * 2654435761u) ^ (b * 2246822519u); }

static EdgeKey* edge_get(EdgeSet* s, uint32_t a, uint32_t b) {
    if (a > b) {
        uint32_t t = a;
        a = b, b = t;
    }
    uint32_t i = ehash(a, b) & (s->cap - 1);
    while (s->k[i].all && (s->k[i].a != a || s->k[i].b != b)) i = (i + 1) & (s->cap - 1);
    if (!s->k[i].all) {
        s->k[i].a = a, s->k[i].b = b, s->k[i].face = UINT32_MAX;
        s->n++;
    }
    return &s->k[i];
}

static void out_face(Mesh* o, const Mesh* m, uint32_t f, const uint32_t* verts, uint32_t n) {
    if (m->uv && !m->no_uv) mesh_add_face_uv(o, verts, (const float (*)[2])(m->uv + m->face_start[f]), n);
    else mesh_add_face(o, verts, n);
}

Mesh* gnm_extrude(const Mesh* m, int mode, const float* sel, const float* off, bool individual, uint8_t** top_out, uint8_t** side_out,
                  uint32_t** vsrc_out, uint32_t** fsrc_out) {
    if (top_out) *top_out = NULL;
    if (side_out) *side_out = NULL;
    if (vsrc_out) *vsrc_out = NULL;
    if (fsrc_out) *fsrc_out = NULL;
    Mesh* o = gnm_new();
    if (!o) return NULL;
    uint32_t nv = m->vert_count, nf = m->face_count;
    // worst case sizes of the result's per-vertex and per-face sources
    size_t vcap = (size_t)nv + m->loop_count + m->edge_count * 2 + 8, fcap = (size_t)nf + m->loop_count + m->edge_count + 8;
    uint32_t* vsrc = malloc(sizeof *vsrc * vcap);
    uint32_t* fsrc = malloc(sizeof *fsrc * fcap);
    uint8_t* top = calloc(fcap, 1);
    uint8_t* side = calloc(fcap, 1);
    uint32_t* dup = malloc(sizeof *dup * (nv ? nv : 1)); // the new vertex of each input vertex, UINT32_MAX none
    vec3* acc = calloc(nv ? nv : 1, sizeof *acc);
    int* cnt = calloc(nv ? nv : 1, sizeof *cnt);
    uint32_t tmp_cap = 64;
    uint32_t* tmp = malloc(sizeof *tmp * tmp_cap);
    bool ok = vsrc && fsrc && top && side && dup && acc && cnt && tmp;
    for (uint32_t v = 0; ok && v < nv; v++) {
        mesh_add_vert(o, m->co[v]);
        vsrc[v] = v;
        dup[v] = UINT32_MAX;
    }
    uint32_t of = 0; // faces written
#define NEWV(src, pos) (vsrc[o->vert_count] = (src), mesh_add_vert(o, (pos)))
    if (ok && (mode == 0 || mode == 1)) { // vertices / edges: the input faces as they are, then the new parts
        for (uint32_t f = 0; f < nf; f++) {
            out_face(o, m, f, m->loops + m->face_start[f], m->face_size[f]);
            fsrc[of++] = f;
        }
        for (uint32_t e = 0; e < m->loose_count; e++) mesh_add_loose_edge(o, m->loose[e][0], m->loose[e][1]);
        if (mode == 0) {
            for (uint32_t v = 0; v < nv; v++) {
                if (!(sel[v * 4] > 0.0f)) continue;
                uint32_t nvx = NEWV(v, v3_add(m->co[v], v3(off[v * 4], off[v * 4 + 1], off[v * 4 + 2])));
                mesh_add_loose_edge(o, v, nvx);
            }
        } else {
            uint32_t ne = m->edge_count;
            for (uint32_t e = 0; e < ne + m->loose_count; e++) { // the mesh's edges, then its loose edges (the edge domain's order)
                if (!(sel[e * 4] > 0.0f)) continue;
                const uint32_t* ev = e < ne ? m->edges[e] : m->loose[e - ne];
                for (int k = 0; k < 2; k++)
                    if (dup[ev[k]] == UINT32_MAX)
                        dup[ev[k]] = NEWV(ev[k], v3_add(m->co[ev[k]], v3(off[ev[k] * 4], off[ev[k] * 4 + 1], off[ev[k] * 4 + 2])));
                uint32_t q[4] = { ev[0], ev[1], dup[ev[1]], dup[ev[0]] };
                mesh_add_face(o, q, 4);
                side[of] = 1;
                fsrc[of++] = UINT32_MAX;
            }
        }
    } else if (ok && individual) { // each selected face on its own: new corners, the sides from the old edges
        for (uint32_t f = 0; f < nf; f++) {
            uint32_t n = m->face_size[f];
            const uint32_t* lv = m->loops + m->face_start[f];
            if (!(sel[f * 4] > 0.0f)) {
                out_face(o, m, f, lv, n);
                fsrc[of++] = f;
                continue;
            }
            if (n > tmp_cap) {
                uint32_t* t2 = realloc(tmp, sizeof *tmp * n);
                if (!t2) {
                    ok = false;
                    break;
                }
                tmp = t2, tmp_cap = n;
            }
            vec3 d = v3(off[f * 4], off[f * 4 + 1], off[f * 4 + 2]);
            for (uint32_t k = 0; k < n; k++) tmp[k] = NEWV(lv[k], v3_add(m->co[lv[k]], d));
            out_face(o, m, f, tmp, n);
            top[of] = 1;
            fsrc[of++] = f;
            for (uint32_t k = 0; k < n; k++) {
                uint32_t k1 = (k + 1) % n;
                uint32_t q[4] = { lv[k], lv[k1], tmp[k1], tmp[k] };
                mesh_add_face(o, q, 4);
                side[of] = 1;
                fsrc[of++] = f;
            }
        }
        for (uint32_t e = 0; ok && e < m->loose_count; e++) mesh_add_loose_edge(o, m->loose[e][0], m->loose[e][1]);
    } else if (ok) { // the selection as regions: the boundary vertices doubled, the inner ones moved, sides on the boundary
        EdgeSet es = { 0 };
        es.cap = 16;
        while (es.cap < (m->loop_count + 1) * 2) es.cap <<= 1;
        es.k = calloc(es.cap, sizeof *es.k);
        uint8_t* keep = calloc(nv ? nv : 1, 1); // used by an unselected face or a loose edge: the old vertex stays
        ok = es.k && keep;
        for (uint32_t f = 0; ok && f < nf; f++) {
            uint32_t n = m->face_size[f], s0 = m->face_start[f];
            bool fs = sel[f * 4] > 0.0f;
            for (uint32_t k = 0; k < n; k++) {
                uint32_t a = m->loops[s0 + k], b = m->loops[s0 + (k + 1) % n];
                EdgeKey* ek = edge_get(&es, a, b);
                ek->all++;
                if (fs) {
                    ek->sel++;
                    ek->face = f, ek->corner = k;
                    acc[a] = v3_add(acc[a], v3(off[f * 4], off[f * 4 + 1], off[f * 4 + 2]));
                    cnt[a]++;
                } else {
                    keep[a] = 1;
                }
            }
        }
        for (uint32_t e = 0; ok && e < m->loose_count; e++) keep[m->loose[e][0]] = keep[m->loose[e][1]] = 1;
        for (uint32_t i = 0; ok && i < es.cap; i++) // a boundary edge (one selected face): its vertices are doubled
            if (es.k[i].all && es.k[i].sel == 1) keep[es.k[i].a] = keep[es.k[i].b] = 1;
        for (uint32_t v = 0; ok && v < nv; v++) {
            if (!cnt[v]) continue;
            vec3 p = v3_add(m->co[v], v3_scale(acc[v], 1.0f / (float)cnt[v]));
            if (keep[v]) dup[v] = NEWV(v, p);
            else o->co[v] = p, dup[v] = v; // only selected faces use it: moved in place
        }
        for (uint32_t f = 0; ok && f < nf; f++) {
            uint32_t n = m->face_size[f];
            const uint32_t* lv = m->loops + m->face_start[f];
            if (!(sel[f * 4] > 0.0f)) {
                out_face(o, m, f, lv, n);
                fsrc[of++] = f;
                continue;
            }
            if (n > tmp_cap) {
                uint32_t* t2 = realloc(tmp, sizeof *tmp * n);
                if (!t2) {
                    ok = false;
                    break;
                }
                tmp = t2, tmp_cap = n;
            }
            for (uint32_t k = 0; k < n; k++) tmp[k] = dup[lv[k]];
            out_face(o, m, f, tmp, n);
            top[of] = 1;
            fsrc[of++] = f;
        }
        for (uint32_t i = 0; ok && i < es.cap; i++) {
            const EdgeKey* ek = &es.k[i];
            if (!ek->all || ek->sel != 1) continue;
            uint32_t s0 = m->face_start[ek->face], n = m->face_size[ek->face];
            uint32_t a = m->loops[s0 + ek->corner], b = m->loops[s0 + (ek->corner + 1) % n]; // the selected face's order
            uint32_t q[4] = { a, b, dup[b], dup[a] };
            mesh_add_face(o, q, 4);
            side[of] = 1;
            fsrc[of++] = ek->face;
        }
        for (uint32_t e = 0; ok && e < m->loose_count; e++) mesh_add_loose_edge(o, m->loose[e][0], m->loose[e][1]);
        free(es.k), free(keep);
    }
#undef NEWV
    free(dup), free(acc), free(cnt), free(tmp);
    if (!ok) {
        free(vsrc), free(fsrc), free(top), free(side);
        mesh_free(o);
        free(o);
        return NULL;
    }
    mesh_rebuild(o);
    if (top_out) *top_out = top;
    else free(top);
    if (side_out) *side_out = side;
    else free(side);
    if (vsrc_out) *vsrc_out = vsrc;
    else free(vsrc);
    if (fsrc_out) *fsrc_out = fsrc;
    else free(fsrc);
    return o;
}

// --- Distribute Points on Faces ---------------------------------------------------------------------------------

static uint32_t rng_next(uint32_t* s) { // xorshift32
    uint32_t x = *s;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return *s = x ? x : 0x9e3779b9u;
}
static float rng_float(uint32_t* s) { return (float)(rng_next(s) >> 8) * (1.0f / 16777216.0f); }
static uint32_t seed_hash(uint32_t a, uint32_t b) {
    uint32_t h = a * 0x9e3779b1u ^ (b + 0x7f4a7c15u) * 0x85ebca6bu;
    h ^= h >> 16, h *= 0x7feb352du, h ^= h >> 15;
    return h ? h : 1u;
}

uint32_t gnm_distribute(const Mesh* m, const float* sel, float density, int seed, vec3** co_out, uint32_t** face_out) {
    *co_out = NULL;
    *face_out = NULL;
    if (!(density > 0.0f)) return 0;
    uint32_t cap = 256, n = 0;
    vec3* co = malloc(sizeof *co * cap);
    uint32_t* fc = malloc(sizeof *fc * cap);
    if (!co || !fc) {
        free(co), free(fc);
        return 0;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!(sel[f * 4] > 0.0f)) continue;
        const uint32_t* lv = m->loops + m->face_start[f];
        uint32_t fn = m->face_size[f];
        for (uint32_t k = 1; k + 1 < fn; k++) { // a fan of triangles, each with its own random stream
            vec3 a = m->co[lv[0]], b = m->co[lv[k]], c = m->co[lv[k + 1]];
            float area = 0.5f * v3_len(v3_cross(v3_sub(b, a), v3_sub(c, a)));
            uint32_t st = seed_hash((uint32_t)seed, f * 64u + k);
            float want = area * density;
            uint32_t cnt = (uint32_t)floorf(want + rng_float(&st));
            for (uint32_t i = 0; i < cnt; i++) {
                if (n == cap) {
                    cap *= 2;
                    vec3* c2 = realloc(co, sizeof *co * cap);
                    uint32_t* f2 = c2 ? realloc(fc, sizeof *fc * cap) : NULL;
                    if (c2) co = c2;
                    if (!c2 || !f2) {
                        free(co), free(fc);
                        return 0;
                    }
                    fc = f2;
                }
                float r1 = sqrtf(rng_float(&st)), r2 = rng_float(&st); // uniform over the triangle
                co[n] = v3_add(v3_scale(a, 1.0f - r1), v3_add(v3_scale(b, r1 * (1.0f - r2)), v3_scale(c, r1 * r2)));
                fc[n++] = f;
            }
        }
    }
    *co_out = co;
    *face_out = fc;
    return n;
}

vec3 gnm_rotation_to_normal(vec3 n) {
    float l = v3_len(n);
    if (!(l > 0.0f)) return v3(0, 0, 0);
    n = v3_scale(n, 1.0f / l);
    // R = Ry(b) * Rx(a) turns +Z onto (cos a sin b, -sin a, cos a cos b)
    float a = atan2f(-n.y, sqrtf(n.x * n.x + n.z * n.z)), b = atan2f(n.x, n.z);
    return v3(a, b, 0.0f);
}
