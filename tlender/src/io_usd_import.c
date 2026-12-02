// USD import (io_usd.h): the composed stage (io_usd_data.c) converted into a scene of its own, then appended by
// io_import_finish. Follows Blender's USD importer (5.1): an Xform with a single child data prim without its own
// transform becomes one object named after the child; Scopes become empties; units (metersPerUnit) and the up axis
// go to the root objects; UsdPreviewSurface materials; lights converted to Blender's power conventions; UsdSkel
// skeletons as armatures with their skin weights and SkelAnimation as an action; xformOp time samples as keys.
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "armature.h"
#include "i18n.h"
#include "tasks.h"
#include "io_usd_internal.h"
#include "platform.h"
#include "shapekey.h"
#include "usd_layers.h"
#include "mtlx.h"
#include "mesh_attr.h"
#include "io_abc.h"

typedef struct SkinJob {
    int obj;            // mesh object
    UsdPrim* mesh;
    UsdPrim* skel;
} SkinJob;

typedef struct Imp {
    UsdStage* st;
    Scene* s;
    const IoImportOptions* opt;
    IoReport* rep;
    mat4 root_xf;       // axes and units, for the root objects
    double tcps, fps, t0;
    bool any_anim;
    double anim_t0, anim_t1;
    UsdPrim** mats;     // material prims already converted, and their scene index
    int* mat_index;
    int nmats, matcap;
    UsdPrim** skels;    // skeleton prims and their armature objects
    int* skel_obj;
    int nskels, skelcap;
    SkinJob* skins;
    int nskins, skincap;
    const char** name_key;  // per object: the prim path Blender orders its readers by, and the name it wants
    const char** name_want;
    int name_cap;
    // What the report tells
    int unsupported, unsupported_shaders, invisible, guides, instancers, animated_points, animated_attrs;
    int ortho_cameras, missing_tex, holes, bad_faces, shear, dome, cylinder_lights, capsules;
    int left_handed, reset_xform, blend_inbetweens;
    char unsupported_types[256];
    // P6: per object of the scene being built, the prims of its transform and data (the link to the stage), and per
    // material its prim, surface shader and kind (UsdLinkShader)
    const char** link_xf;
    const char** link_data;
    bool* link_anim;
    int link_cap;
    const char** mat_prim;
    const char** mat_shader;
    int* mat_kind;
    int mat_link_cap;
    // M6c: the meshes made, by the prim they came from (a prim referencing another shares its mesh)
    const UsdPrim** share_key;
    int* share_mesh;
    int nshare, sharecap;
    int shared;
    const char* file_path;  // S41: the file a Mesh Sequence Cache reads the animated points from
    int caches;
} Imp;

static void link_material(Imp* im, int mi, const UsdPrim* mat, const UsdPrim* sh, int kind);

// --- Values at a time ----------------------------------------------------------------------------------------------

// The value of an attribute at t: its time samples (the one at or before t) or its default; NULL when none.
static const UsdValue* attr_value(const UsdProp* pr, double t) {
    if (!pr) return NULL;
    if (pr->nsamples > 0) {
        int i = 0;
        while (i + 1 < pr->nsamples && pr->times[i + 1] <= t) i++;
        const UsdValue* v = &pr->samples[i];
        return v->type && v->type != UT_VALUE_BLOCK ? v : NULL;
    }
    return pr->def.type && pr->def.type != UT_VALUE_BLOCK ? &pr->def : NULL;
}

static void quat_nlerp_d(const double* a, const double* b, double t, double* out) {
    double dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], s = dot < 0 ? -1.0 : 1.0;
    float qa[4], qb[4], qo[4];
    for (int k = 0; k < 4; k++) qa[k] = (float)a[k], qb[k] = (float)(b[k] * s);
    quat_slerp(qa, qb, (float)t, qo);
    for (int k = 0; k < 4; k++) out[k] = qo[k];
}

// Numbers of an attribute at t, linearly interpolated between samples (quaternions by slerp). Returns how many.
static int attr_doubles(const UsdProp* pr, double t, double* out, int n) {
    if (!pr) return 0;
    if (pr->nsamples <= 1) return usd_value_doubles(attr_value(pr, t), out, n);
    int i = 0;
    while (i + 1 < pr->nsamples && pr->times[i + 1] <= t) i++;
    if (t <= pr->times[0] || i + 1 >= pr->nsamples) return usd_value_doubles(attr_value(pr, t), out, n);
    double a[16], b[16];
    int na = usd_value_doubles(&pr->samples[i], a, n < 16 ? n : 16);
    int nb = usd_value_doubles(&pr->samples[i + 1], b, n < 16 ? n : 16);
    if (na != nb || na == 0) return usd_value_doubles(&pr->samples[i], out, n);
    double f = (t - pr->times[i]) / (pr->times[i + 1] - pr->times[i]);
    int type = pr->samples[i].type;
    if ((type == UT_QUATF || type == UT_QUATD || type == UT_QUATH) && na == 4) quat_nlerp_d(a, b, f, out);
    else
        for (int k = 0; k < na; k++) out[k] = a[k] + (b[k] - a[k]) * f;
    return na;
}

static double attr_double(const UsdPrim* p, const char* name, double t, double def) {
    double v;
    return attr_doubles(usd_prop(p, name), t, &v, 1) == 1 ? v : def;
}

static const char* attr_token(const UsdPrim* p, const char* name, double t) {
    return usd_value_str(attr_value(usd_prop(p, name), t), 0);
}

static bool is_animated(const UsdProp* pr) {
    if (!pr || pr->nsamples < 2) return false;
    double a[16], b[16];
    for (int i = 1; i < pr->nsamples; i++) {
        int na = usd_value_doubles(&pr->samples[0], a, 16), nb = usd_value_doubles(&pr->samples[i], b, 16);
        if (na != nb) return true;
        for (int k = 0; k < na; k++)
            if (fabs(a[k] - b[k]) > 1e-9 * (1.0 + fabs(a[k]))) return true;
    }
    return false;
}

// --- Matrices (double, column-major like mat4) ---------------------------------------------------------------------

typedef struct DMat {
    double m[16];
} DMat;

static DMat dm_identity(void) {
    DMat r;
    memset(&r, 0, sizeof r);
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0;
    return r;
}

static DMat dm_mul(DMat a, DMat b) {
    DMat r;
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++) {
            double s = 0;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + rr] * b.m[c * 4 + k];
            r.m[c * 4 + rr] = s;
        }
    return r;
}

static DMat dm_rot(int axis, double deg) {
    DMat r = dm_identity();
    double a = deg * (TL_PI / 180.0), c = cos(a), s = sin(a);
    int i = (axis + 1) % 3, j = (axis + 2) % 3;
    r.m[i * 4 + i] = c;
    r.m[j * 4 + j] = c;
    r.m[i * 4 + j] = s;
    r.m[j * 4 + i] = -s;
    return r;
}

static bool dm_inverse(DMat a, DMat* out) {
    mat4 f, inv;
    for (int i = 0; i < 16; i++) f.m[i] = (float)a.m[i];
    if (!mat4_inverse(f, &inv)) return false;
    // One Newton step in double for precision: X = X (2I - A X)
    DMat x;
    for (int i = 0; i < 16; i++) x.m[i] = inv.m[i];
    DMat ax = dm_mul(a, x), t;
    for (int i = 0; i < 16; i++) t.m[i] = -ax.m[i] + ((i % 5) == 0 ? 2.0 : 0.0);
    *out = dm_mul(x, t);
    return true;
}

static mat4 dm_to_m4(DMat d) {
    mat4 m;
    for (int i = 0; i < 16; i++) m.m[i] = (float)d.m[i];
    return m;
}

static DMat dm_from_m4(mat4 m) {
    DMat d;
    for (int i = 0; i < 16; i++) d.m[i] = m.m[i];
    return d;
}

// The op type of "xformOp:<type>[:suffix]" (after an optional "!invert!").
static bool op_type(const char* op, char* type, size_t cap) {
    if (strncmp(op, "xformOp:", 8) != 0) return false;
    const char* t = op + 8;
    size_t n = 0;
    while (t[n] && t[n] != ':' && n + 1 < cap) type[n] = t[n], n++;
    type[n] = '\0';
    return true;
}

// The prim's local transform at t (xformOpOrder, as UsdGeomXformable::GetLocalTransformation): column-major, the
// ops in order (translate, rotate, scale: M = T R S). *reset: the ops start with !resetXformStack!.
static DMat xform_local(const UsdPrim* p, double t, bool* reset) {
    DMat m = dm_identity();
    if (reset) *reset = false;
    const UsdValue* order = attr_value(usd_prop(p, "xformOpOrder"), t);
    if (!order) return m;
    for (uint32_t i = 0; i < order->n; i++) {
        const char* op = usd_value_str(order, (int)i);
        if (!op) continue;
        if (strcmp(op, "!resetXformStack!") == 0) {
            m = dm_identity();
            if (reset) *reset = true;
            continue;
        }
        bool inv = strncmp(op, "!invert!", 8) == 0;
        const char* name = inv ? op + 8 : op;
        char type[32];
        const UsdProp* pr = usd_prop(p, name);
        if (!pr || !op_type(name, type, sizeof type)) continue;
        double v[16] = { 0 };
        int n = attr_doubles(pr, t, v, 16);
        DMat o = dm_identity();
        if (strcmp(type, "translate") == 0 && n >= 3) {
            o.m[12] = v[0], o.m[13] = v[1], o.m[14] = v[2];
        } else if (strcmp(type, "scale") == 0 && n >= 3) {
            o.m[0] = v[0], o.m[5] = v[1], o.m[10] = v[2];
        } else if (strcmp(type, "rotateX") == 0 && n >= 1) o = dm_rot(0, v[0]);
        else if (strcmp(type, "rotateY") == 0 && n >= 1) o = dm_rot(1, v[0]);
        else if (strcmp(type, "rotateZ") == 0 && n >= 1) o = dm_rot(2, v[0]);
        else if (strncmp(type, "rotate", 6) == 0 && strlen(type) == 9 && n >= 3) {
            // rotateABC: about A first, then B, then C (the angles are x, y, z): R = Rc Rb Ra
            for (int k = 0; k < 3; k++) {
                int axis = type[6 + k] - 'X';
                if (axis < 0 || axis > 2) break;
                o = dm_mul(dm_rot(axis, v[axis]), o);
            }
        } else if (strcmp(type, "orient") == 0 && n >= 4) {
            float q[4] = { (float)v[0], (float)v[1], (float)v[2], (float)v[3] };
            quat_normalize(q);
            mat4 r = mat4_from_quat(q);
            o = dm_from_m4(r);
        } else if (strcmp(type, "transform") == 0 && n >= 16) {
            memcpy(o.m, v, sizeof o.m); // USD's row-major row-vector matrix is Tlender's column-major one
        } else continue;
        if (inv) {
            DMat iv;
            if (dm_inverse(o, &iv)) o = iv;
        }
        m = dm_mul(m, o);
    }
    return m;
}

static bool xform_has_ops(const UsdPrim* p) {
    const UsdValue* order = attr_value(usd_prop(p, "xformOpOrder"), 0.0);
    return order && order->n > 0;
}

// Union of the sample times of the transform ops (sorted); returns the count (malloc'd *out).
static int xform_times(const UsdPrim* p, double** out) {
    *out = NULL;
    const UsdValue* order = attr_value(usd_prop(p, "xformOpOrder"), 0.0);
    if (!order) return 0;
    int n = 0, cap = 0;
    double* t = NULL;
    bool animated = false;
    for (uint32_t i = 0; i < order->n; i++) {
        const char* op = usd_value_str(order, (int)i);
        if (!op) continue;
        if (strncmp(op, "!invert!", 8) == 0) op += 8;
        const UsdProp* pr = usd_prop(p, op);
        if (!pr) continue;
        animated |= is_animated(pr);
        for (int k = 0; k < pr->nsamples; k++) {
            if (n >= cap) {
                cap = cap ? cap * 2 : 64;
                double* nt = realloc(t, sizeof *nt * (size_t)cap);
                if (!nt) {
                    free(t);
                    return 0;
                }
                t = nt;
            }
            t[n++] = pr->times[k];
        }
    }
    if (!animated) {
        free(t);
        return 0;
    }
    // Sort and unique (insertion: the lists are nearly sorted)
    for (int i = 1; i < n; i++) {
        double x = t[i];
        int j = i;
        while (j > 0 && t[j - 1] > x) t[j] = t[j - 1], j--;
        t[j] = x;
    }
    int u = 0;
    for (int i = 0; i < n; i++)
        if (u == 0 || t[i] != t[u - 1]) t[u++] = t[i];
    *out = t;
    return u;
}

// --- Objects -------------------------------------------------------------------------------------------------------

static void set_trs(Imp* im, Object* o, mat4 m) {
    vec3 loc, scale;
    mat4 rot;
    mat4_decompose(m, &loc, &rot, &scale);
    o->loc = loc;
    o->rot = mat4_to_euler_xyz(rot);
    o->scale = scale;
    // A shear the decomposition loses (non-orthogonal axes)
    vec3 x = v3(m.m[0], m.m[1], m.m[2]), y = v3(m.m[4], m.m[5], m.m[6]), z = v3(m.m[8], m.m[9], m.m[10]);
    float lx = v3_len(x), ly = v3_len(y), lz = v3_len(z);
    if (lx > 1e-12f && ly > 1e-12f && lz > 1e-12f &&
        (fabsf(v3_dot(x, y)) / (lx * ly) > 1e-3f || fabsf(v3_dot(y, z)) / (ly * lz) > 1e-3f ||
         fabsf(v3_dot(x, z)) / (lx * lz) > 1e-3f))
        im->shear++;
}

static const char* prop_string(const UsdPrim* p, const char* name) {
    const UsdProp* pr = usd_prop(p, name);
    return pr ? usd_value_str(&pr->def, 0) : NULL;
}

