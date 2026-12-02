// The facial rigging tools in the app (app_face.h).
#include "app_face.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "armature_mirror.h"
#include "autorig.h"
#include "i18n.h"
#include "rig.h"
#include "scene.h"
#include "ui.h"

static FaceMarkState g_marks = { .meta = -1, .mesh = -1 };

static const int k_order[FL_COUNT] = { FL_CHIN,       FL_JAW_HINGE, FL_LIP_TOP,    FL_LIP_BOTTOM, FL_MOUTH_CORNER,
                                       FL_NOSE_TIP,   FL_NOSE_BRIDGE, FL_EYE_INNER, FL_EYE_OUTER,  FL_EYE_CENTER,
                                       FL_BROW_INNER, FL_BROW_OUTER, FL_CHEEK };

int face_mark_order(int step) { return step >= 0 && step < FL_COUNT ? k_order[step] : -1; }
const FaceMarkState* app_face_marks(void) { return &g_marks; }

static Armature* arm_of(App* app, int obj) {
    Scene* s = &app->scene;
    return obj >= 0 && obj < s->object_count && s->objects[obj].type == OBJ_ARMATURE ? object_armature(s, &s->objects[obj]) : NULL;
}

int app_face_meta(App* app) {
    Scene* s = &app->scene;
    int obj = app->mode != MODE_OBJECT && app->edit_object >= 0 ? app->edit_object : s->active;
    Armature* a = arm_of(app, obj);
    if (!a) return -1;
    if (!a->autorig_rig) return obj;
    int meta = app_autorig_meta_object(app);
    return meta;
}

int app_face_rig(App* app) {
    Scene* s = &app->scene;
    int obj = app->mode != MODE_OBJECT && app->edit_object >= 0 ? app->edit_object : s->active;
    Armature* a = arm_of(app, obj);
    if (!a) return -1;
    if (a->autorig_rig) return obj;
    for (int i = 0; a->autorig_target[0] && i < s->object_count; i++)
        if (s->objects[i].type == OBJ_ARMATURE && strcmp(s->objects[i].name, a->autorig_target) == 0) return i;
    return -1;
}

int app_face_board_rig(App* app) {
    int rig = app_face_rig(app);
    if (rig >= 0) return rig;
    Scene* s = &app->scene;
    int obj = app->mode != MODE_OBJECT && app->edit_object >= 0 ? app->edit_object : s->active;
    return arm_of(app, obj) ? obj : -1;
}

void app_face_board_add_selected(App* app) {
    int rig = app_face_board_rig(app);
    Armature* a = arm_of(app, rig);
    if (!a) return;
    int n = face_board_add_selected(a);
    if (!n) {
        app_set_status(app, TR("Selecione os ossos de controle do rosto no Modo Pose"));
        return;
    }
    undo_push(app, N_("Adicionar aos controles faciais"));
    app_set_status(app, TR("%d controle(s) no quadro do rosto"), n);
}

void app_face_board_detect(App* app) {
    int rig = app_face_board_rig(app);
    Armature* a = arm_of(app, rig);
    if (!a) return;
    int n = face_board_detect(a);
    if (!n) {
        app_set_status(app, TR("Nenhum controle novo sob a cabeça (um osso com \"head\" no nome)"));
        return;
    }
    undo_push(app, N_("Detectar controles faciais"));
    app_set_status(app, TR("%d controle(s) no quadro do rosto"), n);
}

void app_face_board_remove(App* app) {
    Armature* a = arm_of(app, app_face_board_rig(app));
    if (a && face_board_remove_selected(a)) undo_push(app, N_("Remover dos controles faciais"));
}

int app_face_mesh(App* app, int rig) {
    Scene* s = &app->scene;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && s->objects[i].type == OBJ_MESH) return i;
    for (int i = 0; rig >= 0 && i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH && s->objects[i].deform_modifier && s->objects[i].deform_armature == rig) return i;
    return -1;
}

void app_face_add_guides(App* app) {
    int meta = app_face_meta(app);
    Armature* a = arm_of(app, meta);
    if (!a) {
        app_set_status(app, "%s", TR("Selecione o meta-rig (Adicionar > Armature > Humano...)"));
        return;
    }
    int n = metarig_add_face(a);
    if (!n) {
        app_set_status(app, "%s", TR("O meta-rig já tem as guias do rosto"));
        return;
    }
    scene_update_world(&app->scene);
    undo_push(app, N_("Guias do rosto"));
    app_set_status(app, TR("Guias do rosto: %d ossos (ajuste-os ou coloque pelos marcadores)"), n);
}

