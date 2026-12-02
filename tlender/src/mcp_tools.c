// The MCP server's tools (mcp.h): reading the scene, editing objects, materials, modifiers and keys, the operators,
// the Data API, the reference, pictures of the view and of the render, files. Answers are compact JSON (the AI pays
// for every character). Main thread.
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "api_ref.h"
#include "collection.h"
#include "colormgmt.h"
#include "data_api.h"
#include "i18n.h"
#include "image.h"
#include "imagelib.h"
#include "material.h"
#include "mcp.h"
#include "mcp_anim.h"
#include "mcp_render.h"
#include "mcp_tool_util.h"
#include "packfile.h"
#include "modifier.h"
#include "modifier_types.h"
#include "nodes.h"
#include "num_expr.h"
#include "op_registry.h"
#include "platform.h"
#include "render.h"
#include "scene.h"
#include "shapekey.h"
#include "world.h"
#include "shgroup.h"

#ifdef _MSC_VER
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif

// --- Output helpers ---------------------------------------------------------------------------------------------------

void mcp_puts(McpCall* c, const char* s) {
    size_t n = strlen(s ? s : "");
    if (c->text_len + n + 1 > c->text_cap) {
        size_t cap = c->text_cap ? c->text_cap * 2 : 1024;
        while (cap < c->text_len + n + 1) cap *= 2;
        char* t = realloc(c->text, cap);
        if (!t) return;
        c->text = t;
        c->text_cap = cap;
    }
    memcpy(c->text + c->text_len, s ? s : "", n + 1);
    c->text_len += n;
}

void mcp_printf(McpCall* c, const char* fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof tmp) {
        mcp_puts(c, tmp);
        return;
    }
    char* big = malloc((size_t)n + 1);
    if (!big) return;
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    mcp_puts(c, big);
    free(big);
}

int mcp_fail(McpCall* c, const char* fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    c->error = true;
    if (c->text_len) mcp_puts(c, "\n");
    mcp_puts(c, tmp);
    return MCP_DONE;
}

void mcp_put_json(McpCall* c, JsonWriter* w) {
    if (!w->fail && w->buf) mcp_puts(c, w->buf);
    jw_free(w);
}

// --- Arguments ---------------------------------------------------------------------------------------------------------

const JsonValue* mcp_arg(McpCall* c, const char* name) { return json_get(c->args, name); }
const char* mcp_arg_str(McpCall* c, const char* name, const char* def) { return json_get_str(c->args, name, def); }
double mcp_arg_num(McpCall* c, const char* name, double def) { return json_get_num(c->args, name, def); }
bool mcp_arg_bool(McpCall* c, const char* name, bool def) { return json_get_bool(c->args, name, def); }

bool mcp_arg_vec3(McpCall* c, const char* name, vec3* out) {
    const JsonValue* v = mcp_arg(c, name);
    if (!v) return false;
    if (v->type == JSON_NUMBER) { // one number: all three (a uniform scale)
        *out = v3((float)v->num, (float)v->num, (float)v->num);
        return true;
    }
    if (v->type != JSON_ARRAY || v->count != 3) return false;
    for (uint32_t i = 0; i < 3; i++)
        if (json_at(v, i)->type != JSON_NUMBER) return false;
    *out = v3((float)json_at(v, 0)->num, (float)json_at(v, 1)->num, (float)json_at(v, 2)->num);
    return true;
}

// The vector arguments of a call (the names, NULL at the end): absent or null, or a vector mcp_arg_vec3 reads. Checked
// before any write: a wrong shape is said, never left out in silence. False after mcp_fail.
static bool vec3_args_ok(McpCall* c, const char* const* names) {
    for (; *names; names++) {
        const JsonValue* v = mcp_arg(c, *names);
        vec3 out;
        if (!v || v->type == JSON_NULL) continue;
        if (mcp_arg_vec3(c, *names, &out) && isfinite(out.x) && isfinite(out.y) && isfinite(out.z)) continue;
        char got[64];
        if (v->type == JSON_ARRAY) snprintf(got, sizeof got, "a list of %u%s", (unsigned)v->count, v->count == 3 ? ", not all finite numbers" : "");
        else snprintf(got, sizeof got, "%s", v->type == JSON_STRING ? "a text" : v->type == JSON_OBJECT ? "an object" : "not a vector");
        mcp_fail(c, "\"%s\" must be [x,y,z] (three numbers) or one number for all three, got %s: nothing was changed", *names, got);
        return false;
    }
    return true;
}

// A list of names: an array of strings or one string.
int mcp_arg_names(McpCall* c, const char* name, const char** out, int cap) {
    const JsonValue* v = mcp_arg(c, name);
    if (!v) return 0;
    if (v->type == JSON_STRING) {
        out[0] = v->str;
        return 1;
    }
    int n = 0;
    for (size_t i = 0; v->type == JSON_ARRAY && i < json_len(v) && n < cap; i++) {
        const char* s = json_str(json_at(v, i), NULL);
        if (s) out[n++] = s;
    }
    return n;
}

