// Tests of the plan's "Pose e movimento" block (Part 15, items AM33, AM1, AM2, AM3; included by test_core.c).
//
// `tlender_tests am-regress` is the regression of the conventional animation (rule 15.0): the reference scenes in
// tests/data/am (made by Tlender itself: auto-rigs, curves, NLA, layers, drivers, IK) are opened and evaluated frame by
// frame, and the bones' pose matrices, the objects' world matrices and the curves' values are compared with what was
// recorded BEFORE the first AM item touched the code (tolerance 1e-5). A file saved untouched must come out byte for
// byte the same, and the recorded list of animation shortcuts, operators and menus must still be there.
//   tlender_tests am-regress            compares (what every session that touches animation runs)
//   tlender_tests am-regress gravar     records the scenes that have no reference yet (never rewrites one)
//   tlender_tests am-regress regravar-arquivos   after a format change: checks every scene against its reference and
//                                       only then rewrites the .tlend files (the references are never rewritten)
#include "autorig.h"
#include "charmap.h"
#include "joint_limits.h"
#include "keymap.h"
#include "nla.h"
#include "op_registry.h"
#include "pose_ref.h"
#include "rig.h"

#define AM_TOL 1e-5f

static void am_path(char* out, size_t cap, const char* name, const char* ext) {
    snprintf(out, cap, "%s/tests/data/am/%s%s", TLENDER_SOURCE_DIR, name, ext);
}

// --- The scenes -------------------------------------------------------------------------------------------------------

static float am_rand(uint32_t* st) {
    *st = *st * 1664525u + 1013904223u;
    return (float)((*st >> 8) & 0xffff) / 32767.5f - 1.0f;
}

// A key on every control of a generated rig: a turn of up to rot_amp about a random axis; the IK controls, poles,
// spline controls, root and masters also move up to loc_amp. The same seed gives the same pose.
static void am_key_controls(Scene* s, int rig, float frame, uint32_t seed, float rot_amp, float loc_amp) {
    Armature* a = object_armature(s, &s->objects[rig]);
    uint32_t st = seed;
    for (int b = 0; a && b < a->bone_count; b++) {
        Bone* bn = &a->bones[b];
        if (bn->rig_role != RROLE_CTRL) continue;
        vec3 axis = v3(am_rand(&st), am_rand(&st), am_rand(&st));
        float ang = rot_amp * am_rand(&st);
        if (v3_len(axis) < 1e-3f) axis = v3(1, 0, 0);
        quat_from_axis_angle(v3_norm(axis), ang, bn->quat);
        int ch = KEY_ROT, k = bn->rig_kind;
        if (k == RK_IK_CTRL || k == RK_POLE || k == RK_SPLINE || k == RK_ROOT || k == RK_MASTER) {
            bn->loc = v3(loc_amp * am_rand(&st), loc_amp * am_rand(&st), loc_amp * am_rand(&st));
            ch |= KEY_LOC;
        }
        anim_key_bone(s, rig, b, frame, ch, 0, 0);
    }
}

// Keys on the rig's switches: IK/FK goes to the other mode at phase 1 (so both chains and their blend are evaluated),
// the foot roll properties move.
static void am_key_props(Scene* s, int rig, float frame, int phase) {
    for (int i = 0; i < s->rig.prop_count; i++) {
        const CustomProp* p = &s->rig.props[i];
        if (p->object != rig) continue;
        float v;
        if (strcmp(p->name, "IK_FK") == 0) v = phase ? 1.0f - p->def : p->def;
        else if (strcmp(p->name, "Roll") == 0) v = phase ? 25.0f : 0.0f;
        else if (strcmp(p->name, "Heel") == 0) v = phase ? 10.0f : 0.0f;
        else continue;
        char bone[TL_BONE_NAME_LEN], name[TL_CURVE_PROP_LEN];
        snprintf(bone, sizeof bone, "%s", p->bone);
        snprintf(name, sizeof name, "%s", p->name);
        anim_key_prop(s, rig, bone, name, v, frame, 0);
    }
}

static void am_animate_rig(Scene* s, int rig, uint32_t seed) {
    am_key_controls(s, rig, 1.0f, seed, 0.0f, 0.0f);
    am_key_props(s, rig, 1.0f, 0);
    am_key_controls(s, rig, 10.0f, seed + 1, 0.5f, 0.08f);
    am_key_props(s, rig, 10.0f, 1);
    am_key_controls(s, rig, 20.0f, seed + 2, 0.35f, 0.05f);
    am_key_props(s, rig, 20.0f, 0);
}

static bool am_build_metarig(Scene* s, int preset, uint32_t seed) {
    scene_init_empty(s);
    AutoRigReport rep;
    int meta = scene_add_metarig(s, preset, v3(0, 0, 0));
    int rig = meta >= 0 ? autorig_generate(s, meta, &rep) : -1;
    if (rig < 0) return false;
    am_animate_rig(s, rig, seed);
    s->frame_start = 1;
    s->frame_end = 20;
    return true;
}

static bool am_build_human(Scene* s) { return am_build_metarig(s, METARIG_HUMAN, 1001u); }
static bool am_build_quadruped(Scene* s) { return am_build_metarig(s, METARIG_QUADRUPED, 2002u); }

// Tail and tentacle: the tail meta-rig as it comes and a second one with the Spline IK option the other way.
static bool am_build_tail(Scene* s) {
    scene_init_empty(s);
    AutoRigReport rep;
    int meta = scene_add_metarig(s, METARIG_TAIL, v3(0, 0, 0));
    int rig = meta >= 0 ? autorig_generate(s, meta, &rep) : -1;
    int meta2 = scene_add_metarig(s, METARIG_TAIL, v3(2, 0, 0));
    if (rig < 0 || meta2 < 0) return false;
    Armature* m2 = object_armature(s, &s->objects[meta2]);
    for (int b = 0; b < m2->bone_count; b++)
        if (m2->bones[b].rigmod.type == RMOD_CHAIN) m2->bones[b].rigmod.flags ^= RMF_SPLINE;
    int rig2 = autorig_generate(s, meta2, &rep);
    if (rig2 < 0) return false;
    am_animate_rig(s, rig, 3003u);
    am_animate_rig(s, rig2, 4004u);
    s->frame_start = 1;
    s->frame_end = 20;
    return true;
}

static void am_free_handles(FCurve* c, int k, float ldx, float ldy, float rdx, float rdy) {
    BezKey* key = &c->keys[k];
    key->hl = key->hr = HANDLE_FREE;
    key->lx = key->frame + ldx;
    key->ly = key->value + ldy;
    key->rx = key->frame + rdx;
    key->ry = key->value + rdy;
}

// An action with every kind of curve: Bézier with automatic, free, aligned, vector and plateau handles, linear and
// constant segments, the easings, the extrapolations and the noise modifier.
static bool am_build_curves(Scene* s) {
    scene_init_empty(s);
    int emp = scene_add_empty(s, v3(0, 0, 0));
    Action* act = anim_object_action(s, emp, 0, true);
    if (!act) return false;
    FCurve* c = action_ensure_curve(act, "", CH_LOC_X, "");
    fcurve_insert(c, 1, 0.0f);
    fcurve_insert(c, 10, 2.0f);
    fcurve_insert(c, 18, -1.0f);
    fcurve_insert(c, 30, 0.5f);
    fcurve_handles_recalc(c);

    c = action_ensure_curve(act, "", CH_LOC_Y, "");
    fcurve_insert(c, 1, 0.0f);
    fcurve_insert(c, 15, 3.0f);
    fcurve_insert(c, 30, 1.0f);
    am_free_handles(c, 0, -3.0f, 0.0f, 6.0f, 2.5f);
    am_free_handles(c, 1, -2.0f, 1.5f, 5.0f, -2.0f);
    am_free_handles(c, 2, -8.0f, -1.0f, 3.0f, 0.0f);
    fcurve_handles_recalc(c);

    c = action_ensure_curve(act, "", CH_LOC_Z, "");
    fcurve_insert_ex(c, 1, 0.0f, INTERP_LINEAR, KEYTYPE_KEYFRAME);
    fcurve_insert_ex(c, 8, 1.5f, INTERP_CONSTANT, KEYTYPE_BREAKDOWN);
    fcurve_insert_ex(c, 16, -0.5f, INTERP_LINEAR, KEYTYPE_EXTREME);
    fcurve_insert_ex(c, 30, 2.0f, INTERP_BEZIER, KEYTYPE_KEYFRAME);
    c->pre = EXTRAP_LINEAR;
    c->post = EXTRAP_LINEAR;
    fcurve_handles_recalc(c);

    c = action_ensure_curve(act, "", CH_ROT_X, "");
    fcurve_insert(c, 1, 0.0f);
    fcurve_insert(c, 9, 1.0f);
    fcurve_insert(c, 20, -0.6f);
    fcurve_insert(c, 30, 0.2f);
    c->keys[0].hl = c->keys[0].hr = HANDLE_VECTOR;
    c->keys[1].hl = c->keys[1].hr = HANDLE_ALIGNED;
    c->keys[1].lx = 6.0f, c->keys[1].ly = 0.4f, c->keys[1].rx = 12.0f, c->keys[1].ry = 1.6f;
    c->keys[2].hl = c->keys[2].hr = HANDLE_AUTO;
    c->keys[3].hl = c->keys[3].hr = HANDLE_PLATEAU;
    fcurve_handles_recalc(c);

    c = action_ensure_curve(act, "", CH_ROT_Y, "");
    static const int interps[6] = { INTERP_BACK, INTERP_BOUNCE, INTERP_ELASTIC, INTERP_SINE, INTERP_EXPO, INTERP_CIRC };
    static const int easings[6] = { EASE_AUTO, EASE_IN, EASE_OUT, EASE_IN_OUT, EASE_AUTO, EASE_OUT };
    for (int i = 0; i < 7; i++) {
        int k = fcurve_insert(c, 1.0f + 5.0f * (float)i, (i & 1) ? 1.0f : -0.5f + 0.1f * (float)i);
        if (i < 6 && k >= 0) {
            c->keys[k].interp = (uint8_t)interps[i];
            c->keys[k].easing = (uint8_t)easings[i];
        }
    }
    fcurve_handles_recalc(c);

    c = action_ensure_curve(act, "", CH_ROT_Z, "");
    static const int interps2[3] = { INTERP_QUAD, INTERP_CUBIC, INTERP_QUINT };
    for (int i = 0; i < 4; i++) {
        int k = fcurve_insert(c, 2.0f + 9.0f * (float)i, 0.4f * (float)(i * i) - 0.3f);
        if (i < 3 && k >= 0) {
            c->keys[k].interp = (uint8_t)interps2[i];
            c->keys[k].easing = (uint8_t)(i == 1 ? EASE_IN_OUT : EASE_AUTO);
        }
    }
    fcurve_handles_recalc(c);

    static const int extrap[3] = { EXTRAP_CYCLE, EXTRAP_CYCLE_OFFSET, EXTRAP_PINGPONG };
    for (int i = 0; i < 3; i++) {
        c = action_ensure_curve(act, "", CH_SCALE_X + i, "");
        fcurve_insert(c, 8, 1.0f);
        fcurve_insert(c, 12, 1.6f + 0.2f * (float)i);
        fcurve_insert(c, 17, 0.7f);
        fcurve_insert(c, 20, 1.3f);
        c->pre = c->post = (uint8_t)extrap[i];
        fcurve_handles_recalc(c);
    }
    c = action_find_curve(act, "", CH_SCALE_Z, "");
    if (c) {
        c->noise_strength = 0.25f;
        c->noise_scale = 3.0f;
        c->noise_phase = 0.5f;
    }
    action_touch(act);
    s->frame_start = 1;
    s->frame_end = 34;
    return true;
}

// An empty and an armature of two bones for the NLA and the layers.
static bool am_two_objects(Scene* s, int* emp, int* arm) {
    scene_init_empty(s);
    *emp = scene_add_empty(s, v3(0, 0, 0));
    *arm = scene_add_armature(s, v3(2, 0, 0));
    Armature* a = *arm >= 0 ? object_armature(s, &s->objects[*arm]) : NULL;
    if (*emp < 0 || !a) return false;
    while (a->bone_count < 2) {
        int b = armature_add_bone(a, "Segundo", v3(0, 0, 1), v3(0, 0.3f, 2));
        if (b < 0) return false;
        armature_set_bone_parent(a, b, 0, true);
    }
    armature_update(a);
    return true;
}

static void am_key_two(Scene* s, int emp, int arm, int f0, int f1, int step, float gain, int layer) {
    Armature* a = object_armature(s, &s->objects[arm]);
    for (int f = f0; f <= f1; f += step) {
        float t = gain * (float)(f - f0) / (float)(f1 - f0);
        s->objects[emp].loc = v3(2.0f * t, 0.5f * t * t, -t);
        s->objects[emp].rot = v3(0.3f * t, -0.2f * t, 0.5f * t);
        s->objects[emp].scale = v3(1.0f + t, 1.0f, 1.0f - 0.4f * t);
        anim_key_object(s, emp, (float)f, KEY_ALL, layer, 0);
        for (int b = 0; b < 2; b++) {
            a->bones[b].loc = v3(0.1f * t * (float)(b + 1), 0.2f * t, 0);
            quat_from_axis_angle(b ? v3(1, 0, 0) : v3(0, 0, 1), 0.8f * t, a->bones[b].quat);
            a->bones[b].scale = v3(1.0f + 0.5f * t, 1.0f, 1.0f);
            anim_key_bone(s, arm, b, (float)f, KEY_ALL, layer, 0);
        }
    }
}

// NLA: two tracks per object (a Replace strip that repeats scaled and reversed further on, a Combine strip with blend
// in / out and a keyed influence) and an action on the base layer over the stack.
static bool am_build_nla(Scene* s) {
    int emp, arm;
    if (!am_two_objects(s, &emp, &arm)) return false;
    am_key_two(s, emp, arm, 1, 21, 10, 1.0f, 0);
    int te = nla_push_down(s, emp, 0), ta = nla_push_down(s, arm, 0);
    if (te < 0 || ta < 0) return false;
    am_key_two(s, emp, arm, 5, 15, 5, -0.6f, 0);
    int te2 = nla_push_down(s, emp, 0), ta2 = nla_push_down(s, arm, 0);
    if (te2 < 0 || ta2 < 0) return false;
    int tracks[2] = { te, ta }, tracks2[2] = { te2, ta2 };
    for (int i = 0; i < 2; i++) {
        NlaTrack* t = nla_track(s, tracks[i]);
        int again = nla_strip_add(s, tracks[i], t->strips[0].action, 30.0f);
        if (again < 0) return false;
        nla_strip_set_scale(s, tracks[i], again, 0.5f);
        nla_strip_set_repeat(s, tracks[i], again, 2.0f);
        t = nla_track(s, tracks[i]);
        t->strips[again].reversed = true;
        t->strips[again].extend = NLA_EXTEND_HOLD_FORWARD;
        NlaTrack* t2 = nla_track(s, tracks2[i]);
        NlaStrip* st = &t2->strips[0];
        st->blend = i ? NLA_BLEND_COMBINE : NLA_BLEND_ADD;
        st->extend = NLA_EXTEND_NOTHING;
        if (i) {
            st->blend_in = 3.0f;
            st->blend_out = 4.0f;
        } else {
            st->use_influence = true;
            fcurve_insert(&st->influence_curve, 5, 0.2f);
            fcurve_insert(&st->influence_curve, 15, 1.0f);
            fcurve_handles_recalc(&st->influence_curve);
        }
    }
    // the action on the base layer over the stack: location only
    Armature* a = object_armature(s, &s->objects[arm]);
    for (int f = 8; f <= 44; f += 18) {
        anim_evaluate_scene(s, (float)f);
        s->objects[emp].loc = v3(0.1f * (float)f, 1.0f, 0.0f);
        anim_key_object(s, emp, (float)f, KEY_LOC, 0, 0);
        a->bones[1].loc = v3(0.0f, 0.02f * (float)f, 0.1f);
        anim_key_bone(s, arm, 1, (float)f, KEY_LOC, 0, 0);
    }
    s->frame_start = 1;
    s->frame_end = 55;
    return true;
}

// Animation layers: the base, an additive one with quaternion rotations, an override with a keyed weight and a muted one.
static bool am_build_layers(Scene* s) {
    int emp, arm;
    if (!am_two_objects(s, &emp, &arm)) return false;
    am_key_two(s, emp, arm, 1, 21, 10, 1.0f, 0);
    int add = anim_layer_add(s, "Aditiva", LAYER_ADDITIVE);
    int ovr = anim_layer_add(s, "Override", LAYER_OVERRIDE);
    int mut = anim_layer_add(s, "Muda", LAYER_OVERRIDE_REST);
    if (add < 0 || ovr < 0 || mut < 0) return false;
    s->layers[add].rot_mode = LAYER_ROT_QUATERNION;
    s->layers[add].weight = 0.8f;
    Armature* a = object_armature(s, &s->objects[arm]);
    for (int f = 4; f <= 16; f += 12) {
        anim_evaluate_scene(s, (float)f);
        s->objects[emp].loc.z += 0.5f + 0.05f * (float)f;
        s->objects[emp].scale.y *= 1.5f;
        anim_key_object(s, emp, (float)f, KEY_LOC | KEY_SCALE, add, 0);
        float turn[4], q[4];
        quat_from_axis_angle(v3(0, 1, 0), 0.3f + 0.02f * (float)f, turn);
        quat_mul(a->bones[1].quat, turn, q);
        memcpy(a->bones[1].quat, q, sizeof q);
        anim_key_bone(s, arm, 1, (float)f, KEY_ROT, add, 0);
    }
    s->layers[ovr].weight = 0.6f;
    for (int f = 8; f <= 14; f += 6) {
        anim_evaluate_scene(s, (float)f);
        s->objects[emp].loc.x = 3.0f;
        anim_key_object(s, emp, (float)f, KEY_LOC, ovr, 0);
        a->bones[0].loc = v3(0.5f, 0.5f, 0.5f);
        anim_key_bone(s, arm, 0, (float)f, KEY_LOC, ovr, 0);
    }
    s->layers[ovr].weight = 0.2f;
    anim_layer_key_weight(s, ovr, 6.0f);
    s->layers[ovr].weight = 0.9f;
    anim_layer_key_weight(s, ovr, 18.0f);
    for (int f = 2; f <= 20; f += 18) {
        anim_evaluate_scene(s, (float)f);
        s->objects[emp].rot = v3(1.0f, 1.0f, 1.0f);
        anim_key_object(s, emp, (float)f, KEY_ROT, mut, 0);
    }
    s->layers[mut].mute = true;
    s->frame_start = 1;
    s->frame_end = 26;
    return true;
}

