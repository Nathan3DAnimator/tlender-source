// .blend importer: the file, the scene's objects and their data (meshes, cameras, lights, empties), render settings,
// and the merge of the import scene into the target. Materials: blend_import_nodes.c; armatures, constraints and
// animation: blend_import_anim.c.
#include "blend_import.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "blend_import_internal.h"
#include "animprop.h"
#include "lattice_object.h"
#include "modifier.h"
#include "i18n.h"
#include "io_common.h"
#include "mesh_attr.h"
#include "platform.h"
#include "tasks.h"
#include "shapekey.h"
#include "nodes.h"
#include "render_layers.h"
#include "scene_set.h"

// Base.flag (DNA_layer_types.h)
enum { BASE_SELECTED = 1 << 0, BASE_HIDDEN = 1 << 8 };
// Object.restrictflag (Object.visibility_flag in RNA)
enum { OB_HIDE_VIEWPORT = 1 << 0, OB_HIDE_RENDER = 1 << 2 };
// Object.dt (display_type): Bounds, Wire, Solid, Textured
enum { OB_DT_BOUNDBOX = 1, OB_DT_WIRE = 2 };
// Collection.flag
enum { COLLECTION_HIDE_VIEWPORT = 1 << 0, COLLECTION_HIDE_SELECT = 1 << 1, COLLECTION_HIDE_RENDER = 1 << 3 };
// LayerCollection.flag, Object.transflag
enum { LAYER_COLLECTION_EXCLUDE = 1 << 4, LAYER_COLLECTION_HIDE = 1 << 7, OB_DUPLICOLLECTION = 1 << 8 };
// Attribute types of Blender 5.x AttributeStorage (bke::AttrType) and domains
enum { AT_BOOL = 0, AT_INT8 = 1, AT_INT16_2D = 2, AT_INT32 = 3, AT_INT32_2D = 4, AT_FLOAT = 5, AT_FLOAT2 = 6,
       AT_FLOAT3 = 7, AT_FLOAT4X4 = 8, AT_BYTE_COLOR = 9, AT_COLOR = 10, AT_QUAT = 11 };
enum { DOM_POINT = 0, DOM_EDGE = 1, DOM_FACE = 2, DOM_CORNER = 3 };
// CustomData layer types (eCustomDataType) of the meshes of Blender 2.8x-4.x
enum { CD_MVERT = 0, CD_MDEFORMVERT = 2, CD_MEDGE = 3, CD_PROP_FLOAT = 10, CD_PROP_INT32 = 11, CD_MLOOPUV = 16,
       CD_PROP_BYTE_COLOR = 17, // MLoopCol before 3.2: the same four bytes
       CD_MPOLY = 25, CD_MLOOP = 26, CD_PROP_INT8 = 45, CD_PROP_INT32_2D = 46, CD_PROP_COLOR = 47,
       CD_PROP_FLOAT3 = 48, CD_PROP_FLOAT2 = 49, CD_PROP_BOOL = 50 };
// Legacy MEdge / MPoly flags (Blender <= 3.x)
enum { ME_SEAM = 1 << 2, ME_SHARP = 1 << 9, ME_SMOOTH = 1 << 0 };
enum { ME_AUTOSMOOTH = 1 << 5 }; // Mesh.flag (4.0 and before)
// Scene.r.flag
enum { SCER_PRV_RANGE = 1 << 0 };
// The oldest .blend read: 2.70 (the 2.7x layout: scene bases and 20 layers, groups, lamps, Blender Internal)
enum { BLEND_LEGACY_MIN = 270 };

// TLENDER_BLEND_PROFILE=1: the seconds of each step of an import on stdout (A8: where opening a heavy file goes)
static int g_prof = -1;
static double g_prof_t;
static void prof_mark(const char* step) {
    if (g_prof < 0) g_prof = getenv("TLENDER_BLEND_PROFILE") != NULL;
    if (!g_prof) return;
    double now = tl_time_seconds();
    if (step) printf("  [blend] %-28s %8.3f s\n", step, now - g_prof_t);
    g_prof_t = now;
}

// accumulated inside the objects' loop: the meshes' conversion, their rebuild, the materials
static double g_prof_acc[12];
static double prof_now(void) { return g_prof > 0 ? tl_time_seconds() : 0.0; }

static void set_err(char* err, size_t cap, const char* fmt, ...) {
    if (!err || !cap) return;
    va_list a;
    va_start(a, fmt);
    vsnprintf(err, cap, fmt, a);
    va_end(a);
}

void* bi_calloc(size_t n, size_t size) {
    void* p = calloc(n ? n : 1, size ? size : 1);
    if (!p) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    return p;
}

#define GROW(arr, count, cap)                                                   \
    do {                                                                        \
        if ((count) >= (cap)) {                                                 \
            (cap) = (cap) ? (cap) * 2 : 16;                                     \
            void* np_ = realloc((arr), sizeof *(arr) * (size_t)(cap));          \
            if (!np_) abort();                                                  \
            (arr) = np_;                                                        \
        }                                                                       \
    } while (0)

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static uint32_t ptr_slot(const PtrMap* m, const void* p) {
    uint64_t h = (uint64_t)(uintptr_t)p * 0x9E3779B97F4A7C15ull;
    uint32_t i = (uint32_t)(h >> 32) & (m->cap - 1);
    while (m->keys[i] && m->keys[i] != p) i = (i + 1) & (m->cap - 1);
    return i;
}

int ptrmap_get(const PtrMap* m, const void* key) {
    if (!key || !m->cap) return -1;
    uint32_t i = ptr_slot(m, key);
    return m->keys[i] ? m->vals[i] : -1;
}

void ptrmap_set(PtrMap* m, const void* key, int val) {
    if (!key) return;
    if ((uint32_t)(m->count + 1) * 2 > m->cap) {
        PtrMap old = *m;
        m->cap = old.cap ? old.cap * 2 : 64;
        m->keys = bi_calloc(m->cap, sizeof *m->keys);
        m->vals = bi_calloc(m->cap, sizeof *m->vals);
        m->count = 0;
        for (uint32_t k = 0; k < old.cap; k++)
            if (old.keys[k]) {
                uint32_t s = ptr_slot(m, old.keys[k]);
                m->keys[s] = old.keys[k];
                m->vals[s] = old.vals[k];
                m->count++;
            }
        free(old.keys);
        free(old.vals);
    }
    uint32_t s = ptr_slot(m, key);
    if (!m->keys[s]) m->count++;
    m->keys[s] = key;
    m->vals[s] = val;
}

void ptrmap_free(PtrMap* m) {
    free(m->keys);
    free(m->vals);
    memset(m, 0, sizeof *m);
}

const char* bi_id_name(BlendRef id_owner, char* out, size_t cap) {
    char full[300];
    blend_str(blend_member(id_owner, "id"), "name", full, sizeof full);
    snprintf(out, cap, "%s", full[0] && full[1] ? full + 2 : full);
    return out;
}

int bi_list_count(BlendRef r, const char* member) {
    int n = 0;
    for (BlendRef it = blend_list_first(r, member); blend_ok(it) && n < 1000000; it = blend_list_next(it)) n++;
    return n;
}

void bi_note_type(char* list, size_t cap, const char* name) {
    if (!name || !name[0]) return;
    size_t len = strlen(list), n = strlen(name);
    for (const char* p = list; (p = strstr(p, name)) != NULL; p += n) // already listed?
        if ((p == list || p[-1] == ' ') && (p[n] == ',' || p[n] == '\0')) return;
    if (len + n + 3 >= cap) return;
    snprintf(list + len, cap - len, "%s%s", len ? ", " : "", name);
}

void bi_lost(BlendImport* imp, const char* kind, const char* owner, const char* fmt, ...) {
    if (!imp) return;
    if (imp->lost_lines++ >= BLEND_LOST_MAX) return;
    char what[700];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(what, sizeof what, fmt, ap);
    va_end(ap);
    char line[1000];
    int n = snprintf(line, sizeof line, "%s\t%s\t%s\n", kind ? kind : "", owner ? owner : "", what);
    if (n <= 0) return;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    if (imp->lost_len + (size_t)n + 1 > imp->lost_cap) {
        size_t nc = imp->lost_cap ? imp->lost_cap * 2 : 4096;
        while (nc < imp->lost_len + (size_t)n + 1) nc *= 2;
        char* nb = realloc(imp->lost, nc);
        if (!nb) return;
        imp->lost = nb;
        imp->lost_cap = nc;
    }
    memcpy(imp->lost + imp->lost_len, line, (size_t)n);
    imp->lost_len += (size_t)n;
    imp->lost[imp->lost_len] = '\0';
}

void bi_abs_path(const Ctx* c, const char* stored, char* out, size_t cap) {
    if (stored[0] == '/' && stored[1] == '/') {
        char tmp[1100];
        snprintf(tmp, sizeof tmp, "%s/%s", c->dir, stored + 2);
        // "a/b/../c" -> "a/c", with either slash
        size_t n = 0;
        for (const char* p = tmp; *p && n + 1 < sizeof tmp; p++) {
            char ch = *p == '\\' ? '/' : *p;
            tmp[n++] = ch;
        }
        tmp[n] = '\0';
        char* parts[256];
        int np = 0;
        char* save = tmp;
        bool abs_unix = tmp[0] == '/';
        for (char* tok = strtok(save, "/"); tok && np < 256; tok = strtok(NULL, "/")) {
            if (strcmp(tok, ".") == 0) continue;
            if (strcmp(tok, "..") == 0 && np > 0 && strcmp(parts[np - 1], "..") != 0) {
                np--;
                continue;
            }
            parts[np++] = tok;
        }
        size_t len = 0;
        out[0] = '\0';
        if (abs_unix && cap > 1) out[len++] = '/', out[len] = '\0';
        for (int i = 0; i < np; i++) {
            int w = snprintf(out + len, cap - len, "%s%s", i ? "/" : "", parts[i]);
            if (w < 0 || (size_t)w >= cap - len) break;
            len += (size_t)w;
        }
        return;
    }
    snprintf(out, cap, "%s", stored);
}

// ---------------------------------------------------------------------------
// Rotations (double precision; r[col][row], column-major like Blender)
// ---------------------------------------------------------------------------

static void rot_axis3(int axis, double a, double r[3][3]) {
    double c = cos(a), s = sin(a);
    memset(r, 0, sizeof(double) * 9);
    r[axis][axis] = 1.0;
    int i = (axis + 1) % 3, j = (axis + 2) % 3;
    r[i][i] = c;
    r[i][j] = s;
    r[j][i] = -s;
    r[j][j] = c;
}

static void mul3(const double a[3][3], const double b[3][3], double r[3][3]) {
    double t[3][3];
    for (int c = 0; c < 3; c++)
        for (int row = 0; row < 3; row++) t[c][row] = a[0][row] * b[c][0] + a[1][row] * b[c][1] + a[2][row] * b[c][2];
    memcpy(r, t, sizeof t);
}

// Rotation order 1..6 (XYZ, XZY, YXZ, YZX, ZXY, ZYX): the first axis of the order is applied first.
void bi_euler_to_mat3(const float e[3], int order, double r[3][3]) {
    static const int orders[6][3] = { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 } };
    const int* o = orders[(order >= 1 && order <= 6) ? order - 1 : 0];
    double a[3][3], b[3][3], c[3][3];
    rot_axis3(o[0], e[o[0]], a);
    rot_axis3(o[1], e[o[1]], b);
    rot_axis3(o[2], e[o[2]], c);
    mul3(b, a, r);
    mul3(c, r, r);
}

void bi_quat_to_mat3(const float qin[4], double r[3][3]) {
    double w = qin[0], x = qin[1], y = qin[2], z = qin[3];
    double len = sqrt(w * w + x * x + y * y + z * z);
    if (len < 1e-12) {
        w = 1.0;
        x = y = z = 0.0;
    } else {
        w /= len;
        x /= len;
        y /= len;
        z /= len;
    }
    r[0][0] = 1 - 2 * (y * y + z * z); r[0][1] = 2 * (x * y + w * z);     r[0][2] = 2 * (x * z - w * y);
    r[1][0] = 2 * (x * y - w * z);     r[1][1] = 1 - 2 * (x * x + z * z); r[1][2] = 2 * (y * z + w * x);
    r[2][0] = 2 * (x * z + w * y);     r[2][1] = 2 * (y * z - w * x);     r[2][2] = 1 - 2 * (x * x + y * y);
}

void bi_axis_angle_to_mat3(const float axis[3], float angle, double r[3][3]) {
    double len = sqrt((double)axis[0] * axis[0] + (double)axis[1] * axis[1] + (double)axis[2] * axis[2]);
    if (len < 1e-12) {
        memset(r, 0, sizeof(double) * 9);
        r[0][0] = r[1][1] = r[2][2] = 1.0;
        return;
    }
    double s = sin(angle * 0.5) / len;
    float q[4] = { (float)cos(angle * 0.5), (float)(axis[0] * s), (float)(axis[1] * s), (float)(axis[2] * s) };
    bi_quat_to_mat3(q, r);
}

void bi_rotation_mat3(int rotmode, const float eul[3], const float quat[4], const float axis[3], float angle,
                      double r[3][3]) {
    if (rotmode >= ROT_XYZ && rotmode <= ROT_ZYX) bi_euler_to_mat3(eul, rotmode, r);
    else if (rotmode == ROT_AXIS_ANGLE) bi_axis_angle_to_mat3(axis, angle, r);
    else bi_quat_to_mat3(quat, r);
}

void bi_mat3_to_quat(const double m[3][3], float q[4]) {
    // Blender's mat3_normalized_to_quat (r[col][row])
    double tr = m[0][0] + m[1][1] + m[2][2], w, x, y, z;
    if (tr > 0.0) {
        double s = 2.0 * sqrt(1.0 + tr);
        w = 0.25 * s;
        x = (m[1][2] - m[2][1]) / s;
        y = (m[2][0] - m[0][2]) / s;
        z = (m[0][1] - m[1][0]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        double s = 2.0 * sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]);
        w = (m[1][2] - m[2][1]) / s;
        x = 0.25 * s;
        y = (m[1][0] + m[0][1]) / s;
        z = (m[2][0] + m[0][2]) / s;
    } else if (m[1][1] > m[2][2]) {
        double s = 2.0 * sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]);
        w = (m[2][0] - m[0][2]) / s;
        x = (m[1][0] + m[0][1]) / s;
        y = 0.25 * s;
        z = (m[2][1] + m[1][2]) / s;
    } else {
        double s = 2.0 * sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]);
        w = (m[0][1] - m[1][0]) / s;
        x = (m[2][0] + m[0][2]) / s;
        y = (m[2][1] + m[1][2]) / s;
        z = 0.25 * s;
    }
    if (w < 0.0) {
        w = -w;
        x = -x;
        y = -y;
        z = -z;
    }
    double len = sqrt(w * w + x * x + y * y + z * z);
    if (len < 1e-12) len = 1.0;
    q[0] = (float)(w / len);
    q[1] = (float)(x / len);
    q[2] = (float)(y / len);
    q[3] = (float)(z / len);
}

static double wrap_near(double a, double ref) {
    const double tau = 2.0 * TL_PI;
    return a - tau * floor((a - ref) / tau + 0.5);
}

// Euler XYZ of an orthonormal matrix: both solutions of Blender's mat3_normalized_to_eul2, the one closest to prev
// (each angle wrapped near it), else the smaller one.
void bi_mat3_to_euler_xyz(const double r[3][3], const float* prev, float out[3]) {
    double e1[3], e2[3];
    double cy = hypot(r[0][0], r[0][1]);
    if (cy > 1e-6) {
        e1[0] = atan2(r[1][2], r[2][2]);
        e1[1] = atan2(-r[0][2], cy);
        e1[2] = atan2(r[0][1], r[0][0]);
        e2[0] = atan2(-r[1][2], -r[2][2]);
        e2[1] = atan2(-r[0][2], -cy);
        e2[2] = atan2(-r[0][1], -r[0][0]);
    } else {
        e1[0] = atan2(-r[2][1], r[1][1]);
        e1[1] = atan2(-r[0][2], cy);
        e1[2] = 0.0;
        memcpy(e2, e1, sizeof e1);
    }
    double* best = e1;
    if (prev) {
        double d1 = 0, d2 = 0;
        for (int i = 0; i < 3; i++) {
            e1[i] = wrap_near(e1[i], prev[i]);
            e2[i] = wrap_near(e2[i], prev[i]);
            d1 += fabs(e1[i] - prev[i]);
            d2 += fabs(e2[i] - prev[i]);
        }
        if (d2 < d1) best = e2;
    } else if (fabs(e2[0]) + fabs(e2[1]) + fabs(e2[2]) < fabs(e1[0]) + fabs(e1[1]) + fabs(e1[2])) {
        best = e2;
    }
    for (int i = 0; i < 3; i++) out[i] = (float)best[i];
}

BlendRef bi_idprop_child(BlendRef group, const char* name) {
    if (!blend_ok(group) || blend_int(group, "type", -1) != 6) return blend_null(); // IDP_GROUP
    BlendRef data = blend_member(group, "data");
    for (BlendRef it = blend_list_first(data, "group"); blend_ok(it); it = blend_list_next(it)) {
        char n[68];
        if (strcmp(blend_str(it, "name", n, sizeof n), name) == 0) return it;
    }
    return blend_null();
}

// Number held by an IDProperty (int, float, double, bool), def otherwise.
static double idprop_number(BlendRef p, double def) {
    if (!blend_ok(p)) return def;
    BlendRef d = blend_member(p, "data");
    int type = blend_int(p, "type", -1);
    int val = blend_int(d, "val", 0), val2 = blend_int(d, "val2", 0);
    switch (type) {
    case 1: case 10: return val; // IDP_INT, IDP_BOOLEAN
    case 2: { float f; memcpy(&f, &val, 4); return f; } // IDP_FLOAT
    case 8: { // IDP_DOUBLE: the two ints hold the double's bytes
        uint32_t u[2] = { (uint32_t)val, (uint32_t)val2 };
        double v;
        memcpy(&v, u, 8);
        return v;
    }
    default: return def;
    }
}
double bi_idprop_number(BlendRef p, double def) { return idprop_number(p, def); }

// ---------------------------------------------------------------------------
// File information
// ---------------------------------------------------------------------------

void blend_import_options_default(BlendImportOptions* o) {
    memset(o, 0, sizeof *o);
    o->append = true;
    o->scene_index = -1;
    o->materials = true;
    o->animation = true;
    o->armatures = true;
    o->scene_settings = true;
    o->select_imported = true;
}

#define TESTED_MIN 400
#define TESTED_MAX 503

bool blend_probe(const char* path, BlendFileInfo* info, char* err, size_t err_cap) {
    memset(info, 0, sizeof *info);
    BlendFile f;
    if (!blend_open(&f, path, err, err_cap)) return false;
    info->version = f.version;
    info->subversion = f.subversion;
    info->compressed = f.compressed;
    info->big_endian = f.big_endian;
    info->ptr_size = f.ptr_size;
    snprintf(info->label, sizeof info->label, "Blender %d.%d", f.version / 100, f.version % 100);
    for (int i = 0; i < f.block_count; i++) {
        uint32_t code = f.blocks[i].code;
        if (code == BLEND_CODE('S', 'C', 0, 0)) info->scenes++;
        else if (code == BLEND_CODE('O', 'B', 0, 0)) info->objects++;
        else if (code == BLEND_CODE('M', 'E', 0, 0)) info->meshes++;
        else if (code == BLEND_CODE('M', 'A', 0, 0)) info->materials++;
        else if (code == BLEND_CODE('A', 'R', 0, 0)) info->armatures++;
        else if (code == BLEND_CODE('A', 'C', 0, 0)) info->actions++;
        else if (code == BLEND_CODE('C', 'A', 0, 0)) info->cameras++;
        else if (code == BLEND_CODE('L', 'A', 0, 0)) info->lights++;
        else if (code == BLEND_CODE('I', 'M', 0, 0)) info->images++;
        else if (code == BLEND_CODE('G', 'L', 'O', 'B') && !info->scene_name[0]) {
            BlendRef sce = blend_deref(blend_ref_block(&f, &f.blocks[i], 0), "curscene");
            if (blend_is(sce, "Scene")) bi_id_name(sce, info->scene_name, sizeof info->scene_name);
        }
    }
    info->supported = f.version >= BLEND_LEGACY_MIN;
    if (f.version < BLEND_LEGACY_MIN)
        snprintf(info->note, sizeof info->note, "%s", TR("Arquivos do Blender anteriores ao 2.70 não são suportados."));
    else if (f.version < 280)
        snprintf(info->note, sizeof info->note, "%s",
                 TR("Arquivo do Blender 2.7x: as camadas e os grupos viram coleções e o Blender Internal vira Principled aproximado (o relatório diz o quê)."));
    else if (f.version < TESTED_MIN)
        snprintf(info->note, sizeof info->note, "%s",
                 TR("Versão mais antiga que as testadas (4.0 a 5.3): a conversão pode ficar incompleta."));
    else if (f.version > TESTED_MAX)
        snprintf(info->note, sizeof info->note, "%s",
                 TR("Versão mais nova que as testadas (4.0 a 5.3): dados novos podem ficar de fora."));
    blend_close(&f);
    return true;
}

// ---------------------------------------------------------------------------
// The scene's objects
// ---------------------------------------------------------------------------

static int add_ob(Ctx* c, BlendRef ob, bool in_scene) {
    int existing = ptrmap_get(&c->ob_map, ob.p);
    if (existing >= 0) {
        if (in_scene && !c->obs[existing].in_scene) c->obs[existing].in_scene = true, c->obs[existing].hidden = false;
        return existing;
    }
    GROW(c->obs, c->ob_count, c->ob_cap);
    int idx = c->ob_count++;
    ptrmap_set(&c->ob_map, ob.p, idx);
    ObInfo* o = &c->obs[idx];
    memset(o, 0, sizeof *o);
    o->ob = ob;
    o->type = blend_int(ob, "type", -1);
    o->in_scene = in_scene;
    o->hidden = !in_scene; // only someone's parent: kept for the child's transform, hidden
    o->tl = -1;
    o->parent = -1;
    o->rotmode = blend_int(ob, "rotmode", ROT_XYZ);
    if (o->rotmode < ROT_AXIS_ANGLE || o->rotmode > ROT_ZYX) o->rotmode = ROT_XYZ;
    BlendRef par = blend_deref(ob, "parent");
    if (blend_is(par, "Object") && par.p != ob.p) {
        int pi = add_ob(c, par, false);
        c->obs[idx].parent = pi; // re-indexed: add_ob may have grown the array
    }
    return idx;
}

int bi_add_ob(Ctx* c, BlendRef ob, bool in_scene) { return add_ob(c, ob, in_scene); }

static void read_vec(BlendRef r, const char* member, float* out, int n, const float* def);

// Registers a collection (index in c->colls, the same one when met again) and walks its objects and children.
static int walk_collection(Ctx* c, BlendRef coll, int parent, bool orphan, int depth);
void bi_walk_collection_orphan(Ctx* c, BlendRef coll) { walk_collection(c, coll, 0, true, 0); }

// The scene's master collection as index 0 (the Scene Collection) without walking it: a link reads only one collection
// of its library, which must not take the master's place.
// A new entry in c->colls (the parallel arrays grown together); layer: the 2.7x layer it stands for, -1 for a collection
static int coll_push(Ctx* c, BlendRef coll, int parent, bool orphan, int layer) {
    if (c->coll_count == c->coll_cap) {
        int cap = c->coll_cap ? c->coll_cap * 2 : 16;
        c->colls = realloc(c->colls, sizeof *c->colls * (size_t)cap);
        c->coll_parent = realloc(c->coll_parent, sizeof *c->coll_parent * (size_t)cap);
        c->coll_orphan = realloc(c->coll_orphan, sizeof *c->coll_orphan * (size_t)cap);
        c->coll_layer = realloc(c->coll_layer, sizeof *c->coll_layer * (size_t)cap);
        if (!c->colls || !c->coll_parent || !c->coll_orphan || !c->coll_layer) abort();
        c->coll_cap = cap;
    }
    int idx = c->coll_count++;
    c->colls[idx] = coll;
    c->coll_parent[idx] = parent;
    c->coll_orphan[idx] = orphan;
    c->coll_layer[idx] = layer;
    if (blend_ok(coll)) ptrmap_set(&c->coll_map, coll.p, idx);
    return idx;
}

