// MC10 (notas-dev/mocap-por-video-plano.md): the mocap on characters. The ready skeleton "Mocap Tlender", the body
// retargeted onto rigs of other proportions (the feet's contacts, the angles), the fingers, the face onto each kind of
// face (ARKit shape keys, other shape keys, face bones, mixed, a rig with controls), the take kept in the .tlmocap and
// applied again, live, the profile per character and the export to the Rivora Engine. Included by test_core.c after
// test_am3.c (am11_scene_skel) and test_mocap_face.c (the bench's head, mf_ideal_take).
#include "io_rasset.h"
#include "mocap_retarget.h"
#include "mocap_take.h"

typedef struct MrtBody {
    MrtClip clip;
    float* joints;   // the clip's skeleton's joints (frames * MBJ_COUNT * 3), for the contacts
    int frames;
} MrtBody;

// The known motion of the bench (MC4: a walk on a curve, arms, head) fitted by MC5's skeleton solver (a clip as the
// video would give, with a little noise), the contacts from the skeleton's ankles, and both hands curling.
static bool mrt_test_body(MrtBody* b, double seconds, double fps, bool hands) {
    memset(b, 0, sizeof *b);
    int n = (int)(seconds * fps) + 1;
    float* J = malloc(sizeof(float) * (size_t)n * MBJ_COUNT * 3);
    if (!J) return false;
    for (int i = 0; i < n; i++) {
        mb_motion_joints((double)i / fps, &J[(size_t)i * MBJ_COUNT * 3]);
        for (int k = 0; k < MBJ_COUNT * 3; k++) J[(size_t)i * MBJ_COUNT * 3 + k] += 0.004f * mf_gauss(91u, (uint32_t)(i * 200 + k));
    }
    MocapActorProfile prof;
    mocap_skel_profile_measure(&prof, J, NULL, n, 0.0f);
    MocapSkelSettings st;
    mocap_skel_settings_default(&st, (float)fps);
    st.use_floor = true, st.floor_z = 0.0f;
    MocapSkelResult r;
    memset(&r, 0, sizeof r);
    bool ok = mocap_skel_fit(&prof, J, NULL, n, &st, &r);
    free(J);
    if (!ok) return false;
    b->frames = n;
    b->joints = malloc(sizeof(float) * (size_t)n * MBJ_COUNT * 3);
    uint8_t* contact = calloc((size_t)n * 2, 1);
    for (int i = 0; b->joints && i < n; i++) memcpy(&b->joints[(size_t)i * MBJ_COUNT * 3], r.f[i].joints, sizeof(float) * MBJ_COUNT * 3);
    // contacts: the ankle low and slow
    for (int side = 0; contact && b->joints && side < 2; side++) {
        int ja = side ? MBJ_R_FOOT : MBJ_L_FOOT;
        float zmin = 1e9f;
        for (int i = 0; i < n; i++) zmin = fminf(zmin, b->joints[((size_t)i * MBJ_COUNT + ja) * 3 + 2]);
        for (int i = 1; i + 1 < n; i++) {
            const float* p0 = &b->joints[((size_t)(i - 1) * MBJ_COUNT + ja) * 3];
            const float* p1 = &b->joints[((size_t)(i + 1) * MBJ_COUNT + ja) * 3];
            float sp = sqrtf((p1[0] - p0[0]) * (p1[0] - p0[0]) + (p1[1] - p0[1]) * (p1[1] - p0[1])) * (float)fps * 0.5f;
            contact[i * 2 + side] = b->joints[((size_t)i * MBJ_COUNT + ja) * 3 + 2] < zmin + 0.03f && sp < 0.3f;
        }
    }
    mrt_clip_init(&b->clip, fps, n);
    ok = mrt_clip_set_skel(&b->clip, &r, &prof, contact);
    mocap_skel_result_free(&r);
    free(contact);
    if (!ok) return false;
    if (hands) {
        // the hands follow the forearm (the hand's frame = the forearm's world rotation times the T pose's hand frame)
        // with the fingers curling and spreading in waves
        MhHandResult* hr = calloc((size_t)n, sizeof *hr);
        if (!hr) return false;
        for (int h = 0; h < 2; h++) {
            MhHandModel hm;
            mh_model_default(&hm, mocap_skel_bone_length(&prof, h ? MBJ_R_HAND_TIP : MBJ_L_HAND_TIP));
            for (int i = 0; i < n; i++) {
                const float* rot = &b->clip.rot[(size_t)i * MBJ_COUNT * 4];
                float G[MBJ_COUNT][4];
                for (int j = 0; j < MBJ_COUNT; j++) {
                    int p = mocap_skel_parent(j);
                    if (p >= 0) quat_mul(G[p], &rot[j * 4], G[j]);
                    else memcpy(G[j], &rot[j * 4], sizeof G[j]);
                }
                float CH[4] = { 0, h ? 0.0f : 1.0f, h ? 1.0f : 0.0f, 0 };
                MhPose pose;
                mh_pose_rest(&pose, NULL, NULL);
                quat_mul(G[h ? MBJ_R_HAND : MBJ_L_HAND], CH, pose.rot);
                double t = (double)i / fps;
                for (int a = 0; a < MH_ANGLES; a++) {
                    float lo, hi;
                    mh_angle_limits(a, &lo, &hi);
                    float w = 0.5f + 0.5f * sinf((float)(2.0 * TL_PI * (0.4 + 0.07 * a) * t + a));
                    pose.a[a] = lo + (hi - lo) * (0.15f + 0.6f * w);
                    if (lo < 0.0f && hi > 0.0f && (a == MHA_THUMB_CMC_ABD || a % 4 == 2)) pose.a[a] *= 0.5f; // spreads small
                }
                hr[i].pose = pose;
                mh_pose_local(&hm, h, &pose, hr[i].local);
                hr[i].conf = 1.0f;
            }
            mrt_clip_set_hand(&b->clip, h, hr, n, &hm);
        }
        free(hr);
    }
    return true;
}

static void mrt_test_body_free(MrtBody* b) {
    mrt_clip_free(&b->clip);
    free(b->joints);
    memset(b, 0, sizeof *b);
}

