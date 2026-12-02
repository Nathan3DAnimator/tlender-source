// Rigging and animation panels: the animation layers editor (Maya's), the character picker with the pose library,
// the Bone Constraints tab, bone colors / shapes / locks / collections, the object's actions and AnimGraph, the K and
// Pose menus, and the viewport overlays (motion paths, onion skin of armatures, the pose slider).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animgraph.h"
#include "platform.h"
#include "autorig.h"
#include "constraint_stack.h"
#include "duplicate.h"
#include "bone_shape.h"
#include "picker.h"
#include "type_icons.h"
#include "app_assets.h"
#include "app_animtl.h"
#include "anim_trail.h"
#include "anim_ui.h"
#include "ui.h"
#include "ui_anim_visual.h"
#include "rig_panel.h"
#include "movieclip.h"

static const ImGuiWindowFlags AREA_WINDOW = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus;

static ImU32 rgb_u32(const float* c, float a) { return igColorConvertFloat4ToU32(V4(c[0], c[1], c[2], a)); }

// ---------------------------------------------------------------------------
// Animation layers
// ---------------------------------------------------------------------------

void ui_draw_anim_layers(App* app, float x, float y, float w, float h) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    if (!ui_area_begin(TR("Camadas de animação"), "animlayers", x, y, w, h, AREA_WINDOW)) {
        ui_area_end();
        return;
    }
    app->layers_hovered |= igIsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    ui_area_header(app, TR("Camadas de animação"));
    // Toolbar: new additive / override layer (from the selection), delete, move, merge, extract.
    if (ui_icon_button("##ladd", ICON_ADD, false, NULL)) app_layer_add(app, LAYER_ADDITIVE);
    ui_tooltip(TR("Nova camada aditiva com os objetos selecionados (soma deslocamentos à animação de baixo)"), -1);
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Override"), ICON_ANIM_LAYERS, 0)) app_layer_add(app, LAYER_OVERRIDE);
    ui_tooltip(TR("Nova camada override com os objetos selecionados (substitui a animação de baixo pelo peso)"), -1);
    igSameLine(0, 2 * sc);
    int act = s->layer_active;
    igBeginDisabled(act <= 0);
    if (ui_icon_button("##ldel", ICON_TRASH, false, NULL)) app_layer_remove(app, act);
    ui_tooltip(TR("Excluir a camada ativa"), -1);
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Mesclar"), ICON_NONE, 0)) app_layer_merge_down(app, act);
    ui_tooltip(TR("Mesclar a camada ativa na de baixo (o resultado fica nas keys das duas)"), -1);
    igEndDisabled();
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Extrair"), ICON_NONE, 0)) app_layer_extract(app);
    ui_tooltip(TR("Move as curvas da seleção (objetos ou ossos selecionados) da camada ativa para uma camada nova"), -1);
    igSpacing();

    // The stack, top to bottom (Maya lists the base layer last).
    float row_h = igGetFrameHeight() + 6 * sc;
    for (int l = s->layer_count - 1; l >= 0; l--) {
        AnimLayer* L = &s->layers[l];
        igPushID_Int(l);
        ImVec2_c p = igGetCursorScreenPos();
        float rw = igGetContentRegionAvail().x;
        ImDrawList* dl = igGetWindowDrawList();
        bool is_active = l == act;
        ImDrawList_AddRectFilled(dl, p, V2(p.x + rw, p.y + row_h), is_active ? g_theme.row_active : g_theme.row_alt, 3 * sc, 0);
        ImDrawList_AddRectFilled(dl, V2(p.x, p.y), V2(p.x + 5 * sc, p.y + row_h), rgb_u32(L->color, 1), 2 * sc, 0);
        igSetCursorScreenPos(V2(p.x + 10 * sc, p.y + 3 * sc));
        // Name (click: active; double click: rename)
        char name[TL_LAYER_NAME_LEN];
        snprintf(name, sizeof name, "%s", L->name);
        float name_w = fmaxf(60 * sc, rw * 0.32f);
        if (igSelectable_Bool(L->name, false, ImGuiSelectableFlags_AllowDoubleClick, V2(name_w, igGetFrameHeight()))) {
            s->layer_active = l;
            app_anim_changed(app);
        }
        char new_name[TL_LAYER_NAME_LEN];
        if (ui_rename_item(L->name, new_name, sizeof new_name, false, 0.0f) && new_name[0]) {
            snprintf(L->name, sizeof L->name, "%s", new_name);
            undo_push(app, N_("Renomear camada"));
        }
        igSameLine(0, 6 * sc);
        // Mute / solo / lock (Maya's M S L buttons)
        struct {
            bool* v;
            const char* label;
            const char* tip;
        } toggles[3] = { { &L->mute, "M", N_("Silenciar: a camada não conta") },
                         { &L->solo, "S", N_("Solo: só as camadas em solo (e a base) contam") },
                         { &L->lock, "L", N_("Travar: não recebe keyframes") } };
        for (int t = 0; t < 3; t++) {
            if (l == 0 && t < 2) continue; // the base layer always plays
            bool on = *toggles[t].v;
            if (on) igPushStyleColor_U32(ImGuiCol_Button, t == 0 ? COL32(150, 60, 60, 255) : t == 1 ? COL32(170, 140, 40, 255)
                                                                                             : COL32(80, 80, 150, 255));
            if (igButton(toggles[t].label, V2(igGetFrameHeight(), 0))) {
                *toggles[t].v = !on;
                app_anim_changed(app);
                undo_push(app, N_("Opções da camada"));
            }
            if (on) igPopStyleColor(1);
            ui_tooltip(TR(toggles[t].tip), -1);
            igSameLine(0, 2 * sc);
        }
        if (l > 0) {
            // Weight with its key button (Maya keys the layer weight)
            float wv = anim_layer_weight(s, l, (float)s->frame_current);
            bool keyed = fcurve_find_key(&L->weight_curve, (float)s->frame_current) >= 0;
            igSetNextItemWidth(fmaxf(50 * sc, rw - name_w - 5 * igGetFrameHeight() - 70 * sc));
            if (L->weight_curve.count) L->weight = wv;
            if (keyed) igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.62f, 0.55f, 0.17f, 1.0f));
            else if (L->weight_curve.count) igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.27f, 0.46f, 0.22f, 1.0f));
            if (ui_slider_float("##w", &L->weight, 0.0f, 1.0f, TR("Peso %.2f"))) {
                if (L->weight_curve.count && app->autokey) anim_layer_key_weight(s, l, (float)s->frame_current);
                app_anim_changed(app);
            }
            if (keyed || L->weight_curve.count) igPopStyleColor(1);
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Peso da camada"));
            igSameLine(0, 2 * sc);
            if (ui_icon_button("##wkey", keyed ? ICON_KEYFRAME_FILLED : ICON_KEYFRAME, keyed, NULL)) {
                if (keyed) fcurve_delete_key(&L->weight_curve, fcurve_find_key(&L->weight_curve, (float)s->frame_current));
                else anim_layer_key_weight(s, l, (float)s->frame_current);
                app_anim_changed(app);
                undo_push(app, N_("Keyframe do peso da camada"));
            }
            ui_tooltip(TR("Keyframe do peso neste quadro (o peso da camada é animável)"), -1);
        } else {
            igTextDisabled(TR("(base)"));
        }
        igSetCursorScreenPos(V2(p.x, p.y + row_h + 2 * sc));
        igDummy(V2(rw, 0));
        igPopID();
    }

    // The active layer's settings
    if (act >= 0 && act < s->layer_count) {
        AnimLayer* L = &s->layers[act];
        igSeparatorText(L->name);
        if (act > 0) {
            static const char* modes[LAYER_MODE_COUNT] = { N_("Aditiva"), N_("Override (mistura com as de baixo)"),
                                                           N_("Override (mistura com o repouso)") };
            const char* items[LAYER_MODE_COUNT];
            for (int i = 0; i < LAYER_MODE_COUNT; i++) items[i] = TR(modes[i]);
            if (ui_prop_combo(TR("Modo"), &L->mode, items, LAYER_MODE_COUNT)) {
                app_anim_changed(app);
                undo_push(app, N_("Modo da camada"));
            }
            const char* rot[2] = { TR("Por componente"), TR("Por camada (quatérnio)") };
            if (ui_prop_combo(TR("Rotação dos ossos"), &L->rot_mode, rot, 2)) {
                app_anim_changed(app);
                undo_push(app, N_("Modo da camada"));
            }
            const char* scl[2] = { TR("Multiplicar"), TR("Somar") };
            if (ui_prop_combo(TR("Escala"), &L->scale_mode, scl, 2)) {
                app_anim_changed(app);
                undo_push(app, N_("Modo da camada"));
            }
        }
        if (ui_prop_color(TR("Cor"), L->color)) undo_push(app, N_("Cor da camada"));
        if (act > 0 && ui_prop_check(TR("Fantasma (onion skin)"), &L->ghost)) undo_push(app, N_("Opções da camada"));
        int members = 0;
        for (int i = 0; i < s->object_count; i++) members += anim_layer_has_member(s, act, i) ? 1 : 0;
        igText(TR("Membros: %d objeto(s)"), members);
        if (ui_button(TR("Adicionar selecionados"), ICON_ADD, 0)) app_layer_members(app, act, true);
        igSameLine(0, 4 * sc);
        igBeginDisabled(act == 0);
        if (ui_button(TR("Remover selecionados"), ICON_CLOSE, 0)) app_layer_members(app, act, false);
        igEndDisabled();
        if (ui_button(TR("Selecionar membros"), ICON_NONE, 0)) app_layer_select_members(app, act);
        igSameLine(0, 4 * sc);
        igBeginDisabled(act == 0);
        if (ui_icon_button("##lup", ICON_DISCLOSURE_DOWN, false, NULL)) {
            anim_layer_move(s, act, 1);
            app_anim_changed(app);
            undo_push(app, N_("Mover camada"));
        }
        ui_tooltip(TR("Subir a camada"), -1);
        igSameLine(0, 2 * sc);
        if (ui_icon_button("##ldown", ICON_DISCLOSURE_RIGHT, false, NULL)) {
            anim_layer_move(s, act, -1);
            app_anim_changed(app);
            undo_push(app, N_("Mover camada"));
        }
        ui_tooltip(TR("Descer a camada"), -1);
        igEndDisabled();
    }
    ui_area_end();
}

// ---------------------------------------------------------------------------
// Character picker and pose library
// ---------------------------------------------------------------------------

typedef struct PickerState {
    int area;
    int view;          // 0 front (X/Z), 1 side (Y/Z)
    float blend;       // pose library: how much of the pose
    bool flipped;
    char new_pose[TL_ACTION_NAME_LEN];
    bool edit;         // the rigger edits the layout (Armature.picker)
    int drag;          // editing: the button being dragged (the selected ones move with it), -1
    int resize;        // editing: the button whose corner is dragged, -1
    int active;        // editing: the button the properties show, -1
    bool boxing, moved; // editing: a box selection; the drag moved something
    bool snap;         // editing: positions and sizes snap to the grid
    ImVec2_c box0;     // the box's first corner (screen)
    float grab[2];     // editing: the mouse at the drag's start (layout units)
    float fit[3];      // the fit while dragging (scale, middle u, v): the view holds still under the mouse
    float vzoom, vpx, vpy; // the user's zoom (0: 1) and pan (pixels) over the fit: wheel, middle button, Home
} PickerState;

// The character's silhouette behind the picker (picker_sil.c), one per view, made again when the meshes or the objects
// move (picker_sil_key).
static PickerSil s_sil[PICKER_VIEWS];
static int s_sil_obj[PICKER_VIEWS] = { -1, -1 };

const PickerSil* ui_picker_silhouette(App* app, int obj, int view) {
    if (view < 0 || view >= PICKER_VIEWS) return NULL;
    uint64_t key = picker_sil_key(&app->scene, obj);
    PickerSil* p = &s_sil[view];
    if (s_sil_obj[view] != obj || p->key != key) {
        picker_sil_build(&app->scene, obj, view, 180, p);
        p->key = key; // also when it failed: not again every frame
        s_sil_obj[view] = obj;
    }
    return p->nspan > 0 ? p : NULL;
}

static ImU32 picker_sil_color(const Armature* a) {
    const float* c = a->picker_sil_color;
    return c[3] > 0.0f ? COL32((int)(c[0] * 255), (int)(c[1] * 255), (int)(c[2] * 255), (int)(c[3] * 255)) : COL32(255, 255, 255, 24);
}

// The silhouette in canvas pixels: the layout point (u, v) shows at (cx + (u - mu) k sign, cy - (v - mv) k).
static void picker_draw_sil(ImDrawList* dl, const Armature* a, const PickerSil* sil, float cx, float cy, float k, float sign,
                            float mu, float mv) {
    if (!sil || a->picker_no_sil) return;
    ImU32 col = picker_sil_color(a);
    for (int i = 0; i < sil->nspan; i++) {
        const int* sp = &sil->spans[i * 3];
        float ua = sil->u0 + (float)sp[1] * sil->cell, ub = sil->u0 + (float)(sp[2] + 1) * sil->cell;
        float va = sil->v0 + (float)sp[0] * sil->cell, vb = va + sil->cell;
        float x0 = cx + (ua - mu) * k * sign, x1 = cx + (ub - mu) * k * sign;
        float y0 = cy - (vb - mv) * k, y1 = cy - (va - mv) * k;
        ImDrawList_AddRectFilled(dl, V2(fminf(x0, x1), y0), V2(fmaxf(x0, x1), y1 + 0.5f), col, 0, 0);
    }
}

// A thin line from a button to the bone it moves (the bone's middle at rest) and a dot there, when they're apart.
static void picker_draw_link(ImDrawList* dl, const Bone* b, int view, ImVec2_c c, float r, ImU32 col, float cx, float cy,
                             float k, float sign, float mu, float mv, float sc) {
    vec3 mid = v3_scale(v3_add(b->head, b->tail), 0.5f);
    float u = view == PICKER_SIDE ? mid.y : mid.x;
    ImVec2_c t = V2(cx + (u - mu) * k * sign, cy - (mid.z - mv) * k);
    float dx = t.x - c.x, dy = t.y - c.y, d = sqrtf(dx * dx + dy * dy);
    if (d <= r + 3.0f * sc) return;
    ImU32 lc = theme_with_alpha(col, 0.4f);
    ImDrawList_AddLine(dl, V2(c.x + dx / d * r, c.y + dy / d * r), t, lc, 1.0f * sc);
    ImDrawList_AddCircleFilled(dl, t, 2.0f * sc, lc, 8);
}

static float* s_drag_start; // editing: the moved buttons' centers (and sizes) at the drag's start
static int s_drag_cap;

static PickerState s_pickers[8];
static int s_picker_count;

static PickerState* picker_state(int area) {
    for (int i = 0; i < s_picker_count; i++)
        if (s_pickers[i].area == area) return &s_pickers[i];
    int i = s_picker_count < 8 ? s_picker_count++ : 7;
    memset(&s_pickers[i], 0, sizeof s_pickers[i]);
    s_pickers[i].area = area;
    s_pickers[i].blend = 1.0f;
    s_pickers[i].drag = s_pickers[i].resize = s_pickers[i].active = -1;
    s_pickers[i].snap = true;
    snprintf(s_pickers[i].new_pose, sizeof s_pickers[i].new_pose, "Pose");
    return &s_pickers[i];
}

// The armature object the picker shows: the posed one, the active armature, or the active mesh's.
static int picker_object(App* app) {
    Scene* s = &app->scene;
    if (app->mode == MODE_POSE && app->edit_object >= 0) return app->edit_object;
    if (s->active < 0 || s->active >= s->object_count) return -1;
    const Object* o = &s->objects[s->active];
    if (o->type == OBJ_ARMATURE) return s->active;
    if (o->type == OBJ_MESH) return object_deform_armature(s, o);
    return -1;
}

// A bone's side color like the classic pickers: left blue, right red, center yellow (or its own colors).
static ImU32 picker_color(const Bone* b, bool sel) {
    float n[3], se[3], ac[3];
    if (bone_display_colors(b, true, n, se, ac)) return rgb_u32(sel ? ac : se, 1.0f);
    char m[TL_BONE_NAME_LEN];
    bone_mirror_name(b->name, m, sizeof m);
    bool side = strcmp(m, b->name) != 0;
    // The left side's name is the one whose L / Left the mirror turned into R / Right.
    bool left = false;
    for (size_t i = 0; side && b->name[i] && m[i]; i++)
        if (b->name[i] != m[i]) {
            left = b->name[i] == 'L' || b->name[i] == 'l' || b->name[i] == 'E' || b->name[i] == 'e';
            break;
        }
    ImU32 c = !side ? COL32(225, 195, 70, 255) : left ? COL32(70, 140, 235, 255) : COL32(225, 80, 80, 255);
    return sel ? COL32(255, 255, 255, 255) : c;
}

// A generated rig's control in the picker: its button (Bone.picker, front view) or, from the side, its middle.
static vec3 picker_point(const Bone* b, int view) {
    if (view == 0) return v3(b->picker[0], 0.0f, b->picker[1]);
    return v3_scale(v3_add(b->head, b->tail), 0.5f);
}

