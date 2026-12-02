#include "edit.h"

#include "bone_shape.h"
#include "mesh_hide.h"
#include "platform.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>

static void run_tasks(int tasks, void (*fn)(void*, int), void* arg) {
    if (tasks > 1) tl_parallel_for(tasks, fn, arg);
    else if (tasks == 1) fn(arg, 0);
}

// ---------------------------------------------------------------------------
// Visibility of the edited mesh (Blender's solid shading hides occluded elements from selection): its vertices
// projected once and its triangles rasterized into a depth buffer of the view's size, in parallel, kept until the
// view, the object's matrix or the mesh change (a click or a box after navigating builds it again).
// ---------------------------------------------------------------------------

typedef struct EditVis {
    uint64_t key;
    const Mesh* mesh;
    int w, h;          // pixels of the view
    bool persp, raster;
    float* depth;      // per pixel: the nearest triangle's nearness (perspective 1 / w, ortho -depth), -FLT_MAX: none
    uint32_t* tri;     // and that triangle
    float (*proj)[4];  // per vertex: window x, y, depth (clip w / view depth; FLT_MAX: behind the eye), nearness
    uint32_t cap_depth, cap_tri, cap_verts;
} EditVis;

// One per edited mesh (multi-object Edit Mode picks in each), the least recently used goes.
#define VIS_SLOTS 4
static EditVis g_vis[VIS_SLOTS];
static unsigned g_vis_used[VIS_SLOTS], g_vis_tick;

#define VIS_BAND 16     // rows per raster task
#define VIS_CHUNK 65536 // vertices / triangles per task

static uint64_t vis_hash(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

typedef struct VisJob {
    EditVis* vis;
    const View3D* v;
    const Mesh* m;
    mat4 mvp, model;
    uint32_t bands;
    uint32_t* band_count; // [chunks][bands] counts, then write positions
    uint32_t* band_start; // [bands + 1]
    uint32_t* band_tris;  // triangle ids grouped by band
    int tchunks;
    const vec3* co;        // the positions picked (the cage with On Cage)
    const uint8_t* fhide;  // hidden faces (they hide nothing), NULL
} VisJob;

// Window position, depth and nearness of a point (false behind the eye).
static bool vis_project_point(const View3D* v, mat4 mvp, vec3 world, vec3 p, float out[4]) {
    vec4 cl = mat4_mul_v4(mvp, (vec4){ p.x, p.y, p.z, 1.0f });
    if (cl.w <= 1e-5f) {
        out[0] = out[1] = 0.0f;
        out[2] = FLT_MAX;
        out[3] = -FLT_MAX;
        return false;
    }
    out[0] = v->x + (cl.x / cl.w * 0.5f + 0.5f) * v->w;
    out[1] = v->y + (cl.y / cl.w * 0.5f + 0.5f) * v->h;
    if (v->ortho) {
        float depth = v3_dot(v3_sub(world, v->eye), v->forward); // affine on the screen
        out[2] = depth;
        out[3] = -depth;
    } else {
        out[2] = cl.w; // the view depth; its inverse is affine on the screen
        out[3] = 1.0f / cl.w;
    }
    return true;
}

static void vis_project(void* arg, int c) {
    VisJob* j = arg;
    uint32_t a = (uint32_t)c * VIS_CHUNK, b = a + VIS_CHUNK < j->m->vert_count ? a + VIS_CHUNK : j->m->vert_count;
    for (uint32_t i = a; i < b; i++) {
        vec3 p = j->co[i];
        vis_project_point(j->v, j->mvp, mat4_mul_point(j->model, p), p, j->vis->proj[i]);
    }
}

static inline const float* vis_corner(const VisJob* j, uint32_t t, int k) {
    return j->vis->proj[j->m->loops[j->m->rindices[(size_t)t * 3 + k]]];
}

static bool vis_tri_rows(const VisJob* j, uint32_t t, int* y0, int* y1) {
    if (j->fhide && j->fhide[j->m->tri_face[t]]) return false; // a hidden face: not drawn, hides nothing
    const float *a = vis_corner(j, t, 0), *b = vis_corner(j, t, 1), *c = vis_corner(j, t, 2);
    if (a[3] == -FLT_MAX || b[3] == -FLT_MAX || c[3] == -FLT_MAX) return false; // behind the eye: left out
    float lo = a[1] < b[1] ? a[1] : b[1], hi = a[1] > b[1] ? a[1] : b[1];
    lo = c[1] < lo ? c[1] : lo;
    hi = c[1] > hi ? c[1] : hi;
    int r0 = (int)ceilf(lo - j->v->y - 0.5f), r1 = (int)floorf(hi - j->v->y - 0.5f);
    if (r0 < 0) r0 = 0;
    if (r1 > j->vis->h - 1) r1 = j->vis->h - 1;
    if (r0 > r1) return false;
    *y0 = r0;
    *y1 = r1;
    return true;
}

static void vis_count(void* arg, int c) {
    VisJob* j = arg;
    uint32_t* cnt = j->band_count + (size_t)c * j->bands;
    memset(cnt, 0, sizeof *cnt * j->bands);
    uint32_t a = (uint32_t)c * VIS_CHUNK, b = a + VIS_CHUNK < j->m->tri_count ? a + VIS_CHUNK : j->m->tri_count;
    for (uint32_t t = a; t < b; t++) {
        int y0, y1;
        if (!vis_tri_rows(j, t, &y0, &y1)) continue;
        for (int band = y0 / VIS_BAND; band <= y1 / VIS_BAND; band++) cnt[band]++;
    }
}

static void vis_bin(void* arg, int c) {
    VisJob* j = arg;
    uint32_t* at = j->band_count + (size_t)c * j->bands;
    uint32_t a = (uint32_t)c * VIS_CHUNK, b = a + VIS_CHUNK < j->m->tri_count ? a + VIS_CHUNK : j->m->tri_count;
    for (uint32_t t = a; t < b; t++) {
        int y0, y1;
        if (!vis_tri_rows(j, t, &y0, &y1)) continue;
        for (int band = y0 / VIS_BAND; band <= y1 / VIS_BAND; band++) j->band_tris[at[band]++] = t;
    }
}

static inline float min3(float a, float b, float c) {
    float m = a < b ? a : b;
    return c < m ? c : m;
}
static inline float max3(float a, float b, float c) {
    float m = a > b ? a : b;
    return c > m ? c : m;
}

// The triangles of one band of rows: pixel centers inside each one (edge functions), the nearest kept.
static void vis_raster(void* arg, int band) {
    VisJob* j = arg;
    EditVis* vis = j->vis;
    int row0 = band * VIS_BAND, row1 = row0 + VIS_BAND - 1 < vis->h - 1 ? row0 + VIS_BAND - 1 : vis->h - 1;
    for (int y = row0; y <= row1; y++)
        for (int x = 0; x < vis->w; x++) vis->depth[(size_t)y * vis->w + x] = -FLT_MAX;
    float ox = j->v->x, oy = j->v->y;
    for (uint32_t i = j->band_start[band]; i < j->band_start[band + 1]; i++) {
        uint32_t t = j->band_tris[i];
        const float *a = vis_corner(j, t, 0), *b = vis_corner(j, t, 1), *c = vis_corner(j, t, 2);
        float ax = a[0] - ox, ay = a[1] - oy, bx = b[0] - ox, by = b[1] - oy, cx = c[0] - ox, cy = c[1] - oy;
        float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        if (fabsf(area) < 1e-12f) continue;
        float inv = 1.0f / area;
        int x0 = (int)ceilf(min3(ax, bx, cx) - 0.5f), x1 = (int)floorf(max3(ax, bx, cx) - 0.5f);
        int y0 = (int)ceilf(min3(ay, by, cy) - 0.5f), y1 = (int)floorf(max3(ay, by, cy) - 0.5f);
        if (x0 < 0) x0 = 0;
        if (x1 > vis->w - 1) x1 = vis->w - 1;
        if (y0 < row0) y0 = row0;
        if (y1 > row1) y1 = row1;
        for (int y = y0; y <= y1; y++) {
            float py = (float)y + 0.5f;
            for (int x = x0; x <= x1; x++) {
                float px = (float)x + 0.5f;
                float w0 = ((bx - px) * (cy - py) - (by - py) * (cx - px)) * inv;
                float w1 = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) * inv;
                float w2 = 1.0f - w0 - w1;
                if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                float d = w0 * a[3] + w1 * b[3] + w2 * c[3];
                size_t at = (size_t)y * vis->w + x;
                if (d > vis->depth[at]) {
                    vis->depth[at] = d;
                    vis->tri[at] = t;
                }
            }
        }
    }
}

