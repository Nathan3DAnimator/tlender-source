// Sculpt brushes (see sculpt.h): each dab runs once per symmetry pass (Blender's mirrored and radial passes, in
// Blender's order), over the tree's leaves under the brush in parallel. A pass computes the new positions (or mask)
// of the leaves' vertices into a buffer from the current ones, then writes them: the result doesn't depend on the
// threads. Grab-like brushes (Grab, Elastic Deform, Pose, Boundary, Rotate, Cloth) work from the positions the stroke
// started with, on what was under the brush at the start.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "platform.h"
#include "mesh_attr.h"
#include "sculpt.h"
#include "sculpt_intern.h"

#define MAX_NODES 65536
#define MAX_NB 64

// ---------------------------------------------------------------------------------------------------------------
// Symmetry passes
// ---------------------------------------------------------------------------------------------------------------

typedef struct SymX {
    int flip;    // bits X 1, Y 2, Z 4
    float r[9];  // radial rotation (row-major), applied after the flip
} SymX;

static vec3 symx_vec(const SymX* x, vec3 p) {
    if (x->flip & 1) p.x = -p.x;
    if (x->flip & 2) p.y = -p.y;
    if (x->flip & 4) p.z = -p.z;
    const float* r = x->r;
    return v3(r[0] * p.x + r[1] * p.y + r[2] * p.z, r[3] * p.x + r[4] * p.y + r[5] * p.z, r[6] * p.x + r[7] * p.y + r[8] * p.z);
}

