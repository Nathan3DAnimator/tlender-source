// Shift+D, Alt+D and Ctrl+C / Ctrl+V of the 3D viewport and the Outliner (the buffers are in clipboard.c, the
// duplicates in duplicate.c and scene.c). Each operation is one undo step; after a duplicate the move starts, and
// cancelling it keeps the copies (Blender's duplicate_move).
#include <stdio.h>

#include "app.h"
#include "armature_mirror.h"
#include "clipboard.h"
#include "duplicate.h"
#include "imagelib.h"
#include "prefs.h"

static void begin_move(App* app, const char* label) {
    app_transform_begin(app, MODAL_GRAB, label);
    if (app->view.modal != MODAL_NONE) app->xform_push_on_cancel = true; // Esc cancels the move only
    else undo_push(app, label);
}

void app_duplicate_linked(App* app) {
    if (app->mode != MODE_OBJECT || app->view.modal != MODAL_NONE) return;
    if (scene_duplicate_selected_ex(&app->scene, true) == 0) return;
    begin_move(app, N_("Duplicar ligado"));
}

void app_copy_objects(App* app) {
    if (app->view.modal != MODAL_NONE) return;
    char dir[1024] = "", err[256] = "";
    prefs_dir(dir, sizeof dir);
    int n = clipboard_objects_copy(&app->scene, dir, err, sizeof err);
    if (n) app_set_status(app, TR("%d objeto(s) copiado(s) para o buffer"), n);
    else app_set_status(app, "%s", err);
}

void app_paste_objects(App* app) {
    if (app->view.modal != MODAL_NONE) return;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT); // Edit Mode changes go in first
    char dir[1024] = "", err[256] = "";
    prefs_dir(dir, sizeof dir);
    int n = clipboard_objects_paste(&app->scene, dir, err, sizeof err);
    if (!n) {
        app_set_status(app, "%s", err);
        return;
    }
    imagelib_sync(&app->scene);
    undo_push(app, N_("Colar objetos"));
    app_set_status(app, TR("%d objeto(s) colado(s)"), n);
}

void app_edit_duplicate(App* app) {
    if (app->view.modal != MODAL_NONE) return;
    if (app_edit_armature(app)) {
        bool any = false;
        EDIT_EACH(app, true) { // every armature in Edit Mode, then one move
            Armature* a = app_edit_armature(app);
            if (a && armature_duplicate_selected(a)) {
                armature_update(a);
                any = true;
            }
        }
        if (!any) {
            app_set_status(app, TR("Selecione ossos para duplicar"));
            return;
        }
        begin_move(app, N_("Duplicar ossos"));
        return;
    }
    if (!app_edit_mesh(app)) return;
    bool any = false;
    EDIT_EACH(app, true) { // every mesh in Edit Mode
        Mesh* m = app_edit_mesh(app);
        if (m && mesh_duplicate_selected(m)) any = true;
    }
    if (!any) {
        app_set_status(app, TR("Selecione vértices, arestas ou faces para duplicar"));
        return;
    }
    begin_move(app, N_("Duplicar"));
}
