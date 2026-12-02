// The Bendy Bones panel of the Bone tab (Blender's): segments, display size, vertex mapping, the shape values (the
// rest ones in Edit Mode, the keyable pose ones otherwise) and the start / end handles.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "armature_mirror.h"
#include "ui.h"

// The pose value i of the bone: keyed at the current frame (yellow), animated (green) or neither.
static int bbone_key_state(const Scene* s, int obj, const Bone* b, int i) {
    const Action* act = scene_action_c(s, s->objects[obj].layer_action[s->layer_active]);
    const FCurve* cu = act ? action_find_curve_c(act, b->name, CH_PROP, bbone_prop_names[i]) : NULL;
    if (!cu || cu->count == 0) return 0;
    return fcurve_find_key(cu, (float)s->frame_current) >= 0 ? 2 : 1;
}

// A row of 1 to 3 values of the curve (first value index i0), with the keyframe colors in Pose Mode. True when edited.
static bool bbone_row(App* app, Armature* a, int bone, bool edit, const char* label, const char* id, int i0, int count,
                      float speed, bool degrees, int* edited) {
    Scene* s = &app->scene;
    Bone* b = &a->bones[bone];
    BBoneCurve* c = edit ? &b->bbone_rest : &b->bbone_pose;
    int state = 0;
    for (int k = 0; !edit && k < count; k++) {
        int st = bbone_key_state(s, s->active, b, i0 + k);
        state = st > state ? st : state;
    }
    int colors = 0;
    if (state == 2) {
        igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.62f, 0.55f, 0.17f, 1.0f));
        colors = 1;
    } else if (state == 1) {
        igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.27f, 0.46f, 0.22f, 1.0f));
        colors = 1;
    }
    float v[3];
    for (int k = 0; k < count; k++) v[k] = *bbone_curve_value(c, i0 + k) * (degrees ? 180.0f / TL_PI : 1.0f);
    ui_prop_label(label);
    bool changed = count == 1 ? igDragFloat(id, v, speed, 0.0f, 0.0f, degrees ? "%.1f°" : "%.3f", 0)
                              : igDragFloat3(id, v, speed, 0.0f, 0.0f, "%.3f", 0);
    if (changed)
        for (int k = 0; k < count; k++) *bbone_curve_value(c, i0 + k) = v[k] * (degrees ? TL_PI / 180.0f : 1.0f);
    if (igIsItemDeactivatedAfterEdit()) *edited = i0 * 4 + count; // which values: keyed on release with autokey
    if (colors) igPopStyleColor(colors);
    return changed;
}

static void key_bbone_values(App* app, Armature* a, int bone, int i0, int count) {
    Scene* s = &app->scene;
    Bone* b = &a->bones[bone];
    for (int k = i0; k < i0 + count; k++)
        anim_key_prop(s, s->active, b->name, bbone_prop_names[k], *bbone_curve_value(&b->bbone_pose, k), (float)s->frame_current,
                      s->layer_active);
}