// The local matrix of an object at t from its USD prim (and the Xform merged into it), with the root conversion.
static mat4 object_local(Imp* im, const UsdPrim* xf, const UsdPrim* data, int parent, double t) {
    DMat m = dm_identity();
    bool reset = false;
    if (xf) m = xform_local(xf, t, &reset);
    if (data && data != xf) {
        bool r2;
        DMat d = xform_local(data, t, &r2);
        m = dm_mul(m, d);
        reset |= r2;
    }
    mat4 f = dm_to_m4(m);
    if (parent < 0) f = mat4_mul(im->root_xf, f);
    (void)reset;
    return f;
}

// Keys of an object's transform at every sample time of its ops (linear, like the samples).
static void key_object(Imp* im, int obj, const UsdPrim* xf, const UsdPrim* data) {
    double* times = NULL;
    double* t2 = NULL;
    int n = xf ? xform_times(xf, &times) : 0;
    int n2 = data && data != xf ? xform_times(data, &t2) : 0;
    if (n2 > n) {
        free(times);
        times = t2;
        n = n2;
        t2 = NULL;
    }
    free(t2);
    if (n < 2 || !im->opt->animation) {
        free(times);
        return;
    }
    Object* o = &im->s->objects[obj];
    char name[TL_ACTION_NAME_LEN];
    snprintf(name, sizeof name, "%.54sAction", o->name);
    int ai = o->layer_action[0] >= 0 ? o->layer_action[0] : scene_add_action(im->s, name); // with the bones' when it has them
    if (ai < 0) {
        free(times);
        return;
    }
    Action* a = &im->s->actions[ai];
    o = &im->s->objects[obj];
    o->layer_action[0] = ai;
    FCurve* c[9];
    for (int k = 0; k < 9; k++) c[k] = action_ensure_curve(a, "", CH_LOC_X + k, NULL);
    vec3 prev = o->rot;
    for (int i = 0; i < n; i++) {
        mat4 m = object_local(im, xf, data, o->parent, times[i]);
        vec3 loc, scale;
        mat4 rot;
        mat4_decompose(m, &loc, &rot, &scale);
        vec3 e = mat4_to_euler_compat(rot, prev);
        prev = e;
        float frame = (float)(times[i] * im->fps / im->tcps);
        float vals[9] = { loc.x, loc.y, loc.z, e.x, e.y, e.z, scale.x, scale.y, scale.z };
        for (int k = 0; k < 9; k++)
            if (c[k]) fcurve_insert_ex(c[k], frame, vals[k], INTERP_LINEAR, KEYTYPE_KEYFRAME);
        if (!im->any_anim || times[i] < im->anim_t0) im->anim_t0 = times[i];
        if (!im->any_anim || times[i] > im->anim_t1) im->anim_t1 = times[i];
        im->any_anim = true;
    }
    for (int k = 0; k < 9; k++)
        if (c[k]) fcurve_handles_recalc(c[k]);
    action_touch(a);
    free(times);
}

static int new_object(Imp* im, ObjectType type, const char* name, int parent, const char* key) {
    Object* o = scene_new_object(im->s, type, NULL, v3(0, 0, 0)); // named by assign_names
    if (!o) return -1;
    o->parent = parent;
    o->parent_type = PARENT_OBJECT;
    int i = im->s->object_count - 1;
    if (i >= im->name_cap) {
        int cap = im->name_cap ? im->name_cap * 2 : 64;
        while (cap <= i) cap *= 2;
        const char** k = realloc((void*)im->name_key, sizeof *k * (size_t)cap);
        if (k) im->name_key = k;
        const char** w = realloc((void*)im->name_want, sizeof *w * (size_t)cap);
        if (w) im->name_want = w;
        if (k && w) im->name_cap = cap;
    }
    if (i < im->name_cap) {
        im->name_key[i] = key ? key : "";
        im->name_want[i] = name && name[0] ? name : "Object";
    }
    snprintf(o->name, sizeof o->name, "%s", name && name[0] ? name : "Object");
    return i;
}

static const char* const* g_sort_keys;
static int cmp_key(const void* a, const void* b) {
    int x = *(const int*)a, y = *(const int*)b;
    int c = strcmp(g_sort_keys[x], g_sort_keys[y]);
    return c ? c : x - y;
}

static bool name_used(char (*used)[TL_NAME_LEN], int n, const char* name) {
    for (int i = 0; i < n; i++)
        if (strcmp(used[i], name) == 0) return true;
    return false;
}

// Names in the order of the prims' paths, the repeated ones with Blender's ".001", ".002"... (Blender's importer
// creates its objects sorted by path, so "Geo" goes to the first path).
// want, or Blender's "want.001", "want.002"... when the name is used.
static void unique_in(char (*used)[TL_NAME_LEN], int nu, const char* want, char* name) {
    snprintf(name, TL_NAME_LEN, "%s", want);
    if (!name_used(used, nu, name)) return;
    char stem[TL_NAME_LEN];
    snprintf(stem, sizeof stem, "%s", want);
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && isdigit((unsigned char)stem[len - 3]) && isdigit((unsigned char)stem[len - 2]) &&
        isdigit((unsigned char)stem[len - 1]))
        stem[len - 4] = '\0';
    for (int q = 1; q < 100000; q++) {
        snprintf(name, TL_NAME_LEN, "%.55s.%03d", stem, q);
        if (!name_used(used, nu, name)) return;
    }
}

static const char** g_mat_paths;
static int cmp_mat(const void* a, const void* b) {
    int x = *(const int*)a, y = *(const int*)b;
    int c = strcmp(g_mat_paths[x], g_mat_paths[y]);
    return c ? c : x - y;
}

// Names in the order of the prims' paths, the repeated ones with Blender's ".001", ".002"... (Blender's importer
// creates its objects, and the materials of their meshes, sorted by path: "Geo" goes to the first path).
static void assign_names(Imp* im) {
    Scene* s = im->s;
    int n = s->object_count < im->name_cap ? s->object_count : im->name_cap;
    int cap = n > im->nmats ? n : im->nmats;
    int* order = malloc(sizeof(int) * (size_t)(cap + 1));
    char(*used)[TL_NAME_LEN] = malloc(sizeof *used * (size_t)(cap + 1));
    const char** paths = malloc(sizeof(char*) * (size_t)(im->nmats + 1));
    if (!order || !used || !paths) {
        free(order);
        free(used);
        free(paths);
        return;
    }
    for (int i = 0; i < n; i++) order[i] = i;
    g_sort_keys = im->name_key;
    qsort(order, (size_t)n, sizeof *order, cmp_key);
    int nu = 0;
    for (int k = 0; k < n; k++) {
        int i = order[k];
        char name[TL_NAME_LEN];
        unique_in(used, nu, im->name_want[i], name);
        snprintf(used[nu++], TL_NAME_LEN, "%s", name);
        Object* o = &s->objects[i];
        Action* act = scene_action(s, o->layer_action[0]);
        char old_act[TL_ACTION_NAME_LEN];
        snprintf(old_act, sizeof old_act, "%.54sAction", o->name);
        if (act && strcmp(act->name, old_act) == 0) snprintf(act->name, sizeof act->name, "%.54sAction", name);
        snprintf(o->name, sizeof o->name, "%s", name);
    }
    // Materials
    for (int i = 0; i < im->nmats; i++) {
        order[i] = i;
        paths[i] = im->mats[i]->path ? im->mats[i]->path : "";
    }
    g_mat_paths = paths;
    qsort(order, (size_t)im->nmats, sizeof *order, cmp_mat);
    nu = 0;
    for (int k = 0; k < im->nmats; k++) {
        int i = order[k], mi = im->mat_index[i];
        if (mi < 0 || mi >= s->material_count) continue;
        const char* dn = prop_string(im->mats[i], "userProperties:blender:data_name");
        char name[TL_NAME_LEN];
        unique_in(used, nu, dn && dn[0] ? dn : im->mats[i]->name, name);
        snprintf(used[nu++], TL_NAME_LEN, "%s", name);
        snprintf(s->materials[mi].name, sizeof s->materials[mi].name, "%s", name);
    }
    free(order);
    free(used);
    free(paths);
}

// --- Materials -----------------------------------------------------------------------------------------------------

static UsdPrim* prim_at(Imp* im, const char* path, char* prop, size_t cap) {
    const char* dot = strrchr(path, '.');
    const char* slash = strrchr(path, '/');
    if (prop) prop[0] = '\0';
    if (dot && (!slash || dot > slash)) {
        if (prop) snprintf(prop, cap, "%s", dot + 1);
        char buf[2048];
        snprintf(buf, sizeof buf, "%.*s", (int)(dot - path), path);
        return usd_find_prim(im->st, im->st->root, buf);
    }
    return usd_find_prim(im->st, im->st->root, path);
}

static const char* shader_id(const UsdPrim* p) {
    const char* id = prop_string(p, "info:id");
    return id ? id : "";
}

static int wrap_mode(const char* w) {
    if (!w) return IMAGE_EXT_REPEAT;
    if (strcmp(w, "mirror") == 0) return IMAGE_EXT_MIRROR;
    if (strcmp(w, "clamp") == 0) return IMAGE_EXT_EXTEND;
    if (strcmp(w, "black") == 0) return IMAGE_EXT_CLIP;
    return IMAGE_EXT_REPEAT;
}

// The UsdUVTexture `tex_prim` read through its output `out` into t.
static void read_texture(Imp* im, UsdPrim* tp, const char* out, bool data_input, IoTexture* t) {
    io_texture_default(t);
    const UsdProp* fp = usd_prop(tp, "inputs:file");
    const char* file = fp ? usd_value_str(attr_value(fp, im->t0), 0) : NULL;
    if (file && file[0]) {
        char path[TL_IMAGE_PATH_LEN];
        if (!usd_resolve_asset(im->st, fp->layer, file, path, sizeof path)) {
            im->missing_tex++;
            if (fp->layer && !fp->layer->zip) { // keep the path where it should be (the material shows it missing)
                char dir[1024];
                io_dirname(fp->layer->path, dir, sizeof dir);
                io_resolve_path(dir, file, path, sizeof path);
            } else snprintf(path, sizeof path, "%s", file);
        }
        snprintf(t->path, sizeof t->path, "%s", path);
    }
    t->channel = strcmp(out, "outputs:r") == 0 ? 0 : strcmp(out, "outputs:g") == 0 ? 1 : strcmp(out, "outputs:b") == 0 ? 2
               : strcmp(out, "outputs:a") == 0 ? 3 : -1;
    const char* cs = attr_token(tp, "inputs:sourceColorSpace", im->t0);
    t->non_color = cs ? strcmp(cs, "raw") == 0 || (strcmp(cs, "auto") == 0 && data_input) : data_input;
    t->extension = wrap_mode(attr_token(tp, "inputs:wrapS", im->t0));
    // st: a primvar reader, maybe through a UsdTransform2d
    const UsdProp* st = usd_prop(tp, "inputs:st");
    for (int depth = 0; st && st->has_targets && st->ntargets && depth < 8; depth++) {
        char prop[256];
        UsdPrim* src = prim_at(im, st->targets[0], prop, sizeof prop);
        if (!src) break;
        const char* id = shader_id(src);
        if (strcmp(id, "UsdTransform2d") == 0) {
            double sc[2] = { 1, 1 }, tr[2] = { 0, 0 };
            attr_doubles(usd_prop(src, "inputs:scale"), im->t0, sc, 2);
            attr_doubles(usd_prop(src, "inputs:translation"), im->t0, tr, 2);
            t->scale[0] = (float)sc[0];
            t->scale[1] = (float)sc[1];
            t->offset[0] = (float)tr[0];
            t->offset[1] = (float)tr[1];
            t->rotation = (float)(attr_double(src, "inputs:rotation", im->t0, 0.0) * TL_PI / 180.0);
            st = usd_prop(src, "inputs:in");
            continue;
        }
        if (src->type_name[0] && strcmp(src->type_name, "Shader") != 0) { // a Material / NodeGraph input
            st = usd_prop(src, prop);
            continue;
        }
        break; // UsdPrimvarReader_float2: the mesh's UV map
    }
}

// The value an input holds, or the texture it is connected to (following Material/NodeGraph interface inputs).
// Returns 0: neither, 1: a value in val, 2: a texture in tex.
static int read_input(Imp* im, UsdPrim* shader, const char* input, bool data_input, double* val, int nval, IoTexture* tex) {
    const UsdProp* pr = usd_prop(shader, input);
    for (int depth = 0; pr && depth < 8; depth++) {
        if (pr->has_targets && pr->ntargets) {
            char prop[256];
            UsdPrim* src = prim_at(im, pr->targets[0], prop, sizeof prop);
            if (!src) return 0;
            const char* id = shader_id(src);
            if (strcmp(id, "UsdUVTexture") == 0) {
                read_texture(im, src, prop, data_input, tex);
                if (!tex->path[0]) return 0;
                // scale/bias other than the defaults (or a normal map's 2/-1) are not kept
                return 2;
            }
            if (!src->type_name[0] || strcmp(src->type_name, "Shader") != 0) {
                const UsdProp* next = usd_prop(src, prop);
                if (next == pr) return 0;
                pr = next;
                continue;
            }
            im->unsupported_shaders++;
            return 0;
        }
        return attr_doubles(pr, im->t0, val, nval) > 0 ? 1 : 0;
    }
    return 0;
}

static UsdPrim* surface_shader(Imp* im, UsdPrim* mat) {
    static const char* const outs[] = { "outputs:surface", "outputs:preview:surface", "outputs:usd:surface" };
    for (size_t i = 0; i < sizeof outs / sizeof outs[0]; i++) {
        const UsdProp* pr = usd_prop(mat, outs[i]);
        for (int depth = 0; pr && pr->has_targets && pr->ntargets && depth < 8; depth++) {
            char prop[256];
            UsdPrim* src = prim_at(im, pr->targets[0], prop, sizeof prop);
            if (!src) break;
            if (strcmp(src->type_name, "Shader") == 0) return src;
            pr = usd_prop(src, prop); // through a NodeGraph's output
        }
    }
    for (int i = 0; i < mat->nkids; i++) // no connection: a UsdPreviewSurface child
        if (strcmp(shader_id(mat->kids[i]), "UsdPreviewSurface") == 0) return mat->kids[i];
    return NULL;
}

