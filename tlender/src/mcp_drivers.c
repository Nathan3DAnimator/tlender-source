// Drivers through the MCP (mcp_drivers.h).
#include "mcp_drivers.h"

#include "action.h"
#include "anim.h"
#include "animprop.h"
#include "armature.h"
#include "mcp_tool_util.h"
#include "rig.h"
#include "scene.h"
#include "shapekey.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DRV_MAX_ENTRIES 128 // entries of one add, set or remove
#define DRV_PAGE 100
#define DRV_PAGE_MAX 500

static const char* const k_types[DRIVER_TYPE_COUNT] = { "average", "sum", "min", "max", "expr" };
static const char* const k_var_types[DVAR_TYPE_COUNT] = { "single_prop", "transform", "rot_diff", "distance", "context" };
static const char* const k_spaces[DSPACE_COUNT] = { "world", "transform", "local", "pose" };
static const char* const k_transforms[DT_COUNT] = { "location.x", "location.y", "location.z", "rotation.x", "rotation.y",
                                                    "rotation.z", "rotation.w", "scale.x", "scale.y", "scale.z", "scale.avg" };
static const char* const k_rot_modes[DROT_COUNT] = { "auto", "quaternion", "swing_twist_y", "xyz", "xzy", "yxz", "yzx", "zxy",
                                                     "zyx", "swing_twist_x", "swing_twist_z" };

#define PATH_HELP                                                                                                       \
    "location.x, rotation.x, scale.x (bones also rotation.w, the quaternion), shape_key:<name>, prop:<custom property>, " \
    "constraint:<name>.<field>, modifier:<name>.<property>, or a Blender data path such as data.energy, hide_render or "  \
    "material_slots[0].material.node_tree.nodes[\"Principled BSDF\"].inputs[\"Roughness\"].default_value"

// One value of the scene a driver writes or reads.
typedef struct Chan {
    int object; // an object or TL_OWNER_SCENE
    char bone[TL_BONE_NAME_LEN];
    int channel;
    char prop[TL_CURVE_PROP_LEN];
    float* f;        // a plain float, or NULL when typed
    AnimPropRef ref; // typed (animprop.h, rig_animprop.c)
} Chan;

static bool chan_lookup(Scene* s, Chan* ch) {
    ch->f = rig_channel_ptr(s, ch->object, ch->bone, ch->channel, ch->prop);
    if (ch->f) return true;
    if (ch->channel != CH_PROP) return false;
    if (!ch->bone[0] && animprop_resolve(s, ch->object, ch->prop, &ch->ref)) return true;
    return rig_prop_resolve(s, ch->object, ch->bone, ch->prop, &ch->ref);
}

static bool chan_same_value(const Chan* a, const Chan* b) {
    const void* pa = a->f ? (const void*)a->f : a->ref.ptr;
    const void* pb = b->f ? (const void*)b->f : b->ref.ptr;
    uint32_t ma = a->f ? 0 : a->ref.mask, mb = b->f ? 0 : b->ref.mask;
    return pa == pb && ma == mb;
}

// --- Naming a property ---------------------------------------------------------------------------------------------------

static const BoneConstraint* stack_at(Scene* s, int obj, const char* bone, int k) {
    if (obj < 0 || obj >= s->object_count) return NULL;
    if (bone[0]) {
        const Armature* a = s->objects[obj].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[obj]) : NULL;
        int b = a ? armature_find_bone(a, bone) : -1;
        return b >= 0 && k < a->bones[b].con_count ? &a->bones[b].cons[k] : NULL;
    }
    int idx[TL_BONE_MAX_CONSTRAINTS];
    int n = rig_ocons_of(s, obj, idx, TL_BONE_MAX_CONSTRAINTS);
    return k < n ? &s->rig.ocons[idx[k]].c : NULL;
}

static int axis_of(const char* a) { return !strcmp(a, "x") ? 0 : !strcmp(a, "y") ? 1 : !strcmp(a, "z") ? 2 : !strcmp(a, "w") ? 3 : -1; }

// "constraint:<name>.<field>" into ch->prop. False after mcp_fail.
static bool constraint_path(McpCall* c, Scene* s, Chan* ch, const char* rest, const char* at) {
    char list[400] = "none";
    size_t len = 0;
    const BoneConstraint* k;
    const char* field = NULL;
    int found = -1;
    for (int i = 0; (k = stack_at(s, ch->object, ch->bone, i)) != NULL; i++) {
        size_t n = strlen(k->name);
        if (!strncmp(rest, k->name, n) && rest[n] == '.' && !strchr(rest + n + 1, '.')) found = i, field = rest + n + 1;
        if (len + 72 < sizeof list) len += (size_t)snprintf(list + len, sizeof list - len, "%s\"%s\"", len ? ", " : "", k->name);
    }
    if (found < 0) {
        mcp_fail(c, "%s: \"constraint:%.80s\" is constraint:<name>.<field> of the %s's own stack (give bone for a bone's). Its "
                    "constraints: %s (constraints adds one): nothing changed",
                 at, rest, ch->bone[0] ? "bone" : "object", list);
        return false;
    }
    k = stack_at(s, ch->object, ch->bone, found);
    char* end = NULL;
    if (!strcmp(field, "influence")) {
        snprintf(ch->prop, sizeof ch->prop, "con%d", found);
    } else if (field[0] == 'w' && isdigit((unsigned char)field[1]) && (strtol(field + 1, &end, 10), !*end)) {
        snprintf(ch->prop, sizeof ch->prop, "con%d.%s", found, field);
    } else if (rig_con_prop_known(k->type, field)) {
        snprintf(ch->prop, sizeof ch->prop, "con%d.%s", found, field);
    } else {
        mcp_fail(c, "%s: the constraint \"%s\" has no field \"%.40s\" a driver writes. Fields: influence, enabled, mute, head_tail; "
                    "IK: pole_angle, chain_count, use_stretch, use_tail, iterations; limits: min_x..max_z, use_limit_x; copies: "
                    "use_x, invert_x, use_offset (Blender's names): nothing changed", at, k->name, field);
        return false;
    }
    return true;
}

