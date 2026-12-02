// Crowds: the demonstration (a skinned mannequin with Idle / Walk / Run clips whose root moves, a scene with rolling
// ground, walls, a fountain to steer around, a target and a path) and the editor's templates.
#include "crowd_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "animgraph.h"
#include "armature.h"
#include "curve.h"
#include "i18n.h"
#include "material.h"
#include "mesh.h"
#include "scene.h"

// ======================================================================================================================
// The mannequin
// ======================================================================================================================

typedef struct Man {
    int root, hips, spine, head, thigh[2], shin[2], foot[2], arm[2], fore[2];
} Man;

static int add_bone(Armature* a, const char* name, vec3 h, vec3 t, int parent, bool connected, bool deform) {
    int b = armature_add_bone(a, name, h, t);
    if (b < 0) return -1;
    if (parent >= 0) armature_set_bone_parent(a, b, parent, connected);
    a->bones[b].deform = deform;
    return b;
}

static void set_base_color(Scene* s, int mat, const float c[3], float rough) {
    if (mat < 0 || mat >= s->material_count) return;
    NodeTree* t = s->materials[mat].tree;
    int p = t ? nodetree_surface_principled(t) : -1;
    if (p < 0) return;
    const NodeDef* d = node_def(t->nodes[p].type);
    for (int i = 0; d && i < d->nin; i++) {
        if (strcmp(d->in[i].name, "Base Color") == 0) {
            t->nodes[p].in[i][0] = c[0], t->nodes[p].in[i][1] = c[1], t->nodes[p].in[i][2] = c[2], t->nodes[p].in[i][3] = 1.0f;
        } else if (strcmp(d->in[i].name, "Roughness") == 0) {
            t->nodes[p].in[i][0] = rough;
        }
    }
}

// A primitive between a and b (its Z along a -> b), half sizes rx, ry: its vertices weighted fully to `bone`.
static void add_piece(Mesh* m, PrimitiveType prim, vec3 a, vec3 b, float rx, float ry, bool smooth, int group) {
    Mesh tmp;
    memset(&tmp, 0, sizeof tmp);
    mesh_build_primitive(&tmp, prim);
    if (smooth) mesh_set_smooth(&tmp, true);
    vec3 d = v3_sub(b, a);
    float len = v3_len(d);
    vec3 z = len > 1e-6f ? v3_scale(d, 1.0f / len) : v3(0, 0, 1);
    vec3 any = fabsf(z.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0);
    vec3 x = v3_norm(v3_cross(any, z)), y = v3_cross(z, x);
    if (fabsf(z.z) > 0.9f) x = v3(1, 0, 0), y = v3_cross(z, x); // vertical pieces: X stays forward
    mat4 xf = mat4_identity();
    xf.m[0] = x.x * rx, xf.m[1] = x.y * rx, xf.m[2] = x.z * rx;
    xf.m[4] = y.x * ry, xf.m[5] = y.y * ry, xf.m[6] = y.z * ry;
    xf.m[8] = z.x * len * 0.5f, xf.m[9] = z.y * len * 0.5f, xf.m[10] = z.z * len * 0.5f;
    vec3 c = v3_scale(v3_add(a, b), 0.5f);
    xf.m[12] = c.x, xf.m[13] = c.y, xf.m[14] = c.z;
    uint32_t first = m->vert_count;
    mesh_append(m, &tmp, xf, 0);
    mesh_free(&tmp);
    // weights (the group's array follows the vertices: set them once the geometry is in)
    for (uint32_t v = first; v < m->vert_count; v++) m->vgroups[group].w[v] = 1.0f;
}

// A mesh object of the character: its pieces, skinned by the armature, one material.
typedef struct Piece {
    int bone;
    PrimitiveType prim;
    vec3 a, b;
    float rx, ry;
    bool smooth;
} Piece;

