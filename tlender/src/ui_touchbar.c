// The touch bar (Tlender Mobile; a PC with a touch screen when switched on): the keys a screen without a keyboard lacks,
// along an edge of the window (Preferences > Interface > Tamanhos: on/off, size, bottom/left/right).
//
// - Keys: Esc, Tab, undo/redo, G R S E, X (delete), A (select all), I (keyframe), play, the numpad views, F3 (search),
//   N and T (the side bars), Ctrl+S; Android adds the on-screen keyboard (its letters are shortcuts while no field is
//   typed in).
// - Grease Pencil's Draw Mode has a bar of its own: the tools (Draw, Erase and the shapes), the color, radius,
//   strength, layer, the frames and drawing keys (gpencil_ux.h; while a shape waits, Confirm, Cancel and Subdivisions
//   come first), then the keys that mean something there (no G, R, S, E, X, A, C or I).
// - Its Edit Mode: duplicate / material / none / invert / Draw, then the keys that mean something there (G, R, S and X
//   too; no E, C or I).
// - Shift, Ctrl and Alt: one tap holds them for the next key or click, a second tap locks them, a third lets go. On
//   Android they are held for the app's own reads too (glfwGetKey), so Shift+click extends a selection; on the PC they
//   go with the bar's keys only.
// - The layout leaves the bar its strip (ui_layout reserves ui_touchbar_extent between the areas and the status bar).
#include <math.h>
#include <string.h>

#include <GLFW/glfw3.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "gpencil_draw.h"
#include "gpencil_shape.h"
#include "gpencil_ux.h"
#include "i18n.h"
#include "icons.h"
#include "platform.h"
#include "ui.h"

#ifdef __ANDROID__
void tl_android_tap_key(int glfw_key_code, int mods);
void tl_android_keyboard_toggle(void);
bool tl_android_keyboard_forced(void);
#endif

typedef enum BarKind { BAR_KEY, BAR_MOD, BAR_KEYBOARD, BAR_GAP, BAR_PIE } BarKind;

typedef struct BarKey {
    BarKind kind;
    const char* label; // msgid
    const char* tip;   // msgid
    int key;           // GLFW key (BAR_KEY) or GLFW_MOD_* bit (BAR_MOD)
    int mods;
} BarKey;

