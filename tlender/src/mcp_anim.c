// The animation core of the MCP tools (mcp_anim.h). MCP fase 2, F6a: the pose kept while the scene is seen at another
// frame. F6b: the channels, the keys parsed and written. F6d: the key edits.
#include "mcp_anim.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature.h"
#include "mcp_tool_util.h"
#include "scene.h"
#include "shapekey.h"

static void pose_counts(const Scene* s, int* bones, int* keys) {
    int b = 0, k = 0;
    for (int i = 0; i < s->armature_cap; i++)
        if (s->armatures[i].used) b += s->armatures[i].bone_count;
    for (int i = 0; i < s->mesh_cap; i++)
        if (s->meshes[i].used && s->meshes[i].sk) k += s->meshes[i].sk->count;
    *bones = b;
    *keys = k;
}

static void put3(float* f, vec3 v) { f[0] = v.x, f[1] = v.y, f[2] = v.z; }

bool mcp_pose_save(const Scene* s, McpPoseSave* out) {
    memset(out, 0, sizeof *out);
    out->object_count = s->object_count;
    pose_counts(s, &out->bone_total, &out->key_total);
    out->obj = malloc(sizeof *out->obj * 9 * (size_t)(out->object_count + 1));
    out->bone = malloc(sizeof *out->bone * 10 * (size_t)(out->bone_total + 1));
    out->key = malloc(sizeof *out->key * (size_t)(out->key_total + 1));
    if (!out->obj || !out->bone || !out->key) {
        mcp_pose_free(out);
        return false;
    }
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        put3(out->obj + 9 * i, o->loc);
        put3(out->obj + 9 * i + 3, o->rot);
        put3(out->obj + 9 * i + 6, o->scale);
    }
    float* f = out->bone;
    for (int i = 0; i < s->armature_cap; i++) {
        if (!s->armatures[i].used) continue;
        for (int k = 0; k < s->armatures[i].bone_count; k++, f += 10) {
            const Bone* b = &s->armatures[i].bones[k];
            put3(f, b->loc);
            memcpy(f + 3, b->quat, sizeof b->quat);
            put3(f + 7, b->scale);
        }
    }
    f = out->key;
    for (int i = 0; i < s->mesh_cap; i++) {
        if (!s->meshes[i].used || !s->meshes[i].sk) continue;
        for (int k = 0; k < s->meshes[i].sk->count; k++) *f++ = s->meshes[i].sk->keys[k].value;
    }
    return true;
}

void mcp_pose_restore(Scene* s, const McpPoseSave* p) {
    int bones = 0, keys = 0;
    pose_counts(s, &bones, &keys);
    if (!p->obj || s->object_count != p->object_count || bones != p->bone_total || keys != p->key_total) return;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        const float* f = p->obj + 9 * i;
        o->loc = v3(f[0], f[1], f[2]);
        o->rot = v3(f[3], f[4], f[5]);
        o->scale = v3(f[6], f[7], f[8]);
    }
    const float* f = p->bone;
    for (int i = 0; i < s->armature_cap; i++) {
        if (!s->armatures[i].used) continue;
        for (int k = 0; k < s->armatures[i].bone_count; k++, f += 10) {
            Bone* b = &s->armatures[i].bones[k];
            b->loc = v3(f[0], f[1], f[2]);
            memcpy(b->quat, f + 3, sizeof b->quat);
            b->scale = v3(f[7], f[8], f[9]);
        }
    }
    f = p->key;
    for (int i = 0; i < s->mesh_cap; i++) {
        if (!s->meshes[i].used || !s->meshes[i].sk) continue;
        for (int k = 0; k < s->meshes[i].sk->count; k++) s->meshes[i].sk->keys[k].value = *f++;
    }
}

void mcp_pose_free(McpPoseSave* p) {
    free(p->obj);
    free(p->bone);
    free(p->key);
    memset(p, 0, sizeof *p);
}

// --- A channel named by the AI --------------------------------------------------------------------------------------

#define ANIM_CHANNEL_HELP "location, rotation, scale (one axis: location.x...), shape_key:<name>, prop:<name>; bones also rotation.w and rotation_euler"

// The names that exist, for the errors that teach ("it has: Bone, Hand").
static void list_names(char* out, size_t cap, int count, const char* (*name)(const void*, int), const void* from) {
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; i < count && i < 12 && n + 2 < cap; i++)
        n += (size_t)snprintf(out + n, cap - n, "%s%s", i ? ", " : "", name(from, i));
    if (count > 12 && n + 5 < cap) snprintf(out + n, cap - n, ", ...");
}
static const char* bone_name_at(const void* a, int i) { return ((const Armature*)a)->bones[i].name; }
static const char* key_name_at(const void* sk, int i) { return ((const ShapeKeys*)sk)->keys[i + 1].name; } // not the Basis