static int convert_material(Imp* im, UsdPrim* mat) {
    for (int i = 0; i < im->nmats; i++)
        if (im->mats[i] == mat) return im->mat_index[i];
    IoPbr p;
    io_pbr_default(&p);
    const char* dn = prop_string(mat, "userProperties:blender:data_name");
    snprintf(p.name, sizeof p.name, "%s", dn && dn[0] ? dn : mat->name);
    UsdPrim* sh = surface_shader(im, mat);
    if (!sh || strcmp(shader_id(sh), "UsdPreviewSurface") != 0) { // P6: a MaterialX network (outputs:mtlx:surface)
        MtlxGraph g;
        int mi = -1;
        if (usd_mtlx_read(im->st, mat, &g)) {
            snprintf(g.name, sizeof g.name, "%s", p.name);
            mi = mtlx_material_from_graph(im->s, &g, NULL, NULL, 0);
            if (mi >= 0) {
                int model = mtlx_model_of(g.nodes[g.surface].cat);
                link_material(im, mi, mat, usd_mtlx_surface(im->st, mat),
                              model == MTLX_STANDARD_SURFACE ? USD_SHADER_MTLX_SS : model == MTLX_OPEN_PBR ? USD_SHADER_MTLX_OPENPBR : USD_SHADER_OTHER);
            }
        }
        mtlx_graph_free(&g);
        if (mi >= 0) {
            if (im->nmats >= im->matcap) {
                int cap = im->matcap ? im->matcap * 2 : 16;
                UsdPrim** m2 = realloc(im->mats, sizeof *m2 * (size_t)cap);
                int* x = realloc(im->mat_index, sizeof *x * (size_t)cap);
                if (m2) im->mats = m2;
                if (x) im->mat_index = x;
                if (!m2 || !x) return mi;
                im->matcap = cap;
            }
            im->mats[im->nmats] = mat;
            im->mat_index[im->nmats++] = mi;
            return mi;
        }
    }
    if (sh && strcmp(shader_id(sh), "UsdPreviewSurface") == 0) {
        double v[4];
        IoTexture t;
        int r = read_input(im, sh, "inputs:diffuseColor", false, v, 3, &t);
        if (r == 1) p.base_color[0] = (float)v[0], p.base_color[1] = (float)v[1], p.base_color[2] = (float)v[2];
        else if (r == 2) p.base_color_tex = t;
        else p.base_color[0] = p.base_color[1] = p.base_color[2] = 0.18f; // UsdPreviewSurface's fallback
        if (r == 0 && !usd_prop(sh, "inputs:diffuseColor")) p.base_color[0] = p.base_color[1] = p.base_color[2] = 0.18f;
        r = read_input(im, sh, "inputs:emissiveColor", false, v, 3, &t);
        if (r == 1 && (v[0] > 0 || v[1] > 0 || v[2] > 0)) {
            p.emission_color[0] = (float)v[0], p.emission_color[1] = (float)v[1], p.emission_color[2] = (float)v[2];
            p.emission_strength = 1.0f;
        } else if (r == 2) {
            p.emission_tex = t;
            p.emission_strength = 1.0f;
        }
        r = read_input(im, sh, "inputs:metallic", true, v, 1, &t);
        if (r == 1) p.metallic = (float)v[0];
        else if (r == 2) p.metallic_tex = t;
        r = read_input(im, sh, "inputs:roughness", true, v, 1, &t);
        if (r == 1) p.roughness = (float)v[0];
        else if (r == 2) p.roughness_tex = t;
        else p.roughness = 0.5f;
        r = read_input(im, sh, "inputs:ior", true, v, 1, &t);
        if (r == 1) p.ior = (float)v[0];
        r = read_input(im, sh, "inputs:opacity", true, v, 1, &t);
        if (r == 1) p.alpha = (float)v[0];
        else if (r == 2) p.alpha_tex = t;
        p.base_color[3] = p.alpha;
        r = read_input(im, sh, "inputs:opacityThreshold", true, v, 1, &t);
        if (r == 1) p.alpha_cutoff = (float)v[0];
        p.alpha_blend = p.alpha < 1.0f || p.alpha_tex.path[0];
        r = read_input(im, sh, "inputs:clearcoat", true, v, 1, &t);
        if (r == 1) p.coat = (float)v[0];
        r = read_input(im, sh, "inputs:clearcoatRoughness", true, v, 1, &t);
        if (r == 1) p.coat_roughness = (float)v[0];
        r = read_input(im, sh, "inputs:normal", true, v, 3, &t);
        if (r == 2) {
            p.normal_tex = t;
            p.normal_tex.non_color = true;
        }
        int spec = 0;
        double sw;
        if (read_input(im, sh, "inputs:useSpecularWorkflow", true, &sw, 1, &t) == 1) spec = (int)sw;
        if (spec) {
            r = read_input(im, sh, "inputs:specularColor", false, v, 3, &t);
            if (r == 1) p.specular_tint[0] = (float)v[0], p.specular_tint[1] = (float)v[1], p.specular_tint[2] = (float)v[2];
            im->unsupported_shaders++;
        }
    } else if (sh) {
        im->unsupported_shaders++;
    }
    int mi = io_material_from_pbr(im->s, &p);
    link_material(im, mi, mat, sh, sh && strcmp(shader_id(sh), "UsdPreviewSurface") == 0 ? USD_SHADER_PREVIEW : USD_SHADER_OTHER);
    if (im->nmats >= im->matcap) {
        int cap = im->matcap ? im->matcap * 2 : 16;
        UsdPrim** m = realloc(im->mats, sizeof *m * (size_t)cap);
        int* x = realloc(im->mat_index, sizeof *x * (size_t)cap);
        if (m) im->mats = m;
        if (x) im->mat_index = x;
        if (!m || !x) return mi;
        im->matcap = cap;
    }
    im->mats[im->nmats] = mat;
    im->mat_index[im->nmats++] = mi;
    return mi;
}

// The material bound to a prim (its own binding or an ancestor's; Blender's "full" purpose first).
static UsdPrim* bound_material(Imp* im, UsdPrim* p, bool inherit) {
    static const char* const rels[] = { "material:binding:full", "material:binding", "material:binding:preview" };
    for (UsdPrim* q = p; q && q->parent; q = inherit ? q->parent : NULL) {
        for (size_t i = 0; i < sizeof rels / sizeof rels[0]; i++) {
            const UsdProp* r = usd_prop(q, rels[i]);
            if (r && r->rel && r->ntargets) {
                UsdPrim* m = usd_find_prim(im->st, im->st->root, r->targets[0]);
                if (m) return m;
            }
        }
        if (!inherit) break;
    }
    return NULL;
}

// --- Meshes --------------------------------------------------------------------------------------------------------

// The UV primvar: "primvars:st", else the first texCoord2f primvar, else "primvars:UVMap" / a float2 one.
static const UsdProp* uv_primvar(const UsdPrim* p) {
    const UsdProp* pr = usd_prop(p, "primvars:st");
    if (pr) return pr;
    for (int i = 0; i < p->nprops; i++) {
        const UsdProp* x = p->props[i];
        if (strncmp(x->name, "primvars:", 9) == 0 && x->type_name && strncmp(x->type_name, "texCoord2", 9) == 0 &&
            !strstr(x->name + 9, ":indices"))
            return x;
    }
    for (int i = 0; i < p->nprops; i++) {
        const UsdProp* x = p->props[i];
        if (strncmp(x->name, "primvars:", 9) == 0 && x->type_name && strncmp(x->type_name, "float2[]", 8) == 0 &&
            !strstr(x->name + 9, ":"))
            return x;
    }
    return NULL;
}

static const UsdValue* primvar_indices(const UsdPrim* p, const UsdProp* pv, double t) {
    char name[600];
    snprintf(name, sizeof name, "%s:indices", pv->name);
    return attr_value(usd_prop(p, name), t);
}

// Room for the vertices, corners and faces of a mesh read in one go (mesh_add_* then never reallocate).
static bool mesh_reserve(Mesh* m, uint32_t nv, uint32_t nl, uint32_t nf) {
    m->co = malloc(sizeof *m->co * (nv ? nv : 1));
    m->vsel = malloc(sizeof *m->vsel * (nv ? nv : 1));
    m->loops = malloc(sizeof *m->loops * (nl ? nl : 1));
    m->uv = malloc(sizeof *m->uv * (nl ? nl : 1));
    m->lflag = malloc(sizeof *m->lflag * (nl ? nl : 1));
    m->face_start = malloc(sizeof *m->face_start * (nf ? nf : 1));
    m->face_size = malloc(sizeof *m->face_size * (nf ? nf : 1));
    m->face_mat = malloc(sizeof *m->face_mat * (nf ? nf : 1));
    m->face_pick = malloc(sizeof *m->face_pick * (nf ? nf : 1));
    if (!m->co || !m->vsel || !m->loops || !m->uv || !m->lflag || !m->face_start || !m->face_size || !m->face_mat ||
        !m->face_pick) {
        free(m->co), free(m->vsel), free(m->loops), free(m->uv), free(m->lflag);
        free(m->face_start), free(m->face_size), free(m->face_mat), free(m->face_pick);
        m->co = NULL, m->vsel = NULL, m->loops = NULL, m->uv = NULL, m->lflag = NULL;
        m->face_start = m->face_size = NULL, m->face_mat = m->face_pick = NULL;
        return false;
    }
    m->vert_cap = nv ? nv : 1;
    m->loop_cap = nl ? nl : 1;
    m->face_cap = nf ? nf : 1;
    return true;
}

// M6c: the mesh's other primvars as named attributes: colors (color3f / color4f, displayColor too), other UV maps
// (2 components, on the corners), floats and vectors. vertex / varying go to the points, faceVarying to the corners,
// uniform to the faces (with the primvar's indices); constant ones and the skeleton's / Blender's own are left out.
static void import_attrs(Imp* im, UsdPrim* p, Mesh* m, const UsdProp* uvp, const uint32_t* src_face, const uint32_t* src_start,
                         bool left, double t) {
    (void)im;
    for (int i = 0; i < p->nprops; i++) {
        const UsdProp* pr = p->props[i];
        if (pr->rel || pr == uvp || strncmp(pr->name, "primvars:", 9) != 0 || !pr->type_name) continue;
        const char* name = pr->name + 9;
        size_t nl = strlen(name);
        if (strncmp(name, "skel:", 5) == 0 || strncmp(name, "blender:", 8) == 0 || strcmp(name, "normals") == 0 ||
            (nl > 8 && strcmp(name + nl - 8, ":indices") == 0) || strchr(name, ':'))
            continue;
        const UsdValue* v = attr_value(pr, t);
        if (!v || !v->array || !v->n || !usd_value_is_num(v)) continue;
        int comps = usd_type_comps(v->type);
        if (comps < 1 || comps > 4) continue;
        const char* in = pr->interpolation ? pr->interpolation : "constant";
        int domain = strcmp(in, "faceVarying") == 0 ? MESH_ATTR_CORNER : strcmp(in, "uniform") == 0 ? MESH_ATTR_FACE
                   : strcmp(in, "vertex") == 0 || strcmp(in, "varying") == 0 ? MESH_ATTR_POINT : -1;
        if (domain < 0) continue;
        float* src = malloc(sizeof(float) * comps * v->n);
        if (!src) continue;
        usd_value_floats(v, src, (int)(comps * v->n));
        const UsdValue* iv = primvar_indices(p, pr, t);
        int* ix = iv && iv->n ? malloc(sizeof(int) * iv->n) : NULL;
        if (ix) usd_value_ints(iv, ix, (int)iv->n);
        bool color = strncmp(pr->type_name, "color", 5) == 0;
        float* d = mesh_attr_ensure(m, name, domain, comps, color);
        if (d) {
            uint32_t count = mesh_attr_domain_count(m, domain);
            for (uint32_t e = 0; e < count; e++) {
                int si;
                if (domain == MESH_ATTR_POINT) si = (int)e;
                else if (domain == MESH_ATTR_FACE) si = (int)src_face[e];
                else { // corner e of face f
                    uint32_t f = 0;
                    // the corners are in face order: the face of corner e by its start
                    uint32_t lo = 0, hi = m->face_count;
                    while (lo + 1 < hi) {
                        uint32_t mid = (lo + hi) / 2;
                        if (m->face_start[mid] <= e) lo = mid;
                        else hi = mid;
                    }
                    f = lo;
                    uint32_t k = e - m->face_start[f], n = m->face_size[f];
                    si = (int)(src_start[f] + (left ? n - 1 - k : k));
                }
                if (ix) si = si >= 0 && (uint32_t)si < iv->n ? ix[si] : -1;
                float* o = d + (size_t)e * comps;
                if (si >= 0 && (uint32_t)si < v->n) memcpy(o, src + (size_t)si * comps, sizeof(float) * comps);
                else memset(o, 0, sizeof(float) * comps);
            }
            mesh_attr_changed(m, name);
        }
        free(src);
        free(ix);
    }
}

// S41: animated points (a simulation's cache, a liquid's changing topology): the Mesh Sequence Cache reads them from the
// file at each frame (usd_cache.c); without animation in the options, only the first sample (reported).
static void cache_points(Imp* im, const UsdPrim* p, Object* o, const UsdProp* pp) {
    if (!im->opt->animation || !im->file_path) {
        im->animated_points++;
        return;
    }
    abc_cache_modifier_init(o, im->file_path, p->path);
    o->cache_forward = IO_AXIS_Y, o->cache_up = IO_AXIS_Z; // the points are in the prim's own space
    im->caches++;
    for (int i = 0; pp && i < pp->nsamples; i++) {
        double t = pp->times[i];
        if (!im->any_anim || t < im->anim_t0) im->anim_t0 = t;
        if (!im->any_anim || t > im->anim_t1) im->anim_t1 = t;
        im->any_anim = true;
    }
}