static void rot_axis(float r[9], int axis, float a) {
    float c = cosf(a), s = sinf(a);
    float m[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    if (axis == 0) m[4] = c, m[5] = -s, m[7] = s, m[8] = c;
    else if (axis == 1) m[0] = c, m[2] = s, m[6] = -s, m[8] = c;
    else m[0] = c, m[1] = -s, m[3] = s, m[4] = c;
    memcpy(r, m, sizeof m);
}

// Blender's order: each flip of the enabled axes, and after each one its radial copies around X, Y and Z.
static int sym_passes(const SculptSettings* set, SymX* out, int cap, bool radial_ok) {
    int n = 0;
    int symm = set->symmetry & 7;
    for (int i = 0; i <= 7; i++) {
        if (i && (i & ~symm)) continue;
        SymX x = { i, { 1, 0, 0, 0, 1, 0, 0, 0, 1 } };
        if (n < cap) out[n++] = x;
        for (int a = 0; a < 3 && radial_ok; a++) {
            int count = set->radial[a];
            for (int k = 1; k < count && n < cap; k++) {
                SymX y = x;
                rot_axis(y.r, a, 2.0f * TL_PI * (float)k / (float)count);
                out[n++] = y;
            }
        }
    }
    return n;
}

// ---------------------------------------------------------------------------------------------------------------
// The stroke's per-pass data
// ---------------------------------------------------------------------------------------------------------------

typedef struct SculptPass {
    int* nodes;              // the leaves under the brush at the start (grab-like brushes)
    int node_count;
    vec3 loc0, nrm0;         // the start, through this pass's symmetry
    float* factor;           // Pose / Boundary: per vertex (session's vert_cap)
    vec3 origin;             // Pose: the pivot; Boundary: the boundary's center
    vec3 axis;               // Boundary: the twist axis
    vec3* bpos;              // Boundary: per vertex, its nearest boundary point and the boundary's tangent there
    vec3* btan;
    // Cloth: the simulated vertices (positions, previous positions), their links and rest lengths, pinned ones
    uint32_t* cverts;
    uint32_t ccount;
    vec3* cpos;
    vec3* cprev;
    uint32_t (*clinks)[2];
    float* crest;
    uint32_t clink_count;
    uint8_t* cpin;
    uint32_t* cidx;          // per vertex: its cloth index, UINT32_MAX
} SculptPass;

static void pass_free(SculptPass* p) {
    free(p->nodes);
    free(p->factor);
    free(p->bpos);
    free(p->btan);
    free(p->cverts);
    free(p->cpos);
    free(p->cprev);
    free(p->clinks);
    free(p->crest);
    free(p->cpin);
    free(p->cidx);
    memset(p, 0, sizeof *p);
}

static bool brush_from_start(int type) {
    return type == SB_GRAB || type == SB_TOPOLOGY || type == SB_ELASTIC_DEFORM || type == SB_POSE || type == SB_BOUNDARY ||
           type == SB_ROTATE || type == SB_CLOTH;
}

static bool brush_uses_orig(int type) {
    return brush_from_start(type) || type == SB_DRAW_SHARP || type == SB_LAYER;
}

static bool brush_radial_ok(int type) { return !(type == SB_POSE || type == SB_BOUNDARY || type == SB_CLOTH); }

// ---------------------------------------------------------------------------------------------------------------
// The context of one pass
// ---------------------------------------------------------------------------------------------------------------

typedef struct BrushCtx {
    SculptSession* ss;
    SculptStrokeState* st;
    const SculptSettings* set;
    const SculptBrush* b;
    int type;
    SculptPass* pd;
    vec3 loc, nrm, delta, view;
    float radius, pressure, angle;
    float bstrength, root_alpha;
    bool flip, projected, orig;
    vec3 area_no, area_co, plane_co, plane_no;
    vec3 tx, ty;               // local frame along the stroke (clay strips, multiplane, clay thumb)
    float sq_p;                // clay thumb: the tip's superellipse exponent
    float cs_half;             // clay strips: the square tip's half side in radii
    // texture
    const TlImage* tex;
    float tex_cs, tex_sn;
    vec3 tex_u, tex_v;
    // auto-masking
    uint32_t am;
    int32_t am_fset;
    uint32_t am_stamp;
    // output, per leaf: new positions / mask from out_off[i]
    int* nodes;
    int node_count;
    uint32_t* out_off;
    vec3* out_co;
    float* out_mask;
    // multires base surface (displacement brushes)
    const vec3* base;
    // elastic
    float ka, kb, keps;
    vec3 kf;
    bool par;                  // enough vertices to wake the thread pool
    // pose
    float pose_q[4];
    vec3 pose_scale_axis;
    float pose_scale;
} BrushCtx;

static inline float* mask_of(const SculptSession* ss) { return sculpt_mask(ss->m); }

// fn over the pass's leaves: in the pool when there is enough work for it (waking it costs ~0.2 ms)
static void run_leaves(const struct BrushCtx* c, void (*fn)(void*, int), void* arg) {
    if (c->par) tl_parallel_for(c->node_count, fn, arg);
    else
        for (int i = 0; i < c->node_count; i++) fn(arg, i);
}

// Blender's brush_strength: the strength of the whole dab from the brush, its direction and the pressure
static float brush_strength(const BrushCtx* c, float overlap) {
    const SculptBrush* b = c->b;
    float root = b->strength, alpha = root * root, pressure = b->pressure_strength ? c->pressure : 1.0f;
    float flip = c->flip ? -1.0f : 1.0f, feather = 1.0f;
    switch (c->type) {
    case SB_CLAY:
    case SB_DRAW_SHARP:
    case SB_DRAW:
    case SB_LAYER: return alpha * flip * pressure * overlap * feather;
    case SB_DISPLACEMENT_ERASER:
    case SB_DISPLACEMENT_SMEAR: return alpha * pressure * overlap * feather;
    case SB_CLOTH: return root * pressure * feather * flip;
    case SB_CLAY_STRIPS: return alpha * flip * powf(pressure, 1.5f) * overlap * feather * 0.13f; // the height of Blender 5.1's stroke
    case SB_CLAY_THUMB: return alpha * flip * pressure * pressure * overlap * feather * 1.3f;
    case SB_MASK: overlap = (1.0f + overlap) / 2.0f; return b->mask_tool == 0 ? alpha * flip * pressure * overlap * feather : alpha * pressure * feather;
    case SB_DRAW_FACE_SETS: return root * pressure * feather;
    case SB_PAINT: return root * pressure * feather; // I31: the color's opacity per dab
    case SB_CREASE:
    case SB_BLOB: return alpha * flip * pressure * overlap * feather;
    case SB_INFLATE: return (c->flip ? 0.125f : 0.25f) * alpha * flip * pressure * overlap * feather;
    case SB_MULTIPLANE_SCRAPE: overlap = (1.0f + overlap) / 2.0f; return alpha * flip * pressure * overlap * feather;
    case SB_FILL:
    case SB_SCRAPE:
    case SB_FLATTEN:
        if (!c->flip) {
            overlap = (1.0f + overlap) / 2.0f;
            return alpha * pressure * overlap * feather;
        }
        return 0.5f * alpha * flip * pressure * overlap * feather;
    case SB_SMOOTH: return flip * alpha * pressure * feather;
    case SB_PINCH: return (c->flip ? 0.25f : 1.0f) * alpha * flip * pressure * overlap * feather;
    case SB_NUDGE: overlap = (1.0f + overlap) / 2.0f; return alpha * pressure * overlap * feather;
    case SB_THUMB: return alpha * pressure * feather;
    case SB_SNAKE_HOOK: return root * feather;
    case SB_GRAB:
    case SB_TOPOLOGY: return root * feather;
    case SB_ROTATE: return alpha * pressure * feather;
    case SB_ELASTIC_DEFORM:
    case SB_POSE:
    case SB_BOUNDARY: return root * feather;
    case SB_SLIDE_RELAX: return alpha * pressure * overlap * feather * flip;
    case SB_SIMPLIFY: return alpha * pressure * feather;
    default: return 0.0f;
    }
}

// Blender's paint_stroke_integrate_overlap: 1 over the largest sum of the falloffs of overlapping dabs
float sculpt_overlap_factor(const SculptBrush* b) {
    if (!b->space_atten || b->spacing >= 100.0f || b->stroke != SSTROKE_SPACE) return 1.0f;
    float spacing = b->spacing < 1.0f ? 1.0f : b->spacing;
    int n = (int)(100.0f / spacing);
    float h = spacing / 50.0f, mx = 0.0f;
    for (int i = 0; i < 10; i++) {
        float x0 = (float)i * 0.1f - 1.0f, sum = 0.0f;
        for (int k = 0; k < n; k++) {
            float xx = fabsf(x0 + (float)k * h);
            if (xx < 1.0f) sum += sculpt_curve_strength(b, xx, 1.0f);
        }
        if (sum > mx) mx = sum;
    }
    return mx > 0.0f ? 1.0f / mx : 1.0f;
}

// ---------------------------------------------------------------------------------------------------------------
// Textures (the brush's alpha)
// ---------------------------------------------------------------------------------------------------------------

static float proc_noise(float x, float y) {
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - (float)xi, fy = y - (float)yi;
    float a = (float)(sculpt_hash((uint32_t)xi * 73856093u ^ (uint32_t)yi * 19349663u) & 0xffff) / 65535.0f;
    float b = (float)(sculpt_hash((uint32_t)(xi + 1) * 73856093u ^ (uint32_t)yi * 19349663u) & 0xffff) / 65535.0f;
    float c = (float)(sculpt_hash((uint32_t)xi * 73856093u ^ (uint32_t)(yi + 1) * 19349663u) & 0xffff) / 65535.0f;
    float d = (float)(sculpt_hash((uint32_t)(xi + 1) * 73856093u ^ (uint32_t)(yi + 1) * 19349663u) & 0xffff) / 65535.0f;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    return (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy;
}

// The texture's value at (u, v) in the brush's square (-1..1 across the diameter), 0..1
static float tex_sample(const BrushCtx* c, float u, float v) {
    const SculptBrush* b = c->b;
    float s = b->tex_scale > 1e-3f ? b->tex_scale : 1e-3f;
    float x = (u * c->tex_cs - v * c->tex_sn) / s + b->tex_offset[0];
    float y = (u * c->tex_sn + v * c->tex_cs) / s + b->tex_offset[1];
    if (b->tex_proc == 1) return 0.6f * proc_noise(x * 4.0f, y * 4.0f) + 0.4f * proc_noise(x * 9.0f, y * 9.0f);
    if (b->tex_proc == 2) return 0.5f + 0.5f * cosf(sqrtf(x * x + y * y) * 12.0f);
    if (b->tex_proc == 3) {
        float fx = x * 3.0f - floorf(x * 3.0f) - 0.5f, fy = y * 3.0f - floorf(y * 3.0f) - 0.5f;
        return clampf(1.0f - sqrtf(fx * fx + fy * fy) * 3.0f, 0.0f, 1.0f);
    }
    const TlImage* im = c->tex;
    if (!im || !im->texels || im->width <= 0 || im->height <= 0) return 1.0f;
    float tu = x * 0.5f + 0.5f, tv = y * 0.5f + 0.5f;
    tu -= floorf(tu);
    tv -= floorf(tv);
    int ix = (int)(tu * (float)im->width), iy = (int)((1.0f - tv) * (float)im->height);
    if (ix >= im->width) ix = im->width - 1;
    if (iy >= im->height) iy = im->height - 1;
    uint32_t t = im->texels[(size_t)iy * (size_t)im->width + (size_t)ix];
    float r = (float)(t & 255), g = (float)((t >> 8) & 255), bb = (float)((t >> 16) & 255), a = (float)(t >> 24);
    return (0.2126f * r + 0.7152f * g + 0.0722f * bb) / 255.0f * (a / 255.0f);
}

static float tex_factor(const BrushCtx* c, vec3 p) {
    const SculptBrush* b = c->b;
    if (!b->tex_proc && !c->tex) return 1.0f;
    vec3 d = v3_sub(p, c->loc);
    float r = c->radius > 1e-12f ? c->radius : 1e-12f;
    if (b->tex_map == STEX_TILED) {
        float s = 2.0f * r;
        return tex_sample(c, p.x / s, p.y / s);
    }
    return tex_sample(c, v3_dot(d, c->tex_u) / r, v3_dot(d, c->tex_v) / r);
}

// ---------------------------------------------------------------------------------------------------------------
// The falloff of a vertex
// ---------------------------------------------------------------------------------------------------------------

static inline float brush_dist(const BrushCtx* c, vec3 p) {
    vec3 d = v3_sub(p, c->loc);
    if (c->projected) d = v3_sub(d, v3_scale(c->view, v3_dot(d, c->view)));
    return v3_len(d);
}

static float cavity_of(const SculptSession* ss, uint32_t v) {
    uint32_t nb[MAX_NB];
    uint32_t n = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
    if (!n) return 0.0f;
    vec3 avg = v3(0, 0, 0);
    float len = 0.0f;
    const vec3* co = ss->m->co;
    for (uint32_t i = 0; i < n; i++) {
        avg = v3_add(avg, co[nb[i]]);
        len += v3_len(v3_sub(co[nb[i]], co[v]));
    }
    avg = v3_scale(avg, 1.0f / (float)n);
    len /= (float)n;
    if (len <= 1e-12f) return 0.0f;
    return v3_dot(v3_sub(avg, co[v]), ss->vnor[v]) / len; // > 0: concave (a cavity)
}

static float automask(const BrushCtx* c, uint32_t v) {
    uint32_t am = c->am;
    if (!am) return 1.0f;
    const SculptSession* ss = c->ss;
    float f = 1.0f;
    if ((am & SAM_TOPOLOGY) && c->st->stamp && (v >= c->st->stamp_cap || c->st->stamp[v] != c->am_stamp)) return 0.0f;
    if (am & SAM_FACE_SETS) {
        const int32_t* fs = sculpt_fsets(ss->m);
        if (fs) {
            uint32_t tris[MAX_NB];
            uint32_t n = sculpt_vert_tris(ss, v, tris, MAX_NB);
            for (uint32_t i = 0; i < n; i++)
                if (fs[ss->tri_face[tris[i]]] != c->am_fset) return 0.0f;
        }
    }
    if ((am & (SAM_BOUNDARY | SAM_FSET_BOUNDARY)) && c->st->automask_static && v < c->st->automask_cap)
        f *= c->st->automask_static[v];
    if (am & SAM_CAVITY) {
        float cv = cavity_of(ss, v) * 4.0f * (c->set->cavity_factor > 0 ? c->set->cavity_factor * 2.0f : 1.0f);
        float k = clampf(0.5f - cv, 0.0f, 1.0f); // occluded cavities get less
        f *= (am & SAM_CAVITY_INVERT) ? 1.0f - k : k;
    }
    if (am & SAM_VIEW_NORMAL) f *= clampf(-v3_dot(ss->vnor[v], c->view) * 2.0f, 0.0f, 1.0f);
    if (am & SAM_AREA_NORMAL) f *= clampf(v3_dot(ss->vnor[v], c->st->start_area_normal) * 2.0f, 0.0f, 1.0f);
    return f;
}

// The factor of vertex v at position p (Blender's SCULPT_brush_strength_factor without the dab strength), and the
// distance it was tested at. 0 outside the brush.
static float vert_fade(const BrushCtx* c, uint32_t v, vec3 p, const float* mask, bool use_mask) {
    float d = brush_dist(c, p);
    if (d >= c->radius) return 0.0f;
    float f = sculpt_curve_strength(c->b, d, c->radius);
    if (f <= 0.0f) return 0.0f;
    if (use_mask && mask) f *= 1.0f - mask[v];
    if (c->b->frontface) f *= fmaxf(-v3_dot(c->orig ? c->ss->orig_no[v] : c->ss->vnor[v], c->view), 0.0f);
    if (f > 0.0f && c->am) f *= automask(c, v);
    if (f > 0.0f) f *= tex_factor(c, p);
    return f;
}

static inline bool vert_hidden(const SculptSession* ss, uint32_t v) { return (ss->vflag[v] & SVF_HIDDEN) != 0; }

// The average of the neighbors (Blender's neighbor_coords_average_interior: a boundary vertex averages its boundary
// neighbors only, a corner stays)
static vec3 smooth_avg(const SculptSession* ss, uint32_t v) {
    const vec3* co = ss->m->co;
    uint32_t nb[MAX_NB];
    uint32_t n = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
    if (!n) return co[v];
    bool bnd = (ss->vflag[v] & SVF_BOUNDARY) != 0;
    if (bnd && (ss->vflag[v] & SVF_CORNER)) return co[v];
    vec3 s = v3(0, 0, 0);
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (bnd && !(ss->vflag[nb[i]] & SVF_BOUNDARY)) continue;
        s = v3_add(s, co[nb[i]]);
        k++;
    }
    return k ? v3_scale(s, 1.0f / (float)k) : co[v];
}

static float mask_avg(const SculptSession* ss, const float* mask, uint32_t v) {
    uint32_t nb[MAX_NB];
    uint32_t n = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
    if (!n) return mask[v];
    float s = 0.0f;
    for (uint32_t i = 0; i < n; i++) s += mask[nb[i]];
    return s / (float)n;
}

// ---------------------------------------------------------------------------------------------------------------
// One leaf of a pass
// ---------------------------------------------------------------------------------------------------------------

static float kelvinlet_term(float r2, float eps) {
    float re = sqrtf(r2 + eps * eps);
    return 1.0f / (re * re * re) + 3.0f * eps * eps / (2.0f * re * re * re * re * re);
}

static void pass_leaf(void* arg, int i) {
    BrushCtx* c = arg;
    SculptSession* ss = c->ss;
    const SculptNode* n = &ss->nodes[c->nodes[i]];
    vec3* oc = c->out_co + c->out_off[i];
    float* om = c->out_mask ? c->out_mask + c->out_off[i] : NULL;
    const vec3* co = ss->m->co;
    const float* mask = mask_of(ss);
    const int type = c->type;
    const float bs = c->bstrength, r = c->radius;
    for (uint32_t k = 0; k < n->vert_count; k++) {
        uint32_t v = n->verts[k];
        vec3 p = co[v];
        oc[k] = p;
        if (om) om[k] = mask ? mask[v] : 0.0f;
        if (vert_hidden(ss, v)) continue;
        vec3 ref = c->orig ? ss->orig_co[v] : p;
        float fade;
        switch (type) {
        case SB_DRAW:
        case SB_DRAW_SHARP: {
            fade = vert_fade(c, v, ref, mask, true);
            if (fade > 0.0f) oc[k] = v3_add(p, v3_scale(c->area_no, r * bs * fade));
            break;
        }
        case SB_INFLATE: {
            fade = vert_fade(c, v, p, mask, true);
            if (fade > 0.0f) oc[k] = v3_add(p, v3_scale(ss->vnor[v], r * bs * fade));
            break;
        }
        case SB_LAYER: {
            fade = vert_fade(c, v, ref, mask, true);
            if (fade <= 0.0f) break;
            float* disp = &ss->layer[v];
            if (bs > 0.0f) {
                if (*disp < 1.0f) *disp += fade * bs * (1.05f - *disp);
            } else if (*disp > -1.0f) {
                *disp += fade * bs * (1.05f + *disp);
            }
            *disp = clampf(*disp, -1.0f, 1.0f);
            float height = 0.3f * c->st->start_radius; // Blender's 0.05 height of a unit brush
            oc[k] = v3_add(ss->orig_co[v], v3_scale(ss->orig_no[v], height * *disp));
            break;
        }
        case SB_CLAY:
        case SB_FLATTEN:
        case SB_FILL:
        case SB_SCRAPE: {
            fade = vert_fade(c, v, p, mask, true);
            if (fade <= 0.0f) break;
            float side = sculpt_plane_dist(p, c->plane_co, c->plane_no);
            if ((type == SB_FILL || type == SB_CLAY) && side > 0.0f) break;  // only below the plane
            if (type == SB_SCRAPE && side < 0.0f) break;                     // only above
            if (c->b->plane_trim_on && fabsf(side) > r * c->b->plane_trim) break;
            vec3 val = v3_scale(c->plane_no, -side);
            float s = type == SB_CLAY ? fabsf(bs) : bs;
            oc[k] = v3_add(p, v3_scale(val, s * fade));
            break;
        }
        case SB_CLAY_STRIPS:
        case SB_CLAY_THUMB: {
            vec3 d = v3_sub(p, c->loc);
            float lx = v3_dot(d, c->tx) / (r * (c->b->tip_scale_x > 1e-3f ? c->b->tip_scale_x : 1e-3f));
            float ly = v3_dot(d, c->ty) / r;
            float dist;
            if (type == SB_CLAY_STRIPS) {
                // Blender's cube around the area center: the square tip (rounded by the tip roundness, the falloff
                // over all of it; half side r·√2, the profile measured in Blender 5.1) and a depth limit (1.25 r
                // around 0.7 r under the area center: without it a stroke on a thin part pulled the vertices of the
                // other side through the mesh)
                vec3 da = v3_sub(p, c->area_co);
                float s = c->cs_half;
                float ax = fabsf(v3_dot(da, c->tx)) / (r * s * (c->b->tip_scale_x > 1e-3f ? c->b->tip_scale_x : 1e-3f));
                float ay = fabsf(v3_dot(da, c->ty)) / (r * s);
                float az = fabsf(v3_dot(da, c->area_no) / r + (c->flip ? -0.7f : 0.7f));
                if (ax > 1.0f || ay > 1.0f || az > 1.25f) break;
                dist = powf(powf(ax, c->sq_p) + powf(ay, c->sq_p), 1.0f / c->sq_p);
                (void)lx, (void)ly;
            } else {
                dist = sqrtf(lx * lx + ly * ly);
            }
            if (dist >= 1.0f) break;
            float f = sculpt_curve_strength(c->b, dist * r, r);
            if (mask) f *= 1.0f - mask[v];
            if (c->am) f *= automask(c, v);
            f *= tex_factor(c, p);
            if (f <= 0.0f) break;
            float side = sculpt_plane_dist(p, c->plane_co, c->plane_no);
            if (side > 0.0f) break; // points below the plane go up to it
            oc[k] = v3_add(p, v3_scale(c->plane_no, -side * fabsf(bs) * f));
            break;
        }
        case SB_MULTIPLANE_SCRAPE: {
            fade = vert_fade(c, v, p, mask, true);
            if (fade <= 0.0f) break;
            float half = TL_DEG2RAD(c->b->multiplane_angle) * 0.5f * (c->flip ? -1.0f : 1.0f);
            bool right = v3_dot(v3_sub(p, c->loc), c->tx) > 0.0f;
            // each side's plane turns about the stroke-perpendicular axis away from the other
            vec3 pn = sculpt_rotate_about(v3_add(c->plane_co, c->plane_no), c->plane_co, c->ty, right ? half : -half);
            pn = v3_norm(v3_sub(pn, c->plane_co));
            float side = sculpt_plane_dist(p, c->plane_co, pn);
            if (side < 0.0f) break;
            oc[k] = v3_add(p, v3_scale(pn, -side * fabsf(bs) * fade));
            break;
        }
        case SB_CREASE:
        case SB_BLOB: {
            fade = vert_fade(c, v, p, mask, true);
            if (fade <= 0.0f) break;
            float alpha = c->b->strength;
            float corr = c->b->crease_pinch * c->b->crease_pinch;
            if (alpha > 0.0f) corr /= alpha * alpha;
            float fb = bs < 0.0f ? -corr * bs : corr * bs;
            if (type == SB_BLOB) fb = -fb;
            vec3 to = v3_sub(c->loc, p);
            to = v3_sub(to, v3_scale(c->area_no, v3_dot(to, c->area_no))); // pinched toward the stroke's line
            oc[k] = v3_add(p, v3_add(v3_scale(to, fade * fb), v3_scale(c->area_no, r * bs * fade)));
            break;
        }
        case SB_PINCH: {
            fade = vert_fade(c, v, p, mask, true);
            if (fade <= 0.0f) break;
            vec3 to = v3_sub(c->loc, p);
            to = v3_sub(to, v3_scale(c->area_no, v3_dot(to, c->area_no)));
            oc[k] = v3_add(p, v3_scale(to, bs * fade));
            break;
        }
        case SB_SMOOTH:
        case SB_SIMPLIFY: {
            fade = vert_fade(c, v, p, mask, true);
            if (fade <= 0.0f) break;
            vec3 avg = smooth_avg(ss, v);
            if (type == SB_SIMPLIFY) { // relax along the surface (keeps the shape while the topology evens out)
                vec3 d = v3_sub(avg, p);
                avg = v3_add(p, v3_sub(d, v3_scale(ss->vnor[v], v3_dot(d, ss->vnor[v]))));
            }
            float s = clampf(bs * fade, -1.0f, 1.0f);
            oc[k] = v3_add(p, v3_scale(v3_sub(avg, p), s)); // negative (inverted): enhance details
            break;
        }
        case SB_GRAB:
        case SB_TOPOLOGY: {
            fade = vert_fade(c, v, ss->orig_co[v], mask, true);
            if (fade > 0.0f) oc[k] = v3_add(ss->orig_co[v], v3_scale(c->st->grab_total, bs * fade));
            else oc[k] = ss->orig_co[v];
            break;
        }
        case SB_SNAKE_HOOK: {
            fade = vert_fade(c, v, p, mask, true);
            if (fade > 0.0f) oc[k] = v3_add(p, v3_scale(c->delta, bs * fade));
            break;
        }
        case SB_THUMB:
        case SB_NUDGE: {
            fade = vert_fade(c, v, p, mask, true);
            if (fade <= 0.0f) break;
            vec3 nn = type == SB_THUMB ? c->area_no : ss->vnor[v];
            vec3 d = v3_sub(c->delta, v3_scale(nn, v3_dot(c->delta, nn)));
            oc[k] = v3_add(p, v3_scale(d, bs * fade));
            break;
        }
        case SB_ROTATE: {
            fade = vert_fade(c, v, ss->orig_co[v], mask, true);
            float a = c->angle * bs * fade;
            oc[k] = fade > 0.0f ? sculpt_rotate_about(ss->orig_co[v], c->pd->loc0, c->pd->nrm0, a) : ss->orig_co[v];
            break;
        }
        case SB_ELASTIC_DEFORM: {
            float f = mask ? 1.0f - mask[v] : 1.0f;
            if (c->am) f *= automask(c, v);
            vec3 rr = v3_sub(ss->orig_co[v], c->pd->loc0);
            float r2 = v3_dot(rr, rr);
            int mode = c->b->elastic_deform;
            vec3 u = v3(0, 0, 0);
            if (mode == SELASTIC_GRAB || mode == SELASTIC_BISCALE || mode == SELASTIC_TRISCALE) {
                float re = sqrtf(r2 + c->keps * c->keps), re3 = re * re * re;
                float aa = (c->ka - c->kb) / re + c->ka * c->keps * c->keps / (2.0f * re3);
                u = v3_add(v3_scale(c->kf, aa), v3_scale(rr, c->kb / re3 * v3_dot(rr, c->kf)));
                if (mode != SELASTIC_GRAB) { // multi-scale: a second, wider kelvinlet subtracted
                    float e2 = c->keps * (mode == SELASTIC_BISCALE ? 1.1f : 1.21f);
                    float re2 = sqrtf(r2 + e2 * e2), re23 = re2 * re2 * re2;
                    float a2 = (c->ka - c->kb) / re2 + c->ka * e2 * e2 / (2.0f * re23);
                    vec3 u2 = v3_add(v3_scale(c->kf, a2), v3_scale(rr, c->kb / re23 * v3_dot(rr, c->kf)));
                    float w = mode == SELASTIC_BISCALE ? 1.0f : 2.0f;
                    u = v3_scale(v3_sub(u, v3_scale(u2, w * 0.5f)), 1.0f / (1.0f - w * 0.5f * e2 / c->keps * 0.0f + 1e-6f));
                }
            } else if (mode == SELASTIC_SCALE) {
                float s = v3_len(c->st->grab_total) / fmaxf(c->keps, 1e-9f) * (v3_dot(c->st->grab_total, c->view) < 0 ? 1.0f : 1.0f);
                float t = (2.0f * c->kb - c->ka) * kelvinlet_term(r2, c->keps);
                float t0 = (2.0f * c->kb - c->ka) * kelvinlet_term(0.0f, c->keps);
                u = v3_scale(rr, s * (t0 != 0.0f ? t / t0 : 0.0f) * (c->flip ? -1.0f : 1.0f));
            } else { // twist about the view axis
                float s = v3_len(c->st->grab_total) / fmaxf(c->keps, 1e-9f);
                float t = kelvinlet_term(r2, c->keps) / kelvinlet_term(0.0f, c->keps);
                u = v3_scale(v3_cross(c->view, rr), s * t * (c->flip ? -1.0f : 1.0f));
            }
            oc[k] = v3_add(ss->orig_co[v], v3_scale(u, bs * f));
            break;
        }
        case SB_POSE: {
            float w = c->pd->factor ? c->pd->factor[v] : 0.0f;
            if (mask) w *= 1.0f - mask[v];
            if (w <= 0.0f) {
                oc[k] = ss->orig_co[v];
                break;
            }
            w *= bs;
            vec3 o = c->pd->origin, q = ss->orig_co[v];
            if (c->b->pose_deform == SPOSE_SCALE_TRANSLATE) {
                oc[k] = v3_add(q, v3_scale(c->st->grab_total, w));
            } else if (c->b->pose_deform == SPOSE_SQUASH_STRETCH) {
                vec3 ax = c->pose_scale_axis, d = v3_sub(q, o);
                float along = v3_dot(d, ax), s = 1.0f + (c->pose_scale - 1.0f) * w;
                vec3 perp = v3_sub(d, v3_scale(ax, along));
                float ps = s > 1e-3f ? 1.0f / sqrtf(s) : 1.0f;
                oc[k] = v3_add(o, v3_add(v3_scale(ax, along * s), v3_scale(perp, ps)));
            } else {
                float id[4] = { 1, 0, 0, 0 }, qq[4];
                quat_slerp(id, c->pose_q, w, qq);
                mat4 R = mat4_from_quat(qq);
                oc[k] = v3_add(o, mat4_mul_dir(R, v3_sub(q, o)));
            }
            break;
        }
        case SB_BOUNDARY: {
            float w = c->pd->factor ? c->pd->factor[v] : 0.0f;
            if (mask) w *= 1.0f - mask[v];
            if (w <= 0.0f) {
                oc[k] = ss->orig_co[v];
                break;
            }
            w *= bs;
            vec3 q = ss->orig_co[v], g = c->st->grab_total;
            float glen = v3_len(g), sgn = v3_dot(g, ss->orig_no[v]) >= 0.0f ? 1.0f : -1.0f;
            switch (c->b->boundary_deform) {
            case SBOUND_GRAB: oc[k] = v3_add(q, v3_scale(g, w)); break;
            case SBOUND_EXPAND: {
                vec3 out = v3_sub(q, c->pd->bpos[v]);
                float l = v3_len(out);
                vec3 dir = l > 1e-12f ? v3_scale(out, 1.0f / l) : c->pd->btan[v];
                float e = v3_dot(g, v3_sub(c->pd->bpos[v], c->pd->origin)) >= 0.0f ? 1.0f : -1.0f;
                oc[k] = v3_add(q, v3_scale(dir, -glen * w * e));
                break;
            }
            case SBOUND_INFLATE: oc[k] = v3_add(q, v3_scale(ss->orig_no[v], glen * w * sgn)); break;
            case SBOUND_TWIST: {
                float a = glen / fmaxf(c->radius, 1e-9f) * w * sgn;
                oc[k] = sculpt_rotate_about(q, c->pd->origin, c->pd->axis, a);
                break;
            }
            case SBOUND_SMOOTH: {
                vec3 avg = smooth_avg(ss, v);
                oc[k] = v3_add(p, v3_scale(v3_sub(avg, p), clampf(w, 0.0f, 1.0f)));
                break;
            }
            default: { // bend: about the boundary's tangent through its nearest point
                vec3 t = c->pd->btan[v];
                vec3 lever = v3_sub(c->pd->origin, c->pd->bpos[v]);
                vec3 dir = v3_cross(t, lever);
                float s = v3_dot(dir, g) >= 0.0f ? 1.0f : -1.0f;
                float a = glen / fmaxf(c->radius, 1e-9f) * w * s;
                oc[k] = sculpt_rotate_about(q, c->pd->bpos[v], t, a);
                break;
            }
            }
            break;
        }
        case SB_SLIDE_RELAX: {
            fade = vert_fade(c, v, p, mask, true);
            if (fade <= 0.0f) break;
            vec3 nn = ss->vnor[v];
            if (!c->flip && c->b->slide_deform == SSLIDE_DRAG && v3_len(c->delta) > 0.0f) {
                vec3 d = v3_sub(c->delta, v3_scale(nn, v3_dot(c->delta, nn)));
                oc[k] = v3_add(p, v3_scale(d, fabsf(bs) * fade));
            } else if (!c->flip && c->b->slide_deform != SSLIDE_DRAG) {
                vec3 d = v3_sub(c->loc, p);
                d = v3_sub(d, v3_scale(nn, v3_dot(d, nn)));
                float s = c->b->slide_deform == SSLIDE_PINCH ? 1.0f : -1.0f;
                oc[k] = v3_add(p, v3_scale(d, s * fabsf(bs) * fade * 0.5f));
            } else { // relax: the neighbors' average along the surface only
                vec3 avg = smooth_avg(ss, v), d = v3_sub(avg, p);
                d = v3_sub(d, v3_scale(nn, v3_dot(d, nn)));
                oc[k] = v3_add(p, v3_scale(d, clampf(fabsf(bs) * fade, 0.0f, 1.0f)));
            }
            break;
        }
        case SB_MASK: {
            if (!om) break;
            fade = vert_fade(c, v, p, NULL, false);
            if (fade <= 0.0f) break;
            float mv = mask ? mask[v] : 0.0f;
            if (c->b->mask_tool == 1) om[k] = clampf(mv + (mask_avg(ss, mask, v) - mv) * clampf(bs * fade, 0, 1), 0.0f, 1.0f);
            else om[k] = clampf(mv + fade * bs, 0.0f, 1.0f);
            break;
        }
        case SB_DISPLACEMENT_ERASER: {
            if (!c->base) break;
            fade = vert_fade(c, v, p, mask, true);
            if (fade > 0.0f) oc[k] = sculpt_lerp3(p, c->base[v], clampf(bs * fade, 0.0f, 1.0f));
            break;
        }
        case SB_DISPLACEMENT_SMEAR: {
            if (!c->base) break;
            fade = vert_fade(c, v, p, mask, true);
            if (fade <= 0.0f || v3_len(c->delta) <= 0.0f) break;
            // the displacement of the neighbor most behind the movement (drag), toward the center (pinch), away (expand)
            uint32_t nb[MAX_NB];
            uint32_t nn = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
            vec3 dir = c->b->smear_mode == 1 ? v3_sub(p, c->loc) : (c->b->smear_mode == 2 ? v3_sub(c->loc, p) : c->delta);
            float best = 0.0f;
            int bi = -1;
            for (uint32_t q = 0; q < nn; q++) {
                vec3 e = v3_sub(co[nb[q]], p);
                float dd = -v3_dot(v3_norm(e), v3_norm(dir));
                if (dd > best) best = dd, bi = (int)nb[q];
            }
            if (bi < 0) break;
            vec3 disp = v3_sub(p, c->base[v]), ndisp = v3_sub(co[bi], c->base[bi]);
            vec3 m2 = sculpt_lerp3(disp, ndisp, clampf(bs * fade, 0.0f, 1.0f));
            oc[k] = v3_add(c->base[v], m2);
            break;
        }
        default: break;
        }
    }
}

static void pass_apply(void* arg, int i) {
    BrushCtx* c = arg;
    SculptSession* ss = c->ss;
    SculptNode* n = &ss->nodes[c->nodes[i]];
    const vec3* oc = c->out_co + c->out_off[i];
    vec3* co = ss->m->co;
    bool moved = false;
    for (uint32_t k = 0; k < n->vert_count; k++) {
        uint32_t v = n->verts[k];
        if (co[v].x != oc[k].x || co[v].y != oc[k].y || co[v].z != oc[k].z) {
            co[v] = oc[k];
            moved = true;
        }
    }
    if (c->out_mask) {
        float* mask = mask_of(ss);
        const float* om = c->out_mask + c->out_off[i];
        for (uint32_t k = 0; mask && k < n->vert_count; k++) {
            uint32_t v = n->verts[k];
            if (mask[v] != om[k]) {
                mask[v] = om[k];
                n->flags |= SNF_REDRAW;
            }
        }
    }
    if (moved) n->flags |= SNF_NORMALS | SNF_BOUNDS | SNF_REDRAW;
}

// ---------------------------------------------------------------------------------------------------------------
// Area normal and center (Blender's calc_area_normal_and_center), the brush plane
// ---------------------------------------------------------------------------------------------------------------

typedef struct AreaJob {
    const BrushCtx* c;
    float radius;
    vec3* nsum;
    vec3* csum;
    uint32_t* count;
} AreaJob;

static void area_leaf(void* arg, int i) {
    AreaJob* j = arg;
    const BrushCtx* c = j->c;
    const SculptSession* ss = c->ss;
    const SculptNode* n = &ss->nodes[c->nodes[i]];
    const vec3* co = c->orig ? ss->orig_co : ss->m->co;
    const vec3* no = c->orig ? ss->orig_no : ss->vnor;
    vec3 ns = v3(0, 0, 0), cs = v3(0, 0, 0);
    uint32_t cnt = 0;
    float r2 = j->radius * j->radius;
    for (uint32_t k = 0; k < n->vert_count; k++) {
        uint32_t v = n->verts[k];
        if (vert_hidden(ss, v)) continue;
        vec3 d = v3_sub(co[v], c->loc);
        if (c->projected) d = v3_sub(d, v3_scale(c->view, v3_dot(d, c->view)));
        if (v3_dot(d, d) > r2) continue;
        if (v3_dot(no[v], c->view) > 0.0f && !c->projected) continue; // back faces don't count
        ns = v3_add(ns, no[v]);
        cs = v3_add(cs, co[v]);
        cnt++;
    }
    j->nsum[i] = ns;
    j->csum[i] = cs;
    j->count[i] = cnt;
}

static void area_normal_center(BrushCtx* c, float radius_factor) {
    int n = c->node_count;
    vec3* nsum = malloc(sizeof *nsum * (size_t)(n ? n : 1));
    vec3* csum = malloc(sizeof *csum * (size_t)(n ? n : 1));
    uint32_t* cnt = malloc(sizeof *cnt * (size_t)(n ? n : 1));
    c->area_no = c->nrm;
    c->area_co = c->loc;
    if (nsum && csum && cnt && n) {
        AreaJob j = { c, c->radius * (radius_factor > 0.0f ? radius_factor : 1.0f), nsum, csum, cnt };
        run_leaves(c, area_leaf, &j);
        vec3 ns = v3(0, 0, 0), cs = v3(0, 0, 0);
        uint32_t total = 0;
        for (int i = 0; i < n; i++) {
            ns = v3_add(ns, nsum[i]);
            cs = v3_add(cs, csum[i]);
            total += cnt[i];
        }
        if (total) {
            float l = v3_len(ns);
            if (l > 1e-20f && radius_factor > 0.0f) c->area_no = v3_scale(ns, 1.0f / l);
            c->area_co = v3_scale(cs, 1.0f / (float)total);
        }
    }
    free(nsum);
    free(csum);
    free(cnt);
}

// ---------------------------------------------------------------------------------------------------------------
// Flood fills (topology auto-masking, Pose, Boundary)
// ---------------------------------------------------------------------------------------------------------------

static uint32_t next_stamp(SculptStrokeState* st, uint32_t verts) {
    if (!st->stamp || st->stamp_cap < verts) {
        uint32_t* p = realloc(st->stamp, sizeof *p * (verts ? verts : 1));
        if (!p) return 0;
        memset(p + st->stamp_cap, 0, sizeof *p * (verts - st->stamp_cap));
        st->stamp = p;
        st->stamp_cap = verts;
    }
    return ++st->stamp_id;
}

// Breadth-first from `from` over the edges while the original position stays within radius of center; every vertex
// reached gets st->stamp = id. Returns how many (queue: optional output of the visit order).
static uint32_t flood_radius(SculptSession* ss, SculptStrokeState* st, uint32_t from, vec3 center, float radius,
                             uint32_t id, uint32_t** queue_out) {
    if (from >= ss->m->vert_count || !st->stamp || !id) return 0;
    uint32_t cap = 1024, head = 0, tail = 0;
    uint32_t* q = malloc(sizeof *q * cap);
    if (!q) return 0;
    q[tail++] = from;
    st->stamp[from] = id;
    float r2 = radius * radius;
    uint32_t nb[MAX_NB];
    while (head < tail) {
        uint32_t v = q[head++];
        uint32_t n = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t w = nb[i];
            if (st->stamp[w] == id) continue;
            vec3 d = v3_sub(ss->m->co[w], center);
            if (v3_dot(d, d) > r2) continue;
            if (vert_hidden(ss, w)) continue;
            st->stamp[w] = id;
            if (tail >= cap) {
                cap *= 2;
                uint32_t* nq = realloc(q, sizeof *nq * cap);
                if (!nq) break;
                q = nq;
            }
            q[tail++] = w;
        }
    }
    if (queue_out) *queue_out = q;
    else free(q);
    return tail;
}