// The angle (degrees) between two rotations.
static float mrt_qangle(const float a[4], const float b[4]) {
    float d = fabsf(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
    return 2.0f * acosf(fminf(1.0f, d)) * 57.29578f;
}

// The rest frame of a role's bone made into its reference: the bone's armature-space orientation now times its
// reference's inverse (the turn from the T pose).
static bool mrt_role_turn(const Armature* a, const CharMap* m, int role, float out[4]) {
    int b = charmap_bone(a, m, role);
    if (b < 0 || !m->roles[role].has_ref) return false;
    float q[4], ri[4];
    quat_from_mat4(a->bones[b].pose, q);
    quat_normalize(q);
    quat_conjugate(m->roles[role].ref_quat, ri);
    quat_mul(q, ri, out);
    quat_normalize(out);
    return true;
}

typedef struct MrtBodyScore {
    int frames, contacts;
    float pos_mean_mm;          // the mapped joints against the source's in the scaled space
    float rot_fk_deg, rot_fk_max; // the turns of the roles pass 2 does not move (spine top, neck, head, hands, fingers)
    float finger_deg;           // the fingers' turns (mean)
    float rot_all_deg;          // every role both have, the IK's too (the arms and legs bend to keep the contacts)
    float foot_slide_cm;        // a held foot's travel over its contact (mean per contact)
    float foot_err_cm;          // the held ankle against where the source's ankle maps (mean during the contacts)
    float worst_foot_cm;        // the IK's reach of the feet (retarget_bake's report)
    double ms_body;
} MrtBodyScore;

// Measures a baked character against the source left in the scene (keep_source).
static void mrt_measure_body(Scene* s, int src, int dst, const MrtClip* clip, int f0, int frames, const MrtProfile* p, MrtBodyScore* sc) {
    memset(sc, 0, sizeof *sc);
    Armature* sa = object_armature(s, &s->objects[src]);
    Armature* da = object_armature(s, &s->objects[dst]);
    Retarget* rt = retarget_new();
    RetargetParams rp = p->params;
    if (!rt || !retarget_bake_bind(s, src, dst, &rp, rt)) {
        retarget_free(rt);
        return;
    }
    static RetargetSourcePose sp;
    mat4 Wd = object_matrix(&s->objects[dst]);
    vec3 held[2] = { v3(0, 0, 0), v3(0, 0, 0) };
    bool in[2] = { false, false };
    double slide = 0.0, ferr = 0.0;
    int nslide = 0, nferr = 0, nfing = 0;
    double fing = 0.0, rot = 0.0, pos = 0.0, rot_all = 0.0;
    for (int i = 0; i < frames; i++) {
        anim_evaluate_scene(s, (float)(f0 + i));
        scene_update_world(s);
        retarget_source_pose(rt, sa, sa->charmap, &sp);
        float mean = 0.0f;
        retarget_position_error(rt, &sp, da, da->charmap, NULL, &mean);
        pos += mean;
        float r = retarget_rotation_error(rt, &sp, da, da->charmap, true, NULL) * 57.29578f;
        rot += r, sc->rot_fk_max = fmaxf(sc->rot_fk_max, r);
        int wr = CR_NONE;
        float ra = retarget_rotation_error(rt, &sp, da, da->charmap, false, &wr) * 57.29578f;
        rot_all += ra;
        if (getenv("TLENDER_MRT_DEBUG") && i % 30 == 0) printf("      [dbg] quadro %d: pior papel %s %.1f graus\n", i, charrole_code(wr), ra);
        for (int role = CR_SIDE_FIRST; role < CR_COUNT; role++) {
            if (!charrole_is_finger(role)) continue;
            float qs[4], qd[4];
            if (!mrt_role_turn(sa, sa->charmap, role, qs) || !mrt_role_turn(da, da->charmap, role, qd)) continue;
            fing += mrt_qangle(qs, qd), nfing++;
        }
        // the feet during the clip's contacts
        double t = (double)i / s->fps;
        int k = (int)floor(t * clip->fps + 0.5);
        if (k > clip->frames - 1) k = clip->frames - 1;
        for (int side = 0; side < 2; side++) {
            bool c = clip->has_contact && clip->contact[2 * k + side];
            int fb = charmap_bone(da, da->charmap, side ? CR_FOOT_R : CR_FOOT_L);
            int sb = charmap_bone(sa, sa->charmap, side ? CR_FOOT_R : CR_FOOT_L);
            if (fb < 0 || sb < 0) continue;
            vec3 p = mat4_mul_point(Wd, bone_pose_head(&da->bones[fb]));
            if (c) {
                if (!in[side]) held[side] = p, sc->contacts++;
                vec3 d = v3_sub(p, held[side]); // the ankle's travel along the floor since the last frame of the contact
                slide += sqrt(d.x * d.x + d.y * d.y) * 100.0, nslide++;
                held[side] = p;
                vec3 sm = retarget_map_point(rt, bone_pose_head(&sa->bones[sb]));
                vec3 pd = bone_pose_head(&da->bones[fb]);
                ferr += 100.0 * sqrt((sm.x - pd.x) * (sm.x - pd.x) + (sm.y - pd.y) * (sm.y - pd.y)), nferr++;
            }
            in[side] = c;
        }
    }
    retarget_free(rt);
    sc->frames = frames;
    sc->pos_mean_mm = frames ? (float)(pos / frames * 1000.0) : 0.0f;
    sc->rot_fk_deg = frames ? (float)(rot / frames) : 0.0f;
    sc->rot_all_deg = frames ? (float)(rot_all / frames) : 0.0f;
    sc->finger_deg = nfing ? (float)(fing / nfing) : 0.0f;
    sc->foot_slide_cm = sc->contacts ? (float)(slide / sc->contacts) : 0.0f;
    sc->foot_err_cm = nferr ? (float)(ferr / nferr) : 0.0f;
    (void)nslide;
}

// --- The ready skeleton --------------------------------------------------------------------------------------------------
static void test_mrt_rig(const MrtBody* body) {
    printf("MC10: o esqueleto pronto \"Mocap Tlender\"\n");
    static Scene s;
    scene_init_empty(&s);
    char err[256] = "";
    MrtRig rig;
    bool ok = mrt_rig_build(&s, &body->clip.profile, &body->clip.hand_model[0], MRT_RIG_ALL, v3(0, 0, 0), NULL, &rig, err, sizeof err);
    CHECK(ok, "esqueleto pronto montado (%s)", err);
    if (!ok) {
        scene_clear(&s);
        return;
    }
    Armature* a = object_armature(&s, &s.objects[rig.arm]);
    const CharMap* m = a->charmap;
    int fingers = 0, mains = 0;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        if (charmap_bone(a, m, r) < 0) continue;
        fingers += charrole_is_finger(r);
        mains += charrole_main(r);
    }
    int ak = rig.head >= 0 ? livecap_face_count(&s, rig.head) : 0;
    CHECK(a->bone_count == 22 + 30 + 3 && mains == charmap_main_total() && fingers == 30 && charmap_bone(a, m, CR_JAW) >= 0 &&
              charmap_bone(a, m, CR_EYE_L) >= 0 && m->rig_class == CRC_HUMANOID && ak == 52,
          "%d ossos (22 do corpo, 30 dos dedos, mandíbula e olhos), %d/%d papéis principais, %d dedos, classe %d, %d shape keys ARKit na cabeça",
          a->bone_count, mains, charmap_main_total(), fingers, m->rig_class, ak);
    MrtFaceInfo fi;
    mrt_face_detect(&s, rig.arm, &fi);
    char sum[200];
    mrt_face_summary(&fi, sum, sizeof sum);
    CHECK(fi.kind == MRT_FACE_ARKIT && fi.jaw && fi.eyes, "o rosto do esqueleto pronto detectado: %s", sum);
    MrtRig again;
    CHECK(mrt_rig_find(&s, rig.arm, &again) && again.head == rig.head && again.body == rig.body && again.eye[0] == rig.eye[0],
          "achado de novo pela cena (malhas: corpo %d, cabeça %d, olhos %d %d)", again.body, again.head, again.eye[0], again.eye[1]);
    // the clip's pose on it: the armature's joints where the skeleton solver's forward kinematics puts them, the
    // fingers where the hand model's do
    double worst = 0.0, worst_f = 0.0;
    for (int i = 0; i < body->clip.frames; i += 7) {
        LiveFrame lf;
        double t = (double)i / body->clip.fps;
        mrt_clip_live_frame(&body->clip, t, NULL, NULL, &lf);
        livecap_source_pose(&s, &rig.lr, &lf);
        float J[MBJ_COUNT * 3];
        mocap_skel_fk(&body->clip.profile, &body->clip.root[i * 3], (const float (*)[4]) & body->clip.rot[(size_t)i * MBJ_COUNT * 4], J);
        static const int pairs[][2] = { { MBJ_HIPS, LCB_HIPS }, { MBJ_HEAD, LCB_HEAD }, { MBJ_L_HAND, LCB_LEFT_HAND }, { MBJ_R_FOOT, LCB_RIGHT_FOOT },
                                        { MBJ_L_LOWER_ARM, LCB_LEFT_LOWER_ARM }, { MBJ_R_TOES, LCB_RIGHT_TOES } };
        for (size_t q = 0; q < sizeof pairs / sizeof pairs[0]; q++) {
            vec3 p = bone_pose_head(&a->bones[rig.lr.bone[pairs[q][1]]]);
            const float* w = &J[pairs[q][0] * 3];
            worst = fmax(worst, v3_len(v3_sub(p, v3(w[0], w[1], w[2]))));
        }
        for (int h = 0; h < 2 && body->clip.has_hand[h]; h++) {
            MhPose hp;
            mh_pose_rest(&hp, NULL, NULL);
            vec3 wr = bone_pose_head(&a->bones[rig.lr.bone[h ? LCB_RIGHT_HAND : LCB_LEFT_HAND]]);
            hp.wrist[0] = wr.x, hp.wrist[1] = wr.y, hp.wrist[2] = wr.z;
            memcpy(hp.rot, &body->clip.hand_rot[((size_t)i * 2 + h) * 4], sizeof hp.rot);
            // the angles back from the local rotations: the points of the clip's hand straight from FK
            // the clip keeps the bones' local rotations, not the angles: the bases from the hand's frame, then each
            // finger's chain walked with the clip's rotations (mocap_hands.h's kinematics)
            float pts[MH_POINTS][3], bones[MH_BONES][4];
            float P[4];
            memcpy(P, hp.rot, sizeof P);
            mh_pose_points(&body->clip.hand_model[h], h, &hp, pts, bones); // (only the base points are used)
            for (int f = 0; f < 5; f++) {
                // walk the chain with the clip's local rotations
                float par[4], tr4[4];
                if (f == 0) {
                    MhPose rp;
                    float rb[MH_BONES][4], rpts[MH_POINTS][3];
                    mh_pose_rest(&rp, NULL, NULL);
                    mh_pose_points(&body->clip.hand_model[h], h, &rp, rpts, rb);
                    quat_mul(P, rb[0], par);
                } else memcpy(par, P, sizeof par);
                float x[3];
                memcpy(x, pts[1 + 4 * f], sizeof x);
                for (int k = 0; k < 3; k++) {
                    const float* loc = &body->clip.hand_local[(((size_t)i * 2 + h) * MH_BONES + f * 3 + k) * 4];
                    quat_mul(par, loc, tr4);
                    memcpy(par, tr4, sizeof par);
                    vec3 d = mat4_mul_dir(mat4_from_quat(par), v3(body->clip.hand_model[h].len[f][k], 0, 0));
                    x[0] += d.x, x[1] += d.y, x[2] += d.z;
                    int lb = rig.lr.bone[mh_bone_lcb(h, f * 3 + k)];
                    vec3 tail = bone_pose_tail(&a->bones[lb]);
                    worst_f = fmax(worst_f, v3_len(v3_sub(tail, v3(x[0], x[1], x[2]))));
                }
            }
        }
    }
    printf("  o clipe no esqueleto pronto: juntas a %.4f mm da cinemática do MC5, pontas dos dedos a %.4f mm das do modelo da mão\n", worst * 1000.0,
           worst_f * 1000.0);
    CHECK(worst < 0.001, "o clipe no esqueleto pronto: juntas a %.3f mm da cinemática do solver do MC5", worst * 1000.0);
    CHECK(worst_f < 0.002, "os dedos a %.3f mm dos do modelo da mão do MC8 (rotações do quadro da mão levadas à pose T)", worst_f * 1000.0);
    // the face on its own head
    float ak52[MF_ARKIT] = { 0 };
    ak52[face_arkit_find("jawOpen")] = 1.0f;
    ak52[face_arkit_find("eyeLookOutLeft")] = 1.0f;
    mrt_rig_pose_face(&s, &rig, ak52);
    a = object_armature(&s, &s.objects[rig.arm]);
    vec3 chin = bone_pose_tail(&a->bones[rig.lr.bone[LCB_JAW]]), chin0 = a->bones[rig.lr.bone[LCB_JAW]].tail;
    vec3 eye = v3_sub(bone_pose_tail(&a->bones[rig.lr.bone[LCB_LEFT_EYE]]), bone_pose_head(&a->bones[rig.lr.bone[LCB_LEFT_EYE]]));
    const Mesh* hm = &s.meshes[s.objects[rig.head].mesh];
    float jv = hm->sk->keys[shapekey_find(hm, "jawOpen")].value;
    CHECK(chin.z < chin0.z - 0.01f && eye.x > 0.005f && jv == 1.0f, "jawOpen abre a mandíbula (queixo %.1f cm abaixo) e a key; o olho esquerdo olha para a esquerda (%.1f mm em X)",
          (chin0.z - chin.z) * 100.0f, eye.x * 1000.0f);
    scene_clear(&s);
}

