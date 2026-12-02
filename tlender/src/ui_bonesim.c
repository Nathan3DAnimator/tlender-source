// The Bone Simulation tab of the Properties editor (next to Bone and Bone Constraints): what the active bone simulates
// (none, a jiggle, a dynamic chain, a hanging accessory, only a collider) with its presets and settings, its muscle and
// fat, copying it to other bones and to the X mirror, and the armature's layers: Animated (the keys) under the
// simulation, the influence between them (keyable), Show Animated, Bake to Keys and Undo Bake, and the solver.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "app.h"
#include "rigphys.h"
#include "tasks.h"
#include "ui.h"
#include "ui_rigphys.h"

static BoneSimClip s_clip;                  // Copy / Paste
static int s_copy_what = BONESIM_COPY_ALL;  // what Copy, Paste and Copy to Selected take
static bool s_copy_mirrors = true;          // Copy to Selected also onto the X mirrors

// 0: no curve, 1: animated, 2: a key on this frame (the field's color, as in Blender)
static int key_state(const Scene* s, int obj, const char* bone, const char* prop) {
    const Action* act = scene_action_c(s, s->objects[obj].layer_action[s->layer_active]);
    const FCurve* cu = act ? action_find_curve_c(act, bone, CH_PROP, prop) : NULL;
    if (!cu || cu->count == 0) return 0;
    return fcurve_find_key(cu, (float)s->frame_current) >= 0 ? 2 : 1;
}

// A keyable 0..1 slider: I over it (or the key button) keys it, auto keying keys the edits.
static void keyable_slider(App* app, int obj, const char* bone, const char* prop, float* v, const char* label, const char* tip,
                           const char* undo) {
    Scene* s = &app->scene;
    int ks = key_state(s, obj, bone, prop), colors = 0;
    if (ks == 2) igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.62f, 0.55f, 0.17f, 1.0f)), colors = 1;
    else if (ks == 1) igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.27f, 0.46f, 0.22f, 1.0f)), colors = 1;
    float sc = app->ui_scale;
    ui_panel_push_pad(26 * sc);
    ui_prop_slider_float(label, v, 0, 1, "%.3f");
    ui_panel_pop_pad(26 * sc);
    bool hovered = igIsItemHovered(0);
    if (tip) igSetItemTooltip("%s", tip);
    if (colors) igPopStyleColor(colors);
    if (ui_prop_edited()) {
        if (app->autokey) anim_key_prop(s, obj, bone, prop, *v, (float)s->frame_current, s->layer_active);
        undo_push(app, undo);
    }
    igSameLine(0, 4 * sc);
    igPushID_Str(prop);
    bool key = ui_icon_button("##key", ks == 2 ? ICON_KEYFRAME_FILLED : ICON_KEYFRAME, false, TR("Inserir keyframe (I)"));
    igPopID();
    if (key || (hovered && igIsKeyPressed_Bool(ImGuiKey_I, false))) {
        int r = anim_key_prop(s, obj, bone, prop, *v, (float)s->frame_current, s->layer_active);
        if (r > 0) undo_push(app, N_("Inserir keyframe"));
        else app_set_status(app, "%s", TR("A camada ativa está travada"));
    }
}

static int armature_object(App* app) {
    Scene* s = &app->scene;
    return s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_ARMATURE ? s->active : -1;
}

// --- The bone ---------------------------------------------------------------------------------------------------------------

