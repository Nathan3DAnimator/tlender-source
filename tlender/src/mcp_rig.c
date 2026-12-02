// The pure part of mcp_rig.h (MCP fase 2). F7a: bones sent in a batch (parse, validate, apply); F7c: the pose by channels
// (parse); F7d: the weights by vertex indices (apply).
#include "mcp_rig.h"

#include "mcp_tool_util.h"
#include "skin_layers.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MCP_RIG_MAX_COORD 1.0e7 // m (and degrees of roll): beyond it the number is a mistake

// --- "bones" ----------------------------------------------------------------------------------------------------------

static bool bone_name_arg(McpCall* c, const JsonValue* v, const char* key, uint32_t i, const char* field, bool empty_ok, char* out) {
    size_t len = v && v->type == JSON_STRING ? strlen(v->str) : 0;
    if (!v || v->type != JSON_STRING || (!len && !empty_ok) || len >= TL_BONE_NAME_LEN) {
        mcp_fail(c, "%s[%u].%s must be a bone name of 1 to %d bytes%s", key, i, field, TL_BONE_NAME_LEN - 1,
                 empty_ok ? " (\"\" or null: no parent)" : "");
        return false;
    }
    memcpy(out, v->str, len + 1);
    return true;
}

// head / tail: three numbers, taken to the armature's space.
static bool bone_point_arg(McpCall* c, const JsonValue* v, const char* key, uint32_t i, const char* field, const mat4* to_arm,
                           vec3* out) {
    bool ok = v->type == JSON_ARRAY && v->count == 3;
    for (int k = 0; ok && k < 3; k++) ok = v->items[k].type == JSON_NUMBER && fabs(v->items[k].num) <= MCP_RIG_MAX_COORD;
    if (ok) {
        vec3 p = v3((float)v->items[0].num, (float)v->items[1].num, (float)v->items[2].num);
        if (to_arm) p = mat4_mul_point(*to_arm, p);
        ok = fabsf(p.x) <= MCP_RIG_MAX_COORD && fabsf(p.y) <= MCP_RIG_MAX_COORD && fabsf(p.z) <= MCP_RIG_MAX_COORD;
        *out = p;
    }
    if (!ok) mcp_fail(c, "%s[%u].%s must be [x, y, z], three numbers within %g", key, i, field, MCP_RIG_MAX_COORD);
    return ok;
}

static bool bone_bool_arg(McpCall* c, const JsonValue* v, const char* key, uint32_t i, const char* field, bool* out) {
    if (v->type != JSON_TRUE && v->type != JSON_FALSE) {
        mcp_fail(c, "%s[%u].%s is true or false", key, i, field);
        return false;
    }
    *out = v->type == JSON_TRUE;
    return true;
}

static bool read_bone(McpCall* c, const JsonValue* v, const char* key, uint32_t i, const mat4* to_arm, McpBoneIn* b) {
    // roll_to and collection are read by create_bones itself (they are applied after mcp_bones_apply)
    static const char* const fields[] = { "name", "head", "tail", "roll", "parent", "connected", "deform", "roll_to", "collection" };
    if (v->type != JSON_OBJECT) {
        mcp_fail(c, "%s[%u] must be an object {name, head, tail, roll, parent, connected, deform}", key, i);
        return false;
    }
    for (uint32_t m = 0; m < v->count; m++) {
        bool known = false;
        for (int f = 0; f < 9 && !known; f++) known = strcmp(v->members[m].key, fields[f]) == 0;
        if (!known) {
            mcp_fail(c, "%s[%u] has an unknown field \"%.40s\": the fields are name, head, tail, roll, roll_to, parent, connected, "
                        "deform, collection", key, i, v->members[m].key);
            return false;
        }
    }
    memset(b, 0, sizeof *b);
    b->existing = -1;
    if (!bone_name_arg(c, json_get(v, "name"), key, i, "name", false, b->name)) return false;
    const JsonValue* x = json_get(v, "head");
    if (x) {
        if (!bone_point_arg(c, x, key, i, "head", to_arm, &b->head)) return false;
        b->has_head = true;
    }
    x = json_get(v, "tail");
    if (x) {
        if (!bone_point_arg(c, x, key, i, "tail", to_arm, &b->tail)) return false;
        b->has_tail = true;
    }
    x = json_get(v, "roll");
    if (x) {
        if (x->type != JSON_NUMBER || !(fabs(x->num) <= MCP_RIG_MAX_COORD)) {
            mcp_fail(c, "%s[%u].roll is a number of degrees", key, i);
            return false;
        }
        b->roll = (float)(x->num * (3.14159265358979323846 / 180.0));
        b->has_roll = true;
    }
    x = json_get(v, "parent");
    if (x) {
        if (x->type != JSON_NULL && !bone_name_arg(c, x, key, i, "parent", true, b->parent)) return false;
        b->has_parent = true;
    }
    x = json_get(v, "connected");
    if (x) {
        if (!bone_bool_arg(c, x, key, i, "connected", &b->connected)) return false;
        b->has_connected = true;
    }
    x = json_get(v, "deform");
    if (x) {
        if (!bone_bool_arg(c, x, key, i, "deform", &b->deform)) return false;
        b->has_deform = true;
    }
    return true;
}

