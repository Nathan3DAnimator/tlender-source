// The tools of the editable motion path in the interface (plan item AM9, trail_tools.h), on top of plan item I10:
// - Smoothing brush: with it armed, dragging over a motion path smooths the keyed points under the brush (each dab
//   moves them toward the middle of their neighbors); a stroke is one undo step.
// - Time handle: Alt + dragging a keyed point of a path to the left or right moves that key to an earlier or later
//   frame (one frame per 10 pixels); one undo step.
// - Zoetrope: the character's poses at the neighboring frames drawn side by side along the view's right, so the
//   spacing of the motion reads at a glance.
// All of it only with the optional pose tools on (rule 15.0 of the plan), in the overlays popover next to "Editar
// caminhos". Every action is a function the in-app test calls.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "anim_trail.h"
#include "charmap.h"
#include "trail_tools.h"
#include "ui.h"

static struct {
    bool brush_on;
    float radius;   // pixels
    float strength; // 0..1 per dab
    bool zoetrope_on;
    int zoe_count, zoe_step;
    float zoe_spacing; // world units between two poses
    // a stroke of the brush
    bool stroking, stroke_changed;
    float last_x, last_y;
    // a time drag
    bool retiming;
    int rt_object, rt_bone, rt_frame, rt_start_frame;
    float rt_x0;
    int draws, zoe_drawn;
} g_tt = { .radius = 40.0f, .strength = 0.5f, .zoe_count = 3, .zoe_step = 2, .zoe_spacing = 0.6f };

void ui_trailtools_set(bool brush, float radius, float strength, bool zoetrope, int count, int step, float spacing) {
    g_tt.brush_on = brush, g_tt.radius = radius, g_tt.strength = strength;
    g_tt.zoetrope_on = zoetrope, g_tt.zoe_count = count, g_tt.zoe_step = step, g_tt.zoe_spacing = spacing;
}
bool ui_trailtools_brush_armed(App* app) { return posemotion_enabled() && g_tt.brush_on && app->paths_on && app->paths_edit; }
int ui_trailtools_zoetrope_drawn(void) { return g_tt.zoe_drawn; }
int ui_trailtools_draw_count(void) { return g_tt.draws; }

// One dab of the brush at (mx, my): the keyed points of every path within the radius on the screen are smoothed.
// Returns how many points moved (no undo step: the stroke makes one).
int ui_trailtools_dab(App* app, float mx, float my) {
    if (!ui_trailtools_brush_armed(app)) return 0;
    Scene* s = &app->scene;
    int np = 0;
    const MotionPath* paths = app_motion_paths(app, &np);
    float r = g_tt.radius * (app->ui_scale > 0.0f ? app->ui_scale : 1.0f);
    int moved = 0;
    // the paths are recomputed after a dab: take what is needed first
    typedef struct Hit {
        int object, bone, frames[64], n;
    } Hit;
    Hit hits[16];
    int nh = 0;
    for (int p = 0; p < np && nh < 16; p++) {
        Hit* h = &hits[nh];
        h->object = paths[p].object, h->bone = paths[p].bone, h->n = 0;
        for (int i = 0; i < paths[p].count && h->n < 64; i++) {
            if (!paths[p].keyed[i]) continue;
            float sx, sy;
            if (!view3d_project(&app->view, paths[p].pts[i], &sx, &sy) || hypotf(sx - mx, sy - my) > r) continue;
            h->frames[h->n++] = paths[p].first + i;
        }
        if (h->n) nh++;
    }
    for (int i = 0; i < nh; i++) moved += trail_smooth(s, hits[i].object, hits[i].bone, hits[i].frames, hits[i].n, g_tt.strength, s->layer_active);
    if (moved) {
        app_motion_paths_invalidate(app);
        app_evaluate(app);
    }
    return moved;
}

bool ui_trailtools_brush_begin(App* app, float mx, float my) {
    if (!ui_trailtools_brush_armed(app)) return false;
    g_tt.stroking = true;
    g_tt.stroke_changed = ui_trailtools_dab(app, mx, my) > 0;
    g_tt.last_x = mx, g_tt.last_y = my;
    return true;
}
void ui_trailtools_brush_update(App* app, float mx, float my) {
    if (!g_tt.stroking) return;
    float step = 0.35f * g_tt.radius * (app->ui_scale > 0.0f ? app->ui_scale : 1.0f);
    if (hypotf(mx - g_tt.last_x, my - g_tt.last_y) < step) return;
    g_tt.stroke_changed = ui_trailtools_dab(app, mx, my) > 0 || g_tt.stroke_changed;
    g_tt.last_x = mx, g_tt.last_y = my;
}
void ui_trailtools_brush_end(App* app) {
    if (!g_tt.stroking) return;
    g_tt.stroking = false;
    if (g_tt.stroke_changed) undo_push(app, N_("Suavizar caminho"));
}
bool ui_trailtools_stroking(void) { return g_tt.stroking; }

