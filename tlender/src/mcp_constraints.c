// The constraint stacks through the MCP (mcp_constraints.h).
#include "mcp_constraints.h"

#include "action.h"
#include "anim.h"
#include "armature.h"
#include "constraint_stack.h"
#include "mcp_tool_util.h"
#include "rig.h"
#include "scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAD_PER_DEG (3.14159265358979323846 / 180.0)
#define CONS_MAX_NAMES 64 // names in one apply / remove list, entries in one add

// --- The types and the fields ------------------------------------------------------------------------------------------

typedef struct ConKind {
    const char* name;
    int type;
} ConKind;

static const ConKind k_kinds[] = {
    { "IK", CON_IK },
    { "COPY_LOCATION", CON_COPY_LOCATION },
    { "COPY_ROTATION", CON_COPY_ROTATION },
    { "COPY_SCALE", CON_COPY_SCALE },
    { "COPY_TRANSFORMS", CON_COPY_TRANSFORMS },
    { "DAMPED_TRACK", CON_DAMPED_TRACK },
    { "TRACK_TO", CON_TRACK_TO },
    { "LOCKED_TRACK", CON_LOCKED_TRACK },
    { "STRETCH_TO", CON_STRETCH_TO },
    { "CHILD_OF", CON_CHILD_OF },
    { "LIMIT_LOCATION", CON_LIMIT_LOCATION },
    { "LIMIT_ROTATION", CON_LIMIT_ROTATION },
    { "LIMIT_SCALE", CON_LIMIT_SCALE },
    { "LIMIT_DISTANCE", CON_LIMIT_DISTANCE },
    { "MAINTAIN_VOLUME", CON_MAINTAIN_VOLUME },
    { "TRANSFORMATION", CON_TRANSFORMATION },
    { "ARMATURE", CON_ARMATURE },
    { "ACTION", CON_ACTION },
    { "SPLINE_IK", CON_SPLINE_IK },
};
#define KINDS ((int)(sizeof k_kinds / sizeof k_kinds[0]))

static const char* kind_name(int type) {
    for (int i = 0; i < KINDS; i++)
        if (k_kinds[i].type == type) return k_kinds[i].name;
    return "OTHER"; // Camera Solver (motion tracking): these tools only list, switch and remove it
}

static void kind_list(char* out, size_t cap) {
    size_t len = 0;
    for (int i = 0; i < KINDS && len + 24 < cap; i++)
        len += (size_t)snprintf(out + len, cap - len, "%s%s", i ? ", " : "", k_kinds[i].name);
}

#define BIT(t) (1ull << (t))
#define COPIES (BIT(CON_COPY_LOCATION) | BIT(CON_COPY_ROTATION) | BIT(CON_COPY_SCALE))
#define LIMITS (BIT(CON_LIMIT_LOCATION) | BIT(CON_LIMIT_ROTATION) | BIT(CON_LIMIT_SCALE))
#define TRACKS (BIT(CON_DAMPED_TRACK) | BIT(CON_TRACK_TO) | BIT(CON_LOCKED_TRACK))
#define EVERY (~0ull)
#define TARGETED 0ull // the types constraint_has_target says
#define TARGETED_OR_LIST (1ull << 63) // those and the ones with a list of bones (ARMATURE, SPLINE_IK)
#define XFORM BIT(CON_TRANSFORMATION)
#define ACT BIT(CON_ACTION)
#define SPLINE BIT(CON_SPLINE_IK)

typedef struct ConField {
    const char* name;
    uint64_t types;
} ConField;

enum {
    F_NAME, F_INFLUENCE, F_ENABLED, F_OWNER_SPACE, F_TARGET_SPACE, F_TARGET_OBJECT, F_TARGET_BONE, F_HEAD_TAIL, F_POLE_BONE,
    F_POLE_ANGLE, F_CHAIN, F_ITERATIONS, F_USE_TAIL, F_STRETCH, F_AXES, F_INVERT, F_OFFSET, F_MIN, F_MAX, F_TRACK_AXIS,
    F_UP_AXIS, F_LOCK_AXIS, F_VOLUME, F_REST_LENGTH, F_SET_INVERSE, F_DISTANCE, F_MODE, F_FREE_AXIS,
    F_FROM, F_TO, F_MAP, F_FROM_MIN, F_FROM_MAX, F_TO_MIN, F_TO_MAX, F_EXTRAPOLATE, F_MIX, F_EULER_ORDER, F_ACTION,
    F_CHANNEL, F_FRAME_START, F_FRAME_END, F_TARGETS, F_CONTROLS, F_Y_SCALE, F_XZ_SCALE, F_EVEN, F_CTRL_ROT,
    F_SPACE_OBJECT, F_SPACE_BONE, F_CHANNELS, F_POWER, F_UNIFORM, F_ADD_SCALES, F_REMOVE_SHEAR, F_WEIGHT,
    F_ORIENT_WEIGHT, F_USE_ROTATION, F_USE_LOCATION, F_SOLVER, F_AFFECT_TRANSFORM, F_LEGACY, F_KEEP_AXIS,
    F_VOLUME_AXES, F_BULGE_MIN, F_BULGE_MAX, F_BULGE_SMOOTH, F_TARGET_Z, F_VOLUME_MODE, F_COUNT
};

static const ConField k_fields[F_COUNT] = {
    [F_NAME] = { "name", EVERY },
    [F_INFLUENCE] = { "influence", EVERY },
    [F_ENABLED] = { "enabled", EVERY },
    [F_OWNER_SPACE] = { "owner_space", EVERY },
    [F_TARGET_SPACE] = { "target_space", TARGETED },
    [F_TARGET_OBJECT] = { "target_object", TARGETED_OR_LIST },
    [F_TARGET_BONE] = { "target_bone", TARGETED },
    [F_HEAD_TAIL] = { "head_tail", TARGETED },
    [F_POLE_BONE] = { "pole_bone", BIT(CON_IK) },
    [F_POLE_ANGLE] = { "pole_angle", BIT(CON_IK) },
    [F_CHAIN] = { "chain", BIT(CON_IK) | SPLINE },
    [F_ITERATIONS] = { "iterations", BIT(CON_IK) },
    [F_USE_TAIL] = { "use_tail", BIT(CON_IK) },
    [F_STRETCH] = { "stretch", BIT(CON_IK) },
    [F_AXES] = { "axes", COPIES | LIMITS },
    [F_INVERT] = { "invert", COPIES },
    [F_OFFSET] = { "offset", COPIES },
    [F_MIN] = { "min", LIMITS | ACT },
    [F_MAX] = { "max", LIMITS | ACT },
    [F_TRACK_AXIS] = { "track_axis", TRACKS },
    [F_UP_AXIS] = { "up_axis", BIT(CON_TRACK_TO) },
    [F_LOCK_AXIS] = { "lock_axis", BIT(CON_LOCKED_TRACK) },
    [F_VOLUME] = { "volume", BIT(CON_STRETCH_TO) | BIT(CON_MAINTAIN_VOLUME) },
    [F_REST_LENGTH] = { "rest_length", BIT(CON_STRETCH_TO) },
    [F_SET_INVERSE] = { "set_inverse", BIT(CON_CHILD_OF) },
    [F_DISTANCE] = { "distance", BIT(CON_LIMIT_DISTANCE) },
    [F_MODE] = { "mode", BIT(CON_LIMIT_DISTANCE) },
    [F_FREE_AXIS] = { "free_axis", BIT(CON_MAINTAIN_VOLUME) },
    [F_FROM] = { "from", XFORM },
    [F_TO] = { "to", XFORM },
    [F_MAP] = { "map", XFORM },
    [F_FROM_MIN] = { "from_min", XFORM },
    [F_FROM_MAX] = { "from_max", XFORM },
    [F_TO_MIN] = { "to_min", XFORM },
    [F_TO_MAX] = { "to_max", XFORM },
    [F_EXTRAPOLATE] = { "extrapolate", XFORM },
    [F_MIX] = { "mix", XFORM | ACT | BIT(CON_COPY_ROTATION) | BIT(CON_COPY_TRANSFORMS) },
    [F_EULER_ORDER] = { "euler_order", BIT(CON_COPY_ROTATION) | BIT(CON_LIMIT_ROTATION) },
    [F_ACTION] = { "action", ACT },
    [F_CHANNEL] = { "channel", ACT },
    [F_FRAME_START] = { "frame_start", ACT },
    [F_FRAME_END] = { "frame_end", ACT },
    [F_TARGETS] = { "targets", BIT(CON_ARMATURE) },
    [F_CONTROLS] = { "controls", SPLINE },
    [F_Y_SCALE] = { "y_scale", SPLINE },
    [F_XZ_SCALE] = { "xz_scale", SPLINE },
    [F_EVEN] = { "even_divisions", SPLINE },
    [F_CTRL_ROT] = { "use_control_rotation", SPLINE },
    [F_SPACE_OBJECT] = { "space_object", EVERY },
    [F_SPACE_BONE] = { "space_bone", EVERY },
    [F_CHANNELS] = { "channels", BIT(CON_CHILD_OF) },
    [F_POWER] = { "power", BIT(CON_COPY_SCALE) },
    [F_UNIFORM] = { "uniform", BIT(CON_COPY_SCALE) },
    [F_ADD_SCALES] = { "add_scales", BIT(CON_COPY_SCALE) },
    [F_REMOVE_SHEAR] = { "remove_shear", BIT(CON_COPY_TRANSFORMS) },
    [F_WEIGHT] = { "weight", BIT(CON_IK) },
    [F_ORIENT_WEIGHT] = { "orient_weight", BIT(CON_IK) },
    [F_USE_ROTATION] = { "use_rotation", BIT(CON_IK) },
    [F_USE_LOCATION] = { "use_location", BIT(CON_IK) },
    [F_SOLVER] = { "solver", BIT(CON_IK) },
    [F_AFFECT_TRANSFORM] = { "affect_transform", LIMITS },
    [F_LEGACY] = { "legacy", BIT(CON_LIMIT_ROTATION) },
    [F_KEEP_AXIS] = { "keep_axis", BIT(CON_STRETCH_TO) },
    [F_VOLUME_AXES] = { "volume_axes", BIT(CON_STRETCH_TO) },
    [F_BULGE_MIN] = { "bulge_min", BIT(CON_STRETCH_TO) },
    [F_BULGE_MAX] = { "bulge_max", BIT(CON_STRETCH_TO) },
    [F_BULGE_SMOOTH] = { "bulge_smooth", BIT(CON_STRETCH_TO) },
    [F_TARGET_Z] = { "target_z", BIT(CON_TRACK_TO) },
    [F_VOLUME_MODE] = { "volume_mode", BIT(CON_MAINTAIN_VOLUME) },
};