static bool vis_grow(void** p, uint32_t* cap, size_t n, size_t elem) {
    if (*p && *cap >= n) return true;
    void* q = realloc(*p, elem * (n ? n : 1));
    if (!q) return false;
    *p = q;
    *cap = (uint32_t)n;
    return true;
}

// The visibility of the mesh from v: projections, and with raster the depth buffer (NULL: the caller tests by rays;
// raster is impossible when the render vertices are not one per loop in face order, as mesh_rebuild writes them).
static const EditVis* vis_get(const View3D* v, const Object* o, const Mesh* m, bool raster) {
    int slot = 0;
    for (int k = 0; k < VIS_SLOTS; k++)
        if (g_vis[k].mesh == m) { slot = k; break; }
        else if (g_vis_used[k] < g_vis_used[slot]) slot = k;
    EditVis* vis = &g_vis[slot];
    g_vis_used[slot] = ++g_vis_tick;
    mat4 model = object_matrix(o);
    int w = (int)(v->w + 0.5f), h = (int)(v->h + 0.5f);
    if (w < 1 || h < 1) return NULL;
    uint64_t key = 1469598103934665603ull;
    key = vis_hash(key, v->viewproj.m, sizeof v->viewproj.m);
    key = vis_hash(key, model.m, sizeof model.m);
    float rect[4] = { v->x, v->y, v->w, v->h };
    key = vis_hash(key, rect, sizeof rect);
    uint32_t parts[5] = { m->revision, m->topo_stamp, m->vert_count, m->tri_count, v->ortho ? 1u : 0u };
    key = vis_hash(key, parts, sizeof parts);
    const vec3* co = mesh_edit_co(m);
    const uint8_t* fhide = mesh_hidden_faces(m);
    key = vis_hash(key, &co, sizeof co);
    key = vis_hash(key, &m->cage_serial, sizeof m->cage_serial);
    if (fhide) key = vis_hash(key, fhide, m->face_count);
    if (vis->key == key && vis->mesh == m && (vis->raster || !raster)) return vis;
    vis->key = 0;
    bool packed = m->rvert_count == m->loop_count;
    for (uint32_t f = 0, at = 0; packed && f < m->face_count; f++) {
        packed = m->face_start[f] == at;
        at += m->face_size[f];
    }
    if (raster && !packed) return NULL;
    if (!vis_grow((void**)&vis->proj, &vis->cap_verts, m->vert_count, sizeof *vis->proj)) return NULL;
    VisJob j = { vis, v, m, mat4_mul(v->viewproj, model), model };
    j.co = co;
    j.fhide = fhide;
    vis->w = w;
    vis->h = h;
    vis->persp = !v->ortho;
    vis->raster = false;
    run_tasks((int)((m->vert_count + VIS_CHUNK - 1) / VIS_CHUNK), vis_project, &j);
    if (raster) {
        size_t px = (size_t)w * h;
        if (!vis_grow((void**)&vis->depth, &vis->cap_depth, px, sizeof *vis->depth) ||
            !vis_grow((void**)&vis->tri, &vis->cap_tri, px, sizeof *vis->tri))
            return NULL;
        j.bands = (uint32_t)((h + VIS_BAND - 1) / VIS_BAND);
        j.tchunks = (int)((m->tri_count + VIS_CHUNK - 1) / VIS_CHUNK);
        j.band_count = malloc(sizeof *j.band_count * (size_t)(j.tchunks ? j.tchunks : 1) * j.bands);
        j.band_start = malloc(sizeof *j.band_start * (j.bands + 1));
        if (!j.band_count || !j.band_start) {
            free(j.band_count);
            free(j.band_start);
            return NULL;
        }
        run_tasks(j.tchunks, vis_count, &j);
        uint32_t total = 0;
        for (uint32_t band = 0; band < j.bands; band++) {
            j.band_start[band] = total;
            for (int c = 0; c < j.tchunks; c++) {
                uint32_t n = j.band_count[(size_t)c * j.bands + band];
                j.band_count[(size_t)c * j.bands + band] = total;
                total += n;
            }
        }
        j.band_start[j.bands] = total;
        j.band_tris = malloc(sizeof *j.band_tris * (total ? total : 1));
        if (!j.band_tris) {
            free(j.band_count);
            free(j.band_start);
            return NULL;
        }
        run_tasks(j.tchunks, vis_bin, &j);
        run_tasks((int)j.bands, vis_raster, &j);
        free(j.band_count);
        free(j.band_start);
        free(j.band_tris);
        vis->raster = true;
    }
    vis->mesh = m;
    vis->key = key;
    return vis;
}

void edit_vis_free(void) {
    for (int k = 0; k < VIS_SLOTS; k++) {
        free(g_vis[k].depth);
        free(g_vis[k].tri);
        free(g_vis[k].proj);
    }
    memset(g_vis, 0, sizeof g_vis);
}

// The nearest triangle at pixel `at` as a plane through the point's own screen position (a ray against it, as the old
// test did against every triangle): the point is not behind it by more than the old margin, or the triangle is one of
// the vertex's own.
static bool vis_plane(const EditVis* vis, const View3D* v, const Mesh* m, const float p[4], uint32_t vert, size_t at) {
    uint32_t t = vis->tri[at];
    const float* c[3];
    for (int k = 0; k < 3; k++) {
        uint32_t cv = m->loops[m->rindices[(size_t)t * 3 + k]];
        if (cv == vert) return true;
        c[k] = vis->proj[cv];
    }
    float area = (c[1][0] - c[0][0]) * (c[2][1] - c[0][1]) - (c[1][1] - c[0][1]) * (c[2][0] - c[0][0]);
    float d = vis->depth[at];
    if (fabsf(area) > 1e-12f) {
        float w0 = ((c[1][0] - p[0]) * (c[2][1] - p[1]) - (c[1][1] - p[1]) * (c[2][0] - p[0])) / area;
        float w1 = ((c[2][0] - p[0]) * (c[0][1] - p[1]) - (c[2][1] - p[1]) * (c[0][0] - p[0])) / area;
        d = w0 * c[0][3] + w1 * c[1][3] + (1.0f - w0 - w1) * c[2][3];
    }
    float zb = vis->persp ? (d > 0.0f ? 1.0f / d : FLT_MAX) : -d;
    return p[2] <= zb + 0.001f * v->dist + 1e-5f;
}

