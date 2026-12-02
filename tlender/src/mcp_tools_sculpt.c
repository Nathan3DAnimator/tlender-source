// MCP tools, F8: the sculpt tools (mcp_tool_util.h, mcp_sculpt.h). F8a: sculpt_stroke and sculpt_mask. F8b: sculpt_filter
// and remesh. No view, no mouse, no GPU: each call that sculpts builds a SculptSession of its own that never reorders the mesh and is never drawn.
#include "mcp_tool_util.h"

#include "mcp_mesh.h"
#include "mcp_sculpt.h"
#include "mesh.h"
#include "mesh_attr.h"
#include "mesh_undo.h"
#include "scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Vertex updates of one stroke (dabs x vertices of the tree's leaves under the brush x symmetry passes): a few seconds
// of the main thread at most.
#define SCULPT_MAX_WORK 2.0e8

// remesh, estimated before anything is allocated (besides MCP_REMESH_MAX_VOXELS): the faces of the result (as many as
// the other mesh tools build) and the (voxel block, triangle) pairs of the narrow band (~16 bytes each: large triangles
// over a fine grid reach many blocks).
#define REMESH_MAX_FACES ((double)MCP_MESH_MAX_FACES)
#define REMESH_MAX_PAIRS 2.0e7

#define S_OBJ "{\"type\":\"object\",\"properties\":{"
#define REQ(list) "},\"required\":[" list "]}"
#define P_STR(n, d) "\"" n "\":{\"type\":\"string\",\"description\":\"" d "\"}"
#define P_NUM(n, d) "\"" n "\":{\"type\":\"number\",\"description\":\"" d "\"}"
#define P_BOOL(n, d) "\"" n "\":{\"type\":\"boolean\",\"description\":\"" d "\"}"
#define P_ANY(n, d) "\"" n "\":{\"description\":\"" d "\"}"

#define BRUSH_LIST "draw draw_sharp clay clay_strips clay_thumb layer inflate blob crease smooth flatten fill scrape pinch " \
                   "grab snake_hook thumb nudge elastic_deform mask paint"
#define MASK_OPS "clear fill invert smooth sharpen grow shrink contrast_up contrast_down cavity"

static bool known_keys(McpCall* c, const char* tool, const char* what, const JsonValue* v, const char* const* keys) {
    for (uint32_t i = 0; i < v->count; i++) {
        bool known = false;
        for (int k = 0; keys[k]; k++) known |= strcmp(v->members[i].key, keys[k]) == 0;
        if (!known) {
            char list[240] = "";
            for (int k = 0; keys[k]; k++) snprintf(list + strlen(list), sizeof list - strlen(list), " %s", keys[k]);
            mcp_fail(c, "%s%s has no \"%.40s\"; it takes:%s", tool, what, v->members[i].key, list);
            return false;
        }
    }
    return true;
}

// A number argument within lo..hi; *out keeps its value when the key is missing. False after mcp_fail.
static bool number_in(McpCall* c, const JsonValue* v, const char* what, double lo, double hi, const char* hint, float* out) {
    if (!v) return true;
    if (v->type != JSON_NUMBER || !(v->num >= lo && v->num <= hi)) {
        mcp_fail(c, "\"%s\" is a number from %g to %g%s", what, lo, hi, hint);
        return false;
    }
    *out = (float)v->num;
    return true;
}

// The scale of the object's world matrix as one number (radius and distances between world and mesh space); *uneven
// when its axes differ.
static float matrix_scale(const mat4* m, bool* uneven) {
    float len[3], lo = 1e30f, hi = 0.0f;
    for (int a = 0; a < 3; a++) {
        const float* col = m->m + 4 * a;
        len[a] = v3_len(v3(col[0], col[1], col[2]));
        lo = fminf(lo, len[a]);
        hi = fmaxf(hi, len[a]);
    }
    if (uneven) *uneven = hi > lo * 1.01f;
    return cbrtf(len[0] * len[1] * len[2]);
}

static void jw_warnings(JsonWriter* w, char (*list)[256], int n) {
    if (!n) return;
    jw_key(w, "warnings");
    jw_arr_begin(w);
    for (int i = 0; i < n; i++) jw_str(w, list[i]);
    jw_arr_end(w);
}

static uint32_t masked_count(const Mesh* m) {
    const float* mask = sculpt_mask(m);
    uint32_t n = 0;
    for (uint32_t v = 0; mask && v < m->vert_count; v++) n += mask[v] > 0.0f;
    return n;
}

// A copy of an array (NULL source: NULL, and that is not a failure).
static bool keep_copy(const void* p, size_t bytes, void** out) {
    *out = NULL;
    if (!p) return true;
    *out = malloc(bytes ? bytes : 1);
    if (*out) memcpy(*out, p, bytes);
    return *out != NULL;
}

// --- sculpt_stroke ----------------------------------------------------------------------------------------------------

static bool arg_symmetry(McpCall* c, uint8_t* out) {
    *out = 0;
    const JsonValue* v = mcp_arg(c, "symmetry");
    if (!v) return true;
    bool ok = v->type == JSON_STRING;
    if (ok && strcmp(v->str, "none") != 0)
        for (const char* p = v->str; ok && *p; p++) {
            int axis = *p == 'x' || *p == 'X' ? 1 : *p == 'y' || *p == 'Y' ? 2 : *p == 'z' || *p == 'Z' ? 4 : 0;
            ok = axis && !(*out & axis);
            *out |= (uint8_t)axis;
        }
    if (!ok) mcp_fail(c, "\"symmetry\" is the mirrored axes of the mesh: \"x\", \"y\", \"z\", \"xy\", \"xz\", \"yz\", \"xyz\" or \"none\"");
    return ok;
}

static float srgb_to_linear_value(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }

static uint32_t leaf_verts(const SculptSession* ss, int* leaves, vec3 at, float radius) {
    int n = sculpt_nodes_in_sphere(ss, at, radius, NULL, leaves, ss->node_count);
    if (n > ss->node_count) n = ss->node_count;
    uint32_t total = 0;
    for (int i = 0; i < n; i++) total += ss->nodes[leaves[i]].vert_count;
    return total;
}