static Driver* am_driver(Scene* s, int object, const char* bone, int channel, const char* prop) {
    int d = rig_driver_add(s, object, bone, channel, prop);
    if (d < 0) return NULL;
    if (s->rig.drivers[d].var_count == 0) rig_driver_var_add(s, d, DVAR_SINGLE_PROP);
    return &s->rig.drivers[d];
}

// Drivers: an expression over a keyed property and the frame, a transform channel summed, a bone's channel mapped by
// the driver's curve and the angle between two bones.
static bool am_build_drivers(Scene* s) {
    int ctrl, arm;
    if (!am_two_objects(s, &ctrl, &arm)) return false;
    int driven = scene_add_empty(s, v3(0, 3, 0));
    if (driven < 0) return false;
    for (int f = 1; f <= 21; f += 10) {
        s->objects[ctrl].loc = v3(0.1f * (float)(f - 1), 0, 0);
        s->objects[ctrl].rot = v3(0, 0, 0.05f * (float)(f - 1));
        anim_key_object(s, ctrl, (float)f, KEY_LOC | KEY_ROT, 0, 0);
    }
    Armature* a = object_armature(s, &s->objects[arm]);
    for (int f = 1; f <= 21; f += 20) {
        quat_from_axis_angle(v3(1, 0, 0), 0.04f * (float)(f - 1), a->bones[0].quat);
        anim_key_bone(s, arm, 0, (float)f, KEY_ROT, 0, 0);
    }
    int p = rig_prop_add(s, ctrl, "", "altura", PROP_FLOAT);
    if (p < 0) return false;
    s->rig.props[p].value = 0.5f;
    anim_key_prop(s, ctrl, "", "altura", 0.5f, 1.0f, 0);
    anim_key_prop(s, ctrl, "", "altura", 1.5f, 21.0f, 0);

    Driver* dr = am_driver(s, driven, "", CH_LOC_Z, "");
    if (!dr) return false;
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "var * 2 + sin(frame / 10)");
    dr->vars[0].type = DVAR_SINGLE_PROP;
    dr->vars[0].t[0].object = ctrl;
    dr->vars[0].t[0].channel = CH_PROP;
    snprintf(dr->vars[0].t[0].prop, sizeof dr->vars[0].t[0].prop, "altura");

    dr = am_driver(s, driven, "", CH_ROT_Z, "");
    if (!dr) return false;
    dr->type = DRIVER_SUM;
    dr->vars[0].type = DVAR_TRANSFORM;
    dr->vars[0].t[0].object = ctrl;
    dr->vars[0].t[0].transform = DT_LOC_X;
    dr->vars[0].t[0].space = DSPACE_WORLD;

    dr = am_driver(s, arm, a->bones[1].name, CH_LOC_Y, "");
    if (!dr) return false;
    dr->type = DRIVER_AVERAGE;
    dr->vars[0].type = DVAR_TRANSFORM;
    dr->vars[0].t[0].object = ctrl;
    dr->vars[0].t[0].transform = DT_LOC_X;
    dr->vars[0].t[0].space = DSPACE_WORLD;
    dr->use_curve = true;
    fcurve_insert(&dr->curve, 0.0f, 0.0f);
    fcurve_insert(&dr->curve, 1.0f, 0.4f);
    fcurve_insert(&dr->curve, 2.0f, 0.1f);
    fcurve_handles_recalc(&dr->curve);

    dr = am_driver(s, driven, "", CH_SCALE_X, "");
    if (!dr) return false;
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "1 + var");
    dr->vars[0].type = DVAR_ROT_DIFF;
    dr->vars[0].t[0].object = arm;
    snprintf(dr->vars[0].t[0].bone, sizeof dr->vars[0].t[0].bone, "%s", a->bones[0].name);
    dr->vars[0].t[1].object = arm;
    snprintf(dr->vars[0].t[1].bone, sizeof dr->vars[0].t[1].bone, "%s", a->bones[1].name);
    rig_touch(s);
    s->frame_start = 1;
    s->frame_end = 24;
    return true;
}

// A chain of three bones at x with a target and a pole; returns the tip bone.
static int am_ik_chain(Armature* a, const char* prefix, float x) {
    char name[TL_BONE_NAME_LEN];
    int prev = -1;
    static const float ys[4] = { 0.0f, -0.08f, 0.05f, 0.0f };
    for (int i = 0; i < 3; i++) {
        snprintf(name, sizeof name, "%s%d", prefix, i);
        int b = armature_add_bone(a, name, v3(x, ys[i], (float)i), v3(x, ys[i + 1], (float)i + 1.0f));
        if (b < 0) return -1;
        if (prev >= 0) armature_set_bone_parent(a, b, prev, true);
        prev = b;
    }
    snprintf(name, sizeof name, "%s_alvo", prefix);
    armature_add_bone(a, name, v3(x, -1.0f, 2.5f), v3(x, -1.0f, 2.8f));
    snprintf(name, sizeof name, "%s_polo", prefix);
    armature_add_bone(a, name, v3(x, -2.0f, 1.5f), v3(x, -2.0f, 1.8f));
    return prev;
}

// The IK constraint with both solvers: Standard with a pole, FABRIK with a pole, Standard with limits, stiffness,
// stretch and a rotation goal. The targets and poles are keyed.
static bool am_build_ik(Scene* s) {
    scene_init_empty(s);
    int arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = arm >= 0 ? object_armature(s, &s->objects[arm]) : NULL;
    if (!a) return false;
    static const char* prefix[3] = { "padrao", "fabrik", "limites" };
    for (int i = 0; i < 3; i++) {
        int tip = am_ik_chain(a, prefix[i], 2.0f + 2.0f * (float)i);
        if (tip < 0) return false;
        int ci = bone_constraint_add(&a->bones[tip], CON_IK);
        if (ci < 0) return false;
        BoneConstraint* c = &a->bones[tip].cons[ci];
        snprintf(c->target, sizeof c->target, "%s_alvo", prefix[i]);
        snprintf(c->pole, sizeof c->pole, "%s_polo", prefix[i]);
        c->pole_angle = 0.3f * (float)(i + 1);
        c->chain = 3;
        c->use_tail = true;
        c->ik_solver = (uint8_t)(i == 1 ? IK_SOLVER_FABRIK : IK_SOLVER_STANDARD);
        c->iterations = i == 1 ? 32 : 500;
        if (i == 2) {
            c->pole[0] = 0;
            c->stretch = true;
            c->ik_use_rotation = true;
            c->ik_orient_weight = 0.5f;
            Bone* mid = &a->bones[a->bones[tip].parent];
            mid->ik_limit = 1;
            mid->ik_min[0] = -0.2f;
            mid->ik_max[0] = 1.2f;
            mid->ik_lock = 4;
            mid->ik_stiffness[0] = 0.3f;
            mid->ik_stretch = 0.3f;
            a->bones[tip].ik_stiffness[1] = 0.5f;
        }
    }
    armature_update(a);
    uint32_t st = 5005u;
    for (int f = 1; f <= 25; f += 12)
        for (int b = 0; b < a->bone_count; b++) {
            if (!strstr(a->bones[b].name, "_alvo") && !strstr(a->bones[b].name, "_polo")) continue;
            float amp = f == 1 ? 0.0f : 0.7f;
            a->bones[b].loc = v3(amp * am_rand(&st), amp * am_rand(&st), amp * am_rand(&st));
            vec3 axis = v3(am_rand(&st), am_rand(&st), am_rand(&st));
            if (v3_len(axis) < 1e-3f) axis = v3(0, 0, 1);
            quat_from_axis_angle(v3_norm(axis), amp * am_rand(&st), a->bones[b].quat);
            anim_key_bone(s, arm, b, (float)f, KEY_LOC | KEY_ROT, 0, 0);
        }
    s->frame_start = 1;
    s->frame_end = 25;
    return true;
}

// A rig generated by Blender's own Rigify (tests/data/blend/rigify, written by tools/rigify_ref.py), imported and keyed
// on its FK and IK controls and on the torso; its IK/FK switches go to the other mode in the middle.
static bool am_build_rigify(Scene* s) {
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/blend/rigify/rigify_v501.blend", TLENDER_SOURCE_DIR);
    scene_init_empty(s);
    BlendImport imp;
    if (!bi_import(s, path, false, &imp)) return false;
    blend_import_free(&imp);
    int rig = bi_find_object(s, "rig");
    Armature* a = rig >= 0 ? object_armature(s, &s->objects[rig]) : NULL;
    if (!a) return false;
    static const int frames[3] = { 1, 5, 10 };
    static const char* const body[] = { "torso", "chest", "hips", "head", "neck" };
    for (int k = 0; k < 3; k++) {
        uint32_t st = 7007u + (uint32_t)k;
        float amp = k ? 0.4f : 0.0f;
        for (int b = 0; b < a->bone_count; b++) {
            Bone* bn = &a->bones[b];
            if (strncmp(bn->name, "MCH", 3) == 0 || strncmp(bn->name, "ORG", 3) == 0 || strncmp(bn->name, "DEF", 3) == 0) continue;
            bool fk = strstr(bn->name, "_fk") != NULL, ik = strstr(bn->name, "_ik") != NULL, center = false;
            for (int i = 0; i < 5; i++) center = center || strcmp(bn->name, body[i]) == 0;
            if (!fk && !ik && !center) continue;
            vec3 axis = v3(am_rand(&st), am_rand(&st), am_rand(&st));
            if (v3_len(axis) < 1e-3f) axis = v3(1, 0, 0);
            quat_from_axis_angle(v3_norm(axis), amp * am_rand(&st), bn->quat);
            int ch = KEY_ROT;
            if (ik || center) {
                bn->loc = v3(0.1f * amp * am_rand(&st), 0.1f * amp * am_rand(&st), 0.1f * amp * am_rand(&st));
                ch |= KEY_LOC;
            }
            anim_key_bone(s, rig, b, (float)frames[k], ch, 0, 0);
        }
        am_key_props(s, rig, (float)frames[k], k == 1);
    }
    s->frame_start = 1;
    s->frame_end = 10;
    return true;
}

typedef struct AmScene {
    const char* name;
    bool (*build)(Scene* s);   // NULL: a file that is not made here (an old version's project)
    int f0, f1;
    bool same_bytes;           // saved untouched, the file is byte for byte the same (false for an old version's)
} AmScene;

static const AmScene AM_SCENES[] = {
    { "humano", am_build_human, 1, 20, true },
    { "quadrupede", am_build_quadruped, 1, 20, true },
    { "cauda", am_build_tail, 1, 20, true },
    { "curvas", am_build_curves, -2, 34, true },
    { "nla", am_build_nla, 1, 55, true },
    { "camadas", am_build_layers, 1, 26, true },
    { "drivers", am_build_drivers, 1, 24, true },
    { "ik", am_build_ik, 1, 25, true },
    { "rigify", am_build_rigify, 1, 10, true },
    // Projects of older versions of the format, written by Tlender's own tests of the time (builds of 21/10 and
    // 29/10/2026): the animated demo character with its AnimGraph (.tlend v11), the human auto-rig and the rig
    // primitives (v87). They are opened as they are; saving them again brings them to the current version.
    { "antigo_v11_anim_demo", NULL, 60, 110, false },
    { "antigo_v87_autorig", NULL, 1, 3, false },
    { "antigo_v87_rig", NULL, 1, 3, false },
};
#define AM_SCENE_COUNT ((int)(sizeof AM_SCENES / sizeof AM_SCENES[0]))

// --- What is compared ----------------------------------------------------------------------------------------------------

typedef struct AmSlot {
    char kind;      // 'o' an object's world matrix (16), 'b' a bone's pose matrix (12), 'c' a curve's value (1)
    int a, b;       // object, bone / action, curve
    char name[240];
} AmSlot;

typedef struct AmLayout {
    AmSlot* slots;
    int count, cap, values;
} AmLayout;

static int am_slot_values(char kind) { return kind == 'o' ? 16 : kind == 'b' ? 12 : 1; }

static bool am_layout_add(AmLayout* l, char kind, int a, int b, const char* name) {
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        AmSlot* n = realloc(l->slots, (size_t)cap * sizeof *n);
        if (!n) return false;
        l->slots = n;
        l->cap = cap;
    }
    AmSlot* sl = &l->slots[l->count++];
    sl->kind = kind;
    sl->a = a;
    sl->b = b;
    snprintf(sl->name, sizeof sl->name, "%s", name);
    l->values += am_slot_values(kind);
    return true;
}

static bool am_layout(Scene* s, AmLayout* l) {
    memset(l, 0, sizeof *l);
    bool ok = true;
    for (int i = 0; ok && i < s->object_count; i++) {
        ok = am_layout_add(l, 'o', i, 0, s->objects[i].name);
        const Armature* a = object_armature(s, &s->objects[i]);
        for (int b = 0; ok && a && b < a->bone_count; b++) ok = am_layout_add(l, 'b', i, b, a->bones[b].name);
    }
    for (int i = 0; ok && i < s->action_cap; i++) {
        const Action* act = scene_action_c(s, i);
        for (int c = 0; ok && act && c < act->curve_count; c++) {
            char name[240];
            snprintf(name, sizeof name, "%s|%s|%d|%s", act->name, act->curves[c].bone, act->curves[c].channel, act->curves[c].prop);
            ok = am_layout_add(l, 'c', i, c, name);
        }
    }
    return ok;
}

static void am_sample(Scene* s, const AmLayout* l, int frame, float* out) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    int n = 0;
    for (int i = 0; i < l->count; i++) {
        const AmSlot* sl = &l->slots[i];
        if (sl->kind == 'o') {
            mat4 m = object_matrix(&s->objects[sl->a]);
            for (int k = 0; k < 16; k++) out[n++] = m.m[k];
        } else if (sl->kind == 'b') {
            const Armature* a = object_armature(s, &s->objects[sl->a]);
            for (int k = 0; k < 16; k++)
                if (k % 4 != 3) out[n++] = a->bones[sl->b].pose.m[k];
        } else {
            const Action* act = scene_action_c(s, sl->a);
            out[n++] = fcurve_eval(&act->curves[sl->b], (float)frame);
        }
    }
}

static bool am_ref_write(Scene* s, const AmScene* sc, const char* path) {
    AmLayout l;
    if (!am_layout(s, &l)) return false;
    float* v = malloc((size_t)(l.values ? l.values : 1) * sizeof *v);
    FILE* f = v ? fopen(path, "wb") : NULL;
    if (!f) {
        free(v);
        free(l.slots);
        return false;
    }
    fprintf(f, "amref 1 %s %d %d %d %d\n", sc->name, sc->f0, sc->f1, l.count, l.values);
    for (int i = 0; i < l.count; i++) fprintf(f, "s %c %d %d %s\n", l.slots[i].kind, l.slots[i].a, l.slots[i].b, l.slots[i].name);
    for (int fr = sc->f0; fr <= sc->f1; fr++) {
        am_sample(s, &l, fr, v);
        fprintf(f, "q %d\n", fr);
        for (int k = 0; k < l.values; k++) fprintf(f, "%.9g%c", v[k], (k % 12 == 11 || k == l.values - 1) ? '\n' : ' ');
    }
    bool ok = fclose(f) == 0;
    free(v);
    free(l.slots);
    return ok;
}

typedef struct AmCompare {
    int frames, values;
    float worst;
    char worst_at[320];
    char error[320]; // why the comparison could not be made ("" when it was)
} AmCompare;

// Evaluates the scene on every frame of the reference and compares every value.
static bool am_ref_compare(Scene* s, const char* path, AmCompare* c) {
    memset(c, 0, sizeof *c);
    AmLayout l;
    FILE* f = fopen(path, "rb");
    if (!f) {
        snprintf(c->error, sizeof c->error, "sem a referência %s", path);
        return false;
    }
    if (!am_layout(s, &l)) {
        fclose(f);
        snprintf(c->error, sizeof c->error, "sem memória");
        return false;
    }
    char name[64], line[512];
    int f0, f1, slots, values;
    bool ok = fgets(line, sizeof line, f) && sscanf(line, "amref 1 %63s %d %d %d %d", name, &f0, &f1, &slots, &values) == 5;
    if (ok && (slots != l.count || values != l.values)) {
        snprintf(c->error, sizeof c->error, "a cena mudou de forma: %d itens e %d valores, a referência tem %d e %d", l.count, l.values, slots, values);
        ok = false;
    }
    for (int i = 0; ok && i < slots; i++) {
        char kind;
        int a, b, at = 0;
        if (!fgets(line, sizeof line, f) || sscanf(line, "s %c %d %d %n", &kind, &a, &b, &at) < 3) {
            snprintf(c->error, sizeof c->error, "referência cortada no item %d", i);
            ok = false;
            break;
        }
        line[strcspn(line, "\r\n")] = 0;
        const AmSlot* sl = &l.slots[i];
        if (kind != sl->kind || a != sl->a || b != sl->b || strcmp(line + at, sl->name) != 0) {
            snprintf(c->error, sizeof c->error, "item %d mudou: era '%c %d %d %s', agora '%c %d %d %s'", i, kind, a, b, line + at, sl->kind, sl->a,
                     sl->b, sl->name);
            ok = false;
        }
    }
    float* v = ok ? malloc((size_t)(l.values ? l.values : 1) * sizeof *v) : NULL;
    for (int fr = f0; ok && v && fr <= f1; fr++) {
        int got = 0;
        if (fscanf(f, " q %d", &got) != 1 || got != fr) {
            snprintf(c->error, sizeof c->error, "referência cortada no quadro %d", fr);
            ok = false;
            break;
        }
        am_sample(s, &l, fr, v);
        c->frames++;
        int n = 0;
        for (int i = 0; ok && i < l.count; i++) {
            int count = am_slot_values(l.slots[i].kind);
            for (int k = 0; k < count; k++, n++) {
                float want;
                if (fscanf(f, "%f", &want) != 1) {
                    snprintf(c->error, sizeof c->error, "referência cortada no quadro %d", fr);
                    ok = false;
                    break;
                }
                float d = fabsf(v[n] - want);
                if (!(d <= c->worst)) { // a NaN counts as the worst
                    c->worst = d == d ? d : 1e30f;
                    snprintf(c->worst_at, sizeof c->worst_at, "quadro %d, %s %s [%d]: %.9g x %.9g", fr,
                             l.slots[i].kind == 'o' ? "objeto" : l.slots[i].kind == 'b' ? "osso" : "curva", l.slots[i].name, k, v[n], want);
                }
                c->values++;
            }
        }
    }
    free(v);
    free(l.slots);
    fclose(f);
    return ok && c->frames > 0;
}

