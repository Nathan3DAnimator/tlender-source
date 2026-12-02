// Plan item I15 (`tlender_tests livecap`): live capture by the VMC protocol (livecap.h, livecap_scene.h). The OSC
// read and written back, Unity's axes turned into Tlender's, packets that are not OSC refused; the source skeleton
// built from a T pose sent the way the trackers send it, posed by a frame and compared with the sender's own forward
// kinematics; frames sent over the network on this machine and the delay measured from the send to the character
// posed; a 30 s take turned into ordinary keys on the source, the character and the face's shape keys.
// Included by test_core.c after test_history.c (uses the skeletons of test_am3_retarget.c).
#include "livecap.h"
#include "livecap_scene.h"

// A humanoid as a tracker sends it, in Unity's axes (Y up, facing +Z, the avatar's left at -X), meters.
typedef struct LcAvatar {
    float pos[LCB_COUNT][3];
    bool has[LCB_COUNT];
} LcAvatar;

static void lc_avatar(LcAvatar* av) {
    memset(av, 0, sizeof *av);
    static const struct { int b; float x, y, z; } k[] = {
        { LCB_HIPS, 0, 0.95f, 0 },           { LCB_SPINE, 0, 0.10f, 0 },          { LCB_CHEST, 0, 0.15f, 0 },
        { LCB_UPPER_CHEST, 0, 0.12f, 0 },    { LCB_NECK, 0, 0.13f, 0 },           { LCB_HEAD, 0, 0.10f, 0 },
        { LCB_JAW, 0, -0.02f, 0.05f },
        { LCB_LEFT_SHOULDER, -0.03f, 0.08f, 0 }, { LCB_LEFT_UPPER_ARM, -0.12f, 0, 0 }, { LCB_LEFT_LOWER_ARM, -0.27f, 0, 0 },
        { LCB_LEFT_HAND, -0.25f, 0, 0 },     { LCB_LEFT_MIDDLE_PROXIMAL, -0.08f, 0, 0 }, { LCB_LEFT_MIDDLE_INTERMEDIATE, -0.03f, 0, 0 },
        { LCB_LEFT_MIDDLE_DISTAL, -0.025f, 0, 0 },
        { LCB_RIGHT_SHOULDER, 0.03f, 0.08f, 0 }, { LCB_RIGHT_UPPER_ARM, 0.12f, 0, 0 }, { LCB_RIGHT_LOWER_ARM, 0.27f, 0, 0 },
        { LCB_RIGHT_HAND, 0.25f, 0, 0 },     { LCB_RIGHT_MIDDLE_PROXIMAL, 0.08f, 0, 0 }, { LCB_RIGHT_MIDDLE_INTERMEDIATE, 0.03f, 0, 0 },
        { LCB_RIGHT_MIDDLE_DISTAL, 0.025f, 0, 0 },
        { LCB_LEFT_UPPER_LEG, -0.09f, -0.05f, 0 }, { LCB_LEFT_LOWER_LEG, 0, -0.42f, 0 }, { LCB_LEFT_FOOT, 0, -0.40f, 0 },
        { LCB_LEFT_TOES, 0, -0.06f, 0.13f },
        { LCB_RIGHT_UPPER_LEG, 0.09f, -0.05f, 0 }, { LCB_RIGHT_LOWER_LEG, 0, -0.42f, 0 }, { LCB_RIGHT_FOOT, 0, -0.40f, 0 },
        { LCB_RIGHT_TOES, 0, -0.06f, 0.13f },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        av->pos[k[i].b][0] = k[i].x, av->pos[k[i].b][1] = k[i].y, av->pos[k[i].b][2] = k[i].z;
        av->has[k[i].b] = true;
    }
}

