// Hair: data, guides, the surface, the children's table, the strands and instances on the CPU, presets and files.
#include "hair.h"

#include <float.h>
#include <stddef.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "hair_dynamics.h"
#include "hair_bnodes.h"
#include "hair_psys.h"
#include "hair_shade.h"
#include "i18n.h"
#include "image.h"
#include "platform.h"
#include "scene.h"

// The shared math (hair_gen.h) on the CPU: guides and parameters from arrays
#define HG_ARG const float *hg_guides, const float *hg_params
#define HG_PASS hg_guides, hg_params
#define HG_GUIDE(g, i) (hg_guides[(size_t)(g) * HG_STRIDE + (size_t)(i)])
#define HG_PARAM(i) (hg_params[(i)])
#include "hair_gen.h"

_Static_assert(HG_SAMPLES == HAIR_GUIDE_SAMPLES && HG_STRIDE == HAIR_GUIDE_STRIDE && HG_K == HAIR_GUIDE_K, "hair_gen.h");
_Static_assert(sizeof(HairChild) == 64, "HairChild is the GPU's 16 uints");

#define HAIR_MAX_GUIDE_POINTS 256
#define HAIR_PARAMS_CAP (HG_PARAMS_HEAD + HAIR_MAX_MODS * HG_MOD_STRIDE)

// ---------------------------------------------------------------------------
// Runtime
// ---------------------------------------------------------------------------

typedef struct HairRuntime {
    HairChildren children;
    HairGuideTable guides;
    uint64_t guide_key;
    vec3* vnrm;              // rest vertex normals of the surface (area weighted)
    uint32_t vnrm_count;
    uint64_t vnrm_key;
    HairSim* sim;            // dynamics (hair_dynamics.h)
    struct HairShade* shade; // per-strand material and surface colors (hair_shade.c)
    bool hold;               // a sculpt stroke adds or deletes guides: the children's table waits for its end
    // A .blend particle system's strands (hair_psys.h): viewport [0] and render [1], made when asked
    HairPsysStrands ps[2];
    uint64_t ps_key[2];
    volatile int32_t ps_lock;
    // The surface posed by its Armature in its rest topology, when its stack changes the topology (hair_surface_def)
    vec3* sdef;
    uint32_t sdef_count;
    uint64_t sdef_key;
} HairRuntime;

static void runtime_free(HairRuntime* rt) {
    if (!rt) return;
    hair_children_free(&rt->children);
    hair_guide_table_free(&rt->guides);
    free(rt->vnrm);
    hair_sim_free(rt->sim);
    hair_shade_free(rt->shade);
    hair_psys_strands_free(&rt->ps[0]);
    hair_psys_strands_free(&rt->ps[1]);
    free(rt->sdef);
    free(rt);
}

// ---------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------

static void dyn_defaults(HairDynamics* d) {
    memset(d, 0, sizeof *d);
    snprintf(d->solver, sizeof d->solver, "realistic");
    d->stiffness = 0.05f;
    d->damping = 0.05f;
    d->gravity = 1.0f;
    d->iterations = 4;
    d->substeps = 4;
    d->bend = 0.5f;
    d->inertia = 1.0f;
    d->stretch = 0.02f;
    d->collide_surface = true;
    d->collide_distance = 0.002f;
    d->tip_stiffness = 0.3f;
    d->friction = 0.2f;
    d->volume = 0.3f;
    d->surface_friction = 0.3f;
    d->air = 0.1f;
    d->gpu = true;
}

void hair_reset(Hair* h) {
    memset(h, 0, sizeof *h);
    h->used = true;
    h->refcount = 1;
    h->kind = HAIR_STRANDS;
    h->dist_mode = HAIR_DIST_COUNT;
    h->count = 1000;
    h->density = 1000.0f;
    h->seed = 0;
    h->radius_root = 0.005f;
    h->radius_tip = 0.0f;
    h->segments_view = 8;
    h->segments_render = 12;
    h->display_fraction = 1.0f;
    h->children = true;
    h->lod = true;
    h->color[0] = 0.3f, h->color[1] = 0.2f, h->color[2] = 0.12f;
    h->mod_active = -1;
    h->inst_scale = 1.0f;
    h->inst_align = true;
    h->inst_spin = true;
    for (int k = 0; k < HAIR_MAX_INSTANCE_OBJECTS; k++) h->inst_weight[k] = 1.0f;
    dyn_defaults(&h->dyn);
    h->revision = 1;
}

void guides_clear(HairGuides* g) {
    free(g->start);
    free(g->pts);
    free(g->tri);
    free(g->bary);
    free(g->uv);
    free(g->sel);
    memset(g, 0, sizeof *g);
}

void hair_free(Hair* h) {
    guides_clear(&h->guides);
    hair_psys_free(h->psys);
    hair_bnodes_free(h->bnodes);
    runtime_free(h->rt);
    memset(h, 0, sizeof *h);
}

bool guides_reserve(HairGuides* g, uint32_t curves, uint32_t points) {
    if (curves > g->cap || !g->start) {
        uint32_t cap = g->cap ? g->cap : 16;
        while (cap < curves) cap *= 2;
        uint32_t* st = realloc(g->start, sizeof *st * ((size_t)cap + 1));
        if (!st) return false;
        g->start = st;
        if (g->count == 0) g->start[0] = 0;
        uint32_t* tri = realloc(g->tri, sizeof *tri * cap);
        if (!tri) return false;
        g->tri = tri;
        float(*b)[2] = realloc(g->bary, sizeof *b * cap);
        if (!b) return false;
        g->bary = b;
        float(*uv)[2] = realloc(g->uv, sizeof *uv * cap);
        if (!uv) return false;
        g->uv = uv;
        float* sel = realloc(g->sel, sizeof *sel * cap);
        if (!sel) return false;
        g->sel = sel;
        g->cap = cap;
    }
    if (points > g->pt_cap) {
        uint32_t cap = g->pt_cap ? g->pt_cap : 64;
        while (cap < points) cap *= 2;
        vec3* p = realloc(g->pts, sizeof *p * cap);
        if (!p) return false;
        g->pts = p;
        g->pt_cap = cap;
    }
    return true;
}

bool hair_copy(Hair* dst, const Hair* src) {
    *dst = *src;
    dst->rt = NULL;
    dst->psys = hair_psys_copy(src->psys);
    dst->bnodes = hair_bnodes_copy(src->bnodes);
    dst->gpu_uid = dst->gpu_uid_rt = 0;
    memset(&dst->guides, 0, sizeof dst->guides);
    const HairGuides* s = &src->guides;
    if (!guides_reserve(&dst->guides, s->count, s->pt_count)) {
        guides_clear(&dst->guides);
        hair_psys_free(dst->psys);
        hair_bnodes_free(dst->bnodes);
        dst->psys = NULL;
        dst->bnodes = NULL;
        return false;
    }
    HairGuides* d = &dst->guides;
    d->count = s->count;
    d->pt_count = s->pt_count;
    if (s->start) memcpy(d->start, s->start, sizeof *d->start * ((size_t)s->count + 1));
    else d->start[0] = 0; // an empty hair (Add > Hair > Empty) never allocated its guides: copying start[0] crashed the undo
    if (s->pt_count) memcpy(d->pts, s->pts, sizeof *d->pts * s->pt_count);
    if (s->count) {
        memcpy(d->tri, s->tri, sizeof *d->tri * s->count);
        memcpy(d->bary, s->bary, sizeof *d->bary * s->count);
        memcpy(d->uv, s->uv, sizeof *d->uv * s->count);
        memcpy(d->sel, s->sel, sizeof *d->sel * s->count);
    }
    return true;
}

void hair_changed(Hair* h) {
    h->revision++;
    h->guide_revision++;
}

void hair_shapes_changed(Hair* h) { h->guide_revision++; }

const char* hair_mod_type_name(int type) {
    static const char* names[HMOD_COUNT] = { N_("Comprimento"), N_("Agrupar"), N_("Frisar"), N_("Cachear"), N_("Ruído"),
                                             N_("Trança"), N_("Aparar") };
    return type >= 0 && type < HMOD_COUNT ? names[type] : "?";
}

void hair_mod_defaults(HairMod* m, int type) {
    memset(m, 0, sizeof *m);
    m->type = (uint8_t)type;
    m->show_viewport = m->show_render = true;
    float* p = m->p;
    switch (type) {
    case HMOD_LENGTH: p[0] = 1.0f, p[1] = 0.0f; break;
    case HMOD_CLUMP: p[0] = 0.5f, p[1] = 1.0f, p[2] = 0.0f; break;
    case HMOD_FRIZZ: p[0] = 0.01f, p[1] = 8.0f, p[2] = 1.0f; break;
    case HMOD_CURL: p[0] = 0.01f, p[1] = 5.0f, p[2] = 0.1f, p[3] = 1.0f; break;
    case HMOD_NOISE: p[0] = 0.02f, p[1] = 10.0f, p[2] = 1.0f; break;
    case HMOD_BRAID: p[0] = 0.02f, p[1] = 6.0f, p[2] = 3.0f; break;
    case HMOD_TRIM: p[0] = 0.3f, p[1] = 0.2f; break;
    default: break;
    }
}

// The modifier names are data (like Blender's modifier names): the type's English name, made unique.
static const char* mod_base_name(int type) {
    static const char* names[HMOD_COUNT] = { "Length", "Clump", "Frizz", "Curl", "Noise", "Braid", "Trim" };
    return type >= 0 && type < HMOD_COUNT ? names[type] : "Modifier";
}

HairMod* hair_add_mod(Hair* h, int type) {
    if (h->mod_count >= HAIR_MAX_MODS || type < 0 || type >= HMOD_COUNT) return NULL;
    HairMod* m = &h->mods[h->mod_count];
    hair_mod_defaults(m, type);
    const char* base = mod_base_name(type);
    snprintf(m->name, sizeof m->name, "%s", base);
    for (int n = 1; n < 1000; n++) {
        bool taken = false;
        for (int i = 0; i < h->mod_count && !taken; i++) taken = strcmp(h->mods[i].name, m->name) == 0;
        if (!taken) break;
        snprintf(m->name, sizeof m->name, "%s.%03d", base, n);
    }
    h->mod_active = h->mod_count++;
    h->revision++;
    return m;
}

void hair_remove_mod(Hair* h, int index) {
    if (index < 0 || index >= h->mod_count) return;
    for (int i = index; i + 1 < h->mod_count; i++) h->mods[i] = h->mods[i + 1];
    h->mod_count--;
    if (h->mod_active >= h->mod_count) h->mod_active = h->mod_count - 1;
    h->revision++;
}

void hair_move_mod(Hair* h, int index, int dir) {
    int j = index + dir;
    if (index < 0 || index >= h->mod_count || j < 0 || j >= h->mod_count) return;
    HairMod t = h->mods[index];
    h->mods[index] = h->mods[j];
    h->mods[j] = t;
    if (h->mod_active == index) h->mod_active = j;
    h->revision++;
}

// ---------------------------------------------------------------------------
// Guides
// ---------------------------------------------------------------------------

int guides_add(HairGuides* g, const vec3* pts, uint32_t n, uint32_t tri, const float bary[2], const float uv[2]) {
    if (n < 2 || n > HAIR_MAX_GUIDE_POINTS || !guides_reserve(g, g->count + 1, g->pt_count + n)) return -1;
    uint32_t c = g->count;
    memcpy(g->pts + g->pt_count, pts, sizeof *pts * n);
    g->pt_count += n;
    g->start[c + 1] = g->pt_count;
    g->tri[c] = tri;
    g->bary[c][0] = bary ? bary[0] : 0.0f;
    g->bary[c][1] = bary ? bary[1] : 0.0f;
    g->uv[c][0] = uv ? uv[0] : 0.0f;
    g->uv[c][1] = uv ? uv[1] : 0.0f;
    g->sel[c] = 1.0f;
    g->count++;
    return (int)c;
}

void guides_remove(HairGuides* g, const bool* keep) {
    uint32_t wc = 0, wp = 0;
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], b = g->start[c + 1];
        if (!keep[c]) continue;
        if (wp != a) memmove(g->pts + wp, g->pts + a, sizeof *g->pts * (b - a));
        g->tri[wc] = g->tri[c];
        g->bary[wc][0] = g->bary[c][0], g->bary[wc][1] = g->bary[c][1];
        g->uv[wc][0] = g->uv[c][0], g->uv[wc][1] = g->uv[c][1];
        g->sel[wc] = g->sel[c];
        g->start[wc] = wp;
        wp += b - a;
        wc++;
    }
    g->count = wc;
    g->pt_count = wp;
    if (g->start) g->start[wc] = wp;
}

