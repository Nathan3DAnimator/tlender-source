// Typed rig properties (rig.h): the values of bones, constraints and the scene that drivers and keys of a .blend write
// besides the floats of rig_channel_ptr, by Blender's names. Each resolves to an AnimPropRef (animprop.h) so the
// drivers write them as any animatable property: in their type (bool, int, float), range and, for the Euler channels
// of a bone, through bone_euler_set.
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animprop.h"
#include "rig.h"
#include "rig_euler.h"
#include "scene.h"
#include "shapekey.h"

// ---------------------------------------------------------------------------
// Euler channels of a bone
// ---------------------------------------------------------------------------

static bool quat_same(const float a[4], const float b[4]) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

// The bone's Euler channels now: the ones last written while the quaternion is still theirs, else the quaternion's
// decomposition nearest them (keys or the interface turned the bone since).
static vec3 bone_euler_now(const Bone* b) {
    vec3 old = v3(b->euler[0], b->euler[1], b->euler[2]);
    if (quat_same(b->quat, b->euler_q)) return old;
    int order = b->rot_order > 0 && b->rot_order < ROT_ORDER_COUNT ? b->rot_order : ROT_ORDER_XYZ;
    float q[4] = { b->quat[0], b->quat[1], b->quat[2], b->quat[3] };
    float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (n < 1e-12f) return old;
    for (int k = 0; k < 4; k++) q[k] /= n;
    return euler_order_from_mat_compatible(mat4_from_quat(q), old, order);
}

float bone_euler_get(const Bone* b, int axis) {
    vec3 e = bone_euler_now(b);
    return axis == 0 ? e.x : axis == 1 ? e.y : e.z;
}

void bone_euler_set(Bone* b, int axis, float v) {
    vec3 e = bone_euler_now(b);
    if (axis == 0) e.x = v;
    else if (axis == 1) e.y = v;
    else e.z = v;
    int order = b->rot_order > 0 && b->rot_order < ROT_ORDER_COUNT ? b->rot_order : ROT_ORDER_XYZ;
    float q[4];
    quat_from_mat4(euler_order_to_mat(e, order), q);
    // the quaternion's sign as before: keys interpolating it see no flip
    if (q[0] * b->quat[0] + q[1] * b->quat[1] + q[2] * b->quat[2] + q[3] * b->quat[3] < 0.0f)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
    memcpy(b->quat, q, sizeof q);
    memcpy(b->euler_q, q, sizeof q);
    b->euler[0] = e.x;
    b->euler[1] = e.y;
    b->euler[2] = e.z;
}

// ---------------------------------------------------------------------------
// Constraint properties (Blender's RNA names)
// ---------------------------------------------------------------------------

typedef struct ConProp {
    const char* name;
    int type;          // ConstraintType, CON_NONE: every type
    uint16_t off;      // offsetof(BoneConstraint, ...)
    uint8_t store, kind;
    float lo, hi;      // lo > hi: none
} ConProp;

#define CP_F(n, t, f) { n, t, (uint16_t)offsetof(BoneConstraint, f), APS_F32, APK_FLOAT, 1.0f, 0.0f }
#define CP_FR(n, t, f, lo, hi) { n, t, (uint16_t)offsetof(BoneConstraint, f), APS_F32, APK_FLOAT, lo, hi }
#define CP_B(n, t, f) { n, t, (uint16_t)offsetof(BoneConstraint, f), APS_BOOL, APK_BOOL, 0.0f, 1.0f }
#define CP_I(n, t, f, lo, hi) { n, t, (uint16_t)offsetof(BoneConstraint, f), APS_I32, APK_INT, lo, hi }