static uint32_t nearest_vert(const SculptSession* ss, vec3 p) {
    vec3 hit, nrm;
    uint32_t tri;
    // the triangle under the point along its normal, else the nearest vertex of the leaves around
    int nodes[256];
    float r = 1e-4f;
    for (int iter = 0; iter < 40; iter++, r *= 2.0f) {
        int n = sculpt_nodes_in_sphere(ss, p, r, NULL, nodes, 256);
        if (n <= 0) continue;
        if (n > 256) n = 256;
        uint32_t best = UINT32_MAX;
        float bd = 1e30f;
        for (int i = 0; i < n; i++) {
            const SculptNode* nd = &ss->nodes[nodes[i]];
            for (uint32_t k = 0; k < nd->vert_count; k++) {
                vec3 d = v3_sub(ss->m->co[nd->verts[k]], p);
                float l = v3_dot(d, d);
                if (l < bd) bd = l, best = nd->verts[k];
            }
        }
        if (best != UINT32_MAX && bd <= r * r) return best;
        if (best != UINT32_MAX && iter > 30) return best;
    }
    (void)hit, (void)nrm, (void)tri;
    return UINT32_MAX;
}

// ---------------------------------------------------------------------------------------------------------------
// Grab-like brushes: what each pass needs from the start
// ---------------------------------------------------------------------------------------------------------------