// The motion at time t, as Unity rotations (x y z w) per bone: the arms wave, the forearms bend, the spine twists,
// the head nods, the hips sway; the jaw opens and closes.
static void lc_motion(double t, float rot[LCB_COUNT][4], float* hips_dx, float* jaw) {
    for (int b = 0; b < LCB_COUNT; b++) rot[b][0] = rot[b][1] = rot[b][2] = 0.0f, rot[b][3] = 1.0f;
    float ph = (float)(2.0 * TL_PI * t * 0.5);
    struct { int b; float ax, ay, az, deg; } m[] = {
        { LCB_LEFT_UPPER_ARM, 0, 0, 1, 50.0f + 25.0f * sinf(ph) },  { LCB_RIGHT_UPPER_ARM, 0, 0, 1, -50.0f - 25.0f * sinf(ph + 1.0f) },
        { LCB_LEFT_LOWER_ARM, 0, 1, 0, 30.0f + 20.0f * sinf(ph * 2.0f) }, { LCB_RIGHT_LOWER_ARM, 0, 1, 0, -30.0f },
        { LCB_SPINE, 0, 1, 0, 15.0f * sinf(ph) },                     { LCB_HEAD, 1, 0, 0, 12.0f * sinf(ph * 1.5f) },
        { LCB_LEFT_UPPER_LEG, 1, 0, 0, -20.0f * sinf(ph) },           { LCB_RIGHT_UPPER_LEG, 1, 0, 0, 20.0f * sinf(ph) },
        { LCB_LEFT_LOWER_LEG, 1, 0, 0, 25.0f + 25.0f * sinf(ph) },    { LCB_RIGHT_LOWER_LEG, 1, 0, 0, 25.0f - 25.0f * sinf(ph) },
    };
    for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) {
        float h = m[i].deg * TL_PI / 360.0f, s = sinf(h);
        rot[m[i].b][0] = m[i].ax * s, rot[m[i].b][1] = m[i].ay * s, rot[m[i].b][2] = m[i].az * s, rot[m[i].b][3] = cosf(h);
    }
    *hips_dx = 0.05f * sinf(ph);
    *jaw = 0.5f + 0.5f * sinf(ph * 3.0f);
}

