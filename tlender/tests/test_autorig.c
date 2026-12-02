// Auto-rig tests (included by test_core.c; `tlender_tests autorig` runs only these): every meta-rig generates without
// cycles or warnings, the generated rig deforms nothing at rest, IK <-> FK snapping both ways, space switching that
// keeps the place, regeneration keeping weights / keys / pose, Symmetrize of the new constraints, the mirror of B-Bone
// pose values and .tlend v16. `tlender_tests bench-autorig` times Generate and the human rig on a 205 k vertex mesh.
#include "armature_mirror.h"
#include "autorig.h"
#include "meshpick.h"

static int ar_find(const Armature* a, const char* name) { return armature_find_bone(a, name); }

static float ar_mat_diff(mat4 a, mat4 b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b.m[i]));
    return d;
}

static CustomProp* ar_prop(Scene* s, int obj, const char* bone, const char* name) {
    int p = rig_prop_find(s, obj, bone, name);
    return p >= 0 ? &s->rig.props[p] : NULL;
}

// A mesh around the rig: small boxes along every DEF bone, weighted to it (and blended with its parent DEF near the
// head), bound with an Armature modifier. Returns the mesh object.
static int ar_body(Scene* s, int rig, int boxes_per_bone, float size) {
    Armature* a = object_armature(s, &s->objects[rig]);
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    for (int b = 0; b < a->bone_count; b++) {
        if (!a->bones[b].deform) continue;
        for (int i = 0; i < boxes_per_bone; i++) {
            float t = ((float)i + 0.5f) / (float)boxes_per_bone;
            vec3 c = v3_add(a->bones[b].head, v3_scale(v3_sub(a->bones[b].tail, a->bones[b].head), t));
            add_box_faces(m, c, size);
        }
    }
    mesh_rebuild(m);
    m->refcount = 1;
    uint32_t v = 0;
    for (int b = 0; b < a->bone_count; b++) {
        if (!a->bones[b].deform) continue;
        int g = mesh_vgroup_find(m, a->bones[b].name);
        if (g < 0) g = mesh_vgroup_add(m, a->bones[b].name);
        int p = a->bones[b].parent;
        int gp = p >= 0 && a->bones[p].deform ? mesh_vgroup_find(m, a->bones[p].name) : -1;
        if (p >= 0 && a->bones[p].deform && gp < 0) gp = mesh_vgroup_add(m, a->bones[p].name);
        for (int i = 0; i < boxes_per_bone; i++)
            for (int k = 0; k < 8; k++, v++) {
                bool blend = i == 0 && gp >= 0;
                m->vgroups[g].w[v] = blend ? 0.6f : 1.0f;
                if (blend) m->vgroups[gp].w[v] = 0.4f;
            }
    }
    m->weight_revision++;
    Object* o = scene_new_object(s, OBJ_MESH, "Body", v3(0, 0, 0));
    o->mesh = mi;
    int obj = s->object_count - 1;
    o->deform_modifier = true;
    o->deform_armature = rig;
    return obj;
}

// The largest distance between the deformed and the original vertices.
static float ar_rest_error(Scene* s, int body) {
    scene_evaluate(s, -1);
    const Object* o = &s->objects[body];
    const Mesh* src = &s->meshes[o->mesh];
    const Mesh* ev = object_eval_mesh(s, o);
    float err = 0.0f;
    for (uint32_t i = 0; i < src->vert_count; i++) err = fmaxf(err, v3_len(v3_sub(ev->co[i], src->co[i])));
    return err;
}

static int ar_generate(Scene* s, int preset, int* meta_out, AutoRigReport* rep) {
    scene_init_empty(s);
    int meta = scene_add_metarig(s, preset, v3(0, 0, 0));
    if (meta_out) *meta_out = meta;
    return autorig_generate(s, meta, rep);
}

static void test_autorig_presets(void) {
    printf("auto-rig: meta-rigs\n");
    for (int p = 0; p < METARIG_COUNT; p++) {
        static Scene s;
        int meta;
        AutoRigReport rep;
        int rig = ar_generate(&s, p, &meta, &rep);
        const Armature* ma = object_armature_c(&s, &s.objects[meta]);
        AutorigIssue is[32];
        int ni = autorig_validate(ma, is, 32);
        CHECK(ni == 0, "%s: %d aviso(s) no meta-rig (%s)", metarig_preset_name(p), ni, ni ? is[0].text : "");
        CHECK(rig >= 0, "%s: gerar falhou (%s)", metarig_preset_name(p), rep.error);
        if (rig < 0) {
            scene_clear(&s);
            continue;
        }
        CHECK(rep.warnings == 0, "%s: %d aviso(s)", metarig_preset_name(p), rep.warnings);
        CHECK(rig_cycle_count(&s) == 0, "%s: ciclos: %s", metarig_preset_name(p), rig_cycle_text(&s));
        const Armature* ra = object_armature_c(&s, &s.objects[rig]);
        CHECK(ra->autorig_rig && strcmp(ma->autorig_target, s.objects[rig].name) == 0, "%s: rig sem marca", metarig_preset_name(p));
        int missing = 0;
        for (int d = 0; d < s.rig.driver_count; d++) missing += rig_driver_error(&s, d) != NULL;
        CHECK(missing == 0, "%s: %d driver(s) com erro (%s)", metarig_preset_name(p), missing,
              missing ? rig_driver_error(&s, 0) : "");
        // every constraint resolves its targets
        int bad = 0;
        for (int b = 0; b < ra->bone_count; b++)
            for (int k = 0; k < ra->bones[b].con_count; k++) {
                const BoneConstraint* c = &ra->bones[b].cons[k];
                if (c->target[0] && ar_find(ra, c->target) < 0) {
                    bad++;
                    if (bad < 4) printf("    sem alvo: %s > %s (%s)\n", ra->bones[b].name, c->name, c->target);
                }
                if (c->pole[0] && ar_find(ra, c->pole) < 0) bad++;
                for (int j = 0; constraint_uses_list(c->type) && j < con_list_count(c); j++) {
                    char nm[TL_BONE_NAME_LEN];
                    con_list_get(c, j, nm);
                    if (ar_find(ra, nm) < 0) {
                        bad++;
                        if (bad < 4) printf("    sem alvo: %s > %s [%d] (%s)\n", ra->bones[b].name, c->name, j, nm);
                    }
                }
            }
        CHECK(bad == 0, "%s: %d alvo(s) sem osso", metarig_preset_name(p), bad);
        printf("  %-18s %3d ossos (%d controles, %d DEF, %d MCH), %d módulos, %d props, %d drivers, %.1f ms\n",
               metarig_preset_name(p), rep.bones, rep.ctrl, rep.def, rep.mch, rep.modules, rep.props, rep.drivers, rep.ms);
        int body = ar_body(&s, rig, 3, 0.01f);
        float err = ar_rest_error(&s, body);
        if (err >= 1e-4f) { // which DEF bones are off their rest
            int shown = 0;
            for (int b = 0; b < ra->bone_count && shown < 12; b++) {
                float d = ar_mat_diff(ra->bones[b].pose, ra->bones[b].rest);
                if (d > 1e-4f) {
                    int pa = ra->bones[b].parent;
                    printf("    %s fora do repouso: %g (pai %s)\n", ra->bones[b].name, d, pa >= 0 ? ra->bones[pa].name : "-");
                    shown++;
                }
            }
        }
        CHECK(err < 1e-4f, "%s: a malha se move em repouso (%g m)", metarig_preset_name(p), err);
        scene_clear(&s);
    }
}

static int ar_module_of(const Armature* a, const char* bone) {
    int b = ar_find(a, bone);
    return b >= 0 ? a->bones[b].rig_module : -1;
}

static Bone* ar_bone(Armature* a, const char* name) {
    int b = ar_find(a, name);
    return b >= 0 ? &a->bones[b] : NULL;
}

static void ar_rot(Bone* b, vec3 axis, float angle) { quat_from_axis_angle(v3_norm(axis), angle, b->quat); }

static void ar_snapshot(const Armature* a, const char* const* names, int n, mat4* out) {
    for (int i = 0; i < n; i++) {
        int b = ar_find(a, names[i]);
        out[i] = b >= 0 ? a->bones[b].pose : mat4_identity();
    }
}

static float ar_snapshot_diff(const Armature* a, const char* const* names, int n, const mat4* ref) {
    float d = 0.0f;
    for (int i = 0; i < n; i++) {
        int b = ar_find(a, names[i]);
        if (b >= 0) d = fmaxf(d, ar_mat_diff(a->bones[b].pose, ref[i]));
    }
    return d;
}

