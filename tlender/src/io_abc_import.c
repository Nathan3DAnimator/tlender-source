// Alembic import (io_abc.h), following Blender's importer (io/alembic/intern/alembic_capi.cc, abc_reader_*.cc):
//  - which Alembic objects become objects: an IXform with geometry children is "claimed" by them (the geometry object
//    takes the Xform's transform and its name), an IXform without one becomes an Empty;
//  - axes: the file's (Y up by default) turned into Tlender's by conjugating every matrix with the axis rotation, the
//    vertices rotated, cameras turned from Maya's orientation, the scale applied in world space;
//  - animated transforms become linear keys at every sample (Blender uses a Transform Cache constraint instead);
//  - meshes are read at time 0, the faces in Tlender's winding (Alembic's corners reversed), the "uv" parameter, the
//    face sets as material slots (empty materials named after them), smooth shading unless the normals are flat;
//    meshes whose vertices or topology change get the Mesh Sequence Cache modifier (io_abc_cache.c).
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "tasks.h"
#include "io_abc.h"
#include "io_abc_internal.h"
#include "platform.h"
#include "mesh_attr.h"
#include "shapekey.h"

// =====================================================================================================================
// Double matrices (column-major, column vectors: the same 16 numbers as Imath's row-major row-vector M44d)
// =====================================================================================================================

void abc_dm_identity(DM* m) {
    memset(m, 0, sizeof *m);
    m->m[0] = m->m[5] = m->m[10] = m->m[15] = 1;
}

DM abc_dm_mul(const DM* a, const DM* b) {
    DM r;
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++) {
            double s = 0;
            for (int k = 0; k < 4; k++) s += a->m[k * 4 + rr] * b->m[c * 4 + k];
            r.m[c * 4 + rr] = s;
        }
    return r;
}

bool abc_dm_inverse(const DM* a, DM* out) {
    const double* m = a->m;
    double inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    double det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (fabs(det) < 1e-300) {
        abc_dm_identity(out);
        return false;
    }
    for (int i = 0; i < 16; i++) out->m[i] = inv[i] / det;
    return true;
}

DM abc_dm_from_mat4(mat4 a) {
    DM r;
    for (int i = 0; i < 16; i++) r.m[i] = a.m[i];
    return r;
}

mat4 abc_dm_to_mat4(const DM* a) {
    mat4 r;
    for (int i = 0; i < 16; i++) r.m[i] = (float)a->m[i];
    return r;
}

static DM abc_dm_axis_angle(double x, double y, double z, double deg) {
    double l = sqrt(x * x + y * y + z * z);
    DM r;
    abc_dm_identity(&r);
    if (l < 1e-300) return r;
    x /= l, y /= l, z /= l;
    double a = deg * (3.14159265358979323846 / 180.0), c = cos(a), s = sin(a), t = 1 - c;
    r.m[0] = t * x * x + c;     r.m[4] = t * x * y - s * z; r.m[8] = t * x * z + s * y;
    r.m[1] = t * x * y + s * z; r.m[5] = t * y * y + c;     r.m[9] = t * y * z - s * x;
    r.m[2] = t * x * z - s * y; r.m[6] = t * y * z + s * x; r.m[10] = t * z * z + c;
    return r;
}

// Blender's blend_matrices: location and scale lerped, rotation slerped.
static DM abc_dm_blend(const DM* a, const DM* b, double w) {
    mat4 ma = abc_dm_to_mat4(a), mb = abc_dm_to_mat4(b);
    vec3 la, lb, sa, sb;
    mat4 ra, rb;
    mat4_decompose(ma, &la, &ra, &sa);
    mat4_decompose(mb, &lb, &rb, &sb);
    float qa[4], qb[4], q[4];
    quat_from_mat4(ra, qa);
    quat_from_mat4(rb, qb);
    quat_slerp(qa, qb, (float)w, q);
    float fw = (float)w;
    mat4 m = mat4_mul(mat4_translate(v3_add(la, v3_scale(v3_sub(lb, la), fw))),
                      mat4_mul(mat4_from_quat(q), mat4_scale(v3_add(sa, v3_scale(v3_sub(sb, sa), fw)))));
    DM r = abc_dm_from_mat4(m);
    for (int i = 12; i < 15; i++) r.m[i] = a->m[i] + (b->m[i] - a->m[i]) * w; // full precision location
    return r;
}

// =====================================================================================================================
// Schemas
// =====================================================================================================================

bool abc_is(const AbcObject* o, const char* schema) {
    char s[96];
    abc_meta_get(o->meta, "schema", s, sizeof s);
    return strcmp(s, schema) == 0;
}

bool abc_is_xform(const AbcObject* o) { return abc_is(o, "AbcGeom_Xform_v3"); }
bool abc_is_mesh(const AbcObject* o) {
    // S41: a Points object (particles) is read as a mesh of vertices only
    return abc_is(o, "AbcGeom_PolyMesh_v1") || abc_is(o, "AbcGeom_SubD_v1") || abc_is(o, "AbcGeom_Points_v1");
}

const AbcProp* abc_geom(const AbcObject* o) {
    const AbcProp* g = abc_prop_find(&o->top, ".geom");
    return g && g->ptype == ABC_COMPOUND ? g : NULL;
}

// The sample of p at time t (its floor index), clamped.
uint32_t abc_floor_sample(const AbcArchive* a, const AbcProp* p, double t) {
    uint32_t i0, i1;
    double bias;
    abc_ts_interp(abc_prop_ts(a, p), p ? p->nsamples : 0, t, &i0, &i1, &bias);
    return i0;
}

