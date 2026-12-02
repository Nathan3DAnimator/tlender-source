// Sculpt tools (see sculpt.h): mask operations, face sets (ZBrush's polygroups), visibility, Mesh Filter, the box /
// lasso gestures (mask, hide, face set, Trim with the exact Boolean, Line Project) and Expand.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mesh_topo.h"
#include "mod_mesh.h"
#include "mod_ops.h"
#include "modifier.h"
#include "platform.h"
#include "sculpt.h"
#include "sculpt_intern.h"

#define MAX_NB 64

typedef struct VJob {
    SculptSession* ss;
    float* a;
    float* b;
    int op;
    float k;
    int32_t fset;
    uint32_t count;
} VJob;

static void run_chunks(int n, void (*fn)(void*, int), void* arg) {
    if (n > 1) tl_parallel_for(n, fn, arg);
    else if (n == 1) fn(arg, 0);
}

static int vchunks(const SculptSession* ss) { return (int)((ss->m->vert_count + SCULPT_PAR_CHUNK - 1) / SCULPT_PAR_CHUNK); }

static void mark_redraw_all(SculptSession* ss) {
    sculpt_mark_all(ss, SNF_REDRAW);
    if (ss->m->sd) ss->m->sd->revision++;
}

static void mark_rebuild_all(SculptSession* ss) {
    sculpt_fset_boundaries(ss);
    sculpt_mark_all(ss, SNF_REBUILD | SNF_REDRAW);
    if (ss->m->sd) ss->m->sd->revision++;
}

// ---------------------------------------------------------------------------------------------------------------
// Mask
// ---------------------------------------------------------------------------------------------------------------

static float nb_mask(const SculptSession* ss, const float* m, uint32_t v, int how) {
    uint32_t nb[MAX_NB];
    uint32_t n = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
    float r = m[v], s = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        float x = m[nb[i]];
        if (how == 1) r = x > r ? x : r;
        else if (how == 2) r = x < r ? x : r;
        s += x;
    }
    if (how == 0) return n ? s / (float)n : m[v];
    return r;
}

static void mask_chunk(void* arg, int c) {
    VJob* j = arg;
    SculptSession* ss = j->ss;
    uint32_t nv = ss->m->vert_count;
    uint32_t a = (uint32_t)c * SCULPT_PAR_CHUNK, b = a + SCULPT_PAR_CHUNK < nv ? a + SCULPT_PAR_CHUNK : nv;
    const float* m = j->a;
    float* out = j->b;
    for (uint32_t v = a; v < b; v++) {
        if (ss->vflag[v] & SVF_HIDDEN) {
            out[v] = m[v];
            continue;
        }
        float x = m[v];
        switch (j->op) {
        case SMASK_CLEAR: x = 0.0f; break;
        case SMASK_FILL: x = 1.0f; break;
        case SMASK_INVERT: x = 1.0f - x; break;
        case SMASK_SMOOTH: x = nb_mask(ss, m, v, 0); break;
        case SMASK_SHARPEN: {
            float avg = nb_mask(ss, m, v, 0);
            x = clampf(x + (x - avg) * 2.0f + (x > 0.5f ? 0.05f : -0.05f), 0.0f, 1.0f);
            break;
        }
        case SMASK_GROW: x = nb_mask(ss, m, v, 1); break;
        case SMASK_SHRINK: x = nb_mask(ss, m, v, 2); break;
        case SMASK_CONTRAST_UP:
        case SMASK_CONTRAST_DOWN: { // Blender's mask filter contrast: gain 1 / (1 - c), offset -gain c / 2
            float cst = j->op == SMASK_CONTRAST_UP ? 0.1f : -0.1f;
            float gain = 1.0f / (1.0f - cst), off = gain * (-cst * 0.5f);
            x = clampf(gain * x + off, 0.0f, 1.0f);
            break;
        }
        case SMASK_FROM_CAVITY: {
            uint32_t nb[MAX_NB];
            uint32_t n = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
            vec3 avg = v3(0, 0, 0);
            float len = 0.0f;
            for (uint32_t i = 0; i < n; i++) {
                avg = v3_add(avg, ss->m->co[nb[i]]);
                len += v3_len(v3_sub(ss->m->co[nb[i]], ss->m->co[v]));
            }
            float cv = 0.0f;
            if (n && len > 0.0f) cv = v3_dot(v3_sub(v3_scale(avg, 1.0f / (float)n), ss->m->co[v]), ss->vnor[v]) / (len / (float)n);
            x = clampf(cv * 4.0f + 0.5f, 0.0f, 1.0f);
            break;
        }
        case SMASK_FROM_FSET: x = sculpt_vert_fset(ss, v) == j->fset ? 1.0f : 0.0f; break;
        case SMASK_RANDOM_PER_FSET: {
            int32_t f = sculpt_vert_fset(ss, v);
            x = (float)(sculpt_hash((uint32_t)f * 2654435761u) & 0xffff) / 65535.0f;
            break;
        }
        default: break;
        }
        out[v] = x;
    }
}

uint32_t sculpt_mask_op(SculptSession* ss, int op, int fset) {
    if (!ss) return 0;
    Mesh* m = ss->m;
    float* mask = sculpt_mask_ensure(m);
    if (!mask) return 0;
    float* out = malloc(sizeof(float) * (m->vert_count ? m->vert_count : 1));
    if (!out) return 0;
    VJob j = { ss, mask, out, op, 0.0f, fset, 0 };
    run_chunks(vchunks(ss), mask_chunk, &j);
    uint32_t changed = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) changed += out[v] != mask[v];
    memcpy(mask, out, sizeof(float) * m->vert_count);
    free(out);
    if (changed) mark_redraw_all(ss);
    return changed;
}

// ---------------------------------------------------------------------------------------------------------------
// Face sets
// ---------------------------------------------------------------------------------------------------------------

int sculpt_fset_next_id(const SculptSession* ss) {
    const int32_t* fs = sculpt_fsets(ss->m);
    int mx = 1;
    for (uint32_t f = 0; fs && f < ss->m->face_count; f++)
        if (fs[f] > mx) mx = fs[f];
    return mx + 1;
}