static const BarKey k_keys[] = {
    { BAR_KEY, "Esc", N_("Cancelar (Esc)"), GLFW_KEY_ESCAPE, 0 },
    { BAR_KEY, "Tab", N_("Modo Edição (Tab)"), GLFW_KEY_TAB, 0 },
    { BAR_MOD, "Shift", N_("Shift: um toque segura para a próxima tecla ou clique, dois travam"), GLFW_MOD_SHIFT, 0 },
    { BAR_MOD, "Ctrl", N_("Ctrl: um toque segura para a próxima tecla ou clique, dois travam"), GLFW_MOD_CONTROL, 0 },
    { BAR_MOD, "Alt", N_("Alt: um toque segura para a próxima tecla ou clique, dois travam"), GLFW_MOD_ALT, 0 },
    { BAR_GAP, NULL, NULL, 0, 0 },
    { BAR_KEY, N_("Desfazer"), N_("Desfazer (Ctrl+Z)"), GLFW_KEY_Z, GLFW_MOD_CONTROL },
    { BAR_KEY, N_("Refazer"), N_("Refazer (Ctrl+Shift+Z)"), GLFW_KEY_Z, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT },
    { BAR_GAP, NULL, NULL, 0, 0 },
    { BAR_KEY, "G", N_("Mover (G)"), GLFW_KEY_G, 0 },
    { BAR_KEY, "R", N_("Rotacionar (R)"), GLFW_KEY_R, 0 },
    { BAR_KEY, "S", N_("Escalar (S)"), GLFW_KEY_S, 0 },
    { BAR_KEY, "E", N_("Extrudar (E)"), GLFW_KEY_E, 0 },
    { BAR_KEY, "X", N_("Excluir (X)"), GLFW_KEY_X, 0 },
    { BAR_KEY, "A", N_("Selecionar tudo (A)"), GLFW_KEY_A, 0 },
    { BAR_KEY, "C", N_("Seleção circular (C): o dedo pinta a seleção, Shift apaga, Esc sai"), GLFW_KEY_C, 0 },
    { BAR_KEY, "I", N_("Inserir keyframe (I)"), GLFW_KEY_I, 0 },
    { BAR_PIE, N_("Modelagem"), N_("Menu de modelagem (no Modo Edição de uma malha): modos de seleção, Mesclar, Dissolver, "
                                   "Normais, Separar; toque num item"), 0, 0 },
    { BAR_GAP, NULL, NULL, 0, 0 },
    { BAR_KEY, N_("Frente"), N_("Vista de frente (Numpad 1)"), GLFW_KEY_KP_1, 0 },
    { BAR_KEY, N_("Lado"), N_("Vista da direita (Numpad 3)"), GLFW_KEY_KP_3, 0 },
    { BAR_KEY, N_("Topo"), N_("Vista de cima (Numpad 7)"), GLFW_KEY_KP_7, 0 },
    { BAR_KEY, N_("Persp/Orto"), N_("Perspectiva/ortográfica (Numpad 5)"), GLFW_KEY_KP_5, 0 },
    { BAR_KEY, N_("Câmera"), N_("Vista da câmera (Numpad 0)"), GLFW_KEY_KP_0, 0 },
    { BAR_KEY, N_("Enquadrar"), N_("Enquadrar a seleção (Numpad .)"), GLFW_KEY_KP_DECIMAL, 0 },
    { BAR_GAP, NULL, NULL, 0, 0 },
    { BAR_KEY, N_("Tocar"), N_("Tocar a animação (Espaço)"), GLFW_KEY_SPACE, 0 },
    { BAR_KEY, "F3", N_("Buscar um comando (F3)"), GLFW_KEY_F3, 0 },
    { BAR_KEY, "N", N_("Painel lateral (N)"), GLFW_KEY_N, 0 },
    { BAR_KEY, "T", N_("Barra de ferramentas (T)"), GLFW_KEY_T, 0 },
    { BAR_KEY, N_("Salvar"), N_("Salvar (Ctrl+S)"), GLFW_KEY_S, GLFW_MOD_CONTROL },
#ifdef __ANDROID__
    { BAR_KEYBOARD, N_("Teclado"), N_("Teclado na tela: as letras viram atalhos fora dos campos de texto"), 0, 0 },
#endif
};

// Draw Mode's keys, after its own buttons: only what does something while drawing
static const int k_gp_skip[] = { GLFW_KEY_TAB, GLFW_KEY_G, GLFW_KEY_R, GLFW_KEY_S, GLFW_KEY_E, GLFW_KEY_X, GLFW_KEY_A,
                                 GLFW_KEY_C, GLFW_KEY_I };

static bool gp_skips(const BarKey* k) {
    if (k->kind == BAR_PIE) return true;
    if (k->kind != BAR_KEY || (k->mods & GLFW_MOD_CONTROL)) return false; // Ctrl+S, Ctrl+Z stay
    for (size_t i = 0; i < sizeof k_gp_skip / sizeof k_gp_skip[0]; i++)
        if (k->key == k_gp_skip[i]) return true;
    return false;
}

static int s_mods; // held (one-shot or locked)
static int s_lock; // locked
static float s_target_x = -1.0f, s_target_y = -1.0f; // the last point outside the bar: the keys act on the editor there

// The GLFW key as ImGui's (the PC sends the bar's keys through ImGui's queue).
static ImGuiKey imgui_key(int k) {
    if (k >= GLFW_KEY_A && k <= GLFW_KEY_Z) return (ImGuiKey)(ImGuiKey_A + (k - GLFW_KEY_A));
    if (k >= GLFW_KEY_0 && k <= GLFW_KEY_9) return (ImGuiKey)(ImGuiKey_0 + (k - GLFW_KEY_0));
    if (k >= GLFW_KEY_F1 && k <= GLFW_KEY_F12) return (ImGuiKey)(ImGuiKey_F1 + (k - GLFW_KEY_F1));
    if (k >= GLFW_KEY_KP_0 && k <= GLFW_KEY_KP_9) return (ImGuiKey)(ImGuiKey_Keypad0 + (k - GLFW_KEY_KP_0));
    switch (k) {
    case GLFW_KEY_ESCAPE: return ImGuiKey_Escape;
    case GLFW_KEY_TAB: return ImGuiKey_Tab;
    case GLFW_KEY_SPACE: return ImGuiKey_Space;
    case GLFW_KEY_KP_DECIMAL: return ImGuiKey_KeypadDecimal;
    case GLFW_KEY_DELETE: return ImGuiKey_Delete;
    case GLFW_KEY_ENTER: return ImGuiKey_Enter;
    default: return ImGuiKey_None;
    }
}

