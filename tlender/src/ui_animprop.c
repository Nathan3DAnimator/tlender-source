// Every field on an animatable value (animprop.h) behaves as Blender's property buttons, without code of its own: the
// widget macros of ui.h call ui_ap_pre before the ImGui call (the field's color: yellow on a key, green animated,
// orange changed from its curve, purple driven) and ui_ap_post after it (I inserts a key, Alt+I deletes it,
// Shift+Alt+I clears the keys, Ctrl+D adds a driver, Ctrl+Alt+D removes it, the right-click menu, Auto Keying of an
// edit). The value's address finds the property (animprop_find), so a field drawn on a copy is left alone.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "animprop.h"
#include "ui.h"

// Blender's theme colors of the property states (inner_key, inner_anim, inner_anim_changed, inner_driven)
static const ImVec4_c COL_KEYED = { 0.62f, 0.55f, 0.17f, 1.0f };
static const ImVec4_c COL_KEYED_HOVER = { 0.70f, 0.63f, 0.22f, 1.0f };
static const ImVec4_c COL_ANIMATED = { 0.27f, 0.46f, 0.22f, 1.0f };
static const ImVec4_c COL_ANIMATED_HOVER = { 0.33f, 0.54f, 0.27f, 1.0f };
static const ImVec4_c COL_CHANGED = { 0.70f, 0.42f, 0.13f, 1.0f };
static const ImVec4_c COL_CHANGED_HOVER = { 0.78f, 0.49f, 0.18f, 1.0f };
static const ImVec4_c COL_DRIVEN = { 0.46f, 0.24f, 0.66f, 1.0f };
static const ImVec4_c COL_DRIVEN_HOVER = { 0.53f, 0.30f, 0.74f, 1.0f };

#define AP_DEPTH 8
static struct {
    const void* ptr;
    uint32_t mask;
    int colors;
} s_stack[AP_DEPTH];
static int s_depth;
static bool s_no_colors;      // ui_ap_no_colors_next: the next field paints its own background
// ui_ap_alias: a widget drawn on a copy (an int for a byte enum) stands for the real value, for its next pre / post
static const void* s_alias_from;
static const void* s_alias_to;
static uint32_t s_alias_mask;
static int s_hover_frame = -100; // the last frame an animatable field was under the mouse

// The menu: the property it was opened on (kept while it is open) and the element under the mouse
static AnimPropAt s_menu;
static const void* s_menu_ptr;
static uint32_t s_menu_mask;
static int s_menu_elem;

bool ui_ap_hovered_recently(void) { return s_hover_frame >= igGetFrameCount() - 1; }

// ui_ap_menu_extra: armed for the next fields, then taken by the menu opened on one of them
static UiApExtraFn s_extra_next, s_extra_menu;
static unsigned char s_extra_next_ctx[32], s_extra_menu_ctx[32];

void ui_ap_menu_extra(UiApExtraFn fn, const void* ctx, size_t size) {
    s_extra_next = fn;
    memset(s_extra_next_ctx, 0, sizeof s_extra_next_ctx);
    if (ctx) memcpy(s_extra_next_ctx, ctx, size < sizeof s_extra_next_ctx ? size : sizeof s_extra_next_ctx);
}
void ui_ap_menu_extra_clear(void) { s_extra_next = NULL; }
bool ui_ap_menu_open(void) { return s_menu_ptr != NULL && igIsPopupOpen_Str("##animprop_menu", 0); }
void ui_ap_no_colors_next(void) { s_no_colors = true; }

void ui_ap_alias(const void* stand_in, const void* real, uint32_t mask) {
    s_alias_from = stand_in;
    s_alias_to = real;
    s_alias_mask = mask;
}

// The real value of a widget's pointer (the alias given for it)
static const void* real_ptr(const void* v, uint32_t* mask);
const void* ui_ap_real(const void* v, uint32_t* mask) { return real_ptr(v, mask); }

static const void* real_ptr(const void* v, uint32_t* mask) {
    if (v && v == s_alias_from) {
        *mask = s_alias_mask;
        return s_alias_to;
    }
    return v;
}

static bool find(App* app, const void* v, uint32_t mask, AnimPropAt* at) {
    if (!app || !v) return false;
    return animprop_find(&app->scene, app->scene.active, v, mask, at);
}