static const ConProp CON_PROPS[] = {
    { "mute", CON_NONE, (uint16_t)offsetof(BoneConstraint, enabled), APS_BOOL_INV, APK_BOOL, 0.0f, 1.0f },
    // Blender's other name of the same switch (Constraint.enabled = !mute): the Mangle's WirePhysics drives its wires'
    // Damped Track and the IK/FK switch its Child Of this way (34 drivers that were lost on import)
    { "enabled", CON_NONE, (uint16_t)offsetof(BoneConstraint, enabled), APS_BOOL, APK_BOOL, 0.0f, 1.0f },
    CP_FR("influence", CON_NONE, influence, 0.0f, 1.0f),
    CP_FR("head_tail", CON_NONE, head_tail, 0.0f, 1.0f),
    // IK
    CP_B("use_tail", CON_IK, use_tail), CP_B("use_stretch", CON_IK, stretch), CP_I("chain_count", CON_IK, chain, 0.0f, 255.0f),
    CP_I("iterations", CON_IK, iterations, 0.0f, 10000.0f), CP_F("pole_angle", CON_IK, pole_angle),
    CP_FR("weight", CON_IK, ik_weight, 0.01f, 1.0f), CP_FR("orient_weight", CON_IK, ik_orient_weight, 0.01f, 1.0f),
    CP_B("use_location", CON_IK, ik_use_location), CP_B("use_rotation", CON_IK, ik_use_rotation),
    // Copy Location / Rotation / Scale
    CP_B("use_x", CON_COPY_LOCATION, axis[0]), CP_B("use_y", CON_COPY_LOCATION, axis[1]), CP_B("use_z", CON_COPY_LOCATION, axis[2]),
    CP_B("invert_x", CON_COPY_LOCATION, invert[0]), CP_B("invert_y", CON_COPY_LOCATION, invert[1]),
    CP_B("invert_z", CON_COPY_LOCATION, invert[2]), CP_B("use_offset", CON_COPY_LOCATION, offset),
    CP_B("use_x", CON_COPY_ROTATION, axis[0]), CP_B("use_y", CON_COPY_ROTATION, axis[1]), CP_B("use_z", CON_COPY_ROTATION, axis[2]),
    CP_B("invert_x", CON_COPY_ROTATION, invert[0]), CP_B("invert_y", CON_COPY_ROTATION, invert[1]),
    CP_B("invert_z", CON_COPY_ROTATION, invert[2]), CP_B("use_offset", CON_COPY_ROTATION, offset),
    CP_B("use_x", CON_COPY_SCALE, axis[0]), CP_B("use_y", CON_COPY_SCALE, axis[1]), CP_B("use_z", CON_COPY_SCALE, axis[2]),
    CP_B("use_offset", CON_COPY_SCALE, offset), CP_F("power", CON_COPY_SCALE, power), CP_B("use_make_uniform", CON_COPY_SCALE, uniform),
    CP_B("use_add", CON_COPY_SCALE, scale_add),
    // Limits (Tlender keeps one switch per axis: Blender's min and max switches both map to it)
    CP_B("use_min_x", CON_LIMIT_LOCATION, axis[0]), CP_B("use_min_y", CON_LIMIT_LOCATION, axis[1]),
    CP_B("use_min_z", CON_LIMIT_LOCATION, axis[2]), CP_B("use_max_x", CON_LIMIT_LOCATION, axis[0]),
    CP_B("use_max_y", CON_LIMIT_LOCATION, axis[1]), CP_B("use_max_z", CON_LIMIT_LOCATION, axis[2]),
    CP_F("min_x", CON_LIMIT_LOCATION, min[0]), CP_F("min_y", CON_LIMIT_LOCATION, min[1]), CP_F("min_z", CON_LIMIT_LOCATION, min[2]),
    CP_F("max_x", CON_LIMIT_LOCATION, max[0]), CP_F("max_y", CON_LIMIT_LOCATION, max[1]), CP_F("max_z", CON_LIMIT_LOCATION, max[2]),
    CP_B("use_limit_x", CON_LIMIT_ROTATION, axis[0]), CP_B("use_limit_y", CON_LIMIT_ROTATION, axis[1]),
    CP_B("use_limit_z", CON_LIMIT_ROTATION, axis[2]),
    CP_F("min_x", CON_LIMIT_ROTATION, min[0]), CP_F("min_y", CON_LIMIT_ROTATION, min[1]), CP_F("min_z", CON_LIMIT_ROTATION, min[2]),
    CP_F("max_x", CON_LIMIT_ROTATION, max[0]), CP_F("max_y", CON_LIMIT_ROTATION, max[1]), CP_F("max_z", CON_LIMIT_ROTATION, max[2]),
    CP_B("use_min_x", CON_LIMIT_SCALE, axis[0]), CP_B("use_min_y", CON_LIMIT_SCALE, axis[1]), CP_B("use_min_z", CON_LIMIT_SCALE, axis[2]),
    CP_B("use_max_x", CON_LIMIT_SCALE, axis[0]), CP_B("use_max_y", CON_LIMIT_SCALE, axis[1]), CP_B("use_max_z", CON_LIMIT_SCALE, axis[2]),
    CP_F("min_x", CON_LIMIT_SCALE, min[0]), CP_F("min_y", CON_LIMIT_SCALE, min[1]), CP_F("min_z", CON_LIMIT_SCALE, min[2]),
    CP_F("max_x", CON_LIMIT_SCALE, max[0]), CP_F("max_y", CON_LIMIT_SCALE, max[1]), CP_F("max_z", CON_LIMIT_SCALE, max[2]),
    // Stretch To, Maintain Volume, Limit Distance
    CP_FR("rest_length", CON_STRETCH_TO, rest_length, 0.0f, 1e30f), CP_FR("bulge", CON_STRETCH_TO, volume, 0.0f, 100.0f),
    CP_FR("bulge_min", CON_STRETCH_TO, bulge_min, 0.0f, 1.0f), CP_FR("bulge_max", CON_STRETCH_TO, bulge_max, 1.0f, 100.0f),
    CP_FR("bulge_smooth", CON_STRETCH_TO, bulge_smooth, 0.0f, 1.0f), CP_B("use_bulge_min", CON_STRETCH_TO, bulge_min_on),
    CP_B("use_bulge_max", CON_STRETCH_TO, bulge_max_on),
    CP_FR("volume", CON_MAINTAIN_VOLUME, volume, 0.001f, 100.0f),
    CP_FR("distance", CON_LIMIT_DISTANCE, dist.distance, 0.0f, 1e30f),
    // Transformation (the ranges of each map type share Tlender's arrays)
    CP_F("from_min_x", CON_TRANSFORMATION, xform.from_min[0]), CP_F("from_min_y", CON_TRANSFORMATION, xform.from_min[1]),
    CP_F("from_min_z", CON_TRANSFORMATION, xform.from_min[2]), CP_F("from_max_x", CON_TRANSFORMATION, xform.from_max[0]),
    CP_F("from_max_y", CON_TRANSFORMATION, xform.from_max[1]), CP_F("from_max_z", CON_TRANSFORMATION, xform.from_max[2]),
    CP_F("from_min_x_rot", CON_TRANSFORMATION, xform.from_min[0]), CP_F("from_min_y_rot", CON_TRANSFORMATION, xform.from_min[1]),
    CP_F("from_min_z_rot", CON_TRANSFORMATION, xform.from_min[2]), CP_F("from_max_x_rot", CON_TRANSFORMATION, xform.from_max[0]),
    CP_F("from_max_y_rot", CON_TRANSFORMATION, xform.from_max[1]), CP_F("from_max_z_rot", CON_TRANSFORMATION, xform.from_max[2]),
    CP_F("from_min_x_scale", CON_TRANSFORMATION, xform.from_min[0]), CP_F("from_min_y_scale", CON_TRANSFORMATION, xform.from_min[1]),
    CP_F("from_min_z_scale", CON_TRANSFORMATION, xform.from_min[2]), CP_F("from_max_x_scale", CON_TRANSFORMATION, xform.from_max[0]),
    CP_F("from_max_y_scale", CON_TRANSFORMATION, xform.from_max[1]), CP_F("from_max_z_scale", CON_TRANSFORMATION, xform.from_max[2]),
    CP_F("to_min_x", CON_TRANSFORMATION, xform.to_min[0]), CP_F("to_min_y", CON_TRANSFORMATION, xform.to_min[1]),
    CP_F("to_min_z", CON_TRANSFORMATION, xform.to_min[2]), CP_F("to_max_x", CON_TRANSFORMATION, xform.to_max[0]),
    CP_F("to_max_y", CON_TRANSFORMATION, xform.to_max[1]), CP_F("to_max_z", CON_TRANSFORMATION, xform.to_max[2]),
    CP_F("to_min_x_rot", CON_TRANSFORMATION, xform.to_min[0]), CP_F("to_min_y_rot", CON_TRANSFORMATION, xform.to_min[1]),
    CP_F("to_min_z_rot", CON_TRANSFORMATION, xform.to_min[2]), CP_F("to_max_x_rot", CON_TRANSFORMATION, xform.to_max[0]),
    CP_F("to_max_y_rot", CON_TRANSFORMATION, xform.to_max[1]), CP_F("to_max_z_rot", CON_TRANSFORMATION, xform.to_max[2]),
    CP_F("to_min_x_scale", CON_TRANSFORMATION, xform.to_min[0]), CP_F("to_min_y_scale", CON_TRANSFORMATION, xform.to_min[1]),
    CP_F("to_min_z_scale", CON_TRANSFORMATION, xform.to_min[2]), CP_F("to_max_x_scale", CON_TRANSFORMATION, xform.to_max[0]),
    CP_F("to_max_y_scale", CON_TRANSFORMATION, xform.to_max[1]), CP_F("to_max_z_scale", CON_TRANSFORMATION, xform.to_max[2]),
    CP_B("use_motion_extrapolate", CON_TRANSFORMATION, xform.extrapolate),
    // Action
    CP_F("frame_start", CON_ACTION, act.frame_start), CP_F("frame_end", CON_ACTION, act.frame_end),
    CP_F("min", CON_ACTION, act.min), CP_F("max", CON_ACTION, act.max),
};