static bool am_files_equal(const char* a, const char* b, long* size_a, long* size_b, long* first_diff) {
    FILE* fa = fopen(a, "rb");
    FILE* fb = fopen(b, "rb");
    bool same = fa && fb;
    long at = 0;
    *size_a = *size_b = 0;
    *first_diff = -1;
    while (same) {
        int ca = fgetc(fa), cb = fgetc(fb);
        if (ca != cb) {
            same = false;
            *first_diff = at;
        }
        if (ca == EOF || cb == EOF) break;
        at++;
    }
    if (fa) {
        fseek(fa, 0, SEEK_END);
        *size_a = ftell(fa);
        fclose(fa);
    }
    if (fb) {
        fseek(fb, 0, SEEK_END);
        *size_b = ftell(fb);
        fclose(fb);
    }
    return same;
}

// --- The list of shortcuts, operators and menus of animation ------------------------------------------------------------

static bool am_km_is_animation(KmAction a) {
    KmContext c = keymap_action_context(a);
    if (c == KMC_POSE || c == KMC_TIMELINE || c == KMC_ANIM_EDITOR || c == KMC_ANIMGRAPH || c == KMC_ARMATURE || c == KMC_PICKER) return true;
    static const char* words[] = { "KEY", "FRAME", "PLAY", "ANIM", "POSE", "BONE", "NLA", "GRAPH", "DOPE", "TIMELINE", "MARKER", "ACTION",
                                   "IK", "RIG", "ARMATURE", "PARENT" };
    const char* id = keymap_action_id(a);
    for (int i = 0; i < (int)(sizeof words / sizeof words[0]); i++)
        if (strstr(id, words[i])) return true;
    return false;
}

static bool am_op_is_animation(const char* id) {
    static const char* prefix[] = { "anim.", "pose.", "armature.", "nla.", "action.", "graph.", "rig." };
    for (int i = 0; i < (int)(sizeof prefix / sizeof prefix[0]); i++)
        if (strncmp(id, prefix[i], strlen(prefix[i])) == 0) return true;
    return false;
}

// The panels and sections of the animation interface, read from its source: the titles given to ui_panel_begin and
// to igSeparatorText in the files that draw the rig, the bones, the animation editors, the NLA, the auto-rig and the
// pose library. (What the running program draws is listed by the in-app test, TLENDER_SMOKE=amregress.)
static const char* const AM_UI_SOURCES[] = { "ui_rig.c",          "ui_rig_props.c", "ui_anim.c",    "ui_anim_timeline.c", "ui_nla.c",
                                             "ui_autorig.c",      "ui_bone_relations.c", "ui_poselib.c", "ui_bbone.c",     "ui_bonesim.c",
                                             "ui_rigpanel.c",     "ui_mirror.c",    "ui_pick.c",    "ui_face.c",          "ui_channel_box.c" };

static void am_ui_dump_sections(FILE* f) {
    static const char* const calls[2] = { "igSeparatorText(", "ui_panel_begin(" };
    for (int i = 0; i < (int)(sizeof AM_UI_SOURCES / sizeof AM_UI_SOURCES[0]); i++) {
        char path[600];
        snprintf(path, sizeof path, "%s/src/%s", TLENDER_SOURCE_DIR, AM_UI_SOURCES[i]);
        FILE* src = fopen(path, "rb");
        if (!src) continue; // a file that is gone shows as its sections missing
        fseek(src, 0, SEEK_END);
        long size = ftell(src);
        fseek(src, 0, SEEK_SET);
        char* text = size > 0 ? malloc((size_t)size + 1) : NULL;
        if (text && fread(text, 1, (size_t)size, src) == (size_t)size) {
            text[size] = 0;
            for (int c = 0; c < 2; c++)
                for (const char* at = strstr(text, calls[c]); at; at = strstr(at + 1, calls[c])) {
                    const char* end = strchr(at, '\n');
                    const char* tr = strstr(at, "TR(\"");
                    if (!tr || (end && tr > end)) continue;
                    tr += 4;
                    char title[160];
                    int n = 0;
                    for (; *tr && *tr != '\n' && n < (int)sizeof title - 1; tr++) {
                        if (*tr == '"' && tr[-1] != '\\') break;
                        title[n++] = *tr;
                    }
                    title[n] = 0;
                    if (n) fprintf(f, "secao %s | %s\n", AM_UI_SOURCES[i], title);
                }
        }
        free(text);
        fclose(src);
    }
}

// One line per shortcut (id, context, default keys, name in Portuguese) and per operator of the registry.
static void am_ui_dump(FILE* f) {
    am_ui_dump_sections(f);
    Keymap km;
    keymap_default(&km);
    i18n_set_language(LANG_PT_BR);
    for (int a = 0; a < KM_ACTION_COUNT; a++) {
        if (!am_km_is_animation((KmAction)a)) continue;
        char k0[64], k1[64];
        keymap_format_chord(km.chord[a][0], k0, sizeof k0);
        keymap_format_chord(km.chord[a][1], k1, sizeof k1);
        fprintf(f, "atalho %s | %d | %s | %s | %s\n", keymap_action_id((KmAction)a), (int)keymap_action_context((KmAction)a), k0, k1,
                keymap_action_label((KmAction)a));
    }
    for (int i = 0; i < op_count(); i++) {
        const OpDef* d = op_at(i);
        if (d->action >= 0 || !am_op_is_animation(d->id)) continue;
        fprintf(f, "operador %s | %d | %s\n", d->id, d->arg_count, d->label ? d->label : "");
    }
}

// Every line of the recorded list must still be in the current one (new lines are fine: the new tools only add).
static int am_ui_missing(const char* ref_path, const char* now_path, int* total) {
    FILE* r = fopen(ref_path, "rb");
    FILE* n = fopen(now_path, "rb");
    int missing = r && n ? 0 : -1;
    *total = 0;
    char line[512], other[512];
    while (missing >= 0 && fgets(line, sizeof line, r)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        (*total)++;
        bool found = false;
        rewind(n);
        while (!found && fgets(other, sizeof other, n)) {
            other[strcspn(other, "\r\n")] = 0;
            found = strcmp(line, other) == 0;
        }
        if (!found) {
            missing++;
            printf("    sumiu ou mudou: %s\n", line);
        }
    }
    if (r) fclose(r);
    if (n) fclose(n);
    return missing;
}

// --- Recording and comparing ----------------------------------------------------------------------------------------------

