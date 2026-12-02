// The phone as a virtual camera (vcam.h, vcam_scene.h), the program's side: Window > Câmera virtual (celular).
//
// On the PC the window waits for a phone (mocap_link's server on MOCAP_LINK_VCAM_PORT), shows it, and lets the user pick
// the camera it moves (the one filming: the Ctrl+B cuts hand it from camera to camera; or a fixed one), the sensitivity,
// the smoothing and the speeds; Record keys the camera while the play runs (one undo step), Keep keeps where it is (an
// undo step and the autokey), Cancel or Esc puts every camera it touched back as it was. app_vcam_tick applies the phone
// every frame, after the play moved the frame and before the scene is evaluated.
//
// On Tlender Mobile the same window connects to the PC (found on the network or typed) and turns the screen into the
// controller: the rotation sensor, two sticks (walk; up and down and turn), the zoom, Recenter and Record. The sticks
// take several fingers at once (platform_touch_points, the raw mode); on the PC the mouse stands for one finger.
//
// The monitor: what the camera films shows behind the phone's controls, as the VCam's screen. The PC draws a small still
// through that camera off the screen (app_viewshot_start_camera, the playblast's drawing: no overlays) a number of times
// a second; the link's thread of that phone compresses it to JPEG and sends it, the phone's link thread decodes it, and
// the phone's frame only uploads the texture. A still waits while the previous one is still on its way.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "i18n.h"
#include "mocap_link.h"
#include "camera.h"
#include "image.h"
#include "platform.h"
#include "platform_files.h"
#include "prefs.h"
#include "playblast.h"
#include "render.h"
#include "ui.h"
#include "vcam.h"
#include "vcam_scene.h"
#include "vcam_arcore.h"
#include "vcam_sensor.h"
#include "viewtex.h"

#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

#define LENS_LO 12.0f
#define LENS_HI 300.0f
#define MAX_PTRS 10

typedef struct Ctl { // a control of the phone's screen: the finger that holds it
    int id;          // -1: free
    float x, y;      // where that finger is
    bool inside;     // still on it (buttons)
} Ctl;

static struct {
    bool open;
    bool ready;
    // the PC's side
    MocapLinkServer* srv;
    char addresses[256];
    char msg[200];
    VcamSettings set;
    VcamSession vs;
    int phone;           // the phone moving the camera, -1
    int phone_connection; // its connection (MocapPhoneInfo.connection): another one in the same slot starts over
    int serial;          // its last message
    double last_t;
    bool viewed;         // the view went through the camera once this connection
    bool take_started_play;
    // the monitor (PC)
    bool monitor;        // the camera's image goes to the phone
    int monitor_size;    // its longer side (pixels)
    int monitor_fps;
    int monitor_quality; // JPEG
    bool shot_active;
    double shot_last;
    int shots_sent;
    // the phone's side
    char host[64];
    int port;
    MocapLinkClient* client;
    VcamSensor* sensor;
    bool sensor_tried;
    VcamInput in;
    VcamFeedback fb;
    uint32_t fb_serial;
    bool fb_seen;
    float lens_ui;
    int rotation;
    double rotation_t;
    float focus_ui, fstop_ui, speed_ui;
    Ctl ctl[VCC_COUNT], ctl_install, ctl_done, ctl_reset;
    VcamLayout layout;   // the controls (Preferences > Câmera virtual)
    bool editing;        // their places being moved on the screen
    int drag_id, drag_ctl;
    float drag_dx, drag_dy;
    VcamAr* ar;          // ARCore (the position)
    bool ar_tried;
    char ar_msg[200];
    int prev_ids[MAX_PTRS], prev_n;
    // the monitor (phone)
    uint8_t* mon_rgba;
    int mon_w, mon_h, mon_serial, mon_rev;
    TlImage mon_img;
} g_vc;

static void layout_load(void);

static void ensure_ready(void) {
    if (g_vc.ready) return;
    g_vc.ready = true;
    vcam_settings_default(&g_vc.set);
    vcam_session_init(&g_vc.vs, &g_vc.set);
    g_vc.phone = -1;
    g_vc.port = MOCAP_LINK_VCAM_PORT;
    g_vc.lens_ui = 50.0f;
    g_vc.monitor = true;
    g_vc.monitor_size = 640;
    g_vc.monitor_fps = 15;
    g_vc.monitor_quality = 60;
    g_vc.focus_ui = 10.0f;
    g_vc.fstop_ui = 2.8f;
    g_vc.speed_ui = 1.0f;
    for (int c = 0; c < VCC_COUNT; c++) g_vc.ctl[c].id = -1;
    g_vc.ctl_install.id = g_vc.ctl_done.id = g_vc.ctl_reset.id = -1;
    g_vc.drag_id = -1;
    layout_load();
}

void ui_vcam_open(App* app) {
    (void)app;
    ensure_ready();
    g_vc.open = true;
}

static bool touch_ui(App* app) { return platform_touch_screen() || app->prefs.touch_size > 1.15f; }

static const char* obj_name(const Scene* s, int o) { return o >= 0 && o < s->object_count ? s->objects[o].name : "-"; }

// --- The PC's side -----------------------------------------------------------------------------------------------

static void take_end(App* app, bool keep) {
    VcamSession* vs = &g_vc.vs;
    int keyed = vs->rec.keyed;
    bool any = vs->take_count > 0;
    vcam_session_record_end(vs, &app->scene, keep);
    if (g_vc.take_started_play || keep) app->playing = false;
    g_vc.take_started_play = false;
    if (keep && any) {
        undo_push(app, N_("Câmera virtual: gravar"));
        app_set_status(app, TR("Câmera virtual: %d quadro(s) gravado(s)"), keyed);
    }
}

static void take_begin(App* app) {
    VcamSession* vs = &g_vc.vs;
    if (vs->camera < 0) {
        app_set_status(app, TR("Câmera virtual: nenhuma câmera para gravar"));
        return;
    }
    vs->active = true;
    vcam_session_record_begin(vs, &app->scene);
    g_vc.take_started_play = !app->playing;
    if (!app->playing) app_toggle_play(app);
    app_set_status(app, TR("Câmera virtual: gravando"));
}

static void session_cancel(App* app) {
    bool rec = g_vc.vs.rec.on;
    vcam_session_cancel(&g_vc.vs, &app->scene);
    if (rec) app->playing = false;
    g_vc.take_started_play = false;
    scene_update_world(&app->scene);
    if (app->view.camera_view) app_view_camera(app);
    app_set_status(app, TR("Câmera virtual: câmera devolvida como estava (Recentralizar no celular retoma)"));
}

static void session_keep(App* app) {
    VcamSession* vs = &g_vc.vs;
    if (vs->rec.on) take_end(app, true);
    if (vs->saved_count) {
        if (vs->camera >= 0) app_autokey(app, vs->camera);
        undo_push(app, N_("Câmera virtual"));
    }
    vcam_session_release(vs);
}

static void server_stop(App* app) {
    if (g_vc.vs.rec.on) take_end(app, true);
    session_keep(app);
    if (g_vc.srv) mocap_link_server_stop(g_vc.srv);
    g_vc.srv = NULL;
    g_vc.phone = -1;
    g_vc.vs.camera = -1;
    g_vc.vs.rig.attached = false;
    g_vc.vs.rig.counters_known = false;
}

static void server_start(App* app) {
    (void)app;
    char err[256] = "";
    g_vc.srv = mocap_link_server_start(MOCAP_LINK_VCAM_PORT, "", err, sizeof err);
    if (!g_vc.srv) {
        snprintf(g_vc.msg, sizeof g_vc.msg, "%s", err);
        return;
    }
    g_vc.msg[0] = 0;
    mocap_link_local_addresses(g_vc.addresses, sizeof g_vc.addresses);
    g_vc.phone = -1;
    g_vc.viewed = false;
    g_vc.shots_sent = 0;
    g_vc.vs.active = true;
    g_vc.vs.rig.counters_known = false;
}

