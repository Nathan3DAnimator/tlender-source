// One gesture of the user, one undo step (app.h: app_undo_gesture_*), and the gestures made of several operations that
// would each push a step: "Criar projeto 2D" (the 2D Animation tab). Linked into tlender_tests (tests/test_gesture.c).
#include "app.h"
#include "gpencil_ux.h"
#include "i18n.h"

void app_undo_gesture_begin(App* app) { app->gesture_depth++; }

void app_undo_gesture_end(App* app, const char* label) {
    if (app->gesture_depth <= 0) return;
    if (--app->gesture_depth == 0 && label) undo_push(app, label);
}

bool app_undo_gesture_holds(const App* app) { return app->gesture_depth > 0; }

// One step for all of it: leaving the mode it was in, the camera, the drawing and entering Draw Mode (app_set_mode pushes
// a step of its own outside a gesture: inside, the "Modo Desenho" step would hold the project and Ctrl+Z would keep it)
bool app_gpencil_project_2d(App* app) {
    if (app->view.modal != MODAL_NONE) app_transform_end(app, false); // the G / R / S in progress is its own gesture
    app_undo_gesture_begin(app);
    int was = app->mode;
    if (app->mode != MODE_OBJECT) app_set_mode(app, MODE_OBJECT);
    if (gpx_scene_add_2d(&app->scene) < 0) { // nothing made: only the mode it left is a step
        app_undo_gesture_end(app, was != MODE_OBJECT && app->mode == MODE_OBJECT ? N_("Modo Objeto") : NULL);
        app_set_status(app, "%s", TR("Sem memória para criar o projeto 2D"));
        return false;
    }
    app->autokey = true; // as the 2D Animation template
    app_evaluate(app);
    app_view_camera_into(app, &app->view);
    gpx_view_2d_paper(&app->view); // white paper of the view's own: the scene's world stays
    app_set_mode(app, MODE_PAINT_GPENCIL);
    app_undo_gesture_end(app, N_("Criar projeto 2D"));
    app_set_status(app, "%s", TR("Projeto 2D criado nesta cena: é só desenhar. I abre o menu de chaves; U, o de cores"));
    return true;
}