// Its button size: masters and IK controls bigger, fingers and tweaks smaller.
static float picker_size(const Bone* b) {
    switch (b->rig_kind) {
    case RK_ROOT: return 1.8f;
    case RK_MASTER: return 1.6f;
    case RK_IK_CTRL: return b->rig_mtype == RMOD_FINGER ? 0.8f : 1.4f;
    case RK_POLE: return 0.9f;
    case RK_TWEAK: return 0.8f;
    case RK_FK: return b->rig_mtype == RMOD_FINGER ? 0.7f : 1.1f;
    default: return 1.0f;
    }
}

// --- The rigger's layout (Armature.picker, picker.h) ---

// A button's bones: whether any is selected, the active one is among them, and the first that exists.
static int pbutton_bones(const Armature* a, const PickerButton* p, bool* any_sel, bool* active) {
    *any_sel = *active = false;
    int first = -1, n = picker_button_bone_count(p);
    char name[TL_BONE_NAME_LEN];
    for (int i = 0; i < n; i++) {
        if (!picker_button_bone(p, i, name)) continue;
        int b = armature_find_bone(a, name);
        if (b < 0) continue;
        if (first < 0) first = b;
        *any_sel |= a->bones[b].select;
        *active |= b == a->active;
    }
    return first;
}

static ImU32 pbutton_color(const Armature* a, const PickerButton* p, int first, bool sel) {
    if (p->own_color) {
        if (!sel) return rgb_u32(p->color, 1.0f);
        float c[3] = { 0.5f + p->color[0] * 0.5f, 0.5f + p->color[1] * 0.5f, 0.5f + p->color[2] * 0.5f };
        return rgb_u32(c, 1.0f);
    }
    return first >= 0 ? picker_color(&a->bones[first], sel) : COL32(110, 110, 110, 255);
}

// The default size of a new button: about what the automatic layout gives a control.
static void pbutton_default_size(const Armature* a, int view, float* w, float* h) {
    float x0, y0, x1, y1;
    float extent = picker_bounds(a, view, &x0, &y0, &x1, &y1) ? fmaxf(x1 - x0, y1 - y0) : 1.0f;
    *w = 0.03f * fmaxf(extent, 0.1f);
    *h = *w * 0.7f;
}

// A selected bone's place in a view (where the automatic layout puts it).
static bool selected_bones_center(const Armature* a, int view, float* x, float* y) {
    float sx = 0, sy = 0;
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bn = &a->bones[b];
        if (!bn->select) continue;
        vec3 m = v3_scale(v3_add(bn->head, bn->tail), 0.5f);
        bool front = view == PICKER_FRONT;
        sx += front && a->autorig_rig && bn->rig_role == RROLE_CTRL ? bn->picker[0] : front ? m.x : m.y;
        sy += front && a->autorig_rig && bn->rig_role == RROLE_CTRL ? bn->picker[1] : m.z;
        n++;
    }
    if (!n) return false;
    *x = sx / n;
    *y = sy / n;
    return true;
}

// Adds buttons for the selected bones: one for all of them, or one each; a label when none is selected.
static void picker_add_buttons(App* app, Armature* a, PickerState* ps, bool each, bool label) {
    float w, h, cx = ps->fit[1], cy = ps->fit[2];
    pbutton_default_size(a, ps->view, &w, &h);
    picker_select_all(a, ps->view, false);
    int added = 0;
    if (label) {
        int k = picker_add(a, ps->view, cx, cy, w * 3.0f, h, PSHAPE_LABEL);
        if (k >= 0) {
            snprintf(a->picker[k].label, sizeof a->picker[k].label, "%s", TR("Rótulo"));
            a->picker[k].select = true;
            ps->active = k;
            added++;
        }
    } else if (each) {
        for (int b = 0; b < a->bone_count; b++) {
            if (!a->bones[b].select) continue;
            Bone* bn = &a->bones[b];
            bool sel = bn->select;
            armature_select_all(a, 1, false); // the center of this bone alone
            bn->select = true;
            float x = cx, y = cy;
            selected_bones_center(a, ps->view, &x, &y);
            bn->select = sel;
            int k = picker_add(a, ps->view, picker_snap(x, ps->snap ? a->picker_grid : 0), picker_snap(y, ps->snap ? a->picker_grid : 0),
                               w, h, PSHAPE_ROUNDED);
            if (k < 0) break;
            picker_button_add_bone(&a->picker[k], bn->name);
            a->picker[k].select = true;
            ps->active = k;
            added++;
        }
        // the bones' selection was dropped one by one: give it back
        for (int i = 0; i < a->picker_count; i++)
            if (a->picker[i].select) {
                char name[TL_BONE_NAME_LEN];
                if (picker_button_bone(&a->picker[i], 0, name) && armature_find_bone(a, name) >= 0)
                    a->bones[armature_find_bone(a, name)].select = true;
            }
    } else {
        float x = cx, y = cy;
        selected_bones_center(a, ps->view, &x, &y);
        int k = picker_add(a, ps->view, picker_snap(x, ps->snap ? a->picker_grid : 0), picker_snap(y, ps->snap ? a->picker_grid : 0),
                           w, h, PSHAPE_ROUNDED);
        if (k >= 0) {
            for (int b = 0; b < a->bone_count; b++)
                if (a->bones[b].select) picker_button_add_bone(&a->picker[k], a->bones[b].name);
            a->picker[k].select = true;
            ps->active = k;
            added++;
        }
    }
    if (added) undo_push(app, N_("Adicionar botões ao seletor"));
}

// The edit row: add, delete, mirror, align, distribute, grid, reset.
static void picker_edit_toolbar(App* app, Armature* a, PickerState* ps) {
    float sc = app->ui_scale;
    int nsel_bones = 0;
    for (int b = 0; b < a->bone_count; b++) nsel_bones += a->bones[b].select;
    igBeginDisabled(nsel_bones == 0);
    if (ui_button(TR("Botão"), ICON_ADD, 0)) picker_add_buttons(app, a, ps, false, false);
    ui_tooltip(TR("Um botão que seleciona todos os ossos selecionados"), -1);
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Um por osso"), ICON_ADD, 0)) picker_add_buttons(app, a, ps, true, false);
    ui_tooltip(TR("Um botão para cada osso selecionado"), -1);
    igEndDisabled();
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Rótulo"), ICON_ADD, 0)) picker_add_buttons(app, a, ps, false, true);
    ui_tooltip(TR("Um texto na disposição (sem ossos)"), -1);
    int nsel = picker_selected_count(a, ps->view);
    igSameLine(0, 6 * sc);
    igBeginDisabled(nsel == 0);
    if (ui_icon_button("##pkdel", ICON_TRASH, false, TR("Excluir os botões selecionados")) && picker_remove_selected(a)) {
        ps->active = -1;
        undo_push(app, N_("Excluir botões do seletor"));
    }
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##pkmirror", ICON_MIRROR_X, false, TR("Espelhar os botões selecionados para o outro lado (.L / .R)")) &&
        picker_mirror_selected(a, ps->view))
        undo_push(app, N_("Espelhar botões do seletor"));
    igEndDisabled();
    igSameLine(0, 6 * sc);
    igBeginDisabled(nsel < 2);
    if (ui_button(TR("Alinhar"), ICON_DROPDOWN, 0)) igOpenPopup_Str("##pkalign", 0);
    igEndDisabled();
    if (igBeginPopup("##pkalign", 0)) {
        static const char* names[6] = { N_("À esquerda"), N_("Centro horizontal"), N_("À direita"), N_("Em cima"),
                                        N_("Centro vertical"), N_("Embaixo") };
        for (int m = 0; m < 6; m++)
            if (igMenuItem_Bool(TR(names[m]), NULL, false, true) && picker_align_selected(a, ps->view, m))
                undo_push(app, N_("Alinhar botões do seletor"));
        igSeparator();
        if (igMenuItem_Bool(TR("Distribuir na horizontal"), NULL, false, nsel >= 3) && picker_distribute_selected(a, ps->view, false))
            undo_push(app, N_("Distribuir botões do seletor"));
        if (igMenuItem_Bool(TR("Distribuir na vertical"), NULL, false, nsel >= 3) && picker_distribute_selected(a, ps->view, true))
            undo_push(app, N_("Distribuir botões do seletor"));
        igEndPopup();
    }
    igSameLine(0, 6 * sc);
    igCheckbox(TR("Grade"), &ps->snap);
    ui_tooltip(TR("Mover e redimensionar encaixam na grade"), -1);
    if (ps->snap) {
        igSameLine(0, 2 * sc);
        igSetNextItemWidth(70 * sc);
        if (igDragFloat("##pkgrid", &a->picker_grid, 0.001f, 0.0001f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp) &&
            a->picker_grid <= 0.0f)
            a->picker_grid = 0.0001f;
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Grade do seletor"));
    }
    igSameLine(0, 6 * sc);
    if (ui_button(TR("Redefinir"), ICON_NONE, 0)) {
        picker_auto_layout(a);
        ps->active = -1;
        undo_push(app, N_("Redefinir o seletor"));
    }
    ui_tooltip(TR("Volta à disposição automática dos ossos (descarta a editada)"), -1);
}