static const ConProp* con_prop(int type, const char* name) {
    for (size_t i = 0; i < sizeof CON_PROPS / sizeof CON_PROPS[0]; i++)
        if ((CON_PROPS[i].type == CON_NONE || CON_PROPS[i].type == type) && strcmp(CON_PROPS[i].name, name) == 0)
            return &CON_PROPS[i];
    return NULL;
}

bool rig_con_prop_known(int con_type, const char* name) { return con_prop(con_type, name) != NULL; }

static bool fill(AnimPropRef* out, void* ptr, int store, int kind, float lo, float hi) {
    memset(out, 0, sizeof *out);
    out->ptr = ptr;
    out->store = (uint8_t)store;
    out->kind = (uint8_t)kind;
    out->lo = lo;
    out->hi = hi;
    return true;
}

// "con3.head_tail" on a constraint stack
static bool con_resolve(BoneConstraint* stack, int count, const char* prop, AnimPropRef* out) {
    if (strncmp(prop, "con", 3) != 0 || prop[3] < '0' || prop[3] > '9') return false;
    char* end = NULL;
    long k = strtol(prop + 3, &end, 10);
    if (!end || *end != '.' || k < 0 || k >= count) return false;
    BoneConstraint* c = &stack[k];
    const ConProp* p = con_prop(c->type, end + 1);
    return p && fill(out, (char*)c + p->off, p->store, p->kind, p->lo, p->hi);
}