uint32_t sculpt_fset_init_all(SculptSession* ss) {
    int32_t* fs = sculpt_fsets_ensure(ss->m);
    if (!fs) return 0;
    uint32_t n = 0;
    for (uint32_t f = 0; f < ss->m->face_count; f++)
        if (fs[f] != 1) fs[f] = 1, n++;
    if (n) mark_rebuild_all(ss);
    return n;
}

uint32_t sculpt_fset_randomize_colors(SculptSession* ss) {
    MeshSculptData* sd = sculpt_data_get(ss->m);
    if (!sd) return 0;
    sd->fset_seed = (int)(sculpt_hash((uint32_t)sd->fset_seed + 1u) & 0x7fffffff);
    mark_rebuild_all(ss);
    return 1;
}

// The face's vertices pass the test (all of them)
static bool face_all(const Mesh* m, uint32_t f, bool (*test)(const Mesh*, uint32_t, const void*), const void* u) {
    for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++)
        if (!test(m, m->loops[l], u)) return false;
    return true;
}

static bool t_masked(const Mesh* m, uint32_t v, const void* u) {
    (void)u;
    const float* mask = sculpt_mask(m);
    return mask && mask[v] > 0.5f;
}
static bool t_selected(const Mesh* m, uint32_t v, const void* u) {
    (void)u;
    return m->vsel && m->vsel[v];
}

// Union-find over the faces across the edges that `pass` lets through
typedef struct FaceFlood {
    uint32_t* parent;
} FaceFlood;

static uint32_t uf_find(uint32_t* p, uint32_t x) {
    while (p[x] != x) {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}

static void uf_union(uint32_t* p, uint32_t a, uint32_t b) {
    a = uf_find(p, a);
    b = uf_find(p, b);
    if (a == b) return;
    if (a < b) p[b] = a;
    else p[a] = b;
}

typedef bool (*EdgePass)(const Mesh* m, const EdgeFaces* t, uint32_t e, uint32_t f0, uint32_t f1, const vec3* fn, float cosang);

static bool pass_any(const Mesh* m, const EdgeFaces* t, uint32_t e, uint32_t f0, uint32_t f1, const vec3* fn, float c) {
    (void)m, (void)t, (void)e, (void)f0, (void)f1, (void)fn, (void)c;
    return true;
}
static bool pass_normals(const Mesh* m, const EdgeFaces* t, uint32_t e, uint32_t f0, uint32_t f1, const vec3* fn, float c) {
    (void)m, (void)t, (void)e;
    return v3_dot(fn[f0], fn[f1]) >= c;
}
static bool pass_seams(const Mesh* m, const EdgeFaces* t, uint32_t e, uint32_t f0, uint32_t f1, const vec3* fn, float c) {
    (void)t, (void)f0, (void)f1, (void)fn, (void)c;
    return !mesh_edge_seam(m, e);
}
static bool pass_sharp(const Mesh* m, const EdgeFaces* t, uint32_t e, uint32_t f0, uint32_t f1, const vec3* fn, float c) {
    (void)t, (void)f0, (void)f1, (void)fn, (void)c;
    return !mesh_edge_sharp(m, e);
}

static uint32_t* face_groups(const Mesh* m, EdgePass pass, float angle) {
    uint32_t nf = m->face_count;
    uint32_t* p = malloc(sizeof *p * (nf ? nf : 1));
    vec3* fn = NULL;
    EdgeFaces t;
    if (!p || !mod_edge_faces(m, &t)) {
        free(p);
        return NULL;
    }
    if (pass == pass_normals) {
        fn = malloc(sizeof *fn * (nf ? nf : 1));
        for (uint32_t f = 0; fn && f < nf; f++) fn[f] = mesh_face_normal(m, f);
    }
    for (uint32_t f = 0; f < nf; f++) p[f] = f;
    float c = cosf(angle);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t f0 = t.ef[e][0], f1 = t.ef[e][1];
        if (f0 == UINT32_MAX || f1 == UINT32_MAX) continue;
        if (pass(m, &t, e, f0, f1, fn, c)) uf_union(p, f0, f1);
    }
    for (uint32_t f = 0; f < nf; f++) p[f] = uf_find(p, f);
    free(fn);
    mod_edge_faces_free(&t);
    return p;
}

uint32_t sculpt_fset_create(SculptSession* ss, int mode, float angle) {
    Mesh* m = ss->m;
    int32_t* fs = sculpt_fsets_ensure(m);
    if (!fs) return 0;
    const uint8_t* hide = sculpt_hide(m);
    int next = sculpt_fset_next_id(ss);
    uint32_t n = 0;
    if (mode == SFSET_FROM_MASK || mode == SFSET_FROM_VISIBLE || mode == SFSET_FROM_SELECTION) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            bool in = mode == SFSET_FROM_VISIBLE ? !(hide && hide[f])
                    : mode == SFSET_FROM_MASK    ? face_all(m, f, t_masked, NULL)
                                                 : face_all(m, f, t_selected, NULL);
            if (in && fs[f] != next) fs[f] = next, n++;
        }
    } else if (mode == SFSET_BY_MATERIAL) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            int32_t id = (m->face_mat ? m->face_mat[f] : 0) + 1;
            if (fs[f] != id) fs[f] = id, n++;
        }
    } else {
        EdgePass pass = mode == SFSET_BY_NORMALS ? pass_normals : mode == SFSET_BY_UV_SEAMS ? pass_seams
                      : mode == SFSET_BY_SHARP   ? pass_sharp   : pass_any;
        uint32_t* g = face_groups(m, pass, angle);
        if (!g) return 0;
        // each group a face set, numbered in the order of its first face (Blender's: 1, 2, ...)
        uint32_t* id = malloc(sizeof *id * (m->face_count ? m->face_count : 1));
        if (id) {
            for (uint32_t f = 0; f < m->face_count; f++) id[f] = 0;
            uint32_t next_id = 1;
            for (uint32_t f = 0; f < m->face_count; f++) {
                if (!id[g[f]]) id[g[f]] = next_id++;
                int32_t v = (int32_t)id[g[f]];
                if (fs[f] != v) fs[f] = v, n++;
            }
            free(id);
        }
        free(g);
    }
    if (n) mark_rebuild_all(ss);
    return n;
}

