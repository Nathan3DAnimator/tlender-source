// The phone as a virtual camera (`tlender_tests vcam`; vcam.h, vcam_scene.h, mocap_link.h): the rotation relative to
// the moment it connected or recentered (the heading through the scene's Z, the tilt about the camera's own axes, the
// sensitivity, the absolute horizon), the screen's frame in each orientation, the smoothing, the sticks and the zoom;
// the camera handed over by the Ctrl+B cuts without a jump, the camera under a parent placed through the world, the
// take that keys each frame of the play (lens included, from the camera's first frame), the cancel that puts the
// actions and the cameras back; and the link over 127.0.0.1 (the input there, the PC's answer back). Included by
// test_core.c.
#include "anim.h"
#include "animprop.h"
#include "mocap_link.h"
#include "shots.h"
#include "vcam.h"
#include "vcam_scene.h"

#define VC_DEG (TL_PI / 180.0f)

static void vc_qe(float rx, float ry, float rz, float q[4]) { // Euler XYZ in degrees
    quat_from_mat4(mat4_euler_xyz(v3(rx * VC_DEG, ry * VC_DEG, rz * VC_DEG)), q);
}
static void vc_yaw(const float q[4], float deg, float out[4]) { // a turn about the world's Z (the phone turned around)
    float z[4];
    vcam_quat_rz(deg * VC_DEG, z);
    quat_mul(z, q, out);
}
static float vc_elev(const float q[4]) { // degrees above the horizon of where it looks
    vec3 f = vcam_rotate(q, v3(0, 0, -1));
    return asinf(clampf(f.z, -1.0f, 1.0f)) / VC_DEG;
}
static float vc_head(const float q[4]) { return vcam_heading(q) / VC_DEG; }
static float vc_wrap(float d) {
    while (d > 180.0f) d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return d;
}
static float vc_roll(const float q[4]) { // the camera's top below the vertical plane through where it looks (degrees)
    vec3 f = vcam_rotate(q, v3(0, 0, -1)), u = vcam_rotate(q, v3(0, 1, 0));
    vec3 side = v3_norm(v3_cross(f, v3(0, 0, 1)));
    return asinf(clampf(v3_dot(u, side), -1.0f, 1.0f)) / VC_DEG;
}
static bool vc_near3(vec3 a, vec3 b, float eps) { return v3_len(v3_sub(a, b)) < eps; }