// The local matrix of an IXform at sample k (the operations composed, as XformSample::getMatrix) and whether it
// inherits its parent's.
static void xform_sample(const AbcArchive* a, const AbcProp* xf, uint32_t k, DM* out, bool* inherits) {
    abc_dm_identity(out);
    if (inherits) {
        const AbcProp* ih = abc_prop_find(xf, ".inherits");
        uint64_t n;
        const uint8_t* d = ih ? abc_sample(a, ih, k, &n, NULL) : NULL;
        *inherits = !d || n == 0 || d[0] != 0;
    }
    const AbcProp* ops = abc_prop_find(xf, ".ops");
    const AbcProp* vals = abc_prop_find(xf, ".vals");
    if (!ops || !vals) return;
    uint64_t nops, nv;
    const uint8_t* od = abc_sample(a, ops, 0, &nops, NULL);
    double* v = abc_sample_f64(a, vals, k, &nv);
    if (!od || !v) {
        free(v);
        return;
    }
    nops *= ops->extent;
    nv *= vals->extent;
    static const int chans[7] = { 3, 3, 4, 16, 1, 1, 1 };
    uint64_t at = 0;
    DM m = *out;
    for (uint64_t i = 0; i < nops; i++) {
        int type = od[i] >> 4;
        if (type > 6 || at + (uint64_t)chans[type] > nv) break;
        const double* c = v + at;
        at += (uint64_t)chans[type];
        DM op;
        abc_dm_identity(&op);
        switch (type) {
        case 0: op.m[0] = c[0], op.m[5] = c[1], op.m[10] = c[2]; break;
        case 1: op.m[12] = c[0], op.m[13] = c[1], op.m[14] = c[2]; break;
        case 2: op = abc_dm_axis_angle(c[0], c[1], c[2], c[3]); break;
        case 3: memcpy(op.m, c, sizeof op.m); break;
        case 4: op = abc_dm_axis_angle(1, 0, 0, c[0]); break;
        case 5: op = abc_dm_axis_angle(0, 1, 0, c[0]); break;
        default: op = abc_dm_axis_angle(0, 0, 1, c[0]); break;
        }
        m = abc_dm_mul(&m, &op);
    }
    *out = m;
    free(v);
}

// An IXform's local matrix at time t, blended between the samples around it.
static void xform_at(const AbcArchive* a, const AbcObject* x, double t, DM* out, bool* inherits) {
    const AbcProp* xf = abc_prop_find(&x->top, ".xform");
    abc_dm_identity(out);
    if (inherits) *inherits = true;
    if (!xf) return;
    const AbcProp* vals = abc_prop_find(xf, ".vals");
    const AbcProp* ih = abc_prop_find(xf, ".inherits");
    if (inherits && ih) {
        uint64_t n;
        const uint8_t* d = abc_sample(a, ih, abc_floor_sample(a, ih, t), &n, NULL);
        *inherits = !d || n == 0 || d[0] != 0;
    }
    if (!vals) return;
    uint32_t i0, i1;
    double bias;
    abc_ts_interp(abc_prop_ts(a, vals), vals->nsamples, t, &i0, &i1, &bias);
    xform_sample(a, xf, i0, out, NULL);
    if (bias > 0 && i1 != i0) {
        DM b;
        xform_sample(a, xf, i1, &b, NULL);
        *out = abc_dm_blend(out, &b, bias);
    }
}

DM abc_file_world(const AbcArchive* a, const AbcObject* x, double t) {
    DM w;
    abc_dm_identity(&w);
    for (; x && x->parent; x = x->parent) {
        if (!abc_is_xform(x)) continue;
        DM l;
        bool inh;
        xform_at(a, x, t, &l, &inh);
        w = abc_dm_mul(&l, &w);
        if (!inh) break;
    }
    return w;
}

// Sample times of the animated transforms from x up its inheritance chain (appended to *times).
static void chain_times(const AbcArchive* a, const AbcObject* x, double** times, int* n, int* cap) {
    for (; x && x->parent; x = x->parent) {
        if (!abc_is_xform(x)) continue;
        const AbcProp* xf = abc_prop_find(&x->top, ".xform");
        const AbcProp* ps[2] = { abc_prop_find(xf, ".vals"), abc_prop_find(xf, ".inherits") };
        for (int k = 0; k < 2; k++) {
            const AbcProp* p = ps[k];
            if (!p || abc_prop_constant(p)) continue;
            const AbcTimeSampling* ts = abc_prop_ts(a, p);
            for (uint32_t i = 0; i < p->nsamples; i++) {
                if (*n == *cap) {
                    int nc = *cap ? *cap * 2 : 64;
                    double* t = realloc(*times, sizeof *t * (size_t)nc);
                    if (!t) return;
                    *times = t;
                    *cap = nc;
                }
                (*times)[(*n)++] = abc_ts_time(ts, i);
            }
        }
        bool inh;
        DM l;
        xform_at(a, x, 0, &l, &inh);
        if (!inh) break;
    }
}

static int cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

// =====================================================================================================================
// Meshes
// =====================================================================================================================

typedef struct GeomParam {
    const AbcProp* vals;
    const AbcProp* indices;
    char scope[8];
} GeomParam;

// A geometry parameter (an array, or a compound with .vals and .indices) and its scope.
static bool geom_param(const AbcProp* geom, const char* name, GeomParam* gp) {
    memset(gp, 0, sizeof *gp);
    const AbcProp* p = abc_prop_find(geom, name);
    if (!p) return false;
    abc_meta_get(p->meta, "geoScope", gp->scope, sizeof gp->scope);
    if (p->ptype == ABC_COMPOUND) {
        gp->vals = abc_prop_find(p, ".vals");
        gp->indices = abc_prop_find(p, ".indices");
        if (!gp->scope[0] && gp->vals) abc_meta_get(gp->vals->meta, "geoScope", gp->scope, sizeof gp->scope);
    } else if (p->ptype == ABC_ARRAY) {
        gp->vals = p;
    }
    return gp->vals && gp->vals->ptype == ABC_ARRAY;
}

