// MCP tools, F7: the rig tools (mcp_tool_util.h, mcp_rig.h). F7a: create_bones and get_bones; F7b: bind_mesh;
// F7c: set_pose; F7d: set_weights and get_weights.
#include "mcp_tool_util.h"

#include "action.h"
#include "anim.h"
#include "armature.h"
#include "armature_mirror.h"
#include "mcp_anim.h"
#include "mcp_bone_shapes.h"
#include "mcp_constraints.h"
#include "mcp_drivers.h"
#include "mcp_mesh.h"
#include "mcp_props.h"
#include "mcp_rig.h"
#include "mesh_undo.h"
#include "mode_ops.h"
#include "platform.h"
#include "rig.h"
#include "scene.h"
#include "skin_layers.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S_OBJ "{\"type\":\"object\",\"properties\":{"
#define REQ(list) "},\"required\":[" list "]}"
#define P_STR(n, d) "\"" n "\":{\"type\":\"string\",\"description\":\"" d "\"}"
#define P_NUM(n, d) "\"" n "\":{\"type\":\"number\",\"description\":\"" d "\"}"
#define P_BOOL(n, d) "\"" n "\":{\"type\":\"boolean\",\"description\":\"" d "\"}"
#define P_ANY(n, d) "\"" n "\":{\"description\":\"" d "\"}"
#define P_SPACE P_STR("space", "armature (default): head and tail in the armature object's own space; world: in the scene's. roll is always about the bone, in the armature")

#define BONE_PAGE 500

// "space": *world set. False after mcp_fail.
static bool arg_space(McpCall* c, bool* world) {
    const JsonValue* v = mcp_arg(c, "space");
    *world = false;
    if (!v) return true;
    if (v->type == JSON_STRING && (strcmp(v->str, "armature") == 0 || strcmp(v->str, "local") == 0)) return true;
    if (v->type == JSON_STRING && strcmp(v->str, "world") == 0) {
        *world = true;
        return true;
    }
    mcp_fail(c, "\"space\" is armature or world");
    return false;
}

// "remove": a name or a list of names (into c->args; the caller frees the array). False after mcp_fail.
static bool arg_remove(McpCall* c, const char*** out, int* n) {
    *out = NULL;
    *n = 0;
    const JsonValue* v = mcp_arg(c, "remove");
    if (!v) return true;
    size_t count = v->type == JSON_STRING ? 1 : v->type == JSON_ARRAY ? v->count : MCP_RIG_MAX_BONES + 1;
    if (count > MCP_RIG_MAX_BONES) {
        mcp_fail(c, "\"remove\" is a list of at most %d bone names", MCP_RIG_MAX_BONES);
        return false;
    }
    if (!count) return true;
    const char** names = malloc(sizeof *names * count);
    if (!names) {
        mcp_fail(c, "out of memory");
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        const JsonValue* x = v->type == JSON_STRING ? v : &v->items[i];
        if (x->type != JSON_STRING) {
            free(names);
            mcp_fail(c, "remove[%zu] must be a bone name", i);
            return false;
        }
        names[i] = x->str;
    }
    *out = names;
    *n = (int)count;
    return true;
}

static const char* parent_name(const Armature* a, const Bone* b) {
    return b->parent >= 0 && b->parent < a->bone_count ? a->bones[b->parent].name : "";
}

// --- create_bones' extras: roll_to and collection per bone, collections, symmetrize ----------------------------------

// What symmetrize made or updated (names, malloc'd by bone_extras_apply).
typedef struct Mirrored {
    char (*names)[TL_BONE_NAME_LEN];
    int count;
} Mirrored;

static int collection_find(const Armature* a, const char* name) {
    for (int i = 0; i < a->collection_count; i++)
        if (strcmp(a->collections[i].name, name) == 0) return i;
    return -1;
}

static int collection_get(McpCall* c, Armature* a, const char* name) {
    int i = collection_find(a, name);
    if (i >= 0) return i;
    i = armature_collection_add(a, name);
    if (i < 0) mcp_fail(c, "no room for the bone collection \"%.63s\": an armature has at most %d", name, TL_MAX_BONE_COLLECTIONS);
    return i;
}

static bool collection_name_ok(const char* name) { return name && name[0] && strlen(name) < TL_BONE_NAME_LEN; }

// The shapes of the extras, before anything else. *dir: symmetrize's direction (+1, -1), 0 none. False after mcp_fail.
static bool bone_extras_read(McpCall* c, int* dir) {
    *dir = 0;
    const JsonValue* sv = mcp_arg(c, "symmetrize");
    if (sv) {
        if (sv->type == JSON_STRING && (strcmp(sv->str, "+x") == 0 || strcmp(sv->str, "+X") == 0)) *dir = 1;
        else if (sv->type == JSON_STRING && (strcmp(sv->str, "-x") == 0 || strcmp(sv->str, "-X") == 0)) *dir = -1;
        else {
            mcp_fail(c, "\"symmetrize\" is \"+x\" (the bones on +X are copied to -X) or \"-x\" (the other way)");
            return false;
        }
    }
    const JsonValue* bv = mcp_arg(c, "bones");
    for (uint32_t i = 0; bv && bv->type == JSON_ARRAY && i < bv->count; i++) {
        const JsonValue* to = json_get(&bv->items[i], "roll_to");
        if (to) {
            bool ok = to->type == JSON_ARRAY && to->count == 3;
            double len = 0.0;
            for (int k = 0; ok && k < 3; k++) {
                ok = to->items[k].type == JSON_NUMBER && fabs(to->items[k].num) <= 1e7;
                if (ok) len += to->items[k].num * to->items[k].num;
            }
            if (!ok || !(len > 1e-12)) {
                mcp_fail(c, "bones[%u].roll_to is a direction [x, y, z] (not zero) that the bone's Z axis turns toward", i);
                return false;
            }
            if (json_get(&bv->items[i], "roll")) {
                mcp_fail(c, "bones[%u]: give roll (degrees) or roll_to (a direction), not both", i);
                return false;
            }
        }
        const JsonValue* col = json_get(&bv->items[i], "collection");
        if (col && col->type != JSON_NULL) {
            bool list = col->type == JSON_ARRAY;
            uint32_t n = list ? col->count : 1;
            bool ok = n <= TL_MAX_BONE_COLLECTIONS;
            for (uint32_t k = 0; ok && k < n; k++) {
                const JsonValue* x = list ? &col->items[k] : col;
                ok = x->type == JSON_STRING && (collection_name_ok(x->str) || (!list && !x->str[0]));
            }
            if (!ok) {
                mcp_fail(c, "bones[%u].collection is a bone collection name or a list of names (\"\", null or []: in none)", i);
                return false;
            }
        }
    }
    const JsonValue* cv = mcp_arg(c, "collections");
    if (!cv) return true;
    if (cv->type != JSON_OBJECT) {
        mcp_fail(c, "\"collections\" is an object by collection name: {\"FK\": {visible: false}, \"old\": {remove: true}}");
        return false;
    }
    for (uint32_t i = 0; i < cv->count; i++) {
        const char* name = cv->members[i].key;
        const JsonValue* o = &cv->members[i].value;
        if (!collection_name_ok(name) || o->type != JSON_OBJECT) {
            mcp_fail(c, "collections.\"%.63s\" must be an object {visible, remove}, with a name of 1 to %d bytes", name,
                     TL_BONE_NAME_LEN - 1);
            return false;
        }
        for (uint32_t k = 0; k < o->count; k++) {
            const char* key = o->members[k].key;
            const JsonValue* x = &o->members[k].value;
            if (strcmp(key, "visible") != 0 && strcmp(key, "remove") != 0) {
                mcp_fail(c, "collections.\"%.63s\" has an unknown field \"%.40s\": the fields are visible and remove", name, key);
                return false;
            }
            if (x->type != JSON_TRUE && x->type != JSON_FALSE) {
                mcp_fail(c, "collections.\"%.63s\".%s is true or false", name, key);
                return false;
            }
        }
    }
    return true;
}

// Blender's Symmetrize of every bone with a side in its name, the direction's side the source of a pair. The person's
// selection comes back. False after mcp_fail.
static bool bone_symmetrize(McpCall* c, const Scene* s, Armature* a, int dir, Mirrored* out) {
    int old = a->bone_count, active = a->active;
    bool* kept = malloc(sizeof *kept * 3 * (size_t)(old ? old : 1));
    if (!kept) {
        mcp_fail(c, "out of memory: nothing changed");
        return false;
    }
    for (int i = 0; i < old; i++) {
        Bone* b = &a->bones[i];
        kept[3 * i] = b->select, kept[3 * i + 1] = b->select_head, kept[3 * i + 2] = b->select_tail;
        b->select = b->select_head = b->select_tail = true;
    }
    int made = armature_symmetrize_ex(s, a, dir);
    bool ok = made > 0 && a->bone_count <= MCP_RIG_MAX_BONES;
    if (!ok)
        mcp_fail(c, made > 0 ? "symmetrize would make more than the bones one armature takes: nothing changed"
                             : "symmetrize found no bone to mirror: it needs names with a side (.L/.R, _L/_R, Left/Right) such as "
                               "\"upper_arm.L\": nothing changed");
    if (ok) out->names = malloc(sizeof *out->names * (size_t)a->bone_count);
    for (int i = 0; ok && out->names && i < a->bone_count; i++)
        if (a->bones[i].select) snprintf(out->names[out->count++], TL_BONE_NAME_LEN, "%s", a->bones[i].name);
    for (int i = 0; i < a->bone_count; i++) {
        Bone* b = &a->bones[i];
        b->select = i < old && kept[3 * i];
        b->select_head = i < old && kept[3 * i + 1];
        b->select_tail = i < old && kept[3 * i + 2];
    }
    a->active = active;
    free(kept);
    return ok;
}

// After mcp_bones_apply, on the armature the caller can still put back: collection and roll_to per bone, collections,
// symmetrize. to_arm: world -> armature for "space": "world" (NULL: armature). False after mcp_fail.
static bool bone_extras_apply(McpCall* c, const Scene* s, Armature* a, const mat4* to_arm, int dir, Mirrored* mirrored) {
    const JsonValue* bv = mcp_arg(c, "bones");
    for (uint32_t i = 0; bv && bv->type == JSON_ARRAY && i < bv->count; i++) {
        int b = armature_find_bone(a, json_get_str(&bv->items[i], "name", ""));
        if (b < 0) continue;
        const JsonValue* col = json_get(&bv->items[i], "collection");
        if (col) {
            uint32_t bits = 0;
            bool list = col->type == JSON_ARRAY;
            uint32_t n = col->type == JSON_NULL ? 0 : list ? col->count : 1;
            for (uint32_t k = 0; k < n; k++) {
                const char* name = list ? col->items[k].str : col->str;
                if (!name[0]) continue;
                int at = collection_get(c, a, name);
                if (at < 0) return false;
                bits |= 1u << at;
            }
            a->bones[b].collections = bits;
        }
        const JsonValue* to = json_get(&bv->items[i], "roll_to");
        if (to) {
            Bone* x = &a->bones[b];
            vec3 z = v3((float)to->items[0].num, (float)to->items[1].num, (float)to->items[2].num);
            if (to_arm) z = v3_sub(mat4_mul_point(*to_arm, z), mat4_mul_point(*to_arm, v3(0, 0, 0)));
            vec3 axis = v3_sub(x->tail, x->head);
            float along = v3_len(axis) * v3_len(z);
            if (!(along > 0.0f) || fabsf(v3_dot(axis, z)) > 0.9999f * along) {
                mcp_fail(c, "bones[%u].roll_to points along the bone \"%s\", so it does not say where the Z axis goes: give a direction "
                            "across the bone (the front of the character is usually [0, -1, 0]): nothing changed", i, x->name);
                return false;
            }
            x->roll = bone_roll_from_z(x->head, x->tail, z);
        }
    }
    const JsonValue* cv = mcp_arg(c, "collections");
    for (uint32_t i = 0; cv && i < cv->count; i++) {
        const char* name = cv->members[i].key;
        const JsonValue* o = &cv->members[i].value;
        if (json_get_bool(o, "remove", false)) {
            int at = collection_find(a, name);
            if (at < 0) {
                mcp_fail(c, "the armature has no bone collection \"%.63s\" to remove (get_bones lists them): nothing changed", name);
                return false;
            }
            armature_collection_remove(a, at);
            continue;
        }
        int at = collection_get(c, a, name);
        if (at < 0) return false;
        const JsonValue* vis = json_get(o, "visible");
        if (vis) a->collections[at].visible = vis->type == JSON_TRUE;
    }
    a->revision++;
    armature_update(a);
    return !dir || bone_symmetrize(c, s, a, dir, mirrored);
}