// "location", "rotation.x"...: the group and axis of t, and its channels. False after mcp_fail.
static bool transform_channel(McpCall* c, const char* channel, McpAnimTarget* t) {
    static const char* const bases[] = { "location", "rotation", "rotation_euler", "scale" };
    static const int groups[] = { MCP_AG_LOCATION, MCP_AG_ROTATION, MCP_AG_ROTATION_EULER, MCP_AG_SCALE };
    const char* dot = strchr(channel, '.');
    size_t len = dot ? (size_t)(dot - channel) : strlen(channel);
    int g = -1;
    for (int i = 0; i < 4; i++)
        if (strlen(bases[i]) == len && strncmp(channel, bases[i], len) == 0) g = groups[i];
    int axis = -1;
    if (g >= 0 && dot) {
        static const char* const axes = "xyzw";
        const char* at = dot[1] && !dot[2] ? strchr(axes, dot[1]) : NULL;
        if (!at) g = -1;
        else axis = (int)(at - axes);
    }
    bool bone = t->kind == MCP_AK_BONE;
    if (g < 0 || (axis == 3 && g != MCP_AG_ROTATION)) {
        mcp_fail(c, "channel: " ANIM_CHANNEL_HELP " (got \"%s\")", channel);
        return false;
    }
    if (!bone && axis == 3) {
        mcp_fail(c, "rotation.w is a bone channel: object rotation is Euler (rotation.x/y/z, degrees)");
        return false;
    }
    if (!bone && g == MCP_AG_ROTATION_EULER) {
        mcp_fail(c, "rotation_euler is a bone channel: object rotation is already Euler, use \"rotation\" (degrees)");
        return false;
    }
    if (g == MCP_AG_ROTATION_EULER && axis >= 0) {
        mcp_fail(c, "rotation_euler writes the four quaternion curves together: give the three degrees on \"rotation_euler\" "
                    "(one curve alone is rotation.w/x/y/z, a quaternion component)");
        return false;
    }
    t->group = g;
    t->axis = axis;
    static const int loc[] = { CH_LOC_X, CH_LOC_Y, CH_LOC_Z }, rot[] = { CH_ROT_X, CH_ROT_Y, CH_ROT_Z, CH_ROT_W },
                     scale[] = { CH_SCALE_X, CH_SCALE_Y, CH_SCALE_Z }, quat[] = { CH_ROT_W, CH_ROT_X, CH_ROT_Y, CH_ROT_Z };
    const int* from = g == MCP_AG_LOCATION ? loc : g == MCP_AG_SCALE ? scale : rot;
    if (axis >= 0) {
        t->curve_count = 1;
        t->channels[0] = from[axis];
        return true;
    }
    bool four = bone && (g == MCP_AG_ROTATION || g == MCP_AG_ROTATION_EULER);
    t->curve_count = four ? 4 : 3;
    memcpy(t->channels, four ? quat : from, sizeof(int) * (size_t)t->curve_count);
    return true;
}

int mcp_anim_target(McpCall* c, const Scene* s, const char* channel, bool allow_all, McpAnimTarget* out) {
    McpAnimTarget t;
    memset(&t, 0, sizeof t);
    t.bone = t.shape_key = t.axis = -1;
    if (mcp_need_object(c, "object", &t.object)) return 1;
    const Object* o = &s->objects[t.object];
    const JsonValue* bone = mcp_arg(c, "bone");
    if (bone && bone->type != JSON_STRING) {
        mcp_fail(c, "\"bone\" is a bone's name (text)");
        return 1;
    }
    if (bone && bone->str[0]) {
        const Armature* a = o->type == OBJ_ARMATURE && o->armature >= 0 && o->armature < s->armature_cap && s->armatures[o->armature].used
                                ? &s->armatures[o->armature]
                                : NULL;
        if (!a) {
            mcp_fail(c, "\"%s\" is not an armature: leave \"bone\" out (bone channels are keyed on the armature object)", o->name);
            return 1;
        }
        for (int i = 0; i < a->bone_count && t.bone < 0; i++)
            if (strcmp(a->bones[i].name, bone->str) == 0) t.bone = i;
        if (t.bone < 0) {
            char names[400];
            list_names(names, sizeof names, a->bone_count, bone_name_at, a);
            mcp_fail(c, "\"%s\" has no bone \"%s\" (get_bones lists them; it has: %s)", o->name, bone->str, names);
            return 1;
        }
        t.kind = MCP_AK_BONE;
        snprintf(t.bone_name, sizeof t.bone_name, "%s", a->bones[t.bone].name);
    }
    if (!channel || !channel[0]) {
        if (!allow_all) {
            mcp_fail(c, "\"channel\" is required: " ANIM_CHANNEL_HELP);
            return 1;
        }
        t.group = MCP_AG_ALL;
    } else if (strncmp(channel, "shape_key:", 10) == 0) {
        const char* name = channel + 10;
        const Mesh* m = o->type == OBJ_MESH && o->mesh >= 0 && o->mesh < s->mesh_cap ? &s->meshes[o->mesh] : NULL;
        if (t.kind == MCP_AK_BONE || !m) {
            mcp_fail(c, "shape_key: is a channel of a mesh object, without \"bone\"");
            return 1;
        }
        int k = shapekey_find(m, name);
        if (k == 0) {
            mcp_fail(c, "the Basis has no value to key (\"%s\" is the reference shape): key one of the other shape keys", name);
            return 1;
        }
        if (k < 0) {
            char names[600] = "";
            if (m->sk && m->sk->count > 1) list_names(names, sizeof names, m->sk->count - 1, key_name_at, m->sk);
            mcp_fail(c, "\"%s\" has no shape key \"%s\" (shape_keys add)%s%s", o->name, name, names[0] ? "; it has: " : "", names);
            return 1;
        }
        t.kind = MCP_AK_SHAPE_KEY;
        t.shape_key = k;
        t.group = MCP_AG_VALUE;
        t.curve_count = 1;
        t.channels[0] = CH_PROP;
        shapekey_value_path(m->sk->keys[k].name, t.prop, sizeof t.prop);
    } else if (strncmp(channel, "prop:", 5) == 0) {
        const char* name = channel + 5;
        if (!name[0] || strlen(name) >= sizeof t.prop) {
            mcp_fail(c, "prop:<name> takes a name of 1 to %d characters", TL_CURVE_PROP_LEN - 1);
            return 1;
        }
        if (strncmp(name, "key_blocks[", 11) == 0) {
            mcp_fail(c, "a shape key's value is the channel \"shape_key:<name>\"");
            return 1;
        }
        t.kind = MCP_AK_PROP;
        t.bone = -1; // McpAnimTarget.bone is only a MCP_AK_BONE's; bone_name still says whose property it is
        t.group = MCP_AG_VALUE;
        t.curve_count = 1;
        t.channels[0] = CH_PROP;
        snprintf(t.prop, sizeof t.prop, "%s", name);
    } else if (!transform_channel(c, channel, &t)) {
        return 1;
    }
    *out = t;
    return 0;
}