// The values of a parameter at time t expanded through its indices: *count entries of `ext` floats (malloc'd).
static float* geom_param_expand(const AbcArchive* a, const GeomParam* gp, double t, int ext, uint64_t* count) {
    *count = 0;
    uint64_t nv;
    float* v = abc_sample_f32(a, gp->vals, abc_floor_sample(a, gp->vals, t), &nv);
    if (!v || gp->vals->extent < ext) {
        free(v);
        return NULL;
    }
    int ve = gp->vals->extent;
    if (!gp->indices) {
        if (ve != ext) { // repack
            for (uint64_t i = 0; i < nv; i++)
                for (int k = 0; k < ext; k++) v[i * (uint64_t)ext + (uint64_t)k] = v[i * (uint64_t)ve + (uint64_t)k];
        }
        *count = nv;
        return v;
    }
    uint64_t ni;
    int32_t* idx = abc_sample_i32(a, gp->indices, abc_floor_sample(a, gp->indices, t), &ni);
    float* out = idx ? malloc(sizeof *out * (size_t)(ni ? ni : 1) * (size_t)ext) : NULL;
    if (!out) {
        free(v);
        free(idx);
        return NULL;
    }
    for (uint64_t i = 0; i < ni; i++) {
        uint32_t j = (uint32_t)idx[i];
        for (int k = 0; k < ext; k++) out[i * (uint64_t)ext + (uint64_t)k] = j < nv ? v[(uint64_t)j * (uint64_t)ve + (uint64_t)k] : 0;
    }
    *count = ni;
    free(v);
    free(idx);
    return out;
}

static void rot3(const float R[9], const float* p, vec3* out) {
    out->x = R[0] * p[0] + R[3] * p[1] + R[6] * p[2];
    out->y = R[1] * p[0] + R[4] * p[1] + R[7] * p[2];
    out->z = R[2] * p[0] + R[5] * p[1] + R[8] * p[2];
}

