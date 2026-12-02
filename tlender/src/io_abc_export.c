// Alembic export (io_abc.h), following Blender's exporter (io/alembic/exporter): one IXform per object named after it
// (spaces, dots and colons as "_"), under its parent's when the parent is written, with its matrix relative to it
// (Y up: every matrix conjugated by the axis rotation, cameras turned to Maya's orientation, the scale applied to the
// world); its mesh or camera as a child named after it. Every frame of the range is a sample (time = frame / fps):
// transforms and cameras each frame, meshes once when they do not deform, else every frame (the armature-deformed or
// cached vertices with apply_deform). Meshes carry Alembic's winding (corners reversed), the UV map indexed and
// face-varying, normals per corner when flat shaded (smooth meshes have none, as in Blender) and the material slots
// as face sets named after the materials.
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "anim.h"
#include "i18n.h"
#include "io_abc.h"
#include "io_abc_internal.h"
#include "liquid.h"
#include "mesh_attr.h"
#include "shapekey.h"
#include "particles.h"
#include "modifier.h"
#include "modifier_types.h"
#include "platform.h"

#define XFORM_META "schema=AbcGeom_Xform_v3;schemaObjTitle=AbcGeom_Xform_v3:.xform"
#define MESH_META "schema=AbcGeom_PolyMesh_v1;schemaBaseType=AbcGeom_GeomBase_v1;schemaObjTitle=AbcGeom_PolyMesh_v1:.geom"
#define MESH_GEOM_META "schema=AbcGeom_PolyMesh_v1;schemaBaseType=AbcGeom_GeomBase_v1"
#define SET_META "schema=AbcGeom_FaceSet_v1;schemaBaseType=AbcGeom_GeomBase_v1;schemaObjTitle=AbcGeom_FaceSet_v1:.faceset"
#define SET_GEOM_META "schema=AbcGeom_FaceSet_v1;schemaBaseType=AbcGeom_GeomBase_v1"
#define POINTS_META "schema=AbcGeom_Points_v1;schemaObjTitle=AbcGeom_Points_v1:.geom"
#define POINTS_GEOM_META "schema=AbcGeom_Points_v1;schemaBaseType=AbcGeom_GeomBase_v1"
#define CAM_META "schema=AbcGeom_Camera_v1;schemaObjTitle=AbcGeom_Camera_v1:.geom"
#define UV_META "arrayExtent=1;geoScope=fvr;interpretation=vector;isGeomParam=true;podExtent=2;podName=float32_t;sourceName=UVMap"
#define N_META "arrayExtent=1;geoScope=fvr;interpretation=normal;isGeomParam=true;podExtent=3;podName=float32_t"
#define P_META "geoScope=vtx;interpretation=point"
#define BOX_META "interpretation=box"


// The mesh's topology in Alembic's layout (corners reversed, optionally triangulated), its UVs indexed and the
// per-corner normals; the face of each written face for the face sets.
typedef struct Topo {
    int32_t* fi;
    int32_t* fc;
    uint32_t nfi, nfc;
    uint32_t* corner;   // Tlender loop of each written corner
    uint32_t* face;     // Tlender face of each written face
    float (*uv)[2];
    uint32_t* uvi;
    uint32_t nuv;
} Topo;



// S41: the particles of an emitter (a Points object at the top)
typedef struct PartObj {
    int object;
    char name[TL_NAME_LEN + 16];
    AwProp *bnds, *P, *id, *radius;
} PartObj;

typedef struct ExpSet {
    AwProp* faces;
    int slot;
} ExpSet;

typedef struct ExpObj {
    int index;          // object
    int parent;         // ExpObj of the written parent, -1
    AwObject* xo;
    AwProp *inherits, *ops, *vals, *ident, *visible, *xform;
    double first[16];   // the first sample's matrix (.animChans: the channels that change)
    bool changed[16];
    // mesh
    bool animated;      // deforms: written every frame
    AwProp *bnds, *P, *fi, *fc, *uvv, *uvi, *N;
    ExpSet sets[TL_MAX_SLOTS];
    int nsets;
    int8_t set_of_slot[TL_MAX_SLOTS]; // face set of each slot, -1
    Topo topo;          // the topology last written (unchanged: its samples repeat)
    uint64_t topo_key;
    // camera
    AwProp* core;
    char name[TL_NAME_LEN];
    // M6c: the mesh's named attributes (.arbGeomParams) and its shape keys (Tlender's own parameters: the Basis and
    // each key's offsets from it, per vertex, in the file's axes)
    AwProp* attr[32];
    char attr_name[32][64];
    uint8_t attr_domain[32], attr_comps[32];
    int nattr;
    const Mesh* base;   // the object's mesh (its shape keys)
    AwProp* sk_basis;
    AwProp* sk[64];
    int sk_key[64];
    int nsk;
} ExpObj;