static void tap(int key, int mods) {
#ifdef __ANDROID__
    platform_point_at(s_target_x, s_target_y); // shortcuts act on the editor under the cursor
    platform_set_sticky_mods(mods); // read as held while the key goes through GLFW
    tl_android_tap_key(key, mods);
    platform_set_sticky_mods(s_mods);
#else
    ImGuiIO* io = igGetIO_Nil();
    ImGuiKey ik = imgui_key(key);
    if (ik == ImGuiKey_None) return;
    if (s_target_x >= 0.0f) ImGuiIO_AddMousePosEvent(io, s_target_x, s_target_y);
    if (mods & GLFW_MOD_CONTROL) ImGuiIO_AddKeyEvent(io, ImGuiMod_Ctrl, true);
    if (mods & GLFW_MOD_SHIFT) ImGuiIO_AddKeyEvent(io, ImGuiMod_Shift, true);
    if (mods & GLFW_MOD_ALT) ImGuiIO_AddKeyEvent(io, ImGuiMod_Alt, true);
    ImGuiIO_AddKeyEvent(io, ik, true);
    ImGuiIO_AddKeyEvent(io, ik, false);
    if (mods & GLFW_MOD_CONTROL) ImGuiIO_AddKeyEvent(io, ImGuiMod_Ctrl, false);
    if (mods & GLFW_MOD_SHIFT) ImGuiIO_AddKeyEvent(io, ImGuiMod_Shift, false);
    if (mods & GLFW_MOD_ALT) ImGuiIO_AddKeyEvent(io, ImGuiMod_Alt, false);
#endif
}

int ui_touchbar_mods(void) { return s_mods; }

static float button_size(const App* app) { return 46.0f * app->ui_scale * app->prefs.touchbar_size; }

float ui_touchbar_extent(const App* app) {
    if (!app->prefs.touchbar) return 0.0f;
    return button_size(app) + 8.0f * app->ui_scale;
}

// While the on-screen keyboard is up it covers the bottom half of the screen, often the field being typed in: the text
// is shown again in a strip at the top (touch screens only). On the PC only with the touch bar switched on: Windows
// reports a digitizer for pen tablets and touch monitors too, and there the strip only covered the menus.
static bool text_preview_wanted(const App* app) {
#ifdef __ANDROID__
    (void)app;
    return platform_touch_screen();
#else
    return app->prefs.touchbar && platform_touch_screen();
#endif
}