static vec3 ar_pos(const Armature* a, const char* name, bool tail) {
    int b = ar_find(a, name);
    if (b < 0) return v3(0, 0, 0);
    return tail ? bone_pose_tail(&a->bones[b]) : bone_pose_head(&a->bones[b]);
}

// The X flip on both sides of a matrix (the mirror of a frame).
static mat4 ar_flip(mat4 m) {
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            if ((c == 0) != (r == 0)) m.m[c * 4 + r] = -m.m[c * 4 + r];
    return m;
}

static void test_autorig_snap(void) {
    printf("auto-rig: IK/FK e snap nos dois sentidos\n");
    static Scene s;
    AutoRigReport rep;
    int rig = ar_generate(&s, METARIG_HUMAN, NULL, &rep);
    Armature* a = object_armature(&s, &s.objects[rig]);
    static const char* arm[3] = { "DEF-upper_arm.L", "DEF-forearm.L", "DEF-hand.L" };
    int mod = ar_module_of(a, "hand_ik.L");
    CustomProp* ikfk = ar_prop(&s, rig, "hand_ik.L", "IK_FK");
    CHECK(mod >= 0 && ikfk && ikfk->value == 1.0f, "braço: módulo e IK_FK (padrão FK)");
    if (!ikfk || mod < 0) {
        scene_clear(&s);
        return;
    }
    // an IK pose: the hand moved and turned, the pole moved
    ikfk->value = 0.0f;
    Bone* h = ar_bone(a, "hand_ik.L");
    h->loc = v3(-0.10f, -0.12f, -0.22f);
    ar_rot(h, v3(0.3f, 1.0f, 0.2f), 0.6f);
    ar_bone(a, "upper_arm_pole.L")->loc = v3(0.05f, 0.10f, -0.08f);
    scene_update_world(&s);
    mat4 ref[3], ref2[3];
    ar_snapshot(a, arm, 3, ref);
    CHECK(ar_mat_diff(a->bones[ar_find(a, "DEF-forearm.L")].pose, a->bones[ar_find(a, "DEF-forearm.L")].rest) > 0.05f,
          "braço: a pose IK dobra o braço");
    // the elbow stays a hinge: the forearm turns about the upper arm's X axis
    {
        const Bone* u = &a->bones[ar_find(a, "DEF-upper_arm.L")];
        const Bone* f = &a->bones[ar_find(a, "DEF-forearm.L")];
        vec3 xu = v3_norm(v3(u->pose.m[0], u->pose.m[1], u->pose.m[2])), xf = v3_norm(v3(f->pose.m[0], f->pose.m[1], f->pose.m[2]));
        CHECK(v3_dot(xu, xf) > 0.9999f, "braço: o cotovelo do IK é uma dobradiça (%g)", v3_dot(xu, xf));
    }
    bool ok = autorig_snap(&s, rig, mod, true, true);
    ikfk = ar_prop(&s, rig, "hand_ik.L", "IK_FK");
    float d = ar_snapshot_diff(a, arm, 3, ref);
    CHECK(ok && ikfk->value == 1.0f && d < 1e-4f, "snap IK -> FK: desvio %g", d);
    ok = autorig_snap(&s, rig, mod, false, true);
    ikfk = ar_prop(&s, rig, "hand_ik.L", "IK_FK");
    d = ar_snapshot_diff(a, arm, 3, ref);
    CHECK(ok && ikfk->value == 0.0f && d < 1e-4f, "snap FK -> IK (ida e volta): desvio %g", d);
    // an FK pose with the elbow bent about its axis: IK reproduces it exactly
    ikfk->value = 1.0f;
    ar_rot(ar_bone(a, "upper_arm_fk.L"), v3(0.2f, 0.5f, 1.0f), 0.7f);
    ar_rot(ar_bone(a, "forearm_fk.L"), v3(1, 0, 0), 0.8f);
    ar_rot(ar_bone(a, "hand_fk.L"), v3(1.0f, 0.2f, 0.4f), 0.5f);
    scene_update_world(&s);
    ar_snapshot(a, arm, 3, ref2);
    ok = autorig_snap(&s, rig, mod, false, true);
    d = ar_snapshot_diff(a, arm, 3, ref2);
    CHECK(ok && d < 1e-4f, "snap FK -> IK: desvio %g", d);
    ok = autorig_snap(&s, rig, mod, true, true);
    d = ar_snapshot_diff(a, arm, 3, ref2);
    CHECK(ok && d < 1e-4f, "snap IK -> FK (ida e volta): desvio %g", d);

    // leg with foot roll
    static const char* leg[4] = { "DEF-thigh.L", "DEF-shin.L", "DEF-foot.L", "DEF-toe.L" };
    int lmod = ar_module_of(a, "foot_ik.L");
    CustomProp* lik = ar_prop(&s, rig, "foot_ik.L", "IK_FK");
    CHECK(lmod >= 0 && lik && lik->value == 0.0f, "perna: módulo e IK_FK (padrão IK)");
    Bone* f = ar_bone(a, "foot_ik.L");
    f->loc = v3(0.05f, 0.18f, 0.10f);
    ar_rot(f, v3(0.2f, 0.3f, 1.0f), 0.4f);
    ar_prop(&s, rig, "foot_ik.L", "Roll")->value = 25.0f;
    ar_prop(&s, rig, "foot_ik.L", "Heel")->value = 10.0f;
    ar_rot(ar_bone(a, "toe_ik.L"), v3(1, 0, 0), 0.3f);
    scene_update_world(&s);
    mat4 lref[4];
    ar_snapshot(a, leg, 4, lref);
    ok = autorig_snap(&s, rig, lmod, true, true);
    d = ar_snapshot_diff(a, leg, 4, lref);
    CHECK(ok && d < 1e-4f, "perna: snap IK -> FK com rolagem do pé: desvio %g", d);
    ok = autorig_snap(&s, rig, lmod, false, true);
    d = ar_snapshot_diff(a, leg, 4, lref);
    CHECK(ok && d < 1e-4f && ar_prop(&s, rig, "foot_ik.L", "Roll")->value == 0.0f,
          "perna: snap FK -> IK zera a rolagem e mantém a pose: desvio %g", d);
    // Snap + key over a range: keys on every frame, IK_FK constant
    int frames = autorig_snap_key(&s, rig, lmod, true, 5, 8, 0);
    const Action* act = scene_action_c(&s, s.objects[rig].layer_action[0]);
    const FCurve* c = act ? action_find_curve_c(act, "foot_ik.L", CH_PROP, "IK_FK") : NULL;
    const FCurve* fc = act ? action_find_curve_c(act, "thigh_fk.L", CH_ROT_X, "") : NULL;
    CHECK(frames == 4 && c && c->count == 4 && c->keys[0].interp == INTERP_CONSTANT && fc && fc->count == 4,
          "snap + key num intervalo: %d quadros", frames);
    scene_clear(&s);
}

