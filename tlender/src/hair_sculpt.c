// Grooming brushes (hair_sculpt.h).
#include "hair_sculpt.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

// The shared helpers of hair_gen.h (hash, rotations); no buffers are read here
#define HG_ARG const float *hg_guides, const float *hg_params
#define HG_PASS hg_guides, hg_params
#define HG_GUIDE(g, i) (hg_guides[(size_t)(g) * HG_STRIDE + (size_t)(i)])
#define HG_PARAM(i) (hg_params[(i)])
#include "hair_gen.h"

#define MAX_PTS 256

void hair_brush_defaults(HairBrush* b, int type) {
    memset(b, 0, sizeof *b);
    b->type = type;
    b->radius = 50.0f;
    b->strength = type == HBRUSH_COMB || type == HBRUSH_SNAKE_HOOK || type == HBRUSH_SLIDE ? 1.0f : 0.5f;
    b->add_count = 1;
    b->add_length = 0.1f;
    b->add_points = 8;
    b->add_interpolate = true;
    b->density_dist = 0.02f;
}

const char* hair_brush_name(int type) {
    static const char* names[HBRUSH_COUNT] = { N_("Pentear"), N_("Apagar"), N_("Adicionar"), N_("Densidade"),
                                               N_("Gancho"), N_("Crescer/Encolher"), N_("Pinçar"), N_("Estufar"),
                                               N_("Suavizar"), N_("Deslizar") };
    return type >= 0 && type < HBRUSH_COUNT ? names[type] : "?";
}

// --- Screen space --------------------------------------------------------------------------------------------------

typedef struct Proj {
    float x, y, w; // pixels and the clip w (<= 0: behind)
} Proj;

static Proj project(const HairStrokeView* v, vec3 world) {
    vec4 c = mat4_mul_v4(v->viewproj, (vec4){ world.x, world.y, world.z, 1.0f });
    Proj p = { 0, 0, c.w };
    if (c.w > 1e-6f) {
        p.x = (c.x / c.w * 0.5f + 0.5f) * v->width;
        p.y = (c.y / c.w * 0.5f + 0.5f) * v->height;
    }
    return p;
}

// The world point at pixel (x, y) at the depth of the clip point with w (exact in perspective and orthographic).
static vec3 unproject_at(const HairStrokeView* v, vec3 world_ref, float x, float y) {
    vec4 c = mat4_mul_v4(v->viewproj, (vec4){ world_ref.x, world_ref.y, world_ref.z, 1.0f });
    float nx = x / v->width * 2.0f - 1.0f, ny = y / v->height * 2.0f - 1.0f;
    vec4 q = { nx * c.w, ny * c.w, c.z, c.w };
    vec4 r = mat4_mul_v4(v->inv_viewproj, q);
    float w = fabsf(r.w) > 1e-20f ? r.w : 1.0f;
    return v3(r.x / w, r.y / w, r.z / w);
}

// Blender's smooth falloff (the brush curve "Smooth"): 3t^2 - 2t^3 of 1 - d/r
static float falloff(float d, float r) {
    if (d >= r) return 0.0f;
    float t = 1.0f - d / r;
    return t * t * (3.0f - 2.0f * t);
}

// --- Surface ray -------------------------------------------------------------------------------------------------

typedef struct RayJob {
    const Mesh* m;
    const vec3* p;
    vec3 o, d;
    float best[64];
    uint32_t tri[64];
    float b1[64], b2[64];
    int chunks;
} RayJob;