static void write_created(McpCall* c, const Scene* s, int obj, const McpBoneIn* in, int n, int removed, const Mirrored* mirrored) {
    int ai = s->objects[obj].armature;
    const Armature* a = &s->armatures[ai];
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "armature", s->objects[obj].name);
    jw_kint(&w, "total", a->bone_count);
    if (removed) jw_kint(&w, "removed", removed);
    jw_key(&w, "bones");
    jw_arr_begin(&w);
    for (int e = 0; e < n; e++) {
        int i = armature_find_bone(a, in[e].name);
        if (i < 0) continue;
        jw_obj_begin(&w);
        jw_kstr(&w, "name", a->bones[i].name);
        jw_kint(&w, "index", i);
        jw_kstr(&w, "parent", parent_name(a, &a->bones[i]));
        jw_key(&w, "length");
        mcp_jw_num(&w, a->bones[i].length);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    if (mirrored->count) {
        jw_key(&w, "mirrored");
        jw_arr_begin(&w);
        for (int i = 0; i < mirrored->count; i++) jw_str(&w, mirrored->names[i]);
        jw_arr_end(&w);
    }
    // the meshes whose Armature modifier follows these bones (any object that shares the armature)
    jw_key(&w, "bound_meshes");
    jw_arr_begin(&w);
    for (int i = 0; i < s->object_count; i++) {
        int d = object_deform_armature(s, &s->objects[i]);
        if (d >= 0 && s->objects[d].armature == ai) jw_str(&w, s->objects[i].name);
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
}

static int t_create_bones(McpCall* c) {
    Scene* s = c->host->scene;
    const char* name = mcp_arg_str(c, "armature", NULL);
    if (!name || !name[0]) return mcp_fail(c, "\"armature\" is required: the armature object's name");
    int obj = mcp_find_object(s, name);
    bool make = obj < 0;
    if (make && !mcp_arg_bool(c, "create", false))
        return mcp_fail(c, "no object named \"%s\": pass \"create\":true to make this armature (list_objects has the names)", name);
    if (make && strlen(name) >= TL_NAME_LEN) return mcp_fail(c, "\"armature\": an object name has at most %d bytes", TL_NAME_LEN - 1);
    if (!make && (s->objects[obj].type != OBJ_ARMATURE || !object_armature_c(s, &s->objects[obj])))
        return mcp_fail(c, "\"%s\" is not an armature: name an armature object, or another name with \"create\":true",
                        s->objects[obj].name);
    vec3 location = v3(0, 0, 0);
    if (mcp_arg(c, "location")) {
        if (!make) return mcp_fail(c, "\"location\" only places a new armature: move \"%s\" with transform_objects", s->objects[obj].name);
        if (!mcp_arg_vec3(c, "location", &location) || !(fabsf(location.x) <= 1e7f) || !(fabsf(location.y) <= 1e7f) ||
            !(fabsf(location.z) <= 1e7f))
            return mcp_fail(c, "\"location\" is [x, y, z]");
    }
    bool world = false;
    if (!arg_space(c, &world)) return MCP_DONE;
    mat4 to_arm = mat4_identity();
    if (world) {
        if (make) to_arm = mat4_translate(v3(-location.x, -location.y, -location.z));
        else if (!mat4_inverse(object_matrix(&s->objects[obj]), &to_arm))
            return mcp_fail(c, "\"%s\" is flattened by its scale (0): give the bones in space armature", s->objects[obj].name);
    }
    const char** remove = NULL;
    int nremove = 0, n = 0;
    McpBoneIn* in = NULL;
    if (!arg_remove(c, &remove, &nremove)) return MCP_DONE;
    const JsonValue* bv = mcp_arg(c, "bones");
    bool has_bones = bv && !(bv->type == JSON_ARRAY && !bv->count);
    bool has_extras = mcp_arg(c, "symmetrize") || mcp_arg(c, "collections");
    if (!has_bones && (make || (!nremove && !has_extras))) {
        free(remove);
        return mcp_fail(c, "\"bones\" is required: a list of {name, head, tail, roll, parent, connected, deform}%s",
                        make ? "" : " (or \"remove\": bone names, \"symmetrize\" or \"collections\")");
    }
    if (has_bones && !mcp_arg_bones(c, "bones", world ? &to_arm : NULL, &in, &n)) {
        free(remove);
        return MCP_DONE;
    }
    int dir = 0;
    if (!bone_extras_read(c, &dir)) {
        free(in);
        free(remove);
        return MCP_DONE;
    }
    Mirrored mirrored = { NULL, 0 };
    // everything is checked, and a new armature is built, before the scene changes
    Armature built; // the new armature, or the copy that puts the old one back
    armature_init(&built);
    Armature* a = make ? &built : &s->armatures[s->objects[obj].armature];
    char msg[600] = "";
    bool ok = mcp_bones_validate(a, in, n, remove, nremove, msg, sizeof msg);
    if (!ok) {
        mcp_fail(c, "%s", msg);
    } else if (make) {
        ok = mcp_bones_apply(&built, in, n, remove, nremove);
        if (!ok) mcp_fail(c, "out of memory: nothing changed");
        if (ok) ok = bone_extras_apply(c, s, &built, world ? &to_arm : NULL, dir, &mirrored);
        obj = ok ? scene_add_armature(s, location) : -1;
        if (ok && obj < 0) {
            ok = false;
            mcp_fail(c, "out of memory: nothing changed");
        }
        if (ok) {
            Armature* slot = &s->armatures[s->objects[obj].armature];
            armature_free(slot); // the default bone goes with it
            armature_rig_free(&built);
            built.refcount = 1;
            built.active = 0;
            *slot = built; // moved
            armature_init(&built);
            armature_update(slot);
            scene_rename_object(s, obj, name);
        }
    } else {
        Armature before;
        ok = armature_copy(&before, a);
        if (!ok) {
            mcp_fail(c, "out of memory: nothing changed");
        } else {
            ok = mcp_bones_apply(a, in, n, remove, nremove);
            if (!ok) mcp_fail(c, "out of memory: nothing changed");
            if (ok) ok = bone_extras_apply(c, s, a, world ? &to_arm : NULL, dir, &mirrored);
            if (!ok) {
                armature_free(a);
                *a = before;
                armature_update(a);
            } else {
                armature_free(&before);
            }
        }
    }
    armature_free(&built);
    if (ok) {
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "create_bones %.60s", s->objects[obj].name);
        mcp_scene_refresh(s);
        write_created(c, s, obj, in, n, nremove, &mirrored);
    }
    free(mirrored.names);
    free(in);
    free(remove);
    return MCP_DONE;
}

// --- get_bones --------------------------------------------------------------------------------------------------------

static bool arg_count(McpCall* c, const char* name, long def, long lo, long hi, long* out) {
    const JsonValue* v = mcp_arg(c, name);
    *out = def;
    if (!v) return true;
    if (v->type != JSON_NUMBER || !(v->num >= (double)lo && v->num <= (double)hi) || v->num != floor(v->num)) {
        mcp_fail(c, "\"%s\" must be a whole number from %ld to %ld", name, lo, hi);
        return false;
    }
    *out = (long)v->num;
    return true;
}