uint32_t sculpt_fset_grow(SculptSession* ss, int fset, bool grow) {
    Mesh* m = ss->m;
    int32_t* fs = sculpt_fsets(m);
    if (!fs) return 0;
    uint32_t nv = m->vert_count, nf = m->face_count, n = 0;
    uint8_t* touch = calloc(nv ? nv : 1, 1);
    int32_t* out = malloc(sizeof *out * (nf ? nf : 1));
    if (!touch || !out) {
        free(touch), free(out);
        return 0;
    }
    memcpy(out, fs, sizeof *out * nf);
    // grow: faces that share a vertex with the face set join; shrink: its faces that touch another one leave
    for (uint32_t f = 0; f < nf; f++) {
        bool in = fs[f] == fset;
        if (in != grow) continue;
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) touch[m->loops[l]] = 1;
    }
    for (uint32_t f = 0; f < nf; f++) {
        bool in = fs[f] == fset, near = false;
        int32_t other = fs[f];
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f] && !near; l++) near = touch[m->loops[l]];
        if (grow && !in && near) out[f] = fset, n++;
        if (!grow && in && near) {
            // the face set of a neighbor that isn't this one
            const MeshAdjacency* adj = mesh_adjacency(m);
            for (uint32_t l = m->face_start[f]; adj && l < m->face_start[f] + m->face_size[f]; l++) {
                uint32_t v = m->loops[l];
                for (uint32_t i = adj->start[v]; i < adj->start[v + 1]; i++)
                    if (fs[adj->face[i]] != fset) other = fs[adj->face[i]];
            }
            if (other != fset) out[f] = other, n++;
        }
    }
    memcpy(fs, out, sizeof *out * nf);
    free(touch);
    free(out);
    if (n) mark_rebuild_all(ss);
    return n;
}

// ---------------------------------------------------------------------------------------------------------------
// Visibility
// ---------------------------------------------------------------------------------------------------------------

uint32_t sculpt_hide_op(SculptSession* ss, int op, int fset) {
    Mesh* m = ss->m;
    if (op == SHIDE_SHOW_ALL && !sculpt_hide(m)) return 0;
    uint8_t* hide = sculpt_hide_ensure(m);
    if (!hide) return 0;
    const int32_t* fs = sculpt_fsets(m);
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint8_t h = hide[f];
        int32_t s = fs ? fs[f] : 1;
        switch (op) {
        case SHIDE_FSET: if (s == fset) h = 1; break;
        case SHIDE_ISOLATE_FSET: h = s != fset; break;
        case SHIDE_SHOW_ALL: h = 0; break;
        case SHIDE_INVERT: h = !h; break;
        case SHIDE_MASKED: if (face_all(m, f, t_masked, NULL)) h = 1; break;
        case SHIDE_UNMASKED: if (!face_all(m, f, t_masked, NULL)) h = 1; break;
        default: break;
        }
        if (h != hide[f]) hide[f] = h, n++;
    }
    if (n) mark_rebuild_all(ss);
    return n;
}

// ---------------------------------------------------------------------------------------------------------------
// Mesh Filter
// ---------------------------------------------------------------------------------------------------------------

static const char* const FILTER_NAMES[SFILTER_COUNT] = {
    N_("Suavizar"), N_("Escala"), N_("Inflar"), N_("Esfera"), N_("Aleatório"), N_("Relaxar topologia"),
    N_("Relaxar face sets"), N_("Suavizar superfície"), N_("Nitidez"), N_("Realçar detalhes"), N_("Apagar deslocamento")
};

const char* sculpt_filter_name(int type) { return type >= 0 && type < SFILTER_COUNT ? FILTER_NAMES[type] : ""; }

void sculpt_filter_begin(SculptSession* ss, SculptStrokeState* st) {
    memset(st, 0, sizeof *st);
    ss->stroke++;
    if (!ss->stroke) ss->stroke = 1;
    st->id = ss->stroke;
    st->active = true;
    for (int i = 0; i < ss->node_count; i++)
        if (ss->nodes[i].child < 0) sculpt_node_save_orig(ss, i);
}

typedef struct FilterJob {
    SculptSession* ss;
    int type, axes, iterations;
    float strength, scale;
    vec3 center;
    float sphere_r;
    const vec3* src; // the positions the step reads
    vec3* dst;
    const vec3* base;
    vec3 x_axis, y_axis, z_axis; // the deform axes (local or world)
    const float* mask;
    const vec3* hc_b;  // surface smooth: the HC differences
    int phase;
} FilterJob;

static vec3 nb_avg(const SculptSession* ss, const vec3* co, uint32_t v, bool fset_only) {
    uint32_t nb[MAX_NB];
    uint32_t n = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
    bool bnd = (ss->vflag[v] & SVF_BOUNDARY) != 0;
    if (bnd && (ss->vflag[v] & SVF_CORNER)) return co[v];
    vec3 s = v3(0, 0, 0);
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (bnd && !(ss->vflag[nb[i]] & SVF_BOUNDARY)) continue;
        if (fset_only && !(ss->vflag[nb[i]] & SVF_FSET_BOUNDARY)) continue;
        s = v3_add(s, co[nb[i]]);
        k++;
    }
    return k ? v3_scale(s, 1.0f / (float)k) : co[v];
}

static vec3 axes_only(const FilterJob* j, vec3 d) {
    if (j->axes == 7) return d;
    vec3 r = v3(0, 0, 0);
    if (j->axes & 1) r = v3_add(r, v3_scale(j->x_axis, v3_dot(d, j->x_axis)));
    if (j->axes & 2) r = v3_add(r, v3_scale(j->y_axis, v3_dot(d, j->y_axis)));
    if (j->axes & 4) r = v3_add(r, v3_scale(j->z_axis, v3_dot(d, j->z_axis)));
    return r;
}

