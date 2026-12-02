// .blend exporter: Tlender's rigid bodies as Blender's Rigid Body World (the inverse of blend_import_rigid.c, same
// numbers). The templates have no instance: RigidBodyOb, RigidBodyCon, RigidBodyWorld(_Shared) and the PointCache are
// new zeroed structs with the members Blender reads set. Blender keeps one constraint per empty object: constraints
// without an exported owner (the glue of a fracture) get a hidden helper empty at their frame.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blend_export_internal.h"
#include "rigidbody.h"
#include "scene.h"

static int dna_mesh_source(int tl) { return tl; } // the same numbers (blend_import_rigid.c)
static int dna_con_type(int tl) { // Bullet's numbers (blend_import_rigid.c)
    static const int dna[RBC_TYPE_COUNT] = { [RBC_FIXED] = 8, [RBC_POINT] = 0, [RBC_HINGE] = 1, [RBC_SLIDER] = 3, [RBC_PISTON] = 9,
                                            [RBC_GENERIC] = 5, [RBC_GENERIC_SPRING] = 6, [RBC_MOTOR] = 11 };
    return tl >= 0 && tl < RBC_TYPE_COUNT ? dna[tl] : 8;
}

static bool exported(const Exp* e, int object) {
    return object >= 0 && object < e->s->object_count && e->export_ob[object];
}

static bool body_exported(const Exp* e, int object) {
    return exported(e, object) && e->s->objects[object].rigid.type != RB_NONE;
}

static bool any_body(const Exp* e) {
    for (int i = 0; i < e->s->object_count; i++)
        if (body_exported(e, i)) return true;
    return false;
}

// The constraint the empty `index` shows (-1).
static int constraint_of(const Exp* e, int index) {
    const RigidWorld* w = &e->s->rigid;
    for (int k = 0; k < w->constraint_count; k++)
        if (w->constraints[k].owner == index) return k;
    return -1;
}

// A constraint is written when one of its bodies is (Blender allows one side empty: pinned to the world).
static bool con_exported(const Exp* e, const RigidConstraint* c) {
    return body_exported(e, c->object1) || body_exported(e, c->object2);
}

static uint64_t ob_ref(const Exp* e, int object) { return body_exported(e, object) ? e->ob_addr[object] : 0; }

static void mat_to_quat(const float m[16], float q[4]) { // rotation of a column-major matrix (scale removed), w first
    float c[3][3];
    for (int j = 0; j < 3; j++) {
        float l = sqrtf(m[j * 4] * m[j * 4] + m[j * 4 + 1] * m[j * 4 + 1] + m[j * 4 + 2] * m[j * 4 + 2]);
        for (int i = 0; i < 3; i++) c[j][i] = l > 1e-12f ? m[j * 4 + i] / l : (float)(i == j);
    }
    float tr = c[0][0] + c[1][1] + c[2][2];
    if (tr > 0) {
        float s = sqrtf(tr + 1.0f) * 2.0f;
        q[0] = 0.25f * s, q[1] = (c[1][2] - c[2][1]) / s, q[2] = (c[2][0] - c[0][2]) / s, q[3] = (c[0][1] - c[1][0]) / s;
    } else if (c[0][0] > c[1][1] && c[0][0] > c[2][2]) {
        float s = sqrtf(1.0f + c[0][0] - c[1][1] - c[2][2]) * 2.0f;
        q[0] = (c[1][2] - c[2][1]) / s, q[1] = 0.25f * s, q[2] = (c[1][0] + c[0][1]) / s, q[3] = (c[2][0] + c[0][2]) / s;
    } else if (c[1][1] > c[2][2]) {
        float s = sqrtf(1.0f + c[1][1] - c[0][0] - c[2][2]) * 2.0f;
        q[0] = (c[2][0] - c[0][2]) / s, q[1] = (c[1][0] + c[0][1]) / s, q[2] = 0.25f * s, q[3] = (c[2][1] + c[1][2]) / s;
    } else {
        float s = sqrtf(1.0f + c[2][2] - c[0][0] - c[1][1]) * 2.0f;
        q[0] = (c[0][1] - c[1][0]) / s, q[1] = (c[2][0] + c[0][2]) / s, q[2] = (c[2][1] + c[1][2]) / s, q[3] = 0.25f * s;
    }
}

