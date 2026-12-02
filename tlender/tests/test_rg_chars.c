// A diagnosis of the retarget onto real characters (onda RG 3): `tlender_tests rg-personagens <character> [source]`.
// <character>: a .tlend or an .fbx with a skinned rig (the user's files: only read, nothing kept); [source]: an RGB MoCap
// project folder (its corrected_initial result, as the Mocap tab puts it in the scene) or an FBX of the RGB MoCap
// (default: tests/data/fbx/rgbmocap/exmr_a_ref.fbx). The Retarget window's defaults (retarget_job.c), the bake into a new
// action, then frame by frame: each limb segment's direction on the target against the source's (world space), the
// feet against the floor, the bones' lengths. Not in the suite: it needs files from outside the repository.
#include "io_fbx.h"
#include "mocap_engine_scene.h"
#include "retarget_job.h"

static int rgc_load_source(Scene* s, const char* path) {
    char err[512] = "";
    if (path && strstr(path, ".fbx") == NULL) {
        MocapRigMotion m;
        memset(&m, 0, sizeof m);
        if (!mocap_rig_motion_load(path, "corrected_initial", &m, err, sizeof err)) {
            printf("  fonte: %s\n", err);
            return -1;
        }
        MocapRigSceneOptions o;
        memset(&o, 0, sizeof o);
        o.name = "Mocap ExMR";
        o.set_fps = o.set_range = true;
        int obj = mocap_rig_motion_to_scene(s, &m, &o, err, sizeof err);
        mocap_rig_motion_free(&m);
        if (obj < 0) printf("  fonte: %s\n", err);
        return obj;
    }
    char def[1024];
    if (!path) snprintf(def, sizeof def, "%s/tests/data/fbx/rgbmocap/exmr_a_ref.fbx", TLENDER_SOURCE_DIR), path = def;
    int before = s->object_count;
    IoImportOptions io;
    io_import_options_default(&io);
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    if (!fbx_import_file(s, path, &io, &rep, err, sizeof err)) {
        printf("  fonte: %s\n", err);
        return -1;
    }
    for (int i = before; i < s->object_count; i++)
        if (object_armature(s, &s->objects[i])) return i;
    return -1;
}

static vec3 rgc_world(const Scene* s, int obj, int role) {
    const Armature* a = object_armature((Scene*)s, (Object*)&s->objects[obj]);
    int b = a && a->charmap ? charmap_bone(a, a->charmap, role) : -1;
    if (b < 0) return v3(NAN, NAN, NAN);
    return mat4_mul_point(object_matrix(&s->objects[obj]), bone_pose_head(&a->bones[b]));
}

static void rgc_roles(const Scene* s, int obj, const char* side) {
    const Armature* a = object_armature((Scene*)s, (Object*)&s->objects[obj]);
    printf("  %s \"%s\": %d ossos, objeto em (%.2f %.2f %.2f), escala %.3f\n", side, s->objects[obj].name, a->bone_count, (double)s->objects[obj].loc.x,
           (double)s->objects[obj].loc.y, (double)s->objects[obj].loc.z, (double)s->objects[obj].scale.x);
    printf("    papéis:");
    int missing = 0;
    for (int r = CR_ROOT; r < CR_COUNT; r++) {
        int b = a->charmap ? charmap_bone(a, a->charmap, r) : -1;
        if (charrole_is_finger(r) || charrole_is_twist(r)) continue;
        if (b >= 0) printf(" %s=%s", charrole_code(r), a->bones[b].name);
        else if (charrole_main(r)) printf(" [%s FALTA]", charrole_code(r)), missing++;
    }
    int fingers = 0;
    for (int r = CR_ROOT; r < CR_COUNT; r++) fingers += charrole_is_finger(r) && a->charmap && charmap_bone(a, a->charmap, r) >= 0;
    printf("\n    dedos mapeados: %d de 30; principais faltando: %d\n", fingers, missing);
}

static const int RGC_SEG[][2] = { { CR_HIPS, CR_CHEST },      { CR_CHEST, CR_HEAD },        { CR_CLAVICLE_L, CR_UPPER_ARM_L }, { CR_UPPER_ARM_L, CR_FOREARM_L },
                                  { CR_FOREARM_L, CR_HAND_L }, { CR_UPPER_ARM_R, CR_FOREARM_R }, { CR_FOREARM_R, CR_HAND_R }, { CR_THIGH_L, CR_SHIN_L },
                                  { CR_SHIN_L, CR_FOOT_L },    { CR_FOOT_L, CR_TOE_L },      { CR_THIGH_R, CR_SHIN_R },    { CR_SHIN_R, CR_FOOT_R },
                                  { CR_FOOT_R, CR_TOE_R },     { CR_HAND_L, CR_MIDDLE1_L } };
#define RGC_NSEG ((int)(sizeof RGC_SEG / sizeof RGC_SEG[0]))

