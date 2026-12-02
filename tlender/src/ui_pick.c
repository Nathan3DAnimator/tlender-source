// Bone overlays popover of the 3D viewport header, and the mesh picking panels: the rig's (Properties > Data of an
// armature: switch, Detect Controls, the control of each deform bone) and the mesh's (faces assigned by hand).
#include <stdio.h>
#include <string.h>

#include "meshpick.h"
#include "ui.h"

void ui_bone_overlays_popover(App* app) {
    View3D* v = &app->view;
    float sc = app->ui_scale;
    igSeparatorText(TR("Ossos"));
    igCheckbox(TR("Mostrar ossos"), &v->show_bones);
    ui_tooltip(TR("Desligado: as armatures somem da vista (e não pegam cliques), menos no Modo Edição delas"), -1);
    igBeginDisabled(!v->show_bones);
    igCheckbox(TR("Ossos por cima da malha"), &v->bones_over);
    ui_tooltip(TR("Os ossos aparecem através das malhas (as partes escondidas mais transparentes) e ganham o clique"), -1);
    igBeginDisabled(!v->bones_over);
    igSetNextItemWidth(200.0f * sc);
    ui_slider_float("##bones_over_alpha", &v->bones_over_alpha, 0.0f, 1.0f, TR("Opacidade oculta %.2f"));
    ui_tooltip(TR("Opacidade das partes dos ossos escondidas pelas malhas"), -1);
    igEndDisabled();
    igCheckbox(TR("Cores dos ossos fora do Modo Pose"), &v->bone_colors_object);
    ui_tooltip(TR("Desligado: as cores dos ossos só aparecem no Modo Pose; no Modo Objeto o rig fica na cor neutra, e dá para ver o modo só de olhar"), -1);
    igEndDisabled();
    igSeparatorText(TR("Modo Pose"));
    igCheckbox(TR("Esmaecer geometria"), &v->fade_geometry);
    ui_tooltip(TR("No Modo Pose, as malhas ficam apagadas em direção ao fundo, destacando os ossos"), -1);
    igBeginDisabled(!v->fade_geometry);
    igSetNextItemWidth(200.0f * sc);
    ui_slider_float("##fade_alpha", &v->fade_alpha, 0.0f, 1.0f, TR("Esmaecer %.2f"));
    igEndDisabled();
    ui_anim_perf_options(app);
}