static const char* const k_spaces[] = { "WORLD", "POSE", "LOCAL_WITH_PARENT", "LOCAL", "CUSTOM" }; // ConSpace
static const char* const k_kinds3[] = { "LOCATION", "ROTATION", "SCALE" };
static const char* const k_conmix[MIX_COUNT] = { "REPLACE", "ADD", "MULTIPLY", "BEFORE", "AFTER" };
static const char* const k_actmix[ACTMIX_COUNT] = { "BEFORE_FULL", "BEFORE", "BEFORE_SPLIT", "AFTER_FULL", "AFTER", "AFTER_SPLIT" };
static const char* const k_rotmix[] = { "REPLACE", "OFFSET", "ADD", "BEFORE", "AFTER" };            // CopyRotMix
static const char* const k_xfmix[] = { "REPLACE", "BEFORE", "AFTER", "BEFORE_SPLIT", "AFTER_SPLIT", "BEFORE_FULL",
                                       "AFTER_FULL" };                                              // CopyXformMix
static const char* const k_orders[] = { "AUTO", "XYZ", "XZY", "YXZ", "YZX", "ZXY", "ZYX" };          // RotOrder
static const char* const k_channels[CONCH_COUNT] = { "location.x", "location.y", "location.z", "rotation.x", "rotation.y",
                                                     "rotation.z", "scale.x",    "scale.y",    "scale.z" };
static const char* const k_yscale[] = { "NONE", "FIT_CURVE", "BONE_ORIGINAL" };                    // SplineYScale
static const char* const k_xzscale[] = { "NONE", "BONE_ORIGINAL", "INVERSE_PRESERVE", "VOLUME_PRESERVE" };
static const char* const k_solvers[] = { "STANDARD", "FABRIK" };                                  // IkSolverType
static const char* const k_keep[] = { "SWING", "X", "Z" };
static const char* const k_volaxes[] = { "XZ", "X", "Z", "NONE" };
static const char* const k_volmode[] = { "STRICT", "UNIFORM", "SINGLE_AXIS" };                    // VolumeMode
#define COUNT_OF(a) ((int)(sizeof(a) / sizeof(a)[0]))
static const char* const k_tracks[] = { "X", "Y", "Z", "-X", "-Y", "-Z" };
static const char* const k_axis[] = { "X", "Y", "Z" };
static const char* const k_dist[] = { "INSIDE", "OUTSIDE", "ON_SURFACE" };

static bool field_allowed(int f, int type) {
    if (k_fields[f].types == TARGETED) return constraint_has_target(type);
    if (k_fields[f].types == TARGETED_OR_LIST) return constraint_has_target(type) || constraint_uses_list(type);
    return k_fields[f].types == EVERY || (type >= 0 && type < 64 && (k_fields[f].types & BIT(type)));
}

// The types a field belongs to, for the message.
static void field_owners(int f, char* out, size_t cap) {
    if (k_fields[f].types == TARGETED || k_fields[f].types == TARGETED_OR_LIST) {
        snprintf(out, cap, "the types with a target");
        return;
    }
    size_t len = 0;
    out[0] = 0;
    for (int i = 0; i < KINDS && len + 24 < cap; i++)
        if (k_fields[f].types & BIT(k_kinds[i].type))
            len += (size_t)snprintf(out + len, cap - len, "%s%s", len ? ", " : "", k_kinds[i].name);
}

// --- One entry's fields on a constraint --------------------------------------------------------------------------------

typedef struct Owner {
    ConOwnerRef ref;
    const char* bone; // "" for an object's stack
} Owner;

static int pick(const JsonValue* v, const char* const* names, int n) {
    for (int i = 0; v->type == JSON_STRING && i < n; i++)
        if (strcmp(v->str, names[i]) == 0) return i;
    return -1;
}

static bool number_in(const JsonValue* v, double lo, double hi) { return v->type == JSON_NUMBER && v->num >= lo && v->num <= hi; }

static bool axes_value(const JsonValue* v, bool out[3]) {
    if (v->type != JSON_STRING) return false;
    bool got[3] = { false, false, false };
    for (const char* p = v->str; *p; p++) {
        int k = *p == 'X' || *p == 'x' ? 0 : *p == 'Y' || *p == 'y' ? 1 : *p == 'Z' || *p == 'z' ? 2 : -1;
        if (k < 0 || got[k]) return false;
        got[k] = true;
    }
    memcpy(out, got, sizeof got);
    return true;
}

// A bone name field: a string shorter than TL_BONE_NAME_LEN ("" clears).
static bool name_value(const JsonValue* v) { return v->type == JSON_STRING && strlen(v->str) < TL_BONE_NAME_LEN; }