static int make_part(Scene* s, int arm, const char* name, const Piece* pieces, int n, const float color[3], float rough) {
    Armature* a = object_armature(s, &s->objects[arm]);
    int mi = scene_alloc_mesh(s);
    if (mi < 0 || !a) return -1;
    Mesh* m = &s->meshes[mi];
    // the groups first (named after the bones), then the geometry
    int groups[32];
    for (int i = 0; i < n && i < 32; i++) {
        groups[i] = mesh_vgroup_find(m, a->bones[pieces[i].bone].name);
        if (groups[i] < 0) groups[i] = mesh_vgroup_add(m, a->bones[pieces[i].bone].name);
    }
    for (int i = 0; i < n && i < 32; i++) {
        m = &s->meshes[mi];
        add_piece(m, pieces[i].prim, pieces[i].a, pieces[i].b, pieces[i].rx, pieces[i].ry, pieces[i].smooth, groups[i]);
    }
    m = &s->meshes[mi];
    mesh_weights_changed(m);
    mesh_rebuild(m);
    vec3 at = s->objects[arm].loc;
    Object* o = scene_new_object(s, OBJ_MESH, name, at);
    if (!o) return -1;
    int obj = s->object_count - 1;
    o->mesh = mi;
    o->deform_modifier = true;
    o->deform_armature = arm;
    int mat = scene_add_material(s, name);
    if (mat >= 0) {
        set_base_color(s, mat, color, rough);
        object_set_material(&s->objects[obj], mat);
    }
    memcpy(s->objects[obj].color, color, sizeof s->objects[obj].color);
    scene_update_world(s);
    scene_set_parent(s, obj, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    return obj;
}

// The channel quaternion turning bone b by `deg` about an axis of the armature (at rest).
static void axis_quat(const Armature* a, int b, vec3 axis, float deg, float q[4]) {
    const mat4* r = &a->bones[b].rest;
    vec3 l = v3(r->m[0] * axis.x + r->m[1] * axis.y + r->m[2] * axis.z, r->m[4] * axis.x + r->m[5] * axis.y + r->m[6] * axis.z,
                r->m[8] * axis.x + r->m[9] * axis.y + r->m[10] * axis.z); // rest^T: armature -> bone axes
    quat_from_axis_angle(v3_norm(l), TL_DEG2RAD(deg), q);
}

static vec3 axis_loc(const Armature* a, int b, vec3 d) {
    const mat4* r = &a->bones[b].rest;
    return v3(r->m[0] * d.x + r->m[1] * d.y + r->m[2] * d.z, r->m[4] * d.x + r->m[5] * d.y + r->m[6] * d.z,
              r->m[8] * d.x + r->m[9] * d.y + r->m[10] * d.z);
}

static void key_rot(Action* act, const Armature* a, int b, float frame, const float q[4]) {
    static const int CH[4] = { CH_ROT_W, CH_ROT_X, CH_ROT_Y, CH_ROT_Z };
    for (int k = 0; k < 4; k++) {
        FCurve* c = action_ensure_curve(act, a->bones[b].name, CH[k], NULL);
        if (c) fcurve_insert(c, frame, q[k]);
    }
}

// linear: the root's keys (a steady walk, no slowing at the keys)
static void key_loc(Action* act, const Armature* a, int b, float frame, vec3 l, bool linear) {
    float v[3] = { l.x, l.y, l.z };
    for (int k = 0; k < 3; k++) {
        FCurve* c = action_ensure_curve(act, a->bones[b].name, CH_LOC_X + k, NULL);
        if (c && linear) fcurve_insert_ex(c, frame, v[k], INTERP_LINEAR, 0);
        else if (c) fcurve_insert(c, frame, v[k]);
    }
}

static void key_turn(Action* act, const Armature* a, int b, float frame, vec3 axis, float deg) {
    float q[4];
    axis_quat(a, b, axis, deg, q);
    key_rot(act, a, b, frame, q);
}

// Where a foot's ankle is at phase p of the cycle (agent space x, z): planted for `duty` of the cycle, sliding back
// under the body at the walking speed (so it stays put on the ground while the root moves forward), then swung forward
// in the air.
static void foot_at(float p, float duty, float stride, float lift, float* x, float* z) {
    p -= floorf(p);
    if (p < duty) {
        *x = stride * 0.5f - stride * (p / duty);
        *z = 0.09f;
    } else {
        float u = (p - duty) / (1.0f - duty), e = u * u * (3.0f - 2.0f * u);
        *x = -stride * 0.5f + stride * e;
        *z = 0.09f + lift * sinf(TL_PI * u);
    }
}

// A locomotion cycle of `period` frames: each foot planted on the ground for `duty` of the cycle (its stride is what
// the root moves meanwhile: it doesn't slide), the legs posed by a two-bone IK in the side plane, the hips as high as
// the planted legs reach, the arms swinging against the legs, and the root moving forward speed * period / fps over the
// cycle (its root motion, keyed linear).
static int make_cycle(Scene* s, int arm, const Man* r, const char* name, int period, float speed, float duty, float lift,
                      float arm_sw, float fore, float lean) {
    char nm[TL_ACTION_NAME_LEN];
    snprintf(nm, sizeof nm, "%s %s", s->objects[arm].name, name);
    int ai = scene_add_action(s, nm);
    Action* act = scene_action(s, ai);
    const Armature* a = object_armature(s, &s->objects[arm]);
    if (!act || !a) return -1;
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    float T = (float)period / fps, stride = speed * duty * T;
    float L1 = v3_len(v3_sub(a->bones[r->thigh[0]].tail, a->bones[r->thigh[0]].head));
    float L2 = v3_len(v3_sub(a->bones[r->shin[0]].tail, a->bones[r->shin[0]].head));
    float hip0 = a->bones[r->thigh[0]].head.z, reach = 0.985f * (L1 + L2);
    vec3 Y = v3(0, 1, 0);
    for (int k = 0; k <= period; k++) {
        float f = 1.0f + (float)k, ph = (float)k / (float)period;
        float fx[2], fz[2];
        for (int side = 0; side < 2; side++) foot_at(ph + (side ? 0.5f : 0.0f), duty, stride, lift, &fx[side], &fz[side]);
        // the hips as high as both legs reach (lower when the feet are apart)
        float hip = hip0;
        for (int side = 0; side < 2; side++) {
            float h = fz[side] + sqrtf(fmaxf(reach * reach - fx[side] * fx[side], 0.01f));
            hip = fminf(hip, h);
        }
        for (int side = 0; side < 2; side++) {
            float dx = fx[side], dz = fz[side] - hip, D = fminf(sqrtf(dx * dx + dz * dz), L1 + L2 - 1e-3f);
            float to_foot = atan2f(dx, -dz); // forward of straight down
            float hip_a = acosf(clampf((L1 * L1 + D * D - L2 * L2) / (2.0f * L1 * D), -1.0f, 1.0f));
            float knee = TL_PI - acosf(clampf((L1 * L1 + L2 * L2 - D * D) / (2.0f * L1 * L2), -1.0f, 1.0f));
            float thigh = to_foot + hip_a; // the knee forward
            // the turns about +Y: positive moves a leg hanging down backward
            key_turn(act, a, r->thigh[side], f, Y, -thigh * 180.0f / TL_PI);
            key_turn(act, a, r->shin[side], f, Y, knee * 180.0f / TL_PI);
            float flat = (thigh - knee) * 180.0f / TL_PI; // the sole back to flat
            bool swing = fz[side] > 0.0905f;
            key_turn(act, a, r->foot[side], f, Y, flat - (swing ? 12.0f * (fz[side] - 0.09f) / fmaxf(lift, 1e-3f) : 0.0f));
            // the arm against its leg: back when the leg is forward
            key_turn(act, a, r->arm[side], f, Y, arm_sw * fx[side] / fmaxf(stride * 0.5f, 1e-3f));
            key_turn(act, a, r->fore[side], f, Y, -fore);
        }
        key_turn(act, a, r->spine, f, Y, lean);
        key_loc(act, a, r->hips, f, axis_loc(a, r->hips, v3(0, 0, hip - hip0)), false);
        key_loc(act, a, r->root, f, axis_loc(a, r->root, v3(speed * (float)k / fps, 0, 0)), true);
    }
    act->cyclic = true;
    for (int c = 0; c < act->curve_count; c++) fcurve_handles_recalc(&act->curves[c]);
    action_touch(act);
    return ai;
}

static int make_idle(Scene* s, int arm, const Man* r) {
    char nm[TL_ACTION_NAME_LEN];
    snprintf(nm, sizeof nm, "%s Idle", s->objects[arm].name);
    int ai = scene_add_action(s, nm);
    Action* act = scene_action(s, ai);
    const Armature* a = object_armature(s, &s->objects[arm]);
    if (!act || !a) return -1;
    vec3 X = v3(1, 0, 0), Y = v3(0, 1, 0), Z = v3(0, 0, 1);
    for (int k = 0; k <= 48; k += 6) {
        float f = 1.0f + (float)k, ph = (float)k / 48.0f, sn = sinf(2.0f * TL_PI * ph);
        key_turn(act, a, r->spine, f, Y, 1.5f + 1.5f * sn);           // breathing
        key_turn(act, a, r->head, f, Z, 12.0f * sinf(2.0f * TL_PI * ph + 1.0f)); // looking around
        for (int side = 0; side < 2; side++) {
            key_turn(act, a, r->arm[side], f, X, (side ? -1.0f : 1.0f) * (4.0f + 1.5f * sn)); // arms a little out
            key_turn(act, a, r->fore[side], f, Y, -10.0f);
            key_turn(act, a, r->thigh[side], f, Y, 0.0f);
        }
        key_loc(act, a, r->hips, f, axis_loc(a, r->hips, v3(0, 0.015f * sn, -0.01f * (1.0f - cosf(2.0f * TL_PI * ph)))), false);
    }
    act->cyclic = true;
    for (int c = 0; c < act->curve_count; c++) fcurve_handles_recalc(&act->curves[c]);
    action_touch(act);
    return ai;
}

int crowd_demo_character(Scene* s, const char* name, vec3 at, const float shirt[3]) {
    int arm = scene_add_armature(s, at);
    if (arm < 0) return -1;
    scene_rename_object(s, arm, name);
    Armature* a = object_armature(s, &s->objects[arm]);
    if (!a) return -1;
    Man r;
    // bone 0 (made with the armature) becomes the root on the floor, along +X (forward)
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "root");
    a->bones[0].head = v3(0, 0, 0);
    a->bones[0].tail = v3(0.35f, 0, 0);
    a->bones[0].deform = false;
    r.root = 0;
    r.hips = add_bone(a, "hips", v3(0, 0, 0.95f), v3(0, 0, 1.1f), r.root, false, true);
    r.spine = add_bone(a, "spine", v3(0, 0, 1.1f), v3(0, 0, 1.46f), r.hips, true, true);
    r.head = add_bone(a, "head", v3(0, 0, 1.5f), v3(0, 0, 1.78f), r.spine, false, true);
    for (int side = 0; side < 2; side++) {
        float y = side ? -1.0f : 1.0f; // left +Y
        const char* sfx = side ? "R" : "L";
        char n[32];
        snprintf(n, sizeof n, "thigh.%s", sfx);
        r.thigh[side] = add_bone(a, n, v3(0, 0.1f * y, 0.95f), v3(0.01f, 0.1f * y, 0.52f), r.hips, false, true);
        snprintf(n, sizeof n, "shin.%s", sfx);
        r.shin[side] = add_bone(a, n, v3(0.01f, 0.1f * y, 0.52f), v3(0, 0.1f * y, 0.09f), r.thigh[side], true, true);
        snprintf(n, sizeof n, "foot.%s", sfx);
        r.foot[side] = add_bone(a, n, v3(0, 0.1f * y, 0.09f), v3(0.16f, 0.1f * y, 0.03f), r.shin[side], true, true);
        snprintf(n, sizeof n, "upper_arm.%s", sfx);
        r.arm[side] = add_bone(a, n, v3(0, 0.2f * y, 1.42f), v3(0, 0.23f * y, 1.13f), r.spine, false, true);
        snprintf(n, sizeof n, "forearm.%s", sfx);
        r.fore[side] = add_bone(a, n, v3(0, 0.23f * y, 1.13f), v3(0.02f, 0.24f * y, 0.86f), r.arm[side], true, true);
    }
    armature_update(a);
    scene_update_world(s);
    static const float SKIN[3] = { 0.80f, 0.58f, 0.45f }, PANTS[3] = { 0.12f, 0.14f, 0.22f }, SHOES[3] = { 0.06f, 0.05f, 0.05f };
    char nm[64];
    // skin: the head and the forearms
    Piece skin[5] = {
        { r.head, PRIM_UV_SPHERE, v3(0, 0, 1.52f), v3(0, 0, 1.8f), 0.11f, 0.1f, true },
        { r.fore[0], PRIM_CYLINDER, v3(0, 0.23f, 1.13f), v3(0.02f, 0.24f, 0.86f), 0.042f, 0.042f, true },
        { r.fore[1], PRIM_CYLINDER, v3(0, -0.23f, 1.13f), v3(0.02f, -0.24f, 0.86f), 0.042f, 0.042f, true },
        { r.fore[0], PRIM_UV_SPHERE, v3(0.02f, 0.24f, 0.86f), v3(0.03f, 0.245f, 0.76f), 0.045f, 0.03f, true },
        { r.fore[1], PRIM_UV_SPHERE, v3(0.02f, -0.24f, 0.86f), v3(0.03f, -0.245f, 0.76f), 0.045f, 0.03f, true },
    };
    snprintf(nm, sizeof nm, "%s pele", name);
    make_part(s, arm, nm, skin, 5, SKIN, 0.6f);
    // shirt: the torso and the upper arms
    Piece top[3] = {
        { r.spine, PRIM_CUBE, v3(0, 0, 1.0f), v3(0, 0, 1.48f), 0.13f, 0.2f, false },
        { r.arm[0], PRIM_CYLINDER, v3(0, 0.2f, 1.44f), v3(0, 0.23f, 1.12f), 0.055f, 0.055f, true },
        { r.arm[1], PRIM_CYLINDER, v3(0, -0.2f, 1.44f), v3(0, -0.23f, 1.12f), 0.055f, 0.055f, true },
    };
    snprintf(nm, sizeof nm, "%s camisa", name);
    make_part(s, arm, nm, top, 3, shirt, 0.8f);
    // trousers: the legs
    Piece legs[4] = {
        { r.thigh[0], PRIM_CYLINDER, v3(0, 0.1f, 0.98f), v3(0.01f, 0.1f, 0.52f), 0.075f, 0.075f, true },
        { r.thigh[1], PRIM_CYLINDER, v3(0, -0.1f, 0.98f), v3(0.01f, -0.1f, 0.52f), 0.075f, 0.075f, true },
        { r.shin[0], PRIM_CYLINDER, v3(0.01f, 0.1f, 0.54f), v3(0, 0.1f, 0.08f), 0.058f, 0.058f, true },
        { r.shin[1], PRIM_CYLINDER, v3(0.01f, -0.1f, 0.54f), v3(0, -0.1f, 0.08f), 0.058f, 0.058f, true },
    };
    snprintf(nm, sizeof nm, "%s calça", name);
    make_part(s, arm, nm, legs, 4, PANTS, 0.9f);
    // shoes
    Piece feet[2] = {
        { r.foot[0], PRIM_CUBE, v3(-0.05f, 0.1f, 0.05f), v3(0.19f, 0.1f, 0.03f), 0.05f, 0.045f, false },
        { r.foot[1], PRIM_CUBE, v3(-0.05f, -0.1f, 0.05f), v3(0.19f, -0.1f, 0.03f), 0.05f, 0.045f, false },
    };
    snprintf(nm, sizeof nm, "%s sapatos", name);
    make_part(s, arm, nm, feet, 2, SHOES, 0.5f);
    (void)SKIN;
    // clips: Idle, Walk (1.4 m/s), Run (3.6 m/s), the root moving in the cycles
    make_idle(s, arm, &r);
    make_cycle(s, arm, &r, "Walk", 24, 1.4f, 0.55f, 0.1f, 22.0f, 15.0f, 2.0f);
    make_cycle(s, arm, &r, "Run", 16, 3.6f, 0.32f, 0.22f, 38.0f, 80.0f, 10.0f);
    scene_update_world(s);
    return arm;
}