bool mcp_arg_bones(McpCall* c, const char* key, const mat4* to_arm, McpBoneIn** out, int* n) {
    *out = NULL;
    *n = 0;
    const JsonValue* v = mcp_arg(c, key);
    if (!v || v->type != JSON_ARRAY || !v->count) {
        mcp_fail(c, "\"%s\" must be a list of bones {name, head, tail, roll, parent, connected, deform}", key);
        return false;
    }
    if (v->count > MCP_RIG_MAX_BONES) {
        mcp_fail(c, "\"%s\" has %u bones: at most %d per call", key, v->count, MCP_RIG_MAX_BONES);
        return false;
    }
    McpBoneIn* in = malloc(sizeof *in * v->count);
    if (!in) {
        mcp_fail(c, "out of memory");
        return false;
    }
    for (uint32_t i = 0; i < (uint32_t)v->count; i++)
        if (!read_bone(c, &v->items[i], key, i, to_arm, &in[i])) {
            free(in);
            return false;
        }
    *out = in;
    *n = (int)v->count;
    return true;
}

// --- Validation -------------------------------------------------------------------------------------------------------

// A bone of the armature as it would be after the call: the armature's first, then the new ones in the list's order.
typedef struct AfterBone {
    const char* name;
    vec3 head, tail;
    int parent;      // index here, -1
    int entry;       // its entry in the list, -1
    bool connected, removed;
    bool tail_moved; // an existing bone given another tail: its connected children follow
    bool strict;     // the call says where it hangs (head, a new parent, connected turned on): it must be on the tail
} AfterBone;

static int entry_named(const McpBoneIn* in, int n, const char* name) {
    for (int i = 0; i < n; i++)
        if (strcmp(in[i].name, name) == 0) return i;
    return -1;
}