// Object (or the scene), bone and path of a JSON entry into out. is_var: a variable's source. def_obj: the object when
// the entry names none (-1: it must). False after mcp_fail.
static bool chan_parse(McpCall* c, const JsonValue* entry, int def_obj, const char* def_bone, bool is_var, const char* at, Chan* out) {
    Scene* s = c->host->scene;
    memset(out, 0, sizeof *out);
    const JsonValue* ov = json_get(entry, "object");
    const JsonValue* bv = json_get(entry, "bone");
    const JsonValue* pv = json_get(entry, "path");
    if (json_get_bool(entry, "scene", false)) {
        out->object = TL_OWNER_SCENE;
        if (ov || bv) {
            mcp_fail(c, "%s: scene:true is the scene's own property: no object or bone with it: nothing changed", at);
            return false;
        }
    } else if (ov) {
        out->object = ov->type == JSON_STRING ? mcp_find_object(s, ov->str) : -1;
        if (out->object < 0) {
            mcp_fail(c, "%s.object: no object named \"%.63s\" (list_objects has the names): nothing changed", at,
                     ov->type == JSON_STRING ? ov->str : "");
            return false;
        }
    } else {
        out->object = def_obj;
        if (def_obj == -1) {
            mcp_fail(c, "%s needs \"object\" (or scene:true), here or for the whole call: nothing changed", at);
            return false;
        }
    }
    // a variable with no object of its own may also take the driven bone
    const char* bone = bv ? (bv->type == JSON_STRING ? bv->str : "?") : (!ov && def_bone && out->object == def_obj ? def_bone : "");
    if (bone[0]) {
        const Armature* a = out->object >= 0 && s->objects[out->object].type == OBJ_ARMATURE
                                ? object_armature_c(s, &s->objects[out->object]) : NULL;
        if (!a || armature_find_bone(a, bone) < 0) {
            mcp_fail(c, "%s.bone: \"%.63s\" is not a bone of %.63s (get_bones has the names): nothing changed", at, bone,
                     out->object >= 0 ? s->objects[out->object].name : "the scene");
            return false;
        }
        snprintf(out->bone, sizeof out->bone, "%s", bone);
    }
    if (!pv || pv->type != JSON_STRING || !pv->str[0] || strlen(pv->str) >= TL_CURVE_PROP_LEN) {
        mcp_fail(c, "%s needs \"path\", the property: " PATH_HELP ": nothing changed", at);
        return false;
    }
    const char* path = pv->str;
    const char* dot = strchr(path, '.');
    int group = dot && !strncmp(path, "location.", 9) ? 0 : dot && !strncmp(path, "rotation.", 9) ? 1
                : dot && !strncmp(path, "scale.", 6) ? 2 : dot && !strncmp(path, "rotation_euler.", 15) ? 3 : -1;
    if (!strcmp(path, "location") || !strcmp(path, "rotation") || !strcmp(path, "scale") || !strcmp(path, "rotation_euler")) {
        mcp_fail(c, "%s: a driver drives one number: \"%s.x\", \"%s.y\" or \"%s.z\" (one driver each): nothing changed", at, path,
                 path, path);
        return false;
    }
    out->channel = CH_PROP;
    if (group >= 0 && out->object >= 0) {
        int axis = axis_of(dot + 1);
        if (axis < 0 || (axis == 3 && !(group == 1 && out->bone[0]))) {
            mcp_fail(c, "%s: the axes of %.*s are x, y and z (w only in a bone's quaternion rotation): nothing changed", at,
                     (int)(dot - path), path);
            return false;
        }
        if (group == 0) out->channel = CH_LOC_X + axis;
        else if (group == 2) out->channel = CH_SCALE_X + axis;
        else if (!out->bone[0]) out->channel = CH_ROT_X + axis; // an object's rotation is Euler
        else if (group == 1) out->channel = axis == 3 ? CH_ROT_W : CH_ROT_X + axis;
        else {
            snprintf(out->prop, sizeof out->prop, "rotation_euler[%d]", axis);
            if (!chan_lookup(s, out)) {
                mcp_fail(c, "%s: the bone \"%s\" turns by a quaternion, so rotation_euler does nothing on it. %s: nothing changed",
                         at, out->bone,
                         is_var ? "Read its angle with a transform variable: {type:\"transform\", bone, transform:\"rotation.x\", "
                                  "space:\"local\"}"
                                : "Drive rotation.w, .x, .y and .z, or turn it with constraints (a driver on their influence)");
                return false;
            }
            return true;
        }
    } else if (!strncmp(path, "shape_key:", 10)) {
        const Object* o = out->object >= 0 ? &s->objects[out->object] : NULL;
        const Mesh* m = o && o->type == OBJ_MESH && !out->bone[0] ? &s->meshes[o->mesh] : NULL;
        int k = m && m->sk ? shapekey_find(m, path + 10) : -1;
        if (k < 1) {
            mcp_fail(c, "%s: %s \"%.63s\" (shape_keys adds one to a mesh object; the Basis has no value): nothing changed", at,
                     k == 0 ? "the Basis cannot be driven:" : "this object has no shape key", path + 10);
            return false;
        }
        shapekey_value_path(path + 10, out->prop, sizeof out->prop);
    } else if (!strncmp(path, "prop:", 5)) {
        int p = out->object >= 0 ? rig_prop_find(s, out->object, out->bone, path + 5) : -1;
        if (p < 0 || !prop_type_is_number(s->rig.props[p].type)) {
            mcp_fail(c, "%s: there is no number property \"%.47s\" on this %s: make it with custom_props first (for a bone's, give "
                        "bone): nothing changed", at, path + 5, out->bone[0] ? "bone" : "object");
            return false;
        }
        snprintf(out->prop, sizeof out->prop, "%s", path + 5);
    } else if (!strncmp(path, "constraint:", 11)) {
        if (!constraint_path(c, s, out, path + 11, at)) return false;
    } else if (!strncmp(path, "modifier:", 9)) {
        const char* last = strrchr(path + 9, '.');
        char name[TL_CURVE_PROP_LEN], esc[TL_CURVE_PROP_LEN];
        if (!last || last == path + 9 || !last[1]) {
            mcp_fail(c, "%s: modifier:<name>.<property in Blender's name>, such as modifier:Subdivision.levels: nothing changed", at);
            return false;
        }
        snprintf(name, sizeof name, "%.*s", (int)(last - path - 9), path + 9);
        animprop_escape_name(name, esc, sizeof esc);
        if ((size_t)snprintf(out->prop, sizeof out->prop, "modifiers[\"%.100s\"].%.60s", esc, last + 1) >= sizeof out->prop) {
            mcp_fail(c, "%s: the path is too long: nothing changed", at);
            return false;
        }
    } else {
        snprintf(out->prop, sizeof out->prop, "%s", path);
    }
    if (!chan_lookup(s, out)) {
        mcp_fail(c, "%s: \"%.150s\" names no property a driver can %s on %.63s%s%s. Paths: " PATH_HELP " (an element of a vector "
                    "ends in [0], [1]...; the modifier names are in get_object): nothing changed",
                 at, path, is_var ? "read" : "write",
                 out->object >= 0 ? s->objects[out->object].name : "the scene", out->bone[0] ? ", bone " : "", out->bone);
        return false;
    }
    return true;
}

