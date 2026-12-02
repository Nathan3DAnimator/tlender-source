// Facial rigging UI (face_rig.h, app_face.h): the face controls board (an editor: joysticks and sliders on the face rig,
// the ARKit shape keys' sliders), the face tools (the 3D view's sidebar > Face and Properties > Armature data > Face)
// and the face markers drawn while they are placed.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "app.h"
#include "app_face.h"
#include "autorig.h"
#include "face_rig.h"
#include "picker.h"
#include "i18n.h"
#include "rig.h"
#include "shapekey.h"
#include "ui.h"

// ---------------------------------------------------------------------------
// The face controls board
// ---------------------------------------------------------------------------

static int s_board_tab;          // 0 the rig's controls, 1 the ARKit shape keys
static int s_drag = -1;          // the item being dragged
static bool s_drag_moved;
static bool s_board_edit;        // editing the rigger's board (Armature.face_board): select, move, add, remove

// Editing the board: a click selects the item (Shift adds), a drag moves the selected ones (they leave the automatic
// layout).
static void edit_item(App* app, int rig, const FaceGuiItem* it, int index, ImVec2_c a, ImVec2_c b, float bw, float bh) {
    Scene* s = &app->scene;
    Armature* arm = object_armature(s, &s->objects[rig]);
    FaceBoardItem* fb = NULL;
    for (int i = 0; arm && i < arm->face_board_count && !fb; i++)
        if (strcmp(arm->face_board[i].bone, it->bone) == 0) fb = &arm->face_board[i];
    igSetCursorScreenPos(a);
    igPushID_Int(index);
    igInvisibleButton("##fe", V2(fmaxf(b.x - a.x, 4.0f), fmaxf(b.y - a.y, 4.0f)), ImGuiButtonFlags_MouseButtonLeft);
    ImGuiIO* io = igGetIO_Nil();
    if (fb && igIsItemActivated()) {
        if (!io->KeyShift && !fb->select)
            for (int i = 0; i < arm->face_board_count; i++) arm->face_board[i].select = false;
        fb->select = io->KeyShift ? !fb->select : true;
        s_drag = index;
        s_drag_moved = false;
    }
    if (fb && igIsItemActive() && s_drag == index && (io->MouseDelta.x != 0.0f || io->MouseDelta.y != 0.0f)) {
        float dx = io->MouseDelta.x / bw, dy = io->MouseDelta.y / bh;
        for (int i = 0; i < arm->face_board_count; i++) {
            FaceBoardItem* o = &arm->face_board[i];
            if (!o->select) continue;
            o->x = clampf(o->x + dx, 0.0f, 1.0f - o->w);
            o->y = clampf(o->y + dy, 0.0f, 1.0f - o->h);
            o->placed = true;
        }
        s_drag_moved = true;
    }
    if (igIsItemDeactivated() && s_drag == index) {
        if (s_drag_moved) undo_push(app, N_("Mover nos controles faciais"));
        s_drag = -1;
    }
    if (igIsItemHovered(0)) igSetTooltip("%s\n%s", it->bone, TR("Clique seleciona (Shift soma); arraste para mover"));
    igPopID();
    ImDrawList* dl = igGetWindowDrawList();
    float sc = ui_s();
    ImDrawList_AddRectFilled(dl, a, b, theme_with_alpha(g_theme.widget_dark, 0.95f), 4.0f * sc, 0);
    ImDrawList_AddRect(dl, a, b, fb && fb->select ? g_theme.sel : theme_with_alpha(g_theme.text_dim, 0.8f), 4.0f * sc,
                       (fb && fb->select ? 2.0f : 1.0f) * sc, 0);
    ImDrawList_AddText_Vec2(dl, V2(a.x + 4 * sc, a.y + 2 * sc), theme_with_alpha(g_theme.text, 0.85f), TR(it->label), NULL);
}

