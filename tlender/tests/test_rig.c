// Rig primitives tests (included by test_core.c; `tlender_tests rig` runs only these): every new constraint against
// Blender's matrices (tools/rig_reference.py), constraint spaces, driver variables against Blender's values, the
// expression compiler (precedence, Python's semantics, errors), dependency cycles, Spline IK, the dirty flags of the
// graph, object constraints and .tlend v14. `tlender_tests bench-rig` times a large synthetic rig.
#include "mech_rig.h"
#include "rig.h"
#include "test_rig_ref.h"

static const float* rig_ref(const char* name) {
    static float m[16];
    for (size_t i = 0; i < sizeof RIG_REF_MAT / sizeof RIG_REF_MAT[0]; i++)
        if (strcmp(RIG_REF_MAT[i].name, name) == 0) {
            for (int k = 0; k < 16; k++) m[k] = (float)RIG_REF_MAT[i].m[k];
            return m;
        }
    return NULL;
}

static float rig_ref_var(const char* name) {
    for (size_t i = 0; i < sizeof RIG_REF_VAR / sizeof RIG_REF_VAR[0]; i++)
        if (strcmp(RIG_REF_VAR[i].name, name) == 0) return (float)RIG_REF_VAR[i].v;
    return NAN;
}

static vec3 v3_from_col(mat4 m, int c) { return v3(m.m[c * 4], m.m[c * 4 + 1], m.m[c * 4 + 2]); }

static float mat_diff(mat4 a, const float* b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b[i]));
    return d;
}

// The armature of tools/rig_reference.py: bones P, Q, O and C (child of Q) posed, and the empty E.
typedef struct RigRef {
    Scene s;
    int arm, empty;
    Armature* a;
    int P, Q, O, C;
} RigRef;

static void quat_euler(vec3 e, float q[4]) { quat_from_mat4(mat4_euler_xyz(e), q); }

static void rig_ref_setup(RigRef* r, bool arm_xform) {
    Scene* s = &r->s;
    scene_init_empty(s);
    r->arm = scene_add_armature(s, v3(0, 0, 0));
    scene_rename_object(s, r->arm, "Arm");
    r->empty = scene_add_empty(s, v3(2.0f, -1.0f, 0.5f));
    scene_rename_object(s, r->empty, "E");
    s->objects[r->empty].rot = v3(0.2f, -0.4f, 0.6f);
    s->objects[r->empty].scale = v3(1.0f, 2.0f, 1.0f);
    if (arm_xform) {
        s->objects[r->arm].loc = v3(1.0f, 2.0f, 3.0f);
        s->objects[r->arm].rot = v3(0.3f, 0.2f, 0.1f);
        s->objects[r->arm].scale = v3(1.5f, 1.5f, 1.5f);
    }
    Armature* a = r->a = object_armature(s, &s->objects[r->arm]);
    armature_rename_bone(a, 0, "P");
    a->bones[0].head = v3(0.2f, -0.3f, 0.1f);
    a->bones[0].tail = v3(0.4f, 0.9f, 0.3f);
    a->bones[0].roll = 0.3f;
    r->P = 0;
    r->Q = armature_add_bone(a, "Q", v3(-0.5f, 0.2f, 0.0f), v3(-0.5f, 0.2f, 1.2f));
    r->O = armature_add_bone(a, "O", v3(1.0f, 0.5f, -0.2f), v3(1.3f, 0.6f, 0.8f));
    a->bones[r->O].roll = -0.4f;
    r->C = armature_add_bone(a, "C", v3(-0.5f, 0.2f, 1.2f), v3(-0.2f, 0.4f, 1.9f));
    a->bones[r->C].roll = 0.2f;
    a->bones[r->C].parent = r->Q;
    struct { int b; vec3 loc, rot, scale; } pose[4] = {
        { r->P, { 0.3f, 0.1f, -0.2f }, { 0.4f, -0.2f, 0.7f }, { 1.2f, 0.9f, 1.1f } },
        { r->Q, { -0.1f, 0.25f, 0.15f }, { -0.3f, 0.5f, 0.2f }, { 1, 1, 1 } },
        { r->O, { 0.1f, -0.2f, 0.3f }, { 0.2f, 0.1f, -0.3f }, { 1.1f, 1.3f, 0.8f } },
        { r->C, { 0.05f, 0.1f, 0.0f }, { 0.1f, 0.2f, 0.3f }, { 1, 1, 1 } },
    };
    for (int i = 0; i < 4; i++) {
        Bone* b = &a->bones[pose[i].b];
        b->loc = pose[i].loc;
        quat_euler(pose[i].rot, b->quat);
        b->scale = pose[i].scale;
    }
    scene_update_world(s);
}

static BoneConstraint* rig_ref_con(RigRef* r, int bone, int type, const char* target_obj, const char* target) {
    Bone* b = &r->a->bones[bone];
    int k = bone_constraint_add(b, type);
    BoneConstraint* c = &b->cons[k];
    snprintf(c->target_obj, sizeof c->target_obj, "%s", target_obj ? target_obj : "");
    snprintf(c->target, sizeof c->target, "%s", target ? target : "");
    return c;
}

static void rig_ref_check(RigRef* r, int bone, const char* name, bool world) {
    scene_update_world(&r->s);
    const float* ref = rig_ref(name);
    mat4 m = r->a->bones[bone].pose;
    if (world) m = mat4_mul(object_matrix(&r->s.objects[r->arm]), m);
    float d = ref ? mat_diff(m, ref) : 1e9f;
    CHECK(ref && d < 2e-4f, "%s igual ao Blender (diferença %.2e)", name, d);
}

