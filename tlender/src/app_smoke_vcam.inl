// TLENDER_SMOKE=vcam: the phone as a virtual camera in the running program, over this machine's network. A second camera
// is added and bound to frame 10 with Ctrl+B's markers (the default camera from frame 1); Window > Câmera virtual
// (celular) waits for a phone; a "phone" (mocap_link_vcam_start on 127.0.0.1, in this process) sends its orientation,
// one message per redraw, turning around gravity: the camera filming turns with it (not the view). The phone's Record
// starts the play and keys the camera on every frame; the cut at frame 10 hands the phone over to the second camera;
// the phone's Record again ends the take (one undo step). The keys play back; Cancel (Esc) pauses the control. Undo
// goes back to the scene as it was. Ends "vcam: OK" or "vcam: FALHOU".
#include "mocap_link.h"
#include "shots.h"
#include "vcam.h"

static float smv_heading(const Object* o) {
    mat4 r;
    mat4_decompose(object_matrix(o), NULL, &r, NULL);
    float q[4];
    quat_from_mat4(r, q);
    return vcam_heading(q) * (180.0f / TL_PI);
}

static float smv_wrap(float d) {
    while (d > 180.0f) d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return d;
}

static int smv_keys(Scene* s, int o) {
    const Action* a = anim_object_action(s, o, 0, false);
    const FCurve* c = a ? action_find_curve_c(a, "", CH_ROT_Z, NULL) : NULL;
    return c ? c->count : 0;
}