static void test_autorig_space(void) {
    printf("auto-rig: troca de espaço mantendo a posição\n");
    static Scene s;
    AutoRigReport rep;
    int rig = ar_generate(&s, METARIG_HUMAN, NULL, &rep);
    Armature* a = object_armature(&s, &s.objects[rig]);
    char names[8][32];
    int n = autorig_space_names(&s, rig, "hand_ik.L", "Space", names, 8);
    CHECK(n == 5 && strcmp(names[1], TR("Raiz")) == 0 && strcmp(names[4], TR("Cabeça")) == 0, "espaços da mão: %d", n);
    CHECK(ar_prop(&s, rig, "hand_ik.L", "Space")->value == 1.0f, "espaço padrão: Raiz");
    Bone* torso = ar_bone(a, "torso");
    torso->loc = v3(0.1f, 0.05f, 0.02f);
    ar_rot(torso, v3(0.2f, 0.1f, 1.0f), 0.4f);
    ar_bone(a, "hand_ik.L")->loc = v3(0.02f, 0.05f, -0.1f);
    scene_update_world(&s);
    int hb = ar_find(a, "hand_ik.L"), db = ar_find(a, "DEF-hand.L");
    mat4 before = a->bones[hb].pose, dbefore = a->bones[db].pose;
    bool ok = autorig_prop_set_keep(&s, rig, "hand_ik.L", "Space", 2.0f, false, 1.0f, 0);
    float d = ar_mat_diff(a->bones[hb].pose, before), dd = ar_mat_diff(a->bones[db].pose, dbefore);
    CHECK(ok && ar_prop(&s, rig, "hand_ik.L", "Space")->value == 2.0f && d < 1e-5f && dd < 1e-5f,
          "Raiz -> Torso mantendo a posição: %g / %g", d, dd);
    vec3 p0 = v3(a->bones[hb].pose.m[12], a->bones[hb].pose.m[13], a->bones[hb].pose.m[14]);
    vec3 t0 = ar_pos(a, "torso", false);
    torso->loc.y += 0.1f;
    scene_update_world(&s);
    vec3 p1 = v3(a->bones[hb].pose.m[12], a->bones[hb].pose.m[13], a->bones[hb].pose.m[14]);
    vec3 dt = v3_sub(ar_pos(a, "torso", false), t0);
    CHECK(v3_len(dt) > 0.09f && v3_len(v3_sub(v3_sub(p1, p0), dt)) < 1e-4f, "no espaço do torso a mão segue o torso (%g)",
          v3_len(v3_sub(v3_sub(p1, p0), dt)));
    // with keys: the frame before holds the old space, the frame keeps the place
    before = a->bones[hb].pose;
    ok = autorig_prop_set_keep(&s, rig, "hand_ik.L", "Space", 1.0f, true, 10.0f, 0);
    const Action* act = scene_action_c(&s, s.objects[rig].layer_action[0]);
    const FCurve* c = act ? action_find_curve_c(act, "hand_ik.L", CH_PROP, "Space") : NULL;
    CHECK(ok && c && c->count == 2 && c->keys[0].interp == INTERP_CONSTANT, "keys do espaço nos quadros 9 e 10");
    anim_evaluate_scene(&s, 9.0f);
    scene_update_world(&s);
    mat4 at9 = a->bones[hb].pose;
    float s9 = ar_prop(&s, rig, "hand_ik.L", "Space")->value;
    anim_evaluate_scene(&s, 10.0f);
    scene_update_world(&s);
    mat4 at10 = a->bones[hb].pose;
    float s10 = ar_prop(&s, rig, "hand_ik.L", "Space")->value;
    CHECK(s9 == 2.0f && s10 == 1.0f && ar_mat_diff(at9, before) < 1e-4f && ar_mat_diff(at10, before) < 1e-4f,
          "com keys: espaço %g -> %g, posição %g / %g", s9, s10, ar_mat_diff(at9, before), ar_mat_diff(at10, before));
    // the head's isolate rotation keeps the head's world rotation when the chest turns
    scene_clear(&s);
    rig = ar_generate(&s, METARIG_HUMAN, NULL, &rep);
    a = object_armature(&s, &s.objects[rig]);
    int head = ar_find(a, "DEF-head");
    ar_prop(&s, rig, "head", "Isolate")->value = 1.0f;
    ar_rot(ar_bone(a, "chest"), v3(0.3f, 1.0f, 0.2f), 0.5f);
    scene_update_world(&s);
    mat4 r = a->bones[head].pose, rr = a->bones[head].rest;
    float rot_diff = 0.0f;
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < 3; i++) rot_diff = fmaxf(rot_diff, fabsf(r.m[k * 4 + i] - rr.m[k * 4 + i]));
    CHECK(rot_diff < 1e-4f, "cabeça isolada: rotação mantida (%g)", rot_diff);
    CHECK(v3_len(v3_sub(ar_pos(a, "DEF-head", false), ar_pos(a, "DEF-neck", true))) < 1e-4f, "cabeça isolada fica no pescoço");
    ar_prop(&s, rig, "head", "Isolate")->value = 0.0f;
    scene_update_world(&s);
    r = a->bones[head].pose;
    rot_diff = 0.0f;
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < 3; i++) rot_diff = fmaxf(rot_diff, fabsf(r.m[k * 4 + i] - rr.m[k * 4 + i]));
    CHECK(rot_diff > 0.1f, "cabeça sem isolar segue o peito (%g)", rot_diff);
    scene_clear(&s);
}

static float ar_twist_about(mat4 m, mat4 rest, vec3 axis) { // the rotation of the X axis about axis, rest to pose
    vec3 x0 = v3(rest.m[0], rest.m[1], rest.m[2]), x1 = v3(m.m[0], m.m[1], m.m[2]);
    x0 = v3_norm(v3_sub(x0, v3_scale(axis, v3_dot(x0, axis))));
    x1 = v3_norm(v3_sub(x1, v3_scale(axis, v3_dot(x1, axis))));
    return atan2f(v3_dot(v3_cross(x0, x1), axis), v3_dot(x0, x1));
}