static void filter_chunk(void* arg, int c) {
    FilterJob* j = arg;
    SculptSession* ss = j->ss;
    uint32_t nv = ss->m->vert_count;
    uint32_t a = (uint32_t)c * SCULPT_PAR_CHUNK, b = a + SCULPT_PAR_CHUNK < nv ? a + SCULPT_PAR_CHUNK : nv;
    const vec3* src = j->src;
    for (uint32_t v = a; v < b; v++) {
        vec3 p = src[v], q = p;
        if ((ss->vflag[v] & (SVF_HIDDEN | SVF_DEAD)) || ss->vert_leaf[v] == UINT32_MAX) {
            j->dst[v] = p;
            continue;
        }
        float f = j->strength * (j->mask ? 1.0f - j->mask[v] : 1.0f);
        vec3 o = ss->orig_co[v], no = ss->orig_no[v];
        switch (j->type) {
        case SFILTER_SMOOTH: q = v3_add(p, v3_scale(v3_sub(nb_avg(ss, src, v, false), p), clampf(f, -1, 1))); break;
        case SFILTER_RELAX:
        case SFILTER_RELAX_FSETS: {
            if (j->type == SFILTER_RELAX_FSETS && !(ss->vflag[v] & SVF_FSET_BOUNDARY)) break;
            vec3 d = v3_sub(nb_avg(ss, src, v, j->type == SFILTER_RELAX_FSETS), p);
            d = v3_sub(d, v3_scale(ss->vnor[v], v3_dot(d, ss->vnor[v])));
            q = v3_add(p, v3_scale(d, clampf(f, 0, 1)));
            break;
        }
        case SFILTER_SURFACE_SMOOTH:
            if (j->phase == 0) {
                vec3 avg = nb_avg(ss, src, v, false);
                q = v3_add(p, v3_scale(v3_sub(avg, p), clampf(f, 0, 1)));
            } else { // the HC correction: back toward the original by the neighbors' differences
                vec3 bavg = v3(0, 0, 0);
                uint32_t nb[MAX_NB];
                uint32_t n = sculpt_vert_neighbors(ss, v, nb, MAX_NB);
                for (uint32_t i = 0; i < n; i++) bavg = v3_add(bavg, j->hc_b[nb[i]]);
                if (n) bavg = v3_scale(bavg, 1.0f / (float)n);
                vec3 corr = v3_add(v3_scale(j->hc_b[v], 0.5f), v3_scale(bavg, 0.5f));
                q = v3_sub(p, v3_scale(corr, clampf(f, 0, 1)));
            }
            break;
        case SFILTER_SCALE: q = v3_add(o, axes_only(j, v3_scale(o, f * 0.5f))); break;
        case SFILTER_INFLATE: q = v3_add(o, axes_only(j, v3_scale(no, f * j->scale))); break;
        case SFILTER_SPHERE: {
            vec3 d = v3_sub(o, j->center);
            float l = v3_len(d);
            vec3 s = l > 1e-20f ? v3_add(j->center, v3_scale(d, j->sphere_r / l)) : o;
            q = v3_add(o, axes_only(j, v3_scale(v3_sub(s, o), clampf(f, -1, 1))));
            break;
        }
        case SFILTER_RANDOM: {
            float r = (float)(sculpt_hash(v * 2654435761u + 7u) & 0xffff) / 65535.0f * 2.0f - 1.0f;
            q = v3_add(o, axes_only(j, v3_scale(no, r * f * j->scale * 0.25f)));
            break;
        }
        case SFILTER_SHARPEN:
        case SFILTER_ENHANCE_DETAILS: {
            vec3 lap = v3_sub(o, nb_avg(ss, ss->orig_co, v, false));
            if (j->type == SFILTER_SHARPEN) lap = v3_scale(no, v3_dot(lap, no)); // along the normal: sharper ridges
            q = v3_add(o, axes_only(j, v3_scale(lap, f)));
            break;
        }
        case SFILTER_ERASE_DISPLACEMENT:
            if (j->base) q = sculpt_lerp3(o, j->base[v], clampf(f, 0, 1));
            break;
        default: break;
        }
        j->dst[v] = q;
    }
}

