// MCP tools, F6: the animation tools (mcp_tool_util.h, mcp_anim.h). F6b: set_keys and get_keys; F6c: shape_keys;
// F6d: edit_keys.
#include "mcp_tool_util.h"

#include "action.h"
#include "anim.h"
#include "mcp_anim.h"
#include "mcp_mesh.h"
#include "rig.h"
#include "scene.h"
#include "shapekey.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

#define S_OBJ "{\"type\":\"object\",\"properties\":{"
#define REQ(list) "},\"required\":[" list "]}"
#define P_STR(n, d) "\"" n "\":{\"type\":\"string\",\"description\":\"" d "\"}"
#define P_NUM(n, d) "\"" n "\":{\"type\":\"number\",\"description\":\"" d "\"}"
#define P_BOOL(n, d) "\"" n "\":{\"type\":\"boolean\",\"description\":\"" d "\"}"
#define P_ANY(n, d) "\"" n "\":{\"description\":\"" d "\"}"
#define P_TARGET                                                                                                                       \
    P_STR("object", "object name (the armature object for bones)") "," P_STR("bone", "a bone of it") "," P_STR(                      \
        "channel", "location rotation scale, one axis (location.x, rotation.z); bones: rotation [w,x,y,z], rotation.w, "              \
                   "rotation_euler (degrees); shape_key:<name>; prop:<name>") "," P_ANY("layer", "animation layer: name or index, default the active one")

// "layer": a name or an index; absent: the active one. -1 after mcp_fail.
static int arg_layer(McpCall* c, const Scene* s) {
    const JsonValue* v = mcp_arg(c, "layer");
    if (!v) return s->layer_active;
    if (v->type == JSON_NUMBER && v->num >= 0 && v->num < s->layer_count && v->num == floor(v->num)) return (int)v->num;
    if (v->type == JSON_STRING) {
        for (int i = 0; i < s->layer_count; i++)
            if (strcmp(s->layers[i].name, v->str) == 0) return i;
        for (int i = 0; i < s->layer_count; i++)
            if (strcasecmp(s->layers[i].name, v->str) == 0) return i;
    }
    char all[600] = "";
    size_t len = 0;
    for (int i = 0; i < s->layer_count && len + 8 < sizeof all; i++)
        len += (size_t)snprintf(all + len, sizeof all - len, "%s%d \"%s\"", i ? ", " : "", i, s->layers[i].name);
    mcp_fail(c, "no such animation layer: \"layer\" is a name or an index of %s", all);
    return -1;
}

// "channel" as text; NULL when absent. False after mcp_fail.
static bool arg_channel(McpCall* c, const char** out) {
    const JsonValue* v = mcp_arg(c, "channel");
    *out = NULL;
    if (v && v->type != JSON_STRING) {
        mcp_fail(c, "\"channel\" is text: location, rotation, scale, location.x, shape_key:<name>, prop:<name>...");
        return false;
    }
    if (v) *out = v->str;
    return true;
}

// A call-wide enum argument over its default. False after mcp_fail.
static bool arg_enum(McpCall* c, const char* name, int (*from)(const char*), const char* (*text)(int), int* out) {
    const JsonValue* v = mcp_arg(c, name);
    if (!v) return true;
    int e = v->type == JSON_STRING ? from(v->str) : -1;
    if (e < 0) {
        char all[240] = "";
        size_t len = 0;
        for (int k = 0; text(k) && len + 2 < sizeof all; k++) len += (size_t)snprintf(all + len, sizeof all - len, "%s%s", k ? " " : "", text(k));
        mcp_fail(c, "\"%s\" must be one of: %s", name, all);
        return false;
    }
    *out = e;
    return true;
}