bool mcp_anim_curve_matches(const McpAnimTarget* t, const FCurve* f) {
    if (strcmp(f->bone, t->bone_name) != 0) return false;
    if (t->group == MCP_AG_ALL) return true;
    for (int i = 0; i < t->curve_count; i++)
        if (f->channel == t->channels[i]) return f->channel != CH_PROP || strcmp(f->prop, t->prop) == 0;
    return false;
}

void mcp_anim_curve_name(const FCurve* f, bool bone, char* out, size_t cap) {
    static const char* const names[CH_COUNT] = { "location.x", "location.y", "location.z", "rotation.x", "rotation.y", "rotation.z",
                                                 "scale.x",    "scale.y",    "scale.z",    "rotation.w", "" };
    if (f->channel == CH_PROP) {
        char key[TL_CURVE_PROP_LEN];
        if (!bone && shapekey_parse_value_path(f->prop, key, sizeof key)) snprintf(out, cap, "shape_key:%s", key);
        else snprintf(out, cap, "prop:%s", f->prop);
    } else {
        snprintf(out, cap, "%s", f->channel >= 0 && f->channel < CH_COUNT ? names[f->channel] : "?");
    }
}

// --- Enumerations by Blender's names ----------------------------------------------------------------------------------

static const char* const k_interps[INTERP_COUNT] = { [INTERP_BEZIER] = "BEZIER", [INTERP_LINEAR] = "LINEAR",
    [INTERP_CONSTANT] = "CONSTANT", [INTERP_SINE] = "SINE", [INTERP_QUAD] = "QUAD", [INTERP_CUBIC] = "CUBIC",
    [INTERP_QUART] = "QUART", [INTERP_QUINT] = "QUINT", [INTERP_EXPO] = "EXPO", [INTERP_CIRC] = "CIRC", [INTERP_BACK] = "BACK",
    [INTERP_BOUNCE] = "BOUNCE", [INTERP_ELASTIC] = "ELASTIC" };
static const char* const k_easings[EASE_COUNT] = { [EASE_AUTO] = "AUTO", [EASE_IN] = "EASE_IN", [EASE_OUT] = "EASE_OUT",
    [EASE_IN_OUT] = "EASE_IN_OUT" };
static const char* const k_handles[HANDLE_COUNT] = { [HANDLE_AUTO_CLAMPED] = "AUTO_CLAMPED", [HANDLE_AUTO] = "AUTO",
    [HANDLE_VECTOR] = "VECTOR", [HANDLE_ALIGNED] = "ALIGNED", [HANDLE_FREE] = "FREE", [HANDLE_PLATEAU] = "PLATEAU" };
static const char* const k_keytypes[KEYTYPE_COUNT] = { [KEYTYPE_KEYFRAME] = "KEYFRAME", [KEYTYPE_BREAKDOWN] = "BREAKDOWN",
    [KEYTYPE_MOVING_HOLD] = "MOVING_HOLD", [KEYTYPE_EXTREME] = "EXTREME", [KEYTYPE_JITTER] = "JITTER",
    [KEYTYPE_GENERATED] = "GENERATED" };
static const char* const k_extraps[EXTRAP_COUNT] = { [EXTRAP_CONSTANT] = "CONSTANT", [EXTRAP_LINEAR] = "LINEAR",
    [EXTRAP_CYCLE] = "CYCLE", [EXTRAP_CYCLE_OFFSET] = "CYCLE_OFFSET", [EXTRAP_PINGPONG] = "PINGPONG" };

static int enum_from(const char* s, const char* const* names, int n) {
    for (int i = 0; s && i < n; i++) {
        const char* a = s;
        const char* b = names[i];
        while (*a && toupper((unsigned char)*a) == *b) a++, b++;
        if (!*a && !*b) return i;
    }
    return -1;
}
static const char* enum_name(int v, const char* const* names, int n) { return v >= 0 && v < n ? names[v] : NULL; }