void app_face_mirror_guides(App* app) {
    Armature* a = arm_of(app, app_face_meta(app));
    if (!a) return;
    for (int b = 0; b < a->bone_count; b++) {
        size_t l = strlen(a->bones[b].name);
        a->bones[b].select = l > 2 && strcmp(a->bones[b].name + l - 2, ".L") == 0;
        a->bones[b].select_head = a->bones[b].select_tail = false;
    }
    armature_symmetrize(a, -1);
    for (int b = 0; b < a->bone_count; b++) a->bones[b].select = false;
    a->revision++;
    armature_update(a);
    undo_push(app, N_("Espelhar as guias"));
    app_set_status(app, "%s", TR("Guias: o lado direito é o espelho do esquerdo"));
}

void app_face_marks_begin(App* app) {
    int meta = app_face_meta(app);
    Armature* a = arm_of(app, meta);
    vec3 tmp[FL_COUNT];
    if (!a || !face_landmarks_from_guides(a, tmp)) {
        app_set_status(app, "%s", TR("O meta-rig precisa das guias do rosto (Rosto > Adicionar guias do rosto)"));
        return;
    }
    memset(&g_marks, 0, sizeof g_marks);
    g_marks.active = true;
    g_marks.meta = meta;
    g_marks.mesh = -1;
    app_set_status(app, TR("Marcadores do rosto: clique em %s (Backspace volta, Esc cancela)"),
                   TR(face_landmark_name(face_mark_order(0))));
}

void app_face_marks_cancel(App* app) {
    if (!g_marks.active) return;
    g_marks.active = false;
    app_set_status(app, "%s", TR("Marcadores do rosto cancelados"));
}

static void marks_apply(App* app) {
    Scene* s = &app->scene;
    Armature* a = arm_of(app, g_marks.meta);
    g_marks.active = false;
    if (!a) return;
    int moved = face_fit_guides(a, g_marks.pts);
    int snapped = 0;
    if (g_marks.mesh >= 0 && g_marks.mesh < s->object_count) {
        const Object* mo = &s->objects[g_marks.mesh];
        float u = 0.0f; // the snap distance: a share of the eye's width
        u = v3_len(v3_sub(g_marks.pts[FL_EYE_OUTER], g_marks.pts[FL_EYE_INNER]));
        snapped = face_snap_guides(a, object_matrix(&s->objects[g_marks.meta]), &s->meshes[mo->mesh], object_matrix(mo),
                                   fmaxf(u * 0.6f, 1e-3f));
    }
    scene_update_world(s);
    undo_push(app, N_("Guias do rosto pelos marcadores"));
    app_set_status(app, TR("Guias do rosto colocadas: %d ossos, %d pontos na superfície"), moved, snapped);
}

bool app_face_input(App* app, float mx, float my, bool hover) {
    if (!g_marks.active) return false;
    Scene* s = &app->scene;
    if (g_marks.meta < 0 || g_marks.meta >= s->object_count || app->view.modal != MODAL_NONE) {
        g_marks.active = false;
        return false;
    }
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
        app_face_marks_cancel(app);
        return true;
    }
    if (igIsKeyPressed_Bool(ImGuiKey_Backspace, false)) {
        if (g_marks.step > 0) g_marks.have[face_mark_order(--g_marks.step)] = false;
        app_set_status(app, TR("Clique em %s"), TR(face_landmark_name(face_mark_order(g_marks.step))));
        return true;
    }
    ImGuiIO* io = igGetIO_Nil();
    bool nav = io->KeyAlt && app->prefs.emulate_3button;
    if (!hover || nav || !igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) return false;
    vec3 ro, rd;
    view3d_ray(&app->view, mx, my, &ro, &rd);
    float best = FLT_MAX;
    int hit_obj = -1;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible || o->type != OBJ_MESH) continue;
        uint32_t face;
        float d = object_ray_hit(s, o, ro, rd, &face);
        if (d >= 0 && d < best) {
            best = d;
            hit_obj = i;
        }
    }
    if (hit_obj < 0) {
        app_set_status(app, "%s", TR("Clique na malha do rosto"));
        return true;
    }
    vec3 hit = v3_add(ro, v3_scale(rd, best));
    mat4 inv;
    if (!mat4_inverse(object_matrix(&s->objects[g_marks.meta]), &inv)) inv = mat4_identity();
    int lm = face_mark_order(g_marks.step);
    vec3 p = mat4_mul_point(inv, hit);
    if (lm == FL_EYE_CENTER && g_marks.have[FL_EYE_INNER] && g_marks.have[FL_EYE_OUTER])
        p = face_eye_center_from_surface(p, mat4_mul_dir(inv, rd), g_marks.pts[FL_EYE_INNER], g_marks.pts[FL_EYE_OUTER]);
    if (lm == FL_JAW_HINGE) p.x = 0.0f; // the jaw's pivot on the middle line, at the depth of the click
    if (face_landmark_center(lm)) p.x = 0.0f;
    g_marks.pts[lm] = p;
    g_marks.hit_world[lm] = hit;
    g_marks.have[lm] = true;
    if (g_marks.mesh < 0) g_marks.mesh = hit_obj;
    g_marks.step++;
    if (g_marks.step >= FL_COUNT) {
        marks_apply(app);
        return true;
    }
    app_set_status(app, TR("Clique em %s (%d de %d)"), TR(face_landmark_name(face_mark_order(g_marks.step))), g_marks.step + 1,
                   FL_COUNT);
    return true;
}

