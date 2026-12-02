// TLENDER_SMOKE=camxf: G and R on the camera the view looks through, as Blender's (CTX_CAMERA). A camera is added and
// made active, the view goes through it (Numpad 0); G with the mouse 120 px to the right moves the camera along its own
// right by 120 pixels measured 6 units in front of it (and the view stays on the camera); R with the mouse turned a
// quarter around the middle of the view rolls the camera 90 degrees about its view axis without moving it. Undo takes
// it away. Ends "camxf: OK" or "camxf: FALHOU".
#include "app_camera.h"
#include "camera_view.h"
static struct {
    int bad, cam, base_pos;
    vec3 pos0, right0, up0, fwd0;
    float px6;   // the pixel size 6 units in front of the camera, at the start
    float cx, cy; // the middle of the camera's frame on screen
} g_cx;

static void cx_mouse(float x, float y) { ImGuiIO_AddMousePosEvent(igGetIO_Nil(), x, y); }

static bool camxf_step(App* app, int step) {
    Scene* s = &app->scene;
    View3D* v = &app->view;
    if (step == 0) {
        memset(&g_cx, 0, sizeof g_cx);
        sm_back_to_object(app);
        app_set_workspace(app, WS_LAYOUT);
        g_cx.base_pos = app->undo_pos;
        app_add_camera(app);
        g_cx.cam = s->object_count - 1;
        Object* c = &s->objects[g_cx.cam];
        c->loc = v3(7.0f, -6.5f, 4.5f);
        c->rot = v3(TL_DEG2RAD(63.0f), 0.0f, TL_DEG2RAD(47.0f)); // Blender's default camera, looking at the origin
        scene_update_world(s);
        app_set_object_selection(app, g_cx.cam, false);
        s->active = g_cx.cam;
        app_view_camera_key(app); // Numpad 0 on it: the scene camera
        return true;
    }
    if (step == 1) { // the view has its size: the start, the mouse in the middle of the view
        camera_world_frame(&s->objects[g_cx.cam], &g_cx.pos0, &g_cx.right0, &g_cx.up0, &g_cx.fwd0);
        g_cx.px6 = view3d_pixel_size(v, v3_add(v->eye, v3_scale(v->forward, 6.0f)));
        g_cx.cx = v->x + v->w * 0.5f;
        g_cx.cy = v->y + v->h * 0.5f;
        cx_mouse(g_cx.cx, g_cx.cy);
        bool ok = v->camera_view && render_find_camera(s) == g_cx.cam && g_cx.px6 > 0.0f;
        if (!ok) g_cx.bad++;
        sm_log("camxf: pela câmera %s, pixel a 6 m: %.5f m%s", s->objects[g_cx.cam].name, g_cx.px6, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) {
        app_transform_begin(app, MODAL_GRAB, N_("Mover"));
        cx_mouse(g_cx.cx + 120.0f, g_cx.cy);
        return true;
    }
    if (step == 3 || step == 4) return true; // the move follows the mouse for a few frames (the view moving with it)
    if (step == 5) {
        app_transform_update(app, g_cx.cx + 120.0f, g_cx.cy, false);
        app_transform_end(app, true);
        vec3 pos, r, u, f;
        camera_world_frame(&s->objects[g_cx.cam], &pos, &r, &u, &f);
        vec3 d = v3_sub(pos, g_cx.pos0);
        float along = v3_dot(d, g_cx.right0), want = 120.0f * g_cx.px6, off = v3_len(v3_sub(d, v3_scale(g_cx.right0, along)));
        bool ok = fabsf(along - want) < 0.05f * want && off < 0.02f * want;
        if (!ok) g_cx.bad++;
        sm_log("camxf: G 120 px: a câmera andou %.4f m para a direita dela (esperado %.4f), %.4f m fora%s", along, want, off,
               ok ? "" : "  ERRADO");
        g_cx.pos0 = pos;
        cx_mouse(g_cx.cx + 100.0f, g_cx.cy);
        return true;
    }
    if (step == 6) {
        app_view_camera(app); // the view on the camera where it is now
        vec3 d = v3_sub(v->eye, g_cx.pos0);
        bool ok = v3_len(d) < 1e-3f;
        if (!ok) g_cx.bad++;
        sm_log("camxf: a vista segue a câmera (olho a %.5f m dela)%s", v3_len(d), ok ? "" : "  ERRADO");
        g_cx.cx = v->x + v->w * 0.5f;
        g_cx.cy = v->y + v->h * 0.5f;
        cx_mouse(g_cx.cx + 100.0f, g_cx.cy);
        return true;
    }
    if (step == 7) {
        app_transform_begin(app, MODAL_ROTATE, N_("Rotacionar"));
        cx_mouse(g_cx.cx, g_cx.cy - 100.0f); // a quarter turn counter-clockwise on screen
        return true;
    }
    if (step == 8 || step == 9) return true;
    if (step == 10) {
        app_transform_update(app, g_cx.cx, g_cx.cy - 100.0f, false);
        app_transform_end(app, true);
        vec3 pos, r, u, f;
        camera_world_frame(&s->objects[g_cx.cam], &pos, &r, &u, &f);
        float moved = v3_len(v3_sub(pos, g_cx.pos0)), axis = TL_RAD2DEG(acosf(fminf(1.0f, v3_dot(f, g_cx.fwd0))));
        float roll = TL_RAD2DEG(acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(r, g_cx.right0)))));
        bool ok = moved < 1e-3f && axis < 0.5f && fabsf(roll - 90.0f) < 3.0f;
        if (!ok) g_cx.bad++;
        sm_log("camxf: R um quarto de volta: rolou %.1f° (esperado 90), o eixo da vista mudou %.2f°, andou %.5f m%s", roll, axis, moved,
               ok ? "" : "  ERRADO");
        return true;
    }
    view3d_leave_camera(v);
    app_undo_goto(app, g_cx.base_pos);
    sm_log(g_cx.bad ? "camxf: FALHOU (%d coisa(s) fora do esperado)" : "camxf: OK (%d coisa(s) fora do esperado)", g_cx.bad);
    return false;
}