// The monitor's stills: one drawn through the camera at a time, handed to the phone's link thread when ready
static void monitor_tick(App* app, int ci) {
    if (g_vc.shot_active) {
        uint8_t* px = NULL;
        int w = 0, h = 0;
        char err[96];
        int r = app_viewshot_poll(app, &px, &w, &h, err, sizeof err);
        if (r == 0) return;
        g_vc.shot_active = false;
        if (r == 1 && g_vc.srv && g_vc.phone >= 0 &&
            mocap_link_phone_vcam_image(g_vc.srv, g_vc.phone, px, w, h, g_vc.monitor_quality))
            g_vc.shots_sent++;
        free(px);
        return;
    }
    if (!g_vc.monitor || ci < 0 || app_playblast_running(app) || app->anim_render) return;
    double now = tl_time_seconds();
    if (now - g_vc.shot_last < 1.0 / (g_vc.monitor_fps > 0 ? g_vc.monitor_fps : 15)) return;
    MocapPhoneInfo info;
    char err[96];
    // the last still is still waiting for the network: no new one (the phone's pace)
    if (g_vc.shots_sent && mocap_link_phone_info(g_vc.srv, g_vc.phone, &info) && info.vcam_images < g_vc.shots_sent) return;
    if (app_viewshot_start_camera(app, g_vc.monitor_size, ci, err, sizeof err)) {
        g_vc.shot_active = true;
        g_vc.shot_last = now;
    }
}