static void write_body(Exp* e, BwRef ob, int index) {
    const Object* o = &e->s->objects[index];
    const RigidBodySettings* rb = &o->rigid;
    BwRef r = bw_new(&e->w, "RigidBodyOb", 1);
    if (!bw_ok(r)) return;
    bw_set_i(r, "type", rb->type == RB_PASSIVE ? 1 : 0);
    bw_set_i(r, "shape", rb->shape);
    bw_set_i(r, "mesh_source", dna_mesh_source(rb->mesh_source));
    int flag = (1 << 1) | (1 << 2); // NEEDS_VALIDATE, NEEDS_RESHAPE (as a new body)
    flag |= rb->kinematic ? 1 << 0 : 0;
    flag |= rb->use_deactivation ? 1 << 3 : 0;
    flag |= rb->start_deactivated ? 1 << 4 : 0;
    flag |= rb->enabled ? 0 : 1 << 5;
    flag |= rb->use_margin ? 1 << 6 : 0;
    flag |= rb->use_deform ? 1 << 7 : 0;
    bw_set_i(r, "flag", flag);
    bw_set_i(r, "col_groups", rb->collision_collections ? rb->collision_collections : 1u);
    bw_set_f(r, "mass", rb->mass);
    bw_set_f(r, "friction", rb->friction);
    bw_set_f(r, "restitution", rb->restitution);
    bw_set_f(r, "margin", rb->margin);
    bw_set_f(r, "lin_damping", rb->linear_damping);
    bw_set_f(r, "ang_damping", rb->angular_damping);
    bw_set_f(r, "lin_sleep_thresh", rb->deactivate_linear_velocity);
    bw_set_f(r, "ang_sleep_thresh", rb->deactivate_angular_velocity);
    mat4 m = object_matrix(o);
    float q[4];
    mat_to_quat(m.m, q);
    bw_set_fv(r, "orn", q, 4);
    bw_set_fv(r, "pos", &m.m[12], 3);
    bw_set_ptr(ob, "rigidbody_object", 0, r.addr);
}

static void write_con(Exp* e, BwRef ob, const RigidConstraint* c) {
    BwRef r = bw_new(&e->w, "RigidBodyCon", 1);
    if (!bw_ok(r)) return;
    bw_set_ptr(r, "ob1", 0, ob_ref(e, c->object1));
    bw_set_ptr(r, "ob2", 0, ob_ref(e, c->object2));
    bw_set_i(r, "type", dna_con_type(c->type));
    bw_set_i(r, "num_solver_iterations", c->solver_iterations);
    int flag = (c->enabled ? 1 : 0) | (1 << 1) | (c->disable_collisions ? 1 << 2 : 0) | (c->breakable ? 1 << 3 : 0) |
               (c->use_override_solver_iterations ? 1 << 4 : 0) | (c->use_motor_lin ? 1 << 14 : 0) |
               (c->use_motor_ang ? 1 << 15 : 0);
    static const char* const ax[RBC_AXES] = { "lin_x", "lin_y", "lin_z", "ang_x", "ang_y", "ang_z" };
    for (int a = 0; a < RBC_AXES; a++) {
        char m[48];
        if (c->use_limit[a]) flag |= 1 << (5 + a);
        if (c->use_spring[a]) flag |= a < 3 ? 1 << (11 + a) : 1 << (16 + a - 3);
        snprintf(m, sizeof m, "limit_%s_lower", ax[a]);
        bw_set_f(r, m, c->limit_lo[a]);
        snprintf(m, sizeof m, "limit_%s_upper", ax[a]);
        bw_set_f(r, m, c->limit_hi[a]);
        snprintf(m, sizeof m, "spring_stiffness_%s", a < 3 ? ax[a] + 4 : ax[a]);
        bw_set_f(r, m, c->spring_stiffness[a]);
        snprintf(m, sizeof m, "spring_damping_%s", a < 3 ? ax[a] + 4 : ax[a]);
        bw_set_f(r, m, c->spring_damping[a]);
    }
    bw_set_i(r, "flag", flag);
    bw_set_f(r, "breaking_threshold", c->breaking_threshold);
    bw_set_i(r, "spring_type", c->spring_type ? 1 : 0);
    bw_set_f(r, "motor_lin_target_velocity", c->motor_lin_target_velocity);
    bw_set_f(r, "motor_ang_target_velocity", c->motor_ang_target_velocity);
    bw_set_f(r, "motor_lin_max_impulse", c->motor_lin_max_impulse);
    bw_set_f(r, "motor_ang_max_impulse", c->motor_ang_max_impulse);
    bw_set_ptr(ob, "rigidbody_constraint", 0, r.addr);
}

