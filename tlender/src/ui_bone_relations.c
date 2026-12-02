// Bone tab, Edit Mode: what a bone takes from its parent (Blender's Relations panel: Inherit Rotation, Inherit Scale,
// Local Location, Relative Parenting). armature.h has the evaluation (bone_parent_xf).
#include <stdio.h>

#include "ui.h"

void ui_bone_inheritance(App* app, Armature* a, Bone* b) {
    bool changed = false;
    bool rot = !b->hinge, loc = !b->no_local_location, rel = b->relative_parent;
    igBeginDisabled(b->parent < 0);
    if (igCheckbox(TR("Herdar rotação"), &rot)) b->hinge = !rot, changed = true;
    static const char* scales[BONE_INHERIT_SCALE_COUNT] = { N_("Completa"), N_("Corrigir cisalhamento"), N_("Média"), N_("Nenhuma"),
                                                            N_("Nenhuma (legado)"), N_("Alinhada") };
    ui_prop_label(TR("Herdar escala"));
    igSetNextItemWidth(-1);
    int cur = b->inherit_scale < BONE_INHERIT_SCALE_COUNT ? b->inherit_scale : 0;
    if (igBeginCombo("##inhscale", TR(scales[cur]), 0)) {
        for (int i = 0; i < BONE_INHERIT_SCALE_COUNT; i++)
            if (igSelectable_Bool(TR(scales[i]), cur == i, 0, V2(0, 0)) && cur != i) b->inherit_scale = (uint8_t)i, changed = true;
        igEndCombo();
    }
    igEndDisabled();
    if (igCheckbox(TR("Localização local"), &loc)) b->no_local_location = !loc, changed = true;
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("Desligada: a localização do osso segue os eixos do pai (os da armature na raiz)."));
    if (igCheckbox(TR("Parentesco relativo"), &rel)) b->relative_parent = rel, changed = true;
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("Objetos filhos do osso seguem a deformação dele, não a ponta do osso."));
    if (changed) {
        a->revision++;
        armature_update(a);
        undo_push(app, N_("Herança do osso"));
    }
}