// The time handle: Alt + press on a keyed point.
bool ui_trailtools_retime_begin(App* app, float mx, float my) {
    if (!posemotion_enabled() || !app->paths_on || !app->paths_edit) return false;
    int o, b, f;
    if (!app_trail_pick(app, mx, my, &o, &b, &f)) return false;
    g_tt.retiming = true;
    g_tt.rt_object = o, g_tt.rt_bone = b, g_tt.rt_frame = f, g_tt.rt_start_frame = f;
    g_tt.rt_x0 = mx;
    return true;
}
// The key follows the mouse: a frame per 10 pixels. Returns the frame it is at now.
int ui_trailtools_retime_update(App* app, float mx) {
    if (!g_tt.retiming) return -1;
    float px = 10.0f * (app->ui_scale > 0.0f ? app->ui_scale : 1.0f);
    int want = g_tt.rt_start_frame + (int)lroundf((mx - g_tt.rt_x0) / px);
    if (want != g_tt.rt_frame) {
        g_tt.rt_frame = trail_retime(&app->scene, g_tt.rt_object, g_tt.rt_bone, g_tt.rt_frame, want, app->scene.layer_active);
        app_motion_paths_invalidate(app);
        app_evaluate(app);
    }
    return g_tt.rt_frame;
}
void ui_trailtools_retime_end(App* app, bool confirm) {
    if (!g_tt.retiming) return;
    g_tt.retiming = false;
    if (g_tt.rt_frame == g_tt.rt_start_frame) return;
    if (!confirm) {
        trail_retime(&app->scene, g_tt.rt_object, g_tt.rt_bone, g_tt.rt_frame, g_tt.rt_start_frame, app->scene.layer_active);
        app_motion_paths_invalidate(app);
        app_evaluate(app);
        return;
    }
    undo_push(app, N_("Mudar o tempo da key"));
    app_set_status(app, TR("Key do quadro %d movida para o quadro %d"), g_tt.rt_start_frame, g_tt.rt_frame);
}
bool ui_trailtools_retiming(void) { return g_tt.retiming; }

// --- The popover ------------------------------------------------------------------------------------------------------------

void ui_trailtools_popover(App* app) {
    if (!posemotion_enabled()) return;
    g_tt.draws++;
    float sc = app->ui_scale;
    igBeginDisabled(!app->paths_on || !app->paths_edit);
    igCheckbox(TR("Pincel de suavizar"), &g_tt.brush_on);
    igSetItemTooltip("%s", TR("Arrastar sobre um caminho suaviza os pontos de keyframe sob o pincel: cada ponto vai para o meio dos vizinhos e a key do "
                              "quadro muda. Alt + arrastar um ponto para os lados muda o quadro da key."));
    igSetNextItemWidth(120 * sc);
    igDragFloat("##ttr", &g_tt.radius, 0.5f, 5.0f, 300.0f, TR("Raio %.0f px"), 0);
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(120 * sc);
    igDragFloat("##tts", &g_tt.strength, 0.01f, 0.05f, 1.0f, TR("Força %.2f"), 0);
    igEndDisabled();
    igCheckbox(TR("Zoetrópio"), &g_tt.zoetrope_on);
    igSetItemTooltip("%s", TR("Mostra as poses dos quadros vizinhos lado a lado, para ler o espaçamento do movimento."));
    igBeginDisabled(!g_tt.zoetrope_on);
    igSetNextItemWidth(120 * sc);
    igDragInt("##ttc", &g_tt.zoe_count, 0.1f, 1, 8, TR("Poses %d"), 0);
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(120 * sc);
    igDragInt("##ttp", &g_tt.zoe_step, 0.1f, 1, 30, TR("Passo %d"), 0);
    igSetNextItemWidth(244 * sc);
    igDragFloat("##ttd", &g_tt.zoe_spacing, 0.01f, 0.05f, 10.0f, TR("Distância %.2f m"), 0);
    igEndDisabled();
}

// --- The zoetrope ------------------------------------------------------------------------------------------------------------

#define ZOE_MAX 17
static struct {
    bool valid;
    unsigned serial;
    int frame, count, step, object;
    int n, frames[ZOE_MAX], offset[ZOE_MAX];
    int bones;
    vec3* seg; // 2 points (head, tail) per bone per pose, world space
} g_zoe;