static bool same_point(vec3 a, vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

static bool check_after(const Armature* a, McpBoneIn* in, int n, const char* const* remove, int nremove, AfterBone* v, int* of_entry,
                        char* msg, size_t cap) {
    int old = a->bone_count, total = old, removed = 0;
    for (int i = 0; i < old; i++) {
        const Bone* b = &a->bones[i];
        v[i] = (AfterBone){ b->name, b->head, b->tail, b->parent < old ? b->parent : -1, -1, b->connected, false, false, false };
    }
    for (int r = 0; r < nremove; r++) {
        int i = armature_find_bone(a, remove[r]);
        if (i < 0) {
            snprintf(msg, cap, "remove[%d]: the armature has no bone \"%.63s\" (get_bones has the names)", r, remove[r]);
            return false;
        }
        if (!v[i].removed) removed++;
        v[i].removed = true;
    }
    // names: one entry each; which are edits and which are new
    for (int e = 0; e < n; e++) {
        McpBoneIn* b = &in[e];
        if (!b->name[0] || !memchr(b->name, '\0', TL_BONE_NAME_LEN)) {
            snprintf(msg, cap, "bones[%d].name must be a bone name of 1 to %d bytes", e, TL_BONE_NAME_LEN - 1);
            return false;
        }
        int twin = entry_named(in, e, b->name);
        if (twin >= 0) {
            snprintf(msg, cap, "bones[%d] repeats the name \"%s\" of bones[%d]: bone names are unique, put all of a bone in one entry or "
                     "give the new one another name", e, b->name, twin);
            return false;
        }
        b->existing = armature_find_bone(a, b->name);
        if (b->existing >= 0) {
            AfterBone* x = &v[b->existing];
            if (x->removed) {
                snprintf(msg, cap, "bones[%d] \"%s\" is in \"remove\" too: edit it or remove it, not both", e, b->name);
                return false;
            }
            x->entry = e;
            of_entry[e] = b->existing;
        } else {
            if (!b->has_head || !b->has_tail) {
                snprintf(msg, cap, "bones[%d] \"%s\" is a new bone (the armature has no bone of that name): give head and tail", e, b->name);
                return false;
            }
            v[total] = (AfterBone){ b->name, b->head, b->tail, -1, e, false, false, false, false };
            of_entry[e] = total++;
        }
    }
    if (total > old && total - removed > MCP_RIG_MAX_BONES) {
        snprintf(msg, cap, "the armature would have %d bones: at most %d", total - removed, MCP_RIG_MAX_BONES);
        return false;
    }
    // the children of a removed bone go to the first parent that stays, loose (armature_delete_selected)
    for (int i = 0; i < old; i++) {
        int p = v[i].parent, guard = 0;
        while (p >= 0 && v[p].removed && guard++ <= old) p = v[p].parent;
        if (p != v[i].parent) v[i].connected = false;
        v[i].parent = p;
    }
    for (int e = 0; e < n; e++) {
        const McpBoneIn* b = &in[e];
        AfterBone* x = &v[of_entry[e]];
        int was = x->parent;
        bool hung = x->connected;
        if (b->has_head) x->head = b->head;
        if (b->has_tail) {
            x->tail_moved = b->existing >= 0 && !same_point(x->tail, b->tail);
            x->tail = b->tail;
        }
        if (b->has_parent) {
            int p = -1;
            if (b->parent[0]) {
                int pe = entry_named(in, n, b->parent); // every entry already has its place (the names loop)
                p = pe >= 0 ? of_entry[pe] : armature_find_bone(a, b->parent);
                if (p < 0) {
                    snprintf(msg, cap, "bones[%d].parent \"%s\" is not a bone of the armature or of this list (get_bones has the names)", e,
                             b->parent);
                    return false;
                }
                if (p < old && v[p].removed) {
                    snprintf(msg, cap, "bones[%d].parent \"%s\" is in \"remove\": give a parent that stays, or \"\"", e, b->parent);
                    return false;
                }
            }
            x->parent = p;
        }
        x->connected = b->has_connected ? b->connected : x->parent >= 0 && x->connected;
        if (x->connected && x->parent < 0) {
            snprintf(msg, cap, "bones[%d] \"%s\" is connected but has no parent: a connected bone needs a parent, give one or connected:false",
                     e, b->name);
            return false;
        }
        x->strict = b->has_head || x->parent != was || !hung;
    }
    // a new loop has a listed bone in it
    for (int e = 0; e < n; e++) {
        int k = of_entry[e], j = v[k].parent;
        for (int guard = 0; j >= 0 && guard <= total; guard++, j = v[j].parent) {
            if (j != k) continue;
            snprintf(msg, cap, "bones[%d] \"%s\" would be its own ancestor (a cycle through its parent \"%s\"): give one bone of that chain "
                     "another parent, or \"\" (root)", e, in[e].name, v[v[k].parent].name);
            return false;
        }
    }
    for (int k = 0; k < total; k++) {
        AfterBone* x = &v[k];
        if (x->removed) continue;
        bool follows = false;
        if (x->connected && x->parent >= 0) {
            const AfterBone* p = &v[x->parent];
            if (x->entry >= 0 && x->strict) {
                float d = v3_len(v3_sub(x->head, p->tail));
                if (!(d <= MCP_RIG_CONNECT_EPS)) {
                    snprintf(msg, cap, "bones[%d] \"%s\" is connected but its head is %.3g m from \"%s\"'s tail: give the same point or "
                             "connected:false", x->entry, x->name, d, p->name);
                    return false;
                }
                x->head = p->tail;
            } else if (p->tail_moved) { // Edit Mode: a connected head stays on the parent's tail
                x->head = p->tail;
                follows = true;
            }
        }
        if (x->entry < 0 && !follows) continue; // untouched: an imported short bone stays
        float len = v3_len(v3_sub(x->tail, x->head));
        if (len >= MCP_RIG_MIN_LENGTH) continue;
        if (x->entry >= 0)
            snprintf(msg, cap, "bones[%d] \"%s\" would be %.3g m long: a bone needs at least %g m from head to tail, give another head or "
                     "tail", x->entry, x->name, len, MCP_RIG_MIN_LENGTH);
        else
            snprintf(msg, cap, "\"%s\" would be %.3g m long (at least %g m): it is connected to \"%s\", so its head follows that tail; give "
                     "\"%s\" another tail too, or connected:false", x->name, len, MCP_RIG_MIN_LENGTH, v[x->parent].name, x->name);
        return false;
    }
    return true;
}

bool mcp_bones_validate(const Armature* a, McpBoneIn* in, int n, const char* const* remove, int nremove, char* msg, size_t cap) {
    size_t slots = (size_t)a->bone_count + (size_t)n;
    AfterBone* v = malloc(sizeof *v * (slots ? slots : 1));
    int* of_entry = malloc(sizeof *of_entry * (size_t)(n ? n : 1));
    bool ok = v && of_entry;
    if (!ok) snprintf(msg, cap, "out of memory");
    else ok = check_after(a, in, n, remove, nremove, v, of_entry, msg, cap);
    free(v);
    free(of_entry);
    return ok;
}

// --- Apply ------------------------------------------------------------------------------------------------------------

static bool remove_bones(Armature* a, const char* const* remove, int nremove) {
    int old = a->bone_count;
    bool* kept = malloc(sizeof *kept * (size_t)(old ? old : 1)); // the person's selection
    bool* gone = calloc((size_t)(old ? old : 1), sizeof *gone);
    bool ok = kept && gone;
    if (ok) {
        for (int r = 0; r < nremove; r++) {
            int i = armature_find_bone(a, remove[r]);
            if (i >= 0) gone[i] = true;
        }
        for (int i = 0; i < old; i++) {
            kept[i] = a->bones[i].select;
            a->bones[i].select = gone[i];
        }
        ok = armature_delete_selected(a) > 0;
        for (int i = 0, w = 0; i < old; i++) {
            if (!ok) a->bones[i].select = kept[i];
            else if (!gone[i]) a->bones[w++].select = kept[i];
        }
    }
    free(kept);
    free(gone);
    return ok;
}

enum { MOVED_TAIL = 1, GIVEN_HEAD = 2 };

bool mcp_bones_apply(Armature* a, const McpBoneIn* in, int n, const char* const* remove, int nremove) {
    if (nremove && !remove_bones(a, remove, nremove)) return false;
    // new bones: added under a name nobody has (armature_add_bone renames "x.001" when "x" is free), then named
    for (int e = 0; e < n; e++) {
        if (in[e].existing >= 0) continue;
        char tmp[32];
        snprintf(tmp, sizeof tmp, "\x01mcp%d", e);
        int i = armature_add_bone(a, tmp, in[e].head, in[e].tail);
        if (i < 0) return false;
        snprintf(a->bones[i].name, sizeof a->bones[i].name, "%s", in[e].name);
    }
    int count = a->bone_count;
    uint8_t* flags = calloc((size_t)(count ? count : 1), 1);
    int* at = malloc(sizeof *at * (size_t)(n ? n : 1));
    int* parent = malloc(sizeof *parent * (size_t)(n ? n : 1));
    bool* hang = malloc(sizeof *hang * (size_t)(n ? n : 1));
    bool ok = flags && at && parent && hang;
    for (int e = 0; ok && e < n; e++) {
        const McpBoneIn* x = &in[e];
        at[e] = armature_find_bone(a, x->name);
        if (at[e] < 0) {
            ok = false;
            break;
        }
        Bone* b = &a->bones[at[e]];
        if (x->has_head) {
            b->head = x->head;
            flags[at[e]] |= GIVEN_HEAD;
        }
        if (x->has_tail) {
            if (x->existing >= 0 && !same_point(b->tail, x->tail)) flags[at[e]] |= MOVED_TAIL;
            b->tail = x->tail;
        }
        if (x->has_roll) b->roll = x->roll;
        if (x->has_deform) b->deform = x->deform;
    }
    // the parents in two passes: first every listed one comes off, so the list's order never makes a passing cycle
    for (int e = 0; ok && e < n; e++) {
        if (!in[e].has_parent && !in[e].has_connected) continue;
        const Bone* b = &a->bones[at[e]];
        parent[e] = !in[e].has_parent ? b->parent : in[e].parent[0] ? armature_find_bone(a, in[e].parent) : -1;
        hang[e] = in[e].has_connected ? in[e].connected : parent[e] >= 0 && b->connected;
    }
    for (int e = 0; ok && e < n; e++)
        if (in[e].has_parent) a->bones[at[e]].parent = -1;
    for (int e = 0; ok && e < n; e++)
        if (in[e].has_parent || in[e].has_connected) ok = armature_set_bone_parent(a, at[e], parent[e], hang[e]);
    // connected heads on their parents' tails
    for (int i = 0; ok && i < count; i++) {
        Bone* b = &a->bones[i];
        if (b->connected && b->parent >= 0 && ((flags[b->parent] & MOVED_TAIL) || (flags[i] & GIVEN_HEAD)))
            b->head = a->bones[b->parent].tail;
    }
    free(flags);
    free(at);
    free(parent);
    free(hang);
    if (!ok) return false;
    a->revision++;
    armature_update(a);
    return true;
}

// --- Pose -------------------------------------------------------------------------------------------------------------

// "location" / "scale": three numbers; scale also one number for all three.
static bool pose_vec3_arg(McpCall* c, const JsonValue* v, const char* bone, const char* field, bool uniform, vec3* out) {
    double d[3] = { 0 };
    bool one = uniform && v->type == JSON_NUMBER;
    bool ok = one || (v->type == JSON_ARRAY && v->count == 3);
    for (int k = 0; ok && k < 3; k++) {
        const JsonValue* x = one ? v : &v->items[k];
        ok = x->type == JSON_NUMBER && fabs(x->num) <= MCP_RIG_MAX_COORD;
        if (ok) d[k] = x->num;
    }
    if (ok) *out = v3((float)d[0], (float)d[1], (float)d[2]);
    else
        mcp_fail(c, "bones.\"%.63s\".%s must be [x, y, z], three numbers within %g%s", bone, field, MCP_RIG_MAX_COORD,
                 uniform ? " (or one number for all three)" : "");
    return ok;
}

// The quaternion [w,x,y,z] (normalized), or Euler XYZ in degrees turned into one.
static bool pose_rotation_arg(McpCall* c, const JsonValue* v, const char* bone, bool euler, float* quat) {
    int n = euler ? 3 : 4;
    double d[4] = { 0 };
    bool ok = v->type == JSON_ARRAY && v->count == (uint32_t)n;
    for (int k = 0; ok && k < n; k++) {
        ok = v->items[k].type == JSON_NUMBER && fabs(v->items[k].num) <= MCP_RIG_MAX_COORD;
        if (ok) d[k] = v->items[k].num;
    }
    if (!ok) {
        mcp_fail(c, euler ? "bones.\"%.63s\".rotation_euler must be [x, y, z] in degrees"
                          : "bones.\"%.63s\".rotation must be the quaternion [w, x, y, z] (degrees go on rotation_euler)",
                 bone);
        return false;
    }
    if (euler) {
        const double rad = 3.14159265358979323846 / 180.0;
        quat_from_mat4(mat4_euler_xyz(v3((float)(d[0] * rad), (float)(d[1] * rad), (float)(d[2] * rad))), quat);
        return true;
    }
    double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2] + d[3] * d[3]);
    if (!(len > 1e-6)) {
        mcp_fail(c, "bones.\"%.63s\".rotation is the zero quaternion ([1,0,0,0] is no rotation)", bone);
        return false;
    }
    for (int k = 0; k < 4; k++) quat[k] = (float)(d[k] / len);
    return true;
}

