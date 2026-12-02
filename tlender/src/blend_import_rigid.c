// .blend importer: Blender's Rigid Body World (Scene.rigidbody_world), the bodies (Object.rigidbody_object) and the
// constraints (Object.rigidbody_constraint on empties) as Tlender's rigidbody.h data. Only the objects in the world's
// collections count, as in Blender. The numbers of the DNA differ from the ones of the RNA (and of Tlender's enums) in
// a few places, read from DNA_rigidbody_types.h and checked against files saved by each Blender (tests/test_rigid.c).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blend_import_internal.h"
#include "rigidbody.h"
#include "scene.h"

// RigidBodyOb.flag
enum { RBO_KINEMATIC = 1 << 0, RBO_DEACTIVATION = 1 << 3, RBO_START_DEACTIVATED = 1 << 4, RBO_DISABLED = 1 << 5,
       RBO_MARGIN = 1 << 6, RBO_DEFORM = 1 << 7 };
// RigidBodyCon.flag
enum { RBC_F_ENABLED = 1 << 0, RBC_F_DISABLE_COLLISIONS = 1 << 2, RBC_F_BREAKING = 1 << 3, RBC_F_OVERRIDE = 1 << 4,
       RBC_F_LIMIT0 = 1 << 5,   // lin x, y, z, ang x, y, z: bits 5..10
       RBC_F_SPRING_LIN = 1 << 11, // x, y, z: 11..13
       RBC_F_MOTOR_LIN = 1 << 14, RBC_F_MOTOR_ANG = 1 << 15,
       RBC_F_SPRING_ANG = 1 << 16 }; // x, y, z: 16..18
// RigidBodyWorld.flag
enum { RBW_MUTED = 1 << 0, RBW_SPLIT_IMPULSE = 1 << 2 };

static const char* const AXIS_DNA[RBC_AXES] = { "lin_x", "lin_y", "lin_z", "ang_x", "ang_y", "ang_z" };

// eRigidBody_MeshSource: BASE 0, DEFORM 1, FINAL 2 (as Tlender's; measured).
int bi_rigid_mesh_source(int dna) { return dna >= 0 && dna <= 2 ? dna : RB_SOURCE_DEFORM; }
// eRigidBodyCon_Type keeps Bullet's numbers (measured): POINT 0, HINGE 1, SLIDER 3, 6DOF 5, 6DOF_SPRING 6, FIXED 8,
// PISTON 9, MOTOR 11 (2, 4, 7 and 10 are Bullet types Blender doesn't offer).
int bi_rigid_con_type(int dna) {
    switch (dna) {
    case 0: return RBC_POINT;
    case 1: return RBC_HINGE;
    case 3: return RBC_SLIDER;
    case 5: return RBC_GENERIC;
    case 6: return RBC_GENERIC_SPRING;
    case 9: return RBC_PISTON;
    case 11: return RBC_MOTOR;
    default: return RBC_FIXED;
    }
}

// The objects of a collection (and its children), as ObInfo indices marked in `in`.
static void mark_collection(Ctx* c, BlendRef coll, bool* in, int depth) {
    if (!blend_ok(coll) || depth > 32) return;
    for (BlendRef co = blend_list_first(coll, "gobject"); blend_ok(co); co = blend_list_next(co)) {
        BlendRef ob = blend_deref(co, "ob");
        if (!blend_ok(ob)) continue;
        int i = ptrmap_get(&c->ob_map, ob.p);
        if (i >= 0) in[i] = true;
    }
    for (BlendRef ch = blend_list_first(coll, "children"); blend_ok(ch); ch = blend_list_next(ch))
        mark_collection(c, blend_deref(ch, "collection"), in, depth + 1);
}

static int tl_object(Ctx* c, BlendRef ob) {
    if (!blend_ok(ob)) return -1;
    int i = ptrmap_get(&c->ob_map, ob.p);
    return i >= 0 ? c->obs[i].tl : -1;
}