// Keys what an item changed (auto-keying) and makes the undo step.
static void item_commit(App* app, int rig, const FaceGuiItem* it) {
    Scene* s = &app->scene;
    if (app->autokey) {
        float frame = (float)s->frame_current;
        if (it->mode == FGM_PROP) {
            int p = rig_prop_find(s, rig, it->bone, it->prop);
            if (p >= 0) anim_key_prop(s, rig, it->bone, it->prop, s->rig.props[p].value, frame, s->layer_active);
        } else {
            const Armature* a = object_armature_c(s, &s->objects[rig]);
            int b = a ? armature_find_bone(a, it->bone) : -1;
            if (b >= 0) anim_key_bone(s, rig, b, frame, it->mode == FGM_JAW ? KEY_ROT : KEY_LOC, s->layer_active, 0);
        }
        app_anim_changed(app);
    }
    undo_push(app, N_("Controles faciais"));
}

static void draw_item(App* app, int rig, const FaceGuiItem* it, int index, ImVec2_c o, float bw, float bh) {
    Scene* s = &app->scene;
    ImDrawList* dl = igGetWindowDrawList();
    float sc = ui_s();
    ImVec2_c a = V2(o.x + it->x * bw, o.y + it->y * bh), b = V2(o.x + (it->x + it->w) * bw, o.y + (it->y + it->h) * bh);
    if (s_board_edit) {
        edit_item(app, rig, it, index, a, b, bw, bh);
        return;
    }
    float lh = igGetTextLineHeight();
    // the label above (sliders: inside)
    float x = 0.0f, y = 0.0f;
    face_gui_get(s, rig, it, &x, &y);
    igSetCursorScreenPos(a);
    igPushID_Int(index);
    igInvisibleButton("##fi", V2(fmaxf(b.x - a.x, 4.0f), fmaxf(b.y - a.y, 4.0f)), ImGuiButtonFlags_MouseButtonLeft);
    bool hot = igIsItemHovered(0), active = igIsItemActive();
    if (igIsItemActivated()) {
        s_drag = index;
        s_drag_moved = false;
    }
    ImGuiIO* io = igGetIO_Nil();
    if (active && s_drag == index) {
        float nx, ny;
        if (it->kind == FGUI_SLIDER) {
            nx = (io->MousePos.x - a.x) / fmaxf(b.x - a.x, 1.0f);
            ny = 0.0f;
        } else {
            nx = ((io->MousePos.x - a.x) / fmaxf(b.x - a.x, 1.0f)) * 2.0f - 1.0f;
            ny = 1.0f - ((io->MousePos.y - a.y) / fmaxf(b.y - a.y, 1.0f)) * 2.0f;
        }
        if (io->KeyCtrl) { // Ctrl snaps to tenths
            nx = roundf(nx * 10.0f) / 10.0f;
            ny = roundf(ny * 10.0f) / 10.0f;
        }
        if (fabsf(nx - x) > 1e-5f || fabsf(ny - y) > 1e-5f) {
            face_gui_set(s, rig, it, nx, ny);
            s_drag_moved = true;
            face_gui_get(s, rig, it, &x, &y);
        }
    }
    if (igIsItemDeactivated() && s_drag == index) {
        if (s_drag_moved) item_commit(app, rig, it);
        s_drag = -1;
    }
    if (hot && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left)) { // back to rest
        float rx = it->kind == FGUI_SLIDER ? (it->lo < 0.0f ? -it->lo / (it->hi - it->lo) : 0.0f) : 0.0f;
        face_gui_set(s, rig, it, rx, 0.0f);
        item_commit(app, rig, it);
    }
    if (hot) igSetTooltip("%s\n%s", TR(it->label), TR("Arraste o controle (Ctrl: passos de 0,1); duplo clique: volta ao repouso"));
    igPopID();
    ImU32 frame = hot || active ? g_theme.sel : theme_with_alpha(g_theme.text_dim, 0.8f);
    ImDrawList_AddRectFilled(dl, a, b, theme_with_alpha(g_theme.widget_dark, 0.95f), 4.0f * sc, 0);
    ImDrawList_AddRect(dl, a, b, frame, 4.0f * sc, 1.2f * sc, 0);
    if (it->kind == FGUI_SLIDER) {
        float fx = a.x + (b.x - a.x) * x;
        ImDrawList_AddRectFilled(dl, a, V2(fx, b.y), theme_with_alpha(g_theme.sel, 0.75f), 4.0f * sc, 0);
        char t[48];
        snprintf(t, sizeof t, "%s  %.2f", TR(it->label), it->lo + x * (it->hi - it->lo));
        ImDrawList_AddText_Vec2(dl, V2(a.x + 5 * sc, a.y + ((b.y - a.y) - lh) * 0.5f), g_theme.text, t, NULL);
        return;
    }
    // joystick: the cross, the knob
    ImVec2_c c = V2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    ImU32 cross = theme_with_alpha(g_theme.text_dim, 0.35f);
    ImDrawList_AddLine(dl, V2(a.x + 3 * sc, c.y), V2(b.x - 3 * sc, c.y), cross, 1.0f);
    ImDrawList_AddLine(dl, V2(c.x, a.y + 3 * sc), V2(c.x, b.y - 3 * sc), cross, 1.0f);
    ImVec2_c k = V2(c.x + x * (b.x - a.x) * 0.5f, c.y - y * (b.y - a.y) * 0.5f);
    float r = fmaxf(4.0f * sc, fminf(b.x - a.x, b.y - a.y) * 0.10f);
    ImDrawList_AddLine(dl, c, k, theme_with_alpha(g_theme.sel, 0.6f), 1.5f * sc);
    ImDrawList_AddCircleFilled(dl, k, r, active ? g_theme.text : g_theme.sel, 20);
    ImDrawList_AddText_Vec2(dl, V2(a.x + 4 * sc, a.y + 2 * sc), theme_with_alpha(g_theme.text, 0.85f), TR(it->label), NULL);
}

