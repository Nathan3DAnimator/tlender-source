// FBX import: the document (io_fbx_read.c) turned into a scene the way Blender's importer (io_import_scene_fbx) does it,
// so a file gives the same objects, bones and animation in both programs:
// - GlobalSettings: unit (UnitScaleFactor / 100 = meters), axes (Up/Front/Coord), frame rate.
// - Models: the Maya transform order (T Roff Rp Rpre R Rpost^-1 Rp^-1 Soff Sp S Sp^-1, geometric transforms not
//   inherited), pre/post rotations and the rotation order only with RotationActive; the global matrix goes on the
//   roots, cameras and lights get Blender's -Z correction (their children the inverse).
// - Bones: LimbNode models; an armature is the Null above them (else one is inserted); non-bone nodes between bones become
//   bones; rest poses from the clusters' TransformLink, else the BindPose, else the node's transform; a bone's length is
//   the average distance to its child bones (the parent's for leaves), connected when a child's head is on the tail.
//   Skinned meshes move under their armature with Blender's parent inverse; clusters become vertex groups.
// - Animation: one action per stack / layer / object, every transform curve sampled at the union of the key times
//   (linear in between) and baked through the full transform into loc / rot / scale keys, linear.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#ifdef _WIN32 // (windows.h would clash with rig.h's DriverType)
__declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int cp, unsigned long flags, const char* s, int n,
                                                        wchar_t* w, int wn);
__declspec(dllimport) int __stdcall CreateDirectoryW(const wchar_t* path, void* security);
__declspec(dllimport) unsigned long __stdcall GetLastError(void);
#endif

#include "action.h"
#include "anim.h"
#include "armature.h"
#include "i18n.h"
#include "tasks.h"
#include "io_fbx_internal.h"
#include "pose_ref.h"
#include "rig.h"
#include "shapekey.h"
#include "skeleton_lib.h"

#define FX_NONE (-1)

// ---------------------------------------------------------------------------------------------------------------------
// Objects and connections
// ---------------------------------------------------------------------------------------------------------------------

typedef struct FxObj {
    const FbxNode* n;
    int64_t uid;
    const char* kind;      // node name: Model, Geometry, Material...
    const char* sub;       // the third property: Mesh, LimbNode, Null, Cluster, BindPose... ("" if none)
    char name[TL_NAME_LEN];
} FxObj;

typedef struct FxConn {
    int src, dst;          // object indices; -2: the root (uid 0); -1: unknown
    bool op;               // OP (to a property) or OO
    const char* prop;      // OP: the property name
} FxConn;

typedef struct FxTemplate {
    const char* type;      // ObjectType: Model, Material...
    const char* cls;       // PropertyTemplate: FbxNode, FbxSurfacePhong... (leading K stripped)
    const FbxNode* props;  // its Properties70
} FxTemplate;

typedef struct FxProps {
    const FbxNode* own;    // the object's Properties70
    const FbxNode* tmpl;   // its template's (may be NULL)
} FxProps;

typedef struct FxXform {
    double loc[3], rot[3], sca[3], geom_loc[3], geom_rot[3], geom_sca[3];
    double rot_ofs[3], rot_piv[3], sca_ofs[3], sca_piv[3], pre_rot[3], pst_rot[3];
    int order[3];
} FxXform;

typedef struct FxSetup {
    int arm;               // armature node
    dmat4 mmat, amat;
    bool has_amat;
} FxSetup;

typedef struct FxCluster {
    int obj;               // the Cluster
    int* meshes;           // mesh nodes it deforms
    int nmesh;
} FxCluster;

// Blender's FbxImportHelperNode
typedef struct FxNode {
    int obj;               // its Model, -1: the root or an inserted armature
    char name[TL_NAME_LEN];
    const char* type;      // the Model's type (Null, LimbNode, Mesh, Camera, Light, Root...)
    bool is_root, is_bone, is_armature, has_bone_children;
    int parent;
    int* kids;
    int nkids, capkids;
    bool has_xf;
    FxXform xf;
    dmat4 matrix, matrix_as_parent, matrix_geom; // valid with has_xf
    bool has_pre, has_post, has_bind, has_comp;
    dmat4 pre, post, bind, comp;
    int data;              // the connected Geometry / NodeAttribute object, -1
    int armature;          // bones: their armature node
    FxCluster* clusters;
    int ncl;
    int* meshes;           // armatures: the skinned mesh nodes
    int nmeshes;
    FxSetup* setups;       // meshes: per armature, the bind matrices
    int nsetup;
    // Output
    int tl;                // object in the import scene (bones: the armature's), -1
    int bone;              // bones: index in the armature
    char bone_name[TL_BONE_NAME_LEN];
    dmat4 bone_child_matrix;
    bool built;
    bool end_tip;          // an RGB MoCap "<bone>_end" leaf: gives its parent its length, not made (keep_end_bones: hidden)
} FxNode;

typedef struct Ctx {
    FbxDoc doc;
    const IoImportOptions* opt;
    IoReport* rep;
    Scene* s;              // the import scene
    char dir[TL_IMAGE_PATH_LEN], base[TL_IMAGE_PATH_LEN]; // the file's folder and name without extension
    bool tlender_file;     // written by Tlender: bone lengths in the LimbNode Size
    bool rgbmocap;         // written by the RGB MoCap (Creator "RGB MoCap", plan RG item RG6): see rgbmocap_finish
    int end_tips;          // its "_end" leaves made into their parents' lengths
    FxObj* objs;
    int nobj;
    int* hash;             // uid -> object index (open addressing)
    int hash_cap;
    FxConn* conns;
    int nconn;
    int* out_start;        // per object, its connections as source / as destination (indices into conns)
    int* out_list;
    int* in_start;
    int* in_list;
    FxTemplate* tmpls;
    int ntmpl;
    dmat4 global;          // Scale(global scale) * axis conversion
    double global_scale;
    double fps;
    int64_t ktime;         // ticks per second of the file's times
    FxNode* nodes;
    int nnode, capnode;
    int* node_of;          // per object: its helper node (Models), -1
    int* mesh_of;          // per Geometry object: the Tlender mesh, -1 (-2: not a mesh)
    int* chan_key;         // per BlendShapeChannel object: its shape key (mesh * 65536 + key), -1
    int* mat_of;           // per Material object: the Tlender material, -1
    int missing_images, embedded_images, approx_textures, ignored_links, shape_keys, vertex_colors, area_lights;
    int geom_transforms, skipped_faces, unsupported_geoms, curves_other, ignored_rigged_anim;
    int extracted_failed;
    char ignored_props[256];
    bool oom;
} Ctx;

static void note(char* list, size_t cap, const char* name) {
    if (strstr(list, name)) return;
    size_t n = strlen(list);
    if (n + strlen(name) + 3 < cap) snprintf(list + n, cap - n, "%s%s", n ? ", " : "", name);
}

static uint32_t uid_hash(int64_t uid) {
    uint64_t x = (uint64_t)uid * 0x9E3779B97F4A7C15ull;
    return (uint32_t)(x >> 32);
}

static int obj_find(const Ctx* c, int64_t uid) {
    if (!c->hash_cap) return -1;
    uint32_t mask = (uint32_t)c->hash_cap - 1;
    for (uint32_t h = uid_hash(uid) & mask;; h = (h + 1) & mask) {
        int i = c->hash[h];
        if (i < 0) return -1;
        if (c->objs[i].uid == uid) return i;
    }
}

static bool index_objects(Ctx* c, const FbxNode* objects) {
    int n = 0;
    for (const FbxNode* o = objects ? objects->child : NULL; o; o = o->next) n++;
    c->objs = calloc((size_t)n + 1, sizeof *c->objs);
    c->hash_cap = 16;
    while (c->hash_cap < n * 2) c->hash_cap *= 2;
    c->hash = malloc(sizeof *c->hash * (size_t)c->hash_cap);
    if (!c->objs || !c->hash) return false;
    for (int i = 0; i < c->hash_cap; i++) c->hash[i] = -1;
    uint32_t mask = (uint32_t)c->hash_cap - 1;
    for (const FbxNode* o = objects ? objects->child : NULL; o; o = o->next) {
        const FbxProp* id = fbx_prop(o, 0);
        if (!id || (id->type != 'L' && id->type != 'I')) continue;
        FxObj* x = &c->objs[c->nobj];
        x->n = o;
        x->uid = id->i;
        x->kind = o->name;
        x->sub = fbx_prop_str(fbx_prop(o, 2));
        fbx_name_class(fbx_prop(o, 1), x->name, sizeof x->name, NULL, 0);
        if (obj_find(c, x->uid) >= 0) continue; // a repeated id: the first one wins
        uint32_t h = uid_hash(x->uid) & mask;
        while (c->hash[h] >= 0) h = (h + 1) & mask;
        c->hash[h] = c->nobj++;
    }
    return true;
}

static bool index_connections(Ctx* c, const FbxNode* conns) {
    int n = 0;
    for (const FbxNode* k = conns ? conns->child : NULL; k; k = k->next) n++;
    c->conns = calloc((size_t)n + 1, sizeof *c->conns);
    c->out_start = calloc((size_t)c->nobj + 2, sizeof(int));
    c->in_start = calloc((size_t)c->nobj + 2, sizeof(int));
    c->out_list = malloc(sizeof(int) * ((size_t)n + 1));
    c->in_list = malloc(sizeof(int) * ((size_t)n + 1));
    if (!c->conns || !c->out_start || !c->in_start || !c->out_list || !c->in_list) return false;
    for (const FbxNode* k = conns ? conns->child : NULL; k; k = k->next) {
        if (strcmp(k->name, "C") != 0 && strcmp(k->name, "Connect") != 0) continue;
        const char* type = fbx_prop_str(fbx_prop(k, 0));
        const FbxProp* a = fbx_prop(k, 1);
        const FbxProp* b = fbx_prop(k, 2);
        if (!a || !b || (a->type != 'L' && a->type != 'I') || (b->type != 'L' && b->type != 'I')) continue;
        FxConn* x = &c->conns[c->nconn];
        x->src = a->i == 0 ? -2 : obj_find(c, a->i);
        x->dst = b->i == 0 ? -2 : obj_find(c, b->i);
        x->op = strcmp(type, "OP") == 0;
        x->prop = x->op ? fbx_prop_str(fbx_prop(k, 3)) : "";
        if (!x->op && strcmp(type, "OO") != 0) continue;
        c->nconn++;
    }
    // CSR in file order
    for (int i = 0; i < c->nconn; i++) {
        if (c->conns[i].src >= 0) c->out_start[c->conns[i].src + 1]++;
        if (c->conns[i].dst >= 0) c->in_start[c->conns[i].dst + 1]++;
    }
    for (int i = 0; i < c->nobj; i++) {
        c->out_start[i + 1] += c->out_start[i];
        c->in_start[i + 1] += c->in_start[i];
    }
    int* fo = calloc((size_t)c->nobj + 1, sizeof(int));
    int* fi = calloc((size_t)c->nobj + 1, sizeof(int));
    if (!fo || !fi) {
        free(fo);
        free(fi);
        return false;
    }
    for (int i = 0; i < c->nconn; i++) {
        int s = c->conns[i].src, d = c->conns[i].dst;
        if (s >= 0) c->out_list[c->out_start[s] + fo[s]++] = i;
        if (d >= 0) c->in_list[c->in_start[d] + fi[d]++] = i;
    }
    free(fo);
    free(fi);
    return true;
}

#define FOR_OUT(c, o, k) for (int k##_i = (c)->out_start[o], k; k##_i < (c)->out_start[(o) + 1] && ((k = (c)->out_list[k##_i]), 1); k##_i++)
#define FOR_IN(c, o, k) for (int k##_i = (c)->in_start[o], k; k##_i < (c)->in_start[(o) + 1] && ((k = (c)->in_list[k##_i]), 1); k##_i++)

static const char* strip_k(const char* s) { return s[0] == 'K' && s[1] == 'F' && s[2] == 'b' && s[3] == 'x' ? s + 1 : s; }

static void read_templates(Ctx* c) {
    const FbxNode* defs = fbx_find(&c->doc.root, "Definitions");
    int n = 0;
    for (const FbxNode* t = defs ? defs->child : NULL; t; t = t->next)
        if (strcmp(t->name, "ObjectType") == 0)
            for (const FbxNode* p = t->child; p; p = p->next) n += strcmp(p->name, "PropertyTemplate") == 0;
    c->tmpls = calloc((size_t)n + 1, sizeof *c->tmpls);
    if (!c->tmpls) return;
    for (const FbxNode* t = defs ? defs->child : NULL; t; t = t->next) {
        if (strcmp(t->name, "ObjectType") != 0) continue;
        for (const FbxNode* p = t->child; p; p = p->next) {
            if (strcmp(p->name, "PropertyTemplate") != 0) continue;
            FxTemplate* x = &c->tmpls[c->ntmpl++];
            x->type = fbx_prop_str(fbx_prop(t, 0));
            x->cls = strip_k(fbx_prop_str(fbx_prop(p, 0)));
            x->props = fbx_find(p, "Properties70");
        }
    }
}

static FxProps props_of(const Ctx* c, const FbxNode* n, const char* type, const char* cls) {
    FxProps p = { fbx_find(n, "Properties70"), NULL };
    for (int i = 0; i < c->ntmpl; i++)
        if (strcmp(c->tmpls[i].type, type) == 0 && strcmp(c->tmpls[i].cls, strip_k(cls)) == 0) p.tmpl = c->tmpls[i].props;
    return p;
}

// The P entry of a property (user properties, flag 'U', are not the object's own ones), the object's first.
static const FbxNode* p_find(FxProps p, const char* name) {
    for (int k = 0; k < 2; k++) {
        const FbxNode* list = k == 0 ? p.own : p.tmpl;
        for (const FbxNode* e = list ? list->child : NULL; e; e = e->next) {
            if (e->nprops < 5 || strcmp(fbx_prop_str(&e->props[0]), name) != 0) continue;
            if (strchr(fbx_prop_str(&e->props[3]), 'U')) continue;
            return e;
        }
    }
    return NULL;
}

static double p_num(FxProps p, const char* name, double def) { return fbx_prop_num(fbx_prop(p_find(p, name), 4), def); }
static int64_t p_int(FxProps p, const char* name, int64_t def) { return fbx_prop_int(fbx_prop(p_find(p, name), 4), def); }
static bool p_has(FxProps p, const char* name) { return p_find(p, name) != NULL; }