// S41: a Points prim (particles) as a mesh of vertices only, "radius" from its widths.
static int mesh_from_points(Imp* im, UsdPrim* p, Object* o) {
    const UsdProp* pp = usd_prop(p, "points");
    const UsdValue* pts = attr_value(pp, im->t0);
    int mi = scene_alloc_mesh(im->s);
    if (mi < 0) return -1;
    Mesh* m = &im->s->meshes[mi];
    m->refcount = 1;
    uint32_t n = pts ? pts->n : 0;
    float* co = malloc(sizeof(float) * 3 * (n ? n : 1));
    if (co) {
        usd_value_floats(pts, co, (int)n * 3);
        for (uint32_t v = 0; v < n; v++) mesh_add_vert(m, v3(co[3 * v], co[3 * v + 1], co[3 * v + 2]));
        free(co);
    }
    const UsdValue* w = attr_value(usd_prop(p, "widths"), im->t0);
    if (w && w->n == n && n) {
        float* r = mesh_attr_ensure(m, "radius", MESH_ATTR_POINT, 1, false);
        if (r) {
            usd_value_floats(w, r, (int)n);
            for (uint32_t v = 0; v < n; v++) r[v] *= 0.5f;
            mesh_attr_changed(m, "radius");
        }
    }
    mesh_rebuild(m);
    if (pp && pp->nsamples > 1) cache_points(im, p, o, pp);
    return mi;
}

static int mesh_from_prim(Imp* im, UsdPrim* p, Object* o, bool* smooth_out) {
    double t = im->t0;
    const UsdProp* pp = usd_prop(p, "points");
    const UsdValue* pts = attr_value(pp, t);
    const UsdValue* cnt = attr_value(usd_prop(p, "faceVertexCounts"), t);
    const UsdValue* idx = attr_value(usd_prop(p, "faceVertexIndices"), t);
    const UsdProp* cp = usd_prop(p, "faceVertexCounts");
    if ((pp && is_animated(pp)) || (cp && is_animated(cp))) cache_points(im, p, o, pp); // S41
    int mi = scene_alloc_mesh(im->s);
    if (mi < 0) return -1;
    Mesh* m = &im->s->meshes[mi];
    m->refcount = 1;
    uint32_t nv = pts && usd_type_comps(pts->type) == 3 ? pts->n : 0;
    float* co = nv ? malloc(sizeof(float) * 3 * nv) : NULL;
    if (nv && !co) return mi;
    if (nv) usd_value_floats(pts, co, (int)(nv * 3));
    if (nv && mesh_reserve(m, nv, idx ? idx->n : 0, cnt ? cnt->n : 0)) { // written in place, the arrays sized once
        for (uint32_t v = 0; v < nv; v++) m->co[v] = v3(co[v * 3], co[v * 3 + 1], co[v * 3 + 2]), m->vsel[v] = true;
        m->vert_count = nv;
    } else
        for (uint32_t v = 0; v < nv; v++) mesh_add_vert(m, v3(co[v * 3], co[v * 3 + 1], co[v * 3 + 2]));
    uint32_t nf = cnt ? cnt->n : 0, nl = idx ? idx->n : 0;
    int* counts = nf ? calloc(nf, sizeof(int)) : NULL;
    int* loops = nl ? calloc(nl, sizeof(int)) : NULL;
    if (nf) usd_value_ints(cnt, counts, (int)nf);
    if (nl) usd_value_ints(idx, loops, (int)nl);
    // Holes: kept as faces, like Blender's importer (reported)
    const UsdValue* holes = attr_value(usd_prop(p, "holeIndices"), t);
    if (holes) im->holes += (int)holes->n;
    uint8_t* hole = NULL;
    const char* orient = attr_token(p, "orientation", t);
    bool left = orient && strcmp(orient, "leftHanded") == 0;
    im->left_handed += left;
    // UVs
    const UsdProp* uvp = uv_primvar(p);
    const UsdValue* uvv = uvp ? attr_value(uvp, t) : NULL;
    const UsdValue* uvi = uvp ? primvar_indices(p, uvp, t) : NULL;
    const char* uv_interp = uvp && uvp->interpolation ? uvp->interpolation : "faceVarying";
    float* uv = NULL;
    int* uvix = NULL;
    uint32_t nuv = uvv && usd_type_comps(uvv->type) == 2 ? uvv->n : 0;
    if (nuv) {
        uv = malloc(sizeof(float) * 2 * nuv);
        if (uv) usd_value_floats(uvv, uv, (int)nuv * 2);
        if (uvi && uvi->n) {
            uvix = malloc(sizeof(int) * uvi->n);
            if (uvix) usd_value_ints(uvi, uvix, (int)uvi->n);
        }
    }
    uint32_t nuvi = uvix ? uvi->n : 0;
    // Faces
    uint32_t* fv = NULL;
    float (*fuv)[2] = NULL;
    uint32_t fcap = 0;
    uint32_t* src_face = nf ? malloc(sizeof(uint32_t) * nf) : NULL; // the USD face of each Tlender face
    uint32_t* src_start = nf ? malloc(sizeof(uint32_t) * nf) : NULL;
    uint32_t l = 0;
    for (uint32_t f = 0; f < nf; f++) {
        int n = counts[f];
        if (n < 0 || l + (uint32_t)n > nl) {
            im->bad_faces += (int)(nf - f);
            break;
        }
        uint32_t start = l;
        l += (uint32_t)n;
        if (hole && hole[f]) continue;
        if (n < 3) {
            im->bad_faces++;
            continue;
        }
        if ((uint32_t)n > fcap) {
            fcap = (uint32_t)n * 2;
            uint32_t* a = realloc(fv, sizeof *fv * fcap);
            float(*b)[2] = realloc(fuv, sizeof *fuv * fcap);
            if (a) fv = a;
            if (b) fuv = b;
            if (!a || !b) break;
        }
        bool ok = true;
        for (int k = 0; k < n && ok; k++) {
            int src = left ? n - 1 - k : k; // left-handed: the corners reversed (as Blender does)
            int v = loops[start + (uint32_t)src];
            if (v < 0 || (uint32_t)v >= nv) ok = false;
            else fv[k] = (uint32_t)v;
            uint32_t corner = start + (uint32_t)src;
            int ui = -1;
            if (nuv) {
                if (strcmp(uv_interp, "vertex") == 0 || strcmp(uv_interp, "varying") == 0) ui = v;
                else if (strcmp(uv_interp, "uniform") == 0) ui = (int)f;
                else if (strcmp(uv_interp, "constant") == 0) ui = 0;
                else ui = (int)corner;
                if (uvix) ui = ui >= 0 && (uint32_t)ui < nuvi ? uvix[ui] : -1;
            }
            if (ui >= 0 && (uint32_t)ui < nuv) fuv[k][0] = uv[ui * 2], fuv[k][1] = uv[ui * 2 + 1];
            else fuv[k][0] = fuv[k][1] = 0.0f;
        }
        if (!ok) {
            im->bad_faces++;
            continue;
        }
        src_face[m->face_count] = f;
        src_start[m->face_count] = start;
        mesh_add_face_uv(m, fv, nuv ? (const float(*)[2])fuv : NULL, (uint32_t)n);
    }
    // Material slots: one per material of the GeomSubsets of the materialBind family (faces outside them take slot 0,
    // the mesh's own binding is then not used, as in Blender's importer); without subsets, the mesh's binding
    int face_count_usd = (int)nf;
    int* face_slot = nf ? calloc(nf, sizeof(int)) : NULL;
    if (im->opt->materials) {
        bool any_subset = false;
        for (int c = 0; c < p->nkids; c++) {
            UsdPrim* sub = p->kids[c];
            if (strcmp(sub->type_name, "GeomSubset") != 0) continue;
            const char* fam = attr_token(sub, "familyName", t);
            const char* et = attr_token(sub, "elementType", t);
            if ((fam && strcmp(fam, "materialBind") != 0) || (et && strcmp(et, "face") != 0)) continue;
            UsdPrim* mat = bound_material(im, sub, false);
            if (!mat) continue;
            any_subset = true;
            int mi2 = convert_material(im, mat);
            int slot = -1;
            for (int k = 0; k < o->slot_count; k++)
                if (o->mat_slots[k] == mi2) slot = k;
            if (slot < 0 && object_add_slot(o)) {
                slot = o->slot_count - 1;
                o->mat_slots[slot] = mi2;
            }
            const UsdValue* iv = attr_value(usd_prop(sub, "indices"), t);
            int* ix = iv && iv->n ? malloc(sizeof(int) * iv->n) : NULL;
            if (ix) {
                usd_value_ints(iv, ix, (int)iv->n);
                for (uint32_t k = 0; k < iv->n; k++)
                    if (ix[k] >= 0 && ix[k] < face_count_usd && slot >= 0) face_slot[ix[k]] = slot;
                free(ix);
            }
        }
        UsdPrim* own = any_subset ? NULL : bound_material(im, p, true);
        if (own) object_set_material(o, convert_material(im, own));
        for (uint32_t f = 0; f < m->face_count && face_slot; f++) m->face_mat[f] = (uint16_t)face_slot[src_face[f]];
    }
    // Smooth or flat: the normals (vertex/faceVarying) against the face normals, else the subdivision scheme
    bool smooth = true;
    const UsdProp* np = usd_prop(p, "primvars:normals");
    if (!np) np = usd_prop(p, "normals");
    const UsdValue* nrm = np ? attr_value(np, t) : NULL;
    const UsdValue* nrmi = np && strncmp(np->name, "primvars:", 9) == 0 ? primvar_indices(p, np, t) : NULL;
    if (nrm && usd_type_comps(nrm->type) == 3 && nrm->n) {
        const char* ni = np->interpolation ? np->interpolation : "vertex";
        float* nv3 = malloc(sizeof(float) * 3 * nrm->n);
        int* nix = nrmi && nrmi->n ? malloc(sizeof(int) * nrmi->n) : NULL;
        if (nv3) {
            usd_value_floats(nrm, nv3, (int)nrm->n * 3);
            if (nix) usd_value_ints(nrmi, nix, (int)nrmi->n);
            uint32_t flat = 0, total = 0;
            uint32_t step = m->face_count / 20000 + 1; // a sample of the faces decides (Tlender shades per object)
            for (uint32_t f = 0; f < m->face_count; f += step) {
                vec3 fn = mesh_face_normal(m, f);
                if (left) fn = v3_scale(fn, -1.0f);
                bool face_flat = true;
                uint32_t n = m->face_size[f];
                for (uint32_t k = 0; k < n; k++) {
                    uint32_t corner = src_start[f] + k;
                    int vi = loops[corner];
                    int ii = strcmp(ni, "faceVarying") == 0 ? (int)corner : strcmp(ni, "uniform") == 0 ? (int)src_face[f]
                           : strcmp(ni, "constant") == 0 ? 0 : vi;
                    if (nix) ii = ii >= 0 && (uint32_t)ii < nrmi->n ? nix[ii] : -1;
                    if (ii < 0 || (uint32_t)ii >= nrm->n) continue;
                    vec3 cn = v3_norm(v3(nv3[ii * 3], nv3[ii * 3 + 1], nv3[ii * 3 + 2]));
                    if (v3_dot(cn, fn) < 0.9999f) face_flat = false;
                }
                flat += face_flat;
                total++;
            }
            smooth = total == 0 || flat * 2 < total;
        }
        free(nv3);
        free(nix);
    } else {
        const char* sch = attr_token(p, "subdivisionScheme", t);
        smooth = !sch || strcmp(sch, "none") != 0;
    }
    *smooth_out = smooth;
    mesh_rebuild(m);
    if (nuv) mesh_uv_changed(m);
    if (src_face && src_start) import_attrs(im, p, m, uvp, src_face, src_start, left, t); // M6c
    free(co);
    free(counts);
    free(loops);
    free(hole);
    free(uv);
    free(uvix);
    free(fv);
    free(fuv);
    free(src_face);
    free(src_start);
    free(face_slot);
    return mi;
}

// UsdGeom shapes (Cube, Sphere, Cylinder, Cone, Plane) as Tlender's primitives, scaled to their size.
static int mesh_from_shape(Imp* im, UsdPrim* p, mat4* shape_xf) {
    double t = im->t0;
    const char* type = p->type_name;
    PrimitiveType pt;
    *shape_xf = mat4_identity();
    const char* axis = attr_token(p, "axis", t);
    int ax = axis ? axis[0] - 'X' : 2;
    if (strcmp(type, "Cube") == 0) {
        pt = PRIM_CUBE;
        float s = (float)attr_double(p, "size", t, 2.0) * 0.5f;
        *shape_xf = mat4_scale(v3(s, s, s));
    } else if (strcmp(type, "Sphere") == 0) {
        pt = PRIM_UV_SPHERE;
        float r = (float)attr_double(p, "radius", t, 1.0);
        *shape_xf = mat4_scale(v3(r, r, r));
    } else if (strcmp(type, "Cylinder") == 0 || strcmp(type, "Cone") == 0) {
        pt = type[1] == 'y' ? PRIM_CYLINDER : PRIM_CONE;
        float r = (float)attr_double(p, "radius", t, 1.0), h = (float)attr_double(p, "height", t, 2.0);
        *shape_xf = mat4_scale(v3(r, r, h * 0.5f));
    } else if (strcmp(type, "Plane") == 0) {
        pt = PRIM_PLANE;
        float w = (float)attr_double(p, "width", t, 2.0), l = (float)attr_double(p, "length", t, 2.0);
        *shape_xf = mat4_scale(v3(w * 0.5f, l * 0.5f, 1.0f));
    } else return -1;
    if (ax == 0) *shape_xf = mat4_mul(mat4_rot_y(TL_PI * 0.5f), *shape_xf);
    else if (ax == 1) *shape_xf = mat4_mul(mat4_rot_x(-TL_PI * 0.5f), *shape_xf);
    int mi = scene_alloc_mesh(im->s);
    if (mi < 0) return -1;
    Mesh* m = &im->s->meshes[mi];
    mesh_build_primitive(m, pt);
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v] = mat4_mul_point(*shape_xf, m->co[v]);
    mesh_rebuild(m);
    m->refcount = 1;
    return mi;
}

// --- Cameras and lights --------------------------------------------------------------------------------------------