// The board's tools (any rig: an imported one gets its board from its own controls).
static void board_tools(App* app, const Armature* a) {
    float sc = ui_s();
    if (ui_button(TR("Detectar do rig"), ICON_NONE, 0)) app_face_board_detect(app);
    ui_tooltip(TR("Os controles visíveis sob a cabeça entram no quadro, no lugar em que estão no rosto (vistos de frente)"), -1);
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Adicionar selecionados"), ICON_ADD, 0)) app_face_board_add_selected(app);
    ui_tooltip(TR("Os ossos selecionados no Modo Pose entram no quadro"), -1);
    if (a && a->face_board_count) {
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Remover"), ICON_TRASH, 0)) app_face_board_remove(app);
        ui_tooltip(TR("Tirar do quadro os itens selecionados"), -1);
    }
}

// The character's front silhouette behind the rigger's board, in the board's own mapping (face_board_layout: the box of
// the controls' heads spans 0.08..0.92 of the width and 0.06..0.92 of the height), clipped to the board. False without a
// rigger's board, a silhouette or the picker's option (Armature.picker_no_sil): the plain face outline then.
static bool board_silhouette(App* app, int rig, const Armature* a, ImDrawList* dl, ImVec2_c o, float bw, float bh) {
    if (!a || a->face_board_count <= 0 || a->picker_no_sil) return false;
    float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
    for (int i = 0; i < a->face_board_count; i++) {
        int b = armature_find_bone(a, a->face_board[i].bone);
        if (b < 0) continue;
        vec3 hp = a->bones[b].head;
        x0 = fminf(x0, hp.x), x1 = fmaxf(x1, hp.x), z0 = fminf(z0, hp.z), z1 = fmaxf(z1, hp.z);
    }
    if (!(x1 > x0) || !(z1 > z0)) return false;
    const PickerSil* sil = ui_picker_silhouette(app, rig, PICKER_FRONT);
    if (!sil) return false;
    float kx = bw * 0.84f / (x1 - x0), ky = bh * 0.86f / (z1 - z0);
    const float* c = a->picker_sil_color;
    ImU32 col = c[3] > 0.0f ? COL32((int)(c[0] * 255), (int)(c[1] * 255), (int)(c[2] * 255), (int)(c[3] * 255))
                            : theme_with_alpha(g_theme.text_dim, 0.14f);
    ImDrawList_PushClipRect(dl, o, V2(o.x + bw, o.y + bh), true);
    for (int i = 0; i < sil->nspan; i++) {
        const int* sp = &sil->spans[i * 3];
        float ua = sil->u0 + (float)sp[1] * sil->cell, ub = sil->u0 + (float)(sp[2] + 1) * sil->cell;
        float va = sil->v0 + (float)sp[0] * sil->cell, vb = va + sil->cell;
        float px0 = o.x + bw * 0.08f + (ua - x0) * kx, px1 = o.x + bw * 0.08f + (ub - x0) * kx;
        float py0 = o.y + bh * 0.06f + (z1 - vb) * ky, py1 = o.y + bh * 0.06f + (z1 - va) * ky;
        if (px1 < o.x || px0 > o.x + bw || py1 < o.y || py0 > o.y + bh) continue;
        ImDrawList_AddRectFilled(dl, V2(px0, py0), V2(px1, py1 + 0.5f), col, 0, 0);
    }
    ImDrawList_PopClipRect(dl);
    return true;
}