// A point (window position and depth, as vis_project_point) is visible when the nearest triangle at its pixel is not
// in front of it (vis_plane; vert: the vertex, UINT32_MAX for a point that is no vertex), or that of a pixel around (a
// pixel center may miss the point's own triangles at the silhouette); with nothing drawn around, it is visible.
static bool vis_point(const EditVis* vis, const View3D* v, const Mesh* m, const float p[4], uint32_t vert) {
    if (p[3] == -FLT_MAX) return false;
    int x = (int)floorf(p[0] - v->x), y = (int)floorf(p[1] - v->y);
    if (x < 0 || y < 0 || x >= vis->w || y >= vis->h) return true; // outside the view (the caller tests the box)
    size_t at = (size_t)y * vis->w + x;
    bool own = vis->depth[at] != -FLT_MAX;
    if (own && vis_plane(vis, v, m, p, vert, at)) return true;
    bool any = own;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            if ((!dx && !dy) || nx < 0 || ny < 0 || nx >= vis->w || ny >= vis->h) continue;
            size_t n = (size_t)ny * vis->w + nx;
            if (vis->depth[n] == -FLT_MAX) continue;
            any = true;
            if (vis_plane(vis, v, m, p, vert, n)) return true;
        }
    return !any;
}

// The old test, a ray against every triangle: when the visibility buffer cannot be made.
static bool point_visible_ray(const View3D* v, const Mesh* m, mat4 inv_model, vec3 world) {
    float sx, sy;
    if (!view3d_project(v, world, &sx, &sy)) return false;
    vec3 ro, rd;
    view3d_ray(v, sx, sy, &ro, &rd);
    float t_point = v3_dot(v3_sub(world, ro), rd);
    float t_hit = mesh_ray_hit(m, mat4_mul_point(inv_model, ro), mat4_mul_dir(inv_model, rd), NULL);
    float eps = 0.001f * v->dist + 1e-5f;
    return t_hit < 0.0f || t_hit >= t_point - eps;
}

// What the selection tests need: the projections, and how to tell what is visible.
typedef struct EditSel {
    const View3D* v;
    const Object* o;
    const Mesh* m;
    const EditVis* vis; // projections (always) and the depth buffer (vis->raster)
    mat4 model, inv, mvp;
    bool all_visible;   // X-ray
    const vec3* co;     // the positions picked (mesh_edit_co: the cage with On Cage)
    const float* vhide; // hidden vertices, edges and faces (mesh_hide.h; NULL: none): never picked
    const uint8_t* fhide;
    uint8_t* ehide;     // owned (sel_done)
} EditSel;

static bool sel_setup(EditSel* es, const View3D* v, const Object* o, const Mesh* m) {
    es->v = v, es->o = o, es->m = m;
    es->co = mesh_edit_co(m);
    es->vhide = mesh_hidden_verts(m);
    es->fhide = mesh_hidden_faces(m);
    es->ehide = NULL;
    es->model = object_matrix(o);
    if (!mat4_inverse(es->model, &es->inv)) return false;
    if (es->vhide || es->fhide) es->ehide = mesh_hidden_edges(m);
    es->mvp = mat4_mul(v->viewproj, es->model);
    es->all_visible = v->xray; // X-ray: occluded elements can be selected
    es->vis = es->all_visible ? vis_get(v, o, m, false) : vis_get(v, o, m, true);
    if (!es->vis) es->vis = vis_get(v, o, m, false); // no depth buffer: rays
    if (!es->vis) {
        free(es->ehide);
        es->ehide = NULL;
    }
    return es->vis != NULL;
}

static void sel_done(EditSel* es) {
    free(es->ehide);
    es->ehide = NULL;
}

// A vertex (vert) or another point of the mesh (vert UINT32_MAX, mesh space p) is visible.
static bool sel_visible(const EditSel* es, uint32_t vert, vec3 p) {
    if (es->all_visible) return true;
    float pp[4];
    const float* q = pp;
    if (vert != UINT32_MAX) q = es->vis->proj[vert];
    else vis_project_point(es->v, es->mvp, mat4_mul_point(es->model, p), p, pp);
    if (es->vis->raster) return vis_point(es->vis, es->v, es->m, q, vert);
    return point_visible_ray(es->v, es->m, es->inv, mat4_mul_point(es->model, p));
}

static float seg_dist2(float px, float py, float ax, float ay, float bx, float by, float* t_out) {
    float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    float t = len2 > 1e-9f ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0f;
    t = clampf(t, 0.0f, 1.0f);
    float cx = ax + dx * t - px, cy = ay + dy * t - py;
    *t_out = t;
    return cx * cx + cy * cy;
}

// The nearest visible vertex or edge to the mouse, per chunk (then the nearest of the chunks: the same element a
// serial loop keeps, the first among equals).
typedef struct PickJob {
    const EditSel* es;
    bool edges;
    float mx, my, r2;
    float* best_d2;
    int* best;
} PickJob;

#define PICK_CHUNK 32768

static void pick_chunk(void* arg, int c) {
    PickJob* j = arg;
    const EditSel* es = j->es;
    const Mesh* m = es->m;
    float best_d2 = j->r2;
    int best = -1;
    uint32_t n = j->edges ? m->edge_count + m->loose_count : m->vert_count; // the loose edges after the face ones
    uint32_t a = (uint32_t)c * PICK_CHUNK, b = a + PICK_CHUNK < n ? a + PICK_CHUNK : n;
    for (uint32_t i = a; i < b; i++) {
        if (!j->edges) {
            const float* p = es->vis->proj[i];
            if (p[3] == -FLT_MAX || (es->vhide && es->vhide[i] != 0.0f)) continue;
            float d2 = (p[0] - j->mx) * (p[0] - j->mx) + (p[1] - j->my) * (p[1] - j->my);
            if (d2 < best_d2 && sel_visible(es, i, es->co[i])) {
                best_d2 = d2;
                best = (int)i;
            }
        } else {
            uint32_t va, vb;
            if (!mesh_edge_verts(m, i, &va, &vb)) continue;
            if (i < m->edge_count ? es->ehide && es->ehide[i]
                                  : es->vhide && (es->vhide[va] != 0.0f || es->vhide[vb] != 0.0f))
                continue;
            const float* pa = es->vis->proj[va];
            const float* pb = es->vis->proj[vb];
            if (pa[3] == -FLT_MAX || pb[3] == -FLT_MAX) continue;
            float t, d2 = seg_dist2(j->mx, j->my, pa[0], pa[1], pb[0], pb[1], &t);
            if (d2 >= best_d2) continue;
            vec3 ca = es->co[va], cb = es->co[vb];
            if (sel_visible(es, UINT32_MAX, v3_add(ca, v3_scale(v3_sub(cb, ca), t)))) {
                best_d2 = d2;
                best = (int)i;
            }
        }
    }
    j->best_d2[c] = best_d2;
    j->best[c] = best;
}

// Face picking: the nearest triangle hit at the picked positions (the cage with On Cage), the hidden faces left out.
typedef struct FaceRayJob {
    const Mesh* m;
    const vec3* co;
    const float* vhide;
    const uint8_t* fhide;
    vec3 ro, rd;
    float* best;
    uint32_t* face;
} FaceRayJob;

#define FACE_RAY_CHUNK 65536