static void zoe_update(App* app, int object) {
    Scene* s = &app->scene;
    if (g_zoe.valid && g_zoe.serial == app->edit_serial && g_zoe.frame == s->frame_current && g_zoe.count == g_tt.zoe_count &&
        g_zoe.step == g_tt.zoe_step && g_zoe.object == object)
        return;
    if (g_zoe.valid && (app->playing || app_trail_dragging(app) || g_tt.stroking)) return;
    free(g_zoe.seg);
    g_zoe.seg = NULL;
    g_zoe.valid = true;
    g_zoe.serial = app->edit_serial, g_zoe.frame = s->frame_current, g_zoe.count = g_tt.zoe_count, g_zoe.step = g_tt.zoe_step, g_zoe.object = object;
    g_zoe.n = zoetrope_frames(s->frame_current, g_tt.zoe_count, g_tt.zoe_step, s->frame_start, s->frame_end, g_zoe.frames, g_zoe.offset, ZOE_MAX);
    Armature* a = object_armature(s, &s->objects[object]);
    g_zoe.bones = a ? a->bone_count : 0;
    if (!g_zoe.bones || !g_zoe.n) return;
    g_zoe.seg = malloc(sizeof *g_zoe.seg * 2 * (size_t)g_zoe.bones * (size_t)g_zoe.n);
    AnimStateSave st;
    memset(&st, 0, sizeof st);
    if (!g_zoe.seg || !anim_state_save(s, &st)) {
        g_zoe.n = 0;
        return;
    }
    for (int i = 0; i < g_zoe.n; i++) {
        anim_evaluate_scene(s, (float)g_zoe.frames[i]);
        scene_update_world(s);
        a = object_armature(s, &s->objects[object]);
        mat4 w = object_matrix(&s->objects[object]);
        for (int b = 0; b < g_zoe.bones; b++) {
            g_zoe.seg[((size_t)i * (size_t)g_zoe.bones + (size_t)b) * 2] = mat4_mul_point(w, bone_pose_head(&a->bones[b]));
            g_zoe.seg[((size_t)i * (size_t)g_zoe.bones + (size_t)b) * 2 + 1] = mat4_mul_point(w, bone_pose_tail(&a->bones[b]));
        }
    }
    anim_evaluate_scene(s, (float)s->frame_current);
    anim_state_restore(s, &st);
    scene_update_world(s);
}

// The view's right in world space.
static vec3 view_right(const View3D* v) {
    vec3 e0, d0, e1, d1;
    view3d_ray(v, v->x + v->w * 0.5f, v->y + v->h * 0.5f, &e0, &d0);
    view3d_ray(v, v->x + v->w * 0.5f + 50.0f, v->y + v->h * 0.5f, &e1, &d1);
    vec3 r = v3_len(v3_sub(e1, e0)) > 1e-6f ? v3_sub(e1, e0) : v3_sub(d1, d0); // orthographic: the origins move; perspective: the directions
    r = v3_sub(r, v3_scale(d0, v3_dot(r, d0)));
    float l = v3_len(r);
    return l > 1e-9f ? v3_scale(r, 1.0f / l) : v3(1, 0, 0);
}

void ui_trailtools_draw(App* app, ImDrawList* dl) {
    g_tt.zoe_drawn = 0;
    if (!posemotion_enabled() || !g_tt.zoetrope_on) return;
    Scene* s = &app->scene;
    int obj = app->mode == MODE_POSE ? app->edit_object : s->active;
    if (obj < 0 || obj >= s->object_count || !object_armature(s, &s->objects[obj])) return;
    zoe_update(app, obj);
    if (!g_zoe.seg || !g_zoe.n) return;
    View3D* v = &app->view;
    vec3 right = view_right(v);
    float sc = app->ui_scale;
    for (int i = 0; i < g_zoe.n; i++) {
        vec3 shift = v3_scale(right, (float)g_zoe.offset[i] * g_tt.zoe_spacing);
        float t = 1.0f - (float)abs(g_zoe.offset[i]) / (float)(g_tt.zoe_count + 1);
        ImU32 col = g_zoe.offset[i] == 0 ? COL32(255, 255, 255, 230)
                                         : g_zoe.offset[i] < 0 ? igColorConvertFloat4ToU32(V4(1.0f, 0.45f, 0.35f, 0.35f + 0.5f * t))
                                                               : igColorConvertFloat4ToU32(V4(0.4f, 1.0f, 0.5f, 0.35f + 0.5f * t));
        for (int b = 0; b < g_zoe.bones; b++) {
            vec3 h = v3_add(g_zoe.seg[((size_t)i * (size_t)g_zoe.bones + (size_t)b) * 2], shift);
            vec3 tl = v3_add(g_zoe.seg[((size_t)i * (size_t)g_zoe.bones + (size_t)b) * 2 + 1], shift);
            float x0, y0, x1, y1;
            if (!view3d_project(v, h, &x0, &y0) || !view3d_project(v, tl, &x1, &y1)) continue;
            ImDrawList_AddLine(dl, V2(x0, y0), V2(x1, y1), col, 2.0f * sc);
        }
        g_tt.zoe_drawn++;
    }
}