float guides_length(const HairGuides* g, uint32_t c) {
    float len = 0.0f;
    for (uint32_t i = g->start[c] + 1; i < g->start[c + 1]; i++) len += v3_len(v3_sub(g->pts[i], g->pts[i - 1]));
    return len;
}

// The polyline p[0..n) at s (0..1 of its length), by arc length.
static vec3 polyline_at(const vec3* p, uint32_t n, const float* acc, float s) {
    float total = acc[n - 1];
    if (total <= 0.0f || n < 2) return p[0];
    float d = clampf(s, 0.0f, 1.0f) * total;
    uint32_t lo = 0, hi = n - 1; // last acc[lo] <= d
    while (hi - lo > 1) {
        uint32_t mid = (lo + hi) / 2;
        if (acc[mid] <= d) lo = mid;
        else hi = mid;
    }
    float seg = acc[hi] - acc[lo];
    float f = seg > 0.0f ? (d - acc[lo]) / seg : 0.0f;
    return v3_add(p[lo], v3_scale(v3_sub(p[hi], p[lo]), f));
}

static void polyline_lengths(const vec3* p, uint32_t n, float* acc) {
    acc[0] = 0.0f;
    for (uint32_t i = 1; i < n; i++) acc[i] = acc[i - 1] + v3_len(v3_sub(p[i], p[i - 1]));
}

bool guides_resample(HairGuides* g, uint32_t c, uint32_t n) {
    if (c >= g->count || n < 2 || n > HAIR_MAX_GUIDE_POINTS) return false;
    uint32_t a = g->start[c], old = g->start[c + 1] - a;
    if (old == n) return true;
    vec3 src[HAIR_MAX_GUIDE_POINTS], out[HAIR_MAX_GUIDE_POINTS];
    float acc[HAIR_MAX_GUIDE_POINTS];
    memcpy(src, g->pts + a, sizeof *src * old);
    polyline_lengths(src, old, acc);
    for (uint32_t i = 0; i < n; i++) out[i] = polyline_at(src, old, acc, (float)i / (float)(n - 1));
    if (n > old && !guides_reserve(g, g->count, g->pt_count + (n - old))) return false;
    uint32_t tail = g->pt_count - (a + old);
    memmove(g->pts + a + n, g->pts + a + old, sizeof *g->pts * tail);
    memcpy(g->pts + a, out, sizeof *out * n);
    int32_t delta = (int32_t)n - (int32_t)old;
    for (uint32_t k = c + 1; k <= g->count; k++) g->start[k] = (uint32_t)((int32_t)g->start[k] + delta);
    g->pt_count = (uint32_t)((int32_t)g->pt_count + delta);
    return true;
}

// ---------------------------------------------------------------------------
// The surface
// ---------------------------------------------------------------------------

static inline void tri_verts(const Mesh* m, uint32_t t, uint32_t v[3]) {
    for (int k = 0; k < 3; k++) v[k] = m->loops[m->rindices[3 * t + k]];
}

void hair_tri_frame(vec3 p0, vec3 p1, vec3 p2, vec3 axes[3]) {
    axes[0] = hg_frame_x(p0, p1, p2);
    axes[2] = hg_frame_z(p0, p1, p2);
    axes[0] = v3_norm(v3_sub(axes[0], v3_scale(axes[2], v3_dot(axes[0], axes[2]))));
    if (v3_dot(axes[0], axes[0]) < 0.5f) axes[0] = hg_perp(axes[2]);
    axes[1] = v3_cross(axes[2], axes[0]);
}

vec3 hair_surface_point(const Mesh* m, uint32_t t, const float bary[2], vec3* nrm, float uv[2]) {
    uint32_t v[3];
    tri_verts(m, t, v);
    float w0 = 1.0f - bary[0] - bary[1];
    vec3 p = v3_add(v3_add(v3_scale(m->co[v[0]], w0), v3_scale(m->co[v[1]], bary[0])), v3_scale(m->co[v[2]], bary[1]));
    if (nrm) {
        vec3 n = v3_zero();
        if (m->rverts && m->rvert_count == m->loop_count) {
            for (int k = 0; k < 3; k++) {
                const float* c = m->rverts[m->rindices[3 * t + k]].nrm;
                float w = k == 0 ? w0 : bary[k - 1];
                n = v3_add(n, v3_scale(v3(c[0], c[1], c[2]), w));
            }
        }
        if (v3_dot(n, n) < 1e-12f) n = hg_frame_z(m->co[v[0]], m->co[v[1]], m->co[v[2]]);
        *nrm = v3_norm(n);
    }
    if (uv) {
        uv[0] = uv[1] = 0.0f;
        if (m->uv && !m->no_uv)
            for (int k = 0; k < 3; k++) {
                const float* u = m->uv[m->rindices[3 * t + k]];
                float w = k == 0 ? w0 : bary[k - 1];
                uv[0] += u[0] * w;
                uv[1] += u[1] * w;
            }
    }
    return p;
}

// Closest point of triangle abc to p (Ericson's), as barycentric weights of b and c.
static vec3 closest_on_tri(vec3 p, vec3 a, vec3 b, vec3 c, float* wb, float* wc) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) { *wb = 0, *wc = 0; return a; }
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) { *wb = 1, *wc = 0; return b; }
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float v = d1 / (d1 - d3);
        *wb = v, *wc = 0;
        return v3_add(a, v3_scale(ab, v));
    }
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) { *wb = 0, *wc = 1; return c; }
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float w = d2 / (d2 - d6);
        *wb = 0, *wc = w;
        return v3_add(a, v3_scale(ac, w));
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        *wb = 1.0f - w, *wc = w;
        return v3_add(b, v3_scale(v3_sub(c, b), w));
    }
    float den = 1.0f / (va + vb + vc);
    float v = vb * den, w = vc * den;
    *wb = v, *wc = w;
    return v3_add(a, v3_add(v3_scale(ab, v), v3_scale(ac, w)));
}

bool hair_closest_on_mesh(const Mesh* m, vec3 p, uint32_t* tri, float bary[2]) {
    if (!m || m->tri_count == 0) return false;
    if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z)) return false; // a NaN root is closer to no triangle
    float best = FLT_MAX;
    bool found = false;
    for (uint32_t t = 0; t < m->tri_count; t++) {
        uint32_t v[3];
        tri_verts(m, t, v);
        float wb, wc;
        vec3 q = closest_on_tri(p, m->co[v[0]], m->co[v[1]], m->co[v[2]], &wb, &wc);
        vec3 d = v3_sub(q, p);
        float dd = v3_dot(d, d);
        if (dd < best) {
            best = dd;
            *tri = t;
            bary[0] = wb, bary[1] = wc;
            found = true;
        }
    }
    return found; // false: no triangle nearer than FLT_MAX (NaN or huge coordinates), *tri left as it was
}

typedef struct AttachJob {
    HairGuides* g;
    const Mesh* m;
} AttachJob;

static void attach_one(void* arg, int c) {
    AttachJob* j = arg;
    uint32_t tri;
    float b[2];
    if (hair_closest_on_mesh(j->m, j->g->pts[j->g->start[c]], &tri, b)) {
        j->g->tri[c] = tri;
        j->g->bary[c][0] = b[0], j->g->bary[c][1] = b[1];
        hair_surface_point(j->m, tri, b, NULL, j->g->uv[c]);
    }
}

void hair_reattach(Hair* h, const Mesh* m) {
    if (!m || m->tri_count == 0) return;
    AttachJob j = { &h->guides, m };
    tl_parallel_for((int)h->guides.count, attach_one, &j);
    hair_changed(h);
}

int hair_surface_object(const Scene* s, const Hair* h) {
    if (!h->surface[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH && s->objects[i].mesh >= 0 && strcmp(s->objects[i].name, h->surface) == 0) return i;
    return -1;
}

// ---------------------------------------------------------------------------
// Packing
// ---------------------------------------------------------------------------

static inline uint32_t pack_unorm16(float a, float b) {
    uint32_t x = (uint32_t)lroundf(clampf(a, 0.0f, 1.0f) * 65535.0f), y = (uint32_t)lroundf(clampf(b, 0.0f, 1.0f) * 65535.0f);
    return x | (y << 16);
}
static inline uint32_t pack_snorm16(float a, float b) {
    int32_t x = (int32_t)lroundf(clampf(a, -1.0f, 1.0f) * 32767.0f), y = (int32_t)lroundf(clampf(b, -1.0f, 1.0f) * 32767.0f);
    return ((uint32_t)x & 0xffffu) | (((uint32_t)y & 0xffffu) << 16);
}
static uint32_t oct_encode(vec3 n) {
    float s = fabsf(n.x) + fabsf(n.y) + fabsf(n.z);
    if (s <= 0.0f) return pack_snorm16(0.0f, 0.0f);
    float a = n.x / s, b = n.y / s;
    if (n.z < 0.0f) {
        float x = (1.0f - fabsf(b)) * (a >= 0.0f ? 1.0f : -1.0f), y = (1.0f - fabsf(a)) * (b >= 0.0f ? 1.0f : -1.0f);
        a = x, b = y;
    }
    return pack_snorm16(a, b);
}
// Quaternion (x, y, z, w) of the rotation whose columns are axes.
static void frame_quat(const vec3 axes[3], float q[4]) {
    mat4 m = mat4_identity();
    for (int c = 0; c < 3; c++) {
        m.m[c * 4 + 0] = axes[c].x;
        m.m[c * 4 + 1] = axes[c].y;
        m.m[c * 4 + 2] = axes[c].z;
    }
    float wq[4]; // math3d's order: w, x, y, z
    quat_from_mat4(m, wq);
    quat_normalize(wq);
    if (wq[0] < 0.0f)
        for (int k = 0; k < 4; k++) wq[k] = -wq[k];
    q[0] = wq[1], q[1] = wq[2], q[2] = wq[3], q[3] = wq[0];
}

typedef struct ChildIn {
    HgChild c;
    vec3 qv;
    float qw;
    uint32_t v[3];
    float b1, b2;
} ChildIn;

static ChildIn child_unpack(const HairChild* r, const vec3* rest) {
    ChildIn o;
    for (int k = 0; k < 3; k++) o.v[k] = r->v[k];
    o.b1 = hg_unorm16(r->bary, 0);
    o.b2 = hg_unorm16(r->bary, 1);
    float b0 = 1.0f - o.b1 - o.b2;
    o.c.root = v3_add(v3_add(v3_scale(rest[r->v[0]], b0), v3_scale(rest[r->v[1]], o.b1)), v3_scale(rest[r->v[2]], o.b2));
    o.c.nrm = hg_oct_decode(hg_snorm16(r->nrm, 0), hg_snorm16(r->nrm, 1));
    o.qv = v3(hg_snorm16(r->frame[0], 0), hg_snorm16(r->frame[0], 1), hg_snorm16(r->frame[1], 0));
    o.qw = hg_snorm16(r->frame[1], 1);
    float ql = sqrtf(v3_dot(o.qv, o.qv) + o.qw * o.qw);
    if (ql > 0.0f) o.qv = v3_scale(o.qv, 1.0f / ql), o.qw /= ql;
    o.c.g0 = r->guide[0], o.c.g1 = r->guide[1], o.c.g2 = r->guide[2], o.c.g3 = r->guide[3];
    o.c.w0 = hg_unorm16(r->w[0], 0), o.c.w1 = hg_unorm16(r->w[0], 1);
    o.c.w2 = hg_unorm16(r->w[1], 0), o.c.w3 = hg_unorm16(r->w[1], 1);
    o.c.seed = r->seed;
    return o;
}

// ---------------------------------------------------------------------------
// Rest normals and the guide table
// ---------------------------------------------------------------------------

static bool vertex_normals(const Mesh* m, vec3** out) {
    vec3* n = calloc(m->vert_count ? m->vert_count : 1, sizeof *n);
    if (!n) return false;
    for (uint32_t t = 0; t < m->tri_count; t++) {
        uint32_t v[3];
        tri_verts(m, t, v);
        vec3 fn = v3_cross(v3_sub(m->co[v[1]], m->co[v[0]]), v3_sub(m->co[v[2]], m->co[v[0]])); // area weighted
        for (int k = 0; k < 3; k++) n[v[k]] = v3_add(n[v[k]], fn);
    }
    for (uint32_t i = 0; i < m->vert_count; i++) n[i] = v3_dot(n[i], n[i]) > 0.0f ? v3_norm(n[i]) : v3(0, 0, 1);
    *out = n;
    return true;
}

static vec3 interp_normal(const Mesh* m, const vec3* vn, uint32_t t, float b1, float b2) {
    uint32_t v[3];
    tri_verts(m, t, v);
    vec3 n = v3_add(v3_add(v3_scale(vn[v[0]], 1.0f - b1 - b2), v3_scale(vn[v[1]], b1)), v3_scale(vn[v[2]], b2));
    return v3_dot(n, n) > 1e-12f ? v3_norm(n) : hg_frame_z(m->co[v[0]], m->co[v[1]], m->co[v[2]]);
}

void hair_guide_table_free(HairGuideTable* t) {
    free(t->f);
    t->f = NULL;
    t->count = 0;
}

// One guide's record from points p[0..n) (rest space) with the rest root and normal.
static void guide_record(float* rec, const vec3* p, uint32_t n, vec3 root, vec3 nrm) {
    float acc[HAIR_MAX_GUIDE_POINTS];
    polyline_lengths(p, n, acc);
    rec[0] = root.x, rec[1] = root.y, rec[2] = root.z, rec[3] = acc[n - 1];
    rec[4] = nrm.x, rec[5] = nrm.y, rec[6] = nrm.z, rec[7] = 0.0f;
    for (int i = 0; i < HAIR_GUIDE_SAMPLES; i++) {
        vec3 q = v3_sub(polyline_at(p, n, acc, (float)i / (float)(HAIR_GUIDE_SAMPLES - 1)), p[0]);
        rec[8 + 3 * i] = q.x, rec[9 + 3 * i] = q.y, rec[10 + 3 * i] = q.z;
    }
}

// The surface's rest vertex normals, cached by key and vertex count (editing the surface in Edit Mode changes the
// count: the old table was read past its end, found by the UI fuzz)
static void ensure_vnrm(HairRuntime* rt, const Mesh* m, uint64_t key) {
    if (rt->vnrm && rt->vnrm_key == key && m && rt->vnrm_count == m->vert_count) return;
    free(rt->vnrm);
    rt->vnrm = NULL;
    rt->vnrm_count = 0;
    if (m && vertex_normals(m, &rt->vnrm)) rt->vnrm_count = m->vert_count;
    rt->vnrm_key = key;
}

static bool guide_table_from(const Hair* h, const Mesh* m, const vec3* vn, const vec3* pts, HairGuideTable* out) {
    const HairGuides* g = &h->guides;
    float* f = realloc(out->f, sizeof *f * HAIR_GUIDE_STRIDE * (g->count ? g->count : 1));
    if (!f) return false;
    out->f = f;
    out->count = g->count;
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], n = g->start[c + 1] - a;
        vec3 root = pts[a], nrm = v3(0, 0, 1);
        if (m && g->tri[c] < m->tri_count) {
            root = hair_surface_point(m, g->tri[c], g->bary[c], NULL, NULL);
            if (vn) nrm = interp_normal(m, vn, g->tri[c], g->bary[c][0], g->bary[c][1]);
        }
        guide_record(f + (size_t)c * HAIR_GUIDE_STRIDE, pts + a, n, root, nrm);
    }
    out->serial++;
    return true;
}