static void test_rig_constraints_blender(void) {
    printf("rig: restrições contra as matrizes do Blender\n");
    RigRef r;
    rig_ref_setup(&r, false);
    rig_ref_check(&r, r.P, "fk_P", false);
    rig_ref_check(&r, r.Q, "fk_Q", false);
    rig_ref_check(&r, r.O, "fk_O", false);
    rig_ref_check(&r, r.C, "fk_C", false);
    scene_clear(&r.s);

    // Child Of
    rig_ref_setup(&r, false);
    BoneConstraint* c = rig_ref_con(&r, r.O, CON_CHILD_OF, "", "P");
    CHECK(c->owner_space == CON_SPACE_POSE && c->target_space == CON_SPACE_WORLD && c->childof.set_inverse,
          "Child Of nasce como no Blender (pose / mundo, inverso pendente)");
    c->childof.set_inverse = false;
    rig_ref_check(&r, r.O, "childof_all", false);
    c->childof.channels = CHILDOF_LOC;
    rig_ref_check(&r, r.O, "childof_loc", false);
    scene_clear(&r.s);
    for (int xf = 0; xf < 2; xf++) {
        rig_ref_setup(&r, xf != 0);
        Bone* p = &r.a->bones[r.P];
        Bone saved = *p;
        p->loc = v3(0, 0, 0);
        quat_identity(p->quat);
        p->scale = v3(1, 1, 1);
        scene_update_world(&r.s);
        mat4 before = r.a->bones[r.O].pose;
        c = rig_ref_con(&r, r.O, CON_CHILD_OF, "", "P");
        scene_update_world(&r.s);
        CHECK(!c->childof.set_inverse && mat_diff(r.a->bones[r.O].pose, before.m) < 1e-5f,
              "Definir inverso mantém o osso no lugar");
        p->loc = saved.loc;
        memcpy(p->quat, saved.quat, sizeof p->quat);
        p->scale = saved.scale;
        rig_ref_check(&r, r.O, xf ? "childof_inverse_armxform" : "childof_inverse", false);
        scene_clear(&r.s);
    }
    rig_ref_setup(&r, true);
    c = rig_ref_con(&r, r.O, CON_CHILD_OF, "E", "");
    c->childof.set_inverse = false;
    rig_ref_check(&r, r.O, "childof_object_world", true);
    scene_clear(&r.s);

    // Armature
    rig_ref_setup(&r, false);
    c = rig_ref_con(&r, r.O, CON_ARMATURE, "", "");
    con_list_add(c, "P", 0.3f);
    con_list_add(c, "Q", 0.7f);
    rig_ref_check(&r, r.O, "armature_two", false);
    con_list_remove(c, 1);
    c->list.weight[0] = 0.4f;
    rig_ref_check(&r, r.O, "armature_partial", false);
    scene_clear(&r.s);

    // Transformation
    rig_ref_setup(&r, false);
    c = rig_ref_con(&r, r.O, CON_TRANSFORMATION, "", "P");
    c->owner_space = c->target_space = CON_SPACE_LOCAL;
    constraint_xform_set_mode(c, 1, 0);
    c->xform.from_min[0] = TL_DEG2RAD(-90.0f);
    c->xform.from_max[0] = TL_DEG2RAD(90.0f);
    c->xform.to_min[2] = 0.0f;
    c->xform.to_max[2] = 2.0f;
    c->xform.map[2] = 0;
    rig_ref_check(&r, r.O, "transform_rot_loc_local", false);
    scene_clear(&r.s);
    rig_ref_setup(&r, false);
    c = rig_ref_con(&r, r.O, CON_TRANSFORMATION, "", "P");
    constraint_xform_set_mode(c, 0, 1);
    c->xform.from_max[0] = 1.0f;
    c->xform.to_max[2] = TL_DEG2RAD(90.0f);
    c->xform.map[2] = 0;
    rig_ref_check(&r, r.O, "transform_loc_rot_world", false);
    scene_clear(&r.s);
    rig_ref_setup(&r, false);
    c = rig_ref_con(&r, r.O, CON_TRANSFORMATION, "", "P");
    c->owner_space = c->target_space = CON_SPACE_LOCAL;
    constraint_xform_set_mode(c, 2, 2);
    c->xform.from_min[1] = 0.5f;
    c->xform.from_max[1] = 1.0f;
    c->xform.to_min[0] = 1.0f;
    c->xform.to_max[0] = 3.0f;
    c->xform.map[0] = 1;
    c->xform.extrapolate = true;
    rig_ref_check(&r, r.O, "transform_scale_extrap", false);
    scene_clear(&r.s);

    // Track To / Locked Track
    struct { int type, track, up; bool tz; float ht; const char* name; } tracks[] = {
        { CON_TRACK_TO, 5, 1, false, 0.5f, "trackto_default" },
        { CON_TRACK_TO, 1, 2, false, 0.0f, "trackto_y_upz" },
        { CON_TRACK_TO, 3, 1, true, 0.0f, "trackto_negx_targetz" },
        { CON_LOCKED_TRACK, 1, 2, false, 0.0f, "lockedtrack_default" },
        { CON_LOCKED_TRACK, 5, 0, false, 0.0f, "lockedtrack_negz_lockx" },
    };
    for (size_t i = 0; i < sizeof tracks / sizeof tracks[0]; i++) {
        rig_ref_setup(&r, false);
        c = rig_ref_con(&r, r.O, tracks[i].type, "", "P");
        if (i == 0) CHECK(c->track == 5 && c->xform.up == 1, "Track To nasce -Z / Y, como no Blender");
        c->track = tracks[i].track;
        c->xform.up = (uint8_t)tracks[i].up;
        c->xform.target_z = tracks[i].tz;
        c->head_tail = tracks[i].ht;
        rig_ref_check(&r, r.O, tracks[i].name, false);
        scene_clear(&r.s);
    }

    // Limit Distance
    struct { int mode; float d; const char* name; } dists[] = { { LIMITDIST_INSIDE, 0.5f, "limitdist_inside" },
                                                               { LIMITDIST_OUTSIDE, 3.0f, "limitdist_outside" },
                                                               { LIMITDIST_ON_SURFACE, 1.0f, "limitdist_onsurface" } };
    for (int i = 0; i < 3; i++) {
        rig_ref_setup(&r, false);
        c = rig_ref_con(&r, r.O, CON_LIMIT_DISTANCE, "", "P");
        c->dist.mode = (uint8_t)dists[i].mode;
        c->dist.distance = dists[i].d;
        rig_ref_check(&r, r.O, dists[i].name, false);
        scene_clear(&r.s);
    }
    rig_ref_setup(&r, false);
    c = rig_ref_con(&r, r.O, CON_LIMIT_DISTANCE, "", "P");
    mat4 before = r.a->bones[r.O].pose;
    scene_update_world(&r.s);
    CHECK(c->dist.distance > 0.0f && mat_diff(r.a->bones[r.O].pose, before.m) < 1e-5f,
          "Limitar distância guarda a distância atual na primeira avaliação (%.3f)", c->dist.distance);
    scene_clear(&r.s);

    // Maintain Volume
    rig_ref_setup(&r, false);
    c = rig_ref_con(&r, r.O, CON_MAINTAIN_VOLUME, "", "");
    rig_ref_check(&r, r.O, "volume_world", false);
    scene_clear(&r.s);
    rig_ref_setup(&r, false);
    c = rig_ref_con(&r, r.O, CON_MAINTAIN_VOLUME, "", "");
    c->owner_space = CON_SPACE_LOCAL;
    c->vol.free_axis = 0;
    c->vol.mode = VOLUME_UNIFORM;
    c->volume = 1.5f;
    rig_ref_check(&r, r.O, "volume_local_uniform", false);
    scene_clear(&r.s);

    // Action
    struct { int mix; const char* name; } mixes[] = { { ACTMIX_BEFORE_SPLIT, "action_before_split" },
                                                       { ACTMIX_AFTER_FULL, "action_after_full" },
                                                       { ACTMIX_BEFORE_FULL, "action_before_full" } };
    for (int i = 0; i < 3; i++) {
        rig_ref_setup(&r, false);
        int act = scene_add_action(&r.s, "Act");
        Action* ac = scene_action(&r.s, act);
        float q[4];
        quat_euler(v3(0, 0, 0.6f), q);
        float v1[10] = { 0, 0.5f, 0.2f, q[1], q[2], q[3], 1, 1.5f, 1, q[0] };
        for (int ch = 0; ch < 10; ch++) {
            FCurve* cu = action_ensure_curve(ac, "O", ch, NULL);
            fcurve_insert_ex(cu, 1.0f, anim_channel_default(ch), INTERP_LINEAR, KEYTYPE_KEYFRAME);
            fcurve_insert_ex(cu, 11.0f, v1[ch], INTERP_LINEAR, KEYTYPE_KEYFRAME);
        }
        c = rig_ref_con(&r, r.O, CON_ACTION, "", "P");
        CHECK(c->owner_space == CON_SPACE_LOCAL && c->act.mix == ACTMIX_BEFORE_SPLIT, "Action nasce local / antes (canais separados)");
        snprintf(c->act.action, sizeof c->act.action, "Act");
        c->act.channel = CONCH_LOC_X;
        c->target_space = CON_SPACE_LOCAL;
        c->act.min = 0.0f;
        c->act.max = 0.5f;
        c->act.frame_start = 1.0f;
        c->act.frame_end = 11.0f;
        c->act.mix = (uint8_t)mixes[i].mix;
        rig_ref_check(&r, r.O, mixes[i].name, false);
        scene_clear(&r.s);
    }

    // Spaces on the older constraints
    rig_ref_setup(&r, false);
    c = rig_ref_con(&r, r.O, CON_COPY_ROTATION, "", "P");
    c->owner_space = c->target_space = CON_SPACE_LOCAL;
    rig_ref_check(&r, r.O, "copyrot_local", false);
    scene_clear(&r.s);
    rig_ref_setup(&r, false);
    c = rig_ref_con(&r, r.C, CON_COPY_LOCATION, "", "P");
    c->owner_space = c->target_space = CON_SPACE_LOCAL_PARENT;
    rig_ref_check(&r, r.C, "copyloc_localparent", false);
    scene_clear(&r.s);
    rig_ref_setup(&r, true);
    c = rig_ref_con(&r, r.O, CON_COPY_LOCATION, "E", "");
    c->axis[1] = false;
    rig_ref_check(&r, r.O, "copyloc_object_world", true);
    scene_clear(&r.s);
    rig_ref_setup(&r, true);
    c = rig_ref_con(&r, r.C, CON_LIMIT_ROTATION, "", "");
    c->owner_space = CON_SPACE_POSE;
    c->axis[2] = true;
    c->min[2] = -0.1f;
    c->max[2] = 0.1f;
    rig_ref_check(&r, r.C, "limitrot_pose", false);
    scene_clear(&r.s);
}

// --- Drivers --------------------------------------------------------------------------------------------------------

static float driver_value(RigRef* r, int vtype, const char* bone0, const char* bone1, int obj1, int transform, int space,
                          int space1, int rot_mode) {
    Scene* s = &r->s;
    int p = rig_prop_add(s, r->arm, "", "d", PROP_FLOAT);
    s->rig.props[p].value = 0.0f;
    int d = rig_driver_add(s, r->arm, "", CH_PROP, "d");
    Driver* dr = &s->rig.drivers[d];
    dr->type = DRIVER_SUM;
    DriverVar* v = &dr->vars[0];
    v->type = vtype;
    v->rot_mode = rot_mode;
    v->t[0].object = r->arm;
    snprintf(v->t[0].bone, sizeof v->t[0].bone, "%s", bone0);
    v->t[0].transform = transform;
    v->t[0].space = space;
    v->t[1].object = obj1;
    snprintf(v->t[1].bone, sizeof v->t[1].bone, "%s", bone1 ? bone1 : "");
    v->t[1].space = space1;
    rig_touch(s);
    scene_update_world(s);
    const char* err = rig_driver_error(s, d);
    if (err) printf("    driver: %s\n", err);
    return s->rig.props[rig_prop_find(s, r->arm, "", "d")].value;
}