static void valid_name(char* out, size_t cap, const char* name) {
    snprintf(out, cap, "%s", name && name[0] ? name : "Object");
    for (char* p = out; *p; p++)
        if (*p == ' ' || *p == '.' || *p == ':' || *p == '/') *p = '_';
}

static bool sibling_taken(const ExpObj* e, int n, int parent, const char* name) {
    for (int i = 0; i < n; i++)
        if (e[i].parent == parent && strcmp(e[i].name, name) == 0) return true;
    return false;
}

static int obj_depth(const Scene* s, int i) {
    int d = 0;
    for (int p = s->objects[i].parent; p >= 0 && p < s->object_count && d <= s->object_count; p = s->objects[p].parent) d++;
    return d;
}

static const Scene* g_sort_scene;
static int cmp_obj_depth(const void* x, const void* y) {
    int a = *(const int*)x, b = *(const int*)y;
    int da = obj_depth(g_sort_scene, a), db = obj_depth(g_sort_scene, b);
    return da != db ? (da < db ? -1 : 1) : (a < b ? -1 : a > b);
}

static bool deforms(const Scene* s, const Object* o, const IoExportOptions* opt) {
    if (o->type != OBJ_MESH || !opt->apply_deform) return false;
    int i = (int)(o - s->objects);
    // S41: the simulations that move a mesh's vertices (their caches) are written every frame too
    static const int sims[] = { MOD_CLOTH, MOD_SOFTBODY, MOD_ROPE, MOD_LIQUID, MOD_VOXEL_FLUID, MOD_GRANULAR_TERRAIN };
    for (size_t k = 0; k < sizeof sims / sizeof sims[0]; k++)
        if (mods_find(s, i, sims[k]) >= 0) return true;
    // Shape keys move the vertices too (their values may be animated or driven; frames that do not change are not stored
    // again, so a mesh with still keys comes back with them)
    if (o->mesh >= 0 && o->mesh < s->mesh_cap && shapekeys_active(&s->meshes[o->mesh])) return true;
    return (o->cache_modifier && o->cache_on) || object_deform_armature(s, o) >= 0 || liquid_is_domain(s, i);
}

static void topo_free(Topo* t) {
    free(t->fi), free(t->fc), free(t->corner), free(t->face), free(t->uv), free(t->uvi);
    memset(t, 0, sizeof *t);
}

static bool topo_build(const Mesh* m, bool triangulate, bool uvs, Topo* t) {
    memset(t, 0, sizeof *t);
    uint32_t nfc = 0, nfi = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t n = m->face_size[f];
        nfc += triangulate ? n - 2 : 1;
        nfi += triangulate ? 3 * (n - 2) : n;
    }
    t->fi = malloc(sizeof *t->fi * (nfi ? nfi : 1));
    t->fc = malloc(sizeof *t->fc * (nfc ? nfc : 1));
    t->corner = malloc(sizeof *t->corner * (nfi ? nfi : 1));
    t->face = malloc(sizeof *t->face * (nfc ? nfc : 1));
    if (!t->fi || !t->fc || !t->corner || !t->face) {
        topo_free(t);
        return false;
    }
    uint32_t q = 0, k = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        if (!triangulate || n == 3) {
            t->face[k] = f;
            t->fc[k++] = (int32_t)n;
            for (uint32_t c = 0; c < n; c++) t->corner[q++] = s + n - 1 - c; // Alembic's order: reversed
            continue;
        }
        // Triangles: a quad along its shorter diagonal (Blender's default), larger faces as a fan
        uint32_t tri[64][3], nt = 0;
        if (n == 4) {
            vec3 p0 = m->co[m->loops[s]], p1 = m->co[m->loops[s + 1]], p2 = m->co[m->loops[s + 2]], p3 = m->co[m->loops[s + 3]];
            bool d02 = v3_len(v3_sub(p2, p0)) <= v3_len(v3_sub(p3, p1));
            uint32_t a[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } }, b[2][3] = { { 0, 1, 3 }, { 1, 2, 3 } };
            memcpy(tri, d02 ? a : b, sizeof a);
            nt = 2;
        }
        for (uint32_t i = 1; n != 4 && i + 1 < n; i++) {
            if (nt == 64) break;
            tri[nt][0] = 0, tri[nt][1] = i, tri[nt][2] = i + 1;
            nt++;
        }
        for (uint32_t i = 0; i < n - 2; i++) {
            const uint32_t* tr = tri[i < nt ? i : nt - 1];
            t->face[k] = f;
            t->fc[k++] = 3;
            for (int c = 2; c >= 0; c--) t->corner[q++] = s + tr[c];
        }
    }
    t->nfc = k;
    t->nfi = q;
    for (uint32_t i = 0; i < q; i++) t->fi[i] = (int32_t)m->loops[t->corner[i]];
    bool any_uv = false;
    for (uint32_t l = 0; uvs && m->uv && l < m->loop_count && !any_uv; l++) any_uv = m->uv[l][0] != 0 || m->uv[l][1] != 0;
    if (!any_uv) return true;
    // UVs indexed per (vertex, value), in order of first use (Blender's get_uv_sample)
    t->uv = malloc(sizeof *t->uv * (q ? q : 1));
    t->uvi = malloc(sizeof *t->uvi * (q ? q : 1));
    int32_t* head = malloc(sizeof *head * (m->vert_count ? m->vert_count : 1));
    int32_t* next = malloc(sizeof *next * (q ? q : 1));
    uint32_t* owner = malloc(sizeof *owner * (q ? q : 1));
    if (!t->uv || !t->uvi || !head || !next || !owner) {
        free(head), free(next), free(owner);
        free(t->uv), free(t->uvi);
        t->uv = NULL, t->uvi = NULL;
        return true;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) head[v] = -1;
    for (uint32_t i = 0; i < q; i++) {
        uint32_t l = t->corner[i], v = m->loops[l];
        const float* uv = m->uv[l];
        int32_t e = head[v];
        while (e >= 0 && (t->uv[e][0] != uv[0] || t->uv[e][1] != uv[1])) e = next[e];
        if (e < 0) {
            e = (int32_t)t->nuv++;
            t->uv[e][0] = uv[0];
            t->uv[e][1] = uv[1];
            owner[e] = v;
            next[e] = head[v];
            head[v] = e;
        }
        t->uvi[i] = (uint32_t)e;
    }
    free(head), free(next), free(owner);
    return true;
}