bool hair_guide_table_build(const Hair* h, const Mesh* m, HairGuideTable* out) {
    vec3* vn = NULL;
    if (m && !vertex_normals(m, &vn)) return false;
    bool ok = guide_table_from(h, m, vn, h->guides.pts, out);
    free(vn);
    return ok;
}

// ---------------------------------------------------------------------------
// The children's table
// ---------------------------------------------------------------------------

void hair_children_free(HairChildren* c) {
    free(c->c);
    memset(c, 0, sizeof *c);
}

static inline uint32_t hhash(uint32_t x) { return hg_hash(x); }
static inline float hrand(uint32_t seed, uint32_t k) { return hg_rand(seed, k); }

// A uniform grid of points (guide roots, accepted Poisson samples)
typedef struct PGrid {
    vec3 lo;
    float inv;
    int nx, ny, nz;
    uint32_t* start; // cells + 1
    uint32_t* items;
} PGrid;

static void pgrid_free(PGrid* g) {
    free(g->start);
    free(g->items);
    memset(g, 0, sizeof *g);
}

static inline int pg_clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline void pg_cell(const PGrid* g, vec3 p, int* x, int* y, int* z) {
    *x = pg_clampi((int)floorf((p.x - g->lo.x) * g->inv), 0, g->nx - 1);
    *y = pg_clampi((int)floorf((p.y - g->lo.y) * g->inv), 0, g->ny - 1);
    *z = pg_clampi((int)floorf((p.z - g->lo.z) * g->inv), 0, g->nz - 1);
}

static bool pgrid_build(PGrid* g, const vec3* p, uint32_t n, float cell) {
    memset(g, 0, sizeof *g);
    if (n == 0) return true;
    vec3 lo = p[0], hi = p[0];
    for (uint32_t i = 1; i < n; i++) lo = v3_min(lo, p[i]), hi = v3_max(hi, p[i]);
    vec3 e = v3_sub(hi, lo);
    float ext = fmaxf(e.x, fmaxf(e.y, e.z));
    if (cell <= 0.0f) cell = fmaxf(ext / cbrtf((float)n), 1e-6f);
    cell = fmaxf(cell, ext / 256.0f + 1e-9f);
    g->lo = lo;
    g->inv = 1.0f / cell;
    g->nx = (int)(e.x * g->inv) + 1, g->ny = (int)(e.y * g->inv) + 1, g->nz = (int)(e.z * g->inv) + 1;
    size_t cells = (size_t)g->nx * g->ny * g->nz;
    g->start = calloc(cells + 1, sizeof *g->start);
    g->items = malloc(sizeof *g->items * n);
    if (!g->start || !g->items) {
        pgrid_free(g);
        return false;
    }
    uint32_t* cellof = malloc(sizeof *cellof * n);
    if (!cellof) {
        pgrid_free(g);
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        int x, y, z;
        pg_cell(g, p[i], &x, &y, &z);
        cellof[i] = (uint32_t)(((size_t)z * g->ny + y) * g->nx + x);
        g->start[cellof[i] + 1]++;
    }
    for (size_t c = 0; c < cells; c++) g->start[c + 1] += g->start[c];
    uint32_t* fill = malloc(sizeof *fill * (cells ? cells : 1));
    if (!fill) {
        free(cellof);
        pgrid_free(g);
        return false;
    }
    memcpy(fill, g->start, sizeof *fill * cells);
    for (uint32_t i = 0; i < n; i++) g->items[fill[cellof[i]]++] = i;
    free(fill);
    free(cellof);
    return true;
}

// The k + 1 guides closest to p (sorted): idx/dist; returns how many were found.
static int knn(const PGrid* g, const vec3* pts, uint32_t n, vec3 p, int k, uint32_t* idx, float* dist) {
    int found = 0;
    if (n == 0) return 0;
    int cx, cy, cz;
    pg_cell(g, p, &cx, &cy, &cz);
    int maxr = g->nx > g->ny ? g->nx : g->ny;
    maxr = maxr > g->nz ? maxr : g->nz;
    for (int r = 0; r <= maxr; r++) {
        for (int z = cz - r; z <= cz + r; z++) {
            if (z < 0 || z >= g->nz) continue;
            for (int y = cy - r; y <= cy + r; y++) {
                if (y < 0 || y >= g->ny) continue;
                for (int x = cx - r; x <= cx + r; x++) {
                    if (x < 0 || x >= g->nx) continue;
                    if (abs(x - cx) != r && abs(y - cy) != r && abs(z - cz) != r) continue; // the shell only
                    size_t c = ((size_t)z * g->ny + y) * g->nx + x;
                    for (uint32_t e = g->start[c]; e < g->start[c + 1]; e++) {
                        uint32_t i = g->items[e];
                        float d = v3_len(v3_sub(pts[i], p));
                        if (found == k && d >= dist[k - 1]) continue;
                        int at = found < k ? found++ : k - 1;
                        while (at > 0 && dist[at - 1] > d) {
                            dist[at] = dist[at - 1];
                            idx[at] = idx[at - 1];
                            at--;
                        }
                        dist[at] = d;
                        idx[at] = i;
                    }
                }
            }
        }
        // Everything within r cells around has been seen: nothing closer than r * cell remains
        if (found == k && dist[k - 1] <= (float)r / g->inv) break;
    }
    return found;
}

// The instanced object of a child from its random number u (0..1): every object as likely, or by the weights.
static uint32_t instance_pick(const Hair* h, float u) {
    if (h->inst_count <= 0) return 0;
    if (h->inst_pick == HAIR_PICK_WEIGHTED) {
        float total = 0.0f;
        for (int k = 0; k < h->inst_count; k++) total += h->inst_weight[k] > 0.0f ? h->inst_weight[k] : 0.0f;
        if (total > 0.0f) {
            float x = u * total, acc = 0.0f;
            int last = 0;
            for (int k = 0; k < h->inst_count; k++) {
                float w = h->inst_weight[k] > 0.0f ? h->inst_weight[k] : 0.0f;
                if (w <= 0.0f) continue;
                last = k;
                acc += w;
                if (x < acc) return (uint32_t)k;
            }
            return (uint32_t)last;
        }
    }
    return (uint32_t)(u * (float)h->inst_count) % (uint32_t)h->inst_count;
}

typedef struct BuildCtx {
    const Hair* h;
    const Mesh* m;
    const vec3* vn;
    const float* cdf;     // triangle cumulative areas (tri_count + 1)
    uint32_t tri_count;
    const float* vgroup;  // density mask per vertex
    const TlImage* image; // density mask image
    uint32_t seed;
    uint32_t n;           // candidates
    // candidates
    uint32_t* tri;
    float (*bary)[2];
    uint8_t* keep;
    vec3* pos;
    // guides
    const PGrid* ggrid;
    const vec3* groots;
    uint32_t gcount;
    HairChild* out;
    const uint32_t* order; // final order: out[i] from candidate order[i]
} BuildCtx;

#define BUILD_CHUNK 16384

static float image_red(const TlImage* im, float u, float v) {
    if (!im || !im->texels || im->width <= 0 || im->height <= 0) return 1.0f;
    u -= floorf(u), v -= floorf(v);
    int x = (int)(u * im->width), y = (int)(v * im->height);
    if (x >= im->width) x = im->width - 1;
    if (y >= im->height) y = im->height - 1;
    return (float)(im->texels[(size_t)y * im->width + x] & 0xffu) / 255.0f;
}

static void build_candidates(void* arg, int chunk) {
    BuildCtx* b = arg;
    uint32_t i0 = (uint32_t)chunk * BUILD_CHUNK, i1 = i0 + BUILD_CHUNK < b->n ? i0 + BUILD_CHUNK : b->n;
    float total = b->cdf[b->tri_count];
    for (uint32_t i = i0; i < i1; i++) {
        uint32_t s = hhash(b->seed + i * 0x9e3779b9u);
        float r0 = hrand(s, 1) * total, r1 = hrand(s, 2), r2 = hrand(s, 3);
        uint32_t lo = 0, hi = b->tri_count; // first t with cdf[t + 1] > r0
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            if (b->cdf[mid + 1] <= r0) lo = mid + 1;
            else hi = mid;
        }
        uint32_t t = lo < b->tri_count ? lo : b->tri_count - 1;
        float sq = sqrtf(r1);
        float b1 = sq * (1.0f - r2), b2 = sq * r2;
        b->tri[i] = t;
        b->bary[i][0] = b1, b->bary[i][1] = b2;
        float mask = 1.0f;
        uint32_t v[3];
        tri_verts(b->m, t, v);
        if (b->vgroup) mask *= b->vgroup[v[0]] * (1.0f - b1 - b2) + b->vgroup[v[1]] * b1 + b->vgroup[v[2]] * b2;
        if (b->image) {
            float uv[2];
            float bb[2] = { b1, b2 };
            hair_surface_point(b->m, t, bb, NULL, uv);
            mask *= image_red(b->image, uv[0], uv[1]);
        }
        if (b->h->density_invert && (b->vgroup || b->image)) mask = 1.0f - mask;
        b->keep[i] = hrand(s, 4) < mask;
        float bb[2] = { b1, b2 };
        b->pos[i] = hair_surface_point(b->m, t, bb, NULL, NULL);
    }
}