static void ray_chunk(void* arg, int c) {
    RayJob* j = arg;
    uint32_t n = j->m->tri_count, per = (n + (uint32_t)j->chunks - 1) / (uint32_t)j->chunks;
    uint32_t t0 = (uint32_t)c * per, t1 = t0 + per < n ? t0 + per : n;
    j->best[c] = FLT_MAX;
    j->tri[c] = UINT32_MAX;
    for (uint32_t t = t0; t < t1; t++) {
        const uint32_t* ri = j->m->rindices + 3 * t;
        vec3 a = j->p[j->m->loops[ri[0]]], b = j->p[j->m->loops[ri[1]]], cc = j->p[j->m->loops[ri[2]]];
        vec3 e1 = v3_sub(b, a), e2 = v3_sub(cc, a), pv = v3_cross(j->d, e2);
        float det = v3_dot(e1, pv);
        if (fabsf(det) < 1e-20f) continue;
        float inv = 1.0f / det;
        vec3 tv = v3_sub(j->o, a);
        float u = v3_dot(tv, pv) * inv;
        if (u < 0.0f || u > 1.0f) continue;
        vec3 qv = v3_cross(tv, e1);
        float w = v3_dot(j->d, qv) * inv;
        if (w < 0.0f || u + w > 1.0f) continue;
        float dist = v3_dot(e2, qv) * inv;
        if (dist > 0.0f && dist < j->best[c]) {
            j->best[c] = dist;
            j->tri[c] = t;
            j->b1[c] = u, j->b2[c] = w;
        }
    }
}

// The ray (hair space) against the surface: the closest triangle hit and its barycentric coordinates.
static bool ray_surface(const Mesh* m, const vec3* p, vec3 o, vec3 d, uint32_t* tri, float bary[2], float* dist) {
    if (!m || !m->tri_count || !m->rindices) return false;
    RayJob* j = malloc(sizeof *j);
    if (!j) return false;
    j->m = m, j->p = p, j->o = o, j->d = d;
    j->chunks = m->tri_count > 65536 ? 64 : 1;
    tl_parallel_for(j->chunks, ray_chunk, j);
    float best = FLT_MAX;
    bool hit = false;
    for (int c = 0; c < j->chunks; c++)
        if (j->tri[c] != UINT32_MAX && j->best[c] < best) {
            best = j->best[c];
            *tri = j->tri[c];
            bary[0] = j->b1[c], bary[1] = j->b2[c];
            hit = true;
        }
    if (dist) *dist = best;
    free(j);
    return hit;
}

static void mouse_ray(const HairStrokeView* v, float mx, float my, vec3* o, vec3* d) {
    float nx = mx / v->width * 2.0f - 1.0f, ny = my / v->height * 2.0f - 1.0f;
    vec3 a = mat4_mul_point(v->inv_viewproj, v3(nx, ny, 0.0f)), b = mat4_mul_point(v->inv_viewproj, v3(nx, ny, 1.0f));
    mat4 inv;
    if (!mat4_inverse(v->world, &inv)) inv = mat4_identity();
    *o = mat4_mul_point(inv, a);
    *d = v3_norm(v3_sub(mat4_mul_point(inv, b), *o));
}

bool hair_surface_raycast(const Mesh* rest, const vec3* def, const HairStrokeView* v, float mx, float my, uint32_t* tri,
                          float bary[2], vec3* world_hit) {
    vec3 o, d;
    mouse_ray(v, mx, my, &o, &d);
    float dist;
    if (!ray_surface(rest, def ? def : rest->co, o, d, tri, bary, &dist)) return false;
    if (world_hit) world_hit[0] = mat4_mul_point(v->world, v3_add(o, v3_scale(d, dist)));
    return true;
}

// --- The dab -------------------------------------------------------------------------------------------------------

typedef struct Dab {
    Hair* h;
    const Mesh* rest;
    const vec3* def;
    const HairBrush* b;
    const HairStrokeView* v;
    vec3* pts;        // the guides on the posed surface (hair space), edited, then mapped back
    float mx, my, px, py;
    bool mirror;      // the mirrored pass (X symmetry)
    uint32_t seed;
} Dab;

static vec3 to_world(const Dab* d, vec3 p) {
    if (d->mirror) p.x = -p.x;
    return mat4_mul_point(d->v->world, p);
}
static vec3 from_world_dir(const Dab* d, vec3 w) { // a world delta into the hair space (mirrored back)
    mat4 inv;
    if (!mat4_inverse(d->v->world, &inv)) inv = mat4_identity();
    vec3 l = mat4_mul_dir(inv, w);
    if (d->mirror) l.x = -l.x;
    return l;
}