static void test_autorig_mechanics(void) {
    printf("auto-rig: estica, rolagem do pé, curl, torção da coluna, seleção pela malha\n");
    static Scene s;
    AutoRigReport rep;
    int rig = ar_generate(&s, METARIG_HUMAN, NULL, &rep);
    Armature* a = object_armature(&s, &s.objects[rig]);
    CHECK(rep.ms < 100.0f, "gerar o humano: %.1f ms", rep.ms);
    // stretch: the chain reaches up to its limit
    ar_prop(&s, rig, "hand_ik.L", "IK_FK")->value = 0.0f;
    ar_bone(a, "hand_ik.L")->loc = v3(0, 1.0f, 0); // along the hand's Y: far out
    vec3 sh = ar_pos(a, "DEF-upper_arm.L", false);
    float L = v3_len(v3_sub(ar_pos(a, "DEF-upper_arm.L", true), sh)) + v3_len(v3_sub(ar_pos(a, "DEF-forearm.L", true), ar_pos(a, "DEF-forearm.L", false)));
    scene_update_world(&s);
    float reach1 = v3_len(v3_sub(ar_pos(a, "DEF-forearm.L", true), ar_pos(a, "DEF-upper_arm.L", false)));
    ar_prop(&s, rig, "hand_ik.L", "IK_Stretch")->value = 0.0f;
    scene_update_world(&s);
    float reach0 = v3_len(v3_sub(ar_pos(a, "DEF-forearm.L", true), ar_pos(a, "DEF-upper_arm.L", false)));
    CHECK(fabsf(reach1 - 1.25f * L) < 1e-3f && fabsf(reach0 - L) < 1e-3f, "IK elástico: %g e %g (L %g)", reach1, reach0, L);
    CHECK(v3_len(v3_sub(ar_pos(a, "DEF-hand.L", false), ar_pos(a, "DEF-forearm.L", true))) < 1e-4f, "a mão fica no punho");
    // foot roll
    vec3 toe0 = ar_pos(a, "DEF-toe.L", true), ank0 = ar_pos(a, "DEF-foot.L", false);
    CustomProp* roll = ar_prop(&s, rig, "foot_ik.L", "Roll");
    roll->value = -20.0f;
    scene_update_world(&s);
    CHECK(ar_pos(a, "DEF-toe.L", true).z > toe0.z + 0.02f, "rolar -20: a ponta sobe (calcanhar)");
    roll->value = 20.0f;
    scene_update_world(&s);
    CHECK(ar_pos(a, "DEF-foot.L", false).z > ank0.z + 0.02f && fabsf(ar_pos(a, "DEF-toe.L", true).z - toe0.z) < 1e-3f,
          "rolar 20: o calcanhar sobe na bola do pé, a ponta fica");
    float ank30;
    roll->value = 30.0f;
    scene_update_world(&s);
    ank30 = ar_pos(a, "DEF-foot.L", false).z;
    roll->value = 60.0f;
    scene_update_world(&s);
    CHECK(ar_pos(a, "DEF-foot.L", false).z > ank30 + 0.02f && v3_len(v3_sub(ar_pos(a, "DEF-toe.L", true), toe0)) < 1e-3f,
          "rolar 60: gira na ponta");
    roll->value = 0.0f;
    // finger curl
    vec3 tip0 = ar_pos(a, "DEF-f_index.03.L", true);
    ar_prop(&s, rig, "f_index.01.L", "Curl")->value = 1.0f;
    scene_update_world(&s);
    {
        vec3 knuckle = ar_pos(a, "DEF-f_index.01.L", false), tip1 = ar_pos(a, "DEF-f_index.03.L", true);
        float before = v3_len(v3_sub(tip0, knuckle)), after = v3_len(v3_sub(tip1, knuckle));
        CHECK(tip1.z < tip0.z - 0.005f && after < 0.6f * before, "curl 1 fecha o dedo para a palma (%g -> %g)", before, after);
    }
    vec3 ctrl_tail = ar_pos(a, "f_index.03.L", true);
    CHECK(v3_len(v3_sub(ctrl_tail, ar_pos(a, "DEF-f_index.03.L", true))) < 1e-4f, "os controles seguem o curl");
    // spine twist: the chest's twist reaches the top of the spine; the hips' stays at the bottom
    int top = ar_find(a, "DEF-spine.003"), bottom = ar_find(a, "DEF-spine");
    vec3 up = v3(0, 0, 1);
    ar_rot(ar_bone(a, "chest"), v3(0, 1, 0), 0.5f);
    scene_update_world(&s);
    float tw_top = ar_twist_about(a->bones[top].pose, a->bones[top].rest, up);
    int chest = ar_find(a, "chest");
    float tw_chest = ar_twist_about(a->bones[chest].pose, a->bones[chest].rest, up);
    CHECK(tw_top * tw_chest > 0.0f && fabsf(tw_top) > 0.5f * fabsf(tw_chest), "torção do peito no topo: %g (peito %g)",
          tw_top, tw_chest);
    ar_rot(ar_bone(a, "chest"), v3(0, 1, 0), 0.0f);
    ar_rot(ar_bone(a, "hips"), v3(0, 1, 0), 0.5f);
    scene_update_world(&s);
    int hips = ar_find(a, "hips");
    float tw_hips = ar_twist_about(a->bones[hips].pose, a->bones[hips].rest, up);
    float tw_bottom = ar_twist_about(a->bones[bottom].pose, a->bones[bottom].rest, up);
    tw_top = ar_twist_about(a->bones[top].pose, a->bones[top].rest, up);
    CHECK(tw_bottom * tw_hips > 0.0f && fabsf(tw_bottom) > 0.8f * fabsf(tw_hips) && fabsf(tw_top) < 0.4f * fabsf(tw_hips),
          "torção do quadril embaixo: %g, topo %g (quadril %g)", tw_bottom, tw_top, tw_hips);
    // mesh picking: the controls of the regions
    struct {
        const char* def;
        const char* ctrl;
    } picks[] = { { "DEF-forearm.L", "forearm_fk.L" }, { "DEF-foot.L", "foot_ik.L" }, { "DEF-spine", "hips" },
                  { "DEF-spine.003", "chest" }, { "DEF-f_index.02.L", "f_index.02.L" }, { "DEF-head", "head" },
                  { "DEF-hand.R", "hand_fk.R" }, { "DEF-eye.L", "eye_target.L" } };
    int wrong = 0;
    for (size_t i = 0; i < sizeof picks / sizeof picks[0]; i++) {
        const Bone* b = ar_bone(a, picks[i].def);
        if (!b || strcmp(b->pick_bone, picks[i].ctrl) != 0) {
            wrong++;
            printf("    %s -> %s\n", picks[i].def, b ? b->pick_bone : "?");
        }
    }
    CHECK(wrong == 0 && a->mesh_pick, "seleção pela malha: %d controle(s) errado(s)", wrong);
    // the modules for the animator
    RigModuleInfo mods[64];
    int nm = autorig_modules(a, mods, 64);
    int arms = 0, fingers = 0;
    for (int i = 0; i < nm; i++) {
        arms += mods[i].type == RMOD_ARM && mods[i].holder >= 0 && mods[i].ik_ctrl >= 0 && mods[i].pole >= 0;
        fingers += mods[i].type == RMOD_FINGER;
    }
    CHECK(nm == 20 && arms == 2 && fingers == 10, "módulos: %d (%d braços, %d dedos)", nm, arms, fingers);
    int sel = autorig_select_module(a, mods[0].id, false);
    CHECK(sel > 0, "selecionar módulo");
    sel = autorig_select_side(a, 2, false);
    int wrong_side = 0;
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].select && a->bones[b].name[strlen(a->bones[b].name) - 1] != 'R') wrong_side++;
    CHECK(sel > 10 && wrong_side == 0, "selecionar o lado R: %d (%d de fora)", sel, wrong_side);
    scene_clear(&s);
    // twist bones instead of B-Bones
    int meta;
    scene_init_empty(&s);
    meta = scene_add_metarig(&s, METARIG_HUMAN_SIMPLE, v3(0, 0, 0));
    Armature* ma = object_armature(&s, &s.objects[meta]);
    ma->bones[ar_find(ma, "upper_arm.L")].rigmod.twist = RTWIST_BONES;
    ma->bones[ar_find(ma, "upper_arm.R")].rigmod.twist = RTWIST_BONES;
    rig = autorig_generate(&s, meta, &rep);
    a = object_armature(&s, &s.objects[rig]);
    int body = ar_body(&s, rig, 2, 0.01f);
    float err = ar_rest_error(&s, body);
    CHECK(rig >= 0 && ar_find(a, "DEF-forearm.004.L") >= 0 && ar_find(a, "MCH-forearm.R") >= 0 && err < 1e-4f,
          "ossos de torção: gerados, repouso %g", err);
    ar_rot(ar_bone(a, "hand_fk.L"), v3(0, 1, 0), 0.8f);
    scene_update_world(&s);
    int tb = ar_find(a, "DEF-forearm.004.L");
    vec3 ax = v3_norm(v3_sub(a->bones[tb].tail, a->bones[tb].head));
    float tw = ar_twist_about(a->bones[tb].pose, a->bones[tb].rest, ax);
    CHECK(fabsf(tw) > 0.6f && fabsf(tw) < 0.8f, "torção da mão no último osso de torção: %g", tw);
    scene_clear(&s);
}

static void test_autorig_regenerate(void) {
    printf("auto-rig: regenerar mantém malhas, pesos, keys e pose\n");
    static Scene s;
    AutoRigReport rep;
    int meta;
    int rig = ar_generate(&s, METARIG_HUMAN, &meta, &rep);
    Armature* a = object_armature(&s, &s.objects[rig]);
    int body = ar_body(&s, rig, 2, 0.01f);
    Mesh* m = &s.meshes[s.objects[body].mesh];
    int groups = m->vgroup_count;
    double wsum = 0.0;
    for (int g = 0; g < m->vgroup_count; g++)
        for (uint32_t v = 0; v < m->vert_count; v++) wsum += m->vgroups[g].w[v];
    // keys on a control, a pose, a property value, a picker button moved by the rigger
    Bone* h = ar_bone(a, "hand_ik.L");
    h->loc = v3(0.1f, 0, 0);
    anim_key_bone(&s, rig, ar_find(a, "hand_ik.L"), 1.0f, KEY_ALL, 0, 0);
    h->loc = v3(0.2f, 0, 0);
    anim_key_bone(&s, rig, ar_find(a, "hand_ik.L"), 20.0f, KEY_ALL, 0, 0);
    ar_rot(ar_bone(a, "upper_arm_fk.L"), v3(1, 0, 0), 0.3f);
    ar_prop(&s, rig, "hand_ik.L", "IK_FK")->value = 0.3f;
    Bone* pk = ar_bone(a, "torso");
    pk->picker_custom = true;
    pk->picker[0] = 0.5f;
    pk->picker[1] = 0.25f;
    scene_update_world(&s);
    // the same meta-rig again: nothing changes
    uint32_t rev = a->revision;
    int objects = s.object_count;
    int rig2 = autorig_generate(&s, meta, &rep);
    a = object_armature(&s, &s.objects[rig]);
    CHECK(rig2 == rig && !rep.created && rep.unchanged && a->revision == rev && s.object_count == objects,
          "regenerar sem mudanças: nada trocado");
    // a module option changes: an IK on the index finger
    Armature* ma = object_armature(&s, &s.objects[meta]);
    ma->bones[ar_find(ma, "f_index.01.L")].rigmod.flags |= RMF_IK;
    rig2 = autorig_generate(&s, meta, &rep);
    a = object_armature(&s, &s.objects[rig]);
    m = &s.meshes[s.objects[body].mesh];
    double wsum2 = 0.0;
    for (int g = 0; g < m->vgroup_count; g++)
        for (uint32_t v = 0; v < m->vert_count; v++) wsum2 += m->vgroups[g].w[v];
    CHECK(rig2 == rig && !rep.created && !rep.unchanged && s.object_count == objects, "regenerar: o mesmo objeto");
    CHECK(ar_find(a, "f_index_ik.L") >= 0 && ar_find(a, "f_index_ik.R") >= 0, "regenerar: os ossos novos");
    CHECK(s.objects[body].deform_armature == rig && m->vgroup_count == groups && fabs(wsum2 - wsum) < 1e-6,
          "regenerar: a malha continua ligada e com os pesos");
    const Action* act = scene_action_c(&s, s.objects[rig].layer_action[0]);
    const FCurve* c = act ? action_find_curve_c(act, "hand_ik.L", CH_LOC_X, "") : NULL;
    CHECK(c && c->count == 2 && fabsf(c->keys[1].value - 0.2f) < 1e-6f, "regenerar: as keys do controle");
    Bone* u = ar_bone(a, "upper_arm_fk.L");
    float q[4];
    quat_from_axis_angle(v3(1, 0, 0), 0.3f, q);
    CHECK(u && fabsf(u->quat[1] - q[1]) < 1e-6f, "regenerar: a pose");
    CHECK(fabsf(ar_prop(&s, rig, "hand_ik.L", "IK_FK")->value - 0.3f) < 1e-6f, "regenerar: o valor das propriedades");
    pk = ar_bone(a, "torso");
    CHECK(pk && pk->picker_custom && pk->picker[0] == 0.5f, "regenerar: o botão do seletor movido");
    CHECK(rig_cycle_count(&s) == 0, "regenerar: sem ciclos");
    // the rest pose still deforms nothing
    anim_evaluate_scene(&s, 1.0f);
    for (int b = 0; b < a->bone_count; b++) {
        a->bones[b].loc = v3(0, 0, 0);
        quat_identity(a->bones[b].quat);
        a->bones[b].scale = v3(1, 1, 1);
    }
    ar_prop(&s, rig, "hand_ik.L", "IK_FK")->value = 1.0f;
    s.objects[rig].layer_action[0] = -1;
    float err = ar_rest_error(&s, body);
    CHECK(err < 1e-4f, "regenerado: repouso %g", err);
    scene_clear(&s);
}

