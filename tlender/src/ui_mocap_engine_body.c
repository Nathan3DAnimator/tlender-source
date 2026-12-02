// The Mocap tab's "Boneco 3D" (ui_mocap_engine_body.h).
#include <stdio.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "i18n.h"
#include "mocap_engine_body.h"
#include "mocap_session.h"
#include "platform.h"
#include "rig.h"
#include "ui.h"

#define MAX_RESULTS 32

typedef struct BodyResult {
    char name[64];  // the armature object's name (results are found by it: indices move when objects are deleted)
    char project[1024], kind[64];
    float color[3];
    bool has_color, people;
} BodyResult;

static struct {
    bool init;
    bool on, people; // "Boneco 3D", "Em cada pessoa"
    BodyResult r[MAX_RESULTS];
    int n;
    char note[512];
} g_mb;

static void ensure(void) {
    if (g_mb.init) return;
    g_mb.on = g_mb.people = true;
    g_mb.init = true;
}

static int object_named(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (!strcmp(s->objects[i].name, name)) return i;
    return -1;
}

static bool wanted(bool people) { return g_mb.on && (!people || g_mb.people); }

static bool attach(App* app, int armature, const BodyResult* r) {
    Scene* s = &app->scene;
    int kids[2];
    if (mocap_body_children(s, armature, kids, 2) > 0) return true;
    char err[512];
    double t0 = tl_time_seconds();
    int body = mocap_body_attach(s, armature, r->project, r->kind, r->has_color ? r->color : NULL, err, sizeof err);
    if (body < 0) {
        snprintf(g_mb.note, sizeof g_mb.note, TR("Boneco 3D: %s"), err);
        return false;
    }
    snprintf(g_mb.note, sizeof g_mb.note, TR("Boneco 3D de %s: %u vértices (%.1f s)."), s->objects[armature].name,
             s->meshes[s->objects[body].mesh].vert_count, tl_time_seconds() - t0);
    return true;
}

void ui_mocap_body_result(App* app, int armature, const char* project, const char* kind, const float srgb[3], bool people) {
    ensure();
    Scene* s = &app->scene;
    if (armature < 0 || armature >= s->object_count) return;
    BodyResult r;
    memset(&r, 0, sizeof r);
    snprintf(r.name, sizeof r.name, "%s", s->objects[armature].name);
    snprintf(r.project, sizeof r.project, "%s", project);
    snprintf(r.kind, sizeof r.kind, "%s", kind);
    if (srgb) r.color[0] = srgb[0], r.color[1] = srgb[1], r.color[2] = srgb[2], r.has_color = true; // copied first: the scene grows
    r.people = people;
    int slot = -1;
    for (int i = 0; i < g_mb.n; i++) // the same name again (a result made again) or a result no longer in the scene
        if (!strcmp(g_mb.r[i].name, r.name) || object_named(s, g_mb.r[i].name) < 0) {
            slot = i;
            break;
        }
    if (slot < 0) slot = g_mb.n < MAX_RESULTS ? g_mb.n++ : MAX_RESULTS - 1;
    g_mb.r[slot] = r;
    if (wanted(people)) attach(app, armature, &g_mb.r[slot]);
}

void ui_mocap_body_select_with(App* app, int armature) {
    Scene* s = &app->scene;
    int kids[16], n = mocap_body_children(s, armature, kids, 16);
    for (int i = 0; i < n && i < 16; i++) s->objects[kids[i]].selected = true;
}

// The box changed: the bonecos of the results in the scene follow it
static void apply_boxes(App* app) {
    Scene* s = &app->scene;
    int added = 0, removed = 0;
    for (int i = 0; i < g_mb.n; i++) {
        int arm = object_named(s, g_mb.r[i].name);
        if (arm < 0 || s->objects[arm].type != OBJ_ARMATURE) continue;
        int kids[16], n = mocap_body_children(s, arm, kids, 16);
        if (wanted(g_mb.r[i].people) && !n) added += attach(app, arm, &g_mb.r[i]);
        else if (!wanted(g_mb.r[i].people) && n) {
            scene_deselect_all(s);
            for (int k = 0; k < n && k < 16; k++) s->objects[kids[k]].selected = true;
            app_delete_selected_objects(app);
            removed += n;
        }
    }
    if (added || removed) {
        if (added) undo_push(app, N_("Boneco 3D"));
        app_evaluate(app);
    }
}

void ui_mocap_body_set(App* app, bool on, bool people) {
    ensure();
    g_mb.on = on, g_mb.people = people;
    apply_boxes(app);
}

// --- An RGB MoCap FBX imported into the scene -------------------------------------------------------------------------
static int imported_rig(const App* app) {
    const Scene* s = &app->scene;
    int a = s->active;
    if (a < 0 || a >= s->object_count || s->objects[a].type != OBJ_ARMATURE) return -1;
    int p = rig_prop_find(s, a, "", "rgbmocap_skeleton");
    if (p < 0) return -1;
    uint32_t len = 0;
    const uint8_t* d = rig_prop_data(s, &s->rig.props[p], &len);
    return d && len >= 10 && !memcmp(d, "Humanoid52", 10) ? a : -1;
}

static void put_on_imported(App* app, struct MocapSession* ms, int arm) {
    Scene* s = &app->scene;
    char err[512], project[1024], kind[64];
    double t0 = tl_time_seconds();
    int body = mocap_body_attach_imported(s, arm, ms->eng.home, project, sizeof project, kind, sizeof kind, err, sizeof err);
    if (body < 0) {
        snprintf(g_mb.note, sizeof g_mb.note, TR("Boneco 3D: %s"), err);
        return;
    }
    snprintf(g_mb.note, sizeof g_mb.note, TR("Boneco 3D de %s pelo projeto %s (%s), %.1f s."), s->objects[arm].name, project, kind,
             tl_time_seconds() - t0);
    undo_push(app, N_("Boneco 3D"));
    app_evaluate(app);
}

void ui_mocap_body_sidebar(App* app, struct MocapSession* ms, bool busy) {
    ensure();
    igSeparatorText(TR("Boneco 3D"));
    igBeginDisabled(busy);
    bool changed = igCheckbox(TR("Boneco 3D"), &g_mb.on);
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("O corpo da pessoa como o RGB MoCap mostra (a malha do modelo do corpo com a forma dela), filho da armature "
                              "do resultado, com os pesos nos 52 ossos: anima junto na viewport e no render, os ossos por cima."));
    igIndent(0);
    igBeginDisabled(!g_mb.on);
    changed |= igCheckbox(TR("Em cada pessoa"), &g_mb.people);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("Com várias pessoas, cada uma ganha o seu boneco na cor dela."));
    igEndDisabled();
    igUnindent(0);
    if (changed) apply_boxes(app);
    int arm = imported_rig(app);
    if (arm >= 0) {
        int kids[2];
        bool has = mocap_body_children(&app->scene, arm, kids, 2) > 0;
        igBeginDisabled(has || !ms->eng.home[0]);
        if (igButton(TR("Pôr o boneco"), (ImVec2){ -1, 0 })) put_on_imported(app, ms, arm);
        igEndDisabled();
        if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            igSetTooltip("%s", has ? TR("Esta armature já tem o boneco.")
                                   : TR("O FBX do RGB MoCap não traz a malha: o boneco vem do projeto de origem, achado na pasta do motor "
                                        "pelo movimento."));
    }
    igEndDisabled();
    if (g_mb.note[0]) igTextWrapped("%s", g_mb.note);
}