int mcp_anim_interp_from(const char* s) { return enum_from(s, k_interps, INTERP_COUNT); }
int mcp_anim_easing_from(const char* s) { return enum_from(s, k_easings, EASE_COUNT); }
int mcp_anim_handle_from(const char* s) { return enum_from(s, k_handles, HANDLE_COUNT); }
int mcp_anim_keytype_from(const char* s) { return enum_from(s, k_keytypes, KEYTYPE_COUNT); }
int mcp_anim_extrap_from(const char* s) { return enum_from(s, k_extraps, EXTRAP_COUNT); }
const char* mcp_anim_interp_name(int v) { return enum_name(v, k_interps, INTERP_COUNT); }
const char* mcp_anim_easing_name(int v) { return enum_name(v, k_easings, EASE_COUNT); }
const char* mcp_anim_handle_name(int v) { return enum_name(v, k_handles, HANDLE_COUNT); }
const char* mcp_anim_keytype_name(int v) { return enum_name(v, k_keytypes, KEYTYPE_COUNT); }
const char* mcp_anim_extrap_name(int v) { return enum_name(v, k_extraps, EXTRAP_COUNT); }

// --- Keys sent by the AI ----------------------------------------------------------------------------------------------

// A key's enum field: -1 absent. False after mcp_fail naming the valid ones.
static bool key_enum(McpCall* c, const JsonValue* item, uint32_t i, const char* field, const char* const* names, int n, int8_t* out) {
    const JsonValue* v = json_get(item, field);
    *out = -1;
    if (!v) return true;
    int e = v->type == JSON_STRING ? enum_from(v->str, names, n) : -1;
    if (e < 0) {
        char all[240];
        size_t len = 0;
        for (int k = 0; k < n && len + 2 < sizeof all; k++) len += (size_t)snprintf(all + len, sizeof all - len, "%s%s", k ? " " : "", names[k]);
        mcp_fail(c, "keys[%u].%s \"%s\" is not one of: %s", i, field, v->type == JSON_STRING ? v->str : "?", all);
        return false;
    }
    *out = (int8_t)e;
    return true;
}

// How many numbers one key of the target takes, and what they are.
static int key_values(const McpAnimTarget* t, const char** what) {
    if (t->curve_count == 1) {
        *what = "the value";
        return 1;
    }
    if (t->group == MCP_AG_ROTATION_EULER) {
        *what = "x, y, z in degrees";
        return 3;
    }
    if (t->curve_count == 4) {
        *what = "the quaternion w, x, y, z; degrees go on channel \"rotation_euler\"";
        return 4;
    }
    *what = t->group == MCP_AG_ROTATION ? "x, y, z in degrees" : "x, y, z";
    return 3;
}

// One item of "keys" read into *k (units converted). False after mcp_fail.
static bool read_key(McpCall* c, const McpAnimTarget* t, const JsonValue* item, uint32_t i, McpKeyIn* k) {
    const char* what = "";
    int nv = key_values(t, &what);
    const char* chan = t->group == MCP_AG_LOCATION         ? "location"
                       : t->group == MCP_AG_ROTATION       ? "rotation"
                       : t->group == MCP_AG_ROTATION_EULER ? "rotation_euler"
                       : t->group == MCP_AG_SCALE          ? "scale"
                                                           : "this channel";
    const JsonValue* frame = NULL;
    const JsonValue* vals[4] = { 0 };
    int got = 0;
    k->interp = k->easing = k->handle = k->type = -1;
    memset(k->v, 0, sizeof k->v);
    if (item->type == JSON_ARRAY) {
        got = (int)item->count - 1;
        if (item->count) frame = &item->items[0];
        for (int j = 0; j < got && j < 4; j++) vals[j] = &item->items[j + 1];
    } else if (item->type == JSON_OBJECT) {
        static const char* const fields[] = { "frame", "value", "interpolation", "easing", "handles", "type" };
        for (size_t m = 0; m < item->count; m++) {
            bool known = false;
            for (int f = 0; f < 6; f++) known = known || strcmp(item->members[m].key, fields[f]) == 0;
            if (!known) {
                mcp_fail(c, "keys[%u] has an unknown field \"%s\" (frame, value, interpolation, easing, handles, type)", i,
                         item->members[m].key);
                return false;
            }
        }
        frame = json_get(item, "frame");
        const JsonValue* v = json_get(item, "value");
        if (v && v->type == JSON_ARRAY) {
            got = (int)v->count;
            for (int j = 0; j < got && j < 4; j++) vals[j] = &v->items[j];
        } else if (v) {
            got = 1;
            vals[0] = v;
        }
        if (!key_enum(c, item, i, "interpolation", k_interps, INTERP_COUNT, &k->interp) ||
            !key_enum(c, item, i, "easing", k_easings, EASE_COUNT, &k->easing) ||
            !key_enum(c, item, i, "handles", k_handles, HANDLE_COUNT, &k->handle) ||
            !key_enum(c, item, i, "type", k_keytypes, KEYTYPE_COUNT, &k->type))
            return false;
    } else {
        mcp_fail(c, "keys[%u] must be [frame, value...] or {\"frame\":f,\"value\":v}", i);
        return false;
    }
    if (!frame || frame->type != JSON_NUMBER || !(fabs(frame->num) <= MCP_ANIM_MAX_FRAME)) {
        mcp_fail(c, "keys[%u] frame must be a finite number from -%.0f to %.0f", i, MCP_ANIM_MAX_FRAME, MCP_ANIM_MAX_FRAME);
        return false;
    }
    if (got != nv) {
        mcp_fail(c, "keys[%u] has %d values: %s takes %d (%s)", i, got < 0 ? 0 : got, chan, nv, what);
        return false;
    }
    double d[4] = { 0 };
    for (int j = 0; j < nv; j++) {
        if (vals[j]->type != JSON_NUMBER || !(fabs(vals[j]->num) <= MCP_ANIM_MAX_VALUE)) {
            mcp_fail(c, "keys[%u] value %d must be a finite number up to %g in size", i, j, (double)MCP_ANIM_MAX_VALUE);
            return false;
        }
        d[j] = vals[j]->num;
    }
    k->frame = (float)frame->num;
    for (int j = 0; j < nv; j++) k->v[j] = (float)d[j];
    bool bone = t->kind == MCP_AK_BONE;
    if (t->group == MCP_AG_ROTATION_EULER) {
        vec3 e = v3((float)TL_DEG2RAD(d[0]), (float)TL_DEG2RAD(d[1]), (float)TL_DEG2RAD(d[2]));
        quat_from_mat4(mat4_euler_xyz(e), k->v);
    } else if (t->group == MCP_AG_ROTATION && !bone) {
        for (int j = 0; j < nv; j++) k->v[j] = (float)TL_DEG2RAD(d[j]);
    } else if (t->group == MCP_AG_ROTATION && t->curve_count == 4) {
        double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2] + d[3] * d[3]);
        if (!(len > 1e-6)) {
            mcp_fail(c, "keys[%u] rotation is the zero quaternion ([1,0,0,0] is no rotation)", i);
            return false;
        }
        for (int j = 0; j < 4; j++) k->v[j] = (float)(d[j] / len);
    }
    return true;
}

