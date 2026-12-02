// Hair in the app: Add > Hair, the Sculpt Mode strokes (grooming) and the operations of the Hair properties.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "hair.h"
#include "hair_dynamics.h"
#include "hair_sculpt.h"
#include "i18n.h"
#include "platform.h"
#include "tasks.h"
#include <stdint.h>

HairBrush* app_hair_brush(App* app) {
    if (app->hair_brushes[0].radius <= 0.0f) // the first use: Blender's defaults for every brush
        for (int t = 0; t < HBRUSH_COUNT; t++) hair_brush_defaults(&app->hair_brushes[t], t);
    int t = app->hair_brush >= 0 && app->hair_brush < HBRUSH_COUNT ? app->hair_brush : HBRUSH_COMB;
    return &app->hair_brushes[t];
}

Hair* app_hair_active(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return NULL;
    return object_hair(s, &s->objects[s->active]);
}

void app_add_hair(App* app, int preset) {
    Scene* s = &app->scene;
    int surface = s->active;
    if (surface < 0 || surface >= s->object_count || s->objects[surface].type != OBJ_MESH || s->objects[surface].mesh < 0) {
        app_set_status(app, "%s", TR("Selecione uma malha para receber o hair (a superfície)"));
        return;
    }
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    int o = scene_add_hair(s, surface, preset);
    if (o < 0) {
        app_set_status(app, "%s", TR("Memória insuficiente."));
        return;
    }
    const Hair* h = object_hair_c(s, &s->objects[o]);
    if (preset == HAIR_PRESET_SCATTER && h && h->inst_count == 0)
        app_set_status(app, "%s", TR("Espalhar: selecione os objetos a espalhar junto com a superfície (ativa) ou escolha-os nas propriedades"));
    app_evaluate(app);
    undo_push(app, hair_preset_name(preset));
}

void app_hair_changed(App* app, const char* label) {
    Hair* h = app_hair_active(app);
    if (h) hair_changed(h);
    app_evaluate(app);
    undo_push(app, label);
}

void app_hair_reattach(App* app) {
    Hair* h = app_hair_active(app);
    const Mesh* rest = h ? hair_rest_mesh(&app->scene, h, NULL, NULL) : NULL;
    if (!rest) return;
    hair_reattach(h, rest);
    app_hair_changed(app, N_("Fixar guias de novo"));
}

void app_hair_grow(App* app, int count, float length, int points) {
    Hair* h = app_hair_active(app);
    const Mesh* rest = h ? hair_rest_mesh(&app->scene, h, NULL, NULL) : NULL;
    if (!rest) return;
    int n = hair_grow_guides(h, rest, count, length, points, -1.0f, 0.3f, (uint32_t)h->guides.count * 2654435761u + 17u);
    app_set_status(app, TR("%d guias adicionadas"), n);
    app_hair_changed(app, N_("Crescer guias"));
}

void app_hair_clear_guides(App* app) {
    Hair* h = app_hair_active(app);
    if (!h) return;
    guides_clear(&h->guides);
    app_hair_changed(app, N_("Apagar guias"));
}

// --- Sculpt Mode -----------------------------------------------------------------------------------------------------

static Object* sculpt_object(App* app) {
    Object* o = app_mode_object(app);
    return o && app->mode == MODE_SCULPT_CURVES && o->type == OBJ_HAIR ? o : NULL;
}