static void face_ray_chunk(void* arg, int c) {
    FaceRayJob* j = arg;
    const Mesh* m = j->m;
    uint32_t t0 = (uint32_t)c * FACE_RAY_CHUNK, t1 = t0 + FACE_RAY_CHUNK < m->tri_count ? t0 + FACE_RAY_CHUNK : m->tri_count;
    float best = -1.0f;
    uint32_t face = 0;
    for (uint32_t t = t0; t < t1; t++) {
        uint32_t f = m->tri_face[t];
        if (j->fhide && j->fhide[f]) continue;
        uint32_t v0i = m->loops[m->rindices[(size_t)t * 3]], v1i = m->loops[m->rindices[(size_t)t * 3 + 1]],
                 v2i = m->loops[m->rindices[(size_t)t * 3 + 2]];
        if (j->vhide && (j->vhide[v0i] != 0.0f || j->vhide[v1i] != 0.0f || j->vhide[v2i] != 0.0f)) continue;
        vec3 v0 = j->co[v0i], e1 = v3_sub(j->co[v1i], v0), e2 = v3_sub(j->co[v2i], v0);
        vec3 pv = v3_cross(j->rd, e2);
        float det = v3_dot(e1, pv);
        if (fabsf(det) < 1e-12f) continue;
        float inv_det = 1.0f / det;
        vec3 tv = v3_sub(j->ro, v0);
        float u = v3_dot(tv, pv) * inv_det;
        if (u < 0.0f || u > 1.0f) continue;
        vec3 qv = v3_cross(tv, e1);
        float w = v3_dot(j->rd, qv) * inv_det;
        if (w < 0.0f || u + w > 1.0f) continue;
        float d = v3_dot(e2, qv) * inv_det;
        if (d > 0.0f && (best < 0.0f || d < best)) {
            best = d;
            face = f;
        }
    }
    j->best[c] = best;
    j->face[c] = face;
}

static float edit_face_ray(const Mesh* m, vec3 ro, vec3 rd, uint32_t* face) {
    const vec3* co = mesh_edit_co(m);
    const float* vh = mesh_hidden_verts(m);
    const uint8_t* fh = mesh_hidden_faces(m);
    bool packed = m->rvert_count == m->loop_count && m->tri_face;
    if (!packed || (co == m->co && !vh && !fh)) return mesh_ray_hit(m, ro, rd, face); // the render triangles are these
    int chunks = (int)((m->tri_count + FACE_RAY_CHUNK - 1) / FACE_RAY_CHUNK);
    if (!chunks) return -1.0f;
    float best_buf[1];
    uint32_t face_buf[1];
    FaceRayJob j = { m, co, vh, fh, ro, rd, best_buf, face_buf };
    if (chunks > 1) {
        j.best = malloc(sizeof *j.best * (size_t)chunks);
        j.face = malloc(sizeof *j.face * (size_t)chunks);
        if (!j.best || !j.face) {
            free(j.best);
            free(j.face);
            return -1.0f;
        }
    }
    run_tasks(chunks, face_ray_chunk, &j);
    float best = -1.0f;
    for (int c = 0; c < chunks; c++)
        if (j.best[c] > 0.0f && (best < 0.0f || j.best[c] < best)) {
            best = j.best[c];
            if (face) *face = j.face[c];
        }
    if (chunks > 1) {
        free(j.best);
        free(j.face);
    }
    return best;
}

int edit_pick(const View3D* v, const Object* o, const Mesh* m, SelectMode mode, float mx, float my) {
    return edit_pick_ex(v, o, m, mode, mx, my, NULL);
}

float edit_pick_distance(const View3D* v, const Object* o, const Mesh* m, SelectMode mode, float mx, float my) {
    float d = FLT_MAX;
    return edit_pick_ex(v, o, m, mode, mx, my, &d) >= 0 ? d : FLT_MAX;
}

int edit_pick_ex(const View3D* v, const Object* o, const Mesh* m, SelectMode mode, float mx, float my, float* dist) {
    if (mode == SELECT_FACE) {
        mat4 inv;
        if (!mat4_inverse(object_matrix(o), &inv)) return -1;
        vec3 ro, rd;
        view3d_ray(v, mx, my, &ro, &rd);
        uint32_t face = 0;
        float t = edit_face_ray(m, mat4_mul_point(inv, ro), mat4_mul_dir(inv, rd), &face);
        if (dist && t >= 0.0f) *dist = v3_len(v3_sub(mat4_mul_point(object_matrix(o), v3_add(mat4_mul_point(inv, ro), v3_scale(mat4_mul_dir(inv, rd), t))), ro));
        return t >= 0.0f ? (int)face : -1;
    }
    EditSel es;
    if (!sel_setup(&es, v, o, m)) return -1;
    const float radius = 14.0f;
    uint32_t n = mode == SELECT_VERTEX ? m->vert_count : m->edge_count + m->loose_count;
    int chunks = (int)((n + PICK_CHUNK - 1) / PICK_CHUNK);
    if (!chunks) {
        sel_done(&es);
        return -1;
    }
    float best_buf[1];
    int idx_buf[1];
    PickJob j = { &es, mode != SELECT_VERTEX, mx, my, radius * radius, best_buf, idx_buf };
    if (chunks > 1) {
        j.best_d2 = malloc(sizeof *j.best_d2 * (size_t)chunks);
        j.best = malloc(sizeof *j.best * (size_t)chunks);
        if (!j.best_d2 || !j.best) {
            free(j.best_d2);
            free(j.best);
            sel_done(&es);
            return -1;
        }
    }
    run_tasks(chunks, pick_chunk, &j);
    sel_done(&es);
    float best_d2 = radius * radius;
    int best = -1;
    for (int c = 0; c < chunks; c++)
        if (j.best[c] >= 0 && j.best_d2[c] < best_d2) {
            best_d2 = j.best_d2[c];
            best = j.best[c];
        }
    if (chunks > 1) {
        free(j.best_d2);
        free(j.best);
    }
    if (dist && best >= 0) *dist = sqrtf(best_d2);
    return best;
}

static bool element_selected(const Mesh* m, SelectMode mode, int idx) {
    if (mode == SELECT_VERTEX) return m->vsel[idx];
    if (mode == SELECT_EDGE) return mesh_edge_selected(m, (uint32_t)idx);
    return mesh_face_selected(m, (uint32_t)idx);
}

static void set_element(Mesh* m, SelectMode mode, int idx, bool sel) {
    if (mode == SELECT_VERTEX) {
        m->vsel[idx] = sel;
    } else if (mode == SELECT_EDGE) {
        uint32_t a, b;
        if (mesh_edge_verts(m, (uint32_t)idx, &a, &b)) m->vsel[a] = m->vsel[b] = sel;
    } else {
        mesh_select_face(m, (uint32_t)idx, sel);
    }
    m->overlay_dirty = true;
}

void edit_click_select(const View3D* v, const Object* o, Mesh* m, SelectMode mode, float mx, float my, bool toggle) {
    int idx = edit_pick(v, o, m, mode, mx, my);
    if (toggle) {
        if (idx >= 0) set_element(m, mode, idx, !element_selected(m, mode, idx));
        return;
    }
    mesh_select_all(m, false); // clicking empty space deselects everything, like Blender
    if (idx >= 0) set_element(m, mode, idx, true);
}

// The region of a box selection; the circle selection (C) runs the same code with a circle inside the box's bounds.
static struct {
    bool circle;
    float cx, cy, r;
    const float (*lasso)[2]; // the lasso's points (a closed polygon), NULL: none
    int lasso_n;
} s_region;