// ======================================================================================================================
// The scene
// ======================================================================================================================

static float hills(float x, float y) {
    return 0.55f * sinf(x * 0.13f) * cosf(y * 0.11f) + 0.3f * sinf(x * 0.05f + y * 0.07f) + 0.12f * cosf(y * 0.31f + 0.4f);
}

static int make_ground(Scene* s, float size, int segs) {
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return -1;
    Mesh* m = &s->meshes[mi];
    for (int j = 0; j <= segs; j++)
        for (int i = 0; i <= segs; i++) {
            float x = -0.5f * size + size * (float)i / (float)segs, y = -0.5f * size + size * (float)j / (float)segs;
            mesh_add_vert(m, v3(x, y, hills(x, y)));
        }
    for (int j = 0; j < segs; j++)
        for (int i = 0; i < segs; i++) {
            uint32_t a = (uint32_t)(j * (segs + 1) + i);
            uint32_t q[4] = { a, a + 1, a + 1 + (uint32_t)(segs + 1), a + (uint32_t)(segs + 1) };
            float uv[4][2] = { { (float)i / segs, (float)j / segs }, { (float)(i + 1) / segs, (float)j / segs },
                               { (float)(i + 1) / segs, (float)(j + 1) / segs }, { (float)i / segs, (float)(j + 1) / segs } };
            mesh_add_face_uv(m, q, (const float(*)[2])uv, 4);
        }
    mesh_set_smooth(m, true);
    mesh_rebuild(m);
    Object* o = scene_new_object(s, OBJ_MESH, "Terreno", v3(0, 0, 0));
    if (!o) return -1;
    o->mesh = mi;
    int obj = s->object_count - 1;
    int mat = scene_add_material(s, "Terreno");
    static const float GRASS[3] = { 0.24f, 0.36f, 0.16f };
    if (mat >= 0) {
        set_base_color(s, mat, GRASS, 0.95f);
        object_set_material(&s->objects[obj], mat);
    }
    memcpy(s->objects[obj].color, GRASS, sizeof GRASS);
    return obj;
}