bool abc_mesh_build(const AbcArchive* a, const AbcObject* o, double t, const float R[9], Mesh* m, AbcFaceSets* sets,
                    bool* smooth) {
    if (sets) sets->count = 0;
    if (smooth) *smooth = true;
    const AbcProp* geom = abc_geom(o);
    const AbcProp* P = abc_prop_find(geom, "P");
    const AbcProp* FI = abc_prop_find(geom, ".faceIndices");
    const AbcProp* FC = abc_prop_find(geom, ".faceCounts");
    if (!P || P->ptype != ABC_ARRAY || P->extent != 3) return false;
    uint64_t np = 0, nfi = 0, nfc = 0;
    float* pos = abc_sample_f32(a, P, abc_floor_sample(a, P, t), &np);
    int32_t* fi = FI ? abc_sample_i32(a, FI, abc_floor_sample(a, FI, t), &nfi) : NULL;
    int32_t* fc = FC ? abc_sample_i32(a, FC, abc_floor_sample(a, FC, t), &nfc) : NULL;
    bool ok = (pos || np == 0) && np < 0x7fffffff && nfi < 0x7fffffff && nfc < 0x7fffffff;
    uint64_t sum = 0;
    for (uint64_t f = 0; ok && f < nfc; f++) {
        if (fc[f] < 0) ok = false;
        sum += (uint64_t)fc[f];
    }
    if (sum != nfi) ok = false;
    for (uint64_t k = 0; ok && k < nfi; k++)
        if (fi[k] < 0 || (uint64_t)fi[k] >= np) ok = false;
    uint32_t* face_of = NULL; // Alembic face -> Tlender face (degenerate faces dropped)
    if (ok) {
        m->co = malloc(sizeof *m->co * (size_t)(np ? np : 1));
        m->vsel = calloc((size_t)(np ? np : 1), sizeof *m->vsel);
        m->loops = malloc(sizeof *m->loops * (size_t)(nfi ? nfi : 1));
        m->uv = calloc((size_t)(nfi ? nfi : 1), sizeof *m->uv);
        m->lflag = calloc((size_t)(nfi ? nfi : 1), 1);
        m->face_start = malloc(sizeof *m->face_start * (size_t)(nfc ? nfc : 1));
        m->face_size = malloc(sizeof *m->face_size * (size_t)(nfc ? nfc : 1));
        m->face_mat = calloc((size_t)(nfc ? nfc : 1), sizeof *m->face_mat);
        m->face_pick = calloc((size_t)(nfc ? nfc : 1), sizeof *m->face_pick);
        m->fflag = calloc((size_t)(nfc ? nfc : 1), 1); // flat until the normals say otherwise
        face_of = malloc(sizeof *face_of * (size_t)(nfc ? nfc : 1));
        ok = m->co && m->vsel && m->loops && m->uv && m->lflag && m->face_start && m->face_size && m->face_mat &&
             m->face_pick && m->fflag && face_of;
    }
    if (!ok) {
        free(pos), free(fi), free(fc), free(face_of);
        return false;
    }
    m->vert_count = m->vert_cap = (uint32_t)np;
    m->loop_cap = (uint32_t)(nfi ? nfi : 1);
    m->face_cap = (uint32_t)(nfc ? nfc : 1);
    for (uint64_t v = 0; v < np; v++) rot3(R, pos + 3 * v, &m->co[v]);
    // Faces: Alembic's corners are in the reverse order (clockwise)
    uint32_t* loop_of = malloc(sizeof *loop_of * (size_t)(nfi ? nfi : 1)); // Alembic corner -> Tlender loop
    uint64_t at = 0;
    for (uint64_t f = 0; f < nfc; f++) {
        uint32_t n = (uint32_t)fc[f];
        if (n < 3) { // Tlender has no faces of 1 or 2 corners
            face_of[f] = UINT32_MAX;
            for (uint32_t k = 0; k < n && loop_of; k++) loop_of[at + k] = UINT32_MAX;
            at += n;
            continue;
        }
        uint32_t s = m->loop_count;
        m->face_start[m->face_count] = s;
        m->face_size[m->face_count] = n;
        for (uint32_t k = 0; k < n; k++) {
            m->loops[s + n - 1 - k] = (uint32_t)fi[at + k];
            if (loop_of) loop_of[at + k] = s + n - 1 - k;
        }
        m->loop_count += n;
        face_of[f] = m->face_count++;
        at += n;
    }
    // UVs: the "uv" parameter (face-varying or per vertex)
    GeomParam gp;
    if (loop_of && geom_param(geom, "uv", &gp)) {
        uint64_t nuv;
        float* uv = geom_param_expand(a, &gp, t, 2, &nuv);
        bool per_vertex = strcmp(gp.scope, "vtx") == 0 || strcmp(gp.scope, "var") == 0;
        if (uv && !per_vertex && nuv == nfi) {
            for (uint64_t k = 0; k < nfi; k++)
                if (loop_of[k] != UINT32_MAX) m->uv[loop_of[k]][0] = uv[2 * k], m->uv[loop_of[k]][1] = uv[2 * k + 1];
        } else if (uv && nuv == np) {
            for (uint32_t l = 0; l < m->loop_count; l++) {
                uint32_t v = m->loops[l];
                m->uv[l][0] = uv[2 * v];
                m->uv[l][1] = uv[2 * v + 1];
            }
        }
        free(uv);
    }
    // Shading: smooth unless most faces have flat face-varying normals (Blender keeps them as custom normals)
    if (smooth && loop_of && geom_param(geom, "N", &gp) && strcmp(gp.scope, "fvr") == 0) {
        uint64_t nn;
        float* nr = geom_param_expand(a, &gp, t, 3, &nn);
        if (nr && nn == nfi) {
            uint64_t flat = 0, faces = 0, q = 0;
            for (uint64_t f = 0; f < nfc; f++) {
                uint32_t n = (uint32_t)fc[f];
                bool same = true;
                for (uint32_t k = 1; k < n && same; k++)
                    for (int c = 0; c < 3; c++) same = same && fabsf(nr[3 * (q + k) + c] - nr[3 * q + c]) < 1e-4f;
                flat += same && n >= 3;
                faces += n >= 3;
                q += n;
            }
            *smooth = flat * 2 < faces;
        }
        free(nr);
    }
    // Face sets: material slots in the order of the children
    if (sets) {
        for (int c = 0; c < o->nchildren; c++) {
            const AbcObject* ch = &o->children[c];
            if (!abc_is(ch, "AbcGeom_FaceSet_v1")) continue;
            const AbcProp* fs = abc_prop_find(&ch->top, ".faceset");
            const AbcProp* faces = abc_prop_find(fs, ".faces");
            int slot = -1;
            for (int k = 0; k < sets->count && slot < 0; k++)
                if (strcmp(sets->names[k], ch->name) == 0) slot = k;
            if (slot < 0) {
                if (sets->count >= TL_MAX_SLOTS) {
                    sets->dropped++;
                    continue;
                }
                slot = sets->count++;
                snprintf(sets->names[slot], sizeof sets->names[slot], "%s", ch->name);
            }
            uint64_t nf;
            int32_t* fl = faces ? abc_sample_i32(a, faces, abc_floor_sample(a, faces, t), &nf) : NULL;
            for (uint64_t k = 0; fl && k < nf; k++)
                if (fl[k] >= 0 && (uint64_t)fl[k] < nfc && face_of[fl[k]] != UINT32_MAX) m->face_mat[face_of[fl[k]]] = (uint16_t)slot;
            free(fl);
        }
    }
    free(pos), free(fi), free(fc);
    mesh_rebuild(m);
    // M6c: the other geometry parameters as named attributes (vtx / var on the points, fvr on the corners, uni on the
    // faces), Tlender's shape key parameters left to abc_mesh_shape_keys
    const AbcProp* arb = abc_prop_find(geom, ".arbGeomParams");
    for (int i = 0; arb && loop_of && i < arb->nprops; i++) {
        const AbcProp* pp = &arb->props[i];
        if (strncmp(pp->name, "tlender_shapekey", 16) == 0 || strcmp(pp->name, "uv") == 0) continue;
        if (!geom_param(arb, pp->name, &gp) || gp.vals->pod != ABC_F32) continue;
        int c = gp.vals->extent;
        if (c < 1 || c > 4) continue;
        int dom = strcmp(gp.scope, "vtx") == 0 || strcmp(gp.scope, "var") == 0 ? MESH_ATTR_POINT
                : strcmp(gp.scope, "fvr") == 0 ? MESH_ATTR_CORNER : strcmp(gp.scope, "uni") == 0 ? MESH_ATTR_FACE : -1;
        if (dom < 0) continue;
        uint64_t n;
        float* v = geom_param_expand(a, &gp, t, c, &n);
        uint64_t want = dom == MESH_ATTR_POINT ? np : dom == MESH_ATTR_CORNER ? nfi : nfc;
        char interp[32] = "";
        abc_meta_get(gp.vals->meta, "interpretation", interp, sizeof interp);
        if (!interp[0]) abc_meta_get(pp->meta, "interpretation", interp, sizeof interp);
        float* d = v && n == want ? mesh_attr_ensure(m, pp->name, dom, c, strncmp(interp, "rgb", 3) == 0) : NULL;
        if (d) {
            if (dom == MESH_ATTR_POINT) memcpy(d, v, sizeof(float) * (size_t)n * c);
            else if (dom == MESH_ATTR_CORNER) {
                for (uint64_t k = 0; k < n; k++)
                    if (loop_of[k] != UINT32_MAX) memcpy(d + (size_t)loop_of[k] * c, v + k * c, sizeof(float) * c);
            } else {
                for (uint64_t f = 0; f < n; f++)
                    if (face_of[f] != UINT32_MAX) memcpy(d + (size_t)face_of[f] * c, v + f * c, sizeof(float) * c);
            }
            mesh_attr_changed(m, pp->name);
        }
        free(v);
    }
    free(loop_of);
    free(face_of);
    return true;
}