static void register_master_only(Ctx* c, BlendRef master) {
    if (!blend_ok(master) || c->coll_count) return;
    coll_push(c, master, -1, false, -1);
}

static void coll_link_push(Ctx* c, int ob, int coll) {
    if (c->coll_link_count == c->coll_link_cap) {
        int cap = c->coll_link_cap ? c->coll_link_cap * 2 : 64;
        c->coll_links = realloc(c->coll_links, sizeof *c->coll_links * (size_t)cap);
        if (!c->coll_links) abort();
        c->coll_link_cap = cap;
    }
    c->coll_links[c->coll_link_count][0] = ob;
    c->coll_links[c->coll_link_count++][1] = coll;
}

// Blender 2.7x: the scene's bases (an object and the layers it is in) instead of collections. As Blender 2.80 reads
// them: one collection "Collection N" per layer in use, the object linked to each of its layers, the layers the scene
// does not show hidden; selection from the base, the active object from scene.basact.
static unsigned legacy_base_lay(BlendRef b, BlendRef ob) {
    unsigned lay = (unsigned)blend_int(b, "lay", 0);
    if (!lay) lay = (unsigned)blend_int(ob, "lay", 1);
    return lay & 0xFFFFFu;
}

static void walk_legacy_scene(Ctx* c, BlendRef sce) {
    if (c->coll_count == 0) coll_push(c, sce, -1, false, -1); // index 0: the Scene Collection (the scene stands for it)
    c->legacy_lay = (unsigned)blend_int(sce, "lay", 1);
    { // the active render layer (SceneRenderLayer, r.actlay): its excluded layers
        BlendRef rd = blend_member(sce, "r");
        int act = blend_int(rd, "actlay", 0), k = 0;
        for (BlendRef srl = blend_list_first(rd, "layers"); blend_ok(srl) && k <= act; srl = blend_list_next(srl), k++)
            if (k == act || !blend_ok(blend_list_next(srl))) c->legacy_exclude = (unsigned)blend_int(srl, "lay_exclude", 0);
    }
    unsigned used = 0;
    int n = 0;
    for (BlendRef b = blend_list_first(sce, "base"); blend_ok(b) && n < 1000000; b = blend_list_next(b), n++) {
        BlendRef ob = blend_deref(b, "object");
        if (blend_is(ob, "Object")) used |= legacy_base_lay(b, ob);
    }
    int layer_coll[20];
    for (int l = 0; l < 20; l++) layer_coll[l] = (used & (1u << l)) ? coll_push(c, blend_null(), 0, false, l) : -1;
    n = 0;
    for (BlendRef b = blend_list_first(sce, "base"); blend_ok(b) && n < 1000000; b = blend_list_next(b), n++) {
        BlendRef ob = blend_deref(b, "object");
        if (!blend_is(ob, "Object")) {
            if (blend_ptr(b, "object", 0)) c->imp->linked_objects++;
            continue;
        }
        int i = add_ob(c, ob, true);
        c->obs[i].in_scene = true;
        c->obs[i].selected = (blend_int(b, "flag", 0) & BASE_SELECTED) != 0;
        unsigned lay = legacy_base_lay(b, ob);
        for (int l = 0; l < 20; l++)
            if (lay & (1u << l)) coll_link_push(c, i, layer_coll[l]);
        if (!lay) coll_link_push(c, i, 0);
    }
    for (int l = 0; l < 20; l++) c->imp->legacy_layers += layer_coll[l] >= 0;
}

// --- Linked objects (sugestão #82): requests filled while walking, read from their libraries at the end ---------------

static BlendRef linked_placeholder(BlendRef owner, const char* member);