bool edit_point_in_lasso(const float (*pts)[2], int n, float x, float y) {
    bool in = false; // crossings of a ray to the right (even-odd, as Blender's lasso)
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float xi = pts[i][0], yi = pts[i][1], xj = pts[j][0], yj = pts[j][1];
        if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) in = !in;
    }
    return in;
}

static bool inside(float x, float y, float x0, float y0, float x1, float y1) {
    if (!(x >= x0 && x <= x1 && y >= y0 && y <= y1)) return false;
    if (s_region.lasso) return edit_point_in_lasso(s_region.lasso, s_region.lasso_n, x, y);
    if (!s_region.circle) return true;
    float dx = x - s_region.cx, dy = y - s_region.cy;
    return dx * dx + dy * dy <= s_region.r * s_region.r;
}

// Distance in pixels from the circle's center to the segment a-b (a bone's body under the circle).
static float circle_seg_dist(float ax, float ay, float bx, float by) {
    float ex = bx - ax, ey = by - ay, l2 = ex * ex + ey * ey;
    float t = l2 > 0.0f ? ((s_region.cx - ax) * ex + (s_region.cy - ay) * ey) / l2 : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    float dx = ax + ex * t - s_region.cx, dy = ay + ey * t - s_region.cy;
    return sqrtf(dx * dx + dy * dy);
}

// Box selection: which vertices (or face centers) are inside and visible, in parallel.
typedef struct BoxJob {
    const EditSel* es;
    float x0, y0, x1, y1;
    uint8_t* in;
} BoxJob;

static void box_verts(void* arg, int c) {
    BoxJob* j = arg;
    const EditSel* es = j->es;
    uint32_t a = (uint32_t)c * PICK_CHUNK, b = a + PICK_CHUNK < es->m->vert_count ? a + PICK_CHUNK : es->m->vert_count;
    for (uint32_t i = a; i < b; i++) {
        const float* p = es->vis->proj[i];
        j->in[i] = p[3] != -FLT_MAX && !(es->vhide && es->vhide[i] != 0.0f) && inside(p[0], p[1], j->x0, j->y0, j->x1, j->y1) &&
                   sel_visible(es, i, es->co[i]);
    }
}

static void box_faces(void* arg, int c) {
    BoxJob* j = arg;
    const EditSel* es = j->es;
    uint32_t a = (uint32_t)c * PICK_CHUNK, b = a + PICK_CHUNK < es->m->face_count ? a + PICK_CHUNK : es->m->face_count;
    for (uint32_t f = a; f < b; f++) {
        const Mesh* m = es->m;
        bool hidden = es->fhide && es->fhide[f];
        vec3 cm = v3(0, 0, 0);
        for (uint32_t k = 0; k < m->face_size[f]; k++) { // the center at the picked positions
            uint32_t vi = m->loops[m->face_start[f] + k];
            cm = v3_add(cm, es->co[vi]);
            hidden = hidden || (es->vhide && es->vhide[vi] != 0.0f);
        }
        cm = v3_scale(cm, m->face_size[f] ? 1.0f / (float)m->face_size[f] : 0.0f);
        float p[4];
        if (hidden) {
            j->in[f] = 0;
            continue;
        }
        j->in[f] = vis_project_point(es->v, es->mvp, mat4_mul_point(es->model, cm), cm, p) &&
                   inside(p[0], p[1], j->x0, j->y0, j->x1, j->y1) && sel_visible(es, UINT32_MAX, cm);
    }
}