static int t_get_bones(McpCall* c) {
    Scene* s = c->host->scene;
    int obj = -1;
    if (mcp_need_object(c, "armature", &obj)) return MCP_DONE;
    const Armature* a = s->objects[obj].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[obj]) : NULL;
    if (!a) return mcp_fail(c, "\"%s\" is not an armature", s->objects[obj].name);
    long start = 0, count = BONE_PAGE;
    bool world = false;
    if (!arg_count(c, "start", 0, 0, 1000000000L, &start) || !arg_count(c, "count", BONE_PAGE, 1, MCP_RIG_MAX_BONES, &count) ||
        !arg_space(c, &world))
        return MCP_DONE;
    mat4 xf = world ? object_matrix(&s->objects[obj]) : mat4_identity();
    long end = start + count < a->bone_count ? start + count : a->bone_count;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "armature", s->objects[obj].name);
    jw_kstr(&w, "space", world ? "world" : "armature");
    jw_kint(&w, "total", a->bone_count);
    if (a->collection_count) {
        jw_key(&w, "collections");
        jw_arr_begin(&w);
        for (int k = 0; k < a->collection_count; k++) {
            jw_obj_begin(&w);
            jw_kstr(&w, "name", a->collections[k].name);
            jw_kbool(&w, "visible", a->collections[k].visible);
            jw_obj_end(&w);
        }
        jw_arr_end(&w);
    }
    jw_key(&w, "bones");
    jw_arr_begin(&w);
    for (long i = start; i < end; i++) {
        const Bone* b = &a->bones[i];
        jw_obj_begin(&w);
        jw_kstr(&w, "name", b->name);
        if (a->collection_count) {
            jw_key(&w, "collections");
            jw_arr_begin(&w);
            for (int k = 0; k < a->collection_count; k++)
                if (b->collections & (1u << k)) jw_str(&w, a->collections[k].name);
            jw_arr_end(&w);
            jw_kbool(&w, "visible", armature_bone_visible(a, (int)i));
        }
        jw_kint(&w, "index", i);
        jw_kstr(&w, "parent", parent_name(a, b));
        jw_kbool(&w, "connected", b->connected);
        jw_kbool(&w, "deform", b->deform);
        mcp_jw_kv3(&w, "head", mat4_mul_point(xf, b->head));
        mcp_jw_kv3(&w, "tail", mat4_mul_point(xf, b->tail));
        jw_key(&w, "roll");
        mcp_jw_num(&w, b->roll * (180.0 / 3.14159265358979323846));
        jw_key(&w, "pose");
        jw_obj_begin(&w);
        mcp_jw_kv3(&w, "location", b->loc);
        jw_key(&w, "rotation");
        jw_arr_begin(&w);
        for (int k = 0; k < 4; k++) mcp_jw_num(&w, b->quat[k]);
        jw_arr_end(&w);
        mcp_jw_kv3(&w, "scale", b->scale);
        jw_obj_end(&w);
        mcp_jw_kv3(&w, "posed_head", mat4_mul_point(xf, bone_pose_head(b)));
        mcp_jw_kv3(&w, "posed_tail", mat4_mul_point(xf, bone_pose_tail(b)));
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_key(&w, "next");
    if (end < a->bone_count) jw_int(&w, end);
    else jw_null(&w);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- set_pose ---------------------------------------------------------------------------------------------------------

typedef struct PoseChannels {
    vec3 loc, scale;
    float quat[4];
} PoseChannels;

static PoseChannels pose_of(const Bone* b) {
    PoseChannels p = { b->loc, b->scale, { b->quat[0], b->quat[1], b->quat[2], b->quat[3] } };
    return p;
}

static void pose_put(Bone* b, const PoseChannels* p) {
    b->loc = p->loc;
    b->scale = p->scale;
    memcpy(b->quat, p->quat, sizeof b->quat);
}

// The KEY_* group of a bone curve (0: a named property).
static int pose_group(int channel) {
    if (channel >= CH_LOC_X && channel <= CH_LOC_Z) return KEY_LOC;
    if ((channel >= CH_ROT_X && channel <= CH_ROT_Z) || channel == CH_ROT_W) return KEY_ROT;
    if (channel >= CH_SCALE_X && channel <= CH_SCALE_Z) return KEY_SCALE;
    return 0;
}

// A curve of one of the bone's `mask` channels on that layer; locked_only: a locked one, else one with keys. NULL none.
static const FCurve* pose_curve(const Scene* s, int obj, int layer, const char* bone, int mask, bool locked_only) {
    const Action* act = scene_action_c(s, s->objects[obj].layer_action[layer]);
    for (int i = 0; act && i < act->curve_count; i++) {
        const FCurve* f = &act->curves[i];
        if (!(pose_group(f->channel) & mask) || strcmp(f->bone, bone) != 0) continue;
        if (locked_only ? f->lock : f->count > 0) return f;
    }
    return NULL;
}

// -q is the same rotation: the one on the side of the rotation curves' value at the key before `frame` (else the one
// after) interpolates the short way. Only for the base layer, whose curves hold the rotation itself.
static void pose_hemisphere(const Scene* s, int obj, const char* bone, float frame, float* quat) {
    static const int ch[4] = { CH_ROT_W, CH_ROT_X, CH_ROT_Y, CH_ROT_Z };
    const Action* act = scene_action_c(s, s->objects[obj].layer_action[0]);
    if (!act) return;
    const FCurve* f[4];
    float before = 0.0f, after = 0.0f;
    bool has_before = false, has_after = false;
    for (int j = 0; j < 4; j++) {
        f[j] = action_find_curve_c(act, bone, ch[j], "");
        for (int i = 0; f[j] && i < f[j]->count; i++) {
            float k = f[j]->keys[i].frame;
            if (k < frame - MCP_ANIM_FRAME_EPS && (!has_before || k > before)) before = k, has_before = true;
            if (k > frame + MCP_ANIM_FRAME_EPS && (!has_after || k < after)) after = k, has_after = true;
        }
    }
    if (!has_before && !has_after) return;
    float at = has_before ? before : after, dot = 0.0f;
    for (int j = 0; j < 4; j++)
        dot += quat[j] * (f[j] && f[j]->count ? fcurve_eval(f[j], at) : j == 0 ? 1.0f : 0.0f);
    if (dot < 0.0f)
        for (int j = 0; j < 4; j++) quat[j] = -quat[j];
}

// Everything the call needs per bone.
typedef struct PoseWork {
    uint8_t* mask;      // KEY_* channels the call writes
    PoseChannels* to;   // the pose after the call
    PoseChannels* was;  // the pose before it
} PoseWork;

// "reset": [names] or "all": those bones get every channel, back to rest. False after mcp_fail.
static bool arg_reset(McpCall* c, const Armature* a, PoseWork* work) {
    const JsonValue* v = mcp_arg(c, "reset");
    if (!v) return true;
    bool all = v->type == JSON_STRING && strcmp(v->str, "all") == 0;
    if (!all && v->type != JSON_ARRAY) {
        mcp_fail(c, "\"reset\" is a list of bone names or \"all\"");
        return false;
    }
    uint32_t count = all ? (uint32_t)a->bone_count : v->count;
    for (uint32_t i = 0; i < count; i++) {
        int b = (int)i;
        if (!all) {
            const JsonValue* x = &v->items[i];
            b = x->type == JSON_STRING ? armature_find_bone(a, x->str) : -1;
            if (b < 0) {
                mcp_fail(c, "reset[%u]: the armature has no bone \"%.63s\" (get_bones has the names)", i,
                         x->type == JSON_STRING ? x->str : "");
                return false;
            }
        }
        work->mask[b] = KEY_ALL;
        work->to[b] = (PoseChannels){ v3(0, 0, 0), v3(1, 1, 1), { 1.0f, 0.0f, 0.0f, 0.0f } };
    }
    return true;
}

static void jw_locked(JsonWriter* w, const Armature* a, const uint8_t* mask) {
    static const int groups[3] = { KEY_LOC, KEY_ROT, KEY_SCALE };
    static const char* const names[3] = { "location", "rotation", "scale" };
    jw_key(w, "locked_written");
    jw_arr_begin(w);
    for (int i = 0; i < a->bone_count; i++) {
        const Bone* b = &a->bones[i];
        const bool* locks[3] = { b->lock_loc, b->lock_rot, b->lock_scale };
        for (int g = 0; g < 3; g++)
            for (int k = 0; k < 3; k++) {
                if (!(mask[i] & groups[g]) || !locks[g][k]) continue;
                char t[TL_BONE_NAME_LEN + 16];
                snprintf(t, sizeof t, "%s %s.%c", b->name, names[g], "xyz"[k]);
                jw_str(w, t);
            }
    }
    jw_arr_end(w);
}

// The keys' checks, before the pose changes. False after mcp_fail.
static bool pose_keyable(McpCall* c, int obj, const Armature* a, const uint8_t* mask, int layer, float frame) {
    const Scene* s = c->host->scene;
    const char* lname = s->layers[layer].name;
    if (s->layers[layer].lock) {
        mcp_fail(c, "the layer \"%s\" is locked (unlock it in the app, or pose without key)", lname);
        return false;
    }
    if (!anim_layer_enabled(s, layer) || (layer > 0 && anim_layer_weight(s, layer, frame) <= 0.0f)) {
        mcp_fail(c, "the active layer \"%s\" is muted, or has weight 0 at frame %.8g: a key there would not show. Use set_keys with "
                    "another layer, or pose without key", lname, frame);
        return false;
    }
    for (int i = 0; i < a->bone_count; i++) {
        const FCurve* f = mask[i] ? pose_curve(s, obj, layer, a->bones[i].name, mask[i], true) : NULL;
        if (!f) continue;
        char name[TL_CURVE_PROP_LEN + 16];
        mcp_anim_curve_name(f, true, name, sizeof name);
        mcp_fail(c, "the curve %s of bone \"%s\" is locked (unlock it in the Graph Editor): nothing changed", name, a->bones[i].name);
        return false;
    }
    return true;
}

// Keys the masked channels of the pose the bones have now. The curves keyed; 0 after mcp_fail, with the action and the
// pose as they were (rule 1).
static int pose_key(McpCall* c, int obj, Armature* a, const PoseWork* work, int layer, float frame) {
    Scene* s = c->host->scene;
    Action before;
    memset(&before, 0, sizeof before);
    const Action* now = anim_object_action(s, obj, layer, false);
    bool had = now != NULL;
    int keyed = 0;
    bool copied = !had || action_copy(&before, now);
    for (int i = 0; copied && i < a->bone_count; i++) {
        int k = work->mask[i] ? anim_key_bone(s, obj, i, frame, work->mask[i], layer, 0) : 0;
        if (k > 0) keyed += k;
    }
    if (keyed) {
        if (had) action_free(&before);
        return keyed;
    }
    Action* act = copied ? anim_object_action(s, obj, layer, false) : NULL;
    if (had && act) {
        uint32_t revision = act->revision;
        action_free(act);
        *act = before;
        act->revision = revision + 1;
    } else if (act) {
        scene_remove_action(s, s->objects[obj].layer_action[layer]);
    }
    for (int i = 0; i < a->bone_count; i++)
        if (work->mask[i]) pose_put(&a->bones[i], &work->was[i]);
    mcp_fail(c, "no curve could be keyed (a layer above \"%s\" replaces these channels, or there is no memory): nothing changed",
             s->layers[layer].name);
    return 0;
}

static int pose_apply(McpCall* c, int obj, PoseWork* work, const McpPoseIn* in, int n, bool key, float frame) {
    Scene* s = c->host->scene;
    Armature* a = &s->armatures[s->objects[obj].armature];
    uint8_t* mask = work->mask;
    for (int i = 0; i < a->bone_count; i++) work->to[i] = work->was[i] = pose_of(&a->bones[i]);
    if (!arg_reset(c, a, work)) return MCP_DONE;
    uint32_t ignored = 0; // connected bones given a location
    const char* ignored_name = "";
    for (int e = 0; e < n; e++) {
        const McpPoseIn* p = &in[e];
        PoseChannels* t = &work->to[p->bone];
        if (p->has_loc) {
            t->loc = p->loc;
            mask[p->bone] |= KEY_LOC;
            const Bone* b = &a->bones[p->bone];
            if (b->connected && b->parent >= 0 && v3_len(p->loc) > 0.0f && !ignored++) ignored_name = b->name;
        }
        if (p->has_rot) {
            memcpy(t->quat, p->quat, sizeof t->quat);
            mask[p->bone] |= KEY_ROT;
        }
        if (p->has_scale) {
            t->scale = p->scale;
            mask[p->bone] |= KEY_SCALE;
        }
    }
    int posed = 0, expected = 0;
    for (int i = 0; i < a->bone_count; i++) {
        if (!mask[i]) continue;
        posed++;
        expected += (mask[i] & KEY_LOC ? 3 : 0) + (mask[i] & KEY_ROT ? 4 : 0) + (mask[i] & KEY_SCALE ? 3 : 0);
    }
    if (!posed) return mcp_fail(c, "\"bones\" or \"reset\" is required: {\"name\": {location, rotation or rotation_euler, scale}}");

    int layer = s->layer_active;
    if (key) {
        if (!pose_keyable(c, obj, a, mask, layer, frame)) return MCP_DONE;
        for (int i = 0; layer == 0 && i < a->bone_count; i++)
            if (mask[i] & KEY_ROT) pose_hemisphere(s, obj, a->bones[i].name, frame, work->to[i].quat);
    }
    uint32_t animated = 0;
    for (int i = 0; !key && i < a->bone_count; i++) {
        bool has = false;
        for (int l = 0; mask[i] && l < s->layer_count && !has; l++)
            has = pose_curve(s, obj, l, a->bones[i].name, mask[i], false) != NULL;
        animated += has;
    }

    bool differs = false;
    for (int i = 0; i < a->bone_count; i++) {
        if (!mask[i]) continue;
        differs |= memcmp(&work->to[i], &work->was[i], sizeof work->to[i]) != 0;
        pose_put(&a->bones[i], &work->to[i]);
    }
    int keyed = key ? pose_key(c, obj, a, work, layer, frame) : 0;
    if (key && !keyed) return MCP_DONE;

    if (key && frame != (float)s->frame_current) {
        // the pose belongs to the other frame: the view goes back to the current one, with the new keys
        for (int i = 0; i < a->bone_count; i++)
            if (mask[i]) pose_put(&a->bones[i], &work->was[i]);
        armature_update(a);
        mcp_scene_refresh(s);
    } else {
        // the channels as they are now: no curve is evaluated over them (an unkeyed pose, of this call or of an earlier
        // one, stays on the view until the frame changes, as in Blender)
        armature_update(a);
        rig_evaluate(s);
        scene_evaluate(s, -1);
    }
    if (key || differs) {
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "set_pose %.60s", s->objects[obj].name);
    }

    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "armature", s->objects[obj].name);
    jw_kint(&w, "posed", posed);
    jw_kint(&w, "keyed", keyed);
    if (key) {
        jw_key(&w, "frame");
        mcp_jw_num(&w, frame);
        jw_kstr(&w, "layer", s->layers[layer].name);
    }
    jw_locked(&w, a, mask);
    char warn[4][320];
    int warnings = 0;
    if (ignored)
        snprintf(warn[warnings++], sizeof warn[0], "%u bone(s) given a location are connected to their parents (\"%.63s\"): a "
                 "connected bone's location is ignored (create_bones connected:false to move it)", ignored, ignored_name);
    if (animated)
        snprintf(warn[warnings++], sizeof warn[0], "%u posed bone(s) have keys on these channels: the next frame change brings the "
                 "keyed values back. Pass key:true to keep this pose in the animation", animated);
    if (key && keyed < expected)
        snprintf(warn[warnings++], sizeof warn[0], "only %d of %d curves were keyed (a layer above replaces the others, or there is "
                 "no memory): check with get_keys", keyed, expected);
    if (a->rest_position)
        snprintf(warn[warnings++], sizeof warn[0], "the armature shows the Rest Position: the pose does not show");
    if (warnings) {
        jw_key(&w, "warnings");
        jw_arr_begin(&w);
        for (int i = 0; i < warnings; i++) jw_str(&w, warn[i]);
        jw_arr_end(&w);
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

static int t_set_pose(McpCall* c) {
    Scene* s = c->host->scene;
    int obj = -1;
    if (mcp_need_object(c, "armature", &obj)) return MCP_DONE;
    const Armature* a = s->objects[obj].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[obj]) : NULL;
    if (!a || !a->bone_count) return mcp_fail(c, "\"%s\" is not an armature with bones (create_bones makes one)", s->objects[obj].name);
    const JsonValue* kv = mcp_arg(c, "key");
    if (kv && kv->type != JSON_TRUE && kv->type != JSON_FALSE) return mcp_fail(c, "\"key\" is true or false");
    bool key = kv && kv->type == JSON_TRUE;
    float frame = (float)s->frame_current;
    const JsonValue* fv = mcp_arg(c, "frame");
    if (fv) {
        if (!key) return mcp_fail(c, "\"frame\" only says where the keys go: pass key:true, or call set_frame first");
        if (fv->type != JSON_NUMBER || !(fabs(fv->num) <= MCP_ANIM_MAX_FRAME))
            return mcp_fail(c, "\"frame\" must be a frame number from %.0f to %.0f", -MCP_ANIM_MAX_FRAME, MCP_ANIM_MAX_FRAME);
        frame = (float)fv->num;
    }
    McpPoseIn* in = NULL;
    int n = 0;
    if (!mcp_arg_pose(c, "bones", a, &in, &n)) return MCP_DONE;
    size_t count = (size_t)a->bone_count;
    PoseWork work = { calloc(count, 1), malloc(sizeof(PoseChannels) * count), malloc(sizeof(PoseChannels) * count) };
    if (work.mask && work.to && work.was) pose_apply(c, obj, &work, in, n, key, frame);
    else mcp_fail(c, "out of memory: nothing changed");
    free(work.mask);
    free(work.to);
    free(work.was);
    free(in);
    return MCP_DONE;
}