// The active button's settings (editing, below the layout).
static void picker_edit_panel(App* app, Armature* a, PickerState* ps) {
    if (ps->active < 0 || ps->active >= a->picker_count || a->picker[ps->active].view != ps->view) {
        igTextDisabled(TR("Clique num botão para editá-lo; arraste no vazio para selecionar vários."));
        return;
    }
    PickerButton* p = &a->picker[ps->active];
    igSeparatorText(TR("Botão"));
    if (ui_prop_text(TR("Rótulo"), p->label, sizeof p->label) || ui_prop_edited()) {
        if (ui_prop_edited()) undo_push(app, N_("Rótulo do botão"));
    }
    const char* shapes[PSHAPE_COUNT];
    for (int i = 0; i < PSHAPE_COUNT; i++) shapes[i] = TR(picker_shape_name(i));
    int shape = p->shape;
    if (ui_prop_combo(TR("Forma"), &shape, shapes, PSHAPE_COUNT)) {
        p->shape = (uint8_t)shape;
        undo_push(app, N_("Forma do botão"));
    }
    float size[2] = { p->w, p->h };
    ui_prop_label(TR("Tamanho"));
    if (igDragFloat2("##pksize", size, 0.001f, 0.0001f, 1000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
        p->w = size[0];
        p->h = size[1];
    }
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Tamanho do botão"));
    if (ui_prop_check(TR("Cor própria"), &p->own_color)) undo_push(app, N_("Cor do botão"));
    if (p->own_color) {
        ui_prop_color(TR("Cor"), p->color);
        if (ui_prop_edited()) undo_push(app, N_("Cor do botão"));
    }
    if (p->shape == PSHAPE_LABEL) return;
    igSeparatorText(TR("Ossos do botão"));
    int n = picker_button_bone_count(p);
    char name[TL_BONE_NAME_LEN];
    for (int i = 0; i < n; i++) {
        if (!picker_button_bone(p, i, name)) continue;
        igPushID_Int(i);
        bool missing = armature_find_bone(a, name) < 0;
        if (ui_icon_button("##rm", ICON_CLOSE, false, TR("Tirar o osso do botão"))) {
            picker_button_remove_bone(p, i);
            undo_push(app, N_("Ossos do botão"));
            igPopID();
            break;
        }
        igSameLine(0, 4 * app->ui_scale);
        if (missing) igTextDisabled("%s (%s)", name, TR("não existe"));
        else igTextUnformatted(name, NULL);
        igPopID();
    }
    if (!n) igTextDisabled(TR("Nenhum osso: o botão não seleciona nada."));
    int nsel_bones = 0;
    for (int b = 0; b < a->bone_count; b++) nsel_bones += a->bones[b].select;
    igBeginDisabled(nsel_bones == 0);
    if (ui_button(TR("Adicionar os selecionados"), ICON_ADD, 0)) {
        for (int b = 0; b < a->bone_count; b++)
            if (a->bones[b].select) picker_button_add_bone(p, a->bones[b].name);
        undo_push(app, N_("Ossos do botão"));
    }
    igSameLine(0, 4 * app->ui_scale);
    if (ui_button(TR("Trocar pelos selecionados"), ICON_NONE, 0)) {
        picker_button_clear_bones(p);
        for (int b = 0; b < a->bone_count; b++)
            if (a->bones[b].select) picker_button_add_bone(p, a->bones[b].name);
        undo_push(app, N_("Ossos do botão"));
    }
    igEndDisabled();
}

// The user's view over the fit (a 2D editor's navigation): the wheel zooms at the mouse, the middle button pans,
// Ctrl+middle zooms, Home goes back to the fit. Applied to the fit's scale k and center (cx, cy), in screen pixels.
static void picker_nav(PickerState* ps, ImVec2_c p0, ImVec2_c avail, float ph, float* k, float* cx, float* cy) {
    ImGuiIO* io = igGetIO_Nil();
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                   io->MousePos.x >= p0.x && io->MousePos.x < p0.x + avail.x && io->MousePos.y >= p0.y &&
                   io->MousePos.y < p0.y + ph;
    if (ps->vzoom <= 0.0f) ps->vzoom = 1.0f;
    float bx = *cx, by = *cy; // the fit's center on screen
    float zoom = 1.0f, ax = io->MousePos.x, ay = io->MousePos.y;
    if (hovered && io->MouseWheel != 0.0f) zoom = powf(1.15f, io->MouseWheel);
    static UiNav2D s_nav;
    float dx, dy, nz, nax, nay;
    int nav = ui_nav2d(&s_nav, hovered, true, &dx, &dy, &nz, &nax, &nay);
    if (nav == UI_NAV_PAN) {
        ps->vpx += dx;
        ps->vpy += dy;
    } else if (nav == UI_NAV_ZOOM) {
        zoom = nz;
        ax = nax;
        ay = nay;
    }
    if (zoom != 1.0f) {
        float z = clampf(ps->vzoom * zoom, 0.1f, 50.0f), f = z / ps->vzoom;
        ps->vpx = ax - bx - (ax - bx - ps->vpx) * f;
        ps->vpy = ay - by - (ay - by - ps->vpy) * f;
        ps->vzoom = z;
    }
    if (hovered && !io->WantTextInput && igIsKeyPressed_Bool(ImGuiKey_Home, false)) {
        ps->vzoom = 1.0f;
        ps->vpx = ps->vpy = 0.0f;
    }
    *k *= ps->vzoom;
    *cx += ps->vpx;
    *cy += ps->vpy;
}

// Draws the rigger's layout of the current view and, while editing, moves / resizes / box-selects its buttons; outside
// editing a click selects the bones of the button (Shift adds).
static void picker_draw_layout(App* app, PickerState* ps, Armature* a, int obj, ImVec2_c p0, ImVec2_c avail, float ph) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    ImGuiIO* io = igGetIO_Nil();
    bool busy = ps->drag >= 0 || ps->resize >= 0 || ps->boxing;
    float x0, y0, x1, y1;
    if (!picker_bounds(a, ps->view, &x0, &y0, &x1, &y1)) x0 = y0 = -1.0f, x1 = y1 = 1.0f;
    float pad = 24 * sc, k = fminf((avail.x - 2 * pad) / fmaxf(x1 - x0, 1e-3f), (ph - 2 * pad) / fmaxf(y1 - y0, 1e-3f));
    float mxv = (x0 + x1) * 0.5f, myv = (y0 + y1) * 0.5f;
    if (busy) {
        k = ps->fit[0];
        mxv = ps->fit[1];
        myv = ps->fit[2];
    } else {
        ps->fit[0] = k;
        ps->fit[1] = mxv;
        ps->fit[2] = myv;
    }
    float sign = ps->view == PICKER_SIDE ? -1.0f : 1.0f; // the side view looks from +X: Y runs to the left
    float cx = p0.x + avail.x * 0.5f, cy = p0.y + ph * 0.5f;
    picker_nav(ps, p0, avail, ph, &k, &cx, &cy);
#define LX(u) (cx + ((u) - mxv) * k * sign)
#define LY(v) (cy - ((v) - myv) * k)
    float mu = (io->MousePos.x - cx) / (k * sign) + mxv, mv = myv - (io->MousePos.y - cy) / k; // the mouse, layout units
    igInvisibleButton("##pick_area", V2(avail.x, ph), ImGuiButtonFlags_MouseButtonLeft);
    bool hovered = igIsItemHovered(0);
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, p0, V2(p0.x + avail.x, p0.y + ph), COL32(32, 32, 36, 255), 4 * sc, 0);
    ImDrawList_PushClipRect(dl, p0, V2(p0.x + avail.x, p0.y + ph), true);
    float grid = ps->snap ? a->picker_grid : 0.0f;
    if (ps->edit && grid > 0.0f && grid * k > 6.0f * sc) { // the grid's dots
        float u0 = (p0.x - cx) / (k * sign) + mxv, u1 = (p0.x + avail.x - cx) / (k * sign) + mxv;
        float v0 = myv - (p0.y + ph - cy) / k, v1 = myv - (p0.y - cy) / k;
        if (u0 > u1) {
            float t = u0;
            u0 = u1;
            u1 = t;
        }
        int nu = (int)((u1 - u0) / grid) + 2, nv = (int)((v1 - v0) / grid) + 2;
        if (nu * nv < 20000)
            for (int i = 0; i < nu; i++)
                for (int j = 0; j < nv; j++) {
                    float u = (floorf(u0 / grid) + i) * grid, v = (floorf(v0 / grid) + j) * grid;
                    ImDrawList_AddRectFilled(dl, V2(LX(u) - 0.5f * sc, LY(v) - 0.5f * sc), V2(LX(u) + 0.5f * sc, LY(v) + 0.5f * sc),
                                             COL32(70, 70, 76, 255), 0, 0);
                }
    }
    // behind the buttons: the character's silhouette and a line from each button to its bone (sugestão #101)
    picker_draw_sil(dl, a, ui_picker_silhouette(app, obj, ps->view), cx, cy, k, sign, mxv, myv);
    if (!a->picker_no_links)
        for (int i = 0; i < a->picker_count; i++) {
            const PickerButton* p = &a->picker[i];
            if (p->view != ps->view || p->shape == PSHAPE_LABEL) continue;
            bool any_sel, active;
            int first = pbutton_bones(a, p, &any_sel, &active);
            if (first < 0) continue;
            float r = fminf(fabsf(p->w * k), fabsf(p->h * k)) * 0.5f;
            picker_draw_link(dl, &a->bones[first], ps->view, V2(LX(p->x), LY(p->y)), r, pbutton_color(a, p, first, any_sel), cx,
                             cy, k, sign, mxv, myv, sc);
        }
    float frame = (float)s->frame_current;
    uint8_t* keyed = malloc((size_t)a->bone_count + 1); // the bones keyed at this frame, in one pass over the curves
    if (keyed) anim_bones_keyed(s, obj, s->layer_active, frame, keyed, a->bone_count);
    int hit = hovered ? picker_hit(a, ps->view, mu, mv) : -1;
    for (int i = 0; i < a->picker_count; i++) {
        const PickerButton* p = &a->picker[i];
        if (p->view != ps->view) continue;
        bool any_sel, active;
        int first = pbutton_bones(a, p, &any_sel, &active);
        ImU32 col = pbutton_color(a, p, first, any_sel);
        float ax = LX(p->x - p->w * 0.5f), bx = LX(p->x + p->w * 0.5f), ay = LY(p->y + p->h * 0.5f), by = LY(p->y - p->h * 0.5f);
        ImVec2_c lo = V2(fminf(ax, bx), ay), hi = V2(fmaxf(ax, bx), by), c = V2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f);
        float hw = (hi.x - lo.x) * 0.5f, hh = (hi.y - lo.y) * 0.5f;
        if (first < 0 && p->shape != PSHAPE_LABEL) col = theme_with_alpha(col, 0.5f);
        switch (p->shape) {
        case PSHAPE_RECT: ImDrawList_AddRectFilled(dl, lo, hi, col, 0, 0); break;
        case PSHAPE_CIRCLE: ImDrawList_AddEllipseFilled(dl, c, V2(hw, hh), col, 0.0f, 24); break;
        case PSHAPE_DIAMOND:
            ImDrawList_AddQuadFilled(dl, V2(c.x, lo.y), V2(hi.x, c.y), V2(c.x, hi.y), V2(lo.x, c.y), col);
            break;
        case PSHAPE_TRIANGLE: ImDrawList_AddTriangleFilled(dl, V2(c.x, lo.y), V2(hi.x, hi.y), V2(lo.x, hi.y), col); break;
        case PSHAPE_HEXAGON: {
            ImVec2_c hx[6] = { V2(lo.x + hw * 0.5f, lo.y), V2(hi.x - hw * 0.5f, lo.y), V2(hi.x, c.y),
                               V2(hi.x - hw * 0.5f, hi.y), V2(lo.x + hw * 0.5f, hi.y), V2(lo.x, c.y) };
            ImDrawList_AddConvexPolyFilled(dl, hx, 6, col);
            break;
        }
        case PSHAPE_LABEL: break;
        default: ImDrawList_AddRectFilled(dl, lo, hi, col, fminf(hw, hh) * 0.5f, 0); break;
        }
        if (active && p->shape != PSHAPE_LABEL)
            ImDrawList_AddRect(dl, V2(lo.x - 2 * sc, lo.y - 2 * sc), V2(hi.x + 2 * sc, hi.y + 2 * sc), COL32(255, 255, 255, 230),
                               3 * sc, 1.5f * sc, 0);
        if (p->label[0]) {
            ImVec2_c ts = igCalcTextSize(p->label, NULL, false, -1.0f);
            if (p->shape == PSHAPE_LABEL || ts.x <= hi.x - lo.x + 2 * sc) {
                float lum = ((col & 0xff) * 0.3f + ((col >> 8) & 0xff) * 0.59f + ((col >> 16) & 0xff) * 0.11f) / 255.0f;
                ImU32 tc = p->shape == PSHAPE_LABEL ? (p->own_color ? rgb_u32(p->color, 1.0f) : COL32(220, 220, 220, 255))
                           : lum > 0.55f ? COL32(20, 20, 20, 255) : COL32(240, 240, 240, 255);
                ImDrawList_AddText_Vec2(dl, V2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), tc, p->label, NULL);
            }
        }
        if (first >= 0 && first < a->bone_count && keyed && keyed[first]) // keyed here
            ImDrawList_AddCircleFilled(dl, V2(hi.x, lo.y), 3 * sc, COL32(255, 200, 60, 255), 8);
        if (ps->edit && p->select) {
            ImDrawList_AddRect(dl, V2(lo.x - 1, lo.y - 1), V2(hi.x + 1, hi.y + 1), i == ps->active ? COL32(255, 200, 80, 255)
                                                                                                 : COL32(240, 140, 40, 255),
                               2 * sc, 1.5f * sc, 0);
            if (i == ps->active) // the resize handle: the lower right corner
                ImDrawList_AddRectFilled(dl, V2(hi.x - 3 * sc, hi.y - 3 * sc), V2(hi.x + 3 * sc, hi.y + 3 * sc), COL32(255, 200, 80, 255), 0, 0);
        }
    }
    if (ps->boxing)
        ui_select_box(dl, ps->box0, io->MousePos);
    ImDrawList_PopClipRect(dl);
    free(keyed);
    if (hovered && hit >= 0 && !busy) {
        const PickerButton* p = &a->picker[hit];
        char tip[TL_PICKER_BONES_LEN + TL_PICKER_LABEL_LEN + 4];
        snprintf(tip, sizeof tip, "%s%s%s", p->label, p->label[0] && p->bones[0] ? "\n" : "", p->bones);
        if (tip[0]) igSetTooltip("%s", tip);
    }
    if (!ps->edit) { // animating: the buttons select their bones (Alt + click with Pose by dragging on: the pin)
        if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !(hit >= 0 && io->KeyAlt && ui_posedrag_picker_click_button(app, a, &a->picker[hit]))) {
            if (app->mode != MODE_POSE && obj >= 0) {
                scene_select_only(s, obj);
                app_set_mode(app, MODE_POSE);
            }
            if (app->mode == MODE_POSE) {
                if (!io->KeyShift) armature_select_all(a, 1, false);
                if (hit >= 0) {
                    const PickerButton* p = &a->picker[hit];
                    bool any_sel, active;
                    pbutton_bones(a, p, &any_sel, &active);
                    bool on = io->KeyShift ? !any_sel : true;
                    char name[TL_BONE_NAME_LEN];
                    int n = picker_button_bone_count(p);
                    for (int i = 0; i < n; i++) {
                        int b = picker_button_bone(p, i, name) ? armature_find_bone(a, name) : -1;
                        if (b < 0) continue;
                        a->bones[b].select = on;
                        if (on) a->active = b;
                    }
                }
                undo_push(app, N_("Selecionar ossos"));
            }
        }
        return;
    }
    // Editing: keys while the mouse is over the layout
    if (hovered && !busy && !io->WantTextInput) {
        if (input_action(app, KM_PKR_DELETE) && picker_remove_selected(a)) {
            ps->active = -1;
            undo_push(app, N_("Excluir botões do seletor"));
        }
        if (input_action(app, KM_PKR_SELECT_ALL)) picker_select_all(a, ps->view, true);
        if (input_action(app, KM_PKR_DESELECT_ALL)) picker_select_all(a, ps->view, false);
        if (input_action(app, KM_PKR_MIRROR) && picker_mirror_selected(a, ps->view)) undo_push(app, N_("Espelhar botões do seletor"));
        if (input_action(app, KM_PKR_DUPLICATE)) {
            float g = a->picker_grid > 0.0f ? a->picker_grid * 2.0f : 0.02f;
            if (picker_duplicate_selected(a, ps->view, g, -g)) {
                ps->active = a->picker_count - 1;
                undo_push(app, N_("Duplicar botões do seletor"));
            }
        }
    }
    // Editing: the mouse
    if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
        ps->moved = false;
        ps->grab[0] = mu;
        ps->grab[1] = mv;
        const PickerButton* act = ps->active >= 0 && ps->active < a->picker_count ? &a->picker[ps->active] : NULL;
        bool on_handle = false;
        if (act && act->select && act->view == ps->view) {
            float hx = LX(act->x + act->w * 0.5f * sign), hy = LY(act->y - act->h * 0.5f);
            on_handle = fabsf(io->MousePos.x - hx) < 6 * sc && fabsf(io->MousePos.y - hy) < 6 * sc;
        }
        if (on_handle) {
            ps->resize = ps->active;
        } else if (hit >= 0) {
            if (io->KeyShift) picker_select(a, hit, true);
            else if (!a->picker[hit].select) picker_select(a, hit, false);
            if (a->picker[hit].select) {
                ps->active = hit;
                ps->drag = hit;
            }
        } else {
            ps->boxing = true;
            ps->box0 = io->MousePos;
            if (!io->KeyShift) picker_select_all(a, ps->view, false);
        }
        if (ps->drag >= 0 || ps->resize >= 0) { // the starting places of what moves
            if (s_drag_cap < a->picker_count * 4) {
                float* d = realloc(s_drag_start, sizeof(float) * (size_t)a->picker_count * 4);
                if (d) {
                    s_drag_start = d;
                    s_drag_cap = a->picker_count * 4;
                }
            }
            if (s_drag_cap < a->picker_count * 4) ps->drag = ps->resize = -1;
            else
                for (int i = 0; i < a->picker_count; i++) {
                    s_drag_start[i * 4] = a->picker[i].x;
                    s_drag_start[i * 4 + 1] = a->picker[i].y;
                    s_drag_start[i * 4 + 2] = a->picker[i].w;
                    s_drag_start[i * 4 + 3] = a->picker[i].h;
                }
        }
    }
    bool down = igIsMouseDown_Nil(ImGuiMouseButton_Left);
    float du = mu - ps->grab[0], dv = mv - ps->grab[1];
    if (ps->drag >= 0 && ps->drag < a->picker_count) {
        if (down) {
            // the grabbed button snaps, the others keep their offsets from it
            float nx = picker_snap(s_drag_start[ps->drag * 4] + du, grid), ny = picker_snap(s_drag_start[ps->drag * 4 + 1] + dv, grid);
            float ox = nx - s_drag_start[ps->drag * 4], oy = ny - s_drag_start[ps->drag * 4 + 1];
            ps->moved |= ox != 0.0f || oy != 0.0f;
            for (int i = 0; i < a->picker_count; i++)
                if (a->picker[i].select && a->picker[i].view == ps->view) {
                    a->picker[i].x = s_drag_start[i * 4] + ox;
                    a->picker[i].y = s_drag_start[i * 4 + 1] + oy;
                }
        } else {
            if (ps->moved) undo_push(app, N_("Mover botões do seletor"));
            ps->drag = -1;
        }
    } else if (ps->resize >= 0 && ps->resize < a->picker_count) {
        PickerButton* p = &a->picker[ps->resize];
        if (down) { // the opposite corner stays
            float w0 = s_drag_start[ps->resize * 4 + 2], h0 = s_drag_start[ps->resize * 4 + 3];
            // the corner on the left of the screen (the side view runs mirrored) and the top stay
            float x0c = s_drag_start[ps->resize * 4] - sign * w0 * 0.5f, y1c = s_drag_start[ps->resize * 4 + 1] + h0 * 0.5f;
            float w = fmaxf(picker_snap(w0 + du * sign, grid), grid > 0 ? grid : 1e-3f), hgt = fmaxf(picker_snap(h0 - dv, grid), grid > 0 ? grid : 1e-3f);
            ps->moved |= w != w0 || hgt != h0;
            p->w = w;
            p->h = hgt;
            p->x = x0c + sign * w * 0.5f;
            p->y = y1c - hgt * 0.5f;
        } else {
            if (ps->moved) undo_push(app, N_("Redimensionar botão do seletor"));
            ps->resize = -1;
        }
    } else if (ps->boxing && !down) {
        float bu = (ps->box0.x - cx) / (k * sign) + mxv, bv = myv - (ps->box0.y - cy) / k;
        picker_select_box(a, ps->view, bu, bv, mu, mv, true);
        ps->boxing = false;
        for (int i = a->picker_count - 1; i >= 0; i--)
            if (a->picker[i].select && a->picker[i].view == ps->view) {
                ps->active = i;
                break;
            }
    }
#undef LX
#undef LY
}

// The automatic layout (no Armature.picker): the bones' rest heads/tails projected from the front (X, Z) or the side
// (Y, Z), fit to the area; a generated rig shows its controls where Bone.picker puts them (front view).
static void picker_draw_auto(App* app, PickerState* ps, Armature* a, int obj, ImVec2_c p0, ImVec2_c avail, float ph) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    bool generated = a->autorig_rig;
    float bx0 = 1e9f, bx1 = -1e9f, by0 = 1e9f, by1 = -1e9f;
    for (int b = 0; b < a->bone_count; b++) {
        if (!armature_bone_visible(a, b)) continue; // the fit frames what is drawn (hidden collections left out)
        vec3 hp = a->bones[b].head, tp = a->bones[b].tail;
        if (generated) {
            if (a->bones[b].rig_role != RROLE_CTRL) continue;
            hp = tp = picker_point(&a->bones[b], ps->view);
        }
        float u0 = ps->view ? hp.y : hp.x, u1 = ps->view ? tp.y : tp.x;
        bx0 = fminf(bx0, fminf(u0, u1));
        bx1 = fmaxf(bx1, fmaxf(u0, u1));
        by0 = fminf(by0, fminf(hp.z, tp.z));
        by1 = fmaxf(by1, fmaxf(hp.z, tp.z));
    }
    float pad = 24 * sc, sx = (avail.x - 2 * pad) / fmaxf(bx1 - bx0, 1e-3f), sy = (ph - 2 * pad) / fmaxf(by1 - by0, 1e-3f);
    float k = fminf(sx, sy);
    float cx = p0.x + avail.x * 0.5f, cy = p0.y + ph * 0.5f;
    float mx_ = (bx0 + bx1) * 0.5f, my_ = (by0 + by1) * 0.5f;
    if (generated && ps->drag >= 0) { // dragging: the fit of the drag's start
        k = ps->fit[0];
        mx_ = ps->fit[1];
        my_ = ps->fit[2];
    } else {
        ps->fit[0] = k;
        ps->fit[1] = mx_;
        ps->fit[2] = my_;
    }
    picker_nav(ps, p0, avail, ph, &k, &cx, &cy);