static bool handle_side(App* app, Armature* a, int bone, int side) {
    Bone* b = &a->bones[bone];
    float sc = app->ui_scale;
    bool changed = false;
    const char* types[4] = { TR("Automática"), TR("Absoluta"), TR("Relativa"), TR("Tangente") };
    igPushID_Int(side);
    if (ui_prop_combo(side == 0 ? TR("Alça de início") : TR("Alça de fim"), &b->bbone_handle_type[side], types, 4)) changed = true;
    igSetItemTooltip(TR("Automática: o pai conectado (início) ou o filho conectado (fim). As outras usam o osso da alça: "
                        "Absoluta pela posição dele, Relativa pelo quanto ele se moveu, Tangente pela direção dele"));
    if (b->bbone_handle_type[side] != BBHANDLE_AUTO) {
        ui_prop_label(TR("Osso da alça"));
        igSetNextItemWidth(-1);
        if (igBeginCombo("##bbh", b->bbone_handle[side][0] ? b->bbone_handle[side] : TR("(nenhum)"), 0)) {
            if (igSelectable_Bool(TR("(nenhum)"), !b->bbone_handle[side][0], 0, V2(0, 0))) {
                b->bbone_handle[side][0] = '\0';
                changed = true;
            }
            for (int o = 0; o < a->bone_count; o++) {
                if (o == bone) continue;
                igPushID_Int(o);
                if (igSelectable_Bool(a->bones[o].name, strcmp(a->bones[o].name, b->bbone_handle[side]) == 0, 0, V2(0, 0))) {
                    snprintf(b->bbone_handle[side], TL_BONE_NAME_LEN, "%s", a->bones[o].name);
                    changed = true;
                }
                igPopID();
            }
            igEndCombo();
        }
        // Use the handle's local scale on Scale In/Out X, Y, Z and its Y scale on the ease
        ui_prop_label(TR("Usar escala"));
        const char* axes[3] = { "X", "Y", "Z" };
        for (int k = 0; k < 3; k++) {
            if (k) igSameLine(0, 2 * sc);
            bool on = (b->bbone_handle_scale[side] >> k) & 1;
            igPushID_Int(k);
            if (igCheckbox(axes[k], &on)) {
                b->bbone_handle_scale[side] = (uint8_t)(on ? b->bbone_handle_scale[side] | (1u << k) : b->bbone_handle_scale[side] & ~(1u << k));
                changed = true;
            }
            igPopID();
        }
        igSameLine(0, 2 * sc);
        if (igCheckbox(TR("Ease"), &b->bbone_handle_ease[side])) changed = true;
        igSetItemTooltip(TR("Multiplica Scale e Ease deste lado pela escala local do osso da alça"));
    }
    igPopID();
    return changed;
}