static void test_autorig_symmetrize(void) {
    printf("auto-rig: simetrizar as restrições novas\n");
    static Scene s;
    scene_init_empty(&s);
    int obj = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[obj]);
    a->bone_count = 0;
    armature_add_bone(a, "ctrl.L", v3(0.5f, 0.0f, 1.0f), v3(0.5f, 0.1f, 1.3f));
    armature_add_bone(a, "t1.L", v3(0.3f, 0.0f, 1.0f), v3(0.35f, 0.2f, 1.0f));
    armature_add_bone(a, "t2.L", v3(0.7f, 0.0f, 1.0f), v3(0.7f, 0.0f, 1.2f));
    int co = armature_add_bone(a, "own_co.L", v3(0.6f, 0.2f, 1.1f), v3(0.8f, 0.25f, 1.15f));
    int ar = armature_add_bone(a, "own_arm.L", v3(0.4f, -0.2f, 0.9f), v3(0.45f, -0.2f, 1.2f));
    int xf = armature_add_bone(a, "own_xf.L", v3(0.2f, 0.3f, 0.8f), v3(0.25f, 0.5f, 0.85f));
    armature_add_bone(a, "c1.L", v3(0.9f, 0, 0.5f), v3(0.9f, 0, 0.6f));
    armature_add_bone(a, "c2.L", v3(1.0f, 0, 0.8f), v3(1.0f, 0, 0.9f));
    int sp1 = armature_add_bone(a, "sp1.L", v3(0.9f, 0, 0.5f), v3(0.95f, 0, 0.65f));
    int sp2 = armature_add_bone(a, "sp2.L", v3(0.95f, 0, 0.65f), v3(1.0f, 0, 0.8f));
    armature_set_bone_parent(a, sp2, sp1, true);
    for (int b = 0; b < a->bone_count; b++) a->bones[b].roll = 0.1f * (float)b;
    BoneConstraint* c = &a->bones[co].cons[bone_constraint_add(&a->bones[co], CON_CHILD_OF)];
    snprintf(c->target, sizeof c->target, "ctrl.L");
    c = &a->bones[ar].cons[bone_constraint_add(&a->bones[ar], CON_ARMATURE)];
    con_list_add(c, "t1.L", 0.3f);
    con_list_add(c, "t2.L", 0.7f);
    c = &a->bones[xf].cons[bone_constraint_add(&a->bones[xf], CON_TRANSFORMATION)];
    snprintf(c->target, sizeof c->target, "ctrl.L");
    constraint_xform_set_mode(c, 0, 1);
    float fmin[3] = { -0.2f, -0.1f, 0.0f }, fmax[3] = { 0.3f, 0.4f, 0.5f }, tmin[3] = { -0.5f, 0.2f, -0.3f },
          tmax[3] = { 0.6f, -0.4f, 0.7f };
    memcpy(c->xform.from_min, fmin, sizeof fmin);
    memcpy(c->xform.from_max, fmax, sizeof fmax);
    memcpy(c->xform.to_min, tmin, sizeof tmin);
    memcpy(c->xform.to_max, tmax, sizeof tmax);
    c->xform.map[0] = 1; // owner X from the target's Y
    c->xform.map[1] = 0;
    c = &a->bones[sp2].cons[bone_constraint_add(&a->bones[sp2], CON_SPLINE_IK)];
    const char* sl[2] = { "c1.L", "c2.L" };
    con_list_set(c, sl, 2);
    c->chain = 2;
    // the Child Of's inverse taken with the target moved
    Bone* ctrl = &a->bones[ar_find(a, "ctrl.L")];
    ctrl->loc = v3(0.1f, 0.2f, -0.05f);
    ar_rot(ctrl, v3(0.3f, 0.4f, 1.0f), 0.5f);
    armature_update(a);
    mat4 inv_l = a->bones[co].cons[0].childof.inverse;
    for (int b = 0; b < a->bone_count; b++) a->bones[b].select = true;
    int made = armature_symmetrize(a, -1);
    CHECK(made == 10, "simetrizar: %d ossos", made);
    const Bone* r_co = ar_bone(a, "own_co.R");
    const Bone* r_ar = ar_bone(a, "own_arm.R");
    const Bone* r_xf = ar_bone(a, "own_xf.R");
    const Bone* r_sp = ar_bone(a, "sp2.R");
    if (!r_co || !r_ar || !r_xf || !r_sp) {
        CHECK(false, "simetrizar: ossos espelhados");
        scene_clear(&s);
        return;
    }
    CHECK(strcmp(r_co->cons[0].target, "ctrl.R") == 0 && ar_mat_diff(r_co->cons[0].childof.inverse, ar_flip(inv_l)) < 1e-6f,
          "Child Of: alvo e inverso espelhados");
    char n0[TL_BONE_NAME_LEN], n1[TL_BONE_NAME_LEN];
    con_list_get(&r_ar->cons[0], 0, n0);
    con_list_get(&r_ar->cons[0], 1, n1);
    CHECK(strcmp(n0, "t1.R") == 0 && strcmp(n1, "t2.R") == 0 && r_ar->cons[0].list.weight[0] == 0.3f &&
              r_ar->cons[0].list.weight[1] == 0.7f,
          "Armature: alvos espelhados, pesos mantidos");
    con_list_get(&r_sp->cons[0], 0, n0);
    con_list_get(&r_sp->cons[0], 1, n1);
    CHECK(strcmp(n0, "c1.R") == 0 && strcmp(n1, "c2.R") == 0, "Spline IK: lista espelhada");
    // the mirrored poses give mirrored results
    const char* pairs[4] = { "ctrl", "t1", "t2", "c2" };
    for (int i = 0; i < 4; i++) {
        char ln[32], rn[32];
        snprintf(ln, sizeof ln, "%s.L", pairs[i]);
        snprintf(rn, sizeof rn, "%s.R", pairs[i]);
        Bone* l = ar_bone(a, ln);
        Bone* r = ar_bone(a, rn);
        if (i) {
            l->loc = v3(0.05f * (float)i, -0.03f, 0.08f);
            ar_rot(l, v3(0.2f, 1.0f, 0.3f * (float)i), 0.3f);
        }
        r->loc = v3(-l->loc.x, l->loc.y, l->loc.z);
        r->quat[0] = l->quat[0];
        r->quat[1] = l->quat[1];
        r->quat[2] = -l->quat[2];
        r->quat[3] = -l->quat[3];
    }
    armature_update(a);
    const char* owners[4] = { "own_co", "own_arm", "own_xf", "sp2" };
    for (int i = 0; i < 4; i++) {
        char ln[32], rn[32];
        snprintf(ln, sizeof ln, "%s.L", owners[i]);
        snprintf(rn, sizeof rn, "%s.R", owners[i]);
        float d = ar_mat_diff(ar_bone(a, rn)->pose, ar_flip(ar_bone(a, ln)->pose));
        CHECK(d < 1e-4f, "%s: pose do lado R = espelho do L (%g)", owners[i], d);
    }
    scene_clear(&s);
}