// --- The body onto rigs of other proportions -----------------------------------------------------------------------------
typedef struct MrtTarget {
    const char* name;
    int kind;   // 0 the ready skeleton (same proportions), 1 a reshaped skeleton of a convention, 2 the auto-rig (control rig)
    int conv;   // AM_CONVS
    float leg, arm, trunk, scale, roll;
} MrtTarget;

static int mrt_make_target(Scene* s, const MrtTarget* t, const MrtBody* body) {
    if (t->kind == 0) {
        MrtRig r;
        char err[160];
        return mrt_rig_build(s, &body->clip.profile, &body->clip.hand_model[0], MRT_RIG_FINGERS | MRT_RIG_BODY, v3(0, 0, 0), "Ator", &r, err, sizeof err) ? r.arm : -1;
    }
    if (t->kind == 1) return am11_scene_skel(s, &AM_CONVS[t->conv], v3(0, 0, 0), t->leg, t->arm, t->trunk, t->scale, t->roll);
    AutoRigReport ar;
    int meta = scene_add_metarig(s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = meta >= 0 ? autorig_generate(s, meta, &ar) : -1;
    Armature* ra = rig >= 0 ? object_armature(s, &s->objects[rig]) : NULL;
    CharMap* rm = ra ? armature_charmap_ensure(ra) : NULL;
    CharAnalysis crep;
    if (!rm || !charmap_analyze(ra, NULL, rm, &crep)) return -1;
    charpose_update(ra, rm);
    s->objects[meta].hide = true;
    scene_update_world(s);
    return rig;
}

static void test_mrt_body(const MrtBody* body) {
    printf("MC10: o corpo e os dedos em rigs de proporções diferentes (%d quadros a %.0f qps)\n", body->clip.frames, body->clip.fps);
    static const MrtTarget targets[] = {
        { "Mocap Tlender (mesmas proporções)", 0, 0, 1, 1, 1, 1, 0 },
        { "mixamo, pernas curtas e braços longos", 1, 1, 0.78f, 1.25f, 1.0f, 0.92f, 0.3f },
        { "ue, alto e de tronco curto", 1, 2, 1.22f, 0.95f, 0.85f, 1.12f, 0.0f },
        { "cc, pequeno (criança)", 1, 4, 0.85f, 0.9f, 0.9f, 0.62f, -0.2f },
        { "auto-rig (rig de controle)", 2, 0, 1, 1, 1, 1, 0 },
    };
    printf("  %-38s %7s %8s %8s %8s %9s %9s %9s %7s %8s\n", "personagem", "quadros", "pos mm", "ang FK", "ang máx", "ang todos", "dedos", "pé desl.", "pé erro", "ms/quad");
    for (size_t ti = 0; ti < sizeof targets / sizeof targets[0]; ti++) {
        const MrtTarget* t = &targets[ti];
        static Scene s;
        scene_init_empty(&s);
        s.fps = 30.0f;
        int dst = mrt_make_target(&s, t, body);
        if (dst < 0) {
            CHECK(false, "%s: personagem montado", t->name);
            scene_clear(&s);
            continue;
        }
        MrtProfile p;
        mrt_profile_for(&s, dst, &p);
        p.face = false;
        MrtApplyArgs args;
        memset(&args, 0, sizeof args);
        args.character = dst, args.frame_start = 1, args.layer_name = "Mocap", args.profile = &p, args.source_rig = -1, args.keep_source = true;
        MrtReport rep;
        int frames = mrt_apply(&s, &body->clip, &args, &rep);
        const Action* act = anim_object_action(&s, dst, rep.layer, false);
        CHECK(frames > 0 && act && act->curve_count > 0 && rep.source_rig >= 0 && s.layers[rep.layer].mode == LAYER_OVERRIDE,
              "%s: %d quadros numa camada nova (%s), %d curvas (%s)", t->name, frames, rep.layer >= 0 ? s.layers[rep.layer].name : "-",
              act ? act->curve_count : 0, rep.error);
        if (frames <= 0) {
            scene_clear(&s);
            continue;
        }
        MrtBodyScore sc;
        mrt_measure_body(&s, rep.source_rig, dst, &body->clip, 1, frames, &p, &sc);
        sc.worst_foot_cm = rep.rt.worst_foot_error * 100.0f;
        printf("  %-38s %7d %8.1f %8.2f %8.2f %9.2f %9.2f %9.2f %7.2f %8.2f\n", t->name, frames, sc.pos_mean_mm, sc.rot_fk_deg, sc.rot_fk_max,
               sc.rot_all_deg, sc.finger_deg, sc.foot_slide_cm, sc.foot_err_cm, rep.ms_body);
        bool same = t->kind == 0;
        CHECK(sc.contacts >= 4, "%s: %d contatos dos pés", t->name, sc.contacts);
        CHECK(sc.foot_slide_cm < (same ? 0.5f : 1.0f), "%s: pé em contato desliza %.2f cm por contato", t->name, sc.foot_slide_cm);
        CHECK(sc.foot_err_cm < (same ? 0.5f : 2.0f), "%s: tornozelo no contato a %.2f cm de onde o da fonte cai no espaço escalado", t->name, sc.foot_err_cm);
        CHECK(sc.rot_fk_deg < (same ? 0.5f : 3.0f), "%s: erro angular médio dos ossos fora do IK %.2f graus (máx %.2f)", t->name, sc.rot_fk_deg, sc.rot_fk_max);
        CHECK(sc.rot_all_deg < (t->kind == 2 ? 15.0f : 6.0f), "%s: erro angular médio com braços e pernas (o IK) %.2f graus, sem viradas", t->name,
              sc.rot_all_deg);
        if (same) CHECK(sc.pos_mean_mm < 2.0f, "%s: juntas a %.2f mm da fonte", t->name, sc.pos_mean_mm);
        if (t->kind != 2) CHECK(sc.finger_deg < 2.0f, "%s: dedos com erro angular médio %.2f graus", t->name, sc.finger_deg);
        scene_clear(&s);
    }
}

// --- The face onto each kind of face ------------------------------------------------------------------------------------
typedef struct MrtFaceSrc {
    MrtClip clip;      // face only, on the take's clock
    MfMotion motion;
    double fps;
} MrtFaceSrc;

// The source: the bench's ARKit head (MC7's ideal points, 0.5 px of noise) calibrated and tracked like a take.
static bool mrt_face_source(MrtFaceSrc* fs) {
    memset(fs, 0, sizeof *fs);
    Scene* s = mf_scene_new();
    MfHead h;
    char err[256] = "";
    if (!s || !mf_head_build(s, MF_RIG_SHAPES, &h, err, sizeof err)) {
        printf("  cabeça do banco: %s\n", err);
        mf_scene_free(s);
        return false;
    }
    MfChar* c = mf_char_new(s, h.arm, h.mesh, h.mesh_count, "Cabeca", false, err, sizeof err);
    static vec3 lm[MF_LM];
    static bool use[MF_LM];
    mf_head_landmarks(&h, lm, use);
    if (c) mf_char_bind_points(c, lm, use);
    MfSynthSettings o;
    mf_synth_defaults(&o, MF_RIG_SHAPES, true);
    fs->motion = o.motion;
    fs->fps = o.fps;
    MfTake k;
    bool ok = c && mf_ideal_take(&h, c, &o, 0.5f, &k, err, sizeof err);
    if (!ok) {
        printf("  take ideal: %s\n", err);
        mf_char_free(c);
        mf_scene_free(s);
        return false;
    }
    const MfTruth* tr = &k.tr;
    int n = tr->frames;
    MfTrackOptions to;
    mf_track_defaults(&to);
    to.focal_px = 0.5f * tr->width / tr->cam[12];
    to.smooth = false;
    MfActor actor;
    mf_actor_init(&actor);
    vec3 e0, e1;
    if (mf_char_bound(c, MF_P_EYE_R_OUT, &e0) && mf_char_bound(c, MF_P_EYE_L_OUT, &e1)) actor.eye_span_m = v3_len(v3_sub(e1, e0));
    MocapFace2D* neutral = malloc((size_t)n * sizeof(MocapFace2D));
    MfFrame* tracked = calloc((size_t)n, sizeof(MfFrame));
    int nn = 0;
    for (int f = 0; neutral && f < n; f++)
        if (mf_motion_segment(&fs->motion, k.t_take[f]) == 0) neutral[nn++] = k.fr[f];
    ok = neutral && tracked && nn > 0 && mf_actor_neutral(&actor, neutral, nn, tr->width, tr->height, &to, err, sizeof err);
    free(neutral);
    if (ok) {
        MfTracker* t = mf_tracker_new(&to, &actor);
        int nr = 0;
        MfFrame* rom = malloc((size_t)n * sizeof(MfFrame));
        for (int f = 0; t && rom && f < n; f++)
            if (mf_motion_segment(&fs->motion, k.t_take[f]) == 1 && mf_track(t, &k.fr[f], tr->width, tr->height, f / tr->fps, &rom[nr])) nr++;
        mf_actor_rom(&actor, rom, nr);
        free(rom);
        mf_tracker_free(t);
        t = mf_tracker_new(&to, &actor);
        for (int f = 0; t && f < n; f++) mf_track(t, &k.fr[f], tr->width, tr->height, f / tr->fps, &tracked[f]);
        mf_tracker_free(t);
        double dur = mf_motion_duration(&fs->motion);
        int cap = (int)(dur * fs->fps) + 2;
        MfFrame* onto = calloc((size_t)cap, sizeof(MfFrame));
        int m = onto ? mf_frames_to_take(tracked, n, tr->sync_offset, tr->sync_scale, fs->fps, dur, 0.2, onto, cap) : 0;
        mrt_clip_init(&fs->clip, fs->fps, m);
        ok = m > 10 && mrt_clip_set_face(&fs->clip, onto, m, &actor);
        free(onto);
    }
    free(tracked);
    mf_take_free(&k);
    mf_char_free(c);
    mf_scene_free(s);
    return ok;
}

// A key of the renamed head: other names (VRoid's, a sculptor's own) for some ARKit shapes, the rest numbered.
static const char* mrt_renamed(const char* arkit, int i, char* buf, size_t cap) {
    static const struct { const char* a; const char* to; } k[] = {
        { "eyeBlinkLeft", "Fcl_EYE_Close_L" }, { "eyeBlinkRight", "Fcl_EYE_Close_R" }, { "jawOpen", "Fcl_MTH_A" },
        { "mouthPucker", "Fcl_MTH_U" },        { "mouthFunnel", "Fcl_MTH_O" },          { "browInnerUp", "Fcl_BRW_Surprised" },
        { "mouthSmileLeft", "Smile_L" },       { "mouthSmileRight", "Smile_R" },        { "cheekPuff", "Puff" },
    };
    for (size_t q = 0; q < sizeof k / sizeof k[0]; q++)
        if (strcmp(k[q].a, arkit) == 0) return k[q].to;
    snprintf(buf, cap, "Forma_%02d", i);
    return buf;
}

typedef struct MrtFaceScore {
    int frames;
    float key_mae;       // the keys against the truth (0..1)
    int key_n;
    float bone_deg, bone_mm; // the face bones relative to the head
    int bone_n;
    float rms_mm;
    double ms;
} MrtFaceScore;

static int g_mrt_mode = -1; // the mode the last target face ran (AUTO resolved)

// One target face: built from the bench, detected, the clip applied frame by frame and measured against the truth.
static void mrt_face_target(const MrtFaceSrc* fs, int rig, bool renamed, int mode, bool bind_given, MrtFaceScore* sc, int* kind_out) {
    memset(sc, 0, sizeof *sc);
    *kind_out = -1;
    Scene* s = mf_scene_new();
    MfHead h;
    char err[256] = "";
    if (!s || !mf_head_build(s, rig, &h, err, sizeof err)) {
        mf_scene_free(s);
        return;
    }
    Mesh* hm = &s->meshes[s->objects[h.mesh[0]].mesh];
    // the truth's key names (before renaming) per key index
    static char truth_name[MF_MAX_KEYS][64];
    int nk = hm->sk ? hm->sk->count : 0;
    for (int q = 1; q < nk && q < MF_MAX_KEYS; q++) {
        snprintf(truth_name[q], 64, "%s", hm->sk->keys[q].name);
        if (renamed) {
            char buf[64];
            shapekey_rename(hm, q, mrt_renamed(hm->sk->keys[q].name, q, buf, sizeof buf), NULL);
        }
    }
    MrtFaceInfo fi;
    mrt_face_detect(s, h.arm, &fi);
    *kind_out = fi.kind;
    g_mrt_mode = -1;
    MrtProfile p;
    mrt_profile_default(&p);
    mrt_face_auto_map(s, &fi, &p);
    p.face_mode = mode;
    MrtFace* f = mrt_face_new(s, &fi, &p, err, sizeof err);
    if (!f) {
        printf("    %s\n", err);
        mf_scene_free(s);
        return;
    }
    g_mrt_mode = mrt_face_mode(f);
    if (mrt_face_mode(f) == MRT_FMODE_SOLVE) {
        if (bind_given) {
            static vec3 lm[MF_LM];
            static bool use[MF_LM];
            mf_head_landmarks(&h, lm, use);
            mf_char_bind_points(mrt_face_char(f), lm, use);
            // (mrt_face_bind_* sets the flag; the given points are bound straight on MC7's character)
            mrt_face_bind_actor(f, &fs->clip.actor); // binds again by the transfer...
            mf_char_bind_points(mrt_face_char(f), lm, use); // ...and the given points win (the flag stays set)
        } else {
            mrt_face_bind_actor(f, &fs->clip.actor);
        }
        mrt_face_set_actor(f, &fs->clip.actor);
    }
    Armature* a = object_armature(s, &s->objects[h.arm]);
    float tb[(MF_MAX_BONES + 1) * MB_FBONE_FLOATS];
    static float truth_keys[MF_MAX_KEYS];
    double kerr = 0.0, rerr = 0.0, perr = 0.0, rms = 0.0;
    int nrms = 0;
    double t0 = tl_time_seconds(), spent = 0.0;
    int bc = 0;
    for (int b = 0; b < MF_MAX_BONES && b < 20; b++) bc += h.bone[b] >= 0;
    for (int i = 0; i < fs->clip.frames; i++) {
        double t = (double)i / fs->clip.fps;
        if (mf_motion_segment(&fs->motion, t) != 2 || !fs->clip.face[i].ok) continue;
        mf_head_pose(&h, &fs->motion, t, tb, NULL);
        for (int q = 1; q < nk; q++) truth_keys[q] = hm->sk->keys[q].value;
        if (renamed) { // the bench poses its keys by the ARKit names: the renamed keys' truth is the motion's value
            float ak[MF_ARKIT], ex[MF_EXTRA_KEYS], hr[3], hp[3];
            mf_motion_at(&fs->motion, t, ak, ex, hr, hp);
            for (int q = 1; q < nk; q++) {
                int ai = face_arkit_find(truth_name[q]);
                truth_keys[q] = ai >= 0 ? ak[ai] : 0.0f;
                for (int e = 0; e < MF_EXTRA_KEYS; e++)
                    if (strcmp(mf_extra_key_name(e), truth_name[q]) == 0) truth_keys[q] = ex[e];
            }
        }
        mf_head_rest(&h);
        double a0 = tl_time_seconds();
        if (!mrt_face_frame(f, &fs->clip.face[i], NULL)) continue;
        spent += tl_time_seconds() - a0;
        sc->frames++;
        float r = mrt_face_rms_mm(f);
        if (r > 0.0f) rms += r, nrms++;
        // keys (the controls rig's keys are driven: measured too)
        for (int q = 1; q < nk; q++) {
            bool mapped = true;
            if (renamed && mrt_face_mode(f) == MRT_FMODE_MAP) {
                mapped = false;
                for (int e = 0; e < p.map_count; e++) mapped |= strcmp(p.map[e].target, hm->sk->keys[q].name) == 0;
            }
            if (!mapped) continue;
            kerr += fabsf(hm->sk->keys[q].value - truth_keys[q]), sc->key_n++;
        }
        // bones relative to the head (the truth's records: head first, then the bench's order)
        if (bc > 0 && a) {
            mat4 W = object_matrix(&s->objects[h.arm]);
            mat4 Hp = mat4_mul(W, a->bones[h.bone[0]].pose);
            float hq[4], hqi[4], tq[4], tqi[4];
            quat_from_mat4(Hp, hq);
            quat_normalize(hq);
            quat_conjugate(hq, hqi);
            memcpy(tq, &tb[3], sizeof tq);
            quat_conjugate(tq, tqi);
            for (int b = 1; b < bc; b++) {
                if (h.bone[b] < 0) continue;
                mat4 P = mat4_mul(W, a->bones[h.bone[b]].pose);
                float q[4], rq[4], rt[4];
                quat_from_mat4(P, q);
                quat_normalize(q);
                quat_mul(hqi, q, rq);
                quat_mul(tqi, &tb[b * MB_FBONE_FLOATS + 3], rt);
                rerr += mrt_qangle(rq, rt);
                vec3 dp = mat4_mul_dir(mat4_from_quat(hqi), v3_sub(v3(P.m[12], P.m[13], P.m[14]), v3(Hp.m[12], Hp.m[13], Hp.m[14])));
                vec3 dt = mat4_mul_dir(mat4_from_quat(tqi), v3_sub(v3(tb[b * MB_FBONE_FLOATS], tb[b * MB_FBONE_FLOATS + 1], tb[b * MB_FBONE_FLOATS + 2]),
                                                                   v3(tb[0], tb[1], tb[2])));
                perr += v3_len(v3_sub(dp, dt)) * 1000.0, sc->bone_n++;
            }
        }
    }
    (void)t0;
    sc->key_mae = sc->key_n ? (float)(kerr / sc->key_n) : 0.0f;
    sc->bone_deg = sc->bone_n ? (float)(rerr / sc->bone_n) : 0.0f;
    sc->bone_mm = sc->bone_n ? (float)(perr / sc->bone_n) : 0.0f;
    sc->rms_mm = nrms ? (float)(rms / nrms) : 0.0f;
    sc->ms = sc->frames ? spent * 1000.0 / sc->frames : 0.0;
    mrt_face_free(f);
    mf_scene_free(s);
}

static void test_mrt_face(const MrtFaceSrc* fs) {
    printf("MC10: o rosto em cada tipo de rosto (a cabeça do banco do MC7 nos 4 rigs + shape keys com outros nomes; fonte: rig de formas ARKit)\n");
    static const struct {
        const char* name;
        int rig;
        bool renamed;
        int expect;
        int mode;
        bool given;
    } cases[] = {
        { "formas ARKit (auto)", MF_RIG_SHAPES, false, MRT_FACE_ARKIT, MRT_FMODE_AUTO, false },
        { "formas ARKit (solver)", MF_RIG_SHAPES, false, MRT_FACE_ARKIT, MRT_FMODE_SOLVE, false },
        { "outros nomes (solver)", MF_RIG_SHAPES, true, MRT_FACE_KEYS, MRT_FMODE_AUTO, false },
        { "outros nomes (mapa)", MF_RIG_SHAPES, true, MRT_FACE_KEYS, MRT_FMODE_MAP, false },
        { "ossos do rosto", MF_RIG_BONES, false, MRT_FACE_BONES, MRT_FMODE_AUTO, false },
        { "ossos (pontos dados)", MF_RIG_BONES, false, MRT_FACE_BONES, MRT_FMODE_AUTO, true },
        { "misto", MF_RIG_MIXED, false, MRT_FACE_MIXED, MRT_FMODE_AUTO, false },
        { "controles (faceboard)", MF_RIG_CONTROLS, false, MRT_FACE_CONTROLS, MRT_FMODE_AUTO, false },
    };
    printf("  %-24s %-26s %-7s %7s %8s %8s %8s %8s\n", "rig", "tipo detectado", "modo", "quadros", "keys", "ossos°", "ossos mm", "ms/quad");
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        MrtFaceScore sc;
        int kind;
        mrt_face_target(fs, cases[c].rig, cases[c].renamed, cases[c].mode, cases[c].given, &sc, &kind);
        const char* mode = g_mrt_mode == MRT_FMODE_MAP ? "mapa" : (g_mrt_mode == MRT_FMODE_SOLVE ? "solver" : "-");
        printf("  %-24s %-26s %-7s %7d %8.3f %8.2f %8.2f %8.2f\n", cases[c].name, kind >= 0 ? mrt_face_kind_name(kind) : "-", mode, sc.frames,
               sc.key_mae, sc.bone_deg, sc.bone_mm, sc.ms);
        CHECK(kind == cases[c].expect, "%s: tipo de rosto detectado %d (esperado %d)", cases[c].name, kind, cases[c].expect);
        CHECK(sc.frames > 50, "%s: %d quadros da performance aplicados", cases[c].name, sc.frames);
        if (sc.key_n) CHECK(sc.key_mae < 0.12f, "%s: shape keys com erro médio %.3f", cases[c].name, sc.key_mae);
        if (sc.bone_n) CHECK(sc.bone_deg < 3.0f && sc.bone_mm < 3.0f, "%s: ossos do rosto com erro %.2f graus, %.2f mm", cases[c].name, sc.bone_deg, sc.bone_mm);
    }
}