void exp_write_rigid_object(Exp* e, BwRef ob, int index) {
    bw_set_group(&e->w, ob);
    bw_set_ptr(ob, "rigidbody_object", 0, 0);
    bw_set_ptr(ob, "rigidbody_constraint", 0, 0);
    if (body_exported(e, index) && object_has_mesh(&e->s->objects[index])) write_body(e, ob, index);
    int k = constraint_of(e, index);
    if (k >= 0 && con_exported(e, &e->s->rigid.constraints[k])) write_con(e, ob, &e->s->rigid.constraints[k]);
}

// After the objects, before the collections: the helper empties of the constraints nobody shows.
void exp_write_rigid_helpers(Exp* e) {
    const RigidWorld* w = &e->s->rigid;
    if (!any_body(e)) return;
    free(e->rb_helper);
    e->rb_helper = calloc((size_t)(w->constraint_count > 0 ? w->constraint_count : 1), sizeof *e->rb_helper);
    if (!e->rb_helper) return;
    for (int k = 0; k < w->constraint_count; k++) {
        const RigidConstraint* c = &w->constraints[k];
        if (!con_exported(e, c) || (exported(e, c->owner) && constraint_of(e, c->owner) == k)) continue;
        BwRef cob = bw_clone_id(&e->w, "OBTplEmpty", "Object.adt Object.pose Object.modifiers Object.constraints "
                                                     "Object.mat Object.matbits Object.parent Object.rigidbody_object "
                                                     "Object.rigidbody_constraint",
                                NULL, NULL);
        if (!bw_ok(cob)) return;
        char name[64];
        snprintf(name, sizeof name, "RigidBodyConstraint.%04d", k);
        bw_set_id_name(cob, "OB", name);
        mat4 f = c->owner >= 0 && c->owner < e->s->object_count ? object_matrix(&e->s->objects[c->owner]) : c->frame;
        vec3 loc, scale;
        mat4 rot;
        mat4_decompose(f, &loc, &rot, &scale);
        vec3 eul = mat4_to_euler_xyz(rot);
        float one[3] = { 1, 1, 1 };
        bw_set_fv(cob, "loc", &loc.x, 3);
        bw_set_fv(cob, "rot", &eul.x, 3);
        bw_set_fv(cob, "size|scale", one, 3);
        bw_set_i(cob, "partype", 0);
        bw_set_i(cob, "empty_drawtype", 2);
        bw_set_f(cob, "empty_drawsize", 0.1f);
        write_con(e, cob, c);
        if (c->chain_link) { // Tlender's chain link joint (Blender keeps the properties; it simulates the Euler limits)
            static const char* const names[] = { "_tl_chain_link", "_tl_chain_st", "_tl_chain_hole", "_tl_chain_tip" };
            double vals[4] = { 1.0, c->chain_st, c->chain_hole, c->chain_tip };
            bw_set_ptr(bw_member(cob, "id"), "properties", 0, exp_double_props(e, names, vals, 4));
        }
        bw_set_i(bw_member(cob, "id"), "us", 1);
        if (e->extra_count == e->extra_cap) {
            e->extra_cap = e->extra_cap ? e->extra_cap * 2 : 8;
            e->extra_ob = realloc(e->extra_ob, sizeof *e->extra_ob * (size_t)e->extra_cap);
        }
        e->extra_ob[e->extra_count++] = cob.addr;
        e->rb_helper[k] = cob.addr;
    }
}