static bool read_pose(McpCall* c, const JsonValue* v, const char* bone, McpPoseIn* p) {
    static const char* const fields[] = { "location", "rotation", "rotation_euler", "scale" };
    if (v->type != JSON_OBJECT || !v->count) {
        mcp_fail(c, "bones.\"%.63s\" must be an object with location, rotation [w,x,y,z] or rotation_euler (degrees), and/or scale",
                 bone);
        return false;
    }
    for (uint32_t m = 0; m < v->count; m++) {
        bool known = false;
        for (int f = 0; f < 4 && !known; f++) known = strcmp(v->members[m].key, fields[f]) == 0;
        if (!known) {
            mcp_fail(c, "bones.\"%.63s\" has an unknown field \"%.40s\": the fields are location, rotation, rotation_euler, scale", bone,
                     v->members[m].key);
            return false;
        }
    }
    const JsonValue* x = json_get(v, "location");
    if (x) {
        if (!pose_vec3_arg(c, x, bone, "location", false, &p->loc)) return false;
        p->has_loc = true;
    }
    const JsonValue* quat = json_get(v, "rotation");
    const JsonValue* euler = json_get(v, "rotation_euler");
    if (quat && euler) {
        mcp_fail(c, "bones.\"%.63s\": give rotation or rotation_euler, not both", bone);
        return false;
    }
    if (quat || euler) {
        if (!pose_rotation_arg(c, quat ? quat : euler, bone, !quat, p->quat)) return false;
        p->has_rot = true;
    }
    x = json_get(v, "scale");
    if (x) {
        if (!pose_vec3_arg(c, x, bone, "scale", true, &p->scale)) return false;
        p->has_scale = true;
    }
    return true;
}

