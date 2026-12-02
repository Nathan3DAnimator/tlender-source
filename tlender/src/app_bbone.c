// Ctrl+Alt+S in Pose Mode and in the Edit Mode of an armature (Blender's Scale B-Bone): the display size (bbone_x,
// bbone_z) of the selected bones scales by the mouse's distance to their center on screen, like S.
#include <math.h>
#include <stdlib.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>
#include "app.h"
#include "i18n.h"

static Armature* bbone_size_armature(App* app, Object** out) {
    Armature* a = app_pose_armature(app);
    if (!a) a = app_edit_armature(app);
    *out = a ? app_mode_object(app) : NULL;
    return a;
}

void app_bbone_size_begin(App* app) {
    Object* o;
    Armature* a = bbone_size_armature(app, &o);
    if (!a || app->bbone_size_modal || app->view.modal != MODAL_NONE) return;
    bool edit = app_edit_armature(app) == a;
    mat4 obj = object_matrix(o);
    vec3 c = v3(0, 0, 0);
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bone = &a->bones[b];
        if (!bone->select || !armature_bone_visible(a, b)) continue;
        vec3 h = edit ? bone->head : bone_pose_head(bone), t = edit ? bone->tail : bone_pose_tail(bone);
        c = v3_add(c, mat4_mul_point(obj, v3_scale(v3_add(h, t), 0.5f)));
        n++;
    }
    if (!n) {
        app_set_status(app, TR("Nenhum osso selecionado."));
        return;
    }
    float* start = malloc(sizeof *start * 2 * (size_t)a->bone_count);
    if (!start) return;
    for (int b = 0; b < a->bone_count; b++) {
        start[b * 2] = a->bones[b].bbone_x;
        start[b * 2 + 1] = a->bones[b].bbone_z;
    }
    float sx = 0, sy = 0;
    view3d_project(&app->view, v3_scale(c, 1.0f / (float)n), &sx, &sy);
    ImGuiIO* io = igGetIO_Nil();
    float dx = io->MousePos.x - sx, dy = io->MousePos.y - sy;
    app->bbone_size_cx = sx;
    app->bbone_size_cy = sy;
    app->bbone_size_d0 = fmaxf(sqrtf(dx * dx + dy * dy), 10.0f * app->ui_scale);
    app->bbone_size_start = start;
    app->bbone_size_modal = true;
}

bool app_bbone_size_update(App* app, float mx, float my, int end) {
    if (!app->bbone_size_modal) return false;
    Object* o;
    Armature* a = bbone_size_armature(app, &o);
    float* start = app->bbone_size_start;
    if (!a || !start) {
        app->bbone_size_modal = false;
        free(app->bbone_size_start);
        app->bbone_size_start = NULL;
        return false;
    }
    float dx = mx - app->bbone_size_cx, dy = my - app->bbone_size_cy;
    float f = end < 0 ? 1.0f : sqrtf(dx * dx + dy * dy) / app->bbone_size_d0;
    if (igGetIO_Nil()->KeyCtrl) f = roundf(f * 10.0f) / 10.0f; // snapping, like S
    for (int b = 0; b < a->bone_count; b++) {
        if (!a->bones[b].select || !armature_bone_visible(a, b)) continue;
        a->bones[b].bbone_x = start[b * 2] * f;
        a->bones[b].bbone_z = start[b * 2 + 1] * f;
    }
    if (end == 0) {
        app_set_status(app, TR("Tamanho do B-Bone: %.3f"), f);
        return true;
    }
    app->bbone_size_modal = false;
    free(app->bbone_size_start);
    app->bbone_size_start = NULL;
    if (end > 0) undo_push(app, N_("Tamanho do B-Bone"));
    return false;
}