// The value the curves give the property now (to see whether the field was changed from them)
static bool curve_value(const Scene* s, const AnimPropAt* at, int k, float* out) {
    char ep[TL_CURVE_PROP_LEN];
    animprop_elem_path(at, k, ep, sizeof ep);
    float frame = (float)s->frame_current;
    if (at->owner == TL_OWNER_SCENE) {
        const Action* a = scene_action_c(s, s->scene_anim_action);
        const FCurve* c = a ? action_find_curve_c(a, "", CH_PROP, ep) : NULL;
        if (!c || !c->count || c->mute) return false;
        *out = fcurve_eval(c, frame);
        return true;
    }
    bool any = false;
    for (int l = 0; l < s->layer_count && !any; l++) {
        const Action* a = scene_action_c(s, s->objects[at->owner].layer_action[l]);
        const FCurve* c = a ? action_find_curve_c(a, "", CH_PROP, ep) : NULL;
        any = c && c->count && !c->mute;
    }
    if (!any) return false;
    *out = anim_prop_value(s, at->owner, "", ep, frame, 0.0f);
    return true;
}

// The field's state color (0: none). The whole field takes the state of any of its elements, purple first.
static int state_colors(App* app, const AnimPropAt* at) {
    Scene* s = &app->scene;
    int st = animprop_state(s, at->owner, at->path, at->count, -1, (float)s->frame_current, s->layer_active);
    if (!st) return 0;
    ImVec4_c c = COL_ANIMATED, h = COL_ANIMATED_HOVER;
    if (st & APS_DRIVEN) {
        c = COL_DRIVEN;
        h = COL_DRIVEN_HOVER;
    } else if (st & APS_KEYED) {
        c = COL_KEYED;
        h = COL_KEYED_HOVER;
    }
    if (!(st & APS_DRIVEN)) { // edited away from what the curves give: Blender's orange
        for (int k = 0; k < (at->count > 1 ? at->count : 1); k++) {
            char ep[TL_CURVE_PROP_LEN];
            animprop_elem_path(at, k, ep, sizeof ep);
            AnimPropRef r;
            float cv;
            if (animprop_resolve(s, at->owner, ep, &r) && curve_value(s, at, k, &cv) &&
                fabsf(animprop_quantize(&r, cv) - animprop_get(&r)) > 1e-5f * (1.0f + fabsf(cv))) {
                c = COL_CHANGED;
                h = COL_CHANGED_HOVER;
                break;
            }
        }
    }
    igPushStyleColor_Vec4(ImGuiCol_FrameBg, c);
    igPushStyleColor_Vec4(ImGuiCol_FrameBgHovered, h);
    igPushStyleColor_Vec4(ImGuiCol_Button, c); // toggles drawn as buttons (axes) take the state too
    igPushStyleColor_Vec4(ImGuiCol_ButtonHovered, h);
    return 4;
}

int ui_ap_pre(const void* v, uint32_t mask) {
    if (s_depth >= AP_DEPTH) return 0;
    App* app = ui_app();
    int colors = 0;
    AnimPropAt at;
    v = real_ptr(v, &mask);
    if (!s_no_colors && find(app, v, mask, &at)) colors = state_colors(app, &at);
    s_no_colors = false;
    s_stack[s_depth].ptr = v;
    s_stack[s_depth].mask = mask;
    s_stack[s_depth].colors = colors;
    s_depth++;
    return colors;
}

uint32_t ui_ap_color(const void* v, uint32_t mask, bool hovered) {
    App* app = ui_app();
    AnimPropAt at;
    v = real_ptr(v, &mask);
    if (!find(app, v, mask, &at)) return 0;
    int n = state_colors(app, &at);
    if (!n) return 0;
    ImVec4_c c = igGetStyle()->Colors[hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg];
    igPopStyleColor(n);
    return igGetColorU32_Vec4(c);
}

static int elem_under_mouse(int count) {
    if (count <= 1) return 0;
    ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
    float w = b.x - a.x;
    int k = w > 0.0f ? (int)((igGetIO_Nil()->MousePos.x - a.x) / (w / (float)count)) : 0;
    return k < 0 ? 0 : (k >= count ? count - 1 : k);
}