typedef struct KeyAt {
    McpKeyIn key;
    uint32_t at; // its place in "keys", for the messages
} KeyAt;

static int key_order(const void* a, const void* b) {
    const KeyAt* x = a;
    const KeyAt* y = b;
    if (x->key.frame != y->key.frame) return x->key.frame < y->key.frame ? -1 : 1;
    return x->at < y->at ? -1 : x->at > y->at;
}

static float quat_dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; }

bool mcp_arg_keys(McpCall* c, const char* key, const McpAnimTarget* t, McpKeyIn** out, uint32_t* n) {
    *out = NULL;
    *n = 0;
    const JsonValue* v = mcp_arg(c, key);
    if (!v || v->type != JSON_ARRAY || !v->count || t->curve_count < 1) {
        mcp_fail(c, "\"%s\" must be a list with at least one [frame, value...] or {\"frame\":f,\"value\":v}", key);
        return false;
    }
    uint32_t max = MCP_ANIM_MAX_KEYS / (uint32_t)t->curve_count;
    if (v->count > max) {
        mcp_fail(c, "\"%s\" has %zu keys: at most %u per call on %d curve(s), send the rest in more calls", key, v->count, max,
                 t->curve_count);
        return false;
    }
    uint32_t count = (uint32_t)v->count;
    KeyAt* in = malloc(sizeof *in * count);
    McpKeyIn* keys = malloc(sizeof *keys * count);
    bool ok = in && keys;
    if (!ok) mcp_fail(c, "out of memory");
    for (uint32_t i = 0; ok && i < count; i++) {
        in[i].at = i;
        ok = read_key(c, t, &v->items[i], i, &in[i].key);
    }
    if (ok) qsort(in, count, sizeof *in, key_order);
    for (uint32_t i = 0; ok && i < count; i++) {
        if (i && fabsf(in[i].key.frame - in[i - 1].key.frame) < MCP_ANIM_FRAME_EPS) {
            uint32_t a = in[i - 1].at, b = in[i].at;
            mcp_fail(c, "keys[%u] and keys[%u] are both at frame %g: one key per frame", a < b ? a : b, a < b ? b : a, in[i - 1].key.frame);
            ok = false;
            break;
        }
        keys[i] = in[i].key;
        if (i && t->kind == MCP_AK_BONE && t->curve_count == 4 && quat_dot(keys[i].v, keys[i - 1].v) < 0.0f)
            for (int j = 0; j < 4; j++) keys[i].v[j] = -keys[i].v[j];
    }
    free(in);
    if (!ok) {
        free(keys);
        return false;
    }
    *out = keys;
    *n = count;
    return true;
}

// --- Writing ------------------------------------------------------------------------------------------------------------

// -1 when the quaternions given are in the other hemisphere of the curves' value at the key before the first of them
// (so the interpolation between the two does not go the long way round), else 1.
static float quat_hemisphere(const Action* a, const McpAnimTarget* t, const McpKeyIn* first) {
    float before = 0.0f;
    bool found = false;
    for (int j = 0; j < 4; j++) {
        const FCurve* f = action_find_curve_c(a, t->bone_name, t->channels[j], "");
        for (int i = f ? f->count - 1 : -1; i >= 0; i--) {
            if (f->keys[i].frame > first->frame - MCP_ANIM_FRAME_EPS) continue;
            if (!found || f->keys[i].frame > before) before = f->keys[i].frame;
            found = true;
            break;
        }
    }
    if (!found) return 1.0f;
    float q[4];
    for (int j = 0; j < 4; j++) {
        const FCurve* f = action_find_curve_c(a, t->bone_name, t->channels[j], "");
        q[j] = f && f->count ? fcurve_eval(f, before) : anim_channel_default(t->channels[j]);
    }
    return quat_dot(q, first->v) < 0.0f ? -1.0f : 1.0f;
}