static void pass_start_nodes(SculptSession* ss, SculptPass* pd, float radius, const vec3* dir) {
    int* tmp = malloc(sizeof *tmp * MAX_NODES);
    if (!tmp) return;
    int n = sculpt_nodes_in_sphere(ss, pd->loc0, radius, dir, tmp, MAX_NODES);
    if (n > MAX_NODES) n = MAX_NODES;
    pd->nodes = malloc(sizeof *pd->nodes * (size_t)(n ? n : 1));
    if (pd->nodes) memcpy(pd->nodes, tmp, sizeof *tmp * (size_t)n);
    pd->node_count = pd->nodes ? n : 0;
    free(tmp);
}

// Pose: the part within the radius rotates about the boundary of that region (Blender's pose origin from the
// topology), its weights smoothed.
static void pose_start(SculptSession* ss, SculptStrokeState* st, SculptPass* pd, float radius) {
    uint32_t nv = ss->m->vert_count, from = nearest_vert(ss, pd->loc0);
    pd->factor = calloc(ss->vert_cap, sizeof *pd->factor);
    if (!pd->factor || from == UINT32_MAX) return;
    float reach = radius * (1.0f + st->b.pose_offset);
    uint32_t id = next_stamp(st, ss->vert_cap);
    uint32_t* q = NULL;
    uint32_t n = flood_radius(ss, st, from, pd->loc0, reach, id, &q);
    if (!q) return;
    vec3 osum = v3(0, 0, 0);
    uint32_t ocount = 0;
    uint32_t nb[MAX_NB];
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = q[i];
        float d = v3_len(v3_sub(ss->m->co[v], pd->loc0));
        if (d < radius) pd->factor[v] = 1.0f;
        // the origin: the vertices at the edge of the reached region
        uint32_t k = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
        bool edge = false;
        for (uint32_t j = 0; j < k && !edge; j++) edge = st->stamp[nb[j]] != id;
        if (edge || (st->b.pose_offset > 0.0f && d >= radius)) {
            osum = v3_add(osum, ss->m->co[v]);
            ocount++;
        }
    }
    pd->origin = ocount ? v3_scale(osum, 1.0f / (float)ocount) : pd->loc0;
    // smooth the weights over the region and one ring around it
    float* tmp = malloc(sizeof *tmp * (n ? n : 1));
    for (int it = 0; it < st->b.pose_smooth && tmp; it++) {
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = q[i];
            uint32_t k = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
            float s = pd->factor[v];
            for (uint32_t j = 0; j < k; j++) s += pd->factor[nb[j]];
            tmp[i] = s / (float)(k + 1);
        }
        for (uint32_t i = 0; i < n; i++) pd->factor[q[i]] = tmp[i];
    }
    free(tmp);
    free(q);
    (void)nv;
}