void ui_bone_bbone_panel(App* app, Armature* a, int bone, bool edit) {
    Scene* s = &app->scene;
    Bone* b = &a->bones[bone];
    if (!ui_panel_begin("bbone", TR("Bendy Bones"), b->bbone_segments > 1, NULL)) {
        ui_panel_end();
        return;
    }
    bool rest_changed = false, pose_changed = false;
    int seg = b->bbone_segments;
    ui_next_limits(UI_HARD_RANGE); // the B-Bone's arrays
    if (ui_prop_int(TR("Segmentos"), &seg, 0.1f, 1, TL_BBONE_MAX_SEGMENTS, "%d")) {
        b->bbone_segments = seg;
        rest_changed = true;
    }
    igSetItemTooltip(TR("Subdivisões do osso: com mais de 1 ele curva ao longo de uma Bézier e deforma a malha junto"));
    if (ui_prop_edited()) undo_push(app, N_("Segmentos do B-Bone"));
    float size[2] = { b->bbone_x, b->bbone_z };
    ui_prop_label(TR("Tamanho de exibição"));
    if (igDragFloat2("##bbsize", size, 0.002f, 0.0f, 100.0f, "%.3f m", 0)) {
        b->bbone_x = size[0];
        b->bbone_z = size[1];
    }
    igSetItemTooltip(TR("Largura X e Z das caixas na exibição B-Bone (Ctrl+Alt+S na viewport)"));
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Tamanho do B-Bone"));
    const char* maps[2] = { TR("Reto"), TR("Curvo") };
    if (ui_prop_combo(TR("Mapeamento de vértices"), &b->bbone_mapping, maps, 2)) {
        rest_changed = true;
        undo_push(app, N_("Mapeamento de vértices"));
    }
    igSetItemTooltip(TR("Reto: a posição do vértice ao longo da reta cabeça-cauda escolhe o segmento. Curvo: ao longo da "
                        "curva em repouso (melhor em ossos bem curvos)"));
    igBeginDisabled(b->bbone_segments <= 1);
    igSeparatorText(edit ? TR("Forma em repouso") : TR("Forma na pose"));
    int edited = -1;
    bool ch = false;
    ch |= bbone_row(app, a, bone, edit, TR("Curva de entrada X"), "##cix", 0, 1, 0.01f, false, &edited);
    ch |= bbone_row(app, a, bone, edit, TR("Curva de entrada Z"), "##ciz", 1, 1, 0.01f, false, &edited);
    ch |= bbone_row(app, a, bone, edit, TR("Curva de saída X"), "##cox", 2, 1, 0.01f, false, &edited);
    ch |= bbone_row(app, a, bone, edit, TR("Curva de saída Z"), "##coz", 3, 1, 0.01f, false, &edited);
    ch |= bbone_row(app, a, bone, edit, TR("Rolagem de entrada"), "##rin", 4, 1, 0.5f, true, &edited);
    ch |= bbone_row(app, a, bone, edit, TR("Rolagem de saída"), "##rout", 5, 1, 0.5f, true, &edited);
    if (ui_prop_check(TR("Herdar rolagem do fim"), &b->bbone_inherit_end_roll)) {
        rest_changed = true;
        undo_push(app, N_("Herdar rolagem do fim"));
    }
    igSetItemTooltip(TR("Soma a Rolagem de saída do osso da alça de início à Rolagem de entrada"));
    ch |= bbone_row(app, a, bone, edit, TR("Escala de entrada"), "##sin", 8, 3, 0.01f, false, &edited);
    ch |= bbone_row(app, a, bone, edit, TR("Escala de saída"), "##sout", 11, 3, 0.01f, false, &edited);
    ch |= bbone_row(app, a, bone, edit, TR("Ease de entrada"), "##ein", 6, 1, 0.01f, false, &edited);
    ch |= bbone_row(app, a, bone, edit, TR("Ease de saída"), "##eout", 7, 1, 0.01f, false, &edited);
    if (ui_prop_check(TR("Escala no ease"), &b->bbone_scale_easing)) {
        rest_changed = true;
        undo_push(app, N_("Escala no ease"));
    }
    igSetItemTooltip(TR("Multiplica o Ease e a Curva de cada ponta pela Escala Y dela"));
    if (edit) rest_changed |= ch;
    else pose_changed |= ch;
    // The X mirror of the mode: the mirror bone takes the mirrored shape (curve X and rolls flip)
    if (ch && (edit ? a->use_mirror_x : a->pose_mirror_x)) {
        int m = armature_mirror_bone(a, bone);
        if (m >= 0 && m != bone) {
            BBoneCurve* dst = edit ? &a->bones[m].bbone_rest : &a->bones[m].bbone_pose;
            *dst = edit ? b->bbone_rest : b->bbone_pose;
            bbone_curve_mirror(dst);
        }
    }
    if (edited >= 0) {
        if (!edit && app->autokey) key_bbone_values(app, a, bone, edited / 4, edited % 4);
        undo_push(app, edit ? N_("Forma do B-Bone") : N_("Pose do B-Bone"));
    }
    if (!edit) {
        if (ui_button(TR("Inserir keyframe da forma"), ICON_KEYFRAME, -1.0f)) {
            key_bbone_values(app, a, bone, 0, TL_BBONE_PROPS);
            undo_push(app, N_("Keyframe do B-Bone"));
        }
        igSetItemTooltip(TR("Keyframe de todos os valores de pose do B-Bone no quadro atual"));
    }
    igSeparatorText(TR("Alças"));
    for (int side = 0; side < 2; side++)
        if (handle_side(app, a, bone, side)) {
            rest_changed = true;
            undo_push(app, N_("Alça do B-Bone"));
        }
    igEndDisabled();
    if (rest_changed) a->revision++;
    if (rest_changed || pose_changed) {
        armature_update(a);
        scene_update_world(s);
        app_evaluate(app);
    }
    ui_panel_end();
}