// The curve's keys and the new ones (both sorted by frame) merged into one array, in one pass: fcurve_insert_ex
// recalculates every handle at each key, which would make a long list quadratic. The result is what it would give.
static bool merge_curve(FCurve* cu, const BezKey* fresh, const McpKeyIn* keys, uint32_t n, int j, float sign, int interp, int easing,
                        int handle, bool replace, McpKeyWriteReport* rep) {
    size_t cap = (size_t)cu->count + n;
    BezKey* out = malloc(sizeof *out * cap);
    if (!out) return false;
    int i = 0, m = 0;
    uint32_t k = 0;
    float first = keys[0].frame, last = keys[n - 1].frame;
    while (i < cu->count || k < n) {
        bool same = i < cu->count && k < n && fabsf(cu->keys[i].frame - keys[k].frame) < MCP_ANIM_FRAME_EPS;
        if (!same && i < cu->count && (k >= n || cu->keys[i].frame < keys[k].frame)) { // a key not named
            float f = cu->keys[i].frame;
            if (replace && f >= first && f <= last) rep->removed++;
            else out[m++] = cu->keys[i];
            i++;
            continue;
        }
        const McpKeyIn* in = &keys[k++];
        float value = in->v[j] * sign;
        BezKey b;
        if (same) { // on a frame with a key: its value moves, free handles with it
            b = cu->keys[i++];
            float dy = value - b.value;
            b.ly += dy;
            b.ry += dy;
            rep->replaced++;
        } else { // Blender's new key: handles one frame away, flat
            b = *fresh;
            b.frame = in->frame;
            b.lx = in->frame - 1.0f;
            b.rx = in->frame + 1.0f;
            b.ly = b.ry = value;
        }
        b.value = value;
        b.interp = (uint8_t)(in->interp >= 0 ? in->interp : interp);
        b.easing = (uint8_t)(in->easing >= 0 ? in->easing : easing);
        b.hl = b.hr = (uint8_t)(in->handle >= 0 ? in->handle : handle);
        b.type = (uint8_t)(in->type >= 0 ? in->type : KEYTYPE_KEYFRAME);
        out[m++] = b;
        rep->written++;
    }
    free(cu->keys);
    cu->keys = out;
    cu->count = m;
    cu->cap = (int)cap;
    fcurve_handles_recalc(cu);
    return true;
}

bool mcp_anim_write_keys(Scene* s, const McpAnimTarget* t, int layer, const McpKeyIn* keys, uint32_t n, int interp, int easing, int handle,
                         bool replace, McpKeyWriteReport* rep) {
    memset(rep, 0, sizeof *rep);
    if (!n || t->curve_count < 1) return true;
    // the defaults of a new key, from the curve's own insert
    FCurve one;
    fcurve_init(&one, "", CH_LOC_X, "");
    if (fcurve_insert_ex(&one, 0.0f, 0.0f, INTERP_BEZIER, KEYTYPE_KEYFRAME) < 0) return false;
    BezKey fresh = one.keys[0];
    fcurve_free(&one);
    bool had = anim_object_action(s, t->object, layer, false) != NULL;
    Action* a = anim_object_action(s, t->object, layer, true);
    if (!a) return false;
    rep->action_made = !had;
    float sign = t->kind == MCP_AK_BONE && t->curve_count == 4 ? quat_hemisphere(a, t, &keys[0]) : 1.0f;
    for (int j = 0; j < t->curve_count; j++) {
        int curves = a->curve_count;
        FCurve* cu = action_ensure_curve(a, t->bone_name, t->channels[j], t->channels[j] == CH_PROP ? t->prop : "");
        if (!cu) return false;
        rep->curves_made += a->curve_count - curves;
        if (!merge_curve(cu, &fresh, keys, n, j, sign, interp, easing, handle, replace, rep)) return false;
    }
    rep->first = keys[0].frame;
    rep->last = keys[n - 1].frame;
    action_touch(a);
    return true;
}

// --- Key edits (edit_keys) ----------------------------------------------------------------------------------------------

#define KEY_MARK 0x80 // in BezKey.select while an edit is applied: taken off again before it returns

static bool edit_moves(const McpKeyEdit* e) { return e->move != 0.0f || e->scale != 1.0f; }
// Whether the edit writes on keys (extrapolation alone is the curves').
static bool edit_on_keys(const McpKeyEdit* e) {
    return e->delete_keys || e->interp >= 0 || e->easing >= 0 || e->handle >= 0 || e->type >= 0 || e->value_add != 0.0f || edit_moves(e);
}
static float edit_frame(const McpKeyEdit* e, float f) {
    if (!edit_moves(e)) return f;
    return (float)((double)e->pivot + ((double)f - e->pivot) * e->scale + e->move);
}