static void test_rig_driver_vars(void) {
    printf("rig: variáveis de driver contra o Blender\n");
    struct { const char* name; int type; const char* b0; const char* b1; int obj1; int tr, sp, sp1, rm; } cases[] = {
        { "var_P_rotx_world", DVAR_TRANSFORM, "P", NULL, -1, DT_ROT_X, DSPACE_WORLD, 0, DROT_EULER },
        { "var_P_rotx_transform", DVAR_TRANSFORM, "P", NULL, -1, DT_ROT_X, DSPACE_TRANSFORM, 0, DROT_EULER },
        { "var_P_rotx_local", DVAR_TRANSFORM, "P", NULL, -1, DT_ROT_X, DSPACE_LOCAL, 0, DROT_EULER },
        { "var_C_locy_local", DVAR_TRANSFORM, "C", NULL, -1, DT_LOC_Y, DSPACE_LOCAL, 0, DROT_EULER },
        { "var_C_locy_world", DVAR_TRANSFORM, "C", NULL, -1, DT_LOC_Y, DSPACE_WORLD, 0, DROT_EULER },
        { "var_P_scaleavg_world", DVAR_TRANSFORM, "P", NULL, -1, DT_SCALE_AVG, DSPACE_WORLD, 0, DROT_EULER },
        { "var_P_rotw_world_quat", DVAR_TRANSFORM, "P", NULL, -1, DT_ROT_W, DSPACE_WORLD, 0, DROT_QUATERNION },
        { "var_C_twisty_local", DVAR_TRANSFORM, "C", NULL, -1, DT_ROT_Y, DSPACE_LOCAL, 0, DROT_SWING_TWIST_Y },
        { "var_rotdiff_PQ", DVAR_ROT_DIFF, "P", "Q", -2, 0, 0, 0, 0 },
        { "var_dist_P_E", DVAR_DISTANCE, "P", "", -3, 0, DSPACE_WORLD, DSPACE_WORLD, 0 },
        { "var_dist_O_C_transform", DVAR_DISTANCE, "O", "C", -2, 0, DSPACE_TRANSFORM, DSPACE_TRANSFORM, 0 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        RigRef r;
        rig_ref_setup(&r, true);
        int obj1 = cases[i].obj1 == -2 ? r.arm : cases[i].obj1 == -3 ? r.empty : -1;
        float v = driver_value(&r, cases[i].type, cases[i].b0, cases[i].b1, obj1, cases[i].tr, cases[i].sp, cases[i].sp1,
                               cases[i].rm);
        float ref = rig_ref_var(cases[i].name);
        CHECK(fabsf(v - ref) < 2e-4f, "%s = %.6f (Blender %.6f)", cases[i].name, v, ref);
        scene_clear(&r.s);
    }

    // Single Property, expression, curve, types, influence
    RigRef r;
    rig_ref_setup(&r, false);
    Scene* s = &r.s;
    int k = rig_prop_add(s, r.arm, "P", "ik_fk", PROP_FLOAT);
    s->rig.props[k].value = 0.25f;
    int ci = bone_constraint_add(&r.a->bones[r.O], CON_COPY_LOCATION);
    snprintf(r.a->bones[r.O].cons[ci].target, TL_BONE_NAME_LEN, "P");
    int d = rig_driver_add(s, r.arm, "O", CH_PROP, "con0");
    Driver* dr = &s->rig.drivers[d];
    dr->vars[0].t[0].object = r.arm;
    snprintf(dr->vars[0].t[0].bone, TL_BONE_NAME_LEN, "P");
    snprintf(dr->vars[0].t[0].prop, TL_CURVE_PROP_LEN, "ik_fk");
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "var * 2 + 0.1");
    rig_touch(s);
    scene_update_world(s);
    CHECK(fabsf(r.a->bones[r.O].cons[0].influence - 0.6f) < 1e-5f, "driver na influência (var * 2 + 0.1 = %.3f)",
          r.a->bones[r.O].cons[0].influence);
    s->rig.props[k].value = 0.9f;
    scene_update_world(s);
    CHECK(r.a->bones[r.O].cons[0].influence == 1.0f, "influência dirigida fica em 0..1");
    // an IK's pole angle driven (Auto-Rig Pro's legs and arms: constraints["IK"].pole_angle): radians, not clamped
    int ik = bone_constraint_add(&r.a->bones[r.O], CON_IK);
    char pole_path[32];
    snprintf(pole_path, sizeof pole_path, "con%d.pole", ik);
    int dp = rig_driver_add(s, r.arm, "O", CH_PROP, pole_path);
    CHECK(dp >= 0, "driver no ângulo do polo da IK");
    if (dp >= 0) {
        dr = &s->rig.drivers[dp];
        dr->vars[0].t[0].object = r.arm;
        snprintf(dr->vars[0].t[0].bone, TL_BONE_NAME_LEN, "P");
        snprintf(dr->vars[0].t[0].prop, TL_CURVE_PROP_LEN, "ik_fk");
        dr->type = DRIVER_EXPR;
        snprintf(dr->expr, sizeof dr->expr, "var * 4");
        rig_touch(s);
        scene_update_world(s);
        CHECK(fabsf(r.a->bones[r.O].cons[ik].pole_angle - 3.6f) < 1e-5f, "ângulo do polo dirigido sem limite 0..1 (%.3f)",
              r.a->bones[r.O].cons[ik].pole_angle);
        CHECK(fabsf(r.a->bones[r.O].cons[0].influence - 1.0f) < 1e-5f, "a influência da outra restrição não muda");
    }
    // a property driven onto a bone channel, mapped by the driver's curve
    s->rig.props[k].value = 0.5f;
    int d2 = rig_driver_add(s, r.arm, "Q", CH_LOC_Z, NULL);
    dr = &s->rig.drivers[d2];
    dr->vars[0].t[0].object = r.arm;
    snprintf(dr->vars[0].t[0].bone, TL_BONE_NAME_LEN, "P");
    snprintf(dr->vars[0].t[0].prop, TL_CURVE_PROP_LEN, "ik_fk");
    dr->use_curve = true;
    fcurve_insert_ex(&dr->curve, 0.0f, 0.0f, INTERP_LINEAR, KEYTYPE_KEYFRAME);
    fcurve_insert_ex(&dr->curve, 1.0f, 10.0f, INTERP_LINEAR, KEYTYPE_KEYFRAME);
    rig_touch(s);
    scene_update_world(s);
    CHECK(fabsf(r.a->bones[r.Q].loc.z - 5.0f) < 1e-4f, "curva do driver mapeia o valor (%.3f)", r.a->bones[r.Q].loc.z);
    int v2 = rig_driver_var_add(s, d2, DVAR_TRANSFORM);
    dr = &s->rig.drivers[d2];
    dr->use_curve = false;
    dr->vars[v2].t[0].object = r.arm;
    snprintf(dr->vars[v2].t[0].bone, TL_BONE_NAME_LEN, "C");
    dr->vars[v2].t[0].transform = DT_LOC_X;
    dr->vars[v2].t[0].space = DSPACE_TRANSFORM;
    float types[4] = { (0.5f + 0.05f) / 2.0f, 0.55f, 0.05f, 0.5f };
    for (int t = 0; t < 4; t++) {
        dr->type = t;
        rig_touch(s);
        scene_update_world(s);
        CHECK(fabsf(r.a->bones[r.Q].loc.z - types[t]) < 1e-5f, "tipo de driver %d = %.4f", t, r.a->bones[r.Q].loc.z);
    }
    // errors are reported, not evaluated
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "var + nada");
    rig_touch(s);
    scene_update_world(s);
    const char* err = rig_driver_error(s, d2);
    CHECK(err && strstr(err, "nada"), "erro da expressão aparece no driver (%s)", err ? err : "-");
    dr->vars[0].t[0].object = -1;
    snprintf(dr->expr, sizeof dr->expr, "var");
    rig_touch(s);
    scene_update_world(s);
    CHECK(rig_driver_error(s, d2) != NULL, "variável sem alvo vira erro");
    // Copy as new driver / paste
    rig_driver_copy_as_new(r.arm, "P", CH_PROP, "ik_fk");
    int d3 = rig_driver_paste(s, r.arm, "C", CH_SCALE_Y, NULL);
    scene_update_world(s);
    CHECK(d3 >= 0 && fabsf(r.a->bones[r.C].scale.y - 0.5f) < 1e-6f, "copiar como novo driver + colar");
    // renaming the property and the bone carries the driver along
    CHECK(rig_prop_rename(s, k, "switch") && strcmp(s->rig.drivers[d].vars[0].t[0].prop, "switch") == 0,
          "renomear a propriedade leva os drivers junto");
    armature_rename_bone(r.a, r.P, "Pai");
    rig_bone_renamed(s, r.arm, "P", "Pai");
    CHECK(strcmp(s->rig.props[k].bone, "Pai") == 0 && strcmp(s->rig.drivers[d].vars[0].t[0].bone, "Pai") == 0,
          "renomear o osso leva propriedades e drivers junto");
    CHECK(rig_prop_add(s, r.arm, "", "con2", PROP_FLOAT) < 0, "nomes con<i> são reservados");
    scene_clear(s);
}

// --- Expressions ----------------------------------------------------------------------------------------------------