static int test_rg_chars(const char* character, const char* source, int mode) {
    static Scene s;
    char err[512] = "";
    if (strstr(character, ".tlend")) {
        if (!scene_load_file(&s, NULL, character, err, sizeof err)) {
            printf("não abriu %s: %s\n", character, err);
            return 1;
        }
    } else {
        scene_init_empty(&s);
        IoImportOptions io;
        io_import_options_default(&io);
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        if (!fbx_import_file(&s, character, &io, &rep, err, sizeof err)) {
            printf("não importou %s: %s\n", character, err);
            return 1;
        }
    }
    scene_update_world(&s);
    for (int i = 0; i < s.object_count; i++) {
        const Armature* a = object_armature(&s, &s.objects[i]);
        if (a) printf("  armature na cena: \"%s\" (%d ossos)\n", s.objects[i].name, a->bone_count);
    }
    int src = rgc_load_source(&s, source);
    int dst = rtjob_suggest_target(&s, src);
    printf("RG3 personagem %s, fonte %s (modo %s)\n", character, source ? source : "exmr_a_ref.fbx", mode == 1 ? "Papéis" : mode == 2 ? "RGB MoCap, rig passado para FK" : "RGB MoCap");
    if (src < 0 || dst < 0) {
        printf("  sem fonte (%d) ou sem destino (%d)\n", src, dst);
        return 1;
    }
    {
        Armature* a = object_armature(&s, &s.objects[dst]);
        CharMap* m = charmap_new();
        CharAnalysis rep;
        memset(&rep, 0, sizeof rep);
        unsigned char* skin = malloc((size_t)a->bone_count);
        bool use_skin = skin && rtjob_skin_bones(&s, dst, skin);
        bool ok = charmap_analyze_ex(a, NULL, use_skin ? skin : NULL, m, &rep);
        free(skin);
        printf("  pele separa os ossos que deformam: %s\n", use_skin ? "sim" : "não");
        printf("  analisador direto no destino: ok %d, classe %s, convenção %s, %d papéis, principais %d de %d, %d deformam / %d controles, "
               "confiança %.2f; o objeto já tinha mapa: %s (com quadril: %d); biblioteca: %d\n",
               ok, charmap_class_code(rep.rig_class), rep.convention, rep.mapped, rep.main_mapped, rep.main_total, rep.deform_bones, rep.control_bones,
               (double)rep.confidence, a->charmap ? "sim" : "não", a->charmap ? charmap_bone(a, a->charmap, CR_HIPS) >= 0 : 0, skellib_detect(a));
        for (int r = CR_HIPS; r < CR_COUNT && getenv("RGC_DUMP"); r++) {
            int b = charmap_bone(a, m, r);
            if (b >= 0) printf("      %s = %s\n", charrole_code(r), a->bones[b].name);
        }
        charmap_free(m);
    }
    RetargetJob j;
    rtjob_init(&j);
    bool ok = rtjob_set_source(&j, &s, src) && rtjob_set_target(&j, &s, dst);
    if (ok && j.dst != dst) printf("  o destino %s copia-se de %s: o retarget vai para este\n", s.objects[dst].name, s.objects[j.dst].name), dst = j.dst;
    if (mode == 1) retarget_params_roles(&j.params);
    if (mode == 2) j.rig_to_fk = true; // 2: RGB MoCap with "Switch the rig to FK" (0: the window's defaults)
    printf("  \"Passar o rig para FK\": %s\n", j.rig_to_fk ? "ligado" : "desligado");
    rgc_roles(&s, src, "origem");
    rgc_roles(&s, dst, "destino");
    if (getenv("RGC_DUMP")) {
        // the bones the skin uses
        printf("    pele:");
        for (int i = 0; i < s.object_count; i++) {
            const Object* o = &s.objects[i];
            if (o->type != OBJ_MESH || o->mesh < 0 || (o->deform_armature != dst && o->parent != dst)) continue;
            const Mesh* me = &s.meshes[o->mesh];
            for (int g = 0; g < me->vgroup_count; g++) {
                float wmax = 0.0f;
                for (uint32_t v = 0; v < me->vert_count && me->vgroups[g].w; v++) wmax = fmaxf(wmax, me->vgroups[g].w[v]);
                if (wmax > 0.01f) printf(" %s", me->vgroups[g].name);
            }
        }
        printf("\n");
        const Armature* a = object_armature(&s, &s.objects[dst]);
        for (int b = 0; b < a->bone_count; b++) {
            const Bone* bb = &a->bones[b];
            printf("    osso %3d %-40s pai %-30s cabeça %.3f %.3f %.3f cauda %.3f %.3f %.3f deform %d\n", b, bb->name, bb->parent >= 0 ? a->bones[bb->parent].name : "-",
                   (double)bb->head.x, (double)bb->head.y, (double)bb->head.z, (double)bb->tail.x, (double)bb->tail.y, (double)bb->tail.z, bb->deform);
        }
    }
    printf("  repouso origem %s, destino %s; quadros %d a %d; repouso neutro %d\n", j.rest_src, j.rest_dst, j.frame_start, j.frame_end, j.params.source_rest_neutral);
    if (!ok) {
        printf("  a janela não ficou pronta\n");
        return 1;
    }
    Retarget* probe = retarget_new();
    retarget_bake_bind(&s, src, dst, &j.params, probe);
    printf("  escala %.4f\n", (double)retarget_scale(probe));
    retarget_free(probe);
    {
        // one frame by hand: do the target's channels change?
        Retarget* rt = retarget_new();
        bool bound = retarget_bake_bind(&s, src, dst, &j.params, rt);
        anim_evaluate_scene(&s, (float)(j.frame_start + 30));
        scene_update_world(&s);
        Armature* da = object_armature(&s, &s.objects[dst]);
        Armature* sa = object_armature(&s, &s.objects[src]);
        static float before[4096][4];
        for (int b = 0; b < da->bone_count && b < 4096; b++) memcpy(before[b], da->bones[b].quat, sizeof before[b]);
        RetargetResult res;
        static PoseRig prig;
        bool control = poserig_is_control_rig(da, da->charmap);
        if (control) {
            poserig_init(&prig, &s, dst);
            PoseDragHooks h = poserig_hooks(&prig);
            retarget_set_hooks(rt, &h);
            poserig_begin(&prig);
        }
        bool posed = bound && retarget_pose(rt, sa, sa->charmap, da, da->charmap, 0.0f, &res);
        if (control) {
            scene_update_world(&s);
            da = object_armature(&s, &s.objects[dst]);
            printf("  rig de controle: %d controles posados, %d juntas travadas, %d membros pelo IK, %d deixados\n", prig.controls, prig.locked, prig.ik_limbs,
                   prig.ik_left);
        }
        int changed = 0;
        for (int b = 0; b < da->bone_count && b < 4096; b++) changed += memcmp(before[b], da->bones[b].quat, sizeof before[b]) != 0;
        printf("  um quadro à mão, segmentos no espaço da armature (graus):");
        for (int k = 0; k < RGC_NSEG; k++) {
            int a0 = charmap_bone(sa, sa->charmap, RGC_SEG[k][0]), a1 = charmap_bone(sa, sa->charmap, RGC_SEG[k][1]);
            int b0 = charmap_bone(da, da->charmap, RGC_SEG[k][0]), b1 = charmap_bone(da, da->charmap, RGC_SEG[k][1]);
            if (a0 < 0 || a1 < 0 || b0 < 0 || b1 < 0) continue;
            vec3 u = v3_norm(v3_sub(bone_pose_head(&sa->bones[a1]), bone_pose_head(&sa->bones[a0])));
            vec3 w = v3_norm(v3_sub(bone_pose_head(&da->bones[b1]), bone_pose_head(&da->bones[b0])));
            printf(" %s %.1f", charrole_code(RGC_SEG[k][1]), (double)(acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(u, w)))) / AM_DEG));
        }
        printf("\n");
        {
            static const int roles[] = { CR_HIPS, CR_CHEST, CR_CLAVICLE_L, CR_UPPER_ARM_L, CR_FOREARM_L, CR_HAND_L, CR_SHIN_L, CR_FOOT_L };
            static RetargetSourcePose spp;
            retarget_source_pose(rt, sa, sa->charmap, &spp);
            printf("  giro desde o repouso (graus), fonte / alvo / erro do papel:");
            for (int k = 0; k < (int)(sizeof roles / sizeof roles[0]); k++) {
                int r = roles[k];
                int bs = charmap_bone(sa, sa->charmap, r), bd = charmap_bone(da, da->charmap, r);
                if (bs < 0 || bd < 0) continue;
                float q0[4], q1[4], inv[4], d[4];
                charpose_bone_rotation(&sa->bones[bs], true, q0), charpose_bone_rotation(&sa->bones[bs], false, q1);
                quat_conjugate(q0, inv), quat_mul(q1, inv, d);
                float as = 2.0f * acosf(fminf(1.0f, fabsf(d[0])));
                charpose_bone_rotation(&da->bones[bd], true, q0), charpose_bone_rotation(&da->bones[bd], false, q1);
                quat_conjugate(q0, inv), quat_mul(q1, inv, d);
                float ad = 2.0f * acosf(fminf(1.0f, fabsf(d[0])));
                printf(" %s %.1f/%.1f/%.1f", charrole_code(r), (double)(as / AM_DEG), (double)(ad / AM_DEG),
                       (double)(retarget_role_rotation_error(rt, &spp, da, da->charmap, r) / AM_DEG));
            }
            printf("\n");
        }
        CharIk ik;
        bool built = charik_build(da, da->charmap, CHARIK_FINGERS, &ik);
        printf("  um quadro à mão: ligado %d, posado %d (papéis %d), %d ossos mudaram a rotação; árvore %d juntas, simples %d; restrições no rig: ", bound, posed,
               res.roles, changed, built ? ik.n : -1, built ? ik.plain : -1);
        int cons = 0;
        for (int b = 0; b < da->bone_count; b++) cons += da->bones[b].con_count;
        printf("%d; posição de repouso: %d\n", cons, (int)da->rest_position);
        for (int b = 0, shown = 0; b < da->bone_count && shown < (getenv("RGC_DUMP") ? 400 : 6); b++)
            for (int k = 0; k < da->bones[b].con_count; k++, shown++) {
                const BoneConstraint* c = &da->bones[b].cons[k];
                printf("    restrição de %s: %s, objeto \"%s\", alvo \"%s\", ligada %d, influência %.2f", da->bones[b].name, constraint_type_name(c->type),
                       c->target_obj, c->target, c->enabled, (double)c->influence);
                if (c->type == CON_IK)
                    printf(" (cadeia %d, polo \"%s\" %.1f graus, ponta na cauda %d, alvo na cauda %.1f, esticar %d)", c->chain, c->pole,
                           (double)(c->pole_angle / AM_DEG), c->use_tail, (double)c->head_tail, c->stretch);
                printf("\n");
            }
        retarget_free(rt);
    }
    RetargetReport rep;
    memset(&rep, 0, sizeof rep);
    int layer = -1, action = -1;
    int frames = rtjob_bake(&j, &s, NULL, 0, 0, &rep, &layer, &action);
    printf("  assado: %d quadros, %d ossos com keys, pés segurados %d e %d quadros, %.3f ms por quadro\n", frames, rep.bones_keyed, rep.contact_frames[0],
           rep.contact_frames[1], rep.ms_per_frame);
    if (getenv("RGC_KEYS")) {
        // the switches, the constraints' influences, the bones the action keys
        anim_evaluate_scene(&s, (float)(j.frame_start + 30));
        scene_update_world(&s);
        for (int i = 0; i < s.rig.prop_count; i++)
            if (s.rig.props[i].object == dst && (strstr(s.rig.props[i].name, "Ik/Fk") || strstr(s.rig.props[i].name, "IK_FK") || strstr(s.rig.props[i].name, "Stretch")))
                printf("    chave %s[%s] = %.2f\n", s.rig.props[i].bone, s.rig.props[i].name, (double)s.rig.props[i].value);
        const Armature* ka = object_armature(&s, &s.objects[dst]);
        for (int b = 0; b < ka->bone_count; b++) {
            if (!strstr(ka->bones[b].name, getenv("RGC_KEYS"))) continue;
            printf("    %s:", ka->bones[b].name);
            for (int k = 0; k < ka->bones[b].con_count; k++)
                printf(" [%s infl %.2f]", constraint_type_name(ka->bones[b].cons[k].type), (double)ka->bones[b].cons[k].influence);
            printf("\n");
        }
        if (action >= 0) {
            printf("    ossos com keys:");
            const Action* ac = &s.actions[action];
            for (int c = 0; c < ac->curve_count; c++)
                if (c == 0 || strcmp(ac->curves[c].bone, ac->curves[c - 1].bone) != 0) printf(" %s", ac->curves[c].bone);
            printf("\n");
        }
    }
    // frame by frame: the segments' directions
    double sum[RGC_NSEG] = { 0 };
    float worst[RGC_NSEG] = { 0 };
    int worst_f[RGC_NSEG] = { 0 }, n[RGC_NSEG] = { 0 };
    float feet_low = 1e9f, feet_high = -1e9f, len_change = 0.0f, src_low = 1e9f;
    Armature* da = object_armature(&s, &s.objects[dst]);
    float floor_rest = 1e9f;
    for (int b = 0; b < da->bone_count; b++) floor_rest = fminf(floor_rest, mat4_mul_point(object_matrix(&s.objects[dst]), da->bones[b].head).z);
    for (int f = j.frame_start; f <= j.frame_end; f += 5) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        for (int k = 0; k < RGC_NSEG; k++) {
            vec3 a0 = rgc_world(&s, src, RGC_SEG[k][0]), a1 = rgc_world(&s, src, RGC_SEG[k][1]);
            vec3 b0 = rgc_world(&s, dst, RGC_SEG[k][0]), b1 = rgc_world(&s, dst, RGC_SEG[k][1]);
            if (isnan(a0.x) || isnan(a1.x) || isnan(b0.x) || isnan(b1.x)) continue;
            vec3 da_ = v3_norm(v3_sub(a1, a0)), db = v3_norm(v3_sub(b1, b0));
            float ang = acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(da_, db)))) / AM_DEG;
            sum[k] += ang, n[k]++;
            if (ang > worst[k]) worst[k] = ang, worst_f[k] = f;
        }
        for (int side = 0; side < 2; side++) {
            vec3 t = rgc_world(&s, dst, side ? CR_TOE_R : CR_TOE_L), fo = rgc_world(&s, dst, side ? CR_FOOT_R : CR_FOOT_L);
            float z = fminf(isnan(t.z) ? 1e9f : t.z, fo.z);
            feet_low = fminf(feet_low, z), feet_high = fmaxf(feet_high, z);
            vec3 st = rgc_world(&s, src, side ? CR_TOE_R : CR_TOE_L);
            if (!isnan(st.z)) src_low = fminf(src_low, st.z);
        }
        for (int b = 0; b < da->bone_count; b++) {
            int p = da->bones[b].parent;
            if (p < 0) continue;
            float rest = v3_len(v3_sub(da->bones[b].head, da->bones[p].head));
            float now = v3_len(v3_sub(bone_pose_head(&da->bones[b]), bone_pose_head(&da->bones[p])));
            len_change = fmaxf(len_change, fabsf(now - rest));
        }
    }
    printf("  direção dos segmentos, alvo contra a fonte (graus: média / pior no quadro):\n");
    for (int k = 0; k < RGC_NSEG; k++)
        if (n[k])
            printf("    %-11s > %-11s %6.1f / %6.1f (q%d)\n", charrole_code(RGC_SEG[k][0]), charrole_code(RGC_SEG[k][1]), sum[k] / n[k], (double)worst[k], worst_f[k]);
    printf("  pés do alvo: o mais baixo a %.1f mm do chão do repouso, o mais alto a %.1f mm; a ponta da fonte mais baixa %.1f mm; ossos mudaram de "
           "comprimento até %.2f mm (armature)\n",
           (double)((feet_low - floor_rest) * 1000.0f), (double)((feet_high - floor_rest) * 1000.0f), (double)(src_low * 1000.0f), (double)(len_change * 1000.0f));
    scene_clear(&s);
    return 0;
}