// The weight of point p (hair space) under the brush: its falloff in screen space, 0 when behind.
static float point_weight(const Dab* d, vec3 p) {
    Proj s = project(d->v, to_world(d, p));
    if (s.w <= 0.0f) return 0.0f;
    float dx = s.x - d->mx, dy = s.y - d->my;
    return falloff(sqrtf(dx * dx + dy * dy), d->b->radius);
}

// Weight at the previous mouse position (what Snake Hook and Slide grab), and against the segment the mouse moved along
// in this dab (Comb: Blender measures the distance to that segment, so a fast stroke doesn't skip strands).
static float prev_weight(const Dab* d, vec3 p) {
    Proj s = project(d->v, to_world(d, p));
    if (s.w <= 0.0f) return 0.0f;
    float dx = s.x - d->px, dy = s.y - d->py;
    return falloff(sqrtf(dx * dx + dy * dy), d->b->radius);
}

static float stroke_weight(const Dab* d, vec3 p) {
    Proj s = project(d->v, to_world(d, p));
    if (s.w <= 0.0f) return 0.0f;
    float ex = d->mx - d->px, ey = d->my - d->py, l2 = ex * ex + ey * ey;
    float t = l2 > 0.0f ? clampf(((s.x - d->px) * ex + (s.y - d->py) * ey) / l2, 0.0f, 1.0f) : 0.0f;
    float dx = s.x - (d->px + ex * t), dy = s.y - (d->py + ey * t);
    return falloff(sqrtf(dx * dx + dy * dy), d->b->radius);
}

// The mouse motion as a hair space delta at p's depth.
static vec3 mouse_delta(const Dab* d, vec3 p) {
    vec3 w = to_world(d, p);
    vec3 a = unproject_at(d->v, w, d->px, d->py), b = unproject_at(d->v, w, d->mx, d->my);
    return from_world_dir(d, v3_sub(b, a));
}

// Keeps the segment lengths of curve c (rest lengths from len[]), from the root out.
static void keep_lengths(vec3* p, uint32_t n, const float* len) {
    for (uint32_t i = 1; i < n; i++) {
        vec3 e = v3_sub(p[i], p[i - 1]);
        float l = v3_len(e);
        if (l > 1e-12f) p[i] = v3_add(p[i - 1], v3_scale(e, len[i] / l));
    }
}

static void lengths(const vec3* p, uint32_t n, float* len) {
    len[0] = 0.0f;
    for (uint32_t i = 1; i < n; i++) len[i] = v3_len(v3_sub(p[i], p[i - 1]));
}

static bool brush_comb(Dab* d) {
    HairGuides* g = &d->h->guides;
    bool any = false;
    float len[MAX_PTS];
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], n = g->start[c + 1] - a;
        vec3* p = d->pts + a;
        lengths(p, n, len);
        bool moved = false;
        for (uint32_t i = 1; i < n; i++) {
            float w = stroke_weight(d, p[i]) * d->b->strength * g->sel[c];
            if (w <= 0.0f) continue;
            p[i] = v3_add(p[i], v3_scale(mouse_delta(d, p[i]), w));
            moved = true;
        }
        if (moved) {
            keep_lengths(p, n, len);
            any = true;
        }
    }
    return any;
}

static bool brush_snake(Dab* d) {
    HairGuides* g = &d->h->guides;
    bool any = false;
    float len[MAX_PTS];
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], n = g->start[c + 1] - a;
        vec3* p = d->pts + a;
        float w = prev_weight(d, p[n - 1]) * d->b->strength * g->sel[c];
        if (w <= 0.0f) continue;
        lengths(p, n, len);
        vec3 root0 = p[0];
        // The tip follows the mouse and pulls the curve after it (from the tip to the root), then the root goes back
        p[n - 1] = v3_add(p[n - 1], v3_scale(mouse_delta(d, p[n - 1]), w));
        for (uint32_t i = n - 1; i > 0; i--) {
            vec3 e = v3_sub(p[i - 1], p[i]);
            float l = v3_len(e);
            if (l > 1e-12f) p[i - 1] = v3_add(p[i], v3_scale(e, len[i] / l));
        }
        p[0] = root0; // the root stays: the curve keeps its new directions from there
        keep_lengths(p, n, len);
        any = true;
    }
    return any;
}