static void text_preview(App* app) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiContext* g = igGetCurrentContext();
    static ImGuiID selected_for; // the field whose text was selected when it was touched
    if (!text_preview_wanted(app) || !io->WantTextInput || !g || g->ActiveId == 0 || g->InputTextState.ID != g->ActiveId) {
        selected_for = 0;
        return;
    }
    ImGuiInputTextState* st = &g->InputTextState;
    // a field just touched: everything selected, so typing replaces it (the finger rarely lands where the caret should)
    if (selected_for != st->ID) {
        selected_for = st->ID;
        ImGuiInputTextState_SelectAll(st);
    }
    const char* text = st->TextA.Data ? st->TextA.Data : "";
    int len = st->TextLen > 0 ? st->TextLen : 0;
    int caret = ImGuiInputTextState_GetCursorPos(st);
    if (caret < 0 || caret > len) caret = len;
    ImGuiViewport* vp = igGetMainViewport();
    float s = app->ui_scale, h = igGetFrameHeight() * 1.6f, pad = 10.0f * s;
    ImDrawList* dl = igGetForegroundDrawList_ViewportPtr(vp);
    ImVec2_c a = { vp->Pos.x, vp->Pos.y }, b = { vp->Pos.x + vp->Size.x, vp->Pos.y + h };
    ImDrawList_AddRectFilled(dl, a, b, COL32(28, 30, 34, 245), 0.0f, 0);
    ImDrawList_AddLine(dl, (ImVec2_c){ a.x, b.y }, b, igGetColorU32_Col(ImGuiCol_ButtonActive, 1.0f), 2.0f * s);
    const char* label = TR("Digitando:");
    float ty = a.y + (h - igGetTextLineHeight()) * 0.5f;
    ImDrawList_AddText_Vec2(dl, (ImVec2_c){ a.x + pad, ty }, igGetColorU32_Col(ImGuiCol_TextDisabled, 1.0f), label, NULL);
    float x = a.x + pad * 2.0f + igCalcTextSize(label, NULL, false, -1.0f).x;
    // the end of a long text stays in view
    const char* start = text;
    float avail = b.x - pad - x - igGetFontSize();
    while (len > 0 && igCalcTextSize(start, text + len, false, -1.0f).x > avail) start++;
    ImDrawList_AddText_Vec2(dl, (ImVec2_c){ x, ty }, igGetColorU32_Col(ImGuiCol_Text, 1.0f), start, text + len);
    float cx = x + (text + caret > start ? igCalcTextSize(start, text + caret, false, -1.0f).x : 0.0f) + 1.0f * s;
    if (fmodf((float)igGetTime(), 1.0f) < 0.6f)
        ImDrawList_AddLine(dl, (ImVec2_c){ cx, ty }, (ImVec2_c){ cx, ty + igGetTextLineHeight() },
                           igGetColorU32_Col(ImGuiCol_Text, 1.0f), 1.5f * s);
}

// The shape waiting: Confirm, Cancel and the subdivisions, first in the bar so they are in sight on a narrow screen
static void gp_shape_buttons(App* app, int side, float b, float pad) {
    const GpDrawApp* d = app->gp_draw;
    if (app->mode != MODE_PAINT_GPENCIL || !d || !gpx_shape_bar_shown(d->phase, d->shape)) return;
    int count = 0;
    const GpxBar* bar = gpx_shape_bar_layout(d->shape->kind, &count);
    for (int i = 0; i < count; i++) {
        if (side == 0 && i > 0) igSameLine(0.0f, -1.0f);
        if (bar[i] == GPX_BAR_GAP) {
            igDummy(side == 0 ? (ImVec2_c){ pad * 2.0f, b } : (ImVec2_c){ b, pad * 2.0f });
            continue;
        }
        const char* label = TR(gpx_bar_label_msgid(bar[i]));
        float w = fmaxf(b, igCalcTextSize(label, NULL, true, -1.0f).x + 2.0f * igGetStyle()->FramePadding.x);
        if (side != 0) w = b;
        igPushID_Int(1200 + i);
        bool pressed = igButton(label, (ImVec2_c){ w, b });
        igPopID();
        if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal)) igSetTooltip("%s", TR(gpx_bar_tip_msgid(bar[i])));
        if (!pressed) continue;
        if (bar[i] == GPX_BAR_SHAPE_CONFIRM) app_gpencil_shape_confirm(app);
        if (bar[i] == GPX_BAR_SHAPE_CANCEL) app_gpencil_cancel(app);
        if (bar[i] == GPX_BAR_SHAPE_EXTRUDE) app_gpencil_shape_extrude(app);
        if (!app_gpencil_busy(app)) break; // confirmed or cancelled: its buttons are gone
        if (bar[i] == GPX_BAR_SUBDIV_DOWN || bar[i] == GPX_BAR_SUBDIV_UP) {
            app_gpencil_shape_subdiv(app, bar[i] == GPX_BAR_SUBDIV_UP ? 1 : -1);
            app_gpencil_shape_sync(app);
        }
    }
    if (side == 0) igSameLine(0.0f, -1.0f);
}

