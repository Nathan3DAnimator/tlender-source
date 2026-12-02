// UV operators on the edited mesh: the U menu, Ctrl+E seams, the UV Editing workspace.
#include <stdio.h>

#include "app.h"
#include "uv_edit.h"

static const char* const k_op_labels[UVOP_COUNT] = {
    N_("Desembrulhar"),          N_("Desembrulhar automático"), N_("Projeção UV inteligente"),
    N_("Projeção cúbica"),       N_("Projeção cilíndrica"),     N_("Projeção esférica"),
    N_("Projetar da vista"),     N_("Redefinir UVs"),           N_("Seams das ilhas"),
};

const char* app_uv_op_label(int op) { return op >= 0 && op < UVOP_COUNT ? k_op_labels[op] : "?"; }

void app_uv_defaults(App* app) {
    uv_unwrap_defaults(&app->uv_unwrap);
    uv_auto_defaults(&app->uv_auto);
    app->uv_unwrap.selected_only = true;
    app->uv_auto.selected_only = true;
    app->uv_smart_angle = 66.0f;  // Blender's Smart UV Project defaults
    app->uv_smart_margin = 0.0f;
    app->uv_cube_size = 2.0f;
    app->uv_select_mode = UVSEL_VERTEX;
    app->uv_pivot = PIVOT_BOUNDS; // the UV Editor's default pivot in Blender
    app->uv_background = 1; // the image of the active material, as Blender shows the active Image Texture
    app->uv_tile_grid[0] = app->uv_tile_grid[1] = 1; // Blender's tile_grid_shape
    app->uv_pack_to = 0;                            // and Pack to: Closest UDIM
}

void app_uv_op(App* app, int op) {
    EDIT_EACH_RETURN(app, true, app_uv_op(app, op));
    Mesh* m = app_edit_mesh(app);
    Object* o = app_mode_object(app);
    if (!m || !o) {
        app_set_status(app, TR("Entre no Modo Edição de uma malha"));
        return;
    }
    if (op != UVOP_SEAMS_FROM_ISLANDS && mesh_selected_face_count(m) == 0) {
        app_set_status(app, TR("Selecione as faces a desembrulhar"));
        return;
    }
    // A mesh without a UV map gets one first (Blender's unwrap operators add "UVMap")
    if (op != UVOP_SEAMS_FROM_ISLANDS && m->no_uv) mesh_uv_map_add(m, NULL);
    UvResult r = { 0 };
    bool ok = true, report = false;
    uint32_t seams = 0;
    switch (op) {
    case UVOP_UNWRAP:
        ok = report = uv_unwrap(m, &app->uv_unwrap, &r);
        break;
    case UVOP_AUTO:
        ok = report = uv_auto_unwrap(m, &app->uv_auto, &r);
        break;
    case UVOP_SMART:
        ok = report = uv_smart_project(m, app->uv_smart_angle, app->uv_smart_margin, true, &r);
        break;
    case UVOP_CUBE: uv_project_cube(m, app->uv_cube_size, true); break;
    case UVOP_CYLINDER: uv_project_cylinder(m, true); break;
    case UVOP_SPHERE: uv_project_sphere(m, true); break;
    case UVOP_VIEW: {
        const View3D* v = &app->view;
        uv_project_view(m, mat4_mul(v->viewproj, object_matrix(o)), v->w / (v->h > 1.0f ? v->h : 1.0f), true, true);
        break;
    }
    case UVOP_RESET: uv_reset(m, true); break;
    case UVOP_SEAMS_FROM_ISLANDS: seams = uv_seams_from_islands(m, mesh_selected_face_count(m) > 0); break;
    default: return;
    }
    if (!ok) {
        app_set_status(app, TR("Não foi possível desembrulhar (memória insuficiente?)"));
        return;
    }
    undo_push(app, app_uv_op_label(op));
    if (op == UVOP_SEAMS_FROM_ISLANDS) app_set_status(app, TR("%u seam(s) marcada(s)"), seams);
    else if (report && op == UVOP_AUTO)
        app_set_status(app, TR("%s: %d ilha(s), %u seam(s), distorção %.3f, %.2f s"), TR(app_uv_op_label(op)), r.islands,
                       r.seams, r.distortion, r.seconds);
    else if (report)
        app_set_status(app, TR("%s: %d ilha(s), distorção %.3f, %.2f s"), TR(app_uv_op_label(op)), r.islands, r.distortion,
                       r.seconds);
    else app_set_status(app, "%s", TR(app_uv_op_label(op)));
}

void app_mark_seams(App* app, bool seam) {
    EDIT_EACH_RETURN(app, true, app_mark_seams(app, seam));
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    uint32_t n = mesh_mark_seams(m, seam);
    if (!n) {
        app_set_status(app, TR("Selecione arestas"));
        return;
    }
    undo_push(app, seam ? N_("Marcar seam") : N_("Limpar seam"));
    app_set_status(app, seam ? TR("%u seam(s) marcada(s)") : TR("%u seam(s) removida(s)"), n);
}