// The path of a stored channel as the tools take it.
static void chan_path(Scene* s, int obj, const char* bone, int channel, const char* prop, char* out, size_t cap) {
    static const char* const names[CH_PROP] = { "location.x", "location.y", "location.z", "rotation.x", "rotation.y",
                                                "rotation.z", "scale.x", "scale.y", "scale.z" };
    if (channel >= 0 && channel < CH_PROP) {
        snprintf(out, cap, "%s", names[channel]);
        return;
    }
    if (channel == CH_ROT_W) {
        snprintf(out, cap, "rotation.w");
        return;
    }
    char* end = NULL;
    if (!strncmp(prop, "con", 3) && isdigit((unsigned char)prop[3])) {
        long k = strtol(prop + 3, &end, 10);
        const BoneConstraint* con = stack_at(s, obj, bone, (int)k);
        if (con) {
            const char* field = !*end ? "influence" : !strcmp(end, ".pole") ? "pole_angle" : end + 1;
            snprintf(out, cap, "constraint:%s.%s", con->name, field);
            return;
        }
    }
    if (!strncmp(prop, "rotation_euler[", 15) && prop[15] >= '0' && prop[15] <= '2') {
        snprintf(out, cap, "rotation_euler.%c", "xyz"[prop[15] - '0']);
        return;
    }
    // modifiers["Array"].count -> modifier:Array.count (a name with quotes keeps Blender's path)
    if (!bone[0] && !strncmp(prop, "modifiers[\"", 11)) {
        const char* close = strstr(prop + 11, "\"].");
        if (close && !memchr(prop + 11, '\\', (size_t)(close - prop - 11)) && !strchr(close + 3, '.')) {
            snprintf(out, cap, "modifier:%.*s.%s", (int)(close - prop - 11), prop + 11, close + 3);
            return;
        }
    }
    char key[TL_SHAPEKEY_NAME_LEN];
    if (!bone[0] && shapekey_parse_value_path(prop, key, sizeof key)) snprintf(out, cap, "shape_key:%s", key);
    else if (obj >= 0 && rig_prop_find(s, obj, bone, prop) >= 0) snprintf(out, cap, "prop:%s", prop);
    else snprintf(out, cap, "%s", prop);
}

// --- Reading ---------------------------------------------------------------------------------------------------------------

static void write_owner(JsonWriter* w, const Scene* s, int obj, const char* bone) {
    if (obj == TL_OWNER_SCENE) jw_kbool(w, "scene", true);
    else if (obj >= 0 && obj < s->object_count) jw_kstr(w, "object", s->objects[obj].name);
    if (bone[0]) jw_kstr(w, "bone", bone);
}