// An interpolation waiting: Confirm and Cancel, first in the bar (Draw Mode and Edit Mode)
static void gp_interp_buttons(App* app, int side, float b) {
    if (!app_gpencil_interpolating(app)) return;
    static const char* const labels[2] = { N_("Confirmar"), N_("Cancelar") };
    static const char* const tips[2] = { N_("Cria a chave intermediária como está na vista"),
                                         N_("Descarta o quadro intermediário") };
    for (int i = 0; i < 2 && app_gpencil_interpolating(app); i++) {
        if (side == 0 && i > 0) igSameLine(0.0f, -1.0f);
        const char* label = TR(labels[i]);
        float w = fmaxf(b, igCalcTextSize(label, NULL, true, -1.0f).x + 2.0f * igGetStyle()->FramePadding.x);
        if (side != 0) w = b;
        igPushID_Int(1250 + i);
        bool pressed = igButton(label, (ImVec2_c){ w, b });
        igPopID();
        if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal)) igSetTooltip("%s", TR(tips[i]));
        if (!pressed) continue;
        if (i == 0) app_gpencil_interp_confirm(app);
        else app_gpencil_cancel(app);
    }
    if (side == 0) igSameLine(0.0f, -1.0f);
}

// Grease Pencil's Edit Mode: duplicate, the material, none / invert and the way back to drawing (a tap selects, a drag is
// the box; of the keys below, X opens the Delete menu, A selects all and Tab leaves the mode)
static void gp_edit_buttons(App* app, int side, float b, float pad) {
    if (app->mode != MODE_EDIT_GPENCIL) return;
    static const char* const labels[7] = { N_("Duplicar"), N_("Material"), N_("Desmarcar tudo"), N_("Inverter"),
                                           N_("Interpolar"), N_("Sequência"), N_("Desenhar") };
    static const char* const tips[7] ={ N_("Duplicar os traços selecionados: arraste um dedo para mover as cópias e levante para confirmar"),
                                         N_("Escolher um material e atribuí-lo aos traços selecionados"),
                                         N_("Desmarcar todos os traços"), N_("Trocar os traços selecionados pelos outros"),
                                         N_("Quadro intermediário dos traços selecionados nas duas chaves vizinhas"),
                                         N_("Cria de uma vez as chaves Breakdown entre as duas chaves vizinhas (o Passo está nas opções de interpolar)"),
                                         N_("Voltar a desenhar") };
    for (int i = 0; i < 7; i++) {
        if (side == 0 && i > 0) igSameLine(0.0f, -1.0f);
        const char* label = TR(labels[i]);
        float w = fmaxf(b, igCalcTextSize(label, NULL, true, -1.0f).x + 2.0f * igGetStyle()->FramePadding.x);
        if (side != 0) w = b;
        igPushID_Int(1300 + i);
        bool pressed = igButton(label, (ImVec2_c){ w, b });
        igPopID();
        if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal)) igSetTooltip("%s", TR(tips[i]));
        if (!pressed) continue;
        if (i == 0) app_gpencil_edit_duplicate(app);
        else if (i == 1) app_gpencil_menu(app, GP_MENU_MATERIAL);
        else if (i == 2) app_select_all(app, 1);
        else if (i == 3) app_select_all(app, 2);
        else if (i == 4) app_gpencil_interpolate(app, GP_DRIVE_WAIT, 0.0f, 0.0f);
        else if (i == 5) app_gpencil_interp_sequence(app);
        else {
            app_set_mode(app, MODE_PAINT_GPENCIL);
            break;
        }
    }
    if (side == 0) {
        igSameLine(0.0f, -1.0f);
        igDummy((ImVec2_c){ pad * 2.0f, b });
        igSameLine(0.0f, -1.0f);
    } else {
        igDummy((ImVec2_c){ b, pad * 2.0f });
    }
}

// The keys that do nothing in Grease Pencil's Edit Mode. G, R and S stay: after one of them a finger moves the selected
// strokes like a touchpad and lifting it confirms; Esc cancels.
static bool gp_edit_skips(const BarKey* k) {
    static const int skip[] = { GLFW_KEY_E, GLFW_KEY_C, GLFW_KEY_I };
    if (k->kind == BAR_PIE) return true;
    if (k->kind != BAR_KEY || (k->mods & GLFW_MOD_CONTROL)) return false;
    for (size_t i = 0; i < sizeof skip / sizeof skip[0]; i++)
        if (k->key == skip[i]) return true;
    return false;
}