// --- The take, live, the profile and the Rivora Engine --------------------------------------------------------------------
static void test_mrt_take_live_export(const MrtBody* body, const MrtFaceSrc* fs) {
    printf("MC10: o take no .tlmocap, ao vivo, o perfil por personagem e o export para a Rivora Engine\n");
    // one clip with the body, the hands and the face (the face's clock is longer: cut to the body's)
    MrtClip all = body->clip; // shallow: the body's arrays (not freed here), the face's own below
    MfFrame* face = calloc((size_t)all.frames, sizeof(MfFrame));
    int perf0 = 0;
    while (perf0 < fs->clip.frames && mf_motion_segment(&fs->motion, (double)perf0 / fs->clip.fps) != 2) perf0++;
    for (int i = 0; face && i < all.frames; i++) {
        int k = perf0 + i < fs->clip.frames ? perf0 + i : fs->clip.frames - 1;
        face[i] = fs->clip.face[k];
    }
    all.face = face, all.has_face = face != NULL, all.actor = fs->clip.actor, all.has_actor = true;
    // into a take, saved, read back
    MocapTake take, back;
    mocap_take_init(&take);
    mocap_take_init(&back);
    snprintf(take.name, sizeof take.name, "MC10");
    char err[256] = "";
    bool saved = mrt_clip_to_take(&all, &take) && mocap_take_save(&take, "tlender_test_mc10.tlmocap", err, sizeof err);
    bool loaded = saved && mocap_take_load(&back, "tlender_test_mc10.tlmocap", err, sizeof err);
    MrtClip again;
    bool got = loaded && mrt_clip_from_take(&again, &back);
    double drot = 0.0, dhand = 0.0, dface = 0.0;
    int bad_actor = 0;
    if (got) {
        for (size_t i = 0; i < (size_t)all.frames * MBJ_COUNT * 4; i++) drot = fmax(drot, fabs(all.rot[i] - again.rot[i]));
        for (size_t i = 0; i < (size_t)all.frames * 2 * MH_BONES * 4; i++) dhand = fmax(dhand, fabs(all.hand_local[i] - again.hand_local[i]));
        for (int i = 0; i < all.frames; i++)
            for (int q = 0; q < MF_LM; q++) dface = fmax(dface, fabs(all.face[i].lm[q][0] - again.face[i].lm[q][0]));
        bad_actor = memcmp(again.actor.neutral, all.actor.neutral, sizeof all.actor.neutral) != 0;
    }
    CHECK(got && again.frames == all.frames && again.has_body && again.has_hand[0] && again.has_hand[1] && again.has_face && again.has_actor &&
              drot == 0.0 && dhand == 0.0 && dface == 0.0 && !bad_actor && again.has_contact,
          "o take guardado no .tlmocap e lido de volta igual (%d quadros, corpo, mãos, rosto, ator, contatos) %s", got ? again.frames : 0, err);
    // applied again from the take on another character: the same pose as from the clip itself
    static Scene s;
    scene_init_empty(&s);
    s.fps = 30.0f;
    MrtTarget t = { "mixamo", 1, 1, 0.9f, 1.1f, 1.0f, 1.0f, 0.0f };
    int dst = mrt_make_target(&s, &t, body);
    MrtProfile p;
    mrt_profile_for(&s, dst, &p);
    MrtApplyArgs args;
    memset(&args, 0, sizeof args);
    args.character = dst, args.frame_start = 1, args.layer_name = "Mocap 1", args.profile = &p, args.source_rig = -1;
    MrtReport r1, r2;
    int f1 = mrt_apply(&s, &all, &args, &r1);
    args.layer_name = "Mocap 2";
    int f2 = got ? mrt_apply(&s, &again, &args, &r2) : 0;
    // layer 1 alone against layer 2 alone
    double dmax = 0.0;
    Armature* da = object_armature(&s, &s.objects[dst]);
    int sample[] = { 5, 40, 80 };
    for (int q = 0; f1 > 0 && f2 > 0 && q < 3; q++) {
        vec3 a1[256];
        s.layers[r2.layer].mute = true;
        anim_evaluate_scene(&s, (float)sample[q]);
        scene_update_world(&s);
        for (int b = 0; b < da->bone_count && b < 256; b++) a1[b] = bone_pose_head(&da->bones[b]);
        s.layers[r2.layer].mute = false;
        anim_evaluate_scene(&s, (float)sample[q]);
        scene_update_world(&s);
        for (int b = 0; b < da->bone_count && b < 256; b++) dmax = fmax(dmax, v3_len(v3_sub(a1[b], bone_pose_head(&da->bones[b]))));
    }
    CHECK(f1 > 0 && f2 == f1 && dmax < 1e-4 && s.layer_count >= 3, "aplicado de novo pelo take em outra camada: %d quadros, a mesma pose (%.4f mm)", f2,
          dmax * 1000.0);
    // live: the same frames pushed one by one onto a fresh character, against the baked pose
    static Scene sl;
    scene_init_empty(&sl);
    sl.fps = 30.0f;
    int dl = mrt_make_target(&sl, &t, body);
    MrtLive* live = mrt_live_new(&sl, dl, &p, &all.profile, NULL, err, sizeof err);
    CHECK(live != NULL, "ao vivo no personagem (%s)", err);
    double lmax = 0.0;
    int lframes = 0;
    if (live) {
        mrt_live_record(live, true, 30.0);
        Armature* la = object_armature(&sl, &sl.objects[dl]);
        for (int i = 0; i < all.frames; i++) {
            MhHandResult hr[2];
            const MhHandResult* hp[2] = { &hr[0], &hr[1] };
            for (int h = 0; h < 2; h++) {
                memset(&hr[h], 0, sizeof hr[h]);
                memcpy(hr[h].pose.rot, &all.hand_rot[((size_t)i * 2 + h) * 4], sizeof hr[h].pose.rot);
                memcpy(hr[h].local, &all.hand_local[((size_t)i * 2 + h) * MH_BONES * 4], sizeof hr[h].local);
                hr[h].conf = 1.0f;
            }
            mrt_live_push(live, (double)i / all.fps, &all.root[i * 3], (const float (*)[4]) & all.rot[(size_t)i * MBJ_COUNT * 4], hp,
                          &all.face[i], 1.0f / 30.0f);
            if (i == 40) { // the baked character at frame 41 (time 40 / 30), arms and head (the feet's holds differ live)
                s.layers[r2.layer].mute = true;
                anim_evaluate_scene(&s, 41.0f);
                scene_update_world(&s);
                static const int roles[] = { CR_HEAD, CR_HAND_L, CR_HAND_R, CR_FOREARM_L, CR_NECK1 };
                for (size_t q = 0; q < sizeof roles / sizeof roles[0]; q++) {
                    int b1 = charmap_bone(da, da->charmap, roles[q]), b2 = charmap_bone(la, la->charmap, roles[q]);
                    if (b1 >= 0 && b2 >= 0) lmax = fmax(lmax, v3_len(v3_sub(bone_pose_head(&da->bones[b1]), bone_pose_head(&la->bones[b2]))));
                }
                s.layers[r2.layer].mute = false;
            }
        }
        double ms;
        mrt_live_stats(live, &ms, &lframes);
        MrtClip rec;
        bool rok = mrt_live_take_clip(live, &rec);
        CHECK(rok && abs(rec.frames - all.frames) <= 1 && rec.has_body && rec.has_face && rec.has_hand[0],
              "ao vivo gravado como clipe (%d quadros de %d)", rok ? rec.frames : 0, all.frames);
        if (rok) mrt_clip_free(&rec);
        printf("  ao vivo: %.2f ms por quadro (corpo + dedos + rosto ARKit), %d quadros; braços e cabeça a %.1f mm do assado\n", ms, lframes, lmax * 1000.0);
        CHECK(lmax < 0.03 && ms < 20.0, "ao vivo igual ao assado nos braços e na cabeça (%.1f mm) e rápido (%.2f ms/quadro)", lmax * 1000.0, ms);
        int before = sl.object_count;
        mrt_live_free(live);
        CHECK(sl.object_count < before, "a fonte escondida sai da cena ao terminar (%d -> %d objetos)", before, sl.object_count);
    }
    scene_clear(&sl);
    // the profile per character
    MrtProfile q = p, r;
    snprintf(q.character, sizeof q.character, "Teste MC10");
    q.offset_deg[MBJ_L_UPPER_ARM][2] = -12.5f, q.root_offset[2] = 0.03f, q.face_gain = 1.2f, q.params.hands = RTH_WORLD;
    if (q.map_count) q.map[0].curve[2] = 0.7f, q.map[0].amount = 0.8f;
    char path[1200] = "";
    bool pok = mrt_profile_path(q.character, path, sizeof path) && mrt_profile_save(&q, path, err, sizeof err) &&
               mrt_profile_load(&r, path, err, sizeof err);
    CHECK(pok && r.offset_deg[MBJ_L_UPPER_ARM][2] == -12.5f && r.root_offset[2] == 0.03f && r.face_gain == 1.2f && r.params.hands == RTH_WORLD &&
              r.map_count == q.map_count && (!q.map_count || (r.map[0].curve[2] == 0.7f && r.map[0].amount == 0.8f)) && strcmp(r.character, q.character) == 0,
          "perfil salvo por personagem e lido de volta (%s, %d entradas do mapa)", path, r.map_count);
    if (path[0]) remove(path);
    // the Rivora Engine: the ready skeleton with the clip (body, fingers, face keys) exported and read back
    static Scene se;
    scene_init_empty(&se);
    se.fps = 30.0f;
    MrtRig rig;
    bool rb = mrt_rig_build(&se, &all.profile, &all.hand_model[0], MRT_RIG_ALL, v3(0, 0, 0), NULL, &rig, err, sizeof err);
    MrtProfile pe;
    mrt_profile_for(&se, rig.arm, &pe);
    MrtApplyArgs ae;
    memset(&ae, 0, sizeof ae);
    ae.character = rig.arm, ae.frame_start = 1, ae.profile = &pe, ae.source_rig = -1;
    MrtReport re;
    int fe = rb ? mrt_apply(&se, &all, &ae, &re) : 0;
    CHECK(fe > 0 && re.face_kind == MRT_FACE_ARKIT && re.face_keys > 0, "o clipe no próprio Mocap Tlender: %d quadros, rosto %s, %d keys do rosto", fe,
          mrt_face_kind_name(re.face_kind), re.face_keys);
    bool ex = fe > 0 && mrt_export_rasset(&se, rig.arm, 1, fe, "tlender_test_mc10.rasset", err, sizeof err);
    size_t size = 0;
    uint8_t* data = NULL;
    if (ex) {
        FILE* fp = tl_fopen("tlender_test_mc10.rasset", "rb");
        if (fp) {
            fseek(fp, 0, SEEK_END);
            size = (size_t)ftell(fp);
            fseek(fp, 0, SEEK_SET);
            data = malloc(size);
            if (data && fread(data, 1, size, fp) != size) size = 0;
            fclose(fp);
        }
    }
    RAssetView v;
    memset(&v, 0, sizeof v);
    bool vok = data && size && rasset_view(data, size, &v, err, sizeof err);
    int jaw = -1, moving = 0, bone_tracks = 0;
    for (uint32_t i = 0; vok && i < v.morph_count; i++)
        if (strcmp(rasset_str(&v, v.morphs[i].name), "jawOpen") == 0) jaw = (int)i;
    for (uint32_t i = 0; vok && i < v.morph_track_count; i++) moving += v.morph_tracks[i].sample_count > 1;
    const RTrack* trk = vok && v.anim_count ? rasset_at(&v, v.anims[0].tracks) : NULL;
    for (uint32_t i = 0; trk && i < v.anims[0].track_count; i++) bone_tracks += trk[i].kind == RTRACK_BONE && trk[i].sample_count > 1;
    // jawOpen's weight in the file against the scene's at a frame
    double dj = -1.0;
    for (uint32_t i = 0; vok && jaw >= 0 && i < v.morph_track_count; i++) {
        if (v.morph_tracks[i].morph != (uint32_t)jaw || v.morph_tracks[i].sample_count < 30) continue;
        const float* w = rasset_at(&v, v.morph_tracks[i].samples);
        anim_evaluate_scene(&se, 21.0f);
        scene_update_world(&se);
        const Mesh* hm = &se.meshes[se.objects[rig.head].mesh];
        dj = fabs(w[20] - hm->sk->keys[shapekey_find(hm, "jawOpen")].value);
    }
    printf("  .rasset: %u morph targets, %d pesos animados, %d trilhas de ossos animadas, %u quadros, %zu bytes; jawOpen no arquivo - cena %.6f\n",
           v.morph_count, moving, bone_tracks, v.anim_count ? v.anims[0].frame_count : 0, size, dj);
    CHECK(vok && v.morph_count == 52 && jaw >= 0 && moving > 10 && bone_tracks > 40 && v.anim_count == 1 && v.anims[0].frame_count == (uint32_t)fe &&
              dj >= 0.0 && dj < 1e-5,
          "export .rasset: %u morph targets (blocos MRPH/MWGT), %d pesos animados, %d trilhas de ossos, %u quadros; jawOpen igual ao da cena (%.6f) %s",
          v.morph_count, moving, bone_tracks, v.anim_count ? v.anims[0].frame_count : 0, dj, err);
    free(data);
    remove("tlender_test_mc10.rasset");
    remove("tlender_test_mc10.tlmocap");
    scene_clear(&se);
    scene_clear(&s);
    if (got) mrt_clip_free(&again);
    mocap_take_free(&take);
    mocap_take_free(&back);
    free(face);
}