// Applies one field (not name, type or the target, handled by entry_apply). False after mcp_fail.
static bool field_apply(McpCall* c, BoneConstraint* k, int f, const JsonValue* v, const char* at) {
    bool flag = v->type == JSON_TRUE;
    bool is_bool = v->type == JSON_TRUE || v->type == JSON_FALSE;
    const char* want = NULL;
    int i = 0;
    switch (f) {
    case F_INFLUENCE:
        if (number_in(v, 0, 1)) k->influence = (float)v->num;
        else want = "a number from 0 to 1";
        break;
    case F_HEAD_TAIL:
        if (number_in(v, 0, 1)) k->head_tail = (float)v->num;
        else want = "a number from 0 to 1 (the point on the target bone: 0 head, 1 tail)";
        break;
    case F_FROM:
    case F_TO:
        i = pick(v, k_kinds3, 3);
        if (i < 0) want = "LOCATION, ROTATION or SCALE";
        else constraint_xform_set_mode(k, f == F_FROM ? i : k->xform.from, f == F_TO ? i : k->xform.to);
        break;
    case F_FROM_MIN:
    case F_FROM_MAX:
    case F_TO_MIN:
    case F_TO_MAX: {
        bool ok = v->type == JSON_ARRAY && v->count == 3;
        for (int n = 0; ok && n < 3; n++) ok = number_in(&v->items[n], -1e7, 1e7);
        bool rot = (f == F_FROM_MIN || f == F_FROM_MAX ? k->xform.from : k->xform.to) == 1;
        float* to = f == F_FROM_MIN ? k->xform.from_min : f == F_FROM_MAX ? k->xform.from_max
                    : f == F_TO_MIN ? k->xform.to_min : k->xform.to_max;
        for (int n = 0; ok && n < 3; n++) to[n] = (float)(v->items[n].num * (rot ? RAD_PER_DEG : 1.0));
        if (!ok) want = "[x, y, z] (degrees when that side is ROTATION)";
        break;
    }
    case F_MAP: {
        const char* t = v->type == JSON_STRING ? v->str : "";
        bool ok = strlen(t) == 3 && strspn(t, "XYZ") == 3;
        for (int n = 0; ok && n < 3; n++) k->xform.map[n] = (uint8_t)(t[n] - 'X');
        if (!ok) want = "3 letters of X, Y, Z: the target axis that drives the owner's X, Y and Z (\"XYZ\" by default)";
        break;
    }
    case F_MIX: {
        const char* const* names = k->type == CON_TRANSFORMATION ? k_conmix : k->type == CON_ACTION ? k_actmix
                                   : k->type == CON_COPY_ROTATION ? k_rotmix : k_xfmix;
        int n = k->type == CON_TRANSFORMATION ? MIX_COUNT : k->type == CON_ACTION ? ACTMIX_COUNT
                : k->type == CON_COPY_ROTATION ? COUNT_OF(k_rotmix) : COUNT_OF(k_xfmix);
        i = pick(v, names, n);
        if (i < 0)
            want = k->type == CON_TRANSFORMATION ? "REPLACE, ADD, MULTIPLY, BEFORE or AFTER"
                   : k->type == CON_ACTION ? "BEFORE_FULL, BEFORE, BEFORE_SPLIT, AFTER_FULL, AFTER or AFTER_SPLIT"
                   : k->type == CON_COPY_ROTATION ? "REPLACE, OFFSET, ADD, BEFORE or AFTER"
                   : "REPLACE, BEFORE_FULL, BEFORE, BEFORE_SPLIT, AFTER_FULL, AFTER or AFTER_SPLIT";
        else if (k->type == CON_TRANSFORMATION) k->xform.mix = (uint8_t)i;
        else if (k->type == CON_ACTION) k->act.mix = (uint8_t)i;
        else k->mix = (uint8_t)i;
        break;
    }
    case F_EULER_ORDER:
        i = pick(v, k_orders, COUNT_OF(k_orders));
        if (i < 0) want = "AUTO (the bone's), XYZ, XZY, YXZ, YZX, ZXY or ZYX";
        else k->euler_order = (uint8_t)i;
        break;
    case F_CHANNEL:
        i = pick(v, k_channels, CONCH_COUNT);
        if (i < 0) want = "one axis of the target: location.x, rotation.y, scale.z...";
        else k->act.channel = (uint8_t)i;
        break;
    case F_ACTION: {
        if (v->type != JSON_STRING || !v->str[0] || strlen(v->str) >= sizeof k->act.action) want = "the name of an action";
        else snprintf(k->act.action, sizeof k->act.action, "%s", v->str);
        break;
    }
    case F_FRAME_START:
    case F_FRAME_END:
        if (!number_in(v, -1048574.0, 1048574.0)) want = "a frame number";
        else if (f == F_FRAME_START) k->act.frame_start = (float)v->num;
        else k->act.frame_end = (float)v->num;
        break;
    case F_TARGETS: {
        const char* names[TL_CON_LIST_MAX];
        float w[TL_CON_LIST_MAX];
        bool ok = v->type == JSON_ARRAY && v->count >= 1 && v->count <= TL_CON_LIST_MAX;
        for (uint32_t n = 0; ok && n < v->count; n++) {
            const JsonValue* e = &v->items[n];
            const JsonValue* bone = e->type == JSON_OBJECT ? json_get(e, "bone") : NULL;
            const JsonValue* weight = e->type == JSON_OBJECT ? json_get(e, "weight") : NULL;
            ok = bone && name_value(bone) && bone->str[0] && !strchr(bone->str, '\n') && (!weight || number_in(weight, 0, 1)) &&
                 e->count == (weight ? 2u : 1u);
            if (!ok) break;
            names[n] = bone->str;
            w[n] = weight ? (float)weight->num : 1.0f;
            for (uint32_t j = 0; j < n; j++) ok = ok && strcmp(names[j], names[n]) != 0;
        }
        ok = ok && con_list_set(k, names, (int)v->count);
        if (ok) {
            memset(k->list.weight, 0, sizeof k->list.weight);
            memcpy(k->list.weight, w, sizeof w[0] * v->count);
        } else {
            want = "a list of 1 to 8 {bone, weight 0..1} with different bones (names up to 199 bytes in all)";
        }
        break;
    }
    case F_CONTROLS: {
        const char* names[TL_CON_LIST_MAX];
        bool ok = v->type == JSON_ARRAY && v->count >= 2 && v->count <= TL_CON_LIST_MAX;
        for (uint32_t n = 0; ok && n < v->count; n++) {
            ok = name_value(&v->items[n]) && v->items[n].str[0] && !strchr(v->items[n].str, '\n');
            if (ok) names[n] = v->items[n].str;
            for (uint32_t j = 0; ok && j < n; j++) ok = strcmp(names[j], names[n]) != 0;
        }
        ok = ok && con_list_set(k, names, (int)v->count);
        if (!ok) want = "a list of 2 to 8 different control bones, from the chain's root to its tip (names up to 199 bytes in all)";
        break;
    }
    case F_Y_SCALE:
        i = pick(v, k_yscale, COUNT_OF(k_yscale));
        if (i < 0) want = "NONE, FIT_CURVE or BONE_ORIGINAL";
        else k->list.y_scale = (uint8_t)i;
        break;
    case F_XZ_SCALE:
        i = pick(v, k_xzscale, COUNT_OF(k_xzscale));
        if (i < 0) want = "NONE, BONE_ORIGINAL, INVERSE_PRESERVE or VOLUME_PRESERVE";
        else k->list.xz_scale = (uint8_t)i;
        break;
    case F_CHANNELS: {
        bool ok = v->type == JSON_OBJECT && v->count > 0;
        for (uint32_t n = 0; ok && n < v->count; n++) {
            const char* key = v->members[n].key;
            int part = !strcmp(key, "location") ? 0 : !strcmp(key, "rotation") ? 1 : !strcmp(key, "scale") ? 2 : -1;
            bool axes[3] = { false, false, false };
            ok = part >= 0 && axes_value(&v->members[n].value, axes);
            for (int j = 0; ok && j < 3; j++) {
                uint16_t bit = (uint16_t)(1u << (3 * part + j));
                k->childof.channels = (uint16_t)(axes[j] ? k->childof.channels | bit : k->childof.channels & ~bit);
            }
        }
        if (!ok) want = "{location, rotation, scale: the axes taken from the parent, such as \"XYZ\" or \"\"}";
        break;
    }
    case F_POWER:
        if (number_in(v, -100, 100) && v->num != 0) k->power = (float)v->num;
        else want = "a number from -100 to 100, not 0";
        break;
    case F_WEIGHT:
    case F_ORIENT_WEIGHT:
    case F_BULGE_SMOOTH:
        if (!number_in(v, 0, 1)) want = "a number from 0 to 1";
        else if (f == F_WEIGHT) k->ik_weight = (float)v->num;
        else if (f == F_ORIENT_WEIGHT) k->ik_orient_weight = (float)v->num;
        else k->bulge_smooth = (float)v->num;
        break;
    case F_SOLVER:
        i = pick(v, k_solvers, 2);
        if (i < 0) want = "STANDARD or FABRIK";
        else k->ik_solver = (uint8_t)i;
        break;
    case F_KEEP_AXIS:
        i = pick(v, k_keep, 3);
        if (i < 0) want = "SWING, X or Z";
        else k->stretch_keep = (uint8_t)i;
        break;
    case F_VOLUME_AXES:
        i = pick(v, k_volaxes, 4);
        if (i < 0) want = "XZ, X, Z or NONE";
        else k->volume_mode = (uint8_t)i;
        break;
    case F_VOLUME_MODE:
        i = pick(v, k_volmode, 3);
        if (i < 0) want = "STRICT, UNIFORM or SINGLE_AXIS";
        else k->vol.mode = (uint8_t)i;
        break;
    case F_BULGE_MIN:
    case F_BULGE_MAX: {
        bool off = v->type == JSON_NULL;
        if (!off && !number_in(v, 0, 100)) {
            want = "a number from 0 to 100, or null (no limit)";
            break;
        }
        if (f == F_BULGE_MIN) k->bulge_min_on = !off, k->bulge_min = off ? k->bulge_min : (float)v->num;
        else k->bulge_max_on = !off, k->bulge_max = off ? k->bulge_max : (float)v->num;
        break;
    }
    case F_EXTRAPOLATE:
    case F_EVEN:
    case F_CTRL_ROT:
    case F_UNIFORM:
    case F_ADD_SCALES:
    case F_REMOVE_SHEAR:
    case F_USE_ROTATION:
    case F_USE_LOCATION:
    case F_AFFECT_TRANSFORM:
    case F_LEGACY:
    case F_TARGET_Z:
        if (!is_bool) want = "true or false";
        else if (f == F_EXTRAPOLATE) k->xform.extrapolate = flag;
        else if (f == F_EVEN) k->list.even = flag;
        else if (f == F_CTRL_ROT) k->list.use_ctrl_rot = flag;
        else if (f == F_UNIFORM) k->uniform = flag;
        else if (f == F_ADD_SCALES) k->scale_add = flag;
        else if (f == F_REMOVE_SHEAR) k->remove_shear = flag;
        else if (f == F_USE_ROTATION) k->ik_use_rotation = flag;
        else if (f == F_USE_LOCATION) k->ik_use_location = flag;
        else if (f == F_AFFECT_TRANSFORM) k->limit_transform = flag;
        else if (f == F_LEGACY) k->wrap_limit = !flag;
        else k->xform.target_z = flag;
        break;
    case F_ENABLED:
    case F_USE_TAIL:
    case F_STRETCH:
    case F_OFFSET:
    case F_SET_INVERSE:
        if (!is_bool) want = "true or false";
        else if (f == F_ENABLED) k->enabled = flag;
        else if (f == F_USE_TAIL) k->use_tail = flag;
        else if (f == F_STRETCH) k->stretch = flag;
        else if (f == F_OFFSET) k->offset = flag;
        else {
            k->childof.set_inverse = flag; // pending: the next evaluation stores the parent's inverse
            if (!flag) k->childof.inverse = mat4_identity();
        }
        break;
    case F_OWNER_SPACE:
    case F_TARGET_SPACE:
        i = pick(v, k_spaces, CON_SPACE_COUNT);
        if (i < 0) want = "WORLD, POSE, LOCAL_WITH_PARENT, LOCAL or CUSTOM (with space_object)";
        else if (f == F_OWNER_SPACE) k->owner_space = (uint8_t)i;
        else k->target_space = (uint8_t)i;
        break;
    case F_POLE_ANGLE:
        if (number_in(v, -360, 360)) k->pole_angle = (float)(v->num * RAD_PER_DEG);
        else want = "a number of degrees from -360 to 360";
        break;
    case F_CHAIN:
        if (number_in(v, 0, 255) && v->num == floor(v->num)) k->chain = (int)v->num;
        else want = "a whole number of bones from 0 (up to the root) to 255";
        break;
    case F_ITERATIONS:
        if (number_in(v, 1, 10000) && v->num == floor(v->num)) k->iterations = (int)v->num;
        else want = "a whole number from 1 to 10000";
        break;
    case F_AXES:
        if (!axes_value(v, k->axis)) want = "a text with the axes, such as \"X\" or \"XYZ\" (\"\": none)";
        break;
    case F_INVERT:
        if (!axes_value(v, k->invert)) want = "a text with the inverted axes, such as \"X\" (\"\": none)";
        break;
    case F_MIN:
    case F_MAX: {
        if (k->type == CON_ACTION) { // the range of the target's channel
            if (!number_in(v, -1e7, 1e7)) {
                want = "a number: the target channel's value (degrees for a rotation channel) at frame_start (min) or frame_end (max)";
                break;
            }
            bool rot = k->act.channel >= CONCH_ROT_X && k->act.channel <= CONCH_ROT_Z;
            float value = (float)(v->num * (rot ? RAD_PER_DEG : 1.0));
            if (f == F_MIN) k->act.min = value;
            else k->act.max = value;
            break;
        }
        bool ok = v->type == JSON_ARRAY && v->count == 3;
        for (int n = 0; ok && n < 3; n++) ok = number_in(&v->items[n], -1e7, 1e7);
        double scale = k->type == CON_LIMIT_ROTATION ? RAD_PER_DEG : 1.0;
        for (int n = 0; ok && n < 3; n++) (f == F_MIN ? k->min : k->max)[n] = (float)(v->items[n].num * scale);
        if (!ok) want = "[x, y, z] (degrees for LIMIT_ROTATION)";
        break;
    }
    case F_TRACK_AXIS:
        i = pick(v, k_tracks, 6);
        if (i < 0) want = "X, Y, Z, -X, -Y or -Z";
        else k->track = i;
        break;
    case F_UP_AXIS:
    case F_LOCK_AXIS:
        i = pick(v, k_axis, 3);
        if (i < 0) want = "X, Y or Z";
        else k->xform.up = (uint8_t)i;
        break;
    case F_FREE_AXIS:
        i = pick(v, k_axis, 3);
        if (i < 0) want = "X, Y or Z";
        else k->vol.free_axis = (uint8_t)i;
        break;
    case F_VOLUME:
        if (number_in(v, 0, 100)) k->volume = (float)v->num;
        else want = "a number from 0 to 100";
        break;
    case F_REST_LENGTH:
        if (number_in(v, 0, 1e6)) k->rest_length = (float)v->num;
        else want = "a length in meters (0: the bone's)";
        break;
    case F_DISTANCE:
        if (number_in(v, 0, 1e6)) k->dist.distance = (float)v->num;
        else want = "a distance in meters (0: the one at the first evaluation)";
        break;
    case F_MODE:
        i = pick(v, k_dist, 3);
        if (i < 0) want = "INSIDE, OUTSIDE or ON_SURFACE";
        else k->dist.mode = (uint8_t)i;
        break;
    default: break;
    }
    if (want) mcp_fail(c, "%s.%s must be %s: nothing changed", at, k_fields[f].name, want);
    return !want;
}