static void write_num(JsonWriter* w, const char* key, double v) {
    jw_key(w, key);
    mcp_jw_num(w, v);
}

static void write_driver(JsonWriter* w, Scene* s, int d) {
    const Driver* r = &s->rig.drivers[d];
    char path[TL_CURVE_PROP_LEN + 80];
    jw_obj_begin(w);
    write_owner(w, s, r->object, r->bone);
    chan_path(s, r->object, r->bone, r->channel, r->prop, path, sizeof path);
    jw_kstr(w, "path", path);
    if (r->channel == CH_PROP) jw_kstr(w, "data_path", r->prop);
    jw_kstr(w, "type", r->type >= 0 && r->type < DRIVER_TYPE_COUNT ? k_types[r->type] : "?");
    if (r->type == DRIVER_EXPR) jw_kstr(w, "expr", r->expr);
    jw_kbool(w, "enabled", r->enabled);
    jw_key(w, "vars");
    jw_arr_begin(w);
    for (int v = 0; v < r->var_count; v++) {
        const DriverVar* var = &r->vars[v];
        jw_obj_begin(w);
        jw_kstr(w, "name", var->name);
        jw_kstr(w, "type", var->type >= 0 && var->type < DVAR_TYPE_COUNT ? k_var_types[var->type] : "?");
        if (var->type == DVAR_SINGLE_PROP || var->type == DVAR_CONTEXT) {
            write_owner(w, s, var->t[0].object, var->t[0].bone);
            chan_path(s, var->t[0].object, var->t[0].bone, var->t[0].channel, var->t[0].prop, path, sizeof path);
            jw_kstr(w, "path", path);
        } else if (var->type == DVAR_TRANSFORM) {
            write_owner(w, s, var->t[0].object, var->t[0].bone);
            if (var->t[0].transform >= 0 && var->t[0].transform < DT_COUNT) jw_kstr(w, "transform", k_transforms[var->t[0].transform]);
            if (var->t[0].space >= 0 && var->t[0].space < DSPACE_COUNT) jw_kstr(w, "space", k_spaces[var->t[0].space]);
            if (var->rot_mode > 0 && var->rot_mode < DROT_COUNT) jw_kstr(w, "rot_mode", k_rot_modes[var->rot_mode]);
        } else {
            jw_key(w, "targets");
            jw_arr_begin(w);
            for (int t = 0; t < 2; t++) {
                jw_obj_begin(w);
                write_owner(w, s, var->t[t].object, var->t[t].bone);
                if (var->type == DVAR_DISTANCE && var->t[t].space >= 0 && var->t[t].space < DSPACE_COUNT)
                    jw_kstr(w, "space", k_spaces[var->t[t].space]);
                jw_obj_end(w);
            }
            jw_arr_end(w);
        }
        write_num(w, "value", rig_driver_var_value(s, d, v));
        jw_obj_end(w);
    }
    jw_arr_end(w);
    float value = 0.0f;
    write_num(w, "input", rig_driver_last_value(s, d));
    if (rig_driver_out(s, d, &value)) write_num(w, "value", value);
    // what only imported files have: kept as it is by these tools
    if (r->use_curve && r->curve.count) jw_kint(w, "curve_keys", r->curve.count);
    if (r->gen_order || r->fmod_count) jw_kbool(w, "curve_modifiers", true);
    const char* err = rig_driver_error(s, d);
    if (err) jw_kstr(w, "error", err);
    jw_obj_end(w);
}

