// tlender_tests rigreport <file.blend|file.tlend> [tmpdir]: the character definition of every armature of a file, for
// the rigs that come from outside (Auto-Rig Pro, Rigify, Mixamo...): bones, deforming bones, the convention and the
// rig system found, the main roles with their bones and controls, what is missing, the class and the rest pose; then
// a drag of each hand and foot through the same path the viewport takes (the rig's hooks), with how much the pose
// jumps between two updates of the same target (flicker) and where the hand ended.
#include "../src/charmap.h"
#include "../src/pose_drag.h"
#include "../src/pose_ref.h"
#include "../src/pose_rigout.h"
#include "../src/joint_limits.h"

static void rr_drag_path(Scene* s, int oi, Armature* a, CharMap* m);

// Drags of the hands, a foot, the hips and the head through the rig's hooks (as the viewport does): where the handle's
// bone ended against the target, and how far the pose jumps between updates to the same target (flicker).
static void rr_drag(Scene* s, int oi, Armature* a, const CharMap* found) {
    CharMap* m = armature_charmap_ensure(a);
    if (!m) return;
    *m = *found;
    charlimit_preset_human(m);
    charmass_preset_human(m);
    static PoseRig r;
    poserig_init(&r, s, oi);
    r.opt.respect_ik = true;
    bool control = poserig_is_control_rig(a, m);
    static PoseDrag d;
    posedrag_init(&d);
    if (control) d.hooks = poserig_hooks(&r);
    if (getenv("TLENDER_RIGREPORT_NOTORSO")) d.opt.steady_torso = false;
    printf("   arrasto (%s, %d membros em IK):\n", control ? "rig de controle" : "esqueleto", control ? poserig_ik_limb_count(&r, a, m) : 0);
    static const struct { int handle, role; vec3 off; const char* name; } T[] = {
        { PH_HAND_L, CR_HAND_L, { 0.10f, -0.15f, 0.25f }, "mão E" },  { PH_HAND_R, CR_HAND_R, { -0.05f, -0.25f, 0.10f }, "mão D" },
        { PH_FOOT_R, CR_FOOT_R, { 0.0f, -0.20f, 0.15f }, "pé D" },     { PH_HIPS, CR_HIPS, { 0.0f, 0.0f, -0.10f }, "quadril" },
        { PH_HEAD, CR_HEAD, { 0.05f, -0.08f, 0.0f }, "cabeça" },
    };
    for (size_t k = 0; k < sizeof T / sizeof T[0]; k++) {
        scene_update_world(s);
        vec3 p;
        float q[4];
        if (!posedrag_handle_place(a, m, T[k].handle, &p, q)) {
            printf("     %s: sem alça\n", T[k].name);
            continue;
        }
        if (control) poserig_begin(&r);
        if (!posedrag_begin(&d, a, m, T[k].handle, false)) {
            printf("     %s: não começou\n", T[k].name);
            continue;
        }
        vec3 target = v3_add(p, T[k].off), last = v3(0, 0, 0);
        float jump = 0.0f, err = 0.0f;
        for (int it = 0; it < 6; it++) {
            posedrag_update(&d, a, m, target, NULL);
            scene_update_world(s);
            vec3 now;
            float nq[4];
            posedrag_handle_place(a, m, T[k].handle, &now, nq);
            if (it > 0) jump = fmaxf(jump, v3_len(v3_sub(now, last)));
            last = now;
            err = v3_len(v3_sub(now, target));
        }
        printf("     %s: erro no alvo %.1f mm, salto entre atualizações iguais %.2f mm, %d controles escritos, %d membros IK seguidos, %d deixados\n",
               T[k].name, err * 1000.0f, jump * 1000.0f, control ? r.controls : 0, control ? r.ik_limbs : 0, control ? r.ik_left : 0);
        posedrag_end(&d, a, m, false);
        if (control) poserig_cancel(&r);
    }
    posedrag_free(&d);
    if (control) rr_drag_path(s, oi, a, m);
}

// The angle (degrees) between two orientations of a bone in the armature's space.
static float rr_bone_turn(const Armature* a, int b, mat4 before) {
    float q0[4], q1[4];
    vec3 l, sc;
    mat4 r0, r1;
    mat4_decompose(before, &l, &r0, &sc);
    mat4_decompose(a->bones[b].pose, &l, &r1, &sc);
    quat_from_mat4(r0, q0);
    quat_from_mat4(r1, q1);
    float d = fabsf(q0[0] * q1[0] + q0[1] * q1[1] + q0[2] * q1[2] + q0[3] * q1[3]);
    return 2.0f * acosf(fminf(1.0f, d)) * 57.29578f;
}