static void stroke_dab(App* app, float mx, float my) {
    Object* o = sculpt_object(app);
    Hair* h = o ? object_hair(&app->scene, o) : NULL;
    if (!h) return;
    const vec3* def = NULL;
    const Mesh* rest = hair_rest_mesh(&app->scene, h, &def, NULL);
    if (!rest) return;
    View3D* v = &app->view;
    HairStrokeView sv;
    sv.viewproj = v->viewproj;
    sv.inv_viewproj = v->inv_viewproj;
    sv.width = v->w;
    sv.height = v->h;
    sv.world = object_matrix(o);
    HairBrush b = *app_hair_brush(app);
    b.radius *= app->ui_scale > 0.0f ? app->ui_scale : 1.0f;
    b.symmetry_x = app->hair_symmetry_x;
    b.invert = b.invert != igGetIO_Nil()->KeyCtrl; // Ctrl: the brush's other direction
    int r = hair_sculpt_dab(h, rest, def, &b, &sv, mx - v->x, my - v->y, app->hair_last_x - v->x, app->hair_last_y - v->y,
                            app->hair_seed++);
    app->hair_stroke_changes |= r;
    app->hair_last_x = mx;
    app->hair_last_y = my;
}

void app_hair_stroke_begin(App* app, float mx, float my) {
    if (!sculpt_object(app)) return;
    Hair* h = object_hair(&app->scene, sculpt_object(app));
    app->hair_stroke = true;
    app->hair_stroke_changes = 0;
    app->hair_last_x = mx;
    app->hair_last_y = my;
    // Adding and deleting guides would make the children's table again at every dab: it waits for the stroke's end
    int t = app_hair_brush(app)->type;
    if (h && (t == HBRUSH_ADD || t == HBRUSH_DELETE || t == HBRUSH_DENSITY || t == HBRUSH_SLIDE)) hair_hold_children(h, true);
    // Brushes that act where the mouse is (not as it moves) dab right away
    if (t == HBRUSH_ADD || t == HBRUSH_DELETE || t == HBRUSH_DENSITY || t == HBRUSH_GROW || t == HBRUSH_PINCH ||
        t == HBRUSH_PUFF || t == HBRUSH_SMOOTH)
        stroke_dab(app, mx, my);
}

void app_hair_stroke_update(App* app, float mx, float my) {
    if (!app->hair_stroke) return;
    // Dabs along the mouse path, a fifth of the brush radius apart (Blender's spacing); Add makes one per spacing too
    HairBrush* b = app_hair_brush(app);
    float spacing = fmaxf(b->radius * app->ui_scale * 0.2f, 1.0f);
    float dx = mx - app->hair_last_x, dy = my - app->hair_last_y, len = sqrtf(dx * dx + dy * dy);
    if (len < spacing) return;
    int steps = (int)(len / spacing);
    if (steps > 32) steps = 32;
    float x0 = app->hair_last_x, y0 = app->hair_last_y;
    for (int k = 1; k <= steps; k++) stroke_dab(app, x0 + dx * (float)k / (float)steps, y0 + dy * (float)k / (float)steps);
}

void app_hair_stroke_end(App* app) {
    if (!app->hair_stroke) return;
    app->hair_stroke = false;
    Object* o = sculpt_object(app);
    Hair* h = o ? object_hair(&app->scene, o) : NULL;
    if (h) hair_hold_children(h, false);
    if (app->hair_stroke_changes) {
        app_evaluate(app);
        undo_push(app, hair_brush_name(app_hair_brush(app)->type));
    }
    app->hair_stroke_changes = 0;
}

// --- The dynamics' bake ---

static void bake_job(App* app, void* user) {
    int obj = (int)(intptr_t)user;
    char err[256] = "";
    double t0 = tl_time_seconds();
    if (scene_hair_bake(&app->scene, obj, task_busy_id(), err, sizeof err))
        app_set_status(app, TR("Bake do hair: %d quadros em %.1f s"), app->scene.frame_end - app->scene.frame_start + 1,
                       tl_time_seconds() - t0);
    else
        app_set_status(app, "%s: %s", TR("Bake do hair"), err[0] ? err : TR("falhou"));
}

void app_hair_bake(App* app, int obj) {
    app_busy_run(app, N_("Bake do hair"), NULL, TASK_CANCELLABLE, bake_job, (void*)(intptr_t)obj);
}

void app_hair_free_bake(App* app, int obj) {
    scene_hair_free_bake(&app->scene, obj);
    app_evaluate(app);
    app_set_status(app, "%s", TR("Bake do hair liberado"));
}