// The vertex updates the planned stroke costs (stops once past the limit); 0 without memory too.
static double stroke_work(const SculptSession* ss, const SculptBrush* b, int type, const McpSculptPlan* plan, int passes) {
    if (type == SB_ELASTIC_DEFORM) return (double)ss->m->vert_count * plan->count * passes;
    int* leaves = malloc(sizeof *leaves * (size_t)(ss->node_count ? ss->node_count : 1));
    if (!leaves) return 0.0;
    double work = 0.0;
    float radius = plan->dabs[0].radius;
    if (type == SB_GRAB) { // what was under the brush at the start, at every dab
        work = (double)leaf_verts(ss, leaves, plan->dabs[0].location, radius) * plan->count * passes;
    } else {
        float qr = radius * (type == SB_CLAY_STRIPS ? 2.1f : 1.0f);
        if (b->normal_radius > 1.0f) qr = fmaxf(qr, radius * b->normal_radius);
        for (uint32_t i = 0; i < plan->count && work <= SCULPT_MAX_WORK; i++)
            work += (double)leaf_verts(ss, leaves, plan->dabs[i].location, qr) * passes;
    }
    free(leaves);
    return work;
}

static int t_sculpt_stroke(McpCall* c) {
    static const char* const keys[] = { "object", "brush", "points", "pressure", "radius", "strength", "invert", "hardness",
                                        "spacing", "autosmooth", "symmetry", "space", "color", "topo", NULL };
    if (!known_keys(c, "sculpt_stroke", "", c->args, keys)) return MCP_DONE;
    Scene* s = c->host->scene;
    int obj = -1, mi = -1;
    Mesh* m = mcp_need_mesh(c, "object", false, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    const char* name = s->objects[obj].name;
    if (!m->face_count) return mcp_fail(c, "\"%s\" has no faces: sculpting needs a surface (create_mesh with faces)", name);
    const char* id = mcp_arg_str(c, "brush", NULL);
    int type = id ? sculpt_brush_from_id(id) : -1;
    if (type < 0 || !mcp_sculpt_brush_ok(type))
        return mcp_fail(c, "\"brush\" is one of: " BRUSH_LIST " (the other brushes of Sculpt Mode need a view or a drag of their own)");
    bool grab_like = mcp_sculpt_grab_like(type);
    bool world = false;
    mat4 to_world, to_local;
    if (!mcp_arg_space(c, s, obj, &world, &to_world, &to_local)) return MCP_DONE;
    bool uneven = false;
    float scale = world ? matrix_scale(&to_world, &uneven) : 1.0f;

    SculptSettings set; // the call's own: the person's brushes (Scene.sculpt) are not read or written
    sculpt_settings_defaults(&set);
    SculptBrush* b = &set.brush[type];
    float radius = 0.0f, strength = b->strength, hardness = b->hardness, spacing = b->spacing / 100.0f, autosmooth = 0.0f;
    if (!mcp_arg(c, "radius"))
        return mcp_fail(c, "\"radius\" is required: the brush's radius in %s units (measure gives the object's size)", world ? "scene" : "mesh");
    if (!number_in(c, mcp_arg(c, "radius"), "radius", 1e-5, MCP_MESH_MAX_COORD, "", &radius) ||
        !number_in(c, mcp_arg(c, "strength"), "strength", 0.0, MCP_SCULPT_MAX_STRENGTH,
                   " (to dig or take away use \"invert\": true)", &strength) ||
        !number_in(c, mcp_arg(c, "hardness"), "hardness", 0.0, 1.0, "", &hardness) ||
        !number_in(c, mcp_arg(c, "spacing"), "spacing", 0.02, 2.0, " (a fraction of the diameter between dabs; 0.1 = 10%)", &spacing) ||
        !number_in(c, mcp_arg(c, "autosmooth"), "autosmooth", 0.0, 1.0, "", &autosmooth))
        return MCP_DONE;
    uint8_t symmetry = 0;
    if (!arg_symmetry(c, &symmetry)) return MCP_DONE;
    const JsonValue* color = mcp_arg(c, "color");
    if (color) {
        if (type != SB_PAINT) return mcp_fail(c, "\"color\" is only for brush paint (it paints the vertex colors)");
        bool ok = color->type == JSON_ARRAY && color->count == 3;
        for (int k = 0; ok && k < 3; k++) {
            ok = color->items[k].type == JSON_NUMBER && color->items[k].num >= 0.0 && color->items[k].num <= 1.0;
            if (ok) set.paint_color[k] = srgb_to_linear_value((float)color->items[k].num);
        }
        if (!ok) return mcp_fail(c, "\"color\" is [r,g,b], each 0 to 1 (sRGB, as a color picker shows)");
    }
    float local_radius = radius / scale;
    set.tool = type;
    set.symmetry = symmetry;
    b->size_scene = true;
    b->unprojected = local_radius;
    b->strength = strength;
    b->hardness = hardness;
    b->spacing = spacing * 100.0f;
    b->autosmooth = autosmooth;

    float* pts = NULL;
    float* pressure = NULL;
    uint32_t n = 0, np = 0;
    vec3* before = NULL;
    void* mask_before = NULL;
    void* color_before = NULL;
    SculptSession* ss = NULL;
    McpSculptPlan plan = { NULL, 0, UINT32_MAX, 0.0f };
    if (!mcp_arg_floats(c, "points", 3, MCP_SCULPT_MAX_POINTS, &pts, &n) || !n) {
        if (!c->error) mcp_fail(c, "\"points\" is required: a flat array [x,y,z, x,y,z, ...] of places on the surface, in stroke order");
        goto done;
    }
    if (mcp_arg(c, "pressure")) {
        if (!mcp_arg_floats(c, "pressure", 1, MCP_SCULPT_MAX_POINTS, &pressure, &np)) goto done;
        if (np != n) {
            mcp_fail(c, "\"pressure\" has %u values for %u points: one per point", np, n);
            goto done;
        }
        for (uint32_t i = 0; i < np; i++)
            if (pressure[i] < 0.0f || pressure[i] > 1.0f) {
                mcp_fail(c, "pressure[%u] is %g: 0 to 1", i, pressure[i]);
                goto done;
            }
    }
    if (grab_like && n < 2) {
        mcp_fail(c, "brush %s drags what is under the first point along the path: give at least 2 points (where to grab, where to take it)",
                 sculpt_brush_id(type));
        goto done;
    }
    vec3* path = (vec3*)pts;
    if (world)
        for (uint32_t i = 0; i < n; i++) {
            path[i] = mat4_mul_point(to_local, path[i]);
            if (!(fabsf(path[i].x) <= MCP_MESH_MAX_COORD && fabsf(path[i].y) <= MCP_MESH_MAX_COORD && fabsf(path[i].z) <= MCP_MESH_MAX_COORD)) {
                mcp_fail(c, "points[%u] falls outside the mesh's range (1e6) in its own space", i);
                goto done;
            }
        }
    double length = 0.0, dab_step = (double)spacing * 2.0 * local_radius;
    for (uint32_t i = 1; i < n; i++) length += v3_len(v3_sub(path[i], path[i - 1]));
    if (length / dab_step + 2.0 > MCP_SCULPT_MAX_DABS) {
        mcp_fail(c, "the stroke is about %.0f dabs (the limit is %u): use fewer points, a larger spacing or a larger radius, or split it in several calls",
                 length / dab_step + 1.0, MCP_SCULPT_MAX_DABS);
        goto done;
    }
    ss = sculpt_session_create(m, obj, false); // false: the vertex and face order stays (the AI's indices)
    if (!ss) {
        mcp_fail(c, "out of memory preparing the mesh for sculpting");
        goto done;
    }
    if (!mcp_sculpt_plan(ss, path, pressure, n, local_radius, spacing, grab_like, 0.0f, &plan)) {
        if (plan.far_point == UINT32_MAX) {
            mcp_fail(c, "the stroke could not be planned (no memory, or over %u dabs): use fewer points or a larger spacing", MCP_SCULPT_MAX_DABS);
            goto done;
        }
        // is it the given point that is far, or the straight line to it from the one before?
        uint32_t p = plan.far_point;
        vec3 hit;
        if (mcp_sculpt_snap(ss, path[p], MCP_SCULPT_SNAP_FACTOR * local_radius, &hit, NULL, NULL))
            mcp_fail(c, "the straight line from points[%u] to points[%u] goes %.3g m away from the surface (radius %g): add points between them, on the mesh",
                     p ? p - 1 : 0, p, plan.far_dist * scale, radius);
        else
            mcp_fail(c, "points[%u] is %.3g m from the surface (radius %g): put the points on the mesh, at most %g radii away (raycast and get_mesh give "
                        "surface points; check \"space\")",
                     p, plan.far_dist * scale, radius, MCP_SCULPT_SNAP_FACTOR);
        goto done;
    }
    int passes = 1 << ((symmetry & 1) + ((symmetry >> 1) & 1) + ((symmetry >> 2) & 1));
    double work = stroke_work(ss, b, type, &plan, passes);
    if (work > SCULPT_MAX_WORK) {
        mcp_fail(c, "the stroke is too heavy: over %.0f vertex updates (%u dabs x the vertices under the brush x %d symmetry passes): use fewer "
                    "points, a larger spacing or a smaller radius, or split it in several calls",
                 SCULPT_MAX_WORK, plan.count, passes);
        goto done;
    }
    bool had_colors = sculpt_polypaint_colors(m) != NULL;
    if (!keep_copy(m->co, sizeof *m->co * m->vert_count, (void**)&before) ||
        !keep_copy(sculpt_mask(m), sizeof(float) * m->vert_count, &mask_before) ||
        (type == SB_PAINT && !keep_copy(sculpt_polypaint_colors(m), sizeof(float) * 4 * m->vert_count, &color_before)) || !before) {
        mcp_fail(c, "out of memory");
        goto done;
    }

    SculptStrokeState st;
    sculpt_stroke_begin(ss, &st, &set, type, mcp_arg_bool(c, "invert", false), false);
    for (uint32_t i = 0; i < plan.count; i++) sculpt_stroke_dab(ss, &st, &set, &plan.dabs[i]);
    sculpt_stroke_end(ss, &st); // updates the tree and the mesh's render data (positions only: no rebuild)
    sculpt_session_sync_mesh(ss);

    // a vertex gone to infinity (a degenerate mesh): the positions go back, the call fails
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (!(fabsf(m->co[v].x) <= 1e7f && fabsf(m->co[v].y) <= 1e7f && fabsf(m->co[v].z) <= 1e7f)) {
            memcpy(m->co, before, sizeof *m->co * m->vert_count);
            mesh_update_positions(m);
            mcp_fail(c, "the stroke threw vertex %u out of range, so nothing was changed: use a lower strength (check the mesh with measure)", v);
            goto done;
        }

    McpSculptReport rep = { 0 };
    rep.dabs = plan.count;
    mcp_sculpt_report(m, before, m->vert_count, &rep);
    const float* mask = sculpt_mask(m);
    uint32_t mask_changed = 0, painted = 0;
    for (uint32_t v = 0; mask && v < m->vert_count; v++)
        mask_changed += mask[v] != (mask_before ? ((const float*)mask_before)[v] : 0.0f);
    const float* colors = type == SB_PAINT ? sculpt_polypaint_colors(m) : NULL;
    for (uint32_t v = 0; colors && v < m->vert_count; v++) {
        static const float white[4] = { 1, 1, 1, 1 };
        painted += memcmp(colors + 4 * v, color_before ? (const float*)color_before + 4 * v : white, sizeof white) != 0;
    }
    // a color attribute the call had to make is a change too, even with nothing painted on it
    bool changed = memcmp(before, m->co, sizeof *before * m->vert_count) != 0 || mask_changed || painted || (colors && !had_colors);
    if (changed) {
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "sculpt_stroke %s", name);
    }
    // the answer in the asked space
    vec3 bmin = rep.bmin, bmax = rep.bmax, max_at = rep.max_at;
    float max_move = rep.max_move;
    if (world) {
        max_move = 0.0f;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(to_world, m->co[v]);
            bmin = v ? v3_min(bmin, p) : p;
            bmax = v ? v3_max(bmax, p) : p;
            float d = v3_len(v3_sub(p, mat4_mul_point(to_world, before[v])));
            if (d > max_move) max_move = d, max_at = p;
        }
    }
    char warnings[4][256];
    int nw = 0;
    if (!changed)
        snprintf(warnings[nw++], 256, "nothing changed: look at the mask (sculpt_mask op clear), strength and pressure above 0, and whether the "
                                      "mesh has vertices within the radius (a coarse mesh needs more vertices: mesh_op subdivide)");
    if (m->sk && rep.moved)
        snprintf(warnings[nw++], 256, "the mesh has shape keys: the Basis was sculpted; the other keys keep their offsets from it");
    if (uneven)
        snprintf(warnings[nw++], 256, "the object's scale differs between axes: the brush is round in the mesh's own space, its radius the average scale's");

    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", name);
    jw_kstr(&w, "brush", sculpt_brush_id(type));
    jw_kstr(&w, "space", world ? "world" : "local");
    jw_kint(&w, "dabs", rep.dabs);
    jw_kint(&w, "moved", rep.moved);
    jw_key(&w, "max_move");
    mcp_jw_num(&w, max_move);
    if (rep.moved) mcp_jw_kv3(&w, "max_at", max_at);
    jw_key(&w, "bounds");
    jw_obj_begin(&w);
    mcp_jw_kv3(&w, "min", bmin);
    mcp_jw_kv3(&w, "max", bmax);
    jw_obj_end(&w);
    if (type == SB_MASK) {
        jw_kint(&w, "mask_changed", mask_changed);
        jw_kint(&w, "masked", masked_count(m));
    }
    if (type == SB_PAINT) jw_kint(&w, "painted", painted);
    jw_kint(&w, "topo", m->topo_stamp);
    mcp_jw_shared_with(&w, s, mi, obj);
    jw_warnings(&w, warnings, nw);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