int mcp_t_get_drivers(McpCall* c) {
    Scene* s = c->host->scene;
    int obj = -1;
    const char* bone = mcp_arg_str(c, "bone", "");
    if (mcp_arg(c, "object") && mcp_need_object(c, "object", &obj)) return MCP_DONE;
    bool scene = mcp_arg_bool(c, "scene", false);
    double start = mcp_arg_num(c, "start", 0), count = mcp_arg_num(c, "count", DRV_PAGE);
    if (!(start >= 0 && start <= 1e9 && count >= 1 && count <= DRV_PAGE_MAX))
        return mcp_fail(c, "\"start\" is from 0 and \"count\" from 1 to %d", DRV_PAGE_MAX);
    mcp_scene_refresh(s);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_key(&w, "drivers");
    jw_arr_begin(&w);
    int total = 0;
    for (int d = 0; d < s->rig.driver_count; d++) {
        const Driver* r = &s->rig.drivers[d];
        if ((scene && r->object != TL_OWNER_SCENE) || (obj >= 0 && r->object != obj) || (bone[0] && strcmp(r->bone, bone) != 0)) continue;
        if (total >= (int)start && total < (int)start + (int)count) write_driver(&w, s, d);
        total++;
    }
    jw_arr_end(&w);
    jw_kint(&w, "total", total);
    jw_key(&w, "next");
    if ((int)start + (int)count < total) jw_int(&w, (int)start + (int)count);
    else jw_null(&w);
    if (rig_cycle_count(s)) jw_kstr(&w, "dependency_cycles", rig_cycle_text(s));
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- Checking an entry ----------------------------------------------------------------------------------------------------

static int pick(const JsonValue* v, const char* const* names, int n) {
    for (int i = 0; v && v->type == JSON_STRING && i < n; i++)
        if (!strcmp(v->str, names[i])) return i;
    return -1;
}

static bool known_keys(McpCall* c, const JsonValue* entry, const char* const* keys, int n, const char* at) {
    for (uint32_t i = 0; i < entry->count; i++) {
        bool ok = false;
        for (int k = 0; k < n; k++) ok = ok || !strcmp(entry->members[i].key, keys[k]);
        if (ok) continue;
        char list[300] = "";
        size_t len = 0;
        for (int k = 0; k < n && len + 32 < sizeof list; k++)
            len += (size_t)snprintf(list + len, sizeof list - len, "%s%s", k ? ", " : "", keys[k]);
        mcp_fail(c, "%s has an unknown field \"%.40s\" (fields: %s): nothing changed", at, entry->members[i].key, list);
        return false;
    }
    return true;
}

static bool var_name_ok(McpCall* c, const char* name, const char* at) {
    static const char* const reserved[] = { "frame", "pi", "True", "False", "self", "and", "or", "not", "if", "else", "min", "max",
                                            "abs", "fabs", "floor", "ceil", "trunc", "round", "int", "sqrt", "pow", "exp", "log",
                                            "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "radians", "degrees", "fmod",
                                            "sign", "clamp", "lerp", "smoothstep" };
    size_t len = strlen(name);
    bool ok = len > 0 && len < TL_DRIVER_VAR_LEN && (isalpha((unsigned char)name[0]) || name[0] == '_');
    for (size_t i = 1; ok && i < len; i++) ok = isalnum((unsigned char)name[i]) || name[i] == '_';
    for (size_t i = 0; ok && i < sizeof reserved / sizeof reserved[0]; i++) ok = strcmp(name, reserved[i]) != 0;
    if (!ok)
        mcp_fail(c, "%s.name \"%.63s\" is not a variable name: letters, digits and _ (not first a digit), and not a reserved word "
                    "of the expressions (frame, pi, min, max, clamp...): nothing changed", at, name);
    return ok;
}

// A target of a transform, rot_diff or distance variable: object (default the driver's) and bone.
static bool var_target(McpCall* c, const JsonValue* v, int def_obj, DriverTarget* t, const char* at) {
    Scene* s = c->host->scene;
    const JsonValue* ov = json_get(v, "object");
    const JsonValue* bv = json_get(v, "bone");
    t->object = ov ? (ov->type == JSON_STRING ? mcp_find_object(s, ov->str) : -1) : def_obj;
    if (t->object < 0) {
        mcp_fail(c, "%s needs \"object\": the name of an object (list_objects has them): nothing changed", at);
        return false;
    }
    const char* bone = bv && bv->type == JSON_STRING ? bv->str : bv ? "?" : "";
    t->bone[0] = 0;
    if (bone[0]) {
        const Armature* a = s->objects[t->object].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[t->object]) : NULL;
        if (!a || armature_find_bone(a, bone) < 0) {
            mcp_fail(c, "%s.bone: \"%.63s\" is not a bone of %.63s (get_bones has the names): nothing changed", at, bone,
                     s->objects[t->object].name);
            return false;
        }
        snprintf(t->bone, sizeof t->bone, "%s", bone);
    }
    const JsonValue* sv = json_get(v, "space");
    if (sv) {
        t->space = pick(sv, k_spaces, DSPACE_COUNT);
        if (t->space < 0) {
            mcp_fail(c, "%s.space is world, transform (the channels as posed, before constraints), local (after constraints, from "
                        "the parent or rest) or pose: nothing changed", at);
            return false;
        }
    }
    return true;
}