// A drag the way the mouse makes it: many small steps along a path, the pose solved from the drag's start each time.
// Per handle: the worst jump of the knee / elbow plane between two steps, how far the chest and the hips turned
// (dragging a foot should not twist the torso much), the time of an update and of the rig's evaluation.
static void rr_drag_path(Scene* s, int oi, Armature* a, CharMap* m) {
    static PoseRig r;
    poserig_init(&r, s, oi);
    r.opt.respect_ik = true;
    {
        scene_update_world(s);
        int roles[64];
        float ex[64][3];
        int n = charlimit_check(a, m, roles, ex, 64);
        printf("     juntas fora do limite na pose de partida: %d\n", n);
        static const int SHOW[] = { CR_SPINE1, CR_THIGH_L, CR_SHIN_L, CR_FOOT_L, CR_UPPER_ARM_L, CR_FOREARM_L };
        for (size_t i = 0; i < sizeof SHOW / sizeof SHOW[0]; i++) {
            float ang[3] = { 0, 0, 0 };
            charlimit_angles(a, m, SHOW[i], ang);
            const CharRoleMap* rm = &m->roles[SHOW[i]];
            printf("       [%s] agora %.0f/%.0f/%.0f, faixa flex %.0f..%.0f abd %.0f..%.0f tor %.0f..%.0f\n", charrole_code(SHOW[i]), ang[0] * 57.3f,
                   ang[1] * 57.3f, ang[2] * 57.3f, rm->lim_min[0] * 57.3f, rm->lim_max[0] * 57.3f, rm->lim_min[1] * 57.3f, rm->lim_max[1] * 57.3f,
                   rm->lim_min[2] * 57.3f, rm->lim_max[2] * 57.3f);
        }
        for (int i = 0; i < n && i < 64; i++) {
            float ang[3] = { 0, 0, 0 };
            charlimit_angles(a, m, roles[i], ang);
            printf("       %-12s flexão %.0f abdução %.0f torção %.0f graus (passou %.0f / %.0f / %.0f)\n", charrole_code(roles[i]), ang[0] * 57.3f,
                   ang[1] * 57.3f, ang[2] * 57.3f, ex[i][0] * 57.3f, ex[i][1] * 57.3f, ex[i][2] * 57.3f);
        }
    }
    static PoseDrag d;
    posedrag_init(&d);
    d.hooks = poserig_hooks(&r);
    d.opt.floor_z = posedrag_rest_floor(a, m);
    if (getenv("TLENDER_RIGREPORT_NOLIMITS")) d.opt.limits = false;
    if (getenv("TLENDER_RIGREPORT_NOTORSO")) d.opt.steady_torso = false;
    // the paths: the amplitude of a half sine out (x), forward (y, the character looks along -Y) and a rise (z)
    static const struct { int handle, top, mid, end; float ax, ay, az; const char* name; } T[] = {
        { PH_FOOT_L, CR_THIGH_L, CR_SHIN_L, CR_FOOT_L, 0.25f, -0.35f, 0.25f, "pé E" },
        { PH_HAND_R, CR_UPPER_ARM_R, CR_FOREARM_R, CR_HAND_R, -0.15f, -0.35f, 0.3f, "mão D" },
        { PH_FOOT_R, CR_THIGH_R, CR_SHIN_R, CR_FOOT_R, -0.25f, -0.35f, 0.25f, "pé D" },
        { PH_HAND_L, CR_UPPER_ARM_L, CR_FOREARM_L, CR_HAND_L, -0.55f, -0.25f, 0.15f, "mão E cruzando o corpo" },
        { PH_HAND_R, CR_UPPER_ARM_R, CR_FOREARM_R, CR_HAND_R, 0.05f, -0.15f, 0.75f, "mão D para o alto" },
        { PH_HEAD, CR_UPPER_ARM_L, CR_FOREARM_L, CR_HAND_L, 0.12f, -0.25f, -0.2f, "cabeça para a frente" },
        { PH_HIPS, CR_THIGH_L, CR_SHIN_L, CR_FOOT_L, 0.05f, 0.12f, -0.35f, "quadril para baixo" },
    };
    for (size_t k = 0; k < sizeof T / sizeof T[0]; k++) {
        scene_update_world(s);
        vec3 p;
        if (!posedrag_handle_place(a, m, T[k].handle, &p, NULL)) continue;
        int chest = charmap_bone(a, m, CR_CHEST), hips = charmap_bone(a, m, CR_HIPS);
        int bt = charmap_bone(a, m, T[k].top), bm = charmap_bone(a, m, T[k].mid), be = charmap_bone(a, m, T[k].end);
        mat4 chest0 = a->bones[chest].pose, hips0 = a->bones[hips].pose;
        poserig_begin(&r);
        posedrag_begin(&d, a, m, T[k].handle, false);
        float worst_flip = 0.0f, chest_turn = 0.0f, hips_turn = 0.0f, worst_twist = 0.0f;
        int over = 0;
        double t_upd = 0.0, t_eval = 0.0;
        vec3 last_n = v3(0, 0, 0);
        int steps = 40;
        if (k == 0) {
            double c0 = tl_time_seconds();
            for (int i = 0; i < 20; i++) armature_update(a);
            double c1 = tl_time_seconds();
            for (int i = 0; i < 20; i++) {
                a->bones[0].quat[0] = 1.0f; // something changed: the evaluation is not skipped
                scene_update_world(s);
            }
            double c2 = tl_time_seconds();
            printf("       custo: armature_update %.2f ms, scene_update_world %.2f ms\n", 1000 * (c1 - c0) / 20, 1000 * (c2 - c1) / 20);
        }
        for (int i = 1; i <= steps; i++) {
            float t = (float)i / (float)steps * 3.14159f;
            vec3 off = v3(T[k].ax * sinf(t * 0.5f), T[k].ay * sinf(t * 0.5f), T[k].az * 0.5f * (1.0f - cosf(t)));
            double t0 = tl_time_seconds();
            posedrag_update(&d, a, m, v3_add(p, off), NULL);
            double t1 = tl_time_seconds();
            scene_update_world(s);
            double t2 = tl_time_seconds();
            t_upd += t1 - t0, t_eval += t2 - t1;
            vec3 h0 = bone_pose_head(&a->bones[bt]), h1 = bone_pose_head(&a->bones[bm]), h2 = bone_pose_head(&a->bones[be]);
            vec3 n = v3_cross(v3_sub(h1, h0), v3_sub(h2, h1));
            // the plane of a limb is only defined while it bends: a straight one has none to keep
            float bend = acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(v3_norm(v3_sub(h1, h0)), v3_norm(v3_sub(h2, h1)))))) * 57.29578f;
            if (bend < 15.0f) last_n = v3(0, 0, 0);
            else if (v3_len(n) > 1e-6f) {
                n = v3_norm(n);
                if (i > 1 && v3_len(last_n) > 0.5f) worst_flip = fmaxf(worst_flip, acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(n, last_n)))) * 57.29578f);
                last_n = n;
            }
            if (getenv("TLENDER_RIGREPORT_STEPS") && (int)k == atoi(getenv("TLENDER_RIGREPORT_STEPS")) - 1) {
                vec3 now;
                posedrag_handle_place(a, m, T[k].handle, &now, NULL);
                printf("       passo %2d: alvo (%.2f %.2f %.2f) chegou a %.1f mm, quadril %.1f graus, planted %d %d, chão %.3f, iter %d, erro objetivo %.1f mm\n", i,
                       p.x + off.x, p.y + off.y, p.z + off.z, 1000.0f * v3_len(v3_sub(now, v3_add(p, off))), rr_bone_turn(a, hips, hips0), d.planted[0],
                       d.planted[1], d.opt.floor_z, d.result.iterations, 1000.0 * d.result.goal_error);
                const int R[4] = { CR_HIPS, T[k].top, T[k].mid, T[k].end };
                printf("              ");
                for (int q = 1; q < 4; q++) {
                    float ang[3] = { 0, 0, 0 };
                    charlimit_angles(a, m, R[q], ang);
                    printf(" %s %.0f/%.0f/%.0f", charrole_code(R[q]), ang[0] * 57.3f, ang[1] * 57.3f, ang[2] * 57.3f);
                }
                printf("  limitou %d\n", d.result.limited);
            }
            // the comfort of the pose: the worst twist of the arms and the spine, and the joints past their limits
            static const int TW[] = { CR_UPPER_ARM_L, CR_FOREARM_L, CR_UPPER_ARM_R, CR_FOREARM_R, CR_SPINE1, CR_SPINE2, CR_CHEST, CR_NECK1, CR_HEAD };
            for (size_t q = 0; q < sizeof TW / sizeof TW[0]; q++) {
                float ang[3] = { 0, 0, 0 };
                if (charlimit_angles(a, m, TW[q], ang)) worst_twist = fmaxf(worst_twist, fabsf(ang[2]) * 57.29578f);
            }
            over = (int)fmaxf((float)over, (float)charlimit_check(a, m, NULL, NULL, 0));
            chest_turn = fmaxf(chest_turn, rr_bone_turn(a, chest, chest0));
            hips_turn = fmaxf(hips_turn, rr_bone_turn(a, hips, hips0));
        }
        vec3 now;
        posedrag_handle_place(a, m, T[k].handle, &now, NULL);
        printf("     %s (caminho de %d passos): plano do joelho/cotovelo pulou até %.1f graus num passo; peito girou %.1f, quadril %.1f graus; "
               "torção máx %.0f graus, %d juntas fora do limite; alvo final a %.1f mm; %.1f ms por passo\n",
               T[k].name, steps, worst_flip, chest_turn, hips_turn, worst_twist, over, 1000.0f * v3_len(v3_sub(now, v3_add(p, v3(T[k].ax, T[k].ay, T[k].az)))),
               1000.0 * t_upd / steps);
        posedrag_end(&d, a, m, false);
        poserig_cancel(&r);
    }
    posedrag_free(&d);
}