// The armature object whose bones target_bone names: -1 none.
static int target_armature_object(const Scene* s, const Owner* o, const BoneConstraint* k) {
    if (k->target_obj[0]) {
        int t = mcp_find_object(s, k->target_obj);
        return t >= 0 && s->objects[t].type == OBJ_ARMATURE ? t : -1;
    }
    return o->ref.bone >= 0 ? o->ref.object : -1;
}

// The target after the entry's target_object / target_bone / pole_bone. False after mcp_fail.
static bool target_apply(McpCall* c, const Owner* o, const JsonValue* entry, BoneConstraint* k, const char* at) {
    const Scene* s = c->host->scene;
    const JsonValue* tv = json_get(entry, "target_object");
    const JsonValue* bv = json_get(entry, "target_bone");
    const JsonValue* pv = json_get(entry, "pole_bone");
    if ((tv && tv->type != JSON_STRING) || (bv && !name_value(bv)) || (pv && !name_value(pv))) {
        mcp_fail(c, "%s: target_object, target_bone and pole_bone are names: nothing changed", at);
        return false;
    }
    if (tv) {
        int t = tv->str[0] ? mcp_find_object(s, tv->str) : -1;
        if (tv->str[0] && t < 0) {
            mcp_fail(c, "%s.target_object: no object named \"%.63s\" (list_objects has the names): nothing changed", at, tv->str);
            return false;
        }
        // a bone constraint's own armature is "" (the bones of the same armature)
        if (t < 0 || (o->ref.bone >= 0 && t == o->ref.object)) k->target_obj[0] = 0;
        else snprintf(k->target_obj, sizeof k->target_obj, "%.*s", TL_BONE_NAME_LEN - 1, s->objects[t].name);
        k->target[0] = 0; // another object: its bone is given again
    }
    if (bv) snprintf(k->target, sizeof k->target, "%s", bv->str);
    if (pv) snprintf(k->pole, sizeof k->pole, "%s", pv->str);
    if (!tv && !bv && !pv) return true;

    if (o->ref.bone < 0 && !k->target_obj[0]) {
        mcp_fail(c, "%s: an object's constraint needs target_object (and target_bone when it is an armature): nothing changed", at);
        return false;
    }
    int ta = target_armature_object(s, o, k);
    const Armature* a = ta >= 0 ? object_armature_c(s, &s->objects[ta]) : NULL;
    if (k->target[0] && (!a || armature_find_bone(a, k->target) < 0)) {
        mcp_fail(c, "%s.target_bone: \"%s\" is not a bone of %s%.63s (get_bones has the names): nothing changed", at, k->target,
                 ta >= 0 ? "" : "an armature: target_object ", ta >= 0 ? s->objects[ta].name : k->target_obj);
        return false;
    }
    if (k->type == CON_IK && k->pole[0] && (!a || armature_find_bone(a, k->pole) < 0)) {
        mcp_fail(c, "%s.pole_bone: \"%s\" is not a bone of the target's armature (the pole is a bone, make one with create_bones): "
                    "nothing changed", at, k->pole);
        return false;
    }
    return true;
}