static void test_rig_expressions(void) {
    printf("rig: expressões (precedência, Python, erros)\n");
    const char* names[3] = { "a", "b", "c" };
    float vars[3] = { 1.5f, -0.25f, 3.0f };
    int bad = 0;
    for (size_t i = 0; i < sizeof RIG_REF_EXPR / sizeof RIG_REF_EXPR[0]; i++) {
        DriverExpr e;
        char err[128];
        bool ok = driver_expr_compile(RIG_REF_EXPR[i].expr, names, 3, &e, err, sizeof err);
        bool eok = true;
        float v = ok ? driver_expr_eval(&e, vars, 1.0f, &eok) : NAN;
        float ref = (float)RIG_REF_EXPR[i].v;
        if (!ok || !eok || fabsf(v - ref) > 1e-5f * fmaxf(1.0f, fabsf(ref))) {
            bad++;
            printf("    '%s' = %g (Python %g) %s\n", RIG_REF_EXPR[i].expr, v, ref, ok ? "" : err);
        }
    }
    CHECK(bad == 0, "%d expressões iguais às do Python do Blender",
          (int)(sizeof RIG_REF_EXPR / sizeof RIG_REF_EXPR[0]) - bad);
    struct { const char* text; int col; } errs[] = { { "a +", 4 },     { "foo(1)", 1 }, { "x * 2", 1 },  { "max()", 1 },
                                                     { "(a", 3 },      { "a if b", 7 }, { "1 2", 3 },    { "a = 3", 3 },
                                                     { "sin(1, 2)", 1 }, { "", 1 },     { "a $ b", 3 } };
    for (size_t i = 0; i < sizeof errs / sizeof errs[0]; i++) {
        DriverExpr e;
        char err[128] = "";
        bool ok = driver_expr_compile(errs[i].text, names, 3, &e, err, sizeof err);
        char want[24];
        snprintf(want, sizeof want, "%d)", errs[i].col);
        CHECK(!ok && strstr(err, want), "erro em '%s': %s", errs[i].text, err);
    }
    DriverExpr e;
    bool ok = true;
    driver_expr_compile("1 / b", names, 3, &e, NULL, 0);
    float zero[3] = { 0, 0, 0 };
    float v = driver_expr_eval(&e, zero, 1.0f, &ok);
    CHECK(!ok && v == 0.0f, "divisão por zero é erro de domínio");
    driver_expr_compile("1 / b if b else 7", names, 3, &e, NULL, 0);
    v = driver_expr_eval(&e, zero, 1.0f, &ok);
    CHECK(ok && v == 7.0f, "o ramo não escolhido não falha (%g)", v);
    driver_expr_compile("b != 0 and 1 / b", names, 3, &e, NULL, 0);
    v = driver_expr_eval(&e, zero, 1.0f, &ok);
    CHECK(ok && v == 0.0f, "and curto-circuita");
    driver_expr_compile("frame * 2", names, 3, &e, NULL, 0);
    CHECK(driver_expr_eval(&e, vars, 12.0f, &ok) == 24.0f, "frame na expressão");
    driver_expr_compile("((((((((a))))))))*-(-(+b))", names, 3, &e, NULL, 0);
    CHECK(fabsf(driver_expr_eval(&e, vars, 1, &ok) - 1.5f * -0.25f) < 1e-6f, "parênteses e unários aninhados");
}

// --- Graph: cycles and dirty flags ------------------------------------------------------------------------------------

static void test_rig_graph(void) {
    printf("rig: grafo (ciclos, só o que mudou é avaliado)\n");
    RigRef r;
    rig_ref_setup(&r, false);
    Scene* s = &r.s;
    // A cycle between two bones: reported, evaluated anyway, no hang.
    rig_ref_con(&r, r.P, CON_COPY_LOCATION, "", "O");
    rig_ref_con(&r, r.O, CON_COPY_ROTATION, "", "P");
    scene_update_world(s);
    CHECK(rig_cycle_count(s) == 2 && rig_bone_in_cycle(s, r.a, r.P) && rig_bone_in_cycle(s, r.a, r.O) &&
              !rig_bone_in_cycle(s, r.a, r.Q),
          "ciclo entre dois ossos detectado (%d: %s)", rig_cycle_count(s), rig_cycle_text(s));
    r.a->bones[r.O].cons[0].enabled = false;
    scene_update_world(s);
    CHECK(rig_cycle_count(s) == 0, "desligar uma restrição desfaz o ciclo");
    // Drivers that read each other's property
    int x = rig_prop_add(s, r.arm, "", "x", PROP_FLOAT), y = rig_prop_add(s, r.arm, "", "y", PROP_FLOAT);
    (void)x;
    (void)y;
    int dx = rig_driver_add(s, r.arm, "", CH_PROP, "x"), dy = rig_driver_add(s, r.arm, "", CH_PROP, "y");
    s->rig.drivers[dx].vars[0].t[0].channel = CH_PROP;
    snprintf(s->rig.drivers[dx].vars[0].t[0].prop, TL_CURVE_PROP_LEN, "y");
    s->rig.drivers[dy].vars[0].t[0].channel = CH_PROP;
    snprintf(s->rig.drivers[dy].vars[0].t[0].prop, TL_CURVE_PROP_LEN, "x");
    rig_touch(s);
    scene_update_world(s);
    CHECK(rig_cycle_count(s) == 2 && strstr(rig_cycle_text(s), "driver"), "ciclo entre drivers detectado (%s)",
          rig_cycle_text(s));
    rig_driver_remove(s, dy);
    scene_update_world(s);
    RigStats st = rig_stats(s);
    CHECK(st.cycles == 0 && st.batch_drivers == 1, "driver que só lê propriedades vai para o lote (%d)", st.batch_drivers);
    // Dirty flags: nothing changed -> nothing evaluated; one bone moved -> its unit and what reads it.
    scene_update_world(s);
    st = rig_stats(s);
    int builds = st.builds;
    CHECK(st.evaluated == 0, "sem mudança, nada é avaliado (%d)", st.evaluated);
    r.a->bones[r.C].loc.x += 0.1f;
    scene_update_world(s);
    st = rig_stats(s);
    CHECK(st.evaluated == 1 && st.builds == builds, "mover um osso avalia só a unidade dele (%d de %d)", st.evaluated,
          st.nodes);
    r.a->bones[r.Q].loc.x += 0.1f; // C is Q's child
    scene_update_world(s);
    CHECK(rig_stats(s).evaluated == 2, "o filho vem junto (%d)", rig_stats(s).evaluated);
    mat4 c_pose = r.a->bones[r.C].pose;
    armature_update(r.a); // the armature on its own gives the same pose
    CHECK(mat_diff(r.a->bones[r.C].pose, c_pose.m) < 1e-6f, "armature_update sozinho dá a mesma pose");
    scene_clear(s);
}

// --- A wire: each bone tracks its own child (desc_target, rig_set_lag) -----------------------------------------------------

static void test_rig_wire_lag(void) {
    printf("rig: fio (cada osso aponta para o filho): assentado parado, com atraso no play\n");
    static Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    int w[4];
    for (int i = 0; i < 4; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "Wire.%d", i);
        w[i] = armature_add_bone(a, nm, v3(0, 0, 1.0f + 0.5f * (float)i), v3(0, 0, 1.5f + 0.5f * (float)i));
        armature_set_bone_parent(a, w[i], i ? w[i - 1] : 0, i > 0);
    }
    for (int i = 0; i < 3; i++) {
        int k = bone_constraint_add(&a->bones[w[i]], CON_DAMPED_TRACK);
        snprintf(a->bones[w[i]].cons[k].target, TL_BONE_NAME_LEN, "%s", a->bones[w[i + 1]].name);
        a->bones[w[i]].cons[k].influence = 0.67f;
    }
    rig_touch(&s);
    scene_update_world(&s);
    CHECK(rig_cycle_count(&s) == 0 && rig_bone_in_cycle(&s, a, w[0]), "sem ciclo no grafo, mas o osso é mostrado em ciclo (%d)",
          rig_cycle_count(&s));
    // the first wire bone turned: stopped, the wire follows it rigidly (the FK pose)
    float q[4];
    quat_from_axis_angle(v3(1, 0, 0), 0.6f, q);
    memcpy(a->bones[w[0]].quat, q, sizeof q);
    scene_update_world(&s);
    vec3 tip = bone_pose_tail(&a->bones[w[3]]);
    for (int i = 0; i < 3; i++) a->bones[w[i]].cons[0].enabled = false;
    rig_touch(&s);
    scene_update_world(&s);
    vec3 fk = bone_pose_tail(&a->bones[w[3]]);
    for (int i = 0; i < 3; i++) a->bones[w[i]].cons[0].enabled = true;
    rig_touch(&s);
    scene_update_world(&s);
    CHECK(v3_len(v3_sub(tip, fk)) < 1e-5f, "parado: o fio fica onde assenta, o FK (%.3g m)", v3_len(v3_sub(tip, fk)));
    // playing: back to straight, then turned again in one frame; the wire drags behind and comes back to the FK
    memset(q, 0, sizeof q);
    q[0] = 1.0f;
    memcpy(a->bones[w[0]].quat, q, sizeof q);
    rig_set_lag(&s, true);
    for (int f = 0; f < 3; f++) scene_update_world(&s);
    quat_from_axis_angle(v3(1, 0, 0), 0.6f, q);
    memcpy(a->bones[w[0]].quat, q, sizeof q);
    scene_update_world(&s);
    float first = v3_len(v3_sub(bone_pose_tail(&a->bones[w[3]]), fk));
    for (int f = 0; f < 40; f++) scene_update_world(&s);
    float later = v3_len(v3_sub(bone_pose_tail(&a->bones[w[3]]), fk));
    CHECK(first > 0.05f && later < first * 0.5f, "tocando: o fio fica para trás e volta (%.3g m no quadro, %.3g m depois)", first, later);
    rig_set_lag(&s, false);
    scene_update_world(&s);
    CHECK(v3_len(v3_sub(bone_pose_tail(&a->bones[w[3]]), fk)) < 1e-5f, "parou: volta direto ao assentado");
    scene_clear(&s);
}