void sculpt_filter_apply(SculptSession* ss, SculptStrokeState* st, int type, float strength, int axes, int space,
                         mat4 obj, int iterations) {
    (void)st;
    Mesh* m = ss->m;
    uint32_t nv = m->vert_count;
    vec3* tmp = malloc(sizeof *tmp * (nv ? nv : 1));
    vec3* tmp2 = malloc(sizeof *tmp2 * (nv ? nv : 1));
    if (!tmp || !tmp2) {
        free(tmp), free(tmp2);
        return;
    }
    FilterJob j;
    memset(&j, 0, sizeof j);
    j.ss = ss;
    j.type = type;
    j.axes = axes ? axes : 7;
    j.mask = sculpt_mask(m);
    j.base = type == SFILTER_ERASE_DISPLACEMENT ? multires_base_surface(m) : NULL;
    // the deform axes: the object's (local) or the world's seen in the object (world)
    j.x_axis = v3(1, 0, 0), j.y_axis = v3(0, 1, 0), j.z_axis = v3(0, 0, 1);
    if (space == 1) {
        mat4 inv;
        if (mat4_inverse(obj, &inv)) {
            j.x_axis = v3_norm(mat4_mul_dir(inv, v3(1, 0, 0)));
            j.y_axis = v3_norm(mat4_mul_dir(inv, v3(0, 1, 0)));
            j.z_axis = v3_norm(mat4_mul_dir(inv, v3(0, 0, 1)));
        }
    }
    // the size of the mesh (inflate / random scale) and its center (sphere)
    vec3 mn = v3(1e30f, 1e30f, 1e30f), mx = v3(-1e30f, -1e30f, -1e30f), c = v3(0, 0, 0);
    for (uint32_t v = 0; v < nv; v++) {
        mn = v3_min(mn, ss->orig_co[v]);
        mx = v3_max(mx, ss->orig_co[v]);
        c = v3_add(c, ss->orig_co[v]);
    }
    j.center = nv ? v3_scale(c, 1.0f / (float)nv) : v3(0, 0, 0);
    j.scale = v3_len(v3_sub(mx, mn)) * 0.1f;
    float rsum = 0.0f;
    for (uint32_t v = 0; v < nv; v++) rsum += v3_len(v3_sub(ss->orig_co[v], j.center));
    j.sphere_r = nv ? rsum / (float)nv : 1.0f;
    bool iterative = type == SFILTER_SMOOTH || type == SFILTER_RELAX || type == SFILTER_RELAX_FSETS || type == SFILTER_SURFACE_SMOOTH;
    memcpy(tmp, ss->orig_co, sizeof *tmp * nv);
    if (iterative) {
        int its = iterations > 0 ? iterations : (int)ceilf(fabsf(strength) * 8.0f);
        if (its < 1) its = 1;
        if (its > 200) its = 200;
        j.strength = strength >= 0 ? fminf(strength, 1.0f) : fmaxf(strength, -1.0f);
        if (fabsf(strength) > 1.0f) j.strength = strength > 0 ? 1.0f : -1.0f;
        for (int it = 0; it < its; it++) {
            j.src = tmp;
            j.dst = tmp2;
            j.phase = 0;
            run_chunks(vchunks(ss), filter_chunk, &j);
            if (type == SFILTER_SURFACE_SMOOTH) {
                // b = p - (0.5 q + 0.5 o), then the correction
                for (uint32_t v = 0; v < nv; v++)
                    tmp[v] = v3_sub(tmp2[v], v3_add(v3_scale(tmp[v], 0.5f), v3_scale(ss->orig_co[v], 0.5f)));
                j.hc_b = tmp;
                j.src = tmp2;
                vec3* tmp3 = malloc(sizeof *tmp3 * (nv ? nv : 1));
                if (!tmp3) break;
                j.dst = tmp3;
                j.phase = 1;
                run_chunks(vchunks(ss), filter_chunk, &j);
                memcpy(tmp, tmp3, sizeof *tmp * nv);
                free(tmp3);
            } else {
                vec3* sw = tmp;
                tmp = tmp2;
                tmp2 = sw;
            }
        }
    } else {
        j.strength = strength;
        j.src = ss->orig_co;
        j.dst = tmp;
        run_chunks(vchunks(ss), filter_chunk, &j);
    }
    // write and mark the leaves that moved
    for (int i = 0; i < ss->node_count; i++) {
        SculptNode* n = &ss->nodes[i];
        if (n->child >= 0) continue;
        bool moved = false;
        for (uint32_t k = 0; k < n->vert_count; k++) {
            uint32_t v = n->verts[k];
            if (m->co[v].x != tmp[v].x || m->co[v].y != tmp[v].y || m->co[v].z != tmp[v].z) {
                m->co[v] = tmp[v];
                moved = true;
            }
        }
        if (moved) n->flags |= SNF_NORMALS | SNF_BOUNDS | SNF_REDRAW;
    }
    free(tmp);
    free(tmp2);
    sculpt_update(ss);
}

// ---------------------------------------------------------------------------------------------------------------
// Gestures
// ---------------------------------------------------------------------------------------------------------------

// The polygon rasterized in its screen bounds (even-odd, at pixel centers)
typedef struct Raster {
    int x0, y0, w, h;
    uint8_t* bits;
} Raster;

static bool raster_poly(Raster* r, const float (*pts)[2], int n) {
    float mnx = 1e30f, mny = 1e30f, mxx = -1e30f, mxy = -1e30f;
    for (int i = 0; i < n; i++) {
        mnx = fminf(mnx, pts[i][0]), mny = fminf(mny, pts[i][1]);
        mxx = fmaxf(mxx, pts[i][0]), mxy = fmaxf(mxy, pts[i][1]);
    }
    r->x0 = (int)floorf(mnx);
    r->y0 = (int)floorf(mny);
    r->w = (int)ceilf(mxx) - r->x0 + 1;
    r->h = (int)ceilf(mxy) - r->y0 + 1;
    if (r->w <= 0 || r->h <= 0 || (double)r->w * r->h > 64e6) return false;
    r->bits = calloc((size_t)r->w * (size_t)r->h, 1);
    if (!r->bits) return false;
    float* xs = malloc(sizeof *xs * (size_t)(n + 1));
    if (!xs) return false;
    for (int y = 0; y < r->h; y++) {
        float sy = (float)(r->y0 + y) + 0.5f;
        int k = 0;
        for (int i = 0; i < n; i++) {
            const float* a = pts[i];
            const float* b = pts[(i + 1) % n];
            if ((a[1] <= sy) == (b[1] <= sy)) continue;
            xs[k++] = a[0] + (sy - a[1]) / (b[1] - a[1]) * (b[0] - a[0]);
        }
        for (int i = 1; i < k; i++) { // sort the crossings
            float x = xs[i];
            int j = i;
            while (j > 0 && xs[j - 1] > x) xs[j] = xs[j - 1], j--;
            xs[j] = x;
        }
        for (int i = 0; i + 1 < k; i += 2) {
            int a = (int)ceilf(xs[i] - 0.5f) - r->x0, b = (int)floorf(xs[i + 1] - 0.5f) - r->x0;
            if (a < 0) a = 0;
            if (b >= r->w) b = r->w - 1;
            for (int x = a; x <= b; x++) r->bits[(size_t)y * r->w + x] = 1;
        }
    }
    free(xs);
    return true;
}

static inline bool raster_in(const Raster* r, float x, float y) {
    int ix = (int)floorf(x) - r->x0, iy = (int)floorf(y) - r->y0;
    return ix >= 0 && iy >= 0 && ix < r->w && iy < r->h && r->bits[(size_t)iy * r->w + ix];
}

typedef struct GestJob {
    SculptSession* ss;
    const SculptView* v;
    const Raster* r;
    uint8_t* in;      // per vertex
    bool front_only;
    vec3 view_mesh;   // mesh-space view direction (orthographic) / eye (perspective)
    vec3 eye_mesh;
} GestJob;