// --- bind_mesh --------------------------------------------------------------------------------------------------------

// What both the first and the last frame need of the two objects.
typedef struct BindEnds {
    int obj, arm, mesh;
    const Armature* a;
} BindEnds;

static void bind_state_free(McpCall* c) {
    McpBindState* st = c->state;
    if (!st) return;
    weight_job_free(st->job); // cancels it when still running
    free(st);
    c->state = NULL;
}

static int deform_bone_count(const Armature* a) {
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) n += a->bones[b].deform ? 1 : 0;
    return n;
}

// The groups named after the deform bones, and the vertices with no weight in any of them. False without memory.
static bool bind_count(const Armature* a, const Mesh* m, int* groups, uint32_t* unweighted) {
    uint8_t* lit = calloc(m->vert_count ? m->vert_count : 1, 1);
    *groups = 0;
    *unweighted = 0;
    if (!lit) return false;
    for (int b = 0; b < a->bone_count; b++) {
        int g = a->bones[b].deform ? mesh_vgroup_find(m, a->bones[b].name) : -1;
        if (g < 0) continue;
        (*groups)++;
        for (uint32_t v = 0; v < m->vert_count; v++) lit[v] |= m->vgroups[g].w[v] > 0.0f;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) *unweighted += !lit[v];
    free(lit);
    return true;
}

// The last frame: the weights first (the only part that can fail; the mesh then comes back as it was), then the parent
// and the modifier.
static int bind_write(McpCall* c, const BindEnds* e, const char* weights, mat4 rel, WeightJob* job) {
    Scene* s = c->host->scene;
    Mesh* m = &s->meshes[e->mesh];
    if (strcmp(weights, "keep") != 0) {
        MeshSnap* before = mesh_snap_capture(m, NULL);
        if (!before) return mcp_fail(c, "out of memory: nothing changed");
        int nb = deform_bone_count(e->a);
        SkinLockGuard guard;
        skin_tool_begin(m, &guard);
        WeightOutcome out = WEIGHT_OUTCOME_OK;
        bool made;
        if (job) {
            int filled = weight_job_apply(job, m);
            out = weight_job_outcome(job, filled, false);
            made = filled == nb;
        } else {
            made = armature_create_weights(e->a, rel, m, strcmp(weights, "envelope") == 0 ? WEIGHTS_ENVELOPE : WEIGHTS_EMPTY) == nb;
        }
        skin_tool_end(m, &guard, false);
        for (int b = 0; made && b < e->a->bone_count; b++)
            if (e->a->bones[b].deform) made = mesh_vgroup_find(m, e->a->bones[b].name) >= 0;
        if (!made) {
            mesh_snap_restore(m, before);
            mesh_snap_free(before);
            if (job && out == WEIGHT_OUTCOME_FAILED)
                return mcp_fail(c, "the automatic weights failed: nothing changed. Check the mesh's faces (get_mesh, measure) and the "
                                   "deform bones (get_bones), or use weights envelope");
            return mcp_fail(c, "out of memory: nothing changed");
        }
        mesh_snap_free(before);
    }
    Object* o = &s->objects[e->obj];
    // it stays where it is: a parent it had is applied first (PARENT_SET_OBJECT alone would drop that parent's transform)
    scene_set_parent(s, e->obj, e->arm, PARENT_OBJECT, NULL, o->parent >= 0 ? PARENT_SET_KEEP : PARENT_SET_OBJECT);
    o = &s->objects[e->obj];
    o->deform_modifier = true;
    o->deform_armature = e->arm;
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "bind_mesh %.60s", o->name);
    mcp_scene_refresh(s);

    int groups = 0;
    uint32_t unweighted = 0;
    bool counted = bind_count(object_armature_c(s, &s->objects[e->arm]), &s->meshes[e->mesh], &groups, &unweighted);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "mesh", s->objects[e->obj].name);
    jw_kstr(&w, "armature", s->objects[e->arm].name);
    jw_kstr(&w, "weights", weights);
    if (counted) {
        jw_kint(&w, "groups", groups);
        jw_kint(&w, "unweighted_verts", unweighted);
    }
    jw_kstr(&w, "outcome", "ok");
    // "empty" leaves every vertex unweighted on purpose
    if (counted && unweighted && strcmp(weights, "empty") != 0) {
        char warn[240];
        snprintf(warn, sizeof warn, "%u vertices have no weight in any deform bone's group and will not follow the pose: bind with "
                 "weights auto, or give them weights with set_weights", unweighted);
        jw_key(&w, "warnings");
        jw_arr_begin(&w);
        jw_str(&w, warn);
        jw_arr_end(&w);
    }
    mcp_jw_shared_with(&w, s, e->mesh, e->obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// A later frame of "auto": waits for the job, finds both objects again and writes.
static int bind_poll(McpCall* c) {
    McpBindState* st = c->state;
    McpHost* h = c->host;
    if (!weight_job_done(st->job)) {
        if (tl_time_seconds() - st->t0 <= st->time_limit) return MCP_PENDING;
        double limit = st->time_limit;
        bind_state_free(c);
        return mcp_fail(c, "the automatic weights did not finish within time_limit (%g s): nothing changed. Give a larger time_limit "
                           "(up to %g), or use weights envelope", limit, MCP_BIND_TIME_MAX);
    }
    Scene* s = h->scene;
    BindEnds e = { mcp_find_object(s, st->mesh_obj), mcp_find_object(s, st->arm_obj), -1, NULL };
    char why[240] = "";
    if (e.obj >= 0 && strcmp(s->objects[e.obj].name, st->mesh_obj) == 0 && s->objects[e.obj].type == OBJ_MESH)
        e.mesh = s->objects[e.obj].mesh;
    if (e.arm >= 0 && strcmp(s->objects[e.arm].name, st->arm_obj) == 0 && s->objects[e.arm].type == OBJ_ARMATURE)
        e.a = object_armature_c(s, &s->objects[e.arm]);
    if (h->edits_ok && !h->edits_ok(h->app, why, sizeof why))
        mcp_fail(c, "%s: nothing changed, call bind_mesh again", why[0] ? why : "Tlender can't change the scene now");
    else if (e.mesh < 0 || !e.a)
        mcp_fail(c, "\"%s\" or \"%s\" is no longer in the scene as it was: nothing changed (list_objects has the names)", st->mesh_obj,
                 st->arm_obj);
    else if (s->meshes[e.mesh].topo_stamp != st->topo || s->meshes[e.mesh].vert_count != st->verts)
        mcp_fail(c, "the mesh changed while the weights were computed: call bind_mesh again (nothing was written)");
    else if (scene_is_ancestor(s, e.obj, e.arm))
        mcp_fail(c, "\"%s\" became a child of \"%s\" meanwhile, a parenting cycle: nothing changed", st->arm_obj, st->mesh_obj);
    else
        bind_write(c, &e, "auto", st->rel, st->job);
    bind_state_free(c);
    return MCP_DONE;
}

static int t_bind_mesh(McpCall* c) {
    if (c->frames < 0) { // cancelled
        bind_state_free(c);
        return MCP_DONE;
    }
    if (c->state) return bind_poll(c);
    Scene* s = c->host->scene;
    BindEnds e = { -1, -1, -1, NULL };
    Mesh* m = mcp_need_mesh(c, "mesh", false, &e.obj, &e.mesh);
    if (!m || mcp_need_object(c, "armature", &e.arm)) return MCP_DONE;
    e.a = s->objects[e.arm].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[e.arm]) : NULL;
    const char* mesh_name = s->objects[e.obj].name;
    const char* arm_name = s->objects[e.arm].name;
    if (!e.a) return mcp_fail(c, "\"%s\" is not an armature: name an armature object (create_bones makes one)", arm_name);
    const JsonValue* wv = mcp_arg(c, "weights");
    const char* weights = wv ? mcp_arg_str(c, "weights", "") : "auto";
    static const char* const methods[] = { "auto", "envelope", "empty", "keep" };
    int method = -1;
    for (int k = 0; k < 4; k++)
        if (strcmp(weights, methods[k]) == 0) method = k;
    if (method < 0) return mcp_fail(c, "\"weights\" is auto, envelope, empty or keep");
    weights = methods[method];
    double limit = MCP_BIND_TIME_DEFAULT;
    const JsonValue* tv = mcp_arg(c, "time_limit");
    if (tv) {
        if (tv->type != JSON_NUMBER || !(tv->num > 0.0 && tv->num <= MCP_BIND_TIME_MAX))
            return mcp_fail(c, "\"time_limit\" is a number of seconds above 0 and up to %g", MCP_BIND_TIME_MAX);
        limit = tv->num;
    }
    if (scene_is_ancestor(s, e.obj, e.arm))
        return mcp_fail(c, "\"%s\" is a child of \"%s\": parenting the mesh to it would make a cycle. Clear the armature's parent first",
                        arm_name, mesh_name);
    scene_update_world(s);
    mat4 inv;
    if (!mat4_inverse(object_matrix(&s->objects[e.obj]), &inv))
        return mcp_fail(c, "\"%s\" is flattened by its scale (0): give it a scale first (transform_objects)", mesh_name);
    mat4 rel = mat4_mul(inv, object_matrix(&s->objects[e.arm]));
    if (!deform_bone_count(e.a))
        return mcp_fail(c, "\"%s\" has no deform bone: set deform:true on its bones with create_bones", arm_name);
    if (!m->vert_count) return mcp_fail(c, "\"%s\" has no vertices", mesh_name);
    if (strcmp(weights, "keep") == 0) {
        bool any = false;
        for (int b = 0; b < e.a->bone_count && !any; b++)
            any = e.a->bones[b].deform && mesh_vgroup_find(m, e.a->bones[b].name) >= 0;
        if (!any)
            return mcp_fail(c, "\"%s\" has no vertex group named after a deform bone of \"%s\", so there are no weights to keep: use "
                               "weights auto, envelope or empty", mesh_name, arm_name);
    }
    if (strcmp(weights, "auto") != 0) return bind_write(c, &e, weights, rel, NULL);
    if (!m->face_count) return mcp_fail(c, "\"%s\" has no faces, and the automatic weights spread over the surface: use weights envelope",
                                        mesh_name);
    McpBindState* st = calloc(1, sizeof *st);
    if (!st) return mcp_fail(c, "out of memory");
    st->job = weight_job_start(e.a, rel, m);
    if (!st->job) {
        free(st);
        return mcp_fail(c, "the automatic weights could not start (no memory, or the armature's scale is 0): nothing changed");
    }
    snprintf(st->mesh_obj, sizeof st->mesh_obj, "%s", mesh_name);
    snprintf(st->arm_obj, sizeof st->arm_obj, "%s", arm_name);
    st->topo = m->topo_stamp;
    st->verts = m->vert_count;
    st->rel = rel;
    st->t0 = tl_time_seconds();
    st->time_limit = limit;
    c->state = st;
    return MCP_PENDING;
}