// Boundary: the open boundary nearest to the brush, its vertices within the radius, and every vertex's distance to
// them along the edges (the falloff) with its nearest boundary point.
static void boundary_start(SculptSession* ss, SculptStrokeState* st, SculptPass* pd, float radius) {
    uint32_t from = nearest_vert(ss, pd->loc0);
    pd->factor = calloc(ss->vert_cap, sizeof *pd->factor);
    pd->bpos = calloc(ss->vert_cap, sizeof *pd->bpos);
    pd->btan = calloc(ss->vert_cap, sizeof *pd->btan);
    if (!pd->factor || !pd->bpos || !pd->btan || from == UINT32_MAX) return;
    const vec3* co = ss->m->co;
    // nearest boundary vertex by a flood from the start
    uint32_t id = next_stamp(st, ss->vert_cap);
    uint32_t* q = NULL;
    uint32_t n = flood_radius(ss, st, from, pd->loc0, radius * 2.0f, id, &q);
    uint32_t b0 = UINT32_MAX;
    for (uint32_t i = 0; i < n && q; i++)
        if (ss->vflag[q[i]] & SVF_BOUNDARY) {
            b0 = q[i];
            break;
        }
    free(q);
    if (b0 == UINT32_MAX) return;
    // the boundary's vertices within the radius (along boundary edges)
    uint32_t bid = next_stamp(st, ss->vert_cap);
    uint32_t cap = 256, bn = 0;
    uint32_t* bl = malloc(sizeof *bl * cap);
    if (!bl) return;
    bl[bn++] = b0;
    st->stamp[b0] = bid;
    uint32_t nb[MAX_NB];
    for (uint32_t h = 0; h < bn; h++) {
        uint32_t v = bl[h];
        uint32_t k = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
        for (uint32_t j = 0; j < k; j++) {
            uint32_t w = nb[j];
            if (st->stamp[w] == bid || !(ss->vflag[w] & SVF_BOUNDARY)) continue;
            if (v3_len(v3_sub(co[w], co[b0])) > radius) continue;
            st->stamp[w] = bid;
            if (bn >= cap) {
                cap *= 2;
                uint32_t* nl = realloc(bl, sizeof *nl * cap);
                if (!nl) break;
                bl = nl;
            }
            bl[bn++] = w;
        }
    }
    vec3 center = v3(0, 0, 0), nsum = v3(0, 0, 0);
    for (uint32_t i = 0; i < bn; i++) {
        center = v3_add(center, co[bl[i]]);
        nsum = v3_add(nsum, ss->vnor[bl[i]]);
    }
    center = v3_scale(center, 1.0f / (float)bn);
    pd->origin = center;
    // the boundary's plane normal (twist axis): from its spread
    vec3 tsum = v3(0, 0, 0);
    for (uint32_t i = 0; i < bn; i++) {
        uint32_t v = bl[i], k = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
        vec3 t = v3(0, 0, 0);
        for (uint32_t j = 0; j < k; j++)
            if (ss->vflag[nb[j]] & SVF_BOUNDARY) {
                vec3 e = v3_sub(co[nb[j]], co[v]);
                if (v3_dot(e, t) < 0.0f) e = v3_scale(e, -1.0f);
                t = v3_add(t, e);
            }
        pd->btan[v] = v3_len(t) > 1e-20f ? v3_norm(t) : sculpt_perp(ss->vnor[v]);
        tsum = v3_add(tsum, v3_cross(v3_sub(co[v], center), pd->btan[v]));
        pd->bpos[v] = co[v];
    }
    pd->axis = v3_len(tsum) > 1e-20f ? v3_norm(tsum) : (v3_len(nsum) > 1e-20f ? v3_norm(nsum) : v3(0, 0, 1));
    // distance to the boundary along the edges (breadth-first from all of it, Dijkstra-light by edge lengths)
    float* dist = malloc(sizeof *dist * ss->vert_cap);
    uint32_t qcap = bn * 4 + 64, qh = 0, qt = 0;
    uint32_t* queue = malloc(sizeof *queue * qcap);
    if (!dist || !queue) {
        free(dist), free(queue), free(bl);
        return;
    }
    uint32_t did = next_stamp(st, ss->vert_cap);
    for (uint32_t i = 0; i < bn; i++) {
        dist[bl[i]] = 0.0f;
        st->stamp[bl[i]] = did;
        queue[qt++] = bl[i];
    }
    float limit = radius * (1.0f + st->b.boundary_offset);
    while (qh < qt) {
        uint32_t v = queue[qh++];
        uint32_t k = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
        for (uint32_t j = 0; j < k; j++) {
            uint32_t w = nb[j];
            float d = dist[v] + v3_len(v3_sub(co[w], co[v]));
            if (d > limit) continue;
            if (st->stamp[w] == did && dist[w] <= d) continue;
            bool fresh = st->stamp[w] != did;
            st->stamp[w] = did;
            dist[w] = d;
            pd->bpos[w] = pd->bpos[v];
            pd->btan[w] = pd->btan[v];
            if (fresh || true) {
                if (qt >= qcap) {
                    qcap *= 2;
                    uint32_t* nq = realloc(queue, sizeof *nq * qcap);
                    if (!nq) break;
                    queue = nq;
                }
                queue[qt++] = w;
            }
        }
        if (qt > ss->vert_cap * 4u) break; // safety on degenerate meshes
    }
    for (uint32_t i = 0; i < qt; i++) {
        uint32_t v = queue[i];
        float t = dist[v] / fmaxf(limit, 1e-12f);
        pd->factor[v] = sculpt_curve_strength(&st->b, t * radius, radius);
    }
    free(dist);
    free(queue);
    free(bl);
}