static bool brush_grow(Dab* d) {
    HairGuides* g = &d->h->guides;
    bool any = false;
    float f = 1.0f + 0.1f * d->b->strength * (d->b->invert ? -1.0f : 1.0f);
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], n = g->start[c + 1] - a;
        vec3* p = d->pts + a;
        float w = 0.0f;
        for (uint32_t i = 0; i < n; i++) w = fmaxf(w, point_weight(d, p[i]));
        w *= g->sel[c];
        if (w <= 0.0f) continue;
        float s = 1.0f + (f - 1.0f) * w;
        for (uint32_t i = 1; i < n; i++) p[i] = v3_add(p[0], v3_scale(v3_sub(p[i], p[0]), s));
        any = true;
    }
    return any;
}

static bool brush_pinch(Dab* d) {
    HairGuides* g = &d->h->guides;
    bool any = false;
    float len[MAX_PTS];
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], n = g->start[c + 1] - a;
        vec3* p = d->pts + a;
        lengths(p, n, len);
        bool moved = false;
        for (uint32_t i = 1; i < n; i++) {
            float w = point_weight(d, p[i]) * d->b->strength * g->sel[c] * 0.25f;
            if (w <= 0.0f) continue;
            // toward the brush center at the point's depth (away with invert)
            vec3 wp = to_world(d, p[i]);
            vec3 center = unproject_at(d->v, wp, d->mx, d->my);
            vec3 dl = from_world_dir(d, v3_sub(center, wp));
            p[i] = v3_add(p[i], v3_scale(dl, d->b->invert ? -w : w));
            moved = true;
        }
        if (moved) {
            keep_lengths(p, n, len);
            any = true;
        }
    }
    return any;
}

// The surface normal at a guide's root on the posed surface (hair space).
static vec3 root_normal(const Dab* d, uint32_t c) {
    const HairGuides* g = &d->h->guides;
    if (g->tri[c] >= d->rest->tri_count) return v3(0, 0, 1);
    const vec3* P = d->def ? d->def : d->rest->co;
    const uint32_t* ri = d->rest->rindices + 3 * g->tri[c];
    vec3 a = P[d->rest->loops[ri[0]]], b = P[d->rest->loops[ri[1]]], cc = P[d->rest->loops[ri[2]]];
    vec3 n = v3_cross(v3_sub(b, a), v3_sub(cc, a));
    return v3_dot(n, n) > 0.0f ? v3_norm(n) : v3(0, 0, 1);
}

static bool brush_puff(Dab* d) {
    HairGuides* g = &d->h->guides;
    bool any = false;
    float len[MAX_PTS];
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], n = g->start[c + 1] - a;
        vec3* p = d->pts + a;
        float w = 0.0f;
        for (uint32_t i = 0; i < n; i++) w = fmaxf(w, point_weight(d, p[i]));
        w *= d->b->strength * g->sel[c] * 0.3f;
        if (w <= 0.0f) continue;
        lengths(p, n, len);
        vec3 nrm = root_normal(d, c);
        float acc = 0.0f;
        for (uint32_t i = 1; i < n; i++) {
            acc += len[i];
            vec3 target = d->b->invert ? v3_add(p[0], v3_scale(v3_norm(v3_sub(p[i], v3_scale(nrm, v3_dot(v3_sub(p[i], p[0]), nrm)))), acc))
                                       : v3_add(p[0], v3_scale(nrm, acc));
            float f = w * (1.0f - (float)i / (float)n * 0.5f); // more at the root, like Blender's puff
            p[i] = v3_add(p[i], v3_scale(v3_sub(target, p[i]), f));
        }
        keep_lengths(p, n, len);
        any = true;
    }
    return any;
}