done:
    mcp_sculpt_plan_free(&plan);
    sculpt_session_free(ss);
    free(before);
    free(mask_before);
    free(color_before);
    free(pts);
    free(pressure);
    return MCP_DONE;
}

// --- sculpt_mask ------------------------------------------------------------------------------------------------------

static bool arg_mode(McpCall* c, int* mode) {
    *mode = MCP_MASK_SET;
    const JsonValue* v = mcp_arg(c, "mode");
    if (!v) return true;
    if (v->type == JSON_STRING) {
        if (strcmp(v->str, "set") == 0) return true;
        if (strcmp(v->str, "add") == 0) return *mode = MCP_MASK_ADD, true;
        if (strcmp(v->str, "subtract") == 0) return *mode = MCP_MASK_SUBTRACT, true;
    }
    mcp_fail(c, "\"mode\" is set (default), add (the larger of the two) or subtract (takes the mask away)");
    return false;
}

// The answer of every sculpt_mask call, and its undo step when something changed.
static void mask_answer(McpCall* c, Mesh* m, int obj, int mi, uint32_t changed) {
    Scene* s = c->host->scene;
    if (changed) {
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "sculpt_mask %s", s->objects[obj].name);
    }
    char warnings[1][256];
    if (!changed) snprintf(warnings[0], 256, "nothing changed: the mask already was like that (or no vertex was in reach)");
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_kint(&w, "changed", changed);
    jw_kint(&w, "masked", masked_count(m));
    jw_kint(&w, "topo", m->topo_stamp);
    mcp_jw_shared_with(&w, s, mi, obj);
    jw_warnings(&w, warnings, changed ? 0 : 1);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
}

