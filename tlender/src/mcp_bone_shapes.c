// How the bones are drawn, through the MCP (mcp_bone_shapes.h).
#include "mcp_bone_shapes.h"

#include "armature.h"
#include "bone_shape.h"
#include "mcp_tool_util.h"
#include "scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAD_PER_DEG (3.14159265358979323846 / 180.0)
#define SHAPES_MAX_ENTRIES 2048
#define SHAPES_PAGE 200
#define SHAPES_PAGE_MAX 2048

static const char* const k_shapes[BSHAPE_COUNT] = { "bone", "circle", "square", "sphere", "cube", "diamond", "arrows", "cross" };

static const char* const k_fields[] = { "bone", "bones", "reset", "shape", "shape_scale", "hide_bone", "object", "transform_bone",
                                        "offset", "rotation", "scale", "scale_to_bone_length", "wireframe", "wire_width", "color",
                                        "pose_color" };
#define FIELDS ((int)(sizeof k_fields / sizeof k_fields[0]))

static void color_name(int set, char* out, size_t cap) {
    if (set <= 0) snprintf(out, cap, "DEFAULT");
    else snprintf(out, cap, "THEME%02d", set);
}

static bool vec_value(const JsonValue* v, vec3* out, double lo, double hi) {
    if (v->type != JSON_ARRAY || v->count != 3) return false;
    for (int i = 0; i < 3; i++)
        if (v->items[i].type != JSON_NUMBER || !(v->items[i].num >= lo && v->items[i].num <= hi)) return false;
    *out = v3((float)v->items[0].num, (float)v->items[1].num, (float)v->items[2].num);
    return true;
}

// "DEFAULT", "THEME01".."THEME20" or {normal, select, active}.
static bool color_value(McpCall* c, const JsonValue* v, int* set, float custom[3][3], const char* at, const char* key) {
    if (v->type == JSON_STRING) {
        if (!strcmp(v->str, "DEFAULT")) {
            *set = 0;
            return true;
        }
        for (int i = 1; i < TL_BONE_COLORS; i++) {
            char name[16];
            color_name(i, name, sizeof name);
            if (!strcmp(v->str, name)) {
                *set = i;
                return true;
            }
        }
    } else if (v->type == JSON_OBJECT && v->count == 3) {
        static const char* const parts[3] = { "normal", "select", "active" };
        float read[3][3];
        bool ok = true;
        for (int k = 0; ok && k < 3; k++) {
            const JsonValue* p = json_get(v, parts[k]);
            vec3 x = v3(0, 0, 0);
            ok = p && vec_value(p, &x, 0.0, 1.0);
            read[k][0] = x.x, read[k][1] = x.y, read[k][2] = x.z;
        }
        if (ok) {
            *set = TL_BONE_COLOR_CUSTOM;
            memcpy(custom, read, sizeof read);
            return true;
        }
    }
    mcp_fail(c, "%s.%s is DEFAULT, THEME01 to THEME%02d (Blender's bone color sets) or custom {normal:[r,g,b], select:[r,g,b], "
                "active:[r,g,b]} from 0 to 1: nothing changed", at, key, TL_BONE_COLORS - 1);
    return false;
}