// Cloth (a simple position-based cloth over the vertices around the brush; the solver's interface is left open for
// the physics to come): the simulated vertices, their edges as distance constraints, the ones outside the brush's
// simulation area pinned.
static void cloth_start(SculptSession* ss, SculptStrokeState* st, SculptPass* pd, float radius) {
    uint32_t from = nearest_vert(ss, pd->loc0);
    if (from == UINT32_MAX) return;
    float limit = radius * (st->b.cloth_sim_limit > 1.0f ? st->b.cloth_sim_limit : 1.0f);
    uint32_t id = next_stamp(st, ss->vert_cap);
    uint32_t* q = NULL;
    uint32_t n = flood_radius(ss, st, from, pd->loc0, limit, id, &q);
    if (!q || !n) {
        free(q);
        return;
    }
    pd->cverts = q;
    pd->ccount = n;
    pd->cpos = malloc(sizeof *pd->cpos * n);
    pd->cprev = malloc(sizeof *pd->cprev * n);
    pd->cpin = malloc(n);
    pd->cidx = malloc(sizeof *pd->cidx * ss->vert_cap);
    uint32_t lcap = n * 4 + 16, lc = 0;
    pd->clinks = malloc(sizeof *pd->clinks * lcap);
    pd->crest = malloc(sizeof *pd->crest * lcap);
    if (!pd->cpos || !pd->cprev || !pd->cpin || !pd->cidx || !pd->clinks || !pd->crest) return;
    for (uint32_t v = 0; v < ss->vert_cap; v++) pd->cidx[v] = UINT32_MAX;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = q[i];
        pd->cidx[v] = i;
        pd->cpos[i] = pd->cprev[i] = ss->m->co[v];
        // the outer band stays fixed (the cloth is attached to the rest of the mesh)
        pd->cpin[i] = v3_len(v3_sub(ss->m->co[v], pd->loc0)) > limit * 0.9f;
    }
    uint32_t nb[MAX_NB];
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = q[i], k = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
        for (uint32_t j = 0; j < k; j++) {
            uint32_t w = nb[j], b = pd->cidx[w];
            if (b == UINT32_MAX || b <= i) continue;
            if (lc >= lcap) {
                lcap *= 2;
                void* a = realloc(pd->clinks, sizeof *pd->clinks * lcap);
                void* r = realloc(pd->crest, sizeof *pd->crest * lcap);
                if (a) pd->clinks = a;
                if (r) pd->crest = r;
                if (!a || !r) break;
            }
            pd->clinks[lc][0] = i;
            pd->clinks[lc][1] = b;
            pd->crest[lc] = v3_len(v3_sub(ss->m->co[w], ss->m->co[v]));
            lc++;
        }
    }
    pd->clink_count = lc;
}