// --- Operators -----------------------------------------------------------------------------------------------------------

static void op_key(App* app, const AnimPropAt* at, int elem) {
    Scene* s = &app->scene;
    int n = animprop_key(s, at->owner, at->path, at->count, elem, (float)s->frame_current, s->layer_active);
    if (n < 0) {
        app_set_status(app, "%s", TR("A camada ativa está travada"));
        return;
    }
    if (n > 0) undo_push(app, N_("Inserir keyframe"));
}

static void op_unkey(App* app, const AnimPropAt* at, int elem) {
    Scene* s = &app->scene;
    if (animprop_unkey(s, at->owner, at->path, at->count, elem, (float)s->frame_current, s->layer_active) > 0) {
        app_anim_changed(app);
        undo_push(app, N_("Apagar keyframe"));
    }
}

static void op_clear(App* app, const AnimPropAt* at, int elem) {
    Scene* s = &app->scene;
    if (animprop_clear(s, at->owner, at->path, at->count, elem, s->layer_active) > 0) {
        app_anim_changed(app);
        undo_push(app, N_("Limpar keyframes"));
    }
}

static int op_add_driver(App* app, const AnimPropAt* at, int elem) {
    Scene* s = &app->scene;
    int first = -1;
    for (int k = 0; k < (at->count > 1 ? at->count : 1); k++) {
        if (elem >= 0 && k != elem) continue;
        char ep[TL_CURVE_PROP_LEN];
        animprop_elem_path(at, k, ep, sizeof ep);
        int d = rig_driver_add(s, at->owner, "", CH_PROP, ep);
        if (first < 0) first = d;
    }
    if (first >= 0) {
        undo_push(app, N_("Adicionar driver"));
        ui_open_driver_editor(app, first);
    }
    return first;
}

// A driver with only an expression on one element (elem -1: a single value), as typing "#expr" in Blender does
static void op_expr_driver(App* app, const AnimPropAt* at, int elem, const char* expr) {
    DriverExpr e;
    char err[160];
    if (!expr[0] || !driver_expr_compile(expr, NULL, 0, &e, err, (int)sizeof err)) {
        app_set_status(app, "%s: %s", TR("Driver inválido"), expr[0] ? err : TR("Expressão vazia"));
        return;
    }
    Scene* s = &app->scene;
    char ep[TL_CURVE_PROP_LEN];
    animprop_elem_path(at, elem < 0 ? 0 : elem, ep, sizeof ep);
    int d = rig_driver_find(s, at->owner, "", CH_PROP, ep);
    if (d < 0) d = rig_driver_add(s, at->owner, "", CH_PROP, ep);
    if (d < 0) {
        app_set_status(app, "%s", TR("Não deu para criar o driver"));
        return;
    }
    Driver* dr = &s->rig.drivers[d];
    dr->type = DRIVER_EXPR;
    snprintf(dr->expr, sizeof dr->expr, "%s", expr);
    dr->var_count = 0;
    dr->enabled = true;
    rig_touch(s);
    app_anim_changed(app);
    undo_push(app, N_("Adicionar driver"));
    app_set_status(app, TR("Driver em %s: %s"), ep, expr);
}

static void op_remove_driver(App* app, const AnimPropAt* at, int elem) {
    Scene* s = &app->scene;
    int n = 0;
    for (int k = 0; k < (at->count > 1 ? at->count : 1); k++) {
        if (elem >= 0 && k != elem) continue;
        char ep[TL_CURVE_PROP_LEN];
        animprop_elem_path(at, k, ep, sizeof ep);
        int d = rig_driver_find(s, at->owner, "", CH_PROP, ep);
        if (d >= 0) {
            rig_driver_remove(s, d);
            n++;
        }
    }
    if (n) {
        app_anim_changed(app);
        undo_push(app, N_("Remover driver"));
    }
}

static bool any_driver(const Scene* s, const AnimPropAt* at, int elem) {
    for (int k = 0; k < (at->count > 1 ? at->count : 1); k++) {
        if (elem >= 0 && k != elem) continue;
        char ep[TL_CURVE_PROP_LEN];
        animprop_elem_path(at, k, ep, sizeof ep);
        if (rig_driver_find(s, at->owner, "", CH_PROP, ep) >= 0) return true;
    }
    return false;
}