// The custom space, the Action's action, the bones of an Armature / Spline IK list: what a field alone cannot say.
static bool relations_check(McpCall* c, const Owner* o, const JsonValue* entry, BoneConstraint* k, bool adding, const char* at) {
    const Scene* s = c->host->scene;
    const Object* owner = &s->objects[o->ref.object];
    bool spaced = json_get(entry, "owner_space") || json_get(entry, "target_space") || json_get(entry, "space_object") ||
                  json_get(entry, "space_bone");
    if (spaced) {
        const JsonValue* so = json_get(entry, "space_object");
        const JsonValue* sb = json_get(entry, "space_bone");
        if ((so && so->type != JSON_STRING) || (sb && !name_value(sb))) {
            mcp_fail(c, "%s: space_object and space_bone are names: nothing changed", at);
            return false;
        }
        if (so) {
            snprintf(k->space_obj, sizeof k->space_obj, "%.*s", TL_BONE_NAME_LEN - 1, so->str);
            k->space_bone[0] = 0; // another object: its bone is given again
        }
        if (sb) snprintf(k->space_bone, sizeof k->space_bone, "%s", sb->str);
        if (!k->space_obj[0] && k->space_bone[0] && o->ref.bone >= 0)
            snprintf(k->space_obj, sizeof k->space_obj, "%.*s", TL_BONE_NAME_LEN - 1, owner->name);
        bool custom = k->owner_space == CON_SPACE_CUSTOM || k->target_space == CON_SPACE_CUSTOM;
        if (custom && !k->space_obj[0]) {
            mcp_fail(c, "%s: the CUSTOM space needs space_object (an object; with space_bone, a bone of an armature): nothing changed", at);
            return false;
        }
        if (!custom && (so || sb)) {
            mcp_fail(c, "%s: space_object and space_bone are of the CUSTOM space: set owner_space or target_space to CUSTOM: "
                        "nothing changed", at);
            return false;
        }
        if (custom) {
            int so_at = mcp_find_object(s, k->space_obj);
            if (so_at < 0) {
                mcp_fail(c, "%s.space_object: no object named \"%.63s\" (list_objects has the names): nothing changed", at, k->space_obj);
                return false;
            }
            const Armature* sa = s->objects[so_at].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[so_at]) : NULL;
            if (k->space_bone[0] && (!sa || armature_find_bone(sa, k->space_bone) < 0)) {
                mcp_fail(c, "%s.space_bone: \"%s\" is not a bone of \"%.63s\" (get_bones has the names): nothing changed", at,
                         k->space_bone, s->objects[so_at].name);
                return false;
            }
            if (so_at == o->ref.object && (o->ref.bone < 0 ? !k->space_bone[0] : strcmp(k->space_bone, o->bone) == 0)) {
                mcp_fail(c, "%s: the custom space is the owner itself (a dependency cycle): give another object or bone: nothing changed", at);
                return false;
            }
        }
    }
    if (k->type == CON_TRANSFORMATION && json_get(entry, "mix")) {
        int to = k->xform.to, mix = k->xform.mix;
        bool ok = mix == MIX_REPLACE || (to == 0 && mix == MIX_ADD) || (to == 2 && mix == MIX_MULTIPLY) ||
                  (to == 1 && (mix == MIX_ADD || mix == MIX_BEFORE || mix == MIX_AFTER));
        if (!ok) {
            mcp_fail(c, "%s.mix: to LOCATION takes REPLACE or ADD, to ROTATION REPLACE, ADD, BEFORE or AFTER, to SCALE REPLACE or "
                        "MULTIPLY: nothing changed", at);
            return false;
        }
    }
    if (k->type == CON_ACTION && (adding || json_get(entry, "action"))) {
        int found = k->act.action[0] ? scene_find_action(s, k->act.action) : -1;
        const Action* act = found >= 0 ? scene_action_c(s, found) : NULL;
        bool keyed = false;
        for (int n = 0; act && n < act->curve_count; n++)
            keyed = keyed || (strcmp(act->curves[n].bone, o->bone) == 0 && act->curves[n].channel != CH_PROP && act->curves[n].count);
        if (!keyed) {
            mcp_fail(c, "%s.action: %s \"%.63s\". The Action constraint poses its owner from the action's keys of the owner's own "
                        "channels: make them with set_keys {object, %sbone, channel, action: \"name\", keys} (that action stays off "
                        "the animation layers), then add the constraint: nothing changed",
                     at, !act ? "no action named" : "no transform keys of the owner in the action", k->act.action,
                     o->ref.bone >= 0 ? "" : "no ");
            return false;
        }
    }
    if (!constraint_uses_list(k->type)) return true;
    const char* field = k->type == CON_ARMATURE ? "targets" : "controls";
    if (!con_list_count(k)) {
        mcp_fail(c, k->type == CON_ARMATURE ? "%s (ARMATURE) needs %s: [{bone, weight}], the bones that carry the owner: nothing changed"
                                            : "%s (SPLINE_IK) needs %s: 2 to 8 control bones from root to tip (the curve goes through "
                                              "their heads): nothing changed",
                 at, field);
        return false;
    }
    int ta = target_armature_object(s, o, k);
    const Armature* a = ta >= 0 ? object_armature_c(s, &s->objects[ta]) : NULL;
    const Armature* own = object_armature_c(s, owner);
    for (int n = 0; n < con_list_count(k); n++) {
        char name[TL_BONE_NAME_LEN];
        con_list_get(k, n, name);
        int b = a ? armature_find_bone(a, name) : -1;
        if (b < 0) {
            mcp_fail(c, "%s.%s: \"%s\" is not a bone of %s%.63s (get_bones has the names): nothing changed", at, field, name,
                     ta >= 0 ? "" : "an armature: target_object ", ta >= 0 ? s->objects[ta].name : k->target_obj);
            return false;
        }
        if (ta != o->ref.object) continue;
        if (b == o->ref.bone) {
            mcp_fail(c, "%s.%s: \"%s\" is the owner: the constraint would target itself (a dependency cycle): nothing changed", at, field,
                     name);
            return false;
        }
        if (k->type != CON_SPLINE_IK || !own) continue;
        // a control outside the chain: neither a chain bone nor below one
        int link = o->ref.bone;
        for (int step = 0; link >= 0 && step < own->bone_count && (k->chain == 0 || step < k->chain); step++) {
            for (int p = b, depth = 0; p >= 0 && depth < own->bone_count; p = own->bones[p].parent, depth++)
                if (p == link) {
                    mcp_fail(c, "%s.controls: \"%s\" is in the chain or below it: controls are bones outside the chain (make them with "
                                "create_bones, without a parent in the chain): nothing changed", at, name);
                    return false;
                }
            link = own->bones[link].parent;
        }
    }
    return true;
}

// Every field of an entry of add or set on k (a copy while checking, the real one while writing). `skip`: the key that
// is not a field here ("type" of an add). False after mcp_fail.
static bool entry_apply(McpCall* c, const Owner* o, const JsonValue* entry, BoneConstraint* k, bool adding, const char* at) {
    // the kinds first: they give the units (degrees or not) of the ranges, whatever the order of the keys
    static const int kind_fields[] = { F_FROM, F_TO, F_CHANNEL };
    for (int i = 0; i < 3; i++) {
        const JsonValue* v = json_get(entry, k_fields[kind_fields[i]].name);
        if (v && field_allowed(kind_fields[i], k->type) && !field_apply(c, k, kind_fields[i], v, at)) return false;
    }
    for (uint32_t i = 0; i < entry->count; i++) {
        const char* key = entry->members[i].key;
        if (adding && strcmp(key, "type") == 0) continue;
        int f = 0;
        while (f < F_COUNT && strcmp(k_fields[f].name, key) != 0) f++;
        if (f == F_COUNT) {
            mcp_fail(c, strcmp(key, "type") == 0 ? "%s: the type of a constraint does not change (\"%s\"): remove it and add another"
                                                 : "%s has an unknown field \"%.40s\" (get_api constraints lists them): nothing changed",
                     at, key);
            return false;
        }
        if (!field_allowed(f, k->type)) {
            if (f == F_TARGET_BONE && constraint_uses_list(k->type)) {
                mcp_fail(c, "%s: %s takes its bones in %s, not target_bone: nothing changed", at, kind_name(k->type),
                         k->type == CON_ARMATURE ? "targets [{bone, weight}]" : "controls [names]");
                return false;
            }
            char owners[300];
            field_owners(f, owners, sizeof owners);
            mcp_fail(c, "%s: \"%s\" is not a field of %s, it belongs to %s: nothing changed", at, key, kind_name(k->type), owners);
            return false;
        }
        if (f == F_NAME) {
            const JsonValue* v = &entry->members[i].value;
            if (v->type != JSON_STRING || !v->str[0] || strlen(v->str) >= sizeof k->name) {
                mcp_fail(c, "%s.name is a name of 1 to %d bytes: nothing changed", at, (int)sizeof k->name - 1);
                return false;
            }
        } else if (f != F_TARGET_OBJECT && f != F_TARGET_BONE && f != F_POLE_BONE && f != F_SPACE_OBJECT && f != F_SPACE_BONE &&
                   f != F_FROM && f != F_TO && f != F_CHANNEL) {
            if (!field_apply(c, k, f, &entry->members[i].value, at)) return false;
        }
    }
    if (!target_apply(c, o, entry, k, at) || !relations_check(c, o, entry, k, adding, at)) return false;
    bool aimed = json_get(entry, "target_object") || json_get(entry, "target_bone");
    if (constraint_has_target(k->type) && !constraint_uses_list(k->type) && (adding || aimed) && !k->target[0] && !k->target_obj[0]) {
        mcp_fail(c, o->ref.bone >= 0 ? "%s (%s) needs a target: target_bone (a bone of this armature), or target_object (and "
                                       "target_bone when it is an armature): nothing changed"
                                     : "%s (%s) needs target_object (and target_bone when it is an armature): nothing changed",
                 at, kind_name(k->type));
        return false;
    }
    if (aimed) {
        const Scene* s = c->host->scene;
        bool self = o->ref.bone >= 0 ? !k->target_obj[0] && strcmp(k->target, o->bone) == 0
                                     : !k->target[0] && mcp_find_object(s, k->target_obj) == o->ref.object;
        if (self) {
            mcp_fail(c, "%s: the constraint would target its owner itself (a dependency cycle): give another target: nothing changed",
                     at);
            return false;
        }
    }
    if (k->type == CON_LIMIT_LOCATION || k->type == CON_LIMIT_ROTATION || k->type == CON_LIMIT_SCALE) {
        if (adding && !json_get(entry, "axes")) {
            mcp_fail(c, "%s (%s): give axes (such as \"X\" or \"XYZ\"), the axes that min and max limit: nothing changed", at,
                     kind_name(k->type));
            return false;
        }
        for (int n = 0; n < 3; n++)
            if (k->axis[n] && k->min[n] > k->max[n]) {
                mcp_fail(c, "%s: min is above max on %s: nothing changed", at, k_axis[n]);
                return false;
            }
    }
    return true;
}