void edit_box_select(const View3D* v, const Object* o, Mesh* m, SelectMode mode, float x0, float y0, float x1, float y1,
                     SelectOp op) {
    if (x0 > x1) { float t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { float t = y0; y0 = y1; y1 = t; }
    EditSel es;
    if (!sel_setup(&es, v, o, m)) return;
    bool face = mode == SELECT_FACE;
    uint32_t n = face ? m->face_count : m->vert_count;
    BoxJob j = { &es, x0, y0, x1, y1, calloc(n ? n : 1, 1) };
    if (!j.in) {
        sel_done(&es);
        return;
    }
    run_tasks((int)((n + PICK_CHUNK - 1) / PICK_CHUNK), face ? box_faces : box_verts, &j);
    if (op == SELOP_SET) mesh_select_all(m, false);
    bool value = op != SELOP_SUB;
    if (op == SELOP_TOGGLE) { // each element inside changes state: the ones that leave first, then the ones that enter
        bool any = s_region.circle;
        uint32_t ne = mode == SELECT_VERTEX ? m->vert_count : mode == SELECT_EDGE ? m->edge_count : m->face_count;
        uint8_t* want = calloc(ne ? ne : 1, 1); // 1: deselect, 2: select
        for (uint32_t e = 0; want && e < ne; e++) {
            bool in, sel;
            if (mode == SELECT_VERTEX) in = j.in[e], sel = m->vsel[e];
            else if (mode == SELECT_EDGE) {
                bool ea = j.in[m->edges[e][0]], eb = j.in[m->edges[e][1]];
                in = (any ? (ea || eb) : (ea && eb)) && !(es.ehide && es.ehide[e]);
                sel = mesh_edge_selected(m, e);
            } else in = j.in[e], sel = mesh_face_selected(m, e);
            if (in) want[e] = sel ? 1 : 2;
        }
        for (int pass = 1; want && pass <= 2; pass++)
            for (uint32_t e = 0; e < ne; e++)
                if (want[e] == pass) set_element(m, mode, (int)e, pass == 2);
        free(want);
    } else if (mode == SELECT_VERTEX) {
        for (uint32_t i = 0; i < m->vert_count; i++)
            if (j.in[i]) m->vsel[i] = value;
    } else if (mode == SELECT_EDGE) {
        // A box takes the edges with both ends inside; the circle (a brush) the ones it touches, as in Blender
        bool any = s_region.circle;
        for (uint32_t e = 0; e < m->edge_count; e++) {
            bool ea = j.in[m->edges[e][0]], eb = j.in[m->edges[e][1]];
            if ((any ? (ea || eb) : (ea && eb)) && !(es.ehide && es.ehide[e])) set_element(m, mode, (int)e, value);
        }
        for (uint32_t e = 0; e < m->loose_count; e++) { // the loose edges (j.in leaves hidden vertices out)
            bool ea = j.in[m->loose[e][0]], eb = j.in[m->loose[e][1]];
            if (any ? (ea || eb) : (ea && eb)) set_element(m, mode, (int)(m->edge_count + e), value);
        }
    } else {
        for (uint32_t f = 0; f < m->face_count; f++)
            if (j.in[f]) set_element(m, mode, (int)f, value);
    }
    free(j.in);
    sel_done(&es);
    m->overlay_dirty = true;
}

// The screen rectangle of an object's drawn mesh (false: a vertex behind the eye, or no mesh: no rectangle)
static bool mesh_screen_rect(const View3D* v, const Scene* s, const Object* o, float r[4]) {
    const Mesh* m = object_eval_mesh(s, o);
    if (!m || !m->vert_count) return false;
    mat4 w = object_matrix(o);
    r[0] = r[1] = FLT_MAX, r[2] = r[3] = -FLT_MAX;
    for (uint32_t k = 0; k < m->vert_count; k++) {
        float sx, sy;
        if (!view3d_project(v, mat4_mul_point(w, m->co[k]), &sx, &sy)) return false;
        if (sx < r[0]) r[0] = sx;
        if (sy < r[1]) r[1] = sy;
        if (sx > r[2]) r[2] = sx;
        if (sy > r[3]) r[3] = sy;
    }
    return true;
}

// Box (and lasso, circle) select of objects, as Blender's: a mesh is taken when any part of it that shows is inside the
// region (rays through a grid of the region's pixels: the nearest mesh at each one, every mesh hit in X-ray), or when
// all of it is inside (a mesh smaller than the grid); objects without a mesh (lights, cameras, empties, armatures) by
// their origin. Before, a mesh needed its origin (pivot) inside (bug #139).
void object_box_select(const View3D* v, Scene* s, float x0, float y0, float x1, float y1, SelectOp op) {
    if (x0 > x1) { float t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { float t = y0; y0 = y1; y1 = t; }
    if (op == SELOP_SET) scene_deselect_all(s);
    int n = s->object_count;
    uint8_t* take = calloc((size_t)(n > 0 ? n : 1), 1);
    float (*rect)[4] = malloc(sizeof *rect * (size_t)(n > 0 ? n : 1));
    uint8_t* cand = calloc((size_t)(n > 0 ? n : 1), 1); // a mesh whose rectangle meets the region's (2: no rectangle)
    if (!take || !rect || !cand) {
        free(take), free(rect), free(cand);
        return;
    }
    // the grid: about 4000 rays at most, 3 px apart at least
    float area = (x1 - x0) * (y1 - y0);
    float step = fmaxf(3.0f, sqrtf(area / 4000.0f));
    for (int i = 0; i < n; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible || o->coll_hide_select || !view3d_shows(v, o) || !view3d_type_selectable(o->type)) continue;
        if (o->type == OBJ_GPENCIL) { // any shown point inside the region
            const GpData* g = object_gpencil_c(s, o);
            mat4 m = object_matrix(o);
            for (int l = 0; g && l < g->layer_count && !take[i]; l++) {
                int at = g->layers[l].hide ? -1 : gp_layer_frame_at(&g->layers[l], s->frame_current);
                const GpDrawing* d = at >= 0 ? g->layers[l].frames[at].drawing : NULL;
                for (int b = 0; d && b < d->block_count && !take[i]; b++) {
                    const GpBlock* bk = d->blocks[b];
                    for (int p = 0; p < bk->point_count && !take[i]; p++) {
                        float sx, sy;
                        if (view3d_project(v, mat4_mul_point(m, bk->points[p].co), &sx, &sy) &&
                            inside(sx, sy, x0, y0, x1, y1))
                            take[i] = 1;
                    }
                }
            }
            continue;
        }
        if (!object_has_mesh(o)) {
            float sx, sy;
            if (view3d_project(v, object_world_pos(o), &sx, &sy) && inside(sx, sy, x0, y0, x1, y1)) take[i] = 1;
            continue;
        }
        float* r = rect[i];
        if (!mesh_screen_rect(v, s, o, r)) {
            cand[i] = 2;
            continue;
        }
        if (r[2] < x0 || r[0] > x1 || r[3] < y0 || r[1] > y1) continue;
        cand[i] = 1;
        // all of it inside: taken (for a lasso or a circle, its rectangle's corners inside too)
        if (r[0] >= x0 && r[2] <= x1 && r[1] >= y0 && r[3] <= y1 && inside(r[0], r[1], x0, y0, x1, y1) &&
            inside(r[2], r[1], x0, y0, x1, y1) && inside(r[0], r[3], x0, y0, x1, y1) && inside(r[2], r[3], x0, y0, x1, y1))
            take[i] = 1;
    }
    for (float y = y0 + 0.5f * fminf(step, y1 - y0); y <= y1; y += step)
        for (float x = x0 + 0.5f * fminf(step, x1 - x0); x <= x1; x += step) {
            if (!inside(x, y, x0, y0, x1, y1)) continue;
            vec3 ro, rd;
            view3d_ray(v, x, y, &ro, &rd);
            int best = -1;
            float best_t = FLT_MAX;
            for (int i = 0; i < n; i++) {
                if (!cand[i]) continue;
                const float* r = rect[i];
                if (cand[i] == 1 && (x < r[0] || x > r[2] || y < r[1] || y > r[3])) continue;
                float t = object_ray_hit(s, &s->objects[i], ro, rd, NULL);
                if (t < 0.0f) continue;
                if (v->xray) take[i] = 1;
                else if (t < best_t) best_t = t, best = i;
            }
            if (best >= 0) take[best] = 1;
        }
    for (int i = 0; i < n; i++) {
        if (!take[i]) continue;
        Object* o = &s->objects[i];
        o->selected = op == SELOP_TOGGLE ? !o->selected : op != SELOP_SUB;
        if (o->selected && (s->active < 0 || !s->objects[s->active].selected)) s->active = i;
    }
    free(take), free(rect), free(cand);
}

// ---------------------------------------------------------------------------
// Bones (Pose Mode, and the joints of Edit Mode)
// ---------------------------------------------------------------------------

static void bone_ends(const Bone* b, bool edit, vec3* head, vec3* tail) {
    *head = edit ? b->head : bone_pose_head(b);
    *tail = edit ? b->tail : bone_pose_tail(b);
}

typedef struct BoneCand {
    int bone, part;
    float score; // pixels outside the drawn shape (0 inside it)
    float depth; // breaks ties between overlapping shapes: the nearest first
} BoneCand;

static int bone_cand_cmp(const void* pa, const void* pb) {
    const BoneCand *a = pa, *b = pb;
    if ((a->part != 0) != (b->part != 0)) return a->part != 0 ? -1 : 1; // joints win over bodies, as in Blender
    if (a->score != b->score) return a->score < b->score ? -1 : 1;
    return a->depth < b->depth ? -1 : (a->depth > b->depth ? 1 : 0);
}

// Hits are measured against the shape the viewport draws, not just the head-tail line: the octahedron (half width a
// tenth of the length at a tenth of the way, tapering to both ends) and the joint spheres. A thick bone is easy to
// click anywhere on its body, and of overlapping bodies the one under the mouse nearest to the eye wins.
static int bone_pick_impl(const Scene* s, const View3D* v, const Object* o, const Armature* a, bool edit, float mx, float my,
                          float tol, int* bones, int* parts, float* depths, int max, bool shown) {
    if (max <= 0 || a->bone_count <= 0) return 0;
    mat4 model = object_matrix(o);
    BoneCand* c = malloc(sizeof *c * (size_t)a->bone_count * 4);
    if (!c) return 0;
    int n = 0;
    bool stick = a->display == ARM_STICK;
    // Custom shape objects: clickable on their lines (and faces unless Wireframe), only there, as drawn
    int* shape_obj = s && bone_shapes_shown(a, edit) ? malloc(sizeof *shape_obj * (size_t)a->bone_count) : NULL;
    if (shape_obj && !bone_shape_resolve(s, a, shape_obj)) {
        free(shape_obj);
        shape_obj = NULL;
    }
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bone = &a->bones[b];
        if (!(shown ? armature_bone_visible(a, b) : armature_bone_selectable(a, b))) continue;
        if (shape_obj && shape_obj[b] >= 0) {
            float d = 0.0f, depth = 0.0f;
            mat4 world = mat4_mul(model, bone_shape_matrix(a, b));
            if (bone_shape_pick(s, v, world, &s->objects[shape_obj[b]], !bone->shape_wireframe, mx, my, &d, &depth) && d <= tol)
                c[n++] = (BoneCand){ b, 0, d, depth };
            continue;
        }
        // A control shape is clickable on its lines; with Shape Only, only there.
        bool shaped = !edit && a->show_shapes && bone->shape > BSHAPE_BONE && bone->shape < BSHAPE_COUNT;
        if (shaped) {
            vec3 pts[TL_BONE_SHAPE_MAX_POINTS];
            int segs = bone_shape_lines(bone->shape, pts, TL_BONE_SHAPE_MAX_POINTS);
            mat4 local = bone_shape_local(bone);
            mat4 sm = mat4_mul(model, bone_shape_matrix(a, b));
            mat4 pm = mat4_mul(model, bone->pose);
            bool bent = bone->bbone_offset >= 0 && !bone->shape_xform[0];
            float best = 1e9f, best_depth = 0.0f;
            for (int k = 0; k < segs; k++) {
                vec3 p0 = mat4_mul_point(sm, pts[k * 2]), p1 = mat4_mul_point(sm, pts[k * 2 + 1]);
                if (bent) { // a B-Bone's shape follows its curve (the line's ends on it)
                    p0 = mat4_mul_point(pm, armature_bbone_bend_point(a, b, mat4_mul_point(local, pts[k * 2]), false));
                    p1 = mat4_mul_point(pm, armature_bbone_bend_point(a, b, mat4_mul_point(local, pts[k * 2 + 1]), false));
                }
                float x0, y0, x1, y1, ss;
                if (!view3d_project(v, p0, &x0, &y0) || !view3d_project(v, p1, &x1, &y1)) continue;
                float d = sqrtf(seg_dist2(mx, my, x0, y0, x1, y1, &ss));
                if (d < best) {
                    best = d;
                    best_depth = v3_dot(v3_sub(v3_add(p0, v3_scale(v3_sub(p1, p0), ss)), v->eye), v->forward);
                }
            }
            if (best <= tol) c[n++] = (BoneCand){ b, 0, best, best_depth };
            if (bone->shape_wire) continue;
        }
        vec3 h, t;
        bone_ends(bone, edit, &h, &t);
        vec3 wh = mat4_mul_point(model, h), wt = mat4_mul_point(model, t);
        float hx, hy, tx, ty, s;
        if (!view3d_project(v, wh, &hx, &hy) || !view3d_project(v, wt, &tx, &ty)) continue;
        float wlen = v3_len(v3_sub(wt, wh));
        float d = sqrtf(seg_dist2(mx, my, hx, hy, tx, ty, &s));
        vec3 at = v3_add(wh, v3_scale(v3_sub(wt, wh), s));
        float depth = v3_dot(v3_sub(at, v->eye), v->forward);
        if (edit) { // joints (a connected head is its parent's tail)
            float jr = (stick ? 0.04f : 0.05f) * wlen;
            float dh = sqrtf((hx - mx) * (hx - mx) + (hy - my) * (hy - my)) - jr / view3d_pixel_size(v, wh);
            float dt = sqrtf((tx - mx) * (tx - mx) + (ty - my) * (ty - my)) - jr / view3d_pixel_size(v, wt);
            bool shared = bone->connected && bone->parent >= 0;
            if (!shared && dh <= tol) c[n++] = (BoneCand){ b, 1, fmaxf(dh, 0.0f), v3_dot(v3_sub(wh, v->eye), v->forward) };
            if (dt <= tol) c[n++] = (BoneCand){ b, 2, fmaxf(dt, 0.0f), v3_dot(v3_sub(wt, v->eye), v->forward) };
        }
        if (a->display == ARM_BBONE) { // the boxes of the segments, bent with a B-Bone (Edit Mode: its rest shape)
            const mat4* dsp = armature_bbone_display(a, b, edit);
            mat4 base = mat4_mul(model, edit ? bone->rest : bone->pose);
            int ns = dsp ? bone->bbone_segments : 1;
            float best = 1e9f, best_depth = depth;
            for (int k = 0; k < ns; k++) {
                mat4 m = dsp ? mat4_mul(base, dsp[k]) : mat4_mul(base, mat4_scale(v3(1, bone->length, 1)));
                vec3 p0 = mat4_mul_point(m, v3(0, 0, 0)), p1 = mat4_mul_point(m, v3(0, 1, 0));
                float wx = fmaxf(v3_len(mat4_mul_dir(m, v3(bone->bbone_x, 0, 0))), v3_len(mat4_mul_dir(m, v3(0, 0, bone->bbone_z))));
                float x0, y0, x1, y1, ss;
                if (!view3d_project(v, p0, &x0, &y0) || !view3d_project(v, p1, &x1, &y1)) continue;
                float sc = sqrtf(seg_dist2(mx, my, x0, y0, x1, y1, &ss));
                vec3 on = v3_add(p0, v3_scale(v3_sub(p1, p0), ss));
                sc -= wx / view3d_pixel_size(v, on);
                if (sc < best) {
                    best = sc;
                    best_depth = v3_dot(v3_sub(on, v->eye), v->forward);
                }
            }
            if (best <= tol) c[n++] = (BoneCand){ b, 0, fmaxf(best, 0.0f), best_depth };
            continue;
        }
        float half = 0.0f;
        if (!stick) {
            float wmax = 0.1f * wlen / view3d_pixel_size(v, at);
            half = wmax * (s < 0.1f ? s / 0.1f : (1.0f - s) / 0.9f);
        }
        float score = d - half;
        if (score <= tol) c[n++] = (BoneCand){ b, 0, fmaxf(score, 0.0f), depth };
    }
    free(shape_obj);
    qsort(c, (size_t)n, sizeof *c, bone_cand_cmp);
    // One entry per bone (its best part), in order.
    int count = 0;
    for (int k = 0; k < n && count < max; k++) {
        bool seen = false;
        for (int j = 0; j < count && !seen; j++) seen = bones[j] == c[k].bone;
        if (seen) continue;
        bones[count] = c[k].bone;
        if (parts) parts[count] = c[k].part;
        if (depths) depths[count] = c[k].depth;
        count++;
    }
    free(c);
    return count;
}