static int make_box(Scene* s, const char* name, vec3 at, vec3 half, float rz, const float color[3]) {
    int o = scene_add_primitive(s, PRIM_CUBE, at);
    if (o < 0) return -1;
    scene_rename_object(s, o, name);
    s->objects[o].scale = half;
    s->objects[o].rot = v3(0, 0, rz);
    memcpy(s->objects[o].color, color, sizeof s->objects[o].color);
    int mat = scene_add_material(s, name);
    if (mat >= 0) {
        set_base_color(s, mat, color, 0.8f);
        object_set_material(&s->objects[o], mat);
    }
    return o;
}

static int add_node(NodeTree* t, int type, float x, float y, const char* image) {
    int n = nodetree_add_node(t, type, x, y);
    if (n >= 0 && image) snprintf(t->nodes[n].image, sizeof t->nodes[n].image, "%s", image);
    return n;
}

static void link(NodeTree* t, int from, int to, const char* to_sock) {
    if (from < 0 || to < 0) return;
    nodetree_link(t, from, 0, to, crowdnode_input(t->nodes[to].type, to_sock));
}

static void setv(NodeTree* t, int n, const char* name, float v) {
    if (n >= 0) crowdnode_set_value(&t->nodes[n], name, v);
}

static void setvec(NodeTree* t, int n, const char* name, vec3 v) {
    int i = n >= 0 ? crowdnode_input(t->nodes[n].type, name) : -1;
    if (i >= 0) t->nodes[n].in[i][0] = v.x, t->nodes[n].in[i][1] = v.y, t->nodes[n].in[i][2] = v.z;
}