// A whole number argument in [lo, hi]. False after mcp_fail.
static bool arg_int(McpCall* c, const char* name, long def, long lo, long hi, long* out) {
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

// Frames keep every digit of the float (6 significant ones would round the long timelines).
static void jw_frame(JsonWriter* w, float f) {
    char t[40];
    snprintf(t, sizeof t, "%.8g", (double)f);
    jw_raw(w, t);
}

// --- set_keys -----------------------------------------------------------------------------------------------------------

// The shape key values outside the slider's range, as a warning text ("" none).
static void slider_warning(const Scene* s, const McpAnimTarget* t, const McpKeyIn* keys, uint32_t n, char* out, size_t cap) {
    out[0] = '\0';
    if (t->kind != MCP_AK_SHAPE_KEY) return;
    const ShapeKey* k = &s->meshes[s->objects[t->object].mesh].sk->keys[t->shape_key];
    uint32_t outside = 0;
    for (uint32_t i = 0; i < n; i++) outside += keys[i].v[0] < k->slider_min || keys[i].v[0] > k->slider_max;
    if (outside)
        snprintf(out, cap, "%u value(s) outside the slider range %g..%g of \"%s\": the shape takes them clamped to it", outside,
                 k->slider_min, k->slider_max, k->name);
}

// "action": the keys of a named action instead of a layer's (the Action constraint reads one). It stands in for the
// active layer's action while the call runs; keys_action_end puts the layer back. -2: no "action"; -1: not made yet.
typedef struct KeysAction {
    const char* name; // NULL: a layer
    int object, layer, was;
} KeysAction;

static bool keys_action_begin(McpCall* c, const McpAnimTarget* t, bool make, KeysAction* k) {
    Scene* s = c->host->scene;
    memset(k, 0, sizeof *k);
    const JsonValue* v = mcp_arg(c, "action");
    if (!v) return true;
    if (v->type != JSON_STRING || !v->str[0] || strlen(v->str) >= TL_ACTION_NAME_LEN || strchr(v->str, '\n')) {
        mcp_fail(c, "\"action\" is an action's name, 1 to %d bytes", TL_ACTION_NAME_LEN - 1);
        return false;
    }
    if (mcp_arg(c, "layer") || (!make && mcp_arg(c, "values_at"))) {
        mcp_fail(c, make ? "give \"layer\" or \"action\", not both"
                         : "give \"action\" or \"layer\" / \"values_at\" (what the layers evaluate), not both");
        return false;
    }
    int found = scene_find_action(s, v->str);
    if (found < 0 && !make) {
        char all[500] = "";
        size_t len = 0;
        for (int i = 0; i < s->action_cap && len + TL_ACTION_NAME_LEN + 6 < sizeof all; i++)
            if (s->actions[i].used) len += (size_t)snprintf(all + len, sizeof all - len, "%s\"%s\"", len ? ", " : "", s->actions[i].name);
        mcp_fail(c, "no action named \"%s\" (set_keys with \"action\" makes one). Actions: %s", v->str, len ? all : "none");
        return false;
    }
    k->name = v->str;
    k->object = t->object;
    k->layer = s->layer_active;
    k->was = s->objects[t->object].layer_action[k->layer];
    s->objects[t->object].layer_action[k->layer] = found;
    return true;
}

static void keys_action_end(Scene* s, const KeysAction* k) {
    if (!k->name) return;
    int now = s->objects[k->object].layer_action[k->layer];
    if (now >= 0 && strcmp(s->actions[now].name, k->name) != 0 && scene_find_action(s, k->name) < 0)
        scene_rename_action(s, now, k->name); // just made by the keys written
    s->objects[k->object].layer_action[k->layer] = k->was;
}

static int set_keys_on(McpCall* c, const McpAnimTarget* target, int layer, const KeysAction* named);

static int t_set_keys(McpCall* c) {
    Scene* s = c->host->scene;
    const char* channel = NULL;
    McpAnimTarget t;
    if (!arg_channel(c, &channel) || mcp_anim_target(c, s, channel, false, &t)) return MCP_DONE;
    int layer = arg_layer(c, s);
    KeysAction named;
    if (layer < 0 || !keys_action_begin(c, &t, true, &named)) return MCP_DONE;
    set_keys_on(c, &t, named.name ? named.layer : layer, &named);
    keys_action_end(s, &named);
    if (named.name && c->changed) { // evaluated with the layers back: the named action poses nothing by itself
        rig_touch(s);
        mcp_scene_refresh(s);
    }
    return MCP_DONE;
}

static int set_keys_on(McpCall* c, const McpAnimTarget* target, int layer, const KeysAction* named) {
    Scene* s = c->host->scene;
    McpAnimTarget t = *target;
    int interp = INTERP_BEZIER, easing = EASE_AUTO, handle = HANDLE_AUTO_CLAMPED;
    if (!arg_enum(c, "interpolation", mcp_anim_interp_from, mcp_anim_interp_name, &interp) ||
        !arg_enum(c, "easing", mcp_anim_easing_from, mcp_anim_easing_name, &easing) ||
        !arg_enum(c, "handles", mcp_anim_handle_from, mcp_anim_handle_name, &handle))
        return MCP_DONE;
    const JsonValue* rv = mcp_arg(c, "replace");
    if (rv && rv->type != JSON_TRUE && rv->type != JSON_FALSE) return mcp_fail(c, "\"replace\" is true or false");
    bool replace = mcp_arg_bool(c, "replace", false);
    if (s->layers[layer].lock) return mcp_fail(c, "the layer \"%s\" is locked (unlock it or pass layer)", s->layers[layer].name);
    const Action* now = anim_object_action(s, t.object, layer, false);
    for (int i = 0; now && i < now->curve_count; i++) {
        const FCurve* f = &now->curves[i];
        if (!f->lock || !mcp_anim_curve_matches(&t, f)) continue;
        char name[TL_CURVE_PROP_LEN + 16];
        mcp_anim_curve_name(f, t.bone_name[0] != '\0', name, sizeof name);
        return mcp_fail(c, "the curve %s of \"%s\" is locked (unlock it in the Graph Editor)", name, s->objects[t.object].name);
    }
    McpKeyIn* keys = NULL;
    uint32_t n = 0;
    if (!mcp_arg_keys(c, "keys", &t, &keys, &n)) return MCP_DONE;
    // the action as it is, to put back if memory runs out half way (rule 1)
    Action before;
    memset(&before, 0, sizeof before);
    bool had = now != NULL;
    if (had && !action_copy(&before, now)) {
        free(keys);
        return mcp_fail(c, "out of memory");
    }
    McpKeyWriteReport rep;
    if (!mcp_anim_write_keys(s, &t, layer, keys, n, interp, easing, handle, replace, &rep)) {
        Action* a = anim_object_action(s, t.object, layer, false);
        if (had && a) {
            uint32_t revision = a->revision;
            action_free(a);
            *a = before;
            a->revision = revision + 1;
        } else if (a) {
            scene_remove_action(s, s->objects[t.object].layer_action[layer]);
        }
        free(keys);
        return mcp_fail(c, "out of memory writing the keys: nothing changed");
    }
    if (had) action_free(&before);
    char slider[240];
    slider_warning(s, &t, keys, n, slider, sizeof slider);
    free(keys);
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "set_keys %.60s", s->objects[t.object].name);
    if (!named->name) mcp_scene_refresh(s);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[t.object].name);
    if (named->name) jw_kstr(&w, "action", named->name);
    else jw_kstr(&w, "layer", s->layers[layer].name);
    jw_kint(&w, "written", rep.written);
    jw_kint(&w, "replaced", rep.replaced);
    jw_kint(&w, "removed", rep.removed);
    jw_kint(&w, "curves_made", rep.curves_made);
    jw_kbool(&w, "action_made", rep.action_made);
    jw_key(&w, "range");
    jw_arr_begin(&w);
    jw_frame(&w, rep.first);
    jw_frame(&w, rep.last);
    jw_arr_end(&w);
    bool hidden = !named->name && !anim_layer_enabled(s, layer);
    if (slider[0] || hidden) {
        jw_key(&w, "warnings");
        jw_arr_begin(&w);
        if (slider[0]) jw_str(&w, slider);
        if (hidden) jw_str(&w, "the layer is muted (or another one is soloed): these keys do not show");
        jw_arr_end(&w);
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- get_keys -----------------------------------------------------------------------------------------------------------

static void jw_numbers(JsonWriter* w, const char* key, const float* v, int n, double unit) {
    jw_key(w, key);
    jw_arr_begin(w);
    for (int i = 0; i < n; i++) mcp_jw_num(w, v[i] * unit);
    jw_arr_end(w);
}

// The layers' values of the owner at a frame, in the AI's units.
static void write_values(JsonWriter* w, const Scene* s, const McpAnimTarget* t, int bone, float frame) {
    const Object* o = &s->objects[t->object];
    jw_obj_begin(w);
    jw_key(w, "frame");
    jw_frame(w, frame);
    float v[10] = { 0 };
    anim_target_values(s, t->object, bone, frame, v);
    jw_numbers(w, "location", v, 3, 1.0);
    if (bone >= 0) {
        float q[4] = { v[9], v[3], v[4], v[5] };
        jw_numbers(w, "rotation", q, 4, 1.0);
    } else {
        jw_numbers(w, "rotation", v + 3, 3, 180.0 / TL_PI);
    }
    jw_numbers(w, "scale", v + 6, 3, 1.0);
    const Mesh* m = bone < 0 && o->type == OBJ_MESH && o->mesh >= 0 && o->mesh < s->mesh_cap ? &s->meshes[o->mesh] : NULL;
    if (m && m->sk && m->sk->count > 1) {
        jw_key(w, "shape_keys");
        jw_obj_begin(w);
        for (int k = 1; k < m->sk->count; k++) {
            const ShapeKey* sk = &m->sk->keys[k];
            char path[TL_CURVE_PROP_LEN];
            shapekey_value_path(sk->name, path, sizeof path);
            float x = anim_prop_value(s, t->object, "", path, frame, sk->value);
            jw_key(w, sk->name);
            mcp_jw_num(w, x < sk->slider_min ? sk->slider_min : x > sk->slider_max ? sk->slider_max : x);
        }
        jw_obj_end(w);
    }
    if (t->kind == MCP_AK_PROP) {
        float x = anim_prop_value(s, t->object, t->bone_name, t->prop, frame, NAN);
        jw_key(w, "value"); // null: no layer animates it
        if (isfinite(x)) mcp_jw_num(w, x);
        else jw_null(w);
    }
    jw_obj_end(w);
}

static int t_get_keys(McpCall* c) {
    Scene* s = c->host->scene;
    const char* channel = NULL;
    McpAnimTarget t;
    if (!arg_channel(c, &channel) || mcp_anim_target(c, s, channel, true, &t)) return MCP_DONE;
    int layer = arg_layer(c, s);
    long start = 0, count = MCP_ANIM_KEY_PAGE;
    if (layer < 0 || !arg_int(c, "start", 0, 0, 2000000000L, &start) ||
        !arg_int(c, "count", MCP_ANIM_KEY_PAGE, 1, MCP_ANIM_KEY_PAGE_MAX, &count))
        return MCP_DONE;
    bool handles = mcp_arg_bool(c, "handles", false);
    const JsonValue* at = mcp_arg(c, "values_at");
    bool frames_ok = !at || (at->type == JSON_ARRAY && at->count <= MCP_ANIM_MAX_SAMPLES);
    for (size_t i = 0; frames_ok && at && i < at->count; i++)
        frames_ok = at->items[i].type == JSON_NUMBER && fabs(at->items[i].num) <= MCP_ANIM_MAX_FRAME;
    if (!frames_ok) return mcp_fail(c, "\"values_at\" is a list of at most %u frame numbers", MCP_ANIM_MAX_SAMPLES);
    // the bone whose values "values_at" gives (a bone's property names it too)
    int bone = t.bone;
    const Armature* arm = anim_object_armature(s, t.object);
    for (int i = 0; bone < 0 && arm && t.bone_name[0] && i < arm->bone_count; i++)
        if (strcmp(arm->bones[i].name, t.bone_name) == 0) bone = i;

    KeysAction named;
    if (!keys_action_begin(c, &t, false, &named)) return MCP_DONE;
    const Action* a = anim_object_action(s, t.object, named.name ? named.layer : layer, false);
    keys_action_end(s, &named); // read only: the action itself stays where it is
    int curves = a ? a->curve_count : 0;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[t.object].name);
    if (named.name) jw_kstr(&w, "action", named.name);
    else jw_kstr(&w, "layer", s->layers[layer].name);
    jw_key(&w, "curves");
    jw_arr_begin(&w);
    long total = 0;
    for (int i = 0; i < curves; i++) {
        const FCurve* f = &a->curves[i];
        if (!mcp_anim_curve_matches(&t, f)) continue;
        char name[TL_CURVE_PROP_LEN + 16];
        mcp_anim_curve_name(f, f->bone[0] != '\0', name, sizeof name);
        jw_obj_begin(&w);
        jw_kstr(&w, "channel", name);
        jw_kstr(&w, "bone", f->bone);
        jw_kstr(&w, "pre", mcp_anim_extrap_name(f->pre));
        jw_kstr(&w, "post", mcp_anim_extrap_name(f->post));
        jw_kint(&w, "count", f->count);
        if (f->mute) jw_kbool(&w, "mute", true);
        if (f->lock) jw_kbool(&w, "lock", true);
        jw_obj_end(&w);
        total += f->count;
    }
    jw_arr_end(&w);
    jw_kint(&w, "total", total);
    // one flat list over the curves above: [curve, frame, value, interpolation(, easing, handles, type)]
    jw_key(&w, "keys");
    jw_arr_begin(&w);
    long row = 0, sent = 0;
    for (int i = 0, ci = 0; i < curves && sent < count; i++) {
        const FCurve* f = &a->curves[i];
        if (!mcp_anim_curve_matches(&t, f)) continue;
        bool degrees = !f->bone[0] && f->channel >= CH_ROT_X && f->channel <= CH_ROT_Z;
        double unit = degrees ? 180.0 / TL_PI : 1.0;
        long k = start > row ? start - row : 0;
        for (; k < f->count && sent < count; k++, sent++) {
            const BezKey* b = &f->keys[k];
            jw_arr_begin(&w);
            jw_int(&w, ci);
            jw_frame(&w, b->frame);
            mcp_jw_num(&w, b->value * unit);
            jw_str(&w, mcp_anim_interp_name(b->interp));
            if (handles) {
                jw_str(&w, mcp_anim_easing_name(b->easing));
                if (b->hl == b->hr) {
                    jw_str(&w, mcp_anim_handle_name(b->hl));
                } else { // [left, right]
                    jw_arr_begin(&w);
                    jw_str(&w, mcp_anim_handle_name(b->hl));
                    jw_str(&w, mcp_anim_handle_name(b->hr));
                    jw_arr_end(&w);
                }
                jw_str(&w, mcp_anim_keytype_name(b->type));
            }
            jw_arr_end(&w);
        }
        row += f->count;
        ci++;
    }
    jw_arr_end(&w);
    jw_key(&w, "next");
    if (start + sent < total) jw_int(&w, start + sent);
    else jw_null(&w);
    if (at && at->count) {
        jw_key(&w, "values");
        jw_arr_begin(&w);
        for (size_t i = 0; i < at->count; i++) write_values(&w, s, &t, bone, (float)at->items[i].num);
        jw_arr_end(&w);
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- edit_keys ----------------------------------------------------------------------------------------------------------

// A number argument up to `limit` in size; absent: *out untouched. False after mcp_fail.
static bool arg_edit_num(McpCall* c, const char* name, double limit, float* out) {
    const JsonValue* v = mcp_arg(c, name);
    if (!v) return true;
    if (v->type != JSON_NUMBER || !(fabs(v->num) <= limit)) {
        mcp_fail(c, "\"%s\" must be a finite number up to %.8g in size", name, limit);
        return false;
    }
    *out = (float)v->num;
    return true;
}

// A misspelled "range" must not turn a delete of ten frames into a delete of everything.
static bool edit_arg_names(McpCall* c) {
    static const char* const known[] = { "object",        "bone",   "channel", "layer", "range", "frames", "interpolation",
                                         "easing",        "handles", "type",   "extrapolation", "cyclic", "move", "scale",
                                         "pivot",         "value_add", "delete" };
    for (size_t i = 0; c->args && c->args->type == JSON_OBJECT && i < c->args->count; i++) {
        bool ok = false;
        for (int k = 0; !ok && k < (int)(sizeof known / sizeof known[0]); k++) ok = strcmp(c->args->members[i].key, known[k]) == 0;
        if (ok) continue;
        mcp_fail(c, "unknown argument \"%.40s\": object, bone, channel, layer, range, frames, interpolation, easing, handles, type, "
                    "extrapolation, cyclic, move, scale, pivot, value_add, delete",
                 c->args->members[i].key);
        return false;
    }
    return true;
}

// "extrapolation": one name for both sides or {pre, post}; "cyclic": true is CYCLE on both, false CONSTANT.
static bool arg_extrapolation(McpCall* c, McpKeyEdit* e) {
    const JsonValue* v = mcp_arg(c, "extrapolation");
    const JsonValue* cyc = mcp_arg(c, "cyclic");
    if (v && cyc) {
        mcp_fail(c, "give \"extrapolation\" or \"cyclic\", not both");
        return false;
    }
    if (cyc) {
        if (cyc->type != JSON_TRUE && cyc->type != JSON_FALSE) {
            mcp_fail(c, "\"cyclic\" is true or false");
            return false;
        }
        e->pre = e->post = cyc->type == JSON_TRUE ? EXTRAP_CYCLE : EXTRAP_CONSTANT;
    }
    if (!v) return true;
    if (v->type == JSON_STRING) {
        e->pre = e->post = mcp_anim_extrap_from(v->str);
        if (e->pre >= 0) return true;
    } else if (v->type == JSON_OBJECT && v->count) {
        bool ok = true;
        for (size_t i = 0; ok && i < v->count; i++) {
            const char* side = v->members[i].key;
            const JsonValue* x = &v->members[i].value;
            int* to = strcmp(side, "pre") == 0 ? &e->pre : strcmp(side, "post") == 0 ? &e->post : NULL;
            ok = to && x->type == JSON_STRING && (*to = mcp_anim_extrap_from(x->str)) >= 0;
        }
        if (ok) return true;
    }
    mcp_fail(c, "\"extrapolation\" is one name for both sides or {\"pre\":name, \"post\":name}: CONSTANT LINEAR CYCLE CYCLE_OFFSET PINGPONG");
    return false;
}

// "range" [f0, f1] or "frames" [f...]. *frames is malloc'd (the caller frees it on every path).
static bool arg_which(McpCall* c, McpKeyEdit* e, float** frames) {
    const JsonValue* range = mcp_arg(c, "range");
    const JsonValue* list = mcp_arg(c, "frames");
    if (range && list) {
        mcp_fail(c, "give \"range\" or \"frames\", not both (neither: every key of the channel)");
        return false;
    }
    if (range) {
        if (range->type != JSON_ARRAY || range->count != 2 || range->items[0].type != JSON_NUMBER || range->items[1].type != JSON_NUMBER ||
            !(fabs(range->items[0].num) <= MCP_ANIM_MAX_FRAME && fabs(range->items[1].num) <= MCP_ANIM_MAX_FRAME) ||
            !(range->items[0].num <= range->items[1].num)) {
            mcp_fail(c, "\"range\" is [first frame, last frame], both ends included, the first not after the last");
            return false;
        }
        e->has_range = true;
        e->f0 = (float)range->items[0].num;
        e->f1 = (float)range->items[1].num;
    }
    if (!list) return true;
    bool ok = list->type == JSON_ARRAY && list->count > 0 && list->count <= MCP_ANIM_MAX_KEYS;
    for (size_t i = 0; ok && i < list->count; i++)
        ok = list->items[i].type == JSON_NUMBER && fabs(list->items[i].num) <= MCP_ANIM_MAX_FRAME;
    if (!ok) {
        mcp_fail(c, "\"frames\" is a list of 1 to %u frame numbers (leave it and \"range\" out for every key)", MCP_ANIM_MAX_KEYS);
        return false;
    }
    *frames = malloc(sizeof **frames * list->count);
    if (!*frames) {
        mcp_fail(c, "out of memory");
        return false;
    }
    for (size_t i = 0; i < list->count; i++) (*frames)[i] = (float)list->items[i].num;
    e->frames = *frames;
    e->frame_count = (uint32_t)list->count;
    return true;
}

static int t_edit_keys(McpCall* c) {
    Scene* s = c->host->scene;
    const char* channel = NULL;
    McpAnimTarget t;
    if (!edit_arg_names(c) || !arg_channel(c, &channel) || mcp_anim_target(c, s, channel, true, &t)) return MCP_DONE;
    int layer = arg_layer(c, s);
    if (layer < 0) return MCP_DONE;
    McpKeyEdit e;
    memset(&e, 0, sizeof e);
    e.interp = e.easing = e.handle = e.type = e.pre = e.post = -1;
    e.scale = 1.0f;
    e.pivot = (float)s->frame_current;
    if (!arg_enum(c, "interpolation", mcp_anim_interp_from, mcp_anim_interp_name, &e.interp) ||
        !arg_enum(c, "easing", mcp_anim_easing_from, mcp_anim_easing_name, &e.easing) ||
        !arg_enum(c, "handles", mcp_anim_handle_from, mcp_anim_handle_name, &e.handle) ||
        !arg_enum(c, "type", mcp_anim_keytype_from, mcp_anim_keytype_name, &e.type) || !arg_extrapolation(c, &e) ||
        !arg_edit_num(c, "move", 2.0 * MCP_ANIM_MAX_FRAME, &e.move) || !arg_edit_num(c, "scale", 1e6, &e.scale) ||
        !arg_edit_num(c, "pivot", MCP_ANIM_MAX_FRAME, &e.pivot) || !arg_edit_num(c, "value_add", MCP_ANIM_MAX_VALUE, &e.value_add))
        return MCP_DONE;
    if (mcp_arg(c, "pivot") && !mcp_arg(c, "scale")) return mcp_fail(c, "\"pivot\" is the frame \"scale\" works about: give scale too");
    const JsonValue* del = mcp_arg(c, "delete");
    if (del && del->type != JSON_TRUE && del->type != JSON_FALSE) return mcp_fail(c, "\"delete\" is true or false");
    e.delete_keys = del && del->type == JSON_TRUE;
    if (e.value_add != 0.0f) { // one number, in one unit
        if (t.group == MCP_AG_ALL)
            return mcp_fail(c, "\"value_add\" needs a \"channel\": the curves of every channel have different units");
        if (t.kind == MCP_AK_BONE && (t.group == MCP_AG_ROTATION_EULER || (t.group == MCP_AG_ROTATION && t.curve_count == 4)))
            return mcp_fail(c, "\"value_add\" does not turn a bone: its curves are a quaternion. Write the new angles with set_keys "
                               "channel rotation_euler (or add to one component: rotation.w/x/y/z)");
        if (t.kind == MCP_AK_OBJECT && t.group == MCP_AG_ROTATION) e.value_add = (float)TL_DEG2RAD((double)e.value_add);
    }
    if (s->layers[layer].lock) return mcp_fail(c, "the layer \"%s\" is locked (unlock it or pass layer)", s->layers[layer].name);
    float* frames = NULL;
    McpKeyEditReport rep;
    char msg[600];
    if (!arg_which(c, &e, &frames)) return MCP_DONE;
    if (!mcp_anim_edit_check(s, &t, layer, &e, &rep, msg, sizeof msg)) {
        free(frames);
        return mcp_fail(c, "%s", msg);
    }
    mcp_anim_edit_apply(s, &t, layer, &e, &rep); // cannot fail
    free(frames);
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "edit_keys %.60s", s->objects[t.object].name);
    mcp_scene_refresh(s);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kint(&w, "curves", rep.curves);
    jw_kint(&w, "keys", rep.keys);
    if (!anim_layer_enabled(s, layer)) {
        jw_key(&w, "warnings");
        jw_arr_begin(&w);
        jw_str(&w, "the layer is muted (or another one is soloed): these keys do not show");
        jw_arr_end(&w);
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- shape_keys ---------------------------------------------------------------------------------------------------------

#define SK_MAX_KEYS 1024  // keys of one mesh after the call
#define SK_NAME_MAX 55    // what shapekey_unique_name keeps of a name

// A key as the call would leave the list: everything is validated on this before anything is written.
typedef struct SkName {
    char name[TL_SHAPEKEY_NAME_LEN];
    int orig; // its index in the mesh now, -1: made by this call
} SkName;

typedef struct SkAdd {
    const char* name;
    char relative[TL_SHAPEKEY_NAME_LEN]; // "": the Basis
    const char* vgroup;                  // NULL: none
    const JsonValue* co;                 // checked: 3 numbers per vertex
    const JsonValue* verts;              // checked, with "d": offsets over the relative key
    const JsonValue* d;
    bool from_mix;
    float lo, hi;
} SkAdd;

typedef struct SkPlan {
    SkName* list;
    int count;
    SkAdd* add;
    int adds;
    const JsonValue* remove; // checked names (array)
    const JsonValue* rename; // checked {old: new}
    const JsonValue* set;    // checked {name: number}
} SkPlan;

static int sk_list_find(const SkPlan* p, const char* name) {
    for (int i = 0; i < p->count; i++)
        if (strcmp(p->list[i].name, name) == 0) return i;
    return -1;
}

static int sk_unknown(McpCall* c, const SkPlan* p, const char* object, const char* where, const char* name) {
    char all[500] = "";
    size_t len = 0;
    for (int i = 0; i < p->count && len + TL_SHAPEKEY_NAME_LEN + 4 < sizeof all; i++)
        len += (size_t)snprintf(all + len, sizeof all - len, "%s\"%s\"", i ? ", " : "", p->list[i].name);
    mcp_fail(c, "%s: \"%s\" has no shape key \"%.60s\" at that point of the call (order: remove, rename, add, set); it has: %s", where,
             object, name, p->count ? all : "none (shape_keys add makes them)");
    return 0;
}

// A name for a new or renamed key. False after mcp_fail.
static bool sk_new_name(McpCall* c, const SkPlan* p, const char* where, const char* name) {
    if (!name || !name[0] || strlen(name) > SK_NAME_MAX) {
        mcp_fail(c, "%s: a shape key name is text of 1 to %d bytes", where, SK_NAME_MAX);
        return false;
    }
    if (sk_list_find(p, name) >= 0) {
        mcp_fail(c, "%s: there is already a shape key \"%s\": pick another name (to replace it, put it in \"remove\" in this call; to change "
                    "its value use \"set\")",
                 where, name);
        return false;
    }
    return true;
}

// The curves of the objects using the mesh that animate the value of a key of that name.
static bool sk_has_curves(const Scene* s, int mesh, const char* name) {
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(name, path, sizeof path);
    for (int i = 0; i < s->object_count; i++) {
        if (s->objects[i].type != OBJ_MESH || s->objects[i].mesh != mesh) continue;
        for (int l = 0; l < s->layer_count; l++) {
            const Action* a = anim_object_action(s, i, l, false);
            for (int k = 0; a && k < a->curve_count; k++)
                if (a->curves[k].channel == CH_PROP && !a->curves[k].bone[0] && strcmp(a->curves[k].prop, path) == 0) return true;
        }
    }
    return false;
}

static bool sk_numbers(const JsonValue* v, size_t n, double limit) {
    if (!v || v->type != JSON_ARRAY || v->count != n) return false;
    for (size_t i = 0; i < n; i++)
        if (v->items[i].type != JSON_NUMBER || !(fabs(v->items[i].num) <= limit)) return false;
    return true;
}

static bool sk_plan_add(McpCall* c, SkPlan* p, const Mesh* m, const char* object, const JsonValue* item, int i) {
    static const char* const known[] = { "name", "from_mix", "co", "offsets", "relative_to", "vgroup", "min", "max" };
    char where[40];
    snprintf(where, sizeof where, "add[%d]", i);
    if (item->type != JSON_OBJECT) return mcp_fail(c, "%s is an object {name, ...}", where), false;
    for (uint32_t k = 0; k < item->count; k++) {
        bool ok = false;
        for (int j = 0; !ok && j < (int)(sizeof known / sizeof known[0]); j++) ok = strcmp(item->members[k].key, known[j]) == 0;
        if (!ok)
            return mcp_fail(c, "%s has no field \"%.40s\": name, from_mix, co, offsets, relative_to, vgroup, min, max (values go in \"set\")",
                            where, item->members[k].key),
                   false;
    }
    SkAdd* a = &p->add[p->adds];
    memset(a, 0, sizeof *a);
    a->name = json_str(json_get(item, "name"), NULL);
    if (!p->count) { // the first key of a mesh is the reference
        snprintf(p->list[0].name, TL_SHAPEKEY_NAME_LEN, "Basis");
        p->list[0].orig = -1;
        p->count = 1;
    }
    if (!sk_new_name(c, p, where, a->name)) return false;

    const JsonValue* mix = json_get(item, "from_mix");
    if (mix && mix->type != JSON_TRUE && mix->type != JSON_FALSE) return mcp_fail(c, "%s.from_mix is true or false", where), false;
    a->from_mix = mix && mix->type == JSON_TRUE;
    a->co = json_get(item, "co");
    const JsonValue* off = json_get(item, "offsets");
    if ((a->co != NULL) + (off != NULL) + a->from_mix > 1)
        return mcp_fail(c, "%s: the shape comes from one of co, offsets or from_mix (none: the relative key's shape)", where), false;
    if (a->co && !sk_numbers(a->co, 3 * (size_t)m->vert_count, MCP_MESH_MAX_COORD))
        return mcp_fail(c, "%s.co is a flat [x,y,z, ...] with the positions of all %u vertices (%u finite numbers, the object's own "
                           "space); to move only some use offsets {verts, d}",
                        where, m->vert_count, 3 * m->vert_count),
               false;
    if (off) {
        a->verts = json_get(off, "verts");
        a->d = json_get(off, "d");
        if (!a->verts || a->verts->type != JSON_ARRAY || a->verts->count > m->vert_count)
            return mcp_fail(c, "%s.offsets is {verts: [indices], d: [x,y,z per index]}, at most %u indices", where, m->vert_count), false;
        uint8_t* seen = calloc(m->vert_count ? m->vert_count : 1, 1);
        if (!seen) return mcp_fail(c, "out of memory"), false;
        size_t k = 0;
        for (; k < a->verts->count; k++) {
            const JsonValue* v = &a->verts->items[k];
            if (v->type != JSON_NUMBER || v->num != floor(v->num) || v->num < 0 || v->num >= m->vert_count || seen[(uint32_t)v->num]) break;
            seen[(uint32_t)v->num] = 1;
        }
        free(seen);
        if (k < a->verts->count)
            return mcp_fail(c, "%s.offsets.verts[%zu] must be a vertex index %u..%u, each once (the mesh has %u vertices)", where, k, 0u,
                            m->vert_count ? m->vert_count - 1 : 0, m->vert_count),
                   false;
        if (!sk_numbers(a->d, 3 * (size_t)a->verts->count, MCP_MESH_MAX_COORD))
            return mcp_fail(c, "%s: offsets.d is a flat array with one triple per vertex of offsets.verts (%u finite numbers)", where,
                            3 * a->verts->count),
                   false;
    }

    const JsonValue* rel = json_get(item, "relative_to");
    if (rel) {
        if (rel->type != JSON_STRING) return mcp_fail(c, "%s.relative_to is the name of a shape key", where), false;
        if (sk_list_find(p, rel->str) < 0) return sk_unknown(c, p, object, where, rel->str), false;
        snprintf(a->relative, sizeof a->relative, "%s", rel->str);
    }
    const JsonValue* vg = json_get(item, "vgroup");
    if (vg && (vg->type != JSON_STRING || (vg->str[0] && mesh_vgroup_find(m, vg->str) < 0)))
        return mcp_fail(c, "%s.vgroup: \"%s\" has no vertex group \"%.60s\" (get_mesh lists vertex_groups; set_weights makes one)", where,
                        object, json_str(vg, "")),
               false;
    a->vgroup = vg ? vg->str : NULL;
    const JsonValue* lo = json_get(item, "min");
    const JsonValue* hi = json_get(item, "max");
    double l = lo ? json_num(lo, NAN) : 0.0, h = hi ? json_num(hi, NAN) : 1.0;
    if (!(l >= -10.0 && l <= 10.0 && h >= -10.0 && h <= 10.0 && h - l >= 0.001))
        return mcp_fail(c, "%s: min and max (the value's range, default 0..1) are numbers from -10 to 10 with max at least 0.001 over min",
                        where),
               false;
    a->lo = (float)l;
    a->hi = (float)h;

    snprintf(p->list[p->count].name, TL_SHAPEKEY_NAME_LEN, "%s", a->name);
    p->list[p->count++].orig = -1;
    p->adds++;
    return true;
}

// Reads and checks the whole call on the list of names; nothing is written. The caller frees p->list and p->add.
static bool sk_plan(McpCall* c, SkPlan* p, const Scene* s, const Mesh* m, int obj, int mi) {
    const char* object = s->objects[obj].name;
    const JsonValue* add = mcp_arg(c, "add");
    p->remove = mcp_arg(c, "remove");
    p->rename = mcp_arg(c, "rename");
    p->set = mcp_arg(c, "set");
    if (add && add->type != JSON_ARRAY) return mcp_fail(c, "\"add\" is a list: [{name, co | offsets | from_mix, ...}]"), false;
    if (p->remove && p->remove->type != JSON_ARRAY) return mcp_fail(c, "\"remove\" is a list of shape key names"), false;
    if (p->rename && p->rename->type != JSON_OBJECT) return mcp_fail(c, "\"rename\" is {\"old name\": \"new name\"}"), false;
    if (p->set && p->set->type != JSON_OBJECT) return mcp_fail(c, "\"set\" is {\"shape key name\": value}"), false;
    if (!(add && add->count) && !(p->remove && p->remove->count) && !(p->rename && p->rename->count) && !(p->set && p->set->count))
        return mcp_fail(c, "nothing to do: give add, set, rename or remove (get_mesh what=shape_keys reads the keys)"), false;
    int have = m->sk ? m->sk->count : 0;
    size_t adds = add ? add->count : 0;
    if ((size_t)have + adds + 1 > SK_MAX_KEYS) return mcp_fail(c, "a mesh takes at most %d shape keys by this tool", SK_MAX_KEYS), false;
    p->list = calloc((size_t)have + adds + 1, sizeof *p->list);
    p->add = calloc(adds + 1, sizeof *p->add);
    if (!p->list || !p->add) return mcp_fail(c, "out of memory"), false;
    for (int i = 0; i < have; i++) {
        memcpy(p->list[i].name, m->sk->keys[i].name, TL_SHAPEKEY_NAME_LEN);
        p->list[i].orig = i;
    }
    p->count = have;

    bool gone_basis = false;
    for (uint32_t i = 0; p->remove && i < p->remove->count; i++) {
        const char* name = json_str(&p->remove->items[i], NULL);
        if (!name) return mcp_fail(c, "remove[%u] is a shape key name", i), false;
        int k = sk_list_find(p, name);
        if (k < 0) return sk_unknown(c, p, object, "remove", name), false;
        gone_basis |= p->list[k].orig == 0;
        memmove(p->list + k, p->list + k + 1, sizeof *p->list * (size_t)(p->count - k - 1));
        p->count--;
    }
    if (gone_basis && p->count)
        return mcp_fail(c, "the Basis (\"%s\") is the reference shape: it is removed only together with every other key (list them all "
                           "in \"remove\")",
                        m->sk->keys[0].name),
               false;

    for (uint32_t i = 0; p->rename && i < p->rename->count; i++) {
        const char* from = p->rename->members[i].key;
        const char* to = json_str(&p->rename->members[i].value, NULL);
        int k = sk_list_find(p, from);
        if (k < 0) return sk_unknown(c, p, object, "rename", from), false;
        if (to && strcmp(to, from) == 0) continue;
        if (!sk_new_name(c, p, "rename", to)) return false;
        // curves left by a removed key under the new name would double the renamed key's own
        int was = shapekey_find(m, to);
        bool left_over = was < 0;
        if (was >= 0) {
            left_over = true;
            for (int j = 0; left_over && j < p->count; j++) left_over = p->list[j].orig != was;
        }
        if (left_over && sk_has_curves(s, mi, to) && sk_has_curves(s, mi, from))
            return mcp_fail(c, "rename: the action still has the curves of a removed key \"%s\" and \"%s\" has its own: pick another name",
                            to, from),
                   false;
        snprintf(p->list[k].name, TL_SHAPEKEY_NAME_LEN, "%s", to);
    }

    for (uint32_t i = 0; add && i < add->count; i++)
        if (!sk_plan_add(c, p, m, object, &add->items[i], (int)i)) return false;

    for (uint32_t i = 0; p->set && i < p->set->count; i++) {
        const char* name = p->set->members[i].key;
        const JsonValue* v = &p->set->members[i].value;
        int k = sk_list_find(p, name);
        if (k < 0) return sk_unknown(c, p, object, "set", name), false;
        if (k == 0) return mcp_fail(c, "set: the Basis (\"%s\") has no value: set the other shape keys", name), false;
        if (v->type != JSON_NUMBER || !(fabs(v->num) <= MCP_ANIM_MAX_VALUE))
            return mcp_fail(c, "set: the value of \"%s\" is a finite number (usually 0..1)", name), false;
    }
    return true;
}

// The checked plan on the mesh, but for the curves of renamed keys (they come after everything that can fail). False
// only without memory.
static bool sk_apply(const SkPlan* p, Mesh* m) {
    // the Basis last: removed only when it is the one left
    for (int basis = 0; basis < 2; basis++) {
        char first[TL_SHAPEKEY_NAME_LEN] = "";
        if (m->sk && m->sk->count) memcpy(first, m->sk->keys[0].name, sizeof first);
        for (uint32_t i = 0; p->remove && i < p->remove->count; i++) {
            int k = shapekey_find(m, p->remove->items[i].str);
            if (k >= 0 && (basis || strcmp(first, p->remove->items[i].str) != 0)) shapekey_remove(m, k);
        }
    }
    for (uint32_t i = 0; p->rename && i < p->rename->count; i++)
        shapekey_rename(m, shapekey_find(m, p->rename->members[i].key), p->rename->members[i].value.str, NULL);
    if (p->adds && !(m->sk && m->sk->count) && shapekey_add(m, "Basis", false) < 0) return false;
    vec3* pos = p->adds ? malloc(sizeof *pos * (m->vert_count ? m->vert_count : 1)) : NULL;
    if (p->adds && !pos) return false;
    bool ok = true;
    for (int i = 0; ok && i < p->adds; i++) {
        const SkAdd* a = &p->add[i];
        int rel = a->relative[0] ? shapekey_find(m, a->relative) : 0;
        int k = shapekey_add(m, a->name, a->from_mix);
        if (k < 0) {
            ok = false;
            break;
        }
        if (a->co) {
            for (uint32_t v = 0; v < m->vert_count; v++)
                pos[v] = v3((float)a->co->items[3 * (size_t)v].num, (float)a->co->items[3 * (size_t)v + 1].num,
                            (float)a->co->items[3 * (size_t)v + 2].num);
            ok = shapekey_set_positions(m, k, pos);
        } else if (!a->from_mix) {
            shapekey_positions(m, rel, pos);
            for (uint32_t j = 0; a->verts && j < a->verts->count; j++) {
                uint32_t v = (uint32_t)a->verts->items[j].num;
                pos[v] = v3_add(pos[v], v3((float)a->d->items[3 * (size_t)j].num, (float)a->d->items[3 * (size_t)j + 1].num,
                                           (float)a->d->items[3 * (size_t)j + 2].num));
            }
            ok = shapekey_set_positions(m, k, pos);
        }
        m->sk->keys[k].relative = rel;
        if (a->vgroup) snprintf(m->sk->keys[k].vgroup, sizeof m->sk->keys[k].vgroup, "%s", a->vgroup);
        shapekey_set_range(m, k, a->lo, a->hi);
    }
    free(pos);
    if (!ok) return false;
    for (uint32_t i = 0; p->set && i < p->set->count; i++)
        shapekey_set_value(m, shapekey_find(m, p->set->members[i].key), (float)p->set->members[i].value.num);
    return true;
}

static int t_shape_keys(McpCall* c) {
    Scene* s = c->host->scene;
    int obj, mi;
    Mesh* m = mcp_need_mesh(c, "object", false, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    if (m->sk && m->sk->edit_key >= 0)
        return mcp_fail(c, "\"%s\" is in Edit Mode: shape keys are changed in Object Mode", s->objects[obj].name);
    SkPlan p;
    memset(&p, 0, sizeof p);
    ShapeKeys* before = NULL; // the keys as they are (the offsets shared, copy on write)
    float* asked = NULL;
    if (!sk_plan(c, &p, s, m, obj, mi)) goto done;
    size_t sets = p.set ? p.set->count : 0;
    asked = malloc(sizeof *asked * (sets + 1));
    if (!asked || !shapekeys_copy(&before, m->sk)) {
        mcp_fail(c, "out of memory");
        goto done;
    }
    uint32_t revision = m->sk ? m->sk->revision : 0;
    bool ok = sk_apply(&p, m);
    if (!ok) { // rule 1: the keys back as they were
        shapekeys_free(m->sk);
        m->sk = before;
        before = NULL;
        if (m->sk) m->sk->revision = revision + 1;
        mcp_fail(c, "out of memory making the shape keys: nothing changed");
        goto done;
    }
    if (m->sk && m->sk->revision <= revision) m->sk->revision = revision; // a list made anew never goes back
    shapekeys_touch(m);
    for (uint32_t i = 0; p.rename && i < p.rename->count; i++)
        if (strcmp(p.rename->members[i].key, p.rename->members[i].value.str) != 0)
            rig_shapekey_renamed(s, mi, p.rename->members[i].key, p.rename->members[i].value.str);
    bool structure = p.adds > 0 || (p.remove && p.remove->count);
    for (uint32_t i = 0; !structure && p.rename && i < p.rename->count; i++)
        structure = strcmp(p.rename->members[i].key, p.rename->members[i].value.str) != 0;
    for (size_t i = 0; i < sets; i++) asked[i] = m->sk->keys[shapekey_find(m, p.set->members[i].key)].value;
    mcp_scene_refresh(s);
    m = &s->meshes[mi];

    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_kint(&w, "topo", m->topo_stamp);
    jw_key(&w, "keys");
    jw_arr_begin(&w);
    for (int k = 0; m->sk && k < m->sk->count; k++) {
        jw_obj_begin(&w);
        jw_kstr(&w, "name", m->sk->keys[k].name);
        jw_kint(&w, "index", k);
        jw_key(&w, "value");
        mcp_jw_num(&w, m->sk->keys[k].value);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    mcp_jw_shared_with(&w, s, mi, obj);

    bool values_changed = false;
    int warnings = 0;
    char text[400];
#define SK_WARN(...)                              \
    do {                                          \
        if (!warnings++) {                        \
            jw_key(&w, "warnings");               \
            jw_arr_begin(&w);                     \
        }                                         \
        snprintf(text, sizeof text, __VA_ARGS__); \
        jw_str(&w, text);                         \
    } while (0)
    for (size_t i = 0; i < sets; i++) {
        const char* name = p.set->members[i].key;
        double want = p.set->members[i].value.num;
        int k = shapekey_find(m, name);
        const ShapeKey* kb = &m->sk->keys[k];
        int old = before ? p.list[k].orig : -1;
        values_changed |= old < 0 || before->keys[old].value != kb->value;
        if ((float)want < kb->slider_min || (float)want > kb->slider_max)
            SK_WARN("\"%s\": %g is outside the slider range %g..%g, clamped to it (min and max are given when the key is added)", name, want,
                    kb->slider_min, kb->slider_max);
        if (kb->value != asked[i])
            SK_WARN("the animation (keys or a driver) puts \"%s\" back to %g at frame %d: write the value with set_keys, channel "
                    "shape_key:%s",
                    name, kb->value, s->frame_current, name);
    }
    for (uint32_t i = 0; p.remove && i < p.remove->count; i++) {
        const char* name = p.remove->items[i].str;
        if (shapekey_find(m, name) < 0 && sk_has_curves(s, mi, name))
            SK_WARN("the curves animating the removed \"%s\" stay in the action: a new key of that name takes them", name);
    }
#undef SK_WARN
    if (warnings) jw_arr_end(&w);
    jw_obj_end(&w);
    if (structure || values_changed) {
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "shape_keys %.60s", s->objects[obj].name);
    }
    mcp_put_json(c, &w);
done:
    shapekeys_free(before);
    free(asked);
    free(p.list);
    free(p.add);
    return MCP_DONE;
}

// --- The table --------------------------------------------------------------------------------------------------------

static const McpToolInfo k_anim_tools[] = {
    { "set_keys", "Set keys", "Writes many keys on one channel in one call (one undo step). keys: [[frame, v...], ...] or "
      "[{frame, value, interpolation, easing, handles, type}]; location, scale and object rotation take x,y,z (rotation in "
      "degrees), bone rotation w,x,y,z (or channel rotation_euler, degrees). A key on a frame that has one replaces it. The "
      "values are the chosen layer's own curve (insert_keyframes instead solves against the other layers). Check with "
      "get_keys values_at or render_view frame.",
      S_OBJ P_TARGET ","
      "\"keys\":{\"type\":\"array\",\"description\":\"[frame, value...] or {frame, value, ...} each\"},"
      P_STR("interpolation", "default BEZIER: CONSTANT LINEAR BEZIER SINE QUAD CUBIC QUART QUINT EXPO CIRC BACK BOUNCE ELASTIC") ","
      P_STR("easing", "AUTO EASE_IN EASE_OUT EASE_IN_OUT") "," P_STR("handles", "AUTO_CLAMPED AUTO VECTOR ALIGNED FREE PLATEAU") ","
      P_BOOL("replace", "first remove this channel's keys between the first and last frame given") ","
      P_STR("action", "write into this named action (made when missing) instead of a layer: it poses nothing until a constraint of type ACTION reads it")
      REQ("\"object\",\"channel\",\"keys\""), true, false, false, t_set_keys },
    { "get_keys", "Get keys", "Every key of an object's (or a bone's) curves on a layer, in pages: curves and a flat list "
      "[curve index, frame, value, interpolation], rotation of objects in degrees. values_at: the animation as the layers "
      "evaluate it at those frames (the scene does not move).",
      S_OBJ P_TARGET "," P_NUM("start", "first key of the page, default 0") "," P_NUM("count", "default 2000, at most 50000") ","
      P_STR("action", "the keys of this named action instead of a layer's") ","
      P_BOOL("handles", "rows also have easing, handle type and key type") ","
      "\"values_at\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"description\":\"frames to evaluate, at most 512\"}"
      REQ("\"object\""), false, false, false, t_get_keys },
    { "edit_keys", "Edit keys", "Changes or deletes keys that exist (one undo step): of one channel, or of every curve of the "
      "object (or bone) without \"channel\"; the keys of \"range\" or \"frames\", or all of them. interpolation, easing, handles, "
      "type; extrapolation or cyclic (the whole curve); move (frames added), scale about pivot (frames), value_add (the "
      "channel's unit, object rotation in degrees); delete: true goes alone, and a curve left empty is removed. A move that "
      "would put a key on one that stays is refused. The keys selected in the editors do not change. Read with get_keys.",
      S_OBJ P_TARGET ","
      "\"range\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"description\":\"[first, last] frame, both included\"},"
      "\"frames\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"description\":\"frames of the keys\"},"
      P_STR("interpolation", "CONSTANT LINEAR BEZIER SINE QUAD CUBIC QUART QUINT EXPO CIRC BACK BOUNCE ELASTIC") ","
      P_STR("easing", "AUTO EASE_IN EASE_OUT EASE_IN_OUT") "," P_STR("handles", "AUTO_CLAMPED AUTO VECTOR ALIGNED FREE PLATEAU") ","
      P_STR("type", "KEYFRAME BREAKDOWN MOVING_HOLD EXTREME JITTER GENERATED") ","
      P_ANY("extrapolation", "CONSTANT LINEAR CYCLE CYCLE_OFFSET PINGPONG, or {pre, post}") ","
      P_BOOL("cyclic", "true: CYCLE on both sides; false: CONSTANT") "," P_NUM("move", "frames added to the keys") ","
      P_NUM("scale", "frames scaled about pivot, above 0") "," P_NUM("pivot", "of scale, default the current frame") ","
      P_NUM("value_add", "added to the values, needs channel") "," P_BOOL("delete", "remove the keys")
      REQ("\"object\""), true, false, true, t_edit_keys },
    { "shape_keys", "Shape keys", "Adds, sets, renames and removes the shape keys of a mesh object in one call (one undo step), "
      "applied in this order: remove, rename, add, set. The Basis (reference shape) is made with the first key. add: {name, and "
      "the shape from co (flat x,y,z of every vertex, object space) or offsets {verts, d} over relative_to (default the Basis) or "
      "from_mix (the mix of that moment); vgroup; min, max (default 0..1)}. A new key has value 1. rename moves the animation "
      "curves along. A keyed value is animated with set_keys channel shape_key:<name>. Read with get_mesh what=shape_keys.",
      S_OBJ P_STR("object", "a mesh object") ","
      "\"add\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"{name, co | offsets | from_mix, relative_to, vgroup, min, max}\"},"
      "\"set\":{\"type\":\"object\",\"description\":\"{name: value}\"},"
      "\"rename\":{\"type\":\"object\",\"description\":\"{old name: new name}\"},"
      "\"remove\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"names; the Basis only with all the others\"},"
      P_NUM("topo", "from get_mesh: refuse if the topology changed")
      REQ("\"object\""), true, false, false, t_shape_keys },
};

McpToolTable mcp_tools_anim_table(void) {
    return (McpToolTable){ k_anim_tools, (int)(sizeof k_anim_tools / sizeof k_anim_tools[0]) };
}
