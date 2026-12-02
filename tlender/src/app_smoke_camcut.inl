// TLENDER_SMOKE=camcut: the camera markers (Blender's Bind Camera to Markers) in the running program. Two cameras in
// the Layout tab; with the mouse over the timeline, Ctrl+B (keys sent inside the program) on frame 1 with the first
// camera active and on frame 20 with the second one: each makes one marker bound to its camera and one undo step. Then
// the view goes through the camera (Numpad 0) with a mesh active, the timeline is moved over the frames and on each
// one the viewport's camera and its eye are the marker's camera. Undo takes everything away. Ends "camcut: OK" or
// "camcut: FALHOU".
#include "app_camera.h"
#include "camera_view.h"
#include "shots.h"

static struct {
    int bad, base_pos, cam_a, cam_b, cube, markers0;
    int undo0;
} g_cc;

static const int k_cc_frames[] = { 1, 5, 19, 20, 21, 35, 3 };
#define CC_FRAMES ((int)(sizeof k_cc_frames / sizeof k_cc_frames[0]))

// The mouse over the middle of the timeline's keys (the first timeline area), false without one
static bool cc_mouse_on_timeline(App* app) {
    Screen* sc = app_screen(app);
    for (int i = 0; i < SCREEN_MAX_NODES; i++) {
        const ScreenNode* n = &sc->n[i];
        if (!n->used || n->split != SPLIT_NONE || (n->editor != ED_TIMELINE && n->editor != ED_ANIM_TIMELINE) || n->w < 50.0f ||
            n->h < 30.0f)
            continue;
        ImGuiIO_AddMousePosEvent(igGetIO_Nil(), n->x + n->w * 0.5f, n->y + n->h * 0.62f);
        return true;
    }
    return false;
}

static void cc_ctrl_b(void) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiIO_AddKeyEvent(io, ImGuiMod_Ctrl, true);
    ImGuiIO_AddKeyEvent(io, ImGuiKey_LeftCtrl, true);
    ImGuiIO_AddKeyEvent(io, ImGuiKey_B, true);
    ImGuiIO_AddKeyEvent(io, ImGuiKey_B, false);
    ImGuiIO_AddKeyEvent(io, ImGuiKey_LeftCtrl, false);
    ImGuiIO_AddKeyEvent(io, ImGuiMod_Ctrl, false);
}

static int cc_marker_at(const Scene* s, int frame) {
    for (int i = 0; i < s->marker_count; i++)
        if (s->markers[i].frame == frame) return i;
    return -1;
}

// The viewport looks through `cam`: the camera of the view is it and the eye sits on it
static bool cc_view_is(App* app, int cam, float* dist) {
    vec3 pos, right, up, fwd;
    camera_world_frame(&app->scene.objects[cam], &pos, &right, &up, &fwd);
    vec3 d = v3_sub(app->view.eye, pos);
    *dist = sqrtf(v3_dot(d, d));
    return app->view.camera_view && app_camera_of_view(app) == cam && *dist < 1e-2f;
}