// An agent type node for an object (with its crowd anim graph made from its clips), at (x, y).
static int agent_nodes(Scene* s, NodeTree* t, int object, float x, float y, float weight, int* graph_io) {
    const char* nm = object >= 0 ? s->objects[object].name : "";
    int ag = add_node(t, CROWD_NODE_AGENT, x, y, nm);
    setv(t, ag, "weight", weight);
    if (object >= 0 && s->objects[object].type == OBJ_ARMATURE) {
        int g = graph_io && *graph_io >= 0 ? *graph_io : crowd_graph_template(s, object, NULL);
        if (graph_io) *graph_io = g;
        const AnimGraph* gr = scene_graph(s, g);
        int an = add_node(t, CROWD_NODE_ANIMGRAPH, x - 260.0f, y, gr ? gr->name : "");
        link(t, an, ag, "Anim Graph");
    } else {
        setv(t, ag, "root_motion", 0.0f);
        setv(t, ag, "time_offset", 0.0f);
    }
    return ag;
}

// The look of a character's agents: skin tones on its skin, any hue on its shirt, a palette on its trousers.
static void look_nodes(Scene* s, NodeTree* t, int agent_node, int object, float x, float y) {
    if (object < 0 || agent_node < 0) return;
    char nm[96];
    snprintf(nm, sizeof nm, "%s pele", s->objects[object].name);
    int skin = add_node(t, CROWD_NODE_MATVAR, x, y, nm);
    setv(t, skin, "mode", CROWD_MV_SKIN);
    snprintf(nm, sizeof nm, "%s camisa", s->objects[object].name);
    int shirt = add_node(t, CROWD_NODE_MATVAR, x, y + 260, nm);
    setv(t, shirt, "hue", 1.0f);
    setv(t, shirt, "saturation", 0.35f);
    setv(t, shirt, "value", 0.4f);
    snprintf(nm, sizeof nm, "%s calça", s->objects[object].name);
    int pants = add_node(t, CROWD_NODE_MATVAR, x, y + 520, nm);
    setv(t, pants, "mode", CROWD_MV_PALETTE);
    static const float PAL[4][3] = { { 0.03f, 0.05f, 0.12f }, { 0.02f, 0.02f, 0.02f }, { 0.35f, 0.28f, 0.16f }, { 0.18f, 0.18f, 0.2f } };
    for (int k = 0; k < 4; k++) {
        char cn[8] = "color1";
        cn[5] = (char)('1' + k);
        int i = crowdnode_input(CROWD_NODE_MATVAR, cn);
        if (pants >= 0 && i >= 0) memcpy(t->nodes[pants].in[i], PAL[k], sizeof PAL[k]);
    }
    link(t, skin, agent_node, "Materials");
    link(t, shirt, agent_node, "Materials");
    link(t, pants, agent_node, "Materials");
}

static int make_plane(Scene* s, const char* name, vec3 at, vec3 scale, const float color[3]) {
    int o = scene_add_primitive(s, PRIM_PLANE, at);
    if (o < 0) return -1;
    scene_rename_object(s, o, name);
    s->objects[o].scale = scale;
    memcpy(s->objects[o].color, color, sizeof s->objects[o].color);
    int mat = scene_add_material(s, name);
    if (mat >= 0) {
        set_base_color(s, mat, color, 0.9f);
        object_set_material(&s->objects[o], mat);
    }
    return o;
}