// --- The legs in IK, frame by frame: `tlender_tests rg-ik <character> [source|-] [fk]` -------------------------------------------
// <character>: a file as above, or "autorig" (the auto-rig human, generated) or "rigify" (tests/data/blend/rigify). The
// same bake twice: A as the window does it (through the rig's controls; "fk": with "Switch the rig to FK" on), B with
// every constraint of the target off and the roles posed on their own bones (the FK the solver asked for). Per frame and
// leg: the knee's side (the direction from the hip-ankle line to the knee) of A against B and against the source, the
// knee and the ankle of A against B (mm), the leg's length against its rest, and the pole (its distance to the knee over
// the leg, its turn about the hip-ankle line against the knee's, how far it jumps from a frame to the next).
static bool rgi_open(Scene* s, const char* character, int* want_dst) {
    char err[512] = "";
    *want_dst = -1;
    if (strcmp(character, "autorig") == 0) {
        scene_init_empty(s);
        AutoRigReport ar;
        int meta = scene_add_metarig(s, METARIG_HUMAN, v3(0, 0, 0));
        *want_dst = meta >= 0 ? autorig_generate(s, meta, &ar) : -1;
        return *want_dst >= 0;
    }
    if (strcmp(character, "rigify") == 0) {
        char path[600];
        snprintf(path, sizeof path, "%s/tests/data/blend/rigify/rigify_v501.blend", TLENDER_SOURCE_DIR);
        scene_init_empty(s);
        BlendImport imp;
        if (!bi_import(s, path, false, &imp)) return false;
        blend_import_free(&imp);
        *want_dst = bi_find_object(s, "rig");
        return *want_dst >= 0;
    }
    if (strstr(character, ".tlend")) return scene_load_file(s, NULL, character, err, sizeof err);
    scene_init_empty(s);
    IoImportOptions io;
    io_import_options_default(&io);
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    return fbx_import_file(s, character, &io, &rep, err, sizeof err);
}