void app_face_bake_arkit(App* app, bool drivers) {
    int rig = app_face_rig(app);
    int mesh = app_face_mesh(app, rig);
    FaceBakeReport rep;
    int n = face_bake_arkit(&app->scene, mesh, rig, drivers, &rep);
    if (!n) {
        app_set_status(app, "%s", rep.error);
        return;
    }
    undo_push(app, N_("Shape keys ARKit"));
    app_set_status(app, TR("%d shape keys ARKit na malha (%d sem controles no rig, %d drivers)"), rep.keys, rep.skipped, rep.drivers);
}

void app_face_corrective(App* app, const char* bone, int axis, float angle) {
    int rig = app_face_rig(app);
    if (rig < 0) rig = app->mode == MODE_POSE ? app->edit_object : -1;
    int mesh = app_face_mesh(app, rig);
    int k = face_corrective_add(&app->scene, mesh, rig, bone, axis, angle);
    if (k < 0) {
        app_set_status(app, "%s", TR("Selecione a malha e o osso (a corretiva é dirigida pela rotação dele)"));
        return;
    }
    undo_push(app, N_("Shape key corretiva"));
    app_set_status(app, TR("Corretiva \"%s\": edite-a no Modo Edição (Dados > Shape keys)"),
                   app->scene.meshes[app->scene.objects[mesh].mesh].sk->keys[k].name);
}

void app_face_weights(App* app) {
    Scene* s = &app->scene;
    int rig = app_face_rig(app);
    int mesh = app_face_mesh(app, rig);
    Armature* a = arm_of(app, rig);
    if (!a || mesh < 0) {
        app_set_status(app, "%s", TR("Selecione a malha do rosto e o rig gerado"));
        return;
    }
    mat4 inv;
    if (!mat4_inverse(object_matrix(&s->objects[mesh]), &inv)) inv = mat4_identity();
    mat4 rel = mat4_mul(inv, object_matrix(&s->objects[rig]));
    FaceWeightReport rep;
    int n = face_weights(a, rel, &s->meshes[s->objects[mesh].mesh], &rep);
    if (!n) {
        app_set_status(app, "%s", TR("O rig não tem ossos DEF do rosto"));
        return;
    }
    Object* mo = &s->objects[mesh];
    if (!mo->deform_modifier) { // bound to the rig, as Ctrl+P with weights would
        mo->deform_modifier = true;
        mo->deform_armature = rig;
    }
    undo_push(app, N_("Pesos do rosto"));
    app_set_status(app, TR("Pesos do rosto: %d ossos em %u vértices (%u separados nos lábios, %u nas pálpebras)"), rep.bones,
                   rep.verts, rep.split_lips, rep.split_lids);
}

void app_face_mirror_weights(App* app) {
    Scene* s = &app->scene;
    int mesh = app_face_mesh(app, app_face_rig(app));
    if (mesh < 0 && s->active >= 0 && s->objects[s->active].type == OBJ_MESH) mesh = s->active;
    if (mesh < 0) {
        app_set_status(app, "%s", TR("Selecione a malha"));
        return;
    }
    uint32_t n = mesh_vgroups_mirror(&s->meshes[s->objects[mesh].mesh], true, 1e-4f);
    undo_push(app, N_("Espelhar grupos de vértices"));
    app_set_status(app, TR("Grupos de vértices espelhados (esquerda -> direita): %u vértices"), n);
}