static void test_autorig_bbone_mirror(void) {
    printf("auto-rig: espelho dos valores de pose dos B-Bones\n");
    static Scene s;
    scene_init_empty(&s);
    int obj = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[obj]);
    a->bone_count = 0;
    int p = armature_add_bone(a, "root", v3(0, 0, 0.8f), v3(0, 0, 1.0f));
    int l = armature_add_bone(a, "bb.L", v3(0.3f, 0.0f, 1.0f), v3(0.6f, 0.1f, 1.2f));
    a->bones[l].roll = 0.4f;
    armature_set_bone_parent(a, l, p, false);
    a->bones[l].bbone_segments = 6;
    a->bones[l].select = true;
    armature_symmetrize(a, -1);
    int r = ar_find(a, "bb.R");
    BBoneCurve* c = &a->bones[l].bbone_pose;
    c->curve_in_x = 0.2f;
    c->curve_in_z = 0.15f;
    c->curve_out_x = -0.1f;
    c->roll_in = 0.3f;
    c->roll_out = -0.2f;
    c->ease_in = 0.5f;
    c->scale_in = v3(1.2f, 1.0f, 0.8f);
    a->bones[r].bbone_pose = *c;
    bbone_curve_mirror(&a->bones[r].bbone_pose);
    CHECK(a->bones[r].bbone_pose.curve_in_x == -0.2f && a->bones[r].bbone_pose.curve_in_z == 0.15f &&
              a->bones[r].bbone_pose.roll_out == 0.2f && a->bones[r].bbone_pose.ease_in == 0.5f,
          "valores: curva X e rolagens trocam de sinal");
    armature_update(a);
    const mat4* jl = armature_bbone_joints(a, l, false);
    const mat4* jr = armature_bbone_joints(a, r, false);
    const mat4* dl = armature_bbone_deform_mats(a, l);
    const mat4* dr = armature_bbone_deform_mats(a, r);
    float dj = 0.0f, dd = 0.0f;
    for (int k = 0; jl && jr && dl && dr && k <= 6; k++) {
        dj = fmaxf(dj, ar_mat_diff(jr[k], ar_flip(jl[k])));
        dd = fmaxf(dd, ar_mat_diff(dr[k], ar_flip(dl[k])));
    }
    CHECK(jl && jr && dj < 1e-5f && dd < 1e-5f, "B-Bone espelhado: juntas %g, deformação %g", dj, dd);
    // Mirror Animation flips the keyed values
    int ai = scene_add_action(&s, "BB");
    Action* act = scene_action(&s, ai);
    FCurve* cx = action_ensure_curve(act, "bb.L", CH_PROP, "bbone_curveinx");
    fcurve_insert(cx, 1.0f, 0.2f);
    FCurve* cz = action_ensure_curve(act, "bb.L", CH_PROP, "bbone_curveinz");
    fcurve_insert(cz, 1.0f, 0.15f);
    FCurve* cr = action_ensure_curve(act, "bb.L", CH_PROP, "bbone_rollout");
    fcurve_insert(cr, 1.0f, -0.2f);
    MirrorActionOptions opt = { 0 };
    MirrorActionReport mrep;
    anim_mirror_action(act, a, &opt, &mrep);
    const FCurve* mx = action_find_curve_c(act, "bb.R", CH_PROP, "bbone_curveinx");
    const FCurve* mz = action_find_curve_c(act, "bb.R", CH_PROP, "bbone_curveinz");
    const FCurve* mr = action_find_curve_c(act, "bb.R", CH_PROP, "bbone_rollout");
    CHECK(mx && mz && mr && mx->keys[0].value == -0.2f && mz->keys[0].value == 0.15f && mr->keys[0].value == 0.2f,
          "Espelhar animação: curva X e rolagem dos B-Bones invertidas");
    scene_clear(&s);
}

static void test_autorig_validate(void) {
    printf("auto-rig: avisos do meta-rig e Detectar controles com Child Of\n");
    static Scene s;
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_ARM, v3(0, 0, 0));
    Armature* ma = object_armature(&s, &s.objects[meta]);
    AutorigIssue is[16];
    CHECK(autorig_validate(ma, is, 16) == 0, "braço: sem avisos");
    int up = ar_find(ma, "upper_arm.L");
    ma->bones[up].roll += 1.0f;
    int n = autorig_validate(ma, is, 16);
    CHECK(n == 1 && is[0].level == AUTORIG_ISSUE_WARNING && is[0].bone == up, "rolagem fora da dobra: %d aviso(s)", n);
    CHECK(autorig_fix_roll(ma, up) == 1 && autorig_validate(ma, is, 16) == 0, "Corrigir rolagem");
    // a straight elbow
    int fa = ar_find(ma, "forearm.L"), hand = ar_find(ma, "hand.L");
    vec3 d = v3_norm(v3_sub(ma->bones[up].tail, ma->bones[up].head));
    ma->bones[fa].tail = v3_add(ma->bones[fa].head, v3_scale(d, 0.25f));
    ma->bones[hand].head = ma->bones[fa].tail;
    ma->bones[hand].tail = v3_add(ma->bones[hand].head, v3_scale(d, 0.1f));
    n = autorig_validate(ma, is, 16);
    bool straight = false;
    for (int i = 0; i < n && i < 16; i++) straight |= is[i].bone == fa;
    CHECK(straight, "cotovelo reto: aviso");
    // a leg module on a lone bone: an error, Generate refuses
    int lone = armature_add_bone(ma, "lone", v3(0, 0, 0), v3(0, 0, 0.5f));
    rig_module_defaults(&ma->bones[lone].rigmod, RMOD_LEG);
    AutoRigReport rep;
    int rig = autorig_generate(&s, meta, &rep);
    CHECK(rig < 0 && rep.error[0], "cadeia curta: erro (%s)", rep.error);
    scene_clear(&s);
    // Detect Controls follows a Child Of
    scene_init_empty(&s);
    int obj = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[obj]);
    armature_rename_bone(a, 0, "ctrl");
    a->bones[0].deform = false;
    int def = armature_add_bone(a, "DEF-part", v3(0.2f, 0, 0), v3(0.2f, 0, 0.4f));
    BoneConstraint* c = &a->bones[def].cons[bone_constraint_add(&a->bones[def], CON_CHILD_OF)];
    snprintf(c->target, sizeof c->target, "ctrl");
    meshpick_detect_controls(a);
    CHECK(strcmp(a->bones[def].pick_bone, "ctrl") == 0, "Detectar controles segue o Child Of (%s)", a->bones[def].pick_bone);
    // a driver reading a bone's channels (Transform space) follows them on the same frame
    int di = rig_driver_add(&s, obj, "DEF-part", CH_LOC_X, NULL);
    Driver* dr = &s.rig.drivers[di];
    dr->vars[0].type = DVAR_TRANSFORM;
    snprintf(dr->vars[0].t[0].bone, sizeof dr->vars[0].t[0].bone, "ctrl");
    dr->vars[0].t[0].transform = DT_LOC_Y;
    dr->vars[0].t[0].space = DSPACE_TRANSFORM;
    rig_touch(&s);
    scene_update_world(&s);
    a->bones[0].loc.y = 0.25f;
    scene_update_world(&s);
    CHECK(fabsf(a->bones[def].loc.x - 0.25f) < 1e-6f, "driver de canal (espaço Transform) atualiza no mesmo quadro (%g)",
          a->bones[def].loc.x);
    scene_clear(&s);
}

