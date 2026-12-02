// "Takes" in the Output tab (plan item I37; app_takes.h, takes.h): the scene's variations (camera, materials, render
// visibility, quality) and what the queue does with them. Drawn by ui_shots.c after the shots.
#include <stdio.h>
#include <string.h>

#include "app_takes.h"
#include "i18n.h"
#include "icons.h"
#include "takes.h"
#include "ui.h"

void ui_takes_panel(App* app) {
    Scene* s = &app->scene;
    igSeparatorText(TR("Takes"));
    float sc = app->ui_scale, bh = igGetFrameHeight();
    TakeList* l = s->takes;
    for (int i = 0; l && i < l->count; i++) {
        Take* t = &l->takes[i];
        igPushID_Int(5000 + i);
        bool en = t->enabled;
        if (igCheckbox("##en", &en)) app_take_set_enabled(app, i, en);
        ui_tooltip(TR("Este take entra na fila de render de todos os takes"), -1);
        igSameLine(0.0f, 4.0f * sc);
        char name[TL_TAKE_NAME_LEN];
        snprintf(name, sizeof name, "%s", t->name);
        igSetNextItemWidth(110.0f * sc);
        if (igInputText("##name", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL)) app_take_rename(app, i, name);
        igSameLine(0.0f, 4.0f * sc);
        igSetNextItemWidth(igGetContentRegionAvail().x - 3.0f * (bh + igGetStyle()->ItemSpacing.x));
        if (igBeginCombo("##cam", t->camera[0] ? t->camera : TR("(a da cena)"), 0)) {
            if (igSelectable_Bool(TR("(a da cena)"), !t->camera[0], 0, V2(0, 0))) app_take_set_camera(app, i, -1);
            for (int o = 0; o < s->object_count; o++) {
                if (s->objects[o].type != OBJ_CAMERA) continue;
                if (igSelectable_Bool(s->objects[o].name, strcmp(t->camera, s->objects[o].name) == 0, 0, V2(0, 0))) app_take_set_camera(app, i, o);
            }
            igEndCombo();
        }
        igSameLine(0.0f, -1.0f);
        if (ui_icon_button_ex("##apply", ICON_CHECK, i == l->applied, NULL, bh, bh, icon_size(), 0, 0)) app_take_apply(app, i);
        ui_tooltip(TR("Aplicar o take à cena: os materiais, a visibilidade e a câmera dele passam a valer (um passo de desfazer)"), -1);
        igSameLine(0.0f, -1.0f);
        if (ui_icon_button_ex("##capture", ICON_UNDO, false, NULL, bh, bh, icon_size(), 0, 0)) app_take_capture(app, i);
        ui_tooltip(TR("Capturar: o take passa a guardar a câmera de agora e, dos objetos selecionados (todos, sem seleção), os materiais e a visibilidade no render"), -1);
        igSameLine(0.0f, -1.0f);
        if (ui_icon_button_ex("##del", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0)) {
            app_take_remove(app, i);
            igPopID();
            break;
        }
        ui_tooltip(TR("Remover o take"), -1);
        int q[2] = { t->samples, t->percent };
        igSetNextItemWidth(150.0f * sc);
        bool changed = igDragInt2("##quality", q, 1.0f, 0, 100000, "%d", 0);
        bool done = igIsItemDeactivatedAfterEdit();
        if (changed || done) app_take_set_quality(app, i, q[0], q[1], done);
        ui_tooltip(TR("Amostras e porcentagem da resolução só deste take (0: as da cena)"), -1);
        igSameLine(0.0f, 6.0f * sc);
        igTextDisabled(TR("%d ajuste(s)"), t->ov_count);
        igPopID();
    }
    if (ui_button(TR("Novo take"), ICON_ADD, 0.0f)) app_take_add(app);
    ui_tooltip(TR("Guarda uma variação da cena: a câmera de agora e, dos objetos selecionados (todos, sem seleção), os materiais e a visibilidade no render. A fila de render "
                  "renderiza cada take na pasta dele (tlender.exe --render cena --takes) e um shot pode escolher o take dele."),
               -1);
}