static bool var_parse(McpCall* c, const JsonValue* v, const Chan* driven, int index, DriverVar* out, const char* at) {
    memset(out, 0, sizeof *out);
    for (int t = 0; t < 2; t++) {
        out->t[t].object = -1;
        out->t[t].channel = CH_LOC_X;
        out->t[t].space = DSPACE_WORLD;
    }
    if (v->type != JSON_OBJECT) {
        mcp_fail(c, "%s must be {name, type, object, bone, path | transform, space | targets}: nothing changed", at);
        return false;
    }
    const JsonValue* tv = json_get(v, "type");
    int type = tv ? pick(tv, k_var_types, DVAR_CONTEXT) : DVAR_SINGLE_PROP;
    if (type < 0) {
        mcp_fail(c, "%s.type is single_prop (default: any property, by path), transform, rot_diff or distance: nothing changed", at);
        return false;
    }
    out->type = type;
    static const char* const single[] = { "name", "type", "object", "bone", "path", "scene" };
    static const char* const trans[] = { "name", "type", "object", "bone", "transform", "space", "rot_mode" };
    static const char* const two[] = { "name", "type", "targets" };
    if (!known_keys(c, v, type == DVAR_SINGLE_PROP ? single : type == DVAR_TRANSFORM ? trans : two,
                    type == DVAR_SINGLE_PROP ? 6 : type == DVAR_TRANSFORM ? 7 : 3, at))
        return false;
    char name[TL_DRIVER_VAR_LEN + 8];
    const JsonValue* nv = json_get(v, "name");
    if (index) snprintf(name, sizeof name, "var_%03d", index);
    else snprintf(name, sizeof name, "var");
    const char* given = nv ? (nv->type == JSON_STRING ? nv->str : "") : name;
    if (!var_name_ok(c, given, at)) return false;
    snprintf(out->name, sizeof out->name, "%s", given);
    if (type == DVAR_SINGLE_PROP) {
        Chan src;
        if (!chan_parse(c, v, driven->object, driven->bone, true, at, &src)) return false;
        DriverTarget* t = &out->t[0];
        t->object = src.object;
        snprintf(t->bone, sizeof t->bone, "%s", src.bone);
        t->channel = src.channel;
        snprintf(t->prop, sizeof t->prop, "%s", src.prop);
        if (src.object == TL_OWNER_SCENE) out->type = DVAR_SINGLE_PROP;
        if (chan_same_value(&src, driven)) {
            mcp_fail(c, "%s reads the very property the driver writes (a driver reading itself is a dependency cycle): read another "
                        "property: nothing changed", at);
            return false;
        }
        return true;
    }
    if (type == DVAR_TRANSFORM) {
        if (!var_target(c, v, driven->object, &out->t[0], at)) return false;
        out->t[0].transform = pick(json_get(v, "transform"), k_transforms, DT_COUNT);
        if (out->t[0].transform < 0) {
            mcp_fail(c, "%s.transform is location.x|y|z, rotation.x|y|z|w, scale.x|y|z or scale.avg: nothing changed", at);
            return false;
        }
        const JsonValue* rv = json_get(v, "rot_mode");
        out->rot_mode = rv ? pick(rv, k_rot_modes, DROT_COUNT) : DROT_EULER;
        if (out->rot_mode < 0) {
            mcp_fail(c, "%s.rot_mode is auto, quaternion, swing_twist_x|y|z or an Euler order (xyz...): nothing changed", at);
            return false;
        }
        // the channels as posed have no node in the graph: a driver reading the one it writes is caught here
        int ch = out->t[0].transform <= DT_LOC_Z ? CH_LOC_X + out->t[0].transform
                 : out->t[0].transform >= DT_SCALE_X && out->t[0].transform <= DT_SCALE_Z ? CH_SCALE_X + out->t[0].transform - DT_SCALE_X
                 : -1;
        bool turns = out->t[0].transform >= DT_ROT_X && out->t[0].transform <= DT_ROT_W &&
                     ((driven->channel >= CH_ROT_X && driven->channel <= CH_ROT_Z) || driven->channel == CH_ROT_W);
        if (out->t[0].space == DSPACE_TRANSFORM && out->t[0].object == driven->object && !strcmp(out->t[0].bone, driven->bone) &&
            (ch == driven->channel || turns)) {
            mcp_fail(c, "%s reads the very channel the driver writes (a driver reading itself is a dependency cycle): read another "
                        "bone or channel: nothing changed", at);
            return false;
        }
        return true;
    }
    const JsonValue* tl = json_get(v, "targets");
    if (!tl || tl->type != JSON_ARRAY || tl->count != 2) {
        mcp_fail(c, "%s.targets is a list of two {object, bone?}: nothing changed", at);
        return false;
    }
    for (int t = 0; t < 2; t++) {
        char where[120];
        snprintf(where, sizeof where, "%s.targets[%d]", at, t);
        static const char* const keys[] = { "object", "bone", "space" };
        if (tl->items[t].type != JSON_OBJECT) {
            mcp_fail(c, "%s must be {object, bone?}: nothing changed", where);
            return false;
        }
        if (!known_keys(c, &tl->items[t], keys, 3, where) || !var_target(c, &tl->items[t], driven->object, &out->t[t], where))
            return false;
    }
    return true;
}

// The fields of an add or set entry over d (a new driver's defaults, or the driver as it is). False after mcp_fail.
static bool driver_fields(McpCall* c, const JsonValue* entry, const Chan* ch, bool adding, Driver* d, const char* at) {
    static const char* const keys[] = { "object", "bone", "path", "scene", "expr", "type", "vars", "enabled" };
    if (!known_keys(c, entry, keys, 8, at)) return false;
    const JsonValue* ev = json_get(entry, "expr");
    const JsonValue* tv = json_get(entry, "type");
    const JsonValue* vv = json_get(entry, "vars");
    const JsonValue* nv = json_get(entry, "enabled");
    if (adding) d->type = ev ? DRIVER_EXPR : DRIVER_SUM;
    else if (ev && !tv) d->type = DRIVER_EXPR;
    if (tv) {
        d->type = pick(tv, k_types, DRIVER_TYPE_COUNT);
        if (d->type < 0) {
            mcp_fail(c, "%s.type is expr, average, sum, min or max: nothing changed", at);
            return false;
        }
    }
    if (ev) {
        if (ev->type != JSON_STRING || !ev->str[0] || strlen(ev->str) >= TL_DRIVER_EXPR_LEN || d->type != DRIVER_EXPR) {
            mcp_fail(c, "%s.expr is a text of 1 to %d bytes, for type expr (the default when expr is given): nothing changed", at,
                     TL_DRIVER_EXPR_LEN - 1);
            return false;
        }
        if (strstr(ev->str, "self")) {
            mcp_fail(c, "%s.expr: \"self\" is not offered here: read the property with a variable (path): nothing changed", at);
            return false;
        }
        snprintf(d->expr, sizeof d->expr, "%s", ev->str);
    }
    if (nv) {
        if (nv->type != JSON_TRUE && nv->type != JSON_FALSE) {
            mcp_fail(c, "%s.enabled is true or false: nothing changed", at);
            return false;
        }
        d->enabled = nv->type == JSON_TRUE;
    }
    if (vv) {
        if (vv->type != JSON_ARRAY || vv->count > TL_DRIVER_VARS) {
            mcp_fail(c, "%s.vars is a list of at most %d variables: nothing changed", at, TL_DRIVER_VARS);
            return false;
        }
        memset(d->vars, 0, sizeof d->vars);
        d->var_count = 0;
        d->use_self = false;
        for (uint32_t i = 0; i < vv->count; i++) {
            char where[80];
            snprintf(where, sizeof where, "%s.vars[%u]", at, i);
            if (!var_parse(c, &vv->items[i], ch, (int)i, &d->vars[i], where)) return false;
            for (uint32_t k = 0; k < i; k++)
                if (!strcmp(d->vars[k].name, d->vars[i].name)) {
                    mcp_fail(c, "%s repeats the name \"%s\": each variable has its own: nothing changed", where, d->vars[i].name);
                    return false;
                }
            d->var_count++;
        }
    }
    if (d->type != DRIVER_EXPR && !d->var_count) {
        mcp_fail(c, "%s: a %s driver needs \"vars\" (or give \"expr\", which may use only frame): nothing changed", at,
                 k_types[d->type]);
        return false;
    }
    if (d->type == DRIVER_EXPR && (adding || ev || vv || tv)) {
        if (adding && !ev) {
            mcp_fail(c, "%s: type expr needs \"expr\": nothing changed", at);
            return false;
        }
        const char* names[TL_DRIVER_VARS];
        for (int v = 0; v < d->var_count; v++) names[v] = d->vars[v].name;
        DriverExpr code;
        char err[160] = "";
        if (!d->use_self && !driver_expr_compile(d->expr, names, d->var_count, &code, err, sizeof err)) {
            mcp_fail(c, "%s.expr \"%.120s\": %s. Names it may use: the variables of vars and frame; angles are in radians "
                        "(radians(), degrees(), clamp(), a if cond else b): nothing changed", at, d->expr, err);
            return false;
        }
    }
    return true;
}