int crowd_demo_build(Scene* s) {
    NodeTree* t = crowdtree_ensure(s);
    if (!t) return 0;
    int before = t->node_count;
    if (s->frame_end < 250) s->frame_end = 250;
    int ground = make_ground(s, 90.0f, 72);
    static const float WALL[3] = { 0.55f, 0.52f, 0.48f }, STONE[3] = { 0.45f, 0.45f, 0.5f }, CASE[3] = { 0.5f, 0.25f, 0.1f };
    // walls: a long one with a gate, and two blocks the crowds walk around
    make_box(s, "Muro norte", v3(8, 9, 1.0f), v3(9, 0.25f, 1.2f), 0.0f, WALL);
    make_box(s, "Muro sul", v3(8, -9, 1.0f), v3(9, 0.25f, 1.2f), 0.0f, WALL);
    make_box(s, "Bloco", v3(14, 3.5f, 1.0f), v3(1.2f, 1.2f, 1.3f), 0.4f, STONE);
    make_box(s, "Bloco", v3(20, -3.0f, 1.0f), v3(1.0f, 2.0f, 1.3f), -0.3f, STONE);
    // the fountain everyone steers around (a repeller)
    int fountain = scene_add_primitive(s, PRIM_CYLINDER, v3(4, 0, hills(4, 0) + 0.4f));
    if (fountain >= 0) {
        scene_rename_object(s, fountain, "Fonte");
        s->objects[fountain].scale = v3(2.2f, 2.2f, 0.45f);
        int mat = scene_add_material(s, "Fonte");
        if (mat >= 0) {
            set_base_color(s, mat, STONE, 0.4f);
            object_set_material(&s->objects[fountain], mat);
        }
    }
    // the target and the path (a circle around the hill to the west)
    int target = scene_add_empty(s, v3(32, 0, 0));
    if (target >= 0) scene_rename_object(s, target, "Alvo");
    int path = scene_add_curve(s, CURVE_PRIM_CIRCLE, v3(-22, -18, 0));
    if (path >= 0) {
        scene_rename_object(s, path, "Caminho");
        s->objects[path].scale = v3(9, 9, 1);
    }
    // the characters (off to the side: the crowds are made from them) and a prop
    static const float BLUE[3] = { 0.12f, 0.3f, 0.65f }, RED[3] = { 0.7f, 0.16f, 0.12f };
    int a = crowd_demo_character(s, "Pessoa A", v3(-38, 30, 0), BLUE);
    int b = crowd_demo_character(s, "Pessoa B", v3(-36, 30, 0), RED);
    if (b >= 0) s->objects[b].scale = v3(0.94f, 0.94f, 0.94f); // a little shorter
    int bag = make_box(s, "Mala", v3(-34, 30, 0.25f), v3(0.22f, 0.12f, 0.25f), 0.0f, CASE);
    // a lawn the square's crowd prefers not to cross (a navigation region) and a second goal by the hill
    static const float LAWN[3] = { 0.16f, 0.42f, 0.12f };
    int lawn = make_plane(s, "Gramado", v3(24, 0, hills(24, 0) + 0.06f), v3(3.0f, 3.0f, 1.0f), LAWN);
    int east = scene_add_empty(s, v3(30, 24, hills(30, 24)));
    if (east >= 0) scene_rename_object(s, east, "Alvo leste");
    scene_update_world(s);
    // --- crowd 1: from the square to the target, through the gate, around the fountain and the blocks ---
    float x0 = 0.0f, y0 = 0.0f;
    if (t->node_count) {
        for (int i = 0; i < t->node_count; i++) y0 = fmaxf(y0, t->nodes[i].y + 420.0f);
    }
    int ga = -1, gb = -1;
    int na = agent_nodes(s, t, a, x0 + 260, y0, 1.0f, &ga);
    int nb = agent_nodes(s, t, b, x0 + 260, y0 + 300, 1.0f, &gb);
    int nc = agent_nodes(s, t, bag, x0 + 260, y0 + 600, 0.12f, NULL);
    int dist = add_node(t, CROWD_NODE_DISTRIBUTE, x0 + 260, y0 + 860, NULL);
    setv(t, dist, "count", 160);
    setv(t, dist, "spacing", 1.0f);
    setvec(t, dist, "center", v3(-14, 0, 0));
    setvec(t, dist, "size", v3(16, 22, 0));
    int gnd = add_node(t, CROWD_NODE_GROUND, x0 + 260, y0 + 1180, ground >= 0 ? s->objects[ground].name : "");
    int mv = add_node(t, CROWD_NODE_MOVE, x0 + 560, y0 + 860, target >= 0 ? s->objects[target].name : "");
    setv(t, mv, "mode", CROWD_MOVE_TARGET);
    setv(t, mv, "arrive", 4.0f);
    int av = add_node(t, CROWD_NODE_AVOID, x0 + 560, y0 + 1180, NULL);
    int rp = add_node(t, CROWD_NODE_REPELLER, x0 + 560, y0 + 1380, fountain >= 0 ? s->objects[fountain].name : "");
    setv(t, rp, "margin", 1.8f);
    int wl = add_node(t, CROWD_NODE_OBSTACLES, x0 + 560, y0 + 1600, NULL);
    int nav = add_node(t, CROWD_NODE_NAVMESH, x0 + 560, y0 + 1820, NULL); // to the targets around the walls and the lawn
    setv(t, nav, "choice", CROWD_GOAL_WEIGHT);
    int goal2 = add_node(t, CROWD_NODE_NAVGOAL, x0 + 560, y0 + 2160, east >= 0 ? s->objects[east].name : "");
    setv(t, goal2, "weight", 0.35f);
    setv(t, goal2, "radius", 3.0f);
    setv(t, goal2, "arrive", CROWD_ARRIVE_WANDER);
    int reg = add_node(t, CROWD_NODE_NAVREGION, x0 + 560, y0 + 2360, lawn >= 0 ? s->objects[lawn].name : "");
    int fik = add_node(t, CROWD_NODE_FOOTIK, x0 + 560, y0 + 2540, NULL);
    look_nodes(s, t, na, a, x0 - 300, y0 - 700);
    look_nodes(s, t, nb, b, x0 - 600, y0 - 700);
    int sim = add_node(t, CROWD_NODE_SIM, x0 + 900, y0 + 400, NULL);
    if (sim >= 0) snprintf(t->nodes[sim].label, sizeof t->nodes[sim].label, "%s", "Praça");
    link(t, na, sim, "Agents");
    link(t, nb, sim, "Agents");
    link(t, nc, sim, "Agents");
    link(t, dist, sim, "Distribution");
    link(t, gnd, sim, "Ground");
    link(t, mv, sim, "Behaviors");
    link(t, av, sim, "Behaviors");
    link(t, rp, sim, "Behaviors");
    link(t, wl, sim, "Behaviors");
    link(t, nav, sim, "Behaviors");
    link(t, goal2, sim, "Behaviors");
    link(t, reg, sim, "Behaviors");
    link(t, fik, sim, "Behaviors");
    // --- crowd 2: walking and jogging around the path ---
    float y1 = y0 + 1900;
    int na2 = add_node(t, CROWD_NODE_AGENT, x0 + 260, y1, a >= 0 ? s->objects[a].name : "");
    int nb2 = add_node(t, CROWD_NODE_AGENT, x0 + 260, y1 + 300, b >= 0 ? s->objects[b].name : "");
    const AnimGraph* gra = scene_graph(s, ga);
    const AnimGraph* grb = scene_graph(s, gb);
    int an2 = add_node(t, CROWD_NODE_ANIMGRAPH, x0, y1, gra ? gra->name : "");
    int bn2 = add_node(t, CROWD_NODE_ANIMGRAPH, x0, y1 + 300, grb ? grb->name : "");
    link(t, an2, na2, "Anim Graph");
    link(t, bn2, nb2, "Anim Graph");
    int dist2 = add_node(t, CROWD_NODE_DISTRIBUTE, x0 + 260, y1 + 600, path >= 0 ? s->objects[path].name : "");
    setv(t, dist2, "mode", CROWD_DIST_CURVE);
    setv(t, dist2, "count", 45);
    setv(t, dist2, "width", 3.0f);
    setv(t, dist2, "facing", CROWD_FACE_CURVE);
    int mv2 = add_node(t, CROWD_NODE_MOVE, x0 + 560, y1 + 600, path >= 0 ? s->objects[path].name : "");
    setv(t, mv2, "mode", CROWD_MOVE_PATH);
    setv(t, mv2, "speed", 1.2f);
    setv(t, mv2, "run_share", 0.2f);
    int av2 = add_node(t, CROWD_NODE_AVOID, x0 + 560, y1 + 900, NULL);
    int gnd2 = add_node(t, CROWD_NODE_GROUND, x0 + 260, y1 + 900, ground >= 0 ? s->objects[ground].name : "");
    int sim2 = add_node(t, CROWD_NODE_SIM, x0 + 900, y1 + 300, NULL);
    if (sim2 >= 0) snprintf(t->nodes[sim2].label, sizeof t->nodes[sim2].label, "%s", "Caminho");
    setv(t, sim2, "seed", 7);
    link(t, na2, sim2, "Agents");
    link(t, nb2, sim2, "Agents");
    link(t, dist2, sim2, "Distribution");
    link(t, gnd2, sim2, "Ground");
    link(t, mv2, sim2, "Behaviors");
    link(t, av2, sim2, "Behaviors");
    int fik2 = add_node(t, CROWD_NODE_FOOTIK, x0 + 560, y1 + 1100, NULL);
    link(t, fik2, sim2, "Behaviors");
    look_nodes(s, t, na2, a, x0 - 300, y1 + 1300);
    t->active = sim;
    return t->node_count - before;
}