static void build_records(void* arg, int chunk) {
    BuildCtx* b = arg;
    uint32_t i0 = (uint32_t)chunk * BUILD_CHUNK, i1 = i0 + BUILD_CHUNK < b->n ? i0 + BUILD_CHUNK : b->n;
    const Mesh* m = b->m;
    for (uint32_t i = i0; i < i1; i++) {
        uint32_t ci = b->order[i];
        HairChild* r = &b->out[i];
        uint32_t t = b->tri[ci], v[3];
        tri_verts(m, t, v);
        float b1 = b->bary[ci][0], b2 = b->bary[ci][1];
        for (int k = 0; k < 3; k++) r->v[k] = v[k];
        r->bary = pack_unorm16(b1, b2);
        // the bary as stored (rounded), so the CPU and the GPU start from the same root
        b1 = hg_unorm16(r->bary, 0), b2 = hg_unorm16(r->bary, 1);
        vec3 nrm = interp_normal(m, b->vn, t, b1, b2);
        r->nrm = oct_encode(nrm);
        vec3 axes[3];
        hair_tri_frame(m->co[v[0]], m->co[v[1]], m->co[v[2]], axes);
        float q[4];
        frame_quat(axes, q);
        r->frame[0] = pack_snorm16(q[0], q[1]);
        r->frame[1] = pack_snorm16(q[2], q[3]);
        r->seed = hhash(b->seed ^ (ci * 0x85ebca6bu + 0x27d4eb2fu));
        r->obj = instance_pick(b->h, hrand(r->seed, 97u));
        r->tri = t; // the root triangle (hair_strand_roots: the face's material)
        for (int k = 0; k < HAIR_GUIDE_K; k++) r->guide[k] = HG_NONE;
        r->w[0] = r->w[1] = 0;
        if (b->gcount && b->h->kind == HAIR_STRANDS) {
            uint32_t idx[HAIR_GUIDE_K + 1];
            float dist[HAIR_GUIDE_K + 1];
            vec3 root = v3_add(v3_add(v3_scale(m->co[v[0]], 1.0f - b1 - b2), v3_scale(m->co[v[1]], b1)), v3_scale(m->co[v[2]], b2));
            int found = knn(b->ggrid, b->groots, b->gcount, root, HAIR_GUIDE_K + 1, idx, dist);
            int use = found < HAIR_GUIDE_K ? found : HAIR_GUIDE_K;
            // Weights fall to 0 at the next guide's distance: they change continuously where the neighbors change.
            float radius = found > HAIR_GUIDE_K ? dist[HAIR_GUIDE_K] : dist[found - 1] * 1.5f + 1e-6f;
            float w[HAIR_GUIDE_K] = { 0 }, sum = 0.0f;
            for (int k = 0; k < use; k++) {
                float x = 1.0f - dist[k] / fmaxf(radius, 1e-12f);
                w[k] = x > 0.0f ? x * x : 0.0f;
                sum += w[k];
            }
            if (sum <= 0.0f) w[0] = sum = 1.0f;
            // Rounded to unorm16 keeping the sum 1 (the remainder to the largest)
            uint32_t q16[HAIR_GUIDE_K] = { 0 }, tot = 0;
            for (int k = 0; k < use; k++) {
                q16[k] = (uint32_t)lroundf(w[k] / sum * 65535.0f);
                tot += q16[k];
            }
            if (use > 0) q16[0] = (uint32_t)((int32_t)q16[0] + (65535 - (int32_t)tot));
            for (int k = 0; k < use; k++) r->guide[k] = q16[k] ? idx[k] : HG_NONE;
            r->w[0] = (q16[0] & 0xffffu) | ((q16[1] & 0xffffu) << 16);
            r->w[1] = (q16[2] & 0xffffu) | ((q16[3] & 0xffffu) << 16);
        }
    }
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* c = p;
    for (size_t i = 0; i < n; i++) h = (h ^ c[i]) * 1099511628211ull;
    return h;
}

static int cmp_area(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

double hair_density_ceiling(const float* area, uint32_t tri_count, double density) {
    double total = 0.0;
    for (uint32_t t = 0; t < tri_count; t++) total += area[t];
    double n = total * density;
    if (n <= HAIR_ROOTS_WARN || tri_count == 0) return n;
    float* sorted = malloc(sizeof *sorted * tri_count);
    if (!sorted) return n < HAIR_ROOTS_MAX ? n : HAIR_ROOTS_MAX;
    memcpy(sorted, area, sizeof *sorted * tri_count);
    qsort(sorted, tri_count, sizeof *sorted, cmp_area);
    double typical = (double)sorted[tri_count / 2] * (double)tri_count * density;
    free(sorted);
    double ceiling = 16.0 * typical;
    if (ceiling < HAIR_ROOTS_WARN) ceiling = HAIR_ROOTS_WARN;
    if (ceiling > HAIR_ROOTS_MAX) ceiling = HAIR_ROOTS_MAX;
    return n < ceiling ? n : ceiling;
}

bool hair_children_build(const Hair* h, const Mesh* m, HairChildren* out) {
    double t0 = tl_time_seconds();
    hair_children_free(out);
    if (!m || m->tri_count == 0 || !m->rindices) return true;
    if (h->kind == HAIR_STRANDS && !h->children) return true;
    if (h->kind == HAIR_INSTANCES && h->inst_count <= 0) return true;
    BuildCtx b;
    memset(&b, 0, sizeof b);
    b.h = h;
    b.m = m;
    b.tri_count = m->tri_count;
    b.seed = hhash((uint32_t)h->seed * 0x2c1b3c6du + 0x1f123bb5u);
    float* cdf = malloc(sizeof *cdf * ((size_t)m->tri_count + 1));
    vec3* vn = NULL;
    if (!cdf || !vertex_normals(m, &vn)) {
        free(cdf);
        return false;
    }
    b.vn = vn;
    double acc = 0.0;
    cdf[0] = 0.0f;
    for (uint32_t t = 0; t < m->tri_count; t++) {
        uint32_t v[3];
        tri_verts(m, t, v);
        acc += 0.5 * v3_len(v3_cross(v3_sub(m->co[v[1]], m->co[v[0]]), v3_sub(m->co[v[2]], m->co[v[0]])));
        cdf[t + 1] = (float)acc;
    }
    b.cdf = cdf;
    double n = h->dist_mode == HAIR_DIST_DENSITY ? acc * (double)fmaxf(h->density, 0.0f) : (double)(h->count > 0 ? h->count : 0);
    double wanted = 0.0;
    if (h->dist_mode == HAIR_DIST_DENSITY && n > HAIR_ROOTS_WARN) {
        // millions of roots from a density: no more than the surface's typical triangles justify (a damaged mesh)
        float* area = malloc(sizeof *area * m->tri_count);
        if (area) {
            for (uint32_t t = 0; t < m->tri_count; t++) area[t] = cdf[t + 1] - cdf[t];
            double ceiling = hair_density_ceiling(area, m->tri_count, (double)h->density);
            free(area);
            if (ceiling < n) wanted = n, n = ceiling;
        }
    }
    if (n > HAIR_ROOTS_MAX) { // the ceiling of any hair: 50 million roots (3.2 GB of records)
        if (h->dist_mode == HAIR_DIST_DENSITY && wanted == 0.0) wanted = n;
        n = HAIR_ROOTS_MAX;
    }
    b.n = (uint32_t)(n + 0.5);
    if (acc <= 0.0 || b.n == 0) {
        free(cdf);
        free(vn);
        out->build_ms = (tl_time_seconds() - t0) * 1e3;
        out->wanted = wanted;
        return true;
    }
    int g = h->density_group[0] ? mesh_vgroup_find(m, h->density_group) : -1;
    b.vgroup = g >= 0 ? m->vgroups[g].w : NULL;
    b.image = h->density_image[0] ? image_cache_get(h->density_image) : NULL;
    if (b.image && !b.image->texels) b.image = NULL;
    b.tri = malloc(sizeof *b.tri * b.n);
    b.bary = malloc(sizeof *b.bary * b.n);
    b.keep = malloc(b.n);
    b.pos = malloc(sizeof *b.pos * b.n);
    uint32_t* order = malloc(sizeof *order * b.n);
    bool ok = b.tri && b.bary && b.keep && b.pos && order;
    if (ok) tl_parallel_for((int)((b.n + BUILD_CHUNK - 1) / BUILD_CHUNK), build_candidates, &b);
    // Poisson disk: a candidate closer than min_dist to an earlier kept one goes (the candidates are in random order)
    if (ok && h->min_dist > 0.0f) {
        PGrid pg;
        float md = h->min_dist, md2 = md * md;
        // Grid of all candidates; walk in order and test against the kept ones in the 27 cells around
        ok = pgrid_build(&pg, b.pos, b.n, md);
        if (ok) {
            for (uint32_t i = 0; i < b.n; i++) {
                if (!b.keep[i]) continue;
                int cx, cy, cz;
                pg_cell(&pg, b.pos[i], &cx, &cy, &cz);
                bool near = false;
                for (int z = cz - 1; z <= cz + 1 && !near; z++)
                    for (int y = cy - 1; y <= cy + 1 && !near; y++)
                        for (int x = cx - 1; x <= cx + 1 && !near; x++) {
                            if (x < 0 || y < 0 || z < 0 || x >= pg.nx || y >= pg.ny || z >= pg.nz) continue;
                            size_t c = ((size_t)z * pg.ny + y) * pg.nx + x;
                            for (uint32_t e = pg.start[c]; e < pg.start[c + 1]; e++) {
                                uint32_t j = pg.items[e];
                                if (j >= i) break; // items are in index order: only earlier candidates
                                if (!b.keep[j]) continue;
                                vec3 d = v3_sub(b.pos[j], b.pos[i]);
                                if (v3_dot(d, d) < md2) {
                                    near = true;
                                    break;
                                }
                            }
                        }
                if (near) b.keep[i] = 0;
            }
            pgrid_free(&pg);
        }
    }
    uint32_t kept = 0;
    if (ok)
        for (uint32_t i = 0; i < b.n; i++)
            if (b.keep[i]) order[kept++] = i;
    // Guides: their rest roots
    vec3* groots = NULL;
    PGrid gg;
    memset(&gg, 0, sizeof gg);
    const HairGuides* gd = &h->guides;
    if (ok && h->kind == HAIR_STRANDS && gd->count) {
        groots = malloc(sizeof *groots * gd->count);
        ok = groots != NULL;
        for (uint32_t c = 0; ok && c < gd->count; c++)
            groots[c] = gd->tri[c] < m->tri_count ? hair_surface_point(m, gd->tri[c], gd->bary[c], NULL, NULL) : gd->pts[gd->start[c]];
        ok = ok && pgrid_build(&gg, groots, gd->count, 0.0f);
        b.ggrid = &gg;
        b.groots = groots;
        b.gcount = gd->count;
    }
    if (ok) {
        out->c = malloc(sizeof *out->c * (kept ? kept : 1));
        ok = out->c != NULL;
    }
    if (ok) {
        b.out = out->c;
        b.order = order;
        uint32_t all = b.n;
        b.n = kept;
        tl_parallel_for((int)((kept + BUILD_CHUNK - 1) / BUILD_CHUNK), build_records, &b);
        b.n = all;
        out->count = kept;
        // Instances: grouped by object, each group in the random order (stable counting sort)
        memset(out->obj_start, 0, sizeof out->obj_start);
        if (h->kind == HAIR_INSTANCES && h->inst_count > 1) {
            HairChild* sorted = malloc(sizeof *sorted * (kept ? kept : 1));
            if (sorted) {
                uint32_t cnt[HAIR_MAX_INSTANCE_OBJECTS + 1] = { 0 };
                for (uint32_t i = 0; i < kept; i++) cnt[out->c[i].obj + 1]++;
                for (int k = 0; k < HAIR_MAX_INSTANCE_OBJECTS; k++) cnt[k + 1] += cnt[k];
                memcpy(out->obj_start, cnt, sizeof cnt);
                for (uint32_t i = 0; i < kept; i++) sorted[cnt[out->c[i].obj]++] = out->c[i];
                free(out->c);
                out->c = sorted;
            }
        } else {
            for (int k = 1; k <= HAIR_MAX_INSTANCE_OBJECTS; k++) out->obj_start[k] = kept;
        }
    }
    if (!ok) hair_children_free(out);
    free(groots);
    pgrid_free(&gg);
    free(b.tri);
    free(b.bary);
    free(b.keep);
    free(b.pos);
    free(order);
    free(cdf);
    free(vn);
    out->build_ms = (tl_time_seconds() - t0) * 1e3;
    out->wanted = wanted;
    return ok;
}

// What the children's table depends on: the distribution settings, the guides' roots, the surface at rest.
static uint64_t children_key(const Hair* h, const Mesh* m) {
    uint64_t k = 1469598103934665603ull;
    k = fnv(k, &h->kind, sizeof h->kind);
    k = fnv(k, &h->dist_mode, sizeof h->dist_mode);
    k = fnv(k, &h->count, sizeof h->count);
    k = fnv(k, &h->density, sizeof h->density);
    k = fnv(k, &h->min_dist, sizeof h->min_dist);
    k = fnv(k, &h->seed, sizeof h->seed);
    k = fnv(k, h->density_group, strlen(h->density_group));
    k = fnv(k, h->density_image, strlen(h->density_image));
    k = fnv(k, &h->density_invert, sizeof h->density_invert);
    k = fnv(k, &h->children, sizeof h->children);
    k = fnv(k, &h->inst_count, sizeof h->inst_count);
    k = fnv(k, &h->inst_pick, sizeof h->inst_pick);
    if (h->inst_pick == HAIR_PICK_WEIGHTED) k = fnv(k, h->inst_weight, sizeof h->inst_weight);
    const HairGuides* g = &h->guides;
    k = fnv(k, &g->count, sizeof g->count);
    if (g->count) {
        k = fnv(k, g->tri, sizeof *g->tri * g->count);
        k = fnv(k, g->bary, sizeof *g->bary * g->count);
    }
    if (m) {
        k = fnv(k, &m->topo_stamp, sizeof m->topo_stamp);
        k = fnv(k, &m->revision, sizeof m->revision);
        k = fnv(k, &m->weight_revision, sizeof m->weight_revision);
        k = fnv(k, &m->uv_revision, sizeof m->uv_revision);
        uint32_t step = m->vert_count > 4096 ? m->vert_count / 4096 : 1; // a sample of the rest positions
        for (uint32_t v = 0; v < m->vert_count; v += step) k = fnv(k, &m->co[v], sizeof m->co[v]);
    }
    const TlImage* im = h->density_image[0] ? image_cache_peek(h->density_image) : NULL;
    if (im) k = fnv(k, &im->revision, sizeof im->revision);
    return k;
}

static uint64_t guides_key(const Hair* h, const Mesh* m) {
    uint64_t k = children_key(h, m);
    return fnv(k, &h->guide_revision, sizeof h->guide_revision);
}

static const HairPsysStrands* psys_strands(const Hair* h, const Mesh* m, bool render);

HairRuntime* hair_runtime(Hair* h, const Mesh* m) {
    if (!h->rt) {
        h->rt = calloc(1, sizeof *h->rt);
        if (!h->rt) return NULL;
    }
    HairRuntime* rt = h->rt;
    uint64_t ck = children_key(h, m);
    if (hair_psys_active(h)) { // Blender's strands instead: the viewport's made here, the render's when asked
        if (rt->children.c || rt->children.count) hair_children_free(&rt->children);
        rt->children.key = ck;
        psys_strands(h, m, false);
    } else if ((rt->children.key != ck && !(rt->hold && rt->children.c)) || (!rt->children.c && rt->children.count)) {
        hair_children_build(h, m, &rt->children);
        rt->children.key = ck;
    }
    uint64_t gk = guides_key(h, m);
    if (rt->guide_key != gk && !hair_sim_active(rt->sim)) {
        ensure_vnrm(rt, m, ck);
        guide_table_from(h, m, rt->vnrm, h->guides.pts, &rt->guides);
        rt->guide_key = gk;
    }
    return rt;
}

const HairChildren* hair_runtime_children(const HairRuntime* rt) { return rt ? &rt->children : NULL; }

static bool psys_valid(const Hair* h) {
    return h->psys && h->kind == HAIR_STRANDS && h->psys->parent_count == h->guides.count && h->guides.count > 0;
}
static bool bnodes_valid(const Hair* h) {
    return h->bnodes && h->kind == HAIR_STRANDS && h->bnodes->guide_count == h->guides.count &&
           (h->bnodes->kind == HBN_GENERATE || h->guides.count > 0);
}
bool hair_psys_active(const Hair* h) { return psys_valid(h) || bnodes_valid(h); }

// The strands of a .blend particle system for the viewport or the render, made again when the guides, the settings or
// the surface at rest change (any thread: a lock per hair).
static const HairPsysStrands* psys_strands(const Hair* h, const Mesh* m, bool render) {
    HairRuntime* rt = h->rt;
    if (!rt || !hair_psys_active(h) || !m) return NULL;
    const HairPsys* p = psys_valid(h) ? h->psys : NULL;
    uint64_t k = guides_key(h, m);
    if (p) {
        k = fnv(k, p, offsetof(HairPsys, pa));
        k = fnv(k, p->pa, sizeof *p->pa * p->parent_count);
        if (p->key_time_count) k = fnv(k, p->key_time, sizeof *p->key_time * p->key_time_count);
    } else {
        k = fnv(k, h->bnodes, sizeof *h->bnodes);
        k = fnv(k, &m->loop_count, sizeof m->loop_count);
    }
    k = fnv(k, &render, sizeof render);
    int r = render ? 1 : 0;
    while (!tl_atomic_cas(&rt->ps_lock, 0, 1)) {}
    if (rt->ps_key[r] != k) {
        hair_psys_strands_free(&rt->ps[r]);
        if (p) {
            mat4 w;
            memcpy(w.m, p->world, sizeof w.m);
            hair_psys_build(p, h, m, w, render ? p->ren_child_nbr : p->child_nbr, render ? p->ren_step : p->draw_step, render,
                            &rt->ps[r]);
        } else {
            hair_bnodes_build(h->bnodes, h, m, render, &rt->ps[r]);
        }
        rt->ps_key[r] = k;
    }
    tl_atomic_store(&rt->ps_lock, 0);
    return rt->ps[r].pts ? &rt->ps[r] : NULL;
}

// The strands shown of a particle system: the hidden ones (Blender's segments -1) left out. idx: their indices
static uint32_t psys_shown(const HairPsysStrands* ps, uint32_t* idx) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < ps->count; i++)
        if (ps->n[i] > 1) {
            if (idx) idx[n] = i;
            n++;
        }
    return n;
}
// The strands of a system shown under a cap (the viewport's and the Real-Time engine's triangle budget), spread over
// all of them: Blender's children come face by face, so the first ones would cover one part of the surface only.
// idx (cap or the shown count entries) gets their indices; returns how many.
static uint32_t psys_pick(const HairPsysStrands* ps, uint32_t cap, uint32_t* idx) {
    uint32_t n = psys_shown(ps, idx);
    if (!cap || n <= cap) return n;
    if (idx)
        for (uint32_t j = 0; j < cap; j++) idx[j] = idx[(uint32_t)(((uint64_t)j * n) / cap)];
    return cap;
}