static void read_body(BlendRef rbo, RigidBodySettings* rb) {
    int type = blend_int(rbo, "type", 0);
    rigid_body_defaults(rb, type == 1 ? RB_PASSIVE : RB_ACTIVE);
    int flag = blend_int(rbo, "flag", 0);
    int shape = blend_int(rbo, "shape", RB_SHAPE_CONVEXH);
    rb->shape = (uint8_t)(shape >= 0 && shape < RB_SHAPE_COUNT ? shape : RB_SHAPE_CONVEXH);
    rb->mesh_source = (uint8_t)bi_rigid_mesh_source(blend_int(rbo, "mesh_source", 0));
    rb->enabled = !(flag & RBO_DISABLED);
    rb->kinematic = (flag & RBO_KINEMATIC) != 0;
    rb->use_margin = (flag & RBO_MARGIN) != 0;
    rb->use_deactivation = (flag & RBO_DEACTIVATION) != 0;
    rb->start_deactivated = (flag & RBO_START_DEACTIVATED) != 0;
    rb->use_deform = (flag & RBO_DEFORM) != 0;
    rb->mass = blend_float(rbo, "mass", 1.0f);
    rb->friction = blend_float(rbo, "friction", 0.5f);
    rb->restitution = blend_float(rbo, "restitution", 0.0f);
    rb->margin = blend_float(rbo, "margin", 0.04f);
    rb->linear_damping = blend_float(rbo, "lin_damping", 0.04f);
    rb->angular_damping = blend_float(rbo, "ang_damping", 0.1f);
    rb->deactivate_linear_velocity = blend_float(rbo, "lin_sleep_thresh", 0.4f);
    rb->deactivate_angular_velocity = blend_float(rbo, "ang_sleep_thresh", 0.5f);
    rb->collision_collections = (uint32_t)blend_int(rbo, "col_groups", 1) & 0xfffffu;
}

static void read_constraint(Ctx* c, BlendRef rbc, RigidConstraint* k) {
    rigid_constraint_defaults(k, bi_rigid_con_type(blend_int(rbc, "type", 1)));
    int flag = blend_int(rbc, "flag", RBC_F_ENABLED);
    k->enabled = (flag & RBC_F_ENABLED) != 0;
    k->disable_collisions = (flag & RBC_F_DISABLE_COLLISIONS) != 0;
    k->breakable = (flag & RBC_F_BREAKING) != 0;
    k->use_override_solver_iterations = (flag & RBC_F_OVERRIDE) != 0;
    k->solver_iterations = blend_int(rbc, "num_solver_iterations", 10);
    k->breaking_threshold = blend_float(rbc, "breaking_threshold", 10.0f);
    k->spring_type = blend_int(rbc, "spring_type", 1) ? 1 : 0;
    for (int a = 0; a < RBC_AXES; a++) {
        char m[48];
        k->use_limit[a] = (flag & (RBC_F_LIMIT0 << a)) != 0;
        snprintf(m, sizeof m, "limit_%s_lower", AXIS_DNA[a]);
        k->limit_lo[a] = blend_float(rbc, m, 0.0f);
        snprintf(m, sizeof m, "limit_%s_upper", AXIS_DNA[a]);
        k->limit_hi[a] = blend_float(rbc, m, 0.0f);
        k->use_spring[a] = (flag & (a < 3 ? RBC_F_SPRING_LIN << a : RBC_F_SPRING_ANG << (a - 3))) != 0;
        // spring_stiffness_x / spring_stiffness_ang_x
        snprintf(m, sizeof m, "spring_stiffness_%s", a < 3 ? AXIS_DNA[a] + 4 : AXIS_DNA[a]);
        k->spring_stiffness[a] = blend_float(rbc, m, 10.0f);
        snprintf(m, sizeof m, "spring_damping_%s", a < 3 ? AXIS_DNA[a] + 4 : AXIS_DNA[a]);
        k->spring_damping[a] = blend_float(rbc, m, 0.5f);
    }
    k->use_motor_lin = (flag & RBC_F_MOTOR_LIN) != 0;
    k->use_motor_ang = (flag & RBC_F_MOTOR_ANG) != 0;
    k->motor_lin_target_velocity = blend_float(rbc, "motor_lin_target_velocity", 1.0f);
    k->motor_ang_target_velocity = blend_float(rbc, "motor_ang_target_velocity", 1.0f);
    k->motor_lin_max_impulse = blend_float(rbc, "motor_lin_max_impulse", 1.0f);
    k->motor_ang_max_impulse = blend_float(rbc, "motor_ang_max_impulse", 1.0f);
    k->object1 = tl_object(c, blend_deref(rbc, "ob1"));
    k->object2 = tl_object(c, blend_deref(rbc, "ob2"));
}