static uint64_t topo_key(const Mesh* m, bool triangulate) {
    uint64_t parts[6] = { (uint64_t)(uintptr_t)m, m->revision, m->uv_revision, m->face_count, m->loop_count, triangulate };
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < 6; i++) h = (h ^ parts[i]) * 1099511628211ull;
    return h;
}

// One sample of a mesh: positions, bounds, topology (repeated when unchanged), UVs, normals, face sets.
static bool write_mesh(AwArchive* a, ExpObj* e, const Object* o, const Mesh* m, const IoExportOptions* opt,
                       const float B[9], bool first, IoReport* rep) {
    float* P = malloc(sizeof *P * 3 * (m->vert_count ? m->vert_count : 1));
    if (!P) return false;
    double bb[6] = { DBL_MAX, DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX, -DBL_MAX };
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 c = m->co[v];
        float* p = P + 3 * v;
        p[0] = B[0] * c.x + B[3] * c.y + B[6] * c.z;
        p[1] = B[1] * c.x + B[4] * c.y + B[7] * c.z;
        p[2] = B[2] * c.x + B[5] * c.y + B[8] * c.z;
        for (int k = 0; k < 3; k++) {
            if (p[k] < bb[k]) bb[k] = p[k];
            if (p[k] > bb[3 + k]) bb[3 + k] = p[k];
        }
    }
    if (!m->vert_count) memset(bb, 0, sizeof bb);
    aw_sample(a, e->bnds, bb, 1);
    aw_sample(a, e->P, P, m->vert_count);
    free(P);
    uint64_t key = topo_key(m, opt->triangulate);
    Topo* t = &e->topo;
    bool same = !first && key == e->topo_key && t->fc;
    if (!same) {
        topo_free(t);
        if (!topo_build(m, opt->triangulate, opt->uvs, t)) return false;
        e->topo_key = key;
    }
    if (first) rep->faces += (int)t->nfc, rep->vertices += (int)m->vert_count;
    if (same) {
        aw_sample_repeat(a, e->fi);
        aw_sample_repeat(a, e->fc);
        aw_sample_repeat(a, e->uvv);
        aw_sample_repeat(a, e->uvi);
        for (int k = 0; k < e->nsets; k++) aw_sample_repeat(a, e->sets[k].faces);
    } else {
        aw_sample(a, e->fi, t->fi, t->nfi);
        aw_sample(a, e->fc, t->fc, t->nfc);
        if (e->uvv) {
            static const float zero[2] = { 0, 0 };
            aw_sample(a, e->uvv, t->uv ? (const void*)t->uv : zero, t->uv ? t->nuv : 0);
            aw_sample(a, e->uvi, t->uvi ? (const void*)t->uvi : zero, t->uvi ? t->nfi : 0);
        }
        if (e->nsets) { // the faces of each set (written faces: triangles count apart)
            int32_t* list = malloc(sizeof *list * (t->nfc ? t->nfc : 1));
            for (int k = 0; list && k < e->nsets; k++) {
                uint32_t n = 0;
                for (uint32_t f = 0; f < t->nfc; f++) {
                    int slot = m->face_mat ? m->face_mat[t->face[f]] : 0;
                    if (o->slot_count > 0 && slot >= o->slot_count) slot = o->slot_count - 1;
                    if (slot >= 0 && slot < TL_MAX_SLOTS && e->set_of_slot[slot] == k) list[n++] = (int32_t)f;
                }
                aw_sample(a, e->sets[k].faces, list, n);
            }
            free(list);
        }
    }
    // M6c: attributes in the written order (corners reversed, triangles)
    for (int k = 0; k < e->nattr; k++) {
        const MeshAttr* at = mesh_attr_find(m, e->attr_name[k]);
        int c = e->attr_comps[k], dom = e->attr_domain[k];
        uint32_t n = dom == MESH_ATTR_POINT ? m->vert_count : dom == MESH_ATTR_CORNER ? t->nfi : t->nfc;
        float* v = calloc((size_t)(n ? n : 1) * (size_t)c, sizeof(float));
        if (!v) return false;
        bool valid = at && at->domain == dom && at->comps == c && at->data;
        for (uint32_t i = 0; valid && i < n; i++) {
            uint32_t src = dom == MESH_ATTR_POINT ? i : dom == MESH_ATTR_CORNER ? t->corner[i] : t->face[i];
            if (src < at->count) memcpy(v + (size_t)i * c, at->data + (size_t)src * c, sizeof(float) * c);
        }
        aw_sample(a, e->attr[k], v, n);
        free(v);
    }
    // Shape keys: the Basis and each key's offsets from it (the same vertices as the written mesh, else nothing)
    if (e->sk_basis) {
        const Mesh* b = e->base;
        bool same = b && b->sk && b->vert_count == m->vert_count;
        uint32_t n = same ? b->vert_count : 0;
        float* v = malloc(sizeof(float) * 3 * (n ? n : 1));
        vec3* d = malloc(sizeof(vec3) * (n ? n : 1));
        if (!v || !d) {
            free(v), free(d);
            return false;
        }
        for (uint32_t i = 0; i < n; i++) {
            vec3 c = b->co[i];
            v[3 * i] = B[0] * c.x + B[3] * c.y + B[6] * c.z;
            v[3 * i + 1] = B[1] * c.x + B[4] * c.y + B[7] * c.z;
            v[3 * i + 2] = B[2] * c.x + B[5] * c.y + B[8] * c.z;
        }
        aw_sample(a, e->sk_basis, v, n);
        for (int k = 0; k < e->nsk; k++) {
            if (n) {
                memset(d, 0, sizeof(vec3) * n);
                uint32_t* vi = NULL;
                vec3* dd = NULL;
                uint32_t cnt = same && e->sk_key[k] < b->sk->count ? shapekey_basis_offsets(b, e->sk_key[k], &vi, &dd) : 0;
                for (uint32_t j = 0; j < cnt; j++)
                    if (vi[j] < n) d[vi[j]] = dd[j];
                free(vi), free(dd);
                for (uint32_t i = 0; i < n; i++) {
                    vec3 c = d[i];
                    v[3 * i] = B[0] * c.x + B[3] * c.y + B[6] * c.z;
                    v[3 * i + 1] = B[1] * c.x + B[4] * c.y + B[7] * c.z;
                    v[3 * i + 2] = B[2] * c.x + B[5] * c.y + B[8] * c.z;
                }
            }
            aw_sample(a, e->sk[k], v, n);
        }
        free(v), free(d);
    }
    if (e->N) { // per corner: the face's normal (flat shading), every sample (the faces turn)
        float* nr = malloc(sizeof *nr * 3 * (t->nfi ? t->nfi : 1));
        if (!nr) return false;
        uint32_t q = 0;
        for (uint32_t f = 0; f < t->nfc; f++) {
            vec3 n = mesh_face_normal(m, t->face[f]);
            float fn[3] = { B[0] * n.x + B[3] * n.y + B[6] * n.z, B[1] * n.x + B[4] * n.y + B[7] * n.z,
                            B[2] * n.x + B[5] * n.y + B[8] * n.z };
            for (int32_t c = 0; c < t->fc[f]; c++, q++) memcpy(nr + 3 * q, fn, sizeof fn);
        }
        aw_sample(a, e->N, nr, t->nfi);
        free(nr);
    }
    return true;
}