const HairGuideTable* hair_runtime_guides(const HairRuntime* rt) { return rt ? &rt->guides : NULL; }
HairSim** hair_runtime_sim(HairRuntime* rt) { return rt ? &rt->sim : NULL; }
struct HairShade** hair_runtime_shade(HairRuntime* rt) { return rt ? &rt->shade : NULL; }

vec3* hair_runtime_surface_def(HairRuntime* rt, uint32_t n, uint64_t** key) {
    if (!rt || !n) return NULL;
    if (rt->sdef_count != n) {
        free(rt->sdef);
        rt->sdef = malloc(sizeof *rt->sdef * n);
        rt->sdef_count = rt->sdef ? n : 0;
        rt->sdef_key = 0;
    }
    if (key) *key = &rt->sdef_key;
    return rt->sdef;
}

float hair_strand_random(uint32_t seed) { return hrand(seed, 0x51ed27u); }

void hair_roots_free(HairRoots* r) {
    free(r->tri);
    free(r->bary);
    free(r->seed);
    memset(r, 0, sizeof *r);
}

uint32_t hair_viewport_tri_budget;

uint32_t hair_strand_cap(const Hair* h) {
    if (!hair_viewport_tri_budget || (!h->children && !hair_psys_active(h))) return 0;
    int segs = h->segments_view < 1 ? 1 : (h->segments_view > HAIR_MAX_SEGMENTS ? HAIR_MAX_SEGMENTS : h->segments_view);
    uint32_t cap = hair_viewport_tri_budget / (2u * (uint32_t)segs);
    return cap ? cap : 1;
}

uint32_t hair_viewport_strands_all(const Hair* h) {
    if (h->kind != HAIR_STRANDS || !h->rt) return 0;
    if (hair_psys_active(h)) {
        const HairPsysStrands* ps = h->rt->ps[0].pts ? &h->rt->ps[0] : NULL;
        return ps ? psys_shown(ps, NULL) : 0;
    }
    if (!h->children) return h->guides.count;
    uint32_t n = h->rt->children.count;
    if (h->display_fraction < 1.0f) n = (uint32_t)((double)n * fmax(h->display_fraction, 0.0));
    return n;
}

uint32_t hair_viewport_strands(const Hair* h) {
    uint32_t n = hair_viewport_strands_all(h), cap = hair_strand_cap(h);
    return cap && n > cap ? cap : n;
}

bool hair_strand_roots(const Hair* h, bool viewport, HairRoots* out) {
    memset(out, 0, sizeof *out);
    if (h->kind != HAIR_STRANDS || !h->rt) return false;
    if (hair_psys_active(h)) {
        const HairPsysStrands* ps = !viewport && h->rt->ps[1].pts ? &h->rt->ps[1] : (h->rt->ps[0].pts ? &h->rt->ps[0] : NULL);
        if (!ps) return false;
        uint32_t* idx = malloc(sizeof *idx * (ps->count + 1));
        uint32_t n = idx ? psys_pick(ps, viewport ? hair_strand_cap(h) : 0, idx) : 0;
        out->tri = malloc(sizeof *out->tri * (n ? n : 1));
        out->bary = malloc(sizeof *out->bary * (n ? n : 1));
        out->seed = malloc(sizeof *out->seed * (n ? n : 1));
        if (!idx || !out->tri || !out->bary || !out->seed) {
            free(idx);
            hair_roots_free(out);
            return false;
        }
        out->count = n;
        for (uint32_t k = 0; k < n; k++) {
            uint32_t i = idx[k];
            out->tri[k] = ps->tri[i];
            out->bary[k][0] = ps->bary[i][0], out->bary[k][1] = ps->bary[i][1];
            out->seed[k] = hhash(i * 0x9e3779b9u + 0x2545f491u);
        }
        free(idx);
        return true;
    }
    const HairChildren* ch = &h->rt->children;
    uint32_t n;
    if (!h->children) {
        n = h->guides.count;
    } else {
        n = ch->count;
        if (viewport && h->display_fraction < 1.0f) n = (uint32_t)((double)n * fmax(h->display_fraction, 0.0));
        uint32_t cap = viewport ? hair_strand_cap(h) : 0;
        if (cap && n > cap) n = cap;
    }
    out->tri = malloc(sizeof *out->tri * (n ? n : 1));
    out->bary = malloc(sizeof *out->bary * (n ? n : 1));
    out->seed = malloc(sizeof *out->seed * (n ? n : 1));
    if (!out->tri || !out->bary || !out->seed) {
        hair_roots_free(out);
        return false;
    }
    out->count = n;
    for (uint32_t i = 0; i < n; i++) {
        if (!h->children) {
            out->tri[i] = h->guides.tri[i];
            out->bary[i][0] = h->guides.bary[i][0], out->bary[i][1] = h->guides.bary[i][1];
            out->seed[i] = hhash(i * 0x9e3779b9u + 0x2545f491u);
        } else {
            const HairChild* c = &ch->c[i];
            out->tri[i] = c->tri;
            out->bary[i][0] = hg_unorm16(c->bary, 0), out->bary[i][1] = hg_unorm16(c->bary, 1);
            out->seed[i] = c->seed;
        }
    }
    return true;
}

