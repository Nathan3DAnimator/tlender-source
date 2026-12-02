// IK and FK of the hands and feet in the retarget (onda retarget universal, 20/11/2026): `tlender_tests rg-ikfk <character>
// [source|-] [mode]`. <character>: a .blend, .tlend or .fbx (the user's files: only read), or "autorig" / "rigify" (as
// rg-ik). [mode]: "fk" (the window's default: the limbs to FK), "ik" ("Usar o IK do rig"), "pes-ik" (feet in IK, hands in
// FK), "maos-ik" (hands in IK, feet in FK). RG_TARGET picks the target by name; RG_ROLES="upper_arm.L=Arm1.L;..." gives
// roles by hand (a rig the analyzer does not read yet: the studio rig). The same bake twice: A through the rig's controls
// as the mode says, B with every constraint of the target off and the roles on their own bones (the solve itself). Per
// limb, over the frames: the end (hand / foot) and the middle joint (elbow / knee) of A against B (mm), the end bone's
// orientation of A against B (degrees), each segment against the source's (degrees), the middle joint's side jumping from
// a frame to the next beyond B's (degrees), the limb's length against its rest. Not in the suite (files from outside).
#include "blend_import.h"
#define RGK_LIMB_MODES

static bool rgk_open(Scene* s, const char* character, int* want_dst) {
    char err[512] = "";
    *want_dst = -1;
    const char* ext = strrchr(character, '.');
    if (ext && _stricmp(ext, ".blend") == 0) {
        scene_init_empty(s);
        BlendImportOptions o;
        blend_import_options_default(&o);
        BlendImport imp;
        memset(&imp, 0, sizeof imp);
        bool ok = blend_import_file(s, character, &o, &imp, err, sizeof err);
        blend_import_free(&imp);
        if (!ok) printf("não abriu %s: %s\n", character, err);
        rig_touch(s);
        return ok;
    }
    return rgi_open(s, character, want_dst);
}

// RG_ROLES: "code=bone;code=bone" given by hand on the target's map
static int rgk_roles_by_hand(Scene* s, int dst) {
    const char* spec = getenv("RG_ROLES");
    Armature* a = object_armature(s, &s->objects[dst]);
    if (!spec || !a) return 0;
    CharMap* m = armature_charmap_ensure(a);
    int n = 0;
    char buf[2048];
    snprintf(buf, sizeof buf, "%s", spec);
    for (char* tok = strtok(buf, ";"); tok; tok = strtok(NULL, ";")) {
        char* eq = strchr(tok, '=');
        if (!eq) continue;
        *eq = 0;
        int role = charrole_from_code(tok), bone = armature_find_bone(a, eq + 1);
        if (role > CR_NONE && (bone >= 0 || !eq[1]) && charmap_assign(m, a, role, bone)) n++;
        else printf("  RG_ROLES: %s=%s não aplicado\n", tok, eq + 1);
    }
    charpose_update(a, m);
    return n;
}

static bool rgk_mode(RetargetJob* j, const char* mode) {
    if (!mode || !strcmp(mode, "fk")) return j->rig_to_fk = true, true;
    if (!strcmp(mode, "ik")) return j->rig_to_fk = false, true;
#ifdef RGK_LIMB_MODES
    if (!strcmp(mode, "pes-ik") || !strcmp(mode, "maos-ik")) {
        bool feet = !strcmp(mode, "pes-ik");
        j->rig_to_fk = true;
        for (int l = 0; l < POSERIG_LIMBS; l++) j->rig.limb[l].mode = (l >= 2) == feet ? PRL_IK : PRL_FK;
        return true;
    }
#endif
    printf("modo desconhecido: %s\n", mode);
    return false;
}