static void gest_chunk(void* arg, int c) {
    GestJob* j = arg;
    SculptSession* ss = j->ss;
    uint32_t nv = ss->m->vert_count;
    uint32_t a = (uint32_t)c * SCULPT_PAR_CHUNK, b = a + SCULPT_PAR_CHUNK < nv ? a + SCULPT_PAR_CHUNK : nv;
    for (uint32_t v = a; v < b; v++) {
        j->in[v] = 0;
        if (ss->vflag[v] & (SVF_HIDDEN | SVF_DEAD)) continue;
        vec3 p = ss->m->co[v];
        float sx, sy;
        if (!sculpt_view_project(j->v, mat4_mul_point(j->v->obj, p), &sx, &sy)) continue;
        if (!raster_in(j->r, sx, sy)) continue;
        if (j->front_only) {
            vec3 dir = j->v->ortho ? j->view_mesh : v3_sub(p, j->eye_mesh);
            if (v3_dot(ss->vnor[v], dir) > 0.0f) continue;
        }
        j->in[v] = 1;
    }
}

// Trim: a prism of the shape through the mesh along the view, booleaned with it (Blender's Box/Lasso Trim)
static bool gesture_trim(SculptSession* ss, const SculptView* v, const float (*pts)[2], int n, const SculptSettings* set) {
    Mesh* m = ss->m;
    // the depth range: the mesh's bounds seen from the view (or from its surface to the depth asked)
    vec3 mn = m->bmin, mx = m->bmax;
    float near_d = 1e30f, far_d = -1e30f;
    vec3 eye_mesh = mat4_mul_point(v->obj_inv, v->eye);
    vec3 view_mesh = v3_norm(mat4_mul_dir(v->obj_inv, v->view_dir));
    for (int k = 0; k < 8; k++) {
        vec3 c = v3((k & 1) ? mx.x : mn.x, (k & 2) ? mx.y : mn.y, (k & 4) ? mx.z : mn.z);
        float d = v->ortho ? v3_dot(v3_sub(c, eye_mesh), view_mesh) : v3_len(v3_sub(c, eye_mesh));
        near_d = fminf(near_d, d), far_d = fmaxf(far_d, d);
    }
    float margin = (far_d - near_d) * 0.05f + 1e-4f;
    near_d -= margin;
    far_d += margin;
    if (!v->ortho && near_d < 1e-3f) near_d = 1e-3f;
    if (set->trim_depth > 0.0f) far_d = near_d + set->trim_depth;
    // the prism in mesh space: the shape's rays at both depths
    Mesh prism;
    mesh_reset(&prism);
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < n; i++) {
            vec3 ro, rd;
            sculpt_view_ray(v, pts[i][0], pts[i][1], &ro, &rd);
            vec3 o = mat4_mul_point(v->obj_inv, ro), d = v3_norm(mat4_mul_dir(v->obj_inv, rd));
            float t = s ? far_d : near_d;
            if (v->ortho) { // from the eye's plane
                float t0 = v3_dot(v3_sub(o, eye_mesh), view_mesh);
                t = t - t0;
            }
            mesh_add_vert(&prism, v3_add(o, v3_scale(d, t)));
        }
    // caps by ear clipping of the screen shape, sides as quads (wound outward)
    vec3* p2 = malloc(sizeof *p2 * (size_t)n);
    uint32_t* tris = malloc(sizeof *tris * 3 * (size_t)(n > 2 ? n - 2 : 1));
    if (!p2 || !tris) {
        free(p2), free(tris);
        mesh_free(&prism);
        return false;
    }
    for (int i = 0; i < n; i++) p2[i] = v3(pts[i][0], -pts[i][1], 0.0f);
    uint32_t tc = mod_polyfill(p2, (uint32_t)n, tris);
    // orientation of the screen shape (counter-clockwise in a y-up frame) decides the winding
    float area = 0.0f;
    for (int i = 0; i < n; i++) area += p2[i].x * p2[(i + 1) % n].y - p2[(i + 1) % n].x * p2[i].y;
    bool ccw = area > 0.0f;
    for (uint32_t t = 0; t < tc; t++) {
        uint32_t a = tris[3 * t], b = tris[3 * t + 1], c = tris[3 * t + 2];
        uint32_t front[3] = { a, ccw ? c : b, ccw ? b : c };
        uint32_t back[3] = { (uint32_t)n + a, (uint32_t)n + (ccw ? b : c), (uint32_t)n + (ccw ? c : b) };
        mesh_add_face(&prism, front, 3);
        mesh_add_face(&prism, back, 3);
    }
    for (int i = 0; i < n; i++) {
        uint32_t a = (uint32_t)i, b = (uint32_t)((i + 1) % n);
        uint32_t q[4] = { a, b, (uint32_t)n + b, (uint32_t)n + a };
        if (ccw) {
            uint32_t r4[4] = { a, (uint32_t)n + a, (uint32_t)n + b, b };
            memcpy(q, r4, sizeof q);
        }
        mesh_add_face(&prism, q, 4);
    }
    free(p2);
    free(tris);
    mesh_rebuild(&prism);
    // the prism's normals must point out: flip everything when its volume is negative
    double vol = 0.0;
    for (uint32_t f = 0; f < prism.face_count; f++) {
        uint32_t s = prism.face_start[f], k = prism.face_size[f];
        for (uint32_t i = 1; i + 1 < k; i++) {
            vec3 a = prism.co[prism.loops[s]], b = prism.co[prism.loops[s + i]], c = prism.co[prism.loops[s + i + 1]];
            vol += v3_dot(a, v3_cross(b, c));
        }
    }
    if (vol < 0.0) {
        for (uint32_t f = 0; f < prism.face_count; f++) {
            uint32_t s = prism.face_start[f], k = prism.face_size[f];
            for (uint32_t i = 0; i < k / 2; i++) {
                uint32_t t = prism.loops[s + i];
                prism.loops[s + i] = prism.loops[s + k - 1 - i];
                prism.loops[s + k - 1 - i] = t;
            }
        }
        mesh_rebuild(&prism);
    }
    bool ok = true;
    if (set->trim_mode == 2) { // Join: the shape becomes part of the mesh
        mesh_append(m, &prism, mat4_identity(), 0);
    } else {
        BooleanSettings bs;
        memset(&bs, 0, sizeof bs);
        bs.op = set->trim_mode == 1 ? BOOL_UNION : BOOL_DIFFERENCE;
        bs.solver = BOOL_EXACT;
        bs.double_threshold = 1e-6f;
        bs.object = 0;
        Mesh out;
        memset(&out, 0, sizeof out);
        ok = mod_boolean(m, &out, &bs, &prism, mat4_identity(), true);
        if (ok && out.face_count) {
            // the result replaces the mesh (its GPU buffers and the remesh settings stay)
            MeshSculptData keep = m->sd ? *m->sd : (MeshSculptData){ 0 };
            bool had = m->sd != NULL;
            mesh_replace_geometry(m, &out);
            if (had && sculpt_data_get(m)) {
                MeshSculptData* sd = m->sd;
                sd->voxel_size = keep.voxel_size;
                sd->voxel_adaptivity = keep.voxel_adaptivity;
                sd->fset_seed = keep.fset_seed;
                sd->remesh_fix_poles = keep.remesh_fix_poles;
                sd->remesh_preserve_volume = keep.remesh_preserve_volume;
                sd->remesh_preserve_mask = keep.remesh_preserve_mask;
                sd->remesh_preserve_fsets = keep.remesh_preserve_fsets;
            }
        } else {
            ok = false;
        }
        mesh_free(&out);
    }
    mesh_free(&prism);
    return ok;
}