// ======================================================================================================================
// Templates
// ======================================================================================================================

static const CrowdTemplate TEMPLATES[] = {
    { N_("Demonstração"), N_("Uma cena pronta: duas multidões, personagens andando e correndo, desviando da fonte e dos muros") },
    { N_("Multidão básica"), N_("Tipo de agente, distribuição numa área, chão, movimento numa direção e desvio") },
    { N_("Ir até um alvo"), N_("Os agentes andam até um objeto, desviando de um repelente e das paredes") },
    { N_("Seguir um caminho"), N_("Os agentes nascem e andam ao longo de uma curva") },
    { N_("Navegar até alvos"), N_("Navmesh com campos de fluxo: os agentes chegam ao alvo contornando paredes e relevo, com IK dos pés") },
    { N_("Multidão enorme"), N_("20 000 agentes com LOD e impostores: muitos agentes com a viewport fluida") },
    // S28a: the crowd reads the scene's simulations (crowd_hazard.h); these two also make the danger (crowd_flee.c)
    { N_("Multidão foge do fogo"), N_("A multidão vai até a saída com uma fogueira no caminho: contorna o fogo pela navmesh e corre dele quando chega perto"),
      CROWD_FLEE_FIRE + 1 },
    { N_("Multidão foge da onda"), N_("A multidão está parada no seco e uma onda vem: quem vê a água chegar corre para longe dela"), CROWD_FLEE_WAVE + 1 },
};

int crowd_template_count(void) { return (int)(sizeof TEMPLATES / sizeof TEMPLATES[0]); }
const CrowdTemplate* crowd_template_at(int i) { return i >= 0 && i < crowd_template_count() ? &TEMPLATES[i] : NULL; }