// --- The menu ------------------------------------------------------------------------------------------------------------

static void draw_menu(App* app) {
    Scene* s = &app->scene;
    const AnimPropAt* at = &s_menu;
    bool arr = at->count > 1;
    int elem = s_menu_elem;
    float frame = (float)s->frame_current;
    int st_all = animprop_state(s, at->owner, at->path, at->count, -1, frame, s->layer_active);
    int st_one = animprop_state(s, at->owner, at->path, at->count, elem, frame, s->layer_active);
    char label[200];
    if (animprop_label(s, at->owner, at->path, label, sizeof label) || (snprintf(label, sizeof label, "%s", at->path), true))
        igTextDisabled("%s", label);
    igSeparator();
    if (ui_menu_item(ICON_KEYFRAME_FILLED, arr ? TR("Inserir keyframes") : TR("Inserir keyframe"), -1, false, true))
        op_key(app, at, -1);
    if (arr && ui_menu_item(ICON_KEYFRAME, TR("Inserir keyframe único"), -1, false, true)) op_key(app, at, elem);
    if (ui_menu_item(ICON_NONE, arr ? TR("Apagar keyframes") : TR("Apagar keyframe"), -1, false, (st_all & APS_KEYED) != 0))
        op_unkey(app, at, -1);
    if (arr && ui_menu_item(ICON_NONE, TR("Apagar keyframe único"), -1, false, (st_one & APS_KEYED) != 0)) op_unkey(app, at, elem);
    if (ui_menu_item(ICON_TRASH, TR("Limpar keyframes"), -1, false, (st_all & APS_ANIMATED) != 0)) op_clear(app, at, -1);
    igSeparatorText(TR("Drivers"));
    if (ui_menu_item(ICON_ADD, arr ? TR("Adicionar drivers (todos)") : TR("Adicionar driver"), -1, false, true))
        op_add_driver(app, at, -1);
    if (arr) {
        char one[96];
        snprintf(one, sizeof one, "%s (%s)", TR("Adicionar driver"), TR("só este"));
        if (ui_menu_item(ICON_ADD, one, -1, false, !(st_one & APS_DRIVEN))) op_add_driver(app, at, elem);
    }
    char ep[TL_CURVE_PROP_LEN];
    animprop_elem_path(at, arr ? elem : 0, ep, sizeof ep);
    int d = rig_driver_find(s, at->owner, "", CH_PROP, ep);
    if (d < 0) // the field's other elements
        for (int k = 0; k < at->count && d < 0; k++) {
            animprop_elem_path(at, k, ep, sizeof ep);
            d = rig_driver_find(s, at->owner, "", CH_PROP, ep);
        }
    if (ui_menu_item(ICON_NONE, TR("Abrir no editor de drivers"), -1, false, d >= 0)) ui_open_driver_editor(app, d);
    if (ui_menu_item(ICON_TRASH, arr ? TR("Remover drivers") : TR("Remover driver"), -1, false, any_driver(s, at, -1)))
        op_remove_driver(app, at, -1);
    igSeparator();
    animprop_elem_path(at, arr ? elem : 0, ep, sizeof ep);
    if (ui_menu_item(ICON_NONE, TR("Copiar como novo driver"), -1, false, true)) {
        rig_driver_copy_as_new(at->owner, "", CH_PROP, ep);
        char lbl[200];
        rig_channel_label(s, at->owner, "", CH_PROP, ep, lbl, sizeof lbl);
        app_set_status(app, TR("Copiado: um driver que lê %s"), lbl);
    }
    if (ui_menu_item(ICON_NONE, TR("Colar driver"), -1, false, rig_driver_clipboard_ready())) {
        int nd = rig_driver_paste(s, at->owner, "", CH_PROP, ep);
        if (nd >= 0) {
            app_anim_changed(app);
            undo_push(app, N_("Colar driver"));
        } else {
            app_set_status(app, "%s", TR("Não dá para colar o driver neste campo"));
        }
    }
    if (ui_menu_item(ICON_NONE, TR("Copiar caminho de dados"), -1, false, true)) {
        igSetClipboardText(ep);
        app_set_status(app, TR("Copiado: %s"), ep);
    }
    if (s_extra_menu) {
        igSeparator();
        s_extra_menu(app, s_extra_menu_ctx);
    }
}