static int t_sculpt_mask(McpCall* c) {
    static const char* const keys[] = { "object", "op", "sphere", "verts", "values", "value", "mode", "space", "topo", NULL };
    if (!known_keys(c, "sculpt_mask", "", c->args, keys)) return MCP_DONE;
    Scene* s = c->host->scene;
    int obj = -1, mi = -1;
    Mesh* m = mcp_need_mesh(c, "object", false, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    const JsonValue *op = mcp_arg(c, "op"), *sphere = mcp_arg(c, "sphere"), *verts = mcp_arg(c, "verts");
    if (!!op + !!sphere + !!verts != 1)
        return mcp_fail(c, "give exactly one of \"op\" (" MASK_OPS "), \"sphere\" {center, radius, value, hardness} or \"verts\" with value or values");
    if (!verts && (mcp_arg(c, "values") || mcp_arg(c, "value")))
        return mcp_fail(c, "\"value\" and \"values\" go with \"verts\" (a sphere has its own \"value\" inside it)");
    if (!sphere && mcp_arg(c, "space")) return mcp_fail(c, "\"space\" goes with \"sphere\"");

    if (op) {
        static const char* const names[] = { "clear", "fill", "invert", "smooth", "sharpen", "grow", "shrink", "contrast_up",
                                             "contrast_down", "cavity" };
        static const int ops[] = { SMASK_CLEAR, SMASK_FILL, SMASK_INVERT, SMASK_SMOOTH, SMASK_SHARPEN, SMASK_GROW, SMASK_SHRINK,
                                   SMASK_CONTRAST_UP, SMASK_CONTRAST_DOWN, SMASK_FROM_CAVITY };
        int found = -1;
        for (int i = 0; i < 10; i++)
            if (op->type == JSON_STRING && strcmp(op->str, names[i]) == 0) found = i;
        if (found < 0) return mcp_fail(c, "\"op\" is one of: " MASK_OPS);
        if (mcp_arg(c, "mode")) return mcp_fail(c, "\"mode\" goes with \"sphere\" or \"verts\": an op rewrites the whole mask");
        if (!m->face_count) return mcp_fail(c, "\"%s\" has no faces: the mask operations need a surface", s->objects[obj].name);
        // clearing a mesh that has no mask makes nothing
        if (ops[found] == SMASK_CLEAR && !sculpt_mask(m)) {
            mask_answer(c, m, obj, mi, 0);
            return MCP_DONE;
        }
        SculptSession* ss = sculpt_session_create(m, obj, false);
        if (!ss || !sculpt_mask_ensure(m)) {
            sculpt_session_free(ss);
            return mcp_fail(c, "out of memory");
        }
        uint32_t changed = sculpt_mask_op(ss, ops[found], 0); // bumps the mesh's sculpt data revision once when it changed
        sculpt_session_free(ss);
        mask_answer(c, m, obj, mi, changed);
        return MCP_DONE;
    }

    int mode;
    if (!arg_mode(c, &mode)) return MCP_DONE;
    if (sphere) {
        static const char* const sphere_keys[] = { "center", "radius", "value", "hardness", NULL };
        if (sphere->type != JSON_OBJECT) return mcp_fail(c, "\"sphere\" is {\"center\":[x,y,z], \"radius\":r, \"value\":1, \"hardness\":0.5}");
        if (!known_keys(c, "sculpt_mask", " sphere", sphere, sphere_keys)) return MCP_DONE;
        const JsonValue* at = json_get(sphere, "center");
        vec3 center = v3(0, 0, 0);
        bool ok = at && at->type == JSON_ARRAY && at->count == 3;
        for (int k = 0; ok && k < 3; k++) {
            ok = at->items[k].type == JSON_NUMBER && fabs(at->items[k].num) <= MCP_MESH_MAX_COORD;
            if (ok) (&center.x)[k] = (float)at->items[k].num;
        }
        if (!ok) return mcp_fail(c, "\"sphere\".center is [x,y,z]");
        float radius = 0.0f, value = 1.0f, hardness = 0.5f;
        if (!json_get(sphere, "radius")) return mcp_fail(c, "\"sphere\".radius is required");
        if (!number_in(c, json_get(sphere, "radius"), "sphere.radius", 1e-5, MCP_MESH_MAX_COORD, "", &radius) ||
            !number_in(c, json_get(sphere, "value"), "sphere.value", 0.0, 1.0, "", &value) ||
            !number_in(c, json_get(sphere, "hardness"), "sphere.hardness", 0.0, 1.0, "", &hardness))
            return MCP_DONE;
        bool world = false;
        mat4 to_world, to_local;
        if (!mcp_arg_space(c, s, obj, &world, &to_world, &to_local)) return MCP_DONE;
        if (world) {
            center = mat4_mul_point(to_local, center);
            radius /= matrix_scale(&to_world, NULL);
        }
        mask_answer(c, m, obj, mi, mcp_mask_sphere(m, center, radius, value, hardness, mode));
        return MCP_DONE;
    }

    uint32_t* idx = NULL;
    float* values = NULL;
    uint32_t n = 0, nv = 0;
    float value = 0.0f;
    if (!mcp_arg_indices(c, "verts", m->vert_count, m->vert_count, true, &idx, &n)) goto done;
    const JsonValue *one = mcp_arg(c, "value"), *many = mcp_arg(c, "values");
    if (!one == !many) {
        mcp_fail(c, "with \"verts\" give \"value\" (one for all) or \"values\" (one per vertex), 0 to 1");
        goto done;
    }
    if (one && !number_in(c, one, "value", 0.0, 1.0, "", &value)) goto done;
    if (many) {
        if (!mcp_arg_floats(c, "values", 1, MCP_MESH_MAX_VERTS, &values, &nv)) goto done;
        if (nv != n) {
            mcp_fail(c, "\"values\" has %u numbers for %u vertices: one per vertex", nv, n);
            goto done;
        }
        for (uint32_t i = 0; i < nv; i++)
            if (values[i] < 0.0f || values[i] > 1.0f) {
                mcp_fail(c, "values[%u] is %g: 0 to 1", i, values[i]);
                goto done;
            }
    }
    if (n && !sculpt_data_get(m)) {
        mcp_fail(c, "out of memory");
        goto done;
    }
    mask_answer(c, m, obj, mi, mcp_mask_verts(m, idx, n, values, value, mode));
done:
    free(idx);
    free(values);
    return MCP_DONE;
}

// --- sculpt_filter ----------------------------------------------------------------------------------------------------

#define FILTER_LIST "smooth scale inflate sphere random relax relax_face_sets surface_smooth sharpen enhance_details erase_displacement"
static const char* const k_filters[SFILTER_COUNT] = { "smooth", "scale", "inflate", "sphere", "random", "relax", "relax_face_sets",
                                                      "surface_smooth", "sharpen", "enhance_details", "erase_displacement" };

static int t_sculpt_filter(McpCall* c) {
    static const char* const keys[] = { "object", "type", "strength", "iterations", "topo", NULL };
    if (!known_keys(c, "sculpt_filter", "", c->args, keys)) return MCP_DONE;
    Scene* s = c->host->scene;
    int obj = -1, mi = -1;
    Mesh* m = mcp_need_mesh(c, "object", false, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    const char* name = s->objects[obj].name;
    if (!m->face_count) return mcp_fail(c, "\"%s\" has no faces: the mesh filters need a surface", name);
    const char* id = mcp_arg_str(c, "type", "");
    int type = -1;
    for (int i = 0; i < SFILTER_COUNT; i++)
        if (strcmp(id, k_filters[i]) == 0) type = i;
    if (type < 0) return mcp_fail(c, "\"type\" is one of: " FILTER_LIST);
    float strength = 0.5f;
    if (!number_in(c, mcp_arg(c, "strength"), "strength", -MCP_SCULPT_MAX_STRENGTH, MCP_SCULPT_MAX_STRENGTH, "", &strength))
        return MCP_DONE;
    bool iterative = type == SFILTER_SMOOTH || type == SFILTER_RELAX || type == SFILTER_RELAX_FSETS || type == SFILTER_SURFACE_SMOOTH;
    int iterations = 1;
    const JsonValue* it = mcp_arg(c, "iterations");
    if (it) {
        if (it->type != JSON_NUMBER || !(it->num >= 1 && it->num <= MCP_SCULPT_MAX_ITER) || it->num != floor(it->num))
            return mcp_fail(c, "\"iterations\" is a whole number from 1 to %d", MCP_SCULPT_MAX_ITER);
        if (!iterative) return mcp_fail(c, "\"iterations\" goes with smooth, relax, relax_face_sets and surface_smooth: use \"strength\"");
        iterations = (int)it->num;
    }
    double work = (double)m->vert_count * iterations * (type == SFILTER_SURFACE_SMOOTH ? 2 : 1);
    if (work > SCULPT_MAX_WORK)
        return mcp_fail(c, "the filter is too heavy (%u vertices x %d iterations): use at most %.0f iterations per call", m->vert_count,
                        iterations, floor(SCULPT_MAX_WORK / ((double)m->vert_count * (type == SFILTER_SURFACE_SMOOTH ? 2 : 1))));
    if (type == SFILTER_ERASE_DISPLACEMENT && !multires_base_surface(m))
        return mcp_fail(c, "erase_displacement needs a multires level above 0 (it goes back to the surface of the level below)");

    vec3* before = NULL;
    if (!keep_copy(m->co, sizeof *m->co * m->vert_count, (void**)&before) || !before) return mcp_fail(c, "out of memory");
    SculptSession* ss = sculpt_session_create(m, obj, false); // false: the vertex and face order stays (the AI's indices)
    if (!ss) {
        free(before);
        return mcp_fail(c, "out of memory preparing the mesh for sculpting");
    }
    SculptStrokeState st;
    sculpt_filter_begin(ss, &st);
    sculpt_filter_apply(ss, &st, type, strength, 7, 0, mat4_identity(), iterations);
    sculpt_stroke_end(ss, &st);
    sculpt_session_sync_mesh(ss);
    sculpt_session_free(ss);

    for (uint32_t v = 0; v < m->vert_count; v++)
        if (!(fabsf(m->co[v].x) <= 1e7f && fabsf(m->co[v].y) <= 1e7f && fabsf(m->co[v].z) <= 1e7f)) {
            memcpy(m->co, before, sizeof *m->co * m->vert_count);
            mesh_update_positions(m);
            free(before);
            return mcp_fail(c, "the filter threw vertex %u out of range, so nothing was changed: use a lower strength", v);
        }
    McpSculptReport rep = { 0 };
    mcp_sculpt_report(m, before, m->vert_count, &rep);
    bool changed = memcmp(before, m->co, sizeof *before * m->vert_count) != 0;
    free(before);
    if (changed) {
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "sculpt_filter %s", name);
    }
    char warnings[2][256];
    int nw = 0;
    if (!changed)
        snprintf(warnings[nw++], 256, "nothing changed: look at the mask (sculpt_mask op clear) and the strength (relax takes it above 0)");
    if (m->sk && rep.moved)
        snprintf(warnings[nw++], 256, "the mesh has shape keys: the Basis was filtered; the other keys keep their offsets from it");

    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", name);
    jw_kstr(&w, "type", k_filters[type]);
    jw_kint(&w, "moved", rep.moved);
    jw_key(&w, "max_move");
    mcp_jw_num(&w, rep.max_move);
    if (rep.moved) mcp_jw_kv3(&w, "max_at", rep.max_at);
    jw_key(&w, "bounds");
    jw_obj_begin(&w);
    mcp_jw_kv3(&w, "min", rep.bmin);
    mcp_jw_kv3(&w, "max", rep.bmax);
    jw_obj_end(&w);
    jw_kint(&w, "topo", m->topo_stamp);
    mcp_jw_shared_with(&w, s, mi, obj);
    jw_warnings(&w, warnings, nw);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- remesh -----------------------------------------------------------------------------------------------------------

// What a voxel size would cost, from the mesh alone (nothing allocated). proj_area: the area of every triangle seen
// along the three axes (surface nets makes one quad per grid edge crossed: about proj_area / voxel^2 of them).
static double remesh_proj_area(const Mesh* m) {
    double sum = 0.0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t st = m->face_start[f];
        for (uint32_t i = 1; i + 1 < m->face_size[f]; i++) {
            vec3 a = m->co[m->loops[st]], b = m->co[m->loops[st + i]], d = m->co[m->loops[st + i + 1]];
            vec3 n = v3_cross(v3_sub(b, a), v3_sub(d, a));
            sum += 0.5 * ((double)fabsf(n.x) + fabsf(n.y) + fabsf(n.z));
        }
    }
    return sum;
}

// The (block of 8^3 voxels, triangle) pairs of the narrow band, as sculpt_remesh.c lays them (origin 3 voxels below the
// mesh, a band of 1.75 voxels). Stops once past the limit. Only called with a voxel count within MCP_REMESH_MAX_VOXELS.
static double remesh_pairs(const Mesh* m, double h) {
    double band = 1.75 * h, pairs = 0.0;
    for (uint32_t f = 0; f < m->face_count && pairs <= REMESH_MAX_PAIRS; f++) {
        uint32_t st = m->face_start[f];
        for (uint32_t i = 1; i + 1 < m->face_size[f]; i++) {
            vec3 a = m->co[m->loops[st]], b = m->co[m->loops[st + i]], d = m->co[m->loops[st + i + 1]];
            vec3 lo = v3_min(v3_min(a, b), d), hi = v3_max(v3_max(a, b), d);
            double blocks = 1.0;
            for (int k = 0; k < 3; k++) {
                double origin = (double)v3_get(m->bmin, k) - 3.0 * h;
                double v0 = floor(((double)v3_get(lo, k) - band - origin) / h), v1 = ceil(((double)v3_get(hi, k) + band - origin) / h);
                if (v0 < 0.0) v0 = 0.0;
                blocks *= floor(v1 / 8.0) - floor(v0 / 8.0) + 1.0;
            }
            pairs += blocks;
        }
    }
    return pairs;
}

// Why that voxel size does not fit (NULL: it does).
static const char* remesh_over(const Mesh* m, double proj_area, double h, double* amount) {
    double v = sculpt_voxel_estimate(m, (float)h);
    if (v > MCP_REMESH_MAX_VOXELS) return *amount = v, "voxels";
    v = proj_area / (h * h);
    if (v > REMESH_MAX_FACES) return *amount = v, "faces in the result";
    v = remesh_pairs(m, h);
    if (v > REMESH_MAX_PAIRS) return *amount = v, "(or more) block-triangle pairs of working memory (large faces over a fine grid)";
    return NULL;
}

// The smallest voxel size that fits (3 digits, rounded up), 0 when none was found.
static double remesh_smallest(const Mesh* m, double proj_area, double from) {
    double lo = from, hi = from, amount;
    for (int i = 0; i < 64 && remesh_over(m, proj_area, hi, &amount); i++) lo = hi, hi *= 2.0;
    if (remesh_over(m, proj_area, hi, &amount)) return 0.0;
    for (int i = 0; i < 12; i++) {
        double mid = sqrt(lo * hi);
        if (remesh_over(m, proj_area, mid, &amount)) lo = mid;
        else hi = mid;
    }
    double step = pow(10.0, floor(log10(hi)) - 2.0);
    return ceil(hi / step) * step;
}

#define REMESH_LOST_MAX 20

static bool any_flag(const uint8_t* f, uint32_t n, uint8_t bit) {
    for (uint32_t i = 0; f && i < n; i++)
        if (f[i] & bit) return true;
    return false;
}

static bool any_value(const float* f, uint32_t n) {
    for (uint32_t i = 0; f && i < n; i++)
        if (f[i] != 0.0f) return true;
    return false;
}

// What this mesh has that a voxel remesh does not carry over.
static int remesh_lost(const Mesh* m, bool keep_mask, bool keep_fsets, const char** out) {
    int n = 0;
    const MeshSculptData* sd = m->sd;
    if (mesh_has_uv(m) && m->loop_count) out[n++] = "uv";
    if (m->vgroup_count) out[n++] = "vertex_groups";
    if (m->skl) out[n++] = "skin_layers";
    if (m->attrs && m->attrs->count) out[n++] = "attributes";
    if (any_flag(m->eflag, m->edge_count, MESH_EDGE_SEAM)) out[n++] = "seams";
    if (any_flag(m->eflag, m->edge_count, MESH_EDGE_SHARP)) out[n++] = "sharp_edges";
    if (any_value(m->ecrease, m->edge_count)) out[n++] = "creases";
    if (any_value(m->ebweight, m->edge_count)) out[n++] = "bevel_weights";
    if (m->loose_count) out[n++] = "loose_edges";
    if (m->pick_name_count) out[n++] = "bone_face_picks";
    if (m->wn.on) out[n++] = "weighted_normal";
    uint32_t smooth = mesh_smooth_face_count(m);
    if (smooth && smooth < m->face_count) out[n++] = "per_face_shading";
    if (sculpt_any_hidden(m)) out[n++] = "hidden_faces";
    if (sd && sd->layers) out[n++] = "sculpt_layers";
    if (!keep_mask && sculpt_mask(m)) out[n++] = "mask";
    if (!keep_fsets && sculpt_fsets(m)) out[n++] = "face_sets";
    return n;
}

static int t_remesh(McpCall* c) {
    static const char* const keys[] = { "object", "voxel_size", "preserve_volume", "keep_mask", "keep_face_sets", "topo", NULL };
    if (!known_keys(c, "remesh", "", c->args, keys)) return MCP_DONE;
    Scene* s = c->host->scene;
    int obj = -1, mi = -1;
    Mesh* m = mcp_need_mesh(c, "object", true, &obj, &mi); // true: refused with Multires levels
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    const char* name = s->objects[obj].name;
    if (!m->face_count) return mcp_fail(c, "\"%s\" has no faces: the voxel remesh needs a surface with volume", name);
    if (m->sk)
        return mcp_fail(c, "\"%s\" has shape keys, which a remesh would destroy: remove them first (shape_keys remove), or remesh a copy "
                           "without them",
                        name);
    if (m->sd && m->sd->mr) return mcp_fail(c, "\"%s\" has Multires data: apply or delete the Multires first", name);
    const JsonValue* vs = mcp_arg(c, "voxel_size");
    if (!vs || vs->type != JSON_NUMBER || !(vs->num >= (double)MCP_REMESH_MIN_VOXEL * 0.999 && vs->num <= MCP_MESH_MAX_COORD))
        return mcp_fail(c, "\"voxel_size\" is required: the edge of a voxel in the mesh's own units, from %g up (measure gives the "
                           "object's size; 1/100 of the largest side is a good start)",
                        (double)MCP_REMESH_MIN_VOXEL);
    float voxel = (float)vs->num;
    static const char* const flag_names[] = { "preserve_volume", "keep_mask", "keep_face_sets" };
    bool flags[3];
    for (int i = 0; i < 3; i++) {
        const JsonValue* v = mcp_arg(c, flag_names[i]);
        if (v && v->type != JSON_TRUE && v->type != JSON_FALSE) return mcp_fail(c, "\"%s\" is true or false", flag_names[i]);
        flags[i] = mcp_arg_bool(c, flag_names[i], true);
    }
    bool keep_volume = flags[0], keep_mask = flags[1], keep_fsets = flags[2];
    vec3 size = v3_sub(m->bmax, m->bmin);
    float largest = fmaxf(size.x, fmaxf(size.y, size.z));
    if (voxel > largest)
        return mcp_fail(c, "\"voxel_size\" %g is larger than the object (its largest side is %g in mesh units): use something like %.3g", voxel,
                        largest, largest / 100.0f);
    // the cost, before anything is allocated
    double proj_area = remesh_proj_area(m), amount = 0.0;
    const char* over = remesh_over(m, proj_area, voxel, &amount);
    if (over) {
        double fits = remesh_smallest(m, proj_area, voxel);
        if (fits <= 0.0)
            return mcp_fail(c, "\"%s\" is too heavy for a voxel remesh at any voxel size (about %.3g %s): simplify or split it first", name,
                            amount, over);
        return mcp_fail(c, "voxel_size %g is too small for \"%s\": about %.3g %s (limits: %.0f voxels, %.0f faces, %.0f pairs): use "
                           "voxel_size %.3g or larger",
                        voxel, name, amount, over, MCP_REMESH_MAX_VOXELS, REMESH_MAX_FACES, REMESH_MAX_PAIRS, fits);
    }
    const char* lost[REMESH_LOST_MAX];
    int nlost = remesh_lost(m, keep_mask, keep_fsets, lost);
    bool had_mask = keep_mask && sculpt_mask(m), had_fsets = keep_fsets && sculpt_fsets(m), had_groups = m->vgroup_count > 0;
    bool had_uv = mesh_has_uv(m) && m->loop_count;
    McpMeshMeasure before, after;
    if (!mcp_mesh_measure(m, NULL, &before)) return mcp_fail(c, "out of memory: nothing was changed");
    MeshSnap* snap = mesh_snap_capture(m, NULL);
    if (!snap) return mcp_fail(c, "out of memory: nothing was changed");
    uint32_t topo = m->topo_stamp;
    char err[200] = "", broken[200] = "", why[500] = "";
    if (!sculpt_voxel_remesh(m, voxel, keep_volume, keep_mask, keep_fsets, err, (int)sizeof err))
        snprintf(why, sizeof why,
                 "the remesh made nothing, so nothing was changed (%s): out of memory (use a larger voxel_size), or a voxel_size too "
                 "large for how thin the object is (use a smaller one)",
                 err[0] ? err : "no result");
    else if (!mcp_mesh_check(m, broken, sizeof broken))
        snprintf(why, sizeof why, "the remesh made a broken mesh (%s): the mesh was put back as it was. Try another voxel_size", broken);
    else if ((had_mask && !sculpt_mask(m)) || (had_fsets && !sculpt_fsets(m)))
        snprintf(why, sizeof why, "out of memory carrying the mask and face sets over: the mesh was put back as it was");
    if (why[0]) {
        if (mesh_snap_restore(m, snap) < 0) {
            c->changed = true;
            mcp_printf(c, "{\"warnings\":[\"the remesh failed and there is no memory to put the mesh back: call undo\"]}");
        } else {
            m->overlay_dirty = true;
            mcp_fail(c, "%s", why);
            if (m->topo_stamp != topo) mcp_printf(c, " (the mesh is at topo %u now)", m->topo_stamp);
        }
        mesh_snap_free(snap);
        return MCP_DONE;
    }
    mesh_snap_free(snap);
    // from here on the call succeeds
    m->overlay_dirty = true;
    scene_evaluate(s, -1);
    m = &s->meshes[mi];
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "remesh %s", name);
    bool measured = mcp_mesh_measure(m, NULL, &after);

    char warnings[5][256];
    int nw = 0;
    if (had_uv)
        snprintf(warnings[nw++], 256, "the UVs are gone: uv_unwrap again before textures (what was painted on the old UVs no longer fits)");
    if (had_groups)
        snprintf(warnings[nw++], 256, "the vertex groups (skin weights) are gone: bind_mesh again if an armature moved this mesh");
    if (!before.closed)
        snprintf(warnings[nw++], 256, "the mesh was not closed (%u open, %u non-manifold edges): a voxel remesh needs a volume; check the "
                                      "result (render_view, measure)",
                 before.boundary_edges, before.nonmanifold_edges);
    if (measured && before.closed && (!after.closed || fabs(after.volume - before.volume) > 0.05 * fabs(before.volume)))
        snprintf(warnings[nw++], 256, "the result differs from the original (%s): parts thinner than the voxel are lost, use a smaller "
                                      "voxel_size (undo first)",
                 after.closed ? "volume off by more than 5%" : "not closed");

    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", name);
    jw_key(&w, "voxel_size");
    mcp_jw_num(&w, voxel);
    jw_kint(&w, "topo", m->topo_stamp);
    jw_kbool(&w, "indices_changed", true); // every vertex, edge and face index is new: get_mesh again
    jw_key(&w, "total");
    jw_obj_begin(&w);
    jw_kint(&w, "verts", m->vert_count);
    jw_kint(&w, "edges", m->edge_count + m->loose_count);
    jw_kint(&w, "faces", m->face_count);
    jw_obj_end(&w);
    jw_key(&w, "lost");
    jw_arr_begin(&w);
    for (int i = 0; i < nlost; i++) jw_str(&w, lost[i]);
    jw_arr_end(&w);
    if (measured) {
        jw_kbool(&w, "closed", after.closed);
        jw_key(&w, "volume");
        jw_obj_begin(&w);
        jw_key(&w, "before");
        mcp_jw_num(&w, before.volume);
        jw_key(&w, "after");
        mcp_jw_num(&w, after.volume);
        jw_obj_end(&w);
    }
    mcp_jw_shared_with(&w, s, mi, obj);
    jw_warnings(&w, warnings, nw);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

static const McpToolInfo k_sculpt_tools[] = {
    { "sculpt_stroke", "Sculpt a stroke", "Sculpts a mesh with one of Sculpt Mode's brushes along 3D points on its surface (no view, no mouse). "
      "points: a flat array [x,y,z, ...] in stroke order, in the mesh's space or the scene's (space: world); each is moved onto the "
      "surface, and one farther than 2 radii from it is refused (raycast and get_mesh give surface points; the straight line between two "
      "points must stay near the surface too). Dabs are placed along the path every spacing x diameter. Brushes: " BRUSH_LIST ". "
      "As in Blender, a stroke of draw raises about strength^2 x radius along its line and a single point (one dab) about a fifth of "
      "that. grab, snake_hook, thumb, nudge and elastic_deform drag what is under the FIRST point along the other points (which may "
      "leave the surface): with grab at strength 1 the point goes where the path ends. mask paints the mask (invert: takes it away); "
      "paint paints the vertex colors with color. Masked vertices don't move (sculpt_mask). Symmetry is off unless asked. Positions "
      "only: vertex and face indices stay (topo). With shape keys the Basis is sculpted. One undo step. The answer: dabs, moved, "
      "max_move, max_at, bounds, warnings; check the result with render_view or measure. A mesh needs vertices closer than the radius.",
      S_OBJ P_STR("object", "mesh object") "," P_STR("brush", "one of: " BRUSH_LIST) ","
      P_ANY("points", "flat [x,y,z, ...], at most 20000 points") "," P_ANY("pressure", "one 0..1 per point (default 1)") ","
      P_NUM("radius", "brush radius in the units of space") "," P_NUM("strength", "0..10, as Blender's slider (default: the brush's own)") ","
      P_BOOL("invert", "the brush's other direction (draw digs, mask erases)") "," P_NUM("hardness", "0..1: the falloff starts this far from the center") ","
      P_NUM("spacing", "0.02..2 of the diameter between dabs (default: the brush's, 0.05 or 0.1)") ","
      P_NUM("autosmooth", "0..1: smooth after each dab") "," P_STR("symmetry", "mirrored axes of the mesh: x, y, z, xy... (default none)") ","
      P_STR("space", "local (default): the mesh's own coordinates; world: the scene's, radius too") ","
      P_ANY("color", "brush paint: [r,g,b] 0..1 sRGB (default white)") "," P_NUM("topo", "refused if the mesh's elements changed since")
      REQ("\"object\",\"brush\",\"points\",\"radius\""), true, false, true, t_sculpt_stroke },
    { "sculpt_mask", "Sculpt mask", "The sculpt mask of a mesh (per vertex, 1 = protected: sculpt_stroke leaves it where it is). Give one of: "
      "op = " MASK_OPS " (on the whole mask; cavity masks the concave parts); sphere = {center, radius, value (1), hardness (0.5: "
      "the share of the radius at full value before it fades)}; verts = a list of vertex indices with value or values. mode (sphere, "
      "verts): set (default), add (the larger), subtract. One undo step. The answer: changed, masked (vertices with a mask above 0).",
      S_OBJ P_STR("object", "mesh object") "," P_STR("op", MASK_OPS) "," P_ANY("sphere", "{center:[x,y,z], radius, value, hardness}") ","
      P_ANY("verts", "vertex indices") "," P_NUM("value", "0..1 for all the verts") "," P_ANY("values", "one 0..1 per vert") ","
      P_STR("mode", "set (default), add or subtract") "," P_STR("space", "of the sphere: local (default) or world") ","
      P_NUM("topo", "refused if the mesh's elements changed since")
      REQ("\"object\""), true, false, true, t_sculpt_mask },
    { "sculpt_filter", "Sculpt mesh filter", "Sculpt Mode's Mesh Filter on the whole mesh (masked vertices stay): type = " FILTER_LIST ". "
      "strength -10 to 10 (default 0.5; smooth, relax and surface_smooth saturate at 1). iterations 1 to 100 (default 1) only for smooth, "
      "relax, relax_face_sets and surface_smooth. erase_displacement needs a multires level above 0. Positions only: indices stay (topo). "
      "One undo step. The answer: moved, max_move, max_at, bounds (mesh space), warnings.",
      S_OBJ P_STR("object", "mesh object") "," P_STR("type", FILTER_LIST) "," P_NUM("strength", "-10..10 (default 0.5)") ","
      P_NUM("iterations", "1..100, the smoothing filters only") "," P_NUM("topo", "refused if the mesh's elements changed since")
      REQ("\"object\",\"type\""), true, false, true, t_sculpt_filter },
    { "remesh", "Voxel remesh", "Voxel Remesh: replaces the mesh by an even quad mesh of its volume at voxel_size (mesh units; 1/100 of the "
      "largest side is a good start). It needs a closed surface (parts thinner than the voxel are lost) and joins overlapping pieces. EVERY "
      "vertex, edge and face index changes (new topo). The answer lists in \"lost\" what the mesh had that does not follow: uv, vertex_groups "
      "(skin weights), attributes (vertex colors), seams, sharp_edges, creases and so on; materials follow, the mask and face sets too unless "
      "keep_mask / keep_face_sets are false. Refused, before running: shape keys, Multires, over 6e7 voxels, about 1 million faces in the "
      "result or too much working memory (the error gives the smallest voxel_size that fits). One undo step. The answer: topo, total, lost, "
      "closed, volume {before, after}, warnings.",
      S_OBJ P_STR("object", "mesh object") "," P_NUM("voxel_size", "edge of a voxel in mesh units, at least 0.0001") ","
      P_BOOL("preserve_volume", "scale the result to the original volume (default true)") ","
      P_BOOL("keep_mask", "carry the sculpt mask over (default true)") "," P_BOOL("keep_face_sets", "carry the face sets over (default true)") ","
      P_NUM("topo", "refused if the mesh's elements changed since")
      REQ("\"object\",\"voxel_size\""), true, false, true, t_remesh },
};

McpToolTable mcp_tools_sculpt_table(void) {
    return (McpToolTable){ k_sculpt_tools, (int)(sizeof k_sculpt_tools / sizeof k_sculpt_tools[0]) };
}
