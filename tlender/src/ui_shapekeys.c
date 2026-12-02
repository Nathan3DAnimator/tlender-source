// Properties > Data > Shape Keys (Blender 5.1's DATA_PT_shape_keys): the key list (name, value, mute, lock), add /
// remove / specials / move, Relative, Shape Key Lock, Edit Mode, and the active key's value, range, vertex group and
// relative key (Absolute mode: interpolation and evaluation time). The value field takes Blender's colors (keyed,
// animated, driven), I inserts a keyframe on it, the right click has the driver menu. In Edit Mode, Blend from Shape
// and Propagate to Shapes.
#include <stdio.h>
#include <string.h>

#include "icons.h"
#include "shapekey.h"
#include "ui.h"

static const ImVec4_c COL_KEYED = { 0.62f, 0.55f, 0.17f, 1.0f };
static const ImVec4_c COL_ANIMATED = { 0.27f, 0.46f, 0.22f, 1.0f };

// The value's curve on the active layer: animated, and keyed on this frame.
static void value_key_colors(const Scene* s, int object, const char* key, bool* keyed, bool* animated) {
    *keyed = *animated = false;
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(key, path, sizeof path);
    const Action* act = scene_action_c(s, s->objects[object].layer_action[s->layer_active]);
    const FCurve* cu = act ? action_find_curve_c(act, "", CH_PROP, path) : NULL;
    if (!cu || !cu->count) return;
    *animated = true;
    *keyed = fcurve_find_key(cu, (float)s->frame_current) >= 0;
}

// The value slider of key k (in the list row or the detail), colored and with the keyframe / driver menu.
static void value_widget(App* app, int object, Mesh* m, int k, float width, const char* id) {
    Scene* s = &app->scene;
    ShapeKey* kb = &m->sk->keys[k];
    char path[TL_CURVE_PROP_LEN];
    shapekey_value_path(kb->name, path, sizeof path);
    bool keyed, animated;
    value_key_colors(s, object, kb->name, &keyed, &animated);
    int colors = ui_driven_push(app, object, "", CH_PROP, 1, path);
    if (!colors && (keyed || animated)) {
        igPushStyleColor_Vec4(ImGuiCol_FrameBg, keyed ? COL_KEYED : COL_ANIMATED);
        colors = 1;
    }
    float v = kb->value;
    igSetNextItemWidth(width);
    ui_next_limits(UI_HARD_RANGE); // Blender: the key's range is the value's hard one
    if (ui_slider_float(id, &v, kb->slider_min, kb->slider_max, "%.3f")) {
        shapekey_set_value(m, k, v);
        app_shapekey_value_edited(app, k, false);
    }
    bool released = igIsItemDeactivatedAfterEdit();
    if (colors) igPopStyleColor(colors);
    if (igIsItemHovered(0)) {
        ui_tooltip(TR("Valor da shape key (I insere um keyframe; botão direito: drivers)"), -1);
        if (igIsKeyPressed_Bool(ImGuiKey_I, false)) app_shapekey_key_value(app, k, true);
    }
    char mid[64];
    snprintf(mid, sizeof mid, "##skmenu%s", id);
    ui_channel_menu(app, mid, object, "", CH_PROP, 1, path);
    if (released) app_shapekey_value_edited(app, k, true);
}