uint32_t sculpt_gesture_apply(SculptSession* ss, const SculptView* v, const float (*pts)[2], int n, int op,
                              const SculptSettings* set, bool front_only) {
    if (!ss || n < 3) return 0;
    if (op == SGEST_TRIM) {
        if (ss->dyntopo && ss->topo_dirty) sculpt_session_sync_mesh(ss);
        if (!gesture_trim(ss, v, pts, n, set)) return 0;
        sculpt_session_restored(ss, NULL, 1); // a new topology: the session is rebuilt
        return 1;
    }
    Raster r;
    memset(&r, 0, sizeof r);
    if (!raster_poly(&r, pts, n)) {
        free(r.bits);
        return 0;
    }
    Mesh* m = ss->m;
    uint8_t* in = malloc(m->vert_count ? m->vert_count : 1);
    if (!in) {
        free(r.bits);
        return 0;
    }
    GestJob j = { ss, v, &r, in, front_only, v3_norm(mat4_mul_dir(v->obj_inv, v->view_dir)), mat4_mul_point(v->obj_inv, v->eye) };
    run_chunks(vchunks(ss), gest_chunk, &j);
    free(r.bits);
    uint32_t changed = 0;
    if (op == SGEST_MASK || op == SGEST_UNMASK) {
        float* mask = sculpt_mask_ensure(m);
        for (uint32_t i = 0; mask && i < m->vert_count; i++)
            if (in[i]) {
                float x = op == SGEST_MASK ? 1.0f : 0.0f;
                if (mask[i] != x) mask[i] = x, changed++;
            }
        if (changed) mark_redraw_all(ss);
    } else if (op == SGEST_HIDE || op == SGEST_SHOW) {
        uint8_t* hide = sculpt_hide_ensure(m);
        for (uint32_t f = 0; hide && f < m->face_count; f++) {
            bool all = true;
            for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f] && all; l++) all = in[m->loops[l]] != 0;
            if (op == SGEST_HIDE && all && !hide[f]) hide[f] = 1, changed++;
        }
        if (op == SGEST_SHOW) { // show the faces with every vertex inside the shape (hidden vertices tested too)
            Raster r2;
            memset(&r2, 0, sizeof r2);
            if (raster_poly(&r2, pts, n)) {
                for (uint32_t f = 0; hide && f < m->face_count; f++) {
                    if (!hide[f]) continue;
                    bool all = true;
                    for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f] && all; l++) {
                        float sx, sy;
                        all = sculpt_view_project(v, mat4_mul_point(v->obj, m->co[m->loops[l]]), &sx, &sy) && raster_in(&r2, sx, sy);
                    }
                    if (all) hide[f] = 0, changed++;
                }
            }
            free(r2.bits);
        }
        if (changed) mark_rebuild_all(ss);
    } else if (op == SGEST_FSET) {
        int32_t* fs = sculpt_fsets_ensure(m);
        int next = sculpt_fset_next_id(ss);
        for (uint32_t f = 0; fs && f < m->face_count; f++) {
            bool all = true;
            for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f] && all; l++) all = in[m->loops[l]] != 0;
            if (all && fs[f] != next) fs[f] = next, changed++;
        }
        if (changed) mark_rebuild_all(ss);
    }
    free(in);
    return changed;
}

uint32_t sculpt_line_project(SculptSession* ss, const SculptView* v, float ax, float ay, float bx, float by) {
    vec3 roa, rda, rob, rdb;
    sculpt_view_ray(v, ax, ay, &roa, &rda);
    sculpt_view_ray(v, bx, by, &rob, &rdb);
    // the plane through both rays (world), in mesh space
    vec3 pa = mat4_mul_point(v->obj_inv, roa), pb = mat4_mul_point(v->obj_inv, rob);
    vec3 da = v3_norm(mat4_mul_dir(v->obj_inv, rda));
    vec3 n = v3_cross(v3_sub(pb, pa), da);
    if (v3_len(n) < 1e-20f) return 0;
    n = v3_norm(n);
    const float* mask = sculpt_mask(ss->m);
    uint32_t changed = 0;
    for (int i = 0; i < ss->node_count; i++) {
        SculptNode* nd = &ss->nodes[i];
        if (nd->child >= 0) continue;
        bool moved = false;
        for (uint32_t k = 0; k < nd->vert_count; k++) {
            uint32_t vv = nd->verts[k];
            if (ss->vflag[vv] & SVF_HIDDEN) continue;
            vec3 p = ss->m->co[vv];
            float d = v3_dot(v3_sub(p, pa), n);
            if (d <= 0.0f) continue;
            float f = mask ? 1.0f - mask[vv] : 1.0f;
            if (f <= 0.0f) continue;
            ss->m->co[vv] = v3_sub(p, v3_scale(n, d * f));
            moved = true;
            changed++;
        }
        if (moved) nd->flags |= SNF_NORMALS | SNF_BOUNDS | SNF_REDRAW | SNF_STROKE;
    }
    sculpt_update(ss);
    return changed;
}