// One frame of the avatar as the trackers send it: a bundle with the time, the root, every bone and the jaw.
static void lc_bundle(OscWriter* w, const LcAvatar* av, double t) {
    float rot[LCB_COUNT][4], dx, jaw;
    lc_motion(t, rot, &dx, &jaw);
    osc_begin_bundle(w);
    osc_message(w, "/VMC/Ext/T", "f", t);
    osc_message(w, "/VMC/Ext/Root/Pos", "sfffffff", "root", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    for (int b = 0; b < LCB_COUNT; b++) {
        if (!av->has[b]) continue;
        float x = av->pos[b][0] + (b == LCB_HIPS ? dx : 0.0f);
        osc_message(w, "/VMC/Ext/Bone/Pos", "sfffffff", livecap_bone_name(b), (double)x, (double)av->pos[b][1], (double)av->pos[b][2],
                    (double)rot[b][0], (double)rot[b][1], (double)rot[b][2], (double)rot[b][3]);
    }
    osc_message(w, "/VMC/Ext/Blend/Val", "sf", "jawOpen", (double)jaw);
    osc_message(w, "/VMC/Ext/Blend/Val", "sf", "eyeBlinkLeft", 0.25);
    osc_message(w, "/VMC/Ext/Blend/Apply", "");
}

static void test_livecap_osc(void) {
    printf("I15: o protocolo VMC (OSC) e os eixos\n");
    static unsigned char buf[8192];
    OscWriter w = { buf, 0, sizeof buf, false };
    osc_message(&w, "/VMC/Ext/Blend/Val", "sf", "jawOpen", 0.75);
    LiveFrame f;
    livecap_frame_clear(&f);
    int got = livecap_parse_osc(buf, w.len, &f);
    int jaw = face_arkit_find("jawOpen");
    CHECK(got == 1 && jaw >= 0 && f.has_blend[jaw] && fabsf(f.blend[jaw] - 0.75f) < 1e-6f, "uma mensagem: jawOpen = %.2f", jaw >= 0 ? (double)f.blend[jaw] : -1.0);
    // a bundle with a bone: the point and the rotation in Tlender's axes
    float h = sqrtf(0.5f);
    osc_begin_bundle(&w);
    osc_message(&w, "/VMC/Ext/Bone/Pos", "sfffffff", "LeftUpperArm", 1.0, 2.0, 3.0, 0.0, (double)h, 0.0, (double)h);
    osc_message(&w, "/VMC/Ext/T", "f", 12.5);
    osc_message(&w, "/VMC/Ext/OK", "i", 1); // a message this does not use
    livecap_frame_clear(&f);
    got = livecap_parse_osc(buf, w.len, &f);
    vec3 p = f.bone_pos[LCB_LEFT_UPPER_ARM];
    CHECK(got == 2 && f.has_bone[LCB_LEFT_UPPER_ARM] && f.has_time && fabsf(f.sender_time - 12.5f) < 1e-6f, "pacote com 3 mensagens: 2 lidas, a terceira não é usada");
    CHECK(fabsf(p.x + 1) < 1e-6f && fabsf(p.y + 3) < 1e-6f && fabsf(p.z - 2) < 1e-6f, "ponto (1, 2, 3) do Unity = (%.0f, %.0f, %.0f) no Tlender", (double)p.x, (double)p.y, (double)p.z);
    // a quarter turn about Unity's up axis takes the avatar's front to its right: in Tlender, -Y to -X
    vec3 r = mat4_mul_dir(mat4_from_quat(f.bone_rot[LCB_LEFT_UPPER_ARM]), v3(0, -1, 0));
    CHECK(fabsf(r.x + 1) < 1e-5f && fabsf(r.y) < 1e-5f && fabsf(r.z) < 1e-5f, "1/4 de volta em torno do Y do Unity: a frente (-Y) vai para (%.2f, %.2f, %.2f), a direita do avatar", (double)r.x,
          (double)r.y, (double)r.z);
    // what is not OSC is refused, and a cut packet does not crash
    unsigned char junk[64];
    for (int i = 0; i < 64; i++) junk[i] = (unsigned char)(i * 37 + 11);
    livecap_frame_clear(&f);
    int bad = livecap_parse_osc(junk, 64, &f);
    int cut = 0;
    for (int n = 0; n < w.len; n += 4) {
        LiveFrame g;
        livecap_frame_clear(&g);
        if (livecap_parse_osc(buf, n, &g) < 0) cut++;
    }
    CHECK(bad < 0 && f.messages == 0 && cut > 0, "bytes que não são OSC: recusados; o pacote cortado em %d pontos: %d recusados, nenhum travou", w.len / 4, cut);
}

// The sender's own forward kinematics in Tlender's axes: where each bone's head is.
static void lc_fk(const LiveFrame* f, vec3* head) {
    float g[LCB_COUNT][4];
    bool done[LCB_COUNT] = { false };
    for (int pass = 0; pass < LCB_COUNT; pass++)
        for (int b = 0; b < LCB_COUNT; b++) {
            if (!f->has_bone[b] || done[b]) continue;
            int p = livecap_bone_parent(b);
            while (p >= 0 && !f->has_bone[p]) p = livecap_bone_parent(p);
            if (p >= 0 && !done[p]) continue;
            if (p < 0) {
                head[b] = f->bone_pos[b];
                memcpy(g[b], f->bone_rot[b], sizeof g[b]);
            } else {
                head[b] = v3_add(head[p], mat4_mul_dir(mat4_from_quat(g[p]), f->bone_pos[b]));
                quat_mul(g[p], f->bone_rot[b], g[b]);
            }
            done[b] = true;
        }
}

static void test_livecap_source(void) {
    printf("I15: o esqueleto de origem\n");
    static Scene s;
    scene_init_empty(&s);
    static unsigned char buf[16384];
    OscWriter w = { buf, 0, sizeof buf, false };
    LcAvatar av;
    lc_avatar(&av);
    // the T pose: no rotation
    osc_begin_bundle(&w);
    for (int b = 0; b < LCB_COUNT; b++)
        if (av.has[b]) osc_message(&w, "/VMC/Ext/Bone/Pos", "sfffffff", livecap_bone_name(b), (double)av.pos[b][0], (double)av.pos[b][1], (double)av.pos[b][2], 0.0, 0.0, 0.0, 1.0);
    LiveFrame f;
    livecap_frame_clear(&f);
    livecap_parse_osc(buf, w.len, &f);
    LiveRig lr;
    int o = livecap_source_build(&s, &f, "Captura", &lr);
    Armature* a = o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
    const CharMap* m = a ? a->charmap : NULL;
    int roles = 0;
    for (int r = CR_NONE + 1; m && r < CR_COUNT; r++) roles += charmap_bone(a, m, r) >= 0;
    CHECK(a && a->bone_count == 29 && m && roles >= 25, "29 ossos, %d papéis da definição de personagem", roles);
    CHECK(m && m->rest_pose == CRP_T, "a pose de descanso é reconhecida como T (%s)", m ? charpose_name(m->rest_pose) : "-");
    int lh = a ? charmap_bone(a, m, CR_HAND_L) : -1;
    CHECK(lh >= 0 && a->bones[lh].head.x > 0.5f, "a mão esquerda do avatar fica no +X do Tlender (x = %.2f)", lh >= 0 ? (double)a->bones[lh].head.x : 0.0);
    LiveRig again;
    CHECK(o >= 0 && livecap_source_find(&s, o, &again) && again.bone[LCB_LEFT_HAND] == lr.bone[LCB_LEFT_HAND] && !livecap_source_find(&s, -1, &again),
          "o esqueleto é achado de novo pelos nomes dos ossos");
    // a frame of motion: every bone's head where the sender's own kinematics put it
    float worst = 0.0f;
    for (int k = 0; k < 5 && a; k++) {
        double t = 0.37 * k;
        lc_bundle(&w, &av, t);
        livecap_parse_osc(buf, w.len, &f);
        livecap_source_pose(&s, &lr, &f);
        vec3 head[LCB_COUNT];
        lc_fk(&f, head);
        for (int b = 0; b < LCB_COUNT; b++) {
            if (lr.bone[b] < 0) continue;
            vec3 got = bone_pose_head(&a->bones[lr.bone[b]]);
            worst = fmaxf(worst, v3_len(v3_sub(got, head[b])));
        }
    }
    CHECK(a && worst < 1e-4f, "5 quadros de movimento: cada junta a no máximo %.4f mm de onde o remetente a põe", (double)worst * 1000.0);
    scene_clear(&s);
}

static int lc_cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static void test_livecap_network(void) {
    printf("I15: pela rede desta máquina, com o atraso medido\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 30.0f;
    static unsigned char buf[16384];
    OscWriter w = { buf, 0, sizeof buf, false };
    LcAvatar av;
    lc_avatar(&av);
    char err[96];
    LiveReceiver* rx = NULL;
    int port = 0;
    for (int p = 39640; p < 39660 && !rx; p++) rx = livecap_open(p, err, sizeof err), port = p;
    CHECK(rx != NULL, "o receptor abre uma porta UDP (%d)", port);
    if (!rx) {
        scene_clear(&s);
        return;
    }
    int dst = am11_scene_skel(&s, &AM_CONVS[2], v3(2, 0, 0), 1.1f, 0.9f, 1.0f, 1.1f, 0.3f);
    // the first frame builds the source skeleton
    lc_bundle(&w, &av, 0.0);
    LiveFrame f;
    livecap_frame_clear(&f);
    livecap_send_local(port, buf, w.len);
    double t0 = tl_time_seconds();
    while (!f.has_bone[LCB_HIPS] && tl_time_seconds() - t0 < 2.0) livecap_poll(rx, &f, NULL);
    LiveRig lr;
    int src = livecap_source_build(&s, &f, "Captura", &lr);
    Retarget* rt = retarget_new();
    RetargetParams rp;
    retarget_params_default(&rp);
    bool bound = src >= 0 && dst >= 0 && rt && retarget_bake_bind(&s, src, dst, &rp, rt);
    CHECK(bound, "o esqueleto de origem e o personagem ligados pelo retarget");
    // 300 frames: each sent, received, the source posed, the character retargeted; the delay from before the send to
    // the character posed
    enum { N = 300 };
    static double lat[N];
    int arrived = 0;
    Armature* sa = src >= 0 ? object_armature(&s, &s.objects[src]) : NULL;
    Armature* da = dst >= 0 ? object_armature(&s, &s.objects[dst]) : NULL;
    for (int i = 0; i < N && bound; i++) {
        double t = (double)i / 60.0;
        lc_bundle(&w, &av, t);
        double sent = tl_time_seconds();
        livecap_send_local(port, buf, w.len);
        LiveFrame g = f;
        g.has_time = false;
        while (tl_time_seconds() - sent < 0.5) {
            livecap_poll(rx, &g, NULL);
            if (g.has_time && fabsf(g.sender_time - (float)t) < 1e-6f) break;
        }
        if (!(g.has_time && fabsf(g.sender_time - (float)t) < 1e-6f)) continue;
        f = g;
        livecap_source_pose(&s, &lr, &f);
        RetargetResult res;
        retarget_pose(rt, sa, sa->charmap, da, da->charmap, i ? 1.0f / 60.0f : 0.0f, &res);
        lat[arrived++] = (tl_time_seconds() - sent) * 1000.0;
    }
    double sum = 0.0, worst = 0.0;
    for (int i = 0; i < arrived; i++) sum += lat[i], worst = fmax(worst, lat[i]);
    qsort(lat, (size_t)arrived, sizeof lat[0], lc_cmp_double);
    double median = arrived ? lat[arrived / 2] : 0.0;
    printf("   atraso do envio ao personagem posado (rede local desta máquina, %d quadros): médio %.3f ms, mediano %.3f ms, pior %.3f ms\n", arrived,
           arrived ? sum / arrived : 0.0, median, worst);
    CHECK(arrived == N, "%d de %d quadros chegaram", arrived, N);
    CHECK(arrived && median < 8.0, "atraso mediano %.3f ms, abaixo de meio quadro de 60 qps (8 ms)", median);
    retarget_free(rt);
    livecap_close(rx);
    scene_clear(&s);
}

static void test_livecap_take(void) {
    printf("I15: um take de 30 s vira keys comuns\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    s.frame_start = 1, s.frame_end = 250;
    static unsigned char buf[16384];
    OscWriter w = { buf, 0, sizeof buf, false };
    LcAvatar av;
    lc_avatar(&av);
    LiveFrame f;
    livecap_frame_clear(&f);
    lc_bundle(&w, &av, 0.0);
    livecap_parse_osc(buf, w.len, &f);
    LiveRig lr;
    int src = livecap_source_build(&s, &f, "Captura", &lr);
    int dst = am11_scene_skel(&s, &AM_CONVS[2], v3(2, 0, 0), 1.1f, 0.9f, 1.0f, 1.1f, 0.3f);
    int face = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(0, 0, 1.7f));
    Mesh* fm = face >= 0 ? &s.meshes[s.objects[face].mesh] : NULL;
    if (fm) {
        shapekey_add(fm, "Basis", false);
        shapekey_add(fm, "jawOpen", false);
        shapekey_add(fm, "eyeBlinkLeft", false);
    }
    CHECK(livecap_face_count(&s, face) == 2, "o rosto tem 2 dos 52 nomes do ARKit");
    // 30 s at the trackers' 60 frames per second, with a jitter of a few milliseconds on the arrival times
    LiveTake take;
    memset(&take, 0, sizeof take);
    for (int i = 0; i <= 1800; i++) {
        double t = (double)i / 60.0;
        lc_bundle(&w, &av, t);
        livecap_parse_osc(buf, w.len, &f);
        double jitter = (i % 7 == 3 && i < 1800) ? 0.004 : 0.0;
        livetake_add(&take, 100.0 + t + jitter, &f);
    }
    int layer = anim_layer_add(&s, "Captura", LAYER_OVERRIDE);
    LiveBakeReport rep;
    double t0 = tl_time_seconds();
    int frames = livecap_take_bake(&s, &take, &lr, dst, face, 1, layer, &rep);
    double secs = tl_time_seconds() - t0;
    printf("   take de %.1f s: %d quadros, %d keys na origem, %d keys no rosto, %d ossos do personagem com keys, assado em %.2f s\n", livetake_seconds(&take),
           frames, rep.source_keys, rep.shape_keys, rep.rt.bones_keyed, secs);
    CHECK(frames == 721 && s.frame_end >= 721, "30 s a 24 qps: %d quadros (721), a cena vai até %d", frames, s.frame_end);
    const Action* sact = anim_object_action(&s, src, layer, false);
    const Action* dact = anim_object_action(&s, dst, layer, false);
    const Action* fact = anim_object_action(&s, face, layer, false);
    int scurves = sact ? sact->curve_count : 0, sbad = 0;
    for (int c = 0; c < scurves; c++) sbad += sact->curves[c].count != 721;
    int dcurves = dact ? dact->curve_count : 0, dbad = 0;
    for (int c = 0; c < dcurves; c++) dbad += dact->curves[c].count != 721;
    CHECK(scurves > 0 && sbad == 0 && dcurves > 0 && dbad == 0 && rep.rt.frames == 721 && rep.rt.bones_keyed >= 15,
          "keys comuns: a origem com %d curvas e o personagem com %d curvas, 721 keys em cada", scurves, dcurves);
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path("jawOpen", path, sizeof path);
    const FCurve* jc = fact ? action_find_curve_c(fact, "", CH_PROP, path) : NULL;
    float worst = 0.0f;
    for (int fr = 1; jc && fr <= 721; fr += 7) {
        float rot[LCB_COUNT][4], dx, jaw;
        lc_motion((double)(fr - 1) / 24.0, rot, &dx, &jaw);
        worst = fmaxf(worst, fabsf(fcurve_eval(jc, (float)fr) - jaw));
    }
    CHECK(jc && jc->count == 721 && worst < 0.02f, "jawOpen com 721 keys; contra o valor enviado, o pior erro é %.4f", (double)worst);
    // the character moves with the take: its left hand goes up and down with the wave
    Armature* da = object_armature(&s, &s.objects[dst]);
    int hand = charmap_bone(da, da->charmap, CR_HAND_L);
    float zmin = 1e9f, zmax = -1e9f;
    for (int fr = 1; hand >= 0 && fr <= 49; fr += 2) {
        anim_evaluate_scene(&s, (float)fr);
        scene_update_world(&s);
        float z = bone_pose_head(&da->bones[hand]).z;
        zmin = fminf(zmin, z), zmax = fmaxf(zmax, z);
    }
    CHECK(hand >= 0 && zmax - zmin > 0.1f, "a mão esquerda do personagem sobe e desce %.2f m no primeiro ciclo do aceno", (double)(zmax - zmin));
    livetake_free(&take);
    scene_clear(&s);
}

static void test_livecap_all(void) {
    test_livecap_osc();
    test_livecap_source();
    test_livecap_network();
    test_livecap_take();
}