static void make_mesh(AwArchive* a, ExpObj* e, const Scene* s, const Object* o, const IoExportOptions* opt, uint32_t ts) {
    AwObject* mo = aw_object(a, e->xo, e->name, MESH_META);
    AwProp* geom = aw_compound(a, aw_object_props(mo), ".geom", MESH_GEOM_META);
    e->bnds = aw_scalar(a, geom, ".selfBnds", BOX_META, ABC_F64, 6, ts);
    e->P = aw_array(a, geom, "P", P_META, ABC_F32, 3, ts);
    e->fi = aw_array(a, geom, ".faceIndices", "", ABC_I32, 1, ts);
    e->fc = aw_array(a, geom, ".faceCounts", "", ABC_I32, 1, ts);
    AwProp* arb = aw_compound(a, geom, ".arbGeomParams", "");
    const Mesh* m = &s->meshes[o->mesh];
    e->base = m;
    // M6c: named attributes as geometry parameters (colors rgb / rgba, other UV maps as 2-vectors on the corners)
    for (int i = 0; m->attrs && i < m->attrs->count && e->nattr < 32; i++) {
        const MeshAttr* at = &m->attrs->items[i];
        if (!at->data || at->name[0] == '.' || at->name[0] == '_' || at->count != mesh_attr_domain_count(m, at->domain) ||
            at->domain == MESH_ATTR_EDGE || at->btype == MATTR_B_INT16_2D)
            continue;
        char nm[64], meta[256];
        valid_name(nm, sizeof nm, at->name);
        if (strcmp(nm, "uv") == 0 || strcmp(nm, "N") == 0) continue;
        const char* scope = at->domain == MESH_ATTR_POINT ? "vtx" : at->domain == MESH_ATTR_CORNER ? "fvr" : "uni";
        const char* interp = at->comps == 3 && at->is_color ? "rgb" : at->comps == 4 ? "rgba" : at->comps == 1 ? "" : "vector";
        snprintf(meta, sizeof meta, "arrayExtent=1;geoScope=%s;interpretation=%s;isGeomParam=true;podExtent=%d;podName=float32_t", scope,
                 interp, at->comps);
        int k = e->nattr++;
        e->attr[k] = aw_array(a, arb, nm, meta, ABC_F32, at->comps, ts);
        snprintf(e->attr_name[k], sizeof e->attr_name[k], "%s", at->name);
        e->attr_domain[k] = at->domain;
        e->attr_comps[k] = at->comps;
    }
    if (m->sk && m->sk->count > 1) { // shape keys relative to the Basis (an animated mesh is read back as a cache: baked)
        e->sk_basis = aw_array(a, arb, "tlender_shapekey_basis",
                               "arrayExtent=1;geoScope=vtx;interpretation=point;isGeomParam=true;podExtent=3;podName=float32_t", ABC_F32, 3, ts);
        for (int k = 1; k < m->sk->count && e->nsk < 64; k++) {
            const ShapeKey* key = &m->sk->keys[k];
            if (key->relative != 0) continue;
            char nm[96], meta[320];
            snprintf(nm, sizeof nm, "tlender_shapekey_%d", e->nsk);
            char kn[64];
            valid_name(kn, sizeof kn, key->name);
            snprintf(meta, sizeof meta,
                     "arrayExtent=1;geoScope=vtx;interpretation=vector;isGeomParam=true;podExtent=3;podName=float32_t;tlenderKey=%s;tlenderValue=%.9g;tlenderMin=%.9g;tlenderMax=%.9g",
                     kn, (double)key->value, (double)key->slider_min, (double)key->slider_max);
            e->sk[e->nsk] = aw_array(a, arb, nm, meta, ABC_F32, 3, ts);
            e->sk_key[e->nsk++] = k;
        }
    }
    bool any_uv = false;
    for (uint32_t l = 0; opt->uvs && mesh_has_uv(m) && l < m->loop_count && !any_uv; l++) any_uv = m->uv[l][0] != 0 || m->uv[l][1] != 0;
    if (any_uv) {
        AwProp* uv = aw_compound(a, geom, "uv", UV_META);
        e->uvv = aw_array(a, uv, ".vals", UV_META, ABC_F32, 2, ts);
        e->uvi = aw_array(a, uv, ".indices", "", ABC_U32, 1, ts);
    }
    // N only for mostly flat meshes (a smooth one has none, as Blender writes it)
    if (opt->normals && mesh_smooth_face_count(m) * 2 <= m->face_count) e->N = aw_array(a, geom, "N", N_META, ABC_F32, 3, ts);
    if (!opt->materials) return;
    // Face sets: one per slot the faces use, named after the material ("default" without one), sorted by name
    bool used[TL_MAX_SLOTS] = { 0 };
    for (uint32_t f = 0; f < m->face_count; f++) {
        int slot = m->face_mat ? m->face_mat[f] : 0;
        if (o->slot_count > 0 && slot >= o->slot_count) slot = o->slot_count - 1;
        if (slot >= 0 && slot < TL_MAX_SLOTS) used[slot] = true;
    }
    char names[TL_MAX_SLOTS][TL_MAT_NAME_LEN];
    int slots[TL_MAX_SLOTS], n = 0;
    for (int k = 0; k < TL_MAX_SLOTS; k++) {
        if (!used[k] && !(m->face_count == 0 && k == 0)) continue;
        int mi = object_material(o, k);
        valid_name(names[n], sizeof names[n], mi >= 0 ? s->materials[mi].name : "default");
        bool dup = false; // two slots of one material: one face set
        for (int j = 0; j < n && !dup; j++) dup = strcmp(names[j], names[n]) == 0;
        if (dup) continue;
        slots[n++] = k;
    }
    for (int i = 0; i < n; i++) // by name, like Blender's std::map
        for (int j = i + 1; j < n; j++)
            if (strcmp(names[j], names[i]) < 0) {
                char tmp[TL_MAT_NAME_LEN];
                memcpy(tmp, names[i], sizeof tmp);
                memcpy(names[i], names[j], sizeof tmp);
                memcpy(names[j], tmp, sizeof tmp);
                int t = slots[i];
                slots[i] = slots[j];
                slots[j] = t;
            }
    for (int k = 0; k < n; k++) {
        AwObject* so = aw_object(a, mo, names[k], SET_META);
        AwProp* fs = aw_compound(a, aw_object_props(so), ".faceset", SET_GEOM_META);
        AwProp* bnds = aw_scalar(a, fs, ".selfBnds", BOX_META, ABC_F64, 6, ts);
        double inv[6] = { DBL_MAX, DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX, -DBL_MAX };
        aw_sample(a, bnds, inv, 1);
        e->sets[e->nsets].faces = aw_array(a, fs, ".faces", "", ABC_I32, 1, ts);
        e->sets[e->nsets++].slot = slots[k];
    }
    for (int j = 0; j < TL_MAX_SLOTS; j++) { // every slot to the face set of its material's name
        e->set_of_slot[j] = -1;
        if (!used[j]) continue;
        int mi = object_material(o, j);
        char nm[TL_MAT_NAME_LEN];
        valid_name(nm, sizeof nm, mi >= 0 ? s->materials[mi].name : "default");
        for (int k = 0; k < n; k++)
            if (strcmp(names[k], nm) == 0) e->set_of_slot[j] = (int8_t)k;
    }
}

