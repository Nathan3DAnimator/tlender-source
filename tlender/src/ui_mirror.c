// X-axis symmetry in the UI: the X mirror button of the 3D viewport header (armatures in Edit or Pose Mode) with its
// popover, the mirror items of the Armature and Pose menus, and the Mirror Animation dialog.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "armature_mirror.h"
#include "ui.h"

// The Mirror Animation dialog: its settings last for the session.
static struct {
    bool request;
    int action;          // -1: the object's action on the active layer
    MirrorActionOptions opt;
    bool new_action;
    bool init;
} s_ma;

static Armature* mirror_armature(App* app) {
    Armature* a = app_edit_armature(app);
    return a ? a : app_pose_armature(app);
}

static void mirror_popover(App* app) {
    Armature* a = mirror_armature(app);
    if (!a) return;
    bool edit = app->mode == MODE_EDIT;
    igSeparatorText(TR("Simetria"));
    bool* on = edit ? &a->use_mirror_x : &a->pose_mirror_x;
    if (igCheckbox(TR("Espelho X"), on)) undo_push(app, N_("Espelho X"));
    ui_tooltip(edit ? TR("Mover, girar, escalar, extrudar, adicionar, excluir, parentesco e renomear afetam também o osso "
                         "do outro lado (pelo nome: .L / .R)")
                    : TR("Transformar um osso aplica a pose espelhada ao osso do outro lado (I e o autokey gravam os dois)"),
               edit ? KM_ARM_MIRROR_X : KM_POSE_MIRROR_X);
    if (!edit) {
        igBeginDisabled(!a->pose_mirror_x);
        if (igCheckbox(TR("Relativo"), &a->pose_mirror_relative)) undo_push(app, N_("Espelho relativo"));
        ui_tooltip(TR("O osso espelhado recebe só a mudança, a partir da pose que ele já tem"), -1);
        igEndDisabled();
    }
    igSeparator();
    if (edit) {
        if (ui_button(TR("Simetrizar"), ICON_MIRROR_X, -1.0f)) app_symmetrize(app);
        ui_tooltip(TR("Cria ou atualiza o lado oposto dos ossos selecionados"), KM_ARM_SYMMETRIZE);
    } else {
        if (ui_button(TR("Espelhar animação..."), ICON_AN_MIRROR_ANIM, -1.0f)) ui_mirror_anim_request(app, -1);
        ui_tooltip(TR("Troca as curvas dos lados esquerdo e direito da action da camada ativa"), -1);
    }
    if (ui_button(TR("Nomes automáticos Esquerda/Direita"), ICON_NONE, -1.0f)) app_bones_autoname(app);
    ui_tooltip(TR("Acrescenta .L ou .R ao nome dos ossos selecionados pelo lado em que estão"), -1);
    if (ui_button(TR("Inverter nomes"), ICON_NONE, -1.0f)) app_bones_flip_names(app);
    ui_tooltip(TR("Os ossos selecionados trocam .L por .R e vice-versa"), -1);
}

void ui_viewport_mirror_button(App* app, float right, float y, ImGuiWindowFlags flags) {
    Armature* a = mirror_armature(app);
    if (!a) return;
    float sc = app->ui_scale, h = igGetFrameHeight(), fp = igGetStyle()->FramePadding.x;
    float w = 10.0f * sc + h * 1.15f + icon_size() + fp * 2.0f + 4.0f * sc; // padding, icon button, arrow
    igSetNextWindowBgAlpha(0.88f);
    if (ui_overlay_begin("vp_mirror", right - w, y, flags)) {
        bool on = app_mirror_active(app);
        if (ui_icon_button("##mirror_x", ICON_MIRROR_X, on, NULL)) app_mirror_toggle(app);
        ui_tooltip(app->mode == MODE_EDIT ? TR("Espelho X da armature: as edições valem para os dois lados")
                                          : TR("Espelho X da pose: transformar um osso espelha o outro lado"),
                   app->mode == MODE_EDIT ? KM_ARM_MIRROR_X : KM_POSE_MIRROR_X);
        igSameLine(0.0f, 0.0f);
        if (ui_dropdown_button("##mirror_opts", ICON_NONE, "", 0.0f)) igOpenPopup_Str("##mirror_pop", 0);
        ui_tooltip(TR("Opções de simetria"), -1);
        if (igBeginPopup("##mirror_pop", 0)) {
            mirror_popover(app);
            igEndPopup();
        }
    }
    ui_overlay_end();
}

void ui_armature_mirror_menu_items(App* app) {
    Armature* a = app_edit_armature(app);
    if (!a) return;
    igSeparator();
    if (ui_menu_item(ICON_MIRROR_X, TR("Espelho X"), KM_ARM_MIRROR_X, a->use_mirror_x, true)) app_mirror_toggle(app);
    if (ui_menu_item(ICON_NONE, TR("Simetrizar"), KM_ARM_SYMMETRIZE, false, true)) app_symmetrize(app);
    if (ui_menu_item(ICON_TOOL_EXTRUDE, TR("Extrudar espelhado"), KM_BONE_EXTRUDE_FORKED, false, true)) app_extrude_forked(app);
    if (ui_begin_menu(ICON_NONE, TR("Nomes"), true)) {
        if (ui_menu_item(ICON_NONE, TR("Nomes automáticos Esquerda/Direita"), -1, false, true)) app_bones_autoname(app);
        if (ui_menu_item(ICON_NONE, TR("Inverter nomes"), -1, false, true)) app_bones_flip_names(app);
        ui_end_menu();
    }
}