static void read_camera(Imp* im, UsdPrim* p, Object* o) {
    double t = im->t0;
    double focal = attr_double(p, "focalLength", t, 50.0);
    double hap = attr_double(p, "horizontalAperture", t, 20.955), vap = attr_double(p, "verticalAperture", t, 15.2908);
    double sensor = hap >= vap ? hap : vap;
    o->cam_lens_mm = sensor > 1e-9 ? (float)(focal * 36.0 / sensor) : 50.0f;
    // the rest of the camera (camera.h): the aperture offsets as the shift, orthographic (apertures in tenths of a
    // unit), the clipping range, the depth of field (fStop > 0)
    CameraSettings* cs = &o->cam;
    if (sensor > 1e-9) {
        cs->shift_x = (float)(attr_double(p, "horizontalApertureOffset", t, 0.0) / sensor);
        cs->shift_y = (float)(attr_double(p, "verticalApertureOffset", t, 0.0) / sensor);
    }
    const char* proj = attr_token(p, "projection", t);
    if (proj && strcmp(proj, "orthographic") == 0) {
        cs->type = CAM_ORTHO;
        cs->ortho_scale = sensor > 1e-9 ? (float)(sensor * 0.1) : 6.0f;
    }
    double clip[2];
    if (attr_doubles(usd_prop(p, "clippingRange"), t, clip, 2) == 2 && clip[1] > clip[0] && clip[0] >= 0.0) {
        cs->clip_start = (float)clip[0];
        cs->clip_end = (float)clip[1];
    }
    double fstop = attr_double(p, "fStop", t, 0.0);
    if (fstop > 0.0) {
        cs->use_dof = true;
        cs->fstop = (float)fstop;
        cs->focus_distance = (float)attr_double(p, "focusDistance", t, 10.0);
    }
    for (int i = 0; i < p->nprops; i++)
        if (is_animated(p->props[i])) im->animated_attrs++;
}

// UsdLux lights in Blender's conventions (power in W, sun strength in W/m^2), like Blender's importer (5.1): power =
// intensity * pi (spheres, spots, disks, rectangles; inputs:normalize and the size do not change it), sun strength =
// intensity * 4. The exposure scales the intensity by 2^exposure (Blender ignores it).
static bool read_light(Imp* im, UsdPrim* p, Object* o) {
    double t = im->t0;
    const char* type = p->type_name;
    double I = attr_double(p, "inputs:intensity", t, 1.0) * pow(2.0, attr_double(p, "inputs:exposure", t, 0.0));
    double c[3] = { 1, 1, 1 };
    attr_doubles(usd_prop(p, "inputs:color"), t, c, 3);
    for (int k = 0; k < 3; k++) o->light_color[k] = (float)c[k];
    if (strcmp(type, "SphereLight") == 0 || strcmp(type, "CylinderLight") == 0) {
        double r = attr_double(p, "inputs:radius", t, 0.5);
        if (attr_double(p, "treatAsPoint", t, 0.0) != 0.0) r = 0.0;
        o->light_radius = (float)r;
        o->light_power_w = (float)(I * TL_PI);
        const UsdProp* cone = usd_prop(p, "inputs:shaping:cone:angle");
        double ang = cone && attr_value(cone, t) ? attr_double(p, "inputs:shaping:cone:angle", t, 90.0) : 90.0;
        if (ang < 90.0) {
            o->light_type = LIGHT_SPOT;
            o->light_spot_size = (float)(2.0 * ang * TL_PI / 180.0);
            o->light_spot_blend = (float)attr_double(p, "inputs:shaping:cone:softness", t, 0.0);
        } else o->light_type = LIGHT_POINT;
        if (type[0] == 'C') im->cylinder_lights++;
    } else if (strcmp(type, "DiskLight") == 0) {
        o->light_type = LIGHT_AREA;
        o->light_shape = AREA_DISK;
        o->light_size = o->light_size_y = (float)(2.0 * attr_double(p, "inputs:radius", t, 0.5));
        o->light_power_w = (float)(I * TL_PI);
    } else if (strcmp(type, "RectLight") == 0) {
        o->light_type = LIGHT_AREA;
        o->light_shape = AREA_RECTANGLE;
        o->light_size = (float)attr_double(p, "inputs:width", t, 1.0);
        o->light_size_y = (float)attr_double(p, "inputs:height", t, 1.0);
        o->light_power_w = (float)(I * TL_PI);
    } else if (strcmp(type, "DistantLight") == 0) {
        o->light_type = LIGHT_SUN;
        o->light_angle = (float)(2.0 * attr_double(p, "inputs:angle", t, 0.53) * TL_PI / 180.0);
        o->light_power_w = (float)(I * 4.0);
    } else return false;
    for (int i = 0; i < p->nprops; i++)
        if (is_animated(p->props[i])) im->animated_attrs++;
    return true;
}

// --- Skeletons -----------------------------------------------------------------------------------------------------