static void test_autorig_file(void) {
    printf("auto-rig: .tlend v16\n");
    static Scene s, t;
    AutoRigReport rep;
    int meta;
    int rig = ar_generate(&s, METARIG_HUMAN, &meta, &rep);
    Armature* a = object_armature(&s, &s.objects[rig]);
    Bone* pk = ar_bone(a, "chest");
    pk->picker_custom = true;
    pk->picker[0] = -0.3f;
    pk->picker[1] = 1.1f;
    Armature* ma = object_armature(&s, &s.objects[meta]);
    ma->bones[ar_find(ma, "upper_arm.L")].rigmod.stretch_max = 1.5f;
    ma->bones[ar_find(ma, "spine")].rigmod.pivot = 2;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, "autorig_v16.tlend", err, sizeof err);
    CHECK(ok, "salvar: %s", err);
    ok = ok && scene_load_file(&t, &v, "autorig_v16.tlend", err, sizeof err);
    CHECK(ok, "abrir: %s", err);
    if (!ok) {
        scene_clear(&s);
        return;
    }
    const Armature* ma2 = object_armature_c(&t, &t.objects[meta]);
    const Armature* a2 = object_armature_c(&t, &t.objects[rig]);
    int mod_diff = 0, tag_diff = 0;
    for (int b = 0; b < ma->bone_count; b++) mod_diff += memcmp(&ma->bones[b].rigmod, &ma2->bones[b].rigmod, sizeof(RigModule)) != 0;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone *x = &a->bones[b], *y = &a2->bones[b];
        tag_diff += x->rig_role != y->rig_role || x->rig_kind != y->rig_kind || x->rig_index != y->rig_index ||
                    x->rig_module != y->rig_module || x->rig_mtype != y->rig_mtype || x->picker_custom != y->picker_custom ||
                    x->picker[0] != y->picker[0] || x->picker[1] != y->picker[1];
    }
    CHECK(mod_diff == 0 && tag_diff == 0, "módulos (%d) e marcas do rig (%d) iguais", mod_diff, tag_diff);
    CHECK(strcmp(ma2->autorig_target, s.objects[rig].name) == 0 && a2->autorig_rig && !ma2->autorig_rig && a2->mesh_pick,
          "o meta-rig aponta o rig, o rig é marcado");
    RigModuleInfo m1[64], m2[64];
    CHECK(autorig_modules(a, m1, 64) == autorig_modules(a2, m2, 64), "os mesmos módulos");
    int objects = t.object_count;
    int rig2 = autorig_generate(&t, meta, &rep);
    CHECK(rig2 == rig && !rep.created && t.object_count == objects, "regenerar depois de abrir: o mesmo rig");
    // a file without the new lines (v15) opens with no modules
    scene_clear(&t);
    scene_clear(&s);
}

static void ar_tube(Mesh* m, vec3 a, vec3 b, float r, int around, int rings);

// Mesh picking on a generated rig: a click on the middle of each limb's mesh selects the control of its deform bone.
static void test_autorig_mesh_pick(void) {
    printf("auto-rig: seleção pela malha\n");
    static Scene s;
    AutoRigReport rep;
    int meta;
    int rig = ar_generate(&s, METARIG_HUMAN, &meta, &rep);
    Armature* a = object_armature(&s, &s.objects[rig]);
    ar_body(&s, rig, 2, 0.02f);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    MeshPick mp = { 0 };
    const char* defs[] = { "DEF-forearm.L", "DEF-upper_arm.L", "DEF-thigh.R", "DEF-shin.L", "DEF-spine.002" };
    for (int i = 0; i < (int)(sizeof defs / sizeof defs[0]); i++) {
        int d = ar_find(a, defs[i]);
        if (d < 0) continue;
        const Bone* b = &a->bones[d];
        vec3 c = v3_scale(v3_add(b->head, b->tail), 0.5f);
        c = v3_add(c, v3_scale(v3_sub(b->tail, b->head), 0.25f)); // inside the second box
        MeshPickHit hit;
        bool h = meshpick_ray(&mp, &s, rig, v3(c.x, c.y - 5.0f, c.z), v3(0, 1, 0), &hit);
        int want = meshpick_control(a, d);
        CHECK(h && hit.count > 0 && hit.bones[0] == want, "%s: clique seleciona %s (%s)", defs[i],
              want >= 0 ? a->bones[want].name : "?", h && hit.count ? a->bones[hit.bones[0]].name : "nada");
    }
    meshpick_free(&mp);
    scene_clear(&s);
    // The demo body (tubes on the meta-rig's deform bones) with automatic weights, as Ctrl+P in the app.
    rig = ar_generate(&s, METARIG_HUMAN, &meta, &rep);
    a = object_armature(&s, &s.objects[rig]);
    const Armature* ma = object_armature_c(&s, &s.objects[meta]);
    int mi = scene_alloc_mesh(&s);
    Mesh* m = &s.meshes[mi];
    for (int b = 0; b < ma->bone_count; b++) {
        const Bone* x = &ma->bones[b];
        if (!x->deform) continue;
        float len = v3_len(v3_sub(x->tail, x->head));
        bool finger = strncmp(x->name, "f_", 2) == 0 || strncmp(x->name, "thumb", 5) == 0;
        float r = finger ? 0.009f : strncmp(x->name, "spine", 5) == 0 ? 0.14f : strncmp(x->name, "head", 4) == 0 ? 0.10f
                : strncmp(x->name, "eye", 3) == 0 ? 0.012f : fminf(0.06f, 0.25f * len);
        ar_tube(m, x->head, x->tail, r, finger ? 6 : 12, finger ? 2 : 6);
    }
    mesh_rebuild(m);
    m->refcount = 1;
    armature_create_weights(a, mat4_identity(), m, WEIGHTS_AUTO);
    Object* o = scene_new_object(&s, OBJ_MESH, "Corpo", v3(0, 0, 0));
    o->mesh = mi;
    o->deform_modifier = true;
    o->deform_armature = rig;
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    memset(&mp, 0, sizeof mp);
    const char* defs2[] = { "DEF-forearm.L", "DEF-upper_arm.L", "DEF-thigh.R", "DEF-shin.L" };
    for (int i = 0; i < (int)(sizeof defs2 / sizeof defs2[0]); i++) {
        int d = ar_find(a, defs2[i]);
        if (d < 0) continue;
        const Bone* b = &a->bones[d];
        vec3 c = v3_scale(v3_add(b->head, b->tail), 0.5f);
        MeshPickHit hit;
        bool h = meshpick_ray(&mp, &s, rig, v3(c.x, c.y - 5.0f, c.z), v3(0, 1, 0), &hit);
        int want = meshpick_control(a, d);
        CHECK(h && hit.count > 0 && hit.bones[0] == want, "pesos automáticos, %s: clique seleciona %s (%s)", defs2[i],
              want >= 0 ? a->bones[want].name : "?", h && hit.count ? a->bones[hit.bones[0]].name : "nada");
    }
    meshpick_free(&mp);
    scene_clear(&s);
}

static void test_autorig_all(void) {
    test_autorig_mesh_pick();
    test_autorig_presets();
    test_autorig_snap();
    test_autorig_space();
    test_autorig_mechanics();
    test_autorig_regenerate();
    test_autorig_symmetrize();
    test_autorig_bbone_mirror();
    test_autorig_validate();
    test_autorig_file();
}

// The distance from p to a segment.
static float ar_seg_dist(vec3 p, vec3 a, vec3 b) {
    vec3 ab = v3_sub(b, a);
    float l2 = v3_dot(ab, ab), t = l2 > 0.0f ? clampf(v3_dot(v3_sub(p, a), ab) / l2, 0.0f, 1.0f) : 0.0f;
    return v3_len(v3_sub(p, v3_add(a, v3_scale(ab, t))));
}