static bool brush_smooth(Dab* d) {
    HairGuides* g = &d->h->guides;
    bool any = false;
    float len[MAX_PTS];
    vec3 tmp[MAX_PTS];
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], n = g->start[c + 1] - a;
        if (n < 3) continue;
        vec3* p = d->pts + a;
        bool moved = false;
        lengths(p, n, len);
        memcpy(tmp, p, sizeof *p * n);
        for (uint32_t i = 1; i + 1 < n; i++) {
            float w = point_weight(d, tmp[i]) * d->b->strength * g->sel[c];
            if (w <= 0.0f) continue;
            vec3 mid = v3_scale(v3_add(tmp[i - 1], tmp[i + 1]), 0.5f);
            p[i] = v3_add(tmp[i], v3_scale(v3_sub(mid, tmp[i]), 0.5f * w)); // half way per dab, like a damped Laplacian
            moved = true;
        }
        if (moved) {
            keep_lengths(p, n, len);
            any = true;
        }
    }
    return any;
}

static bool brush_delete(Dab* d, bool* keep) {
    HairGuides* g = &d->h->guides;
    bool any = false;
    for (uint32_t c = 0; c < g->count; c++) {
        if (!keep[c]) continue;
        for (uint32_t i = g->start[c]; i < g->start[c + 1]; i++)
            if (point_weight(d, d->pts[i]) > 0.0f) {
                keep[c] = false;
                any = true;
                break;
            }
    }
    return any;
}

// Moves the roots under the brush along the surface with the mouse: each one goes to the surface point under its
// screen position moved by the mouse, the curve with it.
static bool brush_slide(Dab* d) {
    HairGuides* g = &d->h->guides;
    bool any = false;
    float dx = d->mx - d->px, dy = d->my - d->py;
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], n = g->start[c + 1] - a;
        float w = prev_weight(d, d->pts[a]) * d->b->strength * g->sel[c];
        if (w <= 0.0f) continue;
        Proj s = project(d->v, to_world(d, d->pts[a]));
        float tx = s.x + dx * w, ty = s.y + dy * w;
        uint32_t tri;
        float bary[2];
        vec3 o, dir;
        mouse_ray(d->v, tx, ty, &o, &dir);
        if (d->mirror) o.x = -o.x, dir.x = -dir.x;
        if (!ray_surface(d->rest, d->def ? d->def : d->rest->co, o, dir, &tri, bary, NULL)) continue;
        // the new root on the posed surface, the shape translated with it; then attached there
        const vec3* P = d->def ? d->def : d->rest->co;
        const uint32_t* ri = d->rest->rindices + 3 * tri;
        vec3 root = v3_add(v3_add(v3_scale(P[d->rest->loops[ri[0]]], 1.0f - bary[0] - bary[1]), v3_scale(P[d->rest->loops[ri[1]]], bary[0])),
                           v3_scale(P[d->rest->loops[ri[2]]], bary[1]));
        vec3 t = v3_sub(root, d->pts[a]);
        for (uint32_t i = 0; i < n; i++) d->pts[a + i] = v3_add(d->pts[a + i], t);
        g->tri[c] = tri;
        g->bary[c][0] = bary[0], g->bary[c][1] = bary[1];
        hair_surface_point(d->rest, tri, bary, NULL, g->uv[c]);
        any = true;
    }
    return any;
}