static void board_rig(App* app, float w, float h) {
    Scene* s = &app->scene;
    int rig = app_face_board_rig(app);
    const Armature* a = rig >= 0 ? object_armature_c(s, &s->objects[rig]) : NULL;
    FaceGuiItem items[TL_FACE_BOARD_MAX];
    int n = a ? face_gui_build(a, items, TL_FACE_BOARD_MAX) : 0;
    float sc = ui_s();
    if (a && (n == 0 || a->face_board_count > 0 || s_board_edit)) { // the rigger's board: built from any rig
        if (igCheckbox(TR("Editar"), &s_board_edit) && !s_board_edit) s_drag = -1;
        ui_tooltip(TR("Montar o quadro: detectar, adicionar, mover e remover controles"), -1);
        if (s_board_edit || n == 0) {
            igSameLine(0, 8 * sc);
            board_tools(app, a);
        }
        h -= igGetFrameHeightWithSpacing();
    }
    if (!n) {
        igTextWrapped("%s", a ? TR("Este rig ainda não tem quadro do rosto: Detectar do rig pega os controles sob a cabeça, ou "
                                   "selecione os controles no Modo Pose e use Adicionar selecionados.")
                              : TR("Selecione um rig (ou gere um com rosto: Adicionar > Armature > Humano com rosto > Gerar "
                                   "rig): os controles do rosto aparecem aqui como joysticks e sliders."));
        return;
    }
    // the board keeps the face's proportions, centered
    float bh = fminf(h - 8 * sc, w * 1.3f), bw = bh / 1.3f;
    if (bw > w - 8 * sc) {
        bw = w - 8 * sc;
        bh = bw * 1.3f;
    }
    ImVec2_c p = igGetCursorScreenPos();
    ImVec2_c o = V2(p.x + (w - bw) * 0.5f, p.y + 4 * sc);
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, o, V2(o.x + bw, o.y + bh), theme_with_alpha(g_theme.panel_bg, 1.0f), 8 * sc, 0);
    if (!board_silhouette(app, rig, a, dl, o, bw, bh)) // the rigger's board: the head as it is (sugestão #101)
        ImDrawList_AddEllipse(dl, V2(o.x + bw * 0.5f, o.y + bh * 0.47f), V2(bw * 0.47f, bh * 0.49f),
                              theme_with_alpha(g_theme.text_dim, 0.18f), 0.0f, 48, 2.0f * sc);
    for (int i = 0; i < n; i++) draw_item(app, rig, &items[i], i, o, bw, bh);
    igSetCursorScreenPos(V2(p.x, o.y + bh + 6 * sc));
    float bw2 = (w - 12 * sc) / 2.0f;
    if (ui_button(TR("Zerar o rosto"), ICON_NONE, bw2)) {
        face_pose_reset(s, rig);
        scene_update_world(s);
        undo_push(app, N_("Controles faciais"));
    }
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Inserir keyframe"), ICON_KEYFRAME, bw2)) { // every face control at the current frame
        Armature* ra = object_armature(s, &s->objects[rig]);
        for (int i = 0; i < n; i++) {
            if (items[i].mode == FGM_PROP) {
                int pi = rig_prop_find(s, rig, items[i].bone, items[i].prop);
                if (pi >= 0)
                    anim_key_prop(s, rig, items[i].bone, items[i].prop, s->rig.props[pi].value, (float)s->frame_current,
                                  s->layer_active);
            } else {
                int b = armature_find_bone(ra, items[i].bone);
                if (b >= 0)
                    anim_key_bone(s, rig, b, (float)s->frame_current, items[i].mode == FGM_JAW ? KEY_ROT : KEY_LOC,
                                  s->layer_active, 0);
            }
        }
        app_anim_changed(app);
        undo_push(app, N_("Inserir keyframe"));
    }
}