// --- After the widget ----------------------------------------------------------------------------------------------------

bool ui_ap_post(const void* v, uint32_t mask, int n, bool changed) {
    if (s_depth <= 0) return changed;
    s_depth--;
    if (s_stack[s_depth].colors) igPopStyleColor(s_stack[s_depth].colors);
    App* app = ui_app();
    bool aliased = v && v == s_alias_from;
    v = real_ptr(v, &mask);
    if (aliased) s_alias_from = NULL; // one widget
    if (!app || !v) return changed;
    bool menu_here = s_menu_ptr == v && s_menu_mask == mask;
    bool hovered = igIsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
    AnimPropAt at;
    if (ui_expr_pending_here() && find(app, v, mask, &at)) { // "#frame", "#sin(frame/10)*2": Blender's quick driver
        char ex[256];
        int comp = 0;
        if (ui_expr_take(n, ex, sizeof ex, &comp)) op_expr_driver(app, &at, at.count > 1 ? at.first + comp : -1, ex);
    }
    bool deactivated = igIsItemDeactivatedAfterEdit();
    if ((hovered || menu_here || changed || deactivated) && find(app, v, mask, &at)) {
        ImGuiIO* io = igGetIO_Nil();
        if (hovered && !igIsItemActive()) {
            s_hover_frame = igGetFrameCount();
            int elem = at.count > 1 ? at.first + (n > 1 ? elem_under_mouse(n) : 0) : 0;
            if (elem >= at.count) elem = at.count - 1;
            bool typing = io->WantTextInput;
            if (!typing && igIsKeyPressed_Bool(ImGuiKey_I, false)) {
                if (io->KeyAlt && io->KeyShift && !io->KeyCtrl) op_clear(app, &at, -1);
                else if (io->KeyAlt && !io->KeyShift && !io->KeyCtrl) op_unkey(app, &at, -1);
                else if (!io->KeyAlt && !io->KeyShift && !io->KeyCtrl) op_key(app, &at, -1);
            }
            if (!typing && igIsKeyPressed_Bool(ImGuiKey_D, false) && io->KeyCtrl && !io->KeyShift) {
                if (io->KeyAlt) op_remove_driver(app, &at, -1);
                else op_add_driver(app, &at, -1);
            }
            if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
                s_menu = at;
                s_menu_ptr = v;
                s_menu_mask = mask;
                s_menu_elem = elem;
                s_extra_menu = s_extra_next; // the caller's own items (ui_ap_menu_extra)
                memcpy(s_extra_menu_ctx, s_extra_next_ctx, sizeof s_extra_menu_ctx);
                igOpenPopup_Str("##animprop_menu", 0);
                menu_here = true;
            }
        }
        // Auto Keying: an edit keys the property (a click at once, a drag or typing when it ends)
        if (app->autokey && ((changed && !igIsItemActive()) || deactivated)) op_key(app, &at, -1);
    }
    if (menu_here) {
        if (igBeginPopup("##animprop_menu", 0)) {
            draw_menu(app);
            igEndPopup();
        } else {
            s_menu_ptr = NULL;
        }
    }
    return changed;
}

void ui_ap_edited(const void* v, uint32_t mask) {
    App* app = ui_app();
    AnimPropAt at;
    v = real_ptr(v, &mask);
    if (app && app->autokey && find(app, v, mask, &at)) op_key(app, &at, -1);
}

void ui_ap_edited_value(const void* v, uint32_t mask, float value) {
    App* app = ui_app();
    AnimPropAt at;
    if (!app || !app->autokey || !find(app, v, mask, &at)) return;
    char ep[TL_CURVE_PROP_LEN];
    animprop_elem_path(&at, at.first, ep, sizeof ep);
    AnimPropRef r;
    if (animprop_resolve(&app->scene, at.owner, ep, &r)) animprop_set(&app->scene, &r, value); // the copy's new value first
    op_key(app, &at, -1);
}
