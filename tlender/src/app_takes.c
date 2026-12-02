// The takes in the app (app_takes.h; plan item I37).
#include "app_takes.h"

#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "render.h"
#include "shots.h"
#include "takes.h"

static void takes_done(App* app, const char* label) {
    app_evaluate(app);
    undo_push(app, label);
}

static int capture_camera(App* app) {
    Scene* s = &app->scene;
    return s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_CAMERA ? s->active : render_find_camera(s);
}

void app_take_add(App* app) {
    Scene* s = &app->scene;
    int cam = capture_camera(app);
    int idx = take_add(s, "");
    if (idx < 0) {
        app_set_status(app, TR("Takes: a lista está cheia (%d)"), TL_MAX_TAKES);
        return;
    }
    int n = take_capture(s, idx, cam, true);
    if (n < 0) app_set_status(app, TR("Take %s criado, mas os ajustes não couberam (no máximo %d): selecione menos objetos e use Capturar"), s->takes->takes[idx].name, TL_TAKE_OVERRIDES);
    else app_set_status(app, TR("Take %s: câmera %s, %d ajuste(s) de material e visibilidade"), s->takes->takes[idx].name, cam >= 0 ? s->objects[cam].name : TR("(a da cena)"), n);
    takes_done(app, N_("Novo take"));
}

void app_take_remove(App* app, int index) {
    Scene* s = &app->scene;
    if (!s->takes || index < 0 || index >= s->takes->count) return;
    char name[TL_TAKE_NAME_LEN];
    snprintf(name, sizeof name, "%s", s->takes->takes[index].name);
    take_remove(s, index);
    for (int i = 0; s->shots && i < s->shots->count; i++) // shots that named it render the scene as it is
        if (strcmp(s->shots->shots[i].take, name) == 0) s->shots->shots[i].take[0] = '\0';
    takes_done(app, N_("Remover take"));
}

void app_take_rename(App* app, int index, const char* name) {
    Scene* s = &app->scene;
    if (!s->takes || index < 0 || index >= s->takes->count || !name || !name[0]) return;
    char old[TL_TAKE_NAME_LEN];
    snprintf(old, sizeof old, "%s", s->takes->takes[index].name);
    take_rename(s, index, name);
    for (int i = 0; s->shots && i < s->shots->count; i++)
        if (strcmp(s->shots->shots[i].take, old) == 0) snprintf(s->shots->shots[i].take, sizeof s->shots->shots[i].take, "%s", s->takes->takes[index].name);
    undo_push(app, N_("Renomear take"));
}

void app_take_capture(App* app, int index) {
    Scene* s = &app->scene;
    if (!s->takes || index < 0 || index >= s->takes->count) return;
    int n = take_capture(s, index, capture_camera(app), true);
    if (n < 0) {
        app_set_status(app, TR("Takes: os ajustes não couberam (no máximo %d por take): selecione menos objetos"), TL_TAKE_OVERRIDES);
        return;
    }
    app_set_status(app, TR("Take %s capturado: %d ajuste(s)"), s->takes->takes[index].name, n);
    takes_done(app, N_("Capturar no take"));
}

void app_take_apply(App* app, int index) {
    Scene* s = &app->scene;
    if (!s->takes || index < 0 || index >= s->takes->count) return;
    int miss = 0;
    take_apply(s, index, &miss);
    s->takes->active = index;
    if (miss) app_set_status(app, TR("Take %s aplicado; %d objeto(s) ou material(is) não foram encontrados"), s->takes->takes[index].name, miss);
    else app_set_status(app, TR("Take %s aplicado à cena"), s->takes->takes[index].name);
    takes_done(app, N_("Aplicar take"));
}

void app_take_set_camera(App* app, int index, int camera) {
    Scene* s = &app->scene;
    if (!s->takes || index < 0 || index >= s->takes->count) return;
    Take* t = &s->takes->takes[index];
    if (camera >= 0 && camera < s->object_count) snprintf(t->camera, sizeof t->camera, "%s", s->objects[camera].name);
    else t->camera[0] = '\0';
    takes_done(app, N_("Câmera do take"));
}

void app_take_set_enabled(App* app, int index, bool enabled) {
    Scene* s = &app->scene;
    if (!s->takes || index < 0 || index >= s->takes->count) return;
    s->takes->takes[index].enabled = enabled;
    undo_push(app, enabled ? N_("Ligar take") : N_("Desligar take"));
}

void app_take_set_quality(App* app, int index, int samples, int percent, bool done) {
    Scene* s = &app->scene;
    if (!s->takes || index < 0 || index >= s->takes->count) return;
    Take* t = &s->takes->takes[index];
    t->samples = samples < 0 ? 0 : samples;
    t->percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    if (done) undo_push(app, N_("Qualidade do take"));
}

void app_shot_set_take(App* app, int shot, int take) {
    Scene* s = &app->scene;
    if (!s->shots || shot < 0 || shot >= s->shots->count) return;
    Shot* sh = &s->shots->shots[shot];
    if (s->takes && take >= 0 && take < s->takes->count) snprintf(sh->take, sizeof sh->take, "%s", s->takes->takes[take].name);
    else sh->take[0] = '\0';
    undo_push(app, N_("Take do shot"));
}