static void test_vcam_math(void) {
    printf("Câmera virtual: a rotação relativa, recentralizar, sensibilidade, horizonte, tela, suavização, controles\n");
    // the screen's frame: turned 90 degrees (top to the left) the screen's right is the device's -Y, its top +X
    float id[4] = { 1, 0, 0, 0 }, s90[4], s270[4], s180[4];
    vcam_screen_quat(id, 90, s90);
    vcam_screen_quat(id, 270, s270);
    vcam_screen_quat(id, 180, s180);
    CHECK(vc_near3(vcam_rotate(s90, v3(1, 0, 0)), v3(0, -1, 0), 1e-5f) && vc_near3(vcam_rotate(s90, v3(0, 1, 0)), v3(1, 0, 0), 1e-5f) &&
              vc_near3(vcam_rotate(s270, v3(1, 0, 0)), v3(0, 1, 0), 1e-5f) && vc_near3(vcam_rotate(s180, v3(1, 0, 0)), v3(-1, 0, 0), 1e-5f) &&
              vc_near3(vcam_rotate(s90, v3(0, 0, 1)), v3(0, 0, 1), 1e-5f),
          "a tela de lado: o eixo X da tela é o -Y do aparelho (90°), +Y (270°), -X (180°); o Z não muda");

    VcamSettings set;
    vcam_settings_default(&set);
    set.smoothing = 0.0f;
    Vcam v;
    vcam_init(&v, &set);
    float cam[4], phone[4], t[4];
    vc_qe(70, 0, -40, cam);   // the camera 20 degrees down, heading 50 degrees (seen from above)
    vc_qe(90, 0, 100, phone); // the phone upright, heading 190 degrees
    vcam_attach(&v, v3(1, 2, 3), cam, 50.0f, phone);
    vcam_target_rotation(&v, phone, t);
    CHECK(vcam_angle(t, cam) < 1e-3f, "ao conectar a câmera fica onde está (diferença %.4f°)", vcam_angle(t, cam) / VC_DEG);

    float p2[4];
    vc_yaw(phone, 30.0f, p2);
    vcam_target_rotation(&v, p2, t);
    float dh = vc_wrap(vc_head(t) - vc_head(cam));
    CHECK(fabsf(dh - 30.0f) < 0.05f && fabsf(vc_elev(t) - vc_elev(cam)) < 0.05f && fabsf(vc_roll(t)) < 0.05f,
          "o celular gira 30° em volta da gravidade: a câmera gira 30° em volta do Z da cena, sem inclinar (%.2f°, altura %.2f° -> %.2f°, "
          "rolagem %.2f°)", dh, vc_elev(cam), vc_elev(t), vc_roll(t));

    float rx[4], p3[4];
    vc_qe(15, 0, 0, rx);
    quat_mul(phone, rx, p3); // tilted up about its own right axis
    vcam_target_rotation(&v, p3, t);
    CHECK(fabsf(vc_elev(t) - (vc_elev(cam) + 15.0f)) < 0.05f && fabsf(vc_wrap(vc_head(t) - vc_head(cam))) < 0.05f && fabsf(vc_roll(t)) < 0.05f,
          "o celular inclina 15° para cima: a câmera levanta 15° no eixo dela, mesmo com outra direção que a do celular "
          "(altura %.2f° -> %.2f°)", vc_elev(cam), vc_elev(t));

    v.set.sensitivity = 0.5f;
    vcam_target_rotation(&v, p2, t);
    dh = vc_wrap(vc_head(t) - vc_head(cam));
    CHECK(fabsf(dh - 15.0f) < 0.05f, "sensibilidade 0,5: 30° do celular dão 15° (%.2f°)", dh);
    v.set.sensitivity = 1.0f;

    // recenter: where it is now becomes the reference
    vec3 pos;
    float rot[4], lens;
    VcamInput in;
    memset(&in, 0, sizeof in);
    memcpy(in.q, p2, sizeof in.q);
    in.q_valid = true;
    vcam_step(&v, &in, 0.016f, &pos, rot, &lens);
    vcam_attach(&v, pos, rot, lens, p2);
    vcam_target_rotation(&v, p2, t);
    float p4[4];
    vc_yaw(p2, 10.0f, p4);
    float t4[4];
    vcam_target_rotation(&v, p4, t4);
    CHECK(vcam_angle(t, rot) < 1e-3f && fabsf(vc_wrap(vc_head(t4) - vc_head(cam)) - 40.0f) < 0.05f,
          "recentralizar: nada pula, e mais 10° somam a partir dali (%.2f° do começo)", vc_wrap(vc_head(t4) - vc_head(cam)));

    // the phone's first messages without the sensor: the reference comes with the first orientation, no jump
    Vcam ns;
    vcam_init(&ns, &set);
    vcam_attach(&ns, v3(0, 0, 0), cam, 50.0f, NULL);
    VcamInput none;
    memset(&none, 0, sizeof none);
    vcam_step(&ns, &none, 0.016f, NULL, rot, NULL);
    float r_none[4];
    memcpy(r_none, rot, sizeof r_none);
    memcpy(none.q, phone, sizeof none.q);
    none.q_valid = true;
    vcam_step(&ns, &none, 0.016f, NULL, rot, NULL);
    float jump_ns = vcam_angle(rot, cam) / VC_DEG;
    memcpy(none.q, p2, sizeof none.q);
    vcam_step(&ns, &none, 0.016f, NULL, rot, NULL);
    float turn_ns = vc_wrap(vc_head(rot) - vc_head(cam));
    CHECK(vcam_angle(r_none, cam) < 1e-3f && jump_ns < 0.01f && fabsf(turn_ns - 30.0f) < 0.05f,
          "o sensor chega depois de conectar: a câmera não pula (%.3f°) e gira 30° com o celular (%.2f°)", jump_ns, turn_ns);

    // the absolute horizon: the phone upright makes the camera level, its heading the camera's
    Vcam a;
    VcamSettings sa = set;
    sa.absolute_tilt = true;
    vcam_init(&a, &sa);
    vcam_attach(&a, v3(0, 0, 0), cam, 50.0f, phone);
    vcam_target_rotation(&a, phone, t);
    CHECK(fabsf(vc_elev(t)) < 0.05f && fabsf(vc_wrap(vc_head(t) - vc_head(cam))) < 0.05f && fabsf(vc_roll(t)) < 0.05f,
          "horizonte absoluto: a inclinação é a do celular (altura %.2f°), a direção a da câmera", vc_elev(t));

    // the smoothing: 1 - e^(-dt/tau) of the way each step, there after a while
    VcamSettings ss = set;
    ss.smoothing = 0.1f;
    Vcam f;
    vcam_init(&f, &ss);
    vcam_attach(&f, v3(0, 0, 0), cam, 50.0f, phone);
    memcpy(in.q, p2, sizeof in.q);
    vcam_step(&f, &in, 0.1f, NULL, rot, NULL);
    vcam_target_rotation(&f, p2, t);
    float left = vcam_angle(rot, t) / VC_DEG, want = 30.0f * expf(-1.0f);
    for (int i = 0; i < 20; i++) vcam_step(&f, &in, 0.1f, NULL, rot, NULL);
    float after = vcam_angle(rot, t) / VC_DEG;
    CHECK(fabsf(left - want) < 0.15f && after < 0.01f && fabsf(vcam_smooth_alpha(0.1f, 0.0f) - 1.0f) < 1e-6f,
          "suavização 0,1 s: depois de 0,1 s faltam %.2f° (esperado %.2f°), depois de 2 s %.4f°; sem suavização vai direto", left, want, after);

    // the sticks: along the ground where it heads (north here), up along Z, the turn clockwise
    Vcam m;
    vcam_init(&m, &set);
    float north[4];
    vc_qe(80, 0, 0, north); // looking +Y, 10 degrees down
    vcam_attach(&m, v3(0, 0, 1), north, 50.0f, NULL);
    VcamInput st;
    memset(&st, 0, sizeof st);
    st.move[1] = 1.0f;
    for (int i = 0; i < 5; i++) vcam_step(&m, &st, 0.2f, &pos, rot, NULL);
    vec3 p_fwd = pos;
    st.move[1] = 0.0f;
    st.move[0] = 1.0f;
    for (int i = 0; i < 5; i++) vcam_step(&m, &st, 0.2f, &pos, rot, NULL);
    vec3 p_right = pos;
    st.move[0] = 0.0f;
    st.lift = -1.0f;
    for (int i = 0; i < 5; i++) vcam_step(&m, &st, 0.2f, &pos, rot, NULL);
    vec3 p_down = pos;
    st.lift = 0.0f;
    st.turn = 1.0f;
    for (int i = 0; i < 5; i++) vcam_step(&m, &st, 0.2f, &pos, rot, NULL);
    float turned = vc_wrap(vc_head(rot) - vc_head(north));
    CHECK(vc_near3(p_fwd, v3(0, 2, 1), 1e-3f) && vc_near3(p_right, v3(2, 2, 1), 1e-3f) && vc_near3(p_down, v3(2, 2, 0), 1e-3f) &&
              fabsf(turned + 57.2958f) < 0.05f,
          "controles: andar 1 s a 2 m/s vai 2 m para a frente pelo chão (%.2f %.2f %.2f), para a direita, descer 1 m, girar 1 rad para a "
          "direita (%.2f°)", p_fwd.x, p_fwd.y, p_fwd.z, turned);
    st.turn = 0.0f;
    st.lens_mm = 85.0f;
    vcam_step(&m, &st, 0.016f, NULL, NULL, &lens);
    CHECK(fabsf(lens - 85.0f) < 1e-3f, "o zoom pede 85 mm (%.2f)", lens);
    float sl = vcam_slider_from_lens(35.0f, 12.0f, 300.0f);
    CHECK(fabsf(vcam_lens_from_slider(sl, 12.0f, 300.0f) - 35.0f) < 1e-3f && fabsf(vcam_lens_from_slider(0.0f, 12.0f, 300.0f) - 12.0f) < 1e-4f &&
              fabsf(vcam_lens_from_slider(1.0f, 12.0f, 300.0f) - 300.0f) < 1e-2f,
          "a barra do zoom vai de 12 a 300 mm e volta (35 mm na posição %.3f)", sl);

    // the buttons' counters: what was pressed before the PC listened does not count, a lost message never loses a press
    VcamInput b;
    memset(&b, 0, sizeof b);
    b.recenter = 5;
    b.record = 2;
    int rc, rk;
    vcam_take_presses(&m, &b, &rc, &rk);
    int rc0 = rc, rk0 = rk;
    b.recenter = 7;
    b.record = 3;
    vcam_take_presses(&m, &b, &rc, &rk);
    CHECK(rc0 == 0 && rk0 == 0 && rc == 2 && rk == 1, "botões: os toques antes de conectar não contam, dois Recentralizar seguidos "
          "contam dois (%d, %d)", rc, rk);

    // the frames a take keys
    VcamRecord r;
    vcam_record_begin(&r, 1);
    int k1 = vcam_record_frame(&r, 1, true), k1b = vcam_record_frame(&r, 1, true), k2 = vcam_record_frame(&r, 2, true);
    int k5 = vcam_record_frame(&r, 5, true), kw = vcam_record_frame(&r, 1, true);
    VcamRecord r2;
    vcam_record_begin(&r2, 10);
    int ks = vcam_record_frame(&r2, 10, false);
    CHECK(k1 == VCAM_REC_KEY && k1b == VCAM_REC_SKIP && k2 == VCAM_REC_KEY && k5 == VCAM_REC_KEY && kw == VCAM_REC_END && !r.on &&
              r.keyed == 3 && ks == VCAM_REC_END,
          "gravar: cada quadro uma vez, os pulados de um play lento também, a volta ao começo e o play parado encerram (%d quadros)", r.keyed);
}