// The scene with the motion baked on the target (*dst). plain: the target's constraints off, its roles on their bones.
static int rgi_bake(Scene* s, const char* character, const char* source, bool plain, bool fk, int* dst, RetargetJob* j) {
    int want = -1;
    if (!rgi_open(s, character, &want)) {
        printf("não abriu %s\n", character);
        return -1;
    }
    scene_update_world(s);
    int src = rgc_load_source(s, source);
    int d = want >= 0 ? want : rtjob_suggest_target(s, src);
    rtjob_init(j);
    if (src < 0 || d < 0 || !rtjob_set_source(j, s, src) || !rtjob_set_target(j, s, d)) {
        printf("  sem fonte (%d) ou destino (%d)\n", src, d);
        return -1;
    }
    *dst = j->dst;
    j->rig_to_fk = fk;
    if (plain) {
        Armature* a = object_armature(s, &s->objects[j->dst]);
        for (int b = 0; b < a->bone_count; b++) a->bones[b].con_count = 0;
        for (int r = 0; r < CR_COUNT; r++) a->charmap->roles[r].control[0] = 0;
        a->rest_position = false;
    }
    RetargetReport rep;
    memset(&rep, 0, sizeof rep);
    int layer = -1, action = -1;
    int frames = rtjob_bake(j, s, NULL, 0, 0, &rep, &layer, &action);
    printf("  assado %s: %d quadros, %d ossos com keys\n", plain ? "B (restrições desligadas)" : fk ? "A (rig passado para FK)" : "A (pelos controles)", frames,
           rep.bones_keyed);
    if (getenv("RGI_BONE")) {
        Armature* a = object_armature(s, &s->objects[j->dst]);
        int b = armature_find_bone(a, getenv("RGI_BONE"));
        int act = s->objects[j->dst].layer_action[0], curves = 0;
        for (int c = 0; act >= 0 && c < s->actions[act].curve_count; c++) curves += b >= 0 && strcmp(s->actions[act].curves[c].bone, a->bones[b].name) == 0;
        anim_evaluate_scene(s, (float)(j->frame_start + 10));
        scene_update_world(s);
        if (b >= 0)
            printf("    %s depois do assado: loc (%.3f %.3f %.3f), %d curvas na ação \"%s\"\n", a->bones[b].name, (double)a->bones[b].loc.x, (double)a->bones[b].loc.y,
                   (double)a->bones[b].loc.z, curves, act >= 0 ? s->actions[act].name : "-");
    }
    return src;
}

// From the hip-ankle line to the knee, unit (zero when straight); *bend: the knee's angle (degrees, 0 straight).
static vec3 rgi_side(vec3 h, vec3 k, vec3 a, vec3* axis, float* bend) {
    vec3 u = v3_norm(v3_sub(a, h));
    vec3 hk = v3_sub(k, h), ka = v3_sub(a, k);
    *bend = acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(v3_norm(hk), v3_norm(ka))))) / AM_DEG;
    if (axis) *axis = u;
    vec3 off = v3_sub(hk, v3_scale(u, v3_dot(hk, u)));
    return v3_len(off) > 1e-7f ? v3_norm(off) : v3(0, 0, 0);
}
static float rgi_ang(vec3 x, vec3 y) { return acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(x, y)))) / AM_DEG; }