static void specials_menu(App* app, Mesh* m, bool editing) {
    bool has = m->sk && m->sk->count > 0, notbasis = has && m->sk->active > 0;
    if (ui_menu_item(ICON_ADD, TR("Nova da mistura"), -1, false, has && !editing)) app_shapekey_add(app, true);
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), -1, false, has && !editing)) app_shapekey_op(app, SKOP_DUPLICATE);
    if (ui_menu_item(ICON_NONE, TR("Copiar de objetos"), -1, false, !editing)) app_shapekey_op(app, SKOP_TRANSFER);
    if (igIsItemHovered(0)) ui_tooltip(TR("Copia a shape key ativa de outra malha selecionada (mesma contagem de vértices)"), -1);
    igSeparator();
    if (ui_menu_item(ICON_MIRROR_X, TR("Espelhar"), -1, false, has && !editing)) app_shapekey_op(app, SKOP_FLIP);
    if (igIsItemHovered(0)) ui_tooltip(TR("Espelha a shape key ativa em X (pares pela posição na Basis)"), -1);
    igSeparator();
    if (ui_menu_item(ICON_LOCKED, TR("Travar todas"), -1, false, has)) app_shapekey_op(app, SKOP_LOCK_ALL);
    if (ui_menu_item(ICON_UNLOCKED, TR("Destravar todas"), -1, false, has)) app_shapekey_op(app, SKOP_UNLOCK_ALL);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Tornar Basis"), -1, false, notbasis && !editing)) app_shapekey_op(app, SKOP_MAKE_BASIS);
    if (ui_menu_item(ICON_NONE, TR("Aplicar à Basis"), -1, false, notbasis && !editing)) app_shapekey_op(app, SKOP_APPLY_BASIS);
    if (igIsItemHovered(0))
        ui_tooltip(TR("O efeito atual da chave ativa vai para a Basis (e as chaves que dependem dela); a chave sai"), -1);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Aplicar todas"), -1, false, has && !editing)) app_shapekey_op(app, SKOP_APPLY_ALL);
    if (igIsItemHovered(0)) ui_tooltip(TR("A mistura atual vira a forma da malha e as shape keys saem"), -1);
    if (ui_menu_item(ICON_TRASH, TR("Apagar todas"), -1, false, has && !editing)) app_shapekey_op(app, SKOP_DELETE_ALL);
    igSeparator();
    if (ui_menu_item(ICON_TRIA_UP, TR("Mover para depois da Basis"), -1, false, notbasis && !editing)) app_shapekey_op(app, SKOP_MOVE_TOP);
    if (ui_menu_item(ICON_TRIA_DOWN, TR("Mover para o fim"), -1, false, notbasis && !editing)) app_shapekey_op(app, SKOP_MOVE_BOTTOM);
}

// Edit Mode: Blender's Vertex > Blend from Shape (a popup with the key, the blend and Add) and Propagate to Shapes.
static void edit_tools(App* app, Mesh* m) {
    static int src = -1;
    static float blend = 1.0f;
    static bool add = true;
    ShapeKeys* sk = m->sk;
    float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
    if (ui_button(TR("Misturar da shape key"), ICON_SHAPEKEY, bw)) {
        if (src < 0 || src >= sk->count) src = 0;
        igOpenPopup_Str("sk_blend", 0);
    }
    ui_tooltip(TR("Os vértices selecionados vão em direção a outra shape key (Blend from Shape)"), -1);
    igSameLine(0.0f, -1.0f);
    if (ui_button(TR("Propagar para as shape keys"), ICON_NONE, bw)) app_shapekey_propagate(app);
    ui_tooltip(TR("Os vértices selecionados ficam onde estão em todas as shape keys"), -1);
    if (igBeginPopup("sk_blend", 0)) {
        igDummy(V2(240.0f * app->ui_scale, 0));
        const char* names[256];
        int n = sk->count < 256 ? sk->count : 256;
        for (int i = 0; i < n; i++) names[i] = sk->keys[i].name;
        if (src >= n) src = 0;
        ui_prop_combo(TR("Forma"), &src, names, n);
        ui_prop_slider_float(TR("Mistura"), &blend, -2.0f, 2.0f, "%.3f");
        ui_prop_check(TR("Somar"), &add);
        if (ui_button(TR("Misturar"), ICON_CHECK, -1.0f)) {
            app_shapekey_blend(app, src, blend, add);
            igCloseCurrentPopup();
        }
        igEndPopup();
    }
}