static uint64_t write_group(Exp* e, const char* name, bool constraints) {
    const Scene* s = e->s;
    BwRef gr = bw_clone_id(&e->w, "GRTplColl", "Collection.gobject Collection.children", NULL, NULL);
    if (!bw_ok(gr)) return 0;
    bw_set_id_name(gr, "GR", name);
    int n = 0;
    if (!constraints) {
        for (int i = 0; i < s->object_count; i++) {
            if (!body_exported(e, i) || !object_has_mesh(&s->objects[i])) continue;
            BwRef co = exp_proto(e, "CollectionObject", NULL);
            bw_set_ptr(co, "ob", 0, e->ob_addr[i]);
            bw_list_append(gr, "gobject", co);
            n++;
        }
    } else {
        for (int k = 0; k < s->rigid.constraint_count; k++) {
            const RigidConstraint* c = &s->rigid.constraints[k];
            if (!con_exported(e, c)) continue;
            uint64_t ob = e->rb_helper && e->rb_helper[k] ? e->rb_helper[k]
                        : exported(e, c->owner) && constraint_of(e, c->owner) == k ? e->ob_addr[c->owner] : 0;
            if (!ob) continue;
            BwRef co = exp_proto(e, "CollectionObject", NULL);
            bw_set_ptr(co, "ob", 0, ob);
            bw_list_append(gr, "gobject", co);
            n++;
        }
    }
    bw_set_i(bw_member(gr, "id"), "us", 1);
    e->rep->rigid_constraints += constraints ? n : 0;
    e->rep->rigid_bodies += constraints ? 0 : n;
    return gr.addr;
}

// Before the scene (each collection is an ID of its own group).
void exp_write_rigid_collections(Exp* e) {
    e->rb_group = e->rb_constraints = 0;
    if (!any_body(e)) return;
    e->rb_group = write_group(e, "RigidBodyWorld", false);
    bool cons = false;
    for (int k = 0; k < e->s->rigid.constraint_count && !cons; k++) cons = con_exported(e, &e->s->rigid.constraints[k]);
    if (cons) e->rb_constraints = write_group(e, "RigidBodyConstraints", true);
}

// Inside write_scene, with the scene as the current group.
void exp_write_rigid_world(Exp* e, BwRef sc) {
    bw_set_group(&e->w, sc);
    bw_set_ptr(sc, "rigidbody_world", 0, 0);
    if (!e->rb_group) return;
    const RigidWorld* w = &e->s->rigid;
    BwRef r = bw_new(&e->w, "RigidBodyWorld", 1);
    if (!bw_ok(r)) return;
    bw_set_ptr(r, "group", 0, e->rb_group);
    bw_set_ptr(r, "constraints", 0, e->rb_constraints);
    bw_set_f(r, "ltime", (float)w->frame_start);
    bw_set_i(r, "substeps_per_frame|steps_per_second", w->substeps); // the DNA keeps the old name
    bw_set_i(r, "num_solver_iterations", w->solver_iterations);
    bw_set_i(r, "flag", (w->enabled ? 0 : 1) | (1 << 1) | (w->use_split_impulse ? 1 << 2 : 0)); // MUTED, NEEDS_REBUILD
    bw_set_f(r, "time_scale", w->time_scale);
    BwRef pc = bw_new(&e->w, "PointCache", 1);
    if (bw_ok(pc)) {
        bw_set_i(pc, "startframe", w->frame_start);
        bw_set_i(pc, "endframe", w->frame_end);
        bw_set_i(pc, "step", 1);
        bw_set_i(pc, "index", -1);
    }
    BwRef sh = bw_new(&e->w, "RigidBodyWorld_Shared", 1);
    if (bw_ok(sh) && bw_ok(pc)) {
        bw_list_append(sh, "ptcaches", pc);
        bw_set_ptr(sh, "pointcache", 0, pc.addr);
        bw_set_ptr(r, "shared", 0, sh.addr);
        // The deprecated members point to the same cache (Blender writes them for older versions)
        bw_set_ptr(r, "pointcache", 0, pc.addr);
        BwRef lb = bw_member(r, "ptcaches");
        bw_set_ptr(lb, "first", 0, pc.addr);
        bw_set_ptr(lb, "last", 0, pc.addr);
    }
    bw_set_ptr(sc, "rigidbody_world", 0, r.addr);
}