// Grease Pencil's Draw Mode: its tools at the start of the bar, the one in use highlighted.
static void gp_tool_buttons(App* app, int side, float b, float pad) {
    GpToolSettings* t = app->mode == MODE_PAINT_GPENCIL ? scene_gp_tool(&app->scene) : NULL;
    if (!t) return;
    static const char* const labels[GP_TOOL_COUNT] = { N_("Desenhar"), N_("Apagar"), N_("Preencher"), N_("Retângulo"),
                                                       N_("Círculo"), N_("Linha"), N_("Polilinha"), N_("Arco"),
                                                       N_("Curva"), N_("Interpolar") };
    static const char* const tips[GP_TOOL_COUNT] = {
        N_("Ferramenta Desenhar: um dedo ou a caneta desenha"), N_("Ferramenta Apagar: um dedo ou a caneta apaga"),
        N_("Ferramenta Preencher: toque dentro de uma área fechada por traços"),
        N_("Ferramenta Retângulo: arraste de um canto ao outro; Shift faz um quadrado, Alt desenha do centro"),
        N_("Ferramenta Círculo: arraste para fazer a elipse; Shift faz um círculo, Alt desenha do centro"),
        N_("Ferramenta Linha: arraste de uma ponta à outra; Shift prende em 45°, Alt desenha do centro"),
        N_("Ferramenta Polilinha: toque ou clique para pôr cada ponto e confirme; Shift prende em 45°"),
        N_("Ferramenta Arco: arraste de uma ponta à outra e puxe a alça do meio; Shift prende em 45°, Alt desenha do centro"),
        N_("Ferramenta Curva: arraste de uma ponta à outra e puxe as duas alças do meio"),
        N_("Interpolar: num quadro entre duas chaves, mostra o intermediário; arraste um dedo para ajustar e confirme") };
    ImVec4_c accent = igGetStyle()->Colors[ImGuiCol_ButtonActive];
    for (int i = 0; i < GP_TOOL_COUNT; i++) {
        if (side == 0 && i > 0) igSameLine(0.0f, -1.0f);
        const char* label = TR(labels[i]);
        float w = fmaxf(b, igCalcTextSize(label, NULL, true, -1.0f).x + 2.0f * igGetStyle()->FramePadding.x);
        if (side != 0) w = b;
        bool on = t->tool == i;
        if (on) igPushStyleColor_Vec4(ImGuiCol_Button, accent);
        igPushID_Int(1000 + i);
        if (igButton(label, (ImVec2_c){ w, b })) {
            if (app->gp_draw && app->gp_draw->phase == GPP_BOX_ERASE) app_gpencil_cancel(app);
            if (i != GP_TOOL_INTERPOLATE && app_gpencil_interpolating(app)) app_gpencil_cancel(app);
            t->tool = (uint8_t)i;
            // Interpolate starts at this frame right away (a second tap cancels)
            if (i == GP_TOOL_INTERPOLATE) app_gpencil_interpolate(app, GP_DRIVE_WAIT, 0.0f, 0.0f);
        }
        igPopID();
        if (on) igPopStyleColor(1);
        if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal)) igSetTooltip("%s", TR(tips[i]));
    }
    // next to Interpolar, a one-shot button: the sequence (it also works from the previous keyframe)
    {
        if (side == 0) igSameLine(0.0f, -1.0f);
        const char* label = TR("Sequência");
        float w = fmaxf(b, igCalcTextSize(label, NULL, true, -1.0f).x + 2.0f * igGetStyle()->FramePadding.x);
        if (side != 0) w = b;
        igPushID_Int(1000 + GP_TOOL_COUNT);
        if (igButton(label, (ImVec2_c){ w, b })) app_gpencil_interp_sequence(app);
        igPopID();
        if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal))
            igSetTooltip("%s", TR("Cria de uma vez as chaves Breakdown entre as duas chaves vizinhas (o Passo está nas opções de interpolar)"));
    }
    // the pencil, the color and the drawing keys (gpencil_ux.h)
    int count = 0;
    const GpxBar* bar = gpx_bar_layout(&count);
    for (int i = 0; i < count; i++) {
        if (side == 0) igSameLine(0.0f, -1.0f);
        if (bar[i] == GPX_BAR_GAP) {
            igDummy(side == 0 ? (ImVec2_c){ pad * 2.0f, b } : (ImVec2_c){ b, pad * 2.0f });
            continue;
        }
        if (bar[i] == GPX_BAR_COLOR) {
            ui_gpencil_material_button(app, b, b);
            if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal)) igSetTooltip("%s", TR(gpx_bar_tip_msgid(bar[i])));
            continue;
        }
        const char* label = TR(gpx_bar_label_msgid(bar[i]));
        float w = fmaxf(b, igCalcTextSize(label, NULL, true, -1.0f).x + 2.0f * igGetStyle()->FramePadding.x);
        if (side != 0) w = b;
        bool armed = bar[i] == GPX_BAR_BOX_ERASE && app->gp_draw && app->gp_draw->phase == GPP_BOX_ERASE;
        if (armed) igPushStyleColor_Vec4(ImGuiCol_Button, accent);
        igPushID_Int(1100 + i);
        bool pressed = igButton(label, (ImVec2_c){ w, b });
        igPopID();
        if (armed) igPopStyleColor(1);
        if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal)) igSetTooltip("%s", TR(gpx_bar_tip_msgid(bar[i])));
        if (!pressed) continue;
        if (gpx_bar_adjust(t, bar[i])) {
            if (t->tool == GP_TOOL_FILL) app_set_status(app, TR("Espessura %.0f px"), t->fill.thickness_px);
            else app_set_status(app, TR("Raio %.0f px, força %.2f"), *gpx_tool_radius(t), t->strength);
            continue;
        }
        switch (bar[i]) {
        case GPX_BAR_BOX_ERASE: app_gpencil_box_erase(app); break;
        case GPX_BAR_LAYER: app_gpencil_menu(app, GP_MENU_LAYER); break;
        case GPX_BAR_PREV_FRAME: app_set_frame(app, app->scene.frame_current - 1); break;
        case GPX_BAR_NEXT_FRAME: app_set_frame(app, app->scene.frame_current + 1); break;
        case GPX_BAR_BLANK_KEY: app_gpencil_blank_frame(app); break;
        case GPX_BAR_DUPLICATE_KEY: app_gpencil_duplicate_frame(app); break;
        case GPX_BAR_KEY_MENU: app_gpencil_menu(app, GP_MENU_KEYS); break;
        case GPX_BAR_EXIT: app_set_mode(app, MODE_OBJECT); return;
        default: break;
        }
    }
    if (side == 0) {
        igSameLine(0.0f, -1.0f);
        igDummy((ImVec2_c){ pad * 2.0f, b });
        igSameLine(0.0f, -1.0f); // the first key follows
    } else {
        igDummy((ImVec2_c){ b, pad * 2.0f });
    }
}