int mcp_find_object(const Scene* s, const char* name) {
    for (int i = 0; name && i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    for (int i = 0; name && i < s->object_count; i++) // any case
        if (strcasecmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

int mcp_find_material(const Scene* s, const char* name) {
    for (int i = 0; name && i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    for (int i = 0; name && i < s->material_count; i++)
        if (strcasecmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

static Scene* scene_of(McpCall* c) { return c->host->scene; }

int mcp_need_object(McpCall* c, const char* key, int* out) {
    const char* name = mcp_arg_str(c, key, NULL);
    *out = name ? mcp_find_object(scene_of(c), name) : -1;
    if (*out < 0) return mcp_fail(c, name ? "no object named \"%s\" (list_objects has the names)" : "\"%s\" is required", name ? name : key) + 1;
    return 0;
}

void mcp_op_ctx(McpCall* c, OpContext* oc) {
    memset(oc, 0, sizeof *oc);
    if (c->host->op_context) c->host->op_context(c->host->app, oc);
    else oc->scene = c->host->scene;
    oc->undo_push = NULL; // the tool call is one undo step (mcp.c pushes it)
}

static const char* const k_type_names[OBJ_TYPE_COUNT] = { "MESH", "CAMERA", "LIGHT", "ARMATURE", "EMPTY", "CURVE", "HAIR", "VOLUME", "GREASEPENCIL" };
static const char* type_name(int t) { return t >= 0 && t < OBJ_TYPE_COUNT ? k_type_names[t] : "?"; }

static double r3(double v) { return fabs(v) < 5e-5 ? 0.0 : round(v * 1e4) / 1e4; } // compact numbers
static void jw_v3(JsonWriter* w, const char* key, vec3 v) {
    jw_key(w, key);
    jw_arr_begin(w);
    jw_float(w, r3(v.x));
    jw_float(w, r3(v.y));
    jw_float(w, r3(v.z));
    jw_arr_end(w);
}
static void jw_deg3(JsonWriter* w, const char* key, vec3 rad) {
    jw_v3(w, key, v3(TL_RAD2DEG(rad.x), TL_RAD2DEG(rad.y), TL_RAD2DEG(rad.z)));
}
static void jw_kfloat_xy(JsonWriter* w, float x, float y) { // a node's place in the editor
    jw_key(w, "x");
    jw_float(w, r3(x));
    jw_key(w, "y");
    jw_float(w, r3(y));
}
static void jw_f3(JsonWriter* w, const char* key, const float* f) { jw_v3(w, key, v3(f[0], f[1], f[2])); }

// The new tools' numbers (mcp_tool_util.h): 6 significant digits (the older answers above keep their 4 decimals).
void mcp_jw_num(JsonWriter* w, double v) {
    char t[40] = "0";
    if (isfinite(v) && fabs(v) >= 5e-7) snprintf(t, sizeof t, "%.6g", v);
    jw_raw(w, t);
}
void mcp_jw_kv3(JsonWriter* w, const char* key, vec3 v) {
    jw_key(w, key);
    jw_arr_begin(w);
    mcp_jw_num(w, v.x);
    mcp_jw_num(w, v.y);
    mcp_jw_num(w, v.z);
    jw_arr_end(w);
}

// --- scene_overview -----------------------------------------------------------------------------------------------

static int t_scene_overview(McpCall* c) {
    Scene* s = scene_of(c);
    McpHost* h = c->host;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "file", h->file_path ? h->file_path(h->app) : "");
    jw_kbool(&w, "unsaved", h->file_modified ? h->file_modified(h->app) : false);
    jw_kstr(&w, "mode", h->mode_name ? h->mode_name(h->app) : "OBJECT");
    jw_key(&w, "frame");
    jw_arr_begin(&w);
    jw_int(&w, s->frame_current);
    jw_int(&w, s->frame_start);
    jw_int(&w, s->frame_end);
    jw_arr_end(&w);
    jw_kfloat(&w, "fps", s->fps);
    static const char* const engines[] = { "RAY_TRACING", "RENDER_X", "REAL_TIME" };
    jw_kstr(&w, "engine", s->render.engine >= 0 && s->render.engine < 3 ? engines[s->render.engine] : "?");
    jw_key(&w, "resolution");
    jw_arr_begin(&w);
    jw_int(&w, s->render.res_x);
    jw_int(&w, s->render.res_y);
    jw_int(&w, s->render.res_percent);
    jw_arr_end(&w);
    int cam = render_find_camera(s);
    jw_kstr(&w, "camera", cam >= 0 ? s->objects[cam].name : "");
    jw_kstr(&w, "active", s->active >= 0 && s->active < s->object_count ? s->objects[s->active].name : "");
    int count[OBJ_TYPE_COUNT] = { 0 };
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type >= 0 && s->objects[i].type < OBJ_TYPE_COUNT) count[s->objects[i].type]++;
    jw_key(&w, "counts");
    jw_obj_begin(&w);
    for (int t = 0; t < OBJ_TYPE_COUNT; t++)
        if (count[t]) jw_kint(&w, type_name(t), count[t]);
    jw_obj_end(&w);
    jw_key(&w, "selected");
    jw_arr_begin(&w);
    int sel = 0;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && sel++ < 30) jw_str(&w, s->objects[i].name);
    jw_arr_end(&w);
    if (s->object_count <= 60) { // small scenes: every object at once (else list_objects)
        jw_key(&w, "objects");
        jw_arr_begin(&w);
        for (int i = 0; i < s->object_count; i++) {
            char t[TL_NAME_LEN + 16];
            snprintf(t, sizeof t, "%s:%s", s->objects[i].name, type_name(s->objects[i].type));
            jw_str(&w, t);
        }
        jw_arr_end(&w);
    }
    jw_key(&w, "collections");
    jw_arr_begin(&w);
    for (int i = 0; i < s->colls.count && i < 64; i++) {
        const Collection* col = &s->colls.items[i];
        jw_obj_begin(&w);
        jw_kstr(&w, "name", col->name);
        if (col->parent >= 0) jw_kstr(&w, "parent", scene_coll_name(s, col->parent));
        jw_kint(&w, "objects", scene_coll_objects(s, i, false, NULL, 0));
        if (col->exclude) jw_kbool(&w, "exclude", true);
        if (col->hide || col->hide_viewport) jw_kbool(&w, "hidden", true);
        if (col->hide_render) jw_kbool(&w, "hide_render", true);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_key(&w, "materials");
    jw_arr_begin(&w);
    for (int i = 0; i < s->material_count && i < 80; i++) jw_str(&w, s->materials[i].name);
    jw_arr_end(&w);
    if (s->material_count > 80) jw_kint(&w, "materials_total", s->material_count);
    jw_key(&w, "actions");
    jw_arr_begin(&w);
    for (int a = 0, n = 0; a < s->action_cap && n < 40; a++)
        if (s->actions[a].used) {
            char t[128];
            snprintf(t, sizeof t, "%s(%d curves)", s->actions[a].name, s->actions[a].curve_count);
            jw_str(&w, t);
            n++;
        }
    jw_arr_end(&w);
    jw_kint(&w, "markers", s->marker_count);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- list_objects / get_object -----------------------------------------------------------------------------------

static int obj_type_from(const char* t) {
    for (int i = 0; t && i < OBJ_TYPE_COUNT; i++)
        if (strcasecmp(t, k_type_names[i]) == 0) return i;
    return -1;
}

static bool contains_nocase(const char* hay, const char* needle) {
    if (!needle || !needle[0]) return true;
    size_t n = strlen(needle);
    for (const char* p = hay; *p; p++)
        if (strncasecmp(p, needle, n) == 0) return true;
    return false;
}

// "mesh": which Scene mesh the object uses (the index of the Data API's meshes[i]), how many objects share it and its
// size (edges as Edit Mode numbers them: the loose ones too).
static void write_object_mesh(JsonWriter* w, const Scene* s, const Object* o) {
    if (o->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap) return;
    const Mesh* m = &s->meshes[o->mesh];
    jw_key(w, "mesh");
    jw_obj_begin(w);
    jw_kint(w, "index", o->mesh);
    jw_kint(w, "users", m->refcount);
    jw_kint(w, "vertices", (long long)m->vert_count);
    jw_kint(w, "edges", (long long)m->edge_count + m->loose_count);
    jw_kint(w, "faces", (long long)m->face_count);
    jw_kbool(w, "uv", mesh_has_uv(m));
    jw_kint(w, "shape_keys", m->sk ? m->sk->count : 0);
    jw_obj_end(w);
}

void mcp_write_object_brief(JsonWriter* w, const Scene* s, int i) {
    const Object* o = &s->objects[i];
    jw_obj_begin(w);
    jw_kstr(w, "name", o->name);
    jw_kstr(w, "type", type_name(o->type));
    if (o->parent >= 0 && o->parent < s->object_count) jw_kstr(w, "parent", s->objects[o->parent].name);
    jw_v3(w, "loc", o->loc);
    if (o->rot.x != 0 || o->rot.y != 0 || o->rot.z != 0) jw_deg3(w, "rot", o->rot);
    if (o->scale.x != 1 || o->scale.y != 1 || o->scale.z != 1) jw_v3(w, "scale", o->scale);
    int cols[8];
    int nc = scene_object_colls(s, i, cols, 8);
    if (nc > 0 && cols[0] > 0) jw_kstr(w, "collection", scene_coll_name(s, cols[0]));
    if (o->slot_count) {
        jw_key(w, "materials");
        jw_arr_begin(w);
        for (int k = 0; k < o->slot_count && k < 8; k++) {
            int m = o->mat_slots[k];
            jw_str(w, m >= 0 && m < s->material_count ? s->materials[m].name : "");
        }
        jw_arr_end(w);
    }
    int mods[32];
    int nm = mods_of_object(s, i, mods, 32);
    if (nm > 0) {
        jw_key(w, "modifiers");
        jw_arr_begin(w);
        for (int k = 0; k < nm && k < 32; k++) jw_str(w, s->mods.items[mods[k]].name);
        jw_arr_end(w);
    }
    write_object_mesh(w, s, o);
    if (o->selected) jw_kbool(w, "selected", true);
    if (o->hide || !o->visible) jw_kbool(w, "hidden", true);
    jw_obj_end(w);
}

static int t_list_objects(McpCall* c) {
    Scene* s = scene_of(c);
    const char* type = mcp_arg_str(c, "type", NULL);
    const char* name = mcp_arg_str(c, "name", NULL);
    const char* coll = mcp_arg_str(c, "collection", NULL);
    bool sel_only = mcp_arg_bool(c, "selected", false);
    int limit = (int)mcp_arg_num(c, "limit", 100), offset = (int)mcp_arg_num(c, "offset", 0);
    if (limit < 1) limit = 1;
    if (limit > 500) limit = 500;
    int want_type = type ? obj_type_from(type) : -1;
    if (type && want_type < 0) return mcp_fail(c, "type: MESH, CAMERA, LIGHT, ARMATURE, EMPTY, CURVE, HAIR or VOLUME");
    int want_coll = -1;
    if (coll) {
        want_coll = scene_coll_find(s, coll);
        if (want_coll < 0) return mcp_fail(c, "no collection named \"%s\"", coll);
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_key(&w, "objects");
    jw_arr_begin(&w);
    int matched = 0, shown = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (want_type >= 0 && o->type != want_type) continue;
        if (sel_only && !o->selected) continue;
        if (!contains_nocase(o->name, name)) continue;
        if (want_coll >= 0 && !scene_coll_has(s, want_coll, i)) continue;
        if (matched++ < offset) continue;
        if (shown >= limit) continue;
        mcp_write_object_brief(&w, s, i);
        shown++;
    }
    jw_arr_end(&w);
    jw_kint(&w, "total", matched);
    if (offset + shown < matched) jw_kint(&w, "next_offset", offset + shown);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

static const char* channel_name(const FCurve* f, char* buf, size_t cap) {
    static const char* const ch[] = { "location[0]", "location[1]", "location[2]", "rotation[0]", "rotation[1]", "rotation[2]",
                                      "scale[0]", "scale[1]", "scale[2]", "rotation_w" };
    if (f->channel == CH_PROP) snprintf(buf, cap, "[\"%s\"]", f->prop);
    else snprintf(buf, cap, "%s", f->channel >= 0 && f->channel < CH_PROP ? ch[f->channel] : "?");
    return buf;
}

static int object_action(const Scene* s, const Object* o) {
    int a = o->layer_action[s->layer_active >= 0 && s->layer_active < TL_MAX_ANIM_LAYERS ? s->layer_active : 0];
    if (a < 0) a = o->layer_action[0];
    return a >= 0 && a < s->action_cap && s->actions[a].used ? a : -1;
}

static int t_get_object(McpCall* c) {
    int i;
    if (mcp_need_object(c, "name", &i)) return MCP_DONE;
    Scene* s = scene_of(c);
    const Object* o = &s->objects[i];
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "name", o->name);
    jw_kstr(&w, "type", type_name(o->type));
    if (o->parent >= 0 && o->parent < s->object_count) {
        jw_kstr(&w, "parent", s->objects[o->parent].name);
        if (o->parent_type == PARENT_BONE) jw_kstr(&w, "parent_bone", o->parent_bone);
    }
    jw_key(&w, "children");
    jw_arr_begin(&w);
    for (int k = 0, n = 0; k < s->object_count && n < 40; k++)
        if (s->objects[k].parent == i) jw_str(&w, s->objects[k].name), n++;
    jw_arr_end(&w);
    jw_v3(&w, "location", o->loc);
    jw_deg3(&w, "rotation_deg", o->rot);
    jw_v3(&w, "scale", o->scale);
    jw_v3(&w, "world_location", object_world_pos(o));
    vec3 lo, hi;
    object_world_bounds(s, o, &lo, &hi);
    if (hi.x >= lo.x) {
        jw_v3(&w, "bounds_min", lo);
        jw_v3(&w, "bounds_max", hi);
    }
    jw_f3(&w, "color", o->color);
    if (o->selected) jw_kbool(&w, "selected", true);
    if (o->hide) jw_kbool(&w, "hidden", true);
    if (o->hide_render) jw_kbool(&w, "hide_render", true);
    int cols[8];
    int nc = scene_object_colls(s, i, cols, 8);
    jw_key(&w, "collections");
    jw_arr_begin(&w);
    for (int k = 0; k < nc && k < 8; k++) jw_str(&w, cols[k] > 0 ? scene_coll_name(s, cols[k]) : "Scene Collection");
    jw_arr_end(&w);
    write_object_mesh(&w, s, o);
    if (o->type == OBJ_MESH && o->mesh >= 0 && o->mesh < s->mesh_cap) mcp_jw_weighted_normal(&w, &s->meshes[o->mesh]);
    if (o->type == OBJ_LIGHT) {
        static const char* const lt[] = { "POINT", "SUN", "SPOT", "AREA" };
        jw_key(&w, "light");
        jw_obj_begin(&w);
        jw_kstr(&w, "type", o->light_type >= 0 && o->light_type < 4 ? lt[o->light_type] : "?");
        jw_kfloat(&w, "energy", r3(o->light_power_w));
        jw_f3(&w, "color", o->light_color);
        if (o->light_type == LIGHT_SUN) jw_kfloat(&w, "angle_deg", r3(TL_RAD2DEG(o->light_angle)));
        else if (o->light_type == LIGHT_AREA) jw_kfloat(&w, "size", r3(o->light_size));
        else jw_kfloat(&w, "radius", r3(o->light_radius));
        if (o->light_type == LIGHT_SPOT) {
            jw_kfloat(&w, "spot_size_deg", r3(TL_RAD2DEG(o->light_spot_size)));
            jw_kfloat(&w, "spot_blend", r3(o->light_spot_blend));
        }
        jw_obj_end(&w);
    }
    if (o->type == OBJ_CAMERA) jw_kfloat(&w, "lens_mm", r3(o->cam_lens_mm));
    if (o->slot_count) {
        jw_key(&w, "material_slots");
        jw_arr_begin(&w);
        for (int k = 0; k < o->slot_count && k < 32; k++) {
            int m = o->mat_slots[k];
            jw_str(&w, m >= 0 && m < s->material_count ? s->materials[m].name : "");
        }
        jw_arr_end(&w);
    }
    int mods[32];
    int nm = mods_of_object(s, i, mods, 32);
    if (nm > 0) {
        jw_key(&w, "modifiers");
        jw_arr_begin(&w);
        char* params = malloc(8192);
        for (int k = 0; k < nm && k < 32; k++) {
            const Modifier* md = &s->mods.items[mods[k]];
            const ModifierTypeInfo* info = modifier_type_info(md->type);
            jw_obj_begin(&w);
            jw_kstr(&w, "name", md->name);
            jw_kstr(&w, "type", info ? info->id : "?");
            if (!(md->flags & MODF_VIEWPORT)) jw_kbool(&w, "viewport", false);
            if (!(md->flags & MODF_RENDER)) jw_kbool(&w, "render", false);
            if (params) {
                params[0] = '\0';
                modifier_params(md, params, 8192);
                jw_kstr(&w, "settings", params);
            }
            jw_obj_end(&w);
        }
        free(params);
        jw_arr_end(&w);
    }
    int a = object_action(s, o);
    if (a >= 0) {
        const Action* act = &s->actions[a];
        float f0 = 1e9f, f1 = -1e9f;
        int keys = 0;
        for (int k = 0; k < act->curve_count; k++) {
            const FCurve* f = &act->curves[k];
            keys += f->count;
            if (f->count) {
                f0 = fminf(f0, f->keys[0].frame);
                f1 = fmaxf(f1, f->keys[f->count - 1].frame);
            }
        }
        jw_key(&w, "animation");
        jw_obj_begin(&w);
        jw_kstr(&w, "action", act->name);
        jw_kint(&w, "curves", act->curve_count);
        jw_kint(&w, "keys", keys);
        if (keys) {
            jw_key(&w, "range");
            jw_arr_begin(&w);
            jw_float(&w, f0);
            jw_float(&w, f1);
            jw_arr_end(&w);
        }
        jw_obj_end(&w);
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- get_animation ---------------------------------------------------------------------------------------------------

static int t_get_animation(McpCall* c) {
    int i;
    if (mcp_need_object(c, "object", &i)) return MCP_DONE;
    Scene* s = scene_of(c);
    int a = object_action(s, &s->objects[i]);
    if (a < 0) {
        mcp_printf(c, "{\"object\":\"%s\",\"action\":null}", s->objects[i].name);
        return MCP_DONE;
    }
    const char* bone = mcp_arg_str(c, "bone", NULL);
    int max_keys = (int)mcp_arg_num(c, "max_keys", 12);
    if (max_keys < 0) max_keys = 0;
    if (max_keys > 500) max_keys = 500;
    static const char* const interp[] = { "BEZIER", "LINEAR", "CONSTANT" }; // action.h's Interpolation
    const Action* act = &s->actions[a];
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[i].name);
    jw_kstr(&w, "action", act->name);
    if (act->cyclic) jw_kbool(&w, "cyclic", true);
    jw_kstr(&w, "rotation_unit", "degrees for object rotation curves; bone rotations are quaternions");
    jw_key(&w, "curves");
    jw_arr_begin(&w);
    int shown = 0;
    for (int k = 0; k < act->curve_count && shown < 200; k++) {
        const FCurve* f = &act->curves[k];
        if (bone && strcmp(f->bone, bone) != 0) continue;
        char ch[96];
        bool deg = !f->bone[0] && f->channel >= CH_ROT_X && f->channel <= CH_ROT_Z;
        jw_obj_begin(&w);
        if (f->bone[0]) jw_kstr(&w, "bone", f->bone);
        jw_kstr(&w, "channel", channel_name(f, ch, sizeof ch));
        jw_kint(&w, "count", f->count);
        jw_key(&w, "keys");
        jw_arr_begin(&w);
        int step = f->count > max_keys && max_keys > 0 ? (f->count + max_keys - 1) / max_keys : 1;
        for (int k2 = 0; max_keys > 0 && k2 < f->count; k2 += step) {
            const BezKey* b = &f->keys[k2];
            jw_arr_begin(&w);
            jw_float(&w, b->frame);
            jw_float(&w, r3(deg ? TL_RAD2DEG(b->value) : b->value));
            if (b->interp != INTERP_BEZIER) jw_str(&w, b->interp <= INTERP_CONSTANT ? interp[b->interp] : "EASE"); // Bezier: unnamed
            jw_arr_end(&w);
        }
        jw_arr_end(&w);
        if (step > 1) jw_kint(&w, "every_nth", step);
        jw_obj_end(&w);
        shown++;
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- get_material ------------------------------------------------------------------------------------------------------

// --- Node names -------------------------------------------------------------------------------------------------------
// get_material writes and edit_material takes one name per node, all different (any case): its label, else its type's
// English name; a repeated one gets .001, .002... The labels keep theirs first.
typedef char NodeNameText[NODE_LABEL_LEN];

static void node_type_name(int type, char* out, size_t cap) {
    const NodeDef* d = node_def(type);
    int role = shgroup_type_role(type); // a group's nodes: the group's name (never translated), Blender's two others
    if (role >= 0) {
        snprintf(out, cap, "%s", role == SHG_ROLE_INPUT ? "Group Input" : role == SHG_ROLE_OUTPUT ? "Group Output" : d ? d->label : "?");
        return;
    }
    const char* en = d ? i18n_text(d->label, LANG_EN) : NULL;
    snprintf(out, cap, "%s", en && en[0] ? en : d ? d->label : "?");
}

static bool name_taken(const NodeNameText* names, int n, const char* name) {
    for (int i = 0; i < n; i++)
        if (names[i][0] && !strcasecmp(names[i], name)) return true;
    return false;
}

// `base`, or the first free "base.NNN" (a .NNN base already has is replaced, as Blender does), among the n names.
static void free_name(const NodeNameText* names, int n, const char* base, NodeNameText out) {
    snprintf(out, NODE_LABEL_LEN, "%s", base);
    if (!name_taken(names, n, out)) return;
    char stem[NODE_LABEL_LEN];
    snprintf(stem, sizeof stem, "%s", base);
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && isdigit((unsigned char)stem[len - 3]) && isdigit((unsigned char)stem[len - 2]) &&
        isdigit((unsigned char)stem[len - 1]))
        stem[len - 4] = '\0';
    for (int k = 1; k < 100000; k++) {
        snprintf(out, NODE_LABEL_LEN, "%.*s.%03d", NODE_LABEL_LEN - 8, stem, k);
        if (!name_taken(names, n, out)) return;
    }
}

// The names of every node of t, by index (malloc'd, one spare slot at the end); NULL without memory or tree.
static NodeNameText* tree_node_names(const NodeTree* t) {
    NodeNameText* names = t ? calloc((size_t)t->node_count + 1, sizeof *names) : NULL;
    for (int pass = 0; names && pass < 2; pass++)
        for (int i = 0; i < t->node_count; i++) {
            if ((t->nodes[i].label[0] != '\0') != (pass == 0)) continue;
            char base[NODE_LABEL_LEN];
            if (pass == 0) snprintf(base, sizeof base, "%s", t->nodes[i].label);
            else node_type_name(t->nodes[i].type, base, sizeof base);
            NodeNameText name;
            free_name((const NodeNameText*)names, t->node_count, base, name);
            memcpy(names[i], name, sizeof name);
        }
    return names;
}

// Writes the numbers of the repeated names into the labels, so removing a node does not rename the others.
static void tree_keep_names(NodeTree* t) {
    NodeNameText* names = tree_node_names(t);
    for (int i = 0; names && i < t->node_count; i++) {
        char base[NODE_LABEL_LEN];
        if (t->nodes[i].label[0]) snprintf(base, sizeof base, "%s", t->nodes[i].label);
        else node_type_name(t->nodes[i].type, base, sizeof base);
        if (strcmp(base, names[i]) != 0) snprintf(t->nodes[i].label, sizeof t->nodes[i].label, "%s", names[i]);
    }
    free(names);
}

// The name of a node just added (the last one) with the label asked (NULL: none) that no other node has; out gets it.
// The type's own name needs no label.
static void name_new_node(NodeTree* t, int node, const char* asked, NodeNameText out) {
    char type[NODE_LABEL_LEN], base[NODE_LABEL_LEN];
    node_type_name(t->nodes[node].type, type, sizeof type);
    snprintf(base, sizeof base, "%s", asked && asked[0] ? asked : type);
    snprintf(out, NODE_LABEL_LEN, "%s", base);
    t->nodes[node].label[0] = '\0';
    t->node_count--; // the names of the others
    NodeNameText* names = tree_node_names(t);
    if (names) free_name((const NodeNameText*)names, t->node_count, base, out);
    t->node_count++;
    free(names);
    if (strcmp(out, type) != 0) snprintf(t->nodes[node].label, sizeof t->nodes[node].label, "%s", out);
}

static const char* socket_ref(const SocketDef* socks, int n, int k, char* buf, size_t cap);

static bool value_is_default(const SocketDef* sd, const float* v) {
    int n = sd->type == SOCK_FLOAT ? 1 : sd->type == SOCK_COLOR ? 4 : 3;
    for (int k = 0; k < n; k++)
        if (fabsf(v[k] - sd->def[k]) > 1e-5f) return false;
    return true;
}

static void write_socket_value(JsonWriter* w, const SocketDef* sd, const float* v) {
    if (sd->flags & SOCKF_MENU) {
        int idx = -1;
        for (int k = 0; k < sd->nitems; k++)
            if ((sd->item_values ? sd->item_values[k] : k) == (int)v[0]) idx = k;
        jw_str(w, idx >= 0 ? sd->items[idx] : "?");
        return;
    }
    if (sd->flags & SOCKF_BOOL) {
        jw_bool(w, v[0] != 0);
        return;
    }
    if (sd->type == SOCK_FLOAT) {
        jw_float(w, r3(v[0]));
        return;
    }
    jw_arr_begin(w);
    for (int k = 0; k < (sd->type == SOCK_COLOR ? 4 : 3); k++) jw_float(w, r3(v[k]));
    jw_arr_end(w);
}

// The handles of a curve point (CURVE_HANDLE_*, in its order).
static const char* const k_curve_handles[] = { "auto", "vector", "auto_clamped" };

static void jw_nums(JsonWriter* w, const float* v, int n) {
    jw_arr_begin(w);
    for (int k = 0; k < n; k++) mcp_jw_num(w, v[k]);
    jw_arr_end(w);
}

// What a node keeps outside its sockets and props, as edit_material takes it back (set_node_data).
static void write_node_data(JsonWriter* w, const Node* n) {
    if (n->type == NODE_RGB || n->type == NODE_NORMAL) {
        jw_key(w, "value");
        jw_nums(w, n->value, n->type == NODE_RGB ? 4 : 3);
    } else if (n->type == NODE_VALUE) {
        jw_key(w, "value");
        mcp_jw_num(w, n->value[0]);
    } else if (n->type == NODE_COLOR_RAMP) {
        jw_key(w, "ramp");
        jw_arr_begin(w);
        for (int i = 0; i < n->ramp_count; i++) jw_nums(w, n->ramp[i], 5);
        jw_arr_end(w);
    } else if (node_is_curves(n->type)) {
        jw_key(w, "curves");
        jw_arr_begin(w);
        for (int i = 0; i < n->ramp_count; i++) {
            int handle = (int)n->ramp[i][3];
            jw_arr_begin(w);
            jw_int(w, (int)n->ramp[i][2]);
            mcp_jw_num(w, n->ramp[i][0]);
            mcp_jw_num(w, n->ramp[i][1]);
            jw_str(w, k_curve_handles[handle >= 0 && handle < 3 ? handle : 0]);
            jw_arr_end(w);
        }
        jw_arr_end(w);
    }
    if ((n->type == NODE_ATTRIBUTE || n->type == NODE_COLOR_ATTRIBUTE) && n->image[0]) jw_kstr(w, "attribute", n->image);
    if (n->type == NODE_SKY && n->image[0]) jw_kstr(w, "sun_object", n->image);
}

static int t_get_material(McpCall* c) {
    Scene* s = scene_of(c);
    const char* name = mcp_arg_str(c, "name", NULL);
    bool world = mcp_arg_bool(c, "world", false);
    if (world && mcp_arg(c, "name")) return mcp_fail(c, "\"name\" (a material) or \"world\": true, not both");
    int mi = world ? -1 : mcp_find_material(s, name);
    if (!world && mi < 0) return mcp_fail(c, "no material named \"%s\" (scene_overview lists them)", name ? name : "");
    const NodeTree* t = world ? s->world.tree : s->materials[mi].tree;
    if (world && !t) return mcp_fail(c, "the World has no node tree yet (one color: set_world's answer has it); edit_world makes the tree");
    bool all = mcp_arg_bool(c, "all_inputs", false);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    if (world) jw_kbool(&w, "world", true);
    else jw_kstr(&w, "material", s->materials[mi].name);
    jw_key(&w, "users");
    jw_arr_begin(&w);
    for (int i = 0, n = 0; !world && i < s->object_count && n < 20; i++)
        for (int k = 0; k < s->objects[i].slot_count; k++)
            if (s->objects[i].mat_slots[k] == mi) {
                jw_str(&w, s->objects[i].name);
                n++;
                break;
            }
    jw_arr_end(&w);
    if (!mcp_jw_node_tree(&w, t, all)) {
        jw_free(&w);
        return mcp_fail(c, "out of memory");
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

bool mcp_jw_node_tree(JsonWriter* out_writer, const NodeTree* t, bool all) {
    NodeNameText* names = tree_node_names(t);
    if (t && !names) return false;
    JsonWriter w = *out_writer; // (the writer is a value: copied back at the end)
    jw_key(&w, "nodes");
    jw_arr_begin(&w);
    for (int i = 0; t && i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        const NodeDef* d = node_def(n->type);
        jw_obj_begin(&w);
        jw_kstr(&w, "name", names[i]);
        jw_kstr(&w, "type", d ? d->idname : "?");
        const ShGroup* group = shgroup_type_role(n->type) == SHG_ROLE_INSTANCE ? shgroup_of_type(n->type) : NULL;
        if (group) jw_kstr(&w, "group", group->name);
        jw_kfloat_xy(&w, n->x, n->y);
        if (d && d->nprops) {
            bool any = all;
            for (int p = 0; !any && p < d->nprops; p++) any = n->prop[p] != d->props[p].def;
            if (any) {
                jw_key(&w, "props");
                jw_obj_begin(&w);
                for (int p = 0; p < d->nprops; p++) {
                    const PropDef* pd = &d->props[p];
                    if (n->prop[p] == pd->def && !all) continue;
                    const char* lab = i18n_text(pd->label, LANG_EN);
                    jw_key(&w, lab && lab[0] ? lab : pd->label);
                    if (pd->items && n->prop[p] >= 0 && n->prop[p] < pd->count) {
                        const char* it = i18n_text(pd->items[n->prop[p]], LANG_EN);
                        jw_str(&w, it && it[0] ? it : pd->items[n->prop[p]]);
                    } else jw_int(&w, n->prop[p]);
                }
                jw_obj_end(&w);
            }
        }
        if (d) { // unlinked inputs that differ from their default
            bool open = false;
            for (int k = 0; k < d->nin; k++) {
                const SocketDef* sd = &d->in[k];
                if (sd->type == SOCK_SHADER || (sd->flags & SOCKF_HIDE_VALUE)) continue;
                if (nodetree_input_link(t, i, k) >= 0) continue;
                if (!all && value_is_default(sd, n->in[k])) continue;
                if (!open) {
                    jw_key(&w, "inputs");
                    jw_obj_begin(&w);
                    open = true;
                }
                char ref[96];
                jw_key(&w, socket_ref(d->in, d->nin, k, ref, sizeof ref));
                write_socket_value(&w, sd, n->in[k]);
            }
            if (open) jw_obj_end(&w);
        }
        if (node_type_uses_image(n->type) && n->image[0]) jw_kstr(&w, "image", n->image);
        write_node_data(&w, n);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_key(&w, "links");
    jw_arr_begin(&w);
    for (int i = 0; t && i < t->link_count; i++) {
        const NodeLink* l = &t->links[i];
        const NodeDef* df = node_def(t->nodes[l->from].type);
        const NodeDef* dt = node_def(t->nodes[l->to].type);
        char out[96] = "?", in[96] = "?", from[200], to[200];
        if (df && l->from_sock < df->nout) socket_ref(df->out, df->nout, l->from_sock, out, sizeof out);
        if (dt && l->to_sock < dt->nin) socket_ref(dt->in, dt->nin, l->to_sock, in, sizeof in);
        snprintf(from, sizeof from, "%s.%s", names[l->from], out);
        snprintf(to, sizeof to, "%s.%s", names[l->to], in);
        jw_arr_begin(&w); // as edit_material's "links" takes them
        jw_str(&w, from);
        jw_str(&w, to);
        jw_arr_end(&w);
    }
    jw_arr_end(&w);
    free(names);
    *out_writer = w;
    return true;
}

// --- get_data / set_data ----------------------------------------------------------------------------------------------

static int t_get_data(McpCall* c) {
    const char* paths[64];
    int n = mcp_arg_names(c, "paths", paths, 64);
    if (!n) return mcp_fail(c, "\"paths\": a list of Data API paths (search_api kind=property)");
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    for (int i = 0; i < n; i++) {
        DataValue v;
        char err[200];
        jw_key(&w, paths[i]);
        if (!data_get(scene_of(c), paths[i], &v, err, sizeof err)) {
            char e[220];
            snprintf(e, sizeof e, "error: %s", err);
            jw_str(&w, e);
            continue;
        }
        if (v.type == 'n') jw_float(&w, r3(v.num[0]));
        else if (v.type == 'b') jw_bool(&w, v.num[0] != 0);
        else if (v.type == 's') jw_str(&w, v.text);
        else {
            jw_arr_begin(&w);
            for (int k = 0; k < v.n; k++) jw_float(&w, r3(v.num[k]));
            jw_arr_end(&w);
        }
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

static bool json_to_data(const JsonValue* v, DataValue* out) {
    if (!v) return false;
    switch (v->type) {
    case JSON_NUMBER: *out = data_number(v->num); return true;
    case JSON_TRUE:
    case JSON_FALSE: *out = data_bool(v->type == JSON_TRUE); return true;
    case JSON_STRING: *out = data_text(v->str); return true;
    case JSON_ARRAY:
        if (v->count < 2 || v->count > 4) return false;
        memset(out, 0, sizeof *out);
        out->type = 'v';
        out->n = (int)v->count;
        for (uint32_t i = 0; i < v->count; i++) out->num[i] = json_num(json_at(v, i), 0);
        return true;
    default: return false;
    }
}

static int t_set_data(McpCall* c) {
    const JsonValue* vals = mcp_arg(c, "values");
    if (!vals || vals->type != JSON_OBJECT || !vals->count) return mcp_fail(c, "\"values\": {\"path\": value, ...}");
    Scene* s = scene_of(c);
    int ok = 0, bad = 0;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    data_batch_begin(s); // many vertices: each mesh refreshed once, at the end
    for (uint32_t i = 0; i < vals->count; i++) {
        const JsonMember* m = &vals->members[i];
        DataValue v;
        char err[200] = "";
        jw_key(&w, m->key);
        if (!json_to_data(&m->value, &v)) {
            jw_str(&w, "error: the value must be a number, true/false, a text or 2-4 numbers");
            bad++;
            continue;
        }
        if (data_set(s, m->key, &v, err, sizeof err)) {
            jw_str(&w, "ok");
            ok++;
        } else {
            char e[220];
            snprintf(e, sizeof e, "error: %s", err);
            jw_str(&w, e);
            bad++;
        }
    }
    data_batch_end(s);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    if (ok) {
        scene_evaluate(s, -1);
        c->changed = true;
    }
    if (bad && !ok) c->error = true;
    return MCP_DONE;
}

// --- search_api / get_api / evaluate -----------------------------------------------------------------------------

static int t_search_api(McpCall* c) {
    const char* q = mcp_arg_str(c, "query", "");
    const char* kind_s = mcp_arg_str(c, "kind", NULL);
    int kind = api_kind_from_name(kind_s);
    if (kind == -2) return mcp_fail(c, "kind: tool, operator, action, property, node, modifier, format, example or all");
    int limit = (int)mcp_arg_num(c, "limit", 12);
    if (limit < 1) limit = 1;
    if (limit > 60) limit = 60;
    const ApiEntry* found[60];
    int n = api_ref_search(q, kind, found, limit);
    if (!n) {
        mcp_printf(c, "nothing matches \"%s\"; try other words (Blender's names work: SUBSURF, BEVEL, ShaderNodeTexNoise)", q);
        return MCP_DONE;
    }
    for (int i = 0; i < n; i++) mcp_printf(c, "%s%s %s", i ? "\n" : "", api_kind_name(found[i]->kind), found[i]->summary);
    mcp_puts(c, "\n(get_api {\"id\"} for the arguments, sockets or settings)");
    return MCP_DONE;
}

static int t_get_api(McpCall* c) {
    const char* ids[16];
    int n = mcp_arg_names(c, "id", ids, 16);
    if (!n) n = mcp_arg_names(c, "ids", ids, 16);
    if (!n) return mcp_fail(c, "\"id\": an id from search_api (object.add, GROUP, SUBSURF, ShaderNodeTexNoise...)");
    for (int i = 0; i < n; i++) {
        const ApiEntry* e = api_ref_find(ids[i]);
        if (i) mcp_puts(c, "\n\n");
        if (!e) mcp_printf(c, "%s: not found (search_api finds ids)", ids[i]);
        else mcp_printf(c, "%s %s", api_kind_name(e->kind), e->detail);
    }
    return MCP_DONE;
}

static int t_evaluate(McpCall* c) {
    const char* e = mcp_arg_str(c, "expression", NULL);
    if (!e) return mcp_fail(c, "\"expression\" is required");
    const char* unit = mcp_arg_str(c, "unit", "none");
    int kind = NUMU_NONE;
    if (!strcmp(unit, "length")) kind = NUMU_LENGTH;
    else if (!strcmp(unit, "angle")) kind = NUMU_ANGLE;
    else if (!strcmp(unit, "time")) kind = NUMU_TIME;
    else if (!strcmp(unit, "mass")) kind = NUMU_MASS;
    double v = 0;
    char err[200] = "";
    float frame = (float)mcp_arg_num(c, "frame", (double)scene_of(c)->frame_current);
    if (!num_expr_eval(e, num_unit(kind, 1.0), frame, &v, err, sizeof err)) return mcp_fail(c, "%s", err);
    mcp_printf(c, "%.7g", v); // the evaluator works in float precision
    return MCP_DONE;
}

// --- run_operator -----------------------------------------------------------------------------------------------------

// The operator's arguments from an object ({"x":1,"type":"cube"}) or a line ("x=1 type=cube").
static void args_line(const JsonValue* a, char* out, size_t cap) {
    out[0] = '\0';
    if (!a) return;
    if (a->type == JSON_STRING) {
        snprintf(out, cap, "%s", a->str);
        return;
    }
    size_t n = 0;
    for (uint32_t i = 0; a->type == JSON_OBJECT && i < a->count && n + 8 < cap; i++) {
        const JsonMember* m = &a->members[i];
        char val[200];
        if (m->value.type == JSON_STRING) {
            size_t k = 0;
            val[k++] = '"';
            for (const char* p = m->value.str; *p && k + 3 < sizeof val; p++) {
                if (*p == '"') val[k++] = '\\';
                val[k++] = *p;
            }
            val[k++] = '"';
            val[k] = '\0';
        } else if (m->value.type == JSON_NUMBER) snprintf(val, sizeof val, "%.9g", m->value.num);
        else if (m->value.type == JSON_TRUE || m->value.type == JSON_FALSE) snprintf(val, sizeof val, "%s", m->value.type == JSON_TRUE ? "true" : "false");
        else if (m->value.type == JSON_ARRAY) { // a vector for data.set value=(1, 2, 3)
            size_t k = 0;
            val[k++] = '(';
            for (uint32_t j = 0; j < m->value.count && k + 24 < sizeof val; j++)
                k += (size_t)snprintf(val + k, sizeof val - k, "%s%.9g", j ? "," : "", json_num(json_at(&m->value, j), 0));
            val[k++] = ')';
            val[k] = '\0';
        } else continue;
        n += (size_t)snprintf(out + n, cap - n, "%s%s=%s", n ? " " : "", m->key, val);
    }
}

static const char* op_result_name(int r) {
    switch (r) {
    case OP_DONE: return "done";
    case OP_NOTHING: return "nothing changed";
    case OP_REFUSED: return "refused";
    case OP_UNKNOWN: return "unknown operator";
    case OP_BAD_ARGS: return "bad arguments";
    default: return "?";
    }
}

static int run_one(McpCall* c, OpContext* oc, const char* line, JsonWriter* w) {
    char err[240] = "";
    char id[96];
    const char* p = line;
    while (*p == ' ') p++; // as op_call_line reads it
    snprintf(id, sizeof id, "%s", p);
    char* sp = strchr(id, ' ');
    if (sp) *sp = '\0';
    const OpDef* d = op_find(id);
    int r;
    // Outside Object Mode only what the person's keys do, and reading: the data operators (some don't check the mode
    // themselves) never run under the mode's own data.
    if (c->mode_lock[0] && d && d->action < 0 && strcmp(d->id, "data.get") != 0) {
        r = OP_REFUSED;
        snprintf(err, sizeof err, "%s", c->mode_lock);
        oc->message[0] = '\0';
    } else r = op_call_line(oc, line, err, sizeof err);
    if (r == OP_DONE) c->changed = true;
    if (d && d->action >= 0 && r >= 0) c->own_undo = true; // a keymap action records its own undo step
    jw_obj_begin(w);
    jw_kstr(w, "op", line);
    // a keymap action runs as its key, on a next frame: it has not happened yet
    jw_kstr(w, "result", d && d->action >= 0 && r == OP_NOTHING ? "queued (runs on a next frame, in order)" : op_result_name(r));
    if (r < 0 && err[0]) jw_kstr(w, "why", err);
    if (r >= 0 && oc->message[0]) jw_kstr(w, "answer", oc->message);
    jw_obj_end(w);
    return r;
}

static int t_run_operator(McpCall* c) {
    OpContext oc;
    mcp_op_ctx(c, &oc);
    JsonWriter w;
    jw_init(&w);
    jw_arr_begin(&w);
    int fails = 0, runs = 0;
    const char* op = mcp_arg_str(c, "operator", NULL);
    if (op) {
        char args[600], line[720];
        args_line(mcp_arg(c, "args"), args, sizeof args);
        snprintf(line, sizeof line, "%s%s%s", op, args[0] ? " " : "", args);
        fails += run_one(c, &oc, line, &w) < 0;
        runs++;
    }
    const char* lines[32];
    int n = mcp_arg_names(c, "lines", lines, 32);
    for (int i = 0; i < n; i++) {
        int r = run_one(c, &oc, lines[i], &w);
        runs++;
        if (r < 0) {
            fails++;
            break; // the next lines may count on this one
        }
    }
    jw_arr_end(&w);
    if (!runs) {
        jw_free(&w);
        return mcp_fail(c, "\"operator\" (with \"args\") or \"lines\" (\"id name=value ...\") is required; search_api finds operators");
    }
    mcp_put_json(c, &w);
    if (fails) c->error = true;
    if (c->changed) scene_evaluate(scene_of(c), -1);
    return MCP_DONE;
}

// --- create_object / transform_objects / delete_objects / move_to_collection -----------------------------------

void mcp_select_only(Scene* s, int i) {
    scene_deselect_all(s);
    s->objects[i].selected = true;
    s->active = i;
}

int mcp_put_in_collection(Scene* s, int obj, const char* name, bool create) {
    int col = scene_coll_find(s, name);
    if (col < 0 && create) col = scene_coll_new(s, 0, name);
    if (col < 0) return -1;
    if (col > 0 && strcmp(scene_coll_name(s, col), name) != 0) scene_coll_rename(s, col, name);
    scene_coll_move_object(s, obj, col);
    return col;
}

// --- look_at ----------------------------------------------------------------------------------------------------------

// The world matrix at `from` whose -Z goes to `to` with +Y up (Blender's to_track_quat('-Z', 'Y'): cameras and lights);
// straight down or up, X stays X.
static mat4 look_matrix(vec3 from, vec3 to) {
    vec3 z = v3_norm(v3_sub(from, to));
    vec3 x = v3_cross(v3(0, 0, 1), z);
    x = v3_len(x) < 1e-6f ? v3(1, 0, 0) : v3_norm(x);
    vec3 y = v3_cross(z, x);
    mat4 m = mat4_identity();
    m.m[0] = x.x, m.m[1] = x.y, m.m[2] = x.z;
    m.m[4] = y.x, m.m[5] = y.y, m.m[6] = y.z;
    m.m[8] = z.x, m.m[9] = z.y, m.m[10] = z.z;
    m.m[12] = from.x, m.m[13] = from.y, m.m[14] = from.z;
    return m;
}

// Turns the object to the point: only its rotation changes. The parents' matrices must be up to date.
static void object_look_at(Object* o, vec3 target) {
    vec3 loc = o->loc, scale = o->scale;
    object_set_world_matrix(o, look_matrix(object_world_pos(o), target));
    o->loc = loc;
    o->scale = scale;
}

// The "look_at" argument: 0 absent, 1 read, -1 after mcp_fail (wrong shape, or together with rotation).
static int arg_look_at(McpCall* c, vec3* out) {
    const JsonValue* v = mcp_arg(c, "look_at");
    if (!v || v->type == JSON_NULL) return 0;
    if (v->type != JSON_ARRAY || !mcp_arg_vec3(c, "look_at", out) || !isfinite(out->x) || !isfinite(out->y) || !isfinite(out->z)) {
        mcp_fail(c, "\"look_at\" must be a world point [x,y,z]: nothing was changed");
        return -1;
    }
    if (mcp_arg(c, "rotation")) {
        mcp_fail(c, "give \"rotation\" or \"look_at\", not both: nothing was changed");
        return -1;
    }
    return 1;
}

// --- The primitives' sizes (PrimParams, scene.h) ------------------------------------------------------------------------

enum { PP_SIZE, PP_RADIUS, PP_DEPTH, PP_SEGMENTS, PP_RINGS, PP_SUBDIVISIONS, PP_MINOR, PP_COUNT };
static const char* const k_pp_names[PP_COUNT] = { "size", "radius", "depth", "segments", "rings", "subdivisions", "minor_radius" };
#define PPB(k) (1 << (k))
static const struct {
    const char* name;
    PrimitiveType type;
    int takes;
} k_prims[] = {
    { "plane", PRIM_PLANE, PPB(PP_SIZE) },
    { "cube", PRIM_CUBE, PPB(PP_SIZE) },
    { "sphere", PRIM_UV_SPHERE, PPB(PP_RADIUS) | PPB(PP_SEGMENTS) | PPB(PP_RINGS) },
    { "icosphere", PRIM_ICO_SPHERE, PPB(PP_RADIUS) | PPB(PP_SUBDIVISIONS) },
    { "cylinder", PRIM_CYLINDER, PPB(PP_RADIUS) | PPB(PP_DEPTH) | PPB(PP_SEGMENTS) },
    { "cone", PRIM_CONE, PPB(PP_RADIUS) | PPB(PP_DEPTH) | PPB(PP_SEGMENTS) },
    { "torus", PRIM_TORUS, PPB(PP_RADIUS) | PPB(PP_SEGMENTS) | PPB(PP_RINGS) | PPB(PP_MINOR) },
};

// The size arguments of create_object over the type's defaults: *prim the primitive when any was given (else -1). One
// the type does not take, or a value out of its range, is refused. False after mcp_fail.
static bool arg_prim_params(McpCall* c, const char* type, PrimParams* p, int* prim) {
    *prim = -1;
    int row = -1;
    for (int i = 0; i < (int)(sizeof k_prims / sizeof k_prims[0]); i++)
        if (strcmp(type, k_prims[i].name) == 0) row = i;
    if (row >= 0) prim_params_default(k_prims[row].type, p);
    for (int k = 0; k < PP_COUNT; k++) {
        const JsonValue* v = mcp_arg(c, k_pp_names[k]);
        if (!v || v->type == JSON_NULL) continue;
        if (row < 0) {
            mcp_fail(c, "a %s does not take \"%s\" (only plane, cube, sphere, icosphere, cylinder, cone and torus have sizes): nothing was made", type,
                     k_pp_names[k]);
            return false;
        }
        if (!(k_prims[row].takes & PPB(k))) {
            char takes[160] = "";
            for (int j = 0, n = 0; j < PP_COUNT && n < (int)sizeof takes - 1; j++)
                if (k_prims[row].takes & PPB(j)) n += snprintf(takes + n, sizeof takes - (size_t)n, "%s%s", n ? ", " : "", k_pp_names[j]);
            mcp_fail(c, "a %s does not take \"%s\" (it takes %s): nothing was made", type, k_pp_names[k], takes);
            return false;
        }
        PrimitiveType t = k_prims[row].type;
        bool whole = k == PP_SEGMENTS || k == PP_RINGS || k == PP_SUBDIVISIONS;
        double lo = k == PP_SUBDIVISIONS ? 0 : k == PP_RINGS && t == PRIM_UV_SPHERE ? 2 : whole ? 3 : 1e-4;
        double hi = k == PP_SUBDIVISIONS ? 6 : whole ? 512 : 1e6;
        if (v->type != JSON_NUMBER || !(v->num >= lo && v->num <= hi) || (whole && v->num != floor(v->num))) {
            mcp_fail(c, "\"%s\" of a %s must be %s from %g to %.10g: nothing was made", k_pp_names[k], type, whole ? "a whole number" : "a number", lo, hi);
            return false;
        }
        float f = (float)v->num;
        switch (k) {
        case PP_SIZE: p->size = f; break;
        case PP_RADIUS: p->radius = f; break;
        case PP_DEPTH: p->depth = f; break;
        case PP_SEGMENTS: p->segments = (int)v->num; break;
        case PP_RINGS: p->rings = (int)v->num; break;
        case PP_SUBDIVISIONS: p->subdivisions = (int)v->num; break;
        default: p->minor_radius = f; break;
        }
        *prim = (int)t;
    }
    return true;
}

static int t_create_object(McpCall* c) {
    Scene* s = scene_of(c);
    const char* type = mcp_arg_str(c, "type", "cube");
    static const char* const vecs[] = { "location", "rotation", "scale", "color", NULL };
    if (!vec3_args_ok(c, vecs)) return MCP_DONE;
    vec3 at = s->cursor;
    mcp_arg_vec3(c, "location", &at);
    vec3 target = v3(0, 0, 0);
    int look = arg_look_at(c, &target);
    if (look < 0) return MCP_DONE;
    if (look && v3_len(v3_sub(target, at)) < 1e-6f) return mcp_fail(c, "\"look_at\" is the object's own position: nothing was made");
    PrimParams pp;
    int prim = -1;
    if (!arg_prim_params(c, type, &pp, &prim)) return MCP_DONE;
    int made = -1;
    if (!strcasecmp(type, "light")) {
        const char* lt = mcp_arg_str(c, "light_type", "POINT");
        static const char* const names[] = { "POINT", "SUN", "SPOT", "AREA" };
        int t = -1;
        for (int i = 0; i < 4; i++)
            if (!strcasecmp(lt, names[i])) t = i;
        if (t < 0) return mcp_fail(c, "light_type: POINT, SUN, SPOT or AREA");
        made = scene_add_light_type(s, at, t);
        if (made >= 0) mcp_select_only(s, made);
    } else {
        OpContext oc;
        mcp_op_ctx(c, &oc);
        char line[200], err[240] = "";
        snprintf(line, sizeof line, "object.add type=%s x=%.9g y=%.9g z=%.9g", type, at.x, at.y, at.z);
        int r = op_call_line(&oc, line, err, sizeof err);
        if (r != OP_DONE) return mcp_fail(c, "%s", err[0] ? err : oc.message);
        made = s->active;
    }
    if (made < 0 || made >= s->object_count) return mcp_fail(c, "the object could not be made (the scene is full?)");
    c->changed = true;
    Object* o = &s->objects[made];
    if (prim >= 0 && o->type == OBJ_MESH && o->mesh >= 0) { // the new object's own mesh (no GPU buffers yet) at the sizes asked
        Mesh* m = &s->meshes[o->mesh];
        mesh_free(m);
        mesh_reset(m);
        mesh_build_primitive_params(m, (PrimitiveType)prim, &pp);
        m->refcount = 1;
    }
    const char* name = mcp_arg_str(c, "name", NULL);
    if (name && name[0]) scene_rename_object(s, made, name);
    vec3 v;
    if (mcp_arg_vec3(c, "rotation", &v)) o->rot = v3(TL_DEG2RAD(v.x), TL_DEG2RAD(v.y), TL_DEG2RAD(v.z));
    if (mcp_arg_vec3(c, "scale", &v)) o->scale = v;
    if (o->type == OBJ_LIGHT && mcp_arg(c, "energy")) o->light_power_w = (float)mcp_arg_num(c, "energy", o->light_power_w);
    if (o->type == OBJ_LIGHT && mcp_arg_vec3(c, "color", &v)) o->light_color[0] = v.x, o->light_color[1] = v.y, o->light_color[2] = v.z;
    const char* coll = mcp_arg_str(c, "collection", NULL);
    if (coll && mcp_put_in_collection(s, made, coll, true) < 0) mcp_printf(c, "(collection \"%s\" could not be made) ", coll);
    const char* mat = mcp_arg_str(c, "material", NULL);
    if (mat) {
        int mi = mcp_find_material(s, mat);
        if (mi < 0) mcp_printf(c, "(no material \"%s\") ", mat);
        else object_set_material(o, mi);
    }
    const char* parent = mcp_arg_str(c, "parent", NULL);
    if (parent) {
        OpContext oc;
        mcp_op_ctx(c, &oc);
        char line[200], err[240] = "";
        snprintf(line, sizeof line, "object.parent_set parent=\"%s\"", parent);
        if (op_call_line(&oc, line, err, sizeof err) < 0) mcp_printf(c, "(parent: %s) ", err);
    }
    if (look) {
        scene_update_world(s);
        object_look_at(&s->objects[made], target);
    }
    scene_evaluate(s, -1);
    JsonWriter w;
    jw_init(&w);
    mcp_write_object_brief(&w, s, made);
    mcp_put_json(c, &w);
    snprintf(c->undo_label, sizeof c->undo_label, "create_object %s", s->objects[made].name);
    return MCP_DONE;
}

static int t_transform_objects(McpCall* c) {
    Scene* s = scene_of(c);
    const char* names[256];
    int n = mcp_arg_names(c, "names", names, 256);
    if (!n) return mcp_fail(c, "\"names\": the objects");
    bool rel = mcp_arg_bool(c, "relative", false);
    static const char* const vecs[] = { "location", "rotation", "scale", NULL };
    if (!vec3_args_ok(c, vecs)) return MCP_DONE;
    vec3 target = v3(0, 0, 0);
    int look = arg_look_at(c, &target);
    if (look < 0) return MCP_DONE;
    vec3 loc = v3(0, 0, 0), rot = loc, scl = loc;
    bool hl = mcp_arg_vec3(c, "location", &loc), hr = mcp_arg_vec3(c, "rotation", &rot), hs = mcp_arg_vec3(c, "scale", &scl);
    if (!hl && !hr && !hs && !look) return mcp_fail(c, "give location, rotation (degrees), scale and/or look_at");
    if (look) { // checked on copies, before anything moves: no object may end up on the point it must look at
        scene_update_world(s);
        for (int k = 0; k < n; k++) {
            int i = mcp_find_object(s, names[k]);
            if (i < 0) continue;
            Object copy = s->objects[i];
            if (hl) copy.loc = rel ? v3_add(copy.loc, loc) : loc;
            if (v3_len(v3_sub(target, object_world_pos(&copy))) < 1e-6f)
                return mcp_fail(c, "\"look_at\" is the position of \"%s\": nothing was changed", s->objects[i].name);
        }
    }
    int done = 0;
    int turned[256], turn_count = 0;
    for (int k = 0; k < n; k++) {
        int i = mcp_find_object(s, names[k]);
        if (i < 0) {
            mcp_printf(c, "no object \"%s\"; ", names[k]);
            continue;
        }
        Object* o = &s->objects[i];
        vec3 r = v3(TL_DEG2RAD(rot.x), TL_DEG2RAD(rot.y), TL_DEG2RAD(rot.z));
        if (hl) o->loc = rel ? v3_add(o->loc, loc) : loc;
        if (hr) o->rot = rel ? v3_add(o->rot, r) : r;
        if (hs) o->scale = rel ? v3(o->scale.x * scl.x, o->scale.y * scl.y, o->scale.z * scl.z) : scl;
        if (look) turned[turn_count++] = i;
        done++;
    }
    for (int depth = 0, left = turn_count; left > 0 && depth <= s->object_count; depth++) // parents first: a child looks from where it ends up
        for (int k = 0; k < turn_count; k++) {
            if (turned[k] < 0) continue;
            int d = 0;
            for (int p = s->objects[turned[k]].parent; p >= 0 && d < s->object_count; p = s->objects[p].parent) d++;
            if (d != depth) continue;
            scene_update_world(s);
            object_look_at(&s->objects[turned[k]], target);
            turned[k] = -1;
            left--;
        }
    if (done) {
        c->changed = true;
        scene_evaluate(s, -1);
    }
    mcp_printf(c, "%d transformed", done);
    if (!done) c->error = true;
    return MCP_DONE;
}

static int t_delete_objects(McpCall* c) {
    Scene* s = scene_of(c);
    const char* names[256];
    int n = mcp_arg_names(c, "names", names, 256);
    if (!n) return mcp_fail(c, "\"names\": the objects to delete");
    scene_deselect_all(s);
    int marked = 0;
    for (int k = 0; k < n; k++) {
        int i = mcp_find_object(s, names[k]);
        if (i < 0) mcp_printf(c, "no object \"%s\"; ", names[k]);
        else if (!s->objects[i].selected) s->objects[i].selected = true, marked++;
    }
    if (!marked) return mcp_fail(c, "nothing to delete");
    OpContext oc;
    mcp_op_ctx(c, &oc);
    char err[240] = "";
    int before = s->object_count;
    int r = op_call_line(&oc, "object.delete", err, sizeof err);
    if (r < 0) return mcp_fail(c, "%s", err);
    if (oc.delete_selected) c->own_undo = true; // the program's delete pushed "Delete"
    else c->changed = true;
    mcp_printf(c, "%d deleted", before - s->object_count);
    return MCP_DONE;
}

static int t_move_to_collection(McpCall* c) {
    Scene* s = scene_of(c);
    const char* names[256];
    int n = mcp_arg_names(c, "objects", names, 256);
    const char* coll = mcp_arg_str(c, "collection", NULL);
    if (!n || !coll) return mcp_fail(c, "\"objects\" and \"collection\" are required");
    bool link = mcp_arg_bool(c, "link", false);
    // everything is checked first: a name that isn't there changes nothing
    const JsonValue* list = mcp_arg(c, "objects");
    if (list->type == JSON_ARRAY && (size_t)n != json_len(list)) return mcp_fail(c, "\"objects\" are names (at most 256): nothing was changed");
    char missing[600] = "";
    for (int k = 0, len = 0; k < n && len < (int)sizeof missing - 1; k++)
        if (mcp_find_object(s, names[k]) < 0) len += snprintf(missing + len, sizeof missing - (size_t)len, "%s\"%s\"", len ? ", " : "", names[k]);
    if (missing[0]) return mcp_fail(c, "no object named %s (list_objects has the names): nothing was changed", missing);
    const JsonValue* pv = mcp_arg(c, "parent");
    const char* parent = mcp_arg_str(c, "parent", NULL);
    if (pv && pv->type != JSON_NULL && (!parent || !parent[0])) return mcp_fail(c, "\"parent\" is a collection's name: nothing was changed");
    int col = scene_coll_find(s, coll);
    bool to_root = parent && strcasecmp(parent, "Scene Collection") == 0;
    int pi = !parent ? -1 : to_root ? 0 : scene_coll_find(s, parent);
    if (parent && (strcasecmp(parent, coll) == 0 || col == 0 || (col > 0 && pi > 0 && scene_coll_is_ancestor(s, col, pi))))
        return mcp_fail(c, "\"parent\": \"%s\" can't go inside \"%s\" (itself, one of its own children, or the Scene Collection): nothing was changed",
                        coll, parent);
    if (parent && pi < 0) { // made if missing, like the collection
        pi = scene_coll_new(s, 0, parent);
        if (pi < 0) return mcp_fail(c, "the parent collection could not be made");
        col = scene_coll_find(s, coll);
    }
    if (col < 0) col = scene_coll_new(s, parent ? pi : 0, coll);
    else if (parent && col > 0) {
        if (!scene_coll_move(s, col, pi, -1)) return mcp_fail(c, "\"%s\" could not be moved under \"%s\"", coll, parent);
        col = scene_coll_find(s, coll);
    }
    if (col < 0) return mcp_fail(c, "the collection could not be made");
    if (col > 0 && strcmp(scene_coll_name(s, col), coll) != 0) scene_coll_rename(s, col, coll);
    int done = 0;
    for (int k = 0; k < n; k++) {
        int i = mcp_find_object(s, names[k]);
        if (i < 0) continue;
        if (link) scene_coll_link(s, col, i);
        else scene_coll_move_object(s, i, col);
        done++;
    }
    c->changed = true;
    scene_evaluate(s, -1);
    mcp_printf(c, "%d in \"%s\"", done, scene_coll_name(s, col));
    return MCP_DONE;
}

// --- Materials ------------------------------------------------------------------------------------------------------

static int find_node(const NodeTree* t, const char* name) {
    if (!t || !name) return -1;
    if (name[0] == '#') {
        int i = atoi(name + 1);
        return i >= 0 && i < t->node_count ? i : -1;
    }
    NodeNameText* names = tree_node_names(t); // the name get_material shows
    int found = -1;
    for (int i = 0; names && found < 0 && i < t->node_count; i++)
        if (!strcasecmp(names[i], name)) found = i;
    free(names);
    if (found >= 0) return found;
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < t->node_count; i++) {
            const Node* n = &t->nodes[i];
            const NodeDef* d = node_def(n->type);
            if (pass == 0 && n->label[0] && !strcasecmp(n->label, name)) return i;
            if (pass == 1 && d && !n->label[0]) {
                const char* en = i18n_text(d->label, LANG_EN);
                if (!strcasecmp(d->label, name) || (en && !strcasecmp(en, name))) return i;
            }
            if (pass == 2 && d && !strcasecmp(d->idname, name)) return i;
        }
    return -1;
}

static int find_socket(const SocketDef* socks, int n, const char* name) {
    if (!name) return -1;
    if (isdigit((unsigned char)name[0])) {
        int k = atoi(name);
        return k >= 0 && k < n ? k : -1;
    }
    for (int k = 0; k < n; k++)
        if (!strcasecmp(socks[k].name, name) || !strcasecmp(socket_ident(&socks[k]), name)) return k;
    for (int k = 0; k < n; k++)
        if (socks[k].label && !strcasecmp(socks[k].label, name)) return k;
    return -1;
}

// The text that finds socket k again: its name, else (a repeated one, as Math's "Value") its identifier or its number.
static const char* socket_ref(const SocketDef* socks, int n, int k, char* buf, size_t cap) {
    if (find_socket(socks, n, socks[k].name) == k) snprintf(buf, cap, "%s", socks[k].name);
    else if (find_socket(socks, n, socket_ident(&socks[k])) == k) snprintf(buf, cap, "%s", socket_ident(&socks[k]));
    else snprintf(buf, cap, "%d", k);
    return buf;
}

// "Node Name.Socket Name": the node and the socket (inputs, or outputs when out). The split is the last dot that
// leaves a node and one of its sockets ("Principled BSDF.001.Base Color" works).
static bool node_socket(const NodeTree* t, const char* text, bool out, int* node, int* sock) {
    char buf[200];
    snprintf(buf, sizeof buf, "%s", text ? text : "");
    for (size_t i = strlen(buf); i-- > 1;) {
        if (buf[i] != '.') continue;
        buf[i] = '\0';
        int n = find_node(t, buf);
        const NodeDef* d = n >= 0 ? node_def(t->nodes[n].type) : NULL;
        int k = d ? (out ? find_socket(d->out, d->nout, buf + i + 1) : find_socket(d->in, d->nin, buf + i + 1)) : -1;
        buf[i] = '.';
        if (k >= 0) {
            *node = n;
            *sock = k;
            return true;
        }
    }
    return false;
}

static bool set_input(Node* n, const NodeDef* d, int k, const JsonValue* v, char* why, size_t cap) {
    const SocketDef* sd = &d->in[k];
    if (sd->flags & SOCKF_MENU) {
        const char* s = json_str(v, NULL);
        for (int i = 0; s && i < sd->nitems; i++) {
            const char* en = i18n_text(sd->items[i], LANG_EN);
            if (!strcasecmp(s, sd->items[i]) || (en && !strcasecmp(s, en))) {
                n->in[k][0] = (float)(sd->item_values ? sd->item_values[i] : i);
                return true;
            }
        }
        for (int i = 0; v && v->type == JSON_NUMBER && i < sd->nitems; i++)
            if (v->num == (double)(sd->item_values ? sd->item_values[i] : i)) {
                n->in[k][0] = (float)v->num;
                return true;
            }
        snprintf(why, cap, "%s: one of the menu's items", sd->name);
        return false;
    }
    if (sd->flags & SOCKF_BOOL) {
        if (!v || (v->type != JSON_TRUE && v->type != JSON_FALSE && v->type != JSON_NUMBER)) {
            snprintf(why, cap, "%s: true or false", sd->name);
            return false;
        }
        n->in[k][0] = json_bool(v, json_num(v, 0) != 0) ? 1.0f : 0.0f;
        return true;
    }
    if (v && v->type == JSON_NUMBER) {
        if (sd->type == SOCK_FLOAT) n->in[k][0] = (float)v->num;
        else
            for (int i = 0; i < 3; i++) n->in[k][i] = (float)v->num;
        if (sd->type == SOCK_COLOR) n->in[k][3] = 1.0f;
        return true;
    }
    uint32_t low = sd->type == SOCK_FLOAT ? 1 : 3, high = sd->type == SOCK_FLOAT ? 1 : 4;
    bool ok = v && v->type == JSON_ARRAY && v->count >= low && v->count <= high;
    for (uint32_t i = 0; ok && i < v->count; i++) ok = v->items[i].type == JSON_NUMBER;
    if (ok) {
        for (uint32_t i = 0; i < v->count; i++) n->in[k][i] = (float)v->items[i].num;
        if (sd->type == SOCK_COLOR && v->count == 3) n->in[k][3] = 1.0f;
        return true;
    }
    snprintf(why, cap, "%s: a number%s", sd->name, sd->type == SOCK_FLOAT ? "" : " or a list of 3 or 4 numbers");
    return false;
}

static bool set_prop(Node* n, const NodeDef* d, const char* pname, const JsonValue* v, char* why, size_t cap) {
    int p = -1;
    if (isdigit((unsigned char)pname[0])) p = atoi(pname);
    for (int i = 0; p < 0 && i < d->nprops; i++) {
        const char* en = i18n_text(d->props[i].label, LANG_EN);
        if (!strcasecmp(d->props[i].label, pname) || (en && !strcasecmp(en, pname))) p = i;
    }
    if (p < 0 || p >= d->nprops) {
        snprintf(why, cap, "%s has no property \"%s\" (get_api %s)", d->idname, pname, d->idname);
        return false;
    }
    const PropDef* pd = &d->props[p];
    if (!pd->items) {
        if (!v || (v->type != JSON_TRUE && v->type != JSON_FALSE && v->type != JSON_NUMBER)) {
            snprintf(why, cap, "%s: true or false", pname);
            return false;
        }
        n->prop[p] = json_bool(v, json_num(v, 0) != 0) ? 1 : 0;
        return true;
    }
    const char* s = json_str(v, NULL);
    for (int i = 0; s && i < pd->count; i++) {
        const char* en = i18n_text(pd->items[i], LANG_EN);
        if (!strcasecmp(s, pd->items[i]) || (en && !strcasecmp(s, en))) {
            n->prop[p] = i;
            return true;
        }
    }
    if (v && v->type == JSON_NUMBER && v->num >= 0 && v->num < pd->count) {
        n->prop[p] = (int)v->num;
        return true;
    }
    snprintf(why, cap, "%s: one of its items (get_api %s)", pname, d->idname);
    return false;
}

// --- A node's data outside its sockets and props ---------------------------------------------------------------------
// The keys of add_nodes entries and, as {"Node name": data}, arguments of the call itself. All validated: false (why)
// leaves the node as it was.

enum { NODE_DATA_VALUE, NODE_DATA_RAMP, NODE_DATA_CURVES, NODE_DATA_ATTRIBUTE, NODE_DATA_SUN, NODE_DATA_COUNT };
static const char* const k_node_data[NODE_DATA_COUNT] = { "value", "ramp", "curves", "attribute", "sun_object" };

#define NODE_VALUE_LIMIT 1e15 // a Value, an RGB component, a Normal's
#define NODE_POINT_LIMIT 1e4  // a ramp color, a curve point
#define NODE_ATTR_NAME_BYTES 63

static bool number_within(const JsonValue* v, double lo, double hi, float* out) {
    if (!v || v->type != JSON_NUMBER || !(v->num >= lo && v->num <= hi)) return false;
    *out = (float)v->num;
    return true;
}

static bool set_node_value(Node* n, const JsonValue* v, char* why, size_t cap) {
    if (n->type == NODE_VALUE) {
        if (number_within(v, -NODE_VALUE_LIMIT, NODE_VALUE_LIMIT, &n->value[0])) return true;
        snprintf(why, cap, "\"value\" of a Value node is a finite number");
        return false;
    }
    if (n->type != NODE_RGB && n->type != NODE_NORMAL) {
        snprintf(why, cap, "\"value\" is only of the RGB, Value and Normal nodes (a socket: \"inputs\")");
        return false;
    }
    bool rgb = n->type == NODE_RGB;
    float out[4] = { 0, 0, 0, 1 };
    bool ok = v && v->type == JSON_ARRAY && (v->count == 3 || (rgb && v->count == 4));
    for (uint32_t i = 0; ok && i < v->count; i++) ok = number_within(&v->items[i], -NODE_VALUE_LIMIT, NODE_VALUE_LIMIT, &out[i]);
    if (!ok) {
        snprintf(why, cap, "\"value\" is %s", rgb ? "[r,g,b] or [r,g,b,a] (linear) on an RGB node" : "[x,y,z] on a Normal node");
        return false;
    }
    memcpy(n->value, out, (rgb ? 4 : 3) * sizeof out[0]);
    return true;
}

static bool set_node_ramp(Node* n, const JsonValue* v, char* why, size_t cap) {
    if (n->type != NODE_COLOR_RAMP) {
        snprintf(why, cap, "\"ramp\" is only of the Color Ramp node (ShaderNodeValToRGB)");
        return false;
    }
    float stops[RAMP_MAX_STOPS][5];
    bool ok = v && v->type == JSON_ARRAY && v->count >= 1 && v->count <= RAMP_MAX_STOPS;
    for (uint32_t i = 0; ok && i < v->count; i++) {
        const JsonValue* st = &v->items[i];
        ok = st->type == JSON_ARRAY && (st->count == 4 || st->count == 5);
        stops[i][4] = 1.0f;
        for (uint32_t k = 0; ok && k < st->count; k++)
            ok = number_within(&st->items[k], k ? -NODE_POINT_LIMIT : 0.0, k ? NODE_POINT_LIMIT : 1.0, &stops[i][k]);
    }
    if (!ok) {
        snprintf(why, cap, "\"ramp\" is 1 to %d stops [position 0..1, r, g, b, alpha (1 when left out)], linear colors", RAMP_MAX_STOPS);
        return false;
    }
    n->ramp_count = (int)v->count;
    memcpy(n->ramp, stops, (size_t)v->count * sizeof stops[0]);
    node_ramp_sort(n);
    if (n->prop[NODE_RAMP_ACTIVE] >= n->ramp_count) n->prop[NODE_RAMP_ACTIVE] = 0;
    return true;
}

// The curves named get the points given, the others keep theirs; Node.ramp stays sorted by curve, then x.
static bool set_node_curves(Node* n, const JsonValue* v, char* why, size_t cap) {
    if (!node_is_curves(n->type)) {
        snprintf(why, cap, "\"curves\" is only of a curves node (ShaderNodeRGBCurve, ShaderNodeVectorCurve, ShaderNodeFloatCurve)");
        return false;
    }
    int curves = node_is_rgb_curves(n->type) ? 4 : n->type == NODE_FLOAT_CURVE ? 1 : 3;
    int max = CURVES_MAX_POINTS < RAMP_MAX_STOPS ? CURVES_MAX_POINTS : RAMP_MAX_STOPS;
    static const char* const form = "\"curves\" is [[curve, x, y, handle?], ...], handle \"auto\", \"vector\" or \"auto_clamped\"";
    if (!v || v->type != JSON_ARRAY || v->count < 1 || v->count > (uint32_t)max) {
        snprintf(why, cap, "%s: 1 to %d points in all", form, max);
        return false;
    }
    float points[RAMP_MAX_STOPS][5];
    int given[4] = { 0 };
    for (uint32_t i = 0; i < v->count; i++) {
        const JsonValue* pt = &v->items[i];
        if (pt->type != JSON_ARRAY || pt->count < 3 || pt->count > 4) {
            snprintf(why, cap, "%s", form);
            return false;
        }
        float curve = 0;
        if (!number_within(&pt->items[0], 0, curves - 1, &curve) || curve != floorf(curve)) {
            snprintf(why, cap, "this node's curve numbers are 0 to %d%s", curves - 1, curves == 4 ? " (0 R, 1 G, 2 B, 3 combined)" : "");
            return false;
        }
        if (!number_within(&pt->items[1], -NODE_POINT_LIMIT, NODE_POINT_LIMIT, &points[i][0]) ||
            !number_within(&pt->items[2], -NODE_POINT_LIMIT, NODE_POINT_LIMIT, &points[i][1])) {
            snprintf(why, cap, "%s: x and y are numbers", form);
            return false;
        }
        int handle = CURVE_HANDLE_AUTO;
        if (pt->count == 4) {
            handle = -1;
            for (int k = 0; pt->items[3].type == JSON_STRING && k < 3; k++)
                if (!strcasecmp(pt->items[3].str, k_curve_handles[k])) handle = k;
            if (handle < 0) {
                snprintf(why, cap, "%s (an unknown handle)", form);
                return false;
            }
        }
        points[i][2] = curve;
        points[i][3] = (float)handle;
        points[i][4] = 0.0f;
        given[(int)curve]++;
    }
    for (int k = 0; k < curves; k++)
        if (given[k] == 1) {
            snprintf(why, cap, "a curve takes at least two points (curve %d got one)", k);
            return false;
        }
    float out[RAMP_MAX_STOPS][5];
    int count = 0;
    for (int k = 0; k < curves; k++) {
        float(*from)[5] = given[k] ? points : n->ramp;
        int total = given[k] ? (int)v->count : n->ramp_count, first = count;
        for (int i = 0; i < total; i++) {
            if ((int)from[i][2] != k) continue;
            if (count >= max) {
                snprintf(why, cap, "a curves node holds %d points over all its curves (the ones not named keep theirs)", max);
                return false;
            }
            int at = count++; // insertion by x, stable
            while (at > first && out[at - 1][0] > from[i][0]) {
                memcpy(out[at], out[at - 1], sizeof out[0]);
                at--;
            }
            memcpy(out[at], from[i], sizeof out[0]);
        }
    }
    n->ramp_count = count;
    memcpy(n->ramp, out, (size_t)count * sizeof out[0]);
    return true;
}

static bool set_node_data(const Scene* s, Node* n, int what, const JsonValue* v, char* why, size_t cap) {
    if (what == NODE_DATA_VALUE) return set_node_value(n, v, why, cap);
    if (what == NODE_DATA_RAMP) return set_node_ramp(n, v, why, cap);
    if (what == NODE_DATA_CURVES) return set_node_curves(n, v, why, cap);
    if (what == NODE_DATA_ATTRIBUTE) {
        if (n->type != NODE_ATTRIBUTE && n->type != NODE_COLOR_ATTRIBUTE) {
            snprintf(why, cap, "\"attribute\" is only of the Attribute and Color Attribute nodes");
            return false;
        }
        bool ok = v && v->type == JSON_STRING && strlen(v->str) <= NODE_ATTR_NAME_BYTES;
        for (const char* p = ok ? v->str : ""; *p; p++) ok &= (unsigned char)*p >= 32;
        if (!ok) {
            snprintf(why, cap, "\"attribute\" is the attribute's name: at most %d bytes in one line (\"\": none)", NODE_ATTR_NAME_BYTES);
            return false;
        }
        snprintf(n->image, sizeof n->image, "%s", v->str);
        return true;
    }
    if (n->type != NODE_SKY) {
        snprintf(why, cap, "\"sun_object\" is only of Tlender's Sky node");
        return false;
    }
    int obj = v && v->type == JSON_STRING && v->str[0] ? mcp_find_object(s, v->str) : -1;
    if (!v || v->type != JSON_STRING || (v->str[0] && obj < 0)) {
        snprintf(why, cap, "\"sun_object\" is an object's name (\"\": none)");
        return false;
    }
    snprintf(n->image, sizeof n->image, "%s", obj >= 0 ? s->objects[obj].name : "");
    return true;
}

static void principled_set(NodeTree* t, const char* input, const float* v, int n) {
    int p = nodetree_surface_principled(t);
    if (p < 0) return;
    const NodeDef* d = node_def(t->nodes[p].type);
    int k = d ? find_socket(d->in, d->nin, input) : -1;
    if (k < 0) return;
    for (int i = 0; i < n && i < 4; i++) t->nodes[p].in[k][i] = v[i];
    if (d->in[k].type == SOCK_COLOR && n == 3) t->nodes[p].in[k][3] = 1.0f;
}

static int t_create_material(McpCall* c) {
    Scene* s = scene_of(c);
    const char* name = mcp_arg_str(c, "name", "Material");
    static const char* const vecs[] = { "base_color", "emission_color", NULL };
    if (!vec3_args_ok(c, vecs)) return MCP_DONE;
    int mi = scene_add_material(s, name);
    if (mi < 0) return mcp_fail(c, "the material could not be made (too many materials?)");
    c->changed = true;
    NodeTree* t = s->materials[mi].tree;
    vec3 v;
    if (mcp_arg_vec3(c, "base_color", &v)) principled_set(t, "Base Color", (float[]){ v.x, v.y, v.z }, 3);
    if (mcp_arg(c, "metallic")) principled_set(t, "Metallic", (float[]){ (float)mcp_arg_num(c, "metallic", 0) }, 1);
    if (mcp_arg(c, "roughness")) principled_set(t, "Roughness", (float[]){ (float)mcp_arg_num(c, "roughness", 0.5) }, 1);
    if (mcp_arg(c, "alpha")) principled_set(t, "Alpha", (float[]){ (float)mcp_arg_num(c, "alpha", 1) }, 1);
    if (mcp_arg_vec3(c, "emission_color", &v)) principled_set(t, "Emission Color", (float[]){ v.x, v.y, v.z }, 3);
    if (mcp_arg(c, "emission_strength")) principled_set(t, "Emission Strength", (float[]){ (float)mcp_arg_num(c, "emission_strength", 0) }, 1);
    const char* to[256];
    int n = mcp_arg_names(c, "assign_to", to, 256), done = 0;
    for (int k = 0; k < n; k++) {
        int i = mcp_find_object(s, to[k]);
        if (i >= 0) object_set_material(&s->objects[i], mi), done++;
    }
    mcp_printf(c, "{\"material\":\"%s\",\"assigned\":%d}", s->materials[mi].name, done);
    return MCP_DONE;
}

static int t_assign_material(McpCall* c) {
    Scene* s = scene_of(c);
    const char* mat = mcp_arg_str(c, "material", NULL);
    int mi = mcp_find_material(s, mat);
    if (mi < 0) return mcp_fail(c, "no material \"%s\"", mat ? mat : "");
    const char* to[256];
    int n = mcp_arg_names(c, "objects", to, 256), done = 0;
    int slot = (int)mcp_arg_num(c, "slot", -1);
    for (int k = 0; k < n; k++) {
        int i = mcp_find_object(s, to[k]);
        if (i < 0) continue;
        Object* o = &s->objects[i];
        if (slot >= 0) {
            while (o->slot_count <= slot && object_add_slot(o)) {}
            if (slot < o->slot_count) o->mat_slots[slot] = mi;
        } else object_set_material(o, mi);
        done++;
    }
    if (!done) return mcp_fail(c, "\"objects\": none of them found");
    c->changed = true;
    mcp_printf(c, "%d assigned", done);
    return MCP_DONE;
}

// --- The World's extra rules (MCP_TREE_WORLD, mcp_tool_util.h) ------------------------------------------------------

// A node of the scene (any material or the World) already uses this image: the only images edit_world takes, so no call
// can make the program open a file the user did not bring in.
static bool tree_has_image(const NodeTree* t, const char* image) {
    for (int i = 0; t && i < t->node_count; i++)
        if (node_type_uses_image(t->nodes[i].type) && strcmp(t->nodes[i].image, image) == 0) return true;
    return false;
}

static bool scene_has_image(const Scene* s, const char* image) {
    if (!image[0]) return false;
    for (int i = 0; i < s->material_count; i++)
        if (tree_has_image(s->materials[i].tree, image)) return true;
    for (int i = 0; i < shgroup_count(s); i++)
        if (tree_has_image(shgroup_at(s, i)->tree, image)) return true;
    return tree_has_image(s->world.tree, image);
}

// An image with no file behind it that the scene already has: one image_create received inline (packed), or a
// generated one. Naming it opens nothing.
static bool scene_own_image(const Scene* s, const char* image) {
    int i = image[0] ? imagelib_find(s, image) : -1;
    if (i < 0) return false;
    const char* path = s->images[i].path;
    if (imagelib_is_generated(path)) return true;
    return strncmp(path, PACKFILE_VIRTUAL_PREFIX, sizeof PACKFILE_VIRTUAL_PREFIX - 1) == 0 && packfile_is_packed(path);
}

static bool strings_only(const JsonValue* v, uint32_t cap) {
    if (!v || v->type == JSON_STRING) return true;
    if (v->type != JSON_ARRAY || v->count > cap) return false;
    for (uint32_t i = 0; i < v->count; i++)
        if (v->items[i].type != JSON_STRING) return false;
    return true;
}

// The "image" of an add_nodes entry of the World or a group: only one the scene already has. False: said in the answer.
static bool image_of_scene(McpCall* c, const JsonValue* a, const NodeDef* d) {
    const JsonValue* img = json_get(a, "image");
    if (!node_type_uses_image(d->type) || img->type != JSON_STRING ||
        (!scene_has_image(scene_of(c), img->str) && !scene_own_image(scene_of(c), img->str))) {
        mcp_printf(c, "add %s: \"image\" is only what image_create answered (hdr_base64 for an HDRI) or the image a node of this "
                      "scene already uses (get_material shows them), on an image node: the World and node group tools never "
                      "open a file; ", d->idname);
        return false;
    }
    return true;
}

// The arguments of edit_material and edit_world: an unknown one or a wrong container is refused before anything.
static bool edit_shape(McpCall* c, int kind) {
    static const char* const keys[] = { "add_nodes", "inputs", "props", "links", "unlinks", "remove_nodes" };
    if (kind == MCP_TREE_GROUP) return true; // edit_node_group checked its arguments (mcp_tools_nodegroup.c)
    const char* tool = kind == MCP_TREE_WORLD ? "edit_world" : "edit_material";
    for (uint32_t i = 0; i < c->args->count; i++) {
        const char* key = c->args->members[i].key;
        bool known = kind == MCP_TREE_MATERIAL && strcmp(key, "material") == 0;
        for (int k = 0; k < 6; k++) known |= strcmp(key, keys[k]) == 0;
        for (int k = 0; k < NODE_DATA_COUNT; k++) known |= strcmp(key, k_node_data[k]) == 0;
        if (!known) {
            mcp_fail(c, "%s has no \"%s\"; it takes: add_nodes inputs props value ramp curves attribute sun_object links unlinks "
                        "remove_nodes; nothing was changed",
                     tool, key);
            return false;
        }
    }
    const JsonValue* add = mcp_arg(c, "add_nodes");
    const JsonValue* links = mcp_arg(c, "links");
    if ((add && add->type != JSON_ARRAY) || (links && links->type != JSON_ARRAY)) {
        mcp_fail(c, "\"add_nodes\" and \"links\" are lists: nothing was changed");
        return false;
    }
    for (int k = -2; k < NODE_DATA_COUNT; k++) {
        const char* key = k == -2 ? "inputs" : k == -1 ? "props" : k_node_data[k];
        const JsonValue* v = mcp_arg(c, key);
        if (v && v->type != JSON_OBJECT) {
            mcp_fail(c, "\"%s\" is an object (\"inputs\": {\"Node.Socket\": v}, \"props\": {\"Node.Property\": v}, the node data: "
                        "{\"Node name\": v}): nothing was changed",
                     key);
            return false;
        }
    }
    if (!strings_only(mcp_arg(c, "unlinks"), 64) || !strings_only(mcp_arg(c, "remove_nodes"), 64)) {
        mcp_fail(c, "\"unlinks\" and \"remove_nodes\" are up to 64 names: nothing was changed");
        return false;
    }
    return true;
}

// One add_nodes entry: only the keys it takes, inputs and props as objects. False (said in the answer) otherwise.
static bool add_entry_shape(McpCall* c, const JsonValue* a) {
    static const char* const keys[] = { "type", "name", "x", "y", "inputs", "props", "image", "group" };
    for (uint32_t i = 0; a->type == JSON_OBJECT && i < a->count; i++) {
        const char* key = a->members[i].key;
        bool known = false;
        for (int k = 0; k < 8; k++) known |= strcmp(key, keys[k]) == 0;
        for (int k = 0; k < NODE_DATA_COUNT; k++) known |= strcmp(key, k_node_data[k]) == 0;
        if (!known) {
            mcp_printf(c, "add: no \"%s\" (type name x y inputs props image group value ramp curves attribute sun_object); ", key);
            return false;
        }
        if ((!strcmp(key, "inputs") || !strcmp(key, "props")) && a->members[i].value.type != JSON_OBJECT) {
            mcp_printf(c, "add: \"%s\" is an object; ", key);
            return false;
        }
    }
    return true;
}

// The NodeDef of an add_nodes entry that is a node of a group: "ShaderNodeGroup" (the entry's "group") anywhere, the
// group's own "NodeGroupInput" / "NodeGroupOutput" inside edit_node_group (host: the group edited, t: its tree as it is
// being edited). NULL (said in the answer, with what to do) when it can't be added.
static const NodeDef* group_node_def(McpCall* c, const JsonValue* a, const char* type, const ShGroup* host, const NodeTree* t) {
    const Scene* s = scene_of(c);
    if (strcmp(type, "ShaderNodeGroup") != 0) {
        if (!host) {
            mcp_printf(c, "add: %s only lives inside a node group (edit_node_group adds it there); ", type);
            return NULL;
        }
        int role = strcmp(type, "NodeGroupInput") == 0 ? SHG_ROLE_INPUT : SHG_ROLE_OUTPUT;
        for (int i = 0; role == SHG_ROLE_OUTPUT && i < t->node_count; i++)
            if (t->nodes[i].type == shgroup_node_type(host, SHG_ROLE_OUTPUT)) {
                mcp_printf(c, "add: %s already has its Group Output (link into \"Group Output.<name>\"); ", host->name);
                return NULL;
            }
        return node_def(shgroup_node_type(host, role));
    }
    const char* name = json_get_str(a, "group", NULL);
    if (!name) {
        mcp_printf(c, "add: ShaderNodeGroup needs \"group\": the node group's name (list_node_groups); ");
        return NULL;
    }
    int gi = shgroup_find(s, name);
    for (int k = 0; gi < 0 && k < shgroup_count(s); k++)
        if (!strcasecmp(shgroup_at(s, k)->name, name)) gi = k;
    const ShGroup* g = shgroup_at(s, gi);
    if (!g) {
        mcp_printf(c, "add: no node group \"%s\" (list_node_groups has the names; create_node_group makes one); ", name);
        return NULL;
    }
    if (shgroup_would_cycle(host, g)) {
        mcp_printf(c, "add: %s in %s would put a group inside itself (%s is %s or already holds it): a group can use others, never "
                      "one that leads back to it; ", g->name, host->name, g->name, host->name);
        return NULL;
    }
    return node_def(shgroup_node_type(g, SHG_ROLE_INSTANCE));
}

// What a tree of this kind refuses, with a "image" entry's rule for the World and the groups: false (said in the answer).
static bool node_allowed(McpCall* c, const JsonValue* a, const NodeDef* d, int kind) {
    const ShGroup* g = shgroup_type_role(d->type) == SHG_ROLE_INSTANCE ? shgroup_of_type(d->type) : NULL;
    if (kind == MCP_TREE_GROUP && (d->type == NODE_OUTPUT_MATERIAL || d->type == NODE_OUTPUT_WORLD)) {
        mcp_printf(c, "add: a group has no %s: add an output to its interface, link into Group Output, and link the group's node "
                      "to the output of the material or World; ", d->idname);
        return false;
    }
    if (kind == MCP_TREE_MATERIAL && g && !node_type_in_material(d->type)) {
        mcp_printf(c, "add: %s holds World nodes (Background, World Output): use it with edit_world; ", g->name);
        return false;
    }
    if (kind == MCP_TREE_WORLD && g && !node_type_in_world(d->type)) {
        mcp_printf(c, "add: %s holds nodes that are not World nodes (as a Principled BSDF or another BSDF, itself or in a group "
                      "inside it; get_node_group shows them): the World takes no such group; ", g->name);
        return false;
    }
    return true;
}

// One add_nodes entry of a World or a group: false (said in the answer) when it can't be added as asked.
static bool world_node_allowed(McpCall* c, const JsonValue* a, const NodeDef* d) {
    if (!node_type_in_world(d->type) && !node_type_is_shgroup(d->type)) {
        mcp_printf(c, "add: %s is not a World node (search_api kind=node; no BSDFs, no Material Output); ", d->idname);
        return false;
    }
    return !json_get(a, "image") || image_of_scene(c, a, d);
}

// edit_material's and edit_world's edits on t: how many were done, *failed counts the others (said in the answer).
static int edit_tree(McpCall* c, NodeTree* t, int kind, const ShGroup* host, int* failed) {
    int done = 0, bad = 0;
    char why[300];
    // 1. remove nodes
    const char* rm[64];
    int nr = mcp_arg_names(c, "remove_nodes", rm, 64);
    bool any = false;
    for (int k = 0; !any && k < nr; k++) any = find_node(t, rm[k]) >= 0;
    if (any) tree_keep_names(t); // the names of this call stay while nodes go
    for (int k = 0; k < nr; k++) {
        int n = find_node(t, rm[k]);
        if (n < 0) mcp_printf(c, "remove: no node \"%s\"; ", rm[k]), bad++;
        else nodetree_remove_node(t, n), done++;
    }
    // 2. add nodes
    const JsonValue* add = mcp_arg(c, "add_nodes");
    for (size_t k = 0; add && add->type == JSON_ARRAY && k < json_len(add); k++) {
        const JsonValue* a = json_at(add, k);
        const char* type = json_get_str(a, "type", "");
        bool grouped = !strcmp(type, "ShaderNodeGroup") || !strcmp(type, "NodeGroupInput") || !strcmp(type, "NodeGroupOutput");
        const NodeDef* d = grouped ? group_node_def(c, a, type, host, t) : node_def_by_idname(type);
        if (!d) {
            if (!grouped) mcp_printf(c, "add: unknown node type \"%s\" (search_api kind=node); ", type);
            bad++;
            continue;
        }
        if (json_get(a, "group") && strcmp(type, "ShaderNodeGroup") != 0) {
            mcp_printf(c, "add: only a node of type ShaderNodeGroup takes \"group\"; ");
            bad++;
            continue;
        }
        if (!add_entry_shape(c, a) || !node_allowed(c, a, d, kind) || (kind == MCP_TREE_WORLD && !world_node_allowed(c, a, d)) ||
            (kind == MCP_TREE_GROUP && json_get(a, "image") && !image_of_scene(c, a, d))) {
            bad++;
            continue;
        }
        float x = (float)json_get_num(a, "x", -300.0 - 220.0 * (double)k), y = (float)json_get_num(a, "y", 0);
        int n = nodetree_add_node(t, d->type, x, y);
        if (n < 0) {
            mcp_printf(c, "add: the tree is full; ");
            bad++;
            continue;
        }
        NodeNameText name;
        name_new_node(t, n, json_get_str(a, "name", NULL), name);
        mcp_printf(c, "added \"%s\"; ", name);
        const char* img = json_get_str(a, "image", NULL);
        if (img && node_type_uses_image(d->type)) {
            int li = imagelib_find(scene_of(c), img); // an image of the list: its color space goes with it (image_create)
            if (li >= 0) imagelib_assign(scene_of(c), &t->nodes[n], li);
            else snprintf(t->nodes[n].image, sizeof t->nodes[n].image, "%s", img);
        }
        const JsonValue* ins = json_get(a, "inputs");
        for (uint32_t i = 0; ins && ins->type == JSON_OBJECT && i < ins->count; i++) {
            int sk = find_socket(d->in, d->nin, ins->members[i].key);
            if (sk < 0 || !set_input(&t->nodes[n], d, sk, &ins->members[i].value, why, sizeof why)) {
                mcp_printf(c, "add %s: input \"%s\" %s; ", type, ins->members[i].key, sk < 0 ? "not found" : why);
                bad++;
            }
        }
        const JsonValue* props = json_get(a, "props");
        for (uint32_t i = 0; props && props->type == JSON_OBJECT && i < props->count; i++)
            if (!set_prop(&t->nodes[n], d, props->members[i].key, &props->members[i].value, why, sizeof why)) mcp_printf(c, "%s; ", why), bad++;
        for (int w = 0; w < NODE_DATA_COUNT; w++) {
            const JsonValue* v = json_get(a, k_node_data[w]);
            if (v && !set_node_data(scene_of(c), &t->nodes[n], w, v, why, sizeof why)) mcp_printf(c, "add %s: %s; ", type, why), bad++;
        }
        done++;
    }
    // 3. inputs and props of existing nodes: {"Node.Socket": value}
    const JsonValue* ins = mcp_arg(c, "inputs");
    for (uint32_t i = 0; ins && ins->type == JSON_OBJECT && i < ins->count; i++) {
        int n, k;
        if (!node_socket(t, ins->members[i].key, false, &n, &k)) {
            mcp_printf(c, "input \"%s\": no such node.socket; ", ins->members[i].key);
            bad++;
            continue;
        }
        if (!set_input(&t->nodes[n], node_def(t->nodes[n].type), k, &ins->members[i].value, why, sizeof why)) mcp_printf(c, "%s; ", why), bad++;
        else done++;
    }
    const JsonValue* props = mcp_arg(c, "props");
    for (uint32_t i = 0; props && props->type == JSON_OBJECT && i < props->count; i++) {
        char key[200];
        snprintf(key, sizeof key, "%s", props->members[i].key);
        char* dot = strrchr(key, '.');
        int n = -1;
        if (dot) {
            *dot = '\0';
            n = find_node(t, key);
        }
        if (n < 0) {
            mcp_printf(c, "prop \"%s\": use \"Node.Property\"; ", props->members[i].key);
            bad++;
            continue;
        }
        if (!set_prop(&t->nodes[n], node_def(t->nodes[n].type), dot + 1, &props->members[i].value, why, sizeof why)) mcp_printf(c, "%s; ", why), bad++;
        else done++;
    }
    for (int w = 0; w < NODE_DATA_COUNT; w++) { // {"Node name": data}
        const JsonValue* by_node = mcp_arg(c, k_node_data[w]);
        for (uint32_t i = 0; by_node && by_node->type == JSON_OBJECT && i < by_node->count; i++) {
            const char* name = by_node->members[i].key;
            int n = find_node(t, name);
            if (n < 0) mcp_printf(c, "%s: no node \"%s\"; ", k_node_data[w], name), bad++;
            else if (!set_node_data(scene_of(c), &t->nodes[n], w, &by_node->members[i].value, why, sizeof why))
                mcp_printf(c, "%s: %s; ", name, why), bad++;
            else done++;
        }
    }
    // 4. unlink inputs, then link
    const char* un[64];
    int nu = mcp_arg_names(c, "unlinks", un, 64);
    for (int k = 0; k < nu; k++) {
        int n, sk;
        if (!node_socket(t, un[k], false, &n, &sk)) mcp_printf(c, "unlink \"%s\": no such input; ", un[k]), bad++;
        else nodetree_unlink_input(t, n, sk), done++;
    }
    const JsonValue* links = mcp_arg(c, "links");
    for (size_t k = 0; links && links->type == JSON_ARRAY && k < json_len(links); k++) {
        const JsonValue* l = json_at(links, k);
        const char* from = json_str(json_at(l, 0), NULL);
        const char* to = json_str(json_at(l, 1), NULL);
        int fn, fs, tn, ts;
        if (!from || !to || !node_socket(t, from, true, &fn, &fs) || !node_socket(t, to, false, &tn, &ts)) {
            mcp_printf(c, "link %s -> %s: use [\"Node.Output\",\"Node.Input\"]; ", from ? from : "?", to ? to : "?");
            bad++;
            continue;
        }
        if (!nodetree_link(t, fn, fs, tn, ts)) mcp_printf(c, "link %s -> %s refused (a cycle or the wrong kind); ", from, to), bad++;
        else done++;
    }
    *failed = bad;
    return done;
}

static bool tree_values_finite(const NodeTree* t) {
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        const NodeDef* d = node_def(n->type);
        for (int k = 0; d && k < d->nin; k++)
            for (int j = 0; j < 4; j++)
                if (!isfinite(n->in[k][j])) return false;
    }
    return true;
}

// All or nothing, for both trees: the edits run on a copy.
int mcp_edit_node_tree(McpCall* c, NodeTree* t, int kind) {
    int bad = 0;
    if (!edit_shape(c, kind)) return 0;
    NodeTree* copy = malloc(sizeof *copy);
    if (!copy) {
        mcp_fail(c, "out of memory: nothing was changed");
        return 0;
    }
    memcpy(copy, t, sizeof *copy);
    const Scene* s = scene_of(c);
    const ShGroup* host = kind == MCP_TREE_GROUP ? shgroup_at(s, shgroup_of_tree(s, t)) : NULL;
    int done = edit_tree(c, copy, kind, host, &bad);
    if (bad) mcp_fail(c, "nothing was changed: fix what is listed above and send the whole call again");
    else if (!done) mcp_fail(c, "nothing to change: give add_nodes, inputs, props, value, ramp, curves, attribute, sun_object, links, "
                                "unlinks or remove_nodes");
    else if (!tree_values_finite(copy)) mcp_fail(c, "a value is not a finite number: nothing was changed");
    else {
        memcpy(t, copy, sizeof *t);
        c->changed = true;
        mcp_printf(c, "%d change(s)", done);
        free(copy);
        return done;
    }
    free(copy);
    return 0;
}

static int t_edit_material(McpCall* c) {
    Scene* s = scene_of(c);
    const char* mat = mcp_arg_str(c, "material", NULL);
    int mi = mcp_find_material(s, mat);
    if (mi < 0) return mcp_fail(c, "no material \"%s\" (create_material makes one)", mat ? mat : "");
    NodeTree* t = s->materials[mi].tree;
    if (!t) return mcp_fail(c, "the material has no node tree");
    mcp_edit_node_tree(c, t, MCP_TREE_MATERIAL);
    return MCP_DONE;
}

// --- Modifiers --------------------------------------------------------------------------------------------------------

static void apply_settings(McpCall* c, Scene* s, Modifier* md, const JsonValue* set, int* bad) {
    for (uint32_t i = 0; set && set->type == JSON_OBJECT && i < set->count; i++) {
        const JsonMember* m = &set->members[i];
        char val[256];
        if (m->value.type == JSON_STRING) {
            int obj = mcp_find_object(s, m->value.str); // an object reference by name
            if (obj >= 0) snprintf(val, sizeof val, "%d", obj);
            else snprintf(val, sizeof val, "%s", m->value.str);
        } else if (m->value.type == JSON_NUMBER) snprintf(val, sizeof val, "%.9g", m->value.num);
        else if (m->value.type == JSON_TRUE || m->value.type == JSON_FALSE) snprintf(val, sizeof val, "%d", m->value.type == JSON_TRUE);
        else if (m->value.type == JSON_ARRAY) {
            size_t k = 0;
            val[0] = '\0';
            for (uint32_t j = 0; j < m->value.count && k + 24 < sizeof val; j++) {
                const JsonValue* e = json_at(&m->value, j);
                if (e->type == JSON_TRUE || e->type == JSON_FALSE) k += (size_t)snprintf(val + k, sizeof val - k, "%s%d", j ? "," : "", e->type == JSON_TRUE);
                else k += (size_t)snprintf(val + k, sizeof val - k, "%s%.9g", j ? "," : "", json_num(e, 0));
            }
        } else continue;
        if (!modifier_set_param(md, m->key, val)) {
            mcp_printf(c, "setting %s=%s refused (get_api %s lists the settings); ", m->key, val,
                       modifier_type_info(md->type) ? modifier_type_info(md->type)->id : "");
            (*bad)++;
        }
    }
}

static int find_modifier(const Scene* s, int obj, const char* name) {
    int mods[64];
    int n = mods_of_object(s, obj, mods, 64);
    for (int k = 0; name && k < n && k < 64; k++)
        if (!strcasecmp(s->mods.items[mods[k]].name, name)) return mods[k];
    for (int k = 0; name && k < n && k < 64; k++) { // by type id
        const ModifierTypeInfo* info = modifier_type_info(s->mods.items[mods[k]].type);
        if (info && !strcasecmp(info->id, name)) return mods[k];
    }
    return -1;
}

static int t_add_modifier(McpCall* c) {
    int obj;
    if (mcp_need_object(c, "object", &obj)) return MCP_DONE;
    Scene* s = scene_of(c);
    const char* type = mcp_arg_str(c, "type", NULL);
    int t = type ? modifier_type_from_id(type) : -1;
    if (t < 0) return mcp_fail(c, "unknown modifier type \"%s\" (search_api kind=modifier: SUBSURF, BEVEL, MIRROR, ARRAY...)", type ? type : "");
    if (t == MOD_WEIGHTED_NORMAL)
        return mcp_fail(c, "WEIGHTED_NORMAL isn't a modifier of the stack: in Tlender it is a setting of the mesh. Use the weighted_normal tool "
                           "(object, mode, weight, thresh, keep_sharp, face_influence, face_strength).");
    if (!modifier_type_allowed(t, &s->objects[obj])) return mcp_fail(c, "%s can't go on a %s", type, type_name(s->objects[obj].type));
    int idx = mods_add(s, obj, t);
    if (idx < 0) {
        const ModifierTypeInfo* info = modifier_type_info(t);
        int had = info && info->only_one ? mods_find(s, obj, t) : -1;
        if (had >= 0)
            return mcp_fail(c, "\"%s\" already has a %s modifier, \"%s\" (one per object): change it with set_modifier", s->objects[obj].name, info->id,
                            s->mods.items[had].name);
        return mcp_fail(c, "the modifier could not be added (out of memory?)");
    }
    c->changed = true;
    Modifier* md = &s->mods.items[idx];
    const char* name = mcp_arg_str(c, "name", NULL);
    if (name) mods_rename(s, idx, name);
    int bad = 0;
    apply_settings(c, s, md, mcp_arg(c, "settings"), &bad);
    mods_touch(s);
    scene_evaluate(s, -1);
    mcp_printf(c, "{\"modifier\":\"%s\",\"failed_settings\":%d}", s->mods.items[idx].name, bad);
    return MCP_DONE;
}

static int t_set_modifier(McpCall* c) {
    int obj;
    if (mcp_need_object(c, "object", &obj)) return MCP_DONE;
    Scene* s = scene_of(c);
    const char* name = mcp_arg_str(c, "modifier", NULL);
    int idx = find_modifier(s, obj, name);
    if (idx < 0) return mcp_fail(c, "\"%s\" has no modifier \"%s\" (get_object lists them)", s->objects[obj].name, name ? name : "");
    char err[240] = "";
    if (mcp_arg_bool(c, "remove", false)) {
        mods_remove(s, idx);
        c->changed = true;
        scene_evaluate(s, -1);
        mcp_puts(c, "removed");
        return MCP_DONE;
    }
    if (mcp_arg_bool(c, "apply", false)) {
        if (!mods_apply(s, idx, err, sizeof err)) return mcp_fail(c, "apply: %s", err);
        c->changed = true;
        scene_evaluate(s, -1);
        mcp_puts(c, "applied");
        return MCP_DONE;
    }
    Modifier* md = &s->mods.items[idx];
    int bad = 0, done = 0;
    if (mcp_arg(c, "viewport")) {
        md->flags = mcp_arg_bool(c, "viewport", true) ? md->flags | MODF_VIEWPORT : md->flags & ~(uint32_t)MODF_VIEWPORT;
        done++;
    }
    if (mcp_arg(c, "render")) {
        md->flags = mcp_arg_bool(c, "render", true) ? md->flags | MODF_RENDER : md->flags & ~(uint32_t)MODF_RENDER;
        done++;
    }
    const JsonValue* set = mcp_arg(c, "settings");
    if (set) {
        apply_settings(c, s, md, set, &bad);
        done += (int)set->count - bad;
    }
    int move = (int)mcp_arg_num(c, "move", 0);
    if (move) done += mods_move(s, idx, move);
    const char* rename = mcp_arg_str(c, "rename", NULL);
    if (rename) mods_rename(s, idx, rename), done++;
    if (done) {
        mods_touch(s);
        c->changed = true;
        scene_evaluate(s, -1);
    }
    mcp_printf(c, "%d change(s)", done);
    if (!done) c->error = true;
    return MCP_DONE;
}

// --- Keys and frames --------------------------------------------------------------------------------------------------

static int t_insert_keyframes(McpCall* c) {
    int obj;
    if (mcp_need_object(c, "object", &obj)) return MCP_DONE;
    Scene* s = scene_of(c);
    Object* o = &s->objects[obj];
    static const char* const vecs[] = { "location", "rotation", "scale", NULL };
    if (!vec3_args_ok(c, vecs)) return MCP_DONE;
    float frame = (float)mcp_arg_num(c, "frame", (double)s->frame_current);
    bool del = mcp_arg_bool(c, "delete", false);
    if (del) {
        int n = anim_unkey_object(s, obj, frame, s->layer_active);
        if (n > 0) c->changed = true;
        mcp_printf(c, "%d key(s) removed at %g", n > 0 ? n : 0, frame);
        return MCP_DONE;
    }
    // go to the frame so the stack solves from the right place, set the values, key them
    if ((int)frame != s->frame_current) {
        s->frame_current = (int)frame;
        anim_evaluate_scene(s, frame);
        scene_evaluate(s, -1);
    }
    vec3 v;
    int group = 0;
    if (mcp_arg_vec3(c, "location", &v)) o->loc = v, group |= KEY_LOC;
    if (mcp_arg_vec3(c, "rotation", &v)) o->rot = v3(TL_DEG2RAD(v.x), TL_DEG2RAD(v.y), TL_DEG2RAD(v.z)), group |= KEY_ROT;
    if (mcp_arg_vec3(c, "scale", &v)) o->scale = v, group |= KEY_SCALE;
    if (!group) {
        const char* ch = mcp_arg_str(c, "channels", "all");
        group = !strcmp(ch, "location") ? KEY_LOC : !strcmp(ch, "rotation") ? KEY_ROT : !strcmp(ch, "scale") ? KEY_SCALE : KEY_ALL;
    }
    int n = anim_key_object(s, obj, frame, group, s->layer_active, 0);
    if (n == -1) return mcp_fail(c, "the animation layer is locked");
    if (n == -2) return mcp_fail(c, "the animation layer's weight is 0 here");
    c->changed = true;
    anim_evaluate_scene(s, frame);
    scene_evaluate(s, -1);
    mcp_printf(c, "%d curve(s) keyed at frame %g", n, frame);
    return MCP_DONE;
}

void mcp_scene_refresh(Scene* s) {
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_evaluate(s, -1);
}

// A frame number: finite and within Blender's limit. False after mcp_fail.
static bool frame_number(McpCall* c, const JsonValue* v, const char* what, int* out) {
    if (!v || v->type != JSON_NUMBER || !(fabs(v->num) <= MCP_ANIM_MAX_FRAME)) {
        mcp_fail(c, "\"%s\" must be a frame number from %.0f to %.0f", what, -MCP_ANIM_MAX_FRAME, MCP_ANIM_MAX_FRAME);
        return false;
    }
    *out = (int)lround(v->num);
    return true;
}

// The timeline settings the call asks for, over the current ones (nothing written). False after mcp_fail.
static bool arg_time(McpCall* c, SceneTimeState* t) {
    const JsonValue* start = mcp_arg(c, "start");
    const JsonValue* end = mcp_arg(c, "end");
    if (start && !frame_number(c, start, "start", &t->frame_start)) return false;
    if (end && !frame_number(c, end, "end", &t->frame_end)) return false;
    if ((start || end) && t->frame_start > t->frame_end) {
        mcp_fail(c, "\"start\" %d would be after \"end\" %d: give both, with start <= end", t->frame_start, t->frame_end);
        return false;
    }
    const JsonValue* fps = mcp_arg(c, "fps");
    if (fps) {
        if (fps->type != JSON_NUMBER || !(fps->num >= MCP_ANIM_FPS_MIN && fps->num <= MCP_ANIM_FPS_MAX)) {
            mcp_fail(c, "\"fps\" must be a number from %g to %g", MCP_ANIM_FPS_MIN, MCP_ANIM_FPS_MAX);
            return false;
        }
        t->fps = (float)fps->num;
    }
    const JsonValue* preview = mcp_arg(c, "preview");
    if (!preview) return true;
    if (preview->type == JSON_FALSE) {
        t->use_preview = false;
        return true;
    }
    const JsonValue* a = json_get(preview, "start");
    const JsonValue* b = json_get(preview, "end");
    if (!a || !b) {
        mcp_fail(c, "\"preview\" is {\"start\":f,\"end\":f} or false (preview range off)");
        return false;
    }
    if (!frame_number(c, a, "preview.start", &t->preview_start) || !frame_number(c, b, "preview.end", &t->preview_end)) return false;
    if (t->preview_start > t->preview_end) {
        mcp_fail(c, "\"preview\" start %d is after its end %d", t->preview_start, t->preview_end);
        return false;
    }
    t->use_preview = true;
    return true;
}

static int t_set_frame(McpCall* c) {
    Scene* s = scene_of(c);
    const JsonValue* f = mcp_arg(c, "frame");
    if (!f) return mcp_fail(c, "\"frame\" is required");
    int frame = 0;
    if (!frame_number(c, f, "frame", &frame)) return MCP_DONE;
    SceneTimeState before, want;
    scene_time_capture(&before, s);
    want = before;
    if (!arg_time(c, &want)) return MCP_DONE;
    bool changed = want.frame_start != before.frame_start || want.frame_end != before.frame_end || want.fps != before.fps ||
                   want.use_preview != before.use_preview || want.preview_start != before.preview_start ||
                   want.preview_end != before.preview_end;
    OpContext oc;
    mcp_op_ctx(c, &oc);
    char line[64], err[240] = "";
    snprintf(line, sizeof line, "scene.frame_set frame=%d", frame);
    scene_time_restore(s, &want); // the new range first: frame_set keeps the frame inside it
    if (op_call_line(&oc, line, err, sizeof err) < 0) {
        scene_time_restore(s, &before);
        return mcp_fail(c, "%s", err);
    }
    if (changed) c->changed = true;
    mcp_printf(c, "frame %d (%d-%d) fps %g", s->frame_current, s->frame_start, s->frame_end, s->fps);
    if (s->use_preview) mcp_printf(c, " preview %d-%d", s->preview_start, s->preview_end);
    return MCP_DONE;
}

// --- Pictures ---------------------------------------------------------------------------------------------------------

// rgba (w x h) made at most max pixels on its longer side (box filter), then a PNG in memory (through a file in the
// configuration folder: the encoder writes files).
bool mcp_png(McpCall* c, const uint8_t* rgba, int w, int h, int max, int* out_w, int* out_h) {
    if (max < 32) max = 32;
    int ow = w, oh = h;
    if (w > max || h > max) {
        double k = (double)max / (double)(w > h ? w : h);
        ow = (int)(w * k + 0.5);
        oh = (int)(h * k + 0.5);
        if (ow < 1) ow = 1;
        if (oh < 1) oh = 1;
    }
    uint8_t* scaled = NULL;
    if (ow != w || oh != h) {
        scaled = malloc((size_t)ow * oh * 4);
        if (!scaled) return false;
        for (int y = 0; y < oh; y++) {
            int y0 = y * h / oh, y1 = (y + 1) * h / oh;
            if (y1 <= y0) y1 = y0 + 1;
            for (int x = 0; x < ow; x++) {
                int x0 = x * w / ow, x1 = (x + 1) * w / ow;
                if (x1 <= x0) x1 = x0 + 1;
                unsigned sum[4] = { 0 }, n = 0;
                for (int yy = y0; yy < y1; yy++)
                    for (int xx = x0; xx < x1; xx++) {
                        const uint8_t* p = rgba + ((size_t)yy * w + xx) * 4;
                        for (int k = 0; k < 4; k++) sum[k] += p[k];
                        n++;
                    }
                for (int k = 0; k < 4; k++) scaled[((size_t)y * ow + x) * 4 + k] = (uint8_t)(sum[k] / n);
            }
        }
    }
    char dir[1024], path[1100];
    if (!tl_config_dir(dir, sizeof dir)) snprintf(dir, sizeof dir, ".");
    snprintf(path, sizeof path, "%s/mcp_picture.png", dir);
    bool ok = png_write_rgba(path, scaled ? scaled : rgba, ow, oh);
    free(scaled);
    if (!ok) return false;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    free(c->png);
    c->png = n > 0 ? malloc((size_t)n) : NULL;
    c->png_len = c->png && fread(c->png, 1, (size_t)n, f) == (size_t)n ? (size_t)n : 0;
    fclose(f);
    remove(path);
    if (!c->png_len) {
        free(c->png);
        c->png = NULL;
        return false;
    }
    if (out_w) *out_w = ow;
    if (out_h) *out_h = oh;
    return true;
}

static bool picture(McpCall* c, const uint8_t* rgba, int w, int h, int max) {
    int ow = 0, oh = 0;
    if (!mcp_png(c, rgba, w, h, max, &ow, &oh)) return false;
    mcp_printf(c, "{\"width\":%d,\"height\":%d}", ow, oh);
    return true;
}

static int t_capture_viewport(McpCall* c) {
    McpHost* h = c->host;
    if (c->frames < 0) return MCP_DONE; // cancelled
    if (!h->capture_start || !h->capture_poll) return mcp_fail(c, "no viewport here (the program has no window)");
    int max = (int)mcp_arg_num(c, "max_size", 768);
    char err[240] = "";
    if (c->frames == 0) {
        if (!h->capture_start(h->app, max < 64 ? 64 : max > 2048 ? 2048 : max, mcp_arg_bool(c, "camera", false), err, sizeof err))
            return mcp_fail(c, "%s", err[0] ? err : "the view could not be captured now");
        return MCP_PENDING;
    }
    uint8_t* rgba = NULL;
    int w = 0, hh = 0;
    int r = h->capture_poll(h->app, &rgba, &w, &hh, err, sizeof err);
    if (r == 0) return MCP_PENDING;
    if (r < 0) return mcp_fail(c, "%s", err[0] ? err : "the capture failed");
    bool ok = picture(c, rgba, w, hh, max);
    free(rgba);
    if (!ok) return mcp_fail(c, "the picture could not be encoded");
    return MCP_DONE;
}

// --- Files, undo, Python -------------------------------------------------------------------------------------------

static int t_import_file(McpCall* c) {
    const char* path = mcp_arg_str(c, "path", NULL);
    if (!path) return mcp_fail(c, "\"path\" is required");
    if (!c->host->import_file) return mcp_fail(c, "importing needs the program's window");
    char rep[600] = "";
    if (!c->host->import_file(c->host->app, path, rep, sizeof rep)) return mcp_fail(c, "%s", rep[0] ? rep : "the import failed");
    c->own_undo = true; // the program's import is one undo step
    mcp_puts(c, rep[0] ? rep : "imported");
    return MCP_DONE;
}

static int t_export_file(McpCall* c) {
    const char* path = mcp_arg_str(c, "path", NULL);
    if (!path) return mcp_fail(c, "\"path\" is required");
    if (!c->host->export_file) return mcp_fail(c, "exporting needs the program's window");
    char rep[600] = "";
    if (!c->host->export_file(c->host->app, path, mcp_arg_bool(c, "selected_only", false), rep, sizeof rep))
        return mcp_fail(c, "%s", rep[0] ? rep : "the export failed");
    mcp_puts(c, rep[0] ? rep : "exported");
    return MCP_DONE;
}

static int t_save_file(McpCall* c) {
    const char* path = mcp_arg_str(c, "path", "");
    char msg[600] = "";
    if (c->host->save_file) {
        if (!c->host->save_file(c->host->app, path, msg, sizeof msg)) return mcp_fail(c, "%s", msg[0] ? msg : "not saved");
        mcp_puts(c, msg[0] ? msg : "saved");
        return MCP_DONE;
    }
    if (!path[0]) return mcp_fail(c, "\"path\" is required here");
    OpContext oc;
    mcp_op_ctx(c, &oc);
    char line[1200], err[240] = "";
    snprintf(line, sizeof line, "file.save path=\"%s\"", path);
    if (op_call_line(&oc, line, err, sizeof err) < 0) return mcp_fail(c, "%s", err);
    mcp_puts(c, oc.message);
    return MCP_DONE;
}

static int t_undo(McpCall* c) {
    if (!c->host->undo) return mcp_fail(c, "undo needs the program's window");
    int steps = (int)mcp_arg_num(c, "steps", 1);
    if (steps < 1) steps = 1;
    if (steps > 64) steps = 64;
    char msg[300] = "";
    int n = c->host->undo(c->host->app, steps, mcp_arg_bool(c, "redo", false), msg, sizeof msg);
    mcp_printf(c, "%d step(s)%s%s", n, msg[0] ? ": " : "", msg);
    if (!n) c->error = true;
    return MCP_DONE;
}

static int t_run_python(McpCall* c) {
    const char* code = mcp_arg_str(c, "code", NULL);
    if (!code) return mcp_fail(c, "\"code\" is required");
    if (!c->host->run_python) return mcp_fail(c, "Python is not available here");
    char* out = malloc(16384);
    if (!out) return mcp_fail(c, "out of memory");
    out[0] = '\0';
    bool ok = c->host->run_python(c->host->app, code, out, 16384);
    mcp_puts(c, out[0] ? out : ok ? "ok (nothing printed)" : "failed");
    free(out);
    if (!ok) c->error = true;
    c->own_undo = true; // each operator the script runs is its own undo step (script.h)
    return MCP_DONE;
}

// --- The table --------------------------------------------------------------------------------------------------------

#define S_OBJ "{\"type\":\"object\",\"properties\":{"
#define S_END "}}"
#define P_STR(n, d) "\"" n "\":{\"type\":\"string\",\"description\":\"" d "\"}"
#define P_NUM(n, d) "\"" n "\":{\"type\":\"number\",\"description\":\"" d "\"}"
#define P_BOOL(n, d) "\"" n "\":{\"type\":\"boolean\",\"description\":\"" d "\"}"
#define P_V3(n, d) "\"" n "\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":3,\"maxItems\":3,\"description\":\"" d "\"}"
#define P_NAMES(n, d) "\"" n "\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"" d "\"}"
#define P_ANY(n, d) "\"" n "\":{\"description\":\"" d "\"}"
#define P_OBJ(n, d) "\"" n "\":{\"type\":\"object\",\"description\":\"" d "\"}"
#define REQ(...) "},\"required\":[" __VA_ARGS__ "]}"

static const McpToolInfo k_tools[] = {
    { "scene_overview", "Scene overview", "The open file, mode, frames, render settings, object counts and names, collections, materials, actions.",
      "{\"type\":\"object\",\"properties\":{}}", false, false, false, t_scene_overview },
    { "list_objects", "List objects", "Objects with transform (rotation in degrees), collection, materials and modifiers; filter and page.",
      S_OBJ P_STR("type", "MESH CAMERA LIGHT ARMATURE EMPTY CURVE HAIR VOLUME") "," P_STR("name", "part of the name") ","
      P_STR("collection", "collection name") "," P_BOOL("selected", "only selected") "," P_NUM("limit", "default 100") "," P_NUM("offset", "for paging") S_END,
      false, false, false, t_list_objects },
    { "get_object", "Get object", "Everything about one object: transform, world bounds, mesh counts, light/camera, material slots, modifier settings, animation.",
      S_OBJ P_STR("name", "object name") REQ("\"name\""), false, false, false, t_get_object },
    { "get_material", "Get material", "A material's nodes (unique name, type, x, y, non-default inputs and props) and links as pairs [from, to]; "
      "nodes and links have the shape edit_material's add_nodes and links take, with each node's data (value, ramp, curves, "
      "attribute, sun_object, image). world: true reads the World's tree instead of a material.",
      S_OBJ P_STR("name", "material name") "," P_BOOL("world", "the World's nodes instead of a material's") ","
      P_BOOL("all_inputs", "also inputs at their default") "}}", false, false, false, t_get_material },
    { "get_animation", "Get animation", "An object's keyframes per curve: [frame, value, interpolation] (omitted: BEZIER); long curves are sampled.",
      S_OBJ P_STR("object", "object name") "," P_STR("bone", "only this bone's curves") "," P_NUM("max_keys", "keys shown per curve, default 12")
      REQ("\"object\""), false, false, false, t_get_animation },
    { "get_data", "Read data paths", "Reads Data API paths, e.g. scene.frame_end, objects[\\\"Cube\\\"].location, objects[\\\"Light\\\"].data.energy.",
      S_OBJ P_NAMES("paths", "Data API paths") REQ("\"paths\""), false, false, false, t_get_data },
    { "search_api", "Search the API", "Finds the right tool, operator, keymap action, data path, node type, modifier, file format or example. Use it before guessing.",
      S_OBJ P_STR("query", "words, any order") "," P_STR("kind", "tool operator action property node modifier format example") "," P_NUM("limit", "default 12")
      REQ("\"query\""), false, false, false, t_search_api },
    { "get_api", "Get API entry", "The full entry of ids from search_api: arguments with defaults, node sockets, modifier settings.",
      S_OBJ P_ANY("id", "an id or a list of ids") REQ("\"id\""), false, false, false, t_get_api },
    { "evaluate", "Evaluate expression", "Safe math (no code): 2*pi, sqrt(2), 1m+30cm, 90d, sin(frame/10); units by kind.",
      S_OBJ P_STR("expression", "the expression") "," P_STR("unit", "none length angle time mass") "," P_NUM("frame", "what frame reads")
      REQ("\"expression\""), false, false, false, t_evaluate },
    { "capture_viewport", "Capture viewport", "A PNG of the 3D viewport as drawn (no overlays), or through the scene camera, to look at the result.",
      S_OBJ P_NUM("max_size", "longer side in pixels, default 768") "," P_BOOL("camera", "through the scene camera") S_END, false, false, false, t_capture_viewport },
    { "render_image", "Render image", "The final render with the path tracer (CPU), with the scene's render settings, depth of field and render "
      "modifier levels: through the render camera or \\\"camera\\\", at the current frame or \\\"frame\\\" (the scene stays as it is). "
      "\\\"region\\\" renders only that window of the full image, 1:1 (check pores and scratches, or a huge image in parts). At most 8.3 MP "
      "per call, 4.2 MP with denoise. Returns the image (and how long the program's window waited); optionally saves the rendered PNG.",
      S_OBJ P_STR("camera", "a camera object (default: scene.render_camera)") "," P_NUM("frame", "default the current") ","
      "\"resolution\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"},\"minItems\":2,\"maxItems\":2,\"description\":\"[width, height] of the full image (default the scene's)\"},"
      P_NUM("percent", "of the resolution, 1..400, default 50 (100 with resolution)") ","
      "\"region\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"},\"minItems\":4,\"maxItems\":4,\"description\":\"[x, y, width, height] in the full image's pixels, y from the top, sides 8..4096\"},"
      P_NUM("samples", "1..4096, default 16") "," P_BOOL("denoise", "Open Image Denoise (PC)") ","
      P_NUM("max_size", "returned image's longer side, 64..4096, default 768 (a region: 1:1 up to 2048)") ","
      P_STR("path", "also save here (.png)") "," P_NUM("time_limit", "seconds, 1..1800, default 120 (then partial)")
      S_END, false, false, false, mcp_t_render_image },
    { "run_operator", "Run operator", "Runs operators by id with arguments (search_api kind=operator/action). Keymap actions run as their key over the 3D viewport, one per frame in order, after the data operators of the same call. Outside Object Mode only keymap actions (TOGGLE_EDIT) and data.get run.",
      S_OBJ P_STR("operator", "id, e.g. object.add or GROUP") "," P_ANY("args", "object of arguments or \\\"name=value ...\\\"") ","
      P_NAMES("lines", "several: \\\"id name=value ...\\\" each, stops at a failure") S_END, true, false, false, t_run_operator },
    { "set_data", "Write data paths", "Writes Data API paths: {\\\"objects[\\\\\\\"Cube\\\\\\\"].location\\\": [0,0,1]} (rotation_euler in radians). "
      "The scene's: scene.camera (a camera's name, empty: none; shots and camera markers come first), scene.render.exposure (stops), "
      "scene.render.view_transform (Standard, AgX, Filmic...) and scene.render.look (None, AgX - Punchy...).",
      S_OBJ P_OBJ("values", "path: value") REQ("\"values\""), true, false, false, t_set_data },
    { "create_object", "Create object", "Adds plane cube sphere icosphere cylinder cone torus empty camera light armature lattice; rotation in degrees "
      "or look_at (cameras and lights face with -Z). Mesh sizes (meters): size (plane, cube: edge, default 2); radius (sphere, icosphere, "
      "cylinder, cone, torus: 1); depth (cylinder, cone: height, 2); segments (sphere, cylinder, cone: 32; torus: 48); rings (sphere 16, "
      "torus 12); subdivisions (icosphere split passes, 1); minor_radius (torus, 0.25).",
      S_OBJ P_STR("type", "default cube") "," P_STR("name", "") "," P_V3("location", "default: the 3D cursor") "," P_V3("rotation", "degrees") ","
      P_V3("look_at", "world point the -Z axis faces, +Y up (instead of rotation)") "," P_NUM("size", "plane cube") "," P_NUM("radius", "") ","
      P_NUM("depth", "cylinder cone") "," P_NUM("segments", "3..512") "," P_NUM("rings", "sphere 2..512, torus 3..512") ","
      P_NUM("subdivisions", "icosphere 0..6") "," P_NUM("minor_radius", "torus") ","
      P_ANY("scale", "3 numbers or one") "," P_STR("collection", "made if missing") "," P_STR("material", "existing material") ","
      P_STR("parent", "parent object") "," P_STR("light_type", "POINT SUN SPOT AREA") "," P_NUM("energy", "light power W (sun W/m2)") ","
      P_V3("color", "light color") S_END, true, false, false, t_create_object },
    { "transform_objects", "Transform objects", "Sets (or adds, relative) location, rotation (degrees) and scale of objects; look_at turns them to a world point.",
      S_OBJ P_NAMES("names", "objects") "," P_V3("location", "") "," P_V3("rotation", "degrees") "," P_ANY("scale", "3 numbers or one") ","
      P_V3("look_at", "world point the -Z axis faces, +Y up, after location (instead of rotation)") ","
      P_BOOL("relative", "add to / multiply the current values") REQ("\"names\""), true, false, false, t_transform_objects },
    { "delete_objects", "Delete objects", "Deletes objects by name.", S_OBJ P_NAMES("names", "objects") REQ("\"names\""), true, false, true, t_delete_objects },
    { "move_to_collection", "Move to collection", "Moves (or links) objects to a collection, made if missing; parent nests it. An object name that "
      "does not exist refuses the whole call.",
      S_OBJ P_NAMES("objects", "") "," P_STR("collection", "") "," P_BOOL("link", "also keep them where they are") ","
      P_STR("parent", "put the collection under this one (made if missing); Scene Collection: the root") REQ("\"objects\",\"collection\""),
      true, false, false, t_move_to_collection },
    { "create_material", "Create material", "A Principled BSDF material; colors linear RGB 0..1; optionally assigned.",
      S_OBJ P_STR("name", "") "," P_V3("base_color", "") "," P_NUM("metallic", "") "," P_NUM("roughness", "") "," P_NUM("alpha", "") ","
      P_V3("emission_color", "") "," P_NUM("emission_strength", "") "," P_NAMES("assign_to", "objects") S_END, true, false, false, t_create_material },
    { "edit_material", "Edit material nodes", "All or nothing, one undo step (any bad entry changes nothing). Node data, inside an add_nodes entry or as {\"Node name\": data}: "
      "value (RGB [r,g,b,a?] linear; Value a number; Normal [x,y,z]), ramp (Color Ramp, all its stops [[position,r,g,b,a?]], 1..16), "
      "curves ([[curve,x,y,handle?]]: only the curves named are replaced, 2+ points each, 16 in all; handle auto, vector or "
      "auto_clamped; RGB curves: 0 R, 1 G, 2 B, 3 combined), attribute (the name an Attribute / Color Attribute node reads), "
      "sun_object (Sky node). "
      "Removes and adds nodes (types: search_api kind=node), sets inputs {\\\"Node.Socket\\\": v} and props, unlinks and links [[\\\"A.Out\\\",\\\"B.In\\\"]]. "
      "A node goes by the unique name get_material shows (or #index in its list); a new one whose name is taken gets .001 (the answer says "
      "each added name). One of two sockets of the same name goes by its number (Math.1). A node group: add_nodes {type: "
      "ShaderNodeGroup, group: name}; its sockets are the group's.",
      S_OBJ P_STR("material", "") ","
      "\"add_nodes\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"{type: idname, name, x, y, inputs: {}, props: {}, image: path, group: a node group, value, ramp, curves, attribute, sun_object}\"},"
      P_OBJ("inputs", "\\\"Node.Socket\\\": number, list or menu item") "," P_OBJ("props", "\\\"Node.Property\\\": item") ","
      P_OBJ("value", "\\\"Node name\\\": [r,g,b,a?], a number or [x,y,z]") "," P_OBJ("ramp", "\\\"Node name\\\": [[position,r,g,b,a?]]") ","
      P_OBJ("curves", "\\\"Node name\\\": [[curve,x,y,handle?]]") "," P_OBJ("attribute", "\\\"Node name\\\": attribute name") ","
      P_OBJ("sun_object", "\\\"Node name\\\": object name") ","
      "\"links\":{\"type\":\"array\",\"items\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"description\":\"[from Node.Output, to Node.Input]\"},"
      P_NAMES("unlinks", "Node.Input") "," P_NAMES("remove_nodes", "node names") REQ("\"material\""), true, false, false, t_edit_material },
    { "assign_material", "Assign material", "Puts a material on objects (active slot, or a slot index).",
      S_OBJ P_NAMES("objects", "") "," P_STR("material", "") "," P_NUM("slot", "slot index (made if missing)") REQ("\"objects\",\"material\""),
      true, false, false, t_assign_material },
    { "add_modifier", "Add modifier", "Adds a modifier by Blender's type (SUBSURF, BEVEL, MIRROR, ARRAY, SOLIDIFY...) with settings by Blender's names.",
      S_OBJ P_STR("object", "") "," P_STR("type", "") "," P_STR("name", "") "," P_OBJ("settings", "name: value (objects by name)")
      REQ("\"object\",\"type\""), true, false, false, t_add_modifier },
    { "set_modifier", "Change modifier", "Changes settings, viewport/render, order (move -1/+1), name; or removes or applies a modifier.",
      S_OBJ P_STR("object", "") "," P_STR("modifier", "name or type") "," P_OBJ("settings", "") "," P_BOOL("viewport", "") "," P_BOOL("render", "") ","
      P_NUM("move", "-1 up, +1 down") "," P_STR("rename", "") "," P_BOOL("remove", "") "," P_BOOL("apply", "") REQ("\"object\",\"modifier\""),
      true, false, true, t_set_modifier },
    { "insert_keyframes", "Insert keyframes", "Keys an object at a frame: the values given (rotation degrees) or its current channels; delete removes the frame's keys.",
      S_OBJ P_STR("object", "") "," P_NUM("frame", "default the current") "," P_V3("location", "") "," P_V3("rotation", "degrees") "," P_ANY("scale", "") ","
      P_STR("channels", "all location rotation scale (no values given)") "," P_BOOL("delete", "") REQ("\"object\""), true, false, false, t_insert_keyframes },
    { "set_frame", "Set frame", "Goes to a frame (the animation evaluated); optionally sets the scene's start, end, fps and preview "
      "range first (those are one undo step; moving in time is not).",
      S_OBJ P_NUM("frame", "") "," P_NUM("start", "") "," P_NUM("end", "") "," P_NUM("fps", "1..240") ","
      P_ANY("preview", "{start, end}: the preview range; false: off") REQ("\"frame\""), true, false, false, t_set_frame },
    { "import_file", "Import file", "Imports a file into the scene by its extension (.blend .fbx .glb .gltf .obj .usd .abc .ply .stl ...).",
      S_OBJ P_STR("path", "absolute path") REQ("\"path\""), true, false, false, t_import_file },
    { "export_file", "Export file", "Exports the scene (or the selection) to a file by its extension.",
      S_OBJ P_STR("path", "absolute path") "," P_BOOL("selected_only", "") REQ("\"path\""), true, false, false, t_export_file },
    { "save_file", "Save file", "Saves the open .tlend (no path) or a copy at path.", S_OBJ P_STR("path", "a copy here (.tlend)") S_END, true, false, false, t_save_file },
    { "undo", "Undo", "Takes back (or redoes) undo steps; each edit tool call is one step.",
      S_OBJ P_NUM("steps", "default 1") "," P_BOOL("redo", "") S_END, true, false, false, t_undo },
    { "run_python", "Run Python", "Runs Python with the tlender module (tlender.ops, tlender.data); prints come back. Only when the user allowed it.",
      S_OBJ P_STR("code", "Python") REQ("\"code\""), true, true, true, t_run_python },
};

// This file's table, then the modules' (mcp_tool_util.h): tools/list, api_ref and the tests see one list.
enum { MCP_TABLES = 12 };
static McpToolTable tool_table(int k) {
    switch (k) {
    case 1: return mcp_tools_mesh_table();
    case 2: return mcp_tools_meshop_table();
    case 3: return mcp_tools_uv_table();
    case 4: return mcp_tools_view_table();
    case 5: return mcp_tools_world_table();
    case 6: return mcp_tools_anim_table();
    case 7: return mcp_tools_rig_table();
    case 8: return mcp_tools_sculpt_table();
    case 9: return mcp_tools_paint_table();
    case 10: return mcp_tools_object_table();
    case 11: return mcp_tools_nodegroup_table();
    default: return (McpToolTable){ k_tools, (int)(sizeof k_tools / sizeof k_tools[0]) };
    }
}

int mcp_tool_count(void) {
    int n = 0;
    for (int k = 0; k < MCP_TABLES; k++) n += tool_table(k).count;
    return n;
}
const McpToolInfo* mcp_tool_info(int i) {
    for (int k = 0; i >= 0 && k < MCP_TABLES; k++) {
        McpToolTable t = tool_table(k);
        if (i < t.count) return &t.tools[i];
        i -= t.count;
    }
    return NULL;
}
const McpToolInfo* mcp_tool_find(const char* name) {
    for (int i = 0, n = mcp_tool_count(); name && i < n; i++)
        if (strcmp(mcp_tool_info(i)->name, name) == 0) return mcp_tool_info(i);
    return NULL;
}