// One entry's fields on a bone (a copy while checking, the real one while writing). False after mcp_fail.
static bool fields_apply(McpCall* c, const Scene* s, const Armature* a, Bone* b, const JsonValue* entry, const char* at) {
    if (json_get_bool(entry, "reset", false)) { // the shape of a new bone; the colors stay unless given
        bone_shape_defaults(b);
        b->shape = BSHAPE_BONE;
        b->shape_scale = 1.0f;
        b->shape_wire = false;
    }
    for (uint32_t i = 0; i < entry->count; i++) {
        const char* key = entry->members[i].key;
        const JsonValue* v = &entry->members[i].value;
        bool is_bool = v->type == JSON_TRUE || v->type == JSON_FALSE;
        const char* want = NULL;
        if (!strcmp(key, "bone") || !strcmp(key, "bones")) continue;
        if (!strcmp(key, "reset") || !strcmp(key, "hide_bone") || !strcmp(key, "scale_to_bone_length") || !strcmp(key, "wireframe")) {
            if (!is_bool) want = "true or false";
            else if (!strcmp(key, "hide_bone")) b->shape_wire = v->type == JSON_TRUE;
            else if (!strcmp(key, "scale_to_bone_length")) b->shape_bone_length = v->type == JSON_TRUE;
            else if (!strcmp(key, "wireframe")) b->shape_wireframe = v->type == JSON_TRUE;
        } else if (!strcmp(key, "shape")) {
            int k = 0;
            while (k < BSHAPE_COUNT && !(v->type == JSON_STRING && !strcmp(v->str, k_shapes[k]))) k++;
            if (k == BSHAPE_COUNT) want = "bone, circle, square, sphere, cube, diamond, arrows or cross (the built-in shapes)";
            else b->shape = k;
        } else if (!strcmp(key, "shape_scale")) {
            if (v->type != JSON_NUMBER || !(v->num >= 0.01 && v->num <= 1000.0)) want = "a number from 0.01 to 1000";
            else b->shape_scale = (float)v->num;
        } else if (!strcmp(key, "wire_width")) {
            if (v->type != JSON_NUMBER || !(v->num >= 1.0 && v->num <= 16.0)) want = "a number of pixels from 1 to 16";
            else b->shape_wire_width = (float)v->num;
        } else if (!strcmp(key, "offset")) {
            if (!vec_value(v, &b->shape_offset, -1e6, 1e6)) want = "[x, y, z] in the bone's space (m)";
        } else if (!strcmp(key, "rotation")) {
            vec3 deg;
            if (!vec_value(v, &deg, -36000.0, 36000.0)) want = "[x, y, z] in degrees";
            else b->shape_rotation = v3((float)(deg.x * RAD_PER_DEG), (float)(deg.y * RAD_PER_DEG), (float)(deg.z * RAD_PER_DEG));
        } else if (!strcmp(key, "scale")) {
            if (v->type == JSON_NUMBER && fabs(v->num) <= 1e6) b->shape_scale_xyz = v3((float)v->num, (float)v->num, (float)v->num);
            else if (!vec_value(v, &b->shape_scale_xyz, -1e6, 1e6)) want = "a number or [x, y, z]";
        } else if (!strcmp(key, "object")) {
            int o = v->type == JSON_STRING && v->str[0] ? mcp_find_object(s, v->str) : -1;
            if (v->type != JSON_STRING) want = "an object name (\"\": none)";
            else if (!v->str[0]) b->shape_object[0] = 0;
            else if (o < 0) {
                mcp_fail(c, "%s.object: no object named \"%.63s\" (make the widget with create_object or create_mesh, or "
                            "list_objects): nothing changed", at, v->str);
                return false;
            } else if (!bone_shape_object_ok(s, &s->objects[o])) {
                mcp_fail(c, "%s.object: \"%s\" cannot be a bone's shape: it takes a mesh or an empty: nothing changed", at,
                         s->objects[o].name);
                return false;
            } else {
                snprintf(b->shape_object, sizeof b->shape_object, "%.*s", TL_BONE_NAME_LEN - 1, s->objects[o].name);
            }
        } else if (!strcmp(key, "transform_bone")) {
            if (v->type != JSON_STRING || (v->str[0] && armature_find_bone(a, v->str) < 0))
                want = "a bone of this armature, whose pose the shape is drawn at (\"\": its own)";
            else snprintf(b->shape_xform, sizeof b->shape_xform, "%s", v->str);
        } else if (!strcmp(key, "color")) {
            if (!color_value(c, v, &b->color, b->color_custom, at, key)) return false;
        } else if (!strcmp(key, "pose_color")) {
            if (!color_value(c, v, &b->pose_color, b->pose_color_custom, at, key)) return false;
        } else {
            char list[300] = "";
            size_t len = 0;
            for (int k = 0; k < FIELDS && len + 28 < sizeof list; k++)
                len += (size_t)snprintf(list + len, sizeof list - len, "%s%s", k ? ", " : "", k_fields[k]);
            mcp_fail(c, "%s has an unknown field \"%.40s\" (fields: %s): nothing changed", at, key, list);
            return false;
        }
        if (want) {
            mcp_fail(c, "%s.%s must be %s: nothing changed", at, key, want);
            return false;
        }
    }
    return true;
}