void ui_touchbar_draw(App* app) {
    text_preview(app);
    platform_set_sticky_mods(s_mods);
    float ext = ui_touchbar_extent(app);
    if (ext <= 0.0f) {
        s_mods = s_lock = 0;
        return;
    }
    ImGuiViewport* vp = igGetMainViewport();
    float top, status;
    ui_strips_bars(app, &top, &status);
    int side = app->prefs.touchbar_side;
    ImVec2_c pos, size;
    if (side == 0) {
        pos = (ImVec2_c){ vp->Pos.x, vp->Pos.y + vp->Size.y - status - ext };
        size = (ImVec2_c){ vp->Size.x, ext };
    } else {
        float x = side == 1 ? vp->Pos.x : vp->Pos.x + vp->Size.x - ext;
        pos = (ImVec2_c){ x, vp->Pos.y + top };
        size = (ImVec2_c){ ext, fmaxf(1.0f, vp->Size.y - top - status) };
    }
    igSetNextWindowPos(pos, ImGuiCond_Always, (ImVec2_c){ 0, 0 });
    igSetNextWindowSize(size, ImGuiCond_Always);
    float pad = 4.0f * app->ui_scale;
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, (ImVec2_c){ pad, pad });
    igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 0.0f);
    igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 0.0f);
    igPushStyleVar_Vec2(ImGuiStyleVar_ItemSpacing, (ImVec2_c){ pad, pad });
    igPushStyleVar_Float(ImGuiStyleVar_FrameRounding, 6.0f * app->ui_scale);
    igPushStyleVar_Float(ImGuiStyleVar_ScrollbarSize, 3.0f * app->ui_scale);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav |
                             ImGuiWindowFlags_NoCollapse | (side == 0 ? ImGuiWindowFlags_HorizontalScrollbar : 0);
    bool hovered_bar = false;
    if (igBegin("##touchbar", NULL, flags)) {
        hovered_bar = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows);
        float b = button_size(app);
        ImVec4_c accent = igGetStyle()->Colors[ImGuiCol_ButtonActive];
        ImVec4_c locked = igGetStyle()->Colors[ImGuiCol_CheckMark];
        int n = (int)(sizeof k_keys / sizeof k_keys[0]);
        gp_interp_buttons(app, side, b);
        gp_shape_buttons(app, side, b, pad);
        gp_tool_buttons(app, side, b, pad);
        gp_edit_buttons(app, side, b, pad);
        bool drawing = app->mode == MODE_PAINT_GPENCIL, editing_strokes = app->mode == MODE_EDIT_GPENCIL;
        bool first = true, gap = false;
        for (int i = 0; i < n; i++) {
            const BarKey* k = &k_keys[i];
            if (drawing || editing_strokes) { // the keys that do nothing there go, and gaps don't pile up
                if ((drawing ? gp_skips(k) : gp_edit_skips(k)) || (k->kind == BAR_GAP && (gap || first))) continue;
                gap = k->kind == BAR_GAP;
                first = false;
            }
            if (k->kind == BAR_GAP) {
                if (side == 0) {
                    igSameLine(0.0f, -1.0f);
                    igDummy((ImVec2_c){ pad * 2.0f, b });
                } else {
                    igDummy((ImVec2_c){ b, pad * 2.0f });
                }
                continue;
            }
            if (side == 0 && i > 0) igSameLine(0.0f, -1.0f);
            const char* label = TR(k->label);
            float w = fmaxf(b, igCalcTextSize(label, NULL, true, -1.0f).x + 2.0f * igGetStyle()->FramePadding.x);
            if (side != 0) w = b;
            int colors = 0;
            if (k->kind == BAR_MOD && (s_mods & k->key)) {
                igPushStyleColor_Vec4(ImGuiCol_Button, (s_lock & k->key) ? locked : accent);
                colors = 1;
            }
#ifdef __ANDROID__
            if (k->kind == BAR_KEYBOARD && tl_android_keyboard_forced()) {
                igPushStyleColor_Vec4(ImGuiCol_Button, accent);
                colors = 1;
            }
#endif
            igPushID_Int(i);
            bool pressed = igButton(label, (ImVec2_c){ w, b });
            igPopID();
            if (colors) igPopStyleColor(colors);
            if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal)) igSetTooltip("%s", TR(k->tip));
            if (!pressed) continue;
            if (k->kind == BAR_MOD) {
                if (!(s_mods & k->key)) s_mods |= k->key;      // held for the next key or click
                else if (!(s_lock & k->key)) s_lock |= k->key; // locked
                else { s_mods &= ~k->key; s_lock &= ~k->key; } // let go
            } else if (k->kind == BAR_KEY) {
                tap(k->key, k->mods | s_mods);
                s_mods &= s_lock; // the one-shot modifiers went with this key
            } else if (k->kind == BAR_PIE) { // the modeling pie at the last point touched, waiting for a tap
                if (!ui_mesh_pie_open(app, s_target_x, s_target_y, 0)) app_set_status(app, "%s", TR("Entre no Modo Edição de uma malha"));
            } else if (k->kind == BAR_KEYBOARD) {
#ifdef __ANDROID__
                tl_android_keyboard_toggle();
#endif
            }
        }
    }
    igEnd();
    igPopStyleVar(6);
    {
        ImGuiIO* io = igGetIO_Nil();
        if (!hovered_bar && io->MousePos.x > -1e30f && io->MousePos.y > -1e30f) {
            s_target_x = io->MousePos.x;
            s_target_y = io->MousePos.y;
        }
        platform_set_key_target(s_target_x, s_target_y);
    }
    // a click elsewhere took the one-shot modifiers with it (Shift+click to extend the selection)
    if (!hovered_bar && (igIsMouseReleased_Nil(ImGuiMouseButton_Left) || igIsMouseReleased_Nil(ImGuiMouseButton_Right)))
        s_mods &= s_lock;
    platform_set_sticky_mods(s_mods);
}