// --- The stack ---------------------------------------------------------------------------------------------------------

static int stack_find(Scene* s, ConOwnerRef o, const char* name) {
    int n = con_stack_count(s, o);
    for (int i = 0; i < n; i++)
        if (strcmp(con_stack_get(s, o, i)->name, name) == 0) return i;
    return -1;
}

static void stack_names(Scene* s, ConOwnerRef o, char* out, size_t cap) {
    int n = con_stack_count(s, o);
    size_t len = 0;
    if (!n) snprintf(out, cap, "none");
    for (int i = 0; i < n && len + 40 < cap; i++)
        len += (size_t)snprintf(out + len, cap - len, "%s\"%s\"", i ? ", " : "", con_stack_get(s, o, i)->name);
}

static void write_axes(JsonWriter* w, const char* key, const bool v[3]) {
    char t[4];
    int n = 0;
    for (int i = 0; i < 3; i++)
        if (v[i]) t[n++] = "XYZ"[i];
    t[n] = 0;
    jw_kstr(w, key, t);
}

static void write_num(JsonWriter* w, const char* key, double v) {
    jw_key(w, key);
    mcp_jw_num(w, v);
}

static void write_choice(JsonWriter* w, const char* key, int i, const char* const* names, int n) {
    if (i >= 0 && i < n) jw_kstr(w, key, names[i]);
}

static void write_range(JsonWriter* w, const char* key, const float v[3], double scale) {
    jw_key(w, key);
    jw_arr_begin(w);
    for (int i = 0; i < 3; i++) mcp_jw_num(w, v[i] * scale);
    jw_arr_end(w);
}

static void write_constraint(JsonWriter* w, const BoneConstraint* k) {
    jw_obj_begin(w);
    jw_kstr(w, "name", k->name);
    jw_kstr(w, "type", kind_name(k->type));
    jw_kbool(w, "enabled", k->enabled);
    write_num(w, "influence", k->influence);
    if (constraint_has_target(k->type) && !constraint_uses_list(k->type)) {
        jw_kstr(w, "target_object", k->target_obj);
        jw_kstr(w, "target_bone", k->target);
        write_choice(w, "target_space", k->target_space, k_spaces, CON_SPACE_COUNT);
    }
    write_choice(w, "owner_space", k->owner_space, k_spaces, CON_SPACE_COUNT);
    if (k->owner_space == CON_SPACE_CUSTOM || k->target_space == CON_SPACE_CUSTOM) {
        jw_kstr(w, "space_object", k->space_obj);
        jw_kstr(w, "space_bone", k->space_bone);
    }
    if (constraint_uses_list(k->type)) {
        jw_kstr(w, "target_object", k->target_obj);
        jw_key(w, k->type == CON_ARMATURE ? "targets" : "controls");
        jw_arr_begin(w);
        for (int n = 0; n < con_list_count(k); n++) {
            char name[TL_BONE_NAME_LEN];
            con_list_get(k, n, name);
            if (k->type == CON_ARMATURE) {
                jw_obj_begin(w);
                jw_kstr(w, "bone", name);
                write_num(w, "weight", k->list.weight[n]);
                jw_obj_end(w);
            } else {
                jw_str(w, name);
            }
        }
        jw_arr_end(w);
    }
    if (k->type == CON_SPLINE_IK) {
        jw_kint(w, "chain", k->chain);
        write_choice(w, "y_scale", k->list.y_scale, k_yscale, COUNT_OF(k_yscale));
        write_choice(w, "xz_scale", k->list.xz_scale, k_xzscale, COUNT_OF(k_xzscale));
        jw_kbool(w, "even_divisions", k->list.even);
        jw_kbool(w, "use_control_rotation", k->list.use_ctrl_rot);
    }
    if (k->type == CON_TRANSFORMATION) {
        write_choice(w, "from", k->xform.from, k_kinds3, 3);
        write_choice(w, "to", k->xform.to, k_kinds3, 3);
        char map[4] = { (char)('X' + k->xform.map[0] % 3), (char)('X' + k->xform.map[1] % 3), (char)('X' + k->xform.map[2] % 3), 0 };
        jw_kstr(w, "map", map);
        const float* ranges[4] = { k->xform.from_min, k->xform.from_max, k->xform.to_min, k->xform.to_max };
        for (int r = 0; r < 4; r++) {
            double scale = (r < 2 ? k->xform.from : k->xform.to) == 1 ? 1.0 / RAD_PER_DEG : 1.0;
            write_range(w, k_fields[F_FROM_MIN + r].name, ranges[r], scale);
        }
        jw_kbool(w, "extrapolate", k->xform.extrapolate);
        write_choice(w, "mix", k->xform.mix, k_conmix, MIX_COUNT);
    }
    if (k->type == CON_ACTION) {
        double scale = k->act.channel >= CONCH_ROT_X && k->act.channel <= CONCH_ROT_Z ? 1.0 / RAD_PER_DEG : 1.0;
        jw_kstr(w, "action", k->act.action);
        write_choice(w, "channel", k->act.channel, k_channels, CONCH_COUNT);
        write_num(w, "min", k->act.min * scale);
        write_num(w, "max", k->act.max * scale);
        write_num(w, "frame_start", k->act.frame_start);
        write_num(w, "frame_end", k->act.frame_end);
        write_choice(w, "mix", k->act.mix, k_actmix, ACTMIX_COUNT);
    }
    if (k->type == CON_CHILD_OF) {
        jw_key(w, "channels");
        jw_obj_begin(w);
        static const char* const parts[3] = { "location", "rotation", "scale" };
        for (int p = 0; p < 3; p++) {
            bool axes[3];
            for (int j = 0; j < 3; j++) axes[j] = (k->childof.channels >> (3 * p + j)) & 1;
            write_axes(w, parts[p], axes);
        }
        jw_obj_end(w);
    }
    if (k->type == CON_COPY_ROTATION) write_choice(w, "mix", k->mix, k_rotmix, COUNT_OF(k_rotmix));
    if (k->type == CON_COPY_TRANSFORMS) {
        write_choice(w, "mix", k->mix, k_xfmix, COUNT_OF(k_xfmix));
        jw_kbool(w, "remove_shear", k->remove_shear);
    }
    if (k->type == CON_COPY_ROTATION || k->type == CON_LIMIT_ROTATION)
        write_choice(w, "euler_order", k->euler_order, k_orders, COUNT_OF(k_orders));
    if (k->type == CON_COPY_SCALE) {
        write_num(w, "power", k->power != 0.0f ? k->power : 1.0f);
        jw_kbool(w, "uniform", k->uniform);
        jw_kbool(w, "add_scales", k->scale_add);
    }
    if (k->type < 64 && (LIMITS & BIT(k->type))) jw_kbool(w, "affect_transform", k->limit_transform);
    if (k->type == CON_LIMIT_ROTATION) jw_kbool(w, "legacy", !k->wrap_limit);
    if (k->type == CON_STRETCH_TO) {
        write_num(w, "rest_length", k->rest_length);
        write_choice(w, "keep_axis", k->stretch_keep, k_keep, 3);
        write_choice(w, "volume_axes", k->volume_mode, k_volaxes, 4);
        if (k->bulge_min_on) write_num(w, "bulge_min", k->bulge_min);
        if (k->bulge_max_on) write_num(w, "bulge_max", k->bulge_max);
        write_num(w, "bulge_smooth", k->bulge_smooth);
    }
    if (k->type == CON_TRACK_TO) jw_kbool(w, "target_z", k->xform.target_z);
    if (k->type == CON_MAINTAIN_VOLUME) write_choice(w, "volume_mode", k->vol.mode, k_volmode, 3);
    if (k->type == CON_IK) {
        jw_kint(w, "chain", k->chain);
        jw_kint(w, "iterations", k->iterations);
        jw_kbool(w, "use_tail", k->use_tail);
        jw_kbool(w, "stretch", k->stretch);
        write_choice(w, "solver", k->ik_solver, k_solvers, 2);
        write_num(w, "weight", k->ik_weight);
        write_num(w, "orient_weight", k->ik_orient_weight);
        jw_kbool(w, "use_location", k->ik_use_location);
        jw_kbool(w, "use_rotation", k->ik_use_rotation);
        jw_kstr(w, "pole_bone", k->pole);
        write_num(w, "pole_angle", k->pole_angle / RAD_PER_DEG);
    }
    if (k->type < 64 && ((COPIES | LIMITS) & BIT(k->type))) write_axes(w, "axes", k->axis);
    if (k->type < 64 && (COPIES & BIT(k->type))) {
        write_axes(w, "invert", k->invert);
        jw_kbool(w, "offset", k->offset);
    }
    if (k->type < 64 && (LIMITS & BIT(k->type))) {
        double scale = k->type == CON_LIMIT_ROTATION ? 1.0 / RAD_PER_DEG : 1.0;
        for (int e = 0; e < 2; e++) {
            jw_key(w, e ? "max" : "min");
            jw_arr_begin(w);
            for (int i = 0; i < 3; i++) mcp_jw_num(w, (e ? k->max : k->min)[i] * scale);
            jw_arr_end(w);
        }
    }
    if (k->type < 64 && (TRACKS & BIT(k->type))) write_choice(w, "track_axis", k->track, k_tracks, 6);
    if (k->type == CON_TRACK_TO) write_choice(w, "up_axis", k->xform.up, k_axis, 3);
    if (k->type == CON_LOCKED_TRACK) write_choice(w, "lock_axis", k->xform.up, k_axis, 3);
    if (k->type == CON_MAINTAIN_VOLUME) write_choice(w, "free_axis", k->vol.free_axis, k_axis, 3);
    if (k->type == CON_STRETCH_TO || k->type == CON_MAINTAIN_VOLUME) write_num(w, "volume", k->volume);
    if (k->type == CON_LIMIT_DISTANCE) {
        write_num(w, "distance", k->dist.distance);
        write_choice(w, "mode", k->dist.mode, k_dist, 3);
    }
    jw_obj_end(w);
}