static int rgk_bake(Scene* s, const char* character, const char* source, bool plain, const char* mode, int* dst, RetargetJob* j) {
    int want = -1;
    if (!rgk_open(s, character, &want)) return -1;
    scene_update_world(s);
    int src = rgc_load_source(s, source);
    if (getenv("RG_TARGET")) want = bi_find_object(s, getenv("RG_TARGET"));
    int d = want >= 0 ? want : rtjob_suggest_target(s, src);
    rtjob_init(j);
    if (src < 0 || d < 0 || !rtjob_set_source(j, s, src) || !rtjob_set_target(j, s, d)) {
        printf("  sem fonte (%d) ou destino (%d)\n", src, d);
        return -1;
    }
    *dst = j->dst;
    int by_hand = rgk_roles_by_hand(s, j->dst);
    if (by_hand && !plain) printf("  %d papéis dados à mão (RG_ROLES)\n", by_hand);
    if (!plain && getenv("RGK_DEBUG")) rgc_roles(s, j->dst, "destino");
    if (!rgk_mode(j, mode)) return -1;
    if (plain) {
        Armature* a = object_armature(s, &s->objects[j->dst]);
        for (int b = 0; b < a->bone_count; b++) a->bones[b].con_count = 0;
        for (int r = 0; r < CR_COUNT; r++) a->charmap->roles[r].control[0] = 0;
        a->rest_position = false;
    }
    if (getenv("RGK_NOCONTACT")) j->params.foot_contact = false;
    RetargetReport rep;
    memset(&rep, 0, sizeof rep);
    int layer = -1, action = -1;
    int frames = rtjob_bake(j, s, NULL, 0, 0, &rep, &layer, &action);
    if (!plain)
        printf("  assado A (%s): %d quadros, %d ossos com keys, %d membros pelo IK, %.2f ms por quadro\n", mode ? mode : "fk", frames, rep.bones_keyed, rep.ik_limbs,
               rep.ms_per_frame);
    return frames > 0 ? src : -1;
}