static Armature* owner_arm(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return NULL;
    Object* o = &s->objects[object];
    return o->type == OBJ_ARMATURE ? object_armature(s, o) : NULL;
}

bool rig_prop_resolve(Scene* s, int object, const char* bone, const char* prop, AnimPropRef* out) {
    if (!s || !prop || !prop[0]) return false;
    if (object == TL_OWNER_SCENE) {
        if (bone && bone[0]) return false;
        if (strcmp(prop, "frame_current") == 0) return fill(out, &s->frame_current, APS_I32, APK_INT, 1.0f, 0.0f);
        if (strcmp(prop, "frame_start") == 0) return fill(out, &s->frame_start, APS_I32, APK_INT, 1.0f, 0.0f);
        if (strcmp(prop, "frame_end") == 0) return fill(out, &s->frame_end, APS_I32, APK_INT, 1.0f, 0.0f);
        if (strcmp(prop, "render.fps") == 0) return fill(out, &s->fps, APS_F32, APK_FLOAT, 1.0f, 0.0f);
        return false;
    }
    if (object < 0 || object >= s->object_count) return false;
    if (!(bone && bone[0])) {
        Object* o = &s->objects[object];
        // a shape key's slider range: key_blocks["name"].slider_min / slider_max
        if (strncmp(prop, "key_blocks[\"", 12) == 0 && o->type == OBJ_MESH && o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].sk) {
            char name[TL_SHAPEKEY_NAME_LEN];
            size_t n = 0;
            const char* p = prop + 12;
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) p++;
                if (n + 1 < sizeof name) name[n++] = *p;
                p++;
            }
            name[n] = '\0';
            int k = *p == '"' ? shapekey_find(&s->meshes[o->mesh], name) : -1;
            if (k < 0) return false;
            ShapeKey* sk = &s->meshes[o->mesh].sk->keys[k];
            if (strcmp(p, "\"].slider_min") == 0) return fill(out, &sk->slider_min, APS_F32, APK_FLOAT, -10.0f, 10.0f);
            if (strcmp(p, "\"].slider_max") == 0) return fill(out, &sk->slider_max, APS_F32, APK_FLOAT, -10.0f, 10.0f);
            return false;
        }
        // a hair object made from a particle system: its modifier's switches (Blender's show_viewport / show_render)
        if (o->type == OBJ_HAIR && (strcmp(prop, "show_viewport") == 0 || strcmp(prop, "show_render") == 0)) {
            fill(out, prop[5] == 'v' ? (void*)&o->hide : (void*)&o->hide_render, APS_BOOL_INV, APK_BOOL, 0.0f, 1.0f);
            out->dirty = APD_VISIBILITY;
            return true;
        }
        // an object constraint's property
        int idx[TL_BONE_MAX_CONSTRAINTS + 1];
        int n = rig_ocons_of(s, object, idx, TL_BONE_MAX_CONSTRAINTS + 1);
        if (strncmp(prop, "con", 3) != 0 || prop[3] < '0' || prop[3] > '9') return false;
        char* end = NULL;
        long k = strtol(prop + 3, &end, 10);
        if (!end || *end != '.' || k < 0 || k >= n) return false;
        BoneConstraint* c = &s->rig.ocons[idx[k]].c;
        const ConProp* p = con_prop(c->type, end + 1);
        return p && fill(out, (char*)c + p->off, p->store, p->kind, p->lo, p->hi);
    }
    Armature* a = owner_arm(s, object);
    int bi = a ? armature_find_bone(a, bone) : -1;
    if (bi < 0) return false;
    Bone* b = &a->bones[bi];
    if (strcmp(prop, "hide") == 0) return fill(out, &b->hide, APS_BOOL, APK_BOOL, 0.0f, 1.0f);
    if (strncmp(prop, "rotation_euler[", 15) == 0 && prop[15] >= '0' && prop[15] <= '2' && prop[16] == ']' && !prop[17]) {
        if (b->rot_order <= 0) return false; // a quaternion bone: Blender's Euler channels do nothing
        fill(out, b, APS_BONE_EULER, APK_FLOAT, 1.0f, 0.0f);
        out->mask = (uint32_t)(prop[15] - '0');
        return true;
    }
    if (strncmp(prop, "data.", 5) == 0) { // the Armature's bone: the rest B-Bone values
        int k = bbone_prop_index(prop + 5);
        float* v = k >= 0 ? bbone_curve_value(&b->bbone_rest, k) : NULL;
        return v && fill(out, v, APS_F32, APK_FLOAT, 1.0f, 0.0f);
    }
    int k = bbone_prop_index(prop); // the pose's B-Bone values
    if (k >= 0) {
        float* v = bbone_curve_value(&b->bbone_pose, k);
        return v && fill(out, v, APS_F32, APK_FLOAT, 1.0f, 0.0f);
    }
    return con_resolve(b->cons, b->con_count, prop, out);
}