// The bones of an entry ("bone" or "bones") into out (malloc'd, *n). False after mcp_fail.
static bool entry_bones(McpCall* c, const Armature* a, const JsonValue* entry, int** out, uint32_t* n, const char* at) {
    const JsonValue* one = json_get(entry, "bone");
    const JsonValue* many = json_get(entry, "bones");
    if (!one == !many || (many && (many->type != JSON_ARRAY || !many->count || many->count > SHAPES_MAX_ENTRIES))) {
        mcp_fail(c, "%s needs \"bone\" (a name) or \"bones\" (a list of names): nothing changed", at);
        return false;
    }
    *n = one ? 1 : many->count;
    *out = malloc(sizeof **out * *n);
    if (!*out) {
        mcp_fail(c, "out of memory: nothing changed");
        return false;
    }
    for (uint32_t i = 0; i < *n; i++) {
        const JsonValue* v = one ? one : &many->items[i];
        int b = v->type == JSON_STRING ? armature_find_bone(a, v->str) : -1;
        if (b < 0) {
            mcp_fail(c, "%s: no bone \"%.63s\" in this armature (get_bones has the names): nothing changed", at,
                     v->type == JSON_STRING ? v->str : "");
            free(*out);
            *out = NULL;
            return false;
        }
        (*out)[i] = b;
    }
    return true;
}

static void write_color(JsonWriter* w, const char* key, int set, const float custom[3][3]) {
    if (!set) return;
    if (set != TL_BONE_COLOR_CUSTOM) {
        char name[16];
        color_name(set, name, sizeof name);
        jw_kstr(w, key, name);
        return;
    }
    static const char* const parts[3] = { "normal", "select", "active" };
    jw_key(w, key);
    jw_obj_begin(w);
    for (int k = 0; k < 3; k++) mcp_jw_kv3(w, parts[k], v3(custom[k][0], custom[k][1], custom[k][2]));
    jw_obj_end(w);
}

static bool plain_bone(const Bone* b) { return !b->shape && !b->shape_object[0] && !b->color && !b->pose_color; }

static void write_bone(JsonWriter* w, const Scene* s, const Armature* a, int i) {
    const Bone* b = &a->bones[i];
    jw_obj_begin(w);
    jw_kstr(w, "name", b->name);
    jw_kstr(w, "shape", b->shape >= 0 && b->shape < BSHAPE_COUNT ? k_shapes[b->shape] : "bone");
    if (b->shape_object[0]) {
        jw_kstr(w, "object", b->shape_object);
        jw_kbool(w, "object_found", bone_shape_object(s, a, i) >= 0);
    }
    if (b->shape || b->shape_object[0]) {
        if (b->shape_xform[0]) jw_kstr(w, "transform_bone", b->shape_xform);
        mcp_jw_kv3(w, "offset", b->shape_offset);
        mcp_jw_kv3(w, "rotation", v3((float)(b->shape_rotation.x / RAD_PER_DEG), (float)(b->shape_rotation.y / RAD_PER_DEG),
                                     (float)(b->shape_rotation.z / RAD_PER_DEG)));
        mcp_jw_kv3(w, "scale", b->shape_scale_xyz);
        jw_key(w, "shape_scale");
        mcp_jw_num(w, b->shape_scale);
        jw_kbool(w, "scale_to_bone_length", b->shape_bone_length);
        jw_kbool(w, "hide_bone", b->shape_wire);
        jw_kbool(w, "wireframe", b->shape_wireframe);
        jw_key(w, "wire_width");
        mcp_jw_num(w, b->shape_wire_width);
    }
    write_color(w, "color", b->color, b->color_custom);
    write_color(w, "pose_color", b->pose_color, b->pose_color_custom);
    jw_obj_end(w);
}

static const Armature* need_armature(McpCall* c, int* obj) {
    Scene* s = c->host->scene;
    if (mcp_need_object(c, "armature", obj)) return NULL;
    const Armature* a = s->objects[*obj].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[*obj]) : NULL;
    if (!a) mcp_fail(c, "\"%s\" is not an armature (list_objects has the types)", s->objects[*obj].name);
    return a;
}

// The answer of both tools: the bones of `pick` (bit per bone), or the first `count` from `start`.
static void write_answer(McpCall* c, int obj, const uint8_t* pick, int start, int count) {
    Scene* s = c->host->scene;
    const Armature* a = object_armature_c(s, &s->objects[obj]);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "armature", s->objects[obj].name);
    jw_kbool(&w, "show_shapes", a->show_shapes);
    jw_key(&w, "bones");
    jw_arr_begin(&w);
    int total = 0;
    for (int i = 0; i < a->bone_count; i++) {
        if (pick ? !pick[i] : plain_bone(&a->bones[i])) continue;
        if (total >= start && total < start + count) write_bone(&w, s, a, i);
        total++;
    }
    jw_arr_end(&w);
    jw_kint(&w, "total", total);
    jw_key(&w, "next");
    if (start + count < total) jw_int(&w, start + count);
    else jw_null(&w);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
}