static void p_vec3(FxProps p, const char* name, double* out, double dx, double dy, double dz) {
    const FbxNode* e = p_find(p, name);
    out[0] = fbx_prop_num(fbx_prop(e, 4), dx);
    out[1] = fbx_prop_num(fbx_prop(e, 5), dy);
    out[2] = fbx_prop_num(fbx_prop(e, 6), dz);
}

// ---------------------------------------------------------------------------------------------------------------------
// Transforms
// ---------------------------------------------------------------------------------------------------------------------

static const double DEG = 3.14159265358979323846 / 180.0;

static void read_xform(FxProps p, FxXform* x) {
    p_vec3(p, "Lcl Translation", x->loc, 0, 0, 0);
    p_vec3(p, "Lcl Rotation", x->rot, 0, 0, 0);
    p_vec3(p, "Lcl Scaling", x->sca, 1, 1, 1);
    p_vec3(p, "GeometricTranslation", x->geom_loc, 0, 0, 0);
    p_vec3(p, "GeometricRotation", x->geom_rot, 0, 0, 0);
    p_vec3(p, "GeometricScaling", x->geom_sca, 1, 1, 1);
    p_vec3(p, "RotationOffset", x->rot_ofs, 0, 0, 0);
    p_vec3(p, "RotationPivot", x->rot_piv, 0, 0, 0);
    p_vec3(p, "ScalingOffset", x->sca_ofs, 0, 0, 0);
    p_vec3(p, "ScalingPivot", x->sca_piv, 0, 0, 0);
    static const int orders[7][3] = { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 2, 0 }, { 1, 0, 2 }, { 2, 0, 1 }, { 2, 1, 0 }, { 0, 1, 2 } };
    bool active = p_int(p, "RotationActive", 0) != 0;
    int ord = 0;
    if (active) {
        p_vec3(p, "PreRotation", x->pre_rot, 0, 0, 0);
        p_vec3(p, "PostRotation", x->pst_rot, 0, 0, 0);
        ord = (int)p_int(p, "RotationOrder", 0);
        if (ord < 0 || ord > 6) ord = 0;
    } else {
        memset(x->pre_rot, 0, sizeof x->pre_rot);
        memset(x->pst_rot, 0, sizeof x->pst_rot);
    }
    memcpy(x->order, orders[ord], sizeof x->order);
}

static const int XYZ[3] = { 0, 1, 2 };

// base (what children see) and geom; the node's own matrix is base * geom.
static void xform_matrices(const FxXform* x, dmat4* base, dmat4* geom) {
    dmat4 t = dm_translate(x->loc[0], x->loc[1], x->loc[2]);
    dmat4 roff = dm_translate(x->rot_ofs[0], x->rot_ofs[1], x->rot_ofs[2]);
    dmat4 rp = dm_translate(x->rot_piv[0], x->rot_piv[1], x->rot_piv[2]);
    dmat4 rp_inv = dm_translate(-x->rot_piv[0], -x->rot_piv[1], -x->rot_piv[2]);
    dmat4 pre = dm_euler(XYZ, x->pre_rot[0] * DEG, x->pre_rot[1] * DEG, x->pre_rot[2] * DEG);
    dmat4 r = dm_euler(x->order, x->rot[0] * DEG, x->rot[1] * DEG, x->rot[2] * DEG);
    dmat4 pst_inv = dm_inverse(dm_euler(XYZ, x->pst_rot[0] * DEG, x->pst_rot[1] * DEG, x->pst_rot[2] * DEG));
    dmat4 soff = dm_translate(x->sca_ofs[0], x->sca_ofs[1], x->sca_ofs[2]);
    dmat4 sp = dm_translate(x->sca_piv[0], x->sca_piv[1], x->sca_piv[2]);
    dmat4 sp_inv = dm_translate(-x->sca_piv[0], -x->sca_piv[1], -x->sca_piv[2]);
    dmat4 s = dm_scale(x->sca[0], x->sca[1], x->sca[2]);
    dmat4 m = dm_mul(t, roff);
    m = dm_mul(m, rp);
    m = dm_mul(m, pre);
    m = dm_mul(m, r);
    m = dm_mul(m, pst_inv);
    m = dm_mul(m, rp_inv);
    m = dm_mul(m, soff);
    m = dm_mul(m, sp);
    m = dm_mul(m, s);
    *base = dm_mul(m, sp_inv);
    dmat4 g = dm_translate(x->geom_loc[0], x->geom_loc[1], x->geom_loc[2]);
    g = dm_mul(g, dm_euler(XYZ, x->geom_rot[0] * DEG, x->geom_rot[1] * DEG, x->geom_rot[2] * DEG));
    *geom = dm_mul(g, dm_scale(x->geom_sca[0], x->geom_sca[1], x->geom_sca[2]));
}

// ---------------------------------------------------------------------------------------------------------------------
// Helper hierarchy
// ---------------------------------------------------------------------------------------------------------------------

static int node_new(Ctx* c) {
    if (c->nnode == c->capnode) {
        int cap = c->capnode ? c->capnode * 2 : 64;
        FxNode* n = realloc(c->nodes, sizeof *n * (size_t)cap);
        if (!n) {
            c->oom = true;
            return -1;
        }
        c->nodes = n;
        c->capnode = cap;
    }
    FxNode* x = &c->nodes[c->nnode];
    memset(x, 0, sizeof *x);
    x->obj = x->parent = x->data = x->armature = x->tl = x->bone = FX_NONE;
    x->type = "";
    snprintf(x->name, sizeof x->name, "Unknown");
    return c->nnode++;
}

static void kids_remove(FxNode* p, int child) {
    for (int i = 0; i < p->nkids; i++)
        if (p->kids[i] == child) {
            memmove(p->kids + i, p->kids + i + 1, sizeof(int) * (size_t)(p->nkids - i - 1));
            p->nkids--;
            return;
        }
}

// Blender's parent setter: off the old parent's children, appended to the new one's.
static void set_parent(Ctx* c, int child, int parent) {
    FxNode* x = &c->nodes[child];
    if (x->parent >= 0) kids_remove(&c->nodes[x->parent], child);
    x->parent = parent;
    if (parent < 0) return;
    FxNode* p = &c->nodes[parent];
    if (p->nkids == p->capkids) {
        int cap = p->capkids ? p->capkids * 2 : 4;
        int* k = realloc(p->kids, sizeof(int) * (size_t)cap);
        if (!k) {
            c->oom = true;
            return;
        }
        p->kids = k;
        p->capkids = cap;
    }
    p->kids[p->nkids++] = child;
}

static dmat4 node_matrix(const FxNode* n) {
    dmat4 m = n->has_xf ? n->matrix : dm_identity();
    if (n->has_pre) m = dm_mul(n->pre, m);
    if (n->has_post) m = dm_mul(m, n->post);
    return m;
}

static dmat4 node_bind_matrix(const FxNode* n) {
    dmat4 m = n->has_bind ? n->bind : dm_identity();
    if (n->has_pre) m = dm_mul(n->pre, m);
    if (n->has_post) m = dm_mul(m, n->post);
    return m;
}

static dmat4 world_as_parent(const Ctx* c, int i) {
    dmat4 m = c->nodes[i].parent >= 0 ? world_as_parent(c, c->nodes[i].parent) : dm_identity();
    if (c->nodes[i].has_xf) m = dm_mul(m, c->nodes[i].matrix_as_parent);
    return m;
}

static dmat4 world_matrix(const Ctx* c, int i) {
    dmat4 m = c->nodes[i].parent >= 0 ? world_as_parent(c, c->nodes[i].parent) : dm_identity();
    if (c->nodes[i].has_xf) m = dm_mul(m, c->nodes[i].matrix);
    return m;
}

static bool is_null_type(const char* t) { return strcmp(t, "Null") == 0 || strcmp(t, "Root") == 0; }

static void find_armature_bones(Ctx* c, int i, int arm) {
    for (int k = 0; k < c->nodes[i].nkids; k++) {
        int ch = c->nodes[i].kids[k];
        if (!c->nodes[ch].is_bone) continue;
        c->nodes[ch].armature = arm;
        find_armature_bones(c, ch, arm);
    }
}

static void find_armatures(Ctx* c, int i) {
    bool needs = false;
    for (int k = 0; k < c->nodes[i].nkids && !needs; k++) needs = c->nodes[c->nodes[i].kids[k]].is_bone;
    if (needs) {
        int arm;
        if (is_null_type(c->nodes[i].type)) {
            c->nodes[i].is_armature = true;
            arm = i;
        } else {
            arm = node_new(c);
            if (arm < 0) return;
            snprintf(c->nodes[arm].name, sizeof c->nodes[arm].name, "Armature");
            c->nodes[arm].is_armature = true;
            int n = c->nodes[i].nkids;
            int* tmp = malloc(sizeof(int) * (size_t)(n + 1));
            if (!tmp) {
                c->oom = true;
                return;
            }
            memcpy(tmp, c->nodes[i].kids, sizeof(int) * (size_t)n);
            for (int k = 0; k < n; k++)
                if (c->nodes[tmp[k]].is_bone) set_parent(c, tmp[k], arm);
            free(tmp);
            set_parent(c, arm, i);
        }
        find_armature_bones(c, arm, arm);
    }
    for (int k = 0; k < c->nodes[i].nkids; k++) {
        int ch = c->nodes[i].kids[k];
        if (c->nodes[ch].is_armature || c->nodes[ch].is_bone) continue;
        find_armatures(c, ch);
    }
}

static bool find_bone_children(Ctx* c, int i) {
    bool any = false;
    for (int k = 0; k < c->nodes[i].nkids; k++) any |= find_bone_children(c, c->nodes[i].kids[k]);
    c->nodes[i].has_bone_children = any;
    return c->nodes[i].is_bone || any;
}

static void find_fake_bones(Ctx* c, int i, bool in_armature) {
    FxNode* x = &c->nodes[i];
    if (in_armature && !x->is_bone && x->has_bone_children) {
        x->is_bone = true;
        if (!is_null_type(x->type)) { // the data moves to a new node under the bone
            int n = node_new(c);
            if (n < 0) return;
            x = &c->nodes[i];
            FxNode* y = &c->nodes[n];
            y->obj = x->obj;
            y->data = x->data;
            y->type = x->type;
            memcpy(y->name, x->name, sizeof y->name);
            x->obj = FX_NONE;
            x->data = FX_NONE;
            int cnt = x->nkids;
            int* tmp = malloc(sizeof(int) * (size_t)(cnt + 1));
            if (!tmp) {
                c->oom = true;
                return;
            }
            memcpy(tmp, x->kids, sizeof(int) * (size_t)cnt);
            for (int k = 0; k < cnt; k++) {
                const FxNode* ch = &c->nodes[tmp[k]];
                if (ch->is_bone || ch->has_bone_children) continue;
                set_parent(c, tmp[k], n);
            }
            free(tmp);
            set_parent(c, n, i);
        }
    }
    if (c->nodes[i].is_armature) in_armature = true;
    for (int k = 0; k < c->nodes[i].nkids; k++) find_fake_bones(c, c->nodes[i].kids[k], in_armature);
}

static void make_bind_pose_local(Ctx* c, int i, dmat4 parent) {
    FxNode* x = &c->nodes[i];
    if (x->has_bind) {
        x->bind = dm_mul(dm_inverse(parent), x->bind);
    } else if (x->has_xf) {
        x->bind = x->matrix;
        x->has_bind = true;
    }
    if (x->has_bind) parent = dm_mul(parent, x->bind);
    for (int k = 0; k < c->nodes[i].nkids; k++) make_bind_pose_local(c, c->nodes[i].kids[k], parent);
}

static bool int_add(int** list, int* n, int v) {
    for (int i = 0; i < *n; i++)
        if ((*list)[i] == v) return true;
    int* l = realloc(*list, sizeof(int) * (size_t)(*n + 1));
    if (!l) return false;
    l[(*n)++] = v;
    *list = l;
    return true;
}

static void collect_skeleton_meshes(Ctx* c, int i, int** set, int* n) {
    FxNode* x = &c->nodes[i];
    for (int k = 0; k < x->ncl; k++)
        for (int m = 0; m < x->clusters[k].nmesh; m++)
            if (!int_add(set, n, x->clusters[k].meshes[m])) c->oom = true;
    for (int k = 0; k < c->nodes[i].nkids; k++) {
        int ch = c->nodes[i].kids[k];
        if (!c->nodes[ch].nmeshes) collect_skeleton_meshes(c, ch, set, n);
    }
}

static void collect_armature_meshes(Ctx* c, int i) {
    if (!c->nodes[i].is_armature) {
        for (int k = 0; k < c->nodes[i].nkids; k++) collect_armature_meshes(c, c->nodes[i].kids[k]);
        return;
    }
    dmat4 arm_inv = dm_inverse(world_matrix(c, i));
    int* set = NULL;
    int n = 0;
    for (int k = 0; k < c->nodes[i].nkids; k++) {
        int ch = c->nodes[i].kids[k];
        collect_armature_meshes(c, ch);
        if (!c->nodes[ch].nmeshes) collect_skeleton_meshes(c, ch, &set, &n);
    }
    for (int k = 0; k < n; k++) {
        int m = set[k];
        dmat4 old = c->nodes[m].has_xf ? c->nodes[m].matrix : dm_identity();
        dmat4 nm = dm_mul(arm_inv, world_matrix(c, m));
        c->nodes[m].matrix = nm;
        c->nodes[m].has_xf = true; // (a node without a transform has the identity: now it has this one)
        c->nodes[m].comp = dm_mul(dm_inverse(old), nm);
        c->nodes[m].has_comp = true;
        set_parent(c, m, i);
    }
    free(c->nodes[i].meshes);
    c->nodes[i].meshes = set;
    c->nodes[i].nmeshes = n;
}