// --- The call ------------------------------------------------------------------------------------------------------------

enum { PLAN_REMOVE = 0, PLAN_SET, PLAN_ADD };

typedef struct Plan {
    int op;
    Chan ch;
    Driver* d;     // add and set: the driver's fields (no curve of its own)
    // the value before, to put back when the call is refused
    float old, old_quat[4];
    bool has_old;
} Plan;

static void plans_free(Plan* p, int n) {
    for (int i = 0; p && i < n; i++) free(p[i].d);
    free(p);
}

static int find_driver(const Scene* s, const Chan* ch) { return rig_driver_find(s, ch->object, ch->bone, ch->channel, ch->prop); }

// Every entry checked, nothing written. NULL after mcp_fail.
static Plan* drivers_check(McpCall* c, int def_obj, int* count) {
    Scene* s = c->host->scene;
    static const char* const lists[3] = { "remove", "set", "add" };
    const JsonValue* v[3];
    int total = 0;
    for (int op = 0; op < 3; op++) {
        v[op] = mcp_arg(c, lists[op]);
        if (v[op] && (v[op]->type != JSON_ARRAY || v[op]->count > DRV_MAX_ENTRIES)) {
            mcp_fail(c, "\"%s\" is a list of at most %d entries {object, bone, path...}: nothing changed", lists[op], DRV_MAX_ENTRIES);
            return NULL;
        }
        total += v[op] ? (int)v[op]->count : 0;
    }
    if (!total) {
        mcp_fail(c, "give add, set or remove (get_drivers reads the drivers)");
        return NULL;
    }
    Plan* plan = calloc((size_t)total, sizeof *plan);
    if (!plan) {
        mcp_fail(c, "out of memory: nothing changed");
        return NULL;
    }
    int n = 0;
    bool ok = true;
    for (int op = 0; ok && op < 3; op++) {
        for (uint32_t i = 0; ok && v[op] && i < v[op]->count; i++) {
            const JsonValue* entry = &v[op]->items[i];
            Plan* p = &plan[n];
            p->op = op;
            char at[32];
            snprintf(at, sizeof at, "%s[%u]", lists[op], i);
            if (entry->type != JSON_OBJECT) {
                mcp_fail(c, "%s must be {object, bone?, path...}: nothing changed", at);
                ok = false;
                break;
            }
            if (!(ok = chan_parse(c, entry, def_obj, NULL, false, at, &p->ch))) break;
            n++;
            int there = find_driver(s, &p->ch);
            bool removed = false;
            for (int k = 0; k < n - 1; k++) {
                if (!chan_same_value(&plan[k].ch, &p->ch)) continue;
                if (plan[k].op == PLAN_REMOVE && op == PLAN_ADD) {
                    removed = true;
                    continue;
                }
                mcp_fail(c, "%s names a property twice in this call (only remove and then add may repeat one): nothing changed", at);
                ok = false;
            }
            if (!ok) break;
            if (op != PLAN_ADD && there < 0) {
                mcp_fail(c, "%s: there is no driver on this property (get_drivers lists them; add makes one): nothing changed", at);
                ok = false;
            } else if (op == PLAN_ADD && there >= 0 && !removed) {
                mcp_fail(c, "%s: this property already has a driver: change it with set (or remove it in this call): nothing changed",
                         at);
                ok = false;
            }
            if (!ok) break;
            if (op == PLAN_REMOVE) {
                static const char* const keys[] = { "object", "bone", "path", "scene" };
                ok = known_keys(c, entry, keys, 4, at);
                continue;
            }
            p->d = calloc(1, sizeof *p->d);
            if (!p->d) {
                mcp_fail(c, "out of memory: nothing changed");
                ok = false;
                break;
            }
            if (op == PLAN_SET) {
                *p->d = s->rig.drivers[there];
                memset(&p->d->curve, 0, sizeof p->d->curve);
            } else {
                p->d->enabled = true;
                snprintf(p->d->expr, sizeof p->d->expr, "var");
            }
            ok = driver_fields(c, entry, &p->ch, op == PLAN_ADD, p->d, at);
        }
    }
    if (ok) {
        *count = n;
        return plan;
    }
    plans_free(plan, n);
    return NULL;
}