// tlender_tests bench-autorig: Generate on the human meta-rig, and the generated rig animated on a 205 k vertex mesh
// (the weights-scene tube: 128 x 1600, sized to the rig, each vertex on its two nearest DEF bones).
static int bench_autorig(void) {
    static Scene s;
    AutoRigReport rep;
    double best = 1e9, sum = 0.0;
    for (int run = 0; run < 20; run++) {
        int rig = ar_generate(&s, METARIG_HUMAN, NULL, &rep);
        if (rig < 0) return 1;
        best = fmin(best, rep.ms);
        sum += rep.ms;
        if (run < 19) scene_clear(&s);
    }
    printf("gerar o rig humano: %d ossos (%d controles, %d DEF, %d MCH), %d drivers; %.2f ms (média %.2f de 20)\n", rep.bones,
           rep.ctrl, rep.def, rep.mch, rep.drivers, best, sum / 20.0);
    int meta = 0, rig = 1;
    double t0 = tl_time_seconds();
    autorig_generate(&s, meta, &rep);
    printf("regenerar sem mudanças: %.2f ms\n", (tl_time_seconds() - t0) * 1000.0);
    Armature* ma = object_armature(&s, &s.objects[meta]);
    ma->bones[armature_find_bone(ma, "f_index.01.L")].rigmod.flags ^= RMF_IK;
    t0 = tl_time_seconds();
    autorig_generate(&s, meta, &rep);
    printf("regenerar com um módulo mudado: %.2f ms\n", (tl_time_seconds() - t0) * 1000.0);
    // the mesh
    int tube = add_tube(&s, 128, 1600, 1.8f, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[tube].mesh];
    Armature* a = object_armature(&s, &s.objects[rig]);
    for (uint32_t v = 0; v < m->vert_count; v++) { // a 0.25 m tube: the body's width
        m->co[v].x *= 0.5f;
        m->co[v].y *= 0.5f;
    }
    int def[256], nd = 0, grp[256];
    for (int b = 0; b < a->bone_count && nd < 256; b++)
        if (a->bones[b].deform) {
            def[nd] = b;
            grp[nd++] = mesh_vgroup_add(m, a->bones[b].name);
        }
    for (uint32_t v = 0; v < m->vert_count; v++) {
        int b0 = 0, b1 = 0;
        float d0 = 1e9f, d1 = 1e9f;
        for (int i = 0; i < nd; i++) {
            float d = ar_seg_dist(m->co[v], a->bones[def[i]].head, a->bones[def[i]].tail);
            if (d < d0) {
                d1 = d0, b1 = b0;
                d0 = d, b0 = i;
            } else if (d < d1) {
                d1 = d, b1 = i;
            }
        }
        float w0 = 1.0f / (d0 + 1e-3f), w1 = 1.0f / (d1 + 1e-3f);
        m->vgroups[grp[b0]].w[v] = w0 / (w0 + w1);
        m->vgroups[grp[b1]].w[v] += w1 / (w0 + w1);
    }
    m->weight_revision++;
    mesh_rebuild(m);
    s.objects[tube].deform_modifier = true;
    s.objects[tube].deform_armature = rig;
    // an animation of the controls: arms in IK, legs walking, torso and chest turning, fingers curling
    const char* moved[] = { "hand_ik.L", "hand_ik.R", "foot_ik.L", "foot_ik.R", "torso", "chest", "head", "upper_arm_pole.L" };
    ar_prop(&s, rig, "hand_ik.L", "IK_FK")->value = 0.0f;
    ar_prop(&s, rig, "hand_ik.R", "IK_FK")->value = 0.0f;
    for (int f = 1; f <= 48; f += 6) {
        float t = (float)f / 48.0f * 2.0f * TL_PI;
        for (size_t i = 0; i < sizeof moved / sizeof moved[0]; i++) {
            Bone* b = ar_bone(a, moved[i]);
            b->loc = v3(0.05f * sinf(t + (float)i), 0.04f * cosf(t * 2.0f + (float)i), 0.03f * sinf(t * 3.0f));
            ar_rot(b, v3(0.3f, 1.0f, 0.2f * (float)i), 0.3f * sinf(t + (float)i));
            anim_key_bone(&s, rig, armature_find_bone(a, moved[i]), (float)f, KEY_ALL, 0, 0);
        }
        anim_key_prop(&s, rig, "f_index.01.L", "Curl", 0.5f + 0.5f * sinf(t), (float)f, 0);
    }
    printf("malha: %u vértices, %d grupos; rig: %d ossos, %d drivers\n", m->vert_count, m->vgroup_count, a->bone_count,
           s.rig.driver_count);
    scene_evaluate(&s, -1); // first deformation: the influences
    double tr = 0.0, td = 0.0;
    int frames = 0;
    for (int pass = 0; pass < 3; pass++)
        for (int f = 1; f <= 48; f++, frames++) {
            double a0 = tl_time_seconds();
            anim_evaluate_scene(&s, (float)f);
            double a1 = tl_time_seconds();
            scene_evaluate(&s, -1);
            double a2 = tl_time_seconds();
            tr += a1 - a0;
            td += a2 - a1;
        }
    printf("reprodução: %.3f ms/quadro (keys + rig %.3f ms, deformação %.3f ms), %d quadros\n", (tr + td) * 1000.0 / frames,
           tr * 1000.0 / frames, td * 1000.0 / frames, frames);
    // dragging a control: the rig alone, then the rig and the mesh
    Bone* h = ar_bone(a, "hand_ik.L");
    double tdrag = 0.0, tfull = 0.0;
    RigStats st = rig_stats(&s);
    for (int i = 0; i < 100; i++) {
        h->loc.x += 0.001f;
        double a0 = tl_time_seconds();
        scene_update_world(&s);
        double a1 = tl_time_seconds();
        st = rig_stats(&s);
        scene_evaluate(&s, -1);
        double a2 = tl_time_seconds();
        tdrag += a1 - a0;
        tfull += a2 - a0;
    }
    printf("arrastar a mão IK: rig %.3f ms (%d de %d nós), com a malha %.3f ms\n", tdrag * 10.0, st.evaluated, st.nodes,
           tfull * 10.0);
    scene_clear(&s);
    return 0;
}

// A closed tube of `around` x `rings` around a segment (radius r), into m.
static void ar_tube(Mesh* m, vec3 a, vec3 b, float r, int around, int rings) {
    vec3 y = v3_norm(v3_sub(b, a));
    vec3 x = fabsf(y.z) < 0.9f ? v3_norm(v3_cross(y, v3(0, 0, 1))) : v3(1, 0, 0);
    vec3 z = v3_cross(x, y);
    uint32_t v0 = m->vert_count;
    for (int i = 0; i <= rings; i++) {
        vec3 c = v3_add(a, v3_scale(v3_sub(b, a), (float)i / (float)rings));
        for (int k = 0; k < around; k++) {
            float t = 2.0f * TL_PI * (float)k / (float)around;
            mesh_add_vert(m, v3_add(c, v3_add(v3_scale(x, r * cosf(t)), v3_scale(z, r * sinf(t)))));
        }
    }
    for (int i = 0; i < rings; i++)
        for (int k = 0; k < around; k++) {
            uint32_t p = v0 + (uint32_t)(i * around + k), q = v0 + (uint32_t)(i * around + (k + 1) % around);
            // Outward normals: the automatic weights (bone heat) trust them, as Blender's
            uint32_t f[4] = { p, p + (uint32_t)around, q + (uint32_t)around, q };
            mesh_add_face(m, f, 4);
        }
    uint32_t cap[32];
    for (int k = 0; k < around && k < 32; k++) cap[k] = v0 + (uint32_t)k;
    mesh_add_face(m, cap, (uint32_t)around);
    for (int k = 0; k < around && k < 32; k++) cap[k] = v0 + (uint32_t)(rings * around + around - 1 - k);
    mesh_add_face(m, cap, (uint32_t)around);
}

// tlender_tests autorig-demo <file>: a body made of tubes along the human meta-rig's bones (no rig: Add > Armature >
// Human, Generate Rig and Ctrl+P with automatic weights make it one), with a camera and a light.
static int make_autorig_demo(const char* path) {
    static Scene s, tmp;
    scene_init_empty(&tmp);
    int meta = scene_add_metarig(&tmp, METARIG_HUMAN, v3(0, 0, 0));
    const Armature* ma = object_armature_c(&tmp, &tmp.objects[meta]);
    scene_init_empty(&s);
    int mi = scene_alloc_mesh(&s);
    Mesh* m = &s.meshes[mi];
    for (int b = 0; b < ma->bone_count; b++) {
        const Bone* x = &ma->bones[b];
        if (!x->deform) continue;
        float len = v3_len(v3_sub(x->tail, x->head));
        bool finger = strncmp(x->name, "f_", 2) == 0 || strncmp(x->name, "thumb", 5) == 0;
        float r = finger ? 0.009f : strncmp(x->name, "spine", 5) == 0 ? 0.14f : strncmp(x->name, "head", 4) == 0 ? 0.10f
                : strncmp(x->name, "eye", 3) == 0 ? 0.012f : fminf(0.06f, 0.25f * len);
        ar_tube(m, x->head, x->tail, r, finger ? 6 : 12, finger ? 2 : 6);
    }
    mesh_rebuild(m);
    m->refcount = 1;
    Object* o = scene_new_object(&s, OBJ_MESH, "Corpo", v3(0, 0, 0));
    o->mesh = mi;
    mesh_set_smooth(&s.meshes[o->mesh], true);
    scene_add_camera(&s, v3(0.0f, -6.0f, 1.2f), v3(1.5708f, 0.0f, 0.0f));
    scene_add_light(&s, v3(2.0f, -3.0f, 4.0f));
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s (%u vértices)\n", path, ok ? "ok" : err, m->vert_count);
    scene_clear(&s);
    scene_clear(&tmp);
    return ok ? 0 : 1;
}