// --- IK chains share a unit; Spline IK ----------------------------------------------------------------------------------

static float point_curve_dist(vec3 p, const vec3* pts, int n) {
    float best = 1e9f;
    for (int i = 0; i + 1 < n; i++) {
        vec3 a = pts[i], d = v3_sub(pts[i + 1], a);
        float t = clampf(v3_dot(v3_sub(p, a), d) / fmaxf(v3_dot(d, d), 1e-12f), 0.0f, 1.0f);
        best = fminf(best, v3_len(v3_sub(p, v3_add(a, v3_scale(d, t)))));
    }
    return best;
}

static void test_rig_spline_ik(void) {
    printf("rig: Spline IK\n");
    Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[0].tail = v3(0, 0, 0.5f);
    int prev = 0, n = 4;
    for (int i = 1; i < n; i++) { // a chain of 4 along Z, 0.5 m each
        int b = armature_add_bone(a, "Spine", v3(0, 0, 0.5f * i), v3(0, 0, 0.5f * (i + 1)));
        armature_set_bone_parent(a, b, prev, true);
        prev = b;
    }
    int tip = prev;
    const char* cn[3] = { "ctrl.0", "ctrl.1", "ctrl.2" };
    int ctrl[3];
    for (int i = 0; i < 3; i++) ctrl[i] = armature_add_bone(a, cn[i], v3(0, 0, 1.0f * i), v3(0, 0.2f, 1.0f * i));
    // controls bent into an arc
    a->bones[ctrl[1]].loc = v3(0.4f, 0, 0);
    a->bones[ctrl[2]].loc = v3(0.6f, 0, -0.2f);
    int k = bone_constraint_add(&a->bones[tip], CON_SPLINE_IK);
    BoneConstraint* c = &a->bones[tip].cons[k];
    c->chain = 4;
    for (int i = 0; i < 3; i++) con_list_add(c, cn[i], 1.0f);
    c->list.use_ctrl_rot = false; // Catmull-Rom through the heads
    c->list.y_scale = SPLINE_Y_FIT_CURVE;
    c->list.xz_scale = SPLINE_XZ_VOLUME;
    scene_update_world(&s);
    // the curve: sampled the same way
    vec3 P[3];
    for (int i = 0; i < 3; i++) P[i] = bone_pose_head(&a->bones[ctrl[i]]);
    vec3 pts[33];
    int np = 0;
    for (int sg = 0; sg < 2; sg++) {
        vec3 d0 = sg == 0 ? v3_norm(v3_sub(P[1], P[0])) : v3_norm(v3_sub(P[2], P[0]));
        vec3 d1 = sg == 0 ? v3_norm(v3_sub(P[2], P[0])) : v3_norm(v3_sub(P[2], P[1]));
        float l = v3_len(v3_sub(P[sg + 1], P[sg])) / 3.0f;
        vec3 b0 = P[sg], b1 = v3_add(P[sg], v3_scale(d0, l)), b2 = v3_sub(P[sg + 1], v3_scale(d1, l)), b3 = P[sg + 1];
        for (int i = sg == 0 ? 0 : 1; i <= 16; i++) {
            float t = i / 16.0f, u = 1 - t;
            pts[np++] = v3_add(v3_add(v3_scale(b0, u * u * u), v3_scale(b1, 3 * u * u * t)),
                               v3_add(v3_scale(b2, 3 * u * t * t), v3_scale(b3, t * t * t)));
        }
    }
    float worst = 0.0f;
    for (int b = 0; b < n; b++) worst = fmaxf(worst, point_curve_dist(bone_pose_head(&a->bones[b]), pts, np));
    worst = fmaxf(worst, point_curve_dist(bone_pose_tail(&a->bones[tip]), pts, np));
    CHECK(worst < 1e-3f, "juntas da cadeia sobre a curva (%.2e)", worst);
    CHECK(v3_len(v3_sub(bone_pose_tail(&a->bones[tip]), P[2])) < 1e-3f, "Ajustar à curva: a ponta chega ao último controle");
    vec3 sc = v3(v3_len(v3_from_col(a->bones[1].pose, 0)), v3_len(v3_from_col(a->bones[1].pose, 1)),
                 v3_len(v3_from_col(a->bones[1].pose, 2)));
    CHECK(fabsf(sc.x - 1.0f / sqrtf(sc.y)) < 1e-3f, "volume preservado (x %.3f, y %.3f)", sc.x, sc.y);
    // Y scale none: the bones keep their length
    c->list.y_scale = SPLINE_Y_NONE;
    scene_update_world(&s);
    float lens = 0.0f;
    for (int b = 0; b < n; b++) lens = fmaxf(lens, fabsf(v3_len(v3_sub(bone_pose_tail(&a->bones[b]), bone_pose_head(&a->bones[b]))) - 0.5f));
    CHECK(lens < 2e-3f, "escala Y nenhuma: comprimentos mantidos (%.2e)", lens);
    // Twist: the last control turned 90 degrees about its Y spreads along the chain
    c->list.y_scale = SPLINE_Y_FIT_CURVE;
    c->list.use_ctrl_rot = true;
    a->bones[ctrl[0]].loc = a->bones[ctrl[1]].loc = a->bones[ctrl[2]].loc = v3(0, 0, 0);
    // controls along the chain (their Y axes point up the chain)
    for (int i = 0; i < 3; i++) {
        a->bones[ctrl[i]].head = v3(0, 0, 1.0f * i);
        a->bones[ctrl[i]].tail = v3(0, 0, 1.0f * i + 0.2f);
    }
    scene_update_world(&s);
    vec3 x0 = v3_from_col(a->bones[tip].pose, 0);
    quat_from_axis_angle(v3(0, 1, 0), TL_DEG2RAD(90.0f), a->bones[ctrl[2]].quat);
    scene_update_world(&s);
    vec3 x1 = v3_from_col(a->bones[tip].pose, 0), x_root = v3_from_col(a->bones[0].pose, 0);
    float ang = acosf(clampf(v3_dot(v3_norm(x0), v3_norm(x1)), -1, 1));
    CHECK(ang > TL_DEG2RAD(45.0f) && ang < TL_DEG2RAD(95.0f) && v3_dot(v3_norm(x_root), v3(1, 0, 0)) > 0.9f,
          "twist do controle distribuído (ponta %.1f°, raiz quase parada)", TL_RAD2DEG(ang));
    // the chain is one unit with its controls before it
    CHECK(rig_bone_unit(a, 0) >= 0 && rig_bone_unit(a, 0) == rig_bone_unit(a, tip), "a cadeia é uma unidade só");
    scene_clear(&s);
}

// --- Object constraints, .tlend v14 ----------------------------------------------------------------------------------