static void type_and_preset(App* app, int obj, Armature* a, int bone) {
    Scene* s = &app->scene;
    Bone* b = &a->bones[bone];
    const char* U = N_("Simulação do osso");
    int kind = bonesim_kind(b);
    ui_prop_label(TR("Simula"));
    igSetNextItemWidth(-1);
    if (igBeginCombo("##bsimkind", TR(bonesim_kind_name(kind)), 0)) {
        for (int k = 0; k < BSK_COUNT; k++)
            if (igSelectable_Bool(TR(bonesim_kind_name(k)), k == kind, 0, V2(0, 0)) && k != kind) {
                bonesim_set_kind(b, k);
                if (k != BSK_NONE && k != BSK_COLLIDER) a->dyn.enabled = true;
                undo_push(app, U);
            }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Cada osso escolhe o que simula; ossos diferentes do mesmo rig simulam coisas diferentes ao mesmo tempo"));
    kind = bonesim_kind(b);
    int presets[16], np = bonesim_kind_presets(kind, presets, 16);
    if (np > 0) {
        ui_prop_label(TR("Predefinição"));
        igSetNextItemWidth(-1);
        if (igBeginCombo("##bsimpreset", TR("Escolher..."), 0)) {
            for (int i = 0; i < np; i++)
                if (igSelectable_Bool(TR(bone_dynamics_preset_name(presets[i])), false, 0, V2(0, 0))) {
                    bone_dynamics_preset(&b->dyn, presets[i], b->length);
                    b->dyn.enabled = true;
                    undo_push(app, U);
                }
            igEndCombo();
        }
        igSetItemTooltip("%s", TR("Só neste osso; Copiar para os selecionados leva aos outros"));
        keyable_slider(app, obj, b->name, BONESIM_INFLUENCE_PROP, &b->dyn.influence, TR("Influência"),
                       TR("0: a pose animada; 1: a simulada (animável)"), U);
    }
    if (kind != BSK_NONE && kind != BSK_COLLIDER && !a->dyn.enabled)
        igTextColored(V4(1.0f, 0.75f, 0.3f, 1.0f), "%s", TR("A simulação da armature está desligada (Camadas)"));
    (void)s;
}

static void copy_panel(App* app, Armature* a, int bone) {
    if (!ui_panel_begin("bonesim_copy", TR("Copiar a física"), false, NULL)) {
        ui_panel_end();
        return;
    }
    const char* U = N_("Colar a física do osso");
    static const char* what_names[3] = { N_("Tudo"), N_("Só a simulação"), N_("Só músculo e gordura") };
    const char* what_items[3] = { TR(what_names[0]), TR(what_names[1]), TR(what_names[2]) };
    int wi = s_copy_what == BONESIM_COPY_DYN ? 1 : (s_copy_what == BONESIM_COPY_TISSUE ? 2 : 0);
    if (ui_prop_combo(TR("Copiar"), &wi, what_items, 3))
        s_copy_what = wi == 1 ? BONESIM_COPY_DYN : (wi == 2 ? BONESIM_COPY_TISSUE : BONESIM_COPY_ALL);
    float sc = app->ui_scale, w3 = (igGetContentRegionAvail().x - 8 * sc) / 3.0f;
    Bone* b = &a->bones[bone];
    if (ui_button(TR("Copiar"), ICON_DUPLICATE, w3)) {
        bonesim_copy(b, s_copy_what, &s_clip);
        app_set_status(app, TR("Física de '%s' copiada"), b->name);
    }
    igSetItemTooltip("%s", TR("Guarda os ajustes deste osso para colar em outros"));
    igSameLine(0, 4 * sc);
    igBeginDisabled(!s_clip.valid);
    if (ui_button(TR("Colar"), ICON_NONE, w3)) {
        bonesim_paste(b, &s_clip, false);
        undo_push(app, U);
    }
    if (s_clip.valid) igSetItemTooltip(TR("Os ajustes de '%s'"), s_clip.from);
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Colar espelhado"), ICON_MIRROR_X, w3)) {
        bonesim_paste(b, &s_clip, true);
        undo_push(app, U);
    }
    igSetItemTooltip("%s", TR("O lado do músculo trocado em X (de .L para .R)"));
    igEndDisabled();
    if (ui_button(TR("Copiar para os selecionados"), ICON_NONE, igGetContentRegionAvail().x)) {
        int n = bonesim_copy_to_selected(a, bone, s_copy_what, s_copy_mirrors);
        app_set_status(app, TR("Física copiada para %d ossos"), n);
        if (n) undo_push(app, N_("Copiar para os selecionados"));
    }
    igSetItemTooltip("%s", TR("Os ajustes deste osso (o ativo) nos outros ossos selecionados, como o Copy to Selected do Blender"));
    ui_prop_check(TR("Também nos espelhos X"), &s_copy_mirrors);
    igSetItemTooltip("%s", TR("O par espelhado de cada osso (Mão.L e Mão.R) recebe os ajustes espelhados"));
    int m = armature_mirror_bone(a, bone);
    igBeginDisabled(m < 0 || m == bone);
    char label[160];
    snprintf(label, sizeof label, "%s%s%s", TR("Para o lado espelhado"), m >= 0 && m != bone ? ": " : "",
             m >= 0 && m != bone ? a->bones[m].name : "");
    if (ui_button(label, ICON_MIRROR_X, igGetContentRegionAvail().x) && bonesim_copy_to_mirror(a, bone, s_copy_what)) undo_push(app, U);
    igEndDisabled();
    ui_panel_end();
}

// --- The armature's layers -----------------------------------------------------------------------------------------------