static void find_correction_matrix(Ctx* c, int i, const dmat4* parent_corr_inv) {
    FxNode* x = &c->nodes[i];
    if (x->parent >= 0 && c->nodes[x->parent].is_root) {
        x->pre = c->global;
        x->has_pre = true;
    }
    if (parent_corr_inv) {
        x->pre = dm_mul(*parent_corr_inv, x->has_pre ? x->pre : dm_identity());
        x->has_pre = true;
    }
    bool corr = false;
    dmat4 m = dm_identity();
    if (!x->is_bone) {
        if (strcmp(x->type, "Camera") == 0) { // Blender is -Z, FBX is +X: Rotation(-90 deg, Y)
            m = dm_rot_axis(1, -3.14159265358979323846 / 2.0);
            corr = true;
        } else if (strcmp(x->type, "Light") == 0) { // Blender is -Z, FBX is -Y: Rotation(-90 deg, X)
            m = dm_rot_axis(0, -3.14159265358979323846 / 2.0);
            corr = true;
        }
    }
    x->has_post = corr;
    x->post = m;
    dmat4 inv = dm_inverse(m);
    for (int k = 0; k < c->nodes[i].nkids; k++) find_correction_matrix(c, c->nodes[i].kids[k], corr ? &inv : NULL);
}

// ---------------------------------------------------------------------------------------------------------------------
// Meshes
// ---------------------------------------------------------------------------------------------------------------------

typedef struct Layer {
    const FbxNode* n;
    const char* mapping;
    const char* ref;
} Layer;

static Layer layer_info(const FbxNode* n) {
    Layer l = { n, fbx_child_str(n, "MappingInformationType"), fbx_child_str(n, "ReferenceInformationType") };
    return l;
}

// The value index of corner `loop` (polygon `poly`, vertex `vert`) in a layer, -1 when unsupported. index: the
// IndexToDirect array (may be NULL: then Direct, as Blender falls back).
static long layer_index(const Layer* l, const int32_t* index, size_t nindex, size_t loop, size_t poly, size_t vert) {
    size_t at;
    if (strcmp(l->mapping, "ByPolygonVertex") == 0) at = loop;
    else if (strcmp(l->mapping, "ByPolygon") == 0) at = poly;
    else if (strcmp(l->mapping, "ByVertice") == 0 || strcmp(l->mapping, "ByVertex") == 0) at = vert;
    else if (strcmp(l->mapping, "AllSame") == 0) at = 0;
    else return -1;
    if (index && strcmp(l->ref, "Direct") != 0) {
        if (at >= nindex) return -1;
        return index[at];
    }
    return (long)at;
}

// Arrays of a geometry, decompressed in parallel (each one a separate zlib stream).
typedef struct ArrayJob {
    const FbxProp* p;
    bool f64;
    void* out;
    size_t count;
} ArrayJob;

static void array_job(void* arg, int i) {
    ArrayJob* j = &((ArrayJob*)arg)[i];
    if (!j->p) return;
    if (j->f64) j->out = fbx_array_f64(j->p, &j->count);
    else j->out = fbx_array_i32(j->p, &j->count);
}

// Builds the Tlender mesh of a Geometry (once per geometry). Returns the mesh slot, -1 when not a mesh.
// Blend shapes (Blender's blen_read_shapes): every Shape geometry under a BlendShapeChannel under a BlendShape of the
// mesh becomes a shape key named after the channel: the mesh's vertices plus the shape's offsets at its Indexes, valued
// DeformPercent / 100.
static void read_blend_shapes(Ctx* c, int gi, int mi) {
    Mesh* m = &c->s->meshes[mi];
    vec3* p = NULL;
    FOR_IN(c, gi, kb) {
        int bs = c->conns[kb].src;
        if (bs < 0 || c->conns[kb].op || strcmp(c->objs[bs].kind, "Deformer") != 0 || strcmp(c->objs[bs].sub, "BlendShape") != 0) continue;
        FOR_IN(c, bs, kc) {
            int ch = c->conns[kc].src;
            if (ch < 0 || c->conns[kc].op || strcmp(c->objs[ch].kind, "Deformer") != 0 || strcmp(c->objs[ch].sub, "BlendShapeChannel") != 0)
                continue;
            FOR_IN(c, ch, ks) {
                int sh = c->conns[ks].src;
                if (sh < 0 || c->conns[ks].op || strcmp(c->objs[sh].kind, "Geometry") != 0 || strcmp(c->objs[sh].sub, "Shape") != 0) continue;
                size_t ni = 0, nd = 0;
                int32_t* idx = fbx_array_i32(fbx_prop(fbx_find(c->objs[sh].n, "Indexes"), 0), &ni);
                double* d = fbx_array_f64(fbx_prop(fbx_find(c->objs[sh].n, "Vertices"), 0), &nd);
                if (!p) p = malloc(sizeof *p * (m->vert_count ? m->vert_count : 1));
                if (idx && d && p && nd >= ni * 3 && m->vert_count) {
                    if (!m->sk && shapekey_add(m, "Basis", false) < 0) break;
                    int k = shapekey_add(m, c->objs[ch].name, false);
                    if (k >= 0) {
                        memcpy(p, m->co, sizeof *p * m->vert_count);
                        for (size_t i = 0; i < ni; i++)
                            if (idx[i] >= 0 && (uint32_t)idx[i] < m->vert_count)
                                p[idx[i]] = v3_add(p[idx[i]], v3((float)d[i * 3], (float)d[i * 3 + 1], (float)d[i * 3 + 2]));
                        shapekey_set_positions(m, k, p);
                        FxProps pr = props_of(c, c->objs[ch].n, "Deformer", "FbxBlendShapeChannel");
                        const FbxProp* dp = fbx_prop(fbx_find(c->objs[ch].n, "DeformPercent"), 0); // the channel's own value
                        m->sk->keys[k].value = (float)(fbx_prop_num(dp, p_num(pr, "DeformPercent", 0.0)) / 100.0);
                        c->chan_key[ch] = mi * 65536 + k;
                        c->rep->shape_keys++;
                    }
                }
                free(idx);
                free(d);
                break; // one shape per channel (in-betweens are not read)
            }
        }
    }
    if (m->sk) m->sk->active = 0;
    free(p);
}

static int read_mesh(Ctx* c, int gi) {
    if (c->mesh_of[gi] != -1) return c->mesh_of[gi] >= 0 ? c->mesh_of[gi] : -1;
    const FxObj* g = &c->objs[gi];
    if (strcmp(g->sub, "Mesh") != 0) {
        c->mesh_of[gi] = -2;
        c->unsupported_geoms++;
        return -1;
    }
    const FbxNode* gn = g->n;
    // Layers: the first UV layer, materials, smoothing, normals (only to tell smooth from flat without smoothing)
    const FbxNode* uv_n = fbx_find(gn, "LayerElementUV");
    const FbxNode* mat_n = fbx_find(gn, "LayerElementMaterial");
    const FbxNode* sm_n = fbx_find(gn, "LayerElementSmoothing");
    const FbxNode* nrm_n = fbx_find(gn, "LayerElementNormal");
    if (fbx_find(gn, "LayerElementColor")) c->vertex_colors++;
    Layer uvl = layer_info(uv_n), matl = layer_info(mat_n), sml = layer_info(sm_n), nrml = layer_info(nrm_n);
    bool sm_known = sm_n && (strcmp(sml.mapping, "ByPolygon") == 0 || strcmp(sml.mapping, "ByEdge") == 0);
    if (sm_known || !c->opt->smooth_from_normals) nrm_n = NULL;
    ArrayJob jobs[8] = {
        { fbx_prop(fbx_find(gn, "Vertices"), 0), true, NULL, 0 },
        { fbx_prop(fbx_find(gn, "PolygonVertexIndex"), 0), false, NULL, 0 },
        { uv_n ? fbx_prop(fbx_find(uv_n, "UV"), 0) : NULL, true, NULL, 0 },
        { uv_n ? fbx_prop(fbx_find(uv_n, "UVIndex"), 0) : NULL, false, NULL, 0 },
        { mat_n ? fbx_prop(fbx_find(mat_n, "Materials"), 0) : NULL, false, NULL, 0 },
        { sm_n ? fbx_prop(fbx_find(sm_n, "Smoothing"), 0) : NULL, false, NULL, 0 },
        { nrm_n ? fbx_prop(fbx_find(nrm_n, "Normals"), 0) : NULL, true, NULL, 0 },
        { nrm_n ? fbx_prop(fbx_find(nrm_n, "NormalsIndex"), 0) : NULL, false, NULL, 0 },
    };
    tl_parallel_for(8, array_job, jobs);
    double* verts = jobs[0].out;
    int32_t* pvi = jobs[1].out;
    double* uv = jobs[2].out;
    int32_t* uvi = jobs[3].out;
    int32_t* mats = jobs[4].out;
    int32_t* smooth = jobs[5].out;
    double* nrm = jobs[6].out;
    int32_t* nrmi = jobs[7].out;
    size_t nv3 = jobs[0].count, npvi = jobs[1].count, nuv = jobs[2].count, nuvi = jobs[3].count, nmat = jobs[4].count;
    size_t nsm = jobs[5].count, nnrm = jobs[6].count, nnrmi = jobs[7].count;
    int mi = scene_alloc_mesh(c->s);
    if (mi < 0) {
        for (int k = 0; k < 8; k++) free(jobs[k].out);
        c->oom = true;
        return -1;
    }
    c->mesh_of[gi] = mi;
    Mesh* m = &c->s->meshes[mi];
    size_t nv = nv3 / 3;
    for (size_t i = 0; i < nv; i++) mesh_add_vert(m, v3((float)verts[i * 3], (float)verts[i * 3 + 1], (float)verts[i * 3 + 2]));
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = false;
    free(verts);
    bool smooth_by_poly = smooth && strcmp(sml.mapping, "ByPolygon") == 0;

    uint32_t tmp_cap = 64;
    uint32_t* face = malloc(sizeof *face * tmp_cap);
    float (*fuv)[2] = malloc(sizeof *fuv * tmp_cap);
    size_t start = 0, poly = 0;
    for (size_t i = 0; i < npvi && face && fuv; i++) {
        if (pvi[i] >= 0) continue;
        size_t n = i + 1 - start;
        bool ok = n >= 3;
        if (n > tmp_cap) {
            while (tmp_cap < n) tmp_cap *= 2;
            uint32_t* nf = realloc(face, sizeof *face * tmp_cap);
            float (*nu)[2] = realloc(fuv, sizeof *fuv * tmp_cap);
            if (nf) face = nf;
            if (nu) fuv = nu;
            if (!nf || !nu) {
                c->oom = true;
                break;
            }
        }
        for (size_t k = 0; k < n && ok; k++) {
            int32_t v = pvi[start + k];
            if (v < 0) v = ~v;
            if ((size_t)v >= nv) ok = false;
            face[k] = (uint32_t)v;
            for (size_t j = 0; j < k && ok; j++) ok = face[j] != face[k]; // Blender's validate drops such faces
        }
        if (ok) {
            for (size_t k = 0; k < n; k++) {
                long at = uv ? layer_index(&uvl, uvi, nuvi, start + k, poly, face[k]) : -1;
                if (at >= 0 && (size_t)at * 2 + 1 < nuv) {
                    fuv[k][0] = (float)uv[at * 2];
                    fuv[k][1] = (float)uv[at * 2 + 1];
                } else {
                    fuv[k][0] = fuv[k][1] = 0.0f;
                }
            }
            mesh_add_face_uv(m, face, uv ? (const float(*)[2])fuv : NULL, (uint32_t)n);
            uint32_t f = m->face_count - 1;
            long ma = mats ? layer_index(&matl, NULL, 0, start, poly, 0) : -1;
            int slot = ma >= 0 && (size_t)ma < nmat ? mats[ma] : 0;
            m->face_mat[f] = (uint16_t)(slot < 0 ? 0 : slot > TL_MAX_SLOTS - 1 ? TL_MAX_SLOTS - 1 : slot);
            // Smooth or flat: the smoothing layer by polygon, else the normals; without either smooth (Blender 4.1+;
            // the sharp edges of a smoothing layer by edge are not read)
            m->fflag[f] = MESH_FACE_SMOOTH;
            if (smooth_by_poly) {
                long at = layer_index(&sml, NULL, 0, start, poly, 0);
                bool s = at >= 0 && (size_t)at < nsm && smooth[at] != 0;
                m->fflag[f] = s ? MESH_FACE_SMOOTH : 0;
            } else if (nrm && c->opt->smooth_from_normals) {
                vec3 fn = v3(0, 0, 0);
                for (size_t k = 0; k < n; k++) { // Newell normal
                    vec3 a = m->co[face[k]], b = m->co[face[(k + 1) % n]];
                    fn.x += (a.y - b.y) * (a.z + b.z);
                    fn.y += (a.z - b.z) * (a.x + b.x);
                    fn.z += (a.x - b.x) * (a.y + b.y);
                }
                fn = v3_norm(fn);
                bool all_flat = true;
                for (size_t k = 0; k < n && all_flat; k++) {
                    long at = layer_index(&nrml, nrmi, nnrmi, start + k, poly, face[k]);
                    if (at < 0 || (size_t)at * 3 + 2 >= nnrm) continue;
                    vec3 cn = v3_norm(v3((float)nrm[at * 3], (float)nrm[at * 3 + 1], (float)nrm[at * 3 + 2]));
                    all_flat = v3_dot(cn, fn) > 0.9999f;
                }
                m->fflag[f] = all_flat ? 0 : MESH_FACE_SMOOTH;
            }
        } else {
            c->skipped_faces++;
        }
        start = i + 1;
        poly++;
    }
    free(face);
    free(fuv);
    free(pvi);
    free(uv);
    free(uvi);
    free(mats);
    free(nrm);
    free(nrmi);
    free(smooth);
    mesh_rebuild(m);
    if (uv_n) mesh_uv_changed(m);
    m->refcount = 0;
    c->rep->vertices += (int)m->vert_count;
    c->rep->faces += (int)m->face_count;
    read_blend_shapes(c, gi, mi);
    return mi;
}

// ---------------------------------------------------------------------------------------------------------------------
// Materials and textures
// ---------------------------------------------------------------------------------------------------------------------