static void write_stack(JsonWriter* w, Scene* s, ConOwnerRef o) {
    jw_arr_begin(w);
    int n = con_stack_count(s, o);
    for (int i = 0; i < n; i++) write_constraint(w, con_stack_get(s, o, i));
    jw_arr_end(w);
}

// object and bone? of the call. False after mcp_fail.
static bool arg_owner(McpCall* c, Owner* o) {
    Scene* s = c->host->scene;
    int obj = -1;
    if (mcp_need_object(c, "object", &obj)) return false;
    o->ref = (ConOwnerRef){ obj, -1 };
    o->bone = "";
    const JsonValue* bv = mcp_arg(c, "bone");
    if (!bv || (bv->type == JSON_STRING && !bv->str[0])) return true;
    const Armature* a = s->objects[obj].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[obj]) : NULL;
    if (!a) {
        mcp_fail(c, "\"%s\" is not an armature: \"bone\" goes with an armature object (leave it out for the object's own constraints)",
                 s->objects[obj].name);
        return false;
    }
    int b = bv->type == JSON_STRING ? armature_find_bone(a, bv->str) : -1;
    if (b < 0) {
        mcp_fail(c, "\"%s\" has no bone \"%.63s\" (get_bones has the names)", s->objects[obj].name,
                 bv->type == JSON_STRING ? bv->str : "");
        return false;
    }
    o->ref.bone = b;
    o->bone = a->bones[b].name;
    return true;
}

// --- get_constraints ---------------------------------------------------------------------------------------------------

int mcp_t_get_constraints(McpCall* c) {
    Scene* s = c->host->scene;
    Owner o;
    if (!arg_owner(c, &o)) return MCP_DONE;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[o.ref.object].name);
    if (o.ref.bone >= 0) jw_kstr(&w, "bone", o.bone);
    jw_key(&w, "constraints");
    write_stack(&w, s, o.ref);
    const Armature* a = s->objects[o.ref.object].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[o.ref.object]) : NULL;
    if (a && o.ref.bone < 0) {
        jw_key(&w, "bones");
        jw_obj_begin(&w);
        for (int b = 0; b < a->bone_count; b++) {
            if (!a->bones[b].con_count) continue;
            jw_key(&w, a->bones[b].name);
            write_stack(&w, s, (ConOwnerRef){ o.ref.object, b });
        }
        jw_obj_end(&w);
    }
    if (rig_cycle_count(s)) jw_kstr(&w, "dependency_cycles", rig_cycle_text(s));
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- constraints -------------------------------------------------------------------------------------------------------

// What the call may change, to put it back when it makes a cycle or runs out of memory.
typedef struct Backup {
    Armature arm;
    bool has_arm;
    RigData rig;
    Object object;
    Action actions[TL_MAX_ANIM_LAYERS];
    int action_at[TL_MAX_ANIM_LAYERS]; // -1 none
} Backup;

static void backup_free(Backup* b) {
    if (b->has_arm) armature_free(&b->arm);
    rig_data_free(&b->rig);
    for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++)
        if (b->action_at[l] >= 0) action_free(&b->actions[l]);
    free(b);
}

static Backup* backup_take(Scene* s, ConOwnerRef o) {
    Backup* b = calloc(1, sizeof *b);
    if (!b) return NULL;
    for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) b->action_at[l] = -1;
    b->object = s->objects[o.object];
    bool ok = rig_data_copy(&b->rig, &s->rig);
    if (ok && o.bone >= 0) {
        b->has_arm = true;
        ok = armature_copy(&b->arm, &s->armatures[s->objects[o.object].armature]);
    }
    for (int l = 0; ok && l < s->layer_count && l < TL_MAX_ANIM_LAYERS; l++) {
        int at = s->objects[o.object].layer_action[l];
        if (!scene_action_c(s, at)) continue;
        ok = action_copy(&b->actions[l], &s->actions[at]);
        if (ok) b->action_at[l] = at;
    }
    if (ok) return b;
    backup_free(b);
    return NULL;
}

static void backup_restore(Scene* s, ConOwnerRef o, Backup* b) {
    uint32_t revision = s->rig.revision;
    rig_data_free(&s->rig);
    s->rig = b->rig;
    memset(&b->rig, 0, sizeof b->rig);
    s->rig.revision = revision; // rig_touch moves past it, so the graph built from the refused state is rebuilt
    if (b->has_arm) {
        Armature* a = &s->armatures[s->objects[o.object].armature];
        armature_free(a);
        *a = b->arm;
        b->has_arm = false;
    }
    s->objects[o.object] = b->object;
    for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) {
        int at = b->action_at[l];
        if (at < 0) continue;
        uint32_t was = s->actions[at].revision;
        action_free(&s->actions[at]);
        s->actions[at] = b->actions[l];
        s->actions[at].revision = was + 1;
        b->action_at[l] = -1;
    }
}

static void constraints_evaluate(Scene* s, ConOwnerRef o) {
    rig_touch(s);
    if (o.bone >= 0) armature_update(&s->armatures[s->objects[o.object].armature]);
    rig_evaluate(s);
    scene_evaluate(s, -1);
}