#define PX(u) (cx + ((u) - mx_) * k * (ps->view ? -1.0f : 1.0f))
#define PY(v) (cy - ((v) - my_) * k)
    igInvisibleButton("##pick_area", V2(avail.x, ph), ImGuiButtonFlags_MouseButtonLeft);
    bool hovered = igIsItemHovered(0);
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, p0, V2(p0.x + avail.x, p0.y + ph), COL32(32, 32, 36, 255), 4 * sc, 0);
    // the bones stay inside the picker's canvas (zoomed in they went over the header's buttons and the Pose Library)
    ImDrawList_PushClipRect(dl, p0, V2(p0.x + avail.x, p0.y + ph), true);
    ImGuiIO* io = igGetIO_Nil();
    int hit = -1;
    float best = 1e9f, r = 8.0f * sc;
    if (generated) r = clampf(k * 0.02f, 3.0f * sc, 8.0f * sc); // a rig's many controls: the buttons follow the zoom
    // behind the bones: the character's silhouette; a generated rig's buttons sit beside their bones: lines to them
    float vsign = ps->view ? -1.0f : 1.0f;
    picker_draw_sil(dl, a, ui_picker_silhouette(app, obj, ps->view), cx, cy, k, vsign, mx_, my_);
    if (generated && !a->picker_no_links)
        for (int b = 0; b < a->bone_count; b++) {
            const Bone* bone = &a->bones[b];
            if (!armature_bone_visible(a, b) || bone->rig_role != RROLE_CTRL) continue;
            vec3 p = picker_point(bone, ps->view);
            picker_draw_link(dl, bone, ps->view, V2(PX(ps->view ? p.y : p.x), PY(p.z)), r, picker_color(bone, bone->select), cx,
                             cy, k, vsign, mx_, my_, sc);
        }
    float frame = (float)s->frame_current;
    uint8_t* keyed = malloc((size_t)a->bone_count + 1); // the bones keyed at this frame, in one pass over the curves
    if (keyed) anim_bones_keyed(s, obj, s->layer_active, frame, keyed, a->bone_count);
    for (int b = 0; b < a->bone_count; b++) {
        if (!armature_bone_visible(a, b)) continue;
        const Bone* bone = &a->bones[b];
        if (generated && bone->rig_role != RROLE_CTRL) continue;
        float hx = PX(ps->view ? bone->head.y : bone->head.x), hy = PY(bone->head.z);
        float tx = PX(ps->view ? bone->tail.y : bone->tail.x), ty = PY(bone->tail.z);
        if (generated) {
            vec3 p = picker_point(bone, ps->view);
            hx = tx = PX(ps->view ? p.y : p.x);
            hy = ty = PY(p.z);
        }
        float mx = (hx + tx) * 0.5f, my = (hy + ty) * 0.5f;
        ImU32 col = picker_color(bone, bone->select);
        if (!generated) ImDrawList_AddLine(dl, V2(hx, hy), V2(tx, ty), theme_with_alpha(col, 0.45f), 2.0f * sc);
        bool deform = bone->deform && !generated;
        float rr = deform ? r : r * (generated ? picker_size(bone) : 1.25f); // controls (non-deforming) get bigger buttons
        if (deform) ImDrawList_AddCircleFilled(dl, V2(mx, my), rr, col, 16);
        else ImDrawList_AddRectFilled(dl, V2(mx - rr, my - rr * 0.7f), V2(mx + rr, my + rr * 0.7f), col, 3 * sc, 0);
        if (b == a->active) ImDrawList_AddCircle(dl, V2(mx, my), rr + 3 * sc, COL32(255, 255, 255, 230), 18, 1.5f * sc);
        if (keyed && keyed[b]) // keyed here
            ImDrawList_AddCircleFilled(dl, V2(mx + rr, my - rr), 3 * sc, COL32(255, 200, 60, 255), 8);
        if (ui_posedrag_picker_pinned(app, a, b)) // pinned by the optional Pose by dragging tool (never when it is off)
            ImDrawList_AddRect(dl, V2(mx - rr - 2 * sc, my - rr - 2 * sc), V2(mx + rr + 2 * sc, my + rr + 2 * sc), COL32(20, 20, 20, 255), 2 * sc, 2 * sc, 0);
        float d = hypotf(io->MousePos.x - mx, io->MousePos.y - my);
        if (d < rr + 4 * sc && d < best) {
            best = d;
            hit = b;
        }
    }
    ImDrawList_PopClipRect(dl);
    free(keyed);
#undef PX
#undef PY
    if (hovered && hit >= 0) igSetTooltip("%s", a->bones[hit].name);
    // (Alt + click with the optional Pose by dragging tool on: the pin of the bone's handle, ui_pose_drag.c; else the click selects)
    if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !(hit >= 0 && io->KeyAlt && ui_posedrag_picker_click(app, a, hit))) {
        if (app->mode != MODE_POSE && obj >= 0) { // the picker works in Pose Mode
            scene_select_only(s, obj);
            app_set_mode(app, MODE_POSE);
        }
        if (app->mode == MODE_POSE) {
            if (hit >= 0) {
                if (!io->KeyShift) armature_select_all(a, 1, false);
                a->bones[hit].select = io->KeyShift ? !a->bones[hit].select : true;
                a->active = hit;
            } else if (!io->KeyShift) {
                armature_select_all(a, 1, false);
            }
            undo_push(app, N_("Selecionar ossos"));
        }
    }
}

void ui_draw_picker(App* app, float x, float y, float w, float h) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    if (!ui_area_begin(TR("Seletor de personagem"), "picker", x, y, w, h, AREA_WINDOW | ImGuiWindowFlags_NoScrollbar)) {
        ui_area_end();
        return;
    }
    PickerState* ps = picker_state(ui_current_area());
    app->picker_hovered |= igIsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    ui_area_header(app, TR("Seletor de personagem"));
    int obj = picker_object(app);
    Armature* a = obj >= 0 ? anim_object_armature(s, obj) : NULL;
    if (!a || a->bone_count == 0) {
        igTextDisabled(TR("Selecione uma armature (ou a malha deformada por ela)."));
        ui_area_end();
        return;
    }
    const char* views[2] = { TR("Frente"), TR("Lado") };
    igSetNextItemWidth(90 * sc);
    igCombo_Str_arr("##pview", &ps->view, views, 2, -1);
    igSameLine(0, 6 * sc);
    if (ui_button(TR("Tudo"), ICON_NONE, 0) && app->mode == MODE_POSE) app_select_all(app, 0);
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Espelho"), ICON_NONE, 0) && app->mode == MODE_POSE) app_select_mirror(app, false);
    ui_tooltip(TR("Selecionar os ossos espelhados"), KM_POSE_SELECT_MIRROR);
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Key"), ICON_KEYFRAME_FILLED, 0)) app_insert_keyframe(app);
    ui_tooltip(TR("Inserir keyframe nos ossos selecionados"), KM_POSE_INSERT_KEY);
    // Editing: the rigger's layout (Armature.picker); the first edit starts from the automatic one.
    igSameLine(0, 6 * sc);
    if (igCheckbox(TR("Editar"), &ps->edit) && ps->edit && a->picker_count == 0) {
        picker_auto_layout(a);
        undo_push(app, N_("Editar o seletor"));
    }
    ui_tooltip(TR("Editar a disposição dos botões (salva no arquivo): mover, redimensionar, formas, cores, rótulos, botões de vários ossos"), -1);
    // what shows behind the buttons (saved with the armature: the rigger sets it up for the animators)
    igSameLine(0, 6 * sc);
    if (ui_button(TR("Exibir"), ICON_NONE, 0)) igOpenPopup_Str("##pkshow", 0);
    ui_tooltip(TR("A silhueta do personagem atrás dos botões e as linhas até os ossos"), -1);
    if (igBeginPopup("##pkshow", 0)) {
        bool sil = !a->picker_no_sil, links = !a->picker_no_links;
        if (igCheckbox(TR("Silhueta do personagem"), &sil)) {
            a->picker_no_sil = !sil;
            undo_push(app, N_("Exibição do seletor"));
        }
        float col[4] = { 1.0f, 1.0f, 1.0f, 24.0f / 255.0f };
        if (a->picker_sil_color[3] > 0.0f) memcpy(col, a->picker_sil_color, sizeof col);
        if (igColorEdit4(TR("Cor da silhueta"), col, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoInputs)) {
            if (col[3] < 1.0f / 255.0f) col[3] = 1.0f / 255.0f; // alpha 0 means the default
            memcpy(a->picker_sil_color, col, sizeof col);
        }
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Exibição do seletor"));
        if (igCheckbox(TR("Linhas até os ossos"), &links)) {
            a->picker_no_links = !links;
            undo_push(app, N_("Exibição do seletor"));
        }
        igEndPopup();
    }
    if (!ps->edit) ps->drag = ps->resize = -1, ps->boxing = false;
    if (ps->edit) picker_edit_toolbar(app, a, ps);

    ImVec2_c p0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    float lib_h = fminf(220 * sc, avail.y * 0.45f);
    float ph = avail.y - lib_h - 6 * sc;
    if (ph < 60 * sc) ph = avail.y, lib_h = 0;
    if (a->picker_count > 0) { // the rigger's layout
        picker_draw_layout(app, ps, a, obj, p0, avail, ph);
        if (ps->edit) {
            if (lib_h > 0) {
                igBeginChild_Str("##pkprops", V2(0, 0), ImGuiChildFlags_None, 0);
                picker_edit_panel(app, a, ps);
                igEndChild();
            }
            ui_area_end();
            return;
        }
    } else {
        picker_draw_auto(app, ps, a, obj, p0, avail, ph);
    }

    // Pose library: stored poses (pose actions), applied with a blend and optionally flipped.
    if (lib_h > 0) {
        igSeparatorText(TR("Biblioteca de poses"));
        igSetNextItemWidth(120 * sc);
        igInputText("##newpose", ps->new_pose, sizeof ps->new_pose, 0, NULL, NULL);
        igSameLine(0, 4 * sc);
        igBeginDisabled(app->mode != MODE_POSE);
        if (ui_button(TR("Guardar pose"), ICON_ADD, 0)) app_pose_library_add(app, ps->new_pose);
        igSameLine(0, 4 * sc);
        if (ui_icon_button("##pose_asset", ICON_AS_BROWSER, false, TR("Guardar a pose como asset (Navegador de assets)")))
            app_assets_mark_pose(app);
        igEndDisabled();
        ui_tooltip(TR("Guarda a pose dos ossos selecionados (todos, se nenhum)"), -1);
        igSetNextItemWidth(120 * sc);
        ui_slider_float("##blend", &ps->blend, 0.0f, 1.0f, TR("Mistura %.2f"));
        igSameLine(0, 6 * sc);
        igCheckbox(TR("Espelhada"), &ps->flipped);
        igSameLine(0, 6 * sc);
        if (ui_icon_button("##pose_refresh_all", ICON_REFRESH, false, TR("Atualizar as miniaturas de todas as poses (pela câmera da cena)")))
            for (int i = 0; i < s->action_cap; i++)
                if (s->actions[i].used && s->actions[i].is_pose) app_pose_thumb_refresh(app, i);
        // The poses as square previews seen through the scene camera (the 3D view without one), made in the
        // background: a click applies, the arrow at the corner makes the preview again, right click for the rest.
        igBeginChild_Str("##poses", V2(0, 0), ImGuiChildFlags_None, 0);
        float avail = igGetContentRegionAvail().x, cell = 96.0f * sc, gap = 6.0f * sc, lh = igGetTextLineHeight();
        int cols = (int)((avail + gap) / (cell + gap));
        if (cols < 1) cols = 1;
        cell = fminf(160.0f * sc, (avail - gap * (float)(cols - 1)) / (float)cols);
        int col = 0;
        ImDrawList* dl = igGetWindowDrawList();
        for (int i = 0; i < s->action_cap; i++) {
            Action* act = &s->actions[i];
            if (!act->used || !act->is_pose) continue;
            igPushID_Int(i);
            if (col) igSameLine(0, gap);
            igBeginGroup();
            ImVec2_c p = igGetCursorScreenPos();
            bool clicked = igInvisibleButton("##pose", V2(cell, cell), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            bool hov = igIsItemHovered(0);
            ImVec2_c q = V2(p.x + cell, p.y + cell);
            VkDescriptorSet set = app_pose_thumb_texture(app, i);
            ImDrawList_AddRectFilled(dl, p, q, g_theme.widget, 4 * sc, 0);
            if (set) {
                ImTextureRef_c ref;
                ref._TexData = NULL;
                ref._TexID = (ImTextureID)(uintptr_t)set;
                ImDrawList_AddImageRounded(dl, ref, p, q, V2(0, 0), V2(1, 1), COL32(255, 255, 255, 255), 4 * sc, 0);
            } else {
                icon_draw_centered(dl, ICON_POSE, p.x, p.y, q.x, q.y, cell * 0.35f, theme_with_alpha(g_theme.icon, 0.5f));
            }
            if (app_pose_thumb_busy(app, i)) { // being rendered: a bar along the bottom
                float t = app_pose_thumb_progress(app, i);
                ImDrawList_AddRectFilled(dl, V2(p.x, q.y - 4 * sc), q, COL32(0, 0, 0, 120), 0, 0);
                ImDrawList_AddRectFilled(dl, V2(p.x, q.y - 4 * sc), V2(p.x + cell * t, q.y), g_theme.sel, 0, 0);
            }
            ImDrawList_AddRect(dl, p, q, hov ? g_theme.sel : theme_with_alpha(g_theme.text_dim, 0.3f), 4 * sc, hov ? 2.0f : 1.0f, 0);
            // the refresh arrow in the top-right corner
            float bs = fmaxf(18.0f * sc, cell * 0.2f);
            ImVec2_c b0 = V2(q.x - bs - 3 * sc, p.y + 3 * sc), b1 = V2(q.x - 3 * sc, p.y + 3 * sc + bs);
            ImVec2_c mouse = igGetIO_Nil()->MousePos;
            bool on_refresh = hov && mouse.x >= b0.x && mouse.x <= b1.x && mouse.y >= b0.y && mouse.y <= b1.y;
            if (hov || !set) {
                ImDrawList_AddRectFilled(dl, b0, b1, on_refresh ? g_theme.sel : COL32(0, 0, 0, 140), 3 * sc, 0);
                icon_draw_centered(dl, ICON_REFRESH, b0.x, b0.y, b1.x, b1.y, bs * 0.75f, COL32(255, 255, 255, 230));
            }
            (void)clicked;
            if (igIsItemClicked(ImGuiMouseButton_Left)) {
                if (on_refresh) app_pose_thumb_refresh(app, i);
                else if (app->mode == MODE_POSE) app_pose_library_apply(app, i, ps->blend, ps->flipped);
                else app_set_status(app, "%s", TR("Entre no Modo Pose para aplicar a pose"));
            }
            if (igIsItemClicked(ImGuiMouseButton_Right)) igOpenPopup_Str("##pose_menu", 0);
            if (hov)
                ui_tooltip(on_refresh ? TR("Atualizar a miniatura (pela câmera da cena)")
                                      : TR("Aplicar a pose aos ossos selecionados (com a mistura e o espelho acima); botão direito: mais"),
                           -1);
            // the name under the preview
            char name[TL_ACTION_NAME_LEN];
            snprintf(name, sizeof name, "%s", act->name);
            while (strlen(name) > 1 && igCalcTextSize(name, NULL, false, -1).x > cell) name[strlen(name) - 1] = '\0';
            igTextUnformatted(name, NULL);
            igEndGroup();
            if (igBeginPopup("##pose_menu", 0)) {
                igBeginDisabled(app->mode != MODE_POSE);
                if (ui_menu_item(ICON_POSE, TR("Aplicar"), -1, false, true)) app_pose_library_apply(app, i, ps->blend, false);
                if (ui_menu_item(ICON_AN_POSE_MIRROR, TR("Aplicar espelhada"), -1, false, true)) app_pose_library_apply(app, i, ps->blend, true);
                igEndDisabled();
                if (ui_menu_item(ICON_REFRESH, TR("Atualizar a miniatura"), -1, false, true)) app_pose_thumb_refresh(app, i);
                igSeparator();
                if (ui_menu_item(ICON_TRASH, TR("Excluir pose"), -1, false, true)) {
                    scene_remove_action(s, i);
                    undo_push(app, N_("Excluir pose"));
                }
                igEndPopup();
            }
            (void)lh;
            igPopID();
            col = (col + 1) % cols;
        }
        igEndChild();
    }
    ui_area_end();
}

// ---------------------------------------------------------------------------
// Bone panels (Properties)
// ---------------------------------------------------------------------------

static int s_last_bone_tab_obj = -1;

static void bone_display_panel(App* app, Armature* a, int bone, bool edit);

void ui_bone_rig_panels(App* app, Armature* a, int bone, bool edit) {
    Scene* s = &app->scene;
    Bone* b = &a->bones[bone];
    float sc = app->ui_scale;
    s_last_bone_tab_obj = s->active;
    bone_display_panel(app, a, bone, edit);
    if (!edit) {
        igSeparatorText(TR("Travas de transformação"));
        static const char* axes[3] = { "X", "Y", "Z" };
        const char* rows[3] = { TR("Localização"), TR("Rotação"), TR("Escala") };
        bool* locks[3] = { b->lock_loc, b->lock_rot, b->lock_scale };
        for (int r = 0; r < 3; r++) {
            ui_prop_label(rows[r]);
            igPushID_Int(r);
            for (int k = 0; k < 3; k++) {
                if (k) igSameLine(0, 6 * sc);
                igPushID_Int(k);
                if (igCheckbox(axes[k], &locks[r][k])) undo_push(app, N_("Travas de transformação"));
                igPopID();
            }
            igPopID();
        }
        // Blender's Inverse Kinematics panel of a pose bone (the Standard IK solver reads it)
        if (ui_panel_begin("bone_ik", TR("Cinemática inversa"), false, NULL)) {
            static const char* axes3[3] = { "X", "Y", "Z" };
            bool ch = false;
            ui_prop_label(TR("Travar IK"));
            for (int k = 0; k < 3; k++) {
                if (k) igSameLine(0, 6 * sc);
                char id[16];
                snprintf(id, sizeof id, "%s##iklock", axes3[k]);
                bool on = (b->ik_lock >> k) & 1;
                if (igCheckbox(id, &on)) {
                    b->ik_lock = (uint8_t)(on ? b->ik_lock | 1 << k : b->ik_lock & ~(1 << k));
                    ch = true;
                }
            }
            for (int k = 0; k < 3; k++) {
                igPushID_Int(k);
                char lab[64];
                snprintf(lab, sizeof lab, "%s %s", TR("Rigidez"), axes3[k]);
                ui_prop_float(lab, &b->ik_stiffness[k], 0.01f, 0.0f, 0.99f, "%.3f");
                if (ui_prop_edited()) ch = true;
                bool lim = (b->ik_limit >> k) & 1;
                snprintf(lab, sizeof lab, "%s %s##iklim", TR("Limitar"), axes3[k]);
                if (ui_prop_check(lab, &lim)) {
                    b->ik_limit = (uint8_t)(lim ? b->ik_limit | 1 << k : b->ik_limit & ~(1 << k));
                    ch = true;
                }
                if (lim) {
                    float mn = TL_RAD2DEG(b->ik_min[k]), mx = TL_RAD2DEG(b->ik_max[k]);
                    snprintf(lab, sizeof lab, "%s %s", TR("Mín."), axes3[k]);
                    ui_next_limits(UI_HARD_RANGE); // Blender: -180..0
                    if (ui_prop_float(lab, &mn, 0.5f, -180.0f, 0.0f, "%.1f°")) b->ik_min[k] = TL_DEG2RAD(mn);
                    if (ui_prop_edited()) ch = true;
                    snprintf(lab, sizeof lab, "%s %s", TR("Máx."), axes3[k]);
                    ui_next_limits(UI_HARD_RANGE); // Blender: 0..180
                    if (ui_prop_float(lab, &mx, 0.5f, 0.0f, 180.0f, "%.1f°")) b->ik_max[k] = TL_DEG2RAD(mx);
                    if (ui_prop_edited()) ch = true;
                }
                igPopID();
            }
            ui_prop_float(TR("Estique IK"), &b->ik_stretch, 0.01f, 0.0f, 1.0f, "%.3f");
            if (ui_prop_edited()) ch = true;
            if (ch) {
                armature_update(a);
                undo_push(app, N_("IK do osso"));
            }
        }
        ui_panel_end();
        igSeparatorText(TR("Ferramentas de pose"));
        if (ui_button(TR("IK para FK"), ICON_NONE, 0)) app_ikfk_switch(app, true);
        ui_tooltip(TR("A cadeia IK do osso ativo guarda a pose resolvida nos canais e a IK desliga"), -1);
        igSameLine(0, 4 * sc);
        if (ui_button(TR("FK para IK"), ICON_NONE, 0)) app_ikfk_switch(app, false);
        ui_tooltip(TR("O alvo da IK vai para a ponta da cadeia e a IK liga"), -1);
        if (ui_button(TR("Aplicar transformação visual"), ICON_NONE, 0)) app_apply_visual(app);
        ui_tooltip(TR("A pose com as restrições vira os canais dos ossos selecionados"), -1);
    }
    if (a->collection_count) {
        igSeparatorText(TR("Coleções de ossos"));
        for (int c = 0; c < a->collection_count; c++) {
            igPushID_Int(c);
            bool in = (b->collections >> c) & 1u;
            if (igCheckbox(a->collections[c].name, &in)) {
                if (in) b->collections |= 1u << c;
                else b->collections &= ~(1u << c);
                undo_push(app, N_("Coleção do osso"));
            }
            igPopID();
        }
    }
}