int crowd_template_apply(Scene* s, NodeTree* t, int index, vec3 at) {
    if (index == 0) return crowd_demo_build(s);
    if (!t) return 0;
    int before = t->node_count;
    float y0 = 0.0f;
    for (int i = 0; i < t->node_count; i++) y0 = fmaxf(y0, t->nodes[i].y + 420.0f);
    // the active object as the agent when it is a character or a mesh
    int obj = s->active >= 0 && s->active < s->object_count && (s->objects[s->active].type == OBJ_ARMATURE ||
                                                                 s->objects[s->active].type == OBJ_MESH)
                  ? s->active
                  : -1;
    int ag = agent_nodes(s, t, obj, 260, y0, 1.0f, NULL);
    if (obj < 0) { // an empty agent: its anim graph node waits for one too
        int an = add_node(t, CROWD_NODE_ANIMGRAPH, 0, y0, NULL);
        link(t, an, ag, "Anim Graph");
    }
    int dist = add_node(t, CROWD_NODE_DISTRIBUTE, 260, y0 + 300, NULL);
    setvec(t, dist, "center", v3(at.x, at.y, at.z));
    int gnd = add_node(t, CROWD_NODE_GROUND, 260, y0 + 620, NULL);
    int mv = add_node(t, CROWD_NODE_MOVE, 560, y0 + 300, NULL);
    int av = add_node(t, CROWD_NODE_AVOID, 560, y0 + 620, NULL);
    int sim = add_node(t, CROWD_NODE_SIM, 880, y0 + 150, NULL);
    link(t, ag, sim, "Agents");
    link(t, dist, sim, "Distribution");
    link(t, gnd, sim, "Ground");
    link(t, mv, sim, "Behaviors");
    link(t, av, sim, "Behaviors");
    if (index == 2) {
        setv(t, mv, "mode", CROWD_MOVE_TARGET);
        int rp = add_node(t, CROWD_NODE_REPELLER, 560, y0 + 840, NULL);
        int wl = add_node(t, CROWD_NODE_OBSTACLES, 560, y0 + 1060, NULL);
        link(t, rp, sim, "Behaviors");
        link(t, wl, sim, "Behaviors");
    } else if (index == 3) {
        setv(t, dist, "mode", CROWD_DIST_CURVE);
        setv(t, dist, "facing", CROWD_FACE_CURVE);
        setv(t, mv, "mode", CROWD_MOVE_PATH);
    } else if (index == 4) { // the navmesh: a goal (pick its object), the walls known, the feet on the ground
        setv(t, mv, "mode", CROWD_MOVE_TARGET);
        int nav = add_node(t, CROWD_NODE_NAVMESH, 560, y0 + 840, NULL);
        setv(t, nav, "show", 1.0f);
        int goal = add_node(t, CROWD_NODE_NAVGOAL, 560, y0 + 1180, NULL);
        int fik = add_node(t, CROWD_NODE_FOOTIK, 560, y0 + 1400, NULL);
        link(t, nav, sim, "Behaviors");
        link(t, goal, sim, "Behaviors");
        link(t, fik, sim, "Behaviors");
    } else if (TEMPLATES[index].flee == CROWD_FLEE_FIRE + 1) { // the way out across a fire: navmesh, goal, Flee danger
        crowd_flee_add_fire(s, v3(at.x + 2.0f, at.y, at.z));
        Object* out = scene_new_object(s, OBJ_EMPTY, "Saída", v3(at.x + 9.0f, at.y, at.z));
        char out_name[TL_NAME_LEN] = "";
        if (out) snprintf(out_name, sizeof out_name, "%s", out->name);
        setv(t, dist, "count", 36);
        setv(t, dist, "spacing", 0.5f);
        setvec(t, dist, "center", v3(at.x - 7.0f, at.y, at.z));
        setvec(t, dist, "size", v3(3, 8, 0));
        setv(t, mv, "mode", CROWD_MOVE_TARGET);
        snprintf(t->nodes[mv].image, sizeof t->nodes[mv].image, "%s", out_name);
        int nav = add_node(t, CROWD_NODE_NAVMESH, 560, y0 + 840, NULL);
        setv(t, nav, "cell", 0.4f);
        int goal = add_node(t, CROWD_NODE_NAVGOAL, 560, y0 + 1180, out_name);
        setv(t, goal, "radius", 2.5f);
        int fl = add_node(t, CROWD_NODE_FLEE, 560, y0 + 1400, NULL);
        setv(t, fl, "distance", 3.0f);
        link(t, nav, sim, "Behaviors");
        link(t, goal, sim, "Behaviors");
        link(t, fl, sim, "Behaviors");
    } else if (TEMPLATES[index].flee == CROWD_FLEE_WAVE + 1) { // standing on the dry floor of a wave's domain
        crowd_flee_add_wave(s, at);
        setv(t, dist, "count", 30);
        setv(t, dist, "spacing", 0.5f);
        setvec(t, dist, "center", v3(at.x + 1.5f, at.y, at.z));
        setvec(t, dist, "size", v3(3, 4, 0));
        setv(t, mv, "speed", 0.0f);
        int fl = add_node(t, CROWD_NODE_FLEE, 560, y0 + 840, NULL);
        setv(t, fl, "depth", 0.1f);
        setv(t, fl, "distance", 6.0f);
        link(t, fl, sim, "Behaviors");
    } else if (index == 5) { // many agents: a big area, wandering, the far ones as impostors
        setv(t, dist, "count", 20000);
        setv(t, dist, "spacing", 0.9f);
        setvec(t, dist, "size", v3(260, 260, 0));
        setv(t, mv, "mode", CROWD_MOVE_WANDER);
        setv(t, sim, "lod1", 20.0f);
        setv(t, sim, "lod2", 45.0f);
        setv(t, sim, "impostor_dist", 80.0f);
    }
    t->active = sim;
    return t->node_count - before;
}