static bool am_file_exists(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

// Builds the scenes that have no reference yet, saves them (until saving the loaded file gives the same bytes) and
// records what the saved file evaluates to.
static void test_am_regress_record(void) {
    printf("AM33: gravar as referências que faltam em tests/data/am\n");
    static Scene s, t;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    for (int i = 0; i < AM_SCENE_COUNT; i++) {
        const AmScene* sc = &AM_SCENES[i];
        char file[600], ref[600], tmp[64];
        am_path(file, sizeof file, sc->name, ".tlend");
        am_path(ref, sizeof ref, sc->name, ".ref.txt");
        if (am_file_exists(ref)) {
            printf("  %s: já tem referência, fica como está\n", sc->name);
            continue;
        }
        if (!sc->build) { // an old version's project: the file is what it is, only its reference is recorded
            bool opened = scene_load_file(&t, &v, file, err, sizeof err);
            CHECK(opened, "%s: abrir %s (%s)", sc->name, file, err);
            if (opened) {
                CHECK(am_ref_write(&t, sc, ref), "%s: gravar a referência", sc->name);
                printf("  %s: gravada (%d objetos)\n", sc->name, t.object_count);
                scene_clear(&t);
            }
            continue;
        }
        bool ok = sc->build(&s);
        CHECK(ok, "%s: montar a cena", sc->name);
        snprintf(tmp, sizeof tmp, "am_gravar_%s.tlend", sc->name);
        ok = ok && scene_save_file(&s, &v, tmp, err, sizeof err);
        scene_clear(&s);
        // the file kept is one that saving again does not change
        bool fixed = false;
        for (int round = 0; ok && !fixed && round < 4; round++) {
            long sa, sb, at;
            ok = scene_load_file(&t, &v, tmp, err, sizeof err) && scene_save_file(&t, &v, file, err, sizeof err);
            if (ok) scene_clear(&t);
            fixed = ok && am_files_equal(tmp, file, &sa, &sb, &at);
            if (ok && !fixed) ok = scene_load_file(&t, &v, file, err, sizeof err) && scene_save_file(&t, &v, tmp, err, sizeof err);
            if (ok && !fixed) scene_clear(&t);
        }
        CHECK(ok && fixed, "%s: salvar até o arquivo não mudar mais (%s)", sc->name, err);
        ok = ok && fixed && scene_load_file(&t, &v, file, err, sizeof err);
        if (ok) {
            bool wrote = am_ref_write(&t, sc, ref);
            CHECK(wrote, "%s: gravar a referência", sc->name);
            printf("  %s: gravada (%d objetos)\n", sc->name, t.object_count);
            scene_clear(&t);
        }
        remove(tmp);
    }
    char ui[600];
    am_path(ui, sizeof ui, "ui_animacao", ".ref.txt");
    if (!am_file_exists(ui)) {
        FILE* f = fopen(ui, "wb");
        CHECK(f != NULL, "gravar a lista de atalhos e operadores");
        if (f) {
            am_ui_dump(f);
            fclose(f);
        }
    }
}

// Compares one scene with its reference: opened, saved untouched (the same bytes), and opened again from that copy.
static void am_regress_scene(const AmScene* sc, bool rewrite_file) {
    static Scene s;
    View3D v;
    view3d_init(&v);
    char err[256] = "", file[600], ref[600], tmp[64];
    am_path(file, sizeof file, sc->name, ".tlend");
    am_path(ref, sizeof ref, sc->name, ".ref.txt");
    snprintf(tmp, sizeof tmp, "am_regress_%s.tlend", sc->name);
    bool ok = scene_load_file(&s, &v, file, err, sizeof err);
    CHECK(ok, "%s: abrir %s (%s)", sc->name, file, err);
    if (!ok) return;
    int maps = 0;
    for (int i = 0; i < s.armature_cap; i++) maps += s.armatures[i].used && s.armatures[i].charmap != NULL;
    CHECK(maps == 0, "%s: nada da pose e movimento é carregado (%d definições de personagem)", sc->name, maps);
    AmCompare c;
    bool compared = am_ref_compare(&s, ref, &c);
    CHECK(compared, "%s: comparar com a referência (%s)", sc->name, c.error);
    CHECK(compared && c.worst <= AM_TOL, "%s: %d quadros, %d valores, maior diferença %.3g (%s)", sc->name, c.frames, c.values, c.worst, c.worst_at);
    printf("  %-11s %3d quadros %8d valores  maior diferença %.3g\n", sc->name, c.frames, c.values, c.worst);
    bool good = compared && c.worst <= AM_TOL;
    // saved untouched: a fresh copy of the file (opened again, not the scene that was just evaluated)
    scene_clear(&s);
    ok = scene_load_file(&s, &v, file, err, sizeof err) && scene_save_file(&s, &v, tmp, err, sizeof err);
    CHECK(ok, "%s: salvar sem mexer (%s)", sc->name, err);
    scene_clear(&s);
    if (ok && sc->same_bytes && !rewrite_file) {
        long sa, sb, at;
        bool same = am_files_equal(file, tmp, &sa, &sb, &at);
        CHECK(same, "%s: o arquivo salvo sem mexer mudou (%ld bytes x %ld, primeira diferença no byte %ld)", sc->name, sa, sb, at);
    }
    if (ok) {
        ok = scene_load_file(&s, &v, tmp, err, sizeof err);
        CHECK(ok, "%s: abrir a cópia salva (%s)", sc->name, err);
        if (ok) {
            bool again = am_ref_compare(&s, ref, &c);
            CHECK(again && c.worst <= AM_TOL, "%s: a cópia salva e reaberta: maior diferença %.3g (%s %s)", sc->name, c.worst, c.worst_at, c.error);
            good = good && again && c.worst <= AM_TOL;
            if (rewrite_file && sc->same_bytes && good) {
                bool wrote = scene_save_file(&s, &v, file, err, sizeof err);
                CHECK(wrote, "%s: regravar o arquivo (%s)", sc->name, err);
                printf("  %s: arquivo regravado (a referência é a mesma)\n", sc->name);
            }
            scene_clear(&s);
        }
    }
    remove(tmp);
}

static void am_regress_ui(void) {
    char ui[600];
    am_path(ui, sizeof ui, "ui_animacao", ".ref.txt");
    FILE* f = fopen("am_regress_ui.txt", "wb");
    CHECK(f != NULL, "lista de atalhos e operadores: gravar a de agora");
    if (!f) return;
    am_ui_dump(f);
    fclose(f);
    int total = 0, missing = am_ui_missing(ui, "am_regress_ui.txt", &total);
    CHECK(missing == 0 && total > 0, "atalhos e operadores de animação: %d dos %d gravados sumiram ou mudaram", missing, total);
    printf("  atalhos e operadores de animação: %d gravados, %d faltando\n", total, missing < 0 ? -1 : missing);
    remove("am_regress_ui.txt");
}

static void test_am_regress(bool rewrite_files) {
    printf("AM33: regressão da animação convencional (tests/data/am, tolerância %g)\n", (double)AM_TOL);
    CHECK(!posemotion_enabled(), "as ferramentas de pose e movimento estão desligadas");
    for (int i = 0; i < AM_SCENE_COUNT; i++) am_regress_scene(&AM_SCENES[i], rewrite_files);
    am_regress_ui();
    if (rewrite_files) return;
    // the same with the tools switched on but not used: nothing may change
    printf("AM33: de novo com as ferramentas de pose ligadas, sem usar\n");
    posemotion_set_enabled(true);
    for (int i = 0; i < AM_SCENE_COUNT; i++) am_regress_scene(&AM_SCENES[i], false);
    posemotion_set_enabled(false);
}

static void test_am_regress_all(void) { test_am_regress(false); }

// --- AM1: the character definition and its analyzer -------------------------------------------------------------------------
// `tlender_tests am` runs the tests of the items AM1, AM2 and AM3 (and the regression above).

// A humanoid skeleton by a naming convention: the bones of the body in a T pose (or with the arms `arm_down` degrees
// below the horizontal), each with the role it is meant to have. The names come from a table of the convention, so the
// analyzer is asked what a rig of that program would ask; these are skeletons made here with those public names, not
// the programs' own files.
typedef struct AmConv {
    const char* id;          // the convention the analyzer should recognize ("": any)
    const char* center[10];  // root, hips, spine 1..4, chest, neck 1, neck 2, head (NULL: the skeleton has none)
    const char* side[8];     // clavicle, upper arm, forearm, hand, thigh, shin, foot, toe; {S} is the side
    const char* sides[2];    // the left and the right side
    const char* finger;      // {S} side, {F} finger, {N} joint 1..3 (NULL: no fingers)
    const char* fingers[5];  // thumb, index, middle, ring, pinky
} AmConv;

static const AmConv AM_CONVS[] = {
    { "rigify",
      { NULL, "spine", "spine.001", "spine.002", NULL, NULL, "spine.003", "spine.004", "spine.005", "spine.006" },
      { "shoulder.{S}", "upper_arm.{S}", "forearm.{S}", "hand.{S}", "thigh.{S}", "shin.{S}", "foot.{S}", "toe.{S}" },
      { "L", "R" }, "{F}.0{N}.{S}", { "thumb", "f_index", "f_middle", "f_ring", "f_pinky" } },
    { "mixamo",
      { NULL, "mixamorig:Hips", "mixamorig:Spine", "mixamorig:Spine1", NULL, NULL, "mixamorig:Spine2", "mixamorig:Neck", NULL, "mixamorig:Head" },
      { "mixamorig:{S}Shoulder", "mixamorig:{S}Arm", "mixamorig:{S}ForeArm", "mixamorig:{S}Hand", "mixamorig:{S}UpLeg", "mixamorig:{S}Leg",
        "mixamorig:{S}Foot", "mixamorig:{S}ToeBase" },
      { "Left", "Right" }, "mixamorig:{S}Hand{F}{N}", { "Thumb", "Index", "Middle", "Ring", "Pinky" } },
    { "ue",
      { "root", "pelvis", "spine_01", "spine_02", "spine_03", "spine_04", "spine_05", "neck_01", "neck_02", "head" },
      { "clavicle_{S}", "upperarm_{S}", "lowerarm_{S}", "hand_{S}", "thigh_{S}", "calf_{S}", "foot_{S}", "ball_{S}" },
      { "l", "r" }, "{F}_0{N}_{S}", { "thumb", "index", "middle", "ring", "pinky" } },
    { "vroid",
      { NULL, "J_Bip_C_Hips", "J_Bip_C_Spine", "J_Bip_C_Chest", NULL, NULL, "J_Bip_C_UpperChest", "J_Bip_C_Neck", NULL, "J_Bip_C_Head" },
      { "J_Bip_{S}_Shoulder", "J_Bip_{S}_UpperArm", "J_Bip_{S}_LowerArm", "J_Bip_{S}_Hand", "J_Bip_{S}_UpperLeg", "J_Bip_{S}_LowerLeg",
        "J_Bip_{S}_Foot", "J_Bip_{S}_ToeBase" },
      { "L", "R" }, "J_Bip_{S}_{F}{N}", { "Thumb", "Index", "Middle", "Ring", "Little" } },
    { "cc",
      { NULL, "CC_Base_Hip", "CC_Base_Waist", "CC_Base_Spine01", NULL, NULL, "CC_Base_Spine02", "CC_Base_NeckTwist01", "CC_Base_NeckTwist02",
        "CC_Base_Head" },
      { "CC_Base_{S}_Clavicle", "CC_Base_{S}_Upperarm", "CC_Base_{S}_Forearm", "CC_Base_{S}_Hand", "CC_Base_{S}_Thigh", "CC_Base_{S}_Calf",
        "CC_Base_{S}_Foot", "CC_Base_{S}_ToeBase" },
      { "L", "R" }, "CC_Base_{S}_{F}{N}", { "Thumb", "Index", "Mid", "Ring", "Pinky" } },
    { "biped",
      { NULL, "Bip01 Pelvis", "Bip01 Spine", "Bip01 Spine1", NULL, NULL, "Bip01 Spine2", "Bip01 Neck", NULL, "Bip01 Head" },
      { "Bip01 {S} Clavicle", "Bip01 {S} UpperArm", "Bip01 {S} Forearm", "Bip01 {S} Hand", "Bip01 {S} Thigh", "Bip01 {S} Calf", "Bip01 {S} Foot",
        "Bip01 {S} Toe0" },
      { "L", "R" }, NULL, { NULL } },
    { "daz",
      { NULL, "hip", "abdomenLower", "abdomenUpper", "chestLower", NULL, "chestUpper", "neckLower", "neckUpper", "head" },
      { "{S}Collar", "{S}ShldrBend", "{S}ForearmBend", "{S}Hand", "{S}ThighBend", "{S}Shin", "{S}Foot", "{S}Toe" },
      { "l", "r" }, "{S}{F}{N}", { "Thumb", "Index", "Mid", "Ring", "Pinky" } },
    { "smpl",
      { NULL, "Pelvis", "Spine1", "Spine2", NULL, NULL, "Spine3", "Neck", NULL, "Head" },
      { "{S}_Collar", "{S}_Shoulder", "{S}_Elbow", "{S}_Wrist", "{S}_Hip", "{S}_Knee", "{S}_Ankle", "{S}_Foot" },
      { "L", "R" }, NULL, { NULL } },
    { "autorigpro",
      { NULL, "root.x", "spine_01.x", "spine_02.x", NULL, NULL, "spine_03.x", "neck.x", NULL, "head.x" },
      { "shoulder.{S}", "arm_stretch.{S}", "forearm_stretch.{S}", "hand.{S}", "thigh_stretch.{S}", "leg_stretch.{S}", "foot.{S}", "toes_01.{S}" },
      { "l", "r" }, "{F}{N}.{S}", { "thumb", "index", "middle", "ring", "pinky" } },
    { "advskel",
      { NULL, "Root_M", "Spine1_M", "Spine2_M", NULL, NULL, "Chest_M", "Neck_M", NULL, "Head_M" },
      { "Scapula_{S}", "Shoulder_{S}", "Elbow_{S}", "Wrist_{S}", "Hip_{S}", "Knee_{S}", "Ankle_{S}", "Toes_{S}" },
      { "L", "R" }, "{F}Finger{N}_{S}", { "Thumb", "Index", "Middle", "Ring", "Pinky" } },
    // HumanIK's names without Mixamo's prefix (Maya, MotionBuilder, Rokoko...): Mixamo's convention
    { "mixamo",
      { NULL, "Hips", "Spine", "Spine1", NULL, NULL, "Spine2", "Neck", NULL, "Head" },
      { "{S}Shoulder", "{S}Arm", "{S}ForeArm", "{S}Hand", "{S}UpLeg", "{S}Leg", "{S}Foot", "{S}ToeBase" },
      { "Left", "Right" }, "{S}Hand{F}{N}", { "Thumb", "Index", "Middle", "Ring", "Pinky" } },
    { "mpfb",
      { NULL, "root", "spine05", "spine04", NULL, NULL, "spine03", "neck01", "neck02", "head" },
      { "clavicle.{S}", "upperarm01.{S}", "lowerarm01.{S}", "wrist.{S}", "upperleg01.{S}", "lowerleg01.{S}", "foot.{S}", "toe1-1.{S}" },
      { "L", "R" }, "finger{F}-{N}.{S}", { "1", "2", "3", "4", "5" } },
    // no names at all: only the shape of the skeleton
    { "",
      { NULL, "", "", "", NULL, NULL, "", "", NULL, "" },
      { "", "", "", "", "", "", "", "" },
      { "", "" }, "", { "", "", "", "", "" } },
};
#define AM_CONV_COUNT ((int)(sizeof AM_CONVS / sizeof AM_CONVS[0]))

static void am_fill(const char* tpl, const char* side, const char* finger, int n, char* out, size_t cap) {
    size_t k = 0;
    for (const char* p = tpl; *p && k + 1 < cap;) {
        const char* ins = NULL;
        char num[8];
        if (strncmp(p, "{S}", 3) == 0) ins = side;
        else if (strncmp(p, "{F}", 3) == 0) ins = finger;
        else if (strncmp(p, "{N}", 3) == 0) {
            snprintf(num, sizeof num, "%d", n);
            ins = num;
        }
        if (ins) {
            for (; *ins && k + 1 < cap; ins++) out[k++] = *ins;
            p += 3;
        } else out[k++] = *p++;
    }
    out[k] = 0;
}

typedef struct AmSkel {
    int role[512]; // the role each bone was built as (CR_NONE: an extra bone)
} AmSkel;

static int am_skel_bone(Armature* a, AmSkel* sk, const char* name, int role, vec3 head, vec3 tail, int parent) {
    char unique[TL_BONE_NAME_LEN];
    if (name[0]) snprintf(unique, sizeof unique, "%s", name);
    else snprintf(unique, sizeof unique, "osso"); // nameless: armature_add_bone numbers them
    int b = armature_add_bone(a, unique, head, tail);
    if (b < 0 || b >= 512) return -1;
    if (parent >= 0) armature_set_bone_parent(a, b, parent, false);
    sk->role[b] = role;
    return b;
}

// Turns p about the shoulder by `deg` down (the left arm; mirror: the right one).
static vec3 am_arm_point(vec3 p, vec3 shoulder, float deg, float mirror) {
    float r = deg * TL_PI / 180.0f;
    vec3 d = v3_sub(p, shoulder);
    vec3 t = v3(d.x * cosf(r) + d.z * sinf(r), d.y, -d.x * sinf(r) + d.z * cosf(r));
    vec3 q = v3_add(shoulder, t);
    return v3(q.x * mirror, q.y, q.z);
}

static void am_skel_build(Armature* a, AmSkel* sk, const AmConv* cv, float arm_down) {
    armature_init(a);
    memset(sk, 0, sizeof *sk);
    static const int center_role[10] = { CR_ROOT, CR_HIPS, CR_SPINE1, CR_SPINE2, CR_SPINE3, CR_SPINE4, CR_CHEST, CR_NECK1, CR_NECK2, CR_HEAD };
    int prev = -1, hips = -1, chest = -1, spine_n = 0, neck_n = 0, si = 0, ni = 0;
    for (int i = 2; i <= 6; i++) spine_n += cv->center[i] != NULL;
    for (int i = 7; i <= 8; i++) neck_n += cv->center[i] != NULL;
    for (int i = 0; i < 10; i++) {
        if (!cv->center[i]) continue;
        vec3 h, t;
        if (i == 0) h = v3(0, 0, 0), t = v3(0, 0.1f, 0);
        else if (i == 1) h = v3(0, 0, 1.0f), t = v3(0, 0, 1.1f);
        else if (i <= 6) {
            float z0 = 1.1f + 0.3f * (float)si / (float)spine_n, z1 = 1.1f + 0.3f * (float)(si + 1) / (float)spine_n;
            h = v3(0, 0, z0), t = v3(0, 0, z1);
            si++;
        } else if (i <= 8) {
            float z0 = 1.4f + 0.1f * (float)ni / (float)neck_n, z1 = 1.4f + 0.1f * (float)(ni + 1) / (float)neck_n;
            h = v3(0, 0, z0), t = v3(0, 0, z1);
            ni++;
        } else h = v3(0, 0, 1.5f), t = v3(0, 0, 1.7f);
        int b = am_skel_bone(a, sk, cv->center[i], center_role[i], h, t, prev);
        if (i == 1) hips = b;
        if (i >= 2 && i <= 6) chest = b; // the last spine bone is where the arms hang
        prev = b;
    }
    // the spine of one bone is SPINE1, not CHEST
    if (spine_n == 1 && chest >= 0) sk->role[chest] = CR_SPINE1;
    static const int side_role[8] = { CR_CLAVICLE_L, CR_UPPER_ARM_L, CR_FOREARM_L, CR_HAND_L, CR_THIGH_L, CR_SHIN_L, CR_FOOT_L, CR_TOE_L };
    static const int finger_role[5] = { CR_THUMB1_L, CR_INDEX1_L, CR_MIDDLE1_L, CR_RING1_L, CR_PINKY1_L };
    for (int s = 0; s < 2; s++) {
        float mx = s ? -1.0f : 1.0f;
        char name[TL_BONE_NAME_LEN];
        vec3 shoulder = v3(0.15f, 0, 1.38f);
        // the arm: clavicle (not turned), upper arm, forearm, hand, along +X from the shoulder
        vec3 arm[5] = { v3(0.02f, 0, 1.36f), shoulder, v3(0.43f, 0, 1.38f), v3(0.68f, 0, 1.38f), v3(0.76f, 0, 1.38f) };
        int par = chest;
        for (int i = 0; i < 4; i++) {
            am_fill(cv->side[i], cv->sides[s], "", 0, name, sizeof name);
            vec3 h = i == 0 ? v3(arm[0].x * mx, arm[0].y, arm[0].z) : am_arm_point(arm[i], shoulder, arm_down, mx);
            vec3 t = am_arm_point(arm[i + 1], shoulder, i == 0 ? 0.0f : arm_down, mx);
            par = am_skel_bone(a, sk, name, s ? charrole_mirror(side_role[i]) : side_role[i], h, t, par);
        }
        int hand = par;
        for (int f = 0; cv->finger && f < 5; f++) {
            int fp = hand;
            float y = f == 0 ? -0.04f : -0.03f + 0.02f * (float)f; // the thumb in front
            for (int k = 0; k < 3; k++) {
                am_fill(cv->finger, cv->sides[s], cv->fingers[f], k + 1, name, sizeof name);
                float x0 = (f == 0 ? 0.70f : 0.76f) + 0.03f * (float)k;
                vec3 h = am_arm_point(v3(x0, y, 1.38f), shoulder, arm_down, mx), t = am_arm_point(v3(x0 + 0.03f, y, 1.38f), shoulder, arm_down, mx);
                int role = finger_role[f] + k;
                fp = am_skel_bone(a, sk, name, s ? charrole_mirror(role) : role, h, t, fp);
            }
        }
        // the leg
        vec3 leg[5] = { v3(0.1f, 0, 1.0f), v3(0.1f, -0.02f, 0.55f), v3(0.1f, 0, 0.1f), v3(0.1f, -0.12f, 0.02f), v3(0.1f, -0.2f, 0.02f) };
        par = hips;
        for (int i = 0; i < 4; i++) {
            am_fill(cv->side[4 + i], cv->sides[s], "", 0, name, sizeof name);
            vec3 h = v3(leg[i].x * mx, leg[i].y, leg[i].z), t = v3(leg[i + 1].x * mx, leg[i + 1].y, leg[i + 1].z);
            par = am_skel_bone(a, sk, name, s ? charrole_mirror(side_role[4 + i]) : side_role[4 + i], h, t, par);
        }
    }
    armature_update(a);
}

// How many bones the map gives a role other than the one they were built as: the main roles and all of them.
static void am_skel_errors(const Armature* a, const AmSkel* sk, const CharMap* m, int* main_err, int* all_err, char* first, size_t cap) {
    *main_err = *all_err = 0;
    first[0] = 0;
    for (int b = 0; b < a->bone_count && b < 512; b++) {
        int want = sk->role[b];
        if (want == CR_NONE) continue;
        int got = charmap_role_of_bone(m, a->bones[b].name);
        if (got == want) continue;
        (*all_err)++;
        bool is_main = charrole_main(want) || (want >= CR_SPINE1 && want <= CR_CHEST);
        if (is_main) (*main_err)++;
        if (!first[0] || (is_main && *main_err == 1))
            snprintf(first, cap, "%s devia ser %s e saiu %s", a->bones[b].name, charrole_code(want), got ? charrole_code(got) : "nada");
    }
}

static void test_am1_roles(void) {
    printf("AM1: os papéis da definição de personagem\n");
    bool unique = true, round = true, mirror = true, parents = true;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        round = round && charrole_from_code(charrole_code(r)) == r;
        for (int q = r + 1; q < CR_COUNT; q++) unique = unique && strcmp(charrole_code(r), charrole_code(q)) != 0;
        int mr = charrole_mirror(r);
        mirror = mirror && charrole_mirror(mr) == r && (charrole_side(r) == 0) == (mr == r) && (charrole_side(r) == 0 || charrole_side(mr) == 3 - charrole_side(r));
        // every role reaches the root going up, without a loop
        int p = r, steps = 0;
        while (p != CR_NONE && steps < CR_COUNT) p = charrole_parent(p), steps++;
        parents = parents && p == CR_NONE && (charrole_side(r) == 0 || charrole_side(charrole_parent(r)) == 0 || charrole_side(charrole_parent(r)) == charrole_side(r));
    }
    CHECK(unique && round, "%d papéis com nomes de arquivo únicos, ida e volta", CR_COUNT - 1);
    CHECK(mirror, "cada papel de um lado tem o seu par do outro");
    CHECK(parents, "todo papel chega à raiz subindo, sem trocar de lado");
    CHECK(CR_COUNT - 1 == 67 && charmap_main_total() == 15, "67 papéis, 15 principais (%d, %d)", CR_COUNT - 1, charmap_main_total());
    CHECK(charrole_parent(CR_SHIN_R) == CR_THIGH_R && charrole_parent(CR_INDEX2_L) == CR_INDEX1_L && charrole_parent(CR_THIGH_L) == CR_HIPS &&
              charrole_parent(CR_CLAVICLE_R) == CR_CHEST && charrole_parent(CR_FOREARM_TWIST_L) == CR_FOREARM_L,
          "pais dos papéis (canela, indicador 2, coxa, clavícula, torção)");
    CHECK(charrole_is_finger(CR_PINKY3_R) && !charrole_is_finger(CR_HAND_R) && charrole_is_twist(CR_THIGH_TWIST_L) && !charrole_is_twist(CR_THIGH_L),
          "dedos e torções reconhecidos");
    CHECK(!posemotion_enabled(), "as ferramentas de pose começam desligadas");
    // every role's name has its English and Spanish (the names come from a macro, which the i18n test does not read)
    int untranslated = 0;
    char first_missing[64] = "";
    // in English no role reads as in Portuguese, so a name that comes back unchanged has no entry in the table
    i18n_set_language(LANG_EN);
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        const char* base = charrole_label_base(r);
        if (strcmp(tr(base), base) != 0) continue;
        untranslated++;
        snprintf(first_missing, sizeof first_missing, "%s", base);
    }
    i18n_set_language(LANG_PT_BR);
    CHECK(untranslated == 0, "o nome de todo papel tem tradução (%d sem, ex. %s)", untranslated, first_missing);
    CHECK(charmap_role_from_vrm("leftUpperArm") == CR_UPPER_ARM_L && charmap_role_from_vrm("rightLittleDistal") == CR_PINKY3_R &&
              charmap_role_from_vrm("hips") == CR_HIPS && charmap_role_from_vrm("leftThumbMetacarpal") == CR_THUMB1_L &&
              charmap_role_from_vrm("bogus") == CR_NONE,
          "nomes do humanoid do VRM viram papéis");
}

static bool am_role_is(const Armature* a, const CharMap* m, int role, const char* bone) {
    int b = charmap_bone(a, m, role);
    return b >= 0 && strcmp(a->bones[b].name, bone) == 0;
}