static LinkObjReq* lobj_push(Ctx* c) {
    if (c->lobj_count == c->lobj_cap) {
        int cap = c->lobj_cap ? c->lobj_cap * 2 : 8;
        LinkObjReq* n = realloc(c->lobj, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        c->lobj = n;
        c->lobj_cap = cap;
    }
    LinkObjReq* r = &c->lobj[c->lobj_count++];
    memset(r, 0, sizeof *r);
    r->ob = -1;
    r->deform_ob = -1;
    return r;
}

// The library's path and the ID's name of a linked placeholder ("OBVaso" -> "Vaso"); false when it has none.
static bool lobj_from_placeholder(LinkObjReq* r, BlendRef lid) {
    char full[BLEND_NAME_LEN + 2];
    blend_str(lid, "name", full, sizeof full);
    snprintf(r->name, sizeof r->name, "%s", full[0] && full[1] ? full + 2 : full);
    blend_str(blend_deref(lid, "lib"), "filepath|name", r->lib, sizeof r->lib);
    return r->name[0] && r->lib[0];
}

static void lobj_free(Ctx* c) {
    for (int i = 0; i < c->lobj_count; i++) {
        free(c->lobj[i].bone);
        free(c->lobj[i].pose);
    }
    free(c->lobj);
    c->lobj = NULL;
    c->lobj_count = c->lobj_cap = 0;
}

// An object of a collection that is only a placeholder of one linked from a library: read from it at the end.
static void request_linked_object(Ctx* c, BlendRef gobject_item) {
    BlendRef lid = linked_placeholder(gobject_item, "ob");
    LinkObjReq tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.deform_ob = -1;
    if (!blend_ok(lid) || !lobj_from_placeholder(&tmp, lid)) {
        c->imp->linked_objects++;
        return;
    }
    for (int i = 0; i < c->lobj_count; i++) // in two collections: once
        if (c->lobj[i].ob < 0 && !strcmp(c->lobj[i].name, tmp.name) && !strcmp(c->lobj[i].lib, tmp.lib)) return;
    LinkObjReq* r = lobj_push(c);
    if (!r) return;
    *r = tmp;
    r->ob = -1;
}

// A library override (or a local object) whose data (mesh, armature, curve) is in the library: the data comes from the
// library's object (the override's reference, else the same name), and an armature keeps the override's own pose.
static void request_linked_data(Ctx* c, int idx, BlendRef data_lid) {
    ObInfo* o = &c->obs[idx];
    LinkObjReq r;
    memset(&r, 0, sizeof r);
    r.deform_ob = -1;
    // its Armature modifier's object (M6b: an override whose rig is not its parent); the first one, as Tlender has one
    const BlendStruct* armst = blend_struct_by_name(c->f, "ArmatureModifierData");
    for (BlendRef m = blend_list_first(o->ob, "modifiers"); blend_ok(m) && armst && !r.deform_key; m = blend_list_next(m)) {
        BlendRef md = blend_has(m, "type") ? m : blend_member(m, "modifier");
        if (blend_int(md, "type", 0) != 8) continue; // eModifierType_Armature
        BlendRef am = { c->f, armst, m.p, m.block };
        BlendRef arm = blend_deref(am, "object");
        if (blend_is(arm, "Object")) r.deform_key = arm.p;
    }
    BlendRef ovr = blend_deref(o->ob, "override_library");
    BlendRef ref = blend_ok(ovr) ? linked_placeholder(ovr, "reference") : blend_null();
    if (!(blend_ok(ref) && lobj_from_placeholder(&r, ref))) {
        if (!lobj_from_placeholder(&r, data_lid)) return; // the data's library, the object's own name
        bi_id_name(o->ob, r.name, sizeof r.name);
    }
    if (o->type == BOB_ARMATURE) {
        BlendRef pose = blend_deref(o->ob, "pose");
        int n = bi_list_count(pose, "chanbase");
        if (n > 0) {
            r.bone = calloc((size_t)n, sizeof *r.bone);
            r.pose = calloc((size_t)n, sizeof *r.pose);
        }
        for (BlendRef pc = blend_list_first(pose, "chanbase"); blend_ok(pc) && r.bone && r.pose && r.nbones < n;
             pc = blend_list_next(pc)) {
            float loc[3] = { 0 }, size[3] = { 1, 1, 1 }, eul[3] = { 0 }, quat[4] = { 1, 0, 0, 0 }, axis[3] = { 0, 1, 0 };
            blend_floats(pc, "loc", loc, 3);
            blend_floats(pc, "size", size, 3);
            blend_floats(pc, "eul", eul, 3);
            blend_floats(pc, "quat", quat, 4);
            blend_floats(pc, "rotAxis", axis, 3);
            int mode = blend_int(pc, "rotmode", ROT_QUAT);
            if (mode != ROT_QUAT) {
                double m[3][3];
                bi_rotation_mat3(mode, eul, quat, axis, blend_float(pc, "rotAngle", 0.0f), m);
                bi_mat3_to_quat(m, quat);
            }
            float* p = r.pose[r.nbones];
            memcpy(p, loc, sizeof loc);
            memcpy(p + 3, quat, sizeof quat);
            memcpy(p + 7, size, sizeof size);
            blend_str(pc, "name", r.bone[r.nbones], sizeof r.bone[0]);
            r.nbones++;
        }
    }
    LinkObjReq* q = lobj_push(c);
    if (!q) {
        free(r.bone);
        free(r.pose);
        return;
    }
    *q = r;
    q->ob = idx;
}

static int walk_collection(Ctx* c, BlendRef coll, int parent, bool orphan, int depth) {
    if (!blend_ok(coll) || depth > 64 || c->collections_visited > 100000) return -1;
    int known = ptrmap_get(&c->coll_map, coll.p);
    if (known >= 0) {
        if (!orphan) c->coll_orphan[known] = false; // in the scene's tree after all
        return known;
    }
    c->collections_visited++;
    int idx = coll_push(c, coll, parent, orphan, -1);
    for (BlendRef it = blend_list_first(coll, "gobject"); blend_ok(it); it = blend_list_next(it)) {
        BlendRef ob = blend_deref(it, "ob");
        if (!blend_is(ob, "Object")) {
            // a placeholder of an object linked from another file: read from its library at the end (sugestão #82)
            if (blend_ptr(it, "ob", 0)) request_linked_object(c, it);
            continue;
        }
        int i = add_ob(c, ob, !orphan);
        if (!orphan) c->obs[i].in_scene = true;
        else if (!c->obs[i].in_scene) c->obs[i].hidden = false; // its collection is excluded: that hides it
        coll_link_push(c, i, idx);
    }
    for (BlendRef it = blend_list_first(coll, "children"); blend_ok(it); it = blend_list_next(it))
        walk_collection(c, blend_deref(it, "collection"), idx, orphan, depth + 1);
    return idx;
}

// The view layer's flags of each collection (LayerCollection: Exclude, the eye), walked along with the tree
static void layer_flags(Ctx* c, BlendRef lc, int* flags, int depth) {
    for (; blend_ok(lc) && depth < 64; lc = blend_list_next(lc)) {
        int k = ptrmap_get(&c->coll_map, blend_deref(lc, "collection").p);
        if (k >= 0) flags[k] = blend_int(lc, "flag", 0);
        layer_flags(c, blend_list_first(lc, "layer_collections"), flags, depth + 1);
    }
}

// The import scene's collections from the walked tree and the objects' links (after the objects exist)
static void build_collections(Ctx* c) {
    Scene* s = c->s;
    if (!scene_colls_ensure(s) || c->coll_count == 0) return;
    int* flags = bi_calloc((size_t)c->coll_count + 1, sizeof(int));
    if (blend_ok(c->view_layer)) layer_flags(c, blend_list_first(c->view_layer, "layer_collections"), flags, 0);
    int* map = bi_calloc((size_t)c->coll_count + 1, sizeof(int));
    map[0] = 0; // the master collection is the Scene Collection
    for (int i = 1; i < c->coll_count; i++) {
        char name[TL_COLL_NAME_LEN];
        int layer = c->coll_layer ? c->coll_layer[i] : -1;
        if (layer >= 0) snprintf(name, sizeof name, "Collection %d", layer + 1); // a 2.7x layer
        else bi_id_name(c->colls[i], name, sizeof name);
        int p = c->coll_parent[i];
        map[i] = scene_coll_new(s, p >= 0 && p < i ? map[p] : 0, name[0] ? name : "Collection");
        if (map[i] < 0) {
            map[i] = 0;
            continue;
        }
        Collection* k = &s->colls.items[map[i]];
        snprintf(k->name, sizeof k->name, "%s", name[0] ? name : k->name);
        int cf = blend_int(c->colls[i], "flag", 0);
        k->hide_viewport = (cf & COLLECTION_HIDE_VIEWPORT) != 0;
        k->hide_select = (cf & COLLECTION_HIDE_SELECT) != 0;
        k->hide_render = (cf & COLLECTION_HIDE_RENDER) != 0;
        k->exclude = c->coll_orphan[i] || (flags[i] & LAYER_COLLECTION_EXCLUDE) != 0;
        k->hide = (flags[i] & LAYER_COLLECTION_HIDE) != 0;
        if (layer >= 0) { // a layer the scene did not show: hidden in viewports and renders (as Blender 2.80 makes it)
            k->hide_viewport = k->hide_render = !(c->legacy_lay & (1u << layer));
            if (c->legacy_exclude & (1u << layer)) k->exclude = true;
        }
        int tag = blend_int(c->colls[i], "color_tag", -1);
        k->color = (int8_t)(tag >= 0 && tag < COLL_COLOR_COUNT ? tag : -1);
        float off[3] = { 0, 0, 0 };
        read_vec(c->colls[i], "dupli_ofs|instance_offset", off, 3, off); // the file keeps the old name
        k->instance_offset = v3(off[0], off[1], off[2]);
    }
    // links: scene_new_object put every object in the Scene Collection; those of other collections move there
    for (int l = 0; l < c->coll_link_count; l++) {
        int o = c->coll_links[l][0], k = c->coll_links[l][1];
        if (o < 0 || o >= c->ob_count || c->obs[o].tl < 0 || k < 0 || k >= c->coll_count) continue;
        bool in_master = false;
        for (int m = 0; m < c->coll_link_count && !in_master; m++)
            in_master = c->coll_links[m][0] == o && c->coll_links[m][1] == 0;
        if (!in_master) scene_coll_unlink(s, 0, c->obs[o].tl);
        scene_coll_link(s, map[k], c->obs[o].tl);
    }
    // instancing empties
    for (int i = 0; i < c->ob_count; i++) {
        ObInfo* o = &c->obs[i];
        if (o->tl < 0 || o->type != BOB_EMPTY || !(blend_int(o->ob, "transflag", 0) & OB_DUPLICOLLECTION)) continue;
        int k = ptrmap_get(&c->coll_map, blend_deref(o->ob, "dup_group|instance_collection").p);
        if (k < 0) continue;
        Object* t = &s->objects[o->tl];
        t->instance_type = OBJ_INSTANCE_COLLECTION;
        t->instance_collection = map[k];
    }
    free(c->coll_tl);
    c->coll_tl = map; // kept: light linking maps its collections (bi_lighting)
    free(flags);
    scene_colls_update(s);
}

// The scene's view layers (Blender's ViewLayer: name, Use for Rendering, samples, and per collection Exclude, Holdout,
// Indirect Only and the eye): kept when the scene has more than one or a Holdout / Indirect Only (the active one's
// Exclude and eye are the collections' own: build_collections).
static void vl_walk(Ctx* c, BlendRef lc, ViewLayer* L, int depth, bool* special) {
    for (; blend_ok(lc) && depth < 64; lc = blend_list_next(lc)) {
        int k = ptrmap_get(&c->coll_map, blend_deref(lc, "collection").p);
        int tl = k >= 0 && c->coll_tl ? c->coll_tl[k] : -1;
        int fl = blend_int(lc, "flag", 0);
        if (tl > 0 && tl < c->s->colls.count) {
            uint8_t f = (uint8_t)(((fl & LAYER_COLLECTION_EXCLUDE) ? VLC_EXCLUDE : 0) | ((fl & (1 << 5)) ? VLC_HOLDOUT : 0) |
                                  ((fl & (1 << 6)) ? VLC_INDIRECT : 0) | ((fl & LAYER_COLLECTION_HIDE) ? VLC_HIDE : 0));
            if (f & (VLC_HOLDOUT | VLC_INDIRECT)) *special = true;
            view_layer_set_coll_flags(L, c->s->colls.items[tl].name, f);
        }
        vl_walk(c, blend_list_first(lc, "layer_collections"), L, depth + 1, special);
    }
}

static void bi_view_layers(Ctx* c, BlendRef sce) {
    ViewLayers tmp;
    view_layers_default(&tmp);
    tmp.count = 0;
    bool special = false;
    int active = 0;
    for (BlendRef vl = blend_list_first(sce, "view_layers"); blend_ok(vl) && tmp.count < TL_VIEW_LAYERS; vl = blend_list_next(vl)) {
        char name[64];
        blend_str(vl, "name", name, sizeof name);
        int k = view_layer_add(&tmp, name[0] ? name : "ViewLayer", VL_MODE_ALL);
        if (k < 0) break;
        ViewLayer* L = &tmp.layers[k];
        L->use = (blend_int(vl, "flag", 1) & 1) != 0; // VIEW_LAYER_RENDER
        L->samples = blend_int(vl, "samples", 0);
        if (c->view_layer.p && vl.p == c->view_layer.p) active = k;
        vl_walk(c, blend_list_first(blend_list_first(vl, "layer_collections"), "layer_collections"), L, 0, &special);
    }
    if (tmp.count < 2 && !special) return; // one plain layer: as before (the collections say it all)
    ViewLayers* v = view_layers_ensure(c->s);
    if (!v) return;
    ViewLayers keep = *v;
    *v = tmp;
    v->ao_samples = keep.ao_samples, v->ao_distance = keep.ao_distance, v->shadow_samples = keep.shadow_samples;
    v->matte_aa = keep.matte_aa, v->crypto = keep.crypto, v->crypto_levels = keep.crypto_levels;
    v->deep_exr = keep.deep_exr, v->pass_volume = keep.pass_volume;
    v->active = active;
}

// What a scene shows (its master collection's children and objects), to know a Linked Copy: the same set
static uint64_t scene_signature(BlendRef sce) {
    BlendRef master = blend_deref(sce, "master_collection");
    if (!blend_ok(master)) master = blend_member(sce, "master_collection");
    uintptr_t ptrs[512];
    int n = 0;
    for (BlendRef it = blend_list_first(master, "children"); blend_ok(it) && n < 512; it = blend_list_next(it))
        ptrs[n++] = (uintptr_t)blend_deref(it, "collection").p;
    for (BlendRef it = blend_list_first(master, "gobject"); blend_ok(it) && n < 512; it = blend_list_next(it))
        ptrs[n++] = (uintptr_t)blend_deref(it, "ob").p ^ 1;
    for (int i = 1; i < n; i++) // sorted: the order of the lists doesn't matter
        for (int j = i; j > 0 && ptrs[j - 1] > ptrs[j]; j--) {
            uintptr_t t = ptrs[j];
            ptrs[j] = ptrs[j - 1];
            ptrs[j - 1] = t;
        }
    uint64_t h = 1469598103934665603ull ^ (uint64_t)n;
    for (int i = 0; i < n; i++) h = (h ^ (uint64_t)ptrs[i]) * 1099511628211ull;
    return n ? h : 0;
}

// The other scenes of the file (Blender's bpy.data.scenes), parked in the live scene's set: a scene showing the same
// objects as one read before is its Linked Copy (only its settings read), any other is read whole. main: the scene
// read as the live one (its name).
static void import_other_scenes(Scene* s, const char* path, const BlendImportOptions* opt, const char* main_name) {
    BlendFile f;
    char err[256] = "";
    if (!blend_open(&f, path, err, sizeof err)) return;
    int count = 0;
    for (int i = 0; i < f.block_count; i++) count += f.blocks[i].code == BLEND_CODE('S', 'C', 0, 0);
    if (count < 2) {
        blend_close(&f);
        return;
    }
    char names[TL_MAX_SCENES][BLEND_NAME_LEN];
    uint64_t sig[TL_MAX_SCENES];
    int n = 0, main_k = -1;
    for (int i = 0; i < f.block_count && n < TL_MAX_SCENES; i++) {
        if (f.blocks[i].code != BLEND_CODE('S', 'C', 0, 0)) continue;
        BlendRef sce = blend_ref_block(&f, &f.blocks[i], 0);
        bi_id_name(sce, names[n], sizeof names[n]);
        sig[n] = scene_signature(sce);
        if (main_k < 0 && strcmp(names[n], main_name) == 0) main_k = n;
        n++;
    }
    blend_close(&f);
    if (main_k < 0 || !scene_set_ensure(s)) return;
    SceneSet* set = s->scenes;
    snprintf(set->slots[0].name, sizeof set->slots[0].name, "%s", main_name);
    int slot_of[TL_MAX_SCENES];
    for (int k = 0; k < n; k++) slot_of[k] = -1;
    slot_of[main_k] = 0;
    for (int k = 0; k < n; k++) {
        if (k == main_k) continue;
        int share = -1; // the scene whose objects it shows (read before it)
        for (int j = 0; j < n && share < 0; j++)
            if (j != k && slot_of[j] >= 0 && sig[k] && sig[j] == sig[k]) share = slot_of[j];
        BlendImportOptions o = *opt;
        o.scene_index = k;
        o.append = false;
        Scene* p = malloc(sizeof *p);
        if (!p) break;
        scene_init_empty(p);
        BlendImport imp;
        if (!blend_import_file(p, path, &o, &imp, err, sizeof err)) {
            blend_import_free(&imp);
            free(p);
            continue;
        }
        blend_import_free(&imp);
        if (share >= 0) scene_strip_content(p);
        scene_runtime_drop(p);
        int slot = scene_set_new(s, SCENE_NEW_EMPTY, names[k]);
        if (slot < 0) {
            scene_clear(p);
            free(p);
            break;
        }
        scene_clear(set->slots[slot].parked);
        free(set->slots[slot].parked);
        set->slots[slot].parked = p;
        snprintf(set->slots[slot].name, sizeof set->slots[slot].name, "%s", names[k]);
        if (share >= 0) set->slots[slot].share = set->slots[scene_set_owner(set, share)].uid;
        slot_of[k] = slot;
    }
}

static BlendRef find_scene(const BlendFile* f, int index, BlendRef* view_layer) {
    BlendRef sce = blend_null();
    *view_layer = blend_null();
    BlendRef glob = blend_null();
    for (int i = 0; i < f->block_count; i++)
        if (f->blocks[i].code == BLEND_CODE('G', 'L', 'O', 'B')) {
            glob = blend_ref_block(f, &f->blocks[i], 0);
            break;
        }
    if (index >= 0) {
        int n = 0;
        for (int i = 0; i < f->block_count && !blend_ok(sce); i++)
            if (f->blocks[i].code == BLEND_CODE('S', 'C', 0, 0) && n++ == index) sce = blend_ref_block(f, &f->blocks[i], 0);
    } else {
        sce = blend_deref(glob, "curscene");
        if (!blend_is(sce, "Scene")) sce = blend_null();
        for (int i = 0; i < f->block_count && !blend_ok(sce); i++)
            if (f->blocks[i].code == BLEND_CODE('S', 'C', 0, 0)) sce = blend_ref_block(f, &f->blocks[i], 0);
    }
    BlendRef cur = blend_deref(glob, "cur_view_layer");
    for (BlendRef vl = blend_list_first(sce, "view_layers"); blend_ok(vl); vl = blend_list_next(vl))
        if (cur.p && vl.p == cur.p) *view_layer = vl;
    if (!blend_ok(*view_layer)) *view_layer = blend_list_first(sce, "view_layers");
    return sce;
}

// ---------------------------------------------------------------------------
// Meshes
// ---------------------------------------------------------------------------

typedef struct Attr {
    char name[68];
    int kind;          // AT_* (CustomData types translated; 1000 + type for the legacy struct layers)
    int domain;
    const uint8_t* data;
    size_t avail;      // bytes available at data
    bool single;       // one value for the whole domain
    int cd_active, cd_active_rnd; // CustomData: the active / render layer among those of its type (-1 otherwise)
} Attr;

static int cd_to_kind(int cd) {
    switch (cd) {
    case CD_PROP_BOOL: return AT_BOOL;
    case CD_PROP_INT8: return AT_INT8;
    case CD_PROP_INT32: return AT_INT32;
    case CD_PROP_INT32_2D: return AT_INT32_2D;
    case CD_PROP_FLOAT: return AT_FLOAT;
    case CD_PROP_FLOAT2: return AT_FLOAT2;
    case CD_PROP_FLOAT3: return AT_FLOAT3;
    case CD_PROP_COLOR: return AT_COLOR;
    case CD_PROP_BYTE_COLOR: return AT_BYTE_COLOR;
    default: return -1;
    }
}

// Every attribute of a mesh: the 5.x AttributeStorage and the 2.8x-4.x CustomData layers.
static int collect_attrs(BlendRef me, Attr** out) {
    int n = 0, cap = 0;
    Attr* a = NULL;
    BlendRef as = blend_member(me, "attribute_storage");
    int na = blend_int(as, "dna_attributes_num", 0);
    for (int k = 0; k < na; k++) {
        BlendRef at = blend_deref_index(as, "dna_attributes", (size_t)k);
        if (!blend_ok(at)) continue;
        GROW(a, n, cap);
        Attr* x = &a[n];
        memset(x, 0, sizeof *x);
        blend_str(at, "name", x->name, sizeof x->name);
        x->kind = blend_int(at, "data_type", -1);
        x->domain = blend_int(at, "domain", -1);
        x->cd_active = x->cd_active_rnd = -1;
        int storage = blend_int(at, "storage_type", 0);
        BlendRef h = blend_ref_addr_in(at, blend_ptr(at, "data", 0), storage == 1 ? "AttributeSingle" : "AttributeArray");
        x->data = blend_ptr_data(h, "data", &x->avail);
        x->single = storage == 1 || blend_int(h, "is_single", 0) != 0;
        if (x->data) n++;
    }
    static const char* domains[4] = { "vdata|vert_data", "edata|edge_data", "pdata|face_data", "ldata|corner_data" };
    for (int d = 0; d < 4; d++) {
        BlendRef cd = blend_member(me, domains[d]);
        int nl = blend_int(cd, "totlayer", 0);
        for (int k = 0; k < nl && k < 4096; k++) {
            BlendRef layer = blend_deref_index(cd, "layers", (size_t)k);
            if (!blend_ok(layer)) continue;
            GROW(a, n, cap);
            Attr* x = &a[n];
            memset(x, 0, sizeof *x);
            blend_str(layer, "name", x->name, sizeof x->name);
            int type = blend_int(layer, "type", -1);
            x->kind = cd_to_kind(type);
            if (x->kind < 0) x->kind = 1000 + type;
            x->domain = d;
            x->cd_active = blend_int(layer, "active", 0);
            x->cd_active_rnd = blend_int(layer, "active_rnd", 0);
            x->data = blend_ptr_data(layer, "data", &x->avail);
            if (x->data) n++;
        }
    }
    if (getenv("TLENDER_BLEND_ATTRS")) // diagnostics: every layer / attribute as read
        for (int i = 0; i < n; i++)
            printf("  atributo %s: tipo %d, domínio %d, %zu bytes%s\n", a[i].name, a[i].kind, a[i].domain, a[i].avail,
                   a[i].single ? " (único)" : "");
    *out = a;
    return n;
}

static const Attr* find_attr(const Attr* a, int n, const char* names, int domain, int kind) {
    for (int i = 0; i < n; i++) {
        if (a[i].domain != domain || a[i].kind != kind) continue;
        if (!names) return &a[i];
        for (const char* alt = names;;) { // '|'-separated alternatives
            const char* bar = strchr(alt, '|');
            size_t len = bar ? (size_t)(bar - alt) : strlen(alt);
            if (strncmp(a[i].name, alt, len) == 0 && a[i].name[len] == '\0') return &a[i];
            if (!bar) break;
            alt = bar + 1;
        }
    }
    return NULL;
}

static bool attr_fits(const Attr* x, size_t count, size_t elem) { return x && !x->single && x->avail >= count * elem; }

// A struct array of the legacy mesh layout (MVert, MPoly, MLoop, MEdge, MLoopUV), read through the SDNA.
typedef struct LegacyArray {
    const BlendStruct* st;
    const BlendField* fields[3];
    const uint8_t* data;
    size_t count;
} LegacyArray;

static bool legacy_array(const BlendFile* f, const char* type, const uint8_t* data, size_t avail, size_t count,
                         const char* f0, const char* f1, const char* f2, LegacyArray* out) {
    memset(out, 0, sizeof *out);
    out->st = blend_struct_by_name(f, type);
    if (!out->st || !data || (size_t)out->st->size * count > avail) return false;
    const char* names[3] = { f0, f1, f2 };
    for (int i = 0; i < 3; i++)
        if (names[i] && !(out->fields[i] = blend_field(f, out->st, names[i]))) return false;
    out->data = data;
    out->count = count;
    return true;
}

static double legacy_get(const BlendFile* f, const LegacyArray* la, size_t i, int field, int elem) {
    BlendRef r = { f, la->st, la->data + (size_t)la->st->size * i, NULL };
    return blend_num(r, la->fields[field]->name, elem, 0.0);
}

// Vertex groups of a mesh (names on the mesh since 3.0, on the object before) and their weights (MDeformVert).
typedef struct WeightJob {
    const BlendFile* f;
    const BlendStruct *st, *wst;
    const BlendField *fdw, *ftot, *fnr, *fw;
    const uint8_t* data;
    BlendRef ctx; // the weight arrays are data of the mesh's ID
    Mesh* m;
    int ng;
    uint32_t chunk;
} WeightJob;

static void weight_job(void* arg, int index) {
    const WeightJob* j = arg;
    const BlendFile* f = j->f;
    uint32_t v0 = (uint32_t)index * j->chunk, v1 = v0 + j->chunk;
    if (v1 > j->m->vert_count) v1 = j->m->vert_count;
    for (uint32_t v = v0; v < v1; v++) {
        const uint8_t* p = j->data + (size_t)j->st->size * v;
        int tot = blend_read_i32(f, p + j->ftot->offset);
        if (tot <= 0) continue;
        size_t wav = 0;
        const uint8_t* w = blend_addr_data_in(j->ctx, blend_read_ptr(f, p + j->fdw->offset), &wav);
        if (!w || (size_t)j->wst->size * (size_t)tot > wav) continue;
        for (int k = 0; k < tot; k++, w += j->wst->size) {
            int g = blend_read_i32(f, w + j->fnr->offset);
            float wt = blend_read_f32(f, w + j->fw->offset);
            if (g >= 0 && g < j->ng && wt > 0.0f) mesh_set_weight(j->m, g, v, wt);
        }
    }
}

static void import_weights(Ctx* c, BlendRef me, BlendRef ob, Mesh* m, const Attr* attrs, int na) {
    const BlendFile* f = c->f;
    BlendRef names_owner = me;
    const char* list = "vertex_group_names";
    if (!blend_has(me, "vertex_group_names")) {
        names_owner = ob;
        list = "defbase";
    }
    int ng = 0;
    double pw = prof_now();
    for (BlendRef g = blend_list_first(names_owner, list); blend_ok(g); g = blend_list_next(g)) {
        char name[68];
        blend_str(g, "name", name, sizeof name);
        if (mesh_vgroup_add(m, name[0] ? name : "Group") < 0) break;
        ng++;
    }
    g_prof_acc[9] += prof_now() - pw;
    if (!ng) return;
    int act = blend_int(me, "vertex_group_active_index", blend_int(ob, "actdef", 1)) - 1;
    m->vgroup_active = act >= 0 && act < ng ? act : 0;
    const Attr* dv = find_attr(attrs, na, NULL, DOM_POINT, 1000 + CD_MDEFORMVERT);
    size_t avail = dv ? dv->avail : 0;
    const uint8_t* data = dv ? dv->data : blend_ptr_data(me, "dvert", &avail);
    const BlendStruct* st = blend_struct_by_name(f, "MDeformVert");
    const BlendStruct* wst = blend_struct_by_name(f, "MDeformWeight");
    if (!data || !st || !wst || (size_t)st->size * m->vert_count > avail) return;
    const BlendField* fdw = blend_field(f, st, "dw");
    const BlendField* ftot = blend_field(f, st, "totweight");
    const BlendField* fnr = blend_field(f, wst, "def_nr");
    const BlendField* fw = blend_field(f, wst, "weight");
    if (!fdw || !ftot || !fnr || !fw) return;
    WeightJob j = { f, st, wst, fdw, ftot, fnr, fw, data, { f, st, data, me.block }, m, ng, 0 };
    // A8: the vertices in ranges on every core (each vertex writes only its own weights; the reads are lookups)
    int chunks = m->vert_count >= 8192 && !getenv("TLENDER_A8_OFF") ? 64 : 1; // TLENDER_A8_OFF: serial, as before
    j.chunk = (m->vert_count + (uint32_t)chunks - 1) / (uint32_t)chunks;
    if (chunks > 1) tl_parallel_for(chunks, weight_job, &j);
    else weight_job(&j, 0);
    mesh_weights_changed(m);
}

// Color attributes (Blender's Color Attributes, painted in Vertex Paint): float or byte colors on the points or the
// corners, as linear rgba (byte colors are sRGB in the file, as Blender decodes them). The default one (what a Color
// Attribute node with no name reads; the render layer of 2.8x-3.1) goes first: a mesh's first color is its active.
static float srgb_byte_to_linear_calc(uint8_t b) {
    float c = (float)b / 255.0f;
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

// A8: the 256 values once (the same numbers: a powf per channel of every corner was a good part of a heavy import)
static float srgb_byte_to_linear(uint8_t b) {
    static float lut[256];
    static bool ready;
    if (!ready) {
        for (int i = 0; i < 256; i++) lut[i] = srgb_byte_to_linear_calc((uint8_t)i);
        ready = true;
    }
    return lut[b];
}

static int import_colors(Ctx* c, BlendRef me, Mesh* m, const Attr* attrs, int na, const uint32_t* face_src,
                         const int32_t* face_start) {
    const BlendFile* f = c->f;
    char want[68] = "", active[68] = "";
    blend_str(me, "default_color_attribute", want, sizeof want);
    blend_str(me, "active_color_attribute", active, sizeof active);
    int done = 0;
    for (int pass = 0; pass < 1; pass++) { // in the file's order (12/11/2026: the default one is flagged, not moved)
        int seen = 0; // color layers of the legacy CustomData, for their render flag
        for (int i = 0; i < na; i++) {
            const Attr* x = &attrs[i];
            if ((x->kind != AT_BYTE_COLOR && x->kind != AT_COLOR) || x->name[0] == '.' || !x->data) continue;
            if (x->domain != DOM_POINT && x->domain != DOM_CORNER) continue;
            bool first = want[0] ? strcmp(want, x->name) == 0 : x->cd_active_rnd == seen;
            bool act = active[0] ? strcmp(active, x->name) == 0 : x->cd_active == seen;
            seen++;
            if (mesh_attr_find(m, x->name)) continue;
            size_t elem = x->kind == AT_COLOR ? 16 : 4;
            uint32_t count = x->domain == DOM_POINT ? m->vert_count : m->loop_count;
            float* d = mesh_attr_ensure(m, x->name, x->domain == DOM_POINT ? MESH_ATTR_POINT : MESH_ATTR_CORNER, 4, true);
            if (!d) continue;
            for (uint32_t e = 0, fi = 0, k = 0; e < count; e++) {
                size_t src = e; // corners: the Blender face's (faces skipped on import shift Tlender's corners)
                if (x->domain == DOM_CORNER) {
                    while (fi < m->face_count && k >= m->face_size[fi]) fi++, k = 0;
                    if (fi >= m->face_count) break;
                    src = (size_t)face_start[face_src[fi]] + k++;
                }
                if (x->single) src = 0;
                if ((src + 1) * elem > x->avail) continue;
                const uint8_t* p = x->data + src * elem;
                float* o = d + (size_t)e * 4;
                if (x->kind == AT_COLOR) {
                    for (int ch = 0; ch < 4; ch++) o[ch] = blend_read_f32(f, p + ch * 4);
                } else {
                    for (int ch = 0; ch < 3; ch++) o[ch] = srgb_byte_to_linear(p[ch]);
                    o[3] = (float)p[3] / 255.0f;
                }
            }
            mesh_attr_changed(m, x->name);
            MeshAttr* ma = mesh_attr_get(m, x->name);
            ma->btype = (uint8_t)(x->kind + 1); // AT_* + 1 = MeshAttrBType
            ma->flags = (uint8_t)((first ? MATTR_DEFAULT_COLOR : 0) | (act ? MATTR_ACTIVE_COLOR : 0));
            done++;
        }
    }
    return done;
}

// --- Every other attribute (12/11/2026): generic ones, more UV maps, Blender's custom normals, as named attributes
// (mesh_attr.h) with their type kept for the exporter ---

typedef struct EdgeKey {
    uint32_t lo, hi, index;
} EdgeKey;

static int edge_key_cmp(const void* a, const void* b) {
    const EdgeKey *x = a, *y = b;
    if (x->lo != y->lo) return x->lo < y->lo ? -1 : 1;
    if (x->hi != y->hi) return x->hi < y->hi ? -1 : 1;
    return 0;
}

// Components and bytes of an attribute's type (0: not kept)
static int attr_comps(int kind, int* bytes) {
    static const int comps[] = { [AT_BOOL] = 1, [AT_INT8] = 1, [AT_INT16_2D] = 2, [AT_INT32] = 1, [AT_INT32_2D] = 2,
                                 [AT_FLOAT] = 1, [AT_FLOAT2] = 2, [AT_FLOAT3] = 3, [AT_FLOAT4X4] = 0,
                                 [AT_BYTE_COLOR] = 4, [AT_COLOR] = 4, [AT_QUAT] = 4 };
    static const int size[] = { [AT_BOOL] = 1, [AT_INT8] = 1, [AT_INT16_2D] = 4, [AT_INT32] = 4, [AT_INT32_2D] = 8,
                                [AT_FLOAT] = 4, [AT_FLOAT2] = 8, [AT_FLOAT3] = 12, [AT_FLOAT4X4] = 64,
                                [AT_BYTE_COLOR] = 4, [AT_COLOR] = 16, [AT_QUAT] = 16 };
    if (kind < 0 || kind > AT_QUAT) return 0;
    *bytes = size[kind];
    return comps[kind];
}

static void attr_value(const BlendFile* f, int kind, const uint8_t* p, float* o) {
    switch (kind) {
    case AT_BOOL: o[0] = p[0] ? 1.0f : 0.0f; break;
    case AT_INT8: o[0] = (float)(int8_t)p[0]; break;
    case AT_INT16_2D: {
        int16_t a, b;
        memcpy(&a, p, 2), memcpy(&b, p + 2, 2);
        if (f->big_endian) a = (int16_t)((uint16_t)a >> 8 | (uint16_t)a << 8), b = (int16_t)((uint16_t)b >> 8 | (uint16_t)b << 8);
        o[0] = a, o[1] = b;
        break;
    }
    case AT_INT32: o[0] = (float)blend_read_i32(f, p); break;
    case AT_INT32_2D: o[0] = (float)blend_read_i32(f, p), o[1] = (float)blend_read_i32(f, p + 4); break;
    case AT_BYTE_COLOR:
        for (int ch = 0; ch < 3; ch++) o[ch] = srgb_byte_to_linear(p[ch]);
        o[3] = (float)p[3] / 255.0f;
        break;
    default: { // floats
        int bytes = 0, n = attr_comps(kind, &bytes);
        for (int k = 0; k < n; k++) o[k] = blend_read_f32(f, p + 4 * k);
    }
    }
}

static int import_other_attrs(Ctx* c, BlendRef me, Mesh* m, const Attr* attrs, int na, const uint32_t* face_src,
                              const int32_t* face_start, const Attr* uv_attr, const Attr* ev, int ne, bool sharp_read) {
    const BlendFile* f = c->f;
    char active_uv[68] = "";
    blend_str(me, "active_uv_map_attribute", active_uv, sizeof active_uv);
    EdgeKey* keys = NULL;
    uint32_t* edge_of = NULL; // Blender edge -> Tlender edge (UINT32_MAX: none)
    int done = 0, uv_seen = 0;
    bool before_main = true;
    for (int i = 0; i < na; i++) {
        const Attr* x = &attrs[i];
        int kind = x->kind == 1000 + 41 ? AT_INT16_2D : x->kind; // CD_CUSTOMLOOPNORMAL (4.x): custom normals
        const char* name = x->kind == 1000 + 41 || (kind == AT_INT16_2D && strcmp(x->name, "custom_normal") == 0)
                               ? MESH_ATTR_CUSTOM_NORMAL : x->name;
        bool is_uv = x->domain == DOM_CORNER && kind == AT_FLOAT2 && x->name[0] != '.';
        if (x == uv_attr) {
            before_main = false;
            uv_seen++;
            continue;
        }
        if (!x->data || (x->name[0] == '.' && name == x->name) || kind >= 1000) continue;
        if (x->domain == DOM_POINT && strcmp(x->name, "position") == 0) continue;
        if (x->domain == DOM_FACE && (strcmp(x->name, "material_index") == 0 || strcmp(x->name, "sharp_face") == 0 ||
                                      strcmp(x->name, "__mod_weightednormals_faceweight") == 0))
            continue;
        // (4.0's sharp edges without Auto Smooth don't shade: kept as they are)
        if (x->domain == DOM_EDGE && ((sharp_read && strcmp(x->name, "sharp_edge") == 0) || strcmp(x->name, "uv_seam") == 0)) continue;
        if ((kind == AT_BYTE_COLOR || kind == AT_COLOR) && (x->domain == DOM_POINT || x->domain == DOM_CORNER)) continue; // import_colors
        if (mesh_attr_find(m, name)) continue;
        int bytes = 0, comps = attr_comps(kind, &bytes);
        if (!comps) {
            bi_lost(c->imp, "attribute", "", "\"%s\" (tipo %d sem equivalente)", x->name, kind);
            continue;
        }
        int dom = x->domain == DOM_POINT ? MESH_ATTR_POINT : x->domain == DOM_CORNER ? MESH_ATTR_CORNER
                : x->domain == DOM_FACE ? MESH_ATTR_FACE : MESH_ATTR_EDGE;
        if (dom == MESH_ATTR_EDGE && !edge_of) { // Blender's edges by vertex pair onto Tlender's (face edges, then loose)
            if (!ev || ne <= 0) continue;
            uint32_t nt = m->edge_count + m->loose_count;
            keys = malloc(sizeof *keys * (nt ? nt : 1));
            edge_of = malloc(sizeof *edge_of * (size_t)ne);
            if (!keys || !edge_of) break;
            for (uint32_t t = 0; t < nt; t++) {
                const uint32_t* p = t < m->edge_count ? m->edges[t] : m->loose[t - m->edge_count];
                keys[t] = (EdgeKey){ p[0] < p[1] ? p[0] : p[1], p[0] < p[1] ? p[1] : p[0], t };
            }
            qsort(keys, nt, sizeof *keys, edge_key_cmp);
            for (int e = 0; e < ne; e++) {
                int32_t a = blend_read_i32(f, ev->data + (size_t)e * 8), b = blend_read_i32(f, ev->data + (size_t)e * 8 + 4);
                EdgeKey k = { (uint32_t)(a < b ? a : b), (uint32_t)(a < b ? b : a), 0 };
                EdgeKey* hit = bsearch(&k, keys, nt, sizeof *keys, edge_key_cmp);
                edge_of[e] = hit ? hit->index : UINT32_MAX;
            }
        }
        uint32_t count = mesh_attr_domain_count(m, dom);
        float* d = mesh_attr_ensure(m, name, dom, comps, false);
        if (!d) continue;
        // Edge creases and bevel weights: Tlender's own (Subdivision, Bevel), not named attributes
        bool crease = dom == MESH_ATTR_EDGE && kind == AT_FLOAT && strcmp(x->name, "crease_edge") == 0;
        bool bweight = dom == MESH_ATTR_EDGE && kind == AT_FLOAT && strcmp(x->name, "bevel_weight_edge") == 0;
        if (crease || bweight) {
            mesh_attr_remove(m, name);
            float* ev_ = mesh_edge_values(m, crease);
            for (int e = 0; ev_ && e < ne; e++) {
                size_t src = x->single ? 0 : (size_t)e;
                if (edge_of[e] >= m->edge_count || (src + 1) * 4 > x->avail) continue;
                ev_[edge_of[e]] = blend_read_f32(f, x->data + src * 4);
            }
            continue;
        }
        if (dom == MESH_ATTR_EDGE) {
            for (int e = 0; e < ne; e++) {
                size_t src = x->single ? 0 : (size_t)e;
                if (edge_of[e] >= count || (src + 1) * (size_t)bytes > x->avail) continue;
                attr_value(f, kind, x->data + src * (size_t)bytes, d + (size_t)edge_of[e] * (size_t)comps);
            }
        } else {
            for (uint32_t e = 0, fi = 0, k = 0; e < count; e++) {
                size_t src = e;
                if (dom == MESH_ATTR_CORNER) {
                    while (fi < m->face_count && k >= m->face_size[fi]) fi++, k = 0;
                    if (fi >= m->face_count) break;
                    src = (size_t)face_start[face_src[fi]] + k++;
                } else if (dom == MESH_ATTR_FACE) {
                    src = face_src[e];
                }
                if (x->single) src = 0;
                if ((src + 1) * (size_t)bytes > x->avail) continue;
                attr_value(f, kind, x->data + src * (size_t)bytes, d + (size_t)e * (size_t)comps);
            }
        }
        MeshAttr* ma = mesh_attr_get(m, name);
        ma->btype = (uint8_t)(kind + 1);
        ma->is_color = false;
        mesh_attr_changed(m, name); // (custom normals: applied now, with the type known)
        if (is_uv) {
            bool act = active_uv[0] ? strcmp(active_uv, x->name) == 0 : x->cd_active == uv_seen;
            ma->flags = (uint8_t)((before_main ? MATTR_UV_BEFORE_MAIN : 0) | (act ? MATTR_ACTIVE_UV : 0));
            uv_seen++;
        }
        done++;
    }
    free(keys);
    free(edge_of);
    return done;
}

// Shape keys (Blender's Key of the mesh): every KeyBlock's absolute positions become sparse offsets from the reference
// key (the mesh takes the reference's positions: Blender evaluates from it); the object holds the active key and the
// Shape Key Lock in Blender, here the mesh.
enum { BKEYBLOCK_MUTE = 1 << 0, BKEYBLOCK_LOCKED_SHAPE = 1 << 3, BOB_SHAPE_LOCK = 1 << 0, BOB_SHAPE_EDIT_MODE = 1 << 2 };

static void import_shape_keys(Ctx* c, BlendRef me, BlendRef ob, Mesh* m) {
    const BlendFile* f = c->f;
    BlendRef key = blend_deref(me, "key");
    if (!blend_ok(key) || m->vert_count == 0) return;
    int nk = bi_list_count(key, "block");
    if (nk < 1) return;
    ShapeKeys* sk = shapekeys_ensure(m);
    if (!sk) return;
    bi_id_name(key, sk->name, sizeof sk->name);
    sk->use_relative = blend_int(key, "type", 1) == 1;
    sk->eval_time = blend_float(key, "ctime", 0.0f);
    uint32_t nv = m->vert_count;
    vec3* p = bi_calloc(nv, sizeof *p);
    int i = 0;
    for (BlendRef kb = blend_list_first(key, "block"); blend_ok(kb); kb = blend_list_next(kb), i++) {
        char name[TL_SHAPEKEY_NAME_LEN];
        blend_str(kb, "name", name, sizeof name);
        int k = shapekey_add(m, name, false);
        if (k < 0) break;
        ShapeKey* t = &sk->keys[k];
        snprintf(t->name, sizeof t->name, "%s", name); // as in the file
        t->value = blend_float(kb, "curval", 0.0f);
        t->slider_min = blend_float(kb, "slidermin", 0.0f);
        t->slider_max = blend_float(kb, "slidermax", 1.0f);
        t->relative = blend_int(kb, "relative", 0);
        if (t->relative < 0 || t->relative >= nk) t->relative = 0;
        int fl = blend_int(kb, "flag", 0);
        t->mute = (fl & BKEYBLOCK_MUTE) != 0;
        t->lock_shape = (fl & BKEYBLOCK_LOCKED_SHAPE) != 0;
        int type = blend_int(kb, "type", 0);
        t->interp = (uint8_t)(type >= 0 && type < SK_INTERP_COUNT ? type : 0);
        t->pos = blend_float(kb, "pos", t->pos);
        blend_str(kb, "vgroup", t->vgroup, sizeof t->vgroup);
        int tot = blend_int(kb, "totelem", 0);
        size_t avail = 0;
        const uint8_t* data = blend_ptr_data(kb, "data", &avail);
        if (!data || tot != (int)nv || avail < (size_t)nv * 12) {
            c->imp->approx_shape_keys++;
            continue;
        }
        for (uint32_t v = 0; v < nv; v++)
            p[v] = v3(blend_read_f32(f, data + v * 12), blend_read_f32(f, data + v * 12 + 4), blend_read_f32(f, data + v * 12 + 8));
        if (k == 0) { // the reference key is the mesh's shape
            memcpy(m->co, p, sizeof *p * nv);
            continue;
        }
        shapekey_set_positions(m, k, p);
    }
    free(p);
    if (sk->count > 0 && sk->keys[0].n == 0) mesh_update_positions(m);
    int active = blend_int(ob, "shapenr", 1) - 1;
    sk->active = active >= 0 && active < sk->count ? active : 0;
    int sf = blend_int(ob, "shapeflag", 0);
    sk->show_only = (sf & BOB_SHAPE_LOCK) != 0;
    sk->edit_mode = (sf & BOB_SHAPE_EDIT_MODE) != 0;
    shapekeys_touch(m);
    c->imp->shape_keys++;
    c->imp->shape_key_blocks += sk->count;
}

static int import_mesh(Ctx* c, BlendRef me, BlendRef ob) {
    int known = ptrmap_get(&c->mesh_map, me.p);
    if (known >= 0) { // a mesh shared by several objects: read once
        return known;
    }
    const BlendFile* f = c->f;
    BlendImport* imp = c->imp;
    int nv = blend_int(me, "totvert|verts_num", 0);
    int nf = blend_int(me, "totpoly|faces_num", 0);
    int nc = blend_int(me, "totloop|corners_num", 0);
    int ne = blend_int(me, "totedge|edges_num", 0);
    if (nv < 0 || nf < 0 || nc < 0 || ne < 0) return -1;
    int mi = scene_alloc_mesh(c->s);
    if (mi < 0) return -1;
    Mesh* m = &c->s->meshes[mi];

    Attr* attrs = NULL;
    int na = collect_attrs(me, &attrs);

    double pa = prof_now(), pb;
    // Positions
    const Attr* pos = find_attr(attrs, na, "position", DOM_POINT, AT_FLOAT3);
    if (attr_fits(pos, (size_t)nv, 12)) {
        const uint8_t* p = pos->data;
        for (int i = 0; i < nv; i++, p += 12)
            mesh_add_vert(m, v3(blend_read_f32(f, p), blend_read_f32(f, p + 4), blend_read_f32(f, p + 8)));
    } else { // Blender < 3.5: MVert array (CustomData layer or Mesh.mvert)
        const Attr* mv = find_attr(attrs, na, NULL, DOM_POINT, 1000 + CD_MVERT);
        size_t avail = 0;
        const uint8_t* data = mv ? mv->data : blend_ptr_data(me, "mvert", &avail);
        if (mv) avail = mv->avail;
        LegacyArray la;
        if (legacy_array(f, "MVert", data, avail, (size_t)nv, "co", NULL, NULL, &la))
            for (int i = 0; i < nv; i++)
                mesh_add_vert(m, v3((float)legacy_get(f, &la, (size_t)i, 0, 0), (float)legacy_get(f, &la, (size_t)i, 0, 1),
                                    (float)legacy_get(f, &la, (size_t)i, 0, 2)));
    }
    nv = (int)m->vert_count; // positions missing: an empty mesh
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = false;

    pb = prof_now(), g_prof_acc[3] += pb - pa, pa = pb;
    // Faces: offsets + corner vertices (3.6+), or MPoly + MLoop
    uint32_t* face_src = NULL; // Blender face of each imported face (invalid faces are skipped)
    size_t offs_avail = 0;
    const uint8_t* offs = blend_ptr_data(me, "poly_offset_indices|face_offset_indices", &offs_avail);
    const Attr* cv = find_attr(attrs, na, ".corner_vert", DOM_CORNER, AT_INT32);
    LegacyArray polys, loops;
    bool legacy = false;
    if (nf > 0 && !(offs && offs_avail >= (size_t)(nf + 1) * 4 && attr_fits(cv, (size_t)nc, 4))) {
        const Attr* mp = find_attr(attrs, na, NULL, DOM_FACE, 1000 + CD_MPOLY);
        const Attr* ml = find_attr(attrs, na, NULL, DOM_CORNER, 1000 + CD_MLOOP);
        size_t pa = 0, la_ = 0;
        const uint8_t* pd = mp ? mp->data : blend_ptr_data(me, "mpoly", &pa);
        const uint8_t* ld = ml ? ml->data : blend_ptr_data(me, "mloop", &la_);
        if (mp) pa = mp->avail;
        if (ml) la_ = ml->avail;
        legacy = legacy_array(f, "MPoly", pd, pa, (size_t)nf, "loopstart", "totloop", "mat_nr", &polys) &&
                 legacy_array(f, "MLoop", ld, la_, (size_t)nc, "v", NULL, NULL, &loops);
        if (!legacy) nf = 0;
    }
    uint32_t* tmp = NULL;
    uint32_t tmp_cap = 0;
    if (nf > 0) face_src = bi_calloc((size_t)nf, sizeof *face_src);
    int32_t* face_start = nf > 0 ? bi_calloc((size_t)nf, sizeof *face_start) : NULL;
    for (int fi = 0; fi < nf; fi++) {
        int start, size;
        if (legacy) {
            start = (int)legacy_get(f, &polys, (size_t)fi, 0, 0);
            size = (int)legacy_get(f, &polys, (size_t)fi, 1, 0);
        } else {
            start = blend_read_i32(f, offs + (size_t)fi * 4);
            size = blend_read_i32(f, offs + (size_t)(fi + 1) * 4) - start;
        }
        face_start[fi] = start;
        if (start < 0 || size < 3 || start + size > nc) continue;
        if ((uint32_t)size > tmp_cap) {
            tmp_cap = (uint32_t)size * 2;
            uint32_t* nt = realloc(tmp, sizeof *tmp * tmp_cap);
            if (!nt) abort();
            tmp = nt;
        }
        bool ok = true;
        for (int k = 0; k < size; k++) {
            int v = legacy ? (int)legacy_get(f, &loops, (size_t)(start + k), 0, 0)
                           : blend_read_i32(f, cv->data + (size_t)(start + k) * 4);
            if (v < 0 || v >= nv) {
                ok = false;
                break;
            }
            tmp[k] = (uint32_t)v;
        }
        if (!ok) continue;
        face_src[m->face_count] = (uint32_t)fi;
        mesh_add_face(m, tmp, (uint32_t)size);
    }
    free(tmp);

    pb = prof_now(), g_prof_acc[4] += pb - pa, pa = pb;
    // Material slot of each face
    const Attr* mat = find_attr(attrs, na, "material_index", DOM_FACE, AT_INT32);
    if (legacy || attr_fits(mat, (size_t)nf, 4))
        for (uint32_t i = 0; i < m->face_count; i++) {
            int v = legacy ? (int)legacy_get(f, &polys, face_src[i], 2, 0) : blend_read_i32(f, mat->data + (size_t)face_src[i] * 4);
            m->face_mat[i] = (uint16_t)(v < 0 ? 0 : v > TL_MAX_SLOTS - 1 ? TL_MAX_SLOTS - 1 : v);
        }

    // Smooth faces: "sharp_face" (4.0+; missing = all smooth), or the legacy MPoly flag.
    const Attr* sharp = find_attr(attrs, na, "sharp_face", DOM_FACE, AT_BOOL);
    for (uint32_t i = 0; i < m->face_count; i++) {
        uint32_t src = face_src[i];
        bool s;
        if (legacy) {
            BlendRef poly = { f, polys.st, polys.data + (size_t)polys.st->size * src, NULL };
            s = (blend_int(poly, "flag", 0) & ME_SMOOTH) != 0;
        } else if (sharp) {
            s = sharp->single ? (sharp->data && sharp->data[0] == 0) : (sharp->avail > src && sharp->data[src] == 0);
        } else {
            s = true;
        }
        m->fflag[i] = s ? MESH_FACE_SMOOTH : 0;
    }
    // Auto Smooth of 4.0 and before (the angle on the mesh; 4.1+ has the Smooth by Angle modifier instead): sharp
    // edges only shaded with it on
    bool old_auto = f->version < 401;
    if (old_auto && (blend_int(me, "flag", 0) & ME_AUTOSMOOTH)) {
        m->auto_smooth = true;
        m->auto_smooth_angle = blend_float(me, "smoothresh|smoothresh_legacy", 30.0f * TL_PI / 180.0f);
    }

    pb = prof_now(), g_prof_acc[5] += pb - pa, pa = pb;
    // The render UV map (Blender's "active render" one), per corner in Tlender's loop order
    BlendMeshExtra ex;
    memset(&ex, 0, sizeof ex);
    ex.mesh = mi;
    ex.face_count = m->face_count;
    ex.uv_active = -1;
    char want[68] = "";
    blend_str(me, "default_uv_map_attribute", want, sizeof want);
    int uv_seen = 0;
    const Attr* uv_attr = NULL;
    LegacyArray luv;
    for (int i = 0; i < na; i++) {
        const Attr* x = &attrs[i];
        bool is_uv = x->domain == DOM_CORNER && x->name[0] != '.' && (x->kind == AT_FLOAT2 || x->kind == 1000 + CD_MLOOPUV);
        if (!is_uv || x->single) continue;
        ex.uv_names = realloc(ex.uv_names, sizeof *ex.uv_names * (size_t)(ex.uv_count + 1));
        snprintf(ex.uv_names[ex.uv_count], BLEND_NAME_LEN, "%s", x->name);
        bool pick = want[0] ? strcmp(want, x->name) == 0 : x->cd_active_rnd == uv_seen;
        if (pick || (!uv_attr && ex.uv_count == 0)) {
            bool ok = x->kind == AT_FLOAT2 ? x->avail >= (size_t)nc * 8
                                           : legacy_array(f, "MLoopUV", x->data, x->avail, (size_t)nc, "uv", NULL, NULL, &luv);
            if (ok) {
                uv_attr = x;
                ex.uv_active = ex.uv_count;
            }
        }
        uv_seen++;
        ex.uv_count++;
    }
    if (uv_attr) {
        if (uv_attr->kind != AT_FLOAT2)
            legacy_array(f, "MLoopUV", uv_attr->data, uv_attr->avail, (size_t)nc, "uv", NULL, NULL, &luv);
        uint32_t w = 0;
        for (uint32_t fi = 0; fi < m->face_count; fi++) {
            size_t start = (size_t)face_start[face_src[fi]];
            for (uint32_t k = 0; k < m->face_size[fi]; k++, w++) {
                size_t corner = start + k;
                if (uv_attr->kind == AT_FLOAT2) {
                    m->uv[w][0] = blend_read_f32(f, uv_attr->data + corner * 8);
                    m->uv[w][1] = blend_read_f32(f, uv_attr->data + corner * 8 + 4);
                } else {
                    m->uv[w][0] = (float)legacy_get(f, &luv, corner, 0, 0);
                    m->uv[w][1] = (float)legacy_get(f, &luv, corner, 0, 1);
                }
            }
        }
        snprintf(m->uv_name, sizeof m->uv_name, "%s", uv_attr->name);
    } else {
        m->no_uv = true; // the mesh has no UV map
    }
    pb = prof_now(), g_prof_acc[6] += pb - pa, pa = pb;
    // Face strengths of the Weighted Normal's Face Influence (Blender's Set Face Strength attribute)
    const Attr* fstr = find_attr(attrs, na, "__mod_weightednormals_faceweight", DOM_FACE, AT_INT32);
    if (!legacy && attr_fits(fstr, (size_t)nf, 4))
        for (uint32_t i = 0; i < m->face_count; i++) {
            int v = blend_read_i32(f, fstr->data + (size_t)face_src[i] * 4);
            mesh_set_face_strength(m, i, v < 0 ? MESH_STRENGTH_WEAK : v > 0 ? MESH_STRENGTH_STRONG : MESH_STRENGTH_MEDIUM);
        }

    if (c->opt.armatures) import_weights(c, me, ob, m, attrs, na);
    imp->color_attributes += import_colors(c, me, m, attrs, na, face_src, face_start);
    double pr = prof_now();
    mesh_rebuild(m);
    g_prof_acc[1] += prof_now() - pr;

    pb = prof_now(), g_prof_acc[7] += pb - pa, pa = pb;
    // Seams (and sharp edges, which Tlender doesn't have): edge attributes over ".edge_verts", or MEdge flags
    const Attr* ev = find_attr(attrs, na, ".edge_verts", DOM_EDGE, AT_INT32_2D);
    const Attr* seam = find_attr(attrs, na, ".uv_seam|uv_seam", DOM_EDGE, AT_BOOL);
    const Attr* sharp_e = find_attr(attrs, na, "sharp_edge", DOM_EDGE, AT_BOOL);
    LegacyArray medge;
    bool legacy_edges = false;
    if (!attr_fits(ev, (size_t)ne, 8)) {
        const Attr* me_ = find_attr(attrs, na, NULL, DOM_EDGE, 1000 + CD_MEDGE);
        size_t ea = 0;
        const uint8_t* ed = me_ ? me_->data : blend_ptr_data(me, "medge", &ea);
        if (me_) ea = me_->avail;
        legacy_edges = legacy_array(f, "MEdge", ed, ea, (size_t)ne, "v1", "v2", "flag", &medge);
    }
    uint32_t (*pairs)[2] = NULL, (*sharps)[2] = NULL;
    uint32_t npairs = 0, nsharps = 0;
    bool sharp_shades = !old_auto || m->auto_smooth; // 4.0 and before: sharp edges shade only with Auto Smooth
    uint32_t (*all)[2] = ne > (int)m->edge_count ? bi_calloc((size_t)ne, sizeof *all) : NULL; // edges on no face: loose
    uint32_t nall = 0;
    for (int e = 0; e < ne; e++) {
        bool is_seam, is_sharp;
        int a, b;
        if (legacy_edges) {
            int fl = (int)legacy_get(f, &medge, (size_t)e, 2, 0);
            is_seam = (fl & ME_SEAM) != 0;
            is_sharp = (fl & ME_SHARP) != 0;
            a = (int)legacy_get(f, &medge, (size_t)e, 0, 0);
            b = (int)legacy_get(f, &medge, (size_t)e, 1, 0);
        } else if (ev) {
            is_seam = seam && (seam->single ? seam->data[0] != 0 : (size_t)e < seam->avail && seam->data[e] != 0);
            is_sharp = sharp_e && (sharp_e->single ? sharp_e->data[0] != 0 : (size_t)e < sharp_e->avail && sharp_e->data[e] != 0);
            a = blend_read_i32(f, ev->data + (size_t)e * 8);
            b = blend_read_i32(f, ev->data + (size_t)e * 8 + 4);
        } else {
            break;
        }
        if (all && a >= 0 && b >= 0 && a < nv && b < nv) {
            all[nall][0] = (uint32_t)a;
            all[nall++][1] = (uint32_t)b;
        }
        if (a < 0 || b < 0 || a >= nv || b >= nv) continue;
        if (is_sharp && sharp_shades) {
            if (!sharps) sharps = bi_calloc((size_t)ne, sizeof *sharps);
            sharps[nsharps][0] = (uint32_t)a;
            sharps[nsharps++][1] = (uint32_t)b;
        }
        if (!is_seam) continue;
        if (!pairs) pairs = bi_calloc((size_t)ne, sizeof *pairs);
        pairs[npairs][0] = (uint32_t)a;
        pairs[npairs][1] = (uint32_t)b;
        npairs++;
    }
    if (npairs) mesh_set_seam_pairs(m, (const uint32_t(*)[2])pairs, npairs, true);
    free(pairs);
    if (nsharps) mesh_set_sharp_pairs(m, (const uint32_t(*)[2])sharps, nsharps, true);
    free(sharps);
    if (nall) mesh_add_loose_pairs(m, (const uint32_t(*)[2])all, nall);
    free(all);
    imp->generic_attributes += import_other_attrs(c, me, m, attrs, na, face_src, face_start, uv_attr, legacy_edges ? NULL : ev, ne,
                                                 sharp_shades);
    if (ex.uv_count) mesh_uv_changed(m);

    import_shape_keys(c, me, ob, m);

    free(attrs);
    free(face_src);
    free(face_start);
    imp->meshes++;
    imp->triangles += m->tri_count;
    imp->mesh_extra = realloc(imp->mesh_extra, sizeof *imp->mesh_extra * (size_t)(imp->mesh_extra_count + 1));
    imp->mesh_extra[imp->mesh_extra_count++] = ex;
    ptrmap_set(&c->mesh_map, me.p, mi);
    m->refcount = 0;
    g_prof_acc[8] += prof_now() - pa;
    return mi;
}

bool bi_smooth_by_angle(Ctx* c, BlendRef m, Object* t) {
    const BlendStruct* st = blend_struct_by_name(c->f, "NodesModifierData");
    if (!st || t->type != OBJ_MESH || t->mesh < 0) return false;
    BlendRef nm = { c->f, st, m.p, m.block };
    char name[80] = "";
    BlendRef group = blend_deref(nm, "node_group");
    if (blend_ok(group)) bi_id_name(group, name, sizeof name);
    if (strncmp(name, "Smooth by Angle", 15) != 0) return false;
    // The asset's inputs: Input_1 the angle (radians), Socket_1 Ignore Sharpness (the marked sharp edges and flat faces
    // don't count)
    BlendRef props = blend_deref(blend_member(nm, "settings"), "properties");
    Mesh* me = &c->s->meshes[t->mesh];
    me->auto_smooth = true;
    me->auto_smooth_angle = (float)idprop_number(bi_idprop_child(props, "Input_1"), 30.0 * TL_PI / 180.0);
    if (idprop_number(bi_idprop_child(props, "Socket_1"), 0.0) != 0.0) {
        for (uint32_t e = 0; e < me->edge_count; e++) me->eflag[e] &= (uint8_t)~MESH_EDGE_SHARP;
        for (uint32_t f = 0; f < me->face_count; f++) me->fflag[f] |= MESH_FACE_SMOOTH;
    }
    mesh_shading_changed(me);
    return true;
}

// ---------------------------------------------------------------------------
// Cameras, lights, empties
// ---------------------------------------------------------------------------

static void import_camera(Ctx* c, BlendRef ca, Object* t, int tl_index) {
    BlendCamera cam;
    memset(&cam, 0, sizeof cam);
    cam.object = tl_index;
    cam.type = blend_int(ca, "type", 0);
    cam.lens = blend_float(ca, "lens", 50.0f);
    cam.sensor_width = blend_float(ca, "sensor_x", 36.0f);
    cam.sensor_height = blend_float(ca, "sensor_y", 24.0f);
    cam.sensor_fit = blend_int(ca, "sensor_fit", 0);
    cam.clip_start = blend_float(ca, "clipsta|clip_start", 0.1f);
    cam.clip_end = blend_float(ca, "clipend|clip_end", 1000.0f);
    cam.ortho_scale = blend_float(ca, "ortho_scale", 6.0f);
    cam.shift_x = blend_float(ca, "shiftx|shift_x", 0.0f);
    cam.shift_y = blend_float(ca, "shifty|shift_y", 0.0f);
    BlendRef dof = blend_member(ca, "dof");
    cam.dof = (blend_int(dof, "flag", 0) & 1) != 0;
    cam.focus_distance = blend_float(dof, "focus_distance", 10.0f);
    cam.fstop = blend_float(dof, "aperture_fstop", 2.8f);
    BlendRef fo = blend_deref(dof, "focus_object");
    if (blend_is(fo, "Object")) bi_id_name(fo, cam.focus_object, sizeof cam.focus_object);

    // The camera as Blender has it (camera.h): projection, sensor and fit, shift, clipping, panorama, depth of field and
    // display (the DNA's values and flag bits are camera.h's).
    CameraSettings* cs = &t->cam;
    camera_settings_default(cs);
    t->cam_lens_mm = cam.lens > 0.01f ? cam.lens : 0.01f;
    cs->type = cam.type >= CAM_PERSP && cam.type <= CAM_PANO ? cam.type : CAM_PERSP;
    cs->lens_unit = (blend_int(ca, "flag", 0) & CAM_DNA_ANGLETOGGLE) ? CAM_LENS_FOV : CAM_LENS_MM; // Field of View (RNA lens_unit)
    cs->sensor_w = cam.sensor_width > 0.0f ? cam.sensor_width : 36.0f;
    cs->sensor_h = cam.sensor_height > 0.0f ? cam.sensor_height : 24.0f;
    cs->sensor_fit = cam.sensor_fit >= CAM_FIT_AUTO && cam.sensor_fit <= CAM_FIT_VERTICAL ? cam.sensor_fit : CAM_FIT_AUTO;
    cs->clip_start = cam.clip_start;
    cs->clip_end = cam.clip_end;
    cs->ortho_scale = cam.ortho_scale > 0.0f ? cam.ortho_scale : 6.0f;
    cs->shift_x = cam.shift_x;
    cs->shift_y = cam.shift_y;
    int pano = blend_int(ca, "panorama_type", 0);
    cs->pano_type = pano >= 0 && pano < CAM_PANO_COUNT ? pano : CAM_PANO_EQUIRECT;
    if (cs->type == CAM_PANO && pano >= CAM_PANO_COUNT) {
        c->imp->approx_cameras++;
        bi_lost(c->imp, "camera", t->name, "panorâmica de tipo %d desconhecido (equirretangular)", pano);
    }
    static const char* const poly[5] = { "fisheye_polynomial_k0", "fisheye_polynomial_k1", "fisheye_polynomial_k2",
                                         "fisheye_polynomial_k3", "fisheye_polynomial_k4" };
    for (int i = 0; i < 5; i++) cs->poly_k[i] = blend_float(ca, poly[i], cs->poly_k[i]);
    cs->cyl_u_min = blend_float(ca, "central_cylindrical_range_u_min", cs->cyl_u_min);
    cs->cyl_u_max = blend_float(ca, "central_cylindrical_range_u_max", cs->cyl_u_max);
    cs->cyl_v_min = blend_float(ca, "central_cylindrical_range_v_min", cs->cyl_v_min);
    cs->cyl_v_max = blend_float(ca, "central_cylindrical_range_v_max", cs->cyl_v_max);
    cs->cyl_radius = blend_float(ca, "central_cylindrical_radius", cs->cyl_radius);
    if (cam.type > CAM_PANO) { // Blender 5.x's Custom camera (an OSL shader): perspective here
        c->imp->approx_cameras++;
        bi_lost(c->imp, "camera", t->name, "câmera Custom (shader OSL) vira perspectiva");
    }
    cs->fisheye_fov = blend_float(ca, "fisheye_fov", cs->fisheye_fov);
    cs->fisheye_lens = blend_float(ca, "fisheye_lens", cs->fisheye_lens);
    cs->lat_min = blend_float(ca, "latitude_min", cs->lat_min);
    cs->lat_max = blend_float(ca, "latitude_max", cs->lat_max);
    cs->lon_min = blend_float(ca, "longitude_min", cs->lon_min);
    cs->lon_max = blend_float(ca, "longitude_max", cs->lon_max);
    cs->use_dof = cam.dof;
    cs->focus_distance = cam.focus_distance;
    cs->fstop = cam.fstop > 0.0f ? cam.fstop : 2.8f;
    cs->blades = blend_int(dof, "aperture_blades", 0);
    cs->blade_rotation = blend_float(dof, "aperture_rotation", 0.0f);
    cs->aperture_ratio = blend_float(dof, "aperture_ratio", 1.0f);
    if (!(cs->aperture_ratio > 0.0f)) cs->aperture_ratio = 1.0f;
    snprintf(cs->focus_object, sizeof cs->focus_object, "%s", cam.focus_object);
    blend_str(dof, "focus_subtarget", cs->focus_bone, sizeof cs->focus_bone); // a bone of the focus object
    cs->display_size = blend_float(ca, "drawsize", 1.0f);
    uint32_t keep = cs->flags & (CAM_SHOW_FOCUS_PLANE | CAM_SHOW_DOF_LIMITS); // the Tlender's own bits
    cs->flags = ((uint32_t)blend_int(ca, "flag", CAM_SHOW_PASSEPARTOUT) &
                 (CAM_SHOW_LIMITS | CAM_SHOW_PASSEPARTOUT | CAM_SHOW_SAFE | CAM_SHOW_NAME | CAM_SHOW_SENSOR | CAM_SHOW_SAFE_CENTER)) |
                keep;
    cs->guides = (uint32_t)blend_int(ca, "dtx", 0) & 0xff;
    cs->passepartout_alpha = blend_float(ca, "passepartalpha", 0.5f);
    BlendImport* imp = c->imp;
    imp->cameras++;
    imp->camera_info = realloc(imp->camera_info, sizeof *imp->camera_info * (size_t)(imp->camera_count + 1));
    imp->camera_info[imp->camera_count++] = cam;
}

static void import_light(Ctx* c, BlendRef la, Object* t, int tl_index) {
    BlendLight L;
    memset(&L, 0, sizeof L);
    L.object = tl_index;
    L.type = blend_int(la, "type", 0);
    // Light.energy is stored as "energy_new" in newer files, "energy" in 2.8x
    float energy = blend_float(la, "energy_new|energy", 10.0f);
    // Lights of the 2.80 betas stored a hundredth of their power (Blender converts them when reading)
    const BlendFile* f = c->f;
    if (f->version == 280 && f->subversion < 40 && L.type != BLEND_LIGHT_SUN) energy *= 100.0f;
    float legacy_color[3] = { 1, 1, 1 };
    bool legacy_tint = false;
    if (c->legacy) { // a 2.7x Lamp: Cycles takes its power from the lamp's Emission node, Blender Internal from energy
        char engine[32] = "";
        blend_str(blend_member(c->scene, "r"), "engine", engine, sizeof engine);
        // As Blender 2.80's versioning (measured: 2.79b files opened in 4.5 and 5.1)
        float strength = 1.0f;
        bool cycles = strcmp(engine, "CYCLES") == 0;
        if (L.type == 3) { // Hemi: a sun
            L.type = BLEND_LIGHT_SUN;
            if (cycles) c->imp->legacy_lights++;
        }
        if (cycles && blend_int(la, "use_nodes", 0) && bi_light_emission(blend_deref(la, "nodetree"), &strength, legacy_color)) {
            energy = strength;
            legacy_tint = true;
        } else if (cycles) {
            energy = L.type == BLEND_LIGHT_SUN ? 1.0f : 100.0f; // Cycles' strength of a lamp without nodes
        } else { // Blender Internal: its energy, the non-sun lamps x100 (the 2.80 betas' scale)
            if (L.type != BLEND_LIGHT_SUN) energy *= 100.0f;
            c->imp->legacy_lights++;
        }
    }
    // Blender 4.0 changed the area light's normalization and converts older files' power by pi/4 (any shape and spread;
    // measured: 2.79, 2.80, 2.83, 2.93, 3.0 and 3.6 files opened in 4.0, 4.2 and 4.5)
    if (L.type == BLEND_LIGHT_AREA && f->version < 400) energy *= (float)(TL_PI * 0.25);
    L.energy = energy * powf(2.0f, blend_float(la, "exposure", 0.0f));
    L.color[0] = blend_float(la, "r", 1.0f);
    L.color[1] = blend_float(la, "g", 1.0f);
    L.color[2] = blend_float(la, "b", 1.0f);
    if (legacy_tint) memcpy(L.color, legacy_color, sizeof L.color); // Cycles' color was the Emission node's
    L.radius = blend_float(la, "radius|area_size", 0.1f);
    L.spot_size = blend_float(la, "spotsize", 0.785398f);
    L.spot_blend = blend_float(la, "spotblend", 0.15f);
    int shape = blend_int(la, "area_shape", 0); // Blender: square 0, rectangle 1, disk 4, ellipse 5
    L.area_shape = shape == 1 ? AREA_RECTANGLE : shape == 4 ? AREA_DISK : shape == 5 ? AREA_ELLIPSE : AREA_SQUARE;
    L.size_x = blend_float(la, "area_size", 0.25f);
    L.size_y = blend_float(la, "area_sizey", 0.25f);
    L.sun_angle = blend_float(la, "sun_angle", 0.00918043f);
    if (c->legacy && L.type == BLEND_LIGHT_SUN) L.sun_angle = 2.0f * atanf(blend_float(la, "area_size", 0.1f)); // Cycles' sun size

    memcpy(t->light_color, L.color, sizeof L.color);
    t->light_power_w = L.energy;
    t->light_radius = L.radius;
    switch (L.type) {
    case BLEND_LIGHT_SUN: t->light_type = LIGHT_SUN; break;
    case BLEND_LIGHT_SPOT: t->light_type = LIGHT_SPOT; break;
    case BLEND_LIGHT_AREA: t->light_type = LIGHT_AREA; break;
    default: t->light_type = LIGHT_POINT; break;
    }
    t->light_spot_size = L.spot_size;
    t->light_spot_blend = L.spot_blend;
    t->light_angle = L.sun_angle;
    t->light_shape = L.area_shape >= AREA_SQUARE && L.area_shape <= AREA_ELLIPSE ? L.area_shape : AREA_SQUARE;
    t->light_size = L.size_x;
    t->light_size_y = L.size_y;
    bi_light_settings(c, la, t); // temperature, exposure, Normalize, shadows, spread, portal
    BlendImport* imp = c->imp;
    imp->lights++;
    imp->light_info = realloc(imp->light_info, sizeof *imp->light_info * (size_t)(imp->light_count + 1));
    imp->light_info[imp->light_count++] = L;
}

static const char* object_type_name(int type) {
    switch (type) {
    case BOB_CURVES_LEGACY: return "Curve";
    case BOB_SURF: return "Surface";
    case BOB_FONT: return "Text";
    case BOB_MBALL: return "Metaball";
    case BOB_SPEAKER: return "Speaker";
    case BOB_LIGHTPROBE: return "Light Probe";
    case BOB_LATTICE: return "Lattice";
    case BOB_GPENCIL_LEGACY: case BOB_GREASE_PENCIL: return "Grease Pencil";
    case BOB_CURVES: return "Curves";
    case BOB_POINTCLOUD: return "Point Cloud";
    case BOB_VOLUME: return "Volume";
    default: return "Object";
    }
}

// ---------------------------------------------------------------------------
// Render, world, timeline
// ---------------------------------------------------------------------------

static int cycles_int(BlendRef cycles, const char* name, int def) {
    BlendRef p = bi_idprop_child(cycles, name);
    return blend_ok(p) ? (int)idprop_number(p, def) : def;
}

// Motion blur: Blender's render.use_motion_blur (RenderData.mode & R_MBLUR), motion_blur_shutter (blurfac),
// motion_blur_position (SCE_MB_CENTER 0, START 1, END 2) and the shutter curve (a CurveMapping, evaluated as Blender does
// at Tlender's points); the steps from EEVEE's motion_blur_steps; Cycles' rolling shutter (add-on properties); the view
// layer's Vector pass (passflag SCE_PASS_VECTOR).
enum { R_MBLUR = 1 << 14, SCE_PASS_VECTOR = 1 << 9 };
static void import_motion_blur(Ctx* c, BlendRef sce, BlendRef rd, BlendRef cycles, RenderSettings* r) {
    r->motion_blur = (blend_int(rd, "mode", 0) & R_MBLUR) != 0;
    r->mb_shutter = blend_float(rd, "blurfac", 0.5f);
    if (!(r->mb_shutter >= 0.0f)) r->mb_shutter = 0.5f;
    if (blend_has(rd, "motion_blur_position")) {
        int mp = blend_int(rd, "motion_blur_position", 0);
        r->mb_position = mp == 1 ? MB_POSITION_START : mp == 2 ? MB_POSITION_END : MB_POSITION_CENTER;
    } else { // before 4.2: Cycles' own property (START 0, CENTER 1, END 2)
        int mp = cycles_int(cycles, "motion_blur_position", 1);
        r->mb_position = mp == 0 ? MB_POSITION_START : mp == 2 ? MB_POSITION_END : MB_POSITION_CENTER;
    }
    int st = blend_int(blend_member(sce, "eevee"), "motion_blur_steps", 1);
    r->mb_steps = st < 1 ? 1 : (st > 3 ? 3 : st);
    r->mb_rolling = cycles_int(cycles, "rolling_shutter_type", 0) == 1 ? MB_ROLLING_TOP : MB_ROLLING_NONE;
    BlendRef dur = bi_idprop_child(cycles, "rolling_shutter_duration");
    if (blend_ok(dur)) r->mb_rolling_duration = (float)idprop_number(dur, 0.1);
    if (!(r->mb_rolling_duration >= 0.0f && r->mb_rolling_duration <= 1.0f)) r->mb_rolling_duration = 0.1f;
    BlendRef cmap = blend_member(rd, "mblur_shutter_curve");
    const BlendField* fd = blend_ok(cmap) ? blend_field(c->f, cmap.st, "cm") : NULL;
    const BlendStruct* cms = blend_struct_by_name(c->f, "CurveMap");
    if (fd && cms) {
        static Node n; // a Float Curve node: nodes.c evaluates Blender's CurveMapping
        memset(&n, 0, sizeof n);
        n.type = NODE_FLOAT_CURVE;
        BlendRef cm = { c->f, cms, cmap.p + fd->offset, cmap.block };
        int tot = blend_int(cm, "totpoint", 0);
        // Tlender's own points (blend_export.c: MB_CURVE_POINTS on the grid, more than a Float Curve node holds): as they are
        bool grid = tot == MB_CURVE_POINTS;
        for (int i = 0; grid && i < MB_CURVE_POINTS; i++) {
            BlendRef p = blend_deref_index(cm, "curve", (size_t)i);
            float y = blend_float(p, "y", 0.0f);
            grid = blend_ok(p) && fabsf(blend_float(p, "x", -1.0f) - (float)i / (MB_CURVE_POINTS - 1)) < 1e-5f;
            r->mb_curve[i] = y > 0.0f ? y : 0.0f;
        }
        for (int i = 0; i < tot && n.ramp_count < RAMP_MAX_STOPS; i++) {
            BlendRef p = blend_deref_index(cm, "curve", (size_t)i);
            if (!blend_ok(p)) break;
            float* row = n.ramp[n.ramp_count++];
            int pf = blend_int(p, "flag", 0);
            row[0] = blend_float(p, "x", 0.0f);
            row[1] = blend_float(p, "y", 0.0f);
            row[2] = 0.0f;
            row[3] = (float)(pf & (1 << 1) ? CURVE_HANDLE_VECTOR : pf & (1 << 2) ? CURVE_HANDLE_AUTO_ANIM : CURVE_HANDLE_AUTO);
        }
        n.prop[0] = (blend_int(cmap, "flag", 0) & (1 << 4)) != 0; // CUMA_EXTEND_EXTRAPOLATE
        for (int i = 0; !grid && n.ramp_count >= 2 && i < MB_CURVE_POINTS; i++) {
            float y = node_curve_eval(&n, 0, (float)i / (MB_CURVE_POINTS - 1));
            r->mb_curve[i] = y > 0.0f ? y : 0.0f;
        }
    }
    BlendRef vl = blend_list_first(sce, "view_layers");
    r->pass_vector = blend_ok(vl) && (blend_int(vl, "passflag", 0) & SCE_PASS_VECTOR) != 0;
}

static void import_render(Ctx* c, BlendRef sce) {
    bi_import_scene_props(c, sce);
    BlendImport* imp = c->imp;
    RenderSettings* r = &imp->render;
    render_settings_default(r);
    BlendRef rd = blend_member(sce, "r");
    r->res_x = blend_int(rd, "xsch", 1920);
    r->res_y = blend_int(rd, "ysch", 1080);
    r->res_percent = blend_int(rd, "size", 100);
    if (r->res_x < 1) r->res_x = 1;
    if (r->res_y < 1) r->res_y = 1;
    if (r->res_percent < 1) r->res_percent = 1;
    if (r->res_percent > 100) r->res_percent = 100;
    float xasp = blend_float(rd, "xasp", 1.0f), yasp = blend_float(rd, "yasp", 1.0f);
    c->aspect = (float)r->res_x * (xasp > 0 ? xasp : 1.0f) / ((float)r->res_y * (yasp > 0 ? yasp : 1.0f));
    imp->frame_start = blend_int(rd, "sfra", 1);
    imp->frame_end = blend_int(rd, "efra", 250);
    imp->frame_current = blend_int(rd, "cfra", 1);
    if (imp->frame_end < imp->frame_start) imp->frame_end = imp->frame_start;
    imp->preview_start = blend_int(rd, "psfra", 0);
    imp->preview_end = blend_int(rd, "pefra", 0);
    imp->use_preview = (blend_int(rd, "flag", 0) & SCER_PRV_RANGE) != 0;
    if (imp->preview_end < imp->preview_start) imp->preview_end = imp->preview_start;
    imp->lock_markers = blend_int(blend_deref(sce, "toolsettings"), "lock_markers", 0) != 0;
    float fps =(float)blend_int(rd, "frs_sec", 24), base = blend_float(rd, "frs_sec_base", 1.0f);
    imp->fps = fps > 0.0f && base > 0.0f ? fps / base : 24.0f;
    char engine[32];
    blend_str(rd, "engine", engine, sizeof engine);
    int samples = blend_int(blend_member(sce, "eevee"), "taa_render_samples", r->samples);
    // Cycles settings are add-on properties: the Scene's system properties (5.x) or its properties (<= 4.x)
    BlendRef id = blend_member(sce, "id");
    BlendRef cycles = bi_idprop_child(blend_deref(id, "system_properties"), "cycles");
    if (!blend_ok(cycles)) cycles = bi_idprop_child(blend_deref(id, "properties"), "cycles");
    // Cycles before 3.0 had 128 samples by default (its add-on keeps them for older files)
    if (strcmp(engine, "CYCLES") == 0) samples = cycles_int(cycles, "samples", c->f->version < 300 ? 128 : 4096);
    if (samples > 0) r->samples = samples;
    // Light paths (Cycles' defaults when unset: 12 total, 4 diffuse/glossy, 12 transmission, 0 volume, 8 transparent)
    r->max_bounces = cycles_int(cycles, "max_bounces", 12);
    r->diffuse_bounces = cycles_int(cycles, "diffuse_bounces", 4);
    r->glossy_bounces = cycles_int(cycles, "glossy_bounces", 4);
    r->transmission_bounces = cycles_int(cycles, "transmission_bounces", 12);
    r->volume_bounces = cycles_int(cycles, "volume_bounces", 0);
    r->transparent_bounces = cycles_int(cycles, "transparent_max_bounces", 8);
    BlendRef view = blend_member(sce, "view_settings");
    if (blend_ok(view)) { // view transform, look and gamma by Blender's names (ACES and unknown views: Standard)
        char vt[64], look[64] = "";
        blend_str(view, "view_transform", vt, sizeof vt);
        blend_str(view, "look", look, sizeof look);
        int t = cm_view_from_name(vt), l = cm_look_from_name(look);
        r->view_transform = t >= 0 ? t : VIEW_STANDARD;
        r->look = l >= 0 && cm_view_has_look(r->view_transform, l) ? l : LOOK_NONE;
        r->exposure = blend_float(view, "exposure", 0.0f);
        r->gamma = blend_float(view, "gamma", 1.0f);
        if (!(r->gamma > 0.0f)) r->gamma = 1.0f;
    }
    bi_world(c, blend_deref(sce, "world"), r);
    import_motion_blur(c, sce, rd, cycles, r);
    // The pixel filter (Cycles' BOX 0, GAUSSIAN 1, BLACKMAN_HARRIS 2; width) and the denoiser's prefilter (NONE 1, FAST 2,
    // ACCURATE 3): Cycles' add-on properties, absent while they keep their defaults
    int ft = cycles_int(cycles, "pixel_filter_type", PIXEL_FILTER_BLACKMAN_HARRIS);
    r->filter_type = ft >= PIXEL_FILTER_BOX && ft <= PIXEL_FILTER_BLACKMAN_HARRIS ? ft : PIXEL_FILTER_BLACKMAN_HARRIS;
    BlendRef fw = bi_idprop_child(cycles, "filter_width");
    r->filter_width = blend_ok(fw) ? (float)idprop_number(fw, 1.5) : 1.5f;
    if (!(r->filter_width >= 0.01f && r->filter_width <= 10.0f)) r->filter_width = 1.5f;
    // adaptive sampling (Cycles' Noise Threshold: on, 0.01; min samples 0 = automatic: Tlender's 16 stays)
    r->adaptive = cycles_int(cycles, "use_adaptive_sampling", 1) != 0;
    BlendRef at = bi_idprop_child(cycles, "adaptive_threshold");
    float thr = blend_ok(at) ? (float)idprop_number(at, 0.01) : 0.01f;
    if (thr > 0.0f && thr <= 1.0f) r->x_threshold = thr;
    int amin = cycles_int(cycles, "adaptive_min_samples", 0);
    if (amin > 0) r->x_min_samples = amin;
    r->light_tree = cycles_int(cycles, "use_light_tree", 1) != 0; // Cycles' Light Tree (on by default)
    int pf = cycles_int(cycles, "denoising_prefilter", 3) - 1;
    r->denoise_prefilter = pf >= DENOISE_PREFILTER_NONE && pf <= DENOISE_PREFILTER_ACCURATE ? pf : DENOISE_PREFILTER_ACCURATE;
    // Film > Transparent: RenderData.alphamode R_ALPHAPREMUL (1); R_ADDSKY (0) shows the World
    r->film_transparent = blend_ok(rd) && blend_int(rd, "alphamode", 0) == 1;
    // The camera view's safe areas (Scene.safe_areas)
    BlendRef safe = blend_member(sce, "safe_areas");
    if (blend_ok(safe)) { // into the import scene: kept when it replaces the target (appending keeps the target's)
        SafeAreas* sa = &c->s->safe_areas;
        blend_floats(safe, "title", sa->title, 2);
        blend_floats(safe, "action", sa->action, 2);
        blend_floats(safe, "title_center", sa->title_center, 2);
        blend_floats(safe, "action_center", sa->action_center, 2);
    }
}

// ---------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------

static void read_vec(BlendRef r, const char* member, float* out, int n, const float* def) {
    for (int i = 0; i < n; i++) out[i] = def ? def[i] : 0.0f;
    if (blend_has(r, member)) blend_floats(r, member, out, n);
}

// The object's local transform with its deltas folded in (Blender: loc + dloc, R(drot) * R(rot), size * dscale), and the
// rotation as Euler XYZ (the stored angles when the mode is XYZ without a delta rotation, so turns past 360 stay).
static void object_local(const ObInfo* o, vec3* loc, vec3* rot, vec3* scale) {
    static const float one[3] = { 1, 1, 1 }, qid[4] = { 1, 0, 0, 0 }, yaxis[3] = { 0, 1, 0 };
    BlendRef ob = o->ob;
    float l[3], dl[3], e[3], de[3], q[4], dq[4], ax[3], dax[3], s[3], ds[3];
    read_vec(ob, "loc", l, 3, NULL);
    read_vec(ob, "dloc", dl, 3, NULL);
    read_vec(ob, "rot", e, 3, NULL);
    read_vec(ob, "drot", de, 3, NULL);
    read_vec(ob, "quat", q, 4, qid);
    read_vec(ob, "dquat", dq, 4, qid);
    read_vec(ob, "rotAxis", ax, 3, yaxis);
    read_vec(ob, "drotAxis", dax, 3, yaxis);
    read_vec(ob, "size|scale", s, 3, one);
    read_vec(ob, "dscale|dsize", ds, 3, one);
    float ang = blend_float(ob, "rotAngle", 0.0f), dang = blend_float(ob, "drotAngle", 0.0f);
    *loc = v3(l[0] + dl[0], l[1] + dl[1], l[2] + dl[2]);
    *scale = v3(s[0] * ds[0], s[1] * ds[1], s[2] * ds[2]);
    bool no_delta = o->rotmode >= ROT_XYZ ? (de[0] == 0 && de[1] == 0 && de[2] == 0)
                  : o->rotmode == ROT_AXIS_ANGLE ? dang == 0.0f
                                                 : (dq[0] == 1 && dq[1] == 0 && dq[2] == 0 && dq[3] == 0);
    if (o->rotmode == ROT_XYZ && no_delta) {
        *rot = v3(e[0], e[1], e[2]);
        return;
    }
    double r[3][3], d[3][3];
    bi_rotation_mat3(o->rotmode, e, q, ax, ang, r);
    bi_rotation_mat3(o->rotmode, de, dq, dax, dang, d);
    mul3(d, r, r);
    float out[3];
    bi_mat3_to_euler_xyz(r, o->rotmode >= ROT_XYZ ? e : NULL, out);
    *rot = v3(out[0], out[1], out[2]);
}

static void object_materials(Ctx* c, ObInfo* o, BlendRef data, Object* t, int tl_index) {
    BlendObjectExtra ex;
    memset(&ex, 0, sizeof ex);
    ex.object = tl_index;
    read_vec(o->ob, "col|color", ex.color, 4, (const float[4]){ 1, 1, 1, 1 });
    int ob_tot = blend_int(o->ob, "totcol", 0), me_tot = blend_int(data, "totcol", 0);
    int tot = ob_tot > me_tot ? ob_tot : me_tot;
    if (tot > 0 && tot < 32768) {
        size_t bits_avail = 0;
        const uint8_t* bits = blend_ptr_data(o->ob, "matbits", &bits_avail);
        ex.materials = bi_calloc((size_t)tot, sizeof(int));
        ex.material_count = tot;
        if (tot > TL_MAX_SLOTS) c->imp->approx_nodes++; // slots past TL_MAX_SLOTS merge into the last one
        for (int i = 0; i < tot; i++) {
            bool use_ob = bits && (size_t)i < bits_avail && bits[i] && i < ob_tot;
            BlendRef ma = use_ob ? blend_deref_array(o->ob, "mat", i)
                                 : (i < me_tot ? blend_deref_array(data, "mat", i) : blend_null());
            int bm = blend_is(ma, "Material") ? bi_material(c, ma) : -1; // index in imp->materials
            if (bm < 0 && c->opt.materials) { // a material linked by itself (M6b): read from its library
                uint64_t a = use_ob ? blend_ptr_array_elem(o->ob, "mat", i)
                                    : (i < me_tot ? blend_ptr_array_elem(data, "mat", i) : 0);
                int lib = -1;
                BlendRef lma = a ? bi_linked_id(c, use_ob ? o->ob.f : data.f, a, BLEND_CODE('M', 'A', 0, 0), &lib) : blend_null();
                if (lib >= 0 && blend_is(lma, "Material")) {
                    bool known = ptrmap_get(&c->mat_map, lma.p) >= 0;
                    BiLibSave sv;
                    bi_lib_enter(c, lib, &sv);
                    bm = bi_material(c, lma);
                    bi_lib_leave(c, &sv);
                    if (bm >= 0 && !known) c->imp->linked_materials++;
                }
            }
            ex.materials[i] = bm;
            if (i < TL_MAX_SLOTS) {
                t = &c->s->objects[tl_index];
                t->mat_slots[i] = bm >= 0 && c->opt.materials ? c->imp->materials[bm].tl_material : -1;
                t->slot_count = i + 1;
            }
        }
        t = &c->s->objects[tl_index];
        int act = blend_int(o->ob, "actcol", 1) - 1;
        t->active_slot = act >= 0 && act < t->slot_count ? act : 0;
        if (!c->opt.materials) t->slot_count = 0;
    }
    BlendImport* imp = c->imp;
    imp->object_extra = realloc(imp->object_extra, sizeof *imp->object_extra * (size_t)(imp->object_extra_count + 1));
    imp->object_extra[imp->object_extra_count++] = ex;
}

// A legacy Curve datablock (Blender's Curve with its Nurb list of BezTriple / BPoint) into a curve slot, -1 when it
// can't be read. The same Curve shared by several objects is read once.
static int import_curve(Ctx* c, BlendRef cu_ref) {
    int known = ptrmap_get(&c->curve_map, cu_ref.p);
    if (known >= 0) return known;
    int ci = scene_alloc_curve(c->s);
    if (ci < 0) return -1;
    Curve* cu = &c->s->curves[ci];
    int flag = blend_int(cu_ref, "flag", 1);
    cu->is_3d = (flag & 1) != 0;
    cu->fill = (uint8_t)(((flag & 2) ? CURVE_FILL_FRONT : 0) | ((flag & 4) ? CURVE_FILL_BACK : 0));
    cu->path = (flag & 8) != 0;
    cu->path_follow = (flag & 16) != 0;
    cu->path_stretch = (flag & 128) != 0;
    cu->path_radius = (flag & 4096) != 0;
    cu->fill_caps = (flag & 16384) != 0;
    cu->map_taper = (flag & 32768) != 0;
    int twist = blend_int(cu_ref, "twist_mode", 3); // DNA: Z-up 0, Minimum 3, Tangent 4
    cu->twist_mode = twist == 0 ? CURVE_TWIST_Z_UP : (twist == 4 ? CURVE_TWIST_TANGENT : CURVE_TWIST_MINIMUM);
    cu->twist_smooth = blend_float(cu_ref, "twist_smooth", 0.0f);
    cu->path_duration = blend_int(cu_ref, "pathlen", 100);
    cu->bevel_res = blend_int(cu_ref, "bevresol", 4);
    cu->resolu = blend_int(cu_ref, "resolu", 12);
    cu->resolu_ren = blend_int(cu_ref, "resolu_ren", 0);
    cu->extrude = blend_float(cu_ref, "extrude|ext1", 0.0f);
    cu->bevel_depth = blend_float(cu_ref, "bevel_radius|ext2", 0.0f);
    // the offset: "offset" since 2.9x (0 = none), "width" before (1 = none)
    cu->offset = blend_has(cu_ref, "offset") ? blend_float(cu_ref, "offset", 0.0f) : blend_float(cu_ref, "width", 1.0f) - 1.0f;
    int bevel_mode = blend_int(cu_ref, "bevel_mode", 0);
    if (bevel_mode == 2) c->imp->approx_curves++; // a custom profile: the round one
    cu->bevel_mode = bevel_mode == 1 ? CURVE_BEVEL_OBJECT : CURVE_BEVEL_ROUND;
    BlendRef bev = blend_deref(cu_ref, "bevobj"), tap = blend_deref(cu_ref, "taperobj");
    if (blend_ok(bev)) {
        bi_id_name(bev, cu->bevel_object, sizeof cu->bevel_object);
        if (!blend_has(cu_ref, "bevel_mode")) cu->bevel_mode = CURVE_BEVEL_OBJECT; // before 2.91: the object wins
    }
    if (blend_ok(tap)) bi_id_name(tap, cu->taper_object, sizeof cu->taper_object);
    int tr = blend_int(cu_ref, "taper_radius_mode", 0);
    cu->taper_mode = tr == 1 ? CURVE_TAPER_MULTIPLY : (tr == 2 ? CURVE_TAPER_ADD : CURVE_TAPER_OVERRIDE);
    for (BlendRef nu = blend_list_first(cu_ref, "nurb"); blend_ok(nu); nu = blend_list_next(nu)) {
        int type = blend_int(nu, "type", 0) & 7;
        if (type != CURVE_POLY && type != CURVE_BEZIER && type != CURVE_NURBS) continue;
        int n = blend_int(nu, "pntsu", 0);
        if (n <= 0 || n > 100000000) continue;
        CurveSpline* sp = curve_add_spline(cu, type);
        if (!sp) break;
        int flagu = blend_int(nu, "flagu", 0);
        sp->cyclic = (flagu & 1) != 0;
        sp->endpoint = (flagu & 2) != 0;
        sp->bezier = (flagu & 4) != 0;
        if (flagu & 8) c->imp->approx_curves++; // custom knots: Blender 5's, recomputed here
        int order = blend_int(nu, "orderu", 4);
        sp->order = (uint8_t)(order < 2 ? 2 : (order > TL_CURVE_MAX_ORDER ? TL_CURVE_MAX_ORDER : order));
        sp->resolu = blend_int(nu, "resolu", 12);
        if (sp->resolu < 1) sp->resolu = 1;
        sp->smooth = (blend_int(nu, "flag", 1) & 1) != 0;
        int mat = blend_int(nu, "mat_nr", 0);
        sp->mat = (uint16_t)(mat >= 0 && mat < TL_MAX_SLOTS ? mat : 0);
        int ti = blend_int(nu, "tilt_interp", 0), ri = blend_int(nu, "radius_interp", 0);
        sp->tilt_interp = (uint8_t)(ti >= 0 && ti <= 3 ? ti : 0);
        sp->radius_interp = (uint8_t)(ri >= 0 && ri <= 3 ? ri : 0);
        for (int i = 0; i < n; i++) {
            CurvePoint* p = spline_add_point(sp);
            if (!p) break;
            if (type == CURVE_BEZIER) {
                BlendRef b = blend_deref_index(nu, "bezt", (size_t)i);
                if (!blend_ok(b)) {
                    sp->count--;
                    break;
                }
                float v[9] = { 0 };
                blend_floats(b, "vec", v, 9);
                p->h1 = v3(v[0], v[1], v[2]);
                p->co = v3(v[3], v[4], v[5]);
                p->h2 = v3(v[6], v[7], v[8]);
                int h1 = blend_int(b, "h1", 1), h2 = blend_int(b, "h2", 1);
                p->ht1 = (uint8_t)(h1 == 5 ? CV_HANDLE_ALIGNED : (h1 >= 0 && h1 < CV_HANDLE_COUNT ? h1 : 1)); // 5: double-sided
                p->ht2 = (uint8_t)(h2 == 5 ? CV_HANDLE_ALIGNED : (h2 >= 0 && h2 < CV_HANDLE_COUNT ? h2 : 1));
                p->tilt = blend_float(b, "tilt|alfa", 0.0f);
                p->radius = blend_float(b, "radius", 1.0f);
                p->hide = blend_int(b, "hide", 0) != 0;
            } else {
                BlendRef b = blend_deref_index(nu, "bp", (size_t)i);
                if (!blend_ok(b)) {
                    sp->count--;
                    break;
                }
                float v[4] = { 0, 0, 0, 1 };
                blend_floats(b, "vec", v, 4);
                p->co = v3(v[0], v[1], v[2]);
                p->w = v[3];
                p->tilt = blend_float(b, "tilt|alfa", 0.0f);
                p->radius = blend_float(b, "radius", 1.0f);
                p->hide = blend_int(b, "hide", 0) != 0;
            }
        }
    }
    cu->revision++;
    ptrmap_set(&c->curve_map, cu_ref.p, ci);
    c->imp->curves++;
    return ci;
}

// Creates the Tlender object of a Blender object (in the import scene), with its data.
static void build_object(Ctx* c, int idx) {
    ObInfo* o = &c->obs[idx];
    BlendImport* imp = c->imp;
    BlendRef data = blend_deref(o->ob, "data");
    int type;
    switch (o->type) {
    case BOB_MESH: type = blend_is(data, "Mesh") ? OBJ_MESH : OBJ_EMPTY; break;
    case BOB_CAMERA: type = OBJ_CAMERA; break;
    case BOB_LAMP: type = OBJ_LIGHT; break;
    case BOB_EMPTY: type = OBJ_EMPTY; break;
    case BOB_CURVES_LEGACY: type = blend_is(data, "Curve") ? OBJ_CURVE : OBJ_EMPTY; break;
    case BOB_ARMATURE: type = c->opt.armatures && blend_is(data, "bArmature") ? OBJ_ARMATURE : OBJ_EMPTY; break;
    case BOB_CURVES: type = OBJ_EMPTY; break; // hair: made a hair object once its surface exists (bi_hair_and_particles)
    case BOB_LATTICE: type = blend_is(data, "Lattice") ? OBJ_MESH : OBJ_EMPTY; break; // the cage as a mesh (lattice_object.h)
    default:
        type = OBJ_EMPTY;
        imp->converted_objects++;
        bi_note_type(imp->ignored_types, sizeof imp->ignored_types, object_type_name(o->type));
        break;
    }
    if (type == OBJ_EMPTY && (o->type == BOB_MESH || o->type == BOB_CURVES_LEGACY || (o->type == BOB_ARMATURE && c->opt.armatures))) {
        BlendRef lid = linked_placeholder(o->ob, "data"); // a library override: its data is in the library (#82)
        if (blend_ok(lid)) request_linked_data(c, idx, lid);
    }
    Object* t = scene_new_object(c->s, (ObjectType)type, NULL, v3(0, 0, 0));
    if (!t) return;
    int ti = c->s->object_count - 1;
    o->tl = ti;
    char name[TL_NAME_LEN];
    bi_id_name(o->ob, name, sizeof name);
    snprintf(t->name, sizeof t->name, "%s", name[0] ? name : "Object");
    int vis = blend_int(o->ob, "restrictflag|visibility_flag", 0);
    if (vis & OB_HIDE_VIEWPORT) o->hidden = true;
    t->hide_render = (vis & OB_HIDE_RENDER) != 0; // helpers out of the render (a rig's box, cutters)
    int dt = blend_int(o->ob, "dt", 5);
    t->display_type = dt == OB_DT_BOUNDBOX ? DISPLAY_BOUNDS : dt == OB_DT_WIRE ? DISPLAY_WIRE : DISPLAY_SOLID;
    t->visible = !o->hidden;
    t->hide = o->hidden;
    t->selected = o->selected && t->visible;
    object_local(o, &t->loc, &t->rot, &t->scale);
    float col[4] = { 1, 1, 1, 1 };
    read_vec(o->ob, "col|color", col, 4, col);
    if (!(col[0] == 1.0f && col[1] == 1.0f && col[2] == 1.0f)) memcpy(t->color, col, sizeof t->color);
    imp->objects++;
    switch (type) {
    case OBJ_MESH: {
        if (o->type == BOB_LATTICE) { // Lattice: pntsu / v / w control points in `def` (BPoint), typeu / v / w the interpolation
            int nu = blend_int(data, "pntsu", 2), nv = blend_int(data, "pntsv", 2), nw = blend_int(data, "pntsw", 2);
            int mi = nu >= 1 && nv >= 1 && nw >= 1 && nu <= LATTICE_MAX_POINTS && nv <= LATTICE_MAX_POINTS && nw <= LATTICE_MAX_POINTS
                         ? scene_alloc_mesh(c->s) : -1;
            t = &c->s->objects[ti];
            if (mi < 0) {
                t->type = OBJ_EMPTY;
                break;
            }
            Mesh* m = &c->s->meshes[mi];
            lattice_build_mesh(m, nu, nv, nw);
            // Blender's cage at rest starts at fu / fv / fw with du / dv / dw between points (a new lattice: 1 between
            // points; one resized in its properties: the unit cube). Ours is always the unit cube: the points are
            // brought to it and the object takes the box (its centre and size), so nothing moves in the world.
            static const char* const first[3] = { "fu", "fv", "fw" };
            static const char* const step[3] = { "du", "dv", "dw" };
            int np[3] = { nu, nv, nw };
            vec3 centre = v3(0, 0, 0), size = v3(1, 1, 1);
            for (int a = 0; a < 3; a++) {
                float f0 = blend_float(data, first[a], np[a] > 1 ? -0.5f : 0.0f);
                float d0 = blend_float(data, step[a], np[a] > 1 ? 1.0f / (float)(np[a] - 1) : 0.0f);
                float len = np[a] > 1 ? d0 * (float)(np[a] - 1) : 1.0f;
                if (fabsf(len) < 1e-12f) len = 1.0f;
                v3_set(&centre, a, np[a] > 1 ? f0 + 0.5f * len : f0);
                v3_set(&size, a, len);
            }
            for (uint32_t k = 0; k < m->vert_count; k++) {
                BlendRef bp = blend_deref_index(data, "def", (size_t)k);
                float vec[4] = { 0, 0, 0, 1.0f };
                bool got = blend_ok(bp) && blend_floats(bp, "vec", vec, 4) >= 3;
                if (got) m->co[k] = v3((vec[0] - centre.x) / size.x, (vec[1] - centre.y) / size.y, (vec[2] - centre.z) / size.z);
            }
            mesh_update_positions(m);
            t->loc = mat4_mul_point(mat4_trs(t->loc, t->rot, t->scale), centre);
            t->scale = v3_mul(t->scale, size);
            m->refcount = 1;
            t->mesh = mi;
            int ty[3] = { blend_int(data, "typeu", 2), blend_int(data, "typev", 2), blend_int(data, "typew", 2) };
            for (int k = 0; k < 3; k++) ty[k] = ty[k] == 0 ? LATTICE_LINEAR : ty[k] == 2 ? LATTICE_BSPLINE : LATTICE_CARDINAL; // 3: Catmull-Rom
            t->lattice_u = (uint8_t)nu, t->lattice_v = (uint8_t)nv, t->lattice_w = (uint8_t)nw;
            t->lattice_interp = (uint8_t)(ty[0] | (ty[1] << 2) | (ty[2] << 4));
            break;
        }
        double p0 = prof_now();
        int mi = import_mesh(c, data, o->ob);
        double p1 = prof_now();
        t = &c->s->objects[ti];
        if (mi >= 0) {
            t->mesh = mi;
            c->s->meshes[mi].refcount++;
        }
        object_materials(c, o, data, t, ti);
        g_prof_acc[0] += p1 - p0, g_prof_acc[2] += prof_now() - p1;
        break;
    }
    case OBJ_CURVE: {
        int ci = import_curve(c, data);
        t = &c->s->objects[ti];
        if (ci >= 0) {
            t->curve = ci;
            c->s->curves[ci].refcount++;
        } else {
            t->type = OBJ_EMPTY;
        }
        object_materials(c, o, data, t, ti);
        break;
    }
    case OBJ_CAMERA: import_camera(c, data, t, ti); break;
    case OBJ_LIGHT: import_light(c, data, t, ti); break;
    case OBJ_ARMATURE: {
        int ai = bi_armature(c, o, data);
        t = &c->s->objects[ti];
        if (ai >= 0) {
            t->armature = ai;
            c->s->armatures[ai].refcount++;
        } else {
            t->type = OBJ_EMPTY;
        }
        break;
    }
    case OBJ_EMPTY:
        if (o->type == BOB_CURVES) { // the hair's materials (its slots)
            object_materials(c, o, data, t, ti);
            break;
        }
        // fall through
    default:
        t->empty_size = blend_float(o->ob, "empty_drawsize", 1.0f);
        imp->empties++;
        if (o->type == BOB_EMPTY && blend_ptr(o->ob, "dup_group|instance_collection", 0) &&
            !(blend_int(o->ob, "transflag", 0) & OB_DUPLICOLLECTION))
            imp->instanced_collections++; // a collection pointer without the instancing on: left as it is
        break;
    }
    t = &c->s->objects[ti];
    if ((o->type == BOB_EMPTY && t->type == OBJ_EMPTY) || t->type == OBJ_CAMERA) bi_object_refs(c, o->ob, data, t); // image empties, backgrounds
}

// Parents (after every object exists): object or bone parent with Blender's parent inverse.
static void link_parents(Ctx* c) {
    for (int i = 0; i < c->ob_count; i++) {
        ObInfo* o = &c->obs[i];
        if (o->tl < 0 || o->parent < 0 || c->obs[o->parent].tl < 0) continue;
        Object* t = &c->s->objects[o->tl];
        const Object* p = &c->s->objects[c->obs[o->parent].tl];
        t->parent = c->obs[o->parent].tl;
        float inv[16];
        static const float ident[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        read_vec(o->ob, "parentinv", inv, 16, ident);
        memcpy(t->parent_inv.m, inv, sizeof inv);
        int partype = blend_int(o->ob, "partype", PAR_OBJECT) & 0xff;
        if (partype == PAR_BONE && p->type == OBJ_ARMATURE) {
            t->parent_type = PARENT_BONE;
            blend_str(o->ob, "parsubstr", t->parent_bone, sizeof t->parent_bone);
            float ht = blend_float(o->ob, "parent_bone_head_tail_factor", 1.0f);
            if (ht != 1.0f) c->imp->non_object_parents++; // 5.3: attached along the bone, Tlender uses the tail
        } else if (partype == PAR_SKEL && p->type == OBJ_ARMATURE && t->type == OBJ_MESH) {
            // Blender's old "Armature" parent: an object parent that also deforms (a virtual Armature modifier)
            t->deform_modifier = true;
            t->deform_armature = c->obs[o->parent].tl;
        } else if (partype != PAR_OBJECT && partype != PAR_SKEL) {
            c->imp->non_object_parents++; // vertex parents, bones of objects that are not armatures here
        }
    }
}

// ---------------------------------------------------------------------------
// Merge into the target scene (io_scene_merge), with the importer-side data following the slots
// ---------------------------------------------------------------------------

static bool merge_scene(Scene* dst, Scene* tmp, BlendImport* imp) {
    IoMergeMap map;
    if (!io_scene_merge(dst, tmp, &map)) return false;
    for (int i = 0; i < imp->material_count; i++)
        if (imp->materials[i].tl_material >= 0) imp->materials[i].tl_material = map.material_of[imp->materials[i].tl_material];
    for (int i = 0; i < imp->mesh_extra_count; i++)
        if (imp->mesh_extra[i].mesh >= 0) imp->mesh_extra[i].mesh = map.mesh_of[imp->mesh_extra[i].mesh];
    free(map.mesh_of);
    free(map.material_of);
    return true;
}

static void ctx_free(Ctx* c) {
    free(c->obs);
    bi_free_tree(&c->world_tree);
    lobj_free(c);
    ptrmap_free(&c->ob_map);
    ptrmap_free(&c->mesh_map);
    ptrmap_free(&c->data_props);
    ptrmap_free(&c->curve_map);
    ptrmap_free(&c->mat_map);
    ptrmap_free(&c->arm_map);
    ptrmap_free(&c->act_map);
    ptrmap_free(&c->img_map);
    ptrmap_free(&c->coll_map);
    free(c->colls);
    free(c->coll_parent);
    free(c->coll_orphan);
    free(c->coll_layer);
    free(c->coll_links);
    for (int i = 0; i < c->lib_count; i++)
        if (c->libs[i].state == 1) blend_close(&c->libs[i].f);
    free(c->libs);
    bi_name_lists_free(c);
    ptrmap_free(&c->pf_map);
    free(c->pf_path);
    free(c->pf_ok);
    free(c->coll_tl);
    free(c->img_paths);
}

static void import_markers(Ctx* c, BlendRef sce) {
    Scene* s = c->s;
    for (BlendRef m = blend_list_first(sce, "markers"); blend_ok(m); m = blend_list_next(m)) {
        if (s->marker_count >= s->marker_cap) {
            int nc = s->marker_cap ? s->marker_cap * 2 : 8;
            TimeMarker* nm = realloc(s->markers, sizeof *nm * (size_t)nc);
            if (!nm) return;
            s->markers = nm;
            s->marker_cap = nc;
        }
        TimeMarker* tm = &s->markers[s->marker_count++];
        memset(tm, 0, sizeof *tm);
        blend_str(m, "name", tm->name, sizeof tm->name);
        tm->frame = blend_int(m, "frame", 1);
        tm->select = (blend_int(m, "flag", 0) & 1) != 0; // SELECT
        const uint8_t* cam = blend_deref(m, "camera").p; // Bind Camera to Markers: the object, by its name here
        for (int i = 0; cam && i < c->ob_count; i++)
            if (c->obs[i].ob.p == cam && c->obs[i].tl >= 0 && c->obs[i].tl < s->object_count &&
                s->objects[c->obs[i].tl].type == OBJ_CAMERA)
                snprintf(tm->camera, sizeof tm->camera, "%s", s->objects[c->obs[i].tl].name);
        if (!cam) { // a camera linked from a library: its name (the linked object comes with it, marker_cameras)
            BlendRef lid = linked_placeholder(m, "camera");
            char full[BLEND_NAME_LEN + 2] = "";
            if (blend_ok(lid)) blend_str(lid, "name", full, sizeof full);
            if (full[0] == 'O' && full[1] == 'B' && full[2]) snprintf(tm->camera, sizeof tm->camera, "%s", full + 2);
        }
        if (tm->camera[0]) c->imp->camera_markers++;
        else if (blend_ptr(m, "camera", 0)) bi_lost(c->imp, "marker", tm->name, "a câmera ligada ao marcador não foi lida");
        c->imp->markers++;
    }
}

// The cameras the markers are bound to (Bind Camera to Markers) come in even when the scene's collections don't have
// them (a camera of another scene, of no collection): hidden in the viewport, as Blender's depsgraph still evaluates and
// renders through them. A linked camera is read from its library (sugestão #82's linked objects).
static void marker_cameras(Ctx* c, BlendRef sce) {
    for (BlendRef m = blend_list_first(sce, "markers"); blend_ok(m); m = blend_list_next(m)) {
        BlendRef cam = blend_deref(m, "camera");
        if (blend_is(cam, "Object")) {
            if (ptrmap_get(&c->ob_map, cam.p) < 0) add_ob(c, cam, false);
            continue;
        }
        BlendRef lid = linked_placeholder(m, "camera");
        if (!blend_ok(lid)) continue;
        LinkObjReq tmp;
        memset(&tmp, 0, sizeof tmp);
        if (!lobj_from_placeholder(&tmp, lid)) continue;
        bool known = false;
        for (int i = 0; i < c->lobj_count && !known; i++)
            known = c->lobj[i].ob < 0 && !strcmp(c->lobj[i].name, tmp.name) && !strcmp(c->lobj[i].lib, tmp.lib);
        if (known) continue;
        LinkObjReq* r = lobj_push(c);
        if (!r) return;
        *r = tmp;
        r->ob = -1;
        r->deform_ob = -1;
    }
}

// --- Links: collections an empty instances from another .blend (Blender's Link) --------------------------------------

typedef struct LinkReq {
    int ob;                       // the instancing empty (ObInfo index, then the scene's object index)
    char lib[1024];               // the library's path as stored ("//props/chair.blend")
    char coll[BLEND_NAME_LEN];    // the collection's name in it
} LinkReq;

// The ID a pointer member points at when it is a placeholder of a linked one (block "ID": the name and the library, no
// data: too short for the member's own type, which blend_deref wants), typed as ID; a null ref otherwise.
static BlendRef linked_placeholder(BlendRef owner, const char* member) {
    uint64_t old = blend_ptr(owner, member, 0);
    size_t off = 0;
    const BlendBlock* b = old ? blend_block_at(owner.f, old, &off) : NULL;
    if (!b || off != 0 || b->code != BLEND_CODE('I', 'D', 0, 0)) return blend_null();
    return blend_ref_block(owner.f, b, 0);
}

static bool find_library(const char* stored, const char* main_dir, const char* lib_dir, char* out, size_t cap);
static void note_missing_library(BlendImport* out, const char* lib);

BlendRef bi_linked_id(Ctx* c, const BlendFile* f, uint64_t addr, uint32_t code, int* lib) {
    *lib = -1;
    size_t off = 0;
    const BlendBlock* b = addr ? blend_block_at(f, addr, &off) : NULL;
    if (!b || off != 0 || b->code != BLEND_CODE('I', 'D', 0, 0)) return blend_null();
    BlendRef lid = blend_ref_block(f, b, 0);
    char full[BLEND_NAME_LEN + 2], stored[1024];
    blend_str(lid, "name", full, sizeof full);
    blend_str(blend_deref(lid, "lib"), "filepath|name", stored, sizeof stored);
    if (!full[0] || !stored[0]) return blend_null();
    int k = -1;
    for (int i = 0; i < c->lib_count && k < 0; i++)
        if (!strcmp(c->libs[i].stored, stored)) k = i;
    if (k < 0) {
        BiLib* nl = realloc(c->libs, sizeof *nl * (size_t)(c->lib_count + 1));
        if (!nl) return blend_null();
        c->libs = nl;
        k = c->lib_count++;
        BiLib* L = &c->libs[k];
        memset(L, 0, sizeof *L);
        snprintf(L->stored, sizeof L->stored, "%s", stored);
        char path[1024], e[256];
        L->state = 2;
        if (find_library(stored, c->dir, c->opt.lib_dir, path, sizeof path) && blend_open(&L->f, path, e, sizeof e)) {
            L->state = 1;
            snprintf(L->dir, sizeof L->dir, "%s", path);
            char* slash = NULL;
            for (char* p = L->dir; *p; p++)
                if (*p == '/' || *p == '\\') slash = p;
            if (slash) *slash = '\0';
            else snprintf(L->dir, sizeof L->dir, ".");
        } else {
            note_missing_library(c->imp, stored);
        }
    }
    BiLib* L = &c->libs[k];
    if (L->state != 1) return blend_null();
    for (int i = 0; i < L->f.block_count; i++) {
        if (L->f.blocks[i].code != code) continue;
        BlendRef id = blend_ref_block(&L->f, &L->f.blocks[i], 0);
        char nm[BLEND_NAME_LEN + 2];
        blend_str(blend_member(id, "id"), "name", nm, sizeof nm);
        if (!strcmp(nm, full)) {
            *lib = k;
            return id;
        }
    }
    return blend_null();
}

void bi_lib_enter(Ctx* c, int lib, BiLibSave* save) {
    save->f = c->f;
    snprintf(save->dir, sizeof save->dir, "%s", c->dir);
    c->f = &c->libs[lib].f;
    snprintf(c->dir, sizeof c->dir, "%s", c->libs[lib].dir);
}

void bi_lib_leave(Ctx* c, const BiLibSave* save) {
    c->f = save->f;
    snprintf(c->dir, sizeof c->dir, "%s", save->dir);
}

static bool name_ieq(const char* a, const char* b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return *a == *b;
}

typedef struct LibSearch {
    const char* name;  // the file looked for
    char dir[1024];    // the folder being listed
    char found[1024];
    int budget, depth; // folders still to open, levels still to go down
} LibSearch;

static void lib_search_in(LibSearch* ls);

static void lib_file_cb(void* user, const char* name) {
    LibSearch* ls = user;
    if (!ls->found[0] && name_ieq(name, ls->name)) snprintf(ls->found, sizeof ls->found, "%s/%s", ls->dir, name);
}

static void lib_dir_cb(void* user, const char* name) {
    LibSearch* ls = user;
    if (ls->found[0] || ls->budget <= 0 || ls->depth <= 0) return;
    char back[1024];
    snprintf(back, sizeof back, "%s", ls->dir);
    snprintf(ls->dir, sizeof ls->dir, "%s/%s", back, name);
    ls->depth--;
    lib_search_in(ls);
    ls->depth++;
    snprintf(ls->dir, sizeof ls->dir, "%s", back);
}

static void lib_search_in(LibSearch* ls) {
    if (ls->budget-- <= 0) return;
    tl_list_dir(ls->dir, lib_file_cb, ls);
    if (!ls->found[0]) tl_list_subdirs(ls->dir, lib_dir_cb, ls);
}

// The library file of a link: its stored path ("//" = the .blend's folder), else a file of the same name under the
// "missing files" folder, the .blend's folder or the one above (Blender's Find Missing Files).
static bool find_library(const char* stored, const char* main_dir, const char* lib_dir, char* out, size_t cap) {
    char p[1024];
    if (stored[0] == '/' && stored[1] == '/') snprintf(p, sizeof p, "%s/%s", main_dir, stored + 2);
    else snprintf(p, sizeof p, "%s", stored);
    for (char* q = p; *q; q++)
        if (*q == '\\') *q = '/';
    FILE* fp = tl_fopen(p, "rb");
    if (fp) {
        fclose(fp);
        snprintf(out, cap, "%s", p);
        return true;
    }
    const char* base = strrchr(p, '/');
    base = base ? base + 1 : p;
    if (!base[0]) return false;
    char up[1024];
    snprintf(up, sizeof up, "%s", main_dir);
    char* cut = NULL;
    for (char* q = up; *q; q++)
        if (*q == '/' || *q == '\\') cut = q;
    if (cut) *cut = '\0';
    const char* roots[3] = { lib_dir, main_dir, cut ? up : NULL };
    const int depth[3] = { 6, 3, 3 };
    for (int k = 0; k < 3; k++) {
        if (!roots[k] || !roots[k][0]) continue;
        LibSearch ls;
        memset(&ls, 0, sizeof ls);
        ls.name = base;
        snprintf(ls.dir, sizeof ls.dir, "%s", roots[k]);
        ls.budget = 4000;
        ls.depth = depth[k];
        lib_search_in(&ls);
        if (ls.found[0]) {
            snprintf(out, cap, "%s", ls.found);
            return true;
        }
    }
    return false;
}

// After the import: each linked collection read from its library (once per library and name) and instanced by its
// empties. obj indices are the scene's.
static void import_links(Scene* s, const char* main_dir, const BlendImportOptions* opt, LinkReq* req, int n, BlendImport* out) {
    int* made = malloc(sizeof(int) * (size_t)(n > 0 ? n : 1)); // the collection made for request i (-1: none)
    if (!made) return;
    for (int i = 0; i < n; i++) {
        made[i] = -2; // not tried
        for (int j = 0; j < i && made[i] == -2; j++)
            if (!strcmp(req[j].lib, req[i].lib) && !strcmp(req[j].coll, req[i].coll)) made[i] = made[j];
        if (made[i] == -2) {
            made[i] = -1;
            char path[1024];
            if (!find_library(req[i].lib, main_dir, opt->lib_dir, path, sizeof path)) {
                out->missing_libraries++;
                const char* base = strrchr(req[i].lib, '/');
                const char* base2 = strrchr(req[i].lib, '\\');
                base = base2 > base ? base2 : base;
                base = base ? base + 1 : req[i].lib;
                if (!strstr(out->missing_libs, base)) {
                    size_t l = strlen(out->missing_libs);
                    snprintf(out->missing_libs + l, sizeof out->missing_libs - l, "%s%s", l ? ", " : "", base);
                }
            } else {
                BlendImportOptions o2 = *opt;
                o2.append = true;
                o2.select_imported = false;
                o2.scene_settings = false;
                o2.only_collection = req[i].coll;
                o2.link_depth = opt->link_depth + 1;
                int before = s->colls.count;
                BlendImport sub;
                char e2[256];
                if (blend_import_file(s, path, &o2, &sub, e2, sizeof e2)) {
                    if (s->colls.count > before) made[i] = before; // its first new collection is the one walked
                    out->objects += sub.objects, out->meshes += sub.meshes, out->triangles += sub.triangles;
                    out->materials_created += sub.materials_created, out->images += sub.images;
                    out->linked_collections += sub.linked_collections, out->missing_libraries += sub.missing_libraries;
                    blend_import_free(&sub);
                }
            }
            if (made[i] >= 0) out->linked_collections++;
        }
        int o = req[i].ob;
        if (made[i] >= 0 && o >= 0 && o < s->object_count) {
            s->objects[o].instance_type = OBJ_INSTANCE_COLLECTION;
            s->objects[o].instance_collection = made[i];
        }
    }
    free(made);
    scene_colls_update(s);
}

// The object an only_object import made of `name` (the in-scene one among those added from `from`), -1.
static int imported_object(const Scene* s, int from, const char* name) {
    size_t n = strlen(name);
    for (int i = from; i < s->object_count; i++) {
        const char* on = s->objects[i].name;
        if (strncmp(on, name, n) == 0 && (on[n] == '\0' || on[n] == '.') && s->objects[i].visible) return i;
    }
    for (int i = from; i < s->object_count; i++)
        if (strncmp(s->objects[i].name, name, strlen(name)) == 0) return i;
    return -1;
}

static void note_missing_library(BlendImport* out, const char* lib) {
    out->missing_libraries++;
    const char* base = strrchr(lib, '/');
    const char* base2 = strrchr(lib, '\\');
    base = base2 > base ? base2 : base;
    base = base ? base + 1 : lib;
    if (!strstr(out->missing_libs, base)) {
        size_t l = strlen(out->missing_libs);
        snprintf(out->missing_libs + l, sizeof out->missing_libs - l, "%s%s", l ? ", " : "", base);
    }
}

// After the import (sugestão #82): each linked object read from its library (it stays, in the Scene Collection), and
// each library override's data (its mesh, armature or curve with the materials) moved from the library's object to the
// local one, which keeps its own transform, parent, modifiers and animation; an armature takes the override's pose.
// The library's copies that only lent their data are removed. obj indices are the scene's.
static void import_linked_objects(Scene* s, const char* main_dir, const BlendImportOptions* opt, LinkObjReq* req, int n,
                                  BlendImport* out) {
    int first_new = s->object_count; // the copies to remove come after it
    bool* lent = NULL;
    int lent_cap = 0;
    for (int i = 0; i < n; i++) {
        char path[1024];
        if (!find_library(req[i].lib, main_dir, opt->lib_dir, path, sizeof path)) {
            note_missing_library(out, req[i].lib);
            if (req[i].ob < 0) out->linked_objects++;
            continue;
        }
        BlendImportOptions o2 = *opt;
        o2.append = true;
        o2.select_imported = false;
        o2.scene_settings = false;
        o2.only_collection = NULL;
        o2.only_object = req[i].name;
        o2.link_depth = opt->link_depth + 1;
        int before = s->object_count;
        BlendImport sub;
        char e2[256];
        if (!blend_import_file(s, path, &o2, &sub, e2, sizeof e2)) {
            if (req[i].ob < 0) out->linked_objects++;
            continue;
        }
        out->meshes += sub.meshes, out->triangles += sub.triangles, out->materials_created += sub.materials_created;
        out->images += sub.images, out->missing_libraries += sub.missing_libraries;
        blend_import_free(&sub);
        int src = imported_object(s, before, req[i].name);
        if (req[i].ob < 0) { // a linked object: it stays as read
            if (src >= 0) out->objects++, out->linked_object_count++;
            continue;
        }
        // the override: every object this read made is a copy to remove, the data moves to the local object
        if (s->object_count > lent_cap) {
            int cap = s->object_count + 16;
            bool* nl = realloc(lent, sizeof *nl * (size_t)cap);
            if (!nl) continue;
            memset(nl + lent_cap, 0, sizeof *nl * (size_t)(cap - lent_cap));
            lent = nl;
            lent_cap = cap;
        }
        for (int k = before; k < s->object_count; k++) lent[k] = true;
        int dst = req[i].ob;
        if (src < 0 || dst < 0 || dst >= before) continue;
        Object* d = &s->objects[dst];
        Object* o = &s->objects[src];
        d->type = o->type;
        d->mesh = o->mesh, o->mesh = -1;
        d->armature = o->armature, o->armature = -1;
        d->curve = o->curve, o->curve = -1;
        o->type = OBJ_EMPTY;
        d->slot_count = o->slot_count;
        d->active_slot = o->active_slot;
        memcpy(d->mat_slots, o->mat_slots, sizeof d->mat_slots);
        if (o->deform_modifier || o->deform_armature >= 0) { // the override's mesh follows the override's rig
            int rig = req[i].deform_ob; // its Armature modifier's object (the rig need not be its parent: M6b)
            if (rig >= 0 && rig < s->object_count && s->objects[rig].type == OBJ_ARMATURE && d->deform_armature < 0)
                d->deform_armature = rig;
            if (d->deform_armature < 0 && d->parent >= 0 && d->parent < s->object_count &&
                s->objects[d->parent].type == OBJ_ARMATURE)
                d->deform_armature = d->parent;
            d->deform_modifier = d->deform_armature >= 0;
        }
        if (d->type == OBJ_ARMATURE && d->armature >= 0) {
            Armature* a = &s->armatures[d->armature];
            for (int b = 0; b < req[i].nbones; b++) {
                int bi = armature_find_bone(a, req[i].bone[b]);
                if (bi < 0) continue;
                const float* p = req[i].pose[b];
                a->bones[bi].loc = v3(p[0], p[1], p[2]);
                memcpy(a->bones[bi].quat, p + 3, sizeof a->bones[bi].quat);
                a->bones[bi].scale = v3(p[7], p[8], p[9]);
            }
            armature_update(a);
        }
        out->linked_override_count++;
    }
    // the library's copies that lent their data: gone (their meshes moved, a helper parent's mesh is freed)
    int nsel = 0;
    for (int k = first_new; k < s->object_count && lent; k++) nsel += k < lent_cap && lent[k];
    if (nsel) {
        bool* was = malloc(sizeof *was * (size_t)s->object_count);
        int* freed = malloc(sizeof *freed * (size_t)nsel);
        if (was && freed) {
            for (int k = 0; k < s->object_count; k++) {
                was[k] = s->objects[k].selected;
                s->objects[k].selected = k >= first_new && k < lent_cap && lent[k];
            }
            int active = s->active;
            int f = scene_delete_selected(s, freed, nsel);
            for (int k = 0; k < f; k++) mesh_free(&s->meshes[freed[k]]);
            for (int k = 0; k < s->object_count && k < first_new; k++) s->objects[k].selected = was[k];
            s->active = active < first_new ? active : -1;
        }
        free(was);
        free(freed);
    }
    free(lent);
    scene_colls_update(s);
}

bool blend_import_file(Scene* s, const char* path, const BlendImportOptions* opt_in, BlendImport* out, char* err,
                       size_t err_cap) {
    memset(out, 0, sizeof *out);
    out->scene_camera = -1;
    if (err && err_cap) err[0] = '\0';
    BlendImportOptions opt;
    if (opt_in) opt = *opt_in;
    else blend_import_options_default(&opt);
    double t0 = tl_time_seconds();
    prof_mark(NULL);
    BlendFile f;
    if (!blend_open(&f, path, err, err_cap)) return false;
    prof_mark("ler e descomprimir");
    task_step(0.2f); // read and decompressed
    if (task_cancelled()) { // M6d: nothing made yet
        blend_close(&f);
        set_err(err, err_cap, "%s", TR("Importação cancelada."));
        return false;
    }
    out->t_read = tl_time_seconds() - t0;
    out->version = f.version;
    out->subversion = f.subversion;
    out->compressed = f.compressed;
    if (f.version < BLEND_LEGACY_MIN) {
        blend_close(&f);
        set_err(err, err_cap, "%s", TR("Arquivos do Blender anteriores ao 2.70 não são suportados."));
        return false;
    }

    Ctx c;
    memset(&c, 0, sizeof c);
    c.f = &f;
    c.imp = out;
    c.opt = opt;
    c.path = path;
    c.legacy = f.version < 280;
    snprintf(c.dir, sizeof c.dir, "%s", path);
    char* slash = NULL;
    for (char* p = c.dir; *p; p++)
        if (*p == '/' || *p == '\\') slash = p;
    if (slash) *slash = '\0';
    else snprintf(c.dir, sizeof c.dir, ".");
    BlendRef sce = find_scene(&f, opt.scene_index, &c.view_layer);
    if (!blend_ok(sce)) {
        blend_close(&f);
        set_err(err, err_cap, "%s", TR("O arquivo não tem nenhuma cena."));
        return false;
    }
    // Camera cuts of the sequencer: an edit scene (no objects, Scene strips of another scene with their cameras) opens
    // the scene it films, its strips made shots; a scene's own strips of itself are its cuts too (bi_scene_cuts)
    BlendRef cut_edit = sce;
    if (opt.scene_index < 0 && !opt.only_collection && !opt.only_object) {
        BlendRef target;
        if (bi_edit_scene_target(&c, sce, &target)) {
            cut_edit = sce;
            sce = target;
            c.view_layer = blend_list_first(sce, "view_layers");
        }
    }
    c.scene = sce;
    bi_id_name(sce, out->scene_name, sizeof out->scene_name);
    Scene tmp;
    scene_init_empty(&tmp);
    c.s = &tmp;
    double t1 = tl_time_seconds();
    import_render(&c, sce);
    bi_import_texts(&c); // Text datablocks (Rigify's rig_ui.py), kept for the exporter
    if (!opt.only_collection && !opt.only_object) {
        bi_compositing(&c, sce);
        bi_sequencer(&c, sce); // the sound strips (blend_import_seq.c)
        bi_movie_clips(&c);    // the movie clips and their tracking (blend_import_clip.c)
    }

    if (opt.only_object) { // a linked object or an override's data: that object alone (its parents come as helpers)
        BlendRef master = blend_deref(sce, "master_collection");
        if (!blend_ok(master)) master = blend_member(sce, "master_collection");
        register_master_only(&c, master);
        if (c.legacy && !c.coll_count) coll_push(&c, sce, -1, false, -1); // 2.7x: the scene stands for the master
        for (int b = 0; b < f.block_count; b++) {
            if (f.blocks[b].code != BLEND_CODE('O', 'B', 0, 0)) continue;
            BlendRef ob = blend_ref_block(&f, &f.blocks[b], 0);
            char nm[BLEND_NAME_LEN];
            bi_id_name(ob, nm, sizeof nm);
            if (strcmp(nm, opt.only_object) != 0 || !blend_is(ob, "Object")) continue;
            int i = add_ob(&c, ob, true);
            c.obs[i].in_scene = true;
            c.obs[i].hidden = false;
            if (c.coll_link_count == c.coll_link_cap) {
                c.coll_link_cap = c.coll_link_cap ? c.coll_link_cap * 2 : 16;
                c.coll_links = realloc(c.coll_links, sizeof *c.coll_links * (size_t)c.coll_link_cap);
                if (!c.coll_links) abort();
            }
            c.coll_links[c.coll_link_count][0] = i;
            c.coll_links[c.coll_link_count++][1] = 0; // in the Scene Collection
            break;
        }
    } else if (opt.only_collection) { // a link's library: only the collection linked, excluded (shown by its instances)
        BlendRef master = blend_deref(sce, "master_collection");
        if (!blend_ok(master)) master = blend_member(sce, "master_collection");
        register_master_only(&c, master);
        if (c.legacy && !c.coll_count) coll_push(&c, sce, -1, false, -1);
        for (int b = 0; b < f.block_count; b++) {
            if (f.blocks[b].code != BLEND_CODE('G', 'R', 0, 0)) continue;
            BlendRef gr = blend_ref_block(&f, &f.blocks[b], 0);
            char nm[BLEND_NAME_LEN];
            bi_id_name(gr, nm, sizeof nm);
            if (strcmp(nm, opt.only_collection) == 0) {
                walk_collection(&c, gr, 0, true, 0);
                break;
            }
        }
    } else if (c.legacy) { // 2.7x: the scene's bases and layers
        walk_legacy_scene(&c, sce);
    } else { // Objects of the scene: the master collection and its children (2.8+)
        BlendRef master = blend_deref(sce, "master_collection");
        if (!blend_ok(master)) master = blend_member(sce, "master_collection");
        walk_collection(&c, master, -1, false, 0);
    }
    // Collections the empties instance that are not in the scene's tree: imported as excluded collections (their objects
    // show only through the instances), nested instances too; a linked one (only its name and library here): read from
    // its library at the end (import_links)
    LinkReq* links = NULL;
    int nlinks = 0, links_cap = 0;
    for (int i = 0; i < c.ob_count; i++) {
        if (c.obs[i].type != BOB_EMPTY || !(blend_int(c.obs[i].ob, "transflag", 0) & OB_DUPLICOLLECTION)) continue;
        BlendRef ic = blend_deref(c.obs[i].ob, "dup_group|instance_collection");
        BlendRef lid = blend_ok(ic) ? blend_null() : linked_placeholder(c.obs[i].ob, "dup_group|instance_collection");
        if (blend_ok(lid)) {
            if (nlinks == links_cap) {
                links_cap = links_cap ? links_cap * 2 : 16;
                LinkReq* nl = realloc(links, sizeof *links * (size_t)links_cap);
                if (!nl) break;
                links = nl;
            }
            LinkReq* L = &links[nlinks];
            memset(L, 0, sizeof *L);
            L->ob = i;
            char full[BLEND_NAME_LEN + 2];
            blend_str(lid, "name", full, sizeof full); // "GRCadeira"
            snprintf(L->coll, sizeof L->coll, "%s", full[0] && full[1] ? full + 2 : full);
            blend_str(blend_deref(lid, "lib"), "filepath|name", L->lib, sizeof L->lib);
            if (L->coll[0] && L->lib[0]) nlinks++;
        } else if (blend_is(ic, "Collection|Group")) { // Group: the 2.7x name
            walk_collection(&c, ic, 0, true, 0);
        }
    }
    if (c.legacy && !opt.only_collection && !opt.only_object) {
        // 2.7x groups no empty instances: excluded collections too (Blender 2.80 keeps them outside the scene)
        for (int b = 0; b < f.block_count; b++) {
            if (f.blocks[b].code != BLEND_CODE('G', 'R', 0, 0)) continue;
            BlendRef gr = blend_ref_block(&f, &f.blocks[b], 0);
            if (!blend_is(gr, "Collection|Group") || blend_ptr(blend_member(gr, "id"), "lib", 0)) continue;
            if (ptrmap_get(&c.coll_map, gr.p) < 0) walk_collection(&c, gr, 0, true, 0);
            out->legacy_groups++;
        }
    }
    bi_walk_linking_collections(&c); // collections only light linking uses (Blender's are not in the scene's tree)
    // View layer: hidden (eye), selection, active object; the objects of excluded collections are hidden by them
    // (collection.h)
    const uint8_t* active_ob = NULL;
    if (blend_ok(c.view_layer)) {
        for (BlendRef b = blend_list_first(c.view_layer, "object_bases"); blend_ok(b); b = blend_list_next(b)) {
            int i = ptrmap_get(&c.ob_map, blend_deref(b, "object").p);
            if (i < 0) continue;
            int flag = blend_int(b, "flag", 0);
            if (flag & BASE_HIDDEN) c.obs[i].hidden = true;
            c.obs[i].selected = (flag & BASE_SELECTED) != 0;
        }
        active_ob = blend_deref(blend_deref(c.view_layer, "basact"), "object").p;
    } else if (c.legacy) {
        active_ob = blend_deref(blend_deref(sce, "basact"), "object").p;
    }

    // Custom bone shapes: their objects come too (hidden when nothing shows them: Rigify keeps its widgets in an
    // excluded collection)
    for (int i = 0; i < c.ob_count; i++) {
        if (c.obs[i].type != BOB_ARMATURE) continue;
        BlendRef pose = blend_deref(c.obs[i].ob, "pose");
        for (BlendRef pc = blend_list_first(pose, "chanbase"); blend_ok(pc); pc = blend_list_next(pc)) {
            BlendRef cust = blend_deref(pc, "custom");
            if (blend_is(cust, "Object")) add_ob(&c, cust, false);
        }
    }

    if (opt.animation && !opt.only_collection && !opt.only_object) { // cameras of the cuts (markers, Scene strips)
        marker_cameras(&c, sce);
        bi_scene_cuts(&c, cut_edit, sce, true);
    }
    // Import order: scene order, the scene camera before the other cameras (Tlender renders through the active camera,
    // else the first one)
    const uint8_t* scene_cam = blend_deref(sce, "camera").p;
    int* order = bi_calloc((size_t)c.ob_count + 1, sizeof(int));
    int no = 0, first_cam = -1;
    for (int i = 0; i < c.ob_count; i++) {
        if (c.obs[i].type == BOB_CAMERA && first_cam < 0) first_cam = no;
        order[no++] = i;
    }
    if (first_cam >= 0)
        for (int k = first_cam; k < no; k++) {
            if (c.obs[order[k]].ob.p != scene_cam) continue;
            int v = order[k];
            memmove(order + first_cam + 1, order + first_cam, sizeof(int) * (size_t)(k - first_cam));
            order[first_cam] = v;
            break;
        }
    if (!opt.only_collection && !opt.only_object) bi_images_prefetch(&c); // A8
    prof_mark("cena, render, objetos");
    bool* helper = bi_calloc((size_t)c.ob_count + 1, sizeof(bool));
    bi_spline_helpers(&c, helper);
    bool cancelled = false;
    for (int k = 0; k < no && !cancelled; k++)
        if (!helper[order[k]]) {
            build_object(&c, order[k]); // meshes, materials and armatures as their objects need them
            task_step(0.2f + 0.6f * (float)(k + 1) / (float)no);
            cancelled = task_cancelled(); // M6d: the cancel button between objects
        }
    free(helper);
    free(order);
    if (cancelled) { // the import scene goes away whole: the target was never touched
        free(links);
        blend_close(&f);
        ctx_free(&c);
        scene_clear(&tmp);
        blend_import_free(out);
        set_err(err, err_cap, "%s", TR("Importação cancelada."));
        return false;
    }
    for (int i = 0; scene_cam && i < c.ob_count; i++) // the scene camera (Scene.camera) is the Tlender scene's (#166)
        if (c.obs[i].ob.p == scene_cam && c.obs[i].tl >= 0 && c.obs[i].tl < c.s->object_count &&
            c.s->objects[c.obs[i].tl].type == OBJ_CAMERA) {
            scene_set_camera(c.s, c.obs[i].tl);
            break;
        }
    if (g_prof > 0) {
        printf("  [blend]   malhas (conversão)          %8.3f s\n  [blend]   malhas (mesh_rebuild)       %8.3f s\n"
               "  [blend]   (arquivos das imagens)      %8.3f s\n"
               "  [blend]   materiais dos objetos       %8.3f s\n", g_prof_acc[0] - g_prof_acc[1], g_prof_acc[1], bi_prof_images, g_prof_acc[2]);
        printf("  [blend]   (empacotadas: %d em %.3f s; imagens: %d)\n", bi_prof_counts[0], bi_prof_packed, c.img_count);
        bi_prof_images = bi_prof_packed = 0.0;
        bi_prof_counts[0] = 0;
        static const char* const part[] = { "posições", "faces", "material/suave", "UV", "pesos/cores/rebuild", "seams e resto",
                                            "(grupos de vértices)" };
        for (int k = 0; k < 7; k++) printf("  [blend]     %-22s %8.3f s\n", part[k], g_prof_acc[3 + k]);
        memset(g_prof_acc, 0, sizeof g_prof_acc);
    }
    prof_mark("montar objetos e dados");
    link_parents(&c);
    build_collections(&c); // the tree, the links, the instancing empties
    if (!opt.only_collection && !opt.only_object) bi_view_layers(&c, c.scene); // the view layers (render_layers.h)
    bi_lighting(&c); // light groups, light and shadow linking (blend_import_light.c)
    bi_hair_and_particles(&c); // Curves hair, legacy hair and emitter particle systems (blend_import_hair.c)
    prof_mark("pais, coleções, luz, hair"); 
    // Materials nobody uses but kept in the file (a fake user: a material library)
    if (opt.materials)
        for (int i = 0; i < f.block_count; i++) {
            if (f.blocks[i].code != BLEND_CODE('M', 'A', 0, 0)) continue;
            BlendRef ma = blend_ref_block(&f, &f.blocks[i], 0);
            if ((blend_int(blend_member(ma, "id"), "flag", 0) & (1 << 9)) && !blend_ptr(ma, "gp_style", 0)) bi_material(&c, ma); // LIB_FAKEUSER
        }
    bi_rig_and_animation(&c);
    bi_rigid(&c); // the Rigid Body World, its bodies and constraints
    prof_mark("rig e animação");
    task_step(0.9f);
    if (task_cancelled()) { // the last point before the target changes
        free(links);
        blend_close(&f);
        ctx_free(&c);
        scene_clear(&tmp);
        blend_import_free(out);
        set_err(err, err_cap, "%s", TR("Importação cancelada."));
        return false;
    }
    if (opt.animation) import_markers(&c, sce);
    if (opt.animation && !opt.only_collection && !opt.only_object) bi_scene_cuts(&c, cut_edit, sce, false);
    int new_active = -1;
    for (int i = 0; i < c.ob_count; i++) {
        if (c.obs[i].tl < 0) continue;
        if (c.obs[i].ob.p == active_ob) new_active = c.obs[i].tl;
        if (c.obs[i].ob.p == scene_cam) out->scene_camera = c.obs[i].tl;
    }
    // Drop meshes and armatures no object took (should not happen: shared data has one slot)
    for (int i = 0; i < tmp.mesh_cap; i++)
        if (tmp.meshes[i].used && tmp.meshes[i].refcount <= 0) mesh_free(&tmp.meshes[i]);
    for (int i = 0; i < nlinks; i++) links[i].ob = c.obs[links[i].ob].tl; // the import scene's object (-1: none made)
    // the linked objects and the overrides' data (#82): the import scene's object, kept past the context
    for (int i = 0; i < c.lobj_count; i++) {
        if (c.lobj[i].ob >= 0) c.lobj[i].ob = c.obs[c.lobj[i].ob].tl;
        int d = c.lobj[i].deform_key ? ptrmap_get(&c.ob_map, c.lobj[i].deform_key) : -1;
        c.lobj[i].deform_ob = d >= 0 ? c.obs[d].tl : -1;
        c.lobj[i].deform_key = NULL;
    }
    LinkObjReq* lobj = c.lobj;
    int nlobj = c.lobj_count;
    c.lobj = NULL;
    c.lobj_count = c.lobj_cap = 0;
    blend_close(&f);
    ctx_free(&c);

    // Into the target
    bool replace = !opt.append;
    float frame = (float)(replace ? out->frame_current : s->frame_current);
    if (replace) {
        if (opt.scene_settings) {
            tmp.render = out->render;
            tmp.frame_start = out->frame_start;
            tmp.frame_end = out->frame_end;
            tmp.frame_current = out->frame_current < out->frame_start ? out->frame_start
                              : out->frame_current > out->frame_end ? out->frame_end : out->frame_current;
            tmp.fps = out->fps;
            tmp.use_preview = out->use_preview;
            tmp.preview_start = out->use_preview || out->preview_end > out->preview_start ? out->preview_start : tmp.frame_start;
            tmp.preview_end = out->use_preview || out->preview_end > out->preview_start ? out->preview_end : tmp.frame_end;
            frame = (float)tmp.frame_current;
        }
        tmp.lock_markers = out->lock_markers;
        scene_clear(s);
        *s = tmp;
        out->first_object = 0;
    } else {
        out->first_object = s->object_count;
        if (!merge_scene(s, &tmp, out)) { // nothing moved: s is as it was
            scene_clear(&tmp);
            blend_import_free(out);
            free(links);
            Ctx lc = { 0 };
            lc.lobj = lobj, lc.lobj_count = nlobj;
            lobj_free(&lc);
            set_err(err, err_cap, "%s", TR("Memória insuficiente."));
            return false;
        }
        scene_clear(&tmp);
    }
    if (nlinks) { // the linked collections, read from their libraries (in the scene now: its object indices)
        for (int i = 0; i < nlinks; i++)
            if (links[i].ob >= 0) links[i].ob += out->first_object;
        if (opt.link_depth < 4) import_links(s, c.dir, &opt, links, nlinks, out);
        else out->missing_libraries += nlinks;
    }
    free(links);
    if (nlobj) { // the linked objects and the overrides' data, from their libraries (#82)
        for (int i = 0; i < nlobj; i++)
            if (lobj[i].ob >= 0) lobj[i].ob += out->first_object;
        for (int i = 0; i < nlobj; i++)
            if (lobj[i].deform_ob >= 0) lobj[i].deform_ob += out->first_object;
        if (opt.link_depth < 4) import_linked_objects(s, c.dir, &opt, lobj, nlobj, out);
        else out->missing_libraries += nlobj;
        Ctx lc = { 0 };
        lc.lobj = lobj, lc.lobj_count = nlobj;
        lobj_free(&lc);
    }
    int first = out->first_object;
    if (out->scene_camera >= 0) out->scene_camera += first;
    if (new_active >= 0) new_active += first;
    for (int i = 0; i < out->camera_count; i++) out->camera_info[i].object += first;
    for (int i = 0; i < out->light_count; i++) out->light_info[i].object += first;
    for (int i = 0; i < out->object_extra_count; i++) out->object_extra[i].object += first;
    if (opt.select_imported) {
        if (!replace)
            for (int i = 0; i < first; i++) s->objects[i].selected = false;
        int root = -1;
        for (int i = first; i < s->object_count; i++) {
            s->objects[i].selected = s->objects[i].visible;
            if (root < 0 && s->objects[i].parent < 0 && s->objects[i].visible) root = i;
        }
        if (root < 0 && s->object_count > first) root = first;
        if (root >= 0) s->active = root;
    } else if (replace) {
        s->active = new_active;
        if (s->active >= 0 && s->objects[s->active].type == OBJ_CAMERA && s->active != out->scene_camera)
            s->active = out->scene_camera; // the active camera would override the scene camera when rendering
    } else {
        for (int i = first; i < s->object_count; i++) s->objects[i].selected = false;
    }
    blend_apply_materials(s, out);
    for (int i = first; i < s->object_count; i++)
        if (s->objects[i].layer_action[0] >= 0) out->keyed_objects++;
    rig_invalidate(s);
    anim_evaluate_scene(s, frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
    // the file's other scenes (scene_set.h), when it replaces the scene with the file's active one
    if (replace && opt.scene_index < 0 && !opt.only_collection && !opt.only_object && opt.link_depth == 0 && out->scene_name[0])
        import_other_scenes(s, path, &opt, out->scene_name);
    out->t_build = tl_time_seconds() - t1;
    prof_mark("juntar e avaliar");
    return true;
}

// ---------------------------------------------------------------------------
// Results
// ---------------------------------------------------------------------------

void blend_apply_materials(Scene* s, const BlendImport* imp) {
    for (int i = 0; i < imp->object_extra_count; i++) {
        const BlendObjectExtra* ex = &imp->object_extra[i];
        if (ex->object < 0 || ex->object >= s->object_count) continue;
        Object* o = &s->objects[ex->object];
        if (o->slot_count > 0) continue; // its materials show
        const float* col = NULL;
        for (int k = 0; k < ex->material_count && !col; k++) {
            int mi = ex->materials[k];
            if (mi < 0 || mi >= imp->material_count) continue;
            const BlendMaterial* m = &imp->materials[mi];
            col = m->principled.found ? m->principled.base_color : m->viewport_color;
        }
        // Blender's default object color is white; only a changed one says something about the object
        if (!col && !(ex->color[0] == 1.0f && ex->color[1] == 1.0f && ex->color[2] == 1.0f)) col = ex->color;
        if (col) memcpy(o->color, col, sizeof o->color);
    }
}

float blend_principled_scalar(const BlendPrincipled* p, BlendPrincipledInput input) {
    switch (input) {
    case BP_METALLIC: return p->metallic;
    case BP_ROUGHNESS: return p->roughness;
    case BP_IOR: return p->ior;
    case BP_ALPHA: return p->alpha;
    case BP_EMISSION_STRENGTH: return p->emission_strength;
    case BP_TRANSMISSION: return p->transmission_weight;
    case BP_COAT: return p->coat_weight;
    case BP_COAT_ROUGHNESS: return p->coat_roughness;
    case BP_SHEEN: return p->sheen_weight;
    case BP_SHEEN_ROUGHNESS: return p->sheen_roughness;
    case BP_SUBSURFACE: return p->subsurface_weight;
    case BP_SPECULAR: return p->specular_ior_level;
    default: return 0.0f;
    }
}

void blend_import_free(BlendImport* imp) {
    free(imp->lost);
    imp->lost = NULL;
    imp->lost_len = imp->lost_cap = 0;
    for (int i = 0; i < imp->material_count; i++) bi_free_tree(&imp->materials[i].tree);
    free(imp->materials);
    free(imp->camera_info);
    free(imp->light_info);
    for (int i = 0; i < imp->mesh_extra_count; i++) {
        BlendMeshExtra* ex = &imp->mesh_extra[i];
        free(ex->smooth);
        free(ex->material_index);
        if (ex->uvs)
            for (int k = 0; k < ex->uv_count; k++) free(ex->uvs[k]);
        free(ex->uvs);
        free(ex->uv_names);
    }
    free(imp->mesh_extra);
    for (int i = 0; i < imp->object_extra_count; i++) free(imp->object_extra[i].materials);
    free(imp->object_extra);
    memset(imp, 0, sizeof *imp);
    imp->scene_camera = -1;
}

void blend_import_report(const BlendImport* imp, char* out, size_t cap) {
    if (!cap) return;
    out[0] = '\0';
    size_t len = 0;
    struct { int n; const char* one; const char* many; } items[] = {
        { imp->legacy_layers, N_("%d camada do Blender 2.7x virou coleção"), N_("%d camadas do Blender 2.7x viraram coleções") },
        { imp->legacy_groups, N_("%d grupo do Blender 2.7x virou coleção"), N_("%d grupos do Blender 2.7x viraram coleções") },
        { imp->legacy_bi_materials, N_("%d material do Blender Internal virou Principled (aproximado)"),
          N_("%d materiais do Blender Internal viraram Principled (aproximados)") },
        { imp->legacy_bi_images, N_("%d textura de imagem do Blender Internal virou Image Texture"),
          N_("%d texturas de imagem do Blender Internal viraram Image Texture") },
        { imp->legacy_textures, N_("%d textura do Blender Internal descartada"), N_("%d texturas do Blender Internal descartadas") },
        { imp->legacy_lights, N_("%d lâmpada do Blender 2.7x convertida (Hemi ou Blender Internal)"),
          N_("%d lâmpadas do Blender 2.7x convertidas (Hemi ou Blender Internal)") },
        { imp->ignored_modifiers, N_("%d modificador ignorado"), N_("%d modificadores ignorados") },
        { imp->approx_modifiers, N_("%d modificador Armature aproximado"), N_("%d modificadores Armature aproximados") },
        { imp->approx_cameras, N_("%d câmera aproximada (Custom, ou fundo sem o clipe)"),
          N_("%d câmeras aproximadas (Custom, ou fundo sem o clipe)") },
        { imp->shots_from_strips, N_("%d strip de Cena virou shot (corte de câmera)"), N_("%d strips de Cena viraram shots (cortes de câmera)") },
        { imp->tracking_clips, N_("%d Movie Clip lido com o rastreamento e a câmera resolvida"),
          N_("%d Movie Clips lidos com o rastreamento e a câmera resolvida") },
        { imp->linked_objects, N_("%d objeto de outro arquivo (link) ignorado"), N_("%d objetos de outros arquivos (link) ignorados") },
        { imp->ignored_constraints, N_("%d restrição ignorada"), N_("%d restrições ignoradas") },
        { imp->approx_constraints, N_("%d restrição aproximada"), N_("%d restrições aproximadas") },
        { imp->converted_objects, N_("%d objeto de tipo não suportado virou vazio"),
          N_("%d objetos de tipo não suportado viraram vazios") },
        { imp->approx_curves, N_("%d ajuste de curva aproximado (perfil de chanfro ou nós NURBS personalizados)"),
          N_("%d ajustes de curva aproximados (perfis de chanfro ou nós NURBS personalizados)") },
        { imp->instanced_collections, N_("%d instância de coleção ignorada"), N_("%d instâncias de coleção ignoradas") },
        { imp->ignored_nodes, N_("%d node sem equivalente ignorado"), N_("%d nodes sem equivalente ignorados") },
        { imp->approx_nodes, N_("%d node aproximado"), N_("%d nodes aproximados") },
        { imp->geo_unsupported_nodes, N_("%d node de geometria sem equivalente (fora da árvore)"),
          N_("%d nodes de geometria sem equivalente (fora da árvore)") },
        { imp->node_groups, N_("%d grupo de nodes ignorado"), N_("%d grupos de nodes ignorados") },
        { imp->muted_nodes, N_("%d node mudo removido (as ligações passam por ele)"),
          N_("%d nodes mudos removidos (as ligações passam por eles)") },
        { imp->truncated_trees, N_("%d material com nodes demais (cortado)"), N_("%d materiais com nodes demais (cortados)") },
        { imp->missing_images, N_("%d imagem não encontrada"), N_("%d imagens não encontradas") },
        { imp->found_images, N_("%d imagem achada pelo nome perto do arquivo"), N_("%d imagens achadas pelo nome perto do arquivo") },
        { imp->extracted_images, N_("%d imagem empacotada extraída"), N_("%d imagens empacotadas extraídas") },
        { imp->packed_images, N_("%d imagem empacotada ignorada"), N_("%d imagens empacotadas ignoradas") },
        { imp->ignored_fcurves, N_("%d curva de animação ignorada"), N_("%d curvas de animação ignoradas") },
        { imp->resampled_curves, N_("%d rotação animada reamostrada"), N_("%d rotações animadas reamostradas") },
        { imp->ignored_fmodifiers, N_("%d modificador de curva ignorado"), N_("%d modificadores de curva ignorados") },
        { imp->approx_fmodifiers, N_("%d modificador de curva aproximado"), N_("%d modificadores de curva aproximados") },
        { imp->ignored_drivers, N_("%d driver ignorado"), N_("%d drivers ignorados") },
        { imp->approx_drivers, N_("%d driver aproximado"), N_("%d drivers aproximados") },
        { imp->bad_expressions, N_("%d expressão de driver não suportada"), N_("%d expressões de driver não suportadas") },
        { imp->ignored_nla, N_("%d faixa NLA ignorada"), N_("%d faixas NLA ignoradas") },
        { imp->ignored_props, N_("%d propriedade não numérica ignorada"), N_("%d propriedades não numéricas ignoradas") },
        { imp->ignored_shapes, N_("%d forma de osso que não é malha nem vazio ignorada"),
          N_("%d formas de osso que não são malha nem vazio ignoradas") },
        { imp->approx_bones, N_("%d osso com herança aproximada"), N_("%d ossos com herança aproximada") },
        { imp->non_object_parents, N_("%d parentesco aproximado"), N_("%d parentescos aproximados") },
        { imp->approx_shape_keys, N_("%d shape key com outra contagem de vértices (fica igual à Basis)"),
          N_("%d shape keys com outra contagem de vértices (ficam iguais à Basis)") },
        { imp->truncated_keys, N_("%d keyframe além do limite"), N_("%d keyframes além do limite") },
        { imp->ignored_hair, N_("%d hair sem malha de superfície ignorado"), N_("%d hairs sem malha de superfície ignorados") },
        { imp->approx_hair, N_("%d ajuste de hair aproximado"), N_("%d ajustes de hair aproximados") },
        { imp->ignored_particles, N_("%d sistema de partículas de tipo não suportado ignorado"),
          N_("%d sistemas de partículas de tipo não suportado ignorados") },
        { imp->approx_particles, N_("%d ajuste de partículas aproximado"), N_("%d ajustes de partículas aproximados") },
        { imp->linked_collections, N_("%d coleção lida da biblioteca (link)"), N_("%d coleções lidas das bibliotecas (link)") },
        { imp->linked_object_count, N_("%d objeto lido da biblioteca (link)"), N_("%d objetos lidos das bibliotecas (link)") },
        { imp->linked_materials, N_("%d material lido da biblioteca (link)"), N_("%d materiais lidos das bibliotecas (link)") },
        { imp->linked_actions, N_("%d action lida da biblioteca (link)"), N_("%d actions lidas das bibliotecas (link)") },
        { imp->linked_override_count, N_("%d override de biblioteca com os dados da biblioteca"), N_("%d overrides de biblioteca com os dados da biblioteca") },
    };
    for (size_t i = 0; i < sizeof items / sizeof items[0]; i++) {
        if (items[i].n <= 0 || len + 2 >= cap) continue;
        char item[160];
        snprintf(item, sizeof item, TR(items[i].n == 1 ? items[i].one : items[i].many), items[i].n);
        int w = snprintf(out + len, cap - len, "%s%s", len ? ", " : "", item);
        if (w < 0) break;
        len += (size_t)w;
        if (len >= cap) {
            out[cap - 1] = '\0';
            return;
        }
    }
    if (imp->missing_libraries > 0 && len + 2 < cap) { // the links whose file was not found: what to look for
        char what[700];
        snprintf(what, sizeof what, TR("Bibliotecas (link) não encontradas: %s. Escolha a pasta delas em Pasta das bibliotecas e importe de novo"),
                 imp->missing_libs[0] ? imp->missing_libs : "?");
        int w = snprintf(out + len, cap - len, "%s%s", len ? ". " : "", what);
        if (w > 0) len += (size_t)w;
        if (len >= cap) {
            out[cap - 1] = '\0';
            return;
        }
    }
    if (imp->ignored_types[0] && len + 2 < cap) {
        char what[600];
        snprintf(what, sizeof what, TR("Sem equivalente: %s"), imp->ignored_types);
        int w = snprintf(out + len, cap - len, "%s%s", len ? ". " : "", what);
        if (w > 0) len += (size_t)w;
        if (len >= cap) out[cap - 1] = '\0';
    }
}