// A list of constraint names of the stack, each used once over apply, remove and set. False after mcp_fail.
static bool names_check(McpCall* c, const Owner* o, const char* key, const char** used, int* nused) {
    Scene* s = c->host->scene;
    const JsonValue* v = mcp_arg(c, key);
    if (!v) return true;
    bool object = strcmp(key, "set") == 0;
    if (v->type != (object ? JSON_OBJECT : JSON_ARRAY) || v->count > CONS_MAX_NAMES) {
        mcp_fail(c, object ? "\"%s\" is an object by constraint name: {\"name\": {fields}}" : "\"%s\" is a list of constraint names",
                 key);
        return false;
    }
    for (uint32_t i = 0; i < v->count; i++) {
        const char* name = object ? v->members[i].key : v->items[i].type == JSON_STRING ? v->items[i].str : NULL;
        if (!name || stack_find(s, o->ref, name) < 0) {
            char list[400];
            stack_names(s, o->ref, list, sizeof list);
            mcp_fail(c, "%s: %s has no constraint \"%.40s\". Its constraints: %s: nothing changed", key,
                     o->ref.bone >= 0 ? "the bone" : "the object", name ? name : "", list);
            return false;
        }
        for (int k = 0; k < *nused; k++)
            if (strcmp(used[k], name) == 0) {
                mcp_fail(c, "\"%s\" is named twice: a constraint goes in only one of apply, remove and set: nothing changed", name);
                return false;
            }
        used[(*nused)++] = name;
    }
    return true;
}

// The whole call checked on copies. False after mcp_fail.
static bool constraints_check(McpCall* c, const Owner* o) {
    Scene* s = c->host->scene;
    const JsonValue* add = mcp_arg(c, "add");
    const JsonValue* set = mcp_arg(c, "set");
    const char* used[3 * CONS_MAX_NAMES];
    int nused = 0;
    if (!add && !set && !mcp_arg(c, "remove") && !mcp_arg(c, "apply")) {
        mcp_fail(c, "give add, set, remove or apply (get_constraints reads the stack)");
        return false;
    }
    if (!names_check(c, o, "apply", used, &nused) || !names_check(c, o, "remove", used, &nused)) return false;
    int gone = nused;
    if (!names_check(c, o, "set", used, &nused)) return false;
    for (uint32_t i = 0; set && i < set->count; i++) {
        BoneConstraint k = *con_stack_get(s, o->ref, stack_find(s, o->ref, set->members[i].key));
        char at[80];
        snprintf(at, sizeof at, "set.\"%.40s\"", set->members[i].key);
        const JsonValue* entry = &set->members[i].value;
        if (entry->type != JSON_OBJECT) {
            mcp_fail(c, "%s must be an object with the fields to change: nothing changed", at);
            return false;
        }
        if (!entry_apply(c, o, entry, &k, false, at)) return false;
        const char* renamed = json_get_str(entry, "name", NULL);
        if (renamed && strcmp(renamed, set->members[i].key) != 0 && stack_find(s, o->ref, renamed) >= 0) {
            mcp_fail(c, "%s.name: there is already a constraint \"%s\": nothing changed", at, renamed);
            return false;
        }
    }
    if (!add) return true;
    if (add->type != JSON_ARRAY || add->count > CONS_MAX_NAMES) {
        mcp_fail(c, "\"add\" is a list of {type, name?, fields}: nothing changed");
        return false;
    }
    int after = con_stack_count(s, o->ref) - gone + (int)add->count;
    if (after > TL_BONE_MAX_CONSTRAINTS) {
        mcp_fail(c, "a stack has at most %d constraints, this call would leave %d: remove some: nothing changed",
                 TL_BONE_MAX_CONSTRAINTS, after);
        return false;
    }
    Bone* scratch = calloc(1, sizeof *scratch); // the defaults of a new constraint
    if (!scratch) {
        mcp_fail(c, "out of memory: nothing changed");
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0; ok && i < add->count; i++) {
        const JsonValue* entry = &add->items[i];
        char at[32];
        snprintf(at, sizeof at, "add[%u]", i);
        const char* tn = json_get_str(entry, "type", "");
        int type = CON_NONE;
        for (int k = 0; k < KINDS; k++)
            if (strcmp(tn, k_kinds[k].name) == 0) type = k_kinds[k].type;
        if (type == CON_NONE) {
            char list[400];
            kind_list(list, sizeof list);
            mcp_fail(c, "%s.type \"%.40s\" is not one of: %s: nothing changed", at, tn, list);
            ok = false;
        } else if (o->ref.bone < 0 && !constraint_allowed_on_object(type)) {
            mcp_fail(c, "%s: %s is a constraint of a bone only: give \"bone\" (an armature's): nothing changed", at, tn);
            ok = false;
        } else {
            scratch->con_count = 0;
            int pos = bone_constraint_add(scratch, type);
            ok = pos >= 0 && entry_apply(c, o, entry, &scratch->cons[pos], true, at);
            const char* name = ok ? json_get_str(entry, "name", NULL) : NULL;
            int there = name ? stack_find(s, o->ref, name) : -1;
            bool leaving = false;
            for (int k = 0; name && k < gone; k++) leaving = leaving || strcmp(used[k], name) == 0;
            bool twice = false;
            for (uint32_t j = 0; name && j < i; j++) twice = twice || strcmp(json_get_str(&add->items[j], "name", ""), name) == 0;
            if (ok && ((there >= 0 && !leaving) || twice)) {
                mcp_fail(c, "%s.name: there is already a constraint \"%s\": use set to change it, or another name: nothing changed", at,
                         name);
                ok = false;
            }
        }
    }
    free(scratch);
    return ok;
}

// The checked call on the scene. False: no memory (or a full stack).
static bool constraints_write(McpCall* c, const Owner* o) {
    Scene* s = c->host->scene;
    for (int pass = 0; pass < 2; pass++) {
        const JsonValue* v = mcp_arg(c, pass ? "remove" : "apply");
        for (uint32_t i = 0; v && i < v->count; i++) {
            int pos = stack_find(s, o->ref, v->items[i].str);
            if (pos < 0 || con_stack_op(s, o->ref, pos, pass ? CONOP_DELETE : CONOP_APPLY, 0) < 0) return false;
        }
    }
    const JsonValue* set = mcp_arg(c, "set");
    for (uint32_t i = 0; set && i < set->count; i++) {
        int pos = stack_find(s, o->ref, set->members[i].key);
        if (pos < 0) return false;
        const JsonValue* entry = &set->members[i].value;
        if (!entry_apply(c, o, entry, con_stack_get(s, o->ref, pos), false, "set")) return false;
        const char* renamed = json_get_str(entry, "name", NULL);
        if (renamed && strcmp(renamed, set->members[i].key) != 0 && !con_stack_rename(s, o->ref, pos, renamed)) return false;
    }
    const JsonValue* add = mcp_arg(c, "add");
    for (uint32_t i = 0; add && i < add->count; i++) {
        const JsonValue* entry = &add->items[i];
        const char* tn = json_get_str(entry, "type", "");
        int type = CON_NONE;
        for (int k = 0; k < KINDS; k++)
            if (strcmp(tn, k_kinds[k].name) == 0) type = k_kinds[k].type;
        int pos = con_stack_add(s, o->ref, type);
        if (pos < 0) return false;
        BoneConstraint* k = con_stack_get(s, o->ref, pos);
        if (type == CON_CHILD_OF) k->childof.set_inverse = true; // as Blender's: adding it does not move the owner
        if (!entry_apply(c, o, entry, k, true, "add")) return false;
        const char* name = json_get_str(entry, "name", NULL);
        if (name && strcmp(name, k->name) != 0 && !con_stack_rename(s, o->ref, pos, name)) return false;
    }
    return true;
}

int mcp_t_constraints(McpCall* c) {
    Scene* s = c->host->scene;
    Owner o;
    if (!arg_owner(c, &o) || !constraints_check(c, &o)) return MCP_DONE;
    char bone[TL_BONE_NAME_LEN]; // the armature may be put back: the name is kept apart
    snprintf(bone, sizeof bone, "%s", o.bone);
    o.bone = bone;
    scene_update_world(s);
    int cycles = rig_cycle_count(s);
    Backup* b = backup_take(s, o.ref);
    if (!b) return mcp_fail(c, "out of memory: nothing changed");
    bool ok = constraints_write(c, &o);
    if (ok) constraints_evaluate(s, o.ref);
    if (!ok || rig_cycle_count(s) > cycles) {
        char why[300] = "";
        if (ok) snprintf(why, sizeof why, "%s", rig_cycle_text(s));
        backup_restore(s, o.ref, b);
        backup_free(b);
        constraints_evaluate(s, o.ref);
        if (ok)
            return mcp_fail(c, "this would make a dependency cycle (%s): a target, a pole or the chain depends on the owner. Give a "
                               "target outside it (a control bone with no parent in the chain): nothing changed", why);
        return c->error ? MCP_DONE : mcp_fail(c, "the constraints could not be written (no memory or a full stack): nothing changed");
    }
    backup_free(b);
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "constraints %.60s", s->objects[o.ref.object].name);
    return mcp_t_get_constraints(c);
}