static void bone_combo(const char* id, const Armature* a, char* name, int self, bool* changed) {
    if (igBeginCombo(id, name[0] ? name : TR("(nenhum)"), 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), !name[0], 0, V2(0, 0))) {
            name[0] = '\0';
            *changed = true;
        }
        for (int b = 0; a && b < a->bone_count; b++) {
            if (b == self) continue;
            igPushID_Int(b);
            if (igSelectable_Bool(a->bones[b].name, strcmp(name, a->bones[b].name) == 0, 0, V2(0, 0))) {
                snprintf(name, TL_BONE_NAME_LEN, "%s", a->bones[b].name);
                *changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
}

// A bone color (Blender 4's BoneColor): the set (pose: "Default" uses the bone's), a swatch and, for Custom, the
// normal / select / active colors. True when it changed.
static bool bone_color_row(const char* label, int* set, float custom[3][3], bool pose, bool* edited) {
    float sc = ui_s();
    const char* items[TL_BONE_COLORS + 1];
    for (int i = 0; i < TL_BONE_COLORS; i++) items[i] = TR(bone_color_name(i));
    if (pose) items[0] = TR("Padrão (a do osso)");
    items[TL_BONE_COLORS] = TR(bone_color_name(TL_BONE_COLOR_CUSTOM));
    int idx = *set == TL_BONE_COLOR_CUSTOM ? TL_BONE_COLORS : (*set >= 0 && *set < TL_BONE_COLORS ? *set : 0);
    ui_prop_label(label);
    igPushID_Str(label);
    if (idx > 0) { // a swatch of the colors: normal, select, active
        float n[3], se[3], ac[3];
        if (*set == TL_BONE_COLOR_CUSTOM) {
            memcpy(n, custom[0], sizeof n);
            memcpy(se, custom[1], sizeof se);
            memcpy(ac, custom[2], sizeof ac);
        } else {
            bone_color_set(*set, n, se, ac);
        }
        ImVec2_c p = igGetCursorScreenPos();
        float fh = igGetFrameHeight();
        ImDrawList* dl = igGetWindowDrawList();
        ImDrawList_AddRectFilled(dl, p, V2(p.x + fh * 0.6f, p.y + fh), rgb_u32(n, 1), 2, 0);
        ImDrawList_AddRectFilled(dl, V2(p.x + fh * 0.6f, p.y), V2(p.x + fh * 1.2f, p.y + fh), rgb_u32(se, 1), 0, 0);
        ImDrawList_AddRectFilled(dl, V2(p.x + fh * 1.2f, p.y), V2(p.x + fh * 1.8f, p.y + fh), rgb_u32(ac, 1), 2, 0);
        igDummy(V2(fh * 1.9f, fh));
        igSameLine(0, 4 * sc);
    }
    igSetNextItemWidth(-1);
    bool changed = false;
    if (igCombo_Str_arr("##set", &idx, items, TL_BONE_COLORS + 1, -1)) {
        *set = idx == TL_BONE_COLORS ? TL_BONE_COLOR_CUSTOM : idx;
        changed = *edited = true;
    }
    if (*set == TL_BONE_COLOR_CUSTOM) {
        static const char* const parts[3] = { N_("Normal"), N_("Selecionado"), N_("Ativo") };
        for (int k = 0; k < 3; k++) {
            changed |= ui_prop_color(TR(parts[k]), custom[k]);
            *edited |= ui_prop_edited();
        }
    }
    igPopID();
    return changed;
}

// Viewport Display of the Bone tab (Blender's): the bone and pose bone colors, the built-in control shape and the custom
// shape object with its transform bone, offsets, Scale to Bone Length, Wireframe and Wire Width.
static void bone_display_panel(App* app, Armature* a, int bone, bool edit) {
    Scene* s = &app->scene;
    Bone* b = &a->bones[bone];
    igSeparatorText(TR("Exibição na viewport"));
    bool edited = false;
    bone_color_row(TR("Cor do osso"), &b->color, b->color_custom, false, &edited);
    if (!edit) bone_color_row(TR("Cor da pose"), &b->pose_color, b->pose_color_custom, true, &edited);
    if (edited) undo_push(app, N_("Cor do osso"));
    const char* shapes[BSHAPE_COUNT];
    for (int i = 0; i < BSHAPE_COUNT; i++) shapes[i] = TR(bone_shape_name(i));
    if (ui_prop_combo(TR("Forma de controle"), &b->shape, shapes, BSHAPE_COUNT)) {
        if (b->shape) a->show_shapes = true;
        undo_push(app, N_("Forma do osso"));
    }
    if (b->shape) {
        ui_prop_float(TR("Tamanho da forma"), &b->shape_scale, 0.01f, 0.01f, 100.0f, "%.2f");
        if (ui_prop_edited()) undo_push(app, N_("Forma do osso"));
        if (ui_prop_check(TR("Só a forma (esconde o osso)"), &b->shape_wire)) undo_push(app, N_("Forma do osso"));
    }
    // Custom shape object (any mesh or empty, usually hidden)
    igSeparatorText(TR("Forma customizada"));
    bool changed = false;
    ui_prop_label(TR("Objeto"));
    igSetNextItemWidth(-1);
    if (igBeginCombo("##shapeobj", b->shape_object[0] ? b->shape_object : TR("(nenhum)"), 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), !b->shape_object[0], 0, V2(0, 0))) {
            b->shape_object[0] = '\0';
            changed = true;
        }
        for (int i = 0; i < s->object_count; i++) {
            if (!bone_shape_object_ok(s, &s->objects[i])) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->objects[i].name, strcmp(b->shape_object, s->objects[i].name) == 0, 0, V2(0, 0))) {
                snprintf(b->shape_object, sizeof b->shape_object, "%s", s->objects[i].name);
                a->show_shapes = true;
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    if (b->shape_object[0] && bone_shape_object(s, a, bone) < 0) igTextDisabled("%s", TR("O objeto não existe ou não é malha nem vazio."));
    ui_prop_label(TR("Transformação de"));
    igSetNextItemWidth(-1);
    bone_combo("##shapexf", a, b->shape_xform, bone, &changed);
    bool drag = false;
    ui_prop_vec3(TR("Translação"), &b->shape_offset.x, 0.01f, "%.3f", 0);
    drag |= ui_prop_edited();
    float deg[3] = { TL_RAD2DEG(b->shape_rotation.x), TL_RAD2DEG(b->shape_rotation.y), TL_RAD2DEG(b->shape_rotation.z) };
    if (ui_prop_vec3(TR("Rotação"), deg, 0.5f, "%.1f°", 0))
        b->shape_rotation = v3(TL_DEG2RAD(deg[0]), TL_DEG2RAD(deg[1]), TL_DEG2RAD(deg[2]));
    drag |= ui_prop_edited();
    ui_prop_vec3(TR("Escala"), &b->shape_scale_xyz.x, 0.01f, "%.3f", 0);
    drag |= ui_prop_edited();
    changed |= ui_prop_check(TR("Escalar pelo comprimento do osso"), &b->shape_bone_length);
    changed |= ui_prop_check(TR("Arame (só as arestas)"), &b->shape_wireframe);
    ui_prop_float(TR("Largura do fio"), &b->shape_wire_width, 0.05f, 1.0f, 16.0f, "%.1f");
    drag |= ui_prop_edited();
    if (changed || drag) undo_push(app, N_("Forma do osso"));
}

static void axis_checks(const char* label, bool* v, bool* changed) {
    static const char* axes[3] = { "X", "Y", "Z" };
    ui_prop_label(label);
    igPushID_Str(label);
    for (int k = 0; k < 3; k++) {
        if (k) igSameLine(0, 6 * ui_s());
        igPushID_Int(k);
        *changed |= igCheckbox(axes[k], &v[k]);
        igPopID();
    }
    igPopID();
}

// The Euler order of Copy / Limit Rotation (rig_euler.h; Auto: the owner's rotation order).
static void euler_order_combo(BoneConstraint* k, bool* changed) {
    const char* items[7] = { TR("Auto"), "XYZ", "XZY", "YXZ", "YZX", "ZXY", "ZYX" };
    int order = k->euler_order < 7 ? k->euler_order : 0;
    if (ui_prop_combo(TR("Ordem de Euler"), &order, items, 7)) k->euler_order = (uint8_t)order, *changed = true;
}

// Three bits of a mask as X / Y / Z checkboxes (Child Of channels).
static void axis_bits(const char* label, uint16_t* mask, int shift, bool* changed) {
    bool v[3];
    for (int k = 0; k < 3; k++) v[k] = (*mask >> (shift + k)) & 1u;
    bool c = false;
    axis_checks(label, v, &c);
    if (!c) return;
    for (int k = 0; k < 3; k++) {
        if (v[k]) *mask |= (uint16_t)(1u << (shift + k));
        else *mask &= (uint16_t)~(1u << (shift + k));
    }
    *changed = true;
}

static bool range_row(const char* label, float* lo, float* hi, bool degrees) {
    float sc = ui_s();
    float a = degrees ? TL_RAD2DEG(*lo) : *lo, b = degrees ? TL_RAD2DEG(*hi) : *hi;
    ui_prop_label(label);
    igPushID_Str(label);
    igSetNextItemWidth((igGetContentRegionAvail().x - 4 * sc) * 0.5f);
    bool e = igDragFloat("##lo", &a, degrees ? 0.5f : 0.01f, -1e6f, 1e6f, degrees ? "%.1f°" : "%.3f", 0);
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(-1);
    e |= igDragFloat("##hi", &b, degrees ? 0.5f : 0.01f, -1e6f, 1e6f, degrees ? "%.1f°" : "%.3f", 0);
    igPopID();
    if (e) {
        *lo = degrees ? TL_DEG2RAD(a) : a;
        *hi = degrees ? TL_DEG2RAD(b) : b;
    }
    return e;
}

static bool combo_tr(const char* label, int* v, const char* const* msgids, int n) {
    const char* items[16];
    for (int i = 0; i < n && i < 16; i++) items[i] = TR(msgids[i]);
    return ui_prop_combo(label, v, items, n);
}

static bool combo_u8(const char* label, uint8_t* v, const char* const* msgids, int n) {
    int x = *v;
    if (!combo_tr(label, &x, msgids, n)) return false;
    *v = (uint8_t)x;
    return true;
}

static const char* const TRACK_AXES[6] = { "X", "Y", "Z", "-X", "-Y", "-Z" };
static const char* const AXES3[3] = { "X", "Y", "Z" };

// Who owns a constraint: a bone of an armature object, or an object (Scene.rig.ocons[ocon]).
typedef struct ConOwner {
    int object;
    Armature* arm;   // the bone's armature, NULL for an object constraint
    int bone;        // -1 for an object constraint
    int slot;        // the constraint's position in its stack (the i of "con<i>")
    int ocon;        // object constraint index, -1
} ConOwner;

// The armature holding the constraint's target bones: its own (target_obj "") or an armature object's.
static const Armature* con_target_armature(const Scene* s, const ConOwner* ow, const BoneConstraint* k) {
    if (!k->target_obj[0]) return ow->arm;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, k->target_obj) == 0) return object_armature_c(s, &s->objects[i]);
    return NULL;
}