static bool vcam_step_smoke(App* app, int step) {
    (void)step;
    static int stage, bad, base_pos, cam_a, cam_b, waits, sent;
    static MocapLinkClient* phone;
    static VcamInput in;
    static float head_a0, yaw;
    static double t0, t_half;
    static int frames_half, shading0;
    static bool focus0;
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0, waits = 0, sent = 0, yaw = 0.0f;
        sm_back_to_object(app);
        app->playing = false;
        base_pos = app->undo_pos;
        undo_push(app, "vcam: antes");
        cam_a = -1;
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].type == OBJ_CAMERA) cam_a = i;
        cam_b = scene_add_camera(s, v3(6, -2, 3), v3(1.2f, 0, 1.0f));
        if (cam_b >= 0) scene_rename_object(s, cam_b, "CamVirtualB");
        s->frame_start = 1;
        s->frame_end = 40;
        app_set_frame(app, 1);
        if (cam_a < 0 || cam_b < 0 || marker_camera_bind(s, 1, cam_a) < 0 || marker_camera_bind(s, 10, cam_b) < 0) bad++;
        scene_update_world(s);
        head_a0 = cam_a >= 0 ? smv_heading(&s->objects[cam_a]) : 0.0f;
        ui_vcam_open(app);
        if (!ui_vcam_listen(app, true)) {
            sm_log("vcam: não abriu a porta %d", MOCAP_LINK_VCAM_PORT);
            bad++;
            stage = 9;
            return true;
        }
        char err[256] = "";
        phone = mocap_link_vcam_start("127.0.0.1", ui_vcam_port(), "Celular do smoke", err, sizeof err);
        if (!phone) {
            sm_log("vcam: o celular não conectou: %s", err);
            bad++;
            stage = 9;
            return true;
        }
        memset(&in, 0, sizeof in);
        in.q_valid = true;
        t0 = tl_time_seconds();
        stage = 1;
        return true;
    }
    if (stage >= 1 && stage <= 5) { // the phone: one message a redraw, turning 0.5 degrees each
        float base[4], z[4];
        quat_from_mat4(mat4_euler_xyz(v3(TL_PI * 0.5f, 0, 0.3f)), base);
        vcam_quat_rz(yaw * (TL_PI / 180.0f), z);
        quat_mul(z, base, in.q);
        in.seq++;
        in.time = tl_time_seconds();
        mocap_link_client_vcam_input(phone, &in);
        sent++;
    }
    int cam = -1;
    bool rec = false, conn = false;
    ui_vcam_status(&cam, &rec, &conn);
    if (stage == 1) { // until the PC moves the camera filming
        if (cam == cam_a && conn) {
            stage = 2;
            waits = 0;
            ui_vcam_set_monitor(false); // the first half without the camera's image on the phone, the second with it
            t_half = tl_time_seconds();
            frames_half = igGetFrameCount();
            sm_log("vcam: o PC move a câmera '%s' (%.0f ms depois de conectar)", s->objects[cam_a].name, (tl_time_seconds() - t0) * 1000.0);
        } else if (tl_time_seconds() - t0 > 8.0) {
            sm_log("vcam: o PC não pegou a câmera (câmera %d, conectado %d)", cam, conn);
            bad++;
            stage = 9;
        }
        return true;
    }
    if (stage == 2) { // 40 redraws turning: the camera turns with the phone
        yaw += 0.5f;
        if (waits == 20 || waits == 39) {
            double dt = tl_time_seconds() - t_half;
            int fr = igGetFrameCount() - frames_half;
            sm_log("vcam: %s a imagem no celular: %.2f ms por quadro do PC (%d quadros)", waits == 20 ? "sem" : "com",
                   fr > 0 ? dt * 1000.0 / fr : 0.0, fr);
            if (waits == 20) {
                // the second half: the image on the phone of a camera with depth of field in Material Preview (its
                // blur and its focus plane drawn off the screen 15 times a second, beside the 3D view: this lost the
                // device before renderer_dof.c kept its targets)
                shading0 = app->view.shading;
                focus0 = app->view.ov.camera_focus;
                app->view.shading = VP_MATERIAL;
                app->view.ov.camera_focus = true;
                s->objects[cam_a].cam.use_dof = true;
                s->objects[cam_b].cam.use_dof = true;
                s->objects[cam_a].cam.focus_distance = 7.0f;
            }
            ui_vcam_set_monitor(true);
            t_half = tl_time_seconds();
            frames_half = igGetFrameCount();
        }
        if (++waits >= 40) {
            float turned = smv_wrap(smv_heading(&s->objects[cam_a]) - head_a0);
            sm_log("vcam: o celular girou %.1f° em volta da gravidade, a câmera %.1f° (suavização de %.2f s atrás)", yaw, turned, 0.08);
            if (!(turned > yaw - 6.0f && turned < yaw + 0.5f)) bad++;
            if (app->view.camera_view == false) sm_log("vcam: a vista não foi para a câmera");
            in.record++; // the phone's Record
            waits = 0;
            stage = 3;
        }
        return true;
    }
    if (stage == 3) { // the take: until frame 20 (through the cut at 10)
        yaw += 0.5f;
        waits++;
        if (waits == 3 && !(rec && app->playing)) {
            sm_log("vcam: o Gravar do celular não começou a tomada (gravando %d, play %d)", rec, app->playing);
            bad++;
        }
        if (s->frame_current >= 20 || waits > 2000) {
            in.record++; // Record again: the take ends
            waits = 0;
            stage = 4;
        }
        return true;
    }
    if (stage == 4) {
        if (++waits < 10) return true;
        int ka = smv_keys(s, cam_a), kb = smv_keys(s, cam_b);
        sm_log("vcam: tomada gravada pelo celular: %d keys na '%s', %d na '%s' (corte no quadro 10), gravando %d, play %d, quadro %d",
               ka, s->objects[cam_a].name, kb, s->objects[cam_b].name, rec, app->playing, s->frame_current);
        if (rec || app->playing || ka < 3 || kb < 3 || app->undo_pos <= base_pos + 1) bad++;
        // the keys play: the second camera turns between frames 10 and 20 as the phone did
        anim_evaluate_scene(s, 10.0f);
        scene_update_world(s);
        float h10 = smv_heading(&s->objects[cam_b]);
        anim_evaluate_scene(s, 19.0f);
        scene_update_world(s);
        float h19 = smv_heading(&s->objects[cam_b]);
        sm_log("vcam: pelas keys a '%s' gira %.1f° do quadro 10 ao 19", s->objects[cam_b].name, smv_wrap(h19 - h10));
        if (!(fabsf(smv_wrap(h19 - h10)) > 0.5f)) bad++;
        int mon_n = 0;
        double mon_rate = 0.0, mon_kb = 0.0, mon_ms = 0.0;
        mocap_link_client_vcam_image_stats(phone, &mon_n, &mon_rate, &mon_kb, &mon_ms);
        uint8_t* mon = NULL;
        int mw = 0, mh = 0, mser = 0;
        bool mon_ok = mocap_link_client_vcam_image(phone, &mon, &mw, &mh, &mser);
        double lum = 0.0;
        for (int k = 0; mon_ok && k < mw * mh; k++) lum += mon[k * 4] + mon[k * 4 + 1] + mon[k * 4 + 2];
        lum = mon_ok && mw * mh > 0 ? lum / (3.0 * mw * mh) : 0.0;
        free(mon);
        sm_log("vcam: imagem da câmera no celular: %d entregues pelo PC, %d recebidas (%.1f por segundo), %dx%d, %.1f KB, decodificar %.1f ms, "
               "brilho médio %.0f", ui_vcam_monitor_sent(), mon_n, mon_rate, mw, mh, mon_kb, mon_ms, lum);
        if (mon_n < 10 || !mon_ok || mw < 100 || lum < 5.0) bad++;
        { // the focus plane on the phone: purple in the image (red and blue over green)
            int purple = 0;
            uint8_t* m2 = NULL;
            int w2 = 0, h2 = 0, s2 = 0;
            if (mocap_link_client_vcam_image(phone, &m2, &w2, &h2, &s2))
                for (int k = 0; k < w2 * h2; k++) purple += m2[k * 4 + 2] > m2[k * 4 + 1] + 12 && m2[k * 4] > m2[k * 4 + 1] + 4;
            free(m2);
            sm_log("vcam: o plano de foco (roxo) na imagem do celular: %.1f%% dos pixels", w2 * h2 ? 100.0 * purple / (w2 * h2) : 0.0);
            if (w2 * h2 == 0 || purple * 100 < w2 * h2) bad++; // the focus plane must show on the phone
        }
        app_set_frame(app, 12);
        ui_vcam_cancel(app); // Esc
        ui_vcam_status(&cam, &rec, &conn);
        if (cam >= 0) bad++;
        // the phone leaves and connects again (found on the device: the second connection got no image)
        mocap_link_client_stop(phone);
        char err[256] = "";
        phone = mocap_link_vcam_start("127.0.0.1", ui_vcam_port(), "Celular do smoke", err, sizeof err);
        if (!phone) bad++;
        memset(&in, 0, sizeof in);
        in.q_valid = true;
        waits = 0;
        stage = phone ? 5 : 9;
        return true;
    }
    if (stage == 5) {
        if (++waits < 60) return true;
        int n2 = 0;
        mocap_link_client_vcam_image_stats(phone, &n2, NULL, NULL, NULL);
        sm_log("vcam: o celular conectou de novo: controla a câmera %d, %d imagens recebidas", cam, n2);
        if (n2 < 3 || cam < 0) bad++;
        mocap_link_client_stop(phone);
        phone = NULL;
        ui_vcam_listen(app, false);
        ui_vcam_set_editing(true); // Preferences > Editar posições na tela: the controller drawn with every control
        waits = 0;
        stage = 6;
        return true;
    }
    if (stage == 6) {
        if (++waits < 20) return true;
        ui_vcam_set_editing(false);
        sm_log("vcam: a tela de editar as posições dos controles desenhou 20 quadros");
        stage = 9;
        return true;
    }
    if (phone) mocap_link_client_stop(phone);
    phone = NULL;
    ui_vcam_listen(app, false);
    app->view.shading = shading0;
    app->view.ov.camera_focus = focus0;
    app_undo_goto(app, base_pos + 1);
    app_undo_goto(app, base_pos);
    sm_log("vcam: desfeito, a cena tem %d objetos e %d marcadores", s->object_count, s->marker_count);
    sm_log(bad ? "vcam: FALHOU (%d coisa(s) fora do esperado)" : "vcam: OK (%d coisa(s) fora do esperado)", bad);
    stage = 0;
    return false;
}