void hair_runtime_set_guides(HairRuntime* rt, const Hair* h, const Mesh* m, const vec3* rest_pts) {
    if (!rt) return;
    ensure_vnrm(rt, m, rt->vnrm_key); // same key: rebuilt only when the surface's vertex count changed
    guide_table_from(h, m, rt->vnrm, rest_pts, &rt->guides);
    rt->guide_key = 0; // the next frame without the simulation builds it again from the guides
}

// ---------------------------------------------------------------------------
// Strands and instances on the CPU
// ---------------------------------------------------------------------------

int hair_gen_params(const Hair* h, bool render, float* out, int cap) {
    if (cap < HG_PARAMS_HEAD) return 0;
    int n = 0;
    for (int i = 0; i < h->mod_count && HG_PARAMS_HEAD + (n + 1) * HG_MOD_STRIDE <= cap; i++) {
        const HairMod* m = &h->mods[i];
        if (!(render ? m->show_render : m->show_viewport) || m->type >= HMOD_COUNT) continue;
        float* r = out + HG_PARAMS_HEAD + n * HG_MOD_STRIDE;
        r[0] = (float)m->type;
        for (int k = 0; k < HAIR_MOD_PARAMS; k++) r[1 + k] = m->p[k];
        r[7] = 0.0f;
        n++;
    }
    out[0] = (float)n;
    out[1] = (float)(h->rt ? h->rt->guides.count : h->guides.count); // guides past it are skipped
    out[2] = out[3] = 0.0f;
    return HG_PARAMS_HEAD + n * HG_MOD_STRIDE;
}

// The length of a child without guides (a fur from nothing): the guides' average, or 5 cm.
static float straight_length(const HairGuideTable* gt) {
    if (!gt || gt->count == 0) return 0.05f;
    double s = 0.0;
    for (uint32_t c = 0; c < gt->count; c++) s += gt->f[(size_t)c * HAIR_GUIDE_STRIDE + 3];
    return (float)(s / gt->count);
}

typedef struct EvalCtx {
    const Hair* h;
    const Mesh* m;
    const vec3* def;
    const HairChildren* ch;
    const float* guides;
    const float* params;
    int segs;
    uint32_t count;
    float straight;
    vec3* pts;
    float* radius;
    float* mats;
    bool guides_only;
    const HairPsysStrands* ps; // a .blend particle system's strands (ps_idx: the shown ones)
    const uint32_t* ps_idx;
} EvalCtx;

// Deformation of the triangle with vertices v: its root on the deformed surface and the frame axes.
static void def_frame(const EvalCtx* e, const uint32_t v[3], float b1, float b2, vec3* droot, vec3 ax[3]) {
    const vec3* p = e->def ? e->def : e->m->co;
    vec3 a = p[v[0]], b = p[v[1]], c = p[v[2]];
    *droot = v3_add(v3_add(v3_scale(a, 1.0f - b1 - b2), v3_scale(b, b1)), v3_scale(c, b2));
    ax[0] = hg_frame_x(a, b, c);
    ax[2] = hg_frame_z(a, b, c);
    ax[0] = v3_norm(v3_sub(ax[0], v3_scale(ax[2], v3_dot(ax[0], ax[2]))));
    if (v3_dot(ax[0], ax[0]) < 0.5f) ax[0] = hg_perp(ax[2]);
    ax[1] = v3_cross(ax[2], ax[0]);
}

#define EVAL_CHUNK 4096

static void eval_strands(void* arg, int chunk) {
    EvalCtx* e = arg;
    uint32_t i0 = (uint32_t)chunk * EVAL_CHUNK, i1 = i0 + EVAL_CHUNK < e->count ? i0 + EVAL_CHUNK : e->count;
    const float* hg_guides = e->guides;
    const float* hg_params = e->params;
    int np = e->segs + 1;
    for (uint32_t i = i0; i < i1; i++) {
        vec3* out = e->pts + (size_t)i * np;
        if (e->ps) { // Blender's strand, resampled to the segments asked, on its root triangle
            const HairPsysStrands* ps = e->ps;
            uint32_t si = e->ps_idx[i], t = ps->tri[si];
            const vec3* src = ps->pts + (size_t)si * ps->points;
            int last = ps->n[si] - 1;
            float cum[HAIR_MAX_SEGMENTS + 80];
            int span = last >= 1 ? last : 1; // the strand's own points (padded past them)
            for (int j = 0; j < np; j++) {
                float u = (float)j * (float)span / (float)e->segs;
                int a = (int)u;
                if (a >= span) a = span - 1;
                float f = u - (float)a;
                out[j] = v3_add(v3_scale(src[a], 1.0f - f), v3_scale(src[a + 1], f));
                cum[j] = j ? cum[j - 1] + v3_len(v3_sub(out[j], out[j - 1])) : 0.0f;
            }
            if (e->radius) {
                const HairPsys* p = psys_valid(e->h) ? e->h->psys : NULL;
                float total = cum[np - 1];
                for (int j = 0; j < np; j++) {
                    float t = total > 0.0f ? cum[j] / total : 0.0f;
                    e->radius[(size_t)i * np + j] = p ? hair_psys_radius(p, t, j == np - 1)
                                                      : e->h->radius_root + (e->h->radius_tip - e->h->radius_root) * t;
                }
            }
            if (t < e->m->tri_count) {
                uint32_t v[3];
                tri_verts(e->m, t, v);
                vec3 rax[3], dax[3], droot, rroot;
                hair_tri_frame(e->m->co[v[0]], e->m->co[v[1]], e->m->co[v[2]], rax);
                def_frame(e, v, ps->bary[si][0], ps->bary[si][1], &droot, dax);
                float b1 = ps->bary[si][0], b2 = ps->bary[si][1];
                rroot = v3_add(v3_add(v3_scale(e->m->co[v[0]], 1.0f - b1 - b2), v3_scale(e->m->co[v[1]], b1)), v3_scale(e->m->co[v[2]], b2));
                for (int j = 0; j < np; j++) {
                    vec3 d = v3_sub(out[j], rroot);
                    vec3 l = v3(v3_dot(d, rax[0]), v3_dot(d, rax[1]), v3_dot(d, rax[2]));
                    out[j] = v3_add(droot, v3_add(v3_add(v3_scale(dax[0], l.x), v3_scale(dax[1], l.y)), v3_scale(dax[2], l.z)));
                }
            }
            continue;
        }
        if (e->guides_only) { // the guide itself, on its triangle
            const HairGuides* g = &e->h->guides;
            uint32_t t = g->tri[i];
            vec3 root = hg_guide_root(HG_PASS, i);
            if (t >= e->m->tri_count) {
                for (int j = 0; j < np; j++) out[j] = v3_add(root, hg_guide_at(HG_PASS, i, (float)j / (float)e->segs));
            } else {
                uint32_t v[3];
                tri_verts(e->m, t, v);
                vec3 rax[3], dax[3], droot;
                hair_tri_frame(e->m->co[v[0]], e->m->co[v[1]], e->m->co[v[2]], rax);
                def_frame(e, v, g->bary[i][0], g->bary[i][1], &droot, dax);
                for (int j = 0; j < np; j++) {
                    vec3 p = hg_guide_at(HG_PASS, i, (float)j / (float)e->segs);
                    vec3 l = v3(v3_dot(p, rax[0]), v3_dot(p, rax[1]), v3_dot(p, rax[2]));
                    out[j] = v3_add(droot, v3_add(v3_add(v3_scale(dax[0], l.x), v3_scale(dax[1], l.y)), v3_scale(dax[2], l.z)));
                }
            }
        } else {
            ChildIn c = child_unpack(&e->ch->c[i], e->m->co);
            vec3 dax[3], droot;
            def_frame(e, c.v, c.b1, c.b2, &droot, dax);
            HgPrep pr = hg_child_prepare(HG_PASS, c.c, e->straight);
            for (int j = 0; j < np; j++) {
                float t = (float)j / (float)e->segs;
                vec3 p = hg_child_point_p(HG_PASS, c.c, pr, t, e->straight);
                out[j] = hg_deform(p, c.qv, c.qw, dax[0], dax[1], dax[2], droot);
            }
        }
        if (e->radius)
            for (int j = 0; j < np; j++) {
                float t = (float)j / (float)e->segs;
                e->radius[(size_t)i * np + j] = e->h->radius_root + (e->h->radius_tip - e->h->radius_root) * t;
            }
    }
}

uint32_t hair_eval_strands(const Hair* h, const Mesh* rest, const vec3* def, int segments, bool viewport, bool render,
                           vec3** pts, float** radius) {
    *pts = NULL;
    if (radius) *radius = NULL;
    if (h->kind != HAIR_STRANDS || !rest || !h->rt) return 0;
    HairRuntime* rt = h->rt;
    segments = segments < 1 ? 1 : (segments > HAIR_MAX_SEGMENTS ? HAIR_MAX_SEGMENTS : segments);
    EvalCtx e;
    memset(&e, 0, sizeof e);
    e.h = h;
    e.m = rest;
    e.def = def;
    e.ch = &rt->children;
    e.guides = rt->guides.f;
    e.segs = segments;
    float params[HAIR_PARAMS_CAP];
    hair_gen_params(h, render, params, HAIR_PARAMS_CAP);
    e.params = params;
    e.straight = straight_length(&rt->guides);
    e.guides_only = !h->children;
    uint32_t* ps_idx = NULL;
    if (hair_psys_active(h)) {
        e.ps = psys_strands(h, rest, render && !viewport);
        if (!e.ps) return 0;
        ps_idx = malloc(sizeof *ps_idx * (e.ps->count + 1));
        if (!ps_idx) return 0;
        e.count = psys_pick(e.ps, viewport ? hair_strand_cap(h) : 0, ps_idx);
        e.ps_idx = ps_idx;
        e.guides_only = false;
        if (!e.count) {
            free(ps_idx);
            return 0;
        }
        if (!e.guides) e.guides = params;
    } else if (e.guides_only) {
        if (rt->guides.count != h->guides.count) return 0;
        e.count = h->guides.count;
    } else {
        e.count = rt->children.count;
        if (viewport && h->display_fraction < 1.0f) e.count = (uint32_t)((double)e.count * fmax(h->display_fraction, 0.0));
        uint32_t cap = viewport ? hair_strand_cap(h) : 0;
        if (cap && e.count > cap) e.count = cap;
    }
    if (!e.count || (!e.guides && (e.guides_only || rt->guides.count))) return 0;
    if (!e.guides) e.guides = params; // no guides: never read
    size_t np = (size_t)e.count * (segments + 1);
    e.pts = malloc(sizeof *e.pts * np);
    e.radius = radius ? malloc(sizeof *e.radius * np) : NULL;
    if (!e.pts || (radius && !e.radius)) {
        free(e.pts);
        free(e.radius);
        free(ps_idx);
        return 0;
    }
    tl_parallel_for((int)((e.count + EVAL_CHUNK - 1) / EVAL_CHUNK), eval_strands, &e);
    free(ps_idx);
    *pts = e.pts;
    if (radius) *radius = e.radius;
    return e.count;
}

static void eval_instances(void* arg, int chunk) {
    EvalCtx* e = arg;
    uint32_t i0 = (uint32_t)chunk * EVAL_CHUNK, i1 = i0 + EVAL_CHUNK < e->count ? i0 + EVAL_CHUNK : e->count;
    const Hair* h = e->h;
    for (uint32_t i = i0; i < i1; i++) {
        ChildIn c = child_unpack(&e->ch->c[i], e->m->co);
        vec3 dax[3], droot;
        def_frame(e, c.v, c.b1, c.b2, &droot, dax);
        vec3 dn = hg_deform(c.c.nrm, c.qv, c.qw, dax[0], dax[1], dax[2], v3_zero());
        vec3 z = hg_inst_z(v3_norm(dn), c.c.seed, h->inst_rot_random, h->inst_align ? 1 : 0);
        vec3 x = hg_inst_x(z, h->inst_align ? dax[0] : v3(1, 0, 0), c.c.seed, h->inst_spin ? 1 : 0);
        vec3 y = v3_cross(z, x);
        float s = hg_inst_scale(c.c.seed, h->inst_scale, h->inst_scale_random);
        float* m = e->mats + (size_t)i * 12; // rows of [X Y Z | T]
        vec3 cx = v3_scale(x, s), cy = v3_scale(y, s), cz = v3_scale(z, s);
        m[0] = cx.x, m[1] = cy.x, m[2] = cz.x, m[3] = droot.x;
        m[4] = cx.y, m[5] = cy.y, m[6] = cz.y, m[7] = droot.y;
        m[8] = cx.z, m[9] = cy.z, m[10] = cz.z, m[11] = droot.z;
    }
}

