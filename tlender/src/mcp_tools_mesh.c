// The MCP tools that read and write meshes (MCP fase 1, F1; contracts in mcp_mesh.h, mcp_tool_util.h and
// notas-dev/mcp-modelagem-auditoria.md "Fase 1: contratos"): get_mesh create_mesh set_mesh_verts set_mesh_data. Main thread; CPU data only.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mcp_mesh.h"
#include "mcp_tool_util.h"
#include "modifier.h"
#include "scene.h"
#include "sculpt.h"
#include "shapekey.h"

// --- get_mesh ---------------------------------------------------------------------------------------------------------

static vec3 in_space(const mat4* xf, vec3 p) { return xf ? mat4_mul_point(*xf, p) : p; }

static void jw_xyz(JsonWriter* w, vec3 p) {
    mcp_jw_num(w, p.x);
    mcp_jw_num(w, p.y);
    mcp_jw_num(w, p.z);
}

static void jw_vec(JsonWriter* w, vec3 p) {
    jw_arr_begin(w);
    jw_xyz(w, p);
    jw_arr_end(w);
}

// A normal into another space: the inverse transpose of the matrix that takes the points there.
static vec3 normal_in_space(const mat4* to_local, vec3 n) {
    if (!to_local) return n;
    const float* m = to_local->m;
    return v3_norm(v3(m[0] * n.x + m[1] * n.y + m[2] * n.z, m[4] * n.x + m[5] * n.y + m[6] * n.z, m[8] * n.x + m[9] * n.y + m[10] * n.z));
}

static uint32_t vert_total(const Mesh* m) { return m->vert_count; }
static uint32_t edge_total(const Mesh* m) { return m->edge_count + m->loose_count; }

static const char* const k_wn_mode_ids[] = { "FACE_AREA", "CORNER_ANGLE", "FACE_AREA_WITH_ANGLE" }; // MeshWnMode
static const char* const k_strength_ids[] = { "WEAK", "MEDIUM", "STRONG" };                           // MeshFaceStrength

void mcp_jw_weighted_normal(JsonWriter* w, const Mesh* m) {
    jw_key(w, "weighted_normal");
    jw_obj_begin(w);
    jw_kbool(w, "on", m->wn.on);
    if (m->wn.on) {
        jw_kstr(w, "mode", k_wn_mode_ids[m->wn.mode <= MESH_WN_FACE_AREA_ANGLE ? m->wn.mode : 0]);
        jw_kint(w, "weight", m->wn.weight);
        jw_key(w, "thresh");
        mcp_jw_num(w, m->wn.thresh);
        jw_kbool(w, "keep_sharp", m->wn.keep_sharp);
        jw_kbool(w, "face_influence", m->wn.face_influence);
    }
    uint32_t strong = 0, weak = 0;
    for (uint32_t f = 0; m->fflag && f < m->face_count; f++) {
        strong += mesh_face_strength(m, f) == MESH_STRENGTH_STRONG;
        weak += mesh_face_strength(m, f) == MESH_STRENGTH_WEAK;
    }
    if (strong) jw_kint(w, "strong_faces", strong);
    if (weak) jw_kint(w, "weak_faces", weak);
    jw_obj_end(w);
}

// ev: the evaluated mesh (NULL: the base one). Of the evaluated mesh only its geometry: it has no stamp, no selection
// and no data of its own to write.
static void summary(JsonWriter* w, const Scene* s, int obj, int mi, const mat4* xf, const Mesh* ev) {
    const Mesh* m = ev ? ev : &s->meshes[mi];
    if (!ev) {
        jw_key(w, "mesh");
        jw_obj_begin(w);
        jw_kint(w, "index", mi);
        jw_kint(w, "users", m->refcount);
        jw_obj_end(w);
        mcp_jw_shared_with(w, s, mi, obj);
        jw_kint(w, "topo", m->topo_stamp);
    }
    jw_key(w, "total");
    jw_obj_begin(w);
    jw_kint(w, "v", vert_total(m));
    jw_kint(w, "e", edge_total(m));
    jw_kint(w, "f", m->face_count);
    jw_kint(w, "loops", m->loop_count);
    jw_obj_end(w);
    jw_kbool(w, "uv", mesh_has_uv(m));
    jw_kint(w, "smooth_faces", mesh_smooth_face_count(m));
    if (!ev) {
        uint32_t seams = 0, creased = 0;
        for (uint32_t e = 0; e < m->edge_count; e++) {
            seams += mesh_edge_seam(m, e);
            creased += mesh_edge_crease(m, e) > 0.0f;
        }
        jw_kint(w, "sharp_edges", mesh_sharp_count(m));
        jw_kint(w, "seams", seams);
        jw_kint(w, "creased", creased);
        if (m->auto_smooth) jw_kfloat(w, "auto_smooth_deg", floor(TL_RAD2DEG(m->auto_smooth_angle) * 100.0 + 0.5) / 100.0);
        jw_key(w, "selected");
        jw_obj_begin(w);
        jw_kint(w, "v", mesh_selected_vert_count(m));
        jw_kint(w, "e", mesh_selected_edge_count(m));
        jw_kint(w, "f", mesh_selected_face_count(m));
        jw_obj_end(w);
        mcp_jw_weighted_normal(w, m);
        jw_kint(w, "shape_keys", m->sk ? m->sk->count : 0);
        jw_key(w, "vertex_groups");
        jw_arr_begin(w);
        for (int g = 0; g < m->vgroup_count; g++) jw_str(w, m->vgroups[g].name);
        jw_arr_end(w);
    }
    int mods[32];
    int nm = mods_of_object(s, obj, mods, 32);
    jw_key(w, "modifiers");
    jw_arr_begin(w);
    for (int k = 0; k < nm && k < 32; k++) jw_str(w, s->mods.items[mods[k]].name);
    jw_arr_end(w);
    if (!ev) jw_kint(w, "multires", multires_levels(m));
    vec3 lo = v3(0, 0, 0), hi = v3(0, 0, 0);
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = in_space(xf, m->co[v]);
        lo = v ? v3_min(lo, p) : p;
        hi = v ? v3_max(hi, p) : p;
    }
    jw_key(w, "bounds");
    jw_obj_begin(w);
    mcp_jw_kv3(w, "min", lo);
    mcp_jw_kv3(w, "max", hi);
    jw_obj_end(w);
}

// The vertex normals as Blender's: the normals of the faces around each vertex weighted by their corner angles.
static vec3* vertex_normals(const Mesh* m) {
    vec3* n = calloc(m->vert_count ? m->vert_count : 1, sizeof *n);
    if (!n) return NULL;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], k = m->face_size[f];
        vec3 fn = mesh_face_normal(m, f);
        for (uint32_t i = 0; i < k; i++) {
            uint32_t v = m->loops[s + i];
            vec3 a = v3_norm(v3_sub(m->co[m->loops[s + (i + k - 1) % k]], m->co[v]));
            vec3 b = v3_norm(v3_sub(m->co[m->loops[s + (i + 1) % k]], m->co[v]));
            n[v] = v3_add(n[v], v3_scale(fn, mesh_acos_approx(clampf(v3_dot(a, b), -1.0f, 1.0f))));
        }
    }
    for (uint32_t v = 0; v < m->vert_count; v++) n[v] = v3_norm(n[v]);
    return n;
}

enum {
    F_CO = 1, F_SEL = 2, F_NORMAL = 4, F_VERTS = 8, F_SHARP = 16, F_SEAM = 32, F_CREASE = 64, F_BWEIGHT = 128, F_UV = 256,
    F_SMOOTH = 512, F_MATERIAL = 1024, F_CENTER = 2048, F_STRENGTH = 4096
};
static const char* const k_field_names[] = { "co", "sel", "normal", "verts", "sharp", "seam", "crease", "bevel_weight", "uv", "smooth", "material", "center", "strength" };

// "fields" of that kind (what: 1 verts, 2 edges, 3 faces); 0 after mcp_fail.
static int read_fields(McpCall* c, int what) {
    static const int allowed[4] = { 0, F_CO | F_SEL | F_NORMAL, F_VERTS | F_SHARP | F_SEAM | F_CREASE | F_BWEIGHT,
                                    F_VERTS | F_UV | F_SMOOTH | F_MATERIAL | F_NORMAL | F_CENTER | F_STRENGTH };
    const char* names[16];
    int n = mcp_arg_names(c, "fields", names, 16);
    int got = 0;
    for (int i = 0; i < n; i++) {
        int bit = 0;
        for (int k = 0; k < (int)(sizeof k_field_names / sizeof k_field_names[0]); k++)
            if (strcmp(names[i], k_field_names[k]) == 0) bit = 1 << k;
        if (!(bit & allowed[what])) {
            mcp_fail(c, "unknown field \"%s\": verts take co sel normal; edges take verts sharp seam crease bevel_weight; faces take verts uv smooth material normal center strength",
                     names[i]);
            return 0;
        }
        got |= bit;
    }
    return got ? got : what == 1 ? F_CO : F_VERTS;
}