void ui_pose_mirror_menu_items(App* app) {
    Armature* a = app_pose_armature(app);
    if (!a) return;
    igSeparator();
    if (ui_menu_item(ICON_MIRROR_X, TR("Espelho X"), KM_POSE_MIRROR_X, a->pose_mirror_x, true)) app_mirror_toggle(app);
    if (ui_menu_item(ICON_NONE, TR("Espelho relativo"), -1, a->pose_mirror_relative, a->pose_mirror_x)) {
        a->pose_mirror_relative = !a->pose_mirror_relative;
        undo_push(app, N_("Espelho relativo"));
    }
    if (ui_begin_menu(ICON_FILM, TR("Animação"), true)) {
        if (ui_menu_item(ICON_AN_MIRROR_ANIM, TR("Espelhar animação..."), -1, false, true)) ui_mirror_anim_request(app, -1);
        if (ui_menu_item(ICON_ARMATURE, TR("Retarget..."), -1, false, true)) ui_retarget_menu_open(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Nomes"), true)) {
        if (ui_menu_item(ICON_NONE, TR("Nomes automáticos Esquerda/Direita"), -1, false, true)) app_bones_autoname(app);
        if (ui_menu_item(ICON_NONE, TR("Inverter nomes"), -1, false, true)) app_bones_flip_names(app);
        ui_end_menu();
    }
}

void ui_mirror_anim_request(App* app, int action) {
    (void)app;
    s_ma.request = true;
    s_ma.action = action;
}

void ui_mirror_anim_popup(App* app) {
    Scene* s = &app->scene;
    if (!s_ma.init) {
        s_ma.init = true;
        s_ma.new_action = true;
        s_ma.opt.include_root = true;
    }
    if (s_ma.request) {
        s_ma.request = false;
        igOpenPopup_Str("##mirror_anim", 0);
    }
    if (!igBeginPopup("##mirror_anim", 0)) return;
    int obj = app_mirror_anim_object(app);
    int ai = s_ma.action >= 0 ? s_ma.action : (obj >= 0 ? s->objects[obj].layer_action[s->layer_active] : -1);
    const Action* act = scene_action(s, ai);
    igSeparatorText(TR("Espelhar animação"));
    if (!act) {
        igTextDisabled(TR("Nenhuma action na camada ativa para espelhar"));
        igEndPopup();
        return;
    }
    igText(TR("Action: %s"), act->name);
    float start = 0.0f, end = 0.0f;
    action_clip_range(act, &start, &end);
    igTextDisabled(TR("Quadros %.0f a %.0f"), start, end);
    const Armature* arm = obj >= 0 ? anim_object_armature(s, obj) : NULL;
    igSeparatorText(TR("Ossos"));
    if (igRadioButton_Bool(TR("Todos"), !s_ma.opt.selected_only)) s_ma.opt.selected_only = false;
    igBeginDisabled(!arm);
    if (igRadioButton_Bool(TR("Só os selecionados (e seus espelhos)"), s_ma.opt.selected_only)) s_ma.opt.selected_only = true;
    igEndDisabled();
    igCheckbox(TR("Incluir o objeto e a raiz"), &s_ma.opt.include_root);
    ui_tooltip(TR("O movimento do próprio objeto e dos ossos raiz centrais também é espelhado"), -1);
    igSeparatorText(TR("Resultado"));
    char newname[TL_ACTION_NAME_LEN + 16];
    snprintf(newname, sizeof newname, TR("Nova action (%s.%s)"), act->name, TR("espelhado"));
    if (igRadioButton_Bool(newname, s_ma.new_action)) s_ma.new_action = true;
    if (igRadioButton_Bool(TR("Mudar esta action"), !s_ma.new_action)) s_ma.new_action = false;
    igSeparatorText(TR("Tempo"));
    igSetNextItemWidth(110 * app->ui_scale);
    igDragFloat("##mirror_offset", &s_ma.opt.offset, 0.25f, -10000.0f, 10000.0f, TR("Deslocamento %.1f"), 0);
    ui_tooltip(TR("Quadros somados a todas as keys, com volta dentro da faixa da action (um ciclo)"), -1);
    igSameLine(0, 4 * app->ui_scale);
    if (ui_button(TR("Meio ciclo"), ICON_NONE, 0)) s_ma.opt.offset = 0.5f * (end - start);
    ui_tooltip(TR("Meia faixa da action: num ciclo de andar ou correr, o passo esquerdo vira o direito"), -1);
    igSameLine(0, 4 * app->ui_scale);
    if (ui_button("0", ICON_NONE, 0)) s_ma.opt.offset = 0.0f;
    igSeparator();
    if (ui_button(TR("Espelhar"), ICON_MIRROR_X, 0)) {
        app_mirror_animation(app, ai, &s_ma.opt, s_ma.new_action);
        igCloseCurrentPopup();
    }
    igSameLine(0, 6 * app->ui_scale);
    if (ui_button(TR("Cancelar"), ICON_NONE, 0)) igCloseCurrentPopup();
    igEndPopup();
}