// The rigs that exist here: Tlender's meta-rigs and the rigs generated from them, and Blender's Rigify rig.
static void test_am1_rigs(void) {
    printf("AM1: analisador nos rigs de referência que existem (auto-rig do Tlender e Rigify)\n");
    static Scene s;
    static CharMap m;
    CharAnalysis rep;
    AutoRigReport ar;
    // human meta-rig and its generated rig
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    const Armature* ma = object_armature(&s, &s.objects[meta]);
    bool ok = charmap_analyze(ma, NULL, &m, &rep);
    CHECK(ok && rep.rig_class == CRC_HUMANOID && rep.main_mapped == rep.main_total && strcmp(rep.convention, "tlender") == 0,
          "meta-rig humano: %s, %d de %d principais, convenção %s", charmap_class_code(rep.rig_class), rep.main_mapped, rep.main_total, rep.convention);
    CHECK(am_role_is(ma, &m, CR_HIPS, "spine") && am_role_is(ma, &m, CR_CHEST, "spine.003") && am_role_is(ma, &m, CR_NECK1, "neck") &&
              am_role_is(ma, &m, CR_HEAD, "head") && am_role_is(ma, &m, CR_CLAVICLE_L, "shoulder.L") && am_role_is(ma, &m, CR_UPPER_ARM_R, "upper_arm.R") &&
              am_role_is(ma, &m, CR_FOREARM_L, "forearm.L") && am_role_is(ma, &m, CR_HAND_R, "hand.R") && am_role_is(ma, &m, CR_THIGH_L, "thigh.L") &&
              am_role_is(ma, &m, CR_SHIN_R, "shin.R") && am_role_is(ma, &m, CR_FOOT_L, "foot.L") && am_role_is(ma, &m, CR_TOE_R, "toe.R") &&
              am_role_is(ma, &m, CR_THUMB1_L, "thumb.01.L") && am_role_is(ma, &m, CR_INDEX2_R, "f_index.02.R") && am_role_is(ma, &m, CR_PINKY3_L, "f_pinky.03.L"),
          "meta-rig humano: quadril, peito, pescoço, cabeça, braços, pernas e dedos nos ossos certos");
    printf("    meta-rig humano: %d papéis, %d cadeias, confiança %.2f\n", rep.mapped, rep.chains, rep.confidence);
    const Armature* ra = rig >= 0 ? object_armature(&s, &s.objects[rig]) : NULL;
    ok = ra && charmap_analyze(ra, NULL, &m, &rep);
    CHECK(ok && rep.rig_class == CRC_HUMANOID && rep.main_mapped == rep.main_total && rep.source == CSRC_AUTORIG,
          "rig gerado humano: %s, %d de %d principais", charmap_class_code(rep.rig_class), rep.main_mapped, rep.main_total);
    if (ok) {
        CHECK(am_role_is(ra, &m, CR_HIPS, "DEF-spine") && am_role_is(ra, &m, CR_UPPER_ARM_L, "DEF-upper_arm.L") && am_role_is(ra, &m, CR_FOREARM_R, "DEF-forearm.R") &&
                  am_role_is(ra, &m, CR_HAND_L, "DEF-hand.L") && am_role_is(ra, &m, CR_THIGH_R, "DEF-thigh.R") && am_role_is(ra, &m, CR_SHIN_L, "DEF-shin.L") &&
                  am_role_is(ra, &m, CR_FOOT_R, "DEF-foot.R") && am_role_is(ra, &m, CR_HEAD, "DEF-head"),
              "rig gerado humano: os papéis ficam nos ossos de deformação (DEF-)");
        CHECK(strcmp(m.roles[CR_UPPER_ARM_L].control, "upper_arm_fk.L") == 0 && strcmp(m.roles[CR_SHIN_R].control, "shin_fk.R") == 0 &&
                  charmap_control(ra, &m, CR_UPPER_ARM_L) == armature_find_bone(ra, "upper_arm_fk.L"),
              "rig gerado humano: o controle FK de cada osso anotado (braço: %s, canela: %s)", m.roles[CR_UPPER_ARM_L].control, m.roles[CR_SHIN_R].control);
        printf("    rig gerado humano: %d ossos (%d de deformação, %d de controle), %d papéis, %d cadeias\n", ra->bone_count, rep.deform_bones,
               rep.control_bones, rep.mapped, rep.chains);
    }
    scene_clear(&s);
    // the simple human
    scene_init_empty(&s);
    meta = scene_add_metarig(&s, METARIG_HUMAN_SIMPLE, v3(0, 0, 0));
    ma = object_armature(&s, &s.objects[meta]);
    ok = charmap_analyze(ma, NULL, &m, &rep);
    CHECK(ok && rep.main_mapped == rep.main_total && (rep.rig_class == CRC_HUMANOID), "meta-rig humano simples: %s, %d de %d principais",
          charmap_class_code(rep.rig_class), rep.main_mapped, rep.main_total);
    scene_clear(&s);
    // quadruped: hind legs in the leg roles, front legs and tail as chains
    scene_init_empty(&s);
    meta = scene_add_metarig(&s, METARIG_QUADRUPED, v3(0, 0, 0));
    rig = autorig_generate(&s, meta, &ar);
    ma = object_armature(&s, &s.objects[meta]);
    ok = charmap_analyze(ma, NULL, &m, &rep);
    int legs = 0, tails = 0;
    for (int i = 0; i < m.chain_count; i++) {
        legs += m.chains[i].kind == CCK_LEG;
        tails += m.chains[i].kind == CCK_TAIL;
    }
    CHECK(ok && rep.rig_class == CRC_QUADRUPED && am_role_is(ma, &m, CR_HIPS, "spine") && am_role_is(ma, &m, CR_THIGH_L, "thigh.L") &&
              am_role_is(ma, &m, CR_SHIN_R, "shin.R") && am_role_is(ma, &m, CR_HEAD, "head") && legs == 2 && tails == 1,
          "meta-rig quadrúpede: %s, pernas de trás nos papéis, %d cadeias de perna da frente e %d de cauda", charmap_class_code(rep.rig_class), legs, tails);
    ra = rig >= 0 ? object_armature(&s, &s.objects[rig]) : NULL;
    ok = ra && charmap_analyze(ra, NULL, &m, &rep);
    legs = tails = 0;
    for (int i = 0; ok && i < m.chain_count; i++) {
        legs += m.chains[i].kind == CCK_LEG;
        tails += m.chains[i].kind == CCK_TAIL;
    }
    CHECK(ok && rep.rig_class == CRC_QUADRUPED && am_role_is(ra, &m, CR_THIGH_L, "DEF-thigh.L") && legs == 2 && tails == 1,
          "rig gerado quadrúpede: %s, %d cadeias de perna da frente e %d de cauda", ok ? charmap_class_code(rep.rig_class) : "-", legs, tails);
    scene_clear(&s);
    // tail: no body, one chain
    scene_init_empty(&s);
    meta = scene_add_metarig(&s, METARIG_TAIL, v3(0, 0, 0));
    ma = object_armature(&s, &s.objects[meta]);
    ok = charmap_analyze(ma, NULL, &m, &rep);
    CHECK(ok && rep.rig_class == CRC_NON_HUMAN && rep.mapped == 0 && m.chain_count == 1 && m.chains[0].kind == CCK_TAIL &&
              charmap_chain_bones(ma, &m.chains[0], NULL, 0) == ma->bone_count,
          "meta-rig de cauda: %s, %d papéis, %d cadeia(s) com os %d ossos", charmap_class_code(rep.rig_class), rep.mapped, m.chain_count, ma->bone_count);
    scene_clear(&s);
    // Blender's Rigify rig, imported
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/blend/rigify/rigify_v501.blend", TLENDER_SOURCE_DIR);
    scene_init_empty(&s);
    BlendImport imp;
    if (bi_import(&s, path, false, &imp)) {
        blend_import_free(&imp);
        int ro = bi_find_object(&s, "rig");
        ra = ro >= 0 ? object_armature(&s, &s.objects[ro]) : NULL;
        ok = ra && charmap_analyze(ra, NULL, &m, &rep);
        CHECK(ok && rep.rig_class == CRC_HUMANOID && rep.main_mapped == rep.main_total && strcmp(rep.convention, "rigify") == 0,
              "Rigify (Blender 5.1): %s, %d de %d principais, convenção %s", ok ? charmap_class_code(rep.rig_class) : "-", rep.main_mapped,
              rep.main_total, rep.convention);
        if (ok) {
            CHECK(am_role_is(ra, &m, CR_HIPS, "DEF-spine") && am_role_is(ra, &m, CR_CHEST, "DEF-spine.003") && am_role_is(ra, &m, CR_HEAD, "DEF-spine.006") &&
                      am_role_is(ra, &m, CR_NECK1, "DEF-spine.004") && am_role_is(ra, &m, CR_UPPER_ARM_L, "DEF-upper_arm.L") &&
                      am_role_is(ra, &m, CR_UPPER_ARM_TWIST_L, "DEF-upper_arm.L.001") && am_role_is(ra, &m, CR_FOREARM_R, "DEF-forearm.R") &&
                      am_role_is(ra, &m, CR_HAND_L, "DEF-hand.L") && am_role_is(ra, &m, CR_THIGH_R, "DEF-thigh.R") && am_role_is(ra, &m, CR_SHIN_L, "DEF-shin.L") &&
                      am_role_is(ra, &m, CR_FOOT_R, "DEF-foot.R") && am_role_is(ra, &m, CR_TOE_L, "DEF-toe.L") && am_role_is(ra, &m, CR_INDEX1_L, "DEF-f_index.01.L"),
                  "Rigify: quadril, peito, pescoço e cabeça tirados da cadeia spine, braços, pernas, torção e dedos nos DEF-");
            CHECK(strcmp(m.roles[CR_UPPER_ARM_L].control, "upper_arm_fk.L") == 0 && strcmp(m.roles[CR_THIGH_R].control, "thigh_fk.R") == 0,
                  "Rigify: controles FK anotados (%s, %s)", m.roles[CR_UPPER_ARM_L].control, m.roles[CR_THIGH_R].control);
            printf("    Rigify: %d ossos (%d de deformação), %d papéis, %d cadeias, confiança %.2f\n", ra->bone_count, rep.deform_bones, rep.mapped,
                   rep.chains, rep.confidence);
        }
        scene_clear(&s);
    } else CHECK(false, "Rigify: importar %s", path);
}

// Skeletons with the public names of each program's rig, and one without names.
static void test_am1_conventions(void) {
    printf("AM1: analisador por convenção de nomes e pela forma do esqueleto (esqueletos feitos aqui)\n");
    static Armature a;
    static AmSkel sk;
    static CharMap m;
    for (int c = 0; c < AM_CONV_COUNT; c++) {
        const AmConv* cv = &AM_CONVS[c];
        for (int pose = 0; pose < 2; pose++) {
            am_skel_build(&a, &sk, cv, pose ? 45.0f : 0.0f);
            CharAnalysis rep;
            bool ok = charmap_analyze(&a, NULL, &m, &rep);
            int main_err, all_err;
            char first[200];
            am_skel_errors(&a, &sk, &m, &main_err, &all_err, first, sizeof first);
            const char* label = cv->id[0] ? cv->id : "sem nomes";
            CHECK(ok && main_err == 0 && rep.main_mapped == rep.main_total && rep.rig_class == CRC_HUMANOID,
                  "%s (%s): %d erro(s) nos papéis principais, %d de %d, classe %s (%s)", label, pose ? "pose A" : "pose T", main_err, rep.main_mapped,
                  rep.main_total, charmap_class_code(rep.rig_class), first);
            if (cv->id[0]) {
                CHECK(strcmp(rep.convention, cv->id) == 0 && all_err == 0, "%s (%s): convenção reconhecida (%s) e %d erro(s) em todos os %d ossos (%s)", label,
                      pose ? "pose A" : "pose T", rep.convention, all_err, a.bone_count, first);
            } else {
                CHECK(rep.source == CSRC_TOPOLOGY && rep.convention[0] == 0, "sem nomes (%s): achado pela forma do esqueleto", pose ? "pose A" : "pose T");
                printf("    sem nomes (%s): %d de %d ossos no papel certo (dedos incluídos), confiança %.2f\n", pose ? "pose A" : "pose T",
                       a.bone_count - all_err, a.bone_count, rep.confidence);
            }
            armature_free(&a);
        }
    }
    // a quadruped without names: horizontal spine, four legs, a tail
    armature_init(&a);
    int hips = armature_add_bone(&a, "a", v3(0, 0.5f, 0.9f), v3(0, 0.25f, 0.9f));
    int sp = armature_add_bone(&a, "b", v3(0, 0.25f, 0.9f), v3(0, 0.0f, 0.9f));
    int chest = armature_add_bone(&a, "c", v3(0, 0.0f, 0.9f), v3(0, -0.3f, 0.95f));
    int neck = armature_add_bone(&a, "d", v3(0, -0.3f, 0.95f), v3(0, -0.45f, 1.2f));
    int head = armature_add_bone(&a, "e", v3(0, -0.45f, 1.2f), v3(0, -0.7f, 1.2f));
    armature_set_bone_parent(&a, sp, hips, true);
    armature_set_bone_parent(&a, chest, sp, true);
    armature_set_bone_parent(&a, neck, chest, true);
    armature_set_bone_parent(&a, head, neck, true);
    int prev = hips;
    for (int i = 0; i < 3; i++) {
        int t = armature_add_bone(&a, "t", v3(0, 0.5f + 0.2f * (float)i, 0.9f - 0.05f * (float)i), v3(0, 0.7f + 0.2f * (float)i, 0.85f - 0.05f * (float)i));
        armature_set_bone_parent(&a, t, prev, i > 0);
        prev = t;
    }
    for (int leg = 0; leg < 4; leg++) {
        float x = (leg & 1) ? -0.15f : 0.15f, y = leg < 2 ? 0.45f : -0.25f;
        int par = leg < 2 ? hips : chest;
        for (int i = 0; i < 3; i++) {
            int b = armature_add_bone(&a, "p", v3(x, y, 0.85f - 0.28f * (float)i), v3(x, y, 0.85f - 0.28f * (float)(i + 1)));
            armature_set_bone_parent(&a, b, par, i > 0);
            par = b;
        }
    }
    armature_update(&a);
    CharAnalysis rep;
    bool ok = charmap_analyze(&a, NULL, &m, &rep);
    int legs = 0, tails = 0;
    for (int i = 0; i < m.chain_count; i++) {
        legs += m.chains[i].kind == CCK_LEG;
        tails += m.chains[i].kind == CCK_TAIL;
    }
    CHECK(ok && rep.rig_class == CRC_QUADRUPED && charmap_bone(&a, &m, CR_HIPS) == hips && charmap_bone(&a, &m, CR_HEAD) == head &&
              m.roles[CR_THIGH_L].bone[0] && m.roles[CR_SHIN_R].bone[0] && !m.roles[CR_UPPER_ARM_L].bone[0] && legs == 2 && tails == 1,
          "quadrúpede sem nomes: %s, quadril e cabeça certos, pernas de trás nos papéis, %d cadeias de perna e %d de cauda",
          charmap_class_code(rep.rig_class), legs, tails);
    armature_free(&a);
    // a snake: one chain, no body
    armature_init(&a);
    prev = -1;
    for (int i = 0; i < 8; i++) {
        int b = armature_add_bone(&a, "s", v3(0, 0.2f * (float)i, 0.05f), v3(0, 0.2f * (float)(i + 1), 0.05f));
        if (prev >= 0) armature_set_bone_parent(&a, b, prev, true);
        prev = b;
    }
    armature_update(&a);
    ok = charmap_analyze(&a, NULL, &m, &rep);
    CHECK(ok && rep.rig_class == CRC_NON_HUMAN && rep.mapped == 0 && m.chain_count == 1 && charmap_chain_bones(&a, &m.chains[0], NULL, 0) == 8,
          "cobra (uma cadeia de 8 ossos): %s, %d papéis, %d cadeia", charmap_class_code(rep.rig_class), rep.mapped, m.chain_count);
    armature_free(&a);
    // what the user picked stays through a new analysis
    am_skel_build(&a, &sk, &AM_CONVS[1], 0.0f);
    charmap_analyze(&a, NULL, &m, &rep);
    static CharMap keep;
    keep = m;
    charmap_set_role(&keep, CR_JAW, "mixamorig:Neck", "", 1.0f, CSRC_MANUAL); // a wrong pick on purpose
    ok = charmap_analyze(&a, &keep, &m, &rep);
    CHECK(ok && am_role_is(&a, &m, CR_JAW, "mixamorig:Neck") && m.roles[CR_JAW].source == CSRC_MANUAL && !m.roles[CR_NECK1].bone[0],
          "o papel escolhido à mão fica depois de analisar de novo (e o osso não ganha outro papel)");
    armature_free(&a);
}

static bool am_maps_equal(const CharMap* x, const CharMap* y, char* why, size_t cap) {
    why[0] = 0;
    if (x->rig_class != y->rig_class || x->source != y->source || strcmp(x->convention, y->convention) != 0 || x->chain_count != y->chain_count) {
        snprintf(why, cap, "classe, origem, convenção ou número de cadeias");
        return false;
    }
    if (x->mass_source != y->mass_source) {
        snprintf(why, cap, "origem das massas");
        return false;
    }
    if (x->rest_pose != y->rest_pose || fabsf(x->rest_arm_angle[0] - y->rest_arm_angle[0]) > 1e-5f || fabsf(x->rest_arm_angle[1] - y->rest_arm_angle[1]) > 1e-5f) {
        snprintf(why, cap, "pose de descanso");
        return false;
    }
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        const CharRoleMap *p = &x->roles[r], *q = &y->roles[r];
        if (strcmp(p->bone, q->bone) != 0 || strcmp(p->control, q->control) != 0 || p->source != q->source || fabsf(p->confidence - q->confidence) > 1e-6f) {
            snprintf(why, cap, "papel %s", charrole_code(r));
            return false;
        }
        float dq = 0.0f;
        for (int k = 0; k < 4; k++) dq += fabsf(p->ref_quat[k] - q->ref_quat[k]);
        if (p->has_ref != q->has_ref || (p->has_ref && dq > 1e-6f)) {
            snprintf(why, cap, "orientação de referência do papel %s", charrole_code(r));
            return false;
        }
        float dl = 0.0f;
        for (int k = 0; k < 3; k++) dl += fabsf(p->lim_min[k] - q->lim_min[k]) + fabsf(p->lim_max[k] - q->lim_max[k]);
        if (p->has_limit != q->has_limit || (p->has_limit && dl > 1e-6f)) {
            snprintf(why, cap, "limites do papel %s", charrole_code(r));
            return false;
        }
        if (fabsf(p->mass - q->mass) > 1e-7f || (p->mass > 0.0f && fabsf(p->mass_center - q->mass_center) > 1e-7f)) {
            snprintf(why, cap, "massa do papel %s", charrole_code(r));
            return false;
        }
    }
    for (int i = 0; i < x->chain_count; i++) {
        const CharChain *p = &x->chains[i], *q = &y->chains[i];
        if (strcmp(p->name, q->name) != 0 || p->kind != q->kind || p->side != q->side || strcmp(p->first, q->first) != 0 || strcmp(p->last, q->last) != 0) {
            snprintf(why, cap, "cadeia %s", p->name);
            return false;
        }
    }
    return true;
}