static void page_verts(JsonWriter* w, const Mesh* m, const vec3* co, int fields, uint32_t a, uint32_t b, const mat4* xf, const mat4* inv,
                       const vec3* vn) {
    if (fields & F_CO) {
        jw_key(w, "co");
        jw_arr_begin(w);
        for (uint32_t v = a; v < b; v++) jw_xyz(w, in_space(xf, co[v]));
        jw_arr_end(w);
    }
    if (fields & F_NORMAL) {
        jw_key(w, "normal");
        jw_arr_begin(w);
        for (uint32_t v = a; v < b; v++) jw_xyz(w, normal_in_space(inv, vn[v]));
        jw_arr_end(w);
    }
    if (fields & F_SEL) {
        jw_key(w, "sel");
        jw_arr_begin(w);
        for (uint32_t v = a; v < b; v++)
            if (m->vsel[v]) jw_int(w, v);
        jw_arr_end(w);
    }
}

static void page_edges(JsonWriter* w, const Mesh* m, int fields, uint32_t a, uint32_t b) {
    if (fields & F_VERTS) {
        jw_key(w, "verts");
        jw_arr_begin(w);
        for (uint32_t e = a; e < b; e++) {
            uint32_t x = 0, y = 0;
            mesh_edge_verts(m, e, &x, &y);
            jw_int(w, x);
            jw_int(w, y);
        }
        jw_arr_end(w);
    }
    for (int k = 0; k < 2; k++) {
        if (!(fields & (k ? F_SEAM : F_SHARP))) continue;
        jw_key(w, k ? "seam" : "sharp");
        jw_arr_begin(w);
        for (uint32_t e = a; e < b && e < m->edge_count; e++)
            if (k ? mesh_edge_seam(m, e) : mesh_edge_sharp(m, e)) jw_int(w, e);
        jw_arr_end(w);
    }
    for (int k = 0; k < 2; k++) {
        if (!(fields & (k ? F_BWEIGHT : F_CREASE))) continue;
        jw_key(w, k ? "bevel_weight" : "crease");
        jw_arr_begin(w);
        for (uint32_t e = a; e < b && e < m->edge_count; e++) {
            float v = k ? mesh_edge_bweight(m, e) : mesh_edge_crease(m, e);
            if (v <= 0.0f) continue;
            jw_arr_begin(w);
            jw_int(w, e);
            mcp_jw_num(w, v);
            jw_arr_end(w);
        }
        jw_arr_end(w);
    }
}

static void page_faces(JsonWriter* w, const Mesh* m, int fields, uint32_t a, uint32_t b, const mat4* xf, const mat4* inv) {
    if (fields & F_VERTS) {
        jw_key(w, "verts");
        jw_arr_begin(w);
        for (uint32_t f = a; f < b; f++) {
            jw_arr_begin(w);
            for (uint32_t i = 0; i < m->face_size[f]; i++) jw_int(w, m->loops[m->face_start[f] + i]);
            jw_arr_end(w);
        }
        jw_arr_end(w);
    }
    if (fields & F_UV) {
        jw_key(w, "uv");
        jw_arr_begin(w);
        for (uint32_t f = a; f < b; f++) {
            jw_arr_begin(w);
            for (uint32_t i = 0; i < m->face_size[f]; i++) {
                mcp_jw_num(w, m->uv[m->face_start[f] + i][0]);
                mcp_jw_num(w, m->uv[m->face_start[f] + i][1]);
            }
            jw_arr_end(w);
        }
        jw_arr_end(w);
    }
    if (fields & F_SMOOTH) {
        jw_key(w, "smooth");
        jw_arr_begin(w);
        for (uint32_t f = a; f < b; f++)
            if (mesh_face_smooth(m, f)) jw_int(w, f);
        jw_arr_end(w);
    }
    if (fields & F_MATERIAL) {
        jw_key(w, "material");
        jw_arr_begin(w);
        for (uint32_t f = a; f < b; f++) jw_int(w, m->face_mat[f]);
        jw_arr_end(w);
    }
    for (int k = 0; k < 2 && (fields & F_STRENGTH); k++) { // the faces of this page that are not Medium
        jw_key(w, k ? "weak" : "strong");
        jw_arr_begin(w);
        for (uint32_t f = a; f < b; f++)
            if (mesh_face_strength(m, f) == (k ? MESH_STRENGTH_WEAK : MESH_STRENGTH_STRONG)) jw_int(w, f);
        jw_arr_end(w);
    }
    for (int k = 0; k < 2; k++) {
        if (!(fields & (k ? F_CENTER : F_NORMAL))) continue;
        jw_key(w, k ? "center" : "normal");
        jw_arr_begin(w);
        for (uint32_t f = a; f < b; f++)
            jw_vec(w, k ? in_space(xf, mesh_face_center(m, f)) : normal_in_space(inv, mesh_face_normal(m, f)));
        jw_arr_end(w);
    }
}

// A whole-number argument in lo..hi; false after mcp_fail.
static bool arg_whole(McpCall* c, const char* key, uint32_t def, uint32_t lo, uint32_t hi, uint32_t* out) {
    const JsonValue* v = mcp_arg(c, key);
    *out = def;
    if (!v) return true;
    if (v->type != JSON_NUMBER || v->num != floor(v->num) || v->num < lo || v->num > hi) {
        mcp_fail(c, "\"%s\" is a whole number from %u to %u", key, lo, hi);
        return false;
    }
    *out = (uint32_t)v->num;
    return true;
}

// what=shape_keys: a page of the key list.
static void page_shape_keys(JsonWriter* w, const Mesh* m, uint32_t a, uint32_t b) {
    const ShapeKeys* sk = m->sk;
    jw_kbool(w, "relative", !sk || sk->use_relative);
    if (sk) jw_kstr(w, "active", sk->keys[sk->active].name);
    jw_key(w, "keys");
    jw_arr_begin(w);
    for (uint32_t i = a; i < b; i++) {
        const ShapeKey* k = &sk->keys[i];
        jw_obj_begin(w);
        jw_kstr(w, "name", k->name);
        jw_kint(w, "index", i);
        jw_key(w, "value");
        mcp_jw_num(w, k->value);
        jw_key(w, "min");
        mcp_jw_num(w, k->slider_min);
        jw_key(w, "max");
        mcp_jw_num(w, k->slider_max);
        jw_kstr(w, "relative_to", sk->keys[k->relative >= 0 && k->relative < sk->count ? k->relative : 0].name);
        if (k->vgroup[0]) jw_kstr(w, "vgroup", k->vgroup);
        if (k->mute) jw_kbool(w, "mute", true);
        if (k->lock_shape) jw_kbool(w, "lock", true);
        jw_kint(w, "moved", k->n); // vertices away from the mesh's own positions
        jw_obj_end(w);
    }
    jw_arr_end(w);
}

// "shape_key" (what=verts): the positions of that key's shape into *out (malloc'd). False after mcp_fail.
static bool arg_shape_key(McpCall* c, const Mesh* m, const char* object, int what, int fields, vec3** out) {
    const JsonValue* v = mcp_arg(c, "shape_key");
    if (!v) return true;
    if (what != 1) return mcp_fail(c, "\"shape_key\" goes with what=verts (co gives that key's shape)"), false;
    if (fields & F_NORMAL) return mcp_fail(c, "normals are of the mesh's own shape: leave \"normal\" out of fields with \"shape_key\""), false;
    int k = v->type == JSON_STRING ? shapekey_find(m, v->str) : -1;
    if (k < 0) {
        char all[500] = "";
        size_t len = 0;
        for (int i = 0; m->sk && i < m->sk->count && len + TL_SHAPEKEY_NAME_LEN + 4 < sizeof all; i++)
            len += (size_t)snprintf(all + len, sizeof all - len, "%s\"%s\"", i ? ", " : "", m->sk->keys[i].name);
        return mcp_fail(c, "\"%s\" has no shape key \"%.60s\"; it has: %s", object, json_str(v, ""), all[0] ? all : "none (shape_keys add)"),
               false;
    }
    *out = malloc(sizeof **out * (m->vert_count ? m->vert_count : 1));
    if (!*out) return mcp_fail(c, "out of memory"), false;
    shapekey_positions(m, k, *out);
    return true;
}