int bone_pick_all_ex(const Scene* s, const View3D* v, const Object* o, const Armature* a, bool edit, float mx, float my, float tol,
                     int* bones, int* parts, float* depths, int max) {
    return bone_pick_impl(s, v, o, a, edit, mx, my, tol, bones, parts, depths, max, false);
}

int bone_pick_all_shown(const Scene* s, const View3D* v, const Object* o, const Armature* a, bool edit, float mx, float my,
                        float tol, int* bones, int* parts, float* depths, int max) {
    return bone_pick_impl(s, v, o, a, edit, mx, my, tol, bones, parts, depths, max, true);
}

int bone_pick_all(const Scene* s, const View3D* v, const Object* o, const Armature* a, bool edit, float mx, float my, float tol,
                  int* bones, int* parts, int max) {
    return bone_pick_all_ex(s, v, o, a, edit, mx, my, tol, bones, parts, NULL, max);
}

int bone_pick(const Scene* s, const View3D* v, const Object* o, const Armature* a, bool edit, float mx, float my, float tol, int* part) {
    int b = -1, p = 0;
    if (bone_pick_all(s, v, o, a, edit, mx, my, tol, &b, &p, 1) < 1) b = -1;
    if (part) *part = b >= 0 ? p : 0;
    return b;
}