static void target_object_combo(App* app, const ConOwner* ow, BoneConstraint* k, bool* changed) {
    const Scene* s = &app->scene;
    ui_prop_label(TR("Objeto alvo"));
    igSetNextItemWidth(-1);
    const char* own = ow->arm ? TR("(esta armature)") : TR("(nenhum)");
    if (igBeginCombo("##tobj", k->target_obj[0] ? k->target_obj : own, 0)) {
        if (igSelectable_Bool(own, !k->target_obj[0], 0, V2(0, 0))) {
            k->target_obj[0] = '\0';
            *changed = true;
        }
        for (int i = 0; i < s->object_count; i++) {
            if (i == ow->object) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->objects[i].name, strcmp(k->target_obj, s->objects[i].name) == 0, 0, V2(0, 0))) {
                snprintf(k->target_obj, sizeof k->target_obj, "%s", s->objects[i].name);
                if (!object_armature_c(s, &s->objects[i])) k->target[0] = '\0';
                *changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
}

// The fields of one constraint (any type, bone or object).
static void constraint_body(App* app, const ConOwner* ow, BoneConstraint* k, bool* changed) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    int type = k->type;
    bool limit = type == CON_LIMIT_LOCATION || type == CON_LIMIT_ROTATION || type == CON_LIMIT_SCALE;
    const Armature* ta = con_target_armature(s, ow, k);
    int self = ow->arm && ta == ow->arm ? ow->bone : -1;
    if (constraint_has_target(type) || constraint_uses_list(type)) target_object_combo(app, ow, k, changed);
    if (constraint_has_target(type) && ta) {
        ui_prop_label(k->target_obj[0] ? TR("Osso (opcional)") : TR("Alvo (osso)"));
        igSetNextItemWidth(-1);
        bone_combo("##target", ta, k->target, self, changed);
    }
    bool head_tail = type == CON_COPY_LOCATION || type == CON_COPY_TRANSFORMS || type == CON_DAMPED_TRACK ||
                     type == CON_STRETCH_TO || type == CON_TRACK_TO || type == CON_LOCKED_TRACK ||
                     type == CON_LIMIT_DISTANCE || type == CON_IK;
    if (head_tail && k->target[0]) *changed |= ui_prop_slider_float(TR("Cabeça / cauda"), &k->head_tail, 0.0f, 1.0f, "%.2f");
    // Spaces (Blender's): not for the chain solvers and the Armature constraint, which work in the armature.
    if (type != CON_IK && type != CON_SPLINE_IK && type != CON_ARMATURE) {
        static const char* bone_spaces[CON_SPACE_COUNT] = { N_("Mundo"), N_("Pose"), N_("Local com pai"), N_("Local"),
                                                            N_("Personalizado") };
        static const char* obj_spaces[2] = { N_("Mundo"), N_("Local") };
        int os = k->owner_space, ts = k->target_space;
        bool has_target_space = constraint_has_target(type);
        if (ow->arm) {
            if (combo_tr(TR("Espaço do dono"), &os, bone_spaces, CON_SPACE_COUNT)) k->owner_space = (uint8_t)os, *changed = true;
        } else {
            int o2 = os == CON_SPACE_LOCAL ? 1 : 0;
            if (combo_tr(TR("Espaço do dono"), &o2, obj_spaces, 2)) k->owner_space = o2 ? CON_SPACE_LOCAL : CON_SPACE_WORLD, *changed = true;
        }
        if (has_target_space) {
            bool target_bone = ta && k->target[0];
            if (target_bone) {
                if (combo_tr(TR("Espaço do alvo"), &ts, bone_spaces, CON_SPACE_COUNT)) k->target_space = (uint8_t)ts, *changed = true;
            } else {
                int t2 = ts == CON_SPACE_LOCAL ? 1 : 0;
                if (combo_tr(TR("Espaço do alvo"), &t2, obj_spaces, 2)) k->target_space = t2 ? CON_SPACE_LOCAL : CON_SPACE_WORLD, *changed = true;
            }
        }
        if (k->owner_space == CON_SPACE_CUSTOM || k->target_space == CON_SPACE_CUSTOM) { // the custom space's object, bone
            ui_prop_label(TR("Objeto do espaço"));
            if (igInputText("##csobj", k->space_obj, sizeof k->space_obj, 0, NULL, NULL)) *changed = true;
            ui_prop_label(TR("Osso do espaço"));
            if (igInputText("##csbone", k->space_bone, sizeof k->space_bone, 0, NULL, NULL)) *changed = true;
        }
    }
    switch (type) {
    case CON_IK: {
        static const char* solvers[2] = { N_("Standard (Blender)"), N_("FABRIK (Tlender antigo)") };
        const char* solver_items[2] = { TR(solvers[0]), TR(solvers[1]) };
        int solver = k->ik_solver;
        if (ui_prop_combo(TR("Solver"), &solver, solver_items, 2)) {
            k->ik_solver = (uint8_t)solver;
            *changed = true;
        }
        ui_tooltip(TR("Standard: o solver do Blender (polo pelos eixos X/Z da raiz, travas e limites IK de cada osso); "
                      "FABRIK: o de antes do Tlender (polo pela dobra da cadeia)"),
                   -1);
        ui_prop_label(TR("Alvo do polo"));
        igSetNextItemWidth(-1);
        bone_combo("##pole", ta, k->pole, self, changed);
        float deg = TL_RAD2DEG(k->pole_angle);
        if (ui_prop_float(TR("Ângulo do polo"), &deg, 0.5f, -180.0f, 180.0f, "%.1f°")) {
            k->pole_angle = TL_DEG2RAD(deg);
            *changed = true;
        }
        *changed |= ui_prop_int(TR("Comprimento da cadeia"), &k->chain, 0.1f, 0, 64, "%d");
        *changed |= ui_prop_int(TR("Iterações"), &k->iterations, 0.5f, 1, 10000, "%d");
        *changed |= ui_prop_check(TR("Usar cauda"), &k->use_tail);
        *changed |= ui_prop_check(TR("Esticar"), &k->stretch);
        if (k->ik_solver == IK_SOLVER_STANDARD) {
            *changed |= ui_prop_check(TR("Posição##ikpos"), &k->ik_use_location);
            if (k->ik_use_location) *changed |= ui_prop_float(TR("Peso da posição"), &k->ik_weight, 0.01f, 0.01f, 1.0f, "%.2f");
            *changed |= ui_prop_check(TR("Rotação##ikrot"), &k->ik_use_rotation);
            if (k->ik_use_rotation)
                *changed |= ui_prop_float(TR("Peso da rotação"), &k->ik_orient_weight, 0.01f, 0.01f, 1.0f, "%.2f");
        }
        break;
    }
    case CON_COPY_LOCATION:
    case CON_COPY_ROTATION:
    case CON_COPY_SCALE:
        axis_checks(TR("Eixos"), k->axis, changed);
        if (type != CON_COPY_SCALE) axis_checks(TR("Inverter"), k->invert, changed);
        if (type == CON_COPY_ROTATION) {
            euler_order_combo(k, changed);
            static const char* mixes[5] = { N_("Substituir"), N_("Deslocamento (legado)"), N_("Somar"), N_("Antes do original"),
                                            N_("Depois do original") };
            const char* items[5];
            for (int i = 0; i < 5; i++) items[i] = TR(mixes[i]);
            int mix = k->mix < 5 ? k->mix : 0;
            if (ui_prop_combo(TR("Mistura"), &mix, items, 5)) k->mix = (uint8_t)mix, k->offset = false, *changed = true;
        } else {
            *changed |= ui_prop_check(TR("Deslocamento (somar ao próprio)"), &k->offset);
        }
        if (type == CON_COPY_SCALE) {
            float power = k->power > 0.0f ? k->power : 1.0f;
            if (ui_prop_float(TR("Potência"), &power, 0.01f, 0.0f, 10.0f, "%.3f")) k->power = power, *changed = true;
            *changed |= ui_prop_check(TR("Uniforme"), &k->uniform);
            igBeginDisabled(!k->offset);
            *changed |= ui_prop_check(TR("Somar as escalas (Blender 2.7)"), &k->scale_add);
            igEndDisabled();
        }
        break;
    case CON_COPY_TRANSFORMS: {
        static const char* mixes[7] = { N_("Substituir"), N_("Antes do original (alinhado)"), N_("Depois do original (alinhado)"),
                                        N_("Antes do original (canais separados)"), N_("Depois do original (canais separados)"),
                                        N_("Antes do original (completo)"), N_("Depois do original (completo)") };
        const char* items[7];
        for (int i = 0; i < 7; i++) items[i] = TR(mixes[i]);
        int mix = k->mix < 7 ? k->mix : 0;
        if (ui_prop_combo(TR("Mistura"), &mix, items, 7)) k->mix = (uint8_t)mix, *changed = true;
        *changed |= ui_prop_check(TR("Tirar o cisalhamento do alvo"), &k->remove_shear);
        break;
    }
    case CON_DAMPED_TRACK: *changed |= ui_prop_combo(TR("Eixo"), &k->track, TRACK_AXES, 6); break;
    case CON_STRETCH_TO: {
        *changed |= ui_prop_float(TR("Volume"), &k->volume, 0.01f, 0.0f, 100.0f, "%.3f");
        static const char* vols[4] = { N_("XZ"), N_("X"), N_("Z"), N_("Nenhum") };
        static const char* keeps[3] = { N_("Girar (como o Damped Track)"), N_("Manter X"), N_("Manter Z") };
        const char* vi[4] = { TR(vols[0]), TR(vols[1]), TR(vols[2]), TR(vols[3]) };
        const char* ki[3] = { TR(keeps[0]), TR(keeps[1]), TR(keeps[2]) };
        int vm = k->volume_mode < 4 ? k->volume_mode : 0, km = k->stretch_keep < 3 ? k->stretch_keep : 0;
        if (ui_prop_combo(TR("Preservar volume em"), &vm, vi, 4)) k->volume_mode = (uint8_t)vm, *changed = true;
        if (ui_prop_combo(TR("Rotação"), &km, ki, 3)) k->stretch_keep = (uint8_t)km, *changed = true;
        *changed |= ui_prop_float(TR("Comprimento em repouso"), &k->rest_length, 0.001f, 0.0f, 1000.0f, "%.3f m");
        ui_tooltip(TR("0: o comprimento do osso"), -1);
        break;
    }
    case CON_LIMIT_LOCATION:
    case CON_LIMIT_ROTATION:
    case CON_LIMIT_SCALE: {
        bool rot = type == CON_LIMIT_ROTATION;
        if (rot) {
            euler_order_combo(k, changed);
            bool legacy = !k->wrap_limit;
            if (ui_prop_check(TR("Comportamento antigo"), &legacy)) k->wrap_limit = !legacy, *changed = true;
            ui_tooltip(TR("Ligado: cada ângulo só é preso ao intervalo; desligado (Blender 4.2+): o ângulo vai para o limite mais perto no círculo"),
                       -1);
        }
        *changed |= ui_prop_check(TR("Afetar transformação"), &k->limit_transform);
        ui_tooltip(TR("Ligado: G, R, S e o manipulador param no limite (o valor não passa dele); desligado: o valor passa e só o resultado é preso"),
                   -1);
        for (int ax = 0; ax < 3; ax++) {
            igPushID_Int(ax);
            char lbl[32];
            snprintf(lbl, sizeof lbl, "%s %s", TR("Limitar"), AXES3[ax]);
            *changed |= ui_prop_check(lbl, &k->axis[ax]);
            igBeginDisabled(!k->axis[ax]);
            *changed |= range_row(TR("Mín. / máx."), &k->min[ax], &k->max[ax], rot);
            igEndDisabled();
            igPopID();
        }
        break;
    }
    case CON_CHILD_OF: {
        axis_bits(TR("Localização"), &k->childof.channels, 0, changed);
        axis_bits(TR("Rotação"), &k->childof.channels, 3, changed);
        axis_bits(TR("Escala"), &k->childof.channels, 6, changed);
        if (ui_button(TR("Definir inverso"), ICON_NONE, 0)) {
            rig_childof_set_inverse(s, ow->object, ow->bone, ow->arm ? ow->slot : ow->ocon);
            undo_push(app, N_("Definir inverso"));
        }
        ui_tooltip(TR("O dono fica onde está e passa a seguir o alvo a partir daqui (o pai da troca de espaço)"), -1);
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Limpar inverso"), ICON_NONE, 0)) {
            rig_childof_clear_inverse(s, ow->object, ow->bone, ow->arm ? ow->slot : ow->ocon);
            undo_push(app, N_("Limpar inverso"));
        }
        break;
    }
    case CON_ARMATURE:
    case CON_SPLINE_IK: {
        int n = con_list_count(k), remove = -1;
        igSeparatorText(type == CON_ARMATURE ? TR("Ossos pais e pesos") : TR("Ossos de controle (da raiz à ponta)"));
        for (int j = 0; j < n; j++) {
            igPushID_Int(j);
            char nm[TL_BONE_NAME_LEN];
            con_list_get(k, j, nm);
            bool c = false;
            float bw = type == CON_ARMATURE ? 0.5f : 1.0f;
            igSetNextItemWidth((igGetContentRegionAvail().x - igGetFrameHeight() - 6 * sc) * bw);
            bone_combo("##lb", ta, nm, self, &c);
            if (c && nm[0]) {
                char names[TL_CON_LIST_MAX][TL_BONE_NAME_LEN];
                const char* ptr[TL_CON_LIST_MAX];
                for (int i = 0; i < n; i++) {
                    if (i == j) snprintf(names[i], sizeof names[i], "%s", nm);
                    else con_list_get(k, i, names[i]);
                    ptr[i] = names[i];
                }
                if (con_list_set(k, ptr, n)) *changed = true;
            }
            if (type == CON_ARMATURE) {
                igSameLine(0, 4 * sc);
                char path[24], mid[32];
                snprintf(path, sizeof path, "con%d.w%d", ow->slot, j);
                snprintf(mid, sizeof mid, "##wmenu%d", j);
                int colors = ui_driven_push(app, ow->object, ow->arm ? ow->arm->bones[ow->bone].name : "", CH_PROP, 1, path);
                igSetNextItemWidth(igGetContentRegionAvail().x - igGetFrameHeight() - 4 * sc);
                *changed |= ui_slider_float("##w", &k->list.weight[j], 0.0f, 1.0f, TR("Peso %.3f"));
                if (colors) igPopStyleColor(colors);
                ui_channel_menu(app, mid, ow->object, ow->arm ? ow->arm->bones[ow->bone].name : "", CH_PROP, 1, path);
            }
            igSameLine(0, 4 * sc);
            if (ui_icon_button("##lrm", ICON_CLOSE, false, NULL)) remove = j;
            igPopID();
        }
        if (remove >= 0) {
            con_list_remove(k, remove);
            *changed = true;
        }
        igBeginDisabled(n >= TL_CON_LIST_MAX || !ta);
        if (ui_button(TR("Adicionar osso"), ICON_ADD, 0)) igOpenPopup_Str("##listadd", 0);
        igEndDisabled();
        if (igBeginPopup("##listadd", 0)) {
            for (int b = 0; ta && b < ta->bone_count; b++) {
                if (b == self) continue;
                igPushID_Int(b);
                if (igSelectable_Bool(ta->bones[b].name, false, 0, V2(0, 0))) {
                    if (con_list_add(k, ta->bones[b].name, 1.0f)) *changed = true;
                    else app_set_status(app, TR("A lista está cheia (8 ossos ou nomes longos demais)"));
                }
                igPopID();
            }
            igEndPopup();
        }
        if (type == CON_SPLINE_IK) {
            igSeparatorText(TR("Cadeia"));
            *changed |= ui_prop_int(TR("Comprimento da cadeia"), &k->chain, 0.1f, 1, 64, "%d");
            static const char* ys[3] = { N_("Nenhuma"), N_("Ajustar à curva"), N_("Original do osso") };
            static const char* xzs[4] = { N_("Nenhuma"), N_("Original do osso"), N_("Inversa"), N_("Preservar volume") };
            *changed |= combo_u8(TR("Modo de escala Y"), &k->list.y_scale, ys, 3);
            *changed |= combo_u8(TR("Modo de escala X/Z"), &k->list.xz_scale, xzs, 4);
            *changed |= ui_prop_check(TR("Divisões iguais"), &k->list.even);
            *changed |= ui_prop_check(TR("Tangentes e twist dos controles"), &k->list.use_ctrl_rot);
            ui_tooltip(TR("O eixo Y de cada controle dá a direção da curva e a rotação dele em Y torce a cadeia; "
                          "desligado, a curva passa pelos controles (Catmull-Rom) sem twist"),
                       -1);
        }
        break;
    }
    case CON_TRANSFORMATION: {
        static const char* kinds[3] = { N_("Localização"), N_("Rotação"), N_("Escala") };
        int from = k->xform.from, to = k->xform.to;
        bool m = combo_tr(TR("De"), &from, kinds, 3);
        m |= combo_tr(TR("Para"), &to, kinds, 3);
        if (m) {
            constraint_xform_set_mode(k, from, to);
            *changed = true;
        }
        *changed |= ui_prop_check(TR("Extrapolar"), &k->xform.extrapolate);
        igSeparatorText(TR("Faixa do alvo"));
        for (int ax = 0; ax < 3; ax++) {
            igPushID_Int(ax);
            *changed |= range_row(AXES3[ax], &k->xform.from_min[ax], &k->xform.from_max[ax], k->xform.from == 1);
            igPopID();
        }
        igSeparatorText(TR("Faixa do dono"));
        for (int ax = 0; ax < 3; ax++) {
            igPushID_Int(10 + ax);
            char lbl[32];
            snprintf(lbl, sizeof lbl, "%s %s", TR("Fonte de"), AXES3[ax]);
            *changed |= combo_u8(lbl, &k->xform.map[ax], AXES3, 3);
            *changed |= range_row(AXES3[ax], &k->xform.to_min[ax], &k->xform.to_max[ax], k->xform.to == 1);
            igPopID();
        }
        if (k->xform.to == 1) {
            static const char* mixes[5] = { N_("Substituir"), N_("Somar"), "", N_("Antes do original"), N_("Depois do original") };
            int mix = k->xform.mix;
            const char* items[4] = { TR(mixes[0]), TR(mixes[1]), TR(mixes[3]), TR(mixes[4]) };
            int pick = mix == MIX_REPLACE ? 0 : mix == MIX_BEFORE ? 2 : mix == MIX_AFTER ? 3 : 1;
            if (ui_prop_combo(TR("Mistura"), &pick, items, 4)) {
                k->xform.mix = (uint8_t)(pick == 0 ? MIX_REPLACE : pick == 2 ? MIX_BEFORE : pick == 3 ? MIX_AFTER : MIX_ADD);
                *changed = true;
            }
        } else {
            const char* items[2] = { TR("Substituir"), k->xform.to == 2 ? TR("Multiplicar") : TR("Somar") };
            int pick = k->xform.mix == MIX_REPLACE ? 0 : 1;
            if (ui_prop_combo(TR("Mistura"), &pick, items, 2)) {
                k->xform.mix = (uint8_t)(pick == 0 ? MIX_REPLACE : k->xform.to == 2 ? MIX_MULTIPLY : MIX_ADD);
                *changed = true;
            }
        }
        break;
    }
    case CON_TRACK_TO:
        *changed |= ui_prop_combo(TR("Eixo que aponta"), &k->track, TRACK_AXES, 6);
        *changed |= combo_u8(TR("Eixo para cima"), &k->xform.up, AXES3, 3);
        *changed |= ui_prop_check(TR("Z do alvo é para cima"), &k->xform.target_z);
        break;
    case CON_LOCKED_TRACK:
        *changed |= ui_prop_combo(TR("Eixo que aponta"), &k->track, TRACK_AXES, 6);
        *changed |= combo_u8(TR("Eixo travado"), &k->xform.up, AXES3, 3);
        break;
    case CON_LIMIT_DISTANCE: {
        static const char* modes[3] = { N_("Dentro"), N_("Fora"), N_("Na superfície") };
        *changed |= ui_prop_float(TR("Distância"), &k->dist.distance, 0.01f, 0.0f, 1e6f, "%.3f m");
        ui_tooltip(TR("0: a distância atual na próxima avaliação"), -1);
        *changed |= combo_u8(TR("Modo"), &k->dist.mode, modes, 3);
        break;
    }
    case CON_MAINTAIN_VOLUME: {
        static const char* modes[3] = { N_("Estrito"), N_("Uniforme"), N_("Um eixo") };
        *changed |= combo_u8(TR("Eixo livre"), &k->vol.free_axis, AXES3, 3);
        *changed |= combo_u8(TR("Modo"), &k->vol.mode, modes, 3);
        *changed |= ui_prop_float(TR("Volume"), &k->volume, 0.01f, 0.001f, 100.0f, "%.3f");
        break;
    }
    case CON_CAMERA_SOLVER: { // Blender's: the active clip, or a clip of the scene
        *changed |= igCheckbox(TR("Clipe ativo"), &k->solver.active_clip);
        ui_tooltip(TR("Segue a câmera resolvida do clipe ativo da cena (o do editor de clipes)"), -1);
        igBeginDisabled(k->solver.active_clip);
        ui_prop_label(TR("Clipe"));
        igSetNextItemWidth(-1);
        const TrackingData* td = s->tracking;
        if (igBeginCombo("##solver_clip", k->solver.clip[0] ? k->solver.clip : TR("(nenhum)"), 0)) {
            for (int i = 0; td && i < td->clip_count; i++) {
                igPushID_Int(i);
                if (igSelectable_Bool(td->clips[i].name, strcmp(k->solver.clip, td->clips[i].name) == 0, 0, V2(0, 0))) {
                    snprintf(k->solver.clip, sizeof k->solver.clip, "%s", td->clips[i].name);
                    *changed = true;
                }
                igPopID();
            }
            igEndCombo();
        }
        igEndDisabled();
        break;
    }
    case CON_ACTION: {
        ui_prop_label(TR("Action"));
        igSetNextItemWidth(-1);
        if (igBeginCombo("##act", k->act.action[0] ? k->act.action : TR("(nenhuma)"), 0)) {
            for (int i = 0; i < s->action_cap; i++) {
                if (!s->actions[i].used) continue;
                igPushID_Int(i);
                if (igSelectable_Bool(s->actions[i].name, strcmp(k->act.action, s->actions[i].name) == 0, 0, V2(0, 0))) {
                    snprintf(k->act.action, sizeof k->act.action, "%s", s->actions[i].name);
                    *changed = true;
                }
                igPopID();
            }
            igEndCombo();
        }
        static const char* chans[CONCH_COUNT] = { N_("Localização X"), N_("Localização Y"), N_("Localização Z"),
                                                  N_("Rotação X"),     N_("Rotação Y"),     N_("Rotação Z"),
                                                  N_("Escala X"),      N_("Escala Y"),      N_("Escala Z") };
        *changed |= combo_u8(TR("Canal do alvo"), &k->act.channel, chans, CONCH_COUNT);
        bool rot = k->act.channel >= CONCH_ROT_X && k->act.channel <= CONCH_ROT_Z;
        *changed |= range_row(TR("Mín. / máx."), &k->act.min, &k->act.max, rot);
        float fr[2] = { k->act.frame_start, k->act.frame_end };
        ui_prop_label(TR("Quadros"));
        if (igDragFloat2("##frames", fr, 0.5f, -1e6f, 1e6f, "%.0f", 0)) {
            k->act.frame_start = fr[0];
            k->act.frame_end = fr[1];
            *changed = true;
        }
        static const char* mixes[ACTMIX_COUNT] = { N_("Antes (completo)"), N_("Antes (escala alinhada)"),
                                                   N_("Antes (canais separados)"), N_("Depois (completo)"),
                                                   N_("Depois (escala alinhada)"), N_("Depois (canais separados)") };
        *changed |= combo_u8(TR("Mistura"), &k->act.mix, mixes, ACTMIX_COUNT);
        break;
    }
    default: break;
    }
}