static const char* joint_name(const char* path) {
    if (!path) return "";
    const char* s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static int find_joint(const UsdValue* joints, const char* path) {
    if (!path) return -1;
    for (uint32_t i = 0; i < joints->n; i++) {
        const char* j = usd_value_str(joints, (int)i);
        if (j && strcmp(j, path) == 0) return (int)i;
    }
    return -1;
}

static bool is_strings(const UsdValue* v) { return v && usd_type_is_string(v->type) && v->array; }

static UsdPrim* skel_anim_of(Imp* im, UsdPrim* skel) {
    for (UsdPrim* q = skel; q && q->parent; q = q->parent) {
        const UsdProp* r = usd_prop(q, "skel:animationSource");
        if (r && r->rel && r->ntargets) return usd_find_prim(im->st, im->st->root, r->targets[0]);
    }
    return NULL;
}

// Local joint transforms of an animation at t into L (mat4 per skeleton joint; joints it does not animate keep theirs).
static void anim_locals(Imp* im, UsdPrim* anim, const UsdValue* joints, double t, mat4* L) {
    const UsdValue* aj = attr_value(usd_prop(anim, "joints"), im->t0);
    if (!is_strings(aj)) return;
    const UsdValue* tr = attr_value(usd_prop(anim, "translations"), t);
    const UsdValue* ro = attr_value(usd_prop(anim, "rotations"), t);
    const UsdValue* sc = attr_value(usd_prop(anim, "scales"), t);
    uint32_t n = aj->n;
    float* tv = tr && tr->n >= n ? malloc(sizeof(float) * 3 * n) : NULL;
    float* rv = ro && ro->n >= n ? malloc(sizeof(float) * 4 * n) : NULL;
    float* sv = sc && sc->n >= n ? malloc(sizeof(float) * 3 * n) : NULL;
    if (tv) usd_value_floats(tr, tv, (int)n * 3);
    if (rv) usd_value_floats(ro, rv, (int)n * 4);
    if (sv) usd_value_floats(sc, sv, (int)n * 3);
    for (uint32_t i = 0; i < n; i++) {
        int j = find_joint(joints, usd_value_str(aj, (int)i));
        if (j < 0) continue;
        vec3 loc;
        mat4 rot;
        vec3 scl;
        mat4_decompose(L[j], &loc, &rot, &scl);
        if (tv) loc = v3(tv[i * 3], tv[i * 3 + 1], tv[i * 3 + 2]);
        if (rv) {
            float q[4] = { rv[i * 4], rv[i * 4 + 1], rv[i * 4 + 2], rv[i * 4 + 3] };
            quat_normalize(q);
            rot = mat4_from_quat(q);
        }
        if (sv) scl = v3(sv[i * 3], sv[i * 3 + 1], sv[i * 3 + 2]);
        L[j] = mat4_mul(mat4_translate(loc), mat4_mul(rot, mat4_scale(scl)));
    }
    free(tv);
    free(rv);
    free(sv);
}

static int anim_times(UsdPrim* anim, double** out) {
    *out = NULL;
    const char* names[3] = { "translations", "rotations", "scales" };
    int n = 0, cap = 0;
    double* t = NULL;
    for (int k = 0; k < 3; k++) {
        const UsdProp* pr = usd_prop(anim, names[k]);
        if (!pr || pr->nsamples < 2) continue;
        for (int i = 0; i < pr->nsamples; i++) {
            if (n >= cap) {
                cap = cap ? cap * 2 : 64;
                double* nt = realloc(t, sizeof *nt * (size_t)cap);
                if (!nt) {
                    free(t);
                    return 0;
                }
                t = nt;
            }
            t[n++] = pr->times[i];
        }
    }
    for (int i = 1; i < n; i++) {
        double x = t[i];
        int j = i;
        while (j > 0 && t[j - 1] > x) t[j] = t[j - 1], j--;
        t[j] = x;
    }
    int u = 0;
    for (int i = 0; i < n; i++)
        if (u == 0 || t[i] != t[u - 1]) t[u++] = t[i];
    *out = t;
    return u;
}

// The pose channels of every bone from local joint transforms L: C = R_i^-1 R_parent L_i (Tlender's pose is
// parent pose * parent rest^-1 * rest * C, USD's joint is parent joint * L).
static void pose_from_locals(Armature* a, const mat4* L, const int* bone_of, int nj, float (*q_prev)[4], bool keep_sign,
                             vec3* loc_out, float (*q_out)[4], vec3* scale_out) {
    for (int j = 0; j < nj; j++) {
        int b = bone_of[j];
        if (b < 0) continue;
        mat4 rinv;
        mat4_inverse(a->bones[b].rest, &rinv);
        mat4 base = a->bones[b].parent >= 0 ? a->bones[a->bones[b].parent].rest : mat4_identity();
        mat4 c = mat4_mul(rinv, mat4_mul(base, L[j]));
        vec3 loc, scl;
        mat4 rot;
        mat4_decompose(c, &loc, &rot, &scl);
        float q[4];
        quat_from_mat4(rot, q);
        if (keep_sign && q_prev) {
            float d = q[0] * q_prev[b][0] + q[1] * q_prev[b][1] + q[2] * q_prev[b][2] + q[3] * q_prev[b][3];
            if (d < 0)
                for (int k = 0; k < 4; k++) q[k] = -q[k];
        }
        loc_out[b] = loc;
        memcpy(q_out[b], q, sizeof q);
        scale_out[b] = scl;
    }
}

static int convert_skeleton(Imp* im, UsdPrim* skel, int obj) {
    double t = im->t0;
    const UsdValue* joints = attr_value(usd_prop(skel, "joints"), t);
    const UsdValue* bind = attr_value(usd_prop(skel, "bindTransforms"), t);
    const UsdValue* rest = attr_value(usd_prop(skel, "restTransforms"), t);
    const UsdValue* lens = attr_value(usd_prop(skel, "primvars:blender:bone_lengths"), t);
    const UsdValue* names = attr_value(usd_prop(skel, "userProperties:tlender:bone_names"), t);
    int ai = scene_alloc_armature(im->s);
    if (ai < 0) return -1;
    Armature* a = &im->s->armatures[ai];
    a->refcount = 1;
    Object* o = &im->s->objects[obj];
    o->armature = ai;
    int nj = is_strings(joints) ? (int)joints->n : 0;
    if (nj == 0) {
        armature_update(a);
        return ai;
    }
    mat4* B = calloc((size_t)nj, sizeof(mat4));
    mat4* L = calloc((size_t)nj, sizeof(mat4));
    int* parent = calloc((size_t)nj, sizeof(int));
    int* bone_of = calloc((size_t)nj, sizeof(int));
    float* len = calloc((size_t)nj, sizeof(float));
    double* tmp = malloc(sizeof(double) * 16 * (size_t)nj);
    if (!B || !L || !parent || !bone_of || !len || !tmp) goto done;
    bool have_bind = bind && (int)bind->n >= nj && bind->type == UT_MATRIX4D;
    bool have_rest = rest && (int)rest->n >= nj && rest->type == UT_MATRIX4D;
    for (int j = 0; j < nj; j++) {
        const char* path = usd_value_str(joints, j);
        const char* slash = strrchr(path, '/');
        parent[j] = -1;
        if (slash) {
            char pp[1024];
            snprintf(pp, sizeof pp, "%.*s", (int)(slash - path), path);
            parent[j] = find_joint(joints, pp);
        }
    }
    if (have_rest) {
        usd_value_doubles(rest, tmp, 16 * nj);
        for (int j = 0; j < nj; j++)
            for (int k = 0; k < 16; k++) L[j].m[k] = (float)tmp[j * 16 + k];
    }
    if (have_bind) {
        usd_value_doubles(bind, tmp, 16 * nj);
        for (int j = 0; j < nj; j++)
            for (int k = 0; k < 16; k++) B[j].m[k] = (float)tmp[j * 16 + k];
    } else { // the rest pose's world transforms (parents first in the joint order)
        for (int j = 0; j < nj; j++) B[j] = parent[j] >= 0 && parent[j] < j ? mat4_mul(B[parent[j]], L[j]) : L[j];
    }
    if (!have_rest) // rest locals from the bind pose
        for (int j = 0; j < nj; j++) {
            mat4 pinv = mat4_identity();
            if (parent[j] >= 0) mat4_inverse(B[parent[j]], &pinv);
            L[j] = mat4_mul(pinv, B[j]);
        }
    // Bone lengths: Blender's own (primvars:blender:bone_lengths), else Blender's importer estimate: the distance to
    // the average head of the children, and for the leaves the sum of those over the number of joints
    bool have_lens = lens && (int)lens->n >= nj;
    float with_kids = 0.0f;
    for (int j = 0; j < nj; j++) {
        if (have_lens) {
            float lv[1];
            UsdValue one = *lens;
            one.n = 1;
            one.p = (uint8_t*)lens->p + (size_t)j * (size_t)usd_type_storage(lens->type);
            usd_value_floats(&one, lv, 1);
            len[j] = lv[0];
            continue;
        }
        vec3 h = v3(B[j].m[12], B[j].m[13], B[j].m[14]), avg = v3(0, 0, 0);
        int kids = 0;
        for (int k = 0; k < nj; k++)
            if (parent[k] == j) avg = v3_add(avg, v3(B[k].m[12], B[k].m[13], B[k].m[14])), kids++;
        len[j] = kids ? v3_len(v3_sub(v3_scale(avg, 1.0f / (float)kids), h)) : 0.0f;
        with_kids += len[j];
    }
    float leaf = nj ? with_kids / (float)nj : 0.0f;
    for (int j = 0; j < nj; j++)
        if (len[j] <= 1e-6f) len[j] = !have_lens && leaf > 1e-6f ? leaf : 1.0f;
    for (int j = 0; j < nj; j++) {
        const char* bname = names && (int)names->n == nj && usd_value_str(names, j) ? usd_value_str(names, j)
                                                                                      : joint_name(usd_value_str(joints, j));
        vec3 h = v3(B[j].m[12], B[j].m[13], B[j].m[14]);
        vec3 y = v3_norm(v3(B[j].m[4], B[j].m[5], B[j].m[6]));
        vec3 z = v3_norm(v3(B[j].m[8], B[j].m[9], B[j].m[10]));
        vec3 tail = v3_add(h, v3_scale(y, len[j]));
        int b = armature_add_bone(a, bname, h, tail);
        bone_of[j] = b;
        if (b < 0) continue;
        a->bones[b].roll = bone_roll_from_z(h, tail, z);
        im->rep->bones++;
    }
    for (int j = 0; j < nj; j++) {
        int b = bone_of[j];
        if (b < 0 || parent[j] < 0 || bone_of[parent[j]] < 0) continue;
        int pb = bone_of[parent[j]];
        armature_set_bone_parent(a, b, pb, false); // not connected, like Blender's importer (the heads stay)
    }
    a->revision++;
    armature_update(a);
    // The rest pose (when it is not the bind pose) and the animation
    {
        vec3* loc = calloc((size_t)a->bone_count + 1, sizeof(vec3));
        float(*q)[4] = calloc((size_t)a->bone_count + 1, sizeof *q);
        vec3* scl = calloc((size_t)a->bone_count + 1, sizeof(vec3));
        mat4* Lt = malloc(sizeof(mat4) * (size_t)nj);
        UsdPrim* anim = im->opt->animation ? skel_anim_of(im, skel) : NULL;
        if (!anim && usd_prop(skel, "skel:animationSource") == NULL) anim = NULL;
        if (loc && q && scl && Lt) {
            for (int b = 0; b < a->bone_count; b++) quat_identity(q[b]), scl[b] = v3(1, 1, 1);
            memcpy(Lt, L, sizeof(mat4) * (size_t)nj);
            if (anim) anim_locals(im, anim, joints, t, Lt);
            pose_from_locals(a, Lt, bone_of, nj, NULL, false, loc, q, scl);
            for (int b = 0; b < a->bone_count; b++) {
                a->bones[b].loc = loc[b];
                memcpy(a->bones[b].quat, q[b], sizeof q[b]);
                a->bones[b].scale = scl[b];
            }
            double* times = NULL;
            int nt = anim ? anim_times(anim, &times) : 0;
            if (nt >= 2) {
                char an[TL_ACTION_NAME_LEN];
                snprintf(an, sizeof an, "%.63s", anim->name);
                int act = im->s->objects[obj].layer_action[0] >= 0 ? im->s->objects[obj].layer_action[0] : scene_add_action(im->s, an);
                if (act >= 0) {
                    Action* ac = &im->s->actions[act];
                    im->s->objects[obj].layer_action[0] = act;
                    float(*qprev)[4] = calloc((size_t)a->bone_count + 1, sizeof *qprev);
                    if (qprev) memcpy(qprev, q, sizeof *q * (size_t)a->bone_count);
                    for (int i = 0; i < nt; i++) {
                        memcpy(Lt, L, sizeof(mat4) * (size_t)nj);
                        anim_locals(im, anim, joints, times[i], Lt);
                        pose_from_locals(a, Lt, bone_of, nj, qprev, qprev != NULL, loc, q, scl);
                        if (qprev) memcpy(qprev, q, sizeof *q * (size_t)a->bone_count);
                        float frame = (float)(times[i] * im->fps / im->tcps);
                        for (int b = 0; b < a->bone_count; b++) {
                            const char* bn = a->bones[b].name;
                            float vals[10] = { loc[b].x, loc[b].y, loc[b].z, q[b][1], q[b][2], q[b][3],
                                               scl[b].x, scl[b].y, scl[b].z, q[b][0] };
                            for (int k = 0; k < 10; k++) {
                                FCurve* c = action_ensure_curve(ac, bn, CH_LOC_X + k, NULL);
                                if (c) fcurve_insert_ex(c, frame, vals[k], INTERP_LINEAR, KEYTYPE_KEYFRAME);
                            }
                        }
                        if (!im->any_anim || times[i] < im->anim_t0) im->anim_t0 = times[i];
                        if (!im->any_anim || times[i] > im->anim_t1) im->anim_t1 = times[i];
                        im->any_anim = true;
                    }
                    for (int c = 0; c < ac->curve_count; c++) fcurve_handles_recalc(&ac->curves[c]);
                    action_touch(ac);
                    free(qprev);
                }
            }
            free(times);
        }
        free(loc);
        free(q);
        free(scl);
        free(Lt);
    }
    armature_update(a);
done:
    free(B);
    free(L);
    free(parent);
    free(bone_of);
    free(len);
    free(tmp);
    return ai;
}

static UsdPrim* skel_binding(Imp* im, UsdPrim* p) {
    for (UsdPrim* q = p; q && q->parent; q = q->parent) {
        const UsdProp* r = usd_prop(q, "skel:skeleton");
        if (r && r->rel && r->ntargets) return usd_find_prim(im->st, im->st->root, r->targets[0]);
    }
    return NULL;
}

static void apply_skin(Imp* im, const SkinJob* j) {
    int arm_obj = -1;
    for (int i = 0; i < im->nskels; i++)
        if (im->skels[i] == j->skel) arm_obj = im->skel_obj[i];
    if (arm_obj < 0) return;
    Object* o = &im->s->objects[j->obj];
    if (o->mesh < 0) return;
    Mesh* m = &im->s->meshes[o->mesh];
    double t = im->t0;
    const UsdProp* ip = usd_prop(j->mesh, "primvars:skel:jointIndices");
    const UsdProp* wp = usd_prop(j->mesh, "primvars:skel:jointWeights");
    const UsdValue* iv = attr_value(ip, t);
    const UsdValue* wv = attr_value(wp, t);
    const UsdValue* sj = attr_value(usd_prop(j->skel, "joints"), t);
    const UsdValue* mj = attr_value(usd_prop(j->mesh, "skel:joints"), t);
    if (!iv || !wv || !is_strings(sj) || iv->n != wv->n || (mj && !is_strings(mj))) return;
    int k = ip->element_size > 0 ? ip->element_size : 1;
    bool constant = ip->interpolation && strcmp(ip->interpolation, "constant") == 0;
    uint32_t nv = m->vert_count;
    if (!constant && iv->n < (uint32_t)k * nv) return;
    int* ix = malloc(sizeof(int) * iv->n);
    float* w = malloc(sizeof(float) * wv->n);
    const Armature* a = &im->s->armatures[im->s->objects[arm_obj].armature];
    int nj = (int)sj->n;
    int* group = malloc(sizeof(int) * (size_t)(nj + 1));
    if (!ix || !w || !group) goto out;
    usd_value_ints(iv, ix, (int)iv->n);
    usd_value_floats(wv, w, (int)wv->n);
    // Joint index -> skeleton joint (through the mesh's own joint order when it has one)
    for (int q = 0; q < nj; q++) group[q] = -2;
    const UsdValue* names = attr_value(usd_prop(j->skel, "userProperties:tlender:bone_names"), t);
    for (uint32_t i = 0; i < iv->n; i++) {
        int jj = ix[i];
        if (mj) jj = jj >= 0 && (uint32_t)jj < mj->n ? find_joint(sj, usd_value_str(mj, jj)) : -1;
        ix[i] = jj;
        if (jj < 0 || jj >= nj || w[i] <= 0.0f || group[jj] != -2) continue;
        const char* bname = names && (int)names->n == nj ? usd_value_str(names, jj) : joint_name(usd_value_str(sj, jj));
        int b = armature_find_bone(a, bname);
        group[jj] = b >= 0 ? mesh_vgroup_add(m, a->bones[b].name) : -1;
    }
    for (uint32_t v = 0; v < nv; v++)
        for (int q = 0; q < k; q++) {
            uint32_t e = constant ? (uint32_t)q : v * (uint32_t)k + (uint32_t)q;
            if (e >= iv->n) break;
            int jj = ix[e];
            if (jj < 0 || jj >= nj || group[jj] < 0 || w[e] <= 0.0f) continue;
            mesh_set_weight(m, group[jj], v, mesh_weight(m, group[jj], v) + w[e]);
        }
    mesh_weights_changed(m);
    // The geometry's bind transform (the mesh in the skeleton's space at bind time): the mesh object goes there, its
    // points stay (Blender's importer; UsdSkel ignores the skinned prim's own transform)
    {
        double g[16];
        const UsdValue* gv = attr_value(usd_prop(j->mesh, "primvars:skel:geomBindTransform"), t);
        if (gv && usd_value_doubles(gv, g, 16) == 16) {
            DMat G;
            memcpy(G.m, g, sizeof g);
            bool identity = true;
            DMat I = dm_identity();
            for (int q = 0; q < 16; q++) identity &= fabs(G.m[q] - I.m[q]) < 1e-6;
            if (!identity) {
                scene_update_world(im->s);
                mat4 world = mat4_mul(object_matrix(&im->s->objects[arm_obj]), dm_to_m4(G));
                Object* mo = &im->s->objects[j->obj];
                mat4 pw = mo->parent >= 0 ? object_matrix(&im->s->objects[mo->parent]) : mat4_identity();
                mat4 pinv;
                if (mat4_inverse(pw, &pinv)) set_trs(im, mo, mat4_mul(pinv, world));
            }
        }
    }
    o = &im->s->objects[j->obj];
    o->deform_modifier = true;
    o->deform_armature = arm_obj;
    snprintf(o->deform_name, sizeof o->deform_name, "Armature");
out:
    free(ix);
    free(w);
    free(group);
}

// --- Blend shapes --------------------------------------------------------------------------------------------------

// UsdSkel blend shapes of a mesh prim as shape keys, like Blender's importer: a Basis and a key per skel:blendShapes
// token (its BlendShape target from skel:blendShapeTargets: offsets at pointIndices, or at every point), the values
// from the bound skeleton's SkelAnimation (blendShapes / blendShapeWeights; time samples become linear keys on the
// object's action). Inbetween shapes are reported.
static void import_blend_shapes(Imp* im, int obj, UsdPrim* d) {
    double t = im->t0;
    const UsdValue* names = attr_value(usd_prop(d, "skel:blendShapes"), t);
    const UsdProp* tr = usd_prop(d, "skel:blendShapeTargets");
    Object* o = &im->s->objects[obj];
    if (!is_strings(names) || !tr || !tr->rel || tr->ntargets <= 0 || o->mesh < 0) return;
    Mesh* m = &im->s->meshes[o->mesh];
    uint32_t nv = m->vert_count;
    if (!nv || shapekey_add(m, "Basis", false) < 0) return;
    vec3* pos = malloc(sizeof *pos * nv);
    float* off = NULL;
    int* pi = NULL;
    int* key_of = calloc(names->n + 1, sizeof *key_of); // per token: its key (0: none)
    if (!pos || !key_of) goto out;
    for (uint32_t i = 0; i < names->n && (int)i < tr->ntargets; i++) {
        UsdPrim* bs = usd_find_prim(im->st, im->st->root, tr->targets[i]);
        const UsdValue* ov = bs ? attr_value(usd_prop(bs, "offsets"), t) : NULL;
        if (!ov || usd_type_comps(ov->type) != 3) continue;
        const UsdValue* iv = attr_value(usd_prop(bs, "pointIndices"), t);
        for (int k = 0; k < bs->nprops; k++)
            if (strncmp(bs->props[k]->name, "inbetweens:", 11) == 0) im->blend_inbetweens++;
        float* no = realloc(off, sizeof(float) * 3 * ((size_t)ov->n + 1));
        if (!no) break;
        off = no;
        usd_value_floats(ov, off, (int)ov->n * 3);
        if (iv && iv->n) {
            int* np_ = realloc(pi, sizeof(int) * iv->n);
            if (!np_) break;
            pi = np_;
            usd_value_ints(iv, pi, (int)iv->n);
        }
        memcpy(pos, m->co, sizeof *pos * nv);
        uint32_t n = iv && iv->n ? (iv->n < ov->n ? iv->n : ov->n) : (ov->n < nv ? ov->n : nv);
        for (uint32_t q = 0; q < n; q++) {
            int v = iv && iv->n ? pi[q] : (int)q;
            if (v >= 0 && (uint32_t)v < nv) pos[v] = v3_add(pos[v], v3(off[q * 3], off[q * 3 + 1], off[q * 3 + 2]));
        }
        const char* nm = usd_value_str(names, (int)i);
        int k = shapekey_add(m, nm && nm[0] ? nm : bs->name, false);
        if (k < 0) break;
        shapekey_set_positions(m, k, pos);
        m->sk->keys[k].value = 0.0f;
        key_of[i] = k;
        im->rep->shape_keys++;
    }
    m->sk->active = 0;
    // The weights: the SkelAnimation of the skeleton the mesh is bound to
    UsdPrim* skel = skel_binding(im, d);
    UsdPrim* anim = skel ? skel_anim_of(im, skel) : NULL;
    const UsdValue* an = anim ? attr_value(usd_prop(anim, "blendShapes"), t) : NULL;
    const UsdProp* wp = anim ? usd_prop(anim, "blendShapeWeights") : NULL;
    if (!is_strings(an) || !wp) goto out;
    int* chan = malloc(sizeof(int) * (an->n + 1)); // per animation channel: its key
    float* w = malloc(sizeof(float) * (an->n + 1));
    if (chan && w) {
        for (uint32_t c = 0; c < an->n; c++) {
            chan[c] = 0;
            const char* cn = usd_value_str(an, (int)c);
            for (uint32_t i = 0; cn && i < names->n; i++) {
                const char* nm = usd_value_str(names, (int)i);
                if (key_of[i] && nm && strcmp(nm, cn) == 0) chan[c] = key_of[i];
            }
        }
        const UsdValue* wv = attr_value(wp, t);
        if (wv && wv->n >= an->n) {
            usd_value_floats(wv, w, (int)an->n);
            for (uint32_t c = 0; c < an->n; c++)
                if (chan[c]) m->sk->keys[chan[c]].value = w[c];
        }
        if (im->opt->animation && is_animated(wp)) {
            char aname[TL_ACTION_NAME_LEN];
            snprintf(aname, sizeof aname, "%.54sAction", o->name);
            int ai = o->layer_action[0] >= 0 ? o->layer_action[0] : scene_add_action(im->s, aname);
            if (ai >= 0) {
                o = &im->s->objects[obj];
                o->layer_action[0] = ai;
                Action* a = &im->s->actions[ai];
                for (uint32_t c = 0; c < an->n; c++) {
                    if (!chan[c]) continue;
                    char path[TL_CURVE_PROP_LEN];
                    shapekey_value_path(m->sk->keys[chan[c]].name, path, sizeof path);
                    FCurve* fc = action_ensure_curve(a, "", CH_PROP, path);
                    for (int s = 0; fc && s < wp->nsamples; s++) {
                        const UsdValue* sv = &wp->samples[s];
                        if (sv->n < an->n) continue;
                        usd_value_floats(sv, w, (int)an->n);
                        fcurve_insert_ex(fc, (float)(wp->times[s] * im->fps / im->tcps), w[c], INTERP_LINEAR, KEYTYPE_KEYFRAME);
                    }
                    if (fc) fcurve_handles_recalc(fc);
                }
                for (int s = 0; s < wp->nsamples; s++) {
                    if (!im->any_anim || wp->times[s] < im->anim_t0) im->anim_t0 = wp->times[s];
                    if (!im->any_anim || wp->times[s] > im->anim_t1) im->anim_t1 = wp->times[s];
                    im->any_anim = true;
                }
                action_touch(a);
            }
        }
    }
    free(chan);
    free(w);
out:
    free(pos);
    free(off);
    free(pi);
    free(key_of);
}

// --- Traversal -----------------------------------------------------------------------------------------------------

static bool is_light_type(const char* t) {
    return strcmp(t, "SphereLight") == 0 || strcmp(t, "DiskLight") == 0 || strcmp(t, "RectLight") == 0 ||
           strcmp(t, "DistantLight") == 0 || strcmp(t, "CylinderLight") == 0;
}

static bool is_shape_type(const char* t) {
    return strcmp(t, "Cube") == 0 || strcmp(t, "Sphere") == 0 || strcmp(t, "Cylinder") == 0 || strcmp(t, "Cone") == 0 ||
           strcmp(t, "Plane") == 0;
}

// A prim that becomes an object of its own data (not a group)
static bool is_data_type(const char* t) {
    return strcmp(t, "Mesh") == 0 || strcmp(t, "Camera") == 0 || is_light_type(t) || strcmp(t, "Skeleton") == 0 ||
           is_shape_type(t) || strcmp(t, "Points") == 0;
}

static bool is_group_type(const char* t) {
    return strcmp(t, "Xform") == 0 || strcmp(t, "SkelRoot") == 0 || strcmp(t, "Scope") == 0 || !t[0];
}

static bool skip_type(const char* t) {
    return strcmp(t, "Material") == 0 || strcmp(t, "Shader") == 0 || strcmp(t, "NodeGraph") == 0 ||
           strcmp(t, "GeomSubset") == 0 || strcmp(t, "SkelAnimation") == 0 || strcmp(t, "BlendShape") == 0 ||
           strncmp(t, "Render", 6) == 0 || strcmp(t, "GeomSubset") == 0 || strcmp(t, "Backdrop") == 0 ||
           strcmp(t, "PhysicsScene") == 0;
}

static bool usable(const UsdPrim* p) {
    return p->defined && p->spec != USD_SPEC_CLASS && p->active;
}

// The prim (or one under it) becomes an object.
static bool has_content(const UsdPrim* p, int depth) {
    if (depth > 256 || !usable(p) || skip_type(p->type_name)) return false;
    if (!is_group_type(p->type_name)) return true;
    for (int i = 0; i < p->nkids; i++)
        if (has_content(p->kids[i], depth + 1)) return true;
    return false;
}

static bool generated_root(const UsdPrim* p) {
    // Blender's export root ("root" with customData Blender.generated = 1): no object, like Blender's importer
    if (p->parent->parent || strcmp(p->type_name, "Xform") != 0 || xform_has_ops(p)) return false;
    const UsdMeta* m = usd_meta(p, "customData");
    const UsdDict* d = m && m->v.type == UT_DICT ? m->v.p : NULL;
    for (int i = 0; d && i < d->n; i++) {
        if (strcmp(d->keys[i], "Blender") != 0 || d->vals[i].type != UT_DICT) continue;
        const UsdDict* b = d->vals[i].p;
        for (int k = 0; b && k < b->n; k++)
            if (strcmp(b->keys[k], "generated") == 0 && usd_value_double(&b->vals[k], 0) != 0.0) return true;
    }
    return false;
}

static bool invisible(Imp* im, const UsdPrim* p) {
    const char* v = attr_token(p, "visibility", im->t0);
    return v && strcmp(v, "invisible") == 0;
}

static bool non_render_purpose(Imp* im, const UsdPrim* p) {
    const char* v = attr_token(p, "purpose", im->t0);
    return v && (strcmp(v, "guide") == 0 || strcmp(v, "proxy") == 0);
}

static void note_type(Imp* im, const char* t) {
    im->unsupported++;
    if (strstr(im->unsupported_types, t)) return;
    size_t n = strlen(im->unsupported_types);
    if (n + strlen(t) + 3 < sizeof im->unsupported_types)
        snprintf(im->unsupported_types + n, sizeof im->unsupported_types - n, "%s%s", n ? ", " : "", t);
}

static void convert_prim(Imp* im, UsdPrim* p, int parent, int depth);

// One object for the prim xf (a group or a data prim) with data prim d (NULL for an empty).
// P6: which prims an object came from (Scene.usd_link after the import).
static void link_object(Imp* im, int obj, const UsdPrim* xf, const UsdPrim* d) {
    if (obj >= im->link_cap) {
        int cap = im->link_cap ? im->link_cap * 2 : 64;
        while (cap <= obj) cap *= 2;
        const char** a = realloc((void*)im->link_xf, sizeof *a * (size_t)cap);
        if (a) im->link_xf = a;
        const char** b = realloc((void*)im->link_data, sizeof *b * (size_t)cap);
        if (b) im->link_data = b;
        bool* c = realloc(im->link_anim, sizeof *c * (size_t)cap);
        if (c) im->link_anim = c;
        if (!a || !b || !c) return;
        for (int i = im->link_cap; i < cap; i++) im->link_xf[i] = im->link_data[i] = NULL, im->link_anim[i] = false;
        im->link_cap = cap;
    }
    const UsdPrim* t = xf ? xf : d;
    if (!t) return;
    im->link_xf[obj] = t->path;
    im->link_data[obj] = d && d != t ? d->path : NULL;
    double* times = NULL;
    double* t2 = NULL;
    im->link_anim[obj] = xform_times(t, &times) > 0 || (d && d != t && xform_times(d, &t2) > 0);
    free(times);
    free(t2);
}

static void link_material(Imp* im, int mi, const UsdPrim* mat, const UsdPrim* sh, int kind) {
    if (mi < 0) return;
    if (mi >= im->mat_link_cap) {
        int cap = im->mat_link_cap ? im->mat_link_cap * 2 : 16;
        while (cap <= mi) cap *= 2;
        const char** a = realloc((void*)im->mat_prim, sizeof *a * (size_t)cap);
        if (a) im->mat_prim = a;
        const char** b = realloc((void*)im->mat_shader, sizeof *b * (size_t)cap);
        if (b) im->mat_shader = b;
        int* c = realloc(im->mat_kind, sizeof *c * (size_t)cap);
        if (c) im->mat_kind = c;
        if (!a || !b || !c) return;
        for (int i = im->mat_link_cap; i < cap; i++) im->mat_prim[i] = im->mat_shader[i] = NULL, im->mat_kind[i] = 0;
        im->mat_link_cap = cap;
    }
    im->mat_prim[mi] = mat->path;
    im->mat_shader[mi] = sh ? sh->path : NULL;
    im->mat_kind[mi] = kind;
}

static int make_object(Imp* im, UsdPrim* xf, UsdPrim* d, const char* name, int parent) {
    const char* t = d ? d->type_name : "";
    ObjectType type = !d ? OBJ_EMPTY : strcmp(t, "Mesh") == 0 || is_shape_type(t) || strcmp(t, "Points") == 0 ? OBJ_MESH
                    : strcmp(t, "Camera") == 0 ? OBJ_CAMERA : strcmp(t, "Skeleton") == 0 ? OBJ_ARMATURE : OBJ_LIGHT;
    if (type == OBJ_CAMERA && !im->opt->cameras) type = OBJ_EMPTY, d = NULL;
    if (type == OBJ_LIGHT && !im->opt->lights) type = OBJ_EMPTY, d = NULL;
    if (type == OBJ_ARMATURE && !im->opt->armatures) type = OBJ_EMPTY, d = NULL;
    int obj = new_object(im, type, name, parent, d ? d->path : xf ? xf->path : "");
    if (obj < 0) return -1;
    Object* o = &im->s->objects[obj];
    set_trs(im, o, object_local(im, xf, d, parent, im->t0));
    if (type == OBJ_MESH) {
        bool smooth = true;
        mat4 shape;
        // M6c: a mesh prim that references one already made (the instances an exporter writes) shares its mesh
        const UsdPrim* key = d->proto ? d->proto : d;
        bool plain = strcmp(t, "Mesh") == 0 && !usd_prop(d, "primvars:skel:jointIndices") && !usd_prop(d, "skel:blendShapes");
        int mi = -1;
        for (int i = 0; plain && i < im->nshare; i++)
            if (im->share_key[i] == key && im->share_mesh[i] >= 0 && im->s->meshes[im->share_mesh[i]].used) mi = im->share_mesh[i];
        if (mi >= 0) {
            o = &im->s->objects[obj];
            o->mesh = mi;
            im->s->meshes[mi].refcount++;
            im->shared++;
            if (im->opt->materials) {
                UsdPrim* mat = bound_material(im, d, true);
                if (mat) object_set_material(o, convert_material(im, mat));
            }
            key_object(im, obj, xf, d);
            if (xf) xf->obj = obj;
            d->obj = obj;
            link_object(im, obj, xf, d);
            return obj;
        }
        mi = strcmp(t, "Mesh") == 0 ? mesh_from_prim(im, d, &im->s->objects[obj], &smooth)
           : strcmp(t, "Points") == 0 ? mesh_from_points(im, d, &im->s->objects[obj]) : mesh_from_shape(im, d, &shape);
        if (plain && mi >= 0 && im->s->objects[obj].slot_count <= 1) { // its own prim, and the one it references
            for (int pass = 0; pass < 2; pass++) {
                const UsdPrim* k2 = pass ? d->proto : d;
                if (!k2) continue;
                if (im->nshare >= im->sharecap) {
                    int cap = im->sharecap ? im->sharecap * 2 : 32;
                    const UsdPrim** a = realloc((void*)im->share_key, sizeof *a * (size_t)cap);
                    if (a) im->share_key = a;
                    int* b = realloc(im->share_mesh, sizeof *b * (size_t)cap);
                    if (b) im->share_mesh = b;
                    if (!a || !b) break;
                    im->sharecap = cap;
                }
                im->share_key[im->nshare] = k2;
                im->share_mesh[im->nshare++] = mi;
            }
        }
        o = &im->s->objects[obj];
        o->mesh = mi;
        bool shade = im->opt->smooth_from_normals ? smooth : false; // the majority of the faces (by the normals)
        if (is_shape_type(t)) shade = strcmp(t, "Cube") != 0 && strcmp(t, "Plane") != 0;
        if (mi >= 0 && shade) mesh_set_smooth(&im->s->meshes[mi], true);
        if (is_shape_type(t)) {
            if (im->opt->materials) {
                UsdPrim* mat = bound_material(im, d, true);
                if (mat) object_set_material(o, convert_material(im, mat));
            }
        }
        if (mi >= 0) {
            im->rep->vertices += (int)im->s->meshes[mi].vert_count;
            im->rep->faces += (int)im->s->meshes[mi].face_count;
        }
        if (mi >= 0 && strcmp(t, "Mesh") == 0) import_blend_shapes(im, obj, d);
        o = &im->s->objects[obj];
        UsdPrim* skel = im->opt->armatures && strcmp(t, "Mesh") == 0 ? skel_binding(im, d) : NULL;
        if (skel && usd_prop(d, "primvars:skel:jointIndices")) {
            if (im->nskins >= im->skincap) {
                int cap = im->skincap ? im->skincap * 2 : 16;
                SkinJob* n = realloc(im->skins, sizeof *n * (size_t)cap);
                if (n) im->skins = n, im->skincap = cap;
            }
            if (im->nskins < im->skincap) im->skins[im->nskins++] = (SkinJob){ obj, d, skel };
        }
    } else if (type == OBJ_CAMERA) read_camera(im, d, o);
    else if (type == OBJ_LIGHT) {
        if (!read_light(im, d, o)) o->type = OBJ_EMPTY;
    } else if (type == OBJ_ARMATURE) {
        convert_skeleton(im, d, obj);
        if (im->nskels >= im->skelcap) {
            int cap = im->skelcap ? im->skelcap * 2 : 8;
            UsdPrim** n = realloc(im->skels, sizeof *n * (size_t)cap);
            int* x = realloc(im->skel_obj, sizeof *x * (size_t)cap);
            if (n) im->skels = n;
            if (x) im->skel_obj = x;
            if (n && x) im->skelcap = cap;
        }
        if (im->nskels < im->skelcap) {
            im->skels[im->nskels] = d;
            im->skel_obj[im->nskels++] = obj;
        }
    }
    key_object(im, obj, xf, d);
    if (xf) xf->obj = obj;
    if (d) d->obj = obj;
    link_object(im, obj, xf, d);
    return obj;
}

// Children Blender's importer makes a reader for (what it counts to merge a single child into its Xform).
static int reader_kids(Imp* im, const UsdPrim* p) {
    int n = 0;
    for (int i = 0; i < p->nkids; i++) {
        const UsdPrim* k = p->kids[i];
        n += usable(k) && !skip_type(k->type_name) && k->type_name[0] && !invisible(im, k) && !non_render_purpose(im, k);
    }
    return n;
}

static void convert_kids(Imp* im, UsdPrim* p, int parent, int depth, const UsdPrim* except) {
    for (int i = 0; i < p->nkids; i++)
        if (p->kids[i] != except) convert_prim(im, p->kids[i], parent, depth + 1);
}

static void convert_prim(Imp* im, UsdPrim* p, int parent, int depth) {
    if (depth > 256 || !usable(p)) return;
    const char* t = p->type_name;
    if (skip_type(t)) return;
    if (invisible(im, p)) {
        im->invisible++;
        return;
    }
    if (non_render_purpose(im, p)) {
        im->guides++;
        return;
    }
    if (strcmp(t, "PointInstancer") == 0) {
        im->instancers++;
        return;
    }
    if (strcmp(t, "DomeLight") == 0) {
        if (im->opt->lights) {
            double c[3] = { 1, 1, 1 };
            attr_doubles(usd_prop(p, "inputs:color"), im->t0, c, 3);
            double I = attr_double(p, "inputs:intensity", im->t0, 1.0) * pow(2.0, attr_double(p, "inputs:exposure", im->t0, 0.0));
            for (int k = 0; k < 3; k++) im->s->render.world_color[k] = (float)c[k];
            im->s->render.world_strength = (float)I;
            im->dome++;
        }
        return;
    }
    if (is_group_type(t)) {
        if (generated_root(p)) {
            convert_kids(im, p, parent, depth, NULL);
            return;
        }
        if (!t[0]) { // typeless: no transform and no object (Blender's importer); the children go to the parent
            convert_kids(im, p, parent, depth, NULL);
            return;
        }
        bool reset;
        xform_local(p, im->t0, &reset);
        if (reset) im->reset_xform++;
        // Merge with a data child without its own transform: the only child (Blender), or the one named like the
        // group (Tlender's own files: the other children then go under it). Instances keep their own empty.
        UsdPrim* merge = NULL;
        if (!p->instanceable && (strcmp(t, "Xform") == 0 || strcmp(t, "SkelRoot") == 0)) {
            int nk = reader_kids(im, p);
            for (int i = 0; i < p->nkids; i++) {
                UsdPrim* k = p->kids[i];
                if (!usable(k) || !is_data_type(k->type_name) || xform_has_ops(k)) continue;
                if (invisible(im, k) || non_render_purpose(im, k)) continue;
                bool only = nk == 1 && strcmp(t, "Xform") == 0;
                if (only || strcmp(k->name, p->name) == 0) {
                    merge = k;
                    break;
                }
            }
        }
        const char* on = prop_string(p, "userProperties:blender:object_name");
        if (merge) {
            const char* name = strcmp(merge->name, p->name) == 0 && on && on[0] ? on : merge->name;
            int obj = make_object(im, p, merge, name, parent);
            convert_kids(im, p, obj, depth, merge);
            convert_kids(im, merge, obj, depth + 1, NULL);
            return;
        }
        int obj = make_object(im, p, NULL, on && on[0] ? on : p->name, parent);
        convert_kids(im, p, obj, depth, NULL);
        return;
    }
    if (is_data_type(t)) {
        if (strcmp(t, "Capsule") == 0) im->capsules++;
        int obj = make_object(im, p, p, p->name, parent);
        convert_kids(im, p, obj, depth, NULL);
        return;
    }
    // Other types (curves, points, volumes, custom schemas): an empty keeps the transform and the children
    note_type(im, t);
    if (!has_content(p, 0) && !p->nkids) return;
    int obj = make_object(im, p, NULL, p->name, parent);
    convert_kids(im, p, obj, depth, NULL);
}

// --- Entry ---------------------------------------------------------------------------------------------------------

bool usd_import_file(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t_start = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    IoImportOptions defaults;
    if (!opt) {
        io_format_defaults(&g_io_usd, &defaults, NULL);
        opt = &defaults;
    }
    UsdStage* st = calloc(1, sizeof *st);
    Scene* tmp = calloc(1, sizeof *tmp);
    if (!st || !tmp) {
        free(st);
        free(tmp);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    usd_stage_init(st);
    // Packaged textures go next to the package: <name>_textures/
    {
        const char* dot = strrchr(path, '.');
        if (dot && (strcmp(dot, ".usdz") == 0 || strcmp(dot, ".USDZ") == 0))
            snprintf(st->tex_dir, sizeof st->tex_dir, "%.*s_textures", (int)(dot - path), path);
        else {
            FILE* f = tl_fopen(path, "rb");
            char magic[4] = { 0 };
            if (f) {
                if (fread(magic, 1, 4, f) != 4) magic[0] = 0;
                fclose(f);
            }
            if (memcmp(magic, "PK\x03\x04", 4) == 0) snprintf(st->tex_dir, sizeof st->tex_dir, "%s_textures", path);
        }
    }
    if (!usd_open_stage(st, path)) {
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível ler o arquivo USD: %s"), st->err);
        usd_stage_free(st);
        free(st);
        free(tmp);
        return false;
    }
    usd_assign_paths(st);
    scene_init_empty(tmp);
    tmp->render = s->render;
    Imp im;
    memset(&im, 0, sizeof im);
    im.st = st;
    im.s = tmp;
    char abs_path[1024];
#ifdef _WIN32
    if (!_fullpath(abs_path, path, sizeof abs_path))
#endif
        snprintf(abs_path, sizeof abs_path, "%s", path);
    im.file_path = abs_path; // the cache modifier keeps it
    im.opt = opt;
    im.rep = rep;
    const UsdLayer* L = st->root_layer;
    im.tcps = L->has_tcps && L->tcps > 0 ? L->tcps : L->has_fps && L->fps > 0 ? L->fps : 24.0;
    im.fps = L->has_fps && L->fps > 0 ? L->fps : im.tcps;
    im.t0 = L->has_start ? L->start : 0.0;
    // Axes and units: the stage's up axis and metersPerUnit (USD's fallbacks: Y up, centimeters), else the options
    if (opt->use_file_axes) {
        bool y_up = !L->up_axis || strcmp(L->up_axis, "Y") == 0;
        double mpu = L->has_mpu && L->mpu > 0 ? L->mpu : 0.01;
        float sc = (float)(mpu * (opt->scale > 0 ? opt->scale : 1.0f));
        im.root_xf = mat4_mul(y_up ? mat4_rot_x(TL_PI * 0.5f) : mat4_identity(), mat4_scale(v3(sc, sc, sc)));
    } else {
        float sc = opt->scale > 0 ? opt->scale : 1.0f;
        im.root_xf = mat4_mul(io_axis_to_tlender(opt->forward, opt->up), mat4_scale(v3(sc, sc, sc)));
    }
    task_step(0.3f); // the stage read and composed
    for (int i = 0; i < st->root->nkids; i++) {
        convert_prim(&im, st->root->kids[i], -1, 0);
        task_step(0.3f + 0.45f * (float)(i + 1) / (float)st->root->nkids);
    }
    scene_update_world(tmp);
    for (int i = 0; i < im.nskins; i++) apply_skin(&im, &im.skins[i]);
    assign_names(&im);
    for (int i = 0; i < tmp->armature_cap; i++)
        if (tmp->armatures[i].used) armature_update(&tmp->armatures[i]);
    rep->images = 0;
    // The scene's frame range and rate follow an animated stage (Blender's Set Frame Range)
    task_step(0.8f);
    if (im.any_anim && opt->animation) {
        int a = (int)floor((L->has_start ? L->start : im.anim_t0) * im.fps / im.tcps + 0.5);
        int b = (int)floor((L->has_end ? L->end : im.anim_t1) * im.fps / im.tcps + 0.5);
        if (b >= a) {
            s->frame_start = a;
            s->frame_end = b;
            if (s->frame_current < a || s->frame_current > b) s->frame_current = a;
            s->fps = (float)im.fps;
        }
        rep->frames = b - a + 1;
    }
    bool world_changed = im.dome > 0;
    RenderSettings world = tmp->render;
    char e2[256] = "";
    int first_obj = s->object_count, nobj = tmp->object_count, first_mat = s->material_count, nmat = tmp->material_count;
    bool ok = io_import_finish(s, tmp, opt, rep, e2, sizeof e2);
    if (ok) { // P6: the scene stays linked to the stage (the edits can be saved as a layer over it)
        UsdLink* l = calloc(1, sizeof *l);
        if (l) {
            snprintf(l->root, sizeof l->root, "%s", path);
            memcpy(l->root_xf, im.root_xf.m, sizeof l->root_xf);
            for (int i = 0; i < nobj && i < im.link_cap && first_obj + i < s->object_count; i++) {
                if (!im.link_xf[i]) continue;
                UsdLinkObj* e = usd_link_add_obj(l);
                if (!e) break;
                snprintf(e->name, sizeof e->name, "%s", s->objects[first_obj + i].name);
                snprintf(e->xf, sizeof e->xf, "%s", im.link_xf[i]);
                snprintf(e->data, sizeof e->data, "%s", im.link_data[i] ? im.link_data[i] : "");
                e->animated = im.link_anim[i];
            }
            for (int i = 0; i < nmat && i < im.mat_link_cap && first_mat + i < s->material_count; i++) {
                if (!im.mat_prim[i]) continue;
                UsdLinkMat* m = usd_link_add_mat(l);
                if (!m) break;
                snprintf(m->name, sizeof m->name, "%s", s->materials[first_mat + i].name);
                snprintf(m->prim, sizeof m->prim, "%s", im.mat_prim[i]);
                snprintf(m->shader, sizeof m->shader, "%s", im.mat_shader[i] ? im.mat_shader[i] : "");
                m->shader_kind = im.mat_kind[i];
            }
            usd_link_snapshot(l, s);
            usd_link_free(s->usd_link);
            s->usd_link = l;
        }
    }
    if (ok && world_changed) {
        memcpy(s->render.world_color, world.world_color, sizeof world.world_color);
        s->render.world_strength = world.world_strength;
    }
    if (!ok && err && err_cap) snprintf(err, err_cap, "%s", e2);
    // Report
    if (ok) {
        if (st->refs_followed || st->payloads)
            io_report_warn(rep, TR("%d referências e %d payloads seguidos"), st->refs_followed, st->payloads);
        if (st->refs_missing) io_report_warn(rep, TR("%d referências ou camadas não encontradas"), st->refs_missing);
        if (st->variants) io_report_warn(rep, TR("%d variantes aplicadas (as selecionadas no arquivo)"), st->variants);
        if (st->instances) io_report_warn(rep, TR("%d instâncias copiadas como objetos comuns"), st->instances);
        if (im.shared) io_report_warn(rep, TR("%d objetos dividem a malha do prim que referenciam"), im.shared);
        if (im.instancers) io_report_warn(rep, TR("%d PointInstancers ignorados"), im.instancers);
        if (im.blend_inbetweens) io_report_warn(rep, TR("%d formas intermediárias (inbetweens) de blend shapes ignoradas"), im.blend_inbetweens);
        if (im.unsupported)
            io_report_warn(rep, TR("%d prims de tipos sem equivalente viraram vazios: %s"), im.unsupported, im.unsupported_types);
        if (im.invisible) io_report_warn(rep, TR("%d prims invisíveis ignorados"), im.invisible);
        if (im.guides) io_report_warn(rep, TR("%d prims de guia ou proxy ignorados"), im.guides);
        if (im.animated_points) io_report_warn(rep, TR("%d malhas animadas por vértices: só o primeiro quadro"), im.animated_points);
        if (im.caches) io_report_warn(rep, TR("%d malha(s) animada(s) com o modificador Mesh Sequence Cache (lidas do arquivo a cada quadro)."), im.caches);
        if (im.animated_attrs) io_report_warn(rep, TR("%d atributos animados de câmeras ou luzes ignorados"), im.animated_attrs);
        if (im.unsupported_shaders) io_report_warn(rep, TR("%d shaders além do UsdPreviewSurface aproximados"), im.unsupported_shaders);
        if (im.missing_tex) io_report_warn(rep, TR("%d texturas não encontradas"), im.missing_tex);

        if (im.holes) io_report_warn(rep, TR("%d faces marcadas como buraco mantidas como faces"), im.holes);
        if (im.bad_faces) io_report_warn(rep, TR("%d faces com índices inválidos ignoradas"), im.bad_faces);
        if (im.shear) io_report_warn(rep, TR("%d transformações com cisalhamento aproximadas"), im.shear);
        if (im.reset_xform) io_report_warn(rep, TR("%d prims com resetXformStack (a herança do pai foi mantida)"), im.reset_xform);
        if (im.dome) io_report_warn(rep, TR("Luz de domo convertida na cor do mundo"));
        if (im.cylinder_lights) io_report_warn(rep, TR("%d luzes cilíndricas importadas como pontuais"), im.cylinder_lights);
    }
    rep->seconds = tl_time_seconds() - t_start;
    free(im.mats);
    free(im.mat_index);
    free((void*)im.link_xf);
    free((void*)im.link_data);
    free(im.link_anim);
    free((void*)im.share_key);
    free(im.share_mesh);
    free((void*)im.mat_prim);
    free((void*)im.mat_shader);
    free(im.mat_kind);
    free(im.skels);
    free(im.skel_obj);
    free(im.skins);
    free((void*)im.name_key);
    free((void*)im.name_want);
    usd_stage_free(st);
    free(st);
    free(tmp);
    return ok;
}

void usd_prim_world(const UsdPrim* p, double t, double out[16]) {
    DMat m = dm_identity();
    for (const UsdPrim* q = p; q && q->parent; q = q->parent) {
        bool reset;
        m = dm_mul(xform_local(q, t, &reset), m);
        if (reset) break;
    }
    memcpy(out, m.m, sizeof m.m);
}