bool mcp_arg_pose(McpCall* c, const char* key, const Armature* a, McpPoseIn** out, int* n) {
    *out = NULL;
    *n = 0;
    const JsonValue* v = mcp_arg(c, key);
    if (!v) return true;
    if (v->type != JSON_OBJECT) {
        mcp_fail(c, "\"%s\" is an object by bone name: {\"name\": {location, rotation or rotation_euler, scale}}", key);
        return false;
    }
    if (v->count > MCP_RIG_MAX_BONES) {
        mcp_fail(c, "\"%s\" has %u bones: at most %d per call", key, v->count, MCP_RIG_MAX_BONES);
        return false;
    }
    if (!v->count) return true;
    McpPoseIn* in = calloc(v->count, sizeof *in);
    uint8_t* seen = calloc(a->bone_count ? (size_t)a->bone_count : 1, 1);
    bool ok = in && seen;
    if (!ok) mcp_fail(c, "out of memory");
    for (uint32_t i = 0; ok && i < v->count; i++) {
        const char* name = v->members[i].key;
        int b = armature_find_bone(a, name);
        if (b < 0) {
            mcp_fail(c, "%s: the armature has no bone \"%.63s\" (get_bones has the names)", key, name);
            ok = false;
        } else if (seen[b]) {
            mcp_fail(c, "%s names the bone \"%.63s\" twice: put all of a bone in one entry", key, name);
            ok = false;
        } else {
            seen[b] = 1;
            in[i].bone = b;
            ok = read_pose(c, &v->members[i].value, name, &in[i]);
        }
    }
    free(seen);
    if (!ok) {
        free(in);
        return false;
    }
    *out = in;
    *n = (int)v->count;
    return true;
}