// Influence with its keyframe button, purple when driven (the prop "con<i>" of the bone or object).
static void influence_row(App* app, const ConOwner* ow, BoneConstraint* k, bool* changed) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    const char* bone = ow->arm ? ow->arm->bones[ow->bone].name : "";
    char prop[16];
    snprintf(prop, sizeof prop, "con%d", ow->slot);
    bool keyed = false;
    {
        const Action* act = scene_action_c(s, s->objects[ow->object].layer_action[s->layer_active]);
        const FCurve* cu = act ? action_find_curve_c(act, bone, CH_PROP, prop) : NULL;
        keyed = cu && fcurve_find_key(cu, (float)s->frame_current) >= 0;
    }
    int colors = ui_driven_push(app, ow->object, bone, CH_PROP, 1, prop);
    float key_w = igGetFrameHeight() * 1.15f + 2 * sc; // the keyframe button after the slider
    ui_panel_push_pad(key_w);
    bool slid = ui_prop_slider_float(TR("Influência"), &k->influence, 0.0f, 1.0f, "%.3f");
    ui_panel_pop_pad(key_w);
    if (slid) {
        *changed = true;
        if (app->autokey) anim_key_prop(s, ow->object, bone, prop, k->influence, (float)s->frame_current, s->layer_active);
    }
    if (colors) igPopStyleColor(colors);
    char mid[32];
    snprintf(mid, sizeof mid, "##infl%d", ow->slot);
    ui_channel_menu(app, mid, ow->object, bone, CH_PROP, 1, prop);
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##ikey", keyed ? ICON_KEYFRAME_FILLED : ICON_KEYFRAME, keyed, NULL)) {
        anim_key_prop(s, ow->object, bone, prop, k->influence, (float)s->frame_current, s->layer_active);
        undo_push(app, N_("Keyframe da influência"));
    }
    ui_tooltip(TR("Keyframe da influência (troca IK/FK animada)"), -1);
}

// Blender's Add Constraint: a dropdown with a submenu per column (Transform, Tracking, Relationship; Motion Tracking has
// no type yet) and a type-to-search field, from constraint_stack.c's table. Returns the chosen type, 0.
static int add_constraint_menu(const char* id, const char* label, bool object, bool full) {
    char pop[48];
    snprintf(pop, sizeof pop, "%s_menu", id);
    if (ui_dropdown_button(id, ICON_CONSTRAINT, label, igGetContentRegionAvail().x)) igOpenPopup_Str(pop, 0);
    ImVec2_c b = igGetItemRectMin(), e = igGetItemRectMax();
    igSetNextWindowPos(V2(b.x, e.y + 2.0f), ImGuiCond_Appearing, V2(0, 0));
    if (!igBeginPopup(pop, 0)) return 0;
    int picked = 0;
    static UiSearch search;
    bool searching = ui_search_begin(&search, TR("Buscar..."));
    for (int g = 0; g < CONG_COUNT; g++) {
        int types[16];
        int n = constraint_group_types(g, object, types, 16);
        if (!n) continue;
        if (searching) {
            for (int k = 0; k < n; k++) {
                char text[128];
                snprintf(text, sizeof text, "%s %s", TR(constraint_type_name(types[k])), TR(constraint_group_name(g)));
                if (!full && ui_search_match(text, search.query) &&
                    ui_search_item(&search, icon_constraint(types[k]), TR(constraint_type_name(types[k])),
                                   TR(constraint_group_name(g)))) {
                    picked = types[k];
                    igCloseCurrentPopup();
                }
            }
        } else if (ui_begin_menu(ICON_NONE, TR(constraint_group_name(g)), true)) {
            for (int k = 0; k < n; k++)
                if (ui_menu_item(icon_constraint(types[k]), TR(constraint_type_name(types[k])), -1, false, !full)) picked = types[k];
            igEndMenu();
        }
    }
    ui_search_end(&search);
    if (full) igTextDisabled("%s", TR("A pilha está cheia (8 restrições)."));
    igEndPopup();
    return picked;
}

// The panel's menu (Blender's dropdown in the header): the chosen operation, run after the stack is drawn.
static void con_panel_menu(int pos, int count, int* op, int* op_pos) {
    int pick = -1;
    if (ui_menu_item(ICON_CHECK, TR("Aplicar"), KM_MOD_APPLY, false, true)) pick = CONOP_APPLY;
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_PROPS_CON_DUPLICATE, false, count < TL_BONE_MAX_CONSTRAINTS))
        pick = CONOP_DUPLICATE;
    if (ui_menu_item(ICON_DUPLICATE, TR("Copiar"), KM_MOD_COPY, false, true)) pick = CONOP_COPY;
    if (ui_menu_item(ICON_DUPLICATE, TR("Copiar para selecionados"), -1, false, true)) pick = CONOP_COPY_TO_SELECTED;
    igSeparator();
    if (ui_menu_item(ICON_TRIA_UP, TR("Mover para o primeiro"), -1, false, pos > 0)) pick = CONOP_MOVE_FIRST;
    if (ui_menu_item(ICON_TRIA_DOWN, TR("Mover para o último"), -1, false, pos < count - 1)) pick = CONOP_MOVE_LAST;
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Remover"), KM_MOD_DELETE, false, true)) pick = CONOP_DELETE;
    if (pick >= 0) {
        *op = pick;
        *op_pos = pos;
    }
}

// A constraint that can't work (Blender draws its header red): a target it needs is missing.
static bool constraint_invalid(const BoneConstraint* k, bool object) {
    if (constraint_uses_list(k->type)) return k->list.names[0] == 0;
    if (!constraint_has_target(k->type)) return false;
    return object ? k->target_obj[0] == 0 : (k->target_obj[0] == 0 && k->target[0] == 0);
}

typedef struct ConStackUi {
    int op, op_pos, move_from, move_to, hover;
} ConStackUi;

// One constraint: the shared stack panel (ui_stack.c) with the enabled toggle and, when open, its settings and its
// influence at the bottom, as Blender's.
static void constraint_panel(App* app, ConOwner* ow, BoneConstraint* k, int count, const char* dnd, ConStackUi* u) {
    ImGuiStorage* st = igGetStateStorage();
    ImGuiID open_id = igGetID_Str(k->name); // open or closed, per constraint name
    UiStackPanel p;
    memset(&p, 0, sizeof p);
    p.dnd_type = dnd;
    p.index = ow->slot;
    p.icon = icon_constraint(k->type);
    p.error = constraint_invalid(k, ow->arm == NULL);
    p.name = k->name;
    p.expanded = ImGuiStorage_GetBool(st, open_id, true);
    p.toggle_count = 1;
    p.toggles[0] = (UiStackToggle){ ICON_EYE_OPEN, ICON_EYE_CLOSED, k->enabled, TR("Ligar / desligar a restrição") };
    p.remove_action = KM_MOD_DELETE;
    UiStackEvent e;
    bool changed = false;
    ui_stack_panel_begin(&p, &e);
    if (igBeginPopup(UI_STACK_MENU, 0)) {
        con_panel_menu(ow->slot, count, &u->op, &u->op_pos);
        igEndPopup();
    }
    if (p.expanded) {
        if (p.error) {
            igPushStyleColor_Vec4(ImGuiCol_Text, V4(1.0f, 0.5f, 0.45f, 1.0f));
            igTextWrapped("%s", TR("Falta o alvo: a restrição não faz nada."));
            igPopStyleColor(1);
        }
        constraint_body(app, ow, k, &changed);
        influence_row(app, ow, k, &changed);
    }
    ui_stack_panel_end(&p, &e);
    Scene* s = &app->scene;
    ConOwnerRef ref = { ow->object, ow->arm ? ow->bone : -1 };
    if (e.expand) ImGuiStorage_SetBool(st, open_id, !p.expanded);
    if (e.renamed && con_stack_rename(s, ref, ow->slot, e.name)) undo_push(app, N_("Renomear restrição"));
    if (e.toggled == 0) {
        k->enabled = !k->enabled;
        changed = true;
    }
    if (e.remove) {
        u->op = CONOP_DELETE;
        u->op_pos = ow->slot;
    }
    if (e.hovered) u->hover = ow->slot;
    if (e.move_to >= 0) {
        u->move_from = e.move_from;
        u->move_to = e.move_to;
    }
    if (changed) {
        if (ow->arm) armature_update(ow->arm);
        rig_touch(s);
        scene_update_world(s);
    }
    if (e.toggled == 0 || igIsItemDeactivatedAfterEdit() || (changed && !igIsAnyItemActive()))
        undo_push(app, ow->arm ? N_("Restrição de osso") : N_("Restrição de objeto"));
}

// The pending operation of a stack (the menu, remove, a drag, the shortcuts over a panel), with its undo step.
static void con_stack_finish(App* app, ConOwnerRef ref, ConStackUi* u) {
    Scene* s = &app->scene;
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !igGetIO_Nil()->WantTextInput && !igIsAnyItemActive();
    if (u->op < 0 && hovered) { // Blender's shortcuts over a panel: Ctrl+A, Shift+D, Ctrl+X / Delete, Ctrl+C; Ctrl+V anywhere
        if (u->hover >= 0) {
            if (input_action(app, KM_MOD_APPLY)) u->op = CONOP_APPLY;
            else if (input_action(app, KM_PROPS_CON_DUPLICATE)) u->op = CONOP_DUPLICATE;
            else if (input_action(app, KM_MOD_DELETE)) u->op = CONOP_DELETE;
            else if (input_action(app, KM_MOD_COPY)) u->op = CONOP_COPY;
            u->op_pos = u->hover;
        }
        if (u->op < 0 && input_action(app, KM_MOD_PASTE)) u->op = CONOP_PASTE;
    }
    if (u->op < 0 && u->move_from >= 0) {
        u->op = CONOP_MOVE_TO;
        u->op_pos = u->move_from;
    }
    if (u->op < 0) return;
    static const char* const undo_names[CONOP_COUNT] = { N_("Aplicar restrição"), N_("Duplicar restrição"),
                                                          N_("Copiar restrição para selecionados"), N_("Mover restrição"),
                                                          N_("Mover restrição"), N_("Mover restrição"), N_("Remover restrição"),
                                                          NULL, N_("Colar restrição") };
    int r = con_stack_op(s, ref, u->op_pos, u->op, u->move_to);
    if (u->op == CONOP_COPY_TO_SELECTED)
        app_set_status(app, ref.bone >= 0 ? TR("Restrição copiada para %d osso(s)") : TR("Restrição copiada para %d objeto(s)"),
                       r > 0 ? r : 0);
    else if (u->op == CONOP_COPY && r > 0) app_set_status(app, "%s", TR("Restrição copiada"));
    else if (u->op == CONOP_PASTE && r < 0) app_set_status(app, "%s", TR("Nada para colar (ou a pilha está cheia)"));
    bool done = u->op == CONOP_COPY_TO_SELECTED ? r > 0 : r >= 0;
    if (done && undo_names[u->op]) undo_push(app, undo_names[u->op]);
}

void ui_bone_constraints_tab(App* app) {
    Scene* s = &app->scene;
    int obj = s->active;
    Armature* a = obj >= 0 && obj < s->object_count ? object_armature(s, &s->objects[obj]) : NULL;
    if (!a || a->active < 0 || a->active >= a->bone_count) {
        igTextDisabled(TR("Nenhum osso ativo."));
        igTextWrapped(TR("Selecione um osso no Modo Pose para adicionar restrições (IK, copiar transformações, limites)."));
        return;
    }
    Bone* b = &a->bones[a->active];
    ConOwnerRef ref = { obj, a->active };
    if (rig_bone_in_cycle(s, a, a->active)) {
        igPushStyleColor_Vec4(ImGuiCol_Text, V4(1.0f, 0.45f, 0.4f, 1.0f));
        igTextWrapped(TR("Este osso está numa dependência circular: %s"), rig_cycle_text(s));
        igPopStyleColor(1);
    }
    int t = add_constraint_menu("##addcon", TR("Adicionar restrição de osso"), false, b->con_count >= TL_BONE_MAX_CONSTRAINTS);
    if (t && con_stack_add(s, ref, t) >= 0) undo_push(app, N_("Adicionar restrição"));
    ConStackUi u = { -1, -1, -1, -1, -1 };
    int n = b->con_count;
    for (int c = 0; c < n; c++) {
        igPushID_Int(c);
        ConOwner ow = { obj, a, a->active, c, -1 };
        constraint_panel(app, &ow, &b->cons[c], n, "bonecons", &u);
        igPopID();
        igDummy(V2(0, 2 * ui_s()));
    }
    con_stack_finish(app, ref, &u);
}

void ui_object_constraints_tab(App* app) {
    Scene* s = &app->scene;
    int obj = s->active;
    if (obj < 0 || obj >= s->object_count) {
        igTextDisabled(TR("Nenhum objeto ativo."));
        return;
    }
    ConOwnerRef ref = { obj, -1 };
    int idx[TL_BONE_MAX_CONSTRAINTS];
    int n = rig_ocons_of(s, obj, idx, TL_BONE_MAX_CONSTRAINTS);
    int t = add_constraint_menu("##addocon", TR("Adicionar restrição de objeto"), true, n >= TL_BONE_MAX_CONSTRAINTS);
    if (t && con_stack_add(s, ref, t) >= 0) {
        undo_push(app, N_("Adicionar restrição"));
        n = rig_ocons_of(s, obj, idx, TL_BONE_MAX_CONSTRAINTS);
    }
    if (!n) igTextWrapped(TR("Restrições do objeto inteiro: filho de (troca de espaço), copiar, rastrear, limitar..."));
    ConStackUi u = { -1, -1, -1, -1, -1 };
    for (int c = 0; c < n; c++) {
        igPushID_Int(c);
        ConOwner ow = { obj, NULL, -1, c, idx[c] };
        constraint_panel(app, &ow, &s->rig.ocons[idx[c]].c, n, "objcons", &u);
        igPopID();
        igDummy(V2(0, 2 * ui_s()));
    }
    con_stack_finish(app, ref, &u);
}

