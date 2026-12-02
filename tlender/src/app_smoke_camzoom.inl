// TLENDER_SMOKE=camzoom: the view through the camera (#166 and the wheel, as Blender's). A second camera is added to the
// startup scene and seen through with Numpad 0 (it becomes the scene camera); the wheel over the view zooms the frame
// and stays in the camera; Shift+A > Plane (the report) and selecting the cube keep the view on that camera (it was the
// first camera of the list once the active object stopped being a camera). Undo takes it away. Ends "camzoom: OK" or
// "camzoom: FALHOU".
#include "app_camera.h"
#include "camera_view.h"
static struct {
    int bad, cam, base_pos;
    float zoom0;
} g_cz;

static void cz_check(bool ok, const char* what) {
    if (!ok) g_cz.bad++;
    sm_log("camzoom: %s%s", what, ok ? "" : "  ERRADO");
}

static bool camzoom_step(App* app, int step) {
    Scene* s = &app->scene;
    View3D* v = &app->view;
    ImGuiIO* io = igGetIO_Nil();
    if (step == 0) {
        memset(&g_cz, 0, sizeof g_cz);
        if (ui_splash_is_open()) ui_splash_dismiss(); // the welcome screen would take the wheel
        sm_back_to_object(app);
        app_set_workspace(app, WS_LAYOUT);
        g_cz.base_pos = app->undo_pos;
        app_add_camera(app); // a second camera, after the startup scene's
        g_cz.cam = s->object_count - 1;
        Object* c = &s->objects[g_cz.cam];
        c->loc = v3(0.0f, -9.0f, 1.5f);
        c->rot = v3(TL_DEG2RAD(85.0f), 0.0f, 0.0f);
        scene_update_world(s);
        app_set_object_selection(app, g_cz.cam, false);
        s->active = g_cz.cam;
        app_view_camera_key(app); // Numpad 0
        view3d_camera_view_reset(v);
        return true;
    }
    if (step == 1) { // the view has its size: the mouse in the middle of it, one notch of the wheel forward
        cz_check(v->camera_view && render_find_camera(s) == g_cz.cam && scene_camera_object(s) == g_cz.cam,
                 "Numpad 0 com a câmera nova selecionada: ela é a câmera da cena");
        g_cz.zoom0 = v->cam_zoom;
        app_smoke_hold_mouse(true, v->x + v->w * 0.5f, v->y + v->h * 0.5f); // over the view every frame
        return true;
    }
    if (step == 2) {
        ImGuiIO_AddMouseWheelEvent(io, 0.0f, 1.0f);
        return true;
    }
    if (step == 3 || step == 4) return true; // the wheel goes through input_handle
    if (step == 5) {
        char line[160];
        snprintf(line, sizeof line, "roda: continua na câmera (%d) e o quadro aproximou (zoom %.3f -> %.3f)", v->camera_view ? 1 : 0,
                 (double)g_cz.zoom0, (double)v->cam_zoom);
        cz_check(v->camera_view && v->cam_zoom > g_cz.zoom0 * 1.05f && render_find_camera(s) == g_cz.cam, line);
        app_add_primitive(app, PRIM_PLANE); // the report: Shift+A > Plane looking through the camera
        return true;
    }
    if (step == 6 || step == 7) return true;
    if (step == 8) {
        char line[200];
        snprintf(line, sizeof line, "adicionar um plano: a vista segue na mesma câmera (%s, ativa %s)",
                 render_find_camera(s) >= 0 ? s->objects[render_find_camera(s)].name : "-",
                 s->active >= 0 ? s->objects[s->active].name : "-");
        cz_check(v->camera_view && render_find_camera(s) == g_cz.cam && s->objects[s->active].type == OBJ_MESH, line);
        vec3 pos, r, u, f;
        camera_world_frame(&s->objects[g_cz.cam], &pos, &r, &u, &f);
        cz_check(v3_len(v3_sub(v->eye, pos)) < 1e-3f, "o olho da vista está na câmera escolhida");
        int cube = -1;
        for (int i = 0; i < s->object_count && cube < 0; i++)
            if (s->objects[i].type == OBJ_MESH && i != s->active) cube = i;
        if (cube >= 0) {
            app_set_object_selection(app, cube, false);
            s->active = cube;
        }
        return true;
    }
    if (step == 9 || step == 10) return true;
    if (step == 11) {
        cz_check(v->camera_view && render_find_camera(s) == g_cz.cam, "selecionar o cubo: a vista segue na mesma câmera");
        return true;
    }
    app_smoke_hold_mouse(false, 0.0f, 0.0f);
    view3d_camera_view_reset(v);
    view3d_leave_camera(v);
    app_undo_goto(app, g_cz.base_pos);
    s->camera[0] = 0; // the startup scene had none chosen
    sm_log(g_cz.bad ? "camzoom: FALHOU (%d coisa(s) fora do esperado)" : "camzoom: OK (%d coisa(s) fora do esperado)", g_cz.bad);
    return false;
}