// M6c: Tlender's shape key parameters (tlender_shapekey_basis and one tlender_shapekey_<n> per key, with its name and
// value in the metadata): the mesh takes the Basis and gets the keys. Returns how many keys.
static int abc_mesh_shape_keys(const AbcArchive* a, const AbcObject* o, const float R[9], Mesh* m) {
    const AbcProp* arb = abc_prop_find(abc_geom(o), ".arbGeomParams");
    GeomParam gp;
    if (!arb || !geom_param(arb, "tlender_shapekey_basis", &gp)) return 0;
    uint64_t n;
    float* b = geom_param_expand(a, &gp, 0.0, 3, &n);
    if (!b || n != m->vert_count || !n) {
        free(b);
        return 0;
    }
    vec3* d = malloc(sizeof(vec3) * n);
    if (!d) {
        free(b);
        return 0;
    }
    for (uint64_t v = 0; v < n; v++) rot3(R, b + 3 * v, &m->co[v]);
    free(b);
    int made = 0;
    for (int k = 0; k < 64; k++) {
        char nm[64];
        snprintf(nm, sizeof nm, "tlender_shapekey_%d", k);
        const AbcProp* pp = abc_prop_find(arb, nm);
        if (!pp || !geom_param(arb, nm, &gp)) break;
        uint64_t nk;
        float* off = geom_param_expand(a, &gp, 0.0, 3, &nk);
        char name[64] = "", val[32] = "", lo[32] = "", hi[32] = "";
        abc_meta_get(gp.vals->meta, "tlenderKey", name, sizeof name);
        abc_meta_get(gp.vals->meta, "tlenderValue", val, sizeof val);
        abc_meta_get(gp.vals->meta, "tlenderMin", lo, sizeof lo);
        abc_meta_get(gp.vals->meta, "tlenderMax", hi, sizeof hi);
        if (!off || nk != n) {
            free(off);
            continue;
        }
        if (!m->sk || m->sk->count == 0) shapekey_add(m, "Basis", false);
        int key = shapekey_add(m, name, false);
        if (key >= 0) {
            for (uint64_t v = 0; v < n; v++) rot3(R, off + 3 * v, &d[v]);
            shapekey_set_offsets(m, key, d);
            if (lo[0] && hi[0]) shapekey_set_range(m, key, (float)atof(lo), (float)atof(hi));
            if (val[0]) shapekey_set_value(m, key, (float)atof(val));
            made++;
        }
        free(off);
    }
    free(d);
    if (made) mesh_rebuild(m);
    return made;
}

// =====================================================================================================================
// The importer
// =====================================================================================================================

enum { NODE_EMPTY, NODE_MESH, NODE_CAMERA };

typedef struct ImpNode {
    const AbcObject* obj;   // what is read: the Xform of an empty, the geometry otherwise
    const AbcObject* xform; // its transform: itself, the geometry's parent Xform, NULL
    int kind;
    int parent;             // node, -1
    int tl;                 // object in the import scene
    char name[TL_NAME_LEN];
} ImpNode;

typedef struct IVec {
    int* v;
    int n, cap;
} IVec;

static void ivec_push(IVec* v, int x) {
    if (v->n == v->cap) {
        int cap = v->cap ? v->cap * 2 : 8;
        int* nv = realloc(v->v, sizeof *nv * (size_t)cap);
        if (!nv) return;
        v->v = nv;
        v->cap = cap;
    }
    v->v[v->n++] = x;
}

typedef struct Ctx {
    const AbcArchive* a;
    const IoImportOptions* opt;
    IoReport* rep;
    ImpNode* nodes;
    int n, cap;
    int unsupported;
    char unsupported_names[256];
} Ctx;

static int add_node(Ctx* c, const AbcObject* o, int kind) {
    if (c->n == c->cap) {
        int cap = c->cap ? c->cap * 2 : 32;
        ImpNode* nn = realloc(c->nodes, sizeof *nn * (size_t)cap);
        if (!nn) return -1;
        c->nodes = nn;
        c->cap = cap;
    }
    ImpNode* d = &c->nodes[c->n];
    memset(d, 0, sizeof *d);
    d->obj = o;
    d->kind = kind;
    d->parent = -1;
    d->tl = -1;
    // Blender's names: an empty after its own name, geometry after its parent Xform's
    const char* name = o->name;
    if (kind != NODE_EMPTY && o->parent && o->parent->parent) name = o->parent->name;
    snprintf(d->name, sizeof d->name, "%s", name);
    if (kind == NODE_EMPTY) d->xform = o;
    else if (o->parent && o->parent->parent && abc_is_xform(o->parent)) d->xform = o->parent;
    return c->n++;
}