// New curves at random points of the brush circle on the surface (Add), shaped like the curves around them or straight
// along the normal; with min_dist (Density) a root closer than that to another is not added.
static int brush_add(Dab* d, int count, float min_dist, vec3** pts_io, uint32_t* pts_cap) {
    HairGuides* g = &d->h->guides;
    const HairBrush* b = d->b;
    int added = 0;
    const vec3* P = d->def ? d->def : d->rest->co;
    vec3 buf[MAX_PTS];
    for (int k = 0; k < count * 4 && added < count; k++) {
        uint32_t s = hg_hash(d->seed + (uint32_t)k * 0x9e3779b9u);
        float r = b->radius * sqrtf((float)(s & 0xffff) / 65535.0f), a = (float)(s >> 16) / 65535.0f * 6.2831853f;
        if (count == 1 && k == 0) r = 0.0f; // one curve: under the mouse
        uint32_t tri;
        float bary[2];
        vec3 o, dir;
        mouse_ray(d->v, d->mx + r * cosf(a), d->my + r * sinf(a), &o, &dir);
        if (d->mirror) o.x = -o.x, dir.x = -dir.x;
        if (!ray_surface(d->rest, P, o, dir, &tri, bary, NULL)) continue;
        vec3 nrm;
        float uv[2];
        vec3 rroot = hair_surface_point(d->rest, tri, bary, &nrm, uv); // rest
        if (min_dist > 0.0f) {
            bool near = false;
            for (uint32_t c = 0; c < g->count && !near; c++) {
                vec3 gr = g->tri[c] < d->rest->tri_count ? hair_surface_point(d->rest, g->tri[c], g->bary[c], NULL, NULL) : g->pts[g->start[c]];
                near = v3_len(v3_sub(gr, rroot)) < min_dist;
            }
            if (near) continue;
        }
        // Shape: the closest curves' (length, shape and point count), else straight
        int n = b->add_points < 2 ? 2 : (b->add_points > MAX_PTS ? MAX_PTS : b->add_points);
        float length = b->add_length;
        bool shaped = false;
        if (b->add_interpolate && g->count) {
            uint32_t best = UINT32_MAX;
            float bd = FLT_MAX;
            for (uint32_t c = 0; c < g->count; c++) {
                vec3 gr = g->pts[g->start[c]];
                float dd = v3_len(v3_sub(gr, rroot));
                if (dd < bd) bd = dd, best = c;
            }
            if (best != UINT32_MAX) {
                uint32_t ga = g->start[best], gn = g->start[best + 1] - ga;
                vec3 gn_nrm = v3(0, 0, 1);
                if (g->tri[best] < d->rest->tri_count) hair_surface_point(d->rest, g->tri[best], g->bary[best], &gn_nrm, NULL);
                n = (int)gn;
                for (uint32_t i = 0; i < gn; i++) buf[i] = v3_add(rroot, hg_rot_between(gn_nrm, nrm, v3_sub(g->pts[ga + i], g->pts[ga])));
                shaped = true;
            }
        }
        if (!shaped)
            for (int i = 0; i < n; i++) buf[i] = v3_add(rroot, v3_scale(nrm, length * (float)i / (float)(n - 1)));
        if (guides_add(g, buf, (uint32_t)n, tri, bary, uv) < 0) break;
        // keep the posed copy in step (the new curve, posed: rest mapped through its triangle)
        if (*pts_cap < g->pt_count) {
            uint32_t cap = g->pt_cap;
            vec3* np = realloc(*pts_io, sizeof *np * cap);
            if (!np) break;
            *pts_io = np;
            *pts_cap = cap;
            d->pts = np;
        }
        hair_guides_map(d->h, d->rest, d->def, g->pts, d->pts, false);
        if (!d->def) memcpy(d->pts, g->pts, sizeof *d->pts * g->pt_count);
        added++;
    }
    return added;
}

static bool brush_density_remove(Dab* d, bool* keep) {
    HairGuides* g = &d->h->guides;
    float md = d->b->density_dist;
    bool any = false;
    for (uint32_t c = 0; c < g->count; c++) {
        if (!keep[c] || point_weight(d, d->pts[g->start[c]]) <= 0.0f) continue;
        for (uint32_t e = 0; e < c; e++) // a later curve too close to an earlier kept one goes
            if (keep[e] && v3_len(v3_sub(g->pts[g->start[e]], g->pts[g->start[c]])) < md) {
                keep[c] = false;
                any = true;
                break;
            }
    }
    return any;
}