void ui_shapekeys_panel(App* app, int object) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH || s->objects[object].mesh < 0) return;
    Mesh* m = &s->meshes[s->objects[object].mesh];
    igSeparatorText(TR("Shape keys"));
    float sc = app->ui_scale, bh = igGetFrameHeight();
    float side = bh + igGetStyle()->ItemSpacing.x;
    bool editing = app_shapekey_editing(app);
    ShapeKeys* sk = m->sk;
    int count = sk ? sk->count : 0;
    float list_w = igGetContentRegionAvail().x - side;
    float rows = count < 3 ? 3.0f : (count > 8 ? 8.0f : (float)count);
    int pick = -1;
    if (igBeginListBox("##shapekeys", V2(list_w, rows * igGetTextLineHeightWithSpacing() + 6.0f * sc))) {
        float isz = icon_size();
        for (int k = 0; k < count; k++) {
            ShapeKey* kb = &sk->keys[k];
            igPushID_Int(k);
            char label[TL_SHAPEKEY_NAME_LEN + 8];
            snprintf(label, sizeof label, "      %s", kb->name);
            igSetNextItemAllowOverlap();
            if (igSelectable_Bool(label, k == sk->active, 0, V2(0, 0)) && k != sk->active) pick = k;
            ImVec2_c rmin = igGetItemRectMin(), rmax = igGetItemRectMax();
            if (igBeginPopupContextItem("sk_row", ImGuiPopupFlags_MouseButtonRight)) { // Blender's tree context menu
                if (k != sk->active) pick = k;
                bool nb = k > 0 && !editing;
                if (ui_menu_item(ICON_NONE, TR("Tornar Basis"), -1, false, nb && k == sk->active)) app_shapekey_op(app, SKOP_MAKE_BASIS);
                if (ui_menu_item(ICON_NONE, TR("Aplicar à Basis"), -1, false, nb && k == sk->active)) app_shapekey_op(app, SKOP_APPLY_BASIS);
                if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), -1, false, !editing && k == sk->active)) app_shapekey_op(app, SKOP_DUPLICATE);
                igSeparator();
                if (ui_menu_item(ICON_TRIA_UP, TR("Mover para depois da Basis"), -1, false, nb && k == sk->active))
                    app_shapekey_op(app, SKOP_MOVE_TOP);
                if (ui_menu_item(ICON_TRIA_DOWN, TR("Mover para o fim"), -1, false, nb && k == sk->active))
                    app_shapekey_op(app, SKOP_MOVE_BOTTOM);
                igEndPopup();
            }
            char name[TL_SHAPEKEY_NAME_LEN];
            if (ui_rename_item(kb->name, name, sizeof name, false, isz + 6.0f * sc)) app_shapekey_rename(app, k, name);
            icon_draw(igGetWindowDrawList(), ICON_SHAPEKEY, rmin.x + 2.0f * sc, (rmin.y + rmax.y - isz) * 0.5f, isz,
                      g_theme.icon_data);
            // right side: value (Relative, not the Basis), mute, lock
            float cb = igGetTextLineHeight(), val_w = 62.0f * sc;
            float x = rmax.x - cb - 4.0f * sc;
            igSameLine(x - rmin.x + igGetStyle()->WindowPadding.x * 0.0f, 0.0f);
            igSetCursorScreenPos(V2(x, rmin.y));
            if (ui_icon_button_ex("##lock", kb->lock_shape ? ICON_LOCKED : ICON_UNLOCKED, kb->lock_shape, NULL, cb, cb, isz * 0.85f,
                                  0, 0)) {
                kb->lock_shape = !kb->lock_shape;
                undo_push(app, N_("Travar shape key"));
            }
            ui_tooltip(TR("Travar a forma (o Modo Edição não a altera)"), -1);
            x -= cb + 2.0f * sc;
            if (k > 0) { // (the cursor moves only before an item: a move without one put the next row on this line)
                igSetCursorScreenPos(V2(x, rmin.y));
                igPushStyleVar_Vec2(ImGuiStyleVar_FramePadding, V2(1.0f, 1.0f));
                bool on = !kb->mute;
                if (igCheckbox("##mute", &on)) {
                    kb->mute = !on;
                    app_evaluate(app);
                    undo_push(app, N_("Silenciar shape key"));
                }
                igPopStyleVar(1);
                ui_tooltip(TR("Ligada (desligada: silenciada, sem efeito)"), -1);
            }
            if (k > 0 && sk->use_relative) {
                x -= val_w + 4.0f * sc;
                igSetCursorScreenPos(V2(x, rmin.y));
                igPushStyleVar_Vec2(ImGuiStyleVar_FramePadding, V2(2.0f, 0.0f));
                value_widget(app, object, m, k, val_w, "##rowv");
                igPopStyleVar(1);
            }
            igPopID();
        }
        if (!count) igTextDisabled("%s", TR("Sem shape keys"));
        igEndListBox();
    }
    igSameLine(0.0f, -1.0f);
    igBeginGroup();
    if (ui_icon_button_ex("##skadd", ICON_ADD, false, NULL, bh, bh, icon_size(), 0, 0)) app_shapekey_add(app, false);
    ui_tooltip(count ? TR("Nova shape key (a forma da Basis)") : TR("Adicionar a Basis (a primeira shape key é a referência)"), -1);
    igBeginDisabled(count == 0);
    if (ui_icon_button_ex("##skdel", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0)) app_shapekey_remove(app);
    ui_tooltip(TR("Remover a shape key ativa"), -1);
    igEndDisabled();
    if (ui_icon_button_ex("##skmenu", ICON_DROPDOWN, false, NULL, bh, bh, icon_size(), 0, 0)) igOpenPopup_Str("sk_specials", 0);
    ui_tooltip(TR("Mais opções de shape keys"), -1);
    igBeginDisabled(count < 2 || editing);
    if (ui_icon_button_ex("##skup", ICON_TRIA_UP, false, NULL, bh, bh, icon_size(), 0, 0)) app_shapekey_move(app, -1);
    ui_tooltip(TR("Subir a shape key"), -1);
    if (ui_icon_button_ex("##skdown", ICON_TRIA_DOWN, false, NULL, bh, bh, icon_size(), 0, 0)) app_shapekey_move(app, 1);
    ui_tooltip(TR("Descer a shape key"), -1);
    igEndDisabled();
    igEndGroup();
    if (igBeginPopup("sk_specials", 0)) {
        specials_menu(app, m, editing);
        igEndPopup();
    }
    if (pick >= 0) app_shapekey_set_active(app, pick);
    sk = m->sk; // the operators may have removed the list
    if (!sk || sk->count == 0) return;
    int a = sk->active >= 0 && sk->active < sk->count ? sk->active : 0;
    ShapeKey* kb = &sk->keys[a];
    // Relative, Shape Key Lock, Edit Mode, Clear / Retime
    igBeginDisabled(editing);
    bool rel = sk->use_relative;
    if (igCheckbox(TR("Relativo"), &rel)) {
        sk->use_relative = rel;
        shapekeys_touch(m);
        app_evaluate(app);
        undo_push(app, N_("Shape keys relativas"));
    }
    igEndDisabled();
    ui_tooltip(TR("Relativo: cada chave soma valor × (chave − relativa); Absoluto: interpola as chaves pelo tempo de avaliação"), -1);
    igSameLine(0.0f, -1.0f);
    float bx = igGetContentRegionAvail().x - 3.0f * bh - 4.0f * sc; // the three buttons at the right
    if (bx > 0.0f) igSetCursorPosX(igGetCursorPosX() + bx);
    if (ui_icon_button_ex("##skpin", ICON_PIN, sk->show_only, NULL, bh, bh, icon_size(), 0, 0)) {
        sk->show_only = !sk->show_only;
        app_evaluate(app);
        undo_push(app, N_("Travar a forma mostrada"));
    }
    ui_tooltip(TR("Mostrar só a shape key ativa (Shape Key Lock)"), -1);
    igSameLine(0.0f, 2.0f * sc);
    if (ui_icon_button_ex("##skedit", ICON_EDIT_MODE, sk->edit_mode, NULL, bh, bh, icon_size(), 0, 0)) {
        sk->edit_mode = !sk->edit_mode;
        undo_push(app, N_("Shape keys no Modo Edição"));
    }
    ui_tooltip(TR("Aplicar as shape keys no Modo Edição (só guardado; o Modo Edição mostra a chave editada)"), -1);
    igSameLine(0.0f, 2.0f * sc);
    if (sk->use_relative) {
        if (ui_icon_button_ex("##skclear", ICON_CLOSE, false, NULL, bh, bh, icon_size(), 0, 0)) app_shapekey_op(app, SKOP_CLEAR);
        ui_tooltip(TR("Zerar os pesos de todas as shape keys"), -1);
    } else {
        if (ui_icon_button_ex("##skretime", ICON_UNDO, false, NULL, bh, bh, icon_size(), 0, 0)) app_shapekey_op(app, SKOP_RETIME);
        ui_tooltip(TR("Reajustar o tempo das shape keys (posições 0, 10, 20...)"), -1);
    }
    bool value_on = !sk->show_only && (!editing || sk->edit_mode);
    if (sk->use_relative) {
        if (a != 0) {
            igBeginDisabled(!value_on);
            ui_prop_label(TR("Valor"));
            float bw = bh + 2.0f * sc;
            value_widget(app, object, m, a, igGetContentRegionAvail().x - bw, "##skvalue");
            igSameLine(0.0f, 2.0f * sc);
            if (ui_icon_button_ex("##skkey", ICON_KEYFRAME, false, NULL, bh, bh, icon_size(), 0, 0)) app_shapekey_key_value(app, a, true);
            ui_tooltip(TR("Inserir keyframe do valor"), -1);
            float lo = kb->slider_min, hi = kb->slider_max;
            ui_next_limits(UI_HARD_RANGE); // Blender: -10..10
            bool e1 = ui_prop_float(TR("Mínimo do intervalo"), &lo, 0.01f, -10.0f, 10.0f, "%.3f");
            bool d1 = ui_prop_edited();
            ui_next_limits(UI_HARD_RANGE); // Blender: -10..10
            bool e2 = ui_prop_float(TR("Máximo##skmax"), &hi, 0.01f, -10.0f, 10.0f, "%.3f");
            bool d2 = ui_prop_edited();
            if (e1 || e2) {
                shapekey_set_range(m, a, lo, hi);
                app_evaluate(app);
            }
            if (d1 || d2) undo_push(app, N_("Intervalo da shape key"));
            igEndDisabled();
            // vertex group
            int ng = m->vgroup_count, cur = mesh_vgroup_find(m, kb->vgroup) + 1;
            const char* gnames[257];
            gnames[0] = TR("(nenhum)");
            int shown = ng < 256 ? ng : 256;
            for (int g = 0; g < shown; g++) gnames[g + 1] = m->vgroups[g].name;
            if (kb->vgroup[0] && cur == 0) gnames[0] = kb->vgroup; // a missing group keeps its name
            if (ui_prop_combo(TR("Grupo de vértices"), &cur, gnames, shown + 1)) {
                snprintf(kb->vgroup, sizeof kb->vgroup, "%s", cur > 0 ? m->vgroups[cur - 1].name : "");
                shapekeys_touch(m);
                app_evaluate(app);
                undo_push(app, N_("Grupo da shape key"));
            }
            int r = kb->relative >= 0 && kb->relative < sk->count ? kb->relative : 0;
            const char* knames[256];
            int nk = sk->count < 256 ? sk->count : 256;
            for (int i = 0; i < nk; i++) knames[i] = sk->keys[i].name;
            if (ui_prop_combo(TR("Relativa a"), &r, knames, nk)) {
                // the key keeps its shape: only what it is measured from changes
                kb->relative = r;
                shapekeys_touch(m);
                app_evaluate(app);
                undo_push(app, N_("Relativa a"));
            }
        }
    } else {
        static const char* interp_names[SK_INTERP_COUNT] = { N_("Linear"), N_("Cardinal"), N_("B-Spline"), N_("Catmull-Rom") };
        const char* in[SK_INTERP_COUNT];
        for (int i = 0; i < SK_INTERP_COUNT; i++) in[i] = TR(interp_names[i]);
        int ip = kb->interp;
        if (ui_prop_combo(TR("Interpolação"), &ip, in, SK_INTERP_COUNT)) {
            kb->interp = (uint8_t)ip;
            app_evaluate(app);
            undo_push(app, N_("Interpolação da shape key"));
        }
        igBeginDisabled(!value_on);
        float et = sk->eval_time;
        if (ui_prop_float(TR("Tempo de avaliação"), &et, 0.1f, 0.0f, 1048574.0f, "%.3f")) {
            sk->eval_time = et;
            app_evaluate(app);
            if (app->autokey) {
                anim_key_prop(s, object, "", SHAPEKEY_EVAL_TIME_PATH, et, (float)s->frame_current, s->layer_active);
            }
        }
        if (ui_prop_edited()) undo_push(app, N_("Tempo de avaliação"));
        igEndDisabled();
        if (igIsItemHovered(0) && igIsKeyPressed_Bool(ImGuiKey_I, false)) {
            anim_key_prop(s, object, "", SHAPEKEY_EVAL_TIME_PATH, sk->eval_time, (float)s->frame_current, s->layer_active);
            app_anim_changed(app);
            undo_push(app, N_("Inserir keyframe"));
        }
    }
    if (editing) edit_tools(app, m);
    size_t bytes = shapekeys_memory(sk);
    igTextDisabled(TR("%d chaves, %.1f KB de deslocamentos"), sk->count, (double)bytes / 1024.0);
}

// Edit Mode, Mesh > Shape Keys: Blender's Vertex > Blend from Shape (blend 1, Add) and Propagate to Shapes.
void ui_shapekeys_edit_menu(App* app) {
    Mesh* m = app_edit_mesh(app);
    bool on = m && m->sk && m->sk->edit_key >= 0;
    if (!ui_begin_menu(ICON_SHAPEKEY, TR("Shape keys"), on)) return;
    if (ui_begin_menu(ICON_NONE, TR("Misturar da shape key"), true)) {
        for (int k = 0; k < m->sk->count; k++) {
            igPushID_Int(k);
            if (ui_menu_item(ICON_SHAPEKEY, m->sk->keys[k].name, -1, false, k != m->sk->edit_key)) app_shapekey_blend(app, k, 1.0f, true);
            igPopID();
        }
        ui_end_menu();
    }
    if (ui_menu_item(ICON_NONE, TR("Propagar para as shape keys"), -1, false, true)) app_shapekey_propagate(app);
    ui_end_menu();
}