// Sets `bit` on the flag of every key of the curve the edit names (flags: one byte per key, `stride` bytes apart).
// found (may be NULL): which of e->frames have a key here.
static uint32_t mark_keys(const FCurve* f, const McpKeyEdit* e, uint8_t* flags, size_t stride, uint8_t bit, uint8_t* found) {
    uint32_t n = 0;
    if (!e->has_range && e->frames) {
        for (uint32_t i = 0; i < e->frame_count; i++) {
            int k = fcurve_find_key(f, e->frames[i]);
            if (k < 0) continue;
            if (found) found[i] = 1;
            if (!(flags[(size_t)k * stride] & bit)) n++;
            flags[(size_t)k * stride] |= bit;
        }
        return n;
    }
    for (int k = 0; k < f->count; k++) {
        if (e->has_range && !(f->keys[k].frame > e->f0 - MCP_ANIM_FRAME_EPS && f->keys[k].frame < e->f1 + MCP_ANIM_FRAME_EPS)) continue;
        flags[(size_t)k * stride] |= bit;
        n++;
    }
    return n;
}

// "\"Cube\" location", "\"Rig\" bone \"hand\" rotation.w", "\"Cube\"": what the target names, for the messages.
static void target_text(const Scene* s, const McpAnimTarget* t, char* out, size_t cap) {
    size_t n = (size_t)snprintf(out, cap, "\"%s\"", s->objects[t->object].name);
    if (t->bone_name[0] && n < cap) n += (size_t)snprintf(out + n, cap - n, " bone \"%s\"", t->bone_name);
    if (t->group == MCP_AG_ALL || n >= cap) return;
    char key[TL_CURVE_PROP_LEN];
    if (t->kind == MCP_AK_SHAPE_KEY && shapekey_parse_value_path(t->prop, key, sizeof key)) {
        snprintf(out + n, cap - n, " shape_key:%s", key);
    } else if (t->kind == MCP_AK_PROP) {
        snprintf(out + n, cap - n, " prop:%s", t->prop);
    } else {
        const char* group = t->group == MCP_AG_LOCATION ? "location" : t->group == MCP_AG_SCALE ? "scale"
                            : t->group == MCP_AG_ROTATION_EULER ? "rotation_euler" : "rotation";
        char axis[3] = "";
        if (t->axis >= 0) snprintf(axis, sizeof axis, ".%c", "xyzw"[t->axis]);
        snprintf(out + n, cap - n, " %s%s", group, axis);
    }
}

static void edit_text(const McpKeyEdit* e, char* out, size_t cap) {
    if (e->scale == 1.0f) snprintf(out, cap, "moving by %g", e->move);
    else if (e->move == 0.0f) snprintf(out, cap, "scaling by %g about %g", e->scale, e->pivot);
    else snprintf(out, cap, "scaling by %g about %g and moving by %g", e->scale, e->pivot, e->move);
}

// Where the marked keys of a curve would land: past the frame limit, on each other or on a key that stays. Both lists
// are in frame order (scale > 0), so one pass over each.
static bool check_landing(const FCurve* f, const char* curve, const McpKeyEdit* e, const uint8_t* mask, McpKeyEditReport* rep, char* msg,
                          size_t cap) {
    char how[120];
    edit_text(e, how, sizeof how);
    int last = -1, j = 0;
    float last_at = 0.0f;
    for (int k = 0; k < f->count; k++) {
        if (!mask[k]) continue;
        float from = f->keys[k].frame, to = edit_frame(e, from);
        if (!(fabsf(to) <= MCP_ANIM_MAX_FRAME)) {
            snprintf(msg, cap, "%s: %s puts frame %g past the frame limit (-%.0f to %.0f)", curve, how, from, MCP_ANIM_MAX_FRAME,
                     MCP_ANIM_MAX_FRAME);
            return false;
        }
        if (last >= 0 && to - last_at < MCP_ANIM_FRAME_EPS) {
            rep->collision_frame = to;
            snprintf(msg, cap, "%s: %s puts frame %g on the same frame as the key from %g (two keys cannot share one): use a larger scale",
                     curve, how, from, f->keys[last].frame);
            return false;
        }
        while (j < f->count && (mask[j] || f->keys[j].frame <= to - MCP_ANIM_FRAME_EPS)) j++;
        if (j < f->count && f->keys[j].frame < to + MCP_ANIM_FRAME_EPS) {
            rep->collision_frame = f->keys[j].frame;
            snprintf(msg, cap, "%s: %s puts frame %g on the key at %g: delete it first or move it too", curve, how, from, f->keys[j].frame);
            return false;
        }
        last = k;
        last_at = to;
    }
    return true;
}