typedef struct BakeKeysJob {
    int object;
    int to; // BONESIM_BAKE_*: the Timeline's action (the default) or a new layer
} BakeKeysJob;
static BakeKeysJob s_bake = { -1, BONESIM_BAKE_ACTION };

static void bake_keys_job(App* app, void* user) {
    (void)user;
    char err[256] = "";
    int n = bonesim_bake_keys_to(&app->scene, s_bake.object, s_bake.to, task_busy_id(), err, sizeof err);
    if (n > 0) {
        if (s_bake.to == BONESIM_BAKE_ACTION) app_set_status(app, TR("Bake para keys: %d quadros na ação da timeline"), n);
        else app_set_status(app, TR("Bake para keys: %d quadros na camada '%s'"), n,
                            object_armature(&app->scene, &app->scene.objects[s_bake.object])->dyn.bake_layer);
        undo_push(app, N_("Bake para keys"));
    } else {
        app_set_status(app, "%s: %s", TR("Bake para keys"), err[0] ? err : TR("falhou"));
    }
}

static void layer_row(App* app, IconId icon, const char* name, const char* state, bool* eye, const char* eye_tip, const char* undo) {
    float sc = app->ui_scale;
    ui_icon(icon, g_theme.icon_data);
    igSameLine(0, 6 * sc);
    igText("%s", name);
    igSameLine(0, 8 * sc);
    igTextDisabled("%s", state);
    if (eye) {
        igSameLine(0, 0);
        float room = igGetContentRegionAvail().x - 22 * sc;
        if (room > 0) igSetCursorPosX(igGetCursorPosX() + room);
        igPushID_Str(name);
        bool v = *eye;
        if (ui_icon_button("##eye", v ? ICON_EYE_OPEN : ICON_EYE_CLOSED, false, eye_tip)) {
            *eye = !v;
            undo_push(app, undo);
        }
        igPopID();
    }
}