// The IK of a leg: the enabled IK constraint whose owner's rest tail is at the foot, one with a pole first (NULL: none).
static const BoneConstraint* rgi_leg_ik(const Armature* a, int foot, float leg, int* owner) {
    const BoneConstraint* best = NULL;
    float bd = 0.15f * leg;
    for (int b = 0; b < a->bone_count; b++)
        for (int k = 0; k < a->bones[b].con_count; k++) {
            const BoneConstraint* c = &a->bones[b].cons[k];
            if (c->type != CON_IK || !c->enabled) continue;
            float d = v3_len(v3_sub(a->bones[b].tail, a->bones[foot].head));
            if (d > 0.15f * leg) continue;
            bool better = !best || (c->pole[0] && !best->pole[0]) || ((c->pole[0] != 0) == (best->pole[0] != 0) && d < bd);
            if (better) bd = d, best = c, *owner = b;
        }
    return best;
}

static void rgi_add(char* list, size_t cap, int f, float deg, float ba, float bb) {
    size_t l = strlen(list);
    if (l < cap - 40) snprintf(list + l, cap - l, " q%d(%.0f°, dobra %.0f/%.0f)", f, (double)deg, (double)ba, (double)bb);
}

// One measure through the frames: its mean, its worst frame, and the frames over a threshold.
typedef struct RgiStat {
    double sum;
    int n, bad, worst_f;
    float worst;
    char list[700];
} RgiStat;
static void rgi_stat(RgiStat* st, int f, float v, float bad, float b1, float b2) {
    st->sum += v, st->n++;
    if (v > st->worst) st->worst = v, st->worst_f = f;
    if (v > bad) {
        st->bad++;
        size_t l = strlen(st->list);
        if (l < sizeof st->list - 40) snprintf(st->list + l, sizeof st->list - l, " q%d(%.0f, dobra %.0f/%.0f)", f, (double)v, (double)b1, (double)b2);
    }
}
static void rgi_stat_print(const RgiStat* st, const char* what, const char* unit) {
    printf("    %s: média %.1f%s, pior %.1f%s (q%d), %d quadros ruins\n", what, st->n ? st->sum / st->n : 0.0, unit, (double)st->worst, unit, st->worst_f, st->bad);
    if (st->list[0]) printf("      %s\n", st->list);
}