// --- set_weights, get_weights -----------------------------------------------------------------------------------------

// The names of the mesh's groups for a message ("\"a\", \"b\" ... (12 groups)").
static void group_list(const Mesh* m, char* out, size_t cap) {
    size_t len = 0;
    out[0] = 0;
    if (!m->vgroup_count) {
        snprintf(out, cap, "none");
        return;
    }
    for (int g = 0; g < m->vgroup_count && len + 80 < cap; g++)
        len += (size_t)snprintf(out + len, cap - len, "%s\"%s\"", g ? ", " : "", m->vgroups[g].name);
    snprintf(out + len, cap - len, " (%d groups; get_weights lists them)", m->vgroup_count);
}

// What set_weights was asked for, all checked before the mesh changes.
typedef struct WeightsIn {
    const char* name;
    int group; // -1: to be made
    int mode;
    bool normalize, all;
    float value;
    uint32_t* verts; // owned
    float* w;        // owned
    uint32_t n;      // vertices written
} WeightsIn;

static bool weights_read(McpCall* c, const Mesh* m, WeightsIn* in) {
    const JsonValue* gv = mcp_arg(c, "group");
    in->name = gv && gv->type == JSON_STRING ? gv->str : "";
    if (!in->name[0] || strlen(in->name) >= TL_VGROUP_NAME_LEN) {
        mcp_fail(c, "\"group\" is required: a vertex group name of 1 to %d bytes (a bone's name for the weights a bone moves)",
                 TL_VGROUP_NAME_LEN - 1);
        return false;
    }
    static const char* const modes[] = { "replace", "add", "subtract", "remove" };
    const JsonValue* mv = mcp_arg(c, "mode");
    in->mode = mv ? -1 : MCP_W_REPLACE;
    for (int k = 0; mv && mv->type == JSON_STRING && k < 4; k++)
        if (strcmp(mv->str, modes[k]) == 0) in->mode = k;
    if (in->mode < 0) {
        mcp_fail(c, "\"mode\" is replace (default), add, subtract or remove");
        return false;
    }
    static const char* const flags[] = { "create", "all", "normalize" };
    for (int k = 0; k < 3; k++) {
        const JsonValue* v = mcp_arg(c, flags[k]);
        if (v && v->type != JSON_TRUE && v->type != JSON_FALSE) {
            mcp_fail(c, "\"%s\" is true or false", flags[k]);
            return false;
        }
    }
    in->normalize = mcp_arg_bool(c, "normalize", false);
    in->all = mcp_arg_bool(c, "all", false);

    in->group = mesh_vgroup_find(m, in->name);
    if (in->group < 0) {
        if (!mcp_arg_bool(c, "create", false)) {
            char list[400];
            group_list(m, list, sizeof list);
            mcp_fail(c, "the mesh has no vertex group \"%s\": pass \"create\":true to make it, or use one of: %s", in->name, list);
            return false;
        }
        if (in->mode == MCP_W_REMOVE) {
            mcp_fail(c, "the mesh has no vertex group \"%s\", so there is nothing to remove from it", in->name);
            return false;
        }
    } else if (skin_group_locked(m, in->group)) {
        mcp_fail(c, "the vertex group \"%s\" is locked, so its weights stay: unlock it in the Vertex Groups panel (the lock "
                    "icon), or write another group", in->name);
        return false;
    }

    const JsonValue* vv = mcp_arg(c, "verts");
    if (vv && in->all) {
        mcp_fail(c, "give \"verts\" or \"all\":true, not both");
        return false;
    }
    if (!in->all) {
        if (vv && !mcp_arg_indices(c, "verts", m->vert_count, MCP_WEIGHTS_MAX, true, &in->verts, &in->n)) return false;
        if (!in->n) {
            mcp_fail(c, "\"verts\" is required (a list of vertex indices, from get_mesh), or \"all\":true for every vertex");
            return false;
        }
    } else {
        in->n = m->vert_count;
        if (in->n > MCP_WEIGHTS_MAX || !in->n) {
            mcp_fail(c, in->n ? "the mesh has %u vertices, over the %u of one call: send \"verts\" in several calls"
                              : "the mesh has no vertices (%u, at most %u)", in->n, MCP_WEIGHTS_MAX);
            return false;
        }
    }

    const JsonValue* wv = mcp_arg(c, "weights");
    const JsonValue* one = mcp_arg(c, "value");
    if (in->mode == MCP_W_REMOVE) {
        if (wv || one) {
            mcp_fail(c, "mode remove takes no \"weights\" or \"value\": it takes the vertices out of the group");
            return false;
        }
        return true;
    }
    if (wv && one) {
        mcp_fail(c, "give \"weights\" (one per vertex) or \"value\" (the same for all), not both");
        return false;
    }
    if (one) {
        if (one->type != JSON_NUMBER || !(fabs(one->num) <= 1e6)) {
            mcp_fail(c, "\"value\" is a number (a weight from 0 to 1)");
            return false;
        }
        in->value = (float)one->num;
        return true;
    }
    if (!wv) {
        mcp_fail(c, "\"weights\" (one number per vertex) or \"value\" (the same for all) is required");
        return false;
    }
    uint32_t count = 0;
    if (!mcp_arg_floats(c, "weights", 1, MCP_WEIGHTS_MAX, &in->w, &count)) return false;
    if (count != in->n) {
        mcp_fail(c, "\"weights\" has %u numbers for %u vertices: one per vertex, in the same order (%s)", count, in->n,
                 in->all ? "all: by vertex index" : "as in \"verts\"");
        return false;
    }
    return true;
}

static int weights_write(McpCall* c, int obj, int mi, const WeightsIn* in) {
    Scene* s = c->host->scene;
    Mesh* m = &s->meshes[mi];
    int g = in->group;
    bool created = g < 0;
    if (created) {
        int active = m->vgroup_active; // the person's active group stays
        g = mesh_vgroup_add(m, in->name);
        if (g < 0) return mcp_fail(c, "out of memory: nothing changed");
        if (active >= 0) m->vgroup_active = active;
    }
    uint32_t changed = mcp_weights_apply(m, g, in->all ? NULL : in->verts, in->n, in->w, in->value, in->mode, in->normalize);
    if (changed || created) {
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "set_weights %.60s", s->objects[obj].name);
        // the deformation again, with the pose as it is (no curve is evaluated over an unkeyed pose)
        rig_evaluate(s);
        scene_evaluate(s, -1);
    }
    m = &s->meshes[mi];
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_kstr(&w, "group", m->vgroups[g].name);
    if (created) jw_kbool(&w, "created", true);
    jw_kint(&w, "changed", changed);
    jw_kint(&w, "in_group", mesh_vgroup_vert_count(m, g));
    if (skin_layers_on(m)) {
        const SkinLayer* l = &m->skl->layers[m->skl->active];
        jw_kstr(&w, "skin_layer", l->name);
        if (!l->enabled || l->opacity <= 0.0f) {
            char warn[320];
            snprintf(warn, sizeof warn, "the weights went to the active skin layer \"%s\", which is off or has opacity 0: the "
                     "change does not show in the groups until it is turned on", l->name);
            jw_key(&w, "warnings");
            jw_arr_begin(&w);
            jw_str(&w, warn);
            jw_arr_end(&w);
        }
    }
    mcp_jw_shared_with(&w, s, mi, obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- set_weights without weights: mirror, mirror_all, active -------------------------------------------------------

#define WEIGHT_MIRROR_TOL 0.001f // m: how far a vertex may be from the mirror image of another

static bool weights_alone(McpCall* c, const char* what, bool group_too) {
    static const char* const others[] = { "verts", "all", "weights", "value", "mode", "normalize", "create", "mirror", "mirror_all",
                                          "active", "group" };
    int n = (int)(sizeof others / sizeof others[0]) - (group_too ? 0 : 1);
    for (int i = 0; i < n; i++)
        if (strcmp(others[i], what) != 0 && mcp_arg(c, others[i])) {
            mcp_fail(c, "\"%s\" goes alone (with object%s and topo): take \"%s\" out, or do it in another call", what,
                     group_too ? "" : ", group", others[i]);
            return false;
        }
    return true;
}

static void weights_changed_step(McpCall* c, int obj, const char* label) {
    Scene* s = c->host->scene;
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "set_weights %s %.50s", label, s->objects[obj].name);
    rig_evaluate(s);
    scene_evaluate(s, -1);
}