// The map with the armature: .tlmap, .tlend, copies, renames, removed bones.
static void test_am1_files(void) {
    printf("AM1: o mapa no .tlmap, no .tlend e junto com a armature\n");
    static Scene s, t;
    static CharMap m, back;
    CharAnalysis rep;
    AutoRigReport ar;
    char why[120], err[256] = "";
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_QUADRUPED, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    Armature* ra = object_armature(&s, &s.objects[rig]);
    charmap_analyze(ra, NULL, &m, &rep);
    // a bone name with spaces survives both files
    int extra = armature_add_bone(ra, "osso com espaço", v3(0, 2, 0), v3(0, 2, 1));
    charmap_set_role(&m, CR_JAW, ra->bones[extra].name, "", 0.25f, CSRC_MANUAL);
    bool ok = charmap_save_file(&m, "am_teste.tlmap", err, sizeof err) && charmap_load_file(&back, "am_teste.tlmap", err, sizeof err);
    CHECK(ok && am_maps_equal(&m, &back, why, sizeof why), ".tlmap: ida e volta igual (%d papéis, %d cadeias) %s %s", charmap_mapped_count(&m), m.chain_count, why, err);
    FILE* f = fopen("am_teste_ruim.tlmap", "wb");
    if (f) {
        fputs("{ \"outra\": 1 }", f);
        fclose(f);
    }
    CHECK(!charmap_load_file(&back, "am_teste_ruim.tlmap", err, sizeof err) && err[0], "um JSON que não é mapa é recusado com mensagem (%s)", err);
    CHECK(!charmap_load_file(&back, "am_nao_existe.tlmap", err, sizeof err), "arquivo que não existe é recusado");
    remove("am_teste.tlmap");
    remove("am_teste_ruim.tlmap");

    // on the armature: saved in the .tlend and back
    CharMap* am = armature_charmap_ensure(ra);
    CHECK(am != NULL, "a armature ganha o mapa");
    if (am) *am = m;
    View3D v;
    view3d_init(&v);
    ok = scene_save_file(&s, &v, "am_teste_mapa.tlend", err, sizeof err) && scene_load_file(&t, &v, "am_teste_mapa.tlend", err, sizeof err);
    CHECK(ok, "salvar e abrir o .tlend com mapa (%s)", err);
    if (ok) {
        const Armature* ta = object_armature(&t, &t.objects[rig]);
        const Armature* tm = object_armature(&t, &t.objects[meta]);
        CHECK(ta && ta->charmap && am_maps_equal(&m, ta->charmap, why, sizeof why), ".tlend: o mapa volta igual %s", why);
        CHECK(tm && tm->charmap == NULL, ".tlend: a armature sem mapa continua sem mapa");
        // the opened file saved, opened and saved again: the same bytes (the first save is of the scene as built, which
        // opening settles in places that have nothing to do with the map)
        bool again = scene_save_file(&t, &v, "am_teste_mapa2.tlend", err, sizeof err);
        scene_clear(&t);
        again = again && scene_load_file(&t, &v, "am_teste_mapa2.tlend", err, sizeof err) && scene_save_file(&t, &v, "am_teste_mapa3.tlend", err, sizeof err);
        long sa, sb, at;
        CHECK(again && am_files_equal("am_teste_mapa2.tlend", "am_teste_mapa3.tlend", &sa, &sb, &at),
              ".tlend com mapa aberto e salvo de novo: os mesmos bytes (%ld x %ld) %s", sa, sb, err);
        if (again) scene_clear(&t);
    }
    remove("am_teste_mapa.tlend");
    remove("am_teste_mapa2.tlend");
    remove("am_teste_mapa3.tlend");

    // copies, renames, removed bones
    static Armature copy;
    ok = armature_copy(&copy, ra);
    CHECK(ok && copy.charmap && copy.charmap != ra->charmap && am_maps_equal(ra->charmap, copy.charmap, why, sizeof why), "copiar a armature copia o mapa");
    armature_free(&copy);
    CHECK(copy.charmap == NULL, "liberar a armature libera o mapa");
    int thigh = charmap_bone(ra, ra->charmap, CR_THIGH_L);
    armature_rename_bone(ra, thigh, "coxa_esquerda");
    CHECK(charmap_bone(ra, ra->charmap, CR_THIGH_L) == thigh && strcmp(ra->charmap->roles[CR_THIGH_L].bone, "coxa_esquerda") == 0,
          "renomear o osso leva o papel junto");
    int roles0 = charmap_mapped_count(ra->charmap), chains0 = ra->charmap->chain_count;
    snprintf(ra->charmap->roles[CR_EYE_L].bone, sizeof ra->charmap->roles[CR_EYE_L].bone, "osso que sumiu");
    int dropped = charmap_validate(ra->charmap, ra);
    CHECK(dropped == 1 && charmap_mapped_count(ra->charmap) == roles0 && ra->charmap->chain_count == chains0, "validar tira o papel de um osso que não existe (%d)", dropped);
    armature_charmap_remove(ra);
    CHECK(ra->charmap == NULL, "remover a definição");
    scene_clear(&s);
}

// A VRM's humanoid map (the files of test_vrm.c: Hips, Hair.0..2, Head): read only with the pose tools on, by node.
static void test_am1_vrm(void) {
    printf("AM1: mapa humanoid do VRM (io_gltf_vrm.c)\n");
    static const char* const exts[2] = {
        "\"VRMC_vrm\":{\"specVersion\":\"1.0\",\"humanoid\":{\"humanBones\":{\"hips\":{\"node\":1},\"spine\":{\"node\":2},"
        "\"chest\":{\"node\":3},\"head\":{\"node\":5}}}}",
        "\"VRM\":{\"humanoid\":{\"humanBones\":[{\"bone\":\"hips\",\"node\":1},{\"bone\":\"spine\",\"node\":2},"
        "{\"bone\":\"chest\",\"node\":3},{\"bone\":\"head\",\"node\":5}]}}",
    };
    for (int ver = 0; ver < 2; ver++)
        for (int on = 0; on < 2; on++) {
            GtBuild b;
            memset(&b, 0, sizeof b);
            char body[8192];
            vrm_body(&b, body, sizeof body, exts[ver]);
            const char* path = "tlender_test_am_vrm.gltf";
            bool wrote = gb_write_gltf(&b, path, body);
            static Scene s;
            IoReport rep;
            char err[256] = "";
            posemotion_set_enabled(on != 0);
            bool ok = wrote && gt_import(&s, path, NULL, &rep, err, sizeof err);
            posemotion_set_enabled(false);
            int obj;
            const Armature* a = ok ? vrm_armature(&s, &obj) : NULL;
            const char* which = ver ? "VRM 0.x" : "VRM 1.0";
            if (!on) CHECK(ok && a && a->charmap == NULL, "%s com as ferramentas desligadas: importa como sempre, sem mapa (%s)", which, err);
            else
                CHECK(ok && a && a->charmap && a->charmap->source == CSRC_VRM && am_role_is(a, a->charmap, CR_HIPS, "Hips") &&
                          am_role_is(a, a->charmap, CR_SPINE1, "Hair.0") && am_role_is(a, a->charmap, CR_CHEST, "Hair.1") &&
                          am_role_is(a, a->charmap, CR_HEAD, "Head") && charmap_mapped_count(a->charmap) == 4,
                      "%s com as ferramentas ligadas: os 4 ossos do humanoid viram papéis pelo nó (não pelo nome) e o chest sem upperChest é o peito (%d)",
                      which, a && a->charmap ? charmap_mapped_count(a->charmap) : -1);
            if (ok) scene_clear(&s);
            tl_remove_file(path);
        }
}

static void test_am1_all(void) {
    test_am1_roles();
    test_am1_rigs();
    test_am1_conventions();
    test_am1_files();
    test_am1_vrm();
}

// --- AM2: the reference pose ------------------------------------------------------------------------------------------------

static vec3 am_quat_dir(const float q[4]) { return mat4_mul_dir(mat4_from_quat(q), v3(0, 1, 0)); } // where the bone points

static vec3 am_pose_dir(const Bone* b) { return v3_norm(v3_sub(bone_pose_tail(b), bone_pose_head(b))); }

static float am_dir_err(vec3 d, vec3 want) { return v3_len(v3_sub(v3_norm(d), want)); }

// The worst distance between where the arm's (and the leg's) role bones point in the armature's current pose and the
// canonical directions: arms along X `down` degrees below the horizontal, thigh and shin straight down.
static float am_canon_pose_err(const Armature* a, const CharMap* m, float down, bool arms, bool legs) {
    float worst = 0.0f, r = down * TL_PI / 180.0f;
    for (int s = 0; s < 2; s++) {
        float sx = s ? -1.0f : 1.0f;
        static const int arm_roles[3] = { CR_UPPER_ARM_L, CR_FOREARM_L, CR_HAND_L };
        static const int leg_roles[2] = { CR_THIGH_L, CR_SHIN_L };
        for (int i = 0; arms && i < 3; i++) {
            int b = charmap_bone(a, m, s ? charrole_mirror(arm_roles[i]) : arm_roles[i]);
            if (b >= 0) worst = fmaxf(worst, am_dir_err(am_pose_dir(&a->bones[b]), v3(sx * cosf(r), 0, -sinf(r))));
        }
        for (int i = 0; legs && i < 2; i++) {
            int b = charmap_bone(a, m, s ? charrole_mirror(leg_roles[i]) : leg_roles[i]);
            if (b >= 0) worst = fmaxf(worst, am_dir_err(am_pose_dir(&a->bones[b]), v3(0, 0, -1)));
        }
    }
    return worst;
}

static void test_am2_detect(void) {
    printf("AM2: detectar a pose de descanso (T, A ou outra)\n");
    static Armature a;
    static AmSkel sk;
    static CharMap m;
    CharAnalysis rep;
    static const struct { float down; int want; } cases[] = { { 0.0f, CRP_T }, { 12.0f, CRP_T }, { 30.0f, CRP_A }, { 45.0f, CRP_A },
                                                               { 60.0f, CRP_A }, { 80.0f, CRP_OTHER }, { -40.0f, CRP_OTHER } };
    int right = 0, total = 0;
    float worst_angle = 0.0f;
    for (int c = 0; c < AM_CONV_COUNT; c++)
        for (int k = 0; k < (int)(sizeof cases / sizeof cases[0]); k++) {
            am_skel_build(&a, &sk, &AM_CONVS[c], cases[k].down);
            charmap_analyze(&a, NULL, &m, &rep);
            float ang[2];
            int got = charpose_detect(&a, &m, ang);
            total++;
            if (got == cases[k].want) right++;
            else printf("    %s com os braços a %g graus: saiu %s\n", AM_CONVS[c].id[0] ? AM_CONVS[c].id : "sem nomes", (double)cases[k].down, charpose_name(got));
            worst_angle = fmaxf(worst_angle, fmaxf(fabsf(ang[0] - cases[k].down), fabsf(ang[1] - cases[k].down)));
            armature_free(&a);
        }
    CHECK(right == total, "os %d esqueletos (9 convenções x 7 ângulos dos braços) detectados certo: %d", total, right);
    CHECK(worst_angle < 0.01f, "o ângulo medido dos braços bate com o construído (maior diferença %.4f graus)", worst_angle);
    // no arms: unknown; arms pointing forward: another pose
    armature_init(&a);
    armature_add_bone(&a, "Hips", v3(0, 0, 1), v3(0, 0, 1.2f));
    armature_update(&a);
    static CharMap empty;
    charmap_clear(&empty);
    CHECK(charpose_detect(&a, &empty, NULL) == CRP_UNKNOWN, "sem braços no mapa: pose desconhecida");
    int arm = armature_add_bone(&a, "upper_arm.L", v3(0.15f, 0, 1.4f), v3(0.15f, -0.3f, 1.4f));
    charmap_set_role(&empty, CR_UPPER_ARM_L, a.bones[arm].name, "", 1.0f, CSRC_MANUAL);
    CHECK(charpose_detect(&a, &empty, NULL) == CRP_OTHER, "braço apontando para a frente: outra pose");
    armature_free(&a);
}

static void test_am2_rigs(void) {
    printf("AM2: pose de descanso e orientações canônicas dos rigs que existem\n");
    static Scene s;
    static CharMap m;
    CharAnalysis rep;
    AutoRigReport ar;
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    const Armature* ma = object_armature(&s, &s.objects[meta]);
    Armature* ra = object_armature(&s, &s.objects[rig]);
    // the truth, straight from the meta-rig's bones: the angle of upper_arm.L from its head to the forearm's head
    int ua = armature_find_bone(ma, "upper_arm.L"), fa = armature_find_bone(ma, "forearm.L");
    vec3 d = v3_norm(v3_sub(ma->bones[fa].head, ma->bones[ua].head));
    float truth = atan2f(-d.z, sqrtf(d.x * d.x + d.y * d.y)) * 180.0f / TL_PI;
    int want = fabsf(truth) <= 20.0f ? CRP_T : truth <= 65.0f && truth > 0 ? CRP_A : CRP_OTHER;
    charmap_analyze(ma, NULL, &m, &rep);
    int refs = charpose_update(ma, &m);
    CHECK(m.rest_pose == want && fabsf(m.rest_arm_angle[0] - truth) < 1e-3f && fabsf(m.rest_arm_angle[1] - truth) < 1e-3f && refs == rep.mapped,
          "meta-rig humano: %s, braços %.2f e %.2f graus abaixo da horizontal (medido direto nos ossos: %.2f); %d orientações", charpose_name(m.rest_pose),
          m.rest_arm_angle[0], m.rest_arm_angle[1], truth, refs);
    int meta_pose = m.rest_pose;
    printf("    meta-rig humano: %s, braços %.2f graus abaixo da horizontal\n", charpose_name(m.rest_pose), m.rest_arm_angle[0]);
    charmap_analyze(ra, NULL, &m, &rep);
    charpose_update(ra, &m);
    CHECK(m.rest_pose == meta_pose && fabsf(m.rest_arm_angle[0] - truth) < 0.05f, "rig gerado humano: a mesma pose do meta-rig (%s, %.2f graus)",
          charpose_name(m.rest_pose), m.rest_arm_angle[0]);
    // the canonical orientations point the arms along X and the legs down, whatever the rest pose
    float worst = 0.0f;
    for (int sd = 0; sd < 2; sd++) {
        float sx = sd ? -1.0f : 1.0f;
        worst = fmaxf(worst, am_dir_err(am_quat_dir(m.roles[sd ? CR_UPPER_ARM_R : CR_UPPER_ARM_L].ref_quat), v3(sx, 0, 0)));
        worst = fmaxf(worst, am_dir_err(am_quat_dir(m.roles[sd ? CR_THIGH_R : CR_THIGH_L].ref_quat), v3(0, 0, -1)));
    }
    printf("    rig gerado humano: a orientação canônica aponta o braço em X e a coxa para baixo com erro %.4f\n", worst);
    CHECK(worst < 1e-3f, "rig gerado humano: orientações canônicas dos braços e coxas (erro %.4f)", worst);
    // "Put in T pose" on the control rig: the FK controls are posed and the deforming arm bones end along X
    scene_update_world(&s);
    int posed = charpose_apply(ra, &m, 0.0f);
    scene_update_world(&s);
    float arm_err = am_canon_pose_err(ra, &m, 0.0f, true, false);
    CHECK(posed == rep.mapped && arm_err < 0.02f, "rig gerado humano: Pôr em T-pose posa %d ossos pelos controles FK; braços em X com erro %.4f", posed, arm_err);
    printf("    rig gerado humano em T: braços (FK, o padrão do rig) erro %.4f; pernas (em IK por padrão, os controles FK não mandam) erro %.4f\n", arm_err,
           am_canon_pose_err(ra, &m, 0.0f, false, true));
    charpose_apply(ra, &m, 45.0f);
    scene_update_world(&s);
    float a_err = am_canon_pose_err(ra, &m, 45.0f, true, false);
    CHECK(a_err < 0.02f, "rig gerado humano: Pôr em A-pose deixa os braços 45 graus abaixo da horizontal (erro %.4f)", a_err);
    scene_clear(&s);
    // Blender's Rigify rig
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/blend/rigify/rigify_v501.blend", TLENDER_SOURCE_DIR);
    scene_init_empty(&s);
    BlendImport imp;
    if (bi_import(&s, path, false, &imp)) {
        blend_import_free(&imp);
        int ro = bi_find_object(&s, "rig");
        const Armature* ga = ro >= 0 ? object_armature(&s, &s.objects[ro]) : NULL;
        bool ok = ga && charmap_analyze(ga, NULL, &m, &rep);
        if (ok) {
            charpose_update(ga, &m);
            int gu = armature_find_bone(ga, "DEF-upper_arm.L"), gf = armature_find_bone(ga, "DEF-forearm.L");
            vec3 gd = v3_norm(v3_sub(ga->bones[gf].head, ga->bones[gu].head));
            float gt = atan2f(-gd.z, sqrtf(gd.x * gd.x + gd.y * gd.y)) * 180.0f / TL_PI;
            int gw = fabsf(gt) <= 20.0f ? CRP_T : gt <= 65.0f && gt > 0 ? CRP_A : CRP_OTHER;
            CHECK(m.rest_pose == gw && fabsf(m.rest_arm_angle[0] - gt) < 1e-3f, "Rigify: %s, braços %.2f graus abaixo da horizontal (medido direto: %.2f)",
                  charpose_name(m.rest_pose), m.rest_arm_angle[0], gt);
            printf("    Rigify: %s, braços %.2f e %.2f graus abaixo da horizontal\n", charpose_name(m.rest_pose), m.rest_arm_angle[0], m.rest_arm_angle[1]);
        } else CHECK(false, "Rigify: analisar");
        scene_clear(&s);
    } else CHECK(false, "Rigify: importar %s", path);
}