// The ARKit keys of the face mesh as sliders, by region (the driving property when it has one, else the key's value).
static void board_keys(App* app) {
    Scene* s = &app->scene;
    int mesh = app_face_mesh(app, app_face_rig(app));
    if (mesh < 0 && s->active >= 0 && s->objects[s->active].type == OBJ_MESH) mesh = s->active;
    Mesh* m = mesh >= 0 ? &s->meshes[s->objects[mesh].mesh] : NULL;
    int found = 0;
    static const struct { const char* title; const char* prefix; } groups[] = {
        { N_("Olhos"), "eye" }, { N_("Mandíbula"), "jaw" }, { N_("Boca"), "mouth" }, { N_("Sobrancelhas"), "brow" },
        { N_("Bochechas"), "cheek" }, { N_("Nariz"), "nose" }, { N_("Língua"), "tongue" },
    };
    for (int g = 0; m && m->sk && g < 7; g++) {
        bool title = false;
        for (int i = 0; i < FACE_ARKIT_COUNT; i++) {
            const char* name = face_arkit_name(i);
            if (strncmp(name, groups[g].prefix, strlen(groups[g].prefix)) != 0) continue;
            int k = shapekey_find(m, name);
            if (k < 0) continue;
            if (!title) igSeparatorText(TR(groups[g].title));
            title = true;
            found++;
            igPushID_Int(i);
            int pi = rig_prop_find(s, mesh, "", name);
            float v = pi >= 0 ? s->rig.props[pi].value : m->sk->keys[k].value;
            if (pi >= 0) ui_next_hard_range(s->rig.props[pi].min, s->rig.props[pi].max); // typed: the property's own limits
            if (ui_prop_slider_float(name, &v, 0.0f, 1.0f, "%.2f")) {
                if (pi >= 0) s->rig.props[pi].value = rig_prop_clamp(&s->rig.props[pi], v);
                else shapekey_set_value(m, k, v);
                scene_update_world(s);
            }
            if (ui_prop_edited()) {
                if (app->autokey && pi >= 0) anim_key_prop(s, mesh, "", name, s->rig.props[pi].value, (float)s->frame_current, s->layer_active);
                undo_push(app, N_("Shape key ARKit"));
            }
            igPopID();
        }
    }
    if (!found)
        igTextWrapped("%s", TR("A malha selecionada não tem as shape keys ARKit. Gere-as no painel lateral > Rosto > Gerar shape keys ARKit."));
}

void ui_draw_face_controls(App* app, float x, float y, float w, float h) {
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoTitleBar;
    if (!ui_area_begin(TR("Controles faciais"), "face_controls", x, y, w, h, wf)) {
        ui_area_end();
        return;
    }
    float sc = ui_s();
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    static const char* const tabs[2] = { N_("Rig"), N_("Shape keys ARKit") };
    for (int t = 0; t < 2; t++) {
        if (t) igSameLine(0, 2 * sc);
        if (igSelectable_Bool(TR(tabs[t]), s_board_tab == t, 0, V2(igCalcTextSize(TR(tabs[t]), NULL, false, -1).x + 10 * sc, 0)))
            s_board_tab = t;
    }
    igSeparator();
    ImVec2_c avail = igGetContentRegionAvail();
    if (s_board_tab == 0) board_rig(app, avail.x, avail.y - igGetFrameHeightWithSpacing() - 8 * sc);
    else board_keys(app);
    ui_area_end();
}