uint32_t hair_eval_instances(const Hair* h, const Mesh* rest, const vec3* def, bool viewport, float** mats,
                             uint32_t obj_start[HAIR_MAX_INSTANCE_OBJECTS + 1]) {
    *mats = NULL;
    if (h->kind != HAIR_INSTANCES || !rest || !h->rt || !h->rt->children.count) return 0;
    EvalCtx e;
    memset(&e, 0, sizeof e);
    e.h = h;
    e.m = rest;
    e.def = def;
    e.ch = &h->rt->children;
    e.count = e.ch->count;
    e.mats = malloc(sizeof *e.mats * 12 * e.count);
    if (!e.mats) return 0;
    tl_parallel_for((int)((e.count + EVAL_CHUNK - 1) / EVAL_CHUNK), eval_instances, &e);
    // The display fraction keeps the first ones of each object's group
    for (int k = 0; k <= HAIR_MAX_INSTANCE_OBJECTS; k++) obj_start[k] = e.ch->obj_start[k];
    (void)viewport;
    *mats = e.mats;
    return e.count;
}

// ---------------------------------------------------------------------------
// Presets
// ---------------------------------------------------------------------------

const char* hair_preset_name(int preset) {
    static const char* names[HAIR_PRESET_COUNT] = { N_("Hair vazio"), N_("Pelagem"), N_("Cabelo longo"),
                                                    N_("Espalhar objetos") };
    return preset >= 0 && preset < HAIR_PRESET_COUNT ? names[preset] : "?";
}

int hair_grow_guides(Hair* h, const Mesh* m, int n, float length, int points, float min_up, float droop, uint32_t seed) {
    if (!m || m->tri_count == 0 || n <= 0) return 0;
    points = points < 2 ? 2 : (points > HAIR_MAX_GUIDE_POINTS ? HAIR_MAX_GUIDE_POINTS : points);
    vec3* vn = NULL;
    if (!vertex_normals(m, &vn)) return 0;
    // Area CDF over the faces that face up enough
    float* cdf = malloc(sizeof *cdf * ((size_t)m->tri_count + 1));
    if (!cdf) {
        free(vn);
        return 0;
    }
    double acc = 0.0;
    cdf[0] = 0.0f;
    for (uint32_t t = 0; t < m->tri_count; t++) {
        uint32_t v[3];
        tri_verts(m, t, v);
        vec3 c = v3_cross(v3_sub(m->co[v[1]], m->co[v[0]]), v3_sub(m->co[v[2]], m->co[v[0]]));
        float a = 0.5f * v3_len(c);
        if (min_up > -1.0f && (a <= 0.0f || c.z / (2.0f * a) < min_up)) a = 0.0f;
        acc += a;
        cdf[t + 1] = (float)acc;
    }
    int added = 0;
    vec3 buf[HAIR_MAX_GUIDE_POINTS];
    for (int i = 0; i < n && acc > 0.0; i++) {
        uint32_t s = hhash(seed + (uint32_t)i * 0x9e3779b9u + 0x632be5abu);
        float r0 = hrand(s, 1) * (float)acc;
        uint32_t lo = 0, hi = m->tri_count;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            if (cdf[mid + 1] <= r0) lo = mid + 1;
            else hi = mid;
        }
        uint32_t t = lo < m->tri_count ? lo : m->tri_count - 1;
        float sq = sqrtf(hrand(s, 2)), r2 = hrand(s, 3);
        float bary[2] = { sq * (1.0f - r2), sq * r2 }, uv[2];
        vec3 root = hair_surface_point(m, t, bary, NULL, uv);
        vec3 nrm = interp_normal(m, vn, t, bary[0], bary[1]);
        // Grows along the normal, bending down (gravity) by `droot`: a parabola in the plane of the normal and -Z
        vec3 down = v3(0, 0, -1);
        float seg = length / (float)(points - 1);
        vec3 p = root, dir = nrm;
        if (droop > 0.0f) { // a random lean, so the hair on faces that look straight up also falls somewhere
            vec3 t = hg_perp(nrm), b = v3_cross(nrm, t);
            float a = hrand(s, 5) * 6.2831853f;
            dir = v3_norm(v3_add(nrm, v3_scale(v3_add(v3_scale(t, cosf(a)), v3_scale(b, sinf(a))), 0.25f)));
        }
        buf[0] = root;
        for (int k = 1; k < points; k++) {
            float f = (float)k / (float)(points - 1);
            dir = v3_norm(v3_add(dir, v3_scale(down, droop * f * 0.5f)));
            p = v3_add(p, v3_scale(dir, seg));
            buf[k] = p;
        }
        if (guides_add(&h->guides, buf, (uint32_t)points, t, bary, uv) >= 0) added++;
    }
    free(cdf);
    free(vn);
    if (added) hair_changed(h);
    return added;
}