static void test_rig_objects_and_file(void) {
    printf("rig: restrições de objeto, propriedades e .tlend v14\n");
    RigRef r;
    rig_ref_setup(&r, true);
    Scene* s = &r.s;
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    int oc = rig_ocon_add(s, cube, CON_COPY_LOCATION);
    snprintf(s->rig.ocons[oc].c.target_obj, TL_BONE_NAME_LEN, "Arm");
    snprintf(s->rig.ocons[oc].c.target, TL_BONE_NAME_LEN, "P");
    rig_touch(s);
    scene_update_world(s);
    vec3 want = mat4_mul_point(object_matrix(&s->objects[r.arm]), bone_pose_head(&r.a->bones[r.P]));
    CHECK(v3_len(v3_sub(object_world_pos(&s->objects[cube]), want)) < 1e-4f, "objeto copia a localização de um osso");
    int oc2 = rig_ocon_add(s, cube, CON_CHILD_OF);
    snprintf(s->rig.ocons[oc2].c.target_obj, TL_BONE_NAME_LEN, "E");
    rig_touch(s);
    scene_update_world(s);
    vec3 here = object_world_pos(&s->objects[cube]);
    s->objects[r.empty].loc.x += 1.0f;
    scene_update_world(s);
    CHECK(fabsf(object_world_pos(&s->objects[cube]).x - here.x - 1.0f) < 1e-4f, "Child Of de objeto segue o pai");
    scene_rename_object(s, r.empty, "Alvo");
    CHECK(strcmp(s->rig.ocons[oc2].c.target_obj, "Alvo") == 0, "renomear o alvo atualiza a restrição");
    // a bone constraint of every new type, a property and a driver: saved and loaded back
    Bone* bo = &r.a->bones[r.O];
    BoneConstraint* c = rig_ref_con(&r, r.O, CON_TRANSFORMATION, "", "P");
    constraint_xform_set_mode(c, 1, 2);
    c->xform.to_max[1] = 2.5f;
    c->owner_space = CON_SPACE_LOCAL;
    c = rig_ref_con(&r, r.O, CON_ARMATURE, "", "");
    con_list_add(c, "P", 0.25f);
    con_list_add(c, "Q", 0.5f);
    c = rig_ref_con(&r, r.O, CON_ACTION, "", "P");
    snprintf(c->act.action, sizeof c->act.action, "Nenhuma");
    c->act.frame_end = 30.0f;
    c = rig_ref_con(&r, r.O, CON_LIMIT_DISTANCE, "Alvo", "");
    c->dist.mode = LIMITDIST_OUTSIDE;
    c = rig_ref_con(&r, r.C, CON_CHILD_OF, "", "P");
    c->childof.channels = CHILDOF_ROT | CHILDOF_LOC;
    int p = rig_prop_add(s, r.arm, "O", "dobra", PROP_INT);
    s->rig.props[p].value = 3;
    s->rig.props[p].max = 7;
    snprintf(s->rig.props[p].desc, sizeof s->rig.props[p].desc, "Quanto dobra");
    int d = rig_driver_add(s, r.arm, "C", CH_ROT_X, NULL);
    s->rig.drivers[d].type = DRIVER_EXPR;
    snprintf(s->rig.drivers[d].expr, sizeof s->rig.drivers[d].expr, "clamp(var / 10, 0, 1) * pi");
    snprintf(s->rig.drivers[d].vars[0].t[0].bone, TL_BONE_NAME_LEN, "O");
    snprintf(s->rig.drivers[d].vars[0].t[0].prop, TL_CURVE_PROP_LEN, "dobra");
    fcurve_insert(&s->rig.drivers[d].curve, 0, 0);
    rig_touch(s);
    scene_update_world(s);
    mat4 o_pose = bo->pose, c_pose = r.a->bones[r.C].pose;
    View3D v;
    view3d_init(&v);
    char err[256];
    CHECK(scene_save_file(s, &v, "tlender_test_rig.tlend", err, sizeof err), "salvar: %s", err);
    Scene b;
    CHECK(scene_load_file(&b, NULL, "tlender_test_rig.tlend", err, sizeof err), "abrir: %s", err);
    const Armature* ba = object_armature(&b, &b.objects[r.arm]);
    bool same = ba && ba->bone_count == r.a->bone_count;
    for (int i = 0; same && i < ba->bone_count; i++)
        for (int k = 0; k < ba->bones[i].con_count && same; k++) {
            const BoneConstraint* x = &ba->bones[i].cons[k];
            const BoneConstraint* y = &r.a->bones[i].cons[k];
            same = x->type == y->type && x->owner_space == y->owner_space && x->target_space == y->target_space &&
                   strcmp(x->target_obj, y->target_obj) == 0;
            if (same && x->type == CON_TRANSFORMATION) same = memcmp(&x->xform, &y->xform, sizeof x->xform) == 0;
            if (same && x->type == CON_ARMATURE) same = strcmp(x->list.names, y->list.names) == 0 && x->list.weight[1] == 0.5f;
            if (same && x->type == CON_ACTION) same = strcmp(x->act.action, "Nenhuma") == 0 && x->act.frame_end == 30.0f;
            if (same && x->type == CON_CHILD_OF)
                same = x->childof.channels == y->childof.channels && mat_diff(x->childof.inverse, y->childof.inverse.m) < 1e-6f;
            if (same && x->type == CON_LIMIT_DISTANCE) same = x->dist.mode == LIMITDIST_OUTSIDE && x->dist.distance == y->dist.distance;
        }
    CHECK(same, ".tlend v14: restrições novas com espaços e dados");
    CHECK(b.rig.prop_count == s->rig.prop_count && b.rig.props[p].type == PROP_INT && b.rig.props[p].max == 7.0f &&
              strcmp(b.rig.props[p].desc, "Quanto dobra") == 0,
          ".tlend v14: propriedades");
    CHECK(b.rig.driver_count == s->rig.driver_count && strcmp(b.rig.drivers[d].expr, s->rig.drivers[d].expr) == 0 &&
              b.rig.drivers[d].curve.count == 1 && b.rig.ocon_count == 2,
          ".tlend v14: drivers e restrições de objeto");
    CHECK(ba && mat_diff(ba->bones[r.O].pose, o_pose.m) < 1e-4f && mat_diff(ba->bones[r.C].pose, c_pose.m) < 1e-4f,
          ".tlend v14: a pose avaliada é a mesma");
    scene_clear(&b);
    // deleting the target object drops its constraints' targets by name only; deleting the owner drops its data
    scene_deselect_all(s);
    s->objects[cube].selected = true;
    scene_delete_selected(s, NULL, 0);
    CHECK(s->rig.ocon_count == 0, "excluir o objeto leva as restrições dele");
    scene_clear(s);
}

// The mechanical rig presets (sugestão #92): each one builds, and moving its controls moves the parts as a mechanism.
static vec3 mech_world_head(Scene* s, int arm, const char* bone_name) {
    Armature* a = object_armature(s, &s->objects[arm]);
    int b = armature_find_bone(a, bone_name);
    return b >= 0 ? mat4_mul_point(object_matrix(&s->objects[arm]), bone_pose_head(&a->bones[b])) : v3(0, 0, 0);
}

static vec3 mech_bone_dir(Scene* s, int arm, const char* bone_name) {
    Armature* a = object_armature(s, &s->objects[arm]);
    int b = armature_find_bone(a, bone_name);
    return b >= 0 ? v3_norm(v3_sub(bone_pose_tail(&a->bones[b]), bone_pose_head(&a->bones[b]))) : v3(0, 0, 0);
}

static void test_rig_mech(void) {
    printf("rig: predefinições mecânicas (pistão, engrenagens, corrente, cabo)\n");
    static Scene s;
    // piston: the end raised, the cylinder and the rod aim at each other
    scene_init_empty(&s);
    int arm = scene_add_mech_rig(&s, MECH_PISTON, v3(1, 2, 3));
    CHECK(arm >= 0 && s.object_count == 3, "pistão: rig e 2 peças (%d objetos)", s.object_count);
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[armature_find_bone(a, "CTRL-end")].loc = v3(0, 1.0f, 0); // up 1: the control points up, its Y is the world's Z
    scene_update_world(&s);
    vec3 base = mech_world_head(&s, arm, "CTRL-base"), end = mech_world_head(&s, arm, "CTRL-end");
    vec3 want = v3_norm(v3_sub(end, base));
    float dc = v3_dot(mech_bone_dir(&s, arm, "cylinder"), want), dr = v3_dot(mech_bone_dir(&s, arm, "rod"), v3_neg(want));
    CHECK(end.z > 3.5f && dc > 0.999f && dr > 0.999f, "pistão: ponta erguida (z %.2f), cilindro e haste alinhados (%.4f, %.4f)",
          end.z, dc, dr);
    scene_clear(&s);
    // gears: gear 1 turned by 30 degrees, gear 2 by -60 (16 -> 8 teeth) plus its half-tooth phase, gear 3 by 40
    scene_init_empty(&s);
    arm = scene_add_mech_rig(&s, MECH_GEARS, v3(0, 0, 0));
    a = object_armature(&s, &s.objects[arm]);
    CHECK(arm >= 0 && s.rig.driver_count == 4 && s.object_count == 4, "engrenagens: 3 peças e 4 drivers (%d)", s.rig.driver_count);
    int g1 = armature_find_bone(a, "gear_1"), g2 = armature_find_bone(a, "gear_2"), g3 = armature_find_bone(a, "gear_3");
    float th = TL_DEG2RAD(30.0f);
    a->bones[g1].quat[0] = cosf(th * 0.5f), a->bones[g1].quat[2] = sinf(th * 0.5f);
    scene_update_world(&s);
    float a2 = 2.0f * atan2f(a->bones[g2].quat[2], a->bones[g2].quat[0]), a3 = 2.0f * atan2f(a->bones[g3].quat[2], a->bones[g3].quat[0]);
    float want2 = -th * 16.0f / 8.0f + TL_PI / 8.0f, want3 = th * 16.0f / 12.0f;
    CHECK(fabsf(a2 - want2) < 1e-3f && fabsf(a3 - want3) < 1e-3f, "engrenagens: %.2f° e %.2f° (esperados %.2f° e %.2f°)",
          TL_RAD2DEG(a2), TL_RAD2DEG(a3), TL_RAD2DEG(want2), TL_RAD2DEG(want3));
    CHECK(fabsf(mech_gear_radius(0) + mech_gear_radius(1) - 1.5f) < 1e-6f, "engrenagens: centros na soma dos raios");
    scene_clear(&s);
    // chain and cable: the middle control raised, the chain's middle follows
    for (int cable = 0; cable < 2; cable++) {
        scene_init_empty(&s);
        arm = scene_add_mech_rig(&s, cable ? MECH_CABLE : MECH_CHAIN, v3(0, 0, 0));
        a = object_armature(&s, &s.objects[arm]);
        CHECK(arm >= 0 && a->bone_count == (cable ? 15 : 20), "%s: %d ossos", cable ? "cabo" : "corrente", a->bone_count);
        int c = armature_find_bone(a, cable ? "CTRL-cable_2" : "CTRL-chain_2");
        a->bones[c].loc = v3(0, 1.0f, 0); // up (the control points up: its Y is the world's Z)
        scene_update_world(&s);
        vec3 mid = mech_world_head(&s, arm, cable ? "cable_06" : "chain_06");
        CHECK(mid.z > 0.4f, "%s: o meio sobe com o controle (z %.2f)", cable ? "cabo" : "corrente", mid.z);
        if (cable) {
            int tube = -1;
            for (int i = 0; i < s.object_count; i++)
                if (s.objects[i].type == OBJ_MESH) tube = i;
            CHECK(tube >= 0 && s.objects[tube].deform_armature == arm, "cabo: o tubo deformado pelo rig");
        }
        scene_clear(&s);
    }
}