static int t_get_mesh(McpCall* c) {
    int obj, mi;
    Mesh* m = mcp_need_mesh(c, "object", false, &obj, &mi);
    if (!m) return MCP_DONE;
    int evaluated = mcp_arg_evaluated(c);
    if (evaluated < 0) return MCP_DONE;
    if (evaluated && mcp_arg(c, "topo"))
        return mcp_fail(c, "\"topo\" is the base mesh's: the evaluated mesh's indices are its own (not for writing). Leave \"topo\" or "
                           "\"evaluated\" out");
    if (!evaluated && mcp_topo_check(c, m)) return MCP_DONE;
    const char* ws = mcp_arg_str(c, "what", "summary");
    int what = strcmp(ws, "summary") == 0 ? 0 : strcmp(ws, "verts") == 0 ? 1 : strcmp(ws, "edges") == 0 ? 2 : strcmp(ws, "faces") == 0 ? 3
               : strcmp(ws, "shape_keys") == 0 ? 4 : -1;
    if (what < 0) return mcp_fail(c, "\"what\": summary, verts, edges, faces or shape_keys");
    if (evaluated && (what == 4 || mcp_arg(c, "shape_key")))
        return mcp_fail(c, "shape keys are the base mesh's data (the evaluated mesh already has their effect): leave evaluated out");
    Scene* s = c->host->scene;
    const Mesh* ev = NULL;
    if (evaluated && !(ev = mcp_need_evaluated(c, obj))) return MCP_DONE;
    const Mesh* read = ev ? ev : m;
    bool world;
    mat4 to_world, to_local;
    if (!mcp_arg_space(c, s, obj, &world, &to_world, &to_local)) return MCP_DONE;
    const mat4* xf = world ? &to_world : NULL;
    const mat4* inv = world ? &to_local : NULL;
    uint32_t total = what == 1 ? vert_total(read) : what == 2 ? edge_total(read)
                     : what == 4 ? (uint32_t)(m->sk ? m->sk->count : 0) : read->face_count;
    uint32_t start = 0, count = MCP_PAGE_DEFAULT, end = 0;
    int fields = 0;
    vec3* vn = NULL;
    vec3* shape = NULL;
    if (what) {
        if (!arg_whole(c, "start", 0, 0, total, &start) || !arg_whole(c, "count", MCP_PAGE_DEFAULT, 1, MCP_PAGE_MAX, &count)) return MCP_DONE;
        if (what != 4 && !(fields = read_fields(c, what))) return MCP_DONE;
        if (ev && (fields & (F_SEL | F_SHARP | F_SEAM | F_CREASE | F_BWEIGHT)))
            return mcp_fail(c, "sel, sharp, seam, crease and bevel_weight are the base mesh's data: leave evaluated out to read them");
        if ((fields & F_UV) && !mesh_has_uv(read)) return mcp_fail(c, "this mesh has no UV map: leave \"uv\" out of fields");
        if (what == 1 && (fields & F_NORMAL) && !(vn = vertex_normals(read))) return mcp_fail(c, "out of memory for the normals");
        end = count < total - start ? start + count : total;
    }
    if (!arg_shape_key(c, m, s->objects[obj].name, what, fields, &shape)) {
        free(vn);
        return MCP_DONE;
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    if (ev) jw_kbool(&w, "evaluated", true);
    if (!what) summary(&w, s, obj, mi, xf, ev);
    else {
        if (!ev) jw_kint(&w, "topo", m->topo_stamp);
        jw_kstr(&w, "what", ws);
        jw_kint(&w, "total", total);
        jw_kint(&w, "start", start);
        jw_kint(&w, "count", end - start);
        jw_key(&w, "next");
        if (end < total) jw_int(&w, end);
        else jw_null(&w);
        if (shape) jw_kstr(&w, "shape_key", mcp_arg_str(c, "shape_key", ""));
        if (what == 1) page_verts(&w, read, shape ? shape : read->co, fields, start, end, xf, inv, vn);
        else if (what == 4) page_shape_keys(&w, m, start, end);
        else if (what == 2) page_edges(&w, read, fields, start, end);
        else page_faces(&w, read, fields, start, end, xf, inv);
    }
    jw_obj_end(&w);
    free(vn);
    free(shape);
    if (w.fail) {
        jw_free(&w);
        return mcp_fail(c, "out of memory writing the answer: ask for a smaller \"count\"");
    }
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- create_mesh ------------------------------------------------------------------------------------------------------

// An optional [x,y,z] (or one number) with finite values in range; false after mcp_fail.
static bool arg_place(McpCall* c, const char* key, vec3* out) {
    const JsonValue* v = mcp_arg(c, key);
    if (!v) return true;
    bool ok = v->type == JSON_NUMBER || (v->type == JSON_ARRAY && v->count == 3);
    for (uint32_t i = 0; ok && v->type == JSON_ARRAY && i < 3; i++) ok = v->items[i].type == JSON_NUMBER;
    ok = ok && mcp_arg_vec3(c, key, out) && isfinite(out->x) && isfinite(out->y) && isfinite(out->z) && fabsf(out->x) <= MCP_MESH_MAX_COORD &&
         fabsf(out->y) <= MCP_MESH_MAX_COORD && fabsf(out->z) <= MCP_MESH_MAX_COORD;
    if (!ok) mcp_fail(c, "\"%s\" is [x,y,z] with finite numbers (or one number for the three)", key);
    return ok;
}

typedef struct CreateArgs {
    float* co;
    float* uv;
    uint32_t *sizes, *loops, *edges, *smooth_list;
    uint8_t* smooth;
    uint16_t* mats;
} CreateArgs;

static void create_args_free(CreateArgs* a) {
    free(a->co);
    free(a->uv);
    free(a->sizes);
    free(a->loops);
    free(a->edges);
    free(a->smooth_list);
    free(a->smooth);
    free(a->mats);
}

// Reads the geometry arguments into in (views over a); false after mcp_fail.
static bool create_input(McpCall* c, CreateArgs* a, McpMeshInput* in) {
    if (!mcp_arg(c, "verts")) {
        mcp_fail(c, "\"verts\" is required: a flat array [x,y,z, x,y,z, ...]");
        return false;
    }
    if (!mcp_arg_floats(c, "verts", 3, MCP_MESH_MAX_VERTS, &a->co, &in->vert_count)) return false;
    if (!in->vert_count) {
        mcp_fail(c, "\"verts\" is empty: give at least one vertex");
        return false;
    }
    in->co = a->co;
    if (mcp_arg(c, "faces")) {
        if (!mcp_arg_faces(c, "faces", &a->sizes, &a->loops, &in->face_count, &in->loop_count)) return false;
        in->face_size = a->sizes;
        in->loops = a->loops;
    }
    if (mcp_arg(c, "edges")) {
        uint32_t n = 0;
        if (!mcp_arg_indices(c, "edges", in->vert_count, 2 * MCP_MESH_MAX_EDGES_IN, false, &a->edges, &n)) return false;
        if (n % 2) {
            mcp_fail(c, "\"edges\" has %u indices: two per loose edge [a,b, a,b, ...]", n);
            return false;
        }
        in->edges = a->edges;
        in->edge_count = n / 2;
    }
    if (mcp_arg(c, "uv")) {
        uint32_t n = 0;
        if (!mcp_arg_floats(c, "uv", 2, MCP_MESH_MAX_LOOPS, &a->uv, &n)) return false;
        if (n != in->loop_count) {
            mcp_fail(c, "\"uv\" has %u corners, the faces have %u: one [u,v] per face corner, face after face", n, in->loop_count);
            return false;
        }
        if (n) in->uv = a->uv;
    }
    const JsonValue* sm = mcp_arg(c, "smooth");
    if (sm && sm->type != JSON_FALSE && in->face_count) {
        uint32_t n = 0;
        if (sm->type == JSON_ARRAY) {
            if (!mcp_arg_indices(c, "smooth", in->face_count, in->face_count, true, &a->smooth_list, &n)) return false;
        } else if (sm->type != JSON_TRUE) {
            mcp_fail(c, "\"smooth\": true, false or a list of face indices");
            return false;
        }
        a->smooth = calloc(in->face_count, 1);
        if (!a->smooth) {
            mcp_fail(c, "out of memory");
            return false;
        }
        if (sm->type == JSON_TRUE) memset(a->smooth, 1, in->face_count);
        for (uint32_t i = 0; i < n; i++) a->smooth[a->smooth_list[i]] = 1;
        in->smooth = a->smooth;
    }
    const JsonValue* mv = mcp_arg(c, "materials");
    if (mv) {
        if (mv->type != JSON_ARRAY || mv->count != in->face_count) {
            mcp_fail(c, "\"materials\" is one slot number per face (%u faces)", in->face_count);
            return false;
        }
        a->mats = calloc(in->face_count ? in->face_count : 1, sizeof *a->mats);
        if (!a->mats) {
            mcp_fail(c, "out of memory");
            return false;
        }
        for (uint32_t f = 0; f < in->face_count; f++) {
            double x = json_num(&mv->items[f], -1);
            if (x != floor(x) || x < 0 || x >= TL_MAX_SLOTS) {
                mcp_fail(c, "materials[%u] is not a material slot: a whole number from 0 to %d", f, TL_MAX_SLOTS - 1);
                return false;
            }
            a->mats[f] = (uint16_t)x;
        }
        in->face_mat = a->mats;
    }
    return true;
}

static void jw_list(JsonWriter* w, const char* key, const uint32_t* v, uint32_t n) {
    jw_key(w, key);
    jw_arr_begin(w);
    for (uint32_t i = 0; i < n && i < MCP_WARN_LIST_MAX; i++) jw_int(w, v[i]);
    jw_arr_end(w);
}

static void jw_warnings(JsonWriter* w, const McpMeshReport* r) {
    if (!r->degenerate_faces && !r->nonmanifold_edges && !r->flipped_edges && !r->loose_verts) return;
    jw_key(w, "warnings");
    jw_obj_begin(w);
    if (r->degenerate_faces) jw_list(w, "degenerate_faces", r->first_degenerate, r->degenerate_faces);
    if (r->nonmanifold_edges) jw_kint(w, "nonmanifold_edges", r->nonmanifold_edges);
    if (r->flipped_edges) {
        jw_kint(w, "flipped_edges", r->flipped_edges);
        jw_list(w, "flipped_faces", r->first_flipped_face, r->flipped_edges);
    }
    if (r->loose_verts) jw_kint(w, "loose_verts", r->loose_verts);
    jw_obj_end(w);
}

static int create_from(McpCall* c, const McpMeshInput* in) {
    Scene* s = c->host->scene;
    vec3 at = s->cursor, rot = v3(0, 0, 0), scale = v3(1, 1, 1);
    if (!arg_place(c, "location", &at) || !arg_place(c, "rotation", &rot) || !arg_place(c, "scale", &scale)) return MCP_DONE;
    const char* mat = mcp_arg_str(c, "material", NULL);
    int material = mat ? mcp_find_material(s, mat) : -1;
    if (mat && material < 0) return mcp_fail(c, "no material named \"%s\": make it first with create_material, or leave \"material\" out", mat);
    McpMeshReport r;
    if (!mcp_mesh_validate(in, &r)) return mcp_fail(c, "%s", r.message);
    if (!scene_reserve_objects(s, s->object_count + 1)) return mcp_fail(c, "out of memory: the scene can't take another object");
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return mcp_fail(c, "out of memory: the scene can't take another mesh");
    Mesh* m = &s->meshes[mi];
    if (!mcp_mesh_build(m, in)) {
        m->used = false;
        return mcp_fail(c, "out of memory building the mesh: send a smaller one");
    }
    const char* name = mcp_arg_str(c, "name", NULL);
    Object* o = scene_new_object(s, OBJ_MESH, name && name[0] ? name : "Mesh", at);
    if (!o) { // (reserved above)
        mesh_free(m);
        return mcp_fail(c, "out of memory: the object could not be made");
    }
    int obj = s->object_count - 1;
    m->refcount = 1;
    o->mesh = mi;
    o->rot = v3(TL_DEG2RAD(rot.x), TL_DEG2RAD(rot.y), TL_DEG2RAD(rot.z));
    o->scale = scale;
    uint32_t slots = 0;
    for (uint32_t f = 0; in->face_mat && f < in->face_count; f++)
        if (in->face_mat[f] + 1u > slots) slots = in->face_mat[f] + 1u;
    o->slot_count = (int)slots;
    if (material >= 0) {
        o->active_slot = 0;
        object_set_material(o, material);
    }
    mcp_select_only(s, obj);
    const char* coll = mcp_arg_str(c, "collection", NULL);
    bool coll_failed = coll && coll[0] && mcp_put_in_collection(s, obj, coll, true) < 0;
    scene_evaluate(s, -1);
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "create_mesh %s", s->objects[obj].name);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_key(&w, "mesh");
    jw_obj_begin(&w);
    jw_kint(&w, "index", mi);
    jw_obj_end(&w);
    jw_kint(&w, "topo", s->meshes[mi].topo_stamp);
    jw_key(&w, "total");
    jw_obj_begin(&w);
    jw_kint(&w, "v", vert_total(&s->meshes[mi]));
    jw_kint(&w, "e", edge_total(&s->meshes[mi]));
    jw_kint(&w, "f", s->meshes[mi].face_count);
    jw_kint(&w, "loops", s->meshes[mi].loop_count);
    jw_obj_end(&w);
    jw_warnings(&w, &r);
    if (coll_failed) jw_kstr(&w, "collection_warning", "the collection could not be made");
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

static int t_create_mesh(McpCall* c) {
    CreateArgs a = { 0 };
    McpMeshInput in = { 0 };
    int r = create_input(c, &a, &in) ? create_from(c, &in) : MCP_DONE;
    create_args_free(&a);
    return r;
}

// --- set_mesh_verts ---------------------------------------------------------------------------------------------------

typedef struct MoveArgs {
    float* co;
    uint32_t* idx; // the vertex of each triple of co
    vec3* to;      // ...and where it goes
} MoveArgs;

// Everything checked and computed before the mesh is touched; false after mcp_fail.
static bool move_plan(McpCall* c, MoveArgs* a, const Mesh* m, int obj, uint32_t* count, bool* offset) {
    if (!mcp_arg(c, "co")) {
        mcp_fail(c, "\"co\" is required: a flat array [x,y,z, ...], one triple per vertex moved");
        return false;
    }
    uint32_t n = 0, ni = 0;
    if (!mcp_arg_floats(c, "co", 3, MCP_MESH_MAX_VERTS, &a->co, &n)) return false;
    if (!n) {
        mcp_fail(c, "\"co\" is empty: give one [x,y,z] per vertex moved");
        return false;
    }
    const JsonValue* off = mcp_arg(c, "offset");
    if (off && off->type != JSON_TRUE && off->type != JSON_FALSE) {
        mcp_fail(c, "\"offset\" is true (co is added to the positions) or false (co is the new positions)");
        return false;
    }
    *offset = off && off->type == JSON_TRUE;
    if (mcp_arg(c, "indices")) {
        if (mcp_arg(c, "start")) {
            mcp_fail(c, "give \"indices\" or \"start\", not both");
            return false;
        }
        if (!mcp_arg_indices(c, "indices", m->vert_count, MCP_MESH_MAX_VERTS, true, &a->idx, &ni)) return false;
        if (ni != n) {
            mcp_fail(c, "\"indices\" has %u vertices and \"co\" has %u triples: one triple per index", ni, n);
            return false;
        }
    } else {
        uint32_t start = 0;
        if (!arg_whole(c, "start", 0, 0, m->vert_count, &start)) return false;
        if (n > m->vert_count - start) {
            mcp_fail(c, "%u triples from vertex %u go past the end: the mesh has %u vertices (0..%u); set_mesh_verts never adds vertices (create_mesh does)",
                     n, start, m->vert_count, m->vert_count ? m->vert_count - 1 : 0);
            return false;
        }
        a->idx = malloc(sizeof *a->idx * n);
        if (a->idx)
            for (uint32_t i = 0; i < n; i++) a->idx[i] = start + i;
    }
    a->to = malloc(sizeof *a->to * n);
    if (!a->to || !a->idx) {
        mcp_fail(c, "out of memory: move fewer vertices per call");
        return false;
    }
    bool world;
    mat4 to_world, to_local;
    if (!mcp_arg_space(c, c->host->scene, obj, &world, &to_world, &to_local)) return false;
    for (uint32_t i = 0; i < n; i++) {
        vec3 p = v3(a->co[3 * (size_t)i], a->co[3 * (size_t)i + 1], a->co[3 * (size_t)i + 2]);
        if (world) p = *offset ? mat4_mul_dir(to_local, p) : mat4_mul_point(to_local, p);
        if (*offset) p = v3_add(m->co[a->idx[i]], p);
        if (!(fabsf(p.x) <= MCP_MESH_MAX_COORD && fabsf(p.y) <= MCP_MESH_MAX_COORD && fabsf(p.z) <= MCP_MESH_MAX_COORD)) {
            mcp_fail(c, "vertex %u would end at a coordinate over 1e6 m (or not finite): check \"co\", \"offset\" and \"space\"", a->idx[i]);
            return false;
        }
        a->to[i] = p;
    }
    *count = n;
    return true;
}

static int t_set_mesh_verts(McpCall* c) {
    int obj, mi;
    Mesh* m = mcp_need_mesh(c, "object", true, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    Scene* s = c->host->scene;
    MoveArgs a = { 0 };
    uint32_t n = 0, moved = 0;
    bool offset = false;
    if (move_plan(c, &a, m, obj, &n, &offset)) {
        for (uint32_t i = 0; i < n; i++) {
            vec3* p = &m->co[a.idx[i]];
            if (p->x == a.to[i].x && p->y == a.to[i].y && p->z == a.to[i].z) continue;
            *p = a.to[i];
            a.idx[moved++] = a.idx[i]; // the list of the moved ones, for the partial update
        }
        if (moved) {
            mesh_update_positions_verts(m, a.idx, moved);
            scene_evaluate(s, -1);
            c->changed = true;
            snprintf(c->undo_label, sizeof c->undo_label, "set_mesh_verts %s", s->objects[obj].name);
        }
        m = &s->meshes[mi];
        JsonWriter w;
        jw_init(&w);
        jw_obj_begin(&w);
        jw_kint(&w, "moved", moved);
        jw_kint(&w, "topo", m->topo_stamp);
        if (m->sk && m->sk->count) {
            jw_kint(&w, "shape_keys", m->sk->count);
            jw_kstr(&w, "note", "shape keys are offsets from these positions: they moved along");
        }
        mcp_jw_shared_with(&w, s, mi, obj);
        jw_obj_end(&w);
        mcp_put_json(c, &w);
    }
    free(a.co);
    free(a.idx);
    free(a.to);
    return MCP_DONE;
}

// --- set_mesh_data ----------------------------------------------------------------------------------------------------

enum { D_SHARP = 0, D_SEAM, D_CREASE, D_BWEIGHT, D_EDGE_FIELDS };
static const char* const k_data_names[D_EDGE_FIELDS] = { "sharp", "seam", "crease", "bevel_weight" };

typedef struct EdgeField {
    bool given, value, exclusive;
    uint32_t* e; // edge indices (face edges)
    float* values;
    uint32_t n;
} EdgeField;

typedef struct DataPlan {
    EdgeField edge[D_EDGE_FIELDS];
    bool smooth, smooth_all, smooth_value;
    uint32_t* smooth_faces;
    uint32_t smooth_n;
    int auto_smooth; // 0 not given, 1 on, -1 off
    float auto_angle;
    bool materials;
    uint32_t* mat_faces;
    uint32_t mat_n, slot;
} DataPlan;

static void data_plan_free(DataPlan* p) {
    for (int k = 0; k < D_EDGE_FIELDS; k++) {
        free(p->edge[k].e);
        free(p->edge[k].values);
    }
    free(p->smooth_faces);
    free(p->mat_faces);
}

// The keys of obj are all in the NULL-ended list; false after mcp_fail (a misspelled field must not pass in silence).
static bool only_keys(McpCall* c, const JsonValue* obj, const char* where, const char* const* keys) {
    for (uint32_t i = 0; i < obj->count; i++) {
        bool known = false;
        for (int k = 0; keys[k]; k++) known |= strcmp(obj->members[i].key, keys[k]) == 0;
        if (!known) {
            char list[240] = "";
            for (int k = 0; keys[k]; k++) snprintf(list + strlen(list), sizeof list - strlen(list), " %s", keys[k]);
            mcp_fail(c, "%s has no \"%s\"; it takes:%s", where, obj->members[i].key, list);
            return false;
        }
    }
    return true;
}

typedef struct EdgeOfPair {
    uint64_t key;
    uint32_t edge;
} EdgeOfPair;

static int cmp_edge_of_pair(const void* a, const void* b) {
    uint64_t x = ((const EdgeOfPair*)a)->key, y = ((const EdgeOfPair*)b)->key;
    return x < y ? -1 : x > y;
}

// "pairs" (flat vertex pairs) into the face edges they name; false after mcp_fail.
static bool pairs_to_edges(McpCall* c, const Mesh* m, const char* field, EdgeField* f) {
    uint32_t* v = NULL;
    uint32_t n = 0;
    if (!mcp_arg_indices(c, "pairs", m->vert_count, 2 * MCP_MESH_MAX_EDGES_IN, false, &v, &n)) return false;
    EdgeOfPair* map = malloc(sizeof *map * (m->edge_count ? m->edge_count : 1));
    f->e = malloc(sizeof *f->e * (n / 2 + 1));
    bool ok = map && f->e && !(n % 2);
    if (!ok) mcp_fail(c, n % 2 ? "\"%s\".pairs is flat vertex pairs [a,b, a,b, ...]: it has an odd count" : "out of memory in \"%s\"", field);
    for (uint32_t e = 0; ok && e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        map[e] = (EdgeOfPair){ a < b ? (uint64_t)a << 32 | b : (uint64_t)b << 32 | a, e };
    }
    if (ok) qsort(map, m->edge_count, sizeof *map, cmp_edge_of_pair);
    for (uint32_t i = 0; ok && i < n / 2; i++) {
        uint32_t a = v[2 * i], b = v[2 * i + 1];
        EdgeOfPair want = { a < b ? (uint64_t)a << 32 | b : (uint64_t)b << 32 | a, 0 };
        const EdgeOfPair* hit = bsearch(&want, map, m->edge_count, sizeof *map, cmp_edge_of_pair);
        if (!hit) {
            mcp_fail(c, "\"%s\".pairs: vertices %u and %u are not joined by an edge of a face (get_mesh what=edges lists them; loose edges have no flags)",
                     field, a, b);
            ok = false;
        } else f->e[f->n++] = hit->edge;
    }
    free(map);
    free(v);
    return ok;
}

static bool unit_value(const JsonValue* v, float* out) {
    if (!v || v->type != JSON_NUMBER || !(v->num >= 0.0 && v->num <= 1.0)) return false;
    *out = (float)v->num;
    return true;
}

// One of sharp / seam / crease / bevel_weight; c->args is the field's own object here.
static bool edge_field(McpCall* c, const Mesh* m, int k, EdgeField* f) {
    const char* name = k_data_names[k];
    bool flag = k == D_SHARP || k == D_SEAM;
    static const char* const flag_keys[] = { "edges", "pairs", "value", "exclusive", NULL };
    static const char* const value_keys[] = { "edges", "pairs", "values", "value", NULL };
    if (!only_keys(c, c->args, name, flag ? flag_keys : value_keys)) return false;
    bool has_edges = mcp_arg(c, "edges") != NULL;
    if (has_edges == (mcp_arg(c, "pairs") != NULL)) {
        mcp_fail(c, "\"%s\" takes \"edges\" (edge indices) or \"pairs\" (flat vertex pairs), one of the two", name);
        return false;
    }
    if (has_edges) {
        if (!mcp_arg_indices(c, "edges", m->edge_count, MCP_MESH_MAX_EDGES_IN, true, &f->e, &f->n)) {
            mcp_printf(c, " (in \"%s\"; the face edges only: loose edges have no flags)", name);
            return false;
        }
    } else if (!pairs_to_edges(c, m, name, f)) return false;
    const JsonValue* v = mcp_arg(c, "value");
    if (flag) {
        const JsonValue* x = mcp_arg(c, "exclusive");
        if ((v && v->type != JSON_TRUE && v->type != JSON_FALSE) || (x && x->type != JSON_TRUE && x->type != JSON_FALSE)) {
            mcp_fail(c, "\"%s\".value and .exclusive are true or false", name);
            return false;
        }
        f->value = !v || v->type == JSON_TRUE;
        f->exclusive = x && x->type == JSON_TRUE;
    } else {
        const JsonValue* list = mcp_arg(c, "values");
        if ((list != NULL) == (v != NULL) || (list && (list->type != JSON_ARRAY || list->count != f->n))) {
            mcp_fail(c, "\"%s\" takes \"value\" (one number for all) or \"values\" (one per edge, %u of them)", name, f->n);
            return false;
        }
        f->values = malloc(sizeof *f->values * (f->n ? f->n : 1));
        if (!f->values) {
            mcp_fail(c, "out of memory in \"%s\"", name);
            return false;
        }
        for (uint32_t i = 0; i < f->n; i++)
            if (!unit_value(list ? &list->items[i] : v, &f->values[i])) {
                mcp_fail(c, "\"%s\": value %u is not a number from 0 to 1", name, i);
                return false;
            }
    }
    f->given = true;
    return true;
}

static bool smooth_field(McpCall* c, const Mesh* m, DataPlan* p) {
    static const char* const keys[] = { "faces", "all", "value", NULL };
    if (!only_keys(c, c->args, "smooth", keys)) return false;
    const JsonValue *all = mcp_arg(c, "all"), *v = mcp_arg(c, "value");
    if (!v || (v->type != JSON_TRUE && v->type != JSON_FALSE)) {
        mcp_fail(c, "\"smooth\".value is required: true or false");
        return false;
    }
    p->smooth_all = all && all->type == JSON_TRUE;
    if (p->smooth_all == (mcp_arg(c, "faces") != NULL)) {
        mcp_fail(c, "\"smooth\" takes \"faces\" (indices) or \"all\": true, one of the two");
        return false;
    }
    if (!p->smooth_all && !mcp_arg_indices(c, "faces", m->face_count, m->face_count, true, &p->smooth_faces, &p->smooth_n)) {
        mcp_puts(c, " (in \"smooth\")");
        return false;
    }
    p->smooth_value = v->type == JSON_TRUE;
    p->smooth = true;
    return true;
}

static bool material_field(McpCall* c, const Mesh* m, DataPlan* p) {
    static const char* const keys[] = { "faces", "slot", NULL };
    if (!only_keys(c, c->args, "materials", keys)) return false;
    if (!mcp_arg(c, "faces") || !mcp_arg(c, "slot")) {
        mcp_fail(c, "\"materials\" takes \"faces\" and \"slot\"");
        return false;
    }
    if (!mcp_arg_indices(c, "faces", m->face_count, m->face_count, true, &p->mat_faces, &p->mat_n)) {
        mcp_puts(c, " (in \"materials\")");
        return false;
    }
    if (!arg_whole(c, "slot", 0, 0, TL_MAX_SLOTS - 1, &p->slot)) return false;
    p->materials = true;
    return true;
}

static bool data_plan(McpCall* c, const Mesh* m, DataPlan* p) {
    static const char* const keys[] = { "object", "topo", "sharp", "seam", "crease", "bevel_weight", "smooth", "auto_smooth", "materials", NULL };
    if (!only_keys(c, c->args, "set_mesh_data", keys)) return false;
    const JsonValue* top = c->args;
    int given = 0;
    for (int k = 0; k < D_EDGE_FIELDS + 2; k++) {
        const char* name = k < D_EDGE_FIELDS ? k_data_names[k] : k == D_EDGE_FIELDS ? "smooth" : "materials";
        const JsonValue* sub = json_get(top, name);
        if (!sub) continue;
        if (sub->type != JSON_OBJECT) {
            mcp_fail(c, "\"%s\" is an object (see the tool's description)", name);
            return false;
        }
        c->args = sub; // the parsers read the field's own arguments
        bool ok = k < D_EDGE_FIELDS ? edge_field(c, m, k, &p->edge[k]) : k == D_EDGE_FIELDS ? smooth_field(c, m, p) : material_field(c, m, p);
        c->args = top;
        if (!ok) return false;
        given++;
    }
    const JsonValue* as = mcp_arg(c, "auto_smooth");
    if (as) {
        if (as->type == JSON_FALSE) p->auto_smooth = -1;
        else if (as->type == JSON_NUMBER && as->num >= 0.0 && as->num <= 180.0) {
            p->auto_smooth = 1;
            p->auto_angle = (float)TL_DEG2RAD(as->num);
        } else {
            mcp_fail(c, "\"auto_smooth\" is an angle in degrees (0..180) or false");
            return false;
        }
        given++;
    }
    if (!given) {
        mcp_fail(c, "nothing to set: give sharp, seam, crease, bevel_weight, smooth, auto_smooth or materials");
        return false;
    }
    return true;
}

// The arrays the plan writes, allocated before anything changes (an array of zeros changes nothing).
static bool data_reserve(McpCall* c, Mesh* m, const DataPlan* p) {
    bool ok = true;
    if ((p->smooth || p->auto_smooth > 0) && m->face_count && !m->fflag) ok = (m->fflag = calloc(m->face_cap, 1)) != NULL;
    if (ok && p->edge[D_CREASE].given && m->edge_count) ok = mesh_edge_values(m, true) != NULL;
    if (ok && p->edge[D_BWEIGHT].given && m->edge_count) ok = mesh_edge_values(m, false) != NULL;
    if (!ok) mcp_fail(c, "out of memory: nothing was changed");
    return ok;
}

// Writes an edge flag; how many edges changed. The listed edges are marked on a spare bit of eflag meanwhile (no
// memory, so nothing can fail halfway).
static uint32_t apply_flag(Mesh* m, const EdgeField* f, uint8_t flag) {
    enum { LISTED = 128 };
    _Static_assert((LISTED & (MESH_EDGE_SEAM | MESH_EDGE_SHARP)) == 0, "a free bit of eflag");
    for (uint32_t i = 0; i < f->n; i++) m->eflag[f->e[i]] |= LISTED;
    uint32_t changed = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        bool listed = (m->eflag[e] & LISTED) != 0, now = (m->eflag[e] & flag) != 0;
        bool want = listed ? f->value : !f->exclusive && now;
        m->eflag[e] &= (uint8_t)~LISTED;
        if (want != now) m->eflag[e] ^= flag, changed++;
    }
    return changed;
}

static uint32_t apply_values(float* dst, const EdgeField* f) {
    uint32_t changed = 0;
    for (uint32_t i = 0; dst && i < f->n; i++)
        if (dst[f->e[i]] != f->values[i]) dst[f->e[i]] = f->values[i], changed++;
    return changed;
}

static void jw_count(JsonWriter* w, const char* key, uint32_t changed, uint32_t total) {
    jw_key(w, key);
    jw_obj_begin(w);
    jw_kint(w, "changed", changed);
    jw_kint(w, "total", total);
    jw_obj_end(w);
}

static uint32_t apply_smooth(Mesh* m, uint32_t f, bool on) {
    if (mesh_face_smooth(m, f) == on) return 0;
    m->fflag[f] ^= MESH_FACE_SMOOTH;
    return 1;
}

static void data_apply(McpCall* c, DataPlan* p, int obj, int mi) {
    Scene* s = c->host->scene;
    Mesh* m = &s->meshes[mi];
    uint32_t edge_changed[D_EDGE_FIELDS] = { 0 }, smooth_changed = 0, mat_changed = 0, auto_faces = 0;
    for (int k = D_SHARP; k <= D_SEAM; k++)
        if (p->edge[k].given) edge_changed[k] = apply_flag(m, &p->edge[k], k == D_SHARP ? MESH_EDGE_SHARP : MESH_EDGE_SEAM);
    if (p->edge[D_CREASE].given) edge_changed[D_CREASE] = apply_values(m->ecrease, &p->edge[D_CREASE]);
    if (p->edge[D_BWEIGHT].given) edge_changed[D_BWEIGHT] = apply_values(m->ebweight, &p->edge[D_BWEIGHT]);
    bool auto_changed = false;
    if (p->auto_smooth) {
        bool on = p->auto_smooth > 0;
        auto_changed = m->auto_smooth != on || (on && fabsf(m->auto_smooth_angle - p->auto_angle) > 1e-6f);
        m->auto_smooth = on;
        if (on) { // Blender's Shade Auto Smooth also makes every face smooth ("smooth" below has the last word)
            m->auto_smooth_angle = p->auto_angle;
            for (uint32_t f = 0; f < m->face_count; f++) auto_faces += apply_smooth(m, f, true);
        }
    }
    if (p->smooth) {
        if (p->smooth_all)
            for (uint32_t f = 0; f < m->face_count; f++) smooth_changed += apply_smooth(m, f, p->smooth_value);
        else
            for (uint32_t i = 0; i < p->smooth_n; i++) smooth_changed += apply_smooth(m, p->smooth_faces[i], p->smooth_value);
    }
    for (uint32_t i = 0; p->materials && i < p->mat_n; i++)
        if (m->face_mat[p->mat_faces[i]] != p->slot) m->face_mat[p->mat_faces[i]] = (uint16_t)p->slot, mat_changed++;
    bool shading = edge_changed[D_SHARP] || smooth_changed || auto_faces || auto_changed;
    bool values = edge_changed[D_CREASE] || edge_changed[D_BWEIGHT];
    if (shading || values || edge_changed[D_SEAM] || mat_changed) {
        if (mat_changed) { // the triangles carry their slot: one rebuild (the shading goes with it)
            if (shading) m->shade_revision++;
            mesh_rebuild(m);
            for (int i = 0; i < s->object_count; i++) { // the slots the faces name exist on the objects of this mesh
                Object* o = &s->objects[i];
                if (o->type != OBJ_MESH || o->mesh != mi) continue;
                for (int k = o->slot_count; k <= (int)p->slot; k++) o->mat_slots[k] = -1;
                if (o->slot_count <= (int)p->slot) o->slot_count = (int)p->slot + 1;
            }
        } else if (shading) mesh_shading_changed(m);
        else if (values) m->revision++;
        m->overlay_dirty = true;
        scene_evaluate(s, -1);
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "set_mesh_data %s", s->objects[obj].name);
    }
    m = &s->meshes[mi];
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kint(&w, "topo", m->topo_stamp);
    for (int k = 0; k < D_EDGE_FIELDS; k++) {
        if (!p->edge[k].given) continue;
        uint32_t total = 0;
        for (uint32_t e = 0; e < m->edge_count; e++)
            total += k == D_SHARP    ? mesh_edge_sharp(m, e)
                     : k == D_SEAM   ? mesh_edge_seam(m, e)
                     : k == D_CREASE ? mesh_edge_crease(m, e) > 0.0f
                                     : mesh_edge_bweight(m, e) > 0.0f;
        jw_count(&w, k_data_names[k], edge_changed[k], total);
    }
    if (p->smooth || p->auto_smooth > 0) jw_count(&w, "smooth", smooth_changed + auto_faces, mesh_smooth_face_count(m));
    if (p->auto_smooth) {
        if (m->auto_smooth) jw_kfloat(&w, "auto_smooth_deg", floor(TL_RAD2DEG(m->auto_smooth_angle) * 100.0 + 0.5) / 100.0);
        else jw_kbool(&w, "auto_smooth", false);
    }
    if (p->materials) {
        uint32_t total = 0;
        for (uint32_t f = 0; f < m->face_count; f++) total += m->face_mat[f] == p->slot;
        jw_count(&w, "materials", mat_changed, total);
    }
    mcp_jw_shared_with(&w, s, mi, obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
}

static int t_set_mesh_data(McpCall* c) {
    int obj, mi;
    Mesh* m = mcp_need_mesh(c, "object", true, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    DataPlan p;
    memset(&p, 0, sizeof p);
    if (data_plan(c, m, &p) && data_reserve(c, m, &p)) data_apply(c, &p, obj, mi);
    data_plan_free(&p);
    return MCP_DONE;
}

// --- weighted_normal --------------------------------------------------------------------------------------------------
// The mesh's Weighted Normal (mesh.h MeshWeightedNormal, what the Modifiers tab shows) and the faces' strengths.

#define WN_STRENGTH_ENTRIES 8

typedef struct StrengthEntry {
    bool all;
    uint32_t* faces; // NULL with all
    uint32_t n;
    MeshFaceStrength strength;
} StrengthEntry;

// "face_strength": {faces:[...] or all:true, strength} or a list of them (the later ones win). False after mcp_fail.
static bool strength_plan(McpCall* c, const Mesh* m, const JsonValue* v, StrengthEntry* e, int* count) {
    static const char* const keys[] = { "faces", "all", "strength", NULL };
    bool list = v->type == JSON_ARRAY;
    uint32_t n = list ? v->count : 1;
    if (n < 1 || n > WN_STRENGTH_ENTRIES) {
        mcp_fail(c, "\"face_strength\" is {faces or all:true, strength} or a list of 1 to %d of them", WN_STRENGTH_ENTRIES);
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        const JsonValue* o = list ? &v->items[i] : v;
        if (o->type != JSON_OBJECT) {
            mcp_fail(c, "\"face_strength\" is {faces or all:true, strength}, e.g. {\"faces\":[0,1],\"strength\":\"STRONG\"}");
            return false;
        }
        if (!only_keys(c, o, "face_strength", keys)) return false;
        StrengthEntry* s = &e[*count];
        const char* name = json_get_str(o, "strength", "");
        int k = strcmp(name, k_strength_ids[0]) == 0 ? 0 : strcmp(name, k_strength_ids[1]) == 0 ? 1
                : strcmp(name, k_strength_ids[2]) == 0 ? 2 : -1;
        if (k < 0) {
            mcp_fail(c, "face_strength \"strength\" is WEAK, MEDIUM or STRONG");
            return false;
        }
        s->strength = (MeshFaceStrength)k;
        const JsonValue* all = json_get(o, "all");
        const JsonValue* faces = json_get(o, "faces");
        s->all = json_bool(all, false);
        if (s->all == (faces != NULL)) {
            mcp_fail(c, "face_strength takes \"faces\" (face indices) or \"all\":true");
            return false;
        }
        if (faces) {
            if (faces->type != JSON_ARRAY || !faces->count || faces->count > m->face_count) {
                mcp_fail(c, "face_strength \"faces\" is a list of 1 to %u face indices", m->face_count);
                return false;
            }
            s->faces = malloc(sizeof *s->faces * faces->count);
            if (!s->faces) {
                mcp_fail(c, "out of memory");
                return false;
            }
            (*count)++; // the caller frees it from here on
            for (uint32_t f = 0; f < faces->count; f++) {
                const JsonValue* x = &faces->items[f];
                if (x->type != JSON_NUMBER || x->num != floor(x->num) || x->num < 0 || x->num >= m->face_count) {
                    mcp_fail(c, "face_strength faces[%u] is not a face: the mesh has %u faces (0..%u)", f, m->face_count,
                             m->face_count - 1);
                    return false;
                }
                s->faces[f] = (uint32_t)x->num;
            }
            s->n = faces->count;
        } else {
            (*count)++;
        }
    }
    return true;
}

static void weighted_normal_run(McpCall* c, int obj, int mi, StrengthEntry* e, int* entries) {
    static const char* const keys[] = { "object", "enabled", "mode", "weight", "thresh", "keep_sharp", "face_influence",
                                        "face_strength", "topo", NULL };
    if (!only_keys(c, c->args, "weighted_normal", keys)) return;
    Scene* s = c->host->scene;
    Mesh* m = &s->meshes[mi];
    MeshWeightedNormal wn = m->wn;
    if (!wn.on) mesh_wnormal_defaults(&wn);
    const JsonValue* enabled = mcp_arg(c, "enabled");
    const JsonValue* mode = mcp_arg(c, "mode");
    const JsonValue* weight = mcp_arg(c, "weight");
    const JsonValue* thresh = mcp_arg(c, "thresh");
    const JsonValue* flags[2] = { mcp_arg(c, "keep_sharp"), mcp_arg(c, "face_influence") };
    const JsonValue* strength = mcp_arg(c, "face_strength");
    bool settings = mode || weight || thresh || flags[0] || flags[1];
    if (!enabled && !settings && !strength) {
        mcp_fail(c, "nothing to change: give enabled, mode, weight, thresh, keep_sharp, face_influence or face_strength "
                    "(get_object reads the state)");
        return;
    }
    if (enabled && enabled->type != JSON_TRUE && enabled->type != JSON_FALSE) {
        mcp_fail(c, "\"enabled\" is true or false");
        return;
    }
    if (enabled && !json_bool(enabled, false) && settings) {
        mcp_fail(c, "with \"enabled\":false the settings go away with the Weighted Normal: send them without it");
        return;
    }
    if (mode) {
        int k = -1;
        for (int i = 0; i < 3 && mode->type == JSON_STRING; i++)
            if (strcmp(mode->str, k_wn_mode_ids[i]) == 0) k = i;
        if (k < 0) {
            mcp_fail(c, "\"mode\" is FACE_AREA, CORNER_ANGLE or FACE_AREA_WITH_ANGLE");
            return;
        }
        wn.mode = (uint8_t)k;
    }
    if (weight) {
        if (weight->type != JSON_NUMBER || weight->num != floor(weight->num) || weight->num < 1 || weight->num > 100) {
            mcp_fail(c, "\"weight\" is a whole number from 1 to 100 (50: plain weighting)");
            return;
        }
        wn.weight = (int)weight->num;
    }
    if (thresh) {
        if (thresh->type != JSON_NUMBER || !(thresh->num >= 0.0 && thresh->num <= 10.0)) {
            mcp_fail(c, "\"thresh\" is a number from 0 to 10");
            return;
        }
        wn.thresh = (float)thresh->num;
    }
    for (int k = 0; k < 2; k++) {
        if (!flags[k]) continue;
        if (flags[k]->type != JSON_TRUE && flags[k]->type != JSON_FALSE) {
            mcp_fail(c, "\"%s\" is true or false", k ? "face_influence" : "keep_sharp");
            return;
        }
        if (k) wn.face_influence = json_bool(flags[k], false);
        else wn.keep_sharp = json_bool(flags[k], false);
    }
    wn.on = enabled ? json_bool(enabled, false) : settings || m->wn.on;
    if (strength && !strength_plan(c, m, strength, e, entries)) return;
    bool write_strength = false;
    for (int i = 0; i < *entries; i++) write_strength |= e[i].strength != MESH_STRENGTH_MEDIUM;
    if (write_strength && !m->fflag && !(m->fflag = calloc(m->face_cap ? m->face_cap : 1, 1))) {
        mcp_fail(c, "out of memory");
        return;
    }
    // everything checked: write
    uint32_t changed_faces = 0;
    for (int i = 0; i < *entries; i++) {
        uint32_t n = e[i].all ? m->face_count : e[i].n;
        for (uint32_t k = 0; k < n; k++) {
            uint32_t f = e[i].all ? k : e[i].faces[k];
            if (mesh_face_strength(m, f) == e[i].strength) continue;
            mesh_set_face_strength(m, f, e[i].strength);
            changed_faces++;
        }
    }
    // an off Weighted Normal has no settings (the file does not keep them)
    bool changed_wn = wn.on != m->wn.on || (wn.on && (wn.mode != m->wn.mode || wn.weight != m->wn.weight || wn.thresh != m->wn.thresh ||
                                                      wn.keep_sharp != m->wn.keep_sharp || wn.face_influence != m->wn.face_influence));
    if (changed_wn || changed_faces) {
        MeshWeightedNormal next = changed_wn ? wn : m->wn;
        mesh_set_wnormal(m, &next); // also the render normals after the strengths
        m->overlay_dirty = true;
        scene_evaluate(s, -1);
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "weighted_normal %s", s->objects[obj].name);
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    mcp_jw_weighted_normal(&w, m);
    if (strength) jw_kint(&w, "changed_faces", changed_faces);
    const char* warn[2];
    int nw = 0;
    if (strength && (!m->wn.on || !m->wn.face_influence))
        warn[nw++] = "the face strengths only count with the Weighted Normal on and face_influence true";
    if (m->wn.on && m->face_count && !mesh_smooth_face_count(m))
        warn[nw++] = "every face is flat: it is made for smooth shading (set_mesh_data smooth {all:true,value:true} or auto_smooth)";
    if (nw) {
        jw_key(&w, "warnings");
        jw_arr_begin(&w);
        for (int i = 0; i < nw; i++) jw_str(&w, warn[i]);
        jw_arr_end(&w);
    }
    mcp_jw_shared_with(&w, s, mi, obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
}

static int t_weighted_normal(McpCall* c) {
    int obj, mi;
    Mesh* m = mcp_need_mesh(c, "object", true, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    StrengthEntry e[WN_STRENGTH_ENTRIES];
    memset(e, 0, sizeof e);
    int entries = 0;
    weighted_normal_run(c, obj, mi, e, &entries);
    for (int i = 0; i < entries; i++) free(e[i].faces);
    return MCP_DONE;
}

// --- The table --------------------------------------------------------------------------------------------------------

static const McpToolInfo k_mesh_tools[] = {
    { "get_mesh", "Get mesh",
      "Reads a mesh object's base mesh; evaluated:true reads what is drawn instead (shape keys, modifiers, armature pose): to check, "
      "its indices are not for writing (no topo, no selection). what=summary: counts, topo, flags, bounds. what=verts|edges|faces: a page "
      "(start, count; next is null at the end). Fields: verts co(flat xyz)|sel|normal; edges verts(flat pairs)|sharp|seam|crease|bevel_weight; "
      "faces verts|uv|smooth|material|normal|center|strength (the strong and weak faces). what=shape_keys: the keys (value, range, relative_to); verts with shape_key: co of that key's shape. Keep \"topo\": the tools that take indices check it.",
      "{\"type\":\"object\",\"properties\":{\"object\":{\"type\":\"string\"},\"what\":{\"type\":\"string\",\"enum\":[\"summary\",\"verts\",\"edges\",\"faces\",\"shape_keys\"]},\"shape_key\":{\"type\":\"string\"},"
      "\"start\":{\"type\":\"integer\"},\"count\":{\"type\":\"integer\",\"description\":\"default 1000, at most 50000\"},"
      "\"fields\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"space\":{\"type\":\"string\",\"enum\":[\"local\",\"world\"]},"
      "\"evaluated\":{\"type\":\"boolean\",\"description\":\"with modifiers and pose, at most 1000000 vertices\"},"
      "\"topo\":{\"type\":\"integer\"}},\"required\":[\"object\"]}",
      false, false, false, t_get_mesh },
    { "create_mesh", "Create mesh",
      "Makes a new mesh object from vertices and faces in one call (one undo step). verts: flat [x,y,z,...] in the mesh's own space, meters, "
      "Z up. faces: [[a,b,c,d],...] (counter-clockwise seen from outside) or {sizes,idx}. edges: loose edges flat [a,b,...]. uv: flat [u,v,...] "
      "one per face corner. smooth: true or face indices. materials: slot per face. rotation in degrees. Refused meshes change nothing; "
      "\"warnings\" lists odd but accepted geometry. Limits per call: 500000 vertices, 16 MB of JSON.",
      "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"verts\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},"
      "\"faces\":{\"description\":\"[[a,b,c,...],...] or {sizes:[...],idx:[...]}\"},\"edges\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},"
      "\"uv\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"smooth\":{\"description\":\"true or [face indices]\"},"
      "\"materials\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},\"location\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},"
      "\"rotation\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"scale\":{\"description\":\"[x,y,z] or one number\"},"
      "\"material\":{\"type\":\"string\"},\"collection\":{\"type\":\"string\"}},\"required\":[\"verts\"]}",
      true, false, false, t_create_mesh },
    { "set_mesh_verts", "Move vertices",
      "Moves many vertices of a mesh object in one call (one undo step, no rebuild: indices and topo stay). co: flat [x,y,z,...], one triple "
      "per vertex: the ones in \"indices\", or consecutive from \"start\" (default 0). offset=true adds co to the positions. space: local "
      "(default) or world. At most 500000 per call.",
      "{\"type\":\"object\",\"properties\":{\"object\":{\"type\":\"string\"},\"co\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},"
      "\"start\":{\"type\":\"integer\"},\"indices\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},\"offset\":{\"type\":\"boolean\"},"
      "\"space\":{\"type\":\"string\",\"enum\":[\"local\",\"world\"]},\"topo\":{\"type\":\"integer\"}},\"required\":[\"object\",\"co\"]}",
      true, false, false, t_set_mesh_verts },
    { "set_mesh_data", "Set mesh data",
      "Sets edge and face data of a mesh object in one call (one undo step). sharp|seam: {edges|pairs, value=true, exclusive} (exclusive: clears "
      "the other edges first). crease|bevel_weight: {edges|pairs, value|values 0..1}. smooth: {faces|all:true, value}. auto_smooth: degrees or "
      "false. materials: {faces, slot} (changes \"topo\"). edges are get_mesh's indices; pairs are flat vertex pairs.",
      "{\"type\":\"object\",\"properties\":{\"object\":{\"type\":\"string\"},\"sharp\":{\"type\":\"object\"},\"seam\":{\"type\":\"object\"},"
      "\"crease\":{\"type\":\"object\"},\"bevel_weight\":{\"type\":\"object\"},\"smooth\":{\"type\":\"object\"},"
      "\"auto_smooth\":{\"description\":\"degrees or false\"},\"materials\":{\"type\":\"object\"},\"topo\":{\"type\":\"integer\"}},"
      "\"required\":[\"object\"]}",
      true, false, false, t_set_mesh_data },
    { "weighted_normal", "Weighted Normal",
      "Blender's Weighted Normal, here a setting of the mesh (not a modifier of the stack): the corner normals weighted by face "
      "area, corner angle or both, so big flat faces stay flat beside bevels (hard surface; faces smooth or auto_smooth). Any "
      "setting turns it on (Blender's defaults: FACE_AREA, weight 50, thresh 0.01, both options off); enabled:false removes it. "
      "face_influence: only the strongest faces around a vertex count. face_strength: {faces or all:true, strength "
      "WEAK|MEDIUM|STRONG} or a list. One undo step; get_object and get_mesh read the state.",
      "{\"type\":\"object\",\"properties\":{\"object\":{\"type\":\"string\"},\"enabled\":{\"type\":\"boolean\"},"
      "\"mode\":{\"type\":\"string\",\"enum\":[\"FACE_AREA\",\"CORNER_ANGLE\",\"FACE_AREA_WITH_ANGLE\"]},"
      "\"weight\":{\"type\":\"integer\",\"description\":\"1 to 100, default 50\"},\"thresh\":{\"type\":\"number\",\"description\":\"0 to 10\"},"
      "\"keep_sharp\":{\"type\":\"boolean\"},\"face_influence\":{\"type\":\"boolean\"},"
      "\"face_strength\":{\"description\":\"{faces:[...] or all:true, strength} or a list of them\"},\"topo\":{\"type\":\"integer\"}},"
      "\"required\":[\"object\"]}",
      true, false, false, t_weighted_normal },
};

McpToolTable mcp_tools_mesh_table(void) { return (McpToolTable){ k_mesh_tools, (int)(sizeof k_mesh_tools / sizeof k_mesh_tools[0]) }; }