// ---------------------------------------------------------------------------
// The face tools
// ---------------------------------------------------------------------------

static bool s_drivers = true;
static int s_axis;
static float s_angle_deg = 30.0f;
static int s_preview = -1;

static void face_tools(App* app) {
    Scene* s = &app->scene;
    float sc = ui_s();
    int meta = app_face_meta(app), rig = app_face_rig(app);
    const Armature* ma = meta >= 0 ? object_armature_c(s, &s->objects[meta]) : NULL;
    float w2 = (igGetContentRegionAvail().x - 4 * sc) * 0.5f;
    igSeparatorText(TR("Guias do rosto (meta-rig)"));
    if (!ma) {
        igTextWrapped("%s", TR("Selecione o meta-rig (Adicionar > Armature > Humano com rosto ou Rosto)."));
    } else if (!metarig_has_face(ma)) {
        if (ui_button(TR("Adicionar guias do rosto"), ICON_RIG_FACE, -1.0f)) app_face_add_guides(app);
        ui_tooltip(TR("Pálpebras, lábios, mandíbula, língua, sobrancelhas, bochechas e nariz sob o osso head do meta-rig"), -1);
    } else {
        const FaceMarkState* fm = app_face_marks();
        if (fm->active) {
            int lm = face_mark_order(fm->step);
            igTextWrapped(TR("Clique em %s: %s (%d de %d)"), TR(face_landmark_name(lm)), TR(face_landmark_hint(lm)), fm->step + 1,
                          FL_COUNT);
            if (ui_button(TR("Cancelar"), ICON_CLOSE, -1.0f)) app_face_marks_cancel(app);
        } else {
            if (ui_button(TR("Colocar pelos marcadores"), ICON_FACE_MARKER, -1.0f)) app_face_marks_begin(app);
            ui_tooltip(TR("Clique em 13 pontos da malha do rosto (queixo, cantos da boca e dos olhos...): todas as guias se "
                          "ajustam a eles e as da pele grudam na superfície"),
                       -1);
        }
        if (ui_button(TR("Espelhar guias (E -> D)"), ICON_MIRROR_X, w2)) app_face_mirror_guides(app);
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Gerar rig"), ICON_ARMATURE, w2)) app_autorig_generate(app);
    }
    igSeparatorText(TR("Pesos e shape keys (rig gerado)"));
    if (rig < 0) {
        igTextWrapped("%s", TR("Gere o rig: os pesos do rosto, as shape keys ARKit e as corretivas usam o rig gerado e a malha."));
        return;
    }
    int mesh = app_face_mesh(app, rig);
    igText("%s %s", TR("Malha:"), mesh >= 0 ? s->objects[mesh].name : TR("(selecione a malha do rosto)"));
    if (ui_button(TR("Pesos do rosto"), ICON_VGROUP, w2)) app_face_weights(app);
    ui_tooltip(TR("Pesos dos ossos DEF do rosto pela distância, com os lábios e as pálpebras de cima e de baixo separados"), -1);
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Espelhar pesos"), ICON_MIRROR_X, w2)) app_face_mirror_weights(app);
    ui_tooltip(TR("Espelhar grupos de vértices: os vértices da direita recebem os pesos do lado esquerdo (.L -> .R)"), -1);
    if (ui_button(TR("Gerar shape keys ARKit"), ICON_FACE_KEYS, -1.0f)) app_face_bake_arkit(app, s_drivers);
    ui_tooltip(TR("As 52 shape keys do ARKit (FACS) a partir das poses do rig do rosto, com valor 0"), -1);
    igCheckbox(TR("Com drivers (uma propriedade por shape key)"), &s_drivers);
    // preview an ARKit pose on the rig
    const char* cur = s_preview >= 0 ? face_arkit_name(s_preview) : TR("(repouso)");
    igSetNextItemWidth(-1.0f);
    if (igBeginCombo("##arkitpose", cur, 0)) {
        if (igSelectable_Bool(TR("(repouso)"), s_preview < 0, 0, V2(0, 0))) {
            s_preview = -1;
            face_pose_reset(s, rig);
            scene_update_world(s);
        }
        for (int i = 0; i < FACE_ARKIT_COUNT; i++)
            if (igSelectable_Bool(face_arkit_name(i), s_preview == i, 0, V2(0, 0))) {
                s_preview = i;
                face_pose_reset(s, rig);
                face_arkit_pose(s, rig, i);
                scene_update_world(s);
            }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR("Mostra uma pose do ARKit no rig (as que serão gravadas nas shape keys)"));
    // a corrective driven by the active bone
    igSeparatorText(TR("Corretiva"));
    const Armature* ra = object_armature_c(s, &s->objects[rig]);
    const char* bone = ra && ra->active >= 0 ? ra->bones[ra->active].name : NULL;
    igText("%s %s", TR("Osso:"), bone ? bone : TR("(o osso ativo no Modo Pose)"));
    const char* axes[3] = { "X", "Y", "Z" };
    igSetNextItemWidth(w2);
    igCombo_Str_arr("##corr_axis", &s_axis, axes, 3, -1);
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(w2);
    igDragFloat("##corr_angle", &s_angle_deg, 0.5f, -180.0f, 180.0f, "%.0f°", 0);
    igBeginDisabled(!bone || mesh < 0);
    if (ui_button(TR("Adicionar corretiva"), ICON_ADD, -1.0f) && bone)
        app_face_corrective(app, bone, s_axis, s_angle_deg * 3.14159265f / 180.0f);
    igEndDisabled();
    ui_tooltip(TR("Uma shape key vazia dirigida pela rotação do osso: 0 em repouso, 1 no ângulo. Esculpa-a no Modo Edição."), -1);
}