// ---------------------------------------------------------------------------------------------------------------
// Expand
// ---------------------------------------------------------------------------------------------------------------

typedef struct HeapItem {
    float d;
    uint32_t v;
} HeapItem;

static void heap_push(HeapItem* h, uint32_t* n, HeapItem x) {
    uint32_t i = (*n)++;
    while (i > 0) {
        uint32_t p = (i - 1) / 2;
        if (h[p].d <= x.d) break;
        h[i] = h[p];
        i = p;
    }
    h[i] = x;
}

static HeapItem heap_pop(HeapItem* h, uint32_t* n) {
    HeapItem top = h[0], x = h[--(*n)];
    uint32_t i = 0;
    for (;;) {
        uint32_t l = 2 * i + 1, r = l + 1, s = i;
        float sd = x.d;
        if (l < *n && h[l].d < sd) s = l, sd = h[l].d;
        if (r < *n && h[r].d < sd) s = r;
        if (s == i) break;
        h[i] = h[s];
        i = s;
    }
    if (*n) h[i] = x;
    return top;
}

bool sculpt_expand_begin(SculptSession* ss, SculptExpand* e, uint32_t origin, int target, int falloff) {
    memset(e, 0, sizeof *e);
    Mesh* m = ss->m;
    uint32_t nv = m->vert_count;
    if (origin >= nv) return false;
    e->target = target;
    e->falloff = falloff;
    e->origin = origin;
    e->dist = malloc(sizeof *e->dist * (nv ? nv : 1));
    if (!e->dist) return false;
    for (uint32_t v = 0; v < nv; v++) e->dist[v] = 1e30f;
    if (falloff == SEXPAND_SPHERICAL) {
        for (uint32_t v = 0; v < nv; v++) e->dist[v] = v3_len(v3_sub(m->co[v], m->co[origin]));
    } else {
        // Dijkstra over the edges: lengths (geodesic), hops (topology) or the normals' angle to the origin's
        uint32_t cap = 1024, hn = 0;
        HeapItem* h = malloc(sizeof *h * cap);
        if (!h) return false;
        e->dist[origin] = 0.0f;
        heap_push(h, &hn, (HeapItem){ 0.0f, origin });
        uint32_t nb[MAX_NB];
        vec3 n0 = ss->vnor[origin];
        while (hn) {
            HeapItem it = heap_pop(h, &hn);
            if (it.d > e->dist[it.v]) continue;
            uint32_t k = sculpt_vert_neighbors(ss, it.v, nb, MAX_NB);
            for (uint32_t i = 0; i < k; i++) {
                uint32_t w = nb[i];
                if (ss->vflag[w] & SVF_HIDDEN) continue;
                float step = falloff == SEXPAND_TOPOLOGY ? 1.0f : v3_len(v3_sub(m->co[w], m->co[it.v]));
                float d = it.d + step;
                if (falloff == SEXPAND_NORMALS) d = it.d + step * (1.0f + 4.0f * (1.0f - fmaxf(v3_dot(ss->vnor[w], n0), 0.0f)));
                if (d >= e->dist[w]) continue;
                e->dist[w] = d;
                if (hn + 1 > cap) {
                    cap *= 2;
                    HeapItem* nh = realloc(h, sizeof *nh * cap);
                    if (!nh) break;
                    h = nh;
                }
                heap_push(h, &hn, (HeapItem){ d, w });
            }
        }
        free(h);
    }
    float mx = 0.0f;
    for (uint32_t v = 0; v < nv; v++)
        if (e->dist[v] < 1e29f && e->dist[v] > mx) mx = e->dist[v];
    for (uint32_t v = 0; v < nv; v++) e->dist[v] = e->dist[v] < 1e29f && mx > 0.0f ? e->dist[v] / mx : 2.0f;
    if (target == SEXPAND_MASK) {
        float* mask = sculpt_mask_ensure(m);
        e->saved_mask = mask ? malloc(sizeof(float) * (nv ? nv : 1)) : NULL;
        if (e->saved_mask) memcpy(e->saved_mask, mask, sizeof(float) * nv);
    } else {
        int32_t* fs = sculpt_fsets_ensure(m);
        e->saved_fset = fs ? malloc(sizeof(int32_t) * (m->face_count ? m->face_count : 1)) : NULL;
        if (e->saved_fset) memcpy(e->saved_fset, fs, sizeof(int32_t) * m->face_count);
        e->fset = sculpt_fset_next_id(ss);
    }
    return true;
}

void sculpt_expand_update(SculptSession* ss, SculptExpand* e, float amount, bool invert) {
    Mesh* m = ss->m;
    e->invert = invert;
    if (e->target == SEXPAND_MASK) {
        float* mask = sculpt_mask(m);
        if (!mask || !e->saved_mask) return;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            bool in = e->dist[v] <= amount;
            if (invert) in = !in;
            mask[v] = in ? 1.0f : e->saved_mask[v];
        }
        mark_redraw_all(ss);
    } else {
        int32_t* fs = sculpt_fsets(m);
        if (!fs || !e->saved_fset) return;
        for (uint32_t f = 0; f < m->face_count; f++) {
            bool all = true;
            for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f] && all; l++) all = e->dist[m->loops[l]] <= amount;
            if (invert) all = !all;
            fs[f] = all ? e->fset : e->saved_fset[f];
        }
        mark_rebuild_all(ss);
    }
}

void sculpt_expand_end(SculptSession* ss, SculptExpand* e, bool confirm) {
    Mesh* m = ss->m;
    if (!confirm) {
        if (e->saved_mask && sculpt_mask(m)) {
            memcpy(sculpt_mask(m), e->saved_mask, sizeof(float) * m->vert_count);
            mark_redraw_all(ss);
        }
        if (e->saved_fset && sculpt_fsets(m)) {
            memcpy(sculpt_fsets(m), e->saved_fset, sizeof(int32_t) * m->face_count);
            mark_rebuild_all(ss);
        }
    }
    free(e->dist);
    free(e->saved_mask);
    free(e->saved_fset);
    memset(e, 0, sizeof *e);
    sculpt_update(ss);
}