bool mcp_anim_edit_check(const Scene* s, const McpAnimTarget* t, int layer, const McpKeyEdit* e, McpKeyEditReport* rep, char* msg,
                         size_t cap) {
    memset(rep, 0, sizeof *rep);
    bool extrap = e->pre >= 0 || e->post >= 0;
    if (e->delete_keys && (extrap || e->interp >= 0 || e->easing >= 0 || e->handle >= 0 || e->type >= 0 || e->value_add != 0.0f || edit_moves(e))) {
        snprintf(msg, cap, "\"delete\" goes alone (with range or frames): edit and delete in separate calls");
        return false;
    }
    if (!extrap && !edit_on_keys(e)) {
        snprintf(msg, cap, "nothing to edit: give interpolation, easing, handles, type, extrapolation, cyclic, move, scale, value_add "
                           "or delete");
        return false;
    }
    if (!(e->scale > 0.0f)) {
        snprintf(msg, cap, "\"scale\" must be above 0 (keys are not mirrored in time)");
        return false;
    }
    const Action* a = anim_object_action((Scene*)s, t->object, layer, false); // create = false: only reads
    uint8_t* found = e->frames && e->frame_count ? calloc(e->frame_count, 1) : NULL;
    bool ok = !(e->frames && e->frame_count && !found);
    if (!ok) snprintf(msg, cap, "out of memory");
    char name[TL_CURVE_PROP_LEN + 16];
    for (int i = 0; ok && a && i < a->curve_count; i++) {
        const FCurve* f = &a->curves[i];
        if (!mcp_anim_curve_matches(t, f)) continue;
        uint8_t* mask = calloc((size_t)f->count + 1, 1);
        if (!mask) {
            snprintf(msg, cap, "out of memory");
            ok = false;
            break;
        }
        uint32_t n = mark_keys(f, e, mask, 1, 1, found);
        rep->keys += n;
        if (n || extrap) {
            rep->curves++;
            mcp_anim_curve_name(f, f->bone[0] != '\0', name, sizeof name);
            if (f->lock && (extrap || edit_on_keys(e))) {
                snprintf(msg, cap, "the curve %s of \"%s\" is locked (unlock it in the Graph Editor or name another channel)", name,
                         s->objects[t->object].name);
                ok = false;
            }
        }
        for (int k = 0; ok && e->value_add != 0.0f && k < f->count; k++) {
            if (!mask[k] || fabsf(f->keys[k].value + e->value_add) <= MCP_ANIM_MAX_VALUE) continue;
            snprintf(msg, cap, "%s: \"value_add\" takes the key at %g past %g in size", name, f->keys[k].frame, (double)MCP_ANIM_MAX_VALUE);
            ok = false;
        }
        if (ok && n && edit_moves(e)) ok = check_landing(f, name, e, mask, rep, msg, cap);
        free(mask);
    }
    if (ok && (!rep->curves || (!rep->keys && edit_on_keys(e)))) {
        char what[TL_CURVE_PROP_LEN + 200], where[80] = "";
        target_text(s, t, what, sizeof what);
        if (e->has_range) snprintf(where, sizeof where, " in %g..%g", e->f0, e->f1);
        else if (e->frames && e->frame_count) snprintf(where, sizeof where, " at the frames given");
        snprintf(msg, cap, "no keys of %s%s (get_keys lists them)", what, where);
        ok = false;
    }
    for (uint32_t i = 0; ok && !e->has_range && found && i < e->frame_count; i++) {
        if (found[i]) continue;
        char what[TL_CURVE_PROP_LEN + 200];
        target_text(s, t, what, sizeof what);
        snprintf(msg, cap, "%s has no key at frame %g (get_keys lists them)", what, e->frames[i]);
        ok = false;
    }
    free(found);
    return ok;
}

void mcp_anim_edit_apply(Scene* s, const McpAnimTarget* t, int layer, const McpKeyEdit* e, McpKeyEditReport* rep) {
    memset(rep, 0, sizeof *rep);
    Action* a = anim_object_action(s, t->object, layer, false);
    if (!a) return;
    bool extrap = e->pre >= 0 || e->post >= 0;
    for (int i = 0; i < a->curve_count; i++) {
        FCurve* f = &a->curves[i];
        if (!mcp_anim_curve_matches(t, f)) continue;
        uint32_t n = f->count ? mark_keys(f, e, &f->keys[0].select, sizeof f->keys[0], KEY_MARK, NULL) : 0;
        int kept = 0;
        for (int k = 0; k < f->count; k++) {
            BezKey b = f->keys[k];
            if (b.select & KEY_MARK) {
                b.select &= (uint8_t)~KEY_MARK;
                if (e->delete_keys) continue;
                if (e->interp >= 0) b.interp = (uint8_t)e->interp;
                if (e->easing >= 0) b.easing = (uint8_t)e->easing;
                if (e->handle >= 0) b.hl = b.hr = (uint8_t)e->handle;
                if (e->type >= 0) b.type = (uint8_t)e->type;
                b.value += e->value_add;
                b.ly += e->value_add;
                b.ry += e->value_add;
                if (edit_moves(e)) { // the handles keep their place beside the key, their length scaled with it
                    float to = edit_frame(e, b.frame);
                    b.lx = to + (b.lx - b.frame) * e->scale;
                    b.rx = to + (b.rx - b.frame) * e->scale;
                    b.frame = to;
                }
            }
            f->keys[kept++] = b;
        }
        f->count = kept;
        if (!n && !extrap) continue;
        if (e->pre >= 0) f->pre = (uint8_t)e->pre;
        if (e->post >= 0) f->post = (uint8_t)e->post;
        if (n && edit_moves(e)) fcurve_sort_keep(f); // recalculates the handles
        else fcurve_handles_recalc(f);
        rep->curves++;
        rep->keys += n;
    }
    if (e->delete_keys) action_remove_empty_curves(a);
    if (rep->curves) action_touch(a);
}
