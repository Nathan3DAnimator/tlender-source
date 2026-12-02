// F5 Aprendizado (included by app_smoke.c).
// TLENDER_SMOKE=manualshots: the manual's screenshots (docs/manual_*.md, data/manual/img), taken by the running program
// of its own window, in the three languages, into TLENDER_SHOT_DIR/<pt|en|es>/. Each scene is made as the tutorial says
// (the same objects and numbers). Run with APPDATA in an empty folder: no recent files nor preferences of the user get
// into the pictures. The window's client area only (bugreport_capture_window_content): no title bar, no desktop.
// TLENDER_SMOKE=examples: the example projects (examples.h) opened by File > Open's function, untitled; with
// TLENDER_SHOT_DIR, then a picture of the splash (its example rows) and of a manual page (screenshot and links) there,
// to look at (they are not part of the manual).
#include <GLFW/glfw3.h>

#include "bugreport.h"
#include "examples.h"
#include "image.h"
#include "platform_files.h"
#include "tasks.h"

#define SHOT_W 1280
#define SHOT_H 800 // tall enough for the Data tab down to Generate Rig
#define SHOT_SETTLE 45 // steps (8 frames each) between a scene made and its picture: the materials compile once

static const char* const k_shot_names[] = { "inicio-tela", "inicio-modelar", "inicio-material", "inicio-rig",
                                            "inicio-animar", "inicio-render" };
#define SHOT_COUNT ((int)(sizeof k_shot_names / sizeof k_shot_names[0]))

static void shot_shading(App* app, int shading) {
    app->view.shading = shading;
    for (int i = 0; i < TL_MAX_VIEW3D; i++)
        if (app->area3d[i].used) app_area_view(app, i)->shading = shading;
}

static void shot_delete_cube(App* app) {
    app_set_object_selection(app, sm_select_mesh(app), false);
    app_delete_selected_objects(app);
}

// The tutorial's mug: a cylinder without its top, Solidify 0.12, and the torus as the handle
static void shot_mug(App* app) {
    Scene* s = &app->scene;
    shot_delete_cube(app);
    app_add_primitive(app, PRIM_CYLINDER);
    int cup = s->active;
    app_set_mode(app, MODE_EDIT);
    app_set_select_mode(app, SELECT_FACE);
    Mesh* m = app_edit_mesh(app);
    if (m) {
        mesh_select_all(m, false);
        for (uint32_t f = 0; f < m->face_count; f++)
            if (mesh_face_normal(m, f).z > 0.9f) mesh_select_face(m, f, true);
        app_delete_selected(app);
    }
    app_set_mode(app, MODE_OBJECT);
    app_set_object_selection(app, cup, false);
    int mi = app_mod_add(app, MOD_SOLIDIFY);
    if (mi >= 0) {
        s->mods.items[mi].solidify.thickness = 0.12f;
        mods_touch(s);
    }
    app_add_primitive(app, PRIM_TORUS);
    Object* handle = &s->objects[s->active];
    handle->scale = v3(0.6f, 0.6f, 0.6f);
    handle->rot = v3(TL_DEG2RAD(90.0f), 0.0f, 0.0f);
    handle->loc = v3(1.55f, 0.0f, 0.0f);
    scene_update_world(s);
    app_set_object_selection(app, s->active, false);
    app_set_object_selection(app, cup, true);
}

static void shot_base_color(App* app, float r, float g, float b) {
    Scene* s = &app->scene;
    if (s->active < 0) return;
    int mat = object_active_material(s, &s->objects[s->active]);
    if (mat < 0) return;
    NodeTree* t = s->materials[mat].tree;
    int p = nodetree_surface_principled(t);
    const NodeDef* d = p >= 0 ? node_def(t->nodes[p].type) : NULL;
    for (int k = 0; d && k < d->nin; k++)
        if (d->in[k].type == SOCK_COLOR) { // the first color socket: Base Color
            t->nodes[p].in[k][0] = r, t->nodes[p].in[k][1] = g, t->nodes[p].in[k][2] = b, t->nodes[p].in[k][3] = 1.0f;
            break;
        }
}

static void shot_scene(App* app, int shot) {
    Scene* s = &app->scene;
    app_set_workspace(app, WS_LAYOUT);
    shot_shading(app, VP_SOLID);
    switch (shot) {
    case 0: // the screen on opening
        app_set_object_selection(app, sm_select_mesh(app), false);
        ui_properties_show_tab("object");
        break;
    case 1:
        shot_mug(app);
        ui_properties_show_tab("modifiers");
        app_frame_selected(app);
        break;
    case 2:
        shot_mug(app);
        app_material_new(app);
        shot_base_color(app, 0.03f, 0.16f, 0.45f);
        ui_properties_show_tab("material");
        shot_shading(app, VP_MATERIAL);
        app_frame_selected(app);
        break;
    case 3: {
        shot_delete_cube(app);
        app_add_metarig(app, 0); // Humano
        Armature* a = s->active >= 0 ? object_armature(s, &s->objects[s->active]) : NULL;
        if (a) a->in_front = true;
        ui_properties_show_tab("data");
        app_frame_selected(app);
        break;
    }
    case 4: {
        int cube = sm_select_mesh(app);
        s->frame_end = 25;
        static const int frames[3] = { 1, 13, 25 };
        for (int k = 0; k < 3 && cube >= 0; k++) {
            app_set_frame(app, frames[k]);
            s->objects[cube].loc.z = k == 1 ? 2.0f : 0.0f;
            scene_update_world(s);
            app_insert_keyframe(app);
        }
        s->frame_end = 24;
        app_set_frame(app, 7);
        ui_properties_show_tab("object");
        break;
    }
    default:
        s->frame_end = 24;
        // a neutral folder in the summary: the default "//render/" of an untitled scene is under the user's Documents
        snprintf(s->render.out.filepath, sizeof s->render.out.filepath, "C:/Videos/tutorial/");
        ui_properties_show_tab("render");
        break;
    }
    app->status[0] = '\0';
    app->status_until = 0.0;
}

