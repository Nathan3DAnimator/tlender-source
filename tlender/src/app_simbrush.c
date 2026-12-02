// The velocity brush in the program (app_simbrush.h).
#include "app_simbrush.h"

#include <math.h>
#include <string.h>

#include "app.h"
#include "app_sim.h"
#include "i18n.h"
#include "ui.h"

static struct {
    bool armed, painting, init;
    int domain;          // the smoke domain the plane goes through (-1: the scene's origin)
    SimStroke stroke;
    SimBrushSettings set;
    vec3 plane_p, plane_n;
    int last_object;
} g_sb = { .domain = -1, .last_object = -1 };

static void ensure_init(void) {
    if (g_sb.init) return;
    sim_brush_defaults(&g_sb.set);
    g_sb.init = true;
}

bool app_simbrush_armed(void) { return g_sb.armed; }
bool app_simbrush_painting(void) { return g_sb.painting; }
int app_simbrush_last_object(void) { return g_sb.last_object; }

SimBrushSettings* app_simbrush_settings(void) {
    ensure_init();
    return &g_sb.set;
}

void app_simbrush_arm(App* app, bool on, int domain_object) {
    ensure_init();
    if (g_sb.painting) app_simbrush_end(app, false);
    g_sb.armed = on;
    g_sb.domain = domain_object;
    if (on) app_set_status(app, "%s", TR("Pincel de velocidade: arraste na Vista 3D para pintar o rumo da simulação (Esc ou botão direito cancela o traço)"));
}

// The mouse on the brush's plane (world).
static bool plane_point(const App* app, float mx, float my, vec3* out) {
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    float den = v3_dot(rd, g_sb.plane_n);
    if (fabsf(den) < 1e-6f) return false;
    float t = v3_dot(v3_sub(g_sb.plane_p, ro), g_sb.plane_n) / den;
    if (t <= 0.0f) return false;
    *out = v3(ro.x + rd.x * t, ro.y + rd.y * t, ro.z + rd.z * t);
    return true;
}

bool app_simbrush_begin(App* app, float mx, float my) {
    if (!g_sb.armed || g_sb.painting) return g_sb.painting;
    ensure_init();
    const Scene* s = &app->scene;
    // the plane: through the domain's center (the scene's origin without one), facing the view
    g_sb.plane_p = v3(0, 0, 0);
    if (g_sb.domain >= 0 && g_sb.domain < s->object_count) {
        mat4 m = object_matrix(&s->objects[g_sb.domain]);
        g_sb.plane_p = v3(m.m[12], m.m[13], m.m[14]);
    }
    vec3 o0, d0;
    view3d_ray(&app->view, app->view.x + app->view.w * 0.5f, app->view.y + app->view.h * 0.5f, &o0, &d0);
    g_sb.plane_n = v3_norm(d0);
    vec3 p;
    if (!plane_point(app, mx, my, &p)) return false;
    sim_stroke_clear(&g_sb.stroke);
    sim_stroke_add(&g_sb.stroke, p, (float)s->frame_current, 0.0f);
    g_sb.painting = true;
    return true;
}

void app_simbrush_update(App* app, float mx, float my) {
    if (!g_sb.painting) return;
    vec3 p;
    if (plane_point(app, mx, my, &p)) sim_stroke_add(&g_sb.stroke, p, (float)app->scene.frame_current, 0.25f * g_sb.set.radius * 0.1f);
    // the stroke over the view while it is painted
    ImDrawList* dl = igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
    float px = 0.0f, py = 0.0f;
    bool have = false;
    for (int i = 0; i < g_sb.stroke.count; i++) {
        float sx, sy;
        if (!view3d_project(&app->view, g_sb.stroke.s[i].pos, &sx, &sy)) {
            have = false;
            continue;
        }
        if (have) ImDrawList_AddLine(dl, (ImVec2){ px, py }, (ImVec2){ sx, sy }, 0xff40d2ffu, 2.5f * app->ui_scale);
        px = sx, py = sy, have = true;
    }
}

void app_simbrush_end(App* app, bool confirm) {
    if (!g_sb.painting) return;
    g_sb.painting = false;
    if (!confirm) {
        sim_stroke_clear(&g_sb.stroke);
        app_set_status(app, "%s", TR("Traço descartado"));
        return;
    }
    Scene* s = &app->scene;
    int obj = sim_stroke_to_force(s, &g_sb.stroke, &g_sb.set);
    int f0 = 0, f1 = 0;
    sim_stroke_range(&g_sb.stroke, g_sb.set.still_frames, &f0, &f1);
    sim_stroke_clear(&g_sb.stroke);
    if (obj < 0) {
        app_set_status(app, "%s", TR("Traço curto demais: nada foi criado"));
        return;
    }
    g_sb.last_object = obj;
    undo_push(app, TR("Pincel de velocidade"));
    app_anim_changed(app);
    app_sim_reset_all(app); // the simulations run again, now with the stroke's force
    app_set_status(app, TR("Traço virou a força animada '%s' (quadros %d a %d); a simulação roda de novo com ela"), s->objects[obj].name, f0, f1);
}
