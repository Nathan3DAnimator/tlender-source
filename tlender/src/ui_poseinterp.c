// "Corretivas por pose" in a mesh's Data tab (plan item I22; app_poseinterp.h, pose_interp.h): the corrective made in
// the pose (a copy to sculpt, then Apply) and the object's Pose Interpolators with their driver bones and poses.
// Drawn by ui.c after the shape keys.
#include <stdio.h>
#include <string.h>

#include "app_poseinterp.h"
#include "i18n.h"
#include "icons.h"
#include "pose_interp.h"
#include "ui.h"

void ui_poseinterp_panel(App* app, int object) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return;
    igSeparatorText(TR("Corretivas por pose"));
    float sc = app->ui_scale, bh = igGetFrameHeight();
    bool object_mode = app->mode == MODE_OBJECT;
    igBeginDisabled(!object_mode);
    if (ui_button(TR("Cópia para esculpir na pose"), ICON_NONE, 0.0f)) app_corrective_sculpt_copy(app);
    ui_tooltip(TR("Com o personagem na pose, cria uma cópia da malha como ela está agora (pose, shape keys e modificadores aplicados) para esculpir como a pose deve ficar"),
               -1);
    if (ui_button(TR("Aplicar como corretiva"), ICON_NONE, 0.0f)) app_corrective_apply(app);
    ui_tooltip(TR("Com a malha esculpida selecionada e o personagem ativo, na mesma pose: a diferença vira uma shape key que dá a forma esculpida nessa pose; se o "
                  "personagem tem um interpolador de pose com ossos, a pose entra nele para a chave nova"),
               -1);
    igEndDisabled();
    int own[16];
    int n = pose_interps_of(s, object, own, 16);
    if (n > 16) n = 16;
    for (int i = 0; i < n; i++) {
        int idx = own[i];
        PoseInterp* pi = &s->rig.interps[idx];
        igPushID_Int(idx);
        bool en = pi->enabled;
        if (igCheckbox("##pien", &en)) {
            app_pin_set_enabled(app, idx, en);
            igPopID();
            break;
        }
        ui_tooltip(TR("Ligar ou desligar o interpolador: desligado, os valores das chaves ficam como estão"), -1);
        igSameLine(0.0f, -1.0f);
        igTextUnformatted(pi->name, NULL);
        igSameLine(igGetContentRegionAvail().x - bh + igGetCursorPosX(), -1.0f);
        if (ui_icon_button_ex("##pidel", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0)) {
            app_pin_remove(app, idx);
            igPopID();
            break;
        }
        ui_tooltip(TR("Remover o interpolador de pose"), -1);
        float r = pi->radius;
        bool changed = ui_prop_slider_float(TR("Raio"), &r, 0.05f, 3.14f, "%.2f rad");
        bool done = igIsItemDeactivatedAfterEdit();
        if (changed || done) app_pin_set_radius(app, idx, r, done);
        ui_tooltip(TR("Até onde, em volta de uma pose, a corretiva dela fica ligada: menor liga só bem perto da pose, maior mistura mais cedo"), -1);
        // driver bones
        igTextDisabled("%s", TR("Ossos que definem a pose"));
        bool gone = false;
        for (int k = 0; k < pi->bone_count && !gone; k++) {
            igPushID_Int(100 + k);
            igBulletText("%s", pi->bones[k]);
            igSameLine(igGetContentRegionAvail().x - bh + igGetCursorPosX(), -1.0f);
            if (ui_icon_button_ex("##pibdel", ICON_CLOSE, false, NULL, bh, bh, icon_size(), 0, 0)) app_pin_remove_bone(app, idx, k), gone = true;
            igPopID();
        }
        if (gone) {
            igPopID();
            break;
        }
        if (ui_button(TR("Adicionar o osso ativo"), ICON_ADD, 0.0f)) {
            app_pin_add_bone(app, idx);
            igPopID();
            break;
        }
        ui_tooltip(TR("O osso ativo da armature que deforma a malha passa a definir a pose (a rotação dele)"), -1);
        // poses
        igTextDisabled("%s", TR("Poses"));
        for (int p = 0; p < pi->pose_count && !gone; p++) {
            const PoseInterpPose* ps = &pi->poses[p];
            igPushID_Int(1000 + p);
            char label[160];
            if (ps->key[0]) snprintf(label, sizeof label, "%s  ->  %s", ps->name, ps->key);
            else snprintf(label, sizeof label, "%s  (%s)", ps->name, TR("neutra"));
            igBulletText("%s", label);
            igSameLine(0.0f, 8.0f * sc);
            igTextDisabled("%.2f", ps->weight);
            igSameLine(igGetContentRegionAvail().x - 2.0f * bh - igGetStyle()->ItemSpacing.x + igGetCursorPosX(), -1.0f);
            if (ui_icon_button_ex("##pipup", ICON_UNDO, false, NULL, bh, bh, icon_size(), 0, 0)) app_pin_update_pose(app, idx, p), gone = true;
            ui_tooltip(TR("A pose passa a ser a dos ossos como estão agora"), -1);
            igSameLine(0.0f, -1.0f);
            if (!gone && ui_icon_button_ex("##pipdel", ICON_CLOSE, false, NULL, bh, bh, icon_size(), 0, 0)) app_pin_remove_pose(app, idx, p), gone = true;
            igPopID();
        }
        if (gone) {
            igPopID();
            break;
        }
        if (ui_button(TR("Pose neutra"), ICON_ADD, 0.0f)) {
            app_pin_add_pose(app, idx, true);
            igPopID();
            break;
        }
        ui_tooltip(TR("Guarda a pose de agora sem chave: nela todas as corretivas ficam desligadas (use a pose de repouso)"), -1);
        igSameLine(0.0f, -1.0f);
        if (ui_button(TR("Pose da chave ativa"), ICON_ADD, 0.0f)) {
            app_pin_add_pose(app, idx, false);
            igPopID();
            break;
        }
        ui_tooltip(TR("Guarda a pose de agora para a shape key ativa: a chave vale 1 nesta pose e 0 nas outras poses da lista"), -1);
        igPopID();
    }
    if (ui_button(TR("Novo interpolador de pose"), ICON_ADD, 0.0f)) app_pin_add(app);
    ui_tooltip(TR("Liga shape keys a poses: cada pose guardada liga a chave dela só perto daquela pose, com passagem suave (RBF)"), -1);
}