static void note_unsupported(Ctx* c, const char* schema) {
    c->unsupported++;
    if (strstr(c->unsupported_names, schema)) return;
    size_t l = strlen(c->unsupported_names);
    snprintf(c->unsupported_names + l, sizeof c->unsupported_names - l, "%s%s", l ? ", " : "", schema);
}

// Blender's visit_object: returns the node made for ob (-1: none) and whether ob claims its parent Xform.
static int visit(Ctx* c, const AbcObject* ob, bool* claims, IVec* r_assign) {
    IVec claiming = { 0 }, nonclaiming = { 0 }, assign = { 0 };
    for (int i = 0; i < ob->nchildren; i++) {
        bool cl = false;
        int r = visit(c, &ob->children[i], &cl, &assign);
        if (r >= 0) ivec_push(cl ? &claiming : &nonclaiming, r);
    }
    int node = -1;
    *claims = false;
    char schema[96];
    abc_meta_get(ob->meta, "schema", schema, sizeof schema);
    if (!ob->parent) {
        // the archive's top object is not imported
    } else if (strcmp(schema, "AbcGeom_Xform_v3") == 0) {
        if (abc_prop_find(&ob->top, "locator") || claiming.n == 0) node = add_node(c, ob, NODE_EMPTY);
    } else if (strcmp(schema, "AbcGeom_PolyMesh_v1") == 0 || strcmp(schema, "AbcGeom_SubD_v1") == 0 ||
               strcmp(schema, "AbcGeom_Points_v1") == 0) { // S41: points (particles) as a mesh of vertices
        node = add_node(c, ob, NODE_MESH);
        *claims = true;
    } else if (strcmp(schema, "AbcGeom_Camera_v1") == 0) {
        node = c->opt->cameras ? add_node(c, ob, NODE_CAMERA) : -1;
        *claims = node >= 0;
    } else if (strcmp(schema, "AbcGeom_FaceSet_v1") == 0 || strcmp(schema, "AbcMaterial_Material_v1") == 0) {
        // face sets are read with their mesh; materials are not converted
    } else if (schema[0]) {
        note_unsupported(c, strncmp(schema, "AbcGeom_", 8) == 0 ? schema + 8 : schema);
    }
    if (node >= 0) {
        for (int i = 0; i < nonclaiming.n; i++) c->nodes[nonclaiming.v[i]].parent = node;
        for (int i = 0; i < assign.n; i++) c->nodes[assign.v[i]].parent = node;
    } else if (ob->parent) {
        if (claiming.n) {
            // the first claiming child stands for this Xform: the others hang under it
            int first = claiming.v[0];
            for (int i = 0; i < nonclaiming.n; i++) c->nodes[nonclaiming.v[i]].parent = first;
            for (int i = 0; i < assign.n; i++) c->nodes[assign.v[i]].parent = first;
            for (int i = 0; i < claiming.n; i++) ivec_push(r_assign, claiming.v[i]);
        } else {
            for (int i = 0; i < nonclaiming.n; i++) ivec_push(r_assign, nonclaiming.v[i]);
            for (int i = 0; i < assign.n; i++) ivec_push(r_assign, assign.v[i]);
        }
    }
    free(claiming.v);
    free(nonclaiming.v);
    free(assign.v);
    return node;
}

// Tlender's world matrix of a node at time t: S * A * W_file * A^-1 (cameras: * A, from Maya's orientation).
static DM node_world(const Ctx* c, const DM* A, const DM* Ainv, int n, double t) {
    const ImpNode* d = &c->nodes[n];
    DM w = abc_file_world(c->a, d->xform, t);
    DM r = abc_dm_mul(A, &w);
    if (d->kind != NODE_CAMERA) r = abc_dm_mul(&r, Ainv); // a camera keeps A: Maya's orientation (looks down -Z, Y up) to Tlender's
    double s = c->opt->scale > 0 ? c->opt->scale : 1;
    for (int i = 0; i < 15; i++)
        if (i % 4 != 3) r.m[i] *= s;
    return r;
}

static DM node_local(const Ctx* c, const DM* A, const DM* Ainv, int n, double t) {
    DM w = node_world(c, A, Ainv, n, t);
    int p = c->nodes[n].parent;
    if (p < 0) return w;
    DM pw = node_world(c, A, Ainv, p, t), inv;
    abc_dm_inverse(&pw, &inv);
    return abc_dm_mul(&inv, &w);
}

static void decompose(const DM* m, vec3* loc, vec3* rot, vec3* scale, vec3 old_rot) {
    mat4 r;
    mat4_decompose(abc_dm_to_mat4(m), loc, &r, scale);
    *loc = v3((float)m->m[12], (float)m->m[13], (float)m->m[14]);
    *rot = mat4_to_euler_compat(r, old_rot);
}

static int node_depth(const Ctx* c, int n) {
    int d = 0;
    for (int p = c->nodes[n].parent; p >= 0 && d <= c->n; p = c->nodes[p].parent) d++;
    return d;
}

static Ctx* g_sort_ctx;
static int cmp_depth(const void* x, const void* y) {
    int a = *(const int*)x, b = *(const int*)y;
    int da = node_depth(g_sort_ctx, a), db = node_depth(g_sort_ctx, b);
    return da != db ? (da < db ? -1 : 1) : (a < b ? -1 : a > b);
}