// The retarget frame by frame by hand through the rig's hooks (as the preview does): the joints the rig shows against
// the joints the frame solved (retarget_solved_joint), and the solved ones against the source.
static void rgi_hand(const char* character, const char* source) {
    static Scene s;
    RetargetJob j;
    int want = -1;
    if (!rgi_open(&s, character, &want)) return;
    scene_update_world(&s);
    int src = rgc_load_source(&s, source);
    int d = want >= 0 ? want : rtjob_suggest_target(&s, src);
    rtjob_init(&j);
    if (src < 0 || d < 0 || !rtjob_set_source(&j, &s, src) || !rtjob_set_target(&j, &s, d)) return;
    int dst = j.dst;
    Retarget* rt = retarget_new();
    if (!retarget_bake_bind(&s, src, dst, &j.params, rt)) {
        retarget_free(rt);
        return;
    }
    Armature* da = object_armature(&s, &s.objects[dst]);
    Armature* sa = object_armature(&s, &s.objects[src]);
    static PoseRig prig;
    bool control = poserig_is_control_rig(da, da->charmap);
    if (control) {
        poserig_init(&prig, &s, dst);
        PoseDragHooks h = poserig_hooks(&prig);
        retarget_set_hooks(rt, &h);
        poserig_begin(&prig);
    }
    {
        // the channels the file left posed (before the retarget), on bones with no role
        int posed = 0;
        anim_evaluate_scene(&s, (float)j.frame_start);
        for (int b = 0; b < da->bone_count; b++) {
            const Bone* bb = &da->bones[b];
            float ang = 2.0f * acosf(fminf(1.0f, fabsf(bb->quat[0]))) / AM_DEG;
            float mv = v3_len(bb->loc);
            if (ang < 0.5f && mv < 1e-4f) continue;
            int role = CR_NONE;
            for (int r = CR_NONE + 1; r < CR_COUNT; r++)
                if (charmap_bone(da, da->charmap, r) == b) role = r;
            if (posed++ < 25)
                printf("    posado no arquivo: %s%s%s giro %.1f°, loc %.1f mm\n", bb->name, role != CR_NONE ? " papel " : "", role != CR_NONE ? charrole_code(role) : "",
                       (double)ang, (double)(mv * 1000.0f));
        }
        printf("    %d ossos posados no quadro %d antes do retarget\n", posed, j.frame_start);
        for (int d = 0; d < s.rig.driver_count && getenv("RGI_DRIVERS"); d++) {
            const Driver* dr = &s.rig.drivers[d];
            bool hit = false;
            for (int v = 0; v < dr->var_count; v++)
                hit = hit || strstr(dr->vars[v].t[0].prop, getenv("RGI_DRIVERS")) || strstr(dr->vars[v].t[0].bone, getenv("RGI_DRIVERS"));
            if (!hit) continue;
            printf("    driver: osso %s canal %d prop \"%s\" expr \"%s\" (tipo %d, curva %d); vars:", dr->bone, dr->channel, dr->prop, dr->expr, dr->type, dr->use_curve);
            for (int v = 0; v < dr->var_count; v++) printf(" %s=%s[%s]", dr->vars[v].name, dr->vars[v].t[0].bone, dr->vars[v].t[0].prop);
            printf("\n");
        }
        for (int b = 0; b < da->bone_count && getenv("RGI_DUMP"); b++) {
            const Bone* bb = &da->bones[b];
            if (!strstr(bb->name, getenv("RGI_DUMP"))) continue;
            printf("    osso %s (pai %s, deform %d):", bb->name, bb->parent >= 0 ? da->bones[bb->parent].name : "-", bb->deform);
            for (int k = 0; k < bb->con_count; k++) {
                const BoneConstraint* c = &bb->cons[k];
                printf(" [%s alvo \"%s\" ligada %d infl %.2f", constraint_type_name(c->type), c->target, c->enabled, (double)c->influence);
                if (c->type == CON_IK) printf(" cadeia %d polo \"%s\" %.0f°", c->chain, c->pole, (double)(c->pole_angle / AM_DEG));
                printf("]");
            }
            printf("\n");
            for (int i = 0; i < s.rig.prop_count; i++)
                if (s.rig.props[i].object == dst && strcmp(s.rig.props[i].bone, bb->name) == 0)
                    printf("      propriedade %s = %.2f\n", s.rig.props[i].name, (double)s.rig.props[i].value);
        }
        int act = s.objects[dst].layer_action[0];
        if (act >= 0) {
            const Action* ac = &s.actions[act];
            int keyed = 0;
            for (int c = 0; c < ac->curve_count; c++) keyed += ac->curves[c].count > 0;
            printf("    ação do destino: \"%s\", %d curvas com keys", ac->name, keyed);
            for (int c = 0; c < ac->curve_count; c++)
                if (strcmp(ac->curves[c].bone, "Hip") == 0 || strncmp(ac->curves[c].bone, "bip_hip_", 8) == 0) printf("; %s canal %d (%d keys)", ac->curves[c].bone, ac->curves[c].channel, ac->curves[c].count);
            printf("\n");
        } else printf("    o destino não tem ação\n");
    }
    static const int TH[2] = { CR_THIGH_L, CR_THIGH_R }, SH[2] = { CR_SHIN_L, CR_SHIN_R }, FO[2] = { CR_FOOT_L, CR_FOOT_R };
    static RgiStat plane[2], ankle[2], knee[2], src_plane[2], stretch[2], hip[2];
    memset(hip, 0, sizeof hip);
    memset(plane, 0, sizeof plane), memset(ankle, 0, sizeof ankle), memset(knee, 0, sizeof knee), memset(src_plane, 0, sizeof src_plane);
    memset(stretch, 0, sizeof stretch);
    float dt = s.fps > 1e-6f ? 1.0f / s.fps : 0.0f;
    for (int f = j.frame_start; f <= j.frame_end; f++) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        RetargetResult res;
        da = object_armature(&s, &s.objects[dst]);
        if (!retarget_pose(rt, sa, sa->charmap, da, da->charmap, f == j.frame_start ? 0.0f : dt, &res)) continue;
        scene_update_world(&s);
        da = object_armature(&s, &s.objects[dst]);
        mat4 m = object_matrix(&s.objects[dst]);
        if (f == j.frame_start) {
            // the bones from the left thigh up to the hips: their channels and where they are
            int hb = charmap_bone(da, da->charmap, CR_HIPS);
            for (int b = charmap_bone(da, da->charmap, CR_THIGH_L), guard = 0; b >= 0 && guard < 12; b = da->bones[b].parent, guard++) {
                const Bone* bb = &da->bones[b];
                float q0[4], q1[4], inv[4], dq[4];
                charpose_bone_rotation(bb, true, q0), charpose_bone_rotation(bb, false, q1);
                quat_conjugate(q0, inv), quat_mul(q1, inv, dq);
                printf("    osso %s: cabeça no repouso (%.3f %.3f %.3f) agora (%.3f %.3f %.3f); giro desde o repouso %.1f°; canais loc (%.3f %.3f %.3f) giro %.1f° "
                       "escala (%.2f %.2f %.2f); restrições %d\n",
                       bb->name, (double)bb->head.x, (double)bb->head.y, (double)bb->head.z, (double)bone_pose_head(bb).x, (double)bone_pose_head(bb).y,
                       (double)bone_pose_head(bb).z, (double)(2.0f * acosf(fminf(1.0f, fabsf(dq[0]))) / AM_DEG), (double)bb->loc.x, (double)bb->loc.y,
                       (double)bb->loc.z, (double)(2.0f * acosf(fminf(1.0f, fabsf(bb->quat[0]))) / AM_DEG), (double)bb->scale.x, (double)bb->scale.y,
                       (double)bb->scale.z, bb->con_count);
                if (b == hb) break;
            }
            printf("    objeto: loc (%.3f %.3f %.3f), giro (%.1f %.1f %.1f), escala %.3f\n", (double)s.objects[dst].loc.x, (double)s.objects[dst].loc.y,
                   (double)s.objects[dst].loc.z, (double)(s.objects[dst].rot.x / AM_DEG), (double)(s.objects[dst].rot.y / AM_DEG), (double)(s.objects[dst].rot.z / AM_DEG),
                   (double)s.objects[dst].scale.x);
        }
        if (f < j.frame_start + 2 || getenv("RGI_HIPS")) {
            static const int R[] = { CR_HIPS, CR_SPINE1, CR_THIGH_L, CR_THIGH_R, CR_SHIN_L, CR_FOOT_L };
            for (int k = 0; k < (int)(sizeof R / sizeof R[0]); k++) {
                vec3 w;
                if (!retarget_solved_joint(rt, R[k], &w)) continue;
                vec3 n = rgc_world(&s, dst, R[k]);
                w = mat4_mul_point(m, w);
                printf("    q%d %s: rig (%.4f %.4f %.4f) resolvido (%.4f %.4f %.4f) diferença %.1f mm\n", f, charrole_code(R[k]), (double)n.x, (double)n.y, (double)n.z,
                       (double)w.x, (double)w.y, (double)w.z, (double)(v3_len(v3_sub(n, w)) * 1000.0f));
            }
        }
        for (int side = 0; side < 2; side++) {
            vec3 wh, wk, wa;
            if (!retarget_solved_joint(rt, TH[side], &wh) || !retarget_solved_joint(rt, SH[side], &wk) || !retarget_solved_joint(rt, FO[side], &wa)) continue;
            wh = mat4_mul_point(m, wh), wk = mat4_mul_point(m, wk), wa = mat4_mul_point(m, wa);
            vec3 h = rgc_world(&s, dst, TH[side]), k = rgc_world(&s, dst, SH[side]), a = rgc_world(&s, dst, FO[side]);
            vec3 hs = rgc_world(&s, src, TH[side]), ks = rgc_world(&s, src, SH[side]), as = rgc_world(&s, src, FO[side]);
            float bw, bn, bs;
            vec3 sw = rgi_side(wh, wk, wa, NULL, &bw), sn = rgi_side(h, k, a, NULL, &bn), ss = rgi_side(hs, ks, as, NULL, &bs);
            if (bw > 5.0f) rgi_stat(&plane[side], f, bn > 1.0f ? rgi_ang(sn, sw) : 180.0f, 20.0f, bn, bw);
            if (bs > 5.0f && bw > 1.0f) rgi_stat(&src_plane[side], f, rgi_ang(sw, ss), 25.0f, bw, bs);
            rgi_stat(&ankle[side], f, v3_len(v3_sub(a, wa)) * 1000.0f, 10.0f, bn, bw);
            rgi_stat(&knee[side], f, v3_len(v3_sub(k, wk)) * 1000.0f, 20.0f, bn, bw);
            rgi_stat(&hip[side], f, v3_len(v3_sub(h, wh)) * 1000.0f, 10.0f, bn, bw);
            float lw = v3_len(v3_sub(wk, wh)) + v3_len(v3_sub(wa, wk)), ln = v3_len(v3_sub(k, h)) + v3_len(v3_sub(a, k));
            rgi_stat(&stretch[side], f, fabsf(ln / lw - 1.0f) * 100.0f, 1.0f, bn, bw);
        }
    }
    printf("  à mão pelos ganchos (%s): o rig contra o que o quadro resolveu\n", control ? "rig de controle" : "esqueleto");
    for (int side = 0; side < 2; side++) {
        printf("   perna %s\n", side ? "R" : "L");
        rgi_stat_print(&plane[side], "lado do joelho do rig contra o resolvido", "°");
        rgi_stat_print(&hip[side], "quadril (cabeça da coxa) do rig contra o resolvido", " mm");
        rgi_stat_print(&knee[side], "joelho do rig contra o resolvido", " mm");
        rgi_stat_print(&ankle[side], "tornozelo do rig contra o resolvido", " mm");
        rgi_stat_print(&stretch[side], "comprimento da perna do rig contra o resolvido", "%");
        rgi_stat_print(&src_plane[side], "lado do joelho resolvido contra a fonte", "°");
    }
    retarget_free(rt);
    scene_clear(&s);
}