// --- Weights ----------------------------------------------------------------------------------------------------------

#define WEIGHT_LOCK_CACHE 256 // groups whose lock is looked up once (more than that without memory: looked up each time)

uint32_t mcp_weights_apply(Mesh* m, int g, const uint32_t* verts, uint32_t n, const float* w, float value, int mode,
                           bool normalize) {
    if (g < 0 || g >= m->vgroup_count) return 0;
    SkinLockGuard guard;
    skin_tool_begin(m, &guard); // with layers, the groups hold the active layer's own weights from here to the end
    int groups = m->vgroup_count;
    uint8_t small[WEIGHT_LOCK_CACHE];
    uint8_t* locked = NULL;
    if (normalize) {
        locked = groups <= WEIGHT_LOCK_CACHE ? small : malloc((size_t)groups);
        for (int h = 0; locked && h < groups; h++) locked[h] = skin_group_locked(m, h);
    }
    uint32_t count = verts ? n : m->vert_count, changed = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t v = verts ? verts[i] : i;
        float old = m->vgroups[g].w[v];
        float x = clampf(w ? w[i] : value, 0.0f, 1.0f);
        float set = mode == MCP_W_REPLACE ? x : mode == MCP_W_ADD ? old + x : mode == MCP_W_SUBTRACT ? old - x : 0.0f;
        set = clampf(set, 0.0f, 1.0f);
        if (!normalize) {
            changed += set != old;
            m->vgroups[g].w[v] = set;
            continue;
        }
        // mesh_weights_normalize of this vertex, the locked groups kept: the others fill what they leave of 1
        float kept = 0.0f, sum = 0.0f;
        for (int h = 0; h < groups; h++) {
            float cur = h == g ? set : m->vgroups[h].w[v];
            if (locked ? locked[h] : skin_group_locked(m, h)) kept += cur;
            else sum += cur;
        }
        float room = clampf(1.0f - kept, 0.0f, 1.0f);
        bool scale = sum > 0.0f && fabsf(sum - room) >= 1e-6f, differs = false;
        for (int h = 0; h < groups; h++) {
            float was = m->vgroups[h].w[v], cur = h == g ? set : was;
            if (scale && !(locked ? locked[h] : skin_group_locked(m, h))) cur = clampf(cur / sum * room, 0.0f, 1.0f);
            if (cur != was) {
                m->vgroups[h].w[v] = cur;
                differs = true;
            }
        }
        changed += differs;
    }
    if (locked != small) free(locked);
    skin_tool_end(m, &guard, false);
    mesh_weights_changed(m);
    return changed;
}