static void test_am2_apply(void) {
    printf("AM2: orientações canônicas e os botões Pôr em T-pose / A-pose\n");
    static Armature a, t;
    static AmSkel sk;
    static CharMap m, mt;
    CharAnalysis rep;
    for (int c = 0; c < AM_CONV_COUNT; c += 4) { // rigify, cc, nameless
        const char* label = AM_CONVS[c].id[0] ? AM_CONVS[c].id : "sem nomes";
        // built in an A pose of 40 degrees and in a T pose
        am_skel_build(&a, &sk, &AM_CONVS[c], 40.0f);
        am_skel_build(&t, &sk, &AM_CONVS[c], 0.0f);
        charmap_analyze(&a, NULL, &m, &rep);
        charmap_analyze(&t, NULL, &mt, &rep);
        int refs = charpose_update(&a, &m);
        charpose_update(&t, &mt);
        CHECK(refs == charmap_mapped_count(&m) && m.rest_pose == CRP_A && mt.rest_pose == CRP_T, "%s: %d orientações guardadas; pose A e pose T detectadas", label, refs);
        // the canonical orientation of every role is the same bone direction in both rigs, and in the T rig it is the rest
        float dir_err = 0.0f, rest_err = 0.0f;
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            if (!m.roles[r].has_ref || !mt.roles[r].has_ref) continue;
            dir_err = fmaxf(dir_err, v3_len(v3_sub(am_quat_dir(m.roles[r].ref_quat), am_quat_dir(mt.roles[r].ref_quat))));
            float rest[4];
            charpose_bone_rotation(&t.bones[charmap_bone(&t, &mt, r)], true, rest);
            float dot = fabsf(rest[0] * mt.roles[r].ref_quat[0] + rest[1] * mt.roles[r].ref_quat[1] + rest[2] * mt.roles[r].ref_quat[2] + rest[3] * mt.roles[r].ref_quat[3]);
            int k = r >= CR_SIDE_FIRST ? (r - CR_SIDE_FIRST) % CR_SIDE_COUNT : -1;
            if (k == 19 || k == 20 || k == 25 || k == 26) continue; // thigh and shin: the built knee is a little bent
            rest_err = fmaxf(rest_err, 1.0f - dot);
        }
        CHECK(dir_err < 1e-4f, "%s: o rig em pose A e o rig em pose T têm as mesmas direções canônicas (maior diferença %.2e)", label, dir_err);
        CHECK(rest_err < 1e-3f, "%s: no rig em pose T a orientação canônica de tudo menos as pernas (joelho um pouco dobrado) é a de descanso (%.2e)", label, rest_err);
        // Put in T pose on the A rig: the arms along X, the legs straight down, the feet as they rest
        int posed = charpose_apply(&a, &m, 0.0f);
        float err = am_canon_pose_err(&a, &m, 0.0f, true, true);
        int foot = charmap_bone(&a, &m, CR_FOOT_L), hand = charmap_bone(&a, &m, CR_HAND_R), ua = charmap_bone(&a, &m, CR_UPPER_ARM_L);
        float fq[4], fr[4];
        charpose_bone_rotation(&a.bones[foot], false, fq);
        charpose_bone_rotation(&a.bones[foot], true, fr);
        float foot_err = 1.0f - fabsf(fq[0] * fr[0] + fq[1] * fr[1] + fq[2] * fr[2] + fq[3] * fr[3]);
        // the wrist is where a straight arm puts it: the shoulder plus the lengths of the upper arm and the forearm
        int fa = charmap_bone(&a, &m, CR_FOREARM_R), uar = charmap_bone(&a, &m, CR_UPPER_ARM_R);
        float len = v3_len(v3_sub(a.bones[fa].head, a.bones[uar].head)) + v3_len(v3_sub(a.bones[hand].head, a.bones[fa].head));
        vec3 wrist = v3_add(bone_pose_head(&a.bones[uar]), v3(-len, 0, 0));
        float wrist_err = v3_len(v3_sub(bone_pose_head(&a.bones[hand]), wrist));
        CHECK(posed == charmap_mapped_count(&m) && err < 1e-4f && foot_err < 1e-5f && wrist_err < 1e-4f,
              "%s: Pôr em T-pose: %d ossos, braços em X e pernas retas (erro %.2e), pé como no descanso (%.2e), pulso onde o braço reto o põe (%.2e m)", label,
              posed, err, foot_err, wrist_err);
        (void)ua;
        // Put in A pose from there
        charpose_apply(&a, &m, 45.0f);
        err = am_canon_pose_err(&a, &m, 45.0f, true, true);
        CHECK(err < 1e-4f, "%s: Pôr em A-pose: braços 45 graus abaixo da horizontal (erro %.2e)", label, err);
        // applying it twice changes nothing more
        float before[4], after[4];
        memcpy(before, a.bones[hand].quat, sizeof before);
        charpose_apply(&a, &m, 45.0f);
        memcpy(after, a.bones[hand].quat, sizeof after);
        float same = fabsf(before[0] - after[0]) + fabsf(before[1] - after[1]) + fabsf(before[2] - after[2]) + fabsf(before[3] - after[3]);
        CHECK(same < 1e-5f, "%s: pôr na pose duas vezes dá a mesma pose (%.2e)", label, same);
        // a bone without a role is left alone
        armature_free(&a);
        armature_free(&t);
    }
    // bones outside the map keep their pose
    am_skel_build(&a, &sk, &AM_CONVS[1], 40.0f);
    int extra = armature_add_bone(&a, "acessorio", v3(0, 0.3f, 1.2f), v3(0, 0.5f, 1.2f));
    armature_set_bone_parent(&a, extra, armature_find_bone(&a, "mixamorig:Spine2"), false);
    quat_from_axis_angle(v3(1, 0, 0), 0.5f, a.bones[extra].quat);
    a.bones[extra].loc = v3(0.1f, 0.2f, 0.3f);
    armature_update(&a);
    charmap_analyze(&a, NULL, &m, &rep);
    float q0[4];
    memcpy(q0, a.bones[extra].quat, sizeof q0);
    charpose_apply(&a, &m, 0.0f);
    CHECK(memcmp(q0, a.bones[extra].quat, sizeof q0) == 0 && a.bones[extra].loc.x == 0.1f && charmap_role_of_bone(&m, "acessorio") == CR_NONE,
          "osso sem papel fica como estava");
    armature_free(&a);
}

static void test_am2_files(void) {
    printf("AM2: a pose de referência no .tlmap e no .tlend\n");
    static Scene s, t;
    static CharMap m, back;
    CharAnalysis rep;
    char err[256] = "", why[120];
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_HUMAN_SIMPLE, v3(0, 0, 0));
    Armature* ma = object_armature(&s, &s.objects[meta]);
    charmap_analyze(ma, NULL, &m, &rep);
    int refs = charpose_update(ma, &m);
    bool ok = charmap_save_file(&m, "am_teste_ref.tlmap", err, sizeof err) && charmap_load_file(&back, "am_teste_ref.tlmap", err, sizeof err);
    CHECK(ok && am_maps_equal(&m, &back, why, sizeof why) && back.rest_pose == m.rest_pose && refs > 0, ".tlmap: pose de descanso e %d orientações voltam iguais %s %s",
          refs, why, err);
    remove("am_teste_ref.tlmap");
    CharMap* am = armature_charmap_ensure(ma);
    if (am) *am = m;
    View3D v;
    view3d_init(&v);
    ok = am && scene_save_file(&s, &v, "am_teste_ref.tlend", err, sizeof err) && scene_load_file(&t, &v, "am_teste_ref.tlend", err, sizeof err);
    CHECK(ok, "salvar e abrir o .tlend com a pose de referência (%s)", err);
    if (ok) {
        const Armature* ta = object_armature(&t, &t.objects[meta]);
        CHECK(ta && ta->charmap && am_maps_equal(&m, ta->charmap, why, sizeof why), ".tlend: pose de descanso e orientações voltam iguais %s", why);
        scene_clear(&t);
    }
    remove("am_teste_ref.tlend");
    // a line of a kind a newer version would write is skipped, a broken one is refused
    static CharMap p;
    int lines = 0;
    CHECK(charmap_parse_header(&p, "charmap 2 humanoid names mixamo", &lines) && lines == 2 && charmap_parse_line(&p, "cmz algo novo 1 2 3") &&
              !charmap_parse_line(&p, "xyz 1") && !charmap_parse_line(&p, "cmq hips 1 0"),
          "linha de um tipo novo (cm...) é pulada; linha quebrada é recusada");
    scene_clear(&s);
}

static void test_am2_all(void) {
    test_am2_detect();
    test_am2_rigs();
    test_am2_apply();
    test_am2_files();
}

// --- AM3: joint limits, masses and the center of mass ----------------------------------------------------------------------

#define AM_DEG (TL_PI / 180.0f)

// Turns a role's bone by `deg` about an armature axis, on top of its current pose (the armature is updated).
static void am_turn_role(Armature* a, const CharMap* m, int role, vec3 axis, float deg) {
    armature_update(a);
    float cur[4], turn[4], want[4];
    charpose_bone_rotation(&a->bones[charmap_bone(a, m, role)], false, cur);
    quat_from_axis_angle(axis, deg * AM_DEG, turn);
    quat_mul(turn, cur, want);
    charpose_set_role_rotation(a, m, role, want);
    armature_update(a);
}

static void test_am3_limits(void) {
    printf("AM3: limites das juntas (joelho e cotovelo só dobram para um lado)\n");
    static Armature a;
    static AmSkel sk;
    static CharMap m;
    CharAnalysis rep;
    for (int c = 1; c < AM_CONV_COUNT; c += 7) { // mixamo names, and no names at all
        const char* label = AM_CONVS[c].id[0] ? AM_CONVS[c].id : "sem nomes";
        am_skel_build(&a, &sk, &AM_CONVS[c], c == 1 ? 0.0f : 40.0f);
        charmap_analyze(&a, NULL, &m, &rep);
        charpose_update(&a, &m);
        int limited = charlimit_preset_human(&m);
        float ang[3], rest[3];
        // at rest every joint is inside its range, and the pose is left untouched
        int out0 = charlimit_check(&a, &m, NULL, NULL, 0);
        float q0[4];
        memcpy(q0, a.bones[charmap_bone(&a, &m, CR_SHIN_L)].quat, sizeof q0);
        int changed0 = charlimit_clamp(&a, &m);
        CHECK(limited > 20 && out0 == 0 && changed0 == 0 && memcmp(q0, a.bones[charmap_bone(&a, &m, CR_SHIN_L)].quat, sizeof q0) == 0,
              "%s: %d juntas com limite; no descanso nenhuma fora (%d) e limitar não mexe em nada (%d)", label, limited, out0, changed0);
        // the angles measure what was turned: the knee flexed 60 degrees (the shin back), the elbow 50 (the forearm forward)
        charlimit_angles(&a, &m, CR_SHIN_L, rest);
        am_turn_role(&a, &m, CR_SHIN_L, v3(1, 0, 0), 60.0f);
        bool ok = charlimit_angles(&a, &m, CR_SHIN_L, ang);
        CHECK(ok && fabsf(ang[CLIM_FLEX] - rest[CLIM_FLEX] - 60.0f * AM_DEG) < 1e-3f && fabsf(ang[CLIM_ABDUCT] - rest[CLIM_ABDUCT]) < 1e-3f && fabsf(ang[CLIM_TWIST]) < 1e-3f,
              "%s: joelho dobrado 60 graus mede flexão %.2f (descanso %.2f), abertura %.2f, torção %.2f graus", label, ang[0] / AM_DEG, rest[0] / AM_DEG,
              ang[1] / AM_DEG, ang[2] / AM_DEG);
        // the elbow: the forearm turned about the axis across the arm's own line and the vertical plane through it
        float elbow_rest[3];
        charlimit_angles(&a, &m, CR_FOREARM_R, elbow_rest);
        vec3 arm_dir = v3_norm(v3_sub(bone_pose_tail(&a.bones[charmap_bone(&a, &m, CR_UPPER_ARM_R)]), bone_pose_head(&a.bones[charmap_bone(&a, &m, CR_UPPER_ARM_R)])));
        vec3 elbow_axis = v3_norm(v3_cross(arm_dir, v3(0, -1, 0))); // turning about it swings the forearm toward -Y (forward)
        am_turn_role(&a, &m, CR_FOREARM_R, elbow_axis, 50.0f);
        ok = charlimit_angles(&a, &m, CR_FOREARM_R, ang);
        CHECK(ok && fabsf(ang[CLIM_FLEX] - elbow_rest[CLIM_FLEX] - 50.0f * AM_DEG) < 1e-3f && fabsf(ang[CLIM_ABDUCT]) < 1e-3f && fabsf(ang[CLIM_TWIST]) < 1e-3f,
              "%s: cotovelo dobrado 50 graus para a frente mede flexão %.2f, abertura %.2f, torção %.2f graus", label, ang[0] / AM_DEG, ang[1] / AM_DEG, ang[2] / AM_DEG);
        CHECK(charlimit_check(&a, &m, NULL, NULL, 0) == 0, "%s: joelho a 60 e cotovelo a 50 graus estão dentro do limite", label);

        // the knee bent the wrong way (40 degrees backward) and the elbow too (30): out of range, and clamped to straight
        am_turn_role(&a, &m, CR_SHIN_L, v3(1, 0, 0), -100.0f);  // from +60 to -40
        am_turn_role(&a, &m, CR_FOREARM_R, elbow_axis, -80.0f); // from +50 to -30
        // a twist on the thigh inside its range, to see that clamping the knee leaves the rest alone
        am_turn_role(&a, &m, CR_THIGH_R, v3(0, 0, 1), 20.0f);
        float knee_before[3], thigh_before[3], thigh_after[3];
        charlimit_angles(&a, &m, CR_SHIN_L, knee_before);
        charlimit_angles(&a, &m, CR_THIGH_R, thigh_before);
        int roles[8];
        float excess[8][3];
        int out = charlimit_check(&a, &m, roles, excess, 8);
        bool knee_listed = false, elbow_listed = false;
        for (int i = 0; i < out && i < 8; i++) {
            knee_listed = knee_listed || (roles[i] == CR_SHIN_L && excess[i][CLIM_FLEX] < 0.0f);
            elbow_listed = elbow_listed || (roles[i] == CR_FOREARM_R && excess[i][CLIM_FLEX] < 0.0f);
        }
        CHECK(out == 2 && knee_listed && elbow_listed && knee_before[CLIM_FLEX] < -30.0f * AM_DEG,
              "%s: joelho dobrado %.1f graus para trás e cotovelo ao contrário aparecem fora do limite (%d juntas)", label, knee_before[0] / AM_DEG, out);
        float thigh_q[4];
        memcpy(thigh_q, a.bones[charmap_bone(&a, &m, CR_THIGH_R)].quat, sizeof thigh_q);
        int changed = charlimit_clamp(&a, &m);
        float knee[3], elbow[3];
        charlimit_angles(&a, &m, CR_SHIN_L, knee);
        charlimit_angles(&a, &m, CR_FOREARM_R, elbow);
        charlimit_angles(&a, &m, CR_THIGH_R, thigh_after);
        CHECK(changed == 2 && knee[CLIM_FLEX] > -1e-4f && knee[CLIM_FLEX] < 1e-3f && elbow[CLIM_FLEX] > -1e-4f && elbow[CLIM_FLEX] < 1e-3f,
              "%s: limitar a pose: o joelho não dobra para trás (flexão %.4f graus) nem o cotovelo (%.4f); %d juntas mudadas", label, knee[0] / AM_DEG,
              elbow[0] / AM_DEG, changed);
        CHECK(fabsf(knee[CLIM_ABDUCT] - knee_before[CLIM_ABDUCT]) < 1e-3f && fabsf(knee[CLIM_TWIST] - knee_before[CLIM_TWIST]) < 1e-3f &&
                  memcmp(thigh_q, a.bones[charmap_bone(&a, &m, CR_THIGH_R)].quat, sizeof thigh_q) == 0 && fabsf(thigh_after[CLIM_TWIST] - thigh_before[CLIM_TWIST]) < 1e-5f,
              "%s: os outros ângulos do joelho e a coxa (torcida 20 graus, dentro do limite) ficam como estavam", label);
        CHECK(charlimit_check(&a, &m, NULL, NULL, 0) == 0 && charlimit_clamp(&a, &m) == 0, "%s: depois de limitar nada fica fora, e limitar de novo não muda nada", label);
        // an edited range: the knee allowed to 90 degrees only
        m.roles[CR_SHIN_L].lim_max[CLIM_FLEX] = 90.0f * AM_DEG;
        am_turn_role(&a, &m, CR_SHIN_L, v3(1, 0, 0), 130.0f);
        charlimit_clamp(&a, &m);
        charlimit_angles(&a, &m, CR_SHIN_L, knee);
        CHECK(fabsf(knee[CLIM_FLEX] - 90.0f * AM_DEG) < 1e-3f, "%s: limite editado (joelho até 90 graus): 130 vira %.2f", label, knee[0] / AM_DEG);
        armature_free(&a);
    }
    float mn[3], mx[3];
    CHECK(charlimit_preset(CR_SHIN_R, mn, mx) && mn[CLIM_FLEX] == 0.0f && fabsf(mx[CLIM_FLEX] - 150.0f * AM_DEG) < 1e-6f && charlimit_preset(CR_FOREARM_L, mn, mx) &&
              mn[CLIM_FLEX] == 0.0f && !charlimit_preset(CR_HIPS, mn, mx) && !charlimit_preset(CR_THIGH_TWIST_L, mn, mx),
          "predefinição humana: joelho e cotovelo de 0 a 150 graus; quadril e ossos de torção sem limite");
}

// The control rig: the knee of the generated human rig bent backward through its FK control, then limited.
static void test_am3_rig(void) {
    printf("AM3: limites e centro de massa no rig gerado (rig de controle)\n");
    static Scene s;
    static CharMap m;
    CharAnalysis rep;
    AutoRigReport ar;
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    Armature* a = object_armature(&s, &s.objects[rig]);
    charmap_analyze(a, NULL, &m, &rep);
    charpose_update(a, &m);
    int limited = charlimit_preset_human(&m);
    charmass_preset_human(&m);
    scene_update_world(&s);
    int out_roles[16];
    float out_excess[16][3];
    int out0 = charlimit_check(a, &m, out_roles, out_excess, 16);
    for (int i = 0; i < out0 && i < 16; i++)
        printf("    fora no descanso: %s (%.2f %.2f %.2f graus)\n", charrole_code(out_roles[i]), out_excess[i][0] / AM_DEG, out_excess[i][1] / AM_DEG, out_excess[i][2] / AM_DEG);
    CHECK(limited > 40 && out0 == 0, "rig gerado humano: %d juntas com limite, nenhuma fora no descanso (%d)", limited, out0);
    // the center of mass of the rig at rest: in the middle, and at the height a standing person's is (55 to 57% of the
    // height in the anthropometric tables; 50 to 62% accepted for a rig's proportions)
    vec3 com;
    float total, top = 0.0f;
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].deform) top = fmaxf(top, fmaxf(a->bones[b].head.z, a->bones[b].tail.z));
    bool have = charmap_center_of_mass(a, &m, &com, &total);
    CHECK(have && fabsf(com.x) < 1e-4f && com.z > 0.50f * top && com.z < 0.62f * top, "rig gerado humano no descanso: centro de massa em x %.5f e a %.1f%% da altura (z %.4f de %.4f m)",
          com.x, 100.0f * com.z / top, com.z, top);
    printf("    rig gerado humano no descanso: centro de massa (%.4f %.4f %.4f), %.1f%% da altura de %.3f m\n", com.x, com.y, com.z, 100.0f * com.z / top, top);
    // the leg to FK, then the shin's FK control turned 50 degrees the wrong way
    int ik = rig_prop_find(&s, rig, "foot_ik.L", "IK_FK");
    CHECK(ik >= 0, "rig gerado humano: a propriedade IK_FK da perna");
    if (ik >= 0) s.rig.props[ik].value = 1.0f;
    scene_update_world(&s);
    float rest[3], bent[3], fixed[3];
    charlimit_angles(a, &m, CR_SHIN_L, rest);
    am_turn_role(a, &m, CR_SHIN_L, v3(1, 0, 0), -50.0f);
    scene_update_world(&s);
    charlimit_angles(a, &m, CR_SHIN_L, bent);
    int changed = charlimit_clamp(a, &m);
    scene_update_world(&s);
    charlimit_angles(a, &m, CR_SHIN_L, fixed);
    CHECK(bent[CLIM_FLEX] < -20.0f * AM_DEG && changed >= 1 && fixed[CLIM_FLEX] > -0.05f * AM_DEG,
          "rig gerado humano: joelho no descanso %.2f graus, dobrado para trás pelo controle FK %.2f, depois de limitar %.4f (%d juntas mudadas)", rest[0] / AM_DEG,
          bent[0] / AM_DEG, fixed[0] / AM_DEG, changed);
    printf("    rig gerado humano: joelho %.2f graus no descanso, %.2f para trás, %.4f depois de limitar\n", rest[0] / AM_DEG, bent[0] / AM_DEG, fixed[0] / AM_DEG);
    scene_clear(&s);
}