void app_vcam_tick(App* app) {
    static bool env_checked;
    if (!env_checked) { // TLENDER_VCAM_LISTEN=1: the window open and waiting for the phone from the start (tests on a device)
        env_checked = true;
        const char* e = getenv("TLENDER_VCAM_LISTEN");
        if (e && e[0] == '1') {
            ui_vcam_open(app);
            server_start(app);
        }
    }
    if (!g_vc.ready) return;
    if (!g_vc.srv) {
        if (g_vc.shot_active) monitor_tick(app, -1); // a still drawn before the stop: taken, so a capture can run again
        return;
    }
    Scene* s = &app->scene;
    VcamSession* vs = &g_vc.vs;
    vs->rig.set = g_vc.set;
    // the phone: the one moving it, else the first virtual camera that speaks
    VcamInput in;
    int serial = 0;
    bool got = g_vc.phone >= 0 && mocap_link_phone_vcam(g_vc.srv, g_vc.phone, &in, &serial);
    if (got) { // the same slot, but the phone that left and connected again is a new one
        MocapPhoneInfo pi;
        if (mocap_link_phone_info(g_vc.srv, g_vc.phone, &pi) && pi.connection != g_vc.phone_connection) got = false;
    }
    if (!got) {
        int n = mocap_link_phone_count(g_vc.srv);
        for (int i = 0; i < n && !got; i++)
            if (mocap_link_phone_vcam(g_vc.srv, i, &in, &serial)) {
                MocapPhoneInfo pi;
                g_vc.phone_connection = mocap_link_phone_info(g_vc.srv, i, &pi) ? pi.connection : 0;
                g_vc.phone = i;
                g_vc.serial = serial - 1;
                vs->rig.counters_known = false;
                vs->rig.attached = false; // from where the camera is now
                g_vc.shots_sent = 0;      // the monitor counts this phone's images (another one, or the same again)
                vs->active = true;        // a phone that connects takes the camera (a pause of the last one ends)
                got = true;
            }
    }
    double now = tl_time_seconds();
    double dt = g_vc.last_t > 0.0 ? now - g_vc.last_t : 0.0;
    g_vc.last_t = now;
    if (!got) {
        if (g_vc.shot_active) monitor_tick(app, -1);
        g_vc.phone = -1;
        if (vs->rec.on) take_end(app, true); // the phone left in the middle: what was recorded stays
        return;
    }
    int recenters = 0, records = 0, presses[VCB_COUNT];
    vcam_take_presses(&vs->rig, &in, &recenters, &records);
    vcam_take_buttons(&vs->rig, &in, presses);
    if (recenters) vcam_session_recenter(vs, s, &in);
    if (records & 1) {
        if (vs->rec.on) take_end(app, true);
        else take_begin(app);
    }
    if (presses[VCB_PLAY] & 1) {
        if (vs->rec.on && app->playing) take_end(app, true); // pausing ends the take (it keys the frames played)
        else app_toggle_play(app);
    }
    if (!app->playing && (presses[VCB_PREV_FRAME] || presses[VCB_NEXT_FRAME]))
        app_set_frame(app, s->frame_current + presses[VCB_NEXT_FRAME] - presses[VCB_PREV_FRAME]);
    for (int k = 0; k < presses[VCB_NEXT_CAMERA]; k++) { // the next camera of the scene (in the objects' order)
        int from = vs->camera >= 0 ? vs->camera : vs->target, next = -1;
        for (int i = 1; i <= s->object_count && next < 0; i++) {
            int o = ((from < 0 ? -1 : from) + i) % s->object_count;
            if (s->objects[o].type == OBJ_CAMERA && o != from) next = o;
        }
        if (next >= 0) {
            vs->target = next;
            app_set_status(app, TR("Câmera virtual: %s"), s->objects[next].name);
        }
    }
    if (presses[VCB_DOF] & 1) vcam_session_toggle_dof(vs, s);
    ImGuiIO* io = igGetIO_Nil();
    bool busy = app->view.modal != MODAL_NONE || app->walking || app->anim_render;
    if (vs->active && vs->camera >= 0 && !io->WantTextInput && !busy && igIsKeyPressed_Bool(ImGuiKey_Escape, false) &&
        !igIsPopupOpen_Str("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        session_cancel(app);
        return;
    }
    { // TLENDER_VCAM_LOG: why the phone moves nothing now (once a second)
        static double why_next;
        const char* why = busy ? "ocupado (G/R, Walk ou render)" : !vs->active ? "pausado (Esc ou Cancelar no PC)" : NULL;
        const char* lp = getenv("TLENDER_VCAM_LOG");
        if (why && lp && lp[0] && now >= why_next) {
            why_next = now + 1.0;
            FILE* f = fopen(lp, "a");
            if (f) {
                fprintf(f, "%.1f s: o celular não move a câmera: %s\n", now, why);
                fclose(f);
            }
        }
    }
    if (busy) { // G / R on the camera, the walk: theirs while they run
        if (g_vc.shot_active) monitor_tick(app, -1);
        return;
    }
    vec3 rig_before = vs->rig.pos;
    int cam_before = vs->camera;
    bool att_before = vs->rig.attached;
    float prev_before[3];
    memcpy(prev_before, vs->rig.prev_pos, sizeof prev_before);
    bool hp_before = vs->rig.has_prev_pos;
    int ci = vcam_session_apply(vs, s, &in, (float)dt);
    { // TLENDER_VCAM_LOG: a frame where the camera's target jumps more than 10 cm, with what came in
        static FILE* jl;
        static bool jl_tried;
        if (!jl_tried) {
            jl_tried = true;
            const char* lp = getenv("TLENDER_VCAM_LOG");
            if (lp && lp[0]) {
                char jp[1100];
                snprintf(jp, sizeof jp, "%s.saltos.txt", lp);
                jl = fopen(jp, "w");
            }
        }
        float jump = v3_len(v3_sub(vs->rig.pos, rig_before));
        if (jl && jump > 0.1f) {
            fprintf(jl, "%.3f s dt %.4f salto %.2f m: alvo %.2f %.2f %.2f -> %.2f %.2f %.2f | camera %d->%d preso %d->%d | seq %u fonte %d "
                        "pos ok %d celular %.3f %.3f %.3f anterior %d %.3f %.3f %.3f | move %.2f %.2f sobe %.2f vel %.2f | escala %.2f\n",
                    now, dt, jump, rig_before.x, rig_before.y, rig_before.z, vs->rig.pos.x, vs->rig.pos.y, vs->rig.pos.z, cam_before, ci,
                    att_before, vs->rig.attached, in.seq, in.q_source, in.pos_valid, in.pos[0], in.pos[1], in.pos[2], hp_before,
                    prev_before[0], prev_before[1], prev_before[2], in.move[0], in.move[1], in.lift, in.speed, vs->rig.set.pos_scale);
            fflush(jl);
        }
    }
    if (ci >= 0 && !g_vc.viewed) { // the 3D view films through it, as the VCam's screen
        g_vc.viewed = true;
        if (!app->view.camera_view && render_find_camera(s) == ci) app_view_camera(app);
    }
    if (vs->rec.on) {
        int r = vcam_session_record_tick(vs, s, app->playing);
        if (r == VCAM_REC_END) {
            if (strcmp(vs->err, "locked") == 0)
                app_set_status(app, TR("A camada '%s' está travada"), s->layers[vs->take_layer].name);
            take_end(app, true);
        }
    }
    monitor_tick(app, ci);
    { // TLENDER_VCAM_LOG=<file>: a line a second (tests on a device), with what happened in that second: the sticks'
      // largest push, the path the phone walked (ARCore) and the path the camera went
        static FILE* log;
        static bool log_tried;
        static double log_next;
        static float stick_max, ar_path, cam_path;
        static float last_ar[3], last_cam[3];
        static bool has_ar, has_cam;
        static int source_flips, last_source = -1;
        float push = fmaxf(fmaxf(fabsf(in.move[0]), fabsf(in.move[1])), fmaxf(fmaxf(fabsf(in.lift), fabsf(in.turn)), fabsf(in.tilt)));
        if (push > stick_max) stick_max = push;
        if (in.q_source != last_source) {
            if (last_source >= 0) source_flips++;
            last_source = in.q_source;
        }
        if (in.pos_valid) {
            if (has_ar)
                ar_path += sqrtf((in.pos[0] - last_ar[0]) * (in.pos[0] - last_ar[0]) + (in.pos[1] - last_ar[1]) * (in.pos[1] - last_ar[1]) +
                                 (in.pos[2] - last_ar[2]) * (in.pos[2] - last_ar[2]));
            memcpy(last_ar, in.pos, sizeof last_ar);
            has_ar = true;
        } else {
            has_ar = false;
        }
        if (ci >= 0) {
            vec3 cp = vs->rig.out_pos;
            if (has_cam)
                cam_path += sqrtf((cp.x - last_cam[0]) * (cp.x - last_cam[0]) + (cp.y - last_cam[1]) * (cp.y - last_cam[1]) +
                                  (cp.z - last_cam[2]) * (cp.z - last_cam[2]));
            last_cam[0] = cp.x, last_cam[1] = cp.y, last_cam[2] = cp.z;
            has_cam = true;
        }
        if (!log_tried) {
            log_tried = true;
            const char* lp = getenv("TLENDER_VCAM_LOG");
            log = lp && lp[0] ? fopen(lp, "w") : NULL;
        }
        if (log && now >= log_next && ci >= 0) {
            log_next = now + 1.0;
            MocapPhoneInfo info;
            memset(&info, 0, sizeof info);
            mocap_link_phone_info(g_vc.srv, g_vc.phone, &info);
            float q[4];
            mat4 r;
            mat4_decompose(object_matrix(&s->objects[ci]), NULL, &r, NULL);
            quat_from_mat4(r, q);
            vec3 f = vcam_rotate(q, v3(0, 0, -1));
            vec3 p = object_world_pos(&s->objects[ci]);
            fprintf(log, "%.1f s: %s (%s) %.0f msg/s sensor %d | %s direção %.1f° altura %.1f° pos %.2f %.2f %.2f lente %.0f | "
                         "quadro %d gravando %d | imagens %d (%.1f KB, %.1f ms) | move %.2f %.2f sobe %.2f gira %.2f inclina %.2f | "
                         "ARCore %d (fonte %d) celular em %.2f %.2f %.2f | foco %.2f f/%.1f desfoque %d | no segundo: joystick max %.2f, "
                         "celular andou %.2f m, câmera andou %.2f m, trocas de fonte %d, escala %.2f\n",
                    now, info.name, info.address, info.vcam_rate, in.q_valid, s->objects[ci].name,
                    vcam_heading(q) * (180.0f / TL_PI), asinf(clampf(f.z, -1, 1)) * (180.0f / TL_PI), p.x, p.y, p.z,
                    s->objects[ci].cam_lens_mm, s->frame_current, vs->rec.on, info.vcam_images, info.vcam_image_kb,
                    info.vcam_image_ms, in.move[0], in.move[1], in.lift, in.turn, in.tilt, in.pos_valid, in.q_source,
                    in.pos[0], in.pos[1], in.pos[2], s->objects[ci].cam.focus_distance, s->objects[ci].cam.fstop,
                    s->objects[ci].cam.use_dof, stick_max, ar_path, cam_path, source_flips, vs->rig.set.pos_scale);
            fflush(log);
            stick_max = ar_path = cam_path = 0.0f;
            source_flips = 0;
        }
    }
    VcamFeedback fb;
    memset(&fb, 0, sizeof fb);
    snprintf(fb.camera, sizeof fb.camera, "%s", ci >= 0 ? s->objects[ci].name : "");
    fb.lens_mm = ci >= 0 ? s->objects[ci].cam_lens_mm : 0.0f;
    fb.camera_serial = vs->camera_serial;
    fb.controlling = vs->active && ci >= 0;
    fb.recording = vs->rec.on;
    fb.playing = app->playing;
    fb.frame = s->frame_current;
    if (ci >= 0) {
        const Object* co = &s->objects[ci];
        fb.sensor_mm = camera_sensor_size(&co->cam);
        fb.focus_m = co->cam.focus_distance;
        fb.fstop = co->cam.fstop;
        fb.dof = co->cam.use_dof;
    }
    mocap_link_phone_vcam_feedback(g_vc.srv, g_vc.phone, &fb);
}

static void pc_panel(App* app, float sc, bool touch) {
    Scene* s = &app->scene;
    VcamSession* vs = &g_vc.vs;
    float bh = touch ? 40 * sc : 0;
    igTextWrapped("%s", TR("O celular vira a câmera virtual: girando o aparelho e com os controles da tela ele move a câmera que "
                           "está filmando a cena (não a vista). No Tlender Mobile: Janela > Câmera virtual (celular) > Controlar a "
                           "câmera do PC. O celular e o PC na mesma rede Wi-Fi."));
    if (!g_vc.srv) {
        if (igButton(TR("Esperar o celular"), V2(0, bh))) server_start(app);
    } else {
        if (igButton(TR("Desconectar"), V2(0, bh))) {
            server_stop(app);
            return;
        }
        igSameLine(0, 8 * sc);
        igTextDisabled(TR("Endereço: %s  porta %d"), g_vc.addresses[0] ? g_vc.addresses : "?", mocap_link_server_port(g_vc.srv));
        MocapPhoneInfo info;
        bool has = g_vc.phone >= 0 && mocap_link_phone_info(g_vc.srv, g_vc.phone, &info);
        if (has) {
            igText(TR("Celular: %s (%.0f mensagens/s)"), info.name[0] ? info.name : "?", info.vcam_rate);
            if (g_vc.monitor && info.vcam_images > 0)
                igTextDisabled(TR("Imagem no celular: %d enviadas, %.0f KB, %.1f ms para comprimir"), info.vcam_images, info.vcam_image_kb,
                               info.vcam_image_ms);
        }
        else
            igTextDisabled("%s", TR("Nenhum celular conectado ainda."));
    }
    if (g_vc.msg[0]) igTextColored(V4(1.0f, 0.45f, 0.4f, 1.0f), "%s", g_vc.msg);
    igSeparator();
    // the camera it moves
    const char* follow = TR("A que está filmando (segue os cortes)");
    igSetNextItemWidth(260 * sc);
    if (igBeginCombo(TR("Câmera alvo"), vs->target < 0 ? follow : obj_name(s, vs->target), 0)) {
        if (igSelectable_Bool(follow, vs->target < 0, 0, V2(0, 0))) vs->target = -1;
        for (int o = 0; o < s->object_count; o++) {
            if (s->objects[o].type != OBJ_CAMERA) continue;
            igPushID_Int(o);
            if (igSelectable_Bool(s->objects[o].name, vs->target == o, 0, V2(0, 0))) vs->target = o;
            igPopID();
        }
        igEndCombo();
    }
    if (vs->camera >= 0 && vs->camera < s->object_count)
        igText(vs->active ? TR("Movendo: %s (%.0f mm)") : TR("Pausada: %s (%.0f mm)"), s->objects[vs->camera].name,
               s->objects[vs->camera].cam_lens_mm);
    igSetNextItemWidth(200 * sc);
    igSliderFloat(TR("Sensibilidade"), &g_vc.set.sensitivity, 0.1f, 3.0f, "%.2f", 0);
    igSetNextItemWidth(200 * sc);
    igSliderFloat(TR("Suavização (s)"), &g_vc.set.smoothing, 0.0f, 1.0f, "%.2f", 0);
    igCheckbox(TR("Mostrar a imagem da câmera no celular"), &g_vc.monitor);
    if (g_vc.monitor && igCollapsingHeader_TreeNodeFlags(TR("Imagem no celular"), 0)) {
        igSetNextItemWidth(200 * sc);
        igSliderInt(TR("Tamanho (pixels)"), &g_vc.monitor_size, 240, 1280, "%d", 0);
        igSetNextItemWidth(200 * sc);
        igSliderInt(TR("Imagens por segundo"), &g_vc.monitor_fps, 2, 30, "%d", 0);
        igSetNextItemWidth(200 * sc);
        igSliderInt(TR("Qualidade (JPEG)"), &g_vc.monitor_quality, 20, 95, "%d", 0);
    }
    if (igCollapsingHeader_TreeNodeFlags(TR("Movimento"), 0)) {
        igSetNextItemWidth(200 * sc);
        igSliderFloat(TR("Andar (m/s)"), &g_vc.set.move_speed, 0.1f, 20.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
        igSetNextItemWidth(200 * sc);
        igSliderFloat(TR("Subir e descer (m/s)"), &g_vc.set.lift_speed, 0.1f, 10.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
        igSetNextItemWidth(200 * sc);
        float deg = g_vc.set.turn_speed * (180.0f / TL_PI);
        if (igSliderFloat(TR("Girar (graus/s)"), &deg, 5.0f, 360.0f, "%.0f", 0)) g_vc.set.turn_speed = deg * (TL_PI / 180.0f);
        igSetNextItemWidth(200 * sc);
        float tdeg = g_vc.set.tilt_speed * (180.0f / TL_PI);
        if (igSliderFloat(TR("Inclinar (graus/s)"), &tdeg, 5.0f, 180.0f, "%.0f", 0)) g_vc.set.tilt_speed = tdeg * (TL_PI / 180.0f);
        igCheckbox(TR("Usar a posição do celular (ARCore)"), &g_vc.set.use_position);
        igSetNextItemWidth(200 * sc);
        igSliderFloat(TR("Escala da posição"), &g_vc.set.pos_scale, 0.1f, 100.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
        igSetItemTooltip("%s", TR("Quanto 1 m do celular anda na cena (10: um passo vira dez metros, para cenários grandes)."));
        bool abs_tilt = g_vc.set.absolute_tilt;
        if (igCheckbox(TR("Inclinação do celular como está (horizonte absoluto)"), &abs_tilt)) {
            g_vc.set.absolute_tilt = abs_tilt;
            vs->rig.attached = false; // the reference again
        }
    }
    igSeparator();
    bool cam = vs->camera >= 0;
    igBeginDisabled(!cam);
    if (igButton(TR("Recentralizar"), V2(0, bh))) {
        VcamInput in;
        bool got = g_vc.srv && g_vc.phone >= 0 && mocap_link_phone_vcam(g_vc.srv, g_vc.phone, &in, NULL);
        vcam_session_recenter(vs, s, got ? &in : NULL);
    }
    igSameLine(0, 6 * sc);
    if (!vs->rec.on ? igButton(TR("Gravar"), V2(0, bh)) : igButton(TR("Parar de gravar"), V2(0, bh))) {
        if (vs->rec.on) take_end(app, true);
        else take_begin(app);
    }
    igSameLine(0, 6 * sc);
    if (igButton(TR("Manter"), V2(0, bh))) session_keep(app);
    igSameLine(0, 6 * sc);
    if (igButton(TR("Cancelar (Esc)"), V2(0, bh))) session_cancel(app);
    igEndDisabled();
    if (!vs->active && g_vc.srv) {
        igSameLine(0, 6 * sc);
        if (igButton(TR("Retomar"), V2(0, bh))) {
            vs->active = true;
            vs->rig.attached = false;
        }
    }
    if (vs->rec.on) igTextColored(V4(1.0f, 0.35f, 0.3f, 1.0f), TR("Gravando: %d quadro(s)"), vs->rec.keyed);
    igTextDisabled("%s", TR("Gravar toca a animação e grava keys na câmera a cada quadro, até parar ou voltar ao começo. "
                            "Cancelar ou Esc devolve a câmera como estava."));
}

// --- The phone's side ---------------------------------------------------------------------------------------------

static void device_name(char* out, size_t cap) {
#ifdef __ANDROID__
    char model[PROP_VALUE_MAX] = "";
    __system_property_get("ro.product.model", model);
    snprintf(out, cap, "%s", model[0] ? model : "Tlender Mobile");
#else
    const char* h = getenv("COMPUTERNAME");
    snprintf(out, cap, "%s", h ? h : "PC");
#endif
}

static void client_stop(void) {
    if (g_vc.client) mocap_link_client_stop(g_vc.client);
    g_vc.client = NULL;
    if (g_vc.sensor) vcam_sensor_close(g_vc.sensor);
    g_vc.sensor = NULL;
    g_vc.sensor_tried = false;
    platform_touch_raw_mode(false);
    free(g_vc.mon_img.texels);
    g_vc.mon_img.texels = NULL;
    g_vc.mon_img.width = g_vc.mon_img.height = 0;
    g_vc.mon_serial = 0;
    if (g_vc.ar) vcam_ar_close(g_vc.ar);
    g_vc.ar = NULL;
    g_vc.ar_tried = false;
    g_vc.ar_msg[0] = 0;
    for (int c = 0; c < VCC_COUNT; c++) g_vc.ctl[c].id = -1;
    g_vc.ctl_install.id = -1;
}

static void client_start(void) {
    char err[256] = "", dev[64];
    device_name(dev, sizeof dev);
    g_vc.client = mocap_link_vcam_start(g_vc.host, g_vc.port, dev, err, sizeof err);
    if (!g_vc.client) {
        snprintf(g_vc.msg, sizeof g_vc.msg, "%s", err);
        return;
    }
    g_vc.msg[0] = 0;
    memset(&g_vc.in, 0, sizeof g_vc.in);
    quat_identity(g_vc.in.q);
    g_vc.fb_seen = false;
    g_vc.prev_n = 0;
}

static void client_panel(App* app, float sc, bool touch) {
    (void)app;
    float bh = touch ? 44 * sc : 0;
    igTextWrapped("%s", TR("Este aparelho controla a câmera da cena do PC: o PC precisa estar em Janela > Câmera virtual (celular) > "
                           "Esperar o celular."));
    igSetNextItemWidth(170 * sc);
    igInputText(TR("Endereço do PC"), g_vc.host, sizeof g_vc.host, 0, NULL, NULL);
    igSameLine(0, 6 * sc);
    igSetNextItemWidth(90 * sc);
    igInputInt(TR("Porta"), &g_vc.port, 0, 0, 0);
    if (igButton(TR("Procurar PCs na rede"), V2(0, bh))) {
        MocapLinkPeer peers[4];
        int n = mocap_link_discover(NULL, MOCAP_LINK_VCAM_PORT, peers, 4, 1.5);
        if (n > 0) {
            snprintf(g_vc.host, sizeof g_vc.host, "%s", peers[0].address);
            g_vc.port = peers[0].port;
        } else {
            snprintf(g_vc.msg, sizeof g_vc.msg, "%s", TR("Nenhum PC respondeu na rede."));
        }
    }
    igSameLine(0, 6 * sc);
    igBeginDisabled(!g_vc.host[0]);
    if (igButton(TR("Controlar a câmera do PC"), V2(0, bh))) client_start();
    igEndDisabled();
}

// The fingers now (the mouse on the PC, as one finger)
static int pointers(int* ids, float* xy) {
    int n = platform_touch_points(ids, xy, MAX_PTRS);
    if (n == 0 && igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
        ImGuiIO* io = igGetIO_Nil();
        ids[0] = 1000;
        xy[0] = io->MousePos.x;
        xy[1] = io->MousePos.y;
        n = 1;
    }
    return n;
}

static bool in_rect(float x, float y, float x0, float y0, float x1, float y1) { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }

// A control follows its finger; a new finger inside the area takes a free control. Returns true while held.
static bool ctl_update(Ctl* c, const int* ids, const float* xy, int n, bool* fresh, float x0, float y0, float x1,
                       float y1, bool* released) {
    *released = false;
    if (c->id >= 0) {
        int k = -1;
        for (int i = 0; i < n; i++)
            if (ids[i] == c->id) k = i;
        if (k < 0) {
            c->id = -1;
            *released = true;
            return false;
        }
        c->x = xy[k * 2];
        c->y = xy[k * 2 + 1];
        c->inside = in_rect(c->x, c->y, x0, y0, x1, y1);
        return true;
    }
    for (int i = 0; i < n; i++)
        if (fresh[i] && in_rect(xy[i * 2], xy[i * 2 + 1], x0, y0, x1, y1)) {
            fresh[i] = false; // this finger is this control's: no other one takes it
            c->id = ids[i];
            c->x = xy[i * 2];
            c->y = xy[i * 2 + 1];
            c->inside = true;
            return true;
        }
    return false;
}

static float dead(float v) {
    float a = fabsf(v);
    if (a < 0.08f) return 0.0f;
    return copysignf((fminf(a, 1.0f) - 0.08f) / 0.92f, v);
}

// What the camera films, behind the controls: the whole image on the screen (bars on the sides that are left)
static void monitor_draw(App* app, ImDrawList* dl, float W, float H) {
    if (mocap_link_client_vcam_image(g_vc.client, &g_vc.mon_rgba, &g_vc.mon_w, &g_vc.mon_h, &g_vc.mon_serial)) {
        TlImage* img = &g_vc.mon_img;
        int w = g_vc.mon_w, h = g_vc.mon_h;
        if (img->width != w || img->height != h || !img->texels) {
            free(img->texels);
            img->texels = malloc((size_t)w * h * 4);
            img->width = w;
            img->height = h;
        }
        if (img->texels) {
            for (int y = 0; y < h; y++) // the texture's rows go from the bottom
                memcpy(img->texels + (size_t)(h - 1 - y) * w, g_vc.mon_rgba + (size_t)y * w * 4, (size_t)w * 4);
            snprintf(img->path, sizeof img->path, "vcam://monitor");
            img->revision = ++g_vc.mon_rev;
        }
    }
    TlImage* img = &g_vc.mon_img;
    if (!img->texels || img->width <= 0 || img->height <= 0) return;
    int tw = 0, th = 0;
    VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, img, &tw, &th);
    if (!set) return;
    float k = fminf(W / (float)img->width, H / (float)img->height), iw = img->width * k, ih = img->height * k;
    float x0 = (W - iw) * 0.5f, y0 = (H - ih) * 0.5f;
    ImTextureRef_c ref;
    ref._TexData = NULL;
    ref._TexID = (ImTextureID)(uintptr_t)set;
    ImDrawList_AddImage(dl, ref, V2(x0, y0), V2(x0 + iw, y0 + ih), V2(0, 1), V2(1, 0), 0xFFFFFFFF);
}

// --- The controls' layout: the phone's preferences (vcam_controles.ini next to userpref.ini) -----------------------

static void layout_path(char* out, size_t cap) {
    char dir[1024];
    if (!prefs_dir(dir, sizeof dir)) dir[0] = 0;
    snprintf(out, cap, "%s%svcam_controles.ini", dir, dir[0] ? "/" : "");
}

static void layout_load(void) {
    vcam_layout_default(&g_vc.layout);
    char path[1100];
    layout_path(path, sizeof path);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    buf[n] = 0;
    fclose(f);
    vcam_layout_read(&g_vc.layout, buf);
}

static void layout_save(void) {
    char path[1100], buf[4096];
    layout_path(path, sizeof path);
    int n = vcam_layout_write(&g_vc.layout, buf, (int)sizeof buf);
    FILE* f = tl_fopen(path, "wb");
    if (!f) return;
    fwrite(buf, 1, (size_t)n, f);
    fclose(f);
}

static const char* const k_ctl_names[VCC_COUNT] = { N_("Joystick esquerdo"), N_("Joystick direito"), N_("Zoom"), N_("Foco"),
                                                    N_("Abertura (f)"), N_("Velocidade"), N_("Recentralizar"), N_("Gravar"),
                                                    N_("Tocar / pausar"), N_("Quadro anterior"), N_("Próximo quadro"),
                                                    N_("Próxima câmera"), N_("Profundidade de campo"), N_("Sair") };
static const char* const k_stick_fns[VSF_COUNT] = { N_("Andar"), N_("Subir e girar"), N_("Girar e inclinar"), N_("Subir e para os lados") };

// A color with the controls' opacity
static ImU32 ca(int r, int g, int b, int a) { return COL32(r, g, b, (int)(a * g_vc.layout.opacity)); }

typedef struct CtlBox {
    float x0, y0, x1, y1;
} CtlBox;

static bool is_slider(int c) { return c == VCC_ZOOM || c == VCC_FOCUS || c == VCC_FSTOP || c == VCC_SPEED; }

// Where a control is on a W x H screen (its touch area)
static void ctl_box(int c, float W, float H, float sc, CtlBox* b) {
    const VcamPlace* p = &g_vc.layout.c[c];
    float u = fminf(W, H), k = p->size, hw, hh;
    float bw = fmaxf(u * 0.24f, 110 * sc), bh = fmaxf(u * 0.11f, 48 * sc);
    if (c == VCC_STICK_L || c == VCC_STICK_R) {
        hw = hh = u * 0.17f * 1.3f * k;
    } else if (is_slider(c)) {
        hw = W * 0.25f * k;
        hh = fmaxf(u * 0.05f, 22 * sc) * 1.25f * k;
    } else if (c == VCC_EXIT) {
        hw = bw * 0.35f * k;
        hh = bh * 0.4f * k;
    } else {
        hw = bw * 0.5f * k;
        hh = bh * 0.5f * k;
    }
    float cx = p->x * W, cy = p->y * H;
    b->x0 = cx - hw;
    b->x1 = cx + hw;
    b->y0 = cy - hh;
    b->y1 = cy + hh;
}

// A stick in its box: its position (x right, y up; -1..1, with a dead zone) out
static void stick(ImDrawList* dl, Ctl* c, const CtlBox* b, const int* ids, const float* xy, int n, bool* fresh,
                  bool live, float out[2], const char* label) {
    float cx = (b->x0 + b->x1) * 0.5f, cy = (b->y0 + b->y1) * 0.5f, r = (b->x1 - b->x0) * 0.5f / 1.3f;
    bool rel, held = live && ctl_update(c, ids, xy, n, fresh, b->x0, b->y0, b->x1, b->y1, &rel);
    float dx = 0, dy = 0;
    if (held) {
        dx = (c->x - cx) / r;
        dy = (c->y - cy) / r;
        float l = sqrtf(dx * dx + dy * dy);
        if (l > 1.0f) {
            dx /= l;
            dy /= l;
        }
    }
    out[0] = dead(dx);
    out[1] = dead(-dy);
    ImDrawList_AddCircleFilled(dl, V2(cx, cy), r, ca(255, 255, 255, 34), 48);
    ImDrawList_AddCircle(dl, V2(cx, cy), r, ca(255, 255, 255, 110), 48, 2.0f);
    ImDrawList_AddCircleFilled(dl, V2(cx + dx * r, cy + dy * r), r * 0.36f, held ? ca(120, 190, 255, 230) : ca(255, 255, 255, 140), 32);
    ImVec2_c ts = igCalcTextSize(label, NULL, false, -1);
    ImDrawList_AddText_Vec2(dl, V2(cx - ts.x * 0.5f, cy - r - ts.y - 6), ca(235, 235, 235, 230), label, NULL);
}

// A button in its box: fires when the finger that pressed it leaves it while on it
static bool tap_box(ImDrawList* dl, Ctl* c, const CtlBox* b, const int* ids, const float* xy, int n, bool* fresh, bool live,
                    const char* label, ImU32 fill) {
    bool rel = false, held = live && ctl_update(c, ids, xy, n, fresh, b->x0, b->y0, b->x1, b->y1, &rel);
    bool fired = rel && c->inside;
    if (rel) c->inside = false;
    ImDrawList_AddRectFilled(dl, V2(b->x0, b->y0), V2(b->x1, b->y1), held && c->inside ? ca(255, 255, 255, 110) : fill, 10.0f, 0);
    ImVec2_c ts = igCalcTextSize(label, NULL, false, -1);
    ImDrawList_AddText_Vec2(dl, V2((b->x0 + b->x1 - ts.x) * 0.5f, (b->y0 + b->y1 - ts.y) * 0.5f), ca(255, 255, 255, 250), label, NULL);
    return fired;
}

// A slider in its box: *t (0..1) follows the finger; true while held
static bool slide_box(ImDrawList* dl, Ctl* c, const CtlBox* b, const int* ids, const float* xy, int n, bool* fresh,
                      bool live, float* t, const char* label) {
    float hh = (b->y1 - b->y0) / 3.0f, cy = (b->y0 + b->y1) * 0.5f + hh * 0.4f, x0 = b->x0 + hh, x1 = b->x1 - hh;
    bool rel, held = live && ctl_update(c, ids, xy, n, fresh, b->x0, b->y0, b->x1, b->y1, &rel);
    if (held) *t = clampf((c->x - x0) / (x1 - x0), 0.0f, 1.0f);
    ImDrawList_AddRectFilled(dl, V2(x0, cy - 3), V2(x1, cy + 3), ca(255, 255, 255, 90), 3.0f, 0);
    ImDrawList_AddCircleFilled(dl, V2(x0 + *t * (x1 - x0), cy), hh * 0.75f, held ? ca(120, 190, 255, 230) : ca(235, 235, 235, 210), 24);
    ImDrawList_AddText_Vec2(dl, V2(x0, cy - hh - igGetFontSize()), ca(235, 235, 235, 240), label, NULL);
    return held;
}

static float log_t(float v, float lo, float hi) { return clampf(logf(fmaxf(v, lo) / lo) / logf(hi / lo), 0.0f, 1.0f); }
static float log_v(float t, float lo, float hi) { return lo * powf(hi / lo, clampf(t, 0.0f, 1.0f)); }
#define FOV_LO 5.0f
#define FOV_HI 120.0f

// The controller over the whole screen: while connected to a PC, or while its controls are being placed (editing)
static void controller_screen(App* app) {
    ImGuiIO* io = igGetIO_Nil();
    float W = io->DisplaySize.x, H = io->DisplaySize.y, sc = app->ui_scale;
    VcamLayout* L = &g_vc.layout;
    bool editing = g_vc.editing;
    platform_touch_raw_mode(true);
    double now = tl_time_seconds();
    if (now >= g_vc.rotation_t) {
        g_vc.rotation = vcam_display_rotation();
        g_vc.rotation_t = now + 0.5;
    }
    if (!editing) {
        if (!g_vc.sensor && !g_vc.sensor_tried) {
            g_vc.sensor_tried = true;
            char err[64];
            g_vc.sensor = vcam_sensor_open(err, sizeof err);
        }
        if (L->use_position && !g_vc.ar && !g_vc.ar_tried) { // the position: ARCore on its own thread
            g_vc.ar_tried = true;
            g_vc.ar = vcam_ar_open(g_vc.ar_msg, sizeof g_vc.ar_msg);
        }
        if (g_vc.ar)
            vcam_ar_set_display(g_vc.ar, g_vc.rotation, (int)(W * io->DisplayFramebufferScale.x), (int)(H * io->DisplayFramebufferScale.y));
        VcamFeedback fb;
        if (mocap_link_client_vcam_feedback(g_vc.client, &fb)) {
            if (!g_vc.fb_seen || fb.camera_serial != g_vc.fb_serial) { // another camera: the sliders show its values
                if (fb.lens_mm > 0.0f) g_vc.lens_ui = fb.lens_mm;
                if (fb.focus_m > 0.0f) g_vc.focus_ui = fb.focus_m;
                if (fb.fstop > 0.0f) g_vc.fstop_ui = fb.fstop;
                g_vc.fb_serial = fb.camera_serial;
            }
            g_vc.fb_seen = true;
            g_vc.fb = fb;
        }
    }
    igSetNextWindowPos(V2(0, 0), ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(V2(W, H), ImGuiCond_Always);
    igBegin("##vcam_controller", NULL,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav);
    // drawn over everything (the areas, the menus and the touch bar are drawn later and would cover it); the window
    // only keeps the mouse (the PC) away from what is under it
    ImDrawList* dl = igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
    ImDrawList_AddRectFilled(dl, V2(0, 0), V2(W, H), COL32(18, 20, 24, 255), 0, 0);
    if (!editing) monitor_draw(app, dl, W, H);
    int ids[MAX_PTRS];
    float xy[MAX_PTRS * 2];
    int n = pointers(ids, xy);
    bool fresh[MAX_PTRS];
    for (int i = 0; i < n; i++) {
        fresh[i] = true;
        for (int k = 0; k < g_vc.prev_n; k++)
            if (g_vc.prev_ids[k] == ids[i]) fresh[i] = false;
    }
    float pad = 14 * sc;
    // the editing of the places: a finger takes the control under it and moves it
    if (editing) {
        bool down = false;
        for (int i = 0; i < n; i++)
            if (ids[i] == g_vc.drag_id) {
                VcamPlace* p = &L->c[g_vc.drag_ctl];
                p->x = clampf((xy[i * 2] - g_vc.drag_dx) / W, 0.02f, 0.98f);
                p->y = clampf((xy[i * 2 + 1] - g_vc.drag_dy) / H, 0.02f, 0.98f);
                down = true;
            }
        if (!down) g_vc.drag_id = -1;
        for (int i = 0; i < n && g_vc.drag_id < 0; i++) {
            if (!fresh[i] || xy[i * 2 + 1] < pad * 2 + igGetFontSize() * 2.4f) continue; // the bar's buttons
            for (int c = VCC_COUNT - 1; c >= 0; c--) { // the one drawn last is on top
                if (!L->c[c].shown) continue;
                CtlBox b;
                ctl_box(c, W, H, sc, &b);
                if (!in_rect(xy[i * 2], xy[i * 2 + 1], b.x0, b.y0, b.x1, b.y1)) continue;
                g_vc.drag_id = ids[i];
                g_vc.drag_ctl = c;
                g_vc.drag_dx = xy[i * 2] - L->c[c].x * W;
                g_vc.drag_dy = xy[i * 2 + 1] - L->c[c].y * H;
                break;
            }
        }
    }
    // the state at the top
    char st[160] = "";
    int state = g_vc.client ? mocap_link_client_state(g_vc.client, st, sizeof st) : MOCAP_CLIENT_CONNECTED;
    char line[256], line2[256];
    if (editing)
        snprintf(line, sizeof line, "%s", TR("Arraste cada controle para onde quiser. O tamanho e quais aparecem: Preferências > Câmera virtual."));
    else if (g_vc.fb_seen && g_vc.fb.camera[0])
        snprintf(line, sizeof line, g_vc.fb.controlling ? TR("Câmera: %s   %.0f mm   quadro %d") : TR("Câmera: %s   %.0f mm   quadro %d (pausada no PC)"),
                 g_vc.fb.camera, g_vc.fb.lens_mm, g_vc.fb.frame);
    else
        snprintf(line, sizeof line, "%s", st);
    int ar_state = g_vc.ar ? vcam_ar_state(g_vc.ar, g_vc.ar_msg, sizeof g_vc.ar_msg) : VAR_ERROR;
    if (editing) line2[0] = 0;
    else if (L->use_position && (g_vc.ar || g_vc.ar_msg[0])) snprintf(line2, sizeof line2, "%s", g_vc.ar_msg);
    else snprintf(line2, sizeof line2, "%s", g_vc.sensor ? vcam_sensor_name(g_vc.sensor) : TR("Sem sensor de rotação: só os controles movem a câmera"));
    ImDrawList_AddRectFilled(dl, V2(0, 0), V2(W, pad * 2 + igGetFontSize() * 2.4f), COL32(0, 0, 0, 120), 0, 0);
    ImDrawList_AddText_Vec2(dl, V2(pad, pad), COL32(235, 235, 235, 255), line, NULL);
    ImDrawList_AddText_Vec2(dl, V2(pad, pad + igGetFontSize() * 1.4f), ar_state == VAR_TRACKING ? COL32(140, 220, 150, 255) : COL32(160, 160, 160, 255),
                            line2, NULL);
    if (!editing && g_vc.fb.recording && fmod(now, 1.0) < 0.6)
        ImDrawList_AddCircleFilled(dl, V2(W * 0.5f, pad + 10 * sc), 9 * sc, COL32(230, 50, 40, 255), 24);
    bool live = !editing;
    float sv[2][2] = { { 0, 0 }, { 0, 0 } };
    bool exit = false;
    VcamInput* in = &g_vc.in;
    float sensor = g_vc.fb.sensor_mm > 0.0f ? g_vc.fb.sensor_mm : 36.0f;
    for (int c = 0; c < VCC_COUNT; c++) {
        if (!L->c[c].shown) continue;
        if (editing && c == VCC_EXIT) continue; // the editing has its own way out
        CtlBox b;
        ctl_box(c, W, H, sc, &b);
        Ctl* k = &g_vc.ctl[c];
        char label[96];
        float t;
        switch (c) {
        case VCC_STICK_L:
        case VCC_STICK_R: {
            int side = c == VCC_STICK_L ? 0 : 1;
            int fn = L->stick_fn[side];
            stick(dl, k, &b, ids, xy, n, fresh, live, sv[side], TR(k_stick_fns[fn >= 0 && fn < VSF_COUNT ? fn : 0]));
            break;
        }
        case VCC_ZOOM:
            if (L->zoom_unit == VZU_FOV) {
                float fov = vcam_fov_deg(g_vc.lens_ui, sensor);
                t = clampf((FOV_HI - fov) / (FOV_HI - FOV_LO), 0.0f, 1.0f); // to the right: closer, as the lens
                snprintf(label, sizeof label, TR("FOV: %.1f°"), fov);
                if (slide_box(dl, k, &b, ids, xy, n, fresh, live, &t, label))
                    g_vc.lens_ui = vcam_lens_from_fov_deg(FOV_HI - t * (FOV_HI - FOV_LO), sensor);
            } else {
                t = vcam_slider_from_lens(g_vc.lens_ui, LENS_LO, LENS_HI);
                snprintf(label, sizeof label, TR("Zoom: %.0f mm"), g_vc.lens_ui);
                if (slide_box(dl, k, &b, ids, xy, n, fresh, live, &t, label)) g_vc.lens_ui = vcam_lens_from_slider(t, LENS_LO, LENS_HI);
            }
            break;
        case VCC_FOCUS:
            t = log_t(g_vc.focus_ui, 0.1f, 100.0f);
            snprintf(label, sizeof label, TR("Foco: %.2f m"), g_vc.focus_ui);
            if (slide_box(dl, k, &b, ids, xy, n, fresh, live, &t, label)) g_vc.focus_ui = log_v(t, 0.1f, 100.0f);
            break;
        case VCC_FSTOP:
            t = log_t(g_vc.fstop_ui, 0.95f, 22.0f);
            snprintf(label, sizeof label, TR("Abertura: f/%.1f"), g_vc.fstop_ui);
            if (slide_box(dl, k, &b, ids, xy, n, fresh, live, &t, label)) g_vc.fstop_ui = log_v(t, 0.95f, 22.0f);
            break;
        case VCC_SPEED:
            t = log_t(g_vc.speed_ui, 0.1f, 4.0f);
            snprintf(label, sizeof label, TR("Velocidade: %.1fx"), g_vc.speed_ui);
            if (slide_box(dl, k, &b, ids, xy, n, fresh, live, &t, label)) g_vc.speed_ui = log_v(t, 0.1f, 4.0f);
            break;
        case VCC_RECENTER:
            if (tap_box(dl, k, &b, ids, xy, n, fresh, live, TR("Recentralizar"), ca(60, 90, 140, 235))) in->recenter++;
            break;
        case VCC_RECORD:
            if (tap_box(dl, k, &b, ids, xy, n, fresh, live, g_vc.fb.recording ? TR("Parar") : TR("Gravar"),
                        g_vc.fb.recording ? ca(200, 40, 35, 245) : ca(140, 40, 35, 235)))
                in->record++;
            break;
        case VCC_PLAY:
            if (tap_box(dl, k, &b, ids, xy, n, fresh, live, g_vc.fb.playing ? TR("Pausar") : TR("Tocar"), ca(60, 70, 80, 235)))
                in->buttons[VCB_PLAY]++;
            break;
        case VCC_PREV_FRAME:
            if (tap_box(dl, k, &b, ids, xy, n, fresh, live, TR("< Quadro"), ca(60, 70, 80, 235))) in->buttons[VCB_PREV_FRAME]++;
            break;
        case VCC_NEXT_FRAME:
            if (tap_box(dl, k, &b, ids, xy, n, fresh, live, TR("Quadro >"), ca(60, 70, 80, 235))) in->buttons[VCB_NEXT_FRAME]++;
            break;
        case VCC_NEXT_CAMERA:
            if (tap_box(dl, k, &b, ids, xy, n, fresh, live, TR("Próxima câmera"), ca(70, 80, 60, 235))) in->buttons[VCB_NEXT_CAMERA]++;
            break;
        case VCC_DOF:
            if (tap_box(dl, k, &b, ids, xy, n, fresh, live, g_vc.fb.dof ? TR("Desfoque: ligado") : TR("Desfoque: desligado"),
                        g_vc.fb.dof ? ca(80, 110, 70, 235) : ca(60, 70, 80, 235)))
                in->buttons[VCB_DOF]++;
            break;
        case VCC_EXIT:
            exit = tap_box(dl, k, &b, ids, xy, n, fresh, live, TR("Sair"), ca(70, 70, 76, 235));
            break;
        default: break;
        }
        if (editing) // what can be moved
            ImDrawList_AddRect(dl, V2(b.x0, b.y0), V2(b.x1, b.y1), g_vc.drag_ctl == c && g_vc.drag_id >= 0 ? COL32(120, 190, 255, 255) : COL32(255, 210, 90, 200),
                               6.0f, 2.0f, 0); // cimgui: the thickness before the flags
    }
    // ARCore missing: the way to install it
    if (!editing && ar_state == VAR_NEEDS_INSTALL) {
        CtlBox b = { W * 0.5f - 160 * sc, pad * 2 + igGetFontSize() * 2.6f, W * 0.5f + 160 * sc, pad * 2 + igGetFontSize() * 2.6f + 44 * sc };
        if (tap_box(dl, &g_vc.ctl_install, &b, ids, xy, n, fresh, true, TR("Instalar o ARCore (Play Store)"), COL32(60, 90, 140, 240)))
            vcam_ar_install();
    }
    bool done = false, reset = false;
    if (editing) {
        // in the bar at the top, on the right (no control lives there while editing: the drag skips the bar)
        float bw = 150 * sc, bh = igGetFontSize() * 2.4f, y0 = pad * 0.5f;
        CtlBox bd = { W - pad - bw, y0, W - pad, y0 + bh }, br = { W - pad - 2 * bw - 10 * sc, y0, W - pad - bw - 10 * sc, y0 + bh };
        done = tap_box(dl, &g_vc.ctl_done, &bd, ids, xy, n, fresh, true, TR("Pronto"), COL32(60, 120, 70, 240));
        reset = tap_box(dl, &g_vc.ctl_reset, &br, ids, xy, n, fresh, true, TR("Padrão"), COL32(90, 70, 60, 240));
    }
    igEnd();
    g_vc.prev_n = n;
    memcpy(g_vc.prev_ids, ids, sizeof(int) * (size_t)n);
    if (editing) {
        if (reset) {
            VcamLayout d;
            vcam_layout_default(&d);
            for (int c = 0; c < VCC_COUNT; c++) {
                L->c[c].x = d.c[c].x;
                L->c[c].y = d.c[c].y;
            }
        }
        if (done) {
            layout_save();
            g_vc.editing = false;
            platform_touch_raw_mode(false);
            for (int c = 0; c < VCC_COUNT; c++) g_vc.ctl[c].id = -1;
        }
        return;
    }
    // what goes to the PC
    in->seq++;
    in->time = now;
    float aq[4], ap[3];
    if (g_vc.ar && vcam_ar_read(g_vc.ar, aq, ap)) { // ARCore tracks: its pose (the screen's frame) and position
        memcpy(in->q, aq, sizeof aq);
        memcpy(in->pos, ap, sizeof ap);
        in->q_valid = true;
        in->pos_valid = true;
        in->q_source = 1;
    } else {
        float dq[4];
        in->q_valid = g_vc.sensor && vcam_sensor_read(g_vc.sensor, dq, NULL);
        if (in->q_valid) vcam_screen_quat(dq, g_vc.rotation, in->q);
        in->pos_valid = false;
        in->q_source = 0;
    }
    in->move[0] = in->move[1] = in->lift = in->turn = in->tilt = 0.0f;
    for (int side = 0; side < 2; side++)
        if (L->c[side == 0 ? VCC_STICK_L : VCC_STICK_R].shown) vcam_stick_apply(L->stick_fn[side], sv[side][0], sv[side][1], in);
    in->lens_mm = L->c[VCC_ZOOM].shown ? g_vc.lens_ui : 0.0f;
    in->focus_m = L->c[VCC_FOCUS].shown ? g_vc.focus_ui : 0.0f;
    in->fstop = L->c[VCC_FSTOP].shown ? g_vc.fstop_ui : 0.0f;
    in->speed = L->c[VCC_SPEED].shown ? g_vc.speed_ui : 1.0f;
    mocap_link_client_vcam_input(g_vc.client, in);
    if (exit || state == MOCAP_CLIENT_CLOSED || state == MOCAP_CLIENT_ERROR) {
        if (state == MOCAP_CLIENT_ERROR || state == MOCAP_CLIENT_CLOSED) snprintf(g_vc.msg, sizeof g_vc.msg, "%s", st);
        client_stop();
    }
}

// Preferences > Câmera virtual: the phone's controls (which ones, their size, what the sticks do, the zoom's unit, the
// position) and their places on the screen
void ui_vcam_prefs(App* app) {
    ensure_ready();
    VcamLayout* L = &g_vc.layout;
    float sc = app->ui_scale;
    bool ch = false;
    igTextWrapped("%s", TR("Os controles do celular quando ele move a câmera do PC (Janela > Câmera virtual (celular)). Cada um pode "
                           "aparecer ou não, ter outro tamanho e ficar em outro lugar da tela."));
    if (igButton(TR("Editar posições na tela"), V2(0, 0))) {
        g_vc.editing = true;
        g_vc.drag_id = -1;
    }
    igSameLine(0, 6 * sc);
    if (igButton(TR("Restaurar o padrão"), V2(0, 0))) {
        vcam_layout_default(L);
        ch = true;
    }
    igSeparator();
    for (int side = 0; side < 2; side++) {
        igPushID_Int(100 + side);
        igSetNextItemWidth(200 * sc);
        int fn = L->stick_fn[side];
        if (igBeginCombo(side == 0 ? TR("Joystick esquerdo") : TR("Joystick direito"), TR(k_stick_fns[fn]), 0)) {
            for (int f = 0; f < VSF_COUNT; f++)
                if (igSelectable_Bool(TR(k_stick_fns[f]), f == fn, 0, V2(0, 0))) {
                    L->stick_fn[side] = f;
                    ch = true;
                }
            igEndCombo();
        }
        igPopID();
    }
    if (igButton(TR("Trocar os joysticks de lado"), V2(0, 0))) {
        vcam_layout_swap_sticks(L);
        ch = true;
    }
    static const char* const units[VZU_COUNT] = { N_("Distância focal (mm)"), N_("Campo de visão (FOV, graus)") };
    igSetNextItemWidth(200 * sc);
    if (igBeginCombo(TR("Zoom em"), TR(units[L->zoom_unit]), 0)) {
        for (int z = 0; z < VZU_COUNT; z++)
            if (igSelectable_Bool(TR(units[z]), z == L->zoom_unit, 0, V2(0, 0))) {
                L->zoom_unit = z;
                ch = true;
            }
        igEndCombo();
    }
    if (igCheckbox(TR("Usar a posição do celular (ARCore)"), &L->use_position)) ch = true;
    igSetItemTooltip("%s", TR("Andar com o celular anda com a câmera (precisa do app \"Google Play Services para RA\"). Desligado: só a "
                              "rotação, e os joysticks movem."));
    igSetNextItemWidth(200 * sc);
    if (igSliderFloat(TR("Opacidade dos controles"), &L->opacity, 0.2f, 1.0f, "%.2f", 0)) ch = true;
    igSeparator();
    if (igBeginTable("##vcamctl", 3, ImGuiTableFlags_SizingStretchProp, V2(0, 0), 0)) {
        for (int c = 0; c < VCC_COUNT; c++) {
            igPushID_Int(c);
            igTableNextRow(0, 0);
            igTableNextColumn();
            igBeginDisabled(c == VCC_EXIT);
            if (igCheckbox(TR(k_ctl_names[c]), &L->c[c].shown)) ch = true;
            igEndDisabled();
            igTableNextColumn();
            igSetNextItemWidth(140 * sc);
            if (igSliderFloat(TR("Tamanho"), &L->c[c].size, 0.5f, 2.0f, "%.2f", 0)) ch = true;
            igPopID();
        }
        igEndTable();
    }
    if (ch) layout_save();
}

void ui_vcam_draw(App* app) {
    if (!g_vc.ready) return;
    if (g_vc.client || g_vc.editing) { // the phone controls a PC (or its controls are being placed): the controller
        controller_screen(app);
        return;
    }
    if (!g_vc.open) return;
    float sc = app->ui_scale;
    bool touch = touch_ui(app);
    igSetNextWindowSize(V2(500.0f * sc, 460.0f * sc), ImGuiCond_FirstUseEver);
    bool open = true;
    if (igBegin(TR("Câmera virtual (celular)"), &open, ImGuiWindowFlags_NoCollapse)) {
#ifdef __ANDROID__
        client_panel(app, sc, touch);
        if (g_vc.msg[0] && !g_vc.srv) igTextColored(V4(1.0f, 0.45f, 0.4f, 1.0f), "%s", g_vc.msg);
        if (igCollapsingHeader_TreeNodeFlags(TR("Este aparelho recebe outro celular"), 0)) pc_panel(app, sc, touch);
#else
        pc_panel(app, sc, touch);
        if (igCollapsingHeader_TreeNodeFlags(TR("Este aparelho controla a câmera de outro PC"), 0)) {
            client_panel(app, sc, touch);
            if (g_vc.msg[0] && !g_vc.srv) igTextColored(V4(1.0f, 0.45f, 0.4f, 1.0f), "%s", g_vc.msg);
        }
#endif
    }
    igEnd();
    if (!open) g_vc.open = false; // the server goes on (the window only shows it)
}

bool ui_vcam_status(int* camera, bool* recording, bool* connected) {
    if (!g_vc.ready) return false;
    if (camera) *camera = g_vc.vs.camera;
    if (recording) *recording = g_vc.vs.rec.on;
    if (connected) *connected = g_vc.srv && g_vc.phone >= 0;
    return g_vc.srv != NULL;
}

bool ui_vcam_listen(App* app, bool on) {
    ensure_ready();
    if (on && !g_vc.srv) server_start(app);
    if (!on && g_vc.srv) server_stop(app);
    return (g_vc.srv != NULL) == on;
}

void ui_vcam_cancel(App* app) {
    if (g_vc.ready) session_cancel(app);
}

int ui_vcam_port(void) { return g_vc.srv ? mocap_link_server_port(g_vc.srv) : 0; }

int ui_vcam_monitor_sent(void) { return g_vc.shots_sent; }

void ui_vcam_set_monitor(bool on) {
    ensure_ready();
    g_vc.monitor = on;
}

void ui_vcam_set_editing(bool on) {
    ensure_ready();
    g_vc.editing = on;
    g_vc.drag_id = -1;
    if (!on) platform_touch_raw_mode(false);
}
