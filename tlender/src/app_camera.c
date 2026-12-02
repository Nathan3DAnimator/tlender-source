#include "app_camera.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "camera_view.h"
#include "i18n.h"
#include "overlay.h"

int app_camera_of_view(const App* app) {
    const Scene* s = &app->scene;
    if (app->view.camera_view) return render_find_camera(s);
    if (s->active >= 0 && s->active < s->object_count) {
        const Object* o = &s->objects[s->active];
        if (o->type == OBJ_CAMERA && o->selected && o->visible) return s->active;
    }
    return -1;
}

bool app_camera_focus_handle(App* app, int ci, float* hx, float* hy) {
    const Scene* s = &app->scene;
    if (ci < 0 || ci >= s->object_count || app->mode != MODE_OBJECT) return false;
    const Object* co = &s->objects[ci];
    if (!co->cam.use_dof) return false;
    GizmoVis gv = gizmo_visibility(&app->view.gz, 0);
    if (!gv.camera_focus) return false;
    vec3 pos, right, up, fwd;
    camera_world_frame(co, &pos, &right, &up, &fwd);
    float f = scene_camera_focus(s, co);
    if (!view3d_project(&app->view, v3_add(pos, v3_scale(fwd, f)), hx, hy)) return false;
    return view3d_contains(&app->view, *hx, *hy);
}

void app_camera_pick_begin(App* app, int pick) {
    app->cam_pick = pick;
    app_set_status(app, pick == CAM_PICK_OBJECT ? TR("Clique no objeto de foco (Esc cancela)")
                                                : TR("Clique na superfície que fica em foco (Esc cancela)"));
}

// The visible mesh under the mouse: its index and the hit point; -1 when none.
static int surface_under(App* app, float mx, float my, vec3* hit) {
    Scene* s = &app->scene;
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    float best = FLT_MAX;
    int bo = -1;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible || !object_has_mesh(o)) continue;
        uint32_t f = 0;
        float t = object_ray_hit(s, o, ro, rd, &f);
        if (t >= 0.0f && t < best) {
            best = t;
            bo = i;
        }
    }
    if (bo >= 0) *hit = v3_add(ro, v3_scale(rd, best));
    return bo;
}

// The focus distance the mouse points at while dragging: the point of the camera's axis nearest to the mouse ray,
// or, looking along the axis (through the camera), the vertical motion (up = farther).
static float drag_focus(App* app, const Object* co, float mx, float my) {
    vec3 pos, right, up, fwd;
    camera_world_frame(co, &pos, &right, &up, &fwd);
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    float c = v3_dot(rd, fwd);
    float f0 = app->cam_focus0 > 1e-3f ? app->cam_focus0 : 1e-3f;
    if (app->view.camera_view || fabsf(c) > 0.97f) return f0 * expf((app->cam_drag_y0 - my) * 0.01f);
    // closest points of the lines pos + t fwd and ro + u rd
    vec3 w = v3_sub(pos, ro);
    float b = v3_dot(fwd, rd), d = v3_dot(fwd, w), e = v3_dot(rd, w);
    float den = 1.0f - b * b;
    float t = den > 1e-6f ? (b * e - d) / den : f0;
    return t > 1e-3f ? t : 1e-3f;
}

bool app_camera_input(App* app, float mx, float my, bool hover, bool keys_ok) {
    Scene* s = &app->scene;
    View3D* v = &app->view;
    ImGuiIO* io = igGetIO_Nil();
    if (app->cam_pick) {
        int ci = app_camera_of_view(app);
        if (ci < 0) ci = render_find_camera(s);
        if (ci < 0 || (keys_ok && igIsKeyPressed_Bool(ImGuiKey_Escape, false)) ||
            (hover && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false))) {
            app->cam_pick = CAM_PICK_NONE;
            app_set_status(app, "");
            return ci >= 0;
        }
        if (hover) igSetMouseCursor(ImGuiMouseCursor_Hand);
        if (!hover || !igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) return true;
        vec3 hit;
        int oi = surface_under(app, mx, my, &hit);
        Object* co = &s->objects[ci];
        if (app->cam_pick == CAM_PICK_OBJECT) {
            if (oi >= 0 && oi != ci) {
                snprintf(co->cam.focus_object, sizeof co->cam.focus_object, "%s", s->objects[oi].name);
                co->cam.use_dof = true;
                undo_push(app, N_("Objeto de foco"));
                app_set_status(app, TR("Foco no objeto %s"), s->objects[oi].name);
            }
        } else if (oi >= 0) {
            float d = camera_point_depth(s, ci, hit);
            if (d > 1e-3f) {
                co->cam.focus_distance = d;
                co->cam.focus_object[0] = 0;
                co->cam.use_dof = true;
                undo_push(app, N_("Distância do foco"));
                app_set_status(app, TR("Distância do foco: %.3f m"), d);
            }
        }
        app->cam_pick = CAM_PICK_NONE;
        return true;
    }
    if (app->cam_focus_drag) {
        int ci = app->cam_focus_drag - 1;
        if (ci < 0 || ci >= s->object_count) {
            app->cam_focus_drag = 0;
            return false;
        }
        Object* co = &s->objects[ci];
        float f = drag_focus(app, co, mx, my);
        if (io->KeyCtrl) f = roundf(f * 10.0f) / 10.0f; // 0.1 m steps
        if (io->KeyShift) f = app->cam_focus0 + (f - app->cam_focus0) * 0.1f; // precision
        co->cam.focus_distance = f > 1e-3f ? f : 1e-3f;
        float nr, fr;
        camera_dof_limits(&co->cam, co->cam_lens_mm, co->cam.focus_distance, &nr, &fr);
        if (isinf(fr)) snprintf(v->header, sizeof v->header, TR("Foco: %.3f m   (nítido de %.2f m ao infinito)"), co->cam.focus_distance, nr);
        else snprintf(v->header, sizeof v->header, TR("Foco: %.3f m   (nítido de %.2f a %.2f m)"), co->cam.focus_distance, nr, fr);
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            undo_push(app, N_("Distância do foco"));
            app->cam_focus_drag = 0;
            v->header[0] = 0;
        } else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
            co->cam.focus_distance = app->cam_focus0;
            app->cam_focus_drag = 0;
            v->header[0] = 0;
        }
        return true;
    }
    if (!hover || v->modal != MODAL_NONE || (io->KeyAlt && app->prefs.emulate_3button)) return false;
    int ci = app_camera_of_view(app);
    float hx, hy;
    if (ci < 0 || !app_camera_focus_handle(app, ci, &hx, &hy)) return false;
    float r = 9.0f * app->ui_scale;
    if (fabsf(mx - hx) > r || fabsf(my - hy) > r) return false;
    igSetMouseCursor(ImGuiMouseCursor_ResizeNS);
    if (!igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) return false;
    Object* co = &s->objects[ci];
    if (co->cam.focus_object[0]) { // dragging takes over from the focus object, at its distance
        co->cam.focus_distance = scene_camera_focus(s, co);
        co->cam.focus_object[0] = 0;
    }
    app->cam_focus_drag = ci + 1;
    app->cam_focus0 = co->cam.focus_distance;
    app->cam_drag_x0 = mx;
    app->cam_drag_y0 = my;
    return true;
}