// Keys of the node's local transform at every sample time of its chain (and its parent's); false when it is static.
static bool animate_node(Ctx* c, Scene* tmp, const DM* A, const DM* Ainv, int n, double* tmin, double* tmax) {
    double* times = NULL;
    int nt = 0, cap = 0;
    chain_times(c->a, c->nodes[n].xform, &times, &nt, &cap);
    if (c->nodes[n].parent >= 0) chain_times(c->a, c->nodes[c->nodes[n].parent].xform, &times, &nt, &cap);
    if (nt < 2) {
        free(times);
        return false;
    }
    qsort(times, (size_t)nt, sizeof *times, cmp_double);
    int u = 0;
    for (int i = 0; i < nt; i++)
        if (u == 0 || times[i] - times[u - 1] > 1e-9) times[u++] = times[i];
    nt = u;
    if (times[0] < *tmin) *tmin = times[0];
    if (times[nt - 1] > *tmax) *tmax = times[nt - 1];
    Object* o = &tmp->objects[c->nodes[n].tl];
    float (*vals)[9] = malloc(sizeof *vals * (size_t)nt);
    if (!vals) {
        free(times);
        return false;
    }
    vec3 old = o->rot;
    bool varies[9] = { 0 };
    for (int i = 0; i < nt; i++) {
        DM l = node_local(c, A, Ainv, n, times[i]);
        vec3 loc, rot, sc;
        decompose(&l, &loc, &rot, &sc, old);
        old = rot;
        float v[9] = { loc.x, loc.y, loc.z, rot.x, rot.y, rot.z, sc.x, sc.y, sc.z };
        memcpy(vals[i], v, sizeof v);
        for (int k = 0; k < 9; k++) varies[k] = varies[k] || fabsf(v[k] - vals[0][k]) > 1e-6f;
    }
    bool any = false;
    for (int k = 0; k < 9; k++) any = any || varies[k];
    char name[TL_ACTION_NAME_LEN];
    snprintf(name, sizeof name, "%.50sAction", o->name);
    int ai = any ? scene_add_action(tmp, name) : -1;
    if (ai >= 0) {
        o = &tmp->objects[c->nodes[n].tl];
        o->layer_action[0] = ai;
        Action* act = &tmp->actions[ai];
        for (int k = 0; k < 9; k++) {
            if (!varies[k]) continue;
            FCurve* fc = action_ensure_curve(act, "", CH_LOC_X + k, NULL);
            if (!fc) continue;
            for (int i = 0; i < nt; i++) {
                float frame = (float)(times[i] * tmp->fps);
                float rf = roundf(frame * 1e4f) / 1e4f; // the exporter's frame / fps comes back to the frame
                fcurve_insert_ex(fc, rf, vals[i][k], INTERP_LINEAR, KEYTYPE_KEYFRAME);
            }
            fcurve_handles_recalc(fc);
        }
        action_touch(act);
        c->rep->actions++;
    }
    free(vals);
    free(times);
    return ai >= 0;
}

static void mesh_samples_range(const AbcArchive* a, const AbcObject* o, bool* varies, double* tmin, double* tmax) {
    const AbcProp* geom = abc_geom(o);
    const char* names[3] = { "P", ".faceIndices", ".faceCounts" };
    *varies = false;
    for (int k = 0; k < 3; k++) {
        const AbcProp* p = abc_prop_find(geom, names[k]);
        if (!p || abc_prop_constant(p)) continue;
        *varies = true;
        const AbcTimeSampling* ts = abc_prop_ts(a, p);
        double t0 = abc_ts_time(ts, 0), t1 = abc_ts_time(ts, p->nsamples - 1);
        if (t0 < *tmin) *tmin = t0;
        if (t1 > *tmax) *tmax = t1;
    }
}

void abc_axes_matrix(int forward, int up, float R[9]) {
    mat4 A = io_axis_to_tlender((IoAxis)forward, (IoAxis)up);
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++) R[c * 3 + r] = A.m[c * 4 + r];
}

bool abc_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    IoImportOptions defo;
    if (!opt) {
        io_format_defaults(&g_io_abc, &defo, NULL);
        opt = &defo;
    }
    AbcArchive a;
    if (!abc_open(&a, path, err, err_cap)) return false;
    Ctx c = { &a, opt, rep };
    IVec top = { 0 };
    bool cl;
    visit(&c, &a.root, &cl, &top);
    free(top.v);
    Scene tmp;
    scene_init_empty(&tmp);
    tmp.fps = s->fps > 0 ? s->fps : 24;
    mat4 Af = io_axis_to_tlender(opt->forward, opt->up);
    DM A = abc_dm_from_mat4(Af), Ainv;
    abc_dm_inverse(&A, &Ainv);
    float R[9];
    abc_axes_matrix(opt->forward, opt->up, R);
    char abs_path[TL_CACHE_PATH_LEN];
#ifdef _WIN32
    if (!_fullpath(abs_path, path, sizeof abs_path))
