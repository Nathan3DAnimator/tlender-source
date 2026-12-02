// One gesture, one undo step (app_gesture.c, tlender_tests undo): "Criar projeto 2D" makes the camera and the drawing
// and enters Draw Mode, and Ctrl+Z takes all of it back. Runs on an App without a window (test_multiedit.c's me_app);
// the app.c calls it makes are this file's: app_set_mode pushes its step as app.c's does, undo_push (test_multiedit.c)
// hands every step to the recorder below, which keeps what the real states hold that matters here.
typedef struct GestureStep {
    char label[48];
    int objects, mode;
    bool camera_2d, stroke;
} GestureStep;

static GestureStep s_gs_steps[16];
static int s_gs_count, s_gs_pos;

static bool gs_has(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return true;
    return false;
}

static void gs_capture(App* app, const char* label) {
    if (s_gs_pos + 1 >= (int)(sizeof s_gs_steps / sizeof s_gs_steps[0])) return;
    s_gs_count = s_gs_pos + 1; // the redo branch goes, as undo_push's
    GestureStep* g = &s_gs_steps[s_gs_count++];
    snprintf(g->label, sizeof g->label, "%s", label ? label : "?");
    g->objects = app->scene.object_count;
    g->mode = app->mode;
    g->camera_2d = gs_has(&app->scene, "Camera 2D");
    g->stroke = gs_has(&app->scene, "Stroke");
    s_gs_pos = s_gs_count - 1;
}

static void gs_reset(App* app) { // undo_reset: the "Original" state
    s_gs_count = 0;
    s_gs_pos = -1;
    gs_capture(app, "Original");
}

// What app.c's app_set_mode does with the undo history: the mode changes and its step is pushed
bool app_set_mode(App* app, int mode) {
    if (mode == app->mode) return true;
    app->mode = mode;
    app->edit_object = mode == MODE_OBJECT ? -1 : app->scene.active;
    undo_push(app, mode == MODE_OBJECT ? "Modo Objeto" : mode == MODE_PAINT_GPENCIL ? "Modo Desenho" : "Modo");
    return true;
}
void app_set_status(App* app, const char* fmt, ...) {
    (void)app;
    (void)fmt;
}
void app_evaluate(App* app) { (void)app; }
void app_transform_end(App* app, bool confirm) {
    (void)app;
    (void)confirm;
}
bool app_view_camera_into(App* app, View3D* v) {
    (void)app;
    (void)v;
    return true;
}

static void test_gesture_nesting(void) {
    printf("Gesto: os passos de dentro ficam retidos e o fim grava um só\n");
    App* app = me_app();
    s_me_pushes = 0;
    app_undo_gesture_begin(app);
    undo_push(app, "dentro 1");
    app_undo_gesture_begin(app);
    undo_push(app, "dentro 2");
    app_undo_gesture_end(app, "interno");
    CHECK(s_me_pushes == 0 && app_undo_gesture_holds(app), "o gesto de dentro não grava (%d passos)", s_me_pushes);
    app_undo_gesture_end(app, "Gesto");
    CHECK(s_me_pushes == 1 && strcmp(s_me_label, "Gesto") == 0 && !app_undo_gesture_holds(app),
          "o de fora grava um passo com o nome dele (%d, %s)", s_me_pushes, s_me_label);
    app_undo_gesture_end(app, "sobra");
    CHECK(s_me_pushes == 1 && app->gesture_depth == 0, "um fim a mais não grava nem fica negativo");
    undo_push(app, "depois");
    CHECK(s_me_pushes == 2, "fora do gesto o passo vai direto");
    me_app_free(app);
}

// A scene with N objects, in start_mode -> Criar projeto 2D -> one step; Ctrl+Z: N objects, no Camera 2D nor Stroke,
// the mode it had; Ctrl+Shift+Z: the project again, in Draw Mode
static void test_gesture_project_2d_case(int start_mode) {
    App* app = me_app();
    Scene* s = &app->scene;
    int cube = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, 0));
    scene_add_primitive(s, PRIM_CUBE, v3(3, 0, 0));
    s->active = cube;
    app->mode = start_mode;
    app->edit_object = start_mode == MODE_OBJECT ? -1 : cube;
    int n = s->object_count;
    s_undo_record = gs_capture;
    gs_reset(app);
    bool ok = app_gpencil_project_2d(app);
    s_undo_record = NULL;
    const char* from = start_mode == MODE_OBJECT ? "Modo Objeto" : "Modo Edição";
    CHECK(ok && s->object_count == n + 2 && gs_has(s, "Camera 2D") && gs_has(s, "Stroke") && app->mode == MODE_PAINT_GPENCIL,
          "%s: o projeto cria a câmera e o desenho e entra no Modo Desenho (%d objetos)", from, s->object_count);
    CHECK(s_gs_count == 2 && strcmp(s_gs_steps[1].label, "Criar projeto 2D") == 0,
          "%s: um passo só, \"Criar projeto 2D\" (%d passos; o 2º: %s)", from, s_gs_count - 1,
          s_gs_count > 1 ? s_gs_steps[1].label : "-");
    // Ctrl+Z: the state before the gesture
    const GestureStep* back = s_gs_pos >= 1 ? &s_gs_steps[s_gs_pos - 1] : NULL;
    CHECK(back && back->objects == n && !back->camera_2d && !back->stroke && back->mode == start_mode,
          "%s: Ctrl+Z volta a %d objetos sem Camera 2D nem Stroke, no modo de antes (voltou a %d objetos, câmera %d)", from, n,
          back ? back->objects : -1, back ? back->camera_2d : -1);
    // Ctrl+Shift+Z: the newest step is the whole project
    const GestureStep* fwd = &s_gs_steps[s_gs_count - 1];
    CHECK(fwd->objects == n + 2 && fwd->camera_2d && fwd->stroke && fwd->mode == MODE_PAINT_GPENCIL,
          "%s: Ctrl+Shift+Z reaplica o projeto no Modo Desenho", from);
    me_app_free(app);
}

static void test_gesture_project_2d(void) {
    printf("Criar projeto 2D: um passo de desfazer, Ctrl+Z tira a câmera e o desenho\n");
    test_gesture_project_2d_case(MODE_OBJECT);
    test_gesture_project_2d_case(MODE_EDIT);
}

static void test_gesture_all(void) {
    test_gesture_nesting();
    test_gesture_project_2d();
}