int mcp_t_get_bone_shapes(McpCall* c) {
    int obj = -1;
    const Armature* a = need_armature(c, &obj);
    if (!a) return MCP_DONE;
    double start = mcp_arg_num(c, "start", 0), count = mcp_arg_num(c, "count", SHAPES_PAGE);
    if (!(start >= 0 && start <= 1e9 && count >= 1 && count <= SHAPES_PAGE_MAX))
        return mcp_fail(c, "\"start\" is from 0 and \"count\" from 1 to %d", SHAPES_PAGE_MAX);
    uint8_t* pick = NULL;
    if (mcp_arg(c, "bones")) {
        int* list = NULL;
        uint32_t n = 0;
        if (!entry_bones(c, a, c->args, &list, &n, "get_bone_shapes")) return MCP_DONE;
        pick = calloc((size_t)(a->bone_count ? a->bone_count : 1), 1);
        for (uint32_t i = 0; pick && i < n; i++) pick[list[i]] = 1;
        free(list);
        if (!pick) return mcp_fail(c, "out of memory");
    }
    write_answer(c, obj, pick, (int)start, (int)count);
    free(pick);
    return MCP_DONE;
}

int mcp_t_bone_shapes(McpCall* c) {
    Scene* s = c->host->scene;
    int obj = -1;
    if (!need_armature(c, &obj)) return MCP_DONE;
    Armature* a = &s->armatures[s->objects[obj].armature];
    const JsonValue* sv = mcp_arg(c, "set");
    const JsonValue* show = mcp_arg(c, "show_shapes");
    if (!sv && !show) return mcp_fail(c, "give set (a list of {bone or bones, fields}) or show_shapes");
    if (sv && (sv->type != JSON_ARRAY || sv->count > SHAPES_MAX_ENTRIES))
        return mcp_fail(c, "\"set\" is a list of at most %d entries {bone or bones, fields}: nothing changed", SHAPES_MAX_ENTRIES);
    if (show && show->type != JSON_TRUE && show->type != JSON_FALSE)
        return mcp_fail(c, "\"show_shapes\" is true or false: nothing changed");
    uint8_t* touched = calloc((size_t)(a->bone_count ? a->bone_count : 1), 1);
    Bone* scratch = malloc(sizeof *scratch);
    if (!touched || !scratch) {
        free(touched);
        free(scratch);
        return mcp_fail(c, "out of memory: nothing changed");
    }
    // pass 0 checks every entry on copies, pass 1 writes
    bool ok = true, drawn = false;
    for (int pass = 0; ok && pass < 2; pass++) {
        for (uint32_t i = 0; ok && sv && i < sv->count; i++) {
            const JsonValue* entry = &sv->items[i];
            char at[32];
            snprintf(at, sizeof at, "set[%u]", i);
            int* list = NULL;
            uint32_t n = 0;
            if (entry->type != JSON_OBJECT) {
                mcp_fail(c, "%s must be {bone or bones, fields}: nothing changed", at);
                ok = false;
                break;
            }
            ok = entry_bones(c, a, entry, &list, &n, at);
            for (uint32_t k = 0; ok && k < n; k++) {
                Bone* b = &a->bones[list[k]];
                if (!pass) {
                    *scratch = *b;
                    b = scratch;
                }
                ok = fields_apply(c, s, a, b, entry, at);
                if (pass) touched[list[k]] = 1;
                if (!pass) break; // the same fields for every bone of the entry
            }
            free(list);
            drawn = drawn || json_get(entry, "shape") || json_get(entry, "object");
        }
    }
    free(scratch);
    if (!ok) {
        free(touched);
        return MCP_DONE;
    }
    // a shape given turns the overlay on, as the interface does
    if (show) a->show_shapes = show->type == JSON_TRUE;
    else if (drawn) a->show_shapes = true;
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "bone_shapes %.60s", s->objects[obj].name);
    write_answer(c, obj, touched, 0, SHAPES_PAGE_MAX);
    free(touched);
    return MCP_DONE;
}
