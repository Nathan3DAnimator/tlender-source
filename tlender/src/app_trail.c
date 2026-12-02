// The editable motion path in the app (plan item I10; anim_trail.h does the keys): with "Editar caminhos" on, a keyed
// point of a motion path is picked with the mouse and dragged in the view's plane; each step keys the target at that
// frame on the active layer. Releasing is one undo step; right click or Esc puts the keys back.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "anim_trail.h"
#include "app.h"
#include "i18n.h"

typedef struct TrailDrag {
    int object, bone, frame, layer;
    vec3 start;        // the point's world position when the drag began
    vec3 plane_n;      // the view's direction: the point moves in the plane through start that faces the view
    float dx, dy;      // the mouse minus the point on the screen when the drag began
    bool had_action;   // the object's action on the layer before the drag (a copy, to cancel)
    Action saved;
    int result;        // TrailMove of the last step
    bool moved;
} TrailDrag;

bool app_trail_dragging(const App* app) { return app->trail_drag != NULL; }

bool app_trail_drag_target(const App* app, int* object, int* bone, int* frame) {
    const TrailDrag* d = app->trail_drag;
    if (!d) return false;
    *object = d->object;
    *bone = d->bone;
    *frame = d->frame;
    return true;
}

bool app_trail_pick(App* app, float mx, float my, int* object, int* bone, int* frame) {
    if (!app->paths_on || !app->paths_edit) return false;
    int np = 0;
    const MotionPath* paths = app_motion_paths(app, &np);
    float reach = 9.0f * (app->ui_scale > 0.0f ? app->ui_scale : 1.0f), best = reach;
    bool hit = false;
    for (int p = 0; p < np; p++)
        for (int i = 0; i < paths[p].count; i++) {
            if (!paths[p].keyed[i]) continue;
            float sx, sy;
            if (!view3d_project(&app->view, paths[p].pts[i], &sx, &sy)) continue;
            float d = hypotf(sx - mx, sy - my);
            if (d > best) continue;
            best = d;
            hit = true;
            if (object) *object = paths[p].object;
            if (bone) *bone = paths[p].bone;
            if (frame) *frame = paths[p].first + i;
        }
    return hit;
}

static bool path_point(App* app, int object, int bone, int frame, vec3* out) {
    int np = 0;
    const MotionPath* paths = app_motion_paths(app, &np);
    for (int p = 0; p < np; p++) {
        if (paths[p].object != object || paths[p].bone != bone) continue;
        int i = frame - paths[p].first;
        if (i < 0 || i >= paths[p].count) return false;
        *out = paths[p].pts[i];
        return true;
    }
    return false;
}

bool app_trail_drag_begin(App* app, float mx, float my) {
    if (app->trail_drag) return true;
    int object = -1, bone = -1, frame = 0;
    if (!app_trail_pick(app, mx, my, &object, &bone, &frame)) return false;
    Scene* s = &app->scene;
    if (s->layers[s->layer_active].lock) {
        app_set_status(app, TR("A camada '%s' está travada"), s->layers[s->layer_active].name);
        return true; // the click is used (it was on a path point), nothing moves
    }
    TrailDrag* d = calloc(1, sizeof *d);
    if (!d) return false;
    d->object = object;
    d->bone = bone;
    d->frame = frame;
    d->layer = s->layer_active;
    if (!path_point(app, object, bone, frame, &d->start)) {
        free(d);
        return false;
    }
    vec3 o0, d0;
    view3d_ray(&app->view, app->view.x + app->view.w * 0.5f, app->view.y + app->view.h * 0.5f, &o0, &d0);
    d->plane_n = v3_norm(d0);
    float sx = mx, sy = my;
    view3d_project(&app->view, d->start, &sx, &sy);
    d->dx = mx - sx;
    d->dy = my - sy;
    const Action* act = anim_object_action(s, object, d->layer, false);
    d->had_action = act != NULL && action_copy(&d->saved, act);
    app->trail_drag = d;
    return true;
}

void app_trail_drag_update(App* app, float mx, float my) {
    TrailDrag* d = app->trail_drag;
    if (!d) return;
    vec3 ro, rd;
    view3d_ray(&app->view, mx - d->dx, my - d->dy, &ro, &rd);
    float den = v3_dot(rd, d->plane_n);
    if (fabsf(den) < 1e-6f) return;
    float t = v3_dot(v3_sub(d->start, ro), d->plane_n) / den;
    vec3 world = v3(ro.x + rd.x * t, ro.y + rd.y * t, ro.z + rd.z * t);
    int r = motion_trail_move_key(&app->scene, d->object, d->bone, d->frame, world, d->layer);
    if (r == TRAIL_MOVE_NONE) return;
    d->result = r;
    d->moved = true;
    app_motion_paths_invalidate(app);
    app_anim_changed(app);
}

void app_trail_drag_end(App* app, bool confirm) {
    TrailDrag* d = app->trail_drag;
    if (!d) return;
    Scene* s = &app->scene;
    app->trail_drag = NULL;
    if (confirm && d->moved) {
        if (d->had_action) action_free(&d->saved);
        undo_push(app, N_("Mover ponto do caminho"));
        app_set_status(app, d->result == TRAIL_MOVE_ROTATION ? TR("Caminho: key de rotação do quadro %d alterada (o osso gira em torno da cabeça)")
                                                             : TR("Caminho: key de posição do quadro %d alterada"),
                       d->frame);
    } else if (d->moved) { // the keys as they were
        Action* act = anim_object_action(s, d->object, d->layer, false);
        if (act && d->had_action) {
            uint32_t rev = act->revision;
            action_free(act);
            *act = d->saved; // the copy becomes the action again
            act->revision = rev;
            action_touch(act);
        } else if (act) { // the drag made the action: its curves go
            while (act->curve_count) action_remove_curve(act, act->curve_count - 1);
            action_touch(act);
        }
        app_anim_changed(app);
    } else if (d->had_action) {
        action_free(&d->saved);
    }
    app_motion_paths_invalidate(app);
    free(d);
}