void hair_build_preset(Hair* h, const Mesh* m, int preset) {
    switch (preset) {
    case HAIR_PRESET_FUR: { // short dense fur: a guide per ~4 cm^2 area-ish, 5 cm long
        float area = 0.0f;
        for (uint32_t t = 0; m && t < m->tri_count; t++) {
            uint32_t v[3];
            tri_verts(m, t, v);
            area += 0.5f * v3_len(v3_cross(v3_sub(m->co[v[1]], m->co[v[0]]), v3_sub(m->co[v[2]], m->co[v[0]])));
        }
        int guides = (int)clampf(area * 400.0f, 50.0f, 2000.0f);
        hair_grow_guides(h, m, guides, 0.05f, 6, -1.0f, 0.3f, 7u);
        h->dist_mode = HAIR_DIST_DENSITY;
        h->density = 20000.0f;
        h->radius_root = 0.0015f;
        h->color[0] = 0.55f, h->color[1] = 0.42f, h->color[2] = 0.3f;
        hair_add_mod(h, HMOD_LENGTH)->p[1] = 0.3f;
        hair_add_mod(h, HMOD_CLUMP)->p[0] = 0.3f;
        hair_add_mod(h, HMOD_FRIZZ)->p[0] = 0.004f;
        break;
    }
    case HAIR_PRESET_LONG: { // long hair falling from the faces that look up
        hair_grow_guides(h, m, 300, 0.6f, 16, 0.2f, 2.2f, 11u);
        h->dist_mode = HAIR_DIST_COUNT;
        h->count = 100000;
        h->radius_root = 0.0008f;
        h->color[0] = 0.25f, h->color[1] = 0.15f, h->color[2] = 0.08f;
        hair_add_mod(h, HMOD_CLUMP)->p[0] = 0.6f;
        hair_add_mod(h, HMOD_NOISE)->p[0] = 0.01f;
        hair_add_mod(h, HMOD_TRIM)->p[0] = 0.15f;
        break;
    }
    case HAIR_PRESET_SCATTER:
        h->kind = HAIR_INSTANCES;
        h->dist_mode = HAIR_DIST_COUNT;
        h->count = 200;
        h->min_dist = 0.0f;
        h->inst_scale = 0.1f;
        h->inst_scale_random = 0.5f;
        h->inst_rot_random = TL_DEG2RAD(10.0f);
        break;
    default: break;
    }
    hair_changed(h);
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------

static void write_name(FILE* f, const char* tag, const char* name) { fprintf(f, "%s %s\n", tag, name); }

void hair_write_text(FILE* f, const Hair* h) {
    const HairGuides* g = &h->guides;
    fprintf(f, "hr %d %d %d %.9g %.9g %d %d %.9g %.9g %d %d %.9g %d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d %d %d %u %u\n",
            h->kind, h->dist_mode, h->count, h->density, h->min_dist, h->seed, h->density_invert ? 1 : 0, h->radius_root,
            h->radius_tip, h->segments_view, h->segments_render, h->display_fraction, h->show_guides ? 1 : 0,
            h->children ? 1 : 0, h->lod ? 1 : 0, h->color[0], h->color[1], h->color[2], h->inst_scale, h->inst_scale_random,
            h->inst_rot_random, h->inst_align ? 1 : 0, h->inst_spin ? 1 : 0, h->inst_count, h->mod_count, h->mod_active,
            g->count, g->pt_count);
    write_name(f, "hsurf", h->surface);
    write_name(f, "hdgroup", h->density_group);
    write_name(f, "hdimage", h->density_image);
    const HairDynamics* d = &h->dyn;
    fprintf(f, "hdyn %d %.9g %.9g %.9g %d %d %s\n", d->on ? 1 : 0, d->stiffness, d->damping, d->gravity, d->iterations,
            d->substeps, d->solver);
    fprintf(f, "hdyn2 %.9g %.9g %.9g %d %.9g\n", d->bend, d->inertia, d->stretch, d->collide_surface ? 1 : 0, d->collide_distance);
    fprintf(f, "hmat %d\n", (int)h->mat_mode);
    // v59: the realistic solver's settings and the bake
    fprintf(f, "hdyn3 %.9g %.9g %.9g %.9g %.9g %d %d %d\n", d->tip_stiffness, d->friction, d->volume, d->surface_friction,
            d->air, d->gpu ? 1 : 0, d->bake_disk ? 1 : 0, d->baked ? 1 : 0);
    if (d->bake_dir[0]) fprintf(f, "hbake %s\n", d->bake_dir);
    for (int i = 0; i < h->inst_count; i++) write_name(f, "hio", h->inst_objects[i]);
    for (int i = 0; i < h->mod_count; i++) {
        const HairMod* m = &h->mods[i];
        fprintf(f, "hm %d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %s\n", m->type, m->show_viewport ? 1 : 0,
                m->show_render ? 1 : 0, m->p[0], m->p[1], m->p[2], m->p[3], m->p[4], m->p[5], m->name);
    }
    for (uint32_t c = 0; c < g->count; c++) {
        uint32_t a = g->start[c], n = g->start[c + 1] - a;
        fprintf(f, "hg %u %d %.9g %.9g %.9g %.9g %.9g", n, g->tri[c] == UINT32_MAX ? -1 : (int)g->tri[c], g->bary[c][0],
                g->bary[c][1], g->uv[c][0], g->uv[c][1], g->sel[c]);
        for (uint32_t i = 0; i < n; i++) fprintf(f, " %.9g %.9g %.9g", g->pts[a + i].x, g->pts[a + i].y, g->pts[a + i].z);
        fputc('\n', f);
    }
    if (h->psys) hair_psys_write_text(f, h->psys); // v95: a .blend particle system (optional)
    if (h->bnodes) hair_bnodes_write_text(f, h->bnodes); // v95: a .blend hair node group (optional)
}

static char* read_long_line(FILE* f, char** buf, size_t* cap) {
    size_t n = 0;
    if (!*buf) {
        *cap = 4096;
        *buf = malloc(*cap);
        if (!*buf) return NULL;
    }
    for (;;) {
        if (!fgets(*buf + n, (int)(*cap - n), f)) {
            if (n == 0) return NULL;
            break;
        }
        n += strlen(*buf + n);
        if (n && (*buf)[n - 1] == '\n') break;
        if (n + 1 >= *cap) {
            char* nb = realloc(*buf, *cap * 2);
            if (!nb) return NULL;
            *buf = nb;
            *cap *= 2;
        }
    }
    while (n && ((*buf)[n - 1] == '\n' || (*buf)[n - 1] == '\r')) (*buf)[--n] = '\0';
    return *buf;
}

static void read_tag(const char* line, const char* tag, char* out, size_t cap) {
    size_t t = strlen(tag);
    const char* v = strncmp(line, tag, t) == 0 ? line + t : "";
    if (*v == ' ') v++;
    snprintf(out, cap, "%s", v);
}

bool hair_read_text(FILE* f, Hair* h) {
    hair_reset(h);
    char* line = NULL;
    size_t cap = 0;
    bool ok = false;
    int kind, dm, inv, sg, ch, lod, al, sp, ni, nm, ma;
    unsigned gc, pc;
    if (!read_long_line(f, &line, &cap) ||
        sscanf(line, "hr %d %d %d %f %f %d %d %f %f %d %d %f %d %d %d %f %f %f %f %f %f %d %d %d %d %d %u %u", &kind, &dm,
               &h->count, &h->density, &h->min_dist, &h->seed, &inv, &h->radius_root, &h->radius_tip, &h->segments_view,
               &h->segments_render, &h->display_fraction, &sg, &ch, &lod, &h->color[0], &h->color[1], &h->color[2],
               &h->inst_scale, &h->inst_scale_random, &h->inst_rot_random, &al, &sp, &ni, &nm, &ma, &gc, &pc) != 28)
        goto done;
    if (kind < 0 || kind > HAIR_INSTANCES || ni < 0 || ni > HAIR_MAX_INSTANCE_OBJECTS || nm < 0 || nm > HAIR_MAX_MODS ||
        gc > 50000000u || pc > 500000000u)
        goto done;
    h->kind = (uint8_t)kind, h->dist_mode = (uint8_t)(dm == HAIR_DIST_DENSITY ? dm : HAIR_DIST_COUNT);
    h->density_invert = inv != 0, h->show_guides = sg != 0, h->children = ch != 0, h->lod = lod != 0;
    h->inst_align = al != 0, h->inst_spin = sp != 0;
    h->segments_view = h->segments_view < 1 ? 1 : (h->segments_view > HAIR_MAX_SEGMENTS ? HAIR_MAX_SEGMENTS : h->segments_view);
    h->segments_render = h->segments_render < 1 ? 1 : (h->segments_render > HAIR_MAX_SEGMENTS ? HAIR_MAX_SEGMENTS : h->segments_render);
    if (!read_long_line(f, &line, &cap) || strncmp(line, "hsurf", 5) != 0) goto done;
    read_tag(line, "hsurf", h->surface, sizeof h->surface);
    if (!read_long_line(f, &line, &cap) || strncmp(line, "hdgroup", 7) != 0) goto done;
    read_tag(line, "hdgroup", h->density_group, sizeof h->density_group);
    if (!read_long_line(f, &line, &cap) || strncmp(line, "hdimage", 7) != 0) goto done;
    read_tag(line, "hdimage", h->density_image, sizeof h->density_image);
    int don, dit, dss, used = 0;
    if (!read_long_line(f, &line, &cap) ||
        sscanf(line, "hdyn %d %f %f %f %d %d %n", &don, &h->dyn.stiffness, &h->dyn.damping, &h->dyn.gravity, &dit, &dss, &used) < 6)
        goto done;
    h->dyn.on = don != 0, h->dyn.iterations = dit, h->dyn.substeps = dss;
    snprintf(h->dyn.solver, sizeof h->dyn.solver, "%s", used ? line + used : "spring");
    // v41: the strand solver's settings and the material mode (optional lines; older files: the defaults, own material)
    for (int opt = 0; opt < 4; opt++) { // v59: hdyn3 and hbake
        long pos = ftell(f);
        int cs = 0, mm = 0, gp = 1, bd = 0, bk = 0;
        if (!read_long_line(f, &line, &cap)) goto done;
        if (sscanf(line, "hdyn2 %f %f %f %d %f", &h->dyn.bend, &h->dyn.inertia, &h->dyn.stretch, &cs, &h->dyn.collide_distance) == 5)
            h->dyn.collide_surface = cs != 0;
        else if (sscanf(line, "hdyn3 %f %f %f %f %f %d %d %d", &h->dyn.tip_stiffness, &h->dyn.friction, &h->dyn.volume,
                        &h->dyn.surface_friction, &h->dyn.air, &gp, &bd, &bk) == 8)
            h->dyn.gpu = gp != 0, h->dyn.bake_disk = bd != 0, h->dyn.baked = bk != 0;
        else if (strncmp(line, "hbake ", 6) == 0)
            read_tag(line, "hbake", h->dyn.bake_dir, sizeof h->dyn.bake_dir);
        else if (sscanf(line, "hmat %d", &mm) == 1)
            h->mat_mode = (uint8_t)(mm >= HAIR_MAT_OWN && mm <= HAIR_MAT_SURFACE_COLOR ? mm : HAIR_MAT_OWN);
        else
            fseek(f, pos, SEEK_SET);
    }
    for (int i = 0; i < ni; i++) {
        if (!read_long_line(f, &line, &cap) || strncmp(line, "hio", 3) != 0) goto done;
        read_tag(line, "hio", h->inst_objects[i], sizeof h->inst_objects[i]);
    }
    h->inst_count = ni;
    for (int i = 0; i < nm; i++) {
        HairMod* m = &h->mods[i];
        int ty, vp, rd, n = 0;
        if (!read_long_line(f, &line, &cap) ||
            sscanf(line, "hm %d %d %d %f %f %f %f %f %f %n", &ty, &vp, &rd, &m->p[0], &m->p[1], &m->p[2], &m->p[3], &m->p[4],
                   &m->p[5], &n) < 9 ||
            ty < 0 || ty >= HMOD_COUNT)
            goto done;
        m->type = (uint8_t)ty, m->show_viewport = vp != 0, m->show_render = rd != 0;
        snprintf(m->name, sizeof m->name, "%s", n ? line + n : mod_base_name(ty));
    }
    h->mod_count = nm;
    h->mod_active = ma < nm ? ma : nm - 1;
    if (!guides_reserve(&h->guides, gc, pc)) goto done;
    for (unsigned c = 0; c < gc; c++) {
        unsigned n;
        int tri, used2 = 0;
        float bary[2], uv[2], sel;
        if (!read_long_line(f, &line, &cap) ||
            sscanf(line, "hg %u %d %f %f %f %f %f%n", &n, &tri, &bary[0], &bary[1], &uv[0], &uv[1], &sel, &used2) != 7 ||
            n < 2 || n > HAIR_MAX_GUIDE_POINTS)
            goto done;
        vec3 pts[HAIR_MAX_GUIDE_POINTS];
        char* p = line + used2;
        for (unsigned i = 0; i < n; i++) {
            char* e;
            pts[i].x = strtof(p, &e);
            if (e == p) goto done;
            p = e;
            pts[i].y = strtof(p, &e);
            if (e == p) goto done;
            p = e;
            pts[i].z = strtof(p, &e);
            if (e == p) goto done;
            p = e;
        }
        int ci = guides_add(&h->guides, pts, n, tri < 0 ? UINT32_MAX : (uint32_t)tri, bary, uv);
        if (ci < 0) goto done;
        h->guides.sel[ci] = sel;
    }
    { // v95: a .blend particle system after the guides (optional)
        long pos = ftell(f);
        if (read_long_line(f, &line, &cap) && strncmp(line, "hpsys ", 6) == 0) h->psys = hair_psys_read_text(f, line);
        else fseek(f, pos, SEEK_SET);
        pos = ftell(f);
        if (read_long_line(f, &line, &cap) && strncmp(line, "hbnodes ", 8) == 0) h->bnodes = hair_bnodes_read_text(line);
        else fseek(f, pos, SEEK_SET);
    }
    ok = true;
done:
    free(line);
    h->revision++;
    return ok;
}

// ---------------------------------------------------------------------------
// Objects renamed
// ---------------------------------------------------------------------------

void hair_objects_renamed(Scene* s, const char* old_name, const char* new_name) {
    for (int i = 0; i < s->hair_cap; i++) {
        Hair* h = &s->hairs[i];
        if (!h->used) continue;
        if (strcmp(h->surface, old_name) == 0) snprintf(h->surface, sizeof h->surface, "%s", new_name);
        for (int k = 0; k < h->inst_count; k++)
            if (strcmp(h->inst_objects[k], old_name) == 0) {
                snprintf(h->inst_objects[k], sizeof h->inst_objects[k], "%s", new_name);
                h->revision++;
            }
    }
}

// ---------------------------------------------------------------------------
// Guides on the deformed surface
// ---------------------------------------------------------------------------

typedef struct MapJob {
    const Hair* h;
    const Mesh* rest;
    const vec3* def;
    const vec3* in;
    vec3* out;
    bool to_rest;
} MapJob;

static void map_guide(void* arg, int c) {
    MapJob* j = arg;
    const HairGuides* g = &j->h->guides;
    uint32_t a = g->start[c], b = g->start[c + 1], t = g->tri[c];
    if (t >= j->rest->tri_count || !j->def) {
        memcpy(j->out + a, j->in + a, sizeof *j->out * (b - a));
        return;
    }
    uint32_t v[3];
    tri_verts(j->rest, t, v);
    vec3 rax[3], dax[3];
    hair_tri_frame(j->rest->co[v[0]], j->rest->co[v[1]], j->rest->co[v[2]], rax);
    hair_tri_frame(j->def[v[0]], j->def[v[1]], j->def[v[2]], dax);
    float b1 = g->bary[c][0], b2 = g->bary[c][1], b0 = 1.0f - b1 - b2;
    vec3 rroot = v3_add(v3_add(v3_scale(j->rest->co[v[0]], b0), v3_scale(j->rest->co[v[1]], b1)), v3_scale(j->rest->co[v[2]], b2));
    vec3 droot = v3_add(v3_add(v3_scale(j->def[v[0]], b0), v3_scale(j->def[v[1]], b1)), v3_scale(j->def[v[2]], b2));
    const vec3 *from = j->to_rest ? dax : rax, *to = j->to_rest ? rax : dax;
    vec3 ofrom = j->to_rest ? droot : rroot, oto = j->to_rest ? rroot : droot;
    // the root of the guide stays where it is relative to its attachment point
    for (uint32_t i = a; i < b; i++) {
        vec3 p = v3_sub(j->in[i], ofrom);
        vec3 l = v3(v3_dot(p, from[0]), v3_dot(p, from[1]), v3_dot(p, from[2]));
        j->out[i] = v3_add(oto, v3_add(v3_add(v3_scale(to[0], l.x), v3_scale(to[1], l.y)), v3_scale(to[2], l.z)));
    }
}

// Guides in blocks of 128 (a pool task per guide cost more than the work: hundreds of guides took milliseconds), and
// a few blocks straight on this thread.
#define MAP_BLOCK 128
static void map_block(void* arg, int b) {
    MapJob* j = arg;
    int n = (int)j->h->guides.count;
    for (int c = b * MAP_BLOCK, e = c + MAP_BLOCK < n ? c + MAP_BLOCK : n; c < e; c++) map_guide(arg, c);
}

void hair_guides_map(const Hair* h, const Mesh* rest, const vec3* def, const vec3* in, vec3* out, bool to_rest) {
    MapJob j = { h, rest, def, in, out, to_rest };
    if (!rest) {
        memcpy(out, in, sizeof *out * h->guides.pt_count);
        return;
    }
    int blocks = (int)((h->guides.count + MAP_BLOCK - 1) / MAP_BLOCK);
    if (blocks <= 2) {
        for (int b = 0; b < blocks; b++) map_block(&j, b);
    } else {
        tl_parallel_for(blocks, map_block, &j);
    }
}

void hair_tri_vertices(const Mesh* m, uint32_t t, uint32_t v[3]) { tri_verts(m, t, v); }

// A rotation matrix's quaternion (x y z w), its columns the unit axes.
static void axes_quat(const vec3 ax[3], float q[4]) {
    mat4 m = mat4_identity();
    for (int c = 0; c < 3; c++) {
        m.m[c * 4 + 0] = ((const float*)&ax[c])[0];
        m.m[c * 4 + 1] = ((const float*)&ax[c])[1];
        m.m[c * 4 + 2] = ((const float*)&ax[c])[2];
    }
    float w[4]; // w x y z
    quat_from_mat4(m, w);
    q[0] = w[1], q[1] = w[2], q[2] = w[3], q[3] = w[0];
}

void hair_guide_frames(const Hair* h, const Mesh* rest, const vec3* def, mat4 world, float* q) {
    const HairGuides* g = &h->guides;
    for (uint32_t c = 0; c < g->count; c++) {
        vec3 ax[3] = { v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1) };
        uint32_t t = g->tri[c];
        if (rest && t < rest->tri_count) {
            uint32_t v[3];
            tri_verts(rest, t, v);
            const vec3* p = def ? def : rest->co;
            hair_tri_frame(p[v[0]], p[v[1]], p[v[2]], ax);
        }
        // to world: the axes turned (and scaled) by the matrix, made orthonormal again
        vec3 x = v3_norm(mat4_mul_dir(world, ax[0])), z = mat4_mul_dir(world, ax[2]);
        z = v3_norm(v3_sub(z, v3_scale(x, v3_dot(z, x))));
        if (v3_dot(z, z) < 0.5f) z = v3_norm(mat4_mul_dir(world, ax[2]));
        vec3 w[3] = { x, v3_cross(z, x), z };
        axes_quat(w, q + 4 * c);
    }
}

void hair_hold_children(Hair* h, bool hold) {
    if (h->rt) h->rt->hold = hold;
}