static void test_rig_all(void) {
    test_rig_mech();
    test_rig_constraints_blender();
    test_rig_driver_vars();
    test_rig_expressions();
    test_rig_graph();
    test_rig_wire_lag();
    test_rig_spline_ik();
    test_rig_objects_and_file();
}

// --- Bench -----------------------------------------------------------------------------------------------------------

// A large rig: a spine with Spline IK, a neck with Spline IK, 4 limbs with IK and a FK/IK switch property each,
// fingers with Copy Rotation and drivers, twist bones with Transformation, space switches with Child Of and Armature,
// and many drivers on custom properties. Animated by an action on the controls. Returns the armature object (also
// the rig of bench-anim-rig).
static int bench_rig_build(Scene* s) {
    int arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    armature_rename_bone(a, 0, "root");
    char name[64];
    int ncons = 0, ndrv = 0;
    // spine and neck: deform chains with controls
    for (int part = 0; part < 2; part++) {
        int prev = 0, first = -1;
        float z0 = part ? 3.0f : 1.0f;
        for (int i = 0; i < 12; i++) {
            snprintf(name, sizeof name, "%s.%02d", part ? "neck" : "spine", i);
            int b = armature_add_bone(a, name, v3(0, 0, z0 + 0.15f * i), v3(0, 0, z0 + 0.15f * (i + 1)));
            armature_set_bone_parent(a, b, prev, i > 0);
            if (first < 0) first = b;
            prev = b;
        }
        int k = bone_constraint_add(&a->bones[prev], CON_SPLINE_IK);
        BoneConstraint* c = &a->bones[prev].cons[k];
        c->chain = 12;
        for (int j = 0; j < 4; j++) {
            snprintf(name, sizeof name, "%s_ctrl.%d", part ? "neck" : "spine", j);
            int cb = armature_add_bone(a, name, v3(0, 0, z0 + 0.6f * j), v3(0, 0.3f, z0 + 0.6f * j));
            armature_set_bone_parent(a, cb, 0, false);
            con_list_add(&a->bones[prev].cons[k], name, 1.0f);
        }
        a->bones[prev].cons[k].list.xz_scale = SPLINE_XZ_VOLUME; // c moved with the bones added since
        ncons++;
    }
    // limbs: 4 chains of 3 + IK target, pole, switch property, twist bones, 5 fingers of 3 bones on the arms
    for (int limb = 0; limb < 4; limb++) {
        float side = limb % 2 ? -1.0f : 1.0f, z = limb < 2 ? 2.5f : 1.0f;
        int prev = 0, bones[3];
        for (int i = 0; i < 3; i++) {
            snprintf(name, sizeof name, "limb%d.%d", limb, i);
            vec3 h = v3(side * (0.3f + 0.4f * i), 0, z), t = v3(side * (0.7f + 0.4f * i), 0.05f, z);
            bones[i] = armature_add_bone(a, name, h, t);
            armature_set_bone_parent(a, bones[i], prev, i > 0);
            prev = bones[i];
        }
        snprintf(name, sizeof name, "limb%d_ik", limb);
        int ikt = armature_add_bone(a, name, v3(side * 1.5f, 0, z), v3(side * 1.5f, 0.3f, z));
        armature_set_bone_parent(a, ikt, 0, false);
        snprintf(name, sizeof name, "limb%d_pole", limb);
        int pole = armature_add_bone(a, name, v3(side * 0.9f, -1.0f, z), v3(side * 0.9f, -0.8f, z));
        armature_set_bone_parent(a, pole, 0, false);
        int k = bone_constraint_add(&a->bones[bones[2]], CON_IK);
        BoneConstraint* c = &a->bones[bones[2]].cons[k];
        snprintf(c->target, sizeof c->target, "limb%d_ik", limb);
        snprintf(c->pole, sizeof c->pole, "limb%d_pole", limb);
        c->chain = 3;
        ncons++;
        // IK/FK switch: a property on the IK control drives the influence
        int pr = rig_prop_add(s, arm, a->bones[ikt].name, "ik_fk", PROP_FLOAT);
        (void)pr;
        snprintf(name, sizeof name, "con%d", k);
        int d = rig_driver_add(s, arm, a->bones[bones[2]].name, CH_PROP, name);
        snprintf(s->rig.drivers[d].vars[0].t[0].bone, TL_BONE_NAME_LEN, "%s", a->bones[ikt].name);
        snprintf(s->rig.drivers[d].vars[0].t[0].prop, TL_CURVE_PROP_LEN, "ik_fk");
        ndrv++;
        // space switch of the IK control: Armature constraint with two weighted parents, weights driven
        k = bone_constraint_add(&a->bones[ikt], CON_ARMATURE);
        con_list_add(&a->bones[ikt].cons[k], "root", 0.5f);
        con_list_add(&a->bones[ikt].cons[k], "spine.11", 0.5f);
        ncons++;
        for (int w = 0; w < 2; w++) {
            char path[32];
            snprintf(path, sizeof path, "con%d.w%d", k, w);
            int pd = rig_prop_add(s, arm, a->bones[ikt].name, w ? "space_chest" : "space_root", PROP_FLOAT);
            (void)pd;
            d = rig_driver_add(s, arm, a->bones[ikt].name, CH_PROP, path);
            snprintf(s->rig.drivers[d].vars[0].t[0].bone, TL_BONE_NAME_LEN, "%s", a->bones[ikt].name);
            snprintf(s->rig.drivers[d].vars[0].t[0].prop, TL_CURVE_PROP_LEN, w ? "space_chest" : "space_root");
            ndrv++;
        }
        // twist bones: Transformation from the lower bone's Y rotation
        for (int t = 0; t < 3; t++) {
            snprintf(name, sizeof name, "limb%d_twist.%d", limb, t);
            int tb = armature_add_bone(a, name, a->bones[bones[1]].head, a->bones[bones[1]].tail);
            armature_set_bone_parent(a, tb, bones[1], false);
            k = bone_constraint_add(&a->bones[tb], CON_TRANSFORMATION);
            c = &a->bones[tb].cons[k];
            snprintf(c->target, sizeof c->target, "%s", a->bones[bones[2]].name);
            c->owner_space = c->target_space = CON_SPACE_LOCAL;
            constraint_xform_set_mode(c, 1, 1);
            c->xform.from_min[1] = -3.14f;
            c->xform.from_max[1] = 3.14f;
            c->xform.to_min[1] = -3.14f * (t + 1) / 4.0f;
            c->xform.to_max[1] = 3.14f * (t + 1) / 4.0f;
            ncons++;
        }
        if (limb >= 2) continue;
        // fingers
        for (int f = 0; f < 5; f++) {
            int fp = bones[2];
            snprintf(name, sizeof name, "limb%d_curl.%d", limb, f);
            int pc = rig_prop_add(s, arm, a->bones[ikt].name, name, PROP_FLOAT);
            (void)pc;
            for (int j = 0; j < 3; j++) {
                char fname[64];
                snprintf(fname, sizeof fname, "finger%d.%d.%d", limb, f, j);
                vec3 h = v3(side * (1.5f + 0.1f * j), 0.05f * f, z), t = v3(side * (1.6f + 0.1f * j), 0.05f * f, z);
                int fb = armature_add_bone(a, fname, h, t);
                armature_set_bone_parent(a, fb, fp, j > 0);
                fp = fb;
                // curl driver on the X rotation (quaternion x): expression on the property
                d = rig_driver_add(s, arm, fname, CH_ROT_X, NULL);
                s->rig.drivers[d].type = DRIVER_EXPR;
                snprintf(s->rig.drivers[d].expr, sizeof s->rig.drivers[d].expr, "sin(clamp(var, 0, 1) * 0.7) * 0.5");
                snprintf(s->rig.drivers[d].vars[0].t[0].bone, TL_BONE_NAME_LEN, "%s", a->bones[ikt].name);
                snprintf(s->rig.drivers[d].vars[0].t[0].prop, TL_CURVE_PROP_LEN, "%s", name);
                ndrv++;
                if (j > 0) { // Copy Rotation of the first segment, local
                    k = bone_constraint_add(&a->bones[fb], CON_COPY_ROTATION);
                    c = &a->bones[fb].cons[k];
                    snprintf(fname, sizeof fname, "finger%d.%d.0", limb, f);
                    snprintf(c->target, sizeof c->target, "%s", fname);
                    c->owner_space = c->target_space = CON_SPACE_LOCAL;
                    c->offset = true;
                    c->influence = 0.5f;
                    ncons++;
                }
            }
        }
    }
    // face / extra controls with Child Of, Track To, Limit Rotation, Maintain Volume and Damped Track to reach the
    // size of a production rig; drivers from transform channels (correctives)
    int ctrl_count = 0;
    while (a->bone_count < 300) {
        snprintf(name, sizeof name, "extra.%03d", ctrl_count);
        float x = 0.05f * (ctrl_count % 20), z = 3.5f + 0.05f * (ctrl_count / 20);
        int b = armature_add_bone(a, name, v3(x, 0.1f, z), v3(x, 0.2f, z));
        armature_set_bone_parent(a, b, ctrl_count % 3 == 0 ? 0 : b - 1, false);
        int type = (int[]){ CON_CHILD_OF, CON_TRACK_TO, CON_LIMIT_ROTATION, CON_MAINTAIN_VOLUME, CON_DAMPED_TRACK,
                            CON_COPY_LOCATION }[ctrl_count % 6];
        if (ncons < 200) {
            int k = bone_constraint_add(&a->bones[b], type);
            BoneConstraint* c = &a->bones[b].cons[k];
            snprintf(c->target, sizeof c->target, "%s", ctrl_count % 2 ? "neck.11" : "spine.06");
            if (type == CON_CHILD_OF) c->childof.set_inverse = true;
            if (type == CON_LIMIT_ROTATION) c->axis[0] = c->axis[2] = true, c->min[0] = -0.3f, c->max[0] = 0.3f;
            ncons++;
        }
        if (ndrv < 100) {
            int d = rig_driver_add(s, arm, name, CH_SCALE_Y, NULL);
            DriverVar* v = &s->rig.drivers[d].vars[0];
            v->type = DVAR_TRANSFORM;
            v->t[0].object = arm;
            snprintf(v->t[0].bone, TL_BONE_NAME_LEN, "spine.%02d", ctrl_count % 12);
            v->t[0].transform = DT_ROT_X;
            v->t[0].space = DSPACE_LOCAL;
            s->rig.drivers[d].type = DRIVER_EXPR;
            snprintf(s->rig.drivers[d].expr, sizeof s->rig.drivers[d].expr, "1 + abs(var) * 0.2");
            ndrv++;
        }
        ctrl_count++;
    }
    // animation: the controls and the properties
    int act = scene_add_action(s, "Anim");
    Action* ac = scene_action(s, act);
    for (int b = 0; b < a->bone_count; b++) {
        const char* bn = a->bones[b].name;
        bool ctrl = strstr(bn, "_ctrl") || strstr(bn, "_ik") || strstr(bn, "_pole") || strcmp(bn, "root") == 0;
        if (!ctrl) continue;
        for (int ch = CH_LOC_X; ch <= CH_LOC_Z; ch++) {
            FCurve* cu = action_ensure_curve(ac, bn, ch, NULL);
            for (int f = 1; f <= 49; f += 8) fcurve_insert(cu, (float)f, 0.2f * sinf(0.3f * f + b + ch));
        }
    }
    for (int i = 0; i < s->rig.prop_count; i++) {
        FCurve* cu = action_ensure_curve(ac, s->rig.props[i].bone, CH_PROP, s->rig.props[i].name);
        for (int f = 1; f <= 49; f += 12) fcurve_insert(cu, (float)f, 0.5f + 0.5f * sinf(0.2f * f + i));
    }
    s->objects[arm].layer_action[0] = act;
    return arm;
}