static int test_rg_ik(const char* character, const char* source, bool fk) {
    static Scene sa, sb;
    RetargetJob ja, jb;
    int da = -1, db = -1;
    printf("RG3 perna em IK: %s, fonte %s%s\n", character, source ? source : "exmr_a_ref.fbx", fk ? ", rig passado para FK" : "");
    int src = rgi_bake(&sa, character, source, false, fk, &da, &ja);
    if (src < 0) return 1;
    int srcb = rgi_bake(&sb, character, source, true, false, &db, &jb);
    if (srcb < 0) return 1;
    const Armature* aa = object_armature(&sa, &sa.objects[da]);
    mat4 ma = object_matrix(&sa.objects[da]);
    static const int TH[2] = { CR_THIGH_L, CR_THIGH_R }, SH[2] = { CR_SHIN_L, CR_SHIN_R }, FO[2] = { CR_FOOT_L, CR_FOOT_R };
    float rest_leg[2];
    int pole[2] = { -1, -1 };
    for (int side = 0; side < 2; side++) {
        int t = charmap_bone(aa, aa->charmap, TH[side]), sh = charmap_bone(aa, aa->charmap, SH[side]), f = charmap_bone(aa, aa->charmap, FO[side]);
        if (t < 0 || sh < 0 || f < 0) {
            printf("  perna %s sem papéis\n", side ? "R" : "L");
            return 1;
        }
        vec3 h = mat4_mul_point(ma, aa->bones[t].head), k = mat4_mul_point(ma, aa->bones[sh].head), a = mat4_mul_point(ma, aa->bones[f].head);
        float up = v3_len(v3_sub(k, h)), lo = v3_len(v3_sub(a, k));
        rest_leg[side] = up + lo;
        float leg_arm = v3_len(v3_sub(aa->bones[sh].head, aa->bones[t].head)) + v3_len(v3_sub(aa->bones[f].head, aa->bones[sh].head));
        int owner = -1;
        const BoneConstraint* c = rgi_leg_ik(aa, f, leg_arm, &owner);
        printf("  perna %s: coxa %s, canela %s, pé %s; comprimento %.1f mm (%.1f + %.1f)\n", side ? "R" : "L", aa->bones[t].name, aa->bones[sh].name,
               aa->bones[f].name, (double)(rest_leg[side] * 1000.0f), (double)(up * 1000.0f), (double)(lo * 1000.0f));
        if (c) {
            pole[side] = c->pole[0] ? armature_find_bone(aa, c->pole) : -1;
            printf("    IK em %s: alvo \"%s\", cadeia %d, polo \"%s\" (%.1f graus), esticar %d\n", aa->bones[owner].name, c->target, c->chain, c->pole,
                   (double)(c->pole_angle / AM_DEG), c->stretch);
            if (pole[side] >= 0) {
                printf("    pais do polo:");
                for (int p = aa->bones[pole[side]].parent; p >= 0; p = aa->bones[p].parent) printf(" %s", aa->bones[p].name);
                printf("; restrições do polo: %d\n", aa->bones[pole[side]].con_count);
                for (int k2 = 0; k2 < aa->bones[pole[side]].con_count; k2++)
                    printf("      %s alvo \"%s\"\n", constraint_type_name(aa->bones[pole[side]].cons[k2].type), aa->bones[pole[side]].cons[k2].target);
            }
        } else printf("    sem IK com o pé na ponta\n");
    }
    int f0 = ja.frame_start, f1 = ja.frame_end;
    float w_plane[2] = { 0 }, w_src[2] = { 0 }, w_srcb[2] = { 0 }, w_ankle[2] = { 0 }, w_knee[2] = { 0 }, w_stretch[2] = { 0 }, w_jump[2] = { 0 }, w_pjump[2] = { 0 };
    int f_plane[2] = { 0 }, f_src[2] = { 0 }, f_srcb[2] = { 0 }, f_ankle[2] = { 0 }, f_knee[2] = { 0 }, f_stretch[2] = { 0 }, f_jump[2] = { 0 }, f_pjump[2] = { 0 };
    float p_ratio_lo[2] = { 1e9f, 1e9f }, p_ratio_hi[2] = { 0, 0 }, p_turn_lo[2] = { 1e9f, 1e9f }, p_turn_hi[2] = { -1e9f, -1e9f };
    double s_plane[2] = { 0 }, s_ankle[2] = { 0 };
    int n_plane[2] = { 0 }, n_frames = 0, n_bad[2] = { 0 }, straight[2] = { 0 };
    vec3 prev_side[2][2], prev_pole[2];
    bool have_prev = false;
    static char bad_list[2][600];
    bad_list[0][0] = bad_list[1][0] = 0;
    for (int f = f0; f <= f1; f++) {
        anim_evaluate_scene(&sa, (float)f), scene_update_world(&sa);
        anim_evaluate_scene(&sb, (float)f), scene_update_world(&sb);
        n_frames++;
        for (int side = 0; side < 2; side++) {
            vec3 ha = rgc_world(&sa, da, TH[side]), ka = rgc_world(&sa, da, SH[side]), aa_ = rgc_world(&sa, da, FO[side]);
            vec3 hb = rgc_world(&sb, db, TH[side]), kb = rgc_world(&sb, db, SH[side]), ab_ = rgc_world(&sb, db, FO[side]);
            vec3 hs = rgc_world(&sa, src, TH[side]), ks = rgc_world(&sa, src, SH[side]), as = rgc_world(&sa, src, FO[side]);
            float bend_a, bend_b, bend_s;
            vec3 axis;
            vec3 sda = rgi_side(ha, ka, aa_, &axis, &bend_a), sdb = rgi_side(hb, kb, ab_, NULL, &bend_b), sds = rgi_side(hs, ks, as, NULL, &bend_s);
            if (bend_b < 5.0f) straight[side]++;
            float ankle = v3_len(v3_sub(aa_, ab_)) * 1000.0f, knee = v3_len(v3_sub(ka, kb)) * 1000.0f;
            s_ankle[side] += ankle;
            if (ankle > w_ankle[side]) w_ankle[side] = ankle, f_ankle[side] = f;
            if (knee > w_knee[side]) w_knee[side] = knee, f_knee[side] = f;
            float len = v3_len(v3_sub(ka, ha)) + v3_len(v3_sub(aa_, ka));
            float st = (len / rest_leg[side] - 1.0f) * 100.0f;
            if (fabsf(st) > fabsf(w_stretch[side])) w_stretch[side] = st, f_stretch[side] = f;
            if (bend_b > 5.0f && bend_a > 1.0f) {
                float pl = rgi_ang(sda, sdb);
                s_plane[side] += pl, n_plane[side]++;
                if (pl > w_plane[side]) w_plane[side] = pl, f_plane[side] = f;
                if (pl > 20.0f) n_bad[side]++, rgi_add(bad_list[side], sizeof bad_list[side], f, pl, bend_a, bend_b);
            } else if (bend_b > 5.0f) n_bad[side]++, rgi_add(bad_list[side], sizeof bad_list[side], f, 999.0f, bend_a, bend_b);
            if (bend_s > 5.0f && bend_a > 1.0f) {
                float ps = rgi_ang(sda, sds);
                if (ps > w_src[side]) w_src[side] = ps, f_src[side] = f;
            }
            if (bend_s > 5.0f && bend_b > 1.0f) {
                float ps = rgi_ang(sdb, sds);
                if (ps > w_srcb[side]) w_srcb[side] = ps, f_srcb[side] = f;
            }
            if (have_prev && bend_a > 5.0f && bend_b > 5.0f) {
                float ja_ = v3_len(prev_side[side][0]) > 0.5f ? rgi_ang(sda, prev_side[side][0]) : 0.0f;
                float jb_ = v3_len(prev_side[side][1]) > 0.5f ? rgi_ang(sdb, prev_side[side][1]) : 0.0f;
                if (ja_ - jb_ > w_jump[side]) w_jump[side] = ja_ - jb_, f_jump[side] = f;
            }
            prev_side[side][0] = bend_a > 5.0f ? sda : v3(0, 0, 0), prev_side[side][1] = bend_b > 5.0f ? sdb : v3(0, 0, 0);
            if (pole[side] >= 0) {
                vec3 p = mat4_mul_point(object_matrix(&sa.objects[da]), bone_pose_head(&aa->bones[pole[side]]));
                float r = v3_len(v3_sub(p, ka)) / rest_leg[side];
                p_ratio_lo[side] = fminf(p_ratio_lo[side], r), p_ratio_hi[side] = fmaxf(p_ratio_hi[side], r);
                if (bend_a > 10.0f) {
                    vec3 hp = v3_sub(p, ha), off = v3_sub(hp, v3_scale(axis, v3_dot(hp, axis)));
                    if (v3_len(off) > 1e-7f) {
                        off = v3_norm(off);
                        float turn = atan2f(v3_dot(v3_cross(sda, off), axis), v3_dot(sda, off)) / AM_DEG;
                        p_turn_lo[side] = fminf(p_turn_lo[side], turn), p_turn_hi[side] = fmaxf(p_turn_hi[side], turn);
                    }
                }
                if (f < f0 + 3 || getenv("RGI_POLE"))
                    printf("    q%d polo %s em (%.3f %.3f %.3f), joelho (%.3f %.3f %.3f), dobra %.1f\n", f, side ? "R" : "L", (double)p.x, (double)p.y, (double)p.z,
                           (double)ka.x, (double)ka.y, (double)ka.z, (double)bend_a);
                if (have_prev) {
                    float jmp = v3_len(v3_sub(p, prev_pole[side])) * 1000.0f;
                    if (jmp > w_pjump[side]) w_pjump[side] = jmp, f_pjump[side] = f;
                }
                prev_pole[side] = p;
            }
        }
        have_prev = true;
    }
    printf("  %d quadros (%d a %d)\n", n_frames, f0, f1);
    for (int side = 0; side < 2; side++) {
        printf("  perna %s (%d quadros com a perna quase esticada no FK):\n", side ? "R" : "L", straight[side]);
        printf("    lado do joelho, A contra B: média %.1f°, pior %.1f° (q%d); %d quadros ruins (acima de 20°, ou A esticada com B dobrada)\n",
               n_plane[side] ? s_plane[side] / n_plane[side] : 0.0, (double)w_plane[side], f_plane[side], n_bad[side]);
        if (bad_list[side][0]) printf("     %s\n", bad_list[side]);
        printf("    lado do joelho contra a fonte: A pior %.1f° (q%d), B pior %.1f° (q%d)\n", (double)w_src[side], f_src[side], (double)w_srcb[side], f_srcb[side]);
        printf("    tornozelo A contra B: média %.1f mm, pior %.1f mm (q%d); joelho pior %.1f mm (q%d)\n", s_ankle[side] / n_frames, (double)w_ankle[side],
               f_ankle[side], (double)w_knee[side], f_knee[side]);
        printf("    perna de A contra o repouso: %+.2f%% (q%d); giro do joelho de um quadro para o outro acima do de B: %.1f° (q%d)\n", (double)w_stretch[side],
               f_stretch[side], (double)w_jump[side], f_jump[side]);
        if (pole[side] >= 0)
            printf("    polo: distância ao joelho %.2f a %.2f da perna; giro em volta da linha quadril-tornozelo contra o joelho %.1f° a %.1f°; salto maior %.1f mm (q%d)\n",
                   (double)p_ratio_lo[side], (double)p_ratio_hi[side], (double)p_turn_lo[side], (double)p_turn_hi[side], (double)w_pjump[side], f_pjump[side]);
    }
    scene_clear(&sa), scene_clear(&sb);
    rgi_hand(character, source);
    return 0;
}