void bi_rigid(Ctx* c) {
    BlendRef rbw = blend_deref(c->scene, "rigidbody_world");
    if (!blend_ok(rbw)) return;
    Scene* s = c->s;
    RigidWorld* w = &s->rigid;
    int wflag = blend_int(rbw, "flag", 0);
    w->enabled = !(wflag & RBW_MUTED);
    w->use_split_impulse = (wflag & RBW_SPLIT_IMPULSE) != 0;
    w->time_scale = blend_float(rbw, "time_scale", 1.0f);
    // RNA substeps_per_frame is the DNA steps_per_second (renamed in 2.91, when it became per frame)
    w->substeps = blend_int(rbw, "substeps_per_frame|steps_per_second", 10);
    if (c->f->version < 291) w->substeps = (w->substeps + 12) / 24; // 60 per second at 24 fps
    if (w->substeps < 1) w->substeps = 1;
    w->solver_iterations = blend_int(rbw, "num_solver_iterations", 10);
    BlendRef pc = blend_deref(blend_deref(rbw, "shared"), "pointcache");
    if (!blend_ok(pc)) pc = blend_deref(rbw, "pointcache");
    if (blend_ok(pc)) {
        w->frame_start = blend_int(pc, "startframe", 1);
        w->frame_end = blend_int(pc, "endframe", 250);
    }
    w->collection = -1;
    bool* in = bi_calloc((size_t)c->ob_count + 1, sizeof(bool));
    mark_collection(c, blend_deref(rbw, "group"), in, 0);
    for (int i = 0; i < c->ob_count; i++) {
        ObInfo* o = &c->obs[i];
        if (o->tl < 0 || !in[i]) continue;
        BlendRef rbo = blend_deref(o->ob, "rigidbody_object");
        if (!blend_ok(rbo)) continue;
        read_body(rbo, &s->objects[o->tl].rigid);
        c->imp->rigid_bodies++;
    }
    memset(in, 0, ((size_t)c->ob_count + 1) * sizeof(bool));
    mark_collection(c, blend_deref(rbw, "constraints"), in, 0);
    for (int i = 0; i < c->ob_count; i++) {
        ObInfo* o = &c->obs[i];
        if (o->tl < 0 || !in[i]) continue;
        BlendRef rbc = blend_deref(o->ob, "rigidbody_constraint");
        if (!blend_ok(rbc)) continue;
        RigidConstraint k;
        read_constraint(c, rbc, &k);
        { // Tlender's chain link joint, kept in the helper's properties (blend_export_rigid.c)
            BlendRef props = blend_deref(blend_member(o->ob, "id"), "properties");
            if (bi_idprop_number(bi_idprop_child(props, "_tl_chain_link"), 0.0) != 0.0) {
                k.chain_link = true;
                k.chain_st = (float)bi_idprop_number(bi_idprop_child(props, "_tl_chain_st"), 0.0);
                k.chain_hole = (float)bi_idprop_number(bi_idprop_child(props, "_tl_chain_hole"), 0.0);
                k.chain_tip = (float)bi_idprop_number(bi_idprop_child(props, "_tl_chain_tip"), 0.0);
            }
        }
        int idx = rigid_constraint_add(s, k.type, k.object1, k.object2, mat4_identity());
        if (idx < 0) continue;
        k.owner = o->tl;
        k.frame = mat4_identity(); // the owner's rest matrix (rigidbody.c reads it when the simulation starts)
        k.group = 0;
        s->rigid.constraints[idx] = k;
        c->imp->rigid_constraints++;
    }
    free(in);
    w->revision++;
}