void ui_face_sidebar_body(App* app) {
    igTextUnformatted(TR("Rig facial"), NULL);
    face_tools(app);
}

void ui_face_armature_panel(App* app, int obj, Armature* a) {
    (void)obj;
    (void)a;
    if (ui_panel_begin("face_tools", TR("Rosto"), false, NULL)) face_tools(app);
    ui_panel_end();
}

// The markers being placed: the ones clicked and the one asked next (at the top of the view).
void ui_face_viewport(App* app, ImDrawList* dl) {
    const FaceMarkState* fm = app_face_marks();
    if (!fm->active) return;
    float sc = ui_s();
    View3D* v = &app->view;
    for (int i = 0; i < FL_COUNT; i++) {
        if (!fm->have[i]) continue;
        float sx, sy;
        if (!view3d_project(v, fm->hit_world[i], &sx, &sy)) continue;
        ImDrawList_AddCircleFilled(dl, V2(sx, sy), 4.5f * sc, g_theme.sel, 16);
        ImDrawList_AddCircle(dl, V2(sx, sy), 6.0f * sc, COL32(0, 0, 0, 200), 16, 1.5f * sc);
        ImDrawList_AddText_Vec2(dl, V2(sx + 8 * sc, sy - 8 * sc), g_theme.viewport_text, TR(face_landmark_name(i)), NULL);
    }
    int lm = face_mark_order(fm->step);
    char t[256];
    snprintf(t, sizeof t, TR("Marcador %d de %d: %s — %s   (Backspace volta, Esc cancela)"), fm->step + 1, FL_COUNT,
             TR(face_landmark_name(lm)), TR(face_landmark_hint(lm)));
    ImVec2_c ts = igCalcTextSize(t, NULL, false, -1);
    float x0 = v->x + (v->w - ts.x) * 0.5f, y0 = v->y + 54 * sc;
    ImDrawList_AddRectFilled(dl, V2(x0 - 10 * sc, y0 - 5 * sc), V2(x0 + ts.x + 10 * sc, y0 + ts.y + 5 * sc),
                             COL32(20, 20, 20, 210), 6 * sc, 0);
    ImDrawList_AddText_Vec2(dl, V2(x0, y0), COL32(255, 255, 255, 255), t, NULL);
}