// Edit Mode: a connected joint is shared, so its selection is too.
static void sync_connected_joints(Armature* a) {
    for (int pass = 0; pass < 2; pass++)
        for (int b = 0; b < a->bone_count; b++) {
            Bone* bone = &a->bones[b];
            if (!bone->connected || bone->parent < 0 || bone->parent >= a->bone_count) continue;
            Bone* p = &a->bones[bone->parent];
            bool s = bone->select_head || p->select_tail;
            bone->select_head = p->select_tail = s;
        }
    for (int b = 0; b < a->bone_count; b++) { // a bone with both joints selected is selected
        Bone* bone = &a->bones[b];
        if (bone->select_head && bone->select_tail) bone->select = true;
    }
}

static void set_bone(Armature* a, int b, int part, bool edit, bool sel) {
    Bone* bone = &a->bones[b];
    if (!edit || part == 0) {
        bone->select = sel;
        if (edit) bone->select_head = bone->select_tail = sel;
    } else if (part == 1) {
        bone->select_head = sel;
        if (!sel) bone->select = false;
    } else {
        bone->select_tail = sel;
        if (!sel) bone->select = false;
    }
}

bool bone_click_select(const Scene* s, const View3D* v, const Object* o, Armature* a, bool edit, float mx, float my, bool extend, float tol) {
    int part = 0;
    int b = bone_pick(s, v, o, a, edit, mx, my, tol, &part);
    return bone_select_hit(a, b, part, edit, extend);
}

bool bone_select_hit(Armature* a, int b, int part, bool edit, bool extend) {
    if (extend) {
        if (b < 0) return false;
        const Bone* bone = &a->bones[b];
        bool on = !edit || part == 0 ? bone->select : (part == 1 ? bone->select_head : bone->select_tail);
        // Shift+click: the active selected bone deselects, any other becomes the selected active one.
        bool deselect = on && a->active == b;
        set_bone(a, b, part, edit, !deselect);
        if (!deselect) a->active = b;
    } else {
        armature_select_all(a, 1, edit); // clicking empty space deselects everything
        if (b >= 0) {
            set_bone(a, b, part, edit, true);
            a->active = b;
        }
    }
    if (edit) sync_connected_joints(a);
    return b >= 0;
}

uint64_t bone_selection_key(const Armature* a) {
    uint64_t h = 1469598103934665603ull ^ (uint64_t)(uint32_t)a->active;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bo = &a->bones[b];
        h = (h ^ (uint64_t)(bo->select | bo->select_head << 1 | bo->select_tail << 2)) * 1099511628211ull;
    }
    return h;
}

void bone_box_select(const View3D* v, const Object* o, Armature* a, bool edit, float x0, float y0, float x1, float y1,
                     SelectOp op) {
    if (x0 > x1) { float t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { float t = y0; y0 = y1; y1 = t; }
    if (op == SELOP_SET) armature_select_all(a, 1, edit);
    bool value = op != SELOP_SUB;
    mat4 model = object_matrix(o);
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bone = &a->bones[b];
        if (!armature_bone_selectable(a, b)) continue;
        vec3 h, t;
        bone_ends(bone, edit, &h, &t);
        float hx, hy, tx, ty;
        bool hp = view3d_project(v, mat4_mul_point(model, h), &hx, &hy);
        bool tp = view3d_project(v, mat4_mul_point(model, t), &tx, &ty);
        bool hin = hp && inside(hx, hy, x0, y0, x1, y1);
        bool tin = tp && inside(tx, ty, x0, y0, x1, y1);
        if (!edit && s_region.circle && hp && tp && !hin && !tin) // the circle over the bone's body
            hin = circle_seg_dist(hx, hy, tx, ty) <= s_region.r;
        if (op == SELOP_TOGGLE) { // the bone (its joints in Edit Mode) changes state
            if (edit) {
                if (hin) set_bone(a, b, 1, true, !bone->select_head);
                if (tin) set_bone(a, b, 2, true, !bone->select_tail);
                if (hin && tin) set_bone(a, b, 0, true, bone->select_head && bone->select_tail);
            } else if (hin || tin) {
                bone->select = !bone->select;
            }
        } else if (edit) {
            if (hin) set_bone(a, b, 1, true, value);
            if (tin) set_bone(a, b, 2, true, value);
            if (hin && tin) set_bone(a, b, 0, true, value);
        } else if (hin || tin) {
            bone->select = value;
        }
        if (value && bone->select && (a->active < 0 || !a->bones[a->active].select)) a->active = b;
    }
    if (edit) sync_connected_joints(a);
}

// ---------------------------------------------------------------------------
// Circle selection (C): the box selections with a circle of radius r around (cx, cy)
// ---------------------------------------------------------------------------

static void circle_begin(float cx, float cy, float r) {
    s_region.circle = true;
    s_region.cx = cx;
    s_region.cy = cy;
    s_region.r = r;
}

void edit_circle_select(const View3D* v, const Object* o, Mesh* m, SelectMode mode, float cx, float cy, float r, SelectOp op) {
    circle_begin(cx, cy, r);
    edit_box_select(v, o, m, mode, cx - r, cy - r, cx + r, cy + r, op);
    s_region.circle = false;
}

// The lasso: the box code over the polygon's bounds, with the polygon as the region.
static bool lasso_begin(const float (*pts)[2], int n, float b[4]) {
    if (!pts || n < 3) return false;
    b[0] = b[2] = pts[0][0], b[1] = b[3] = pts[0][1];
    for (int i = 1; i < n; i++) {
        if (pts[i][0] < b[0]) b[0] = pts[i][0];
        if (pts[i][0] > b[2]) b[2] = pts[i][0];
        if (pts[i][1] < b[1]) b[1] = pts[i][1];
        if (pts[i][1] > b[3]) b[3] = pts[i][1];
    }
    s_region.circle = false;
    s_region.lasso = pts;
    s_region.lasso_n = n;
    return true;
}

void edit_lasso_select(const View3D* v, const Object* o, Mesh* m, SelectMode mode, const float (*pts)[2], int n, SelectOp op) {
    float b[4];
    if (!lasso_begin(pts, n, b)) return;
    edit_box_select(v, o, m, mode, b[0], b[1], b[2], b[3], op);
    s_region.lasso = NULL;
}

void object_lasso_select(const View3D* v, Scene* s, const float (*pts)[2], int n, SelectOp op) {
    float b[4];
    if (!lasso_begin(pts, n, b)) return;
    object_box_select(v, s, b[0], b[1], b[2], b[3], op);
    s_region.lasso = NULL;
}

void bone_lasso_select(const View3D* v, const Object* o, Armature* a, bool edit, const float (*pts)[2], int n, SelectOp op) {
    float b[4];
    if (!lasso_begin(pts, n, b)) return;
    bone_box_select(v, o, a, edit, b[0], b[1], b[2], b[3], op);
    s_region.lasso = NULL;
}

void object_circle_select(const View3D* v, Scene* s, float cx, float cy, float r, SelectOp op) {
    circle_begin(cx, cy, r);
    object_box_select(v, s, cx - r, cy - r, cx + r, cy + r, op);
    s_region.circle = false;
}

void bone_circle_select(const View3D* v, const Object* o, Armature* a, bool edit, float cx, float cy, float r, SelectOp op) {
    circle_begin(cx, cy, r);
    bone_box_select(v, o, a, edit, cx - r, cy - r, cx + r, cy + r, op);
    s_region.circle = false;
}