int hair_sculpt_dab(Hair* h, const Mesh* rest, const vec3* def, const HairBrush* b, const HairStrokeView* v, float mx,
                    float my, float px, float py, uint32_t seed) {
    HairGuides* g = &h->guides;
    if (!rest) return HDAB_NONE;
    uint32_t cap = g->pt_cap > g->pt_count ? g->pt_cap : g->pt_count;
    vec3* pts = malloc(sizeof *pts * (cap ? cap : 1));
    bool* keep = malloc(g->count ? g->count : 1);
    if (!pts || !keep) {
        free(pts);
        free(keep);
        return HDAB_NONE;
    }
    memset(keep, 1, g->count ? g->count : 1);
    if (def) hair_guides_map(h, rest, def, g->pts, pts, false);
    else memcpy(pts, g->pts, sizeof *pts * g->pt_count);
    int result = HDAB_NONE;
    for (int pass = 0; pass < (b->symmetry_x ? 2 : 1); pass++) {
        Dab d = { h, rest, def, b, v, pts, mx, my, px, py, pass == 1, seed + (uint32_t)pass * 7919u };
        bool shapes = false;
        switch (b->type) {
        case HBRUSH_COMB: shapes = brush_comb(&d); break;
        case HBRUSH_SNAKE_HOOK: shapes = brush_snake(&d); break;
        case HBRUSH_GROW: shapes = brush_grow(&d); break;
        case HBRUSH_PINCH: shapes = brush_pinch(&d); break;
        case HBRUSH_PUFF: shapes = brush_puff(&d); break;
        case HBRUSH_SMOOTH: shapes = brush_smooth(&d); break;
        case HBRUSH_SLIDE:
            if (brush_slide(&d)) result |= HDAB_TOPOLOGY;
            break;
        case HBRUSH_DELETE:
            if (brush_delete(&d, keep)) result |= HDAB_TOPOLOGY;
            break;
        case HBRUSH_ADD:
        case HBRUSH_DENSITY:
            if (b->type == HBRUSH_DENSITY && b->invert) {
                if (brush_density_remove(&d, keep)) result |= HDAB_TOPOLOGY;
            } else {
                uint32_t before = g->count;
                if (brush_add(&d, b->add_count > 0 ? b->add_count : 1, b->type == HBRUSH_DENSITY ? b->density_dist : 0.0f, &pts, &cap)) {
                    result |= HDAB_TOPOLOGY;
                    bool* nk = realloc(keep, g->count);
                    if (nk) {
                        keep = nk;
                        memset(keep + before, 1, g->count - before);
                    }
                }
            }
            break;
        default: break;
        }
        if (shapes) result |= HDAB_SHAPES;
    }
    // Back to the rest space; the roots stay where they are attached
    if (result & (HDAB_SHAPES | HDAB_TOPOLOGY)) {
        vec3* back = malloc(sizeof *back * (g->pt_count ? g->pt_count : 1));
        if (back) {
            if (def) hair_guides_map(h, rest, def, pts, back, true);
            else memcpy(back, pts, sizeof *back * g->pt_count);
            for (uint32_t c = 0; c < g->count; c++) { // the root on its attachment point (the curve with it)
                uint32_t a = g->start[c];
                vec3 r = g->tri[c] < rest->tri_count ? hair_surface_point(rest, g->tri[c], g->bary[c], NULL, NULL) : back[a];
                vec3 t = v3_sub(r, back[a]);
                for (uint32_t i = a; i < g->start[c + 1]; i++) g->pts[i] = v3_add(back[i], t);
            }
            free(back);
        }
    }
    bool removed = false;
    for (uint32_t c = 0; c < g->count; c++) removed = removed || !keep[c];
    if (removed) guides_remove(g, keep);
    free(pts);
    free(keep);
    if (result & HDAB_TOPOLOGY) hair_changed(h);
    else if (result & HDAB_SHAPES) hair_shapes_changed(h);
    return result;
}