// A bone chosen from the armature (with a filter for big rigs); "" for none. True when it changed.
static bool bone_combo(const char* id, const Armature* a, char* name, size_t cap, const char* none_label) {
    static char filter[64];
    bool changed = false;
    if (igBeginCombo(id, name[0] ? name : none_label, ImGuiComboFlags_HeightLarge)) {
        if (igIsWindowAppearing()) {
            filter[0] = '\0';
            igSetKeyboardFocusHere(0);
        }
        igSetNextItemWidth(-1.0f);
        igInputTextWithHint("##filter", TR("Filtrar..."), filter, sizeof filter, 0, NULL, NULL);
        if (igSelectable_Bool(none_label, name[0] == '\0', 0, V2(0, 0)) && name[0]) {
            name[0] = '\0';
            changed = true;
        }
        for (int b = 0; b < a->bone_count; b++) {
            const char* bn = a->bones[b].name;
            if (filter[0] && !ui_search_match(bn, filter)) continue;
            igPushID_Int(b);
            if (igSelectable_Bool(bn, strcmp(bn, name) == 0, 0, V2(0, 0)) && strcmp(bn, name) != 0) {
                snprintf(name, cap, "%s", bn);
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    return changed;
}

void ui_mesh_pick_armature_panel(App* app, Armature* a) {
    float sc = app->ui_scale;
    igSeparatorText(TR("Seleção pela malha"));
    if (igCheckbox(TR("Selecionar ossos clicando na malha"), &a->mesh_pick)) {
        app->pick_hover_valid = false;
        undo_push(app, N_("Seleção pela malha"));
    }
    ui_tooltip(TR("No Modo Pose, clicar na malha seleciona o osso de controle que move aquela região"), -1);
    if (!a->mesh_pick) return;
    if (ui_button(TR("Detectar controles"), ICON_NONE, 0)) app_mesh_pick_detect(app, a);
    ui_tooltip(TR("Cada osso de deformação recebe o controle que ele segue (Copy Transforms, Copy Rotation, Child Of ou "
                  "pai que não deforma)"),
               -1);
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Limpar"), ICON_NONE, 0)) {
        for (int b = 0; b < a->bone_count; b++) a->bones[b].pick_bone[0] = '\0';
        app->pick_hover_valid = false;
        undo_push(app, N_("Limpar controles"));
    }
    ui_tooltip(TR("Os ossos de deformação selecionam a si mesmos"), -1);
    igTextDisabled(TR("Osso de deformação > osso de controle"));
    // One row per deform bone; a rig of hundreds scrolls inside the panel.
    int deform = 0;
    for (int b = 0; b < a->bone_count; b++) deform += a->bones[b].deform ? 1 : 0;
    float row = igGetFrameHeightWithSpacing();
    float h = row * (float)(deform < 10 ? deform : 10) + 4.0f * sc;
    if (deform && igBeginChild_Str("##pickrows", V2(0, h), ImGuiChildFlags_None, 0)) {
        for (int b = 0; b < a->bone_count; b++) {
            Bone* bone = &a->bones[b];
            if (!bone->deform) continue;
            igPushID_Int(b);
            igAlignTextToFramePadding();
            igTextUnformatted(bone->name, NULL);
            igSameLine(igGetContentRegionAvail().x * 0.45f, -1.0f);
            igSetNextItemWidth(-1.0f);
            // nothing chosen: the rig's own control now (IK, the IK/FK switch, constraints, parents: meshpick_control)
            char autolabel[TL_BONE_NAME_LEN + 32];
            int ac = bone->pick_bone[0] ? -1 : meshpick_control(a, b);
            snprintf(autolabel, sizeof autolabel, TR("Automático (%s)"), ac >= 0 ? a->bones[ac].name : "?");
            if (bone_combo("##ctrl", a, bone->pick_bone, sizeof bone->pick_bone, bone->pick_bone[0] ? TR("Automático") : autolabel)) {
                app->pick_hover_valid = false;
                undo_push(app, N_("Osso de controle"));
            }
            igPopID();
        }
    }
    if (deform) igEndChild();
}

// The armature object whose mesh picking uses this mesh object (deformed by it or parented to its bone), -1.
static int picking_armature(const Scene* s, int object) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_ARMATURE && meshpick_uses(s, object, i)) return i;
    return -1;
}

void ui_mesh_pick_mesh_panel(App* app, int object) {
    Scene* s = &app->scene;
    int arm = picking_armature(s, object);
    const Armature* a = arm >= 0 ? object_armature_c(s, &s->objects[arm]) : NULL;
    if (!a || !a->mesh_pick) return;
    Mesh* m = &s->meshes[s->objects[object].mesh];
    float sc = app->ui_scale;
    igSeparatorText(TR("Seleção pela malha"));
    uint32_t assigned = mesh_pick_face_count(m, NULL);
    igText(TR("Faces atribuídas à mão: %u de %u"), assigned, m->face_count);
    if (!(app_edit_mesh(app) && app->edit_object == object)) {
        igTextDisabled(TR("No Modo Edição: atribua as faces selecionadas a um osso"));
        return;
    }
    static char target[TL_BONE_NAME_LEN];
    if (target[0] && armature_find_bone(a, target) < 0) target[0] = '\0';
    ui_prop_label(TR("Osso"));
    bone_combo("##pickbone", a, target, sizeof target, TR("(escolha um osso)"));
    igBeginDisabled(!target[0]);
    if (ui_button(TR("Atribuir"), ICON_NONE, 0)) app_mesh_pick_assign(app, target);
    ui_tooltip(TR("As faces selecionadas selecionam este osso (sobrescreve o automático)"), -1);
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Selecionar"), ICON_NONE, 0) && mesh_pick_select(m, target)) undo_push(app, N_("Selecionar faces"));
    ui_tooltip(TR("Seleciona as faces atribuídas a este osso"), -1);
    igEndDisabled();
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Automático"), ICON_NONE, 0)) app_mesh_pick_assign(app, "");
    ui_tooltip(TR("As faces selecionadas voltam ao osso de maior peso"), -1);
}