static bool drivers_write(Scene* s, Plan* plan, int n) {
    for (int i = 0; i < n; i++) {
        Plan* p = &plan[i];
        if (p->op == PLAN_REMOVE) {
            rig_driver_remove(s, find_driver(s, &p->ch));
            continue;
        }
        int d = p->op == PLAN_ADD ? rig_driver_add(s, p->ch.object, p->ch.bone, p->ch.channel, p->ch.prop) : find_driver(s, &p->ch);
        if (d < 0) return false;
        Driver* r = &s->rig.drivers[d];
        r->type = p->d->type;
        memcpy(r->expr, p->d->expr, sizeof r->expr);
        memcpy(r->vars, p->d->vars, sizeof r->vars);
        r->var_count = p->d->var_count;
        r->enabled = p->d->enabled;
        r->use_self = p->d->use_self;
        rig_touch(s);
    }
    return true;
}

static void evaluate(Scene* s) {
    rig_touch(s);
    scene_update_world(s);
    mcp_scene_refresh(s);
}

int mcp_t_drivers(McpCall* c) {
    Scene* s = c->host->scene;
    int def_obj = -1;
    if (mcp_arg(c, "object") && mcp_need_object(c, "object", &def_obj)) return MCP_DONE;
    scene_update_world(s);
    int n = 0;
    Plan* plan = drivers_check(c, def_obj, &n);
    if (!plan) return MCP_DONE;
    int cycles = rig_cycle_count(s);
    for (int i = 0; i < n; i++) {
        Chan now = plan[i].ch;
        if (!chan_lookup(s, &now)) continue;
        plan[i].old = now.f ? *now.f : animprop_get(&now.ref);
        if (!now.f && now.ref.store == APS_BONE_EULER) memcpy(plan[i].old_quat, ((Bone*)now.ref.ptr)->quat, sizeof plan[i].old_quat);
        plan[i].has_old = true;
    }
    RigData before;
    if (!rig_data_copy(&before, &s->rig)) {
        plans_free(plan, n);
        return mcp_fail(c, "out of memory: nothing changed");
    }
    bool ok = drivers_write(s, plan, n);
    if (ok) evaluate(s);
    if (!ok || rig_cycle_count(s) > cycles) {
        char why[300] = "";
        if (ok) snprintf(why, sizeof why, "%s", rig_cycle_text(s));
        uint32_t revision = s->rig.revision;
        rig_data_free(&s->rig);
        s->rig = before;
        s->rig.revision = revision;
        rig_touch(s);
        // what the refused drivers wrote goes back (the drivers that stay compute theirs again)
        for (int i = 0; i < n; i++) {
            Chan now = plan[i].ch;
            if (!plan[i].has_old || !chan_lookup(s, &now)) continue;
            if (now.f) *now.f = plan[i].old;
            else if (now.ref.store == APS_BONE_EULER) memcpy(((Bone*)now.ref.ptr)->quat, plan[i].old_quat, sizeof plan[i].old_quat);
            else animprop_set(s, &now.ref, plan[i].old);
        }
        animprop_flush(s);
        rig_mark_dirty(s);
        evaluate(s);
        plans_free(plan, n);
        if (ok)
            return mcp_fail(c, "this would make a dependency cycle (%s): a variable reads something that depends on the property the "
                               "driver writes. Read a control outside that chain (a custom property or a bone with no parent in it): "
                               "nothing changed", why);
        return mcp_fail(c, "the drivers could not be written (no memory): nothing changed");
    }
    rig_data_free(&before);
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "drivers %d", n);

    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_key(&w, "written");
    jw_arr_begin(&w);
    int removed = 0, animated = 0;
    for (int i = 0; i < n; i++) {
        if (plan[i].op == PLAN_REMOVE) {
            removed++;
            continue;
        }
        int d = find_driver(s, &plan[i].ch);
        if (d >= 0) write_driver(&w, s, d);
        const Chan* ch = &plan[i].ch;
        for (int l = 0; ch->object >= 0 && l < s->layer_count && l < TL_MAX_ANIM_LAYERS; l++) {
            const Action* a = scene_action_c(s, s->objects[ch->object].layer_action[l]);
            if (a && action_find_curve_c(a, ch->bone, ch->channel, ch->prop)) {
                animated++;
                break;
            }
        }
    }
    jw_arr_end(&w);
    jw_kint(&w, "removed", removed);
    jw_kint(&w, "total", s->rig.driver_count);
    if (animated) {
        jw_key(&w, "warnings");
        jw_arr_begin(&w);
        jw_str(&w, "a driven property also has keys: the driver wins over them");
        jw_arr_end(&w);
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    plans_free(plan, n);
    return MCP_DONE;
}