static void write_camera(AwArchive* a, ExpObj* e, const Scene* s, const Object* o) {
    double fps = s->fps > 0 ? s->fps : 24;
    // Tlender's lens on a 36 mm sensor: Blender's 36 x 24 mm (apertures in cm), Blender's other defaults
    double core[16] = { o->cam_lens_mm, 3.6, 0, 2.4, 0, 1, 0, 0, 0, 0, 2.8, 10, 0, 0.5 / fps, 0.1, 1000 };
    aw_sample(a, e->core, core, 1);
}

bool abc_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    IoExportOptions defo;
    if (!opt) {
        io_format_defaults(&g_io_abc, NULL, &defo);
        opt = &defo;
    }
    bool* mask = io_export_object_mask(s, opt);
    if (!mask) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    int f0 = s->frame_current, f1 = s->frame_current, step = 1;
    if (opt->animation) io_export_frames(s, opt, &f0, &f1, &step);
    int nframes = (f1 - f0) / step + 1;
    double fps = s->fps > 0 ? s->fps : 24;
    char tmp[TL_CACHE_PATH_LEN + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    char date[64];
    time_t now = time(NULL);
    strftime(date, sizeof date, "%a %b %d %H:%M:%S %Y", localtime(&now));
    char meta[512];
    snprintf(meta, sizeof meta,
             "FramesPerTimeUnit=%f;_ai_AlembicVersion=Alembic 1.8.3 (Tlender);_ai_Application=Tlender;_ai_DateWritten=%s;"
             "_ai_Description=unknown",
             fps, date);
    AwArchive* a = aw_create(tmp, meta);
    if (!a) {
        free(mask);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Não foi possível criar o arquivo."));
        return false;
    }
    uint32_t ts = 0;
    if (nframes > 1) {
        double t = f0 / fps;
        ts = aw_add_time_sampling(a, step / fps, &t, 1);
    }
    AwProp* child_bnds = aw_scalar(a, aw_object_props(aw_top(a)), ".childBnds", BOX_META, ABC_F64, 6, ts);
    // Objects, parents first
    int* order = malloc(sizeof *order * (size_t)(s->object_count ? s->object_count : 1));
    ExpObj* e = calloc((size_t)(s->object_count ? s->object_count : 1), sizeof *e);
    int* exp_of = malloc(sizeof *exp_of * (size_t)(s->object_count ? s->object_count : 1));
    bool ok = order && e && exp_of;
    int n = 0;
    for (int i = 0; ok && i < s->object_count; i++) {
        order[n++] = i;
        exp_of[i] = -1;
    }
    g_sort_scene = s;
    if (ok) qsort(order, (size_t)n, sizeof *order, cmp_obj_depth);
    int count = 0;
    PartObj parts[64];
    for (int k = 0; ok && k < n; k++) {
        int i = order[k];
        const Object* o = &s->objects[i];
        if (!mask[i]) continue;
        ExpObj* x = &e[count];
        x->index = i;
        x->parent = o->parent >= 0 && o->parent < s->object_count ? exp_of[o->parent] : -1;
        char base[TL_NAME_LEN];
        valid_name(base, sizeof base, o->name);
        snprintf(x->name, sizeof x->name, "%s", base);
        for (int d = 1; sibling_taken(e, count, x->parent, x->name); d++) snprintf(x->name, sizeof x->name, "%.50s_%d", base, d);
        x->xo = aw_object(a, x->parent >= 0 ? e[x->parent].xo : aw_top(a), x->name, XFORM_META);
        AwProp* top = aw_object_props(x->xo);
        x->xform = aw_compound(a, top, ".xform", "schema=AbcGeom_Xform_v3");
        x->inherits = aw_scalar(a, x->xform, ".inherits", "", ABC_BOOL, 1, ts);
        x->ops = aw_scalar(a, x->xform, ".ops", "", ABC_U8, 1, 0);
        x->vals = aw_scalar(a, x->xform, ".vals", "", ABC_F64, 16, ts);
        x->ident = aw_scalar(a, x->xform, "isNotConstantIdentity", "", ABC_BOOL, 1, 0);
        x->visible = aw_scalar(a, top, "visible", "", ABC_I8, 1, ts);
        uint8_t yes = 1;
        aw_sample(a, x->ident, &yes, 1);
        if (object_has_mesh(o) && o->mesh < s->mesh_cap && s->meshes[o->mesh].used) {
            x->animated = deforms(s, o, opt) && nframes > 1;
            make_mesh(a, x, s, o, opt, ts);
            rep->meshes++;
        } else if (o->type == OBJ_CAMERA) {
            AwObject* co = aw_object(a, x->xo, x->name, CAM_META);
            AwProp* geom = aw_compound(a, aw_object_props(co), ".geom", "schema=AbcGeom_Camera_v1");
            x->core = aw_scalar(a, geom, ".core", "", ABC_F64, 16, ts);
            rep->cameras++;
        }
        exp_of[i] = count++;
    }
    // S41: the particles of each exported emitter, a Points object under an Xform of their own at the top
    int npart = 0;
    for (int i = 0; ok && i < s->object_count; i++) {
        int sys[8];
        if (!mask[i] || particles_systems_of(s, i, sys, 8) <= 0 || npart >= 64) continue;
        PartObj* po = &parts[npart++];
        po->object = i;
        char nm[TL_NAME_LEN + 16];
        snprintf(nm, sizeof nm, "%s_particulas", s->objects[i].name);
        valid_name(po->name, sizeof po->name, nm);
        AwObject* xo = aw_object(a, aw_top(a), po->name, XFORM_META);
        AwProp* xf = aw_compound(a, aw_object_props(xo), ".xform", "schema=AbcGeom_Xform_v3");
        AwProp* inh = aw_scalar(a, xf, ".inherits", "", ABC_BOOL, 1, 0);
        uint8_t one = 1;
        aw_sample(a, inh, &one, 1);
        AwObject* pobj = aw_object(a, xo, po->name, POINTS_META);
        AwProp* geom = aw_compound(a, aw_object_props(pobj), ".geom", POINTS_GEOM_META);
        po->bnds = aw_scalar(a, geom, ".selfBnds", BOX_META, ABC_F64, 6, ts);
        po->P = aw_array(a, geom, "P", P_META, ABC_F32, 3, ts);
        po->id = aw_array(a, geom, "id", "", ABC_U64, 1, ts);
        AwProp* arb = aw_compound(a, geom, ".arbGeomParams", "");
        po->radius = aw_array(a, arb, "radius", "arrayExtent=1;geoScope=vtx;interpretation=;isGeomParam=true;podExtent=1;podName=float32_t",
                              ABC_F32, 1, ts);
        rep->objects++;
    }
    free(order);
    // Frames
    float B[9];
    {
        float R[9];
        abc_axes_matrix(opt->forward, opt->up, R);
        for (int c = 0; c < 3; c++) // the inverse of a rotation: its transpose
            for (int r = 0; r < 3; r++) B[c * 3 + r] = R[r * 3 + c];
    }
    DM A = abc_dm_from_mat4(io_axis_to_tlender(opt->forward, opt->up)), Ainv;
    abc_dm_inverse(&A, &Ainv);
    double scale = opt->scale > 0 ? opt->scale : 1;
    DM* wf = malloc(sizeof *wf * (size_t)(count ? count : 1));
    ok = ok && wf;
    int saved = s->frame_current;
    for (int fi = 0; ok && fi < nframes; fi++) {
        int f = f0 + fi * step;
        if (nframes > 1 || f != s->frame_current) {
            s->frame_current = f;
            anim_evaluate_scene(s, (float)f);
            scene_evaluate(s, -1);
        }
        double inv_box[6] = { DBL_MAX, DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX, -DBL_MAX };
        aw_sample(a, child_bnds, inv_box, 1);
        for (int k = 0; k < count; k++) {
            ExpObj* x = &e[k];
            const Object* o = &s->objects[x->index];
            // the file's world: S * A^-1 * W * A (cameras: S * A^-1 * W, to Maya's orientation)
            DM w = abc_dm_from_mat4(object_matrix(o));
            DM r = abc_dm_mul(&Ainv, &w);
            if (o->type != OBJ_CAMERA) r = abc_dm_mul(&r, &A);
            for (int i = 0; i < 15; i++)
                if (i % 4 != 3) r.m[i] *= scale;
            wf[k] = r;
            DM local = r;
            if (x->parent >= 0) {
                DM pinv;
                abc_dm_inverse(&wf[x->parent], &pinv);
                local = abc_dm_mul(&pinv, &r);
            }
            for (int i = 0; i < 16; i++) {
                if (fabs(local.m[i]) < 1e-15) local.m[i] = 0;
                if (fi == 0) x->first[i] = local.m[i];
                else if (local.m[i] != x->first[i]) x->changed[i] = true;
            }
            uint8_t inherit = 1, op = 0x30; // one matrix operation
            int8_t vis = o->visible ? 1 : 0;
            aw_sample(a, x->inherits, &inherit, 1);
            aw_sample(a, x->ops, &op, 1);
            aw_sample(a, x->vals, local.m, 1);
            aw_sample(a, x->visible, &vis, 1);
            if (x->core) write_camera(a, x, s, o);
            if (x->P && (fi == 0 || x->animated)) {
                const Mesh* m = io_export_mesh(s, o, opt);
                if (!m || !write_mesh(a, x, o, m, opt, B, fi == 0, rep)) ok = false;
            }
        }
        if (npart) { // S41: the particles at this frame (the render's spheres)
            ParticleSpheres sp;
            memset(&sp, 0, sizeof sp);
            particles_render_spheres(s, true, &sp);
            for (int k = 0; k < npart; k++) {
                PartObj* po = &parts[k];
                int n = 0;
                for (int j = 0; j < sp.count; j++) n += sp.object[j] == po->object;
                float* P = malloc(sizeof(float) * 3 * (size_t)(n ? n : 1));
                float* r = malloc(sizeof(float) * (size_t)(n ? n : 1));
                uint64_t* id = malloc(sizeof(uint64_t) * (size_t)(n ? n : 1));
                if (!P || !r || !id) {
                    free(P), free(r), free(id);
                    ok = false;
                    break;
                }
                double bb[6] = { DBL_MAX, DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX, -DBL_MAX };
                int q = 0;
                for (int j = 0; j < sp.count; j++) {
                    if (sp.object[j] != po->object) continue;
                    const float* c = sp.data + 4 * j;
                    float* p = P + 3 * q;
                    p[0] = (float)scale * (B[0] * c[0] + B[3] * c[1] + B[6] * c[2]);
                    p[1] = (float)scale * (B[1] * c[0] + B[4] * c[1] + B[7] * c[2]);
                    p[2] = (float)scale * (B[2] * c[0] + B[5] * c[1] + B[8] * c[2]);
                    for (int kk = 0; kk < 3; kk++) {
                        if (p[kk] < bb[kk]) bb[kk] = p[kk];
                        if (p[kk] > bb[3 + kk]) bb[3 + kk] = p[kk];
                    }
                    r[q] = (float)scale * c[3];
                    id[q] = (uint64_t)q;
                    q++;
                }
                if (!q) memset(bb, 0, sizeof bb);
                aw_sample(a, po->bnds, bb, 1);
                aw_sample(a, po->P, P, (uint64_t)q);
                aw_sample(a, po->id, id, (uint64_t)q);
                aw_sample(a, po->radius, r, (uint64_t)q);
                free(P), free(r), free(id);
            }
            particles_spheres_free(&sp);
        }
    }
    if (s->frame_current != saved || nframes > 1) {
        s->frame_current = saved;
        anim_evaluate_scene(s, (float)saved);
        scene_evaluate(s, -1);
    }
    // .animChans: the matrix channels that change (Blender's exporter writes it with the samples)
    for (int k = 0; ok && k < count; k++) {
        uint32_t ch[16], nc = 0;
        for (uint32_t i = 0; i < 16; i++)
            if (e[k].changed[i]) ch[nc++] = i;
        if (!nc) continue;
        AwProp* p = aw_array(a, e[k].xform, ".animChans", "", ABC_U32, 1, ts);
        aw_sample(a, p, ch, nc);
    }
    rep->objects = count;
    rep->frames = nframes;
    for (int k = 0; k < count; k++) rep->materials += e[k].nsets;
    free(wf);
    for (int k = 0; e && k < count; k++) topo_free(&e[k].topo);
    free(e);
    free(exp_of);
    free(mask);
    if (!ok) {
        aw_abort(a);
        tl_remove_file(tmp);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    if (!aw_close(a)) {
        tl_remove_file(tmp);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Erro ao gravar o arquivo."));
        return false;
    }
    abc_cache_close(path); // a mapped archive can't be replaced; the caches read the new file
    if (!tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Não foi possível substituir o arquivo."));
        return false;
    }
    rep->seconds = tl_time_seconds() - t0;
    return true;
}