static void layers_panel(App* app, int obj, Armature* a) {
    Scene* s = &app->scene;
    if (!ui_panel_begin("bonesim_layers", TR("Camadas"), true, NULL)) {
        ui_panel_end();
        return;
    }
    const char* U = N_("Camadas da simulação");
    ArmDynamics* d = &a->dyn;
    int bl = bonesim_bake_layer(s, obj);
    RigPhysInfo info;
    rigphys_info(s, obj, &info);
    // the stack, top to bottom: the simulation (or its bake) over Animated
    char state[160];
    if (d->baked_keys) snprintf(state, sizeof state, "%s", TR("bake em keys"));
    else if (!d->enabled) snprintf(state, sizeof state, "%s", TR("desligada"));
    else if (d->show_animated) snprintf(state, sizeof state, "%s", TR("escondida"));
    else snprintf(state, sizeof state, TR("%d ossos, %d quadros no cache"), info.dyn_bones, info.frames_cached);
    bool in_action = bonesim_baked_in_action(s, obj);
    if (in_action) {
        layer_row(app, ICON_BONE_SIM, TR("Simulação"), TR("bake nas keys da timeline"), NULL, NULL, NULL);
    } else if (d->baked_keys && bl > 0) {
        bool shown = !s->layers[bl].mute;
        layer_row(app, ICON_BONE_SIM, TR("Simulação"), state, &shown, TR("Mostrar a camada do bake"), U);
        if (shown == s->layers[bl].mute) s->layers[bl].mute = !shown;
    } else {
        bool shown = !d->show_animated;
        layer_row(app, ICON_BONE_SIM, TR("Simulação"), state, &shown, TR("Mostrar a simulação (desligado: só a Animated)"), U);
        d->show_animated = !shown;
    }
    layer_row(app, ICON_KEYFRAME, TR("Animated"), TR("as keys"), NULL, NULL, NULL);
    igSetItemTooltip("%s", TR("A camada de base: a animação das keys. A simulação roda por cima dela (a pose animada é o alvo das molas)"));
    igSpacing();
    if (!d->baked_keys) {
        if (ui_prop_check(TR("Simular"), &d->enabled)) undo_push(app, U);
        igSetItemTooltip("%s", TR("Liga e desliga a simulação da armature; a animação não muda"));
        igBeginDisabled(!d->enabled);
        keyable_slider(app, obj, "", BONESIM_INFLUENCE_PROP, &d->influence, TR("Influência"),
                       TR("Mistura a animada (0) e a simulada (1) em todos os ossos (animável; vezes a de cada osso)"), U);
        if (ui_prop_check(TR("Só a Animated"), &d->show_animated)) undo_push(app, U);
        igSetItemTooltip("%s", TR("Mostra só as keys para animar com calma; o cache da simulação fica guardado"));
        igEndDisabled();
        float sc = app->ui_scale, w2 = (igGetContentRegionAvail().x - 4 * sc) * 0.5f;
        static const char* targets[2];
        targets[BONESIM_BAKE_ACTION] = TR("Timeline (a ação)");
        targets[BONESIM_BAKE_LAYER] = TR("Camada nova");
        ui_prop_combo(TR("Bake para"), &s_bake.to, targets, 2);
        igSetItemTooltip("%s", TR("Timeline: as keys (a animação com a física) vão para a ação da camada ativa, uma por quadro, e aparecem na timeline; "
                                  "uma cópia da ação de antes fica para o Desfazer bake. Camada nova: numa camada de animação por cima, a de base intacta."));
        igBeginDisabled(!rigphys_armature_active(s, obj));
        if (ui_button(TR("Bake para keys"), ICON_REC, w2)) {
            s_bake.object = obj;
            app_busy_run(app, N_("Bake da simulação para keys"), NULL, TASK_CANCELLABLE, bake_keys_job, NULL);
        }
        igSetItemTooltip("%s", s_bake.to == BONESIM_BAKE_ACTION
                                   ? TR("Simula o intervalo da cena e grava a pose dos ossos simulados como keys na ação da timeline (uma por quadro)")
                                   : TR("Simula o intervalo da cena e grava a pose dos ossos simulados como keys numa camada nova; a animação de base fica intacta"));
        igEndDisabled();
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Reiniciar"), ICON_JUMP_START, w2)) {
            rigphys_reset(s, obj);
            app_set_status(app, "%s", TR("Simulação reiniciada"));
        }
        igSetItemTooltip("%s", TR("Esquece o cache: a simulação recomeça do primeiro quadro da cena (ela sempre recomeça ao voltar ao início)"));
    } else {
        if (in_action) {
            igPushTextWrapPos(0.0f);
            igTextDisabled("%s", TR("As keys estão na ação da timeline: edite-as como qualquer animação. Desfazer bake volta a ação de antes e a simular."));
            igPopTextWrapPos();
        } else if (bl > 0) {
            ui_prop_slider_float(TR("Peso da camada"), &s->layers[bl].weight, 0, 1, "%.3f");
            if (ui_prop_edited()) undo_push(app, U);
            igSetItemTooltip(TR("A influência do bake (camada '%s' no editor de Camadas)"), s->layers[bl].name);
        } else {
            igTextColored(V4(1.0f, 0.75f, 0.3f, 1.0f), TR("A camada '%s' não existe mais"), d->bake_layer);
        }
        if (ui_button(TR("Desfazer bake"), ICON_TRASH, igGetContentRegionAvail().x)) {
            bonesim_unbake_keys(s, obj);
            undo_push(app, N_("Desfazer bake"));
        }
        igSetItemTooltip("%s", in_action ? TR("Volta a ação de antes do bake e a simular por cima dela") : TR("Apaga a camada do bake e volta a simular por cima da Animated"));
    }
    ui_panel_end();
}

void ui_bone_sim_tab(App* app) {
    Scene* s = &app->scene;
    int obj = armature_object(app);
    Armature* a = obj >= 0 ? object_armature(s, &s->objects[obj]) : NULL;
    if (!a) return;
    if (a->active < 0 || a->active >= a->bone_count) {
        igTextDisabled("%s", TR("Nenhum osso ativo."));
        igTextWrapped("%s", TR("Selecione um osso no Modo Pose, no Modo Edição ou no Outliner."));
    } else {
        int bone = a->active;
        ui_icon(ICON_BONE, g_theme.icon_data);
        igSameLine(0, 6 * app->ui_scale);
        igText("%s", a->bones[bone].name);
        igBeginDisabled(a->dyn.baked_keys);
        type_and_preset(app, obj, a, bone);
        ui_bone_dyn_params(app, a, bone);
        ui_bone_tissue_panel(app, a, bone);
        igEndDisabled();
        if (a->dyn.baked_keys) igTextDisabled("%s", TR("Em bake: desfaça o bake (Camadas) para mudar os ajustes"));
        copy_panel(app, a, bone);
    }
    layers_panel(app, obj, a);
    if (ui_panel_begin("bonesim_solver", TR("Solucionador (armature)"), false, NULL)) ui_rigphys_arm_settings(app, obj);
    ui_panel_end();
}