static bool camcut_step(App* app, int step) {
    Scene* s = &app->scene;
    if (step == 0) {
        memset(&g_cc, 0, sizeof g_cc);
        sm_back_to_object(app);
        app_set_workspace(app, WS_LAYOUT);
        g_cc.base_pos = app->undo_pos;
        g_cc.markers0 = s->marker_count;
        g_cc.cube = sm_select_mesh(app);
        app_add_camera(app);
        g_cc.cam_a = s->object_count - 1;
        app_add_camera(app);
        g_cc.cam_b = s->object_count - 1;
        s->objects[g_cc.cam_a].loc = v3(9.0f, -9.0f, 5.0f); // apart, so the view's eye tells them apart
        s->objects[g_cc.cam_b].loc = v3(-9.0f, -7.0f, 3.0f);
        scene_update_world(s);
        if (s->frame_end < 40) s->frame_end = 40;
        app_set_frame(app, 1);
        app_set_object_selection(app, g_cc.cam_a, false);
        g_cc.undo0 = app->undo_pos;
        bool ok = g_cc.cam_a >= 0 && g_cc.cam_b > g_cc.cam_a && s->objects[g_cc.cam_b].type == OBJ_CAMERA;
        if (!ok) g_cc.bad++;
        sm_log("camcut: duas câmeras (%s, %s), aba Layout%s", s->objects[g_cc.cam_a].name, s->objects[g_cc.cam_b].name, ok ? "" : "  ERRADO");
        return ok;
    }
    if (step == 1 || step == 3) { // Ctrl+B with the mouse over the timeline (the tab laid out by now)
        if (!cc_mouse_on_timeline(app)) {
            g_cc.bad++;
            Screen* sc = app_screen(app);
            char eds[600] = "";
            for (int i = 0, n = 0; i < SCREEN_MAX_NODES && n < 560; i++)
                if (sc->n[i].used && sc->n[i].split == SPLIT_NONE)
                    n += snprintf(eds + n, sizeof eds - (size_t)n, " %d(%.0fx%.0f)", sc->n[i].editor, sc->n[i].w, sc->n[i].h);
            sm_log("camcut: a aba não tem linha do tempo  ERRADO (editores:%s)", eds);
            view3d_leave_camera(&app->view);
            app_undo_goto(app, g_cc.base_pos);
            sm_log("camcut: FALHOU (%d coisa(s) fora do esperado)", g_cc.bad);
            return false;
        }
        cc_ctrl_b();
        sm_log("camcut: Ctrl+B na linha do tempo no quadro %d com %s ativa", s->frame_current, s->objects[s->active].name);
        return true;
    }
    if (step == 2 || step == 4) {
        int frame = step == 2 ? 1 : 20, cam = step == 2 ? g_cc.cam_a : g_cc.cam_b;
        int m = cc_marker_at(s, frame);
        bool ok = m >= 0 && strcmp(s->markers[m].camera, s->objects[cam].name) == 0 && s->marker_count == g_cc.markers0 + (step == 2 ? 1 : 2) &&
                  app->undo_pos == g_cc.undo0 + (step == 2 ? 1 : 2);
        if (!ok) g_cc.bad++;
        sm_log("camcut: marcador no quadro %d ligado a %s (%d marcadores, %d passo(s) de desfazer)%s", frame,
               m >= 0 && s->markers[m].camera[0] ? s->markers[m].camera : "nenhuma", s->marker_count, app->undo_pos - g_cc.undo0, ok ? "" : "  ERRADO");
        if (step == 2) { // the second cut: frame 20, the other camera
            app_set_frame(app, 20);
            app_set_object_selection(app, g_cc.cam_b, false);
        } else { // through the camera, with the mesh active (the markers decide, not the selection)
            if (g_cc.cube >= 0) app_set_object_selection(app, g_cc.cube, false);
            app_set_frame(app, k_cc_frames[0]);
            app_view_camera(app);
        }
        return true;
    }
    int k = step - 5; // the timeline moved over the frames; each frame checked on the next step (after it was drawn)
    if (k >= 1 && k <= CC_FRAMES) {
        int frame = k_cc_frames[k - 1], want = frame < 20 ? g_cc.cam_a : g_cc.cam_b;
        float dist = 0.0f;
        bool ok = s->frame_current == frame && render_find_camera(s) == want && cc_view_is(app, want, &dist);
        if (!ok) g_cc.bad++;
        int got = app_camera_of_view(app);
        sm_log("camcut: quadro %d: a vista da câmera mostra %s (esperado %s; olho a %.4f m dela)%s", frame,
               got >= 0 ? s->objects[got].name : "nenhuma", s->objects[want].name, dist, ok ? "" : "  ERRADO");
    }
    if (k < CC_FRAMES) {
        app_set_frame(app, k_cc_frames[k]);
        return true;
    }
    view3d_leave_camera(&app->view);
    app_undo_goto(app, g_cc.base_pos);
    bool ok = s->marker_count == g_cc.markers0 && markers_camera_count(s) == 0;
    if (!ok) g_cc.bad++;
    sm_log("camcut: desfeito: os marcadores e as câmeras saem (%d marcadores)%s", s->marker_count, ok ? "" : "  ERRADO");
    sm_log(g_cc.bad ? "camcut: FALHOU (%d coisa(s) fora do esperado)" : "camcut: OK (%d coisa(s) fora do esperado)", g_cc.bad);
    return false;
}