static int weights_activate(McpCall* c, int obj, int mi) {
    Scene* s = c->host->scene;
    Mesh* m = &s->meshes[mi];
    const char* name = mcp_arg_str(c, "group", "");
    int g = mesh_vgroup_find(m, name);
    if (g < 0) {
        char list[400];
        group_list(m, list, sizeof list);
        return mcp_fail(c, "the mesh has no vertex group \"%.63s\". Its groups: %s", name, list);
    }
    if (m->vgroup_active != g) {
        m->vgroup_active = g;
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "set_weights active %.50s", s->objects[obj].name);
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_kstr(&w, "active_group", m->vgroups[g].name);
    mcp_jw_shared_with(&w, s, mi, obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// The weights of group g mirrored across X into the other side's group (flip: made when missing) or into itself. g
// keeps its own weights (weights_mirror swaps both sides: its copy comes back). The person's active group stays.
// *changed: vertices of the destination that differ. Returns the destination, -1 without memory (nothing changed).
static int weights_mirror_one(Mesh* m, int g, bool flip, float tol, uint32_t* changed, uint32_t* unmatched, bool* created) {
    uint32_t nv = m->vert_count;
    char other[TL_BONE_NAME_LEN];
    bone_mirror_name(m->vgroups[g].name, other, (int)sizeof other);
    int dst = flip ? mesh_vgroup_find(m, other) : g;
    float* keep = malloc(sizeof(float) * (size_t)(nv ? nv : 1));
    float* was = calloc(nv ? nv : 1, sizeof(float));
    MeshSnap* snap = keep && was ? mesh_snap_capture(m, NULL) : NULL;
    if (!snap) {
        free(keep);
        free(was);
        return -1;
    }
    *created = dst < 0;
    if (dst >= 0) memcpy(was, m->vgroups[dst].w, sizeof(float) * nv);
    int active = m->vgroup_active;
    SkinLockGuard guard;
    skin_tool_begin(m, &guard); // with layers, the groups hold the active layer's own weights from here to the end
    memcpy(keep, m->vgroups[g].w, sizeof(float) * nv);
    if (dst >= 0) memcpy(was, m->vgroups[dst].w, sizeof(float) * nv);
    int out = -1;
    weights_mirror(m, g, flip, tol, &out, unmatched);
    if (out >= 0 && out != g) memcpy(m->vgroups[g].w, keep, sizeof(float) * nv);
    *changed = 0;
    for (uint32_t v = 0; out >= 0 && v < nv; v++) *changed += m->vgroups[out].w[v] != was[v];
    skin_tool_end(m, &guard, false);
    if (active >= 0 && active < m->vgroup_count) m->vgroup_active = active;
    if (out < 0) mesh_snap_restore(m, snap);
    mesh_snap_free(snap);
    mesh_weights_changed(m);
    free(keep);
    free(was);
    return out;
}

// "mirror": true or {flip_names, tolerance}; also the options of mirror_all. False after mcp_fail.
static bool arg_mirror(McpCall* c, bool* flip, float* tol) {
    *flip = true;
    *tol = WEIGHT_MIRROR_TOL;
    const JsonValue* v = mcp_arg(c, "mirror");
    if (!v || v->type == JSON_TRUE) return true;
    bool ok = v->type == JSON_OBJECT;
    for (uint32_t i = 0; ok && i < v->count; i++) {
        const char* key = v->members[i].key;
        const JsonValue* x = &v->members[i].value;
        if (strcmp(key, "flip_names") == 0 && (x->type == JSON_TRUE || x->type == JSON_FALSE)) {
            *flip = x->type == JSON_TRUE;
        } else if (strcmp(key, "tolerance") == 0) {
            if (x->type != JSON_NUMBER || !(x->num > 0.0 && x->num <= 1.0)) {
                mcp_fail(c, "mirror.tolerance is a distance in meters above 0 and up to 1 (default %g)", WEIGHT_MIRROR_TOL);
                return false;
            }
            *tol = (float)x->num;
        } else {
            ok = false;
        }
    }
    if (!ok) mcp_fail(c, "\"mirror\" is true or {flip_names: true or false (default true), tolerance: meters}");
    return ok;
}

static int weights_mirror_group(McpCall* c, int obj, int mi) {
    Scene* s = c->host->scene;
    Mesh* m = &s->meshes[mi];
    bool flip = true;
    float tol = 0.0f;
    if (!weights_alone(c, "mirror", false) || !arg_mirror(c, &flip, &tol)) return MCP_DONE;
    const char* name = mcp_arg_str(c, "group", "");
    int g = mesh_vgroup_find(m, name);
    if (g < 0) {
        char list[400];
        group_list(m, list, sizeof list);
        return mcp_fail(c, "the mesh has no vertex group \"%.63s\" to mirror. Its groups: %s", name, list);
    }
    char other[TL_BONE_NAME_LEN];
    bone_mirror_name(m->vgroups[g].name, other, (int)sizeof other);
    if (flip && strcmp(other, m->vgroups[g].name) == 0)
        return mcp_fail(c, "\"%s\" has no side in its name (.L/.R, _L/_R, Left/Right), so there is no other group to mirror into: name "
                           "it with a side, or pass mirror:{flip_names:false} to mirror the group onto itself", name);
    int dst = flip ? mesh_vgroup_find(m, other) : g;
    if (dst >= 0 && skin_group_locked(m, dst))
        return mcp_fail(c, "the vertex group \"%s\" is locked, so its weights stay: unlock it in the Vertex Groups panel",
                        m->vgroups[dst].name);
    uint32_t changed = 0, unmatched = 0;
    bool created = false;
    dst = weights_mirror_one(m, g, flip, tol, &changed, &unmatched, &created);
    if (dst < 0) return mcp_fail(c, "out of memory: nothing changed");
    if (changed || created) weights_changed_step(c, obj, "mirror");
    m = &s->meshes[mi];
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_kstr(&w, "group", m->vgroups[g].name);
    jw_kstr(&w, "mirrored_to", m->vgroups[dst].name);
    if (created) jw_kbool(&w, "created", true);
    jw_kint(&w, "changed", changed);
    jw_kint(&w, "in_group", mesh_vgroup_vert_count(m, dst));
    jw_kint(&w, "unmatched_verts", unmatched);
    mcp_jw_shared_with(&w, s, mi, obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// Where a group's weights are along X (weighted mean of the positions); false: no weight.
static bool group_center_x(const Mesh* m, int g, double* x) {
    double sum = 0.0, at = 0.0;
    for (uint32_t v = 0; g >= 0 && v < m->vert_count; v++) {
        float w = m->vgroups[g].w[v];
        sum += w;
        at += (double)w * m->co[v].x;
    }
    if (!(sum > 0.0)) return false;
    *x = at / sum;
    return true;
}

typedef struct MirrorPair {
    int from;
    char from_name[TL_VGROUP_NAME_LEN];
} MirrorPair;

// Every pair of .L/.R groups whose weights on one side only are on the asked side: copied to the other.
static int weights_mirror_pairs(McpCall* c, int obj, int mi) {
    Scene* s = c->host->scene;
    Mesh* m = &s->meshes[mi];
    bool flip = true;
    float tol = 0.0f;
    const JsonValue* v = mcp_arg(c, "mirror_all");
    int side = v->type != JSON_STRING ? 0 : strcmp(v->str, "+x") == 0 ? 1 : strcmp(v->str, "-x") == 0 ? -1 : 0;
    if (!side)
        return mcp_fail(c, "\"mirror_all\" is \"+x\" (the weights on the +X side are copied to -X) or \"-x\" (the other way)");
    if (mcp_arg(c, "group")) return mcp_fail(c, "\"mirror_all\" goes alone, over every .L/.R pair: for one group use mirror");
    if (!weights_alone(c, "mirror_all", true) || !arg_mirror(c, &flip, &tol)) return MCP_DONE;

    int groups = m->vgroup_count, npairs = 0, nskip = 0;
    MirrorPair* pairs = calloc((size_t)(groups ? groups : 1), sizeof *pairs);
    MirrorPair* skip = calloc((size_t)(groups ? groups : 1), sizeof *skip);
    if (!pairs || !skip) {
        free(pairs);
        free(skip);
        return mcp_fail(c, "out of memory: nothing changed");
    }
    bool ok = true;
    for (int g = 0; ok && g < groups; g++) {
        char other[TL_BONE_NAME_LEN];
        bone_mirror_name(m->vgroups[g].name, other, (int)sizeof other);
        if (strcmp(other, m->vgroups[g].name) == 0) continue;
        int o = mesh_vgroup_find(m, other);
        double mine = 0.0, theirs = 0.0;
        bool here = group_center_x(m, g, &mine) && mine * side > 0.0;
        bool there = group_center_x(m, o, &theirs) && theirs * side > 0.0;
        if (here && !there) {
            if (o >= 0 && skin_group_locked(m, o)) {
                ok = false;
                mcp_fail(c, "the vertex group \"%s\" is locked, so its weights stay: unlock it first (nothing changed)",
                         m->vgroups[o].name);
            }
            pairs[npairs].from = g;
            snprintf(pairs[npairs++].from_name, TL_VGROUP_NAME_LEN, "%s", m->vgroups[g].name);
        } else if (!here && !there && (o < 0 || g < o)) {
            snprintf(skip[nskip++].from_name, TL_VGROUP_NAME_LEN, "%s", m->vgroups[g].name);
        } else if (here && there && g < o) {
            snprintf(skip[nskip++].from_name, TL_VGROUP_NAME_LEN, "%s", m->vgroups[g].name);
        }
    }
    if (ok && !npairs) {
        ok = false;
        mcp_fail(c, "no pair of .L/.R groups has its weights on the %s side only (get_weights lists the groups; for one group use "
                    "mirror): nothing changed", side > 0 ? "+x" : "-x");
    }
    MeshSnap* before = ok ? mesh_snap_capture(m, NULL) : NULL;
    if (ok && !before) {
        ok = false;
        mcp_fail(c, "out of memory: nothing changed");
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_key(&w, "mirrored");
    jw_arr_begin(&w);
    bool differs = false;
    for (int i = 0; ok && i < npairs; i++) {
        uint32_t changed = 0, unmatched = 0;
        bool created = false;
        int dst = weights_mirror_one(m, pairs[i].from, true, tol, &changed, &unmatched, &created);
        if (dst < 0) {
            ok = false;
            mesh_snap_restore(m, before);
            mcp_fail(c, "out of memory: nothing changed");
            break;
        }
        differs |= changed || created;
        jw_obj_begin(&w);
        jw_kstr(&w, "from", pairs[i].from_name);
        jw_kstr(&w, "to", m->vgroups[dst].name);
        jw_kint(&w, "changed", changed);
        jw_kint(&w, "unmatched_verts", unmatched);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_key(&w, "skipped");
    jw_arr_begin(&w);
    for (int i = 0; i < nskip; i++) jw_str(&w, skip[i].from_name);
    jw_arr_end(&w);
    mesh_snap_free(before);
    free(pairs);
    free(skip);
    if (!ok) {
        jw_free(&w);
        return MCP_DONE;
    }
    if (differs) weights_changed_step(c, obj, "mirror_all");
    mcp_jw_shared_with(&w, s, mi, obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

static int t_set_weights(McpCall* c) {
    int obj = -1, mi = -1;
    Mesh* m = mcp_need_mesh(c, "object", false, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    if (mcp_arg(c, "mirror_all")) return weights_mirror_pairs(c, obj, mi);
    if (mcp_arg(c, "mirror")) return weights_mirror_group(c, obj, mi);
    const JsonValue* av = mcp_arg(c, "active");
    if (av && av->type != JSON_TRUE) return mcp_fail(c, "\"active\" is true: make \"group\" the mesh's active vertex group");
    if (av) return weights_alone(c, "active", false) ? weights_activate(c, obj, mi) : MCP_DONE;
    WeightsIn in = { 0 };
    if (weights_read(c, m, &in)) weights_write(c, obj, mi, &in);
    free(in.verts);
    free(in.w);
    return MCP_DONE;
}

static int t_get_weights(McpCall* c) {
    Scene* s = c->host->scene;
    int obj = -1, mi = -1;
    const Mesh* m = mcp_need_mesh(c, "object", false, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    const JsonValue* gv = mcp_arg(c, "group");
    int g = -1;
    if (gv) {
        g = gv->type == JSON_STRING ? mesh_vgroup_find(m, gv->str) : -1;
        if (g < 0) {
            char list[400];
            group_list(m, list, sizeof list);
            return mcp_fail(c, "the mesh has no vertex group \"%.63s\". Its groups: %s", gv->type == JSON_STRING ? gv->str : "", list);
        }
    } else if (mcp_arg(c, "start") || mcp_arg(c, "count") || mcp_arg(c, "min")) {
        return mcp_fail(c, "\"group\" is required with start, count or min: they page the weights of one group (without them, "
                           "the answer lists the groups)");
    }
    long start = 0, count = MCP_WEIGHT_PAGE;
    if (!arg_count(c, "start", 0, 0, 1000000000L, &start) ||
        !arg_count(c, "count", MCP_WEIGHT_PAGE, 1, MCP_WEIGHT_PAGE_MAX, &count))
        return MCP_DONE;
    const JsonValue* lv = mcp_arg(c, "min");
    if (lv && (lv->type != JSON_NUMBER || !(lv->num >= 0.0 && lv->num <= 1.0)))
        return mcp_fail(c, "\"min\" is a weight from 0 to 1 (pairs below it are left out)");
    float low = lv ? (float)lv->num : 0.0f;

    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_kint(&w, "topo", m->topo_stamp);
    jw_kint(&w, "verts", m->vert_count);
    if (skin_layers_on(m)) {
        // read: the groups, the layers' result; set_weights writes the active layer
        jw_kstr(&w, "skin_layer", m->skl->layers[m->skl->active].name);
    }
    if (g < 0) {
        if (m->vgroup_active >= 0 && m->vgroup_active < m->vgroup_count)
            jw_kstr(&w, "active_group", m->vgroups[m->vgroup_active].name);
        jw_key(&w, "groups");
        jw_arr_begin(&w);
        for (int k = 0; k < m->vgroup_count; k++) {
            jw_obj_begin(&w);
            jw_kstr(&w, "name", m->vgroups[k].name);
            jw_kint(&w, "index", k);
            jw_kint(&w, "in_group", mesh_vgroup_vert_count(m, k));
            jw_kbool(&w, "locked", skin_group_locked(m, k));
            jw_obj_end(&w);
        }
        jw_arr_end(&w);
    } else {
        jw_kstr(&w, "group", m->vgroups[g].name);
        jw_kbool(&w, "locked", skin_group_locked(m, g));
        jw_key(&w, "pairs");
        jw_arr_begin(&w);
        const float* x = m->vgroups[g].w;
        long total = 0;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            if (!(x[v] > 0.0f && x[v] >= low)) continue;
            if (total >= start && total < start + count) {
                jw_arr_begin(&w);
                jw_int(&w, v);
                mcp_jw_num(&w, x[v]);
                jw_arr_end(&w);
            }
            total++;
        }
        jw_arr_end(&w);
        jw_kint(&w, "total", total);
        jw_key(&w, "next");
        if (start + count < total) jw_int(&w, start + count);
        else jw_null(&w);
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- The table --------------------------------------------------------------------------------------------------------

static const McpToolInfo k_rig_tools[] = {
    { "create_bones", "Create and edit bones", "Makes and edits many bones of an armature in one call (one undo step), in Object "
      "Mode, on the rest pose. A name the armature has is an edit: only the fields given change (the head of a connected bone "
      "follows its parent's tail); a new name is a new bone and needs head and tail. Parents are names, of the armature or of "
      "this list, in any order. connected needs the head on the parent's tail. Everything is checked first: a cycle, a "
      "repeated name or a bone with no length changes nothing. remove deletes bones (their children go to the grandparent). "
      "Check with get_bones. bound_meshes are the meshes these bones deform. roll_to turns a bone's Z axis toward a "
      "direction (Recalculate Roll), instead of roll. collection puts a bone in bone collections (made when missing); "
      "collections hides, shows or removes them. symmetrize (Blender's Symmetrize, after the bones of this call) mirrors "
      "every bone with a side in its name (.L/.R) across the armature's X: +x copies the +X side to -X, -x the other way "
      "(a bone with no pair is mirrored whatever its side): joints, roll, parents, constraints, collections; mirrored "
      "lists the bones made or updated. Weights are not copied: set_weights mirror.",
      S_OBJ P_STR("armature", "armature object name") "," P_BOOL("create", "make the armature object when there is none of that name") ","
      P_ANY("location", "[x,y,z] of a new armature object, default the origin") ","
      "\"bones\":{\"type\":\"array\",\"description\":\"{name, head:[x,y,z], tail:[x,y,z], roll (degrees) or roll_to:[x,y,z], "
      "parent (name, empty or null: root), connected, deform, collection (name or list of names)}\",\"items\":{\"type\":\"object\"}},"
      "\"remove\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"bone names to delete\"},"
      P_STR("symmetrize", "+x or -x: the source side; mirrors the sided bones") ","
      P_ANY("collections", "by bone collection name: {visible, remove}; a new name is made") "," P_SPACE
      REQ("\"armature\""), true, false, true, t_create_bones },
    { "get_bones", "Get bones", "The bones of an armature, in pages: name, index, parent, connected, deform, rest head, tail and "
      "roll (degrees), the pose channels (location, rotation [w,x,y,z], scale) and the posed head and tail at the current frame.",
      S_OBJ P_STR("armature", "armature object name") "," P_NUM("start", "first bone of the page, default 0") ","
      P_NUM("count", "default 500, at most 2048") "," P_SPACE
      REQ("\"armature\""), false, false, false, t_get_bones },
    { "set_pose", "Pose bones", "Poses many bones in one call (one undo step), in each bone's own channels, relative to its "
      "rest pose (Blender's pose bone): location, rotation as the quaternion [w,x,y,z] or rotation_euler in degrees (XYZ), "
      "scale. Only the channels given change. A bone points along its own Y; with roll 0 and a bone pointing up, its X is the "
      "armature's X. reset (bone names or all) goes back to the rest pose first. key:true keys the channels given on the "
      "active layer, at the current frame or at frame (the view stays on the current frame): do it for each pose of the "
      "animation, check the keys with get_keys and the movement with render_view frame. Without key, an animated channel "
      "goes back to its keys on the next frame change. A connected bone's location is ignored. Check with get_bones "
      "(posed_head, posed_tail).",
      S_OBJ P_STR("armature", "armature object name") ","
      "\"bones\":{\"type\":\"object\",\"description\":\"by bone name: {location:[x,y,z], rotation:[w,x,y,z] or "
      "rotation_euler:[x,y,z] in degrees, scale:[x,y,z] or a number}\"},"
      P_ANY("reset", "bone names, or the text all: back to the rest pose before bones") ","
      P_BOOL("key", "insert keys of the channels given (reset: all of them)") ","
      P_NUM("frame", "with key: the frame of the keys, default the current one")
      REQ("\"armature\""), true, false, true, t_set_pose },
    { "set_weights", "Set vertex weights", "Writes the weights of one vertex group for many vertices in one call (one undo "
      "step). A group named after a deform bone is what that bone moves. verts (indices from get_mesh) or all:true; weights "
      "(one number per vertex, in the same order) or value (the same for all); values are cut to 0..1. mode: replace "
      "(default), add, subtract or remove (out of the group, weight 0; no weights). normalize:true then scales the weights "
      "of the vertices sent, in all their groups, to sum to 1 (the value set is scaled too): to keep exact values, send "
      "every bone's group so they sum to 1, without normalize. Locked groups are never written. With skin layers, the "
      "active layer is written and the groups show the result. create:true makes a missing group. Give topo (get_mesh) so "
      "stale indices are refused. Check with get_weights, set_pose and render_view. Without weights: mirror copies the "
      "group across X to the other side's group (arm.L into arm.R, made when missing; the source keeps its weights; "
      "vertices are matched by position); mirror_all does it for every .L/.R pair with weights on the given side only; "
      "active:true makes group the active vertex group (what the Weight Paint operators use), changing no weight.",
      S_OBJ P_STR("object", "mesh object name") "," P_STR("group", "vertex group name") ","
      P_BOOL("create", "make the group when the mesh has none of that name") ","
      "\"verts\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"},\"description\":\"vertex indices, each once\"},"
      P_BOOL("all", "every vertex, instead of verts") ","
      "\"weights\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"description\":\"one per vertex of verts (or of the mesh, with all)\"},"
      P_NUM("value", "the same weight for all, instead of weights") "," P_STR("mode", "replace (default), add, subtract or remove") ","
      P_BOOL("normalize", "the weights of each vertex sent sum to 1 after") ","
      P_ANY("mirror", "true or {flip_names (default true; false: onto the group itself), tolerance (m, default 0.001)}") ","
      P_STR("mirror_all", "+x or -x: the source side (no group)") ","
      P_BOOL("active", "true: make group the active one") ","
      P_NUM("topo", "from get_mesh: refuse if the mesh's elements changed")
      REQ("\"object\""), true, false, true, t_set_weights },
    { "get_weights", "Get vertex weights", "Without group: the vertex groups of a mesh (name, index, how many vertices, "
      "locked). With group: its weights as pairs [vertex, weight] of the vertices in it (weight above 0, and at least min), "
      "in vertex order, in pages: start, count, total, next. These are the weights that deform the mesh (with skin layers, "
      "their result; skin_layer names the layer set_weights writes).",
      S_OBJ P_STR("object", "mesh object name") "," P_STR("group", "vertex group name; left out: list the groups") ","
      P_NUM("start", "first pair of the page, default 0") "," P_NUM("count", "pairs per page, default 5000, at most 50000") ","
      P_NUM("min", "leave out weights below this") "," P_NUM("topo", "from get_mesh: refuse if the mesh's elements changed")
      REQ("\"object\""), false, false, false, t_get_weights },
    { "bind_mesh", "Bind a mesh to an armature", "Makes the mesh object a child of the armature (it stays where it is) with the "
      "Armature modifier and fills its vertex groups, one per deform bone (Ctrl+P, With Automatic Weights), in one undo step. "
      "weights: auto (default: bone heat over the surface, each vertex's weights sum to 1; takes a while on big meshes), "
      "envelope (the bones' envelopes), empty (only the groups, for set_weights) or keep (the weights the mesh has). Place the "
      "bones inside the mesh first (create_bones). Until auto ends nothing changes, and a mesh edited meanwhile is refused. "
      "unweighted_verts are the vertices no bone moves.",
      S_OBJ P_STR("mesh", "mesh object name") "," P_STR("armature", "armature object name") ","
      P_STR("weights", "auto (default), envelope, empty or keep") "," P_NUM("time_limit", "auto gives up after this many seconds, nothing changed: default 120, at most 900")
      REQ("\"mesh\",\"armature\""), true, false, false, t_bind_mesh },
    { "constraints", "Edit constraints", "Adds, changes, removes and applies the constraints of a pose bone (object: the "
      "armature, bone) or of an object, in one undo step, in the order apply, remove, set, add; names come from "
      "get_constraints. add entries: {type, name, fields}. Types: IK, COPY_LOCATION, COPY_ROTATION, COPY_SCALE, "
      "COPY_TRANSFORMS, DAMPED_TRACK, TRACK_TO, LOCKED_TRACK, STRETCH_TO, CHILD_OF, LIMIT_LOCATION, LIMIT_ROTATION, "
      "LIMIT_SCALE, LIMIT_DISTANCE, MAINTAIN_VOLUME, TRANSFORMATION, ARMATURE, ACTION, SPLINE_IK (IK, ARMATURE and SPLINE_IK "
      "only on bones). Fields: influence (0..1), enabled, owner_space and target_space (WORLD, POSE, LOCAL_WITH_PARENT, LOCAL, "
      "CUSTOM with space_object and, in an armature, space_bone). Target: target_bone (a bone of the same armature), or "
      "target_object (with target_bone when it is an armature); head_tail. IK: chain (bones counted from this one, 0: up to "
      "the root), pole_bone, pole_angle (degrees; if the knee or elbow turns away from the pole, try -90, 90 or 180), "
      "iterations, use_tail, stretch. IK target and pole must be bones outside the chain (no parent in it). COPY_*: axes "
      "(\"XYZ\"), invert, offset. LIMIT_*: axes (required: what is limited), min and max [x,y,z] (degrees for rotation). "
      "Tracks: track_axis (X..-Z), up_axis (TRACK_TO), lock_axis (LOCKED_TRACK). STRETCH_TO: volume, rest_length. "
      "CHILD_OF: set_inverse (default true when added: the owner stays where it is), channels {location, rotation, scale: axes "
      "taken}. LIMIT_DISTANCE: distance, mode (INSIDE, OUTSIDE, ON_SURFACE). MAINTAIN_VOLUME: free_axis, volume, volume_mode "
      "(STRICT, UNIFORM, SINGLE_AXIS). TRANSFORMATION: from and to (LOCATION, ROTATION, SCALE), from_min, from_max, to_min, "
      "to_max [x,y,z] (degrees on a ROTATION side), map (which target axis drives the owner's X, Y, Z, \"XYZ\"), "
      "extrapolate, mix (REPLACE, ADD, MULTIPLY, BEFORE, AFTER); usually with both spaces LOCAL. ARMATURE: targets [{bone, "
      "weight}] (up to 8). ACTION: action (made with set_keys action:\"name\", keys on the owner's channels), channel (of "
      "the target: location.x..scale.z), min, max (that channel's range), frame_start, frame_end, mix (BEFORE_SPLIT). "
      "SPLINE_IK, on the chain's last bone: controls (2 to 8 bones outside the chain, root to tip; the curve is a Bezier "
      "through their heads, no curve object), chain, y_scale (NONE, FIT_CURVE, BONE_ORIGINAL), xz_scale (NONE, "
      "BONE_ORIGINAL, INVERSE_PRESERVE, VOLUME_PRESERVE), even_divisions, use_control_rotation. More: COPY_ROTATION and "
      "COPY_TRANSFORMS mix; euler_order (COPY_ROTATION, LIMIT_ROTATION); COPY_SCALE power, uniform, add_scales; "
      "COPY_TRANSFORMS remove_shear; IK weight, orient_weight, use_location, use_rotation, solver (STANDARD, FABRIK); "
      "LIMIT_* affect_transform; LIMIT_ROTATION legacy; STRETCH_TO keep_axis (SWING, X, Z), volume_axes, bulge_min, "
      "bulge_max (null: none), bulge_smooth; TRACK_TO target_z. set: {name: {fields}}, name renames. apply puts "
      "a constraint's effect into the transform and removes it. A call that would make a dependency cycle changes nothing. "
      "Check an IK by moving its target with set_pose and reading posed_tail with get_bones.",
      S_OBJ P_STR("object", "object name (an armature, with bone)") "," P_STR("bone", "pose bone; left out: the object's stack") ","
      "\"add\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"{type, name, fields}\"},"
      P_ANY("set", "by constraint name: {fields to change}") ","
      "\"remove\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"constraint names\"},"
      "\"apply\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"constraint names to apply\"}"
      REQ("\"object\""), true, false, true, mcp_t_constraints },
    { "get_constraints", "Get constraints", "The constraint stack of a pose bone (object and bone) or of an object, in order, "
      "with each one's fields as constraints takes them (angles in degrees). Without bone, on an armature, bones holds the "
      "stacks of every constrained bone. dependency_cycles lists cycles the scene already has.",
      S_OBJ P_STR("object", "object name") "," P_STR("bone", "pose bone name") REQ("\"object\""), false, false, false,
      mcp_t_get_constraints },
    { "custom_props", "Edit custom properties", "Custom properties of an object or of a pose bone (object: the armature, bone): "
      "the sliders and switches of a rig, such as an IK/FK switch that drivers read. One owner per call, one undo step, in "
      "the order remove, set, add. add entries: {name, type (float, default; int or bool), value, default, min, max, "
      "soft_min, soft_max, description}; a switch from FK to IK: {name:\"ik_fk\", value:0, min:0, max:1}. set: {name: "
      "{value, default, min, max, soft_min, soft_max, description, name (renames, with its keys and drivers)}}. A value "
      "outside min..max is refused. A property a driver uses is not removed. A property does nothing by itself: drivers "
      "reads it (variable path prop:<name>). Animate it with set_keys, channel prop:<name>.",
      S_OBJ P_STR("object", "object name (an armature, with bone)") "," P_STR("bone", "pose bone; left out: the object's own") ","
      "\"add\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"{name, type, value, min, max, description}\"},"
      P_ANY("set", "by property name: {fields to change}") ","
      "\"remove\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"property names\"}"
      REQ("\"object\""), true, false, true, mcp_t_custom_props },
    { "get_custom_props", "Get custom properties", "The custom properties of an object or pose bone with their values and "
      "limits. Without bone, on an armature, bones holds the properties of every bone that has any.",
      S_OBJ P_STR("object", "object name") "," P_STR("bone", "pose bone name") REQ("\"object\""), false, false, false,
      mcp_t_get_custom_props },
    { "drivers", "Edit drivers", "Drivers compute a property from other values every time the scene is evaluated: IK/FK "
      "switches (constraint influence), corrective and face shape keys, twist bones, controls. Adds, changes and removes "
      "many in one call (one undo step), in the order remove, set, add. A property is {object (or scene:true), bone?, "
      "path}; the top object is the default. path: location.x, rotation.x (an object's Euler; a bone's quaternion, with "
      "rotation.w), rotation_euler.x (Euler bones only), scale.x, shape_key:<name>, prop:<custom property>, "
      "constraint:<name>.influence (or .enabled, .pole_angle...), modifier:<name>.<property> (Blender's name), or a data "
      "path: data.energy, hide_render, material_slots[0].material.node_tree.nodes[\"Principled BSDF\"].inputs[\"Roughness\"]"
      ".default_value, and with scene:true render.fps, view_settings.exposure. add: property + {expr (type expr) or type: "
      "sum, average, min, max; vars; enabled}. set: property + only the fields to change (vars replaces all). remove: "
      "property. vars: {name (default var), type: single_prop (default: path, with object and bone, default the driven "
      "ones) | transform {object, bone, transform: location.x..rotation.w..scale.avg, space: world (default), transform, "
      "local, pose; rot_mode: auto, quaternion, swing_twist_x|y|z, xyz...} | rot_diff or distance {targets: [{object, "
      "bone}, {object, bone}]}}. Values are the stored units: angles in radians (radians(), degrees() in expr). expr: "
      "Python-like math, variables and frame, a if c else b, clamp, min, max, lerp, smoothstep. An IK/FK switch: "
      "custom_props ik_fk, then {bone:\"shin.L\", path:\"constraint:IK.influence\", expr:\"s\", vars:[{name:\"s\", "
      "bone:\"hand_ik.L\", path:\"prop:ik_fk\"}]}. Everything is checked first; a dependency cycle changes nothing. A "
      "removed driver leaves the last value.",
      S_OBJ P_STR("object", "default object of the entries") ","
      "\"add\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"{object, bone, path, expr, type, vars, enabled}\"},"
      "\"set\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"{object, bone, path, fields to change}\"},"
      "\"remove\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"{object, bone, path}\"}"
      "},\"required\":[]}", true, false, true, mcp_t_drivers },
    { "get_drivers", "Get drivers", "The drivers of the scene, or of one object or bone, in pages: each with its path, "
      "type, expression, variables and their values, input (before the curve), value, and error when it fails. Check a rig "
      "with it after drivers.",
      S_OBJ P_STR("object", "only this object's") "," P_STR("bone", "only this bone's") "," P_BOOL("scene", "only the scene's") ","
      P_NUM("start", "first driver of the page") "," P_NUM("count", "default 100, at most 500") "}}", false, false, false,
      mcp_t_get_drivers },
    { "bone_shapes", "Set bone shapes", "How pose bones are drawn, for many bones in one call (one undo step): a rig's "
      "controls. set entries: {bone or bones:[names], fields}. Built-in shape: bone (none), circle, square, sphere, cube, "
      "diamond, arrows, cross; shape_scale (its size, relative to the bone's length), hide_bone (only the shape). Custom "
      "shape: object (a mesh or empty drawn in the bone's place, wins over the built-in one; \"\" removes; make the widget "
      "with create_mesh and hide it with set_data hide). For both: transform_bone (draw it at another bone's pose, \"\" its "
      "own), offset [x,y,z] in the bone's space, rotation [x,y,z] degrees, scale [x,y,z] or a number, scale_to_bone_length, "
      "wireframe (edges only), wire_width (1..16 pixels), color and pose_color (DEFAULT, THEME01..THEME20, or {normal, "
      "select, active}; the pose color wins unless DEFAULT). reset:true: a new bone's shape settings first (colors stay "
      "unless given). Everything is checked first. Giving a shape turns the armature's shapes overlay on (show_shapes). "
      "Shapes are drawn in the program's viewport only: render_view and render_image never show bones; check with "
      "get_bone_shapes.",
      S_OBJ P_STR("armature", "armature object name") ","
      "\"set\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"{bone or bones, fields}\"},"
      P_BOOL("show_shapes", "the armature draws its shapes")
      REQ("\"armature\""), true, false, true, mcp_t_bone_shapes },
    { "get_bone_shapes", "Get bone shapes", "The shapes and colors of an armature's bones: those not drawn as plain bones, "
      "or the bones asked for, in pages. object_found says the custom shape object exists.",
      S_OBJ P_STR("armature", "armature object name") ","
      "\"bones\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"only these\"},"
      P_NUM("start", "first of the page") "," P_NUM("count", "default 200, at most 2048")
      REQ("\"armature\""), false, false, false, mcp_t_get_bone_shapes },
};

McpToolTable mcp_tools_rig_table(void) {
    return (McpToolTable){ k_rig_tools, (int)(sizeof k_rig_tools / sizeof k_rig_tools[0]) };
}