static void rr_armature(Scene* s, int oi) {
    Object* o = &s->objects[oi];
    Armature* a = object_armature(s, o);
    if (!a) return;
    int deform = 0;
    for (int b = 0; b < a->bone_count; b++) deform += a->bones[b].deform;
    printf("\n== %s: %d ossos, %d deformam\n", o->name, a->bone_count, deform);
    printf("   ossos:");
    for (int b = 0; b < a->bone_count; b++) printf("%s%s%s", b ? ", " : " ", a->bones[b].name, a->bones[b].deform ? "*" : "");
    printf("\n");
    CharMap* m = charmap_new();
    CharAnalysis rep;
    memset(&rep, 0, sizeof rep);
    bool ok = m && charmap_analyze(a, NULL, m, &rep);
    printf("   análise: %s; convenção \"%s\", classe %s, %d papéis (%d de %d principais), confiança %.2f, %d cadeias\n",
           ok ? "ok" : "falhou", rep.convention, charmap_class_code(rep.rig_class), rep.mapped, rep.main_mapped, rep.main_total,
           rep.confidence, rep.chains);
    if (ok) {
        CharClassInfo ci;
        memset(&ci, 0, sizeof ci);
        charmap_classify(a, m, &ci);
        printf("   classe: %s (%s), membros a mais %d, braço/perna %.2f, perna/altura %.2f\n", charmap_class_code(ci.rig_class),
               charmap_class_reason_name(ci.reason), ci.extra_limbs, ci.arm_leg_ratio, ci.leg_height_ratio);
        for (int c = 0; c < m->chain_count; c++)
            printf("   cadeia %s (%s): %s -> %s\n", m->chains[c].name, charmap_chain_kind_code(m->chains[c].kind), m->chains[c].first, m->chains[c].last);
    }
    for (int r = 0; ok && r < CR_COUNT; r++) {
        if (!charrole_main(r) && !charrole_is_twist(r) && r != CR_ROOT && r != CR_CHEST && r != CR_NECK1 && r != CR_CLAVICLE_L &&
            r != CR_CLAVICLE_R && r != CR_TOE_L && r != CR_TOE_R)
            continue;
        int b = charmap_bone(a, m, r), c = charmap_control(a, m, r);
        printf("   %-16s %-28s controle %s\n", charrole_code(r), b >= 0 ? a->bones[b].name : "-", c >= 0 && c != b ? a->bones[c].name : "-");
    }
    // how the main bones are driven: parent and constraints (type and target), what an animator poses
    static const char* const CN[] = { "-", "IK", "CopyLoc", "CopyRot", "CopyScale", "CopyTransf", "DampedTrack", "LimitLoc", "LimitRot",
                                      "LimitScale", "StretchTo", "ChildOf", "Armature", "Transformation", "TrackTo", "LockedTrack",
                                      "LimitDist", "MaintainVol", "Action", "SplineIK" };
    const char* watch = getenv("TLENDER_RIGREPORT_BONES");
    for (int b = 0; watch && b < a->bone_count; b++) {
        char key[TL_BONE_NAME_LEN + 2];
        snprintf(key, sizeof key, ",%s,", a->bones[b].name);
        char list[2048];
        snprintf(list, sizeof list, ",%s,", watch);
        if (!strstr(list, key)) continue;
        const Bone* bn = &a->bones[b];
        printf("   [%s] pai %s, deform %d, oculto %d, cabeça (%.3f %.3f %.3f) ponta (%.3f %.3f %.3f):", bn->name, bn->parent >= 0 ? a->bones[bn->parent].name : "-", bn->deform, bn->hide, bn->head.x, bn->head.y, bn->head.z, bn->tail.x, bn->tail.y, bn->tail.z);
        for (int c = 0; c < bn->con_count; c++)
            printf(" %s(%s%s%s, %.2f)", bn->cons[c].type < (int)(sizeof CN / sizeof CN[0]) ? CN[bn->cons[c].type] : "?", bn->cons[c].target,
                   bn->cons[c].pole[0] ? " pole " : "", bn->cons[c].pole, bn->cons[c].influence);
        printf("\n");
    }
    int np = 0;
    for (int i = 0; i < s->rig.prop_count; i++) {
        const CustomProp* p = &s->rig.props[i];
        if (p->object != oi) continue;
        if (np++ < 60 || strstr(p->name, "ik") || strstr(p->name, "IK")) printf("   prop %s[\"%s\"] = %g\n", p->bone[0] ? p->bone : "(objeto)", p->name, p->value);
    }
    printf("   %d propriedades\n", np);
    int nd = 0, nd_watch = 0;
    for (int i = 0; i < s->rig.driver_count; i++) {
        const Driver* d = &s->rig.drivers[i];
        if (d->object != oi) continue;
        nd++;
        char key[TL_BONE_NAME_LEN + 2], list[2048];
        snprintf(key, sizeof key, ",%s,", d->bone);
        snprintf(list, sizeof list, ",%s,", watch ? watch : "");
        if (!watch || !strstr(list, key) || nd_watch++ > 40) continue;
        printf("   driver %s ch %d prop \"%s\" tipo %d expr \"%s\" vars %d", d->bone, d->channel, d->prop, d->type, d->expr, d->var_count);
        for (int v = 0; v < d->var_count; v++) printf(" [%s %s %s]", d->vars[v].name, d->vars[v].t[0].bone, d->vars[v].t[0].prop);
        printf("\n");
    }
    printf("   %d drivers\n", nd);
    if (ok) {
        armature_update(a);
        float ang[2] = { 0, 0 };
        int rp = charpose_detect(a, m, ang);
        printf("   pose de descanso: %s (braços %.0f e %.0f graus abaixo da horizontal)\n", rp == CRP_T ? "T" : rp == CRP_A ? "A" : rp == CRP_OTHER ? "outra" : "?",
               ang[0], ang[1]);
    }
    if (ok && getenv("TLENDER_RIGREPORT_DRAG")) rr_drag(s, oi, a, m);
    charmap_free(m);
}

static int test_rigreport_main(int argc, char** argv) {
    if (argc < 3) {
        printf("uso: tlender_tests rigreport <arquivo.blend|.tlend>\n");
        return 2;
    }
    posemotion_set_enabled(true);
    static Scene s;
    scene_init_empty(&s);
    char err[512] = "";
    const char* path = argv[2];
    size_t n = strlen(path);
    bool ok;
    if (n > 6 && _stricmp(path + n - 6, ".blend") == 0) {
        BlendImportOptions o;
        blend_import_options_default(&o);
        o.append = false;
        o.materials = false;
        BlendImport imp;
        memset(&imp, 0, sizeof imp);
        ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
        blend_import_free(&imp);
    } else {
        View3D v;
        memset(&v, 0, sizeof v);
        ok = scene_load_file(&s, &v, path, err, sizeof err);
    }
    if (!ok) {
        printf("não abriu: %s\n", err);
        return 1;
    }
    scene_update_world(&s);
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_ARMATURE) rr_armature(&s, i);
    scene_clear(&s);
    return 0;
}