#endif
        snprintf(abs_path, sizeof abs_path, "%s", path);
    // Parents before children, in the archive's order
    int* order = malloc(sizeof *order * (size_t)(c.n ? c.n : 1));
    bool ok = order != NULL;
    for (int i = 0; ok && i < c.n; i++) order[i] = i;
    g_sort_ctx = &c;
    if (ok) qsort(order, (size_t)c.n, sizeof *order, cmp_depth);
    double tmin = DBL_MAX, tmax = -DBL_MAX;
    int cam_anim = 0, sets_dropped = 0;
    for (int oi = 0; ok && oi < c.n; oi++) {
        task_step(0.1f + 0.75f * (float)oi / (float)c.n);
        int n = order[oi];
        ImpNode* d = &c.nodes[n];
        static const ObjectType types[3] = { OBJ_EMPTY, OBJ_MESH, OBJ_CAMERA };
        Object* o = scene_new_object(&tmp, types[d->kind], d->name, v3(0, 0, 0));
        if (!o) {
            ok = false;
            break;
        }
        d->tl = tmp.object_count - 1;
        o->parent = d->parent >= 0 ? c.nodes[d->parent].tl : -1;
        o->selected = false;
        // Visibility: Alembic's "visible" (hidden = 0) on the object or its Xform
        const AbcObject* vis_src[2] = { d->obj, d->xform };
        for (int k = 0; k < 2; k++) {
            const AbcProp* vp = vis_src[k] ? abc_prop_find(&vis_src[k]->top, "visible") : NULL;
            uint64_t vn;
            const uint8_t* vd = vp ? abc_sample(&a, vp, 0, &vn, NULL) : NULL;
            if (vd && vn && (int8_t)vd[0] == 0) o->visible = false, o->hide = true;
        }
        DM l = node_local(&c, &A, &Ainv, n, 0.0);
        decompose(&l, &o->loc, &o->rot, &o->scale, v3(0, 0, 0));
        if (opt->animation && d->xform) animate_node(&c, &tmp, &A, &Ainv, n, &tmin, &tmax);
        o = &tmp.objects[d->tl];
        if (d->kind == NODE_MESH) {
            int mi = scene_alloc_mesh(&tmp);
            o = &tmp.objects[d->tl];
            if (mi < 0) {
                ok = false;
                break;
            }
            Mesh* m = &tmp.meshes[mi];
            m->refcount = 1;
            o->mesh = mi;
            AbcFaceSets sets = { 0 };
            bool smooth = true;
            if (!abc_mesh_build(&a, d->obj, 0.0, R, m, opt->materials ? &sets : NULL, &smooth)) {
                io_report_warn(rep, TR("Malha \"%s\" com dados inválidos: importada vazia."), d->obj->full);
                mesh_rebuild(m);
            }
            if ((opt->smooth_from_normals && smooth) || abc_is(d->obj, "AbcGeom_SubD_v1")) mesh_set_smooth(m, true);
            if (!opt->materials) sets.count = sets.dropped = 0;
            sets_dropped += sets.dropped;
            for (int k = 0; k < sets.count; k++) {
                int mat = -1; // Blender reuses a material of that name (face sets "default" of every mesh...)
                for (int j = 0; j < tmp.material_count && mat < 0; j++)
                    if (strcmp(tmp.materials[j].name, sets.names[k]) == 0) mat = j;
                if (mat < 0) mat = scene_add_material(&tmp, sets.names[k]);
                o = &tmp.objects[d->tl];
                if (mat < 0) continue;
                o->mat_slots[k] = mat;
                o->slot_count = k + 1;
            }
            rep->vertices += (int)m->vert_count;
            rep->faces += (int)m->face_count;
            bool varies;
            double m0 = DBL_MAX, m1 = -DBL_MAX;
            mesh_samples_range(&a, d->obj, &varies, &m0, &m1);
            if (!(varies && opt->animation)) rep->shape_keys += abc_mesh_shape_keys(&a, d->obj, R, m); // M6c (a cache keeps them baked)
            if (varies && opt->animation) {
                if (m0 < tmin) tmin = m0;
                if (m1 > tmax) tmax = m1;
                abc_cache_modifier_init(o, abs_path, d->obj->full);
                o->cache_forward = (int8_t)opt->forward;
                o->cache_up = (int8_t)opt->up;
            }
        } else if (d->kind == NODE_CAMERA) {
            const AbcProp* core = abc_prop_find(abc_geom(d->obj), ".core");
            uint64_t nc;
            double* cv = core ? abc_sample_f64(&a, core, 0, &nc) : NULL;
            if (cv && nc * core->extent >= 16) {
                double lens = cv[0], hap = cv[1];
                // Tlender's 36 mm sensor on the larger side (Blender's Auto fit): the same field of view
                o->cam_lens_mm = hap > 0 ? (float)(lens * 36.0 / (hap * 10.0)) : (float)lens;
            }
            free(cv);
            if (core && !abc_prop_constant(core)) cam_anim++;
        }
    }
    free(order);
    if (ok) {
        if (c.unsupported) io_report_warn(rep, TR("%d objeto(s) de tipos sem equivalente ignorados (%s)."), c.unsupported, c.unsupported_names);
        if (cam_anim) io_report_warn(rep, TR("Lente animada de %d câmera(s) ignorada (o Tlender não anima a lente)."), cam_anim);
        if (sets_dropped) io_report_warn(rep, TR("Malhas com mais de %d face sets: os demais ficam no primeiro slot."), TL_MAX_SLOTS);
        int caches = 0;
        for (int i = 0; i < tmp.object_count; i++) caches += tmp.objects[i].cache_modifier;
        if (caches) io_report_warn(rep, TR("%d malha(s) animada(s) com o modificador Mesh Sequence Cache (lidas do arquivo a cada quadro)."), caches);
        rep->frames = 0;
        for (int i = 0; i < a.nts; i++)
            if ((int)a.ts[i].max_samples > rep->frames) rep->frames = (int)a.ts[i].max_samples;
    }
    free(c.nodes);
    abc_close(&a);
    if (!ok) {
        scene_clear(&tmp);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    int vertices = rep->vertices, faces = rep->faces, actions = rep->actions, frames = rep->frames;
    if (!io_import_finish(s, &tmp, opt, rep, err, err_cap)) return false;
    rep->vertices = vertices, rep->faces = faces, rep->actions = actions, rep->frames = frames;
    // Blender's "Set Frame Range": the scene plays the archive's animation
    if (opt->animation && tmax > tmin) {
        s->frame_start = (int)lround(tmin * s->fps);
        s->frame_end = (int)lround(tmax * s->fps);
        s->frame_current = s->frame_start;
        anim_evaluate_scene(s, (float)s->frame_current);
        scene_evaluate(s, -1);
    }
    rep->seconds = tl_time_seconds() - t0;
    return true;
}