static bool file_exists(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static const char* base_name(const char* p) {
    const char* b = p;
    for (const char* q = p; *q; q++)
        if (*q == '/' || *q == '\\') b = q + 1;
    return b;
}

static bool make_dir(const char* path) {
#ifdef _WIN32
    wchar_t w[1024];
    if (!MultiByteToWideChar(65001, 0, path, -1, w, 1024)) return false; // CP_UTF8
    return CreateDirectoryW(w, NULL) || GetLastError() == 183; // ERROR_ALREADY_EXISTS
#else
    (void)path;
    return false;
#endif
}

// Embedded image data (the Content of a Video) written to <file>.fbm/<name>, like the FBX SDK extracts it.
static bool extract_embedded(Ctx* c, const FbxProp* content, const char* stored, char* out, size_t cap) {
    char dir[TL_IMAGE_PATH_LEN * 2];
    snprintf(dir, sizeof dir, "%s/%s.fbm", c->dir, c->base);
    const char* name = base_name(stored);
    if (!name[0]) name = "texture.png";
    snprintf(out, cap, "%s/%s", dir, name);
    if (!make_dir(dir)) return false;
    // Same size on disk: already extracted
    FILE* f = tl_fopen(out, "rb");
    if (f) {
        _fseeki64(f, 0, SEEK_END);
        long long size = _ftelli64(f);
        fclose(f);
        if (size == (long long)content->count) return true;
    }
    f = tl_fopen(out, "wb");
    if (!f) return false;
    bool ok = fwrite(content->p, 1, content->count, f) == content->count;
    if (fclose(f) != 0) ok = false;
    return ok;
}

// The file of a Texture: its own path fields (RelativeFilename joined to the file's folder, else FileName), the
// embedded data of its Video, else the same name next to the file or in <file>.fbm.
static void texture_path(Ctx* c, int ti, char* out, size_t cap) {
    const FbxNode* t = c->objs[ti].n;
    char path[TL_IMAGE_PATH_LEN * 2] = "";
    const char* rel = fbx_child_str(t, "RelativeFilename");
    if (rel[0]) {
        while (*rel == '/' || *rel == '\\') rel++;
        snprintf(path, sizeof path, "%s/%s", c->dir, rel);
    } else {
        const char* abs = fbx_child_str(t, "FileName");
        if (!abs[0]) abs = fbx_child_str(t, "Filename");
        snprintf(path, sizeof path, "%s", abs[0] ? abs : c->objs[ti].name);
    }
    // Embedded data: in a Video connected to the texture
    FOR_IN(c, ti, k) {
        int v = c->conns[k].src;
        if (v < 0 || strcmp(c->objs[v].kind, "Video") != 0) continue;
        const FbxProp* content = fbx_prop(fbx_find(c->objs[v].n, "Content"), 0);
        if (!content || content->type != 'R' || content->count == 0) continue;
        const char* vname = fbx_child_str(c->objs[v].n, "RelativeFilename");
        if (!vname[0]) vname = fbx_child_str(c->objs[v].n, "Filename");
        char extracted[TL_IMAGE_PATH_LEN * 2];
        if (extract_embedded(c, content, vname[0] ? vname : path, extracted, sizeof extracted)) {
            snprintf(out, cap, "%s", extracted);
            c->embedded_images++;
            return;
        }
        c->extracted_failed++;
    }
    if (file_exists(path)) {
        snprintf(out, cap, "%s", path);
        return;
    }
    char alt[TL_IMAGE_PATH_LEN * 2];
    snprintf(alt, sizeof alt, "%s/%s", c->dir, base_name(path));
    if (file_exists(alt)) {
        snprintf(out, cap, "%s", alt);
        return;
    }
    snprintf(alt, sizeof alt, "%s/%s.fbm/%s", c->dir, c->base, base_name(path));
    if (file_exists(alt)) {
        snprintf(out, cap, "%s", alt);
        return;
    }
    c->missing_images++;
    snprintf(out, cap, "%s", path);
}

static bool png_has_alpha(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    uint8_t h[26];
    bool ok = fread(h, 1, sizeof h, f) == sizeof h;
    fclose(f);
    return ok && memcmp(h, "\x89PNG", 4) == 0 && (h[25] == 4 || h[25] == 6);
}

static void texture_mapping(Ctx* c, int ti, IoTexture* tex) {
    FxProps p = props_of(c, c->objs[ti].n, "Texture", "FbxFileTexture");
    double t[3], r[3], s[3];
    p_vec3(p, "Translation", t, 0, 0, 0);
    p_vec3(p, "Rotation", r, 0, 0, 0);
    p_vec3(p, "Scaling", s, 1, 1, 1);
    bool clamp = p_int(p, "WrapModeU", 0) || p_int(p, "WrapModeV", 0);
    if (clamp) tex->extension = IMAGE_EXT_EXTEND;
    // Blender's Mapping node (Texture type: location t, rotation -r, scale 1/s) as a point transform:
    // uv' = s * R(r) * (uv - t)
    double rot = r[2] * DEG;
    tex->scale[0] = (float)s[0];
    tex->scale[1] = (float)s[1];
    tex->rotation = (float)rot;
    double cr = cos(rot), sr = sin(rot);
    double ox = -(cr * t[0] - sr * t[1]), oy = -(sr * t[0] + cr * t[1]);
    tex->offset[0] = (float)(s[0] * ox);
    tex->offset[1] = (float)(s[1] * oy);
    if (rot != 0.0 && s[0] != s[1]) c->approx_textures++;
}

static void read_material(Ctx* c, int mo) {
    const FbxNode* n = c->objs[mo].n;
    FxProps p = props_of(c, n, "Material", "FbxSurfacePhong");
    FxProps own = { p.own, NULL };
    IoPbr pbr;
    io_pbr_default(&pbr);
    snprintf(pbr.name, sizeof pbr.name, "%s", c->objs[mo].name);
    double col[3];
    p_vec3(p, "DiffuseColor", col, 1, 1, 1);
    for (int k = 0; k < 3; k++) pbr.base_color[k] = (float)col[k];
    pbr.specular_ior_level = (float)(p_num(p, "SpecularFactor", 0.25) * 2.0);
    double shin = p_num(p, "Shininess", 20.0);
    if (shin < 0.0) shin = 0.0;
    pbr.roughness = (float)(1.0 - sqrt(shin) / 10.0);
    double alpha = 1.0 - p_num(p, "TransparencyFactor", 0.0);
    if (alpha == 1.0 || alpha == 0.0) {
        if (p_has(own, "Opacity")) {
            alpha = p_num(own, "Opacity", 1.0);
        } else {
            double tc[3];
            p_vec3(p, "TransparentColor", tc, 0, 0, 0);
            alpha = 1.0 - tc[0];
        }
    }
    pbr.alpha = (float)alpha;
    pbr.base_color[3] = (float)alpha;
    pbr.metallic = (float)p_num(p, "ReflectionFactor", 0.0);
    pbr.normal_strength = (float)p_num(p, "BumpFactor", 1.0);
    pbr.emission_strength = (float)p_num(p, "EmissiveFactor", 1.0);
    double em[3];
    p_vec3(p, "EmissiveColor", em, 0, 0, 0);
    for (int k = 0; k < 3; k++) pbr.emission_color[k] = (float)em[k];
    // Textures connected to the material's properties
    bool diffuse_tex = false;
    FOR_IN(c, mo, k) {
        const FxConn* cn = &c->conns[k];
        if (cn->src < 0 || !cn->op || strcmp(c->objs[cn->src].kind, "Texture") != 0) continue;
        const char* t = cn->prop;
        IoTexture* tex = NULL;
        bool non_color = true;
        if (strcmp(t, "DiffuseColor") == 0 || strcmp(t, "3dsMax|maps|texmap_diffuse") == 0) {
            tex = &pbr.base_color_tex;
            non_color = false;
            diffuse_tex = true;
        } else if (strcmp(t, "ReflectionColor") == 0 || strcmp(t, "ReflectionFactor") == 0 ||
                   strcmp(t, "3dsMax|maps|texmap_reflection") == 0) {
            tex = &pbr.metallic_tex;
        } else if (strcmp(t, "TransparentColor") == 0 || strcmp(t, "TransparencyFactor") == 0) {
            tex = &pbr.alpha_tex;
        } else if (strcmp(t, "ShininessExponent") == 0) {
            tex = &pbr.roughness_tex;
        } else if (strcmp(t, "NormalMap") == 0 || strcmp(t, "Bump") == 0 || strcmp(t, "3dsMax|maps|texmap_bump") == 0) {
            tex = &pbr.normal_tex;
        } else if (strcmp(t, "EmissiveColor") == 0) {
            tex = &pbr.emission_tex;
            non_color = false;
        } else {
            c->ignored_links++;
            note(c->ignored_props, sizeof c->ignored_props, t);
            continue;
        }
        io_texture_default(tex);
        texture_path(c, cn->src, tex->path, sizeof tex->path);
        tex->non_color = non_color;
        texture_mapping(c, cn->src, tex);
        c->rep->images++;
    }
    if (diffuse_tex && !pbr.alpha_tex.path[0] && png_has_alpha(pbr.base_color_tex.path)) {
        pbr.alpha_tex = pbr.base_color_tex; // the diffuse image's alpha, as Blender does
        pbr.alpha_tex.channel = 3;
    }
    pbr.alpha_blend = pbr.alpha < 1.0f || pbr.alpha_tex.path[0];
    c->mat_of[mo] = io_material_from_pbr(c->s, &pbr);
    if (c->mat_of[mo] < 0) c->oom = true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Cameras and lights
// ---------------------------------------------------------------------------------------------------------------------

static void read_camera(Ctx* c, int ai, Object* t) {
    FxProps p = props_of(c, c->objs[ai].n, "NodeAttribute", "FbxCamera");
    const double M2I = 0.0393700787;
    // As Blender's import_fbx (blen_read_camera): lens, film size and offset (the shift), projection, ortho zoom,
    // clipping and the depth of field's focus (camera.h)
    double lens = p_num(p, "FocalLength", 35.0);
    double sensor_w = p_num(p, "FilmWidth", 32.0 * M2I) / M2I;
    double sensor_h = p_num(p, "FilmHeight", 32.0 * M2I) / M2I;
    if (sensor_w <= 0.0) sensor_w = 36.0;
    if (sensor_h <= 0.0) sensor_h = 24.0;
    CameraSettings* cs = &t->cam;
    t->cam_lens_mm = (float)(lens > 0.01 ? lens : 50.0);
    cs->sensor_w = (float)sensor_w;
    cs->sensor_h = (float)sensor_h;
    cs->type = p_int(p, "CameraProjectionType", 0) == 1 ? CAM_ORTHO : CAM_PERSP;
    cs->ortho_scale = (float)p_num(p, "OrthoZoom", 1.0);
    if (!(cs->ortho_scale > 0.0f)) cs->ortho_scale = 6.0f;
    cs->shift_x = (float)(p_num(p, "FilmOffsetX", 0.0) / (M2I * sensor_w));
    cs->shift_y = (float)(p_num(p, "FilmOffsetY", 0.0) / (M2I * sensor_w));
    double gs = c->global_scale > 0.0 ? c->global_scale : 1.0;
    cs->clip_start = (float)(p_num(p, "NearPlane", 0.01) * gs);
    cs->clip_end = (float)(p_num(p, "FarPlane", 100.0) * gs);
    if (!(cs->clip_end > cs->clip_start)) cs->clip_end = cs->clip_start * 1000.0f + 1.0f;
    cs->use_dof = p_int(p, "UseDepthOfField", 0) != 0;
    cs->focus_distance = (float)(p_num(p, "FocusDistance", 10.0) * gs);
}

static void read_light(Ctx* c, int ai, Object* t) {
    FxProps p = props_of(c, c->objs[ai].n, "NodeAttribute", "FbxLight");
    int type = (int)p_int(p, "LightType", 0);
    t->light_type = type == 1 ? LIGHT_SUN : type == 2 ? LIGHT_SPOT : LIGHT_POINT; // area (3) and volume: point
    if (type == 3) c->area_lights++;
    if (type == 2) {
        double outer = p_has(p, "OuterAngle") ? p_num(p, "OuterAngle", 45.0) : p_num(p, "Cone angle", 45.0);
        double inner = p_has(p, "InnerAngle") ? p_num(p, "InnerAngle", 45.0) : p_num(p, "HotSpot", 45.0);
        t->light_spot_size = (float)(outer * DEG);
        t->light_spot_blend = outer != 0.0 ? (float)(1.0 - inner / outer) : 0.0f;
    }
    double col[3];
    p_vec3(p, "Color", col, 1, 1, 1);
    for (int k = 0; k < 3; k++) t->light_color[k] = (float)col[k];
    double energy = p_num(p, "Intensity", 100.0) / 100.0 * pow(2.0, p_num(p, "Exposure", 0.0));
    t->light_power_w = (float)energy;
    t->light_radius = 0.0f;   // what Blender's importer gives (bpy.data.lights.new: radius 0)
    t->light_angle = 0.00918043f; // and its sun angle
}

// ---------------------------------------------------------------------------------------------------------------------
// Objects, armatures, bones
// ---------------------------------------------------------------------------------------------------------------------

// loc / rot (Euler XYZ, the smallest solution) / scale of a basis matrix, as Blender's matrix_basis setter.
static void set_basis(Object* o, dmat4 m) {
    double loc[3], q[4], s[3], e[3];
    dm_decompose(m, loc, q, s);
    dm_quat_to_euler_xyz(q, NULL, e);
    o->loc = v3((float)loc[0], (float)loc[1], (float)loc[2]);
    o->rot = v3((float)e[0], (float)e[1], (float)e[2]);
    o->scale = v3((float)s[0], (float)s[1], (float)s[2]);
}

static Object* new_object(Ctx* c, int ni, ObjectType type) {
    FxNode* x = &c->nodes[ni];
    Object* o = scene_new_object(c->s, type, NULL, v3(0, 0, 0));
    if (!o) {
        c->oom = true;
        return NULL;
    }
    x = &c->nodes[ni];
    snprintf(o->name, sizeof o->name, "%s", x->name);
    x->tl = c->s->object_count - 1;
    if (x->obj >= 0) {
        FxProps p = props_of(c, c->objs[x->obj].n, "Model", "FbxNode");
        double col[3];
        p_vec3(p, "Color", col, 0.8, 0.8, 0.8);
        for (int k = 0; k < 3; k++) o->color[k] = (float)col[k];
        o->visible = p_num(p, "Visibility", 1.0) != 0.0;
        o->hide = !o->visible;
    }
    return o;
}

static void build_node_obj(Ctx* c, int ni) {
    FxNode* x = &c->nodes[ni];
    if (x->tl >= 0 || x->is_bone || x->obj < 0) return;
    int data = x->data;
    ObjectType type = OBJ_EMPTY;
    if (data >= 0) {
        const FxObj* d = &c->objs[data];
        if (strcmp(d->kind, "Geometry") == 0) type = read_mesh(c, data) >= 0 ? OBJ_MESH : OBJ_EMPTY;
        else if (strcmp(d->sub, "Camera") == 0 && c->opt->cameras) type = OBJ_CAMERA;
        else if (strcmp(d->sub, "Light") == 0 && c->opt->lights) type = OBJ_LIGHT;
    }
    Object* o = new_object(c, ni, type);
    if (!o) return;
    x = &c->nodes[ni];
    set_basis(o, node_matrix(x));
    if (x->has_xf && !dm_is_identity(x->matrix_geom)) c->geom_transforms++;
    if (type == OBJ_MESH) {
        o->mesh = c->mesh_of[data];
        c->s->meshes[o->mesh].refcount++;
        // Material slots: the materials connected to the model, in order
        if (c->opt->materials)
            FOR_IN(c, x->obj, k) {
                int src = c->conns[k].src;
                if (src < 0 || c->conns[k].op || strcmp(c->objs[src].kind, "Material") != 0) continue;
                if (o->slot_count >= TL_MAX_SLOTS) break;
                o->mat_slots[o->slot_count++] = c->mat_of[src];
            }
        Mesh* m = &c->s->meshes[o->mesh];
        for (uint32_t f = 0; f < m->face_count; f++) // Blender's validate_material_indices
            if (m->face_mat[f] >= (o->slot_count ? o->slot_count : 1)) m->face_mat[f] = 0;
    } else if (type == OBJ_CAMERA) {
        read_camera(c, data, o);
    } else if (type == OBJ_LIGHT) {
        read_light(c, data, o);
    }
}

static bool similar(double a, double b) {
    if (a == b) return true;
    double m = fabs(a) > fabs(b) ? fabs(a) : fabs(b);
    return fabs(a - b) / m <= 1e-6;
}

// Blender's build_skeleton: the bone, then its child bones.
static int build_skeleton(Ctx* c, int ni, Armature* a, dmat4 parent_matrix, double parent_size) {
    FxNode* x = &c->nodes[ni];
    double size = 0.0;
    int count = 0;
    for (int k = 0; k < x->nkids; k++) {
        const FxNode* ch = &c->nodes[x->kids[k]];
        if (!ch->is_bone) continue;
        dmat4 b = node_bind_matrix(ch);
        size += sqrt(b.m[12] * b.m[12] + b.m[13] * b.m[13] + b.m[14] * b.m[14]);
        count++;
    }
    size = count ? size / count : parent_size;
    if (c->tlender_file && x->data >= 0) { // a Tlender file stores each bone's length
        FxProps p = props_of(c, c->objs[x->data].n, "NodeAttribute", "FbxSkeleton");
        double len = p_num(p, "Size", 0.0);
        if (len > 0.0) size = len;
    }
    double len = size > 0.01 ? size : 0.01;
    dmat4 m = dm_mul(parent_matrix, dm_normalized(node_bind_matrix(x)));
    vec3 head = v3((float)m.m[12], (float)m.m[13], (float)m.m[14]);
    double yl = sqrt(m.m[4] * m.m[4] + m.m[5] * m.m[5] + m.m[6] * m.m[6]);
    if (yl <= 0.0) yl = 1.0;
    vec3 tail = v3((float)(m.m[12] + m.m[4] / yl * len), (float)(m.m[13] + m.m[5] / yl * len), (float)(m.m[14] + m.m[6] / yl * len));
    int bi = armature_add_bone(a, x->name, head, tail);
    if (bi < 0) {
        c->oom = true;
        return -1;
    }
    a->bones[bi].roll = bone_roll_from_z(head, tail, v3((float)m.m[8], (float)m.m[9], (float)m.m[10]));
    x = &c->nodes[ni];
    x->bone = bi;
    snprintf(x->bone_name, sizeof x->bone_name, "%s", a->bones[bi].name);
    for (int k = 0; k < x->nkids; k++) {
        int ch = c->nodes[ni].kids[k];
        if (!c->nodes[ch].is_bone) continue;
        if (c->nodes[ch].end_tip && !c->opt->keep_end_bones) { // its distance is this bone's length (above), no bone
            c->end_tips++;
            continue;
        }
        int cb = build_skeleton(c, ch, a, m, size);
        if (cb >= 0 && c->nodes[ch].end_tip) a->bones[cb].hide = true;
        if (cb < 0) continue;
        Bone* child = &a->bones[cb];
        child->parent = bi;
        const Bone* par = &a->bones[bi];
        child->connected = similar(par->tail.x, child->head.x) && similar(par->tail.y, child->head.y) &&
                           similar(par->tail.z, child->head.z);
    }
    c->nodes[ni].bone_child_matrix = dm_translate(0.0, -len, 0.0);
    c->rep->bones++;
    return bi;
}

static void set_pose(Ctx* c, int ni, Armature* a) {
    FxNode* x = &c->nodes[ni];
    if (x->bone >= 0) {
        dmat4 basis = dm_mul(dm_inverse(node_bind_matrix(x)), node_matrix(x));
        double loc[3], q[4], s[3];
        dm_decompose(basis, loc, q, s);
        Bone* b = &a->bones[x->bone];
        b->loc = v3((float)loc[0], (float)loc[1], (float)loc[2]);
        for (int k = 0; k < 4; k++) b->quat[k] = (float)q[k];
        b->scale = v3((float)s[0], (float)s[1], (float)s[2]);
    }
    for (int k = 0; k < c->nodes[ni].nkids; k++)
        if (c->nodes[c->nodes[ni].kids[k]].is_bone) set_pose(c, c->nodes[ni].kids[k], a);
}

static void build_hierarchy(Ctx* c, int ni);

// Non-bone nodes under the bones of an armature become objects.
static void build_skeleton_children(Ctx* c, int ni) {
    if (c->nodes[ni].is_bone) {
        for (int k = 0; k < c->nodes[ni].nkids; k++) build_skeleton_children(c, c->nodes[ni].kids[k]);
        return;
    }
    build_node_obj(c, ni);
    if (c->nodes[ni].tl < 0) return;
    for (int k = 0; k < c->nodes[ni].nkids; k++) build_skeleton_children(c, c->nodes[ni].kids[k]);
}

static void build_hierarchy(Ctx* c, int ni) {
    FxNode* x = &c->nodes[ni];
    if (x->is_armature) {
        if (!c->opt->armatures) { // bones left out: the armature is an empty, its children follow it
            Object* o = new_object(c, ni, OBJ_EMPTY);
            if (o) set_basis(o, node_matrix(&c->nodes[ni]));
            for (int k = 0; k < c->nodes[ni].nkids; k++) {
                int ch = c->nodes[ni].kids[k];
                if (!c->nodes[ch].is_bone) build_hierarchy(c, ch);
            }
            return;
        }
        int ai = scene_alloc_armature(c->s);
        if (ai < 0) {
            c->oom = true;
            return;
        }
        Object* o = new_object(c, ni, OBJ_ARMATURE);
        if (!o) return;
        o->armature = ai;
        set_basis(o, node_matrix(&c->nodes[ni]));
        Armature* a = &c->s->armatures[ai];
        a->refcount = 1;
        for (int k = 0; k < c->nodes[ni].nkids; k++) {
            int ch = c->nodes[ni].kids[k];
            if (c->nodes[ch].is_bone) build_skeleton(c, ch, a, dm_identity(), 1.0);
        }
        a = &c->s->armatures[ai];
        for (int k = 0; k < c->nodes[ni].nkids; k++) {
            int ch = c->nodes[ni].kids[k];
            if (c->nodes[ch].is_bone) set_pose(c, ch, a);
        }
        armature_update(a);
        for (int k = 0; k < c->nodes[ni].nkids; k++) build_skeleton_children(c, c->nodes[ni].kids[k]);
        c->rep->armatures++;
        return;
    }
    if (x->obj >= 0 && !x->is_bone) {
        build_node_obj(c, ni);
        for (int k = 0; k < c->nodes[ni].nkids; k++) build_hierarchy(c, c->nodes[ni].kids[k]);
        return;
    }
    for (int k = 0; k < c->nodes[ni].nkids; k++) build_hierarchy(c, c->nodes[ni].kids[k]);
}

static void parent_object(Ctx* c, int child_tl, int parent_tl) {
    Object* o = &c->s->objects[child_tl];
    o->parent = parent_tl;
    o->parent_type = PARENT_OBJECT;
    o->parent_inv = mat4_identity();
}

// Returns the node's object (for its parent to adopt), -1 for bones.
static int link_skeleton_children(Ctx* c, int ni, int arm_tl) {
    FxNode* x = &c->nodes[ni];
    if (x->is_bone) {
        for (int k = 0; k < x->nkids; k++) {
            int ch = c->nodes[ni].kids[k];
            FxNode* cx = &c->nodes[ch];
            if (cx->tl >= 0 && cx->tl != arm_tl) {
                Object* o = &c->s->objects[cx->tl];
                o->parent = arm_tl;
                o->parent_type = PARENT_BONE;
                snprintf(o->parent_bone, sizeof o->parent_bone, "%s", c->nodes[ni].bone_name);
                o->parent_inv = mat4_identity();
                // Blender attaches to the bone's tail, FBX to its head
                cx->pre = dm_mul(c->nodes[ni].bone_child_matrix, cx->has_pre ? cx->pre : dm_identity());
                cx->has_pre = true;
                set_basis(o, node_matrix(cx));
            }
            link_skeleton_children(c, ch, arm_tl);
        }
        return -1;
    }
    for (int k = 0; k < x->nkids; k++) {
        int got = link_skeleton_children(c, c->nodes[ni].kids[k], arm_tl);
        if (got >= 0 && c->nodes[ni].tl >= 0) parent_object(c, got, c->nodes[ni].tl);
    }
    return c->nodes[ni].tl;
}

static void set_bone_weights(Ctx* c, int ni) {
    FxNode* x = &c->nodes[ni];
    for (int k = 0; k < x->ncl; k++) {
        const FxCluster* cl = &x->clusters[k];
        const FbxNode* cn = c->objs[cl->obj].n;
        size_t ni_ = 0, nw = 0;
        int32_t* idx = fbx_array_i32(fbx_prop(fbx_find(cn, "Indexes"), 0), &ni_);
        double* w = fbx_array_f64(fbx_prop(fbx_find(cn, "Weights"), 0), &nw);
        size_t n = ni_ < nw ? ni_ : nw;
        for (int m = 0; m < cl->nmesh && n; m++) {
            int tl = c->nodes[cl->meshes[m]].tl;
            if (tl < 0 || c->s->objects[tl].type != OBJ_MESH) continue;
            Mesh* me = &c->s->meshes[c->s->objects[tl].mesh];
            int g = mesh_vgroup_find(me, x->bone_name);
            if (g < 0) g = mesh_vgroup_add(me, x->bone_name);
            if (g < 0) {
                c->oom = true;
                continue;
            }
            for (size_t i = 0; i < n; i++)
                if (idx[i] >= 0 && (uint32_t)idx[i] < me->vert_count) {
                    float v = (float)w[i];
                    me->vgroups[g].w[idx[i]] = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
                }
            mesh_weights_changed(me);
        }
        free(idx);
        free(w);
    }
    for (int k = 0; k < c->nodes[ni].nkids; k++) {
        int ch = c->nodes[ni].kids[k];
        if (c->nodes[ch].is_bone) set_bone_weights(c, ch);
    }
}

static void link_hierarchy(Ctx* c, int ni) {
    FxNode* x = &c->nodes[ni];
    if (x->is_armature && x->tl >= 0 && c->s->objects[x->tl].type == OBJ_ARMATURE) {
        int arm_tl = x->tl;
        for (int k = 0; k < c->nodes[ni].nkids; k++) {
            int got = link_skeleton_children(c, c->nodes[ni].kids[k], arm_tl);
            if (got >= 0) parent_object(c, got, arm_tl);
        }
        // Skinned meshes: Armature modifier and Blender's parent inverse from the bind matrices
        x = &c->nodes[ni];
        for (int k = 0; k < x->nmeshes; k++) {
            FxNode* m = &c->nodes[x->meshes[k]];
            if (m->tl < 0) continue;
            const FxSetup* su = NULL;
            for (int s = 0; s < m->nsetup; s++)
                if (m->setups[s].arm == ni) su = &m->setups[s];
            if (!su) continue;
            dmat4 amat = su->has_amat ? su->amat : (x->has_bind ? x->bind : dm_identity());
            amat = dm_mul(c->global, amat);
            if (x->has_xf) amat = dm_mul(amat, x->matrix_geom);
            dmat4 mmat = dm_mul(c->global, su->mmat);
            if (m->has_xf) mmat = dm_mul(mmat, m->matrix_geom);
            Object* o = &c->s->objects[m->tl];
            o->parent_inv = dm_to_mat4(dm_mul(dm_mul(dm_inverse(amat), mmat), dm_inverse(node_matrix(m))));
            if (o->type == OBJ_MESH) {
                o->deform_modifier = true;
                o->deform_armature = arm_tl;
                snprintf(o->deform_name, sizeof o->deform_name, "%s", c->s->objects[arm_tl].name);
            }
        }
        for (int k = 0; k < c->nodes[ni].nkids; k++) {
            int ch = c->nodes[ni].kids[k];
            if (c->nodes[ch].is_bone) set_bone_weights(c, ch);
        }
        return;
    }
    if (x->tl >= 0) {
        for (int k = 0; k < c->nodes[ni].nkids; k++) {
            int ch = c->nodes[ni].kids[k];
            link_hierarchy(c, ch);
            int got = c->nodes[ch].tl;
            if (got >= 0 && !c->nodes[ch].is_bone) parent_object(c, got, c->nodes[ni].tl);
        }
        return;
    }
    for (int k = 0; k < c->nodes[ni].nkids; k++) link_hierarchy(c, c->nodes[ni].kids[k]);
}

// ---------------------------------------------------------------------------------------------------------------------
// Animation
// ---------------------------------------------------------------------------------------------------------------------

typedef struct FxCurve {
    double* t;             // seconds * fps (frames, before the offset)
    double* v;
    size_t n;
} FxCurve;

// Strictly increasing key times (Blender's handling of invalid curves: repeated times keep the first value at each).
static bool read_curve(Ctx* c, int ci, FxCurve* out) {
    const FbxNode* n = c->objs[ci].n;
    size_t nt = 0, nv = 0;
    int64_t* t = fbx_array_i64(fbx_prop(fbx_find(n, "KeyTime"), 0), &nt);
    double* v = fbx_array_f64(fbx_prop(fbx_find(n, "KeyValueFloat"), 0), &nv);
    size_t cnt = nt < nv ? nt : nv;
    out->t = malloc(sizeof(double) * (cnt + 1));
    out->v = malloc(sizeof(double) * (cnt + 1));
    out->n = 0;
    if (!out->t || !out->v || !t || !v) {
        free(t);
        free(v);
        return false;
    }
    for (size_t i = 0; i < cnt; i++) {
        double f = (double)t[i] / (double)c->ktime * c->fps;
        if (out->n && f <= out->t[out->n - 1]) continue;
        out->t[out->n] = f;
        out->v[out->n] = (float)v[i];
        out->n++;
    }
    free(t);
    free(v);
    return out->n > 0;
}

static double curve_at(const FxCurve* k, double t, double left) {
    if (t < k->t[0]) return left;
    if (t >= k->t[k->n - 1]) return k->v[k->n - 1];
    size_t lo = 0, hi = k->n - 1;
    while (hi - lo > 1) {
        size_t mid = (lo + hi) / 2;
        if (k->t[mid] <= t) lo = mid;
        else hi = mid;
    }
    double f = (t - k->t[lo]) / (k->t[hi] - k->t[lo]);
    return k->v[lo] + (k->v[hi] - k->v[lo]) * f;
}

static int cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

static void fill_curve(FCurve* fc, const double* frames, const float* values, size_t n, size_t stride) {
    fc->keys = malloc(sizeof *fc->keys * (n ? n : 1));
    if (!fc->keys) return;
    fc->cap = (int)n;
    for (size_t i = 0; i < n; i++) {
        BezKey* k = &fc->keys[i];
        memset(k, 0, sizeof *k);
        k->frame = (float)frames[i];
        k->value = values[i * stride];
        k->lx = k->frame - 1.0f;
        k->rx = k->frame + 1.0f;
        k->ly = k->ry = k->value;
        k->interp = INTERP_LINEAR;
        k->hl = k->hr = HANDLE_AUTO_CLAMPED;
        k->type = KEYTYPE_KEYFRAME;
        k->back = 1.70158f;
        k->amplitude = 0.8f;
        k->period = 4.1f;
    }
    fc->count = (int)n;
    fcurve_handles_recalc(fc);
}

typedef struct AnimItem {
    int node;              // helper node animated
    int curves[3][3];      // [T R S][X Y Z]: AnimationCurve objects, -1
} AnimItem;

// Bakes the curves of one node into the action: loc / rot / scale keys at the union of the key times.
static void bake_item(Ctx* c, Action* act, const AnimItem* it) {
    FxNode* x = &c->nodes[it->node];
    bool bone = x->is_bone;
    if (!x->has_xf) return;
    FxCurve curves[9];
    int ncurve = 0, which[9];
    size_t total = 0;
    for (int p = 0; p < 3; p++)
        for (int ch = 0; ch < 3; ch++) {
            if (it->curves[p][ch] < 0) continue;
            if (!read_curve(c, it->curves[p][ch], &curves[ncurve])) {
                free(curves[ncurve].t);
                free(curves[ncurve].v);
                continue;
            }
            which[ncurve] = p * 3 + ch;
            total += curves[ncurve].n;
            ncurve++;
        }
    if (!ncurve) return;
    double* times = malloc(sizeof(double) * total);
    size_t nt = 0;
    if (times) {
        for (int i = 0; i < ncurve; i++) {
            memcpy(times + nt, curves[i].t, sizeof(double) * curves[i].n);
            nt += curves[i].n;
        }
        qsort(times, nt, sizeof(double), cmp_double);
        size_t w = 0;
        for (size_t i = 0; i < nt; i++)
            if (!w || times[i] != times[w - 1]) times[w++] = times[i];
        nt = w;
    }
    int nch = bone ? 10 : 9;
    float* vals = times ? malloc(sizeof(float) * nt * (size_t)nch) : NULL;
    if (vals) {
        // Blender: (bones) the local rest pose taken out, then the corrections around the transform
        dmat4 pre = bone ? dm_inverse(node_bind_matrix(x)) : dm_identity();
        if (x->has_pre) pre = dm_mul(pre, x->pre);
        dmat4 post = x->has_comp ? x->comp : dm_identity();
        if (x->has_post) post = dm_mul(post, x->post);
        double prev_e[3] = { 0, 0, 0 }, prev_q[4] = { 1, 0, 0, 0 };
        if (!bone && x->tl >= 0) {
            vec3 r = c->s->objects[x->tl].rot;
            prev_e[0] = r.x;
            prev_e[1] = r.y;
            prev_e[2] = r.z;
        } else if (bone && x->tl >= 0 && x->bone >= 0) {
            const Bone* b = &c->s->armatures[c->s->objects[x->tl].armature].bones[x->bone];
            for (int k = 0; k < 4; k++) prev_q[k] = b->quat[k];
        }
        FxXform xf = x->xf;
        for (size_t f = 0; f < nt; f++) {
            for (int i = 0; i < ncurve; i++) {
                int p = which[i] / 3, ch = which[i] % 3;
                double* dst = p == 0 ? xf.loc : p == 1 ? xf.rot : xf.sca;
                const double* init = p == 0 ? x->xf.loc : p == 1 ? x->xf.rot : x->xf.sca;
                dst[ch] = curve_at(&curves[i], times[f], init[ch]);
            }
            dmat4 base, geom;
            xform_matrices(&xf, &base, &geom);
            dmat4 m = dm_mul(dm_mul(pre, dm_mul(base, geom)), post);
            double loc[3], q[4], s[3];
            dm_decompose(m, loc, q, s);
            float* out = vals + f * (size_t)nch;
            out[0] = (float)loc[0];
            out[1] = (float)loc[1];
            out[2] = (float)loc[2];
            if (bone) {
                if (q[0] * prev_q[0] + q[1] * prev_q[1] + q[2] * prev_q[2] + q[3] * prev_q[3] < 0.0)
                    for (int k = 0; k < 4; k++) q[k] = -q[k];
                memcpy(prev_q, q, sizeof prev_q);
                out[3] = (float)q[0]; // w, x, y, z
                out[4] = (float)q[1];
                out[5] = (float)q[2];
                out[6] = (float)q[3];
            } else {
                double e[3];
                dm_quat_to_euler_xyz(q, prev_e, e);
                memcpy(prev_e, e, sizeof prev_e);
                out[3] = (float)e[0];
                out[4] = (float)e[1];
                out[5] = (float)e[2];
            }
            out[nch - 3] = (float)s[0];
            out[nch - 2] = (float)s[1];
            out[nch - 1] = (float)s[2];
        }
        double* frames = malloc(sizeof(double) * (nt ? nt : 1));
        if (frames) {
            for (size_t f = 0; f < nt; f++) frames[f] = times[f] + 1.0; // Blender's Animation Offset (1 frame)
            static const int obj_ch[9] = { CH_LOC_X, CH_LOC_Y, CH_LOC_Z, CH_ROT_X, CH_ROT_Y, CH_ROT_Z,
                                           CH_SCALE_X, CH_SCALE_Y, CH_SCALE_Z };
            static const int bone_ch[10] = { CH_LOC_X, CH_LOC_Y, CH_LOC_Z, CH_ROT_W, CH_ROT_X, CH_ROT_Y, CH_ROT_Z,
                                             CH_SCALE_X, CH_SCALE_Y, CH_SCALE_Z };
            const char* bname = bone ? x->bone_name : "";
            for (int ch = 0; ch < nch; ch++) {
                FCurve* fc = action_ensure_curve(act, bname, bone ? bone_ch[ch] : obj_ch[ch], NULL);
                if (!fc) {
                    c->oom = true;
                    break;
                }
                fcurve_free(fc);
                fill_curve(fc, frames, vals + ch, nt, (size_t)nch);
            }
            c->rep->frames = (int)(nt > (size_t)c->rep->frames ? nt : (size_t)c->rep->frames);
            free(frames);
        }
    }
    free(vals);
    free(times);
    for (int i = 0; i < ncurve; i++) {
        free(curves[i].t);
        free(curves[i].v);
    }
}

static int prop_index(const char* p) {
    if (strcmp(p, "Lcl Translation") == 0) return 0;
    if (strcmp(p, "Lcl Rotation") == 0) return 1;
    if (strcmp(p, "Lcl Scaling") == 0) return 2;
    return -1;
}

// A DeformPercent curve: the shape key value (/ 100) of the first object using the channel's mesh, in that object's action
// of the stack / layer (the frames get Blender's 1-frame offset).
static void deform_percent_curve(Ctx* c, int cn, int chan_key, const char* stack, const char* layer) {
    int mi = chan_key / 65536, k = chan_key % 65536;
    int target = -1;
    for (int i = 0; i < c->s->object_count && target < 0; i++)
        if (c->s->objects[i].type == OBJ_MESH && c->s->objects[i].mesh == mi) target = i;
    const Mesh* m = &c->s->meshes[mi];
    if (target < 0 || !m->sk || k >= m->sk->count) return;
    int ci = -1;
    FOR_IN(c, cn, kc) {
        const FxConn* cc = &c->conns[kc];
        if (cc->src >= 0 && cc->op && strcmp(c->objs[cc->src].kind, "AnimationCurve") == 0) ci = cc->src;
    }
    FxCurve cv;
    if (ci < 0 || !read_curve(c, ci, &cv)) {
        if (ci >= 0) {
            free(cv.t);
            free(cv.v);
        }
        return;
    }
    Object* o = &c->s->objects[target];
    char aname[TL_ACTION_NAME_LEN];
    if (strcmp(stack, layer) == 0) snprintf(aname, sizeof aname, "%s|%s", o->name, stack);
    else snprintf(aname, sizeof aname, "%s|%s|%s", o->name, stack, layer);
    int ai = scene_find_action(c->s, aname);
    if (ai < 0) ai = scene_add_action(c->s, aname);
    if (ai >= 0) {
        o = &c->s->objects[target];
        if (o->layer_action[0] < 0) o->layer_action[0] = ai;
        char path[TL_CURVE_PROP_LEN];
        shapekey_value_path(m->sk->keys[k].name, path, sizeof path);
        FCurve* fc = action_ensure_curve(&c->s->actions[ai], "", CH_PROP, path);
        float* vals = malloc(sizeof(float) * (cv.n + 1));
        double* frames = malloc(sizeof(double) * (cv.n + 1));
        if (fc && vals && frames && !fc->count) {
            for (size_t i = 0; i < cv.n; i++) {
                vals[i] = (float)(cv.v[i] / 100.0);
                frames[i] = cv.t[i] + 1.0;
            }
            fill_curve(fc, frames, vals, cv.n, 1);
            action_touch(&c->s->actions[ai]);
        }
        free(vals);
        free(frames);
    }
    free(cv.t);
    free(cv.v);
}

static void read_animations(Ctx* c) {
    // The object an animated node gives its action to: bones the armature's, rigged meshes none (Blender skips them)
    for (int si = 0; si < c->nobj; si++) {
        const FxObj* st = &c->objs[si];
        if (strcmp(st->kind, "AnimationStack") != 0 || st->sub[0]) continue;
        FOR_IN(c, si, kl) {
            int li = c->conns[kl].src;
            if (li < 0 || c->conns[kl].op || strcmp(c->objs[li].kind, "AnimationLayer") != 0 || c->objs[li].sub[0]) continue;
            // Items of this layer
            AnimItem* items = NULL;
            int nitems = 0;
            FOR_IN(c, li, kn) {
                int cn = c->conns[kn].src;
                if (cn < 0 || c->conns[kn].op || strcmp(c->objs[cn].kind, "AnimationCurveNode") != 0) continue;
                FOR_OUT(c, cn, kt) {
                    const FxConn* to = &c->conns[kt];
                    if (!to->op || to->dst < 0) continue;
                    int p = prop_index(to->prop);
                    if (p < 0 && strcmp(to->prop, "DeformPercent") == 0 && c->chan_key[to->dst] >= 0) {
                        deform_percent_curve(c, cn, c->chan_key[to->dst], st->name, c->objs[li].name);
                        continue;
                    }
                    if (p < 0) {
                        if (strcmp(c->objs[to->dst].kind, "Model") == 0 || strcmp(to->prop, "DeformPercent") == 0)
                            c->curves_other++;
                        continue;
                    }
                    int node = c->node_of[to->dst];
                    if (node < 0) continue;
                    int it = -1;
                    for (int i = 0; i < nitems; i++)
                        if (items[i].node == node) it = i;
                    if (it < 0) {
                        AnimItem* ni = realloc(items, sizeof *items * (size_t)(nitems + 1));
                        if (!ni) {
                            c->oom = true;
                            break;
                        }
                        items = ni;
                        it = nitems++;
                        items[it].node = node;
                        memset(items[it].curves, -1, sizeof items[it].curves);
                    }
                    FOR_IN(c, cn, kc) {
                        const FxConn* cc = &c->conns[kc];
                        if (cc->src < 0 || !cc->op || strcmp(c->objs[cc->src].kind, "AnimationCurve") != 0) continue;
                        int ch = strcmp(cc->prop, "d|X") == 0 ? 0 : strcmp(cc->prop, "d|Y") == 0 ? 1 : strcmp(cc->prop, "d|Z") == 0 ? 2 : -1;
                        if (ch >= 0 && items[it].curves[p][ch] < 0) items[it].curves[p][ch] = cc->src;
                    }
                }
            }
            // One action per target object
            char stack_name[TL_NAME_LEN], layer_name[TL_NAME_LEN];
            snprintf(stack_name, sizeof stack_name, "%s", st->name);
            snprintf(layer_name, sizeof layer_name, "%s", c->objs[li].name);
            for (int i = 0; i < nitems; i++) {
                FxNode* x = &c->nodes[items[i].node];
                int target = x->is_bone && x->armature >= 0 ? c->nodes[x->armature].tl : x->tl;
                if (target < 0) continue;
                Object* o = &c->s->objects[target];
                if (o->type == OBJ_MESH && o->parent >= 0 && c->s->objects[o->parent].type == OBJ_ARMATURE) {
                    c->ignored_rigged_anim++;
                    continue;
                }
                if (x->is_bone && x->bone < 0) continue;
                // The action of this stack / layer / object: found by name among the ones made here
                char aname[TL_ACTION_NAME_LEN];
                if (strcmp(stack_name, layer_name) == 0) snprintf(aname, sizeof aname, "%s|%s", o->name, stack_name);
                else snprintf(aname, sizeof aname, "%s|%s|%s", o->name, stack_name, layer_name);
                int ai = scene_find_action(c->s, aname);
                if (ai < 0) {
                    ai = scene_add_action(c->s, aname);
                    if (ai < 0) {
                        c->oom = true;
                        break;
                    }
                }
                o = &c->s->objects[target];
                if (o->layer_action[0] < 0) o->layer_action[0] = ai;
                bake_item(c, &c->s->actions[ai], &items[i]);
                action_touch(&c->s->actions[ai]);
            }
            free(items);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// RGB MoCap files (plan RG, item RG6)
// ---------------------------------------------------------------------------------------------------------------------
// Its mocap/fbx_writer.py writes a skeleton under a Null "SourceAnimation": LimbNodes with the rest axes as
// PreRotation (RotationActive), only the hips translated, Euler XYZ, Y up, meters (UnitScaleFactor 100), its own frame
// rate (TimeMode 14 + CustomFrameRate), a leaf "<bone>_end" after each chain end, and optionally a first key with the
// bind pose (the "reference frame"). All of it imports through the common code above; here the extras: the tips, the
// character definition ready (no analysis), the reference frame found, and what the retarget needs to know as the
// armature object's custom properties.

// The leaves "<bone>_end" under a bone.
static void mark_end_tips(Ctx* c) {
    for (int ni = 0; ni < c->nnode; ni++) {
        FxNode* x = &c->nodes[ni];
        size_t n = strlen(x->name);
        x->end_tip = x->is_bone && x->nkids == 0 && n > 4 && strcmp(x->name + n - 4, "_end") == 0 && x->parent >= 0 &&
                     c->nodes[x->parent].is_bone;
    }
}

// The first key of a node's curves (prop: 0 translation, 1 rotation); false when it has none.
static bool first_keys(Ctx* c, int ni, int prop, double out[3], double second[3], double* last_frame) {
    int obj = c->nodes[ni].obj;
    if (obj < 0) return false;
    bool got = false;
    FOR_IN(c, obj, k) {
        const FxConn* cn = &c->conns[k];
        if (!cn->op || cn->src < 0 || prop_index(cn->prop) != prop || strcmp(c->objs[cn->src].kind, "AnimationCurveNode") != 0) continue;
        FOR_IN(c, cn->src, kc) {
            const FxConn* cc = &c->conns[kc];
            if (cc->src < 0 || !cc->op || strcmp(c->objs[cc->src].kind, "AnimationCurve") != 0) continue;
            int ch = strcmp(cc->prop, "d|X") == 0 ? 0 : strcmp(cc->prop, "d|Y") == 0 ? 1 : strcmp(cc->prop, "d|Z") == 0 ? 2 : -1;
            FxCurve cv = { 0 };
            if (ch >= 0 && read_curve(c, cc->src, &cv) && cv.n >= 2 && fabs(cv.t[0]) < 1e-6) {
                out[ch] = cv.v[0];
                second[ch] = cv.v[1];
                if (last_frame && cv.t[cv.n - 1] > *last_frame) *last_frame = cv.t[cv.n - 1];
                got = true;
            }
            free(cv.t);
            free(cv.v);
        }
    }
    return got;
}

// A first key that is the bind pose and not motion: the trunk's bones exactly at their rest rotation (the writer puts the
// rest there, an equivalent Euler triple included) and the hips' place repeated at the second key.
static bool reference_frame(Ctx* c, int arm_node, double* last_frame) {
    static const char* trunk[] = { "Spine", "Spine1", "Spine2", "Chest", "Neck", "Neck1", "Neck2", "Head" };
    int checked = 0;
    bool hips_held = false;
    for (int ni = 0; ni < c->nnode; ni++) {
        FxNode* x = &c->nodes[ni];
        if (!x->is_bone || x->armature != arm_node) continue;
        double r0[3] = { 0, 0, 0 }, r1[3] = { 0, 0, 0 };
        if (strcmp(x->name, "Hips") == 0) {
            double t0[3] = { 0, 0, 0 }, t1[3] = { 0, 0, 0 };
            hips_held = first_keys(c, ni, 0, t0, t1, last_frame) && t0[0] == t1[0] && t0[1] == t1[1] && t0[2] == t1[2];
            first_keys(c, ni, 1, r0, r1, last_frame);
            continue;
        }
        bool is_trunk = false;
        for (size_t i = 0; i < sizeof trunk / sizeof trunk[0]; i++) is_trunk |= strcmp(x->name, trunk[i]) == 0;
        if (!is_trunk) continue;
        if (!first_keys(c, ni, 1, r0, r1, last_frame)) return false;
        const double d = 3.14159265358979323846 / 180.0;
        dmat4 key = dm_euler(x->xf.order, r0[0] * d, r0[1] * d, r0[2] * d);
        dmat4 rest = dm_euler(x->xf.order, x->xf.rot[0] * d, x->xf.rot[1] * d, x->xf.rot[2] * d);
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                if (fabs(key.m[i * 4 + j] - rest.m[i * 4 + j]) > 2e-5) return false;
        checked++;
    }
    return hips_held && checked >= 3;
}

typedef struct RgbInfo {
    bool found;            // an armature of a known skeleton
    int lib;               // SkelLib
    bool reference;        // the first key is the bind pose
    int first, last;       // the scene frames of the motion
} RgbInfo;

static void set_prop_text(Scene* s, int object, const char* name, const char* text) {
    int p = rig_prop_add(s, object, "", name, PROP_STRING);
    if (p >= 0) rig_prop_set_text(s, p, text);
}

// The armature object's rotation and place put into its bones, so that the armature space is Tlender's (Z up, the
// front -Y) as the character definition and the retarget take it: the FBX's Y up otherwise stays on the object (as
// Blender does it), and an A pose's arms would point "backwards" in armature space. A root bone's channels are relative
// to its rest, so the rotation does not change any key; the scale stays on the object.
static void bake_object_rotation(Scene* s, int obj) {
    Object* o = &s->objects[obj];
    Armature* a = object_armature(s, o);
    if (!a) return;
    mat4 m = mat4_mul(mat4_translate(o->loc), mat4_euler_xyz(o->rot));
    armature_update(a);
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bn = &a->bones[b];
        vec3 z = mat4_mul_dir(m, v3(bn->rest.m[8], bn->rest.m[9], bn->rest.m[10]));
        bn->head = mat4_mul_point(m, bn->head);
        bn->tail = mat4_mul_point(m, bn->tail);
        bn->roll = bone_roll_from_z(bn->head, bn->tail, z);
    }
    o->loc = v3(0, 0, 0);
    o->rot = v3(0, 0, 0);
    a->revision++;
    armature_update(a);
}

// rgb: a file of the RGB MoCap (any skeleton of the library); else only the UE5 mannequin (Manny / Quinn: the RGB
// MoCap's retargeted export goes through Blender's FBX writer, so its Creator is Blender's) gets its ready map.
static void rgbmocap_finish(Ctx* c, bool rgb, RgbInfo* info) {
    memset(info, 0, sizeof *info);
    for (int ni = 0; ni < c->nnode; ni++) {
        FxNode* x = &c->nodes[ni];
        if (!x->is_armature || x->tl < 0) continue;
        Object* o = &c->s->objects[x->tl];
        Armature* a = o->type == OBJ_ARMATURE ? object_armature(c->s, o) : NULL;
        if (!a) continue;
        armature_update(a);
        int lib = skellib_detect(a);
        if (!rgb && lib != SKL_UE5) continue;
        // Z up in armature space (no mesh is skinned to the RGB MoCap's skeleton; the mannequin's is left as Blender has it)
        if (rgb && lib >= 0 && o->parent < 0) {
            bool skinned = false;
            for (int k = 0; k < c->s->object_count; k++) skinned |= c->s->objects[k].parent == x->tl;
            if (!skinned) bake_object_rotation(c->s, x->tl);
        }
        CharMap* m = lib >= 0 ? armature_charmap_ensure(a) : NULL;
        if (!m || skellib_map(lib, a, m) <= 0) continue;
        if (!rgb) {
            io_report_warn(c->rep, TR("Manequim da Unreal Engine 5 reconhecido: definição de personagem pronta (%d papéis)."), charmap_mapped_count(m));
            continue;
        }
        double last = 0.0;
        bool ref = c->opt->animation && reference_frame(c, ni, &last);
        if (!ref) // the clip's length from any curve of the skeleton
            for (int k = 0; k < c->nnode; k++)
                if (c->nodes[k].is_bone && c->nodes[k].armature == ni) {
                    double t[3], t2[3];
                    first_keys(c, k, 1, t, t2, &last);
                }
        int first = 1 + (ref ? 1 : 0), end = 1 + (int)floor(last + 0.5);
        float ang[2] = { 0, 0 };
        int pose = charpose_detect(a, m, ang);
        // what the retarget reads (RG7): the skeleton, the rest pose, the frame of the bind pose (0: none)
        int obj = x->tl;
        set_prop_text(c->s, obj, "rgbmocap_skeleton", lib == SKL_SOMA77 ? "Native77" : lib == SKL_RGBMOCAP52 ? "Humanoid52" : skellib_code(lib));
        set_prop_text(c->s, obj, "rgbmocap_rest", pose == CRP_T ? "T" : pose == CRP_A ? "A" : "other");
        int pr = rig_prop_add(c->s, obj, "", "rgbmocap_reference_frame", PROP_INT);
        if (pr >= 0) c->s->rig.props[pr].value = c->s->rig.props[pr].def = ref ? 1.0f : 0.0f;
        // the face beside it ("<fbx>_face.txt" / ".csv"): the Retarget window takes it as the face's source (onda RG 3)
        for (int fe = 0; fe < 2; fe++) {
            char face[TL_IMAGE_PATH_LEN * 2 + 16];
            snprintf(face, sizeof face, "%s/%s_face.%s", c->dir, c->base, fe ? "csv" : "txt");
            if (!file_exists(face)) continue;
            set_prop_text(c->s, obj, "rgbmocap_face", face);
            break;
        }
        io_report_warn(c->rep, TR("FBX do RGB MoCap: esqueleto %s, %g quadros por segundo, repouso %s (braços %.0f° abaixo da horizontal)."),
                       TR(skellib_name(lib)), c->fps, TR(charpose_name(pose)), 0.5f * (ang[0] + ang[1]));
        io_report_warn(c->rep, TR("Definição de personagem pronta (%d papéis): a armature já serve de origem do retarget."),
                       charmap_mapped_count(m));
        if (ref)
            io_report_warn(c->rep, TR("Quadro de referência (a pose de repouso) no quadro 1: o movimento vai do quadro %d ao %d."), first, end);
        if (!info->found) {
            info->found = true;
            info->lib = lib;
            info->reference = ref;
            info->first = first;
            info->last = end;
        }
    }
    if (c->end_tips)
        io_report_warn(c->rep, TR("%d ponta(s) \"_end\" viraram o comprimento do osso de cima (não ficaram como ossos)."), c->end_tips);
    // the face the RGB MoCap writes beside the FBX (face_export.py: "<fbx>_face.txt" or ".csv")
    static const char* const ext[] = { "txt", "csv" };
    for (int i = 0; rgb && info->found && i < 2; i++) {
        char face[TL_IMAGE_PATH_LEN * 2 + 16];
        snprintf(face, sizeof face, "%s/%s_face.%s", c->dir, c->base, ext[i]);
        if (file_exists(face)) {
            io_report_warn(c->rep, TR("Rosto ao lado: %s_face.%s (Arquivo > Importar > Animação do rosto, com a malha do rosto selecionada)."), c->base, ext[i]);
            break;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------------------------------------------------

static void ctx_free(Ctx* c) {
    for (int i = 0; i < c->nnode; i++) {
        free(c->nodes[i].kids);
        for (int k = 0; k < c->nodes[i].ncl; k++) free(c->nodes[i].clusters[k].meshes);
        free(c->nodes[i].clusters);
        free(c->nodes[i].meshes);
        free(c->nodes[i].setups);
    }
    free(c->nodes);
    free(c->objs);
    free(c->hash);
    free(c->conns);
    free(c->out_start);
    free(c->out_list);
    free(c->in_start);
    free(c->in_list);
    free(c->tmpls);
    free(c->node_of);
    free(c->mesh_of);
    free(c->chan_key);
    free(c->mat_of);
    fbx_doc_free(&c->doc);
}

// The file's axes (Up / Front / Coord with signs) as Blender's forward / up; false when they are not a right-handed set.
static bool file_axes(FxProps gs, IoAxis* forward, IoAxis* up) {
    int ua = (int)p_int(gs, "UpAxis", 2), us = (int)p_int(gs, "UpAxisSign", 1);
    int fa = (int)p_int(gs, "FrontAxis", 1), fs = (int)p_int(gs, "FrontAxisSign", 1);
    int ca = (int)p_int(gs, "CoordAxis", 0), cs = (int)p_int(gs, "CoordAxisSign", 1);
    if (ua < 0 || ua > 2 || fa < 0 || fa > 2 || ca < 0 || ca > 2 || ua == fa || ua == ca || fa == ca) return false;
    double u[3] = { 0, 0, 0 }, f[3] = { 0, 0, 0 }, k[3] = { 0, 0, 0 };
    u[ua] = us < 0 ? -1 : 1;
    f[fa] = fs < 0 ? -1 : 1;
    k[ca] = cs < 0 ? -1 : 1;
    double cr[3] = { u[1] * f[2] - u[2] * f[1], u[2] * f[0] - u[0] * f[2], u[0] * f[1] - u[1] * f[0] };
    if (cr[0] != k[0] || cr[1] != k[1] || cr[2] != k[2]) return false; // Blender's table only has these
    *up = (IoAxis)(ua + (us < 0 ? 3 : 0));
    *forward = (IoAxis)(fa + (fs < 0 ? 0 : 3)); // the front faces the viewer: forward is its opposite
    return true;
}

static double frame_rate(FxProps gs) {
    static const double rates[19] = { 0, 120, 100, 60, 50, 48, 30, 30, 30.0 / 1.001, 30.0 / 1.001, 25, 24, 0,
                                      24.0 / 1.001, 0, 96, 72, 60.0 / 1.001, 120.0 / 1.001 };
    double custom = p_num(gs, "CustomFrameRate", 25.0);
    int64_t mode = p_int(gs, "TimeMode", 0);
    double fps = mode > 0 && mode < 19 && rates[mode] > 0.0 ? rates[mode] : custom;
    return fps > 0.0 ? fps : 25.0;
}

bool fbx_import_file(Scene* s, const char* path, const IoImportOptions* opt_in, IoReport* rep_in, char* err,
                     size_t err_cap) {
    double t0 = tl_time_seconds();
    IoImportOptions opt;
    if (opt_in) opt = *opt_in;
    else io_format_defaults(&g_io_fbx, &opt, NULL);
    IoReport local;
    IoReport* rep = rep_in ? rep_in : &local;
    memset(rep, 0, sizeof *rep);
    Ctx* c = calloc(1, sizeof *c);
    if (!c) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    c->opt = &opt;
    c->rep = rep;
    if (!fbx_doc_load(&c->doc, path, err, err_cap)) {
        free(c);
        return false;
    }
    if (c->doc.version < 7100) {
        if (err && err_cap) snprintf(err, err_cap, TR("Versão de FBX %d não suportada (7.1 ou mais nova)."), c->doc.version);
        ctx_free(c);
        free(c);
        return false;
    }
    io_dirname(path, c->dir, sizeof c->dir);
    snprintf(c->base, sizeof c->base, "%s", base_name(path));
    char* dot = strrchr(c->base, '.');
    if (dot) *dot = '\0';
    const FbxNode* root = &c->doc.root;
    const char* creator = fbx_child_str(root, "Creator");
    if (!creator[0]) creator = fbx_child_str(fbx_find(root, "FBXHeaderExtension"), "Creator");
    c->tlender_file = strncmp(creator, "Tlender", 7) == 0;
    c->rgbmocap = strcmp(creator, "RGB MoCap") == 0;

    // Global settings
    const FbxNode* gsn = fbx_find(root, "GlobalSettings");
    FxProps gs = { fbx_find(gsn, "Properties70"), NULL };
    double unit = p_num(gs, "UnitScaleFactor", 1.0);
    c->global_scale = (opt.scale > 0.0f ? opt.scale : 1.0) * unit / 100.0;
    IoAxis fwd = opt.forward, up = opt.up;
    if (opt.use_file_axes && !file_axes(gs, &fwd, &up)) {
        fwd = IO_AXIS_Y;
        up = IO_AXIS_Z;
    }
    c->global = dm_mul(dm_scale(c->global_scale, c->global_scale, c->global_scale), dm_from_mat4(io_axis_to_tlender(fwd, up)));
    c->fps = frame_rate(gs);
    c->ktime = c->doc.version >= 8000 ? FBX_KTIME_V8 : FBX_KTIME_V7;
    const FbxNode* hdr = fbx_find(root, "FBXHeaderExtension");
    if (fbx_child_int(hdr, "FBXHeaderVersion", 0) >= 1004) {
        const FbxNode* tc = fbx_find(fbx_find(hdr, "OtherFlags"), "TCDefinition");
        if (tc) c->ktime = fbx_prop_int(fbx_prop(tc, 0), 0) == 127 ? FBX_KTIME_V7 : FBX_KTIME_V8;
    }

    const FbxNode* objects = fbx_find(root, "Objects");
    const FbxNode* connections = fbx_find(root, "Connections");
    Scene tmp;
    memset(&tmp, 0, sizeof tmp);
    scene_init_empty(&tmp);
    c->s = &tmp;
    RgbInfo rgb = { 0 };
    task_step(0.2f); // the file read and its arrays indexed
    bool ok = objects && index_objects(c, objects) && index_connections(c, connections);
    if (ok) {
        read_templates(c);
        c->node_of = malloc(sizeof(int) * ((size_t)c->nobj + 1));
        c->mesh_of = malloc(sizeof(int) * ((size_t)c->nobj + 1));
        c->chan_key = malloc(sizeof(int) * ((size_t)c->nobj + 1));
        c->mat_of = malloc(sizeof(int) * ((size_t)c->nobj + 1));
        ok = c->node_of && c->mesh_of && c->mat_of && c->chan_key;
    }
    if (ok) {
        for (int i = 0; i < c->nobj; i++) c->node_of[i] = c->mesh_of[i] = c->mat_of[i] = c->chan_key[i] = -1;
        // Materials (all of them, as Blender)
        if (opt.materials)
            for (int i = 0; i < c->nobj; i++)
                if (strcmp(c->objs[i].kind, "Material") == 0) read_material(c, i);
        task_step(0.3f);
        // Helper nodes: the root and one per Model
        int root_node = node_new(c);
        if (root_node >= 0) c->nodes[root_node].is_root = true;
        for (int i = 0; i < c->nobj && !c->oom; i++) {
            if (strcmp(c->objs[i].kind, "Model") != 0) continue;
            int ni = node_new(c);
            if (ni < 0) break;
            FxNode* x = &c->nodes[ni];
            x->obj = i;
            x->type = c->objs[i].sub;
            snprintf(x->name, sizeof x->name, "%s", c->objs[i].name);
            x->is_bone = strcmp(x->type, "LimbNode") == 0 || strcmp(x->type, "Limb") == 0;
            read_xform(props_of(c, c->objs[i].n, "Model", "FbxNode"), &x->xf);
            x->has_xf = true;
            xform_matrices(&x->xf, &x->matrix_as_parent, &x->matrix_geom);
            x->matrix = dm_mul(x->matrix_as_parent, x->matrix_geom);
            c->node_of[i] = ni;
        }
        // Parents and data, in connection order
        for (int k = 0; k < c->nconn && !c->oom; k++) {
            const FxConn* cn = &c->conns[k];
            if (cn->op) continue;
            int parent = cn->dst == -2 ? root_node : cn->dst >= 0 ? c->node_of[cn->dst] : -1;
            if (parent < 0 || cn->src < 0) continue;
            int child = c->node_of[cn->src];
            if (child >= 0) {
                set_parent(c, child, parent);
            } else {
                const char* kind = c->objs[cn->src].kind;
                if (strcmp(kind, "Geometry") == 0 || strcmp(kind, "NodeAttribute") == 0) c->nodes[parent].data = cn->src;
            }
        }
        // (Models without a parent connection are left out, as Blender does)
        find_armatures(c, root_node);
        find_bone_children(c, root_node);
        find_fake_bones(c, root_node, false);
        if (c->rgbmocap) mark_end_tips(c);
        // Bind poses (global matrices): the BindPose, then the clusters override
        for (int i = 0; i < c->nobj; i++) {
            if (strcmp(c->objs[i].kind, "Pose") != 0 || strcmp(c->objs[i].sub, "BindPose") != 0) continue;
            for (const FbxNode* pn = c->objs[i].n->child; pn; pn = pn->next) {
                if (strcmp(pn->name, "PoseNode") != 0) continue;
                const FbxProp* id = fbx_prop(fbx_find(pn, "Node"), 0);
                int o = id ? obj_find(c, id->i) : -1;
                int ni = o >= 0 ? c->node_of[o] : -1;
                size_t n = 0;
                double* mtx = fbx_array_f64(fbx_prop(fbx_find(pn, "Matrix"), 0), &n);
                if (ni >= 0 && mtx && n == 16) {
                    memcpy(c->nodes[ni].bind.m, mtx, sizeof c->nodes[ni].bind.m);
                    c->nodes[ni].has_bind = true;
                }
                free(mtx);
            }
        }
        for (int ni = 0; ni < c->nnode && !c->oom; ni++) {
            task_step(0.3f + 0.35f * (float)ni / (float)c->nnode);
            if (!c->nodes[ni].is_bone || c->nodes[ni].obj < 0) continue;
            int bo = c->nodes[ni].obj;
            FOR_OUT(c, bo, kc) {
                int cl = c->conns[kc].dst;
                if (c->conns[kc].op || cl < 0 || strcmp(c->objs[cl].kind, "Deformer") != 0 || strcmp(c->objs[cl].sub, "Cluster") != 0)
                    continue;
                const FbxNode* cln = c->objs[cl].n;
                size_t n = 0;
                double* tm = fbx_array_f64(fbx_prop(fbx_find(cln, "Transform"), 0), &n);
                dmat4 tx_mesh = dm_identity();
                if (tm && n == 16) memcpy(tx_mesh.m, tm, sizeof tx_mesh.m);
                free(tm);
                double* tl = fbx_array_f64(fbx_prop(fbx_find(cln, "TransformLink"), 0), &n);
                dmat4 tx_bone;
                bool has_bone = tl && n == 16;
                if (has_bone) memcpy(tx_bone.m, tl, sizeof tx_bone.m);
                free(tl);
                double* ta = fbx_array_f64(fbx_prop(fbx_find(cln, "TransformAssociateModel"), 0), &n);
                dmat4 tx_arm;
                bool has_arm = ta && n == 16;
                if (has_arm) memcpy(tx_arm.m, ta, sizeof tx_arm.m);
                free(ta);
                dmat4 mesh_matrix = tx_mesh;
                if (has_bone) {
                    mesh_matrix = dm_mul(tx_bone, tx_mesh);
                    c->nodes[ni].bind = tx_bone;
                    c->nodes[ni].has_bind = true;
                }
                FxCluster fc = { cl, NULL, 0 };
                FOR_OUT(c, cl, ks) { // Cluster -> Skin -> Geometry -> Models
                    int sk = c->conns[ks].dst;
                    if (c->conns[ks].op || sk < 0 || strcmp(c->objs[sk].kind, "Deformer") != 0 || strcmp(c->objs[sk].sub, "Skin") != 0)
                        continue;
                    FOR_OUT(c, sk, kg) {
                        int ge = c->conns[kg].dst;
                        if (c->conns[kg].op || ge < 0 || strcmp(c->objs[ge].kind, "Geometry") != 0 || strcmp(c->objs[ge].sub, "Mesh") != 0)
                            continue;
                        FOR_OUT(c, ge, km) {
                            int mo = c->conns[km].dst;
                            int mn = !c->conns[km].op && mo >= 0 ? c->node_of[mo] : -1;
                            if (mn < 0) continue;
                            FxNode* m = &c->nodes[mn];
                            int arm = c->nodes[ni].armature, s_i = -1;
                            for (int q = 0; q < m->nsetup; q++)
                                if (m->setups[q].arm == arm) s_i = q;
                            if (s_i < 0) {
                                FxSetup* ns = realloc(m->setups, sizeof *ns * (size_t)(m->nsetup + 1));
                                if (!ns) {
                                    c->oom = true;
                                    continue;
                                }
                                m->setups = ns;
                                s_i = m->nsetup++;
                            }
                            m->setups[s_i].arm = arm;
                            m->setups[s_i].mmat = mesh_matrix;
                            m->setups[s_i].has_amat = has_arm;
                            if (has_arm) m->setups[s_i].amat = tx_arm;
                            if (!int_add(&fc.meshes, &fc.nmesh, mn)) c->oom = true;
                        }
                    }
                }
                FxNode* x = &c->nodes[ni];
                FxCluster* ncl = realloc(x->clusters, sizeof *ncl * (size_t)(x->ncl + 1));
                if (!ncl) {
                    free(fc.meshes);
                    c->oom = true;
                    continue;
                }
                x->clusters = ncl;
                x->clusters[x->ncl++] = fc;
            }
        }
        make_bind_pose_local(c, root_node, dm_identity());
        collect_armature_meshes(c, root_node);
        find_correction_matrix(c, root_node, NULL);
        task_step(0.65f);
        build_hierarchy(c, root_node); // the objects and their meshes
        task_step(0.85f);
        link_hierarchy(c, root_node);
        if (opt.animation && !c->oom) read_animations(c);
        for (int i = 0; i < tmp.armature_cap; i++)
            if (tmp.armatures[i].used) armature_update(&tmp.armatures[i]);
        if (!c->oom && opt.armatures) rgbmocap_finish(c, c->rgbmocap, &rgb);
        ok = !c->oom;
    }
    if (!ok) {
        bool corrupt = !objects;
        scene_clear(&tmp);
        ctx_free(c);
        free(c);
        if (err && err_cap)
            snprintf(err, err_cap, "%s", corrupt ? TR("Arquivo FBX inválido ou corrompido.") : TR("Memória insuficiente."));
        return false;
    }
    // Report what Tlender has no place for
    if (c->vertex_colors) io_report_warn(rep, TR("%d malha(s) do FBX com cores de vértice (ignoradas)."), c->vertex_colors);
    if (c->unsupported_geoms) io_report_warn(rep, TR("%d geometria(s) que não são malhas (curvas NURBS, linhas) viraram vazios."), c->unsupported_geoms);
    if (c->skipped_faces) io_report_warn(rep, TR("%d face(s) inválidas do FBX ignoradas."), c->skipped_faces);
    if (c->geom_transforms) io_report_warn(rep, TR("%d objeto(s) com transformação geométrica (pivô do 3ds Max) aplicada ao objeto."), c->geom_transforms);
    if (c->area_lights) io_report_warn(rep, TR("%d luz(es) de área importadas como pontuais (como no Blender)."), c->area_lights);
    if (c->missing_images) io_report_warn(rep, TR("%d imagem(ns) do FBX não encontradas."), c->missing_images);
    if (c->embedded_images) {
        io_report_warn(rep, TR("%d imagem(ns) embutidas extraídas para %s.fbm."), c->embedded_images, c->base);
    }
    if (c->extracted_failed) io_report_warn(rep, TR("%d imagem(ns) embutidas não puderam ser extraídas."), c->extracted_failed);
    if (c->ignored_links) io_report_warn(rep, TR("Texturas sem equivalente ignoradas: %s."), c->ignored_props);
    if (c->approx_textures) io_report_warn(rep, TR("%d textura(s) com rotação e escala não uniforme aproximadas."), c->approx_textures);
    if (c->curves_other) io_report_warn(rep, TR("%d curva(s) de animação de outras propriedades ignoradas."), c->curves_other);
    if (c->ignored_rigged_anim) io_report_warn(rep, TR("Animação de %d malha(s) deformadas por armature ignorada (como no Blender)."), c->ignored_rigged_anim);
    double fps = c->fps;
    bool animated = false;
    for (int i = 0; i < tmp.action_cap; i++) animated |= tmp.actions[i].used;
    ctx_free(c);
    free(c);
    if (!io_import_finish(s, &tmp, &opt, rep, err, err_cap)) return false;
    if (animated) s->fps = (float)fps; // Blender sets the scene's frame rate from the file
    if (animated && rgb.found && rgb.last >= rgb.first) { // a mocap clip: the scene plays its motion (the reference frame left out)
        s->frame_start = rgb.first;
        s->frame_end = rgb.last;
    }
    rep->seconds = tl_time_seconds() - t0;
    return true;
}