// One cloth step: the brush's force on the vertices under it, Verlet integration with damping and gravity, the edge
// lengths kept (a few iterations), the result written to the mesh.
static void cloth_step(BrushCtx* c) {
    SculptPass* pd = c->pd;
    SculptSession* ss = c->ss;
    if (!pd->ccount || !pd->cpos) return;
    const SculptBrush* b = c->b;
    const float* mask = mask_of(ss);
    float damping = clampf(1.0f - b->cloth_damping, 0.0f, 1.0f), mass = b->cloth_mass > 1e-3f ? b->cloth_mass : 1e-3f;
    vec3 gravity = v3_scale(c->view, b->cloth_gravity * c->radius * 0.1f);
    for (uint32_t i = 0; i < pd->ccount; i++) {
        if (pd->cpin[i]) continue;
        uint32_t v = pd->cverts[i];
        vec3 p = pd->cpos[i];
        float fade = vert_fade(c, v, p, mask, true);
        vec3 force = gravity;
        if (fade > 0.0f) {
            vec3 f = v3(0, 0, 0), to = v3_sub(c->loc, p);
            switch (b->cloth_deform) {
            case SCLOTH_PUSH: f = v3_scale(c->area_no, -c->radius); break;
            case SCLOTH_PINCH_POINT: f = to; break;
            case SCLOTH_PINCH_PERP: f = v3_sub(to, v3_scale(c->area_no, v3_dot(to, c->area_no))); break;
            case SCLOTH_INFLATE: f = v3_scale(ss->vnor[v], c->radius); break;
            case SCLOTH_EXPAND: f = v3_scale(to, -1.0f); break;
            case SCLOTH_GRAB:
            case SCLOTH_SNAKE_HOOK:
            case SCLOTH_DRAG:
            default: f = v3_scale(c->delta, 1.0f / 0.3f); break;
            }
            force = v3_add(force, v3_scale(f, fade * c->bstrength));
        }
        vec3 vel = v3_scale(v3_sub(p, pd->cprev[i]), damping);
        pd->cprev[i] = p;
        pd->cpos[i] = v3_add(p, v3_add(vel, v3_scale(force, 0.3f / mass)));
    }
    for (int it = 0; it < 6; it++)
        for (uint32_t l = 0; l < pd->clink_count; l++) {
            uint32_t a = pd->clinks[l][0], bb = pd->clinks[l][1];
            vec3 d = v3_sub(pd->cpos[bb], pd->cpos[a]);
            float len = v3_len(d);
            if (len < 1e-20f) continue;
            float diff = (len - pd->crest[l]) / len * 0.5f;
            bool pa = pd->cpin[a], pb = pd->cpin[bb];
            if (pa && pb) continue;
            vec3 corr = v3_scale(d, diff * (pa || pb ? 2.0f : 1.0f));
            if (!pa) pd->cpos[a] = v3_add(pd->cpos[a], corr);
            if (!pb) pd->cpos[bb] = v3_sub(pd->cpos[bb], corr);
        }
    vec3* co = ss->m->co;
    for (uint32_t i = 0; i < pd->ccount; i++) {
        uint32_t v = pd->cverts[i];
        if (mask) pd->cpos[i] = sculpt_lerp3(pd->cpos[i], co[v], mask[v]);
        if (co[v].x != pd->cpos[i].x || co[v].y != pd->cpos[i].y || co[v].z != pd->cpos[i].z) {
            co[v] = pd->cpos[i];
            uint32_t l = ss->vert_leaf[v];
            if (l < (uint32_t)ss->node_count) ss->nodes[l].flags |= SNF_NORMALS | SNF_BOUNDS | SNF_REDRAW;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Draw Face Sets
// ---------------------------------------------------------------------------------------------------------------

typedef struct FsetJob {
    BrushCtx* c;
    int32_t fset;
    uint8_t* changed; // per leaf
} FsetJob;

static void fset_leaf(void* arg, int i) {
    FsetJob* j = arg;
    BrushCtx* c = j->c;
    SculptSession* ss = c->ss;
    SculptNode* n = &ss->nodes[c->nodes[i]];
    int32_t* fs = sculpt_fsets(ss->m);
    const uint8_t* hide = sculpt_hide(ss->m);
    const vec3* co = ss->m->co;
    const float* mask = mask_of(ss);
    if (!fs) return;
    for (uint32_t k = 0; k < n->tri_count; k++) {
        uint32_t t = n->tris[k], f = ss->tri_face[t];
        if (hide && hide[f]) continue;
        if (fs[f] == j->fset) continue;
        vec3 cen = v3_scale(v3_add(v3_add(co[ss->tri[t][0]], co[ss->tri[t][1]]), co[ss->tri[t][2]]), 1.0f / 3.0f);
        float fade = vert_fade(c, ss->tri[t][0], cen, mask, true);
        if (fade * c->bstrength > 0.05f) {
            fs[f] = j->fset; // faces split over leaves: each leaf writes the same value (no conflict)
            j->changed[i] = 1;
        }
    }
}

// I31 Polypaint: each vertex of the leaf under the brush mixes toward the color by the brush's fade (each vertex is in
// one leaf: no conflicts)
typedef struct PaintJob {
    BrushCtx* c;
    float* rgba;
    float color[3];
    uint8_t* changed;
} PaintJob;

static void paint_leaf(void* arg, int i) {
    PaintJob* j = arg;
    BrushCtx* c = j->c;
    SculptSession* ss = c->ss;
    const SculptNode* n = &ss->nodes[c->nodes[i]];
    const float* mask = mask_of(ss);
    for (uint32_t k = 0; k < n->vert_count; k++) {
        uint32_t v = n->verts[k];
        if (vert_hidden(ss, v)) continue;
        float a = vert_fade(c, v, ss->m->co[v], mask, true) * c->bstrength;
        if (a <= 0.0f) continue;
        if (a > 1.0f) a = 1.0f;
        float* px = j->rgba + (size_t)v * 4;
        for (int ch = 0; ch < 3; ch++) px[ch] += (j->color[ch] - px[ch]) * a;
        j->changed[i] = 1;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// A pass
// ---------------------------------------------------------------------------------------------------------------

static double g_pt[6]; // profile: query, save, area, leaf, apply, autosmooth (TLENDER_SCULPT_PROFILE)

static void run_pass(SculptSession* ss, SculptStrokeState* st, const SculptSettings* set, const SculptDab* d,
                     const SymX* x, int pass_index) {
    BrushCtx c;
    memset(&c, 0, sizeof c);
    c.ss = ss;
    c.st = st;
    c.set = set;
    c.b = &st->b;
    c.type = st->type;
    c.loc = symx_vec(x, d->location);
    c.nrm = v3_norm(symx_vec(x, d->normal));
    c.delta = symx_vec(x, d->delta);
    c.view = v3_norm(symx_vec(x, d->view_dir));
    c.radius = d->radius;
    c.pressure = d->pressure;
    c.angle = (x->flip == 1 || x->flip == 2 || x->flip == 4 || x->flip == 7) ? -d->angle : d->angle;
    c.flip = st->invert;
    c.projected = st->b.falloff_shape == SFALL_PROJECTED;
    c.orig = brush_uses_orig(c.type);
    c.am = st->b.automask | set->automask;
    c.am_fset = st->fset;
    SculptPass* pd = pass_index < st->pass_count ? &st->pass[pass_index] : NULL;
    c.pd = pd;
    // Grab and Rotate measure the falloff from where the stroke started (on the original positions)
    if (pd && (c.type == SB_GRAB || c.type == SB_TOPOLOGY || c.type == SB_ROTATE)) c.loc = pd->loc0;
    if (c.radius <= 0.0f) return;
    float pressure_r = st->b.pressure_size ? c.pressure : 1.0f;
    c.radius *= pressure_r > 0.05f ? pressure_r : 0.05f;
    c.bstrength = brush_strength(&c, sculpt_overlap_factor(&st->b));
    // textures
    if (st->b.tex_path[0] && !st->b.tex_proc) {
        c.tex = image_cache_get(st->b.tex_path);
        if (c.tex && !c.tex->texels) c.tex = NULL;
    }
    float ang = TL_DEG2RAD(st->b.tex_angle) + (st->b.tex_map == STEX_RANDOM ? st->tex_rand_angle : 0.0f);
    c.tex_cs = cosf(ang);
    c.tex_sn = sinf(ang);
    // the leaves
    int* nodes = NULL;
    int nn = 0;
    if (pd && pd->nodes) {
        nodes = pd->nodes;
        nn = pd->node_count;
    } else {
        float qr = c.radius * (c.type == SB_CLAY_STRIPS ? 2.1f * (st->b.tip_scale_x > 1.0f ? st->b.tip_scale_x : 1.0f) : 1.0f);
        if (st->b.normal_radius > 1.0f) qr = fmaxf(qr, c.radius * st->b.normal_radius);
        double q0 = tl_time_seconds();
        nodes = malloc(sizeof *nodes * MAX_NODES);
        if (!nodes) return;
        nn = sculpt_nodes_in_sphere(ss, c.loc, qr, c.projected ? &c.view : NULL, nodes, MAX_NODES);
        if (nn > MAX_NODES) nn = MAX_NODES;
        g_pt[0] += tl_time_seconds() - q0;
    }
    c.nodes = nodes;
    c.node_count = nn;
    uint32_t work = 0;
    for (int i = 0; i < nn; i++) work += ss->nodes[nodes[i]].vert_count;
    c.par = nn > 1 && work >= 12000;
    if (nn > 0) {
        double s0 = tl_time_seconds();
        for (int i = 0; i < nn; i++) sculpt_node_save_orig(ss, nodes[i]);
        g_pt[1] += tl_time_seconds() - s0;
        s0 = tl_time_seconds();
        // topology auto-masking: the part connected to the vertex under this dab
        if (c.am & SAM_TOPOLOGY) {
            c.am_stamp = next_stamp(st, ss->vert_cap);
            uint32_t v0 = st->dabs == 0 || brush_from_start(c.type) ? nearest_vert(ss, pd ? pd->loc0 : c.loc) : nearest_vert(ss, c.loc);
            flood_radius(ss, st, v0, pd ? pd->loc0 : c.loc, c.radius, c.am_stamp, NULL);
        }
        // the plane and the area normal
        bool want_area = !(c.type == SB_GRAB || c.type == SB_TOPOLOGY || c.type == SB_MASK || c.type == SB_PAINT || c.type == SB_ELASTIC_DEFORM ||
                           c.type == SB_POSE || c.type == SB_BOUNDARY || c.type == SB_SNAKE_HOOK);
        if (want_area) {
            // Original Normal brushes keep the first dab's (pass 0 is unmirrored: the others mirror it)
            if (st->b.original_normal && st->have_area_normal) {
                vec3 ac = c.area_co;
                area_normal_center(&c, st->b.normal_radius);
                c.area_no = v3_norm(symx_vec(x, st->start_area_normal));
                (void)ac;
            } else {
                area_normal_center(&c, st->b.normal_radius);
                if (pass_index == 0) {
                    st->start_area_normal = c.area_no;
                    if (st->b.original_normal) st->have_area_normal = true;
                }
            }
        } else {
            c.area_no = c.nrm;
            c.area_co = c.loc;
        }
        g_pt[2] += tl_time_seconds() - s0;
        // the plane at its offset (Blender's: clay 0.25 of the radius above, clay strips 0.18, the others plane_offset)
        c.plane_no = c.area_no;
        float offset = st->b.plane_offset;
        float disp = c.type == SB_CLAY ? fabsf(st->start_radius > 0 ? c.radius : c.radius) * (0.25f + offset)
                   : c.type == SB_CLAY_STRIPS ? c.radius * (0.18f + offset)
                   : c.type == SB_CLAY_THUMB ? c.radius * (0.25f + offset)
                                             : c.radius * offset;
        if ((c.type == SB_CLAY || c.type == SB_CLAY_STRIPS || c.type == SB_CLAY_THUMB) && c.flip) {
            disp = -disp;
            c.plane_no = v3_scale(c.plane_no, -1.0f); // inverted: the plane goes into the surface, from the other side
            disp = -disp;
        }
        c.plane_co = v3_add(c.area_co, v3_scale(c.plane_no, disp));
        // the local frame along the stroke
        vec3 dir = v3_sub(c.delta, v3_scale(c.area_no, v3_dot(c.delta, c.area_no)));
        if (v3_len(dir) < 1e-12f) {
            vec3 sd = symx_vec(x, v3_sub(d->location, st->last_location));
            dir = v3_sub(sd, v3_scale(c.area_no, v3_dot(sd, c.area_no)));
        }
        c.tx = v3_len(dir) > 1e-12f ? v3_norm(dir) : sculpt_perp(c.area_no);
        c.ty = v3_norm(v3_cross(c.area_no, c.tx));
        if (c.type == SB_CLAY_THUMB) { // the plane tilts toward the stroke (the thumb pressing in)
            c.plane_no = v3_norm(sculpt_rotate_about(v3_add(c.plane_no, c.plane_co), c.plane_co, c.ty, TL_DEG2RAD(15.0f)));
            c.plane_no = v3_norm(v3_sub(c.plane_no, c.plane_co));
        }
        float rnd = clampf(st->b.tip_roundness, 0.0f, 1.0f);
        c.sq_p = 2.0f + 30.0f * (1.0f - rnd) * (1.0f - rnd);
        c.cs_half = 1.41421356f; // the tip reaches past the cursor circle (measured in Blender 5.1)
        // texture frame: the view plane or the area plane
        vec3 tn = st->b.tex_map == STEX_AREA_PLANE ? c.area_no : c.view;
        c.tex_u = sculpt_perp(tn);
        c.tex_v = v3_norm(v3_cross(tn, c.tex_u));
        // brush-specific setup
        if (c.type == SB_DISPLACEMENT_ERASER || c.type == SB_DISPLACEMENT_SMEAR) c.base = multires_base_surface(ss->m);
        if (c.type == SB_ELASTIC_DEFORM && pd) {
            float nu = clampf(st->b.elastic_volume, 0.0f, 0.9f), mu = 1.0f;
            c.ka = 1.0f / (4.0f * TL_PI * mu);
            c.kb = c.ka / (4.0f * (1.0f - nu));
            c.keps = c.radius;
            float norm = (1.5f * c.ka - c.kb) / c.keps;
            c.kf = v3_scale(st->grab_total, norm != 0.0f ? 1.0f / norm : 0.0f);
            c.kf = symx_vec(x, st->grab_total);
            c.kf = v3_scale(c.kf, norm != 0.0f ? 1.0f / norm : 0.0f);
        }
        if (c.type == SB_POSE && pd) {
            vec3 a = v3_sub(pd->loc0, pd->origin), tgt = v3_add(pd->loc0, symx_vec(x, st->grab_total));
            vec3 bvec = v3_sub(tgt, pd->origin);
            if (v3_len(a) > 1e-12f && v3_len(bvec) > 1e-12f) quat_between(v3_norm(a), v3_norm(bvec), c.pose_q);
            else c.pose_q[0] = 1, c.pose_q[1] = c.pose_q[2] = c.pose_q[3] = 0;
            c.pose_scale_axis = v3_len(a) > 1e-12f ? v3_norm(a) : c.nrm;
            c.pose_scale = v3_len(a) > 1e-12f ? v3_dot(bvec, c.pose_scale_axis) / v3_len(a) : 1.0f;
        }
        if (c.type == SB_CLOTH && pd) {
            cloth_step(&c);
        } else if (c.type == SB_PAINT) { // I31
            float* rgba = sculpt_polypaint_target(ss->m);
            uint8_t* changed = calloc((size_t)nn, 1);
            if (rgba && changed) {
                PaintJob pj = { &c, rgba, { set->paint_color[0], set->paint_color[1], set->paint_color[2] }, changed };
                if (c.flip) pj.color[0] = pj.color[1] = pj.color[2] = 1.0f; // Ctrl: back to white
                run_leaves(&c, paint_leaf, &pj);
                bool any = false;
                for (int i = 0; i < nn; i++)
                    if (changed[i]) ss->nodes[nodes[i]].flags |= SNF_REDRAW, any = true;
                if (any) {
                    const MeshAttr* a = mesh_attr_first_color(ss->m);
                    if (a) mesh_attr_changed(ss->m, a->name);
                    ss->serial++;
                }
            }
            free(changed);
        } else if (c.type == SB_DRAW_FACE_SETS) {
            int32_t* fs = sculpt_fsets_ensure(ss->m);
            uint8_t* changed = calloc((size_t)nn, 1);
            if (fs && changed) {
                FsetJob fj = { &c, st->fset, changed };
                run_leaves(&c, fset_leaf, &fj);
                bool any = false;
                for (int i = 0; i < nn; i++) any |= changed[i] != 0;
                if (any) { // the leaves of every triangle of the changed faces (an n-gon may span leaves)
                    for (int i = 0; i < nn; i++) {
                        const SculptNode* nd = &ss->nodes[nodes[i]];
                        if (changed[i]) ss->nodes[nodes[i]].flags |= SNF_REBUILD;
                        for (uint32_t k = 0; changed[i] && k < nd->tri_count; k++) {
                            uint32_t f = ss->tri_face[nd->tris[k]];
                            if (fs[f] != st->fset || ss->dyntopo) continue;
                            // the face's other triangles (consecutive in the session's order)
                            uint32_t t = nd->tris[k];
                            for (uint32_t t2 = t; t2-- > 0 && ss->tri_face[t2] == f;) ss->nodes[ss->tri_leaf[t2]].flags |= SNF_REBUILD;
                            for (uint32_t t2 = t + 1; t2 < ss->tri_count && ss->tri_face[t2] == f; t2++) ss->nodes[ss->tri_leaf[t2]].flags |= SNF_REBUILD;
                        }
                    }
                    if (ss->m->sd) ss->m->sd->revision++;
                }
            }
            free(changed);
        } else {
            // positions (and mask) of the leaves' vertices into the buffer, then written
            c.out_off = malloc(sizeof *c.out_off * (size_t)nn);
            uint32_t total = 0;
            for (int i = 0; c.out_off && i < nn; i++) {
                c.out_off[i] = total;
                total += ss->nodes[nodes[i]].vert_count;
            }
            c.out_co = malloc(sizeof *c.out_co * (total ? total : 1));
            if (c.type == SB_MASK) {
                if (sculpt_mask_ensure(ss->m)) c.out_mask = malloc(sizeof *c.out_mask * (total ? total : 1));
            }
            if (c.out_off && c.out_co && (c.type != SB_MASK || c.out_mask)) {
                double l0 = tl_time_seconds();
                run_leaves(&c, pass_leaf, &c);
                double l1 = tl_time_seconds();
                run_leaves(&c, pass_apply, &c);
                g_pt[3] += l1 - l0;
                g_pt[4] += tl_time_seconds() - l1;
                if (c.type == SB_MASK && ss->m->sd) ss->m->sd->revision++;
                // Auto-smooth (Blender's: a smooth after the dab, of the brush's autosmooth strength)
                if (st->b.autosmooth > 0.0f && c.type != SB_MASK && c.type != SB_SMOOTH) {
                    BrushCtx s = c;
                    SculptBrush sb = st->b;
                    sb.strength = sqrtf(st->b.autosmooth);
                    s.b = &sb;
                    s.type = SB_SMOOTH;
                    s.flip = false;
                    s.orig = false;
                    s.bstrength = st->b.autosmooth;
                    s.out_mask = NULL;
                    run_leaves(&s, pass_leaf, &s);
                    run_leaves(&s, pass_apply, &s);
                }
                // a moved vertex changes the triangles of every leaf it is in: all of them under the brush
                bool any = false;
                for (int i = 0; i < nn && !any; i++) any = (ss->nodes[nodes[i]].flags & SNF_NORMALS) != 0;
                for (int i = 0; any && i < nn; i++) ss->nodes[nodes[i]].flags |= SNF_NORMALS | SNF_BOUNDS | SNF_REDRAW;
            }
            free(c.out_off);
            free(c.out_co);
            free(c.out_mask);
        }
    }
    if (!(pd && pd->nodes)) free(nodes);
}

// ---------------------------------------------------------------------------------------------------------------
// Strokes
// ---------------------------------------------------------------------------------------------------------------

void sculpt_stroke_begin(SculptSession* ss, SculptStrokeState* st, const SculptSettings* set, int type, bool invert,
                         bool smooth) {
    memset(st, 0, sizeof *st);
    st->active = true;
    st->type = smooth ? SB_SMOOTH : type;
    st->b = set->brush[type];
    if (smooth) { // Shift: Blender's smooth brush with the current brush's size
        SculptBrush sm = set->brush[SB_SMOOTH];
        sm.radius = st->b.radius;
        sm.unprojected = st->b.unprojected;
        sm.size_scene = st->b.size_scene;
        st->b = sm;
    }
    st->invert = invert != st->b.invert;
    ss->stroke++;
    if (ss->stroke == 0) ss->stroke = 1;
    st->id = ss->stroke;
    st->seed = ss->stroke * 2654435761u;
}

void sculpt_stroke_dab(SculptSession* ss, SculptStrokeState* st, const SculptSettings* set, const SculptDab* d) {
    if (!st->active || !ss || !ss->node_count) return;
    SymX passes[512];
    int np = sym_passes(set, passes, 512, brush_radial_ok(st->type));
    if (st->dabs == 0) {
        st->start_location = d->location;
        st->start_normal = d->normal;
        st->last_location = d->location;
        st->start_radius = d->radius;
        st->start_vert = nearest_vert(ss, d->location);
        st->fset = 1;
        const int32_t* fs = sculpt_fsets(ss->m);
        if (st->start_vert != UINT32_MAX) st->fset = sculpt_vert_fset(ss, st->start_vert);
        if (st->type == SB_DRAW_FACE_SETS && !st->invert) st->fset = sculpt_fset_next_id(ss); // a new face set
        (void)fs;
        // boundary / face set boundary auto-masking (Blender's propagation steps 1): 0 on them, 0.5 next to them
        uint32_t am = st->b.automask | set->automask;
        if (am & (SAM_BOUNDARY | SAM_FSET_BOUNDARY)) {
            st->automask_static = malloc(sizeof(float) * ss->vert_cap);
            st->automask_cap = st->automask_static ? ss->m->vert_count : 0;
            if (st->automask_static) {
                uint8_t bits = (uint8_t)(((am & SAM_BOUNDARY) ? SVF_BOUNDARY : 0) | ((am & SAM_FSET_BOUNDARY) ? SVF_FSET_BOUNDARY : 0));
                uint32_t nb[MAX_NB];
                for (uint32_t v = 0; v < ss->m->vert_count; v++) {
                    float f = 1.0f;
                    if (ss->vflag[v] & bits) {
                        f = 0.0f;
                    } else {
                        uint32_t k = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
                        for (uint32_t i = 0; i < k; i++)
                            if (ss->vflag[nb[i]] & bits) f = 0.5f;
                    }
                    st->automask_static[v] = f;
                }
            }
        }
        if (st->b.tex_map == STEX_RANDOM) {
            st->tex_rand_angle = sculpt_rand01(&st->seed) * 2.0f * TL_PI;
            st->tex_rand_off[0] = sculpt_rand01(&st->seed);
            st->tex_rand_off[1] = sculpt_rand01(&st->seed);
        }
        if (brush_from_start(st->type)) {
            st->pass = calloc((size_t)np, sizeof *st->pass);
            st->pass_count = st->pass ? np : 0;
            for (int p = 0; p < st->pass_count; p++) {
                SculptPass* pd = &st->pass[p];
                pd->loc0 = symx_vec(&passes[p], d->location);
                pd->nrm0 = v3_norm(symx_vec(&passes[p], d->normal));
                // the nodes of everything the brush can reach from the start
                float reach = d->radius;
                if (st->type == SB_POSE) reach = d->radius * (1.0f + st->b.pose_offset) * 1.5f;
                if (st->type == SB_BOUNDARY) reach = d->radius * 2.5f;
                if (st->type == SB_CLOTH) reach = d->radius * fmaxf(st->b.cloth_sim_limit, 1.0f);
                if (st->type == SB_ELASTIC_DEFORM) reach = 1e30f; // a kelvinlet moves everything
                vec3 view = v3_norm(symx_vec(&passes[p], d->view_dir));
                pass_start_nodes(ss, pd, reach, st->b.falloff_shape == SFALL_PROJECTED ? &view : NULL);
                for (int i = 0; i < pd->node_count; i++) sculpt_node_save_orig(ss, pd->nodes[i]);
                if (st->type == SB_POSE) pose_start(ss, st, pd, d->radius);
                if (st->type == SB_BOUNDARY) boundary_start(ss, st, pd, d->radius);
                if (st->type == SB_CLOTH) cloth_start(ss, st, pd, d->radius);
            }
        }
    }
    st->grab_total = v3_add(st->grab_total, d->delta);
    static int prof = -1;
    if (prof < 0) prof = getenv("TLENDER_SCULPT_PROFILE") != NULL;
    double t0 = prof ? tl_time_seconds() : 0.0, tdyn = 0.0;
    for (int p = 0; p < np; p++) {
        if (set->dyntopo && ss->dyntopo && d->detail > 0.0f && !brush_from_start(st->type)) {
            double a = prof ? tl_time_seconds() : 0.0;
            sculpt_dyntopo_dab(ss, symx_vec(&passes[p], d->location), d->radius * 1.25f, d->detail, set->refine,
                               st->type == SB_SIMPLIFY);
            if (prof) tdyn += tl_time_seconds() - a;
        }
        run_pass(ss, st, set, d, &passes[p], p);
    }
    double t1 = prof ? tl_time_seconds() : 0.0;
    st->last_location = d->location;
    st->dabs++;
    sculpt_update(ss);
    if (prof)
        printf("dab: %d passes %.3f ms (dyntopo %.3f; query %.3f save %.3f area %.3f leaf %.3f apply %.3f), update %.3f ms\n", np,
               (t1 - t0) * 1e3, tdyn * 1e3, g_pt[0] * 1e3, g_pt[1] * 1e3, g_pt[2] * 1e3, g_pt[3] * 1e3, g_pt[4] * 1e3,
               (tl_time_seconds() - t1) * 1e3);
    memset(g_pt, 0, sizeof g_pt);
}

void sculpt_stroke_end(SculptSession* ss, SculptStrokeState* st) {
    if (!st->active) return;
    for (int p = 0; p < st->pass_count; p++) pass_free(&st->pass[p]);
    free(st->pass);
    st->pass = NULL;
    st->pass_count = 0;
    free(st->automask_static);
    st->automask_static = NULL;
    free(st->stamp);
    st->stamp = NULL;
    st->active = false;
    if (ss) {
        sculpt_update(ss);
        sculpt_session_sync_mesh(ss);
        ss->serial++;
    }
}

float sculpt_detail_size(const SculptSettings* set, const SculptDab* d, float object_scale) {
    switch (set->detail_type) {
    case SDET_CONSTANT:
    case SDET_MANUAL: {
        float res = set->detail_resolution > 1e-3f ? set->detail_resolution : 1e-3f;
        return 1.0f / (res * (object_scale > 1e-9f ? object_scale : 1.0f));
    }
    case SDET_BRUSH: return d->radius * set->detail_percent / 100.0f;
    default: return d->pixel_size * set->detail_px / 0.4f * 0.4f;
    }
}