// The map's curves, MC6's one camera result as input, and an offset of the profile turning the character's arm.
static void test_mrt_pieces(const MrtBody* body) {
    printf("MC10: curvas do mapa, entrada do MC6 e offsets do perfil\n");
    float id[5], ease[5] = { 0.0f, 0.0f, 0.1f, 0.5f, 1.0f };
    mrt_curve_identity(id);
    CHECK(fabsf(mrt_curve_eval(id, 0.37f) - 0.37f) < 1e-6f && fabsf(mrt_curve_eval(ease, 0.5f) - 0.1f) < 1e-6f &&
              fabsf(mrt_curve_eval(ease, 0.625f) - 0.3f) < 1e-6f && mrt_curve_eval(ease, -1.0f) == 0.0f && fabsf(mrt_curve_eval(id, 1.2f) - 1.2f) < 1e-5f,
          "curva do mapa: identidade, suave no começo (0,5 -> %.2f), além de 1 continua", mrt_curve_eval(ease, 0.5f));
    // MC6: MocapMonoResult (joints, rot, contacts) as the clip
    int n = body->clip.frames;
    MocapMonoResult mr;
    memset(&mr, 0, sizeof mr);
    mr.frames = n;
    mr.joints = body->joints;
    mr.rot = body->clip.rot;
    mr.contact = body->clip.contact;
    MrtClip mono;
    mrt_clip_init(&mono, body->clip.fps, 0);
    bool ok = mrt_clip_set_mono(&mono, &mr, &body->clip.profile);
    double d = 0.0;
    for (int i = 0; ok && i < n; i++)
        for (int k = 0; k < 3; k++) d = fmax(d, fabs(mono.root[i * 3 + k] - body->clip.root[i * 3 + k]));
    CHECK(ok && mono.frames == n && mono.has_contact && d < 1e-6 && memcmp(mono.rot, body->clip.rot, sizeof(float) * (size_t)n * MBJ_COUNT * 4) == 0,
          "o resultado de uma câmera (MocapMonoResult.rot) vira o mesmo clipe (quadril %.6f m)", d);
    mrt_clip_free(&mono);
    // an offset of 20 degrees on the left upper arm (about the front axis) lifts the character's arm by that much
    static Scene s;
    float lift[2] = { 0, 0 };
    for (int pass = 0; pass < 2; pass++) {
        scene_init_empty(&s);
        s.fps = 30.0f;
        MrtTarget t = { "mixamo", 1, 1, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f };
        int dst = mrt_make_target(&s, &t, body);
        MrtProfile p;
        mrt_profile_for(&s, dst, &p);
        p.face = false;
        p.params.hands = RTH_FK; // the arm as the FK pass puts it
        if (pass) p.offset_deg[MBJ_L_UPPER_ARM][1] = -20.0f;
        MrtApplyArgs a;
        memset(&a, 0, sizeof a);
        a.character = dst, a.frame_start = 1, a.profile = &p, a.source_rig = -1;
        MrtReport rep;
        if (mrt_apply(&s, &body->clip, &a, &rep) > 0) {
            anim_evaluate_scene(&s, 1.0f);
            scene_update_world(&s);
            Armature* da = object_armature(&s, &s.objects[dst]);
            int ua = charmap_bone(da, da->charmap, CR_UPPER_ARM_L), fa = charmap_bone(da, da->charmap, CR_FOREARM_L);
            vec3 dir = v3_norm(v3_sub(bone_pose_head(&da->bones[fa]), bone_pose_head(&da->bones[ua])));
            lift[pass] = asinf(clampf(dir.z, -1.0f, 1.0f)) * 57.29578f;
        }
        scene_clear(&s);
    }
    printf("  offset de 20 graus no braço pelo perfil: o braço do personagem sobe %.1f graus\n", lift[1] - lift[0]);
    CHECK(fabsf(lift[1] - lift[0]) > 12.0f && fabsf(lift[1] - lift[0]) < 28.0f, "offset de 20 graus no braço esquerdo do perfil: o braço do personagem muda %.1f graus de altura",
          lift[1] - lift[0]);
}

static void test_mocap_retarget_all(void) {
    posemotion_set_enabled(true);
    MrtBody body;
    if (!mrt_test_body(&body, 6.0, 30.0, true)) {
        CHECK(false, "clipe do corpo pelo solver do MC5");
        return;
    }
    test_mrt_rig(&body);
    test_mrt_body(&body);
    test_mrt_pieces(&body);
    MrtFaceSrc fs;
    bool face = mrt_face_source(&fs);
    CHECK(face, "rosto da fonte rastreado e calibrado (%d quadros)", face ? fs.clip.frames : 0);
    if (face) {
        test_mrt_face(&fs);
        test_mrt_take_live_export(&body, &fs);
        mrt_clip_free(&fs.clip);
    }
    mrt_test_body_free(&body);
}