static int bench_rig(void) {
    static Scene s;
    scene_init_empty(&s);
    int arm = bench_rig_build(&s);
    Armature* a = object_armature(&s, &s.objects[arm]);
    anim_evaluate_scene(&s, 1.0f);
    scene_update_world(&s);
    RigStats st = rig_stats(&s);
    int full_constraints = 0;
    for (int b = 0; b < a->bone_count; b++) full_constraints += a->bones[b].con_count;
    printf("rig sintético: %d ossos, %d restrições, %d drivers (%d no lote), %d propriedades; %d nós, %d unidades, "
           "%d ciclos\n",
           a->bone_count, full_constraints, s.rig.driver_count, st.batch_drivers, s.rig.prop_count, st.nodes, st.units, st.cycles);
    const int frames = 2000;
    double t0 = tl_time_seconds();
    for (int f = 0; f < frames; f++) {
        anim_evaluate_scene(&s, (float)(1 + f % 48));
        scene_update_world(&s);
    }
    double t_play = (tl_time_seconds() - t0) * 1000.0 / frames;
    double t_eval_only = 0.0;
    // the graph alone, everything dirty (as playback, without the F-curves)
    t0 = tl_time_seconds();
    for (int f = 0; f < frames; f++) {
        rig_mark_dirty(&s);
        rig_evaluate(&s);
    }
    t_eval_only = (tl_time_seconds() - t0) * 1000.0 / frames;
    t0 = tl_time_seconds();
    for (int f = 0; f < frames; f++) scene_update_world(&s);
    double t_idle = (tl_time_seconds() - t0) * 1000.0 / frames;
    // one control moved (the animator dragging an IK control)
    int ik = armature_find_bone(a, "limb0_ik");
    t0 = tl_time_seconds();
    for (int f = 0; f < frames; f++) {
        a->bones[ik].loc.x = 0.001f * (float)f;
        scene_update_world(&s);
    }
    double t_drag = (tl_time_seconds() - t0) * 1000.0 / frames;
    printf("reprodução (F-curves + grafo): %.3f ms/quadro\n", t_play);
    printf("grafo inteiro (tudo sujo):     %.3f ms/quadro\n", t_eval_only);
    printf("parado (nada muda):            %.4f ms/quadro\n", t_idle);
    printf("arrastando um controle de IK:  %.3f ms/quadro (%d de %d nós)\n", t_drag, rig_stats(&s).evaluated, rig_stats(&s).nodes);
    scene_clear(&s);
    return 0;
}

// A scene to try the rig tools in the app: a spine chain with three control bones (circles) for a Spline IK, a leg
// with an IK target, and an empty "Prop" for Child Of.
static int make_rig_demo(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    scene_rename_object(&s, arm, "Rig");
    Armature* a = object_armature(&s, &s.objects[arm]);
    armature_rename_bone(a, 0, "root");
    a->bones[0].tail = v3(0, 0.6f, 0);
    int prev = 0;
    for (int i = 0; i < 4; i++) {
        char name[32];
        snprintf(name, sizeof name, "spine.%02d", i);
        int b = armature_add_bone(a, name, v3(0, 0, 1.0f + 0.4f * i), v3(0, 0, 1.4f + 0.4f * i));
        armature_set_bone_parent(a, b, prev, i > 0);
        prev = b;
    }
    const char* ctrl[3] = { "ctrl.hips", "ctrl.mid", "ctrl.chest" };
    for (int i = 0; i < 3; i++) {
        int b = armature_add_bone(a, ctrl[i], v3(0.0f, 0.0f, 1.0f + 0.8f * i), v3(0.0f, 0.0f, 1.3f + 0.8f * i));
        armature_set_bone_parent(a, b, 0, false);
        a->bones[b].shape = BSHAPE_CIRCLE;
        a->bones[b].shape_scale = 1.5f;
        a->bones[b].color = 2;
        a->bones[b].deform = false;
    }
    int thigh = armature_add_bone(a, "thigh", v3(0.3f, 0, 1.0f), v3(0.3f, 0.05f, 0.5f));
    armature_set_bone_parent(a, thigh, 0, false);
    int shin = armature_add_bone(a, "shin", v3(0.3f, 0.05f, 0.5f), v3(0.3f, 0, 0.05f));
    armature_set_bone_parent(a, shin, thigh, true);
    int ik = armature_add_bone(a, "foot_ik", v3(0.3f, 0, 0.05f), v3(0.3f, -0.3f, 0.05f));
    armature_set_bone_parent(a, ik, 0, false);
    a->bones[ik].shape = BSHAPE_SQUARE;
    a->bones[ik].color = 1;
    a->show_shapes = true;
    a->in_front = true;
    int e = scene_add_empty(&s, v3(1.2f, 0, 1.6f));
    scene_rename_object(&s, e, "Prop");
    s.objects[e].empty_size = 0.3f;
    scene_select_only(&s, arm);
    scene_update_world(&s);
    View3D v;
    view3d_init(&v);
    v.target = v3(0, 0, 1.2f);
    v.dist = 6.0f;
    char err[256];
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena gravada em %s\n" : "falhou: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