static int vc_find(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static void vc_world_rot(const Object* o, float q[4]) {
    mat4 r;
    mat4_decompose(object_matrix(o), NULL, &r, NULL);
    quat_from_mat4(r, q);
}

static int vc_keys(Scene* s, int o, int layer) {
    const Action* a = anim_object_action(s, o, layer, false);
    const FCurve* c = a ? action_find_curve_c(a, "", CH_ROT_Z, NULL) : NULL;
    return c ? c->count : 0;
}

// The play at frame f: the keys put the cameras where they are (as app_set_frame), then the phone moves the one filming
static int vc_play_frame(Scene* s, VcamSession* vs, VcamInput* in, int f, const float base[4], float yaw, float lens) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    vc_yaw(base, yaw, in->q);
    in->lens_mm = lens;
    in->seq++;
    int ci = vcam_session_apply(vs, s, in, 1.0f / 24.0f);
    scene_update_world(s);
    return ci;
}

static void test_vcam_scene(void) {
    printf("Câmera virtual na cena: os cortes do Ctrl+B passam o celular de câmera, pai, gravar keys, cancelar\n");
    static Scene s;
    scene_init_default(&s);
    int cam_a = vc_find(&s, "Camera");
    int cam_b = scene_add_camera(&s, v3(6, -2, 3), v3(1.2f, 0, 1.0f));
    scene_rename_object(&s, cam_b, "CamB");
    s.frame_start = 1;
    s.frame_end = 20;
    s.markers = calloc(4, sizeof *s.markers);
    s.marker_cap = 4;
    marker_camera_bind(&s, 1, cam_a);
    marker_camera_bind(&s, 10, cam_b);
    scene_update_world(&s);
    CHECK(cam_a >= 0 && cam_b >= 0, "duas câmeras");
    if (cam_a < 0 || cam_b < 0) return;
    float a0[4], b0[4];
    vc_world_rot(&s.objects[cam_a], a0);
    vc_world_rot(&s.objects[cam_b], b0);
    vec3 a0_loc = s.objects[cam_a].loc, a0_rot = s.objects[cam_a].rot, b0_loc = s.objects[cam_b].loc;

    VcamSettings set;
    vcam_settings_default(&set);
    set.smoothing = 0.0f;
    VcamSession vs;
    vcam_session_init(&vs, &set);
    VcamInput in;
    memset(&in, 0, sizeof in);
    in.q_valid = true;
    float base[4];
    vc_qe(90, 0, 15, base);
    // frame 1: the cut films through A; the phone turns 20 degrees
    int c1 = vc_play_frame(&s, &vs, &in, 1, base, 0.0f, 0.0f);
    float q[4];
    vc_world_rot(&s.objects[cam_a], q);
    float jump_a = vcam_angle(q, a0) / VC_DEG;
    int c1b = vc_play_frame(&s, &vs, &in, 1, base, 20.0f, 0.0f);
    vc_world_rot(&s.objects[cam_a], q);
    float turn_a = vc_wrap(vc_head(q) - vc_head(a0));
    uint32_t serial_a = vs.camera_serial;
    // frame 10: the cut to B: B taken from where it is (the phone still at 20 degrees), then 15 more
    int c10 = vc_play_frame(&s, &vs, &in, 10, base, 20.0f, 0.0f);
    float qb[4];
    vc_world_rot(&s.objects[cam_b], qb);
    float jump_b = vcam_angle(qb, b0) / VC_DEG;
    vc_play_frame(&s, &vs, &in, 10, base, 35.0f, 0.0f);
    vc_world_rot(&s.objects[cam_b], qb);
    float turn_b = vc_wrap(vc_head(qb) - vc_head(b0));
    vc_world_rot(&s.objects[cam_a], q);
    float a_kept = vc_wrap(vc_head(q) - vc_head(a0));
    CHECK(c1 == cam_a && c1b == cam_a && jump_a < 0.01f && fabsf(turn_a - 20.0f) < 0.05f,
          "quadro 1 (corte da Camera): o celular pega a câmera sem pulo (%.3f°) e gira 20° (%.2f°)", jump_a, turn_a);
    CHECK(c10 == cam_b && vs.camera_serial == serial_a + 1 && jump_b < 0.01f && fabsf(turn_b - 15.0f) < 0.05f && fabsf(a_kept - 20.0f) < 0.05f,
          "quadro 10 (corte da CamB): o controle passa para a CamB sem pulo (%.3f°), mais 15° giram só ela (%.2f°), a Camera fica (%.2f°)",
          jump_b, turn_b, a_kept);
    // Esc: both back as they were
    vcam_session_cancel(&vs, &s);
    scene_update_world(&s);
    CHECK(vc_near3(s.objects[cam_a].loc, a0_loc, 1e-5f) && vc_near3(s.objects[cam_a].rot, a0_rot, 1e-5f) &&
              vc_near3(s.objects[cam_b].loc, b0_loc, 1e-5f) && !vs.active && vcam_session_apply(&vs, &s, &in, 0.02f) < 0,
          "cancelar (Esc): as duas câmeras voltam como estavam e o controle pausa");

    // a camera under a rotated, scaled parent: placed through the world, its own scale kept
    int e = scene_add_empty(&s, v3(5, 0, 0));
    s.objects[e].rot = v3(0, 0, 45 * VC_DEG);
    s.objects[e].scale = v3(2, 2, 2);
    int cam_c = scene_add_camera(&s, v3(1, 1, 1), v3(1.4f, 0, 0.3f));
    scene_update_world(&s);
    scene_set_parent(&s, cam_c, e, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    scene_update_world(&s);
    vec3 c_pos = object_world_pos(&s.objects[cam_c]), c_scale = s.objects[cam_c].scale;
    float c0[4];
    vc_world_rot(&s.objects[cam_c], c0);
    VcamSession vp;
    vcam_session_init(&vp, &set);
    vp.target = cam_c;
    vc_play_frame(&s, &vp, &in, 1, base, 0.0f, 0.0f);
    vc_play_frame(&s, &vp, &in, 1, base, 30.0f, 0.0f);
    float cq[4];
    vc_world_rot(&s.objects[cam_c], cq);
    float want_c[4];
    vcam_target_rotation(&vp.rig, in.q, want_c);
    CHECK(vcam_angle(cq, want_c) / VC_DEG < 0.01f && vc_near3(object_world_pos(&s.objects[cam_c]), c_pos, 1e-4f) &&
              vc_near3(s.objects[cam_c].scale, c_scale, 1e-6f) && fabsf(vc_wrap(vc_head(cq) - vc_head(c0)) - 30.0f) < 0.05f,
          "câmera com pai girado e escalado: posta pelo mundo (%.3f° do pedido), no mesmo lugar, a escala dela mantida",
          vcam_angle(cq, want_c) / VC_DEG);
    vcam_session_cancel(&vp, &s);

    // a take cancelled: the cameras had no actions, they have none again
    VcamSession vr;
    vcam_session_init(&vr, &set);
    vcam_session_record_begin(&vr, &s);
    for (int f = 1; f <= 12; f++) {
        vc_play_frame(&s, &vr, &in, f, base, (float)f, 0.0f);
        vcam_session_record_tick(&vr, &s, true);
    }
    int keyed_a = vc_keys(&s, cam_a, 0), keyed_b = vc_keys(&s, cam_b, 0);
    vcam_session_cancel(&vr, &s);
    scene_update_world(&s);
    CHECK(keyed_a == 9 && keyed_b == 3 && s.objects[cam_a].layer_action[0] < 0 && s.objects[cam_b].layer_action[0] < 0 &&
              vc_near3(s.objects[cam_a].loc, a0_loc, 1e-5f) && vc_near3(s.objects[cam_a].rot, a0_rot, 1e-5f),
          "Esc no meio da gravação: as keys da tomada (%d na Camera, %d na CamB) somem com as ações novas e as câmeras voltam", keyed_a, keyed_b);

    // the take kept: frames 1..20, the phone turning a degree a frame, the zoom to 85 mm from frame 15
    vcam_session_init(&vr, &set);
    vcam_session_record_begin(&vr, &s);
    float want[21][4];
    int filmed[21];
    float lens_b0 = s.objects[cam_b].cam_lens_mm;
    for (int f = 1; f <= 20; f++) {
        filmed[f] = vc_play_frame(&s, &vr, &in, f, base, (float)(2 * f), f >= 15 ? 85.0f : lens_b0);
        vcam_session_record_tick(&vr, &s, true);
        memcpy(want[f], vr.rig.out_rot, sizeof want[f]);
    }
    int end = vcam_record_frame(&vr.rec, 1, true); // the play loops back
    vcam_session_record_end(&vr, &s, true);
    int ka = vc_keys(&s, cam_a, 0), kb = vc_keys(&s, cam_b, 0);
    float worst = 0.0f;
    for (int f = 1; f <= 20; f++) { // played back from the keys
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        vc_world_rot(&s.objects[filmed[f]], q);
        float d = vcam_angle(q, want[f]) / VC_DEG;
        if (d > worst) worst = d;
    }
    anim_evaluate_scene(&s, 12.0f);
    float lens12 = s.objects[cam_b].cam_lens_mm;
    anim_evaluate_scene(&s, 20.0f);
    float lens20 = s.objects[cam_b].cam_lens_mm;
    int lens_a = animprop_state(&s, cam_a, "data.lens", 1, -1, 1.0f, 0);
    CHECK(end == VCAM_REC_END && ka == 9 && kb == 11 && worst < 0.02f,
          "gravar 20 quadros: 9 keys na Camera (1-9), 11 na CamB (10-20) pelos cortes, o play pelas keys repete o celular (pior %.4f°)", worst);
    CHECK(fabsf(lens12 - lens_b0) < 0.01f && fabsf(lens20 - 85.0f) < 0.01f && !(lens_a & APS_ANIMATED),
          "o zoom no meio da tomada: a lente da CamB fica %.0f mm antes (%.1f no quadro 12) e 85 depois (%.1f); a da Camera sem keys",
          lens_b0, lens12, lens20);

    // Esc in a take over keys that were there: the keys as they were
    s.frame_current = 5;
    anim_evaluate_scene(&s, 5.0f);
    scene_update_world(&s);
    float before5[4];
    vc_world_rot(&s.objects[cam_a], before5);
    VcamSession vc;
    vcam_session_init(&vc, &set);
    vcam_session_record_begin(&vc, &s);
    for (int f = 1; f <= 6; f++) {
        vc_play_frame(&s, &vc, &in, f, base, -40.0f, 0.0f);
        vcam_session_record_tick(&vc, &s, true);
    }
    vcam_session_cancel(&vc, &s);
    s.frame_current = 5;
    anim_evaluate_scene(&s, 5.0f);
    scene_update_world(&s);
    vc_world_rot(&s.objects[cam_a], q);
    CHECK(vcam_angle(q, before5) / VC_DEG < 0.01f && vc_keys(&s, cam_a, 0) == 9,
          "Esc numa tomada por cima de keys: as keys voltam como estavam (%.4f°, %d keys)", vcam_angle(q, before5) / VC_DEG,
          vc_keys(&s, cam_a, 0));
    vcam_session_free(&vs);
    vcam_session_free(&vp);
    vcam_session_free(&vr);
    vcam_session_free(&vc);
    scene_clear(&s);
}

static void test_vcam_controls(void) {
    printf("Câmera virtual: inclinar, velocidade, posição pelo ARCore, FOV, botões, controles configuráveis\n");
    VcamSettings set;
    vcam_settings_default(&set);
    set.smoothing = 0.0f;
    float north[4], phone[4], rot[4];
    vec3 pos;
    vc_qe(80, 0, 0, north);   // the camera looks +Y, 10 degrees down
    vc_qe(90, 0, 100, phone); // the phone upright, another heading
    // a stick set to tilt: up 0.5 s at 0.8 rad/s
    Vcam t;
    vcam_init(&t, &set);
    vcam_attach(&t, v3(0, 0, 1), north, 50.0f, phone);
    VcamInput in;
    memset(&in, 0, sizeof in);
    memcpy(in.q, phone, sizeof in.q);
    in.q_valid = true;
    vcam_stick_apply(VSF_TURN_TILT, 0.0f, 1.0f, &in);
    for (int i = 0; i < 5; i++) vcam_step(&t, &in, 0.1f, &pos, rot, NULL);
    float up = vc_elev(rot) - vc_elev(north), head = vc_wrap(vc_head(rot) - vc_head(north));
    CHECK(fabsf(up - 22.92f) < 0.1f && fabsf(head) < 0.05f && fabsf(vc_roll(rot)) < 0.05f,
          "joystick em girar e inclinar: 0,5 s para cima levanta %.2f° no eixo da câmera (esperado 22,92°), sem girar (%.2f°)", up, head);
    // the speed slider: twice as fast
    Vcam sp;
    vcam_init(&sp, &set);
    vcam_attach(&sp, v3(0, 0, 1), north, 50.0f, phone);
    memset(&in, 0, sizeof in);
    memcpy(in.q, phone, sizeof in.q);
    in.q_valid = true;
    in.move[1] = 1.0f;
    in.speed = 2.0f;
    for (int i = 0; i < 5; i++) vcam_step(&sp, &in, 0.2f, &pos, rot, NULL);
    CHECK(vc_near3(pos, v3(0, 4, 1), 1e-3f), "velocidade 2x: 1 s andando a 2 m/s vai 4 m (%.2f %.2f %.2f)", pos.x, pos.y, pos.z);

    // the position (ARCore): the phone walks 1 m where it looks; the camera walks 1 m where it looks (other headings)
    Vcam p;
    vcam_init(&p, &set);
    vcam_attach(&p, v3(0, 0, 1), north, 50.0f, phone);
    memset(&in, 0, sizeof in);
    memcpy(in.q, phone, sizeof in.q);
    in.q_valid = true;
    in.q_source = 1;
    in.pos_valid = true;
    vec3 pf = vcam_rotate(phone, v3(0, 0, -1));
    pf = v3_norm(v3(pf.x, pf.y, 0));
    in.pos[0] = 3.0f, in.pos[1] = -2.0f, in.pos[2] = 1.4f; // wherever ARCore's origin is
    vcam_step(&p, &in, 0.016f, &pos, rot, NULL);
    vec3 p0 = pos;
    for (int k = 1; k <= 10; k++) { // 1 m in 10 messages, and 0.3 m up
        in.pos[0] = 3.0f + pf.x * 0.1f * k;
        in.pos[1] = -2.0f + pf.y * 0.1f * k;
        in.pos[2] = 1.4f + 0.03f * k;
        vcam_step(&p, &in, 0.016f, &pos, rot, NULL);
    }
    vec3 moved = v3_sub(pos, p0);
    CHECK(vc_near3(p0, v3(0, 0, 1), 1e-4f) && vc_near3(moved, v3(0, 1, 0.3f), 1e-3f),
          "posição: o 1º dado do ARCore não move; andar 1 m para onde o celular olha anda 1 m para onde a câmera olha e subir "
          "0,3 m sobe (%.3f %.3f %.3f)", moved.x, moved.y, moved.z);
    // lost and found far away: no jump; the scale
    in.pos_valid = false;
    vcam_step(&p, &in, 0.016f, &pos, rot, NULL);
    vec3 before = pos;
    in.pos_valid = true;
    in.pos[0] += 5.0f;
    vcam_step(&p, &in, 0.016f, &pos, rot, NULL);
    vec3 after = pos;
    p.set.pos_scale = 10.0f;
    in.pos[0] += pf.x * 0.1f;
    in.pos[1] += pf.y * 0.1f;
    vcam_step(&p, &in, 0.016f, &pos, rot, NULL);
    vec3 scaled = v3_sub(pos, after);
    CHECK(vc_near3(after, before, 1e-4f) && vc_near3(scaled, v3(0, 1, 0), 1e-3f),
          "rastreio perdido e achado 5 m adiante: a câmera não pula; escala 10: 10 cm do celular andam 1 m (%.3f %.3f %.3f)", scaled.x,
          scaled.y, scaled.z);
    // the phone turned 25 degrees, then the source changes: the camera stays where the phone left it (a bug took the aim
    // of the connection back on every change: each time ARCore lost or found its tracking)
    float p25[4];
    vc_yaw(phone, 25.0f, p25);
    memcpy(in.q, p25, sizeof in.q);
    vcam_step(&p, &in, 0.016f, &pos, rot, NULL);
    float before_switch[4];
    memcpy(before_switch, rot, sizeof before_switch);
    float arw[4];
    vc_yaw(p25, -140.0f, arw); // the same phone in ARCore's world (another heading)
    memcpy(in.q, arw, sizeof in.q);
    in.q_source = 0;
    vcam_step(&p, &in, 0.016f, &pos, rot, NULL);
    float sw_jump = vcam_angle(rot, before_switch) / VC_DEG;
    in.q_source = 1;
    memcpy(in.q, p25, sizeof in.q);
    vcam_step(&p, &in, 0.016f, &pos, rot, NULL);
    float sw_back = vcam_angle(rot, before_switch) / VC_DEG;
    CHECK(sw_jump < 0.01f && sw_back < 0.01f, "o celular girou 25° e a fonte da rotação troca e volta: a câmera fica onde estava (%.3f°, %.3f°)",
          sw_jump, sw_back);
    // the orientation's source changes (ARCore's world has another heading): no jump
    float r0[4];
    memcpy(r0, rot, sizeof r0);
    float other[4];
    vc_yaw(phone, 73.0f, other);
    memcpy(in.q, other, sizeof in.q);
    in.q_source = 0;
    vcam_step(&p, &in, 0.016f, &pos, rot, NULL);
    float jump = vcam_angle(rot, r0) / VC_DEG;
    float o2[4];
    vc_yaw(other, 10.0f, o2);
    memcpy(in.q, o2, sizeof in.q);
    vcam_step(&p, &in, 0.016f, &pos, rot, NULL);
    float turn10 = vc_wrap(vc_head(rot) - vc_head(r0));
    CHECK(jump < 0.01f && fabsf(turn10 - 10.0f) < 0.05f, "a rotação passa do ARCore para o sensor: sem pulo (%.3f°), e 10° depois giram 10° (%.2f°)",
          jump, turn10);

    // as on the PC: about 4 frames of the PC for each message of the phone (the same input again), the smoothing on, the
    // phone walking 1 m in 100 messages while it turns a little (ARCore's orientation): the camera walks 1 m
    {
        VcamSettings s4;
        vcam_settings_default(&s4);
        Vcam w4;
        vcam_init(&w4, &s4);
        vcam_attach(&w4, v3(0, 0, 1), north, 50.0f, phone);
        VcamInput wi;
        memset(&wi, 0, sizeof wi);
        wi.q_valid = true;
        wi.q_source = 1;
        wi.pos_valid = true;
        vec3 start = v3(0, 0, 1), p4 = start;
        for (int k = 0; k <= 100; k++) {
            float qk[4];
            vc_yaw(phone, 0.2f * k, qk);
            memcpy(wi.q, qk, sizeof wi.q);
            vec3 pf2 = vcam_rotate(qk, v3(0, 0, -1));
            wi.pos[0] = 0.5f + 0.01f * k * pf.x;
            wi.pos[1] = -0.3f + 0.01f * k * pf.y;
            wi.pos[2] = 1.4f;
            (void)pf2;
            wi.seq++;
            for (int f = 0; f < 4; f++) vcam_step(&w4, &wi, 0.0025f, &p4, rot, NULL);
        }
        for (int f = 0; f < 400; f++) vcam_step(&w4, &wi, 0.0025f, &p4, rot, NULL); // the filter settles
        float walked = v3_len(v3_sub(p4, start));
        CHECK(fabsf(walked - 1.0f) < 0.02f, "a 4 quadros do PC por mensagem, com suavização: o celular anda 1 m e a câmera %.3f m", walked);
    }

    // ARCore's pose (Y up) into the Z-up world
    const float raw[7] = { 0, 0, 0, 1, 1, 2, 3 };
    float aq[4], ap[3];
    vcam_ar_to_zup(raw, aq, ap);
    vec3 af = vcam_rotate(aq, v3(0, 0, -1)), au = vcam_rotate(aq, v3(0, 1, 0));
    CHECK(vc_near3(af, v3(0, 1, 0), 1e-5f) && vc_near3(au, v3(0, 0, 1), 1e-5f) && fabsf(ap[0] - 1) < 1e-6f && fabsf(ap[1] + 3) < 1e-6f &&
              fabsf(ap[2] - 2) < 1e-6f,
          "a pose do ARCore (Y para cima) vira Z para cima: olha +Y, topo +Z, posição (1, 2, 3) -> (1, -3, 2)");
    float fov = vcam_fov_deg(50.0f, 36.0f);
    CHECK(fabsf(fov - 39.598f) < 0.01f && fabsf(vcam_lens_from_fov_deg(fov, 36.0f) - 50.0f) < 1e-3f,
          "FOV: 50 mm num sensor de 36 mm = %.2f° e volta", fov);

    // the other buttons
    Vcam b;
    vcam_init(&b, &set);
    VcamInput bi;
    memset(&bi, 0, sizeof bi);
    bi.buttons[VCB_PLAY] = 4;
    int rc, rk, pr[VCB_COUNT];
    vcam_take_presses(&b, &bi, &rc, &rk);
    vcam_take_buttons(&b, &bi, pr);
    int first_play = pr[VCB_PLAY];
    bi.buttons[VCB_PLAY] = 5;
    bi.buttons[VCB_NEXT_FRAME] = 2;
    bi.buttons[VCB_DOF] = 1;
    vcam_take_presses(&b, &bi, &rc, &rk);
    vcam_take_buttons(&b, &bi, pr);
    CHECK(first_play == 0 && pr[VCB_PLAY] == 1 && pr[VCB_NEXT_FRAME] == 2 && pr[VCB_DOF] == 1 && pr[VCB_PREV_FRAME] == 0,
          "botões novos: os de antes de conectar não contam; tocar 1, próximo quadro 2, desfoque 1");

    // the layout: the file and back, what is not known, the sticks
    VcamLayout l, r;
    vcam_layout_default(&l);
    l.c[VCC_FOCUS].shown = true;
    l.c[VCC_FOCUS].x = 0.31f;
    l.c[VCC_FOCUS].size = 1.5f;
    l.stick_fn[1] = VSF_TURN_TILT;
    l.zoom_unit = VZU_FOV;
    l.use_position = false;
    l.opacity = 0.5f;
    l.c[VCC_EXIT].shown = false;
    char text[4096];
    vcam_layout_write(&l, text, (int)sizeof text);
    bool read = vcam_layout_read(&r, text);
    VcamLayout g;
    bool junk = vcam_layout_read(&g, "lixo\ncontrole inexistente 1 0.5 0.5 1\ncontrole zoom 0 9 -3 7\n");
    CHECK(read && r.c[VCC_FOCUS].shown && fabsf(r.c[VCC_FOCUS].x - 0.31f) < 1e-4f && fabsf(r.c[VCC_FOCUS].size - 1.5f) < 1e-3f &&
              r.stick_fn[1] == VSF_TURN_TILT && r.zoom_unit == VZU_FOV && !r.use_position && fabsf(r.opacity - 0.5f) < 1e-3f &&
              r.c[VCC_EXIT].shown && junk && !g.c[VCC_ZOOM].shown && g.c[VCC_ZOOM].x == 1.0f && g.c[VCC_ZOOM].y == 0.0f &&
              g.c[VCC_ZOOM].size == 2.0f && g.c[VCC_STICK_L].shown,
          "controles: o arquivo grava e volta igual, o Sair nunca some, linhas desconhecidas e valores fora da faixa são contidos");
    vcam_layout_default(&l);
    float lx = l.c[VCC_STICK_L].x;
    vcam_layout_swap_sticks(&l);
    VcamInput s1;
    memset(&s1, 0, sizeof s1);
    vcam_stick_apply(VSF_MOVE, 0.5f, 1.0f, &s1);
    vcam_stick_apply(VSF_LIFT_SIDE, -0.25f, 0.75f, &s1);
    CHECK(l.stick_fn[0] == VSF_LIFT_TURN && l.stick_fn[1] == VSF_MOVE && l.c[VCC_STICK_L].x == lx && fabsf(s1.move[0] - 0.25f) < 1e-6f &&
              s1.move[1] == 1.0f && s1.lift == 0.75f,
          "trocar os joysticks de lado troca as funções (os lugares ficam); duas funções somam no mesmo eixo");

    // the focus and the aperture from the phone, on the camera and in a take; the depth of field button; Esc puts them back
    static Scene s;
    scene_init_default(&s);
    int cam = vc_find(&s, "Camera");
    s.frame_start = 1;
    s.frame_end = 20;
    scene_update_world(&s);
    Object* co = &s.objects[cam];
    float focus0 = co->cam.focus_distance, fstop0 = co->cam.fstop;
    bool dof0 = co->cam.use_dof;
    VcamSession vs;
    vcam_session_init(&vs, &set);
    VcamInput si;
    memset(&si, 0, sizeof si);
    si.q_valid = true;
    float base[4];
    vc_qe(90, 0, 15, base);
    si.focus_m = focus0; // the phone shows the camera's values at first
    si.fstop = fstop0;
    vcam_session_record_begin(&vs, &s);
    for (int f = 1; f <= 10; f++) {
        if (f >= 6) si.focus_m = 2.5f, si.fstop = 1.4f;
        vc_play_frame(&s, &vs, &si, f, base, 0.0f, 0.0f);
        vcam_session_record_tick(&vs, &s, true);
    }
    vcam_session_toggle_dof(&vs, &s);
    bool dof_on = co->cam.use_dof != dof0;
    vcam_session_record_end(&vs, &s, true);
    anim_evaluate_scene(&s, 4.0f);
    float f4 = co->cam.focus_distance, a4 = co->cam.fstop;
    anim_evaluate_scene(&s, 9.0f);
    float f9 = co->cam.focus_distance, a9 = co->cam.fstop;
    CHECK(fabsf(f4 - focus0) < 1e-3f && fabsf(a4 - fstop0) < 1e-3f && fabsf(f9 - 2.5f) < 1e-3f && fabsf(a9 - 1.4f) < 1e-3f && dof_on,
          "foco e abertura do celular na câmera e na tomada: quadro 4 como era (%.2f m, f/%.1f), quadro 9 os do celular (%.2f m, "
          "f/%.1f); o botão liga o desfoque", f4, a4, f9, a9);
    vcam_session_cancel(&vs, &s);
    CHECK(co->cam.use_dof == dof0, "Esc devolve também o desfoque como estava");
    vcam_session_free(&vs);
    scene_clear(&s);
}

static void test_vcam_link(void) {
    printf("Câmera virtual pela rede (127.0.0.1): o celular manda, o PC responde\n");
    char err[256] = "";
    MocapLinkServer* srv = mocap_link_server_start(0, "", err, sizeof err);
    CHECK(srv != NULL, "servidor: %s", err);
    if (!srv) return;
    int port = mocap_link_server_port(srv);
    MocapLinkPeer peers[2];
    int found = mocap_link_discover("127.0.0.1", port, peers, 2, 2.0);
    MocapLinkClient* c = mocap_link_vcam_start("127.0.0.1", port, "Celular VCam", err, sizeof err);
    CHECK(found >= 1 && c != NULL, "o celular acha o PC e conecta (%s)", err);
    if (!c) {
        mocap_link_server_stop(srv);
        return;
    }
    VcamInput in;
    memset(&in, 0, sizeof in);
    vc_qe(90, 0, 33, in.q);
    in.q_valid = true;
    in.move[0] = 0.25f;
    in.move[1] = -0.5f;
    in.lift = 0.75f;
    in.turn = -1.0f;
    in.lens_mm = 35.0f;
    in.recenter = 3;
    in.record = 1;
    in.seq = 42;
    in.tilt = -0.5f;
    in.speed = 2.5f;
    in.focus_m = 3.25f;
    in.fstop = 1.8f;
    for (int k = 0; k < VCB_COUNT; k++) in.buttons[k] = (uint32_t)(10 + k);
    in.q_source = 1;
    in.pos_valid = true;
    in.pos[0] = 1.5f, in.pos[1] = -2.0f, in.pos[2] = 0.25f;
    double t0 = tl_time_seconds();
    mocap_link_client_vcam_input(c, &in);
    VcamInput got;
    memset(&got, 0, sizeof got);
    bool ok = false;
    double arrived = 0.0;
    while (tl_time_seconds() - t0 < 5.0) {
        if (mocap_link_phone_vcam(srv, 0, &got, NULL) && got.seq == 42) {
            ok = true;
            arrived = tl_time_seconds() - t0;
            break;
        }
        tl_sleep_seconds(0.002);
    }
    MocapPhoneInfo info;
    memset(&info, 0, sizeof info);
    mocap_link_phone_info(srv, 0, &info);
    CHECK(ok && vcam_angle(got.q, in.q) < 1e-6f && got.q_valid && got.move[0] == 0.25f && got.move[1] == -0.5f && got.lift == 0.75f &&
              got.turn == -1.0f && got.lens_mm == 35.0f && got.recenter == 3 && got.record == 1 && info.vcam &&
              strcmp(info.name, "Celular VCam") == 0,
          "o PC recebe a rotação, os controles, o zoom e os botões do celular (em %.1f ms)", arrived * 1000.0);
    bool extras = got.tilt == -0.5f && got.speed == 2.5f && got.focus_m == 3.25f && got.fstop == 1.8f && got.q_source == 1 &&
                  got.pos_valid && got.pos[0] == 1.5f && got.pos[1] == -2.0f && got.pos[2] == 0.25f;
    for (int k = 0; k < VCB_COUNT; k++) extras = extras && got.buttons[k] == (uint32_t)(10 + k);
    CHECK(extras, "e os campos novos: inclinar, velocidade, foco, abertura, os outros botões, a fonte da rotação e a posição");
    CHECK(mocap_link_record_start(srv, 0, 0, 0.0) == 0, "a câmera virtual não é chamada para gravar vídeo do mocap");
    // 60 inputs a second arrive as they go
    int s0 = info.vcam_serial;
    for (int i = 0; i < 30; i++) {
        in.seq++;
        vc_qe(90, 0, 33.0f + i, in.q);
        mocap_link_client_vcam_input(c, &in);
        tl_sleep_seconds(1.0 / 60.0);
    }
    tl_sleep_seconds(0.1);
    mocap_link_phone_vcam(srv, 0, &got, NULL);
    mocap_link_phone_info(srv, 0, &info);
    CHECK(got.seq == in.seq && info.vcam_serial - s0 >= 25, "30 mudanças a 60 por segundo: %d mensagens, a última chegou",
          info.vcam_serial - s0);
    VcamFeedback fb;
    memset(&fb, 0, sizeof fb);
    snprintf(fb.camera, sizeof fb.camera, "CamB");
    fb.lens_mm = 85.0f;
    fb.camera_serial = 7;
    fb.controlling = true;
    fb.recording = true;
    fb.frame = 12;
    fb.sensor_mm = 36.0f;
    fb.focus_m = 4.5f;
    fb.fstop = 2.8f;
    fb.dof = true;
    mocap_link_phone_vcam_feedback(srv, 0, &fb);
    VcamFeedback back;
    memset(&back, 0, sizeof back);
    bool fb_ok = false;
    t0 = tl_time_seconds();
    while (tl_time_seconds() - t0 < 3.0) {
        if (mocap_link_client_vcam_feedback(c, &back) && back.camera_serial == 7) {
            fb_ok = true;
            break;
        }
        tl_sleep_seconds(0.005);
    }
    CHECK(fb_ok && strcmp(back.camera, "CamB") == 0 && back.lens_mm == 85.0f && back.recording && back.controlling && !back.playing &&
              back.frame == 12 && back.sensor_mm == 36.0f && back.focus_m == 4.5f && back.fstop == 2.8f && back.dof,
          "o celular sabe a câmera que move, a lente, o sensor, o foco, a abertura, o desfoque e que está gravando");
    // the monitor: the camera's image from the PC, compressed on its link thread, decoded on the phone's
    const int IW = 320, IH = 180;
    uint8_t* img = malloc((size_t)IW * IH * 4);
    for (int y = 0; y < IH; y++)
        for (int x = 0; x < IW; x++) { // a gradient with a block in the middle
            uint8_t* px = img + ((size_t)y * IW + x) * 4;
            bool blk = x >= 120 && x < 200 && y >= 60 && y < 120;
            px[0] = blk ? 230 : (uint8_t)(x * 255 / IW);
            px[1] = blk ? 40 : (uint8_t)(y * 255 / IH);
            px[2] = blk ? 30 : 128;
            px[3] = 255;
        }
    uint8_t* shown = NULL;
    int sw = 0, sh = 0, sserial = 0;
    t0 = tl_time_seconds();
    bool handed = mocap_link_phone_vcam_image(srv, 0, img, IW, IH, 60);
    bool second = mocap_link_phone_vcam_image(srv, 0, img, IW, IH, 60); // the first may still wait: dropped then
    bool got_img = false;
    double img_ms = 0.0;
    while (tl_time_seconds() - t0 < 3.0) {
        if (mocap_link_client_vcam_image(c, &shown, &sw, &sh, &sserial)) {
            got_img = true;
            img_ms = (tl_time_seconds() - t0) * 1000.0;
            break;
        }
        tl_sleep_seconds(0.001);
    }
    double err_sum = 0.0;
    if (got_img && sw == IW && sh == IH)
        for (size_t k = 0; k < (size_t)IW * IH; k++)
            for (int ch = 0; ch < 3; ch++) err_sum += fabs((double)shown[k * 4 + ch] - img[k * 4 + ch]);
    double mean_err = got_img ? err_sum / ((double)IW * IH * 3) : 999.0;
    const uint8_t* mid = shown && sw == IW ? shown + ((size_t)90 * IW + 160) * 4 : NULL;
    tl_sleep_seconds(0.05);
    mocap_link_phone_info(srv, 0, &info);
    printf("  imagem %dx%d: chegou em %.1f ms, comprimir %.1f ms, %.1f KB, erro médio %.2f\n", sw, sh, img_ms, info.vcam_image_ms,
           info.vcam_image_kb, mean_err);
    CHECK(handed && got_img && sw == IW && sh == IH && mean_err < 6.0 && mid && mid[0] > 200 && mid[1] < 80 && info.vcam_images >= 1,
          "a imagem da câmera chega ao celular: %dx%d em %.1f ms (comprimir %.1f ms, %.1f KB), erro médio %.2f de 255; "
          "a 2ª entregue junto %s", sw, sh, img_ms, info.vcam_image_ms, info.vcam_image_kb, mean_err, second ? "foi aceita" : "esperou");
    // 15 a second for a second: they go as the network lets them, the last one there
    int before = 0;
    mocap_link_client_vcam_image_stats(c, &before, NULL, NULL, NULL);
    int accepted = 0;
    for (int i = 0; i < 15; i++) {
        img[0] = (uint8_t)i;
        accepted += mocap_link_phone_vcam_image(srv, 0, img, IW, IH, 60) ? 1 : 0;
        tl_sleep_seconds(1.0 / 15.0);
    }
    tl_sleep_seconds(0.2);
    int after = 0;
    double kb = 0.0, dec_ms = 0.0;
    mocap_link_client_vcam_image_stats(c, &after, NULL, &kb, &dec_ms);
    CHECK(accepted >= 12 && after - before == accepted, "15 imagens por segundo: %d aceitas, %d chegaram (%.1f KB, decodificar %.1f ms)",
          accepted, after - before, kb, dec_ms);
    free(img);
    free(shown);
    mocap_link_client_stop(c);
    t0 = tl_time_seconds();
    bool gone = false;
    while (tl_time_seconds() - t0 < 3.0 && !gone) {
        gone = !mocap_link_phone_vcam(srv, 0, &got, NULL);
        tl_sleep_seconds(0.01);
    }
    CHECK(gone, "o celular saiu: o PC para de usar a entrada dele");
    mocap_link_server_stop(srv);
}

static void test_vcam_all(void) {
    test_vcam_math();
    test_vcam_scene();
    test_vcam_controls();
    test_vcam_link();
}