static void test_am3_mass(void) {
    printf("AM3: massas por papel e centro de massa\n");
    static Armature a;
    static AmSkel sk;
    static CharMap m;
    CharAnalysis rep;
    // two bones with known masses: the center is where the arithmetic says
    armature_init(&a);
    int b0 = armature_add_bone(&a, "Hips", v3(0, 0, 1), v3(0, 0, 2));
    int b1 = armature_add_bone(&a, "Head", v3(2, 0, 2), v3(2, 0, 4));
    armature_set_bone_parent(&a, b1, b0, false);
    armature_update(&a);
    charmap_clear(&m);
    charmap_set_role(&m, CR_HIPS, "Hips", "", 1, CSRC_MANUAL);
    charmap_set_role(&m, CR_HEAD, "Head", "", 1, CSRC_MANUAL);
    m.roles[CR_HIPS].mass = 3.0f, m.roles[CR_HIPS].mass_center = 0.5f;
    m.roles[CR_HEAD].mass = 1.0f, m.roles[CR_HEAD].mass_center = 0.25f;
    m.mass_source = CMS_PRESET;
    vec3 com;
    float total;
    bool ok = charmap_center_of_mass(&a, &m, &com, &total);
    // hips center (0,0,1.5) x 3 + head center (2,0,2.5) x 1, over 4
    CHECK(ok && fabsf(total - 4.0f) < 1e-6f && v3_len(v3_sub(com, v3(0.5f, 0, 1.75f))) < 1e-5f, "dois ossos de massa 3 e 1: centro em (%.4f %.4f %.4f), esperado (0.5 0 1.75)",
          com.x, com.y, com.z);
    // posed: the head bone moved 1 m up moves the center 0.25 m up
    a.bones[b1].loc = v3(0, 1, 0); // the bone's Y is its length: up
    armature_update(&a);
    charmap_center_of_mass(&a, &m, &com, &total);
    CHECK(v3_len(v3_sub(com, v3(0.5f, 0, 2.0f))) < 1e-5f, "o osso da cabeça 1 m acima: o centro sobe 0,25 m (%.4f)", com.z);
    charmap_clear(&m);
    CHECK(!charmap_center_of_mass(&a, &m, &com, &total), "sem massas não há centro de massa");
    armature_free(&a);

    // the human preset on the built skeletons
    for (int c = 0; c < AM_CONV_COUNT; c += 2) {
        const char* label = AM_CONVS[c].id[0] ? AM_CONVS[c].id : "sem nomes";
        am_skel_build(&a, &sk, &AM_CONVS[c], 0.0f);
        charmap_analyze(&a, NULL, &m, &rep);
        int n = charmass_preset_human(&m);
        float sum = 0.0f, asym = 0.0f;
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            sum += m.roles[r].mass;
            asym = fmaxf(asym, fabsf(m.roles[r].mass - m.roles[charrole_mirror(r)].mass));
        }
        ok = charmap_center_of_mass(&a, &m, &com, &total);
        CHECK(n >= 15 && fabsf(sum - 1.0f) < 1e-5f && asym < 1e-7f && fabsf(m.roles[CR_THIGH_L].mass - 0.100f) < 1e-6f && fabsf(m.roles[CR_HEAD].mass - 0.081f) < 1e-6f,
              "%s: %d partes com massa, soma %.6f, lados iguais, coxa 10%% e cabeça 8,1%% do corpo", label, n, sum);
        // the same center by hand, from the joints the skeleton was built with: each segment from its joint to the
        // next joint of the limb (to its own tail elsewhere)
        vec3 by_hand = v3(0, 0, 0);
        for (int b = 0; b < a.bone_count; b++) {
            int role = sk.role[b];
            if (role == CR_NONE || m.roles[role].mass <= 0.0f) continue;
            int k = role >= CR_SIDE_FIRST ? (role - CR_SIDE_FIRST) % CR_SIDE_COUNT : -1, next = -1;
            for (int o = 0; (k == 1 || k == 2 || k == 19 || k == 20) && o < a.bone_count; o++)
                if (sk.role[o] == role + 1) next = o;
            vec3 p1 = next >= 0 ? a.bones[next].head : a.bones[b].tail;
            by_hand = v3_add(by_hand, v3_scale(v3_add(a.bones[b].head, v3_scale(v3_sub(p1, a.bones[b].head), m.roles[role].mass_center)), m.roles[role].mass));
        }
        CHECK(ok && fabsf(total - 1.0f) < 1e-5f && fabsf(com.x) < 1e-5f && v3_len(v3_sub(com, by_hand)) < 1e-5f,
              "%s em pé (pose T): centro de massa (%.4f %.4f %.4f) igual à conta feita à mão pelas juntas (%.4f %.4f %.4f), no meio do corpo", label, com.x, com.y,
              com.z, by_hand.x, by_hand.y, by_hand.z);
        // arms down by the sides: the center goes down by what the arms' masses and drops say. Measured from the
        // reference T pose (the same pose with the arms horizontal: the legs already straight, as in the pose with
        // the arms down), so only the arms differ.
        float drop = 0.0f;
        static const int arm[3] = { CR_UPPER_ARM_L, CR_FOREARM_L, CR_HAND_L };
        static CharMap posed;
        posed = m;
        charpose_update(&a, &posed);
        charpose_apply(&a, &posed, 0.0f);
        charmap_center_of_mass(&a, &m, &com, &total);
        vec3 up = com;
        for (int i = 0; i < 3; i++) {
            const Bone* bn = &a.bones[charmap_bone(&a, &m, arm[i])];
            int next = i < 2 ? charmap_bone(&a, &m, arm[i] + 1) : -1;
            vec3 p0 = bn->head, p1 = next >= 0 ? a.bones[next].head : bn->tail;
            float z_t = p0.z + (p1.z - p0.z) * m.roles[arm[i]].mass_center;
            // 90 degrees down about the shoulder: a point x along the arm from the shoulder ends x below it
            float x_from_shoulder = (p0.x + (p1.x - p0.x) * m.roles[arm[i]].mass_center) - a.bones[charmap_bone(&a, &m, CR_UPPER_ARM_L)].head.x;
            float z_down = a.bones[charmap_bone(&a, &m, CR_UPPER_ARM_L)].head.z - x_from_shoulder;
            drop += 2.0f * m.roles[arm[i]].mass * (z_t - z_down);
        }
        charpose_apply(&a, &posed, 90.0f);
        charmap_center_of_mass(&a, &m, &com, &total);
        CHECK(fabsf((up.z - com.z) - drop) < 1e-4f && fabsf(com.x) < 1e-5f, "%s: braços abaixados: o centro desce %.4f m (pela conta das massas dos braços: %.4f)", label,
              up.z - com.z, drop);
        // a role without a bone gives its mass to the one above: no hands, the forearm carries them
        charmap_set_role(&m, CR_HAND_L, "", "", 0, 0);
        charmap_set_role(&m, CR_HAND_R, "", "", 0, 0);
        charmass_preset_human(&m);
        CHECK(fabsf(m.roles[CR_FOREARM_L].mass - 0.022f) < 1e-6f && m.roles[CR_HAND_L].mass == 0.0f, "%s: sem o osso da mão a massa dela vai para o antebraço (%.4f)", label,
              m.roles[CR_FOREARM_L].mass);
        armature_free(&a);
    }
    CHECK(charmass_segment(CR_INDEX2_L) == CR_HAND_L && charmass_segment(CR_TOE_R) == CR_FOOT_R && charmass_segment(CR_FOREARM_TWIST_R) == CR_FOREARM_R &&
              charmass_segment(CR_NECK1) == CR_HEAD && charmass_segment(CR_CLAVICLE_L) == CR_CHEST && charmass_segment(CR_ROOT) == CR_NONE,
          "dedos contam para a mão, ponta do pé para o pé, torção para o membro, pescoço para a cabeça, clavícula para o peito");
}

// Masses from the volume of the mesh: boxes of known volume on each bone.
static void test_am3_mesh(void) {
    printf("AM3: massas pelo volume da malha\n");
    static Scene s;
    static CharMap m;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    while (a->bone_count > 0) { // start from no bones
        a->bones[0].select = true;
        armature_delete_selected(a);
    }
    static const char* const names[4] = { "Hips", "Chest", "Head", "Extra" };
    static const float half[4] = { 0.2f, 0.3f, 0.1f, 0.1f }; // boxes of 0.4, 0.6, 0.2 and 0.2 m
    int prev = -1;
    for (int i = 0; i < 4; i++) {
        int b = armature_add_bone(a, names[i], v3(0, 0, (float)i), v3(0, 0, (float)i + 1.0f));
        if (prev >= 0) armature_set_bone_parent(a, b, prev, false);
        prev = i < 3 ? b : prev;
    }
    armature_update(a);
    charmap_clear(&m);
    charmap_set_role(&m, CR_HIPS, "Hips", "", 1, CSRC_MANUAL);
    charmap_set_role(&m, CR_CHEST, "Chest", "", 1, CSRC_MANUAL);
    charmap_set_role(&m, CR_HEAD, "Head", "", 1, CSRC_MANUAL);
    int mi = scene_alloc_mesh(&s);
    Mesh* mesh = &s.meshes[mi];
    for (int i = 0; i < 4; i++) add_box_faces(mesh, v3(0, 0, (float)i + 0.5f), half[i]);
    mesh_rebuild(mesh);
    mesh->refcount = 1;
    for (int i = 0; i < 4; i++) {
        int g = mesh_vgroup_add(mesh, names[i]);
        for (uint32_t v = 0; v < 8; v++) mesh->vgroups[g].w[(uint32_t)i * 8 + v] = 1.0f;
    }
    double vol[CR_COUNT];
    memset(vol, 0, sizeof vol);
    charmass_mesh_volumes(a, &m, mesh, vol);
    // "Extra" has no role: its box (a child of Head) counts for the head
    double v_hips = 0.4 * 0.4 * 0.4, v_chest = 0.6 * 0.6 * 0.6, v_head = 2.0 * 0.2 * 0.2 * 0.2, v_all = v_hips + v_chest + v_head;
    CHECK(fabs(vol[CR_HIPS] - v_hips) < 1e-6 && fabs(vol[CR_CHEST] - v_chest) < 1e-6 && fabs(vol[CR_HEAD] - v_head) < 1e-6,
          "volume por papel: quadril %.5f, peito %.5f, cabeça com o osso sem papel abaixo dela %.5f m3 (caixas de %.3f, %.3f e 2 x %.3f)", vol[CR_HIPS], vol[CR_CHEST],
          vol[CR_HEAD], v_hips, v_chest, 0.008);
    bool ok = charmass_from_volumes(&m, vol);
    CHECK(ok && m.mass_source == CMS_MESH && fabs(m.roles[CR_HIPS].mass - v_hips / v_all) < 1e-5 && fabs(m.roles[CR_CHEST].mass - v_chest / v_all) < 1e-5 &&
              fabs(m.roles[CR_HEAD].mass - v_head / v_all) < 1e-5,
          "massas pela malha: quadril %.4f, peito %.4f, cabeça %.4f do total (esperado %.4f, %.4f, %.4f)", m.roles[CR_HIPS].mass, m.roles[CR_CHEST].mass,
          m.roles[CR_HEAD].mass, v_hips / v_all, v_chest / v_all, v_head / v_all);
    // a vertex shared by two bones splits its volume by the weights; a mesh without volume changes nothing
    double zero[CR_COUNT];
    memset(zero, 0, sizeof zero);
    static CharMap keep;
    keep = m;
    CHECK(!charmass_from_volumes(&m, zero) && m.roles[CR_HIPS].mass == keep.roles[CR_HIPS].mass, "malha sem volume: as massas ficam como estavam");
    int g_h = mesh_vgroup_find(mesh, "Hips"), g_c = mesh_vgroup_find(mesh, "Chest");
    for (uint32_t v = 0; v < 8; v++) mesh->vgroups[g_c].w[v] = 1.0f, mesh->vgroups[g_h].w[v] = 1.0f; // the hips box: half each
    memset(vol, 0, sizeof vol);
    charmass_mesh_volumes(a, &m, mesh, vol);
    CHECK(fabs(vol[CR_HIPS] - 0.5 * v_hips) < 1e-6 && fabs(vol[CR_CHEST] - (v_chest + 0.5 * v_hips)) < 1e-6, "vértices com dois pesos iguais dividem o volume ao meio (%.5f e %.5f)",
          vol[CR_HIPS], vol[CR_CHEST]);
    scene_clear(&s);
}

// The center of mass on every frame of the animated human rig of the regression (the file is only read).
static void test_am3_frames(void) {
    printf("AM3: centro de massa por quadro (o rig humano animado da regressão)\n");
    static Scene s;
    static CharMap m;
    CharAnalysis rep;
    View3D v;
    view3d_init(&v);
    char file[600], err[256] = "";
    am_path(file, sizeof file, "humano", ".tlend");
    bool ok = scene_load_file(&s, &v, file, err, sizeof err);
    CHECK(ok, "abrir %s (%s)", file, err);
    if (!ok) return;
    int rig = -1;
    for (int i = 0; i < s.object_count; i++) {
        const Armature* a = object_armature(&s, &s.objects[i]);
        if (a && a->autorig_rig) rig = i;
    }
    Armature* a = rig >= 0 ? object_armature(&s, &s.objects[rig]) : NULL;
    ok = a && charmap_analyze(a, NULL, &m, &rep) && charmass_preset_human(&m) > 0;
    CHECK(ok && a->charmap == NULL, "rig da regressão analisado sem tocar no arquivo nem na armature");
    if (ok) {
        // the limit: the center stays inside the box of the rig's deforming bones at rest, grown by 0.5 m (the keys
        // move the controls by decimeters)
        vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
        for (int b = 0; b < a->bone_count; b++) {
            if (!a->bones[b].deform) continue;
            lo = v3_min(lo, v3_min(a->bones[b].head, a->bones[b].tail));
            hi = v3_max(hi, v3_max(a->bones[b].head, a->bones[b].tail));
        }
        vec3 first = v3(0, 0, 0), cmin = v3(1e30f, 1e30f, 1e30f), cmax = v3(-1e30f, -1e30f, -1e30f);
        int inside = 0, frames = 0;
        float worst_step = 0.0f;
        vec3 prev = v3(0, 0, 0);
        for (int f = 1; f <= 20; f++) {
            s.frame_current = f;
            anim_evaluate_scene(&s, (float)f);
            scene_update_world(&s);
            vec3 com;
            float total;
            if (!charmap_center_of_mass(a, &m, &com, &total)) continue;
            if (f == 1) first = com;
            else worst_step = fmaxf(worst_step, v3_len(v3_sub(com, prev)));
            prev = com;
            cmin = v3_min(cmin, com);
            cmax = v3_max(cmax, com);
            frames++;
            inside += com.x > lo.x - 0.5f && com.x < hi.x + 0.5f && com.y > lo.y - 0.5f && com.y < hi.y + 0.5f && com.z > lo.z - 0.5f && com.z < hi.z + 0.5f;
        }
        float height = hi.z - lo.z;
        CHECK(frames == 20 && inside == 20, "centro de massa calculado nos 20 quadros e sempre dentro da caixa do corpo (+0,5 m): %d de %d", inside, frames);
        CHECK(fabsf(first.x) < 0.01f && first.z > 0.45f * height + lo.z && first.z < 0.65f * height + lo.z,
              "no quadro 1 (descanso): centro no meio (x %.4f) e a %.1f%% da altura do rig (%.3f m de %.3f)", first.x, 100.0f * (first.z - lo.z) / height, first.z, height);
        printf("    quadro 1: (%.4f %.4f %.4f); nos 20 quadros x de %.3f a %.3f, y de %.3f a %.3f, z de %.3f a %.3f; maior passo entre quadros %.4f m\n", first.x, first.y,
               first.z, cmin.x, cmax.x, cmin.y, cmax.y, cmin.z, cmax.z, worst_step);
    }
    scene_clear(&s);
}

static void test_am3_files(void) {
    printf("AM3: limites e massas no .tlmap e no .tlend\n");
    static Scene s, t;
    static CharMap m, back;
    CharAnalysis rep;
    char err[256] = "", why[120];
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_HUMAN_SIMPLE, v3(0, 0, 0));
    Armature* ma = object_armature(&s, &s.objects[meta]);
    charmap_analyze(ma, NULL, &m, &rep);
    charpose_update(ma, &m);
    int limits = charlimit_preset_human(&m), masses = charmass_preset_human(&m);
    m.roles[CR_SHIN_L].lim_max[CLIM_FLEX] = 1.25f; // an edited range
    bool ok = charmap_save_file(&m, "am_teste_lim.tlmap", err, sizeof err) && charmap_load_file(&back, "am_teste_lim.tlmap", err, sizeof err);
    CHECK(ok && am_maps_equal(&m, &back, why, sizeof why) && limits > 0 && masses > 0, ".tlmap: %d limites e %d massas voltam iguais %s %s", limits, masses, why, err);
    remove("am_teste_lim.tlmap");
    CharMap* am = armature_charmap_ensure(ma);
    if (am) *am = m;
    View3D v;
    view3d_init(&v);
    ok = am && scene_save_file(&s, &v, "am_teste_lim.tlend", err, sizeof err) && scene_load_file(&t, &v, "am_teste_lim.tlend", err, sizeof err);
    CHECK(ok, "salvar e abrir o .tlend com limites e massas (%s)", err);
    if (ok) {
        const Armature* ta = object_armature(&t, &t.objects[meta]);
        CHECK(ta && ta->charmap && am_maps_equal(&m, ta->charmap, why, sizeof why), ".tlend: limites e massas voltam iguais %s", why);
        scene_clear(&t);
    }
    remove("am_teste_lim.tlend");
    scene_clear(&s);
}

static void test_am3_all(void) {
    test_am3_limits();
    test_am3_rig();
    test_am3_mass();
    test_am3_mesh();
    test_am3_frames();
    test_am3_files();
}

static void test_am_all(void) {
    test_am1_all();
    test_am2_all();
    test_am3_all();
    test_am_regress(false);
}