void ui_armature_collections_panel(App* app, Armature* a) {
    float sc = app->ui_scale;
    if (igCheckbox(TR("Formas de controle"), &a->show_shapes)) undo_push(app, N_("Exibição da armature"));
    igSetItemTooltip(TR("Ossos com forma de controle a desenham (círculo, cubo...) em vez do osso"));
    igSeparatorText(TR("Coleções de ossos"));
    for (int c = 0; c < a->collection_count; c++) {
        BoneCollection* bc = &a->collections[c];
        igPushID_Int(c);
        if (ui_icon_button("##vis", bc->visible ? ICON_EYE_OPEN : ICON_EYE_CLOSED, false, NULL)) {
            bc->visible = !bc->visible;
            undo_push(app, N_("Visibilidade da coleção"));
        }
        igSameLine(0, 4 * sc);
        if (ui_icon_button("##inpanel", ICON_RIG_PANEL, bc->panel_show, TR("Mostrar no painel de rig (o painel lateral da vista 3D)"))) {
            rig_panel_set_shown(a, c, !bc->panel_show);
            undo_push(app, N_("Painel de rig"));
        }
        igSameLine(0, 4 * sc);
        if (igSelectable_Bool(bc->name, a->collection_active == c, ImGuiSelectableFlags_AllowDoubleClick, V2(0, 0)))
            a->collection_active = c;
        char new_name[TL_BONE_NAME_LEN];
        if (ui_rename_item(bc->name, new_name, sizeof new_name, false, 0.0f) && new_name[0]) {
            snprintf(bc->name, sizeof bc->name, "%s", new_name);
            undo_push(app, N_("Renomear coleção"));
        }
        igPopID();
    }
    ui_rigpanel_collection_options(app, a, a->collection_active);
    if (ui_icon_button("##cadd", ICON_ADD, false, NULL)) {
        armature_collection_add(a, "Bones");
        undo_push(app, N_("Nova coleção de ossos"));
    }
    ui_tooltip(TR("Nova coleção de ossos"), -1);
    igSameLine(0, 2 * sc);
    igBeginDisabled(a->collection_count == 0);
    if (ui_icon_button("##crm", ICON_TRASH, false, NULL)) {
        armature_collection_remove(a, a->collection_active);
        undo_push(app, N_("Excluir coleção de ossos"));
    }
    igSameLine(0, 6 * sc);
    int ci = a->collection_active;
    if (ui_button(TR("Atribuir"), ICON_NONE, 0) && ci < a->collection_count) {
        for (int b = 0; b < a->bone_count; b++)
            if (a->bones[b].select) a->bones[b].collections |= 1u << ci;
        undo_push(app, N_("Atribuir à coleção"));
    }
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Remover"), ICON_NONE, 0) && ci < a->collection_count) {
        for (int b = 0; b < a->bone_count; b++)
            if (a->bones[b].select) a->bones[b].collections &= ~(1u << ci);
        undo_push(app, N_("Remover da coleção"));
    }
    igSameLine(0, 2 * sc);
    if (ui_button(TR("Selecionar"), ICON_NONE, 0) && ci < a->collection_count) {
        for (int b = 0; b < a->bone_count; b++)
            if ((a->bones[b].collections >> ci) & 1u) a->bones[b].select = true;
        undo_push(app, N_("Selecionar ossos"));
    }
    igEndDisabled();
}

void ui_object_anim_panel(App* app, int object) {
    Scene* s = &app->scene;
    if (object < 0 || object >= s->object_count) return;
    Object* o = &s->objects[object];
    float sc = app->ui_scale;
    igSeparatorText(TR("Animação"));
    for (int l = 0; l < s->layer_count; l++) {
        igPushID_Int(l);
        ui_prop_label(s->layers[l].name);
        Action* act = scene_action(s, o->layer_action[l]);
        igSetNextItemWidth(-1);
        if (igBeginCombo("##act", act ? act->name : TR("(nenhuma)"), 0)) {
            if (igSelectable_Bool(TR("(nenhuma)"), !act, 0, V2(0, 0))) {
                o->layer_action[l] = -1;
                app_anim_changed(app);
                undo_push(app, N_("Trocar action"));
            }
            for (int i = 0; i < s->action_cap; i++) {
                if (!s->actions[i].used || s->actions[i].is_pose) continue;
                igPushID_Int(i);
                if (igSelectable_Bool(s->actions[i].name, o->layer_action[l] == i, 0, V2(0, 0))) {
                    o->layer_action[l] = i;
                    app_anim_changed(app);
                    undo_push(app, N_("Trocar action"));
                }
                igPopID();
            }
            igEndCombo();
        }
        igPopID();
    }
    if (o->type != OBJ_ARMATURE) return;
    ui_prop_label(TR("AnimGraph"));
    AnimGraph* g = scene_graph(s, o->anim_graph);
    igSetNextItemWidth(igGetContentRegionAvail().x - igGetFrameHeight() - 4 * sc);
    if (igBeginCombo("##agraph", g ? g->name : TR("(nenhum)"), 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), !g, 0, V2(0, 0))) {
            o->anim_graph = -1;
            o->anim_graph_on = false;
            app_anim_changed(app);
            undo_push(app, N_("AnimGraph do objeto"));
        }
        for (int i = 0; i < s->graph_cap; i++) {
            if (!s->graphs[i].used) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(s->graphs[i].name, o->anim_graph == i, 0, V2(0, 0))) {
                o->anim_graph = i;
                o->anim_graph_on = true;
                app_anim_changed(app);
                undo_push(app, N_("AnimGraph do objeto"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSameLine(0, 4 * sc);
    if (ui_icon_button("##agnew", ICON_ADD, false, NULL)) app_graph_new(app);
    ui_tooltip(TR("Novo AnimGraph para esta armature"), -1);
    if (g && ui_prop_check(TR("AnimGraph ativo"), &o->anim_graph_on)) {
        app_anim_changed(app);
        undo_push(app, N_("AnimGraph do objeto"));
    }
}

// ---------------------------------------------------------------------------
// Menus
// ---------------------------------------------------------------------------

void ui_key_menu_items(App* app) {
    const Scene* s = &app->scene;
    igSeparatorText(TR("Inserir keyframe"));
    if (s->layer_count > 1) igTextDisabled(TR("Camada: %s"), s->layers[s->layer_active].name);
    static const struct {
        const char* label;
        int channels;
    } items[] = { { N_("Localização"), KEY_LOC },
                  { N_("Rotação"), KEY_ROT },
                  { N_("Escala"), KEY_SCALE },
                  { N_("Localização e rotação"), KEY_LOC | KEY_ROT },
                  { N_("Localização, rotação e escala"), KEY_ALL } };
    for (size_t i = 0; i < sizeof items / sizeof items[0]; i++)
        if (igMenuItem_Bool(TR(items[i].label), NULL, false, true)) app_insert_keyframe_channels(app, items[i].channels);
    if (app_pose_armature(app)) {
        igSeparator();
        if (igMenuItem_Bool(TR("Visual (com restrições)"), NULL, false, true)) {
            // Blender's Visual keying: the constrained pose becomes the channels, then keys.
            app_apply_visual(app);
            app_insert_keyframe(app);
        }
    }
}

void ui_pose_menu_items(App* app) {
    Armature* a = app_pose_armature(app);
    if (!a) return;
    igSeparator();
    if (ui_menu_item(ICON_DUPLICATE, TR("Copiar pose"), KM_POSE_COPY, false, true)) app_pose_copy(app);
    if (ui_menu_item(ICON_NONE, TR("Colar pose"), KM_POSE_PASTE, false, true)) app_pose_paste(app, false);
    if (ui_menu_item(ICON_NONE, TR("Colar pose espelhada"), KM_POSE_PASTE_FLIPPED, false, true)) app_pose_paste(app, true);
    if (ui_menu_item(ICON_NONE, TR("Selecionar espelho"), KM_POSE_SELECT_MIRROR, false, true)) app_select_mirror(app, false);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Breakdown (entre as keys)"), KM_POSE_BREAKDOWN, false, true))
        app_pose_slider_begin(app, POSE_SLIDER_BREAKDOWN);
    if (ui_menu_item(ICON_NONE, TR("Empurrar (exagerar)"), KM_POSE_PUSH, false, true)) app_pose_slider_begin(app, POSE_SLIDER_PUSH);
    if (ui_menu_item(ICON_NONE, TR("Relaxar (suavizar)"), KM_POSE_RELAX, false, true)) app_pose_slider_begin(app, POSE_SLIDER_RELAX);
    igSeparator();
    if (ui_menu_item(ICON_CONSTRAINT, TR("IK para FK"), -1, false, true)) app_ikfk_switch(app, true);
    if (ui_menu_item(ICON_CONSTRAINT, TR("FK para IK"), -1, false, true)) app_ikfk_switch(app, false);
    if (ui_menu_item(ICON_NONE, TR("Aplicar transformação visual"), -1, false, true)) app_apply_visual(app);
    igSeparator();
    if (ui_menu_item(ICON_EYE_CLOSED, TR("Ocultar ossos"), KM_POSE_HIDE, false, true)) app_bones_hide(app, true, false);
    if (ui_menu_item(ICON_EYE_OPEN, TR("Reexibir ossos"), KM_POSE_UNHIDE, false, true)) app_bones_hide(app, false, false);
    igSeparator();
    if (ui_begin_menu(ICON_FILM, TR("Assar animação"), true)) {
        const Scene* s = &app->scene;
        igTextDisabled(TR("Quadros %d a %d, na camada ativa"), s->frame_start, s->frame_end);
        if (igMenuItem_Bool(TR("Ossos selecionados"), NULL, false, true)) app_bake(app, s->frame_start, s->frame_end, 1, true, false);
        if (igMenuItem_Bool(TR("Todos os ossos"), NULL, false, true)) app_bake(app, s->frame_start, s->frame_end, 1, false, false);
        if (igMenuItem_Bool(TR("Todos os ossos e remover restrições"), NULL, false, true))
            app_bake(app, s->frame_start, s->frame_end, 1, false, true);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_AN_SPACE_SWITCH, TR("Espaços e mundo"), true)) { // AN-C: anim_space.h
        ui_animspace_menu(app);
        ui_end_menu();
    }
    ui_posedrag_menu_items(app); // the optional Pose by dragging tool: one more entry at the end, only with it on in Preferences
}

// ---------------------------------------------------------------------------
// Viewport overlays
// ---------------------------------------------------------------------------

void ui_viewport_anim_popover(App* app) {
    float sc = app->ui_scale;
    igSeparatorText(TR("Onion skin (fantasmas)"));
    igCheckbox(TR("Mostrar fantasmas"), &app->onion_on);
    igBeginDisabled(!app->onion_on);
    igSetNextItemWidth(120 * sc);
    igDragInt("##ob", &app->onion_before, 0.1f, 0, 20, TR("Antes %d"), 0);
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(120 * sc);
    igDragInt("##oa", &app->onion_after, 0.1f, 0, 20, TR("Depois %d"), 0);
    igSetNextItemWidth(120 * sc);
    igDragInt("##os", &app->onion_step, 0.1f, 1, 50, TR("Passo %d"), 0);
    igSameLine(0, 4 * sc);
    igCheckbox(TR("Nos keyframes"), &app->onion_keys);
    igSetItemTooltip(TR("Fantasmas nos keyframes vizinhos em vez de a cada passo"));
    igSetNextItemWidth(244 * sc);
    ui_slider_float("##oo", &app->onion_opacity, 0.05f, 1.0f, TR("Opacidade %.2f"));
    igCheckbox(TR("Fantasma da malha"), &app->onion_mesh);
    igSetItemTooltip(TR("Mostra também a malha deformada nos quadros vizinhos (do personagem ativo ou da malha ativa); malhas muito pesadas aparecem com parte dos triângulos"));
    igEndDisabled();
    igSeparatorText(TR("Caminhos de movimento"));
    igCheckbox(TR("Mostrar caminhos"), &app->paths_on);
    igSetItemTooltip(TR("Trajetória dos objetos ou ossos selecionados: pontos a cada quadro, maiores nos keyframes"));
    igBeginDisabled(!app->paths_on);
    igSetNextItemWidth(120 * sc);
    igDragInt("##pb", &app->paths_before, 0.2f, 0, 1000, TR("Antes %d"), 0);
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(120 * sc);
    igDragInt("##pa", &app->paths_after, 0.2f, 0, 1000, TR("Depois %d"), 0);
    igTextDisabled(TR("0 e 0: o intervalo inteiro da cena"));
    igCheckbox(TR("Editar caminhos"), &app->paths_edit);
    igSetItemTooltip(TR("Arrastar um ponto de keyframe do caminho muda a key daquele quadro na camada ativa (soltar confirma, botão direito ou Esc cancela); osso conectado gira em torno da cabeça"));
    igEndDisabled();
    ui_trailtools_popover(app); // plan item AM9: only with the optional pose tools on
    ui_av_popover(app); // AN-D: ghosting, 2D drawing, arc tracker, spacing chart, physics help
}

// The onion skin's ghosts (bones and the deformed mesh), the 2D drawings, the arc tracker and the physics help are in
// ui_anim_visual.c (item AN-D of the animation review).
static int s_path_points_drawn;

int ui_motion_path_points_drawn(void) { return s_path_points_drawn; }

void ui_draw_anim_overlays(App* app, ImDrawList* dl) {
    Scene* s = &app->scene;
    View3D* v = &app->view;
    float sc = app->ui_scale;
    s_path_points_drawn = 0;
    ui_av_draw_overlays(app, dl); // ghosts (Ghosting Editor), physics help, arc tracker, 2D drawings
    ui_trailtools_draw(app, dl); // the zoetrope (plan item AM9; only with the optional pose tools on)
    ui_animspace_draw(app, dl);  // the trail a space tool would give (hovering its button, ui_anim_timeline.c)
    // Motion paths
    int np = 0;
    const MotionPath* paths = app_motion_paths(app, &np);
    // Editable paths: the keyed point a press would take (or the one being dragged) gets a ring
    int hot_obj = -1, hot_bone = -1, hot_frame = 0;
    bool hot = false, hot_drag = false;
    if (np && app->paths_edit) {
        ImGuiIO* io = igGetIO_Nil();
        hot = hot_drag = app_trail_drag_target(app, &hot_obj, &hot_bone, &hot_frame);
        if (!hot && (app->mode == MODE_OBJECT || app->mode == MODE_POSE) && view3d_contains(v, io->MousePos.x, io->MousePos.y) &&
            app_view_mouse_free(app) && v->modal == MODAL_NONE)
            hot = app_trail_pick(app, io->MousePos.x, io->MousePos.y, &hot_obj, &hot_bone, &hot_frame);
    }
    for (int p = 0; p < np; p++) {
        const MotionPath* mp = &paths[p];
        float px = 0, py = 0;
        bool has_prev = false;
        for (int i = 0; i < mp->count; i++) {
            float sx, sy;
            if (!view3d_project(v, mp->pts[i], &sx, &sy)) {
                has_prev = false;
                continue;
            }
            int f = mp->first + i;
            float t = (float)(f - s->frame_current);
            ImU32 lc = t < 0 ? COL32(255, 150, 120, 150) : COL32(140, 210, 255, 150);
            if (has_prev) ImDrawList_AddLine(dl, V2(px, py), V2(sx, sy), lc, 1.5f * sc);
            if (f == s->frame_current) ImDrawList_AddCircleFilled(dl, V2(sx, sy), 4.5f * sc, COL32(120, 255, 120, 255), 12);
            else if (mp->keyed[i]) ImDrawList_AddCircleFilled(dl, V2(sx, sy), 3.5f * sc, COL32(255, 210, 90, 255), 10);
            else ImDrawList_AddCircleFilled(dl, V2(sx, sy), 1.6f * sc, COL32(255, 255, 255, 170), 6);
            if (hot && mp->keyed[i] && mp->object == hot_obj && mp->bone == hot_bone && f == hot_frame)
                ImDrawList_AddCircle(dl, V2(sx, sy), (hot_drag ? 8.0f : 6.5f) * sc, COL32(255, 255, 255, hot_drag ? 255 : 200), 16, 1.5f * sc);
            if (mp->keyed[i]) {
                char lbl[16];
                snprintf(lbl, sizeof lbl, "%d", f);
                ImDrawList_AddText_Vec2(dl, V2(sx + 5 * sc, sy - 14 * sc), COL32(255, 220, 140, 200), lbl, NULL);
            }
            px = sx;
            py = sy;
            has_prev = true;
            s_path_points_drawn++;
        }
    }
    // The pose slider's amount in the viewport header area
    if (app->pose_slider) { // the HUD (subchat AN-B): the amount, the mode, the keys for an exact value
        static const char* names[4] = { "", N_("Breakdown"), N_("Empurrar"), N_("Relaxar") };
        ui_anim_hud(app, v->x, v->y, v->w, v->h, ASTAGE_SPLINE, TR("Pose"), TR(names[app->pose_slider]), app->pose_slider_factor,
                    app->pose_slider == POSE_SLIDER_BREAKDOWN || app->pose_slider == POSE_SLIDER_RELAX);
    }
    // In Pose Mode under an AnimGraph, the keyed pose is replaced: say so.
    if (app->mode == MODE_POSE && app->edit_object >= 0 && s->objects[app->edit_object].anim_graph_on &&
        scene_graph(s, s->objects[app->edit_object].anim_graph)) {
        const char* msg = TR("AnimGraph ativo: a pose vem do grafo (desligue em Objeto > Animação para posar com keys)");
        ImDrawList_AddText_Vec2(dl, V2(v->x + 54 * sc, v->y + v->h - 40 * sc), COL32(255, 200, 120, 255), msg, NULL);
    }
}