static float rgk_quat_angle(const float a[4], const float b[4]) {
    float d = fabsf(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
    return 2.0f * acosf(fminf(1.0f, d)) / AM_DEG;
}

typedef struct RgkLimb {
    double end_mm, mid_mm, end_deg, seg[3], bseg[3], top_mm;
    float w_top_mm, w_end_mm, w_mid_mm, w_end_deg, w_seg[3], w_jump, w_stretch;
    int n, nseg[3], f_end, f_jump;
    bool tip_axis;
    double wrist, wrist_src; // the wrist's (ankle's) bend against the forearm (shin), target and source, degrees
    float w_wrist_diff;
    int nw;
} RgkLimb;

// How far the end bone turned from its rest against the middle bone (the wrist's bend, the ankle's): rest-free
static float rgk_bend(const Scene* s, int obj, int mid_role, int end_role) {
    const Armature* a = object_armature((Scene*)s, (Object*)&s->objects[obj]);
    int bm = a && a->charmap ? charmap_bone(a, a->charmap, mid_role) : -1, be = a && a->charmap ? charmap_bone(a, a->charmap, end_role) : -1;
    if (bm < 0 || be < 0) return NAN;
    float m0[4], m1[4], e0[4], e1[4], im[4], ie[4], dm[4], de[4], idm[4], rel[4];
    charpose_bone_rotation(&a->bones[bm], true, m0), charpose_bone_rotation(&a->bones[bm], false, m1);
    charpose_bone_rotation(&a->bones[be], true, e0), charpose_bone_rotation(&a->bones[be], false, e1);
    quat_conjugate(m0, im), quat_mul(m1, im, dm); // the middle bone's turn from rest
    quat_conjugate(e0, ie), quat_mul(e1, ie, de); // the end bone's
    quat_conjugate(dm, idm), quat_mul(idm, de, rel);
    return 2.0f * acosf(fminf(1.0f, fabsf(rel[0]))) / AM_DEG;
}


static int test_rg_ikfk(const char* character, const char* source, const char* mode) {
    static Scene sa, sb;
    RetargetJob ja, jb;
    int da = -1, db = -1;
    printf("rg-ikfk: %s, fonte %s, modo %s\n", character, source ? source : "exmr_a_ref.fbx", mode ? mode : "fk");
    int src = rgk_bake(&sa, character, source, false, mode, &da, &ja);
    if (src < 0) return 1;
    if (rgk_bake(&sb, character, source, true, "fk", &db, &jb) < 0) return 1;
    const Armature* aa = object_armature(&sa, &sa.objects[da]);
    const Armature* ab = object_armature(&sb, &sb.objects[db]);
    static const int TOP[4] = { CR_UPPER_ARM_L, CR_UPPER_ARM_R, CR_THIGH_L, CR_THIGH_R }, MID[4] = { CR_FOREARM_L, CR_FOREARM_R, CR_SHIN_L, CR_SHIN_R };
    static const int END[4] = { CR_HAND_L, CR_HAND_R, CR_FOOT_L, CR_FOOT_R }, TIP[4] = { CR_MIDDLE1_L, CR_MIDDLE1_R, CR_TOE_L, CR_TOE_R };
    static const char* const NAME[4] = { "braço E", "braço D", "perna E", "perna D" };
    RgkLimb L[4];
    memset(L, 0, sizeof L);
    float rest_len[4];
    for (int l = 0; l < 4; l++) {
        int t = charmap_bone(aa, aa->charmap, TOP[l]), m = charmap_bone(aa, aa->charmap, MID[l]), e = charmap_bone(aa, aa->charmap, END[l]);
        rest_len[l] = t >= 0 && m >= 0 && e >= 0 ? v3_len(v3_sub(aa->bones[m].head, aa->bones[t].head)) + v3_len(v3_sub(aa->bones[e].head, aa->bones[m].head)) : 0.0f;
        printf("  %s: %s > %s > %s\n", NAME[l], t >= 0 ? aa->bones[t].name : "-", m >= 0 ? aa->bones[m].name : "-", e >= 0 ? aa->bones[e].name : "-");
    }
    vec3 prev_side[4][2];
    bool have_prev = false;
    for (int f = ja.frame_start; f <= ja.frame_end; f++) {
        anim_evaluate_scene(&sa, (float)f), scene_update_world(&sa);
        anim_evaluate_scene(&sb, (float)f), scene_update_world(&sb);
        mat4 ma = object_matrix(&sa.objects[da]), mb = object_matrix(&sb.objects[db]);
        for (int l = 0; l < 4; l++) {
            if (rest_len[l] <= 0.0f) continue;
            RgkLimb* q = &L[l];
            vec3 pa[4], pb[4], ps[4];
            int roles[4] = { TOP[l], MID[l], END[l], TIP[l] };
            for (int k = 0; k < 4; k++) pa[k] = rgc_world(&sa, da, roles[k]), pb[k] = rgc_world(&sb, db, roles[k]), ps[k] = rgc_world(&sa, src, roles[k]);
            // a tip that starts where the hand does (a studio rig's middle finger on the hand's head) gives no direction:
            // not measured (the hand's own axis may not point to the fingers, the finger's tail bends with the fingers); the
            // wrist's bend against the forearm (below the table) says whether the hand turns as the source's
            if (isnan(pa[3].x) || v3_len(v3_sub(pa[3], pa[2])) < 1e-3f) {
                pa[3] = pb[3] = ps[3] = v3(NAN, NAN, NAN);
                if (!q->tip_axis) printf("    %s: ponta sem medida (o dedo começa no lugar da mão); veja a dobra do punho\n", NAME[l]);
                q->tip_axis = true;
            }
            float e_mm = v3_len(v3_sub(pa[2], pb[2])) * 1000.0f, m_mm = v3_len(v3_sub(pa[1], pb[1])) * 1000.0f;
            int eb = charmap_bone(aa, aa->charmap, END[l]), ebb = charmap_bone(ab, ab->charmap, END[l]);
            float qa[4], qb[4];
            quat_from_mat4(mat4_mul(ma, aa->bones[eb].pose), qa), quat_from_mat4(mat4_mul(mb, ab->bones[ebb].pose), qb);
            float e_deg = rgk_quat_angle(qa, qb);
            q->end_mm += e_mm, q->mid_mm += m_mm, q->end_deg += e_deg, q->n++;
            if (e_mm > q->w_end_mm) q->w_end_mm = e_mm, q->f_end = f;
            q->w_mid_mm = fmaxf(q->w_mid_mm, m_mm), q->w_end_deg = fmaxf(q->w_end_deg, e_deg);
            for (int k = 0; k < 3; k++) {
                if (isnan(pa[k + 1].x) || isnan(ps[k + 1].x) || isnan(ps[k].x)) continue;
                float g = rgi_ang(v3_norm(v3_sub(pa[k + 1], pa[k])), v3_norm(v3_sub(ps[k + 1], ps[k])));
                q->seg[k] += g, q->nseg[k]++, q->w_seg[k] = fmaxf(q->w_seg[k], g);
                if (!isnan(pb[k + 1].x)) q->bseg[k] += rgi_ang(v3_norm(v3_sub(pb[k + 1], pb[k])), v3_norm(v3_sub(ps[k + 1], ps[k])));
            }
            float t_mm = v3_len(v3_sub(pa[0], pb[0])) * 1000.0f;
            q->top_mm += t_mm, q->w_top_mm = fmaxf(q->w_top_mm, t_mm);
            if (getenv("RGK_DEBUG") && f == atoi(getenv("RGK_DEBUG")))
                for (int k = 0; k < 4; k++)
                    printf("    q%d %s %s: A (%.3f %.3f %.3f) B (%.3f %.3f %.3f) fonte (%.3f %.3f %.3f)\n", f, NAME[l], charrole_code(roles[k]), (double)pa[k].x, (double)pa[k].y,
                           (double)pa[k].z, (double)pb[k].x, (double)pb[k].y, (double)pb[k].z, (double)ps[k].x, (double)ps[k].y, (double)ps[k].z);
            float wt = rgk_bend(&sa, da, MID[l], END[l]), ws = rgk_bend(&sa, src, MID[l], END[l]);
            if (!isnan(wt) && !isnan(ws)) q->wrist += wt, q->wrist_src += ws, q->nw++, q->w_wrist_diff = fmaxf(q->w_wrist_diff, fabsf(wt - ws));
            float bend_a, bend_b;
            vec3 sda = rgi_side(pa[0], pa[1], pa[2], NULL, &bend_a), sdb = rgi_side(pb[0], pb[1], pb[2], NULL, &bend_b);
            if (have_prev && bend_a > 5.0f && bend_b > 5.0f && v3_len(prev_side[l][0]) > 0.5f && v3_len(prev_side[l][1]) > 0.5f) {
                float jump = rgi_ang(sda, prev_side[l][0]) - rgi_ang(sdb, prev_side[l][1]);
                if (jump > q->w_jump) q->w_jump = jump, q->f_jump = f;
            }
            prev_side[l][0] = bend_a > 5.0f ? sda : v3(0, 0, 0), prev_side[l][1] = bend_b > 5.0f ? sdb : v3(0, 0, 0);
            float len = v3_len(v3_sub(pa[1], pa[0])) + v3_len(v3_sub(pa[2], pa[1]));
            float wl = v3_len(mat4_mul_dir(ma, v3(1, 0, 0)));
            q->w_stretch = fmaxf(q->w_stretch, fabsf(len / (rest_len[l] * wl) - 1.0f) * 100.0f);
        }
        have_prev = true;
    }
    if (getenv("RGK_DUMP")) {
        // A at a frame: the bones whose name has the text, their heads (A and B), constraints and influences
        int f = getenv("RGK_DEBUG") ? atoi(getenv("RGK_DEBUG")) : ja.frame_start + 30;
        anim_evaluate_scene(&sa, (float)f), scene_update_world(&sa);
        anim_evaluate_scene(&sb, (float)f), scene_update_world(&sb);
        for (int b = 0; b < aa->bone_count; b++) {
            const Bone* bb = &aa->bones[b];
            if (!strstr(bb->name, getenv("RGK_DUMP"))) continue;
            int b2 = armature_find_bone(ab, bb->name);
            vec3 h = bone_pose_head(bb), h2 = b2 >= 0 ? bone_pose_head(&ab->bones[b2]) : v3(0, 0, 0);
            printf("    q%d %-24s A (%.3f %.3f %.3f) B (%.3f %.3f %.3f) loc (%.3f %.3f %.3f) giro %.1f:", f, bb->name, (double)h.x, (double)h.y, (double)h.z, (double)h2.x,
                   (double)h2.y, (double)h2.z, (double)bb->loc.x, (double)bb->loc.y, (double)bb->loc.z, (double)(2.0f * acosf(fminf(1.0f, fabsf(bb->quat[0]))) / AM_DEG));
            for (int k = 0; k < bb->con_count; k++)
                printf(" [%s>%s %s%.2f]", constraint_type_name(bb->cons[k].type), bb->cons[k].target, bb->cons[k].enabled ? "" : "off ", (double)bb->cons[k].influence);
            printf("\n");
        }
        for (int i = 0; i < sa.rig.prop_count; i++)
            if (sa.rig.props[i].object == da && strstr(sa.rig.props[i].bone, getenv("RGK_DUMP")))
                printf("    prop %s[%s]%s%s = %.2f\n", sa.rig.props[i].bone, sa.rig.props[i].name, sa.rig.props[i].group[0] ? " grupo " : "", sa.rig.props[i].group,
                       (double)sa.rig.props[i].value);
        for (int d = 0; d < sa.rig.driver_count; d++) {
            const Driver* dr = &sa.rig.drivers[d];
            if (dr->object != da || !strstr(dr->bone, getenv("RGK_DUMP"))) continue;
            printf("    driver %s %s:", dr->bone, dr->prop);
            for (int v = 0; v < dr->var_count; v++) printf(" %s=%s[%s]", dr->vars[v].name, dr->vars[v].t[0].bone, dr->vars[v].t[0].prop);
            printf(" expr \"%s\"\n", dr->expr);
        }
    }
    printf("  %d quadros; A (pelo rig) contra B (a pose resolvida nos próprios ossos) e contra a fonte:\n", ja.frame_end - ja.frame_start + 1);
    printf("    membro   | ponta A×B mm méd/pior | meio A×B mm pior | giro da ponta A×B ° méd/pior | segmentos × fonte ° (cima, baixo, ponta) | salto do lado ° | esticou %%\n");
    for (int l = 0; l < 4; l++) {
        const RgkLimb* q = &L[l];
        if (!q->n) {
            printf("    %-8s | sem papéis\n", NAME[l]);
            continue;
        }
        printf("    %-8s | %6.1f / %6.1f (q%d) | %6.1f | %5.1f / %5.1f | %5.1f %5.1f %5.1f (pior %5.1f %5.1f %5.1f) | %5.1f (q%d) | %.2f\n", NAME[l], q->end_mm / q->n,
               (double)q->w_end_mm, q->f_end, (double)q->w_mid_mm, q->end_deg / q->n, (double)q->w_end_deg, q->nseg[0] ? q->seg[0] / q->nseg[0] : 0.0,
               q->nseg[1] ? q->seg[1] / q->nseg[1] : 0.0, q->nseg[2] ? q->seg[2] / q->nseg[2] : 0.0, (double)q->w_seg[0], (double)q->w_seg[1], (double)q->w_seg[2],
               (double)q->w_jump, q->f_jump, (double)q->w_stretch);
        printf("    %-8s   B contra a fonte: %5.1f %5.1f %5.1f; começo do membro A×B %.1f / %.1f mm\n", "", q->nseg[0] ? q->bseg[0] / q->nseg[0] : 0.0,
               q->nseg[1] ? q->bseg[1] / q->nseg[1] : 0.0, q->nseg[2] ? q->bseg[2] / q->nseg[2] : 0.0, q->top_mm / q->n, (double)q->w_top_mm);
        if (q->nw)
            printf("    %-8s   dobra do punho/tornozelo contra o antebraço/canela: alvo %.1f°, fonte %.1f° (média), maior diferença %.1f°\n", "", q->wrist / q->nw,
                   q->wrist_src / q->nw, (double)q->w_wrist_diff);
    }
    scene_clear(&sa), scene_clear(&sb);
    return 0;
}