static bool shot_window(App* app, const char* dir, const char* name) {
    char path[1200];
    tl_make_dirs(dir);
    snprintf(path, sizeof path, "%s/%s.png", dir, name);
    int w = 0, h = 0;
    uint8_t* rgba = bugreport_capture_window_content(app->window, &w, &h);
    bool ok = rgba && png_write_rgba(path, rgba, w, h);
    free(rgba);
    sm_log("foto: %s %dx%d%s", name, w, h, ok ? "" : "  NÃO GRAVOU");
    return ok;
}

static bool manualshots_step(App* app, int step) {
    static const struct { int lang; const char* code; } langs[3] = { { LANG_PT_BR, "pt" }, { LANG_EN, "en" }, { LANG_ES, "es" } };
    static int bad, held; // held: steps spent waiting for the running tasks before a picture
    static View3D start_view; // every picture from the same view
    int per = SHOT_SETTLE + 2; // new scene, scene made, waiting..., picture
    int total = 3 * SHOT_COUNT * per;
    if (step == 0) held = 0, start_view = app->view;
    if (step - held >= total) {
        sm_log(bad ? "manualshots: FALHOU (%d)" : "manualshots: OK (%d falha(s))", bad);
        return false;
    }
    const char* dir = getenv("TLENDER_SHOT_DIR");
    if (!dir || !dir[0]) {
        sm_log("manualshots: defina TLENDER_SHOT_DIR");
        return false;
    }
    int k = step - held;
    int n = k / per, in = k % per;
    TaskInfo running[1];
    if (in == per - 1 && task_snapshot(running, 1) > 0 && held < 1500) { // the status bar's progress out of the picture
        held++;
        return true;
    }
    int lang = n / SHOT_COUNT, shot = n % SHOT_COUNT;
    ui_splash_dismiss();
    ui_setup_skip(app);
    if (in == 0) {
        if (step == 0) {
            bad = 0;
            glfwRestoreWindow(app->window);
            glfwSetWindowSize(app->window, SHOT_W, SHOT_H);
        }
        app->prefs.language = langs[lang].lang;
        i18n_set_language(langs[lang].lang);
        app->modified = false;
        app_request(app, PENDING_NEW);
        app->view = start_view;
        for (int i = 0; i < TL_MAX_VIEW3D; i++)
            if (app->area3d[i].used) *app_area_view(app, i) = start_view;
    } else if (in == 1) {
        shot_scene(app, shot);
    } else if (in == per - 1) {
        char folder[1100];
        snprintf(folder, sizeof folder, "%s/%s", dir, langs[lang].code);
        if (!shot_window(app, folder, k_shot_names[shot])) bad++;
        app->modified = false;
    }
    return true;
}

static bool examples_step(App* app, int step) {
    static int bad;
    if (step == 0) bad = 0;
    const ExampleProject* e = examples_get(step);
    const char* dir = getenv("TLENDER_SHOT_DIR");
    if (!e && dir && dir[0]) { // the pictures to look at: the splash, then a manual page
        int k = step - examples_count();
        if (k == 0) {
            app->modified = false;
            app_request(app, PENDING_NEW);
            glfwSetWindowSize(app->window, SHOT_W, SHOT_H);
            ui_splash_open(app);
        } else if (k == 30) {
            shot_window(app, dir, "foto-abertura");
            ui_splash_dismiss();
            app_manual_open(app, "start-here");
        } else if (k == 60) {
            shot_window(app, dir, "foto-manual");
        }
        if (k <= 60) return true;
    }
    if (!e) {
        sm_log(bad ? "examples: FALHOU (%d)" : "examples: OK (%d falha(s))", bad);
        app->modified = false;
        return false;
    }
    char path[1200];
    bool found = examples_path(e->id, path, sizeof path);
    bool opened = found && app_open_path(app, path);
    bool recent = false;
    const AppState* st = app_state();
    for (int i = 0; found && i < st->recent_count; i++) recent |= strstr(st->recent[i], e->file) != NULL;
    bool ok = opened && app->filepath[0] == '\0' && !recent && app->scene.object_count >= 3;
    if (!ok) bad++;
    sm_log("examples: %s: %d objetos, sem nome %s, fora dos recentes %s%s", e->id, app->scene.object_count,
           app->filepath[0] ? "não" : "sim", recent ? "não" : "sim", ok ? "" : "  ERRADO");
    return true;
}
