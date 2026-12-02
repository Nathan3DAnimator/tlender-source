// The Texturing UI (Texture Paint mode, the Texturing workspace): the viewport's painting toolbar, header and brush
// cursor, and the four editors of Substance Painter's layout: the 2D view, the Layers (with the texture set list),
// the texturing Properties (tool, layer, effect, texture set, bake) and the Shelf; the export, new project and save
// dialogs. The logic is app_texpaint.c.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "textransfer.h"
#include "image_read.h"
#include "app_assets.h"
#include "app_texpaint.h"
#include "asset_browser.h"
#include "icons.h"
#include "image.h"
#include "imagelib.h"
#include "io_common.h"
#include "platform.h"
#include "render_view.h"
#include "texcomp.h"
#include "texasset.h"
#include "texgen.h"
#include "texpbr.h"
#include "ui.h"
#include "viewtex.h"

#include <cimgui_impl.h>

static const IconId TOOL_ICONS[TT_COUNT] = { ICON_TP_PAINT, ICON_TP_ERASER, ICON_TP_PROJECTION, ICON_TP_POLYFILL,
                                             ICON_TP_SMUDGE, ICON_TP_CLONE, ICON_TP_PICKER };
static const char* const TOOL_NAMES[TT_COUNT] = { N_("Pintar"), N_("Apagar"), N_("Projeção"), N_("Preenchimento de polígonos"),
                                                  N_("Borrar"), N_("Clonar"), N_("Conta-gotas") };
static const char* const TOOL_TIPS[TT_COUNT] = {
    N_("Pinta todos os canais ligados do pincel de uma vez (o material do pincel), através das costuras UV"),
    N_("Apaga a pintura da camada (ou pinta preto na máscara)"),
    N_("Projeta uma imagem fixa na tela sobre a malha (S + arrastar move o estêncil)"),
    N_("Preenche o triângulo, o polígono, a ilha UV ou a parte da malha sob o clique"),
    N_("Arrasta a tinta na direção do traço"),
    N_("Copia de outro lugar: Ctrl+clique define a fonte, o traço pinta com o deslocamento"),
    N_("Escolhe os valores dos canais sob o clique para o pincel"),
};
static const int TOOL_ACTIONS[TT_COUNT] = { KM_TP_TOOL_PAINT, KM_TP_TOOL_ERASER, KM_TP_TOOL_PROJECTION, KM_TP_TOOL_POLYFILL,
                                            KM_TP_TOOL_SMUDGE, KM_TP_TOOL_CLONE, KM_TP_TOOL_PICKER };
static const IconId LAYER_ICONS[TLT_COUNT] = { ICON_TP_LAYER_PAINT, ICON_TP_LAYER_FILL, ICON_TP_FOLDER, ICON_TP_INSTANCE };
static const IconId EFFECT_ICONS[TFX_COUNT] = { ICON_TP_PAINT, ICON_TP_LAYER_FILL, ICON_TP_GENERATOR, ICON_TP_FILTER,
                                                ICON_TP_LEVELS, ICON_TP_COLOR_SELECT, ICON_TP_ANCHOR };

// --- The mesh maps' state (Bake Mesh Maps): shown in the header, the view, the texture set list and panel ---------

static const char* const MAP_NAMES[MESHMAP_COUNT] = { N_("Normal"), N_("Normal no espaço do objeto"), N_("ID"),
                                                      N_("Oclusão de ambiente"), N_("Curvatura"), N_("Posição"),
                                                      N_("Espessura"), N_("Altura"), N_("Normal curvada"), N_("Opacidade") };
static const char* const MAP_TIPS[MESHMAP_COUNT] = {
    N_("Detalhes do high poly como normal em espaço tangente"),
    N_("A direção da superfície no espaço do objeto (poeira de cima, luz)"),
    N_("Cores por material, objeto ou parte (seleção por cor)"),
    N_("Quanto cada ponto vê do ambiente: sujeira e ferrugem nas cavidades"),
    N_("Quinas convexas e cavidades: desgaste nas bordas"),
    N_("A posição no objeto: gradientes, escorridos de ferrugem"),
    N_("Partes finas e grossas: translucidez, desgaste"),
    N_("Distância entre o high e o low poly"),
    N_("A direção mais aberta ao ambiente"),
    N_("Onde há UV (cobertura das ilhas)"),
};

static const ImU32 BAKE_WARN = 0xFF2E8CE0u; // ABGR: the orange of a missing step
static const ImU32 BAKE_WARN_HOVER = 0xFF48A2F0u;

// The maps a set has (bits of MeshMapType), 0 when nothing was baked.
static unsigned baked_mask(const TexSet* t) {
    unsigned m = 0;
    if (!t || !t->maps || t->maps->tile_count < 1) return 0;
    for (int k = 0; k < MESHMAP_COUNT; k++)
        if (t->maps->tiles[0].map[k].data) m |= 1u << k;
    return m;
}

static int bit_count(unsigned m) {
    int n = 0;
    for (; m; m &= m - 1) n++;
    return n;
}

// A button in a color that asks to be pressed (orange: the set has no maps yet; else the selection blue).
static bool accent_button(const char* label, IconId icon, float w, bool warn) {
    float s = ui_s(), h = igGetFrameHeight(), isz = icon_size();
    ImVec2_c ts = igCalcTextSize(label, NULL, true, -1.0f);
    float content = ts.x + (icon ? isz + 4.0f * s : 0.0f);
    if (w <= 0.0f) w = content + igGetStyle()->FramePadding.x * 2.0f;
    ImVec2_c p = igGetCursorScreenPos();
    bool pressed = igInvisibleButton(label, V2(w, h), 0);
    bool hovered = igIsItemHovered(0), held = igIsItemActive();
    ImU32 base = warn ? BAKE_WARN : g_theme.sel, hov = warn ? BAKE_WARN_HOVER : theme_with_alpha(g_theme.sel, 0.85f);
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), held ? g_theme.widget_pressed : hovered ? hov : base,
                             igGetStyle()->FrameRounding, 0);
    float x = p.x + (w - content) * 0.5f;
    if (icon) {
        icon_draw(dl, icon, x, p.y + (h - isz) * 0.5f, isz, 0xFFFFFFFFu);
        x += isz + 4.0f * s;
    }
    ImDrawList_AddText_Vec2(dl, V2(x, p.y + (h - ts.y) * 0.5f), 0xFFFFFFFFu, label, strstr(label, "##"));
    return pressed;
}

// What the maps of a set are, one line ("7 of 10 maps, 1024 px, high poly: X" or why they are needed).
static void baked_summary(const App* app, const TexSet* t, char* out, size_t cap) {
    unsigned m = baked_mask(t);
    if (!m) {
        snprintf(out, cap, "%s", TR("Sem mapas da malha: geradores e máscaras inteligentes usam valores neutros"));
        return;
    }
    const MeshMapSettings* st = &t->maps->settings;
    const char* high = st->high_count > 0 && st->high_objects[0] >= 0 && st->high_objects[0] < app->scene.object_count
                           ? app->scene.objects[st->high_objects[0]].name
                           : TR("a própria malha");
    snprintf(out, cap, TR("%d de %d mapas · %d px · high poly: %s"), bit_count(m), MESHMAP_COUNT, st->width, high);
}

static void bake_tooltip(const App* app, const TexSet* t) {
    if (!igIsItemHovered(ImGuiHoveredFlags_ForTooltip) || !igBeginTooltip()) return;
    igTextUnformatted(TR("Assar os mapas da malha (Bake Mesh Maps)"), NULL);
    char line[256];
    baked_summary(app, t, line, sizeof line);
    igTextDisabled("%s", line);
    unsigned m = baked_mask(t);
    for (int k = 0; m && k < MESHMAP_COUNT; k++)
        if (m & (1u << k)) igBulletText("%s", TR(MAP_NAMES[k]));
    igEndTooltip();
}

static void stale(App* app, TexSet* t, TexLayer* l) {
    if (l) texlayer_touch(l);
    if (t) texset_touch(t);
    if (app->texpaint) app->texpaint->last_edit = tl_time_seconds();
    texpaint_images_stale(&app->scene);
}

// After a property widget: the set changes now, the undo step when the edit is done (a drag released, a click)
static void edited(App* app, TexSet* t, TexLayer* l, bool changed, const char* label) {
    if (changed) stale(app, t, l);
    if (ui_prop_edited() || (changed && !igIsItemActive())) undo_push(app, label);
}

// --- Viewport: toolbar, header, cursor ------------------------------------------------------------------------------

void ui_texpaint_toolbar(App* app) {
    TexPaintApp* tp = app_texpaint(app);
    if (!tp) return;
    if (ui_toolbar_begin("texpaint_toolbar", 1)) {
        for (int t = 0; t < TT_COUNT; t++) {
            if (t == TT_POLYFILL || t == TT_PICKER) ui_toolbar_group(); // painting | filling and moving paint | picking
            igPushID_Int(t);
            if (ui_toolbar_button("##tptool", TOOL_ICONS[t], tp->tool == t, TR(TOOL_NAMES[t]), TR(TOOL_TIPS[t]), TOOL_ACTIONS[t], false))
                app_texpaint_set_tool(app, t);
            igPopID();
        }
    }
    ui_toolbar_end();
}

static const char* display_label(TexPaintApp* tp) {
    if (tp->display == TDM_CHANNEL) return TR(texchannel_def(tp->channel)->name_msgid);
    if (tp->display == TDM_MASK) return TR("Máscara");
    return TR("Material");
}

void ui_texpaint_header(App* app) {
    TexPaintApp* tp = app_texpaint(app);
    TexSet* t = app_texpaint_set(app);
    if (!tp) return;
    float sc = app->ui_scale;
    TexBrush* b = app_texpaint_brush(app);
    // the mesh maps, always in sight: orange while the set has none (generators and smart materials need them)
    if (t) {
        igSameLine(0.0f, 10.0f * sc);
        bool missing = !baked_mask(t);
        bool press = missing ? accent_button(TR("Assar mapas##tpbake"), ICON_TP_BAKE, 0.0f, true)
                             : ui_button(TR("Mapas assados##tpbake"), ICON_TP_BAKE, 0.0f);
        if (press) tp->show_bake = true;
        bake_tooltip(app, t);
        // where an asset dropped on the mesh goes (Substance's drag and drop masks by ID, UV island or mesh part)
        igSameLine(0.0f, 8.0f * sc);
        igSetNextItemWidth(128.0f * sc);
        char lbl[96];
        snprintf(lbl, sizeof lbl, "%s", TR(texdrop_mode_name(tp->drop_mode)));
        if (igBeginCombo("##tpdropmode", lbl, 0)) {
            for (int m = 0; m < TDROP_COUNT; m++)
                if (igSelectable_Bool(TR(texdrop_mode_name(m)), tp->drop_mode == m, 0, V2(0, 0))) tp->drop_mode = m;
            igEndCombo();
        }
        ui_tooltip(TR("Soltar assets em: onde um material arrastado para a malha vai (Automático: a cor de ID sob o mouse "
                      "quando o mapa de ID tem várias cores, senão o texture set)"), -1);
    }
    igSameLine(0.0f, 10.0f * sc);
    ui_icon(TOOL_ICONS[tp->tool], g_theme.icon);
    igSameLine(0.0f, 4.0f * sc);
    igTextUnformatted(TR(TOOL_NAMES[tp->tool]), NULL);
    if (tp->tool != TT_PICKER) {
        igSameLine(0.0f, 8.0f * sc);
        igSetNextItemWidth(92.0f * sc);
        igDragFloat("##tpsize", &b->size, 0.5f, 1.0f, 1000.0f, TR("Tamanho %.0f px"), ImGuiSliderFlags_AlwaysClamp);
        ui_tooltip(TR("Raio do pincel (F, [ e ])"), KM_TP_SIZE);
        igSameLine(0.0f, 2.0f * sc);
        if (ui_icon_button("##tppress", ICON_BRUSH, b->pressure_size, NULL)) b->pressure_size = !b->pressure_size;
        ui_tooltip(TR("O tamanho segue a pressão da caneta"), -1);
        igSameLine(0.0f, 6.0f * sc);
        igSetNextItemWidth(84.0f * sc);
        ui_slider_float("##tpflow", &b->flow, 0.0f, 1.0f, TR("Fluxo %.2f"));
        ui_tooltip(TR("Quanto cada toque do pincel deposita (Shift+F)"), KM_TP_FLOW);
        igSameLine(0.0f, 2.0f * sc);
        if (ui_icon_button("##tppress2", ICON_BRUSH, b->pressure_flow, NULL)) b->pressure_flow = !b->pressure_flow;
        ui_tooltip(TR("O fluxo segue a pressão da caneta"), -1);
        igSameLine(0.0f, 6.0f * sc);
        bool sym = (b->symmetry & 1) != 0;
        if (ui_icon_button("##tpsym", ICON_TP_SYMMETRY, sym, NULL)) {
            int s = b->symmetry ^ 1;
            for (int i = 0; i < TT_COUNT; i++) tp->brush[i].symmetry = s;
        }
        ui_tooltip(TR("Simetria em X (L)"), KM_TP_SYMMETRY);
    }
}

// The notice in the view while the active set has no mesh maps: what they are for, a button, a close box.
static void bake_notice(App* app, TexPaintApp* tp, TexSet* t) {
    if (!t || baked_mask(t) || tp->bake_hint_closed == t->uid || app->busy) return;
    View3D* v = &app->view;
    float sc = app->ui_scale;
    static float last_w = 420.0f;
    igSetNextWindowBgAlpha(0.94f);
    igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 6.0f * sc);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing;
    if (ui_overlay_begin("tp_bake_notice", v->x + (v->w - last_w) * 0.5f, v->y + 44.0f * sc, flags)) {
        ui_icon(ICON_WARNING, BAKE_WARN);
        igSameLine(0, 6 * sc);
        char line[160];
        snprintf(line, sizeof line, TR("%s ainda não tem os mapas da malha"), t->name);
        igTextUnformatted(line, NULL);
        igSameLine(0, 12 * sc);
        if (accent_button(TR("Assar agora##tpnotice"), ICON_TP_BAKE, 0.0f, true)) tp->show_bake = true;
        igSameLine(0, 4 * sc);
        if (ui_icon_button("##tpnoticeclose", ICON_CLOSE, false, NULL)) tp->bake_hint_closed = t->uid;
        ui_tooltip(TR("Esconder o aviso deste texture set"), -1);
        igTextDisabled("%s", TR("Curvatura, AO, posição e espessura: o desgaste nas bordas, a sujeira nas cavidades e a "
                                "poeira dos materiais inteligentes vêm deles"));
        last_w = igGetWindowWidth();
    }
    ui_overlay_end();
    igPopStyleVar(1);
}

// What the views show: the material, a channel or the active layer's mask (the 2D view's header)
static void display_combo(App* app, TexPaintApp* tp, TexSet* t, float width) {
    igSetNextItemWidth(width);
    if (igBeginCombo("##tpdisplay", display_label(tp), 0)) {
        if (igSelectable_Bool(TR("Material"), tp->display == TDM_MATERIAL, 0, V2(0, 0))) tp->display = TDM_MATERIAL;
        for (int c = 0; t && c < TCH_COUNT; c++) {
            if (!t->ch[c].on) continue;
            igPushID_Int(c);
            if (igSelectable_Bool(TR(texchannel_def(c)->name_msgid), tp->display == TDM_CHANNEL && tp->channel == c, 0, V2(0, 0))) {
                tp->display = TDM_CHANNEL;
                tp->channel = c;
            }
            igPopID();
        }
        TexLayer* l = app_texpaint_layer(app);
        if (l && l->has_mask && igSelectable_Bool(TR("Máscara da camada ativa"), tp->display == TDM_MASK, 0, V2(0, 0)))
            tp->display = TDM_MASK;
        igEndCombo();
    }
    ui_tooltip(TR("O que a vista mostra: o material, um canal (C) ou a máscara (M)"), KM_TP_CHANNEL_CYCLE);
}

// The stencil of the Projection tool: its image half transparent over the view.
static void draw_stencil(App* app, ImDrawList* dl) {
    TexPaintApp* tp = app->texpaint;
    TexBrush* b = &tp->brush[TT_PROJECTION];
    if (!b->stencil[0]) return;
    const TlImage* im = image_cache_get(b->stencil);
    if (!im || im->width < 1) return;
    VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, im, NULL, NULL);
    if (!set) return;
    float w = b->stencil_scale > 1 ? b->stencil_scale : 1, h = w * (float)im->height / (float)im->width;
    float cx = app->view.x + b->stencil_x, cy = app->view.y + b->stencil_y;
    float c = cosf(b->stencil_angle), s = sinf(b->stencil_angle);
    ImVec2_c p[4];
    float corners[4][2] = { { -0.5f, -0.5f }, { 0.5f, -0.5f }, { 0.5f, 0.5f }, { -0.5f, 0.5f } };
    for (int i = 0; i < 4; i++) {
        float lx = corners[i][0] * w, ly = corners[i][1] * h;
        p[i] = V2(cx + lx * c - ly * s, cy + lx * s + ly * c);
    }
    ImTextureRef_c ref;
    ref._TexData = NULL;
    ref._TexID = (ImTextureID)(uintptr_t)set;
    ImDrawList_AddImageQuad(dl, ref, p[0], p[1], p[2], p[3], V2(0, 1), V2(1, 1), V2(1, 0), V2(0, 0), COL32(255, 255, 255, 110));
    ImDrawList_AddPolyline(dl, p, 4, COL32(255, 255, 255, 140), 1.0f, ImDrawFlags_Closed);
}

void ui_texpaint_viewport(App* app, ImDrawList* dl, bool active) {
    if (app->mode != MODE_TEXTURE_PAINT) return;
    TexPaintApp* tp = app_texpaint(app);
    if (!tp) return;
    float sc = app->ui_scale;
    if (active) bake_notice(app, tp, app_texpaint_set(app));
    if (tp->tool == TT_PROJECTION) draw_stencil(app, dl);
    // a shelf asset dragged over the mesh: the region under the mouse is tinted (the renderer) and named here
    int dragged = asset_browser_dragging(app);
    if (active && dragged >= 0 && app->hover_editor == ED_VIEW3D) {
        ImVec2_c m = igGetIO_Nil()->MousePos;
        TexProject* p = app_texpaint_project(app);
        if (app_texpaint_drag_over(app, dragged, m.x, m.y) && p) {
            const TexSet* ts = &p->sets[tp->drop.set];
            char line[160];
            if (tp->drop.mode == TDROP_SET) snprintf(line, sizeof line, TR("Soltar em: %s"), ts->name);
            else snprintf(line, sizeof line, TR("Soltar em: %s · %s (máscara)"), ts->name, TR(texdrop_mode_name(tp->drop.mode)));
            ImVec2_c at = V2(m.x + 18 * sc, m.y + 18 * sc);
            ImVec2_c ts2 = igCalcTextSize(line, NULL, false, -1);
            ImDrawList_AddRectFilled(dl, V2(at.x - 4 * sc, at.y - 2 * sc), V2(at.x + ts2.x + 4 * sc, at.y + ts2.y + 2 * sc),
                                     COL32(30, 30, 30, 220), 3 * sc, 0);
            if (tp->drop.mode == TDROP_ID) {
                float* c = tp->drop.id;
                ImDrawList_AddRectFilled(dl, V2(at.x - 4 * sc - ts2.y - 4 * sc, at.y - 2 * sc), V2(at.x - 6 * sc, at.y + ts2.y + 2 * sc),
                                         COL32((int)(c[0] * 255), (int)(c[1] * 255), (int)(c[2] * 255), 255), 2 * sc, 0);
            }
            ImDrawList_AddText_Vec2(dl, at, COL32(255, 200, 120, 255), line, NULL);
        }
    } else if (tp->drop.valid && dragged < 0) {
        tp->drop.valid = false;
    }
    if (active && tp->pick_id_effect && tp->hover) { // the ID eyedropper's cursor
        ImVec2_c c = V2(tp->hover_x, tp->hover_y);
        ImDrawList_AddCircle(dl, c, 7 * sc, COL32(0, 0, 0, 160), 0, 2.5f);
        ImDrawList_AddCircle(dl, c, 7 * sc, COL32(255, 200, 120, 255), 0, 1.5f);
        ImDrawList_AddText_Vec2(dl, V2(c.x + 12 * sc, c.y + 8 * sc), COL32(255, 200, 120, 255), TR("Escolher cor de ID"), NULL);
    }
    TexBrush* b = app_texpaint_brush(app);
    const View3D* v = &app->view;
    bool inside = tp->hover_x >= v->x && tp->hover_x < v->x + v->w && tp->hover_y >= v->y && tp->hover_y < v->y + v->h;
    bool fresh = tp->hover && igGetFrameCount() - tp->hover_frame <= 1;
    if (active && (fresh || tp->stroke_on || tp->phase != TPP_NONE) && inside && !tp->view2d && tp->tool != TT_PICKER) {
        ImVec2_c c = V2(tp->hover_x, tp->hover_y);
        if (tp->phase == TPP_SIZE || tp->phase == TPP_FLOW) c = V2(tp->modal_x, tp->hover_y);
        float r = b->size;
        ImDrawList_AddCircle(dl, c, r + 1.0f, COL32(0, 0, 0, 120), 0, 1.5f);
        ImDrawList_AddCircle(dl, c, r, COL32(255, 255, 255, 200), 0, 1.2f);
        if (b->hardness < 0.99f) ImDrawList_AddCircle(dl, c, r * b->hardness, COL32(255, 255, 255, 70), 0, 1.0f);
        if (tp->phase == TPP_FLOW) ImDrawList_AddCircleFilled(dl, c, r, COL32(255, 255, 255, (int)(b->flow * 90)), 0);
        if (b->symmetry & 1) // the mirrored dab would be where the mirrored surface is: a mark on the screen's center line
            ImDrawList_AddLine(dl, V2(v->x + v->w * 0.5f, v->y), V2(v->x + v->w * 0.5f, v->y + v->h), COL32(255, 80, 80, 50), 1.0f);
        if (tp->tool == TT_CLONE && tp->clone_set) {
            ImVec2_c s = V2(v->x + tp->clone_x, v->y + tp->clone_y);
            ImDrawList_AddCircle(dl, s, 6 * sc, COL32(120, 220, 255, 220), 0, 1.5f);
        }
    }
    // The last stroke's time and the set's size, bottom left
    TexSet* t = app_texpaint_set(app);
    if (t) {
        int layers = 0, blocks = 0;
        size_t bytes = 0;
        texset_stats(t, &layers, &blocks, &bytes);
        char line[192];
        snprintf(line, sizeof line, TR("%s · %d px · %d camada(s) · %.1f MB pintados · toque %.2f ms"), t->name, t->width, layers,
                 (double)bytes / (1024.0 * 1024.0), tp->dab_ms);
        ImDrawList_AddText_Vec2(dl, V2(v->x + 12 * sc, v->y + v->h - igGetTextLineHeight() - 8 * sc), g_theme.viewport_text, line, NULL);
    }
}

void ui_texpaint_main_menus(App* app) {
    if (app->mode != MODE_TEXTURE_PAINT) return;
    TexPaintApp* tp = app_texpaint(app);
    if (!tp || !ui_vp_menu_begin(TR("Texturização"), "vpm_texturing")) return;
    if (ui_menu_item(ICON_TP_LAYER_PAINT, TR("Nova camada de pintura"), KM_TP_ADD_PAINT_LAYER, false, app_texpaint_set(app) != NULL))
        app_texpaint_add_layer(app, TLT_PAINT);
    if (ui_menu_item(ICON_TP_LAYER_FILL, TR("Nova camada de preenchimento"), KM_TP_ADD_FILL_LAYER, false, app_texpaint_set(app) != NULL))
        app_texpaint_add_layer(app, TLT_FILL);
    if (ui_menu_item(ICON_TP_FOLDER, TR("Nova pasta"), -1, false, app_texpaint_set(app) != NULL)) app_texpaint_add_layer(app, TLT_FOLDER);
    igSeparator();
    if (ui_menu_item(ICON_TP_BAKE, TR("Assar os mapas da malha..."), -1, false, true)) tp->show_bake = true;
    if (ui_menu_item(ICON_TP_EXPORT, TR("Exportar texturas..."), KM_TP_EXPORT, false, true)) tp->show_export = true;
    if (ui_menu_item(ICON_TP_TEXSET, TR("Transferir para outro mapa UV..."), -1, false, app_texpaint_project(app) != NULL)) tp->show_transfer = true;
    if (ui_menu_item(ICON_TP_TEXSET, TR("Novo projeto..."), -1, false, true)) tp->show_new = true;
    ui_vp_menu_end();
}

// --- The 2D view's textures: ImGui textures of the GPU composite's outputs ------------------------------------------

typedef struct ViewTexEntry {
    VkImageView view;
    VkDescriptorSet set;
    int used; // frame
} ViewTexEntry;
static ViewTexEntry s_vt[32];

static VkDescriptorSet output_texture(App* app, uint32_t set_uid, int output, int tile, int* w, int* h) {
    if (!app->renderer.texgpu) return VK_NULL_HANDLE;
    VkImageView view = texgpu_output_view(app->renderer.texgpu, set_uid, output, tile, w, h);
    if (!view) return VK_NULL_HANDLE;
    int frame = igGetFrameCount(), free_slot = -1, old = 0;
    for (int i = 0; i < 32; i++) {
        if (s_vt[i].view == view && s_vt[i].set) {
            s_vt[i].used = frame;
            return s_vt[i].set;
        }
        if (!s_vt[i].set && free_slot < 0) free_slot = i;
        if (s_vt[i].used < s_vt[old].used) old = i;
    }
    if (free_slot < 0) { // the oldest goes (not drawn for a while)
        if (frame - s_vt[old].used < 4) return VK_NULL_HANDLE;
        ImGui_ImplVulkan_RemoveTexture(s_vt[old].set);
        s_vt[old].set = VK_NULL_HANDLE;
        free_slot = old;
    }
    s_vt[free_slot].view = view;
    s_vt[free_slot].set = ImGui_ImplVulkan_AddTexture(view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    s_vt[free_slot].used = frame;
    return s_vt[free_slot].set;
}

static void output_textures_collect(void) {
    int frame = igGetFrameCount();
    for (int i = 0; i < 32; i++)
        if (s_vt[i].set && frame - s_vt[i].used > 240) {
            ImGui_ImplVulkan_RemoveTexture(s_vt[i].set);
            s_vt[i].set = VK_NULL_HANDLE;
            s_vt[i].view = VK_NULL_HANDLE;
        }
}

void ui_texpaint_release_imgui(App* app) {
    for (int i = 0; i < 32; i++)
        if (s_vt[i].set) ImGui_ImplVulkan_RemoveTexture(s_vt[i].set);
    memset(s_vt, 0, sizeof s_vt);
}

// --- 2D view --------------------------------------------------------------------------------------------------------

void ui_texpaint_2d_draw(App* app, float x, float y, float w, float h) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                          ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoTitleBar;
    float sc = ui_s();
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Vista 2D da textura"), "texpaint_2d", x, y, w, h, wf)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    output_textures_collect();
    TexPaintApp* tp = app_texpaint(app);
    TexProject* p = app_texpaint_project(app);
    TexSet* t = app_texpaint_set(app);
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    if (!tp || !p || !t) {
        igTextDisabled("%s", TR("Entre no Modo Pintura de textura (aba Texturing) com uma malha"));
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    igTextUnformatted(t->name, NULL);
    igSameLine(0, 10 * sc);
    if (ui_button(TR("Enquadrar"), ICON_VIEW_SELECTED, 0)) tp->v2_zoom = 0.0f;
    igSameLine(0, 10 * sc);
    display_combo(app, tp, t, 150 * sc);
    ImVec2_c c0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 10 || avail.y < 10) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    igBeginChild_Str("##tp2dcanvas", avail, ImGuiChildFlags_None,
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImDrawList* dl = igGetWindowDrawList();
    float cx0 = c0.x, cy0 = c0.y, cw = avail.x, ch = avail.y;
    // the tiles' extent (UDIM: columns and rows of the used tiles)
    int maxc = 1, maxr = 1;
    for (int i = 0; i < t->tile_count; i++) {
        int num = t->tiles ? t->tiles[i] : 1001;
        int col = (num - 1001) % 10 + 1, row = (num - 1001) / 10 + 1;
        if (col > maxc) maxc = col;
        if (row > maxr) maxr = row;
    }
    if (tp->v2_zoom <= 0.0f) {
        tp->v2_zoom = fminf(cw / maxc, ch / maxr) * 0.92f;
        tp->v2_x = maxc * 0.5f;
        tp->v2_y = maxr * 0.5f;
    }
    float ox = cx0 + cw * 0.5f - tp->v2_x * tp->v2_zoom, oy = cy0 + ch * 0.5f + tp->v2_y * tp->v2_zoom;
    float mx = io->MousePos.x, my = io->MousePos.y;
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                   mx >= cx0 && mx < cx0 + cw && my >= cy0 && my < cy0 + ch;
    ImDrawList_AddRectFilled(dl, V2(cx0, cy0), V2(cx0 + cw, cy0 + ch), g_theme.node_bg, 0, 0);
    int output = tp->display == TDM_CHANNEL ? tp->channel : tp->display == TDM_MASK ? TEXGPU_DISPLAY : TCH_BASE_COLOR;
    for (int i = 0; i < t->tile_count; i++) {
        int num = t->tiles ? t->tiles[i] : 1001;
        float u0 = (float)((num - 1001) % 10), v0 = (float)((num - 1001) / 10);
        ImVec2_c a = V2(ox + u0 * tp->v2_zoom, oy - (v0 + 1) * tp->v2_zoom), b = V2(ox + (u0 + 1) * tp->v2_zoom, oy - v0 * tp->v2_zoom);
        int tw = 0, th = 0;
        VkDescriptorSet set = output_texture(app, t->uid, output, i, &tw, &th);
        if (set) {
            ImTextureRef_c ref;
            ref._TexData = NULL;
            ref._TexID = (ImTextureID)(uintptr_t)set;
            ImDrawList_AddImage(dl, ref, a, b, V2(0, 1), V2(1, 0), COL32(255, 255, 255, 255));
        } else {
            ImDrawList_AddRectFilled(dl, a, b, COL32(70, 70, 70, 255), 0, 0);
        }
        ImDrawList_AddRect(dl, a, b, COL32(0, 0, 0, 180), 0, 1.0f, 0);
        if (t->udim) {
            char lbl[16];
            snprintf(lbl, sizeof lbl, "%d", num);
            ImDrawList_AddText_Vec2(dl, V2(a.x + 4 * sc, a.y + 2 * sc), COL32(255, 255, 255, 200), lbl, NULL);
        }
    }
    // the UV wireframe of the set's faces (light meshes only)
    Object* o = app_mode_object(app);
    const Mesh* m = o && o->mesh >= 0 ? &app->scene.meshes[o->mesh] : NULL;
    if (m && m->uv && m->loop_count < 400000) {
        ImU32 wc = COL32(255, 255, 255, 50);
        for (uint32_t f = 0; f < m->face_count; f++) {
            int slot = m->face_mat ? m->face_mat[f] : 0;
            if (slot != t->slot && !(t->slot == p->set_count - 1 && slot >= p->set_count)) continue;
            uint32_t s0 = m->face_start[f], n = m->face_size[f];
            for (uint32_t k = 0; k < n; k++) {
                const float* ua = m->uv[s0 + k];
                const float* ub = m->uv[s0 + (k + 1) % n];
                ImDrawList_AddLine(dl, V2(ox + ua[0] * tp->v2_zoom, oy - ua[1] * tp->v2_zoom),
                                   V2(ox + ub[0] * tp->v2_zoom, oy - ub[1] * tp->v2_zoom), wc, 1.0f);
            }
        }
    }
    // input: wheel zooms at the mouse, the middle button (or Alt+left with Emulate 3 Button Mouse) pans, left paints
    static UiNav2D s_nav;
    if (hovered && io->MouseWheel != 0.0f) {
        float f = powf(1.15f, io->MouseWheel);
        float u = (mx - ox) / tp->v2_zoom, vv = (oy - my) / tp->v2_zoom;
        tp->v2_zoom = fminf(fmaxf(tp->v2_zoom * f, 16.0f), 200000.0f);
        float nox = mx - u * tp->v2_zoom, noy = my + vv * tp->v2_zoom;
        tp->v2_x = (cx0 + cw * 0.5f - nox) / tp->v2_zoom;
        tp->v2_y = (noy - (cy0 + ch * 0.5f)) / tp->v2_zoom;
    }
    float ndx, ndy, nzoom, nax, nay;
    int nav = ui_nav2d(&s_nav, hovered && !(tp->stroke_on && tp->view2d), true, &ndx, &ndy, &nzoom, &nax, &nay);
    if (nav == UI_NAV_PAN) {
        tp->v2_x -= ndx / tp->v2_zoom;
        tp->v2_y += ndy / tp->v2_zoom;
    } else if (nav == UI_NAV_ZOOM) { // Ctrl+middle: around the press point
        float u = (nax - ox) / tp->v2_zoom, vv = (oy - nay) / tp->v2_zoom;
        tp->v2_zoom = fminf(fmaxf(tp->v2_zoom * nzoom, 16.0f), 200000.0f);
        float nox = nax - u * tp->v2_zoom, noy = nay + vv * tp->v2_zoom;
        tp->v2_x = (cx0 + cw * 0.5f - nox) / tp->v2_zoom;
        tp->v2_y = (noy - (cy0 + ch * 0.5f)) / tp->v2_zoom;
    } else if (tp->stroke_on && tp->view2d) {
        app_texpaint_update_2d(app, mx, my, ox, oy, tp->v2_zoom);
    } else if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !app_texpaint_busy(app)) {
        app_texpaint_press_2d(app, mx, my, ox, oy, tp->v2_zoom);
    }
    if (hovered && !io->WantTextInput) app_texpaint_keys(app, mx, my);
    if (hovered || (tp->stroke_on && tp->view2d)) {
        TexBrush* b = app_texpaint_brush(app);
        ImDrawList_AddCircle(dl, V2(mx, my), b->size, COL32(255, 255, 255, 200), 0, 1.2f);
        ImDrawList_AddCircle(dl, V2(mx, my), b->size + 1, COL32(0, 0, 0, 120), 0, 1.5f);
    }
    igEndChild();
    ui_area_end();
    igPopStyleVar(1);
}

// --- Layers ---------------------------------------------------------------------------------------------------------

static void blend_combo(const char* id, uint8_t* blend, bool mask, bool* changed) {
    igSetNextItemWidth(igGetFontSize() * 7.0f);
    if (igBeginCombo(id, TR(texblend_name(*blend)), ImGuiComboFlags_HeightLarge)) {
        for (int m = 0; m < TBM_COUNT; m++) {
            if (mask && m >= TBM_NORMAL_COMBINE) continue;
            if (igSelectable_Bool(TR(texblend_name(m)), *blend == m, 0, V2(0, 0))) {
                *blend = (uint8_t)m;
                *changed = true;
            }
        }
        igEndCombo();
    }
}

// The channel whose blend / opacity a layer row shows (the one in view, else Base Color)
static int focus_channel(TexPaintApp* tp) { return tp->display == TDM_CHANNEL ? tp->channel : TCH_BASE_COLOR; }

static void layer_context_menu(App* app, TexSet* t, int i) {
    TexPaintApp* tp = app->texpaint;
    TexLayer* l = &t->layers[i];
    if (!igBeginPopupContextItem("##lctx", ImGuiPopupFlags_MouseButtonRight)) return;
    app_texpaint_select_layer(app, i, false, -1);
    if (ui_menu_item(ICON_TP_SMART_MATERIAL, TR("Criar material inteligente"), -1, false, true)) {
        tp->show_save = true;
        tp->save_kind = 0;
        snprintf(tp->save_name, sizeof tp->save_name, "%s", l->name);
    }
    if (ui_menu_item(ICON_TP_SMART_MASK, TR("Criar máscara inteligente"), -1, false, l->has_mask)) {
        tp->show_save = true;
        tp->save_kind = 1;
        snprintf(tp->save_name, sizeof tp->save_name, "%s", l->name);
    }
    if (ui_menu_item(ICON_MATERIAL, TR("Salvar como material"), -1, false, l->type == TLT_FILL)) {
        tp->show_save = true;
        tp->save_kind = 2;
        snprintf(tp->save_name, sizeof tp->save_name, "%s", l->name);
    }
    igSeparator();
    if (ui_menu_item(ICON_TP_MASK, TR("Adicionar máscara preta"), -1, false, !l->has_mask)) app_texpaint_add_mask(app, 0);
    if (ui_menu_item(ICON_TP_MASK, TR("Adicionar máscara branca"), -1, false, !l->has_mask)) app_texpaint_add_mask(app, 1);
    if (ui_menu_item(ICON_TRASH, TR("Remover máscara"), -1, false, l->has_mask)) app_texpaint_remove_mask(app);
    if (ui_menu_item(ICON_TP_COLOR_SELECT, TR("Adicionar máscara com seleção de cor"), -1, false, true)) app_texpaint_add_color_select_mask(app);
    if (ui_menu_item(ICON_TP_MASK, l->mask_on ? TR("Desligar a máscara") : TR("Ligar a máscara"), -1, false, l->has_mask)) {
        l->mask_on = !l->mask_on;
        texlayer_touch(l);
        app_texpaint_changed(app, N_("Ligar a máscara"));
    }
    igSeparator();
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar camada"), KM_TP_DUPLICATE_LAYER, false, true)) app_texpaint_duplicate_layer(app);
    if (ui_menu_item(ICON_TP_INSTANCE, TR("Criar instância"), -1, false, l->type != TLT_FOLDER && l->type != TLT_INSTANCE))
        app_texpaint_add_instance(app);
    if (ui_menu_item(ICON_TP_FOLDER, TR("Agrupar em pasta"), KM_TP_GROUP_LAYERS, false, true)) app_texpaint_group_layers(app);
    if (ui_menu_item(ICON_TRASH, TR("Excluir camada"), KM_TP_DELETE_LAYER, false, true)) app_texpaint_delete_layer(app);
    igEndPopup();
}

static void effects_rows(App* app, TexSet* t, int li, bool mask, float indent) {
    TexLayer* l = &t->layers[li];
    int n = mask ? l->mask_count : l->content_count;
    TexEffect* fx = mask ? l->mask : l->content;
    for (int k = n - 1; k >= 0; k--) { // top first
        TexEffect* e = &fx[k];
        igPushID_Int((mask ? 1000 : 0) + k);
        igIndent(indent);
        bool sel = t->active == li && t->active_mask == mask && t->active_effect == k;
        if (ui_icon_button("##fxon", e->on ? ICON_EYE_OPEN : ICON_EYE_CLOSED, false, NULL)) {
            e->on = !e->on;
            stale(app, t, l);
            undo_push(app, N_("Mostrar efeito"));
        }
        igSameLine(0, 4 * ui_s());
        ui_icon(EFFECT_ICONS[e->type < TFX_COUNT ? e->type : 0], mask ? COL32(200, 200, 200, 255) : g_theme.icon);
        igSameLine(0, 4 * ui_s());
        char label[96];
        snprintf(label, sizeof label, "%s%s", mask ? TR("Máscara: ") : "", e->name[0] ? e->name : TR(texeffect_name(e->type)));
        if (igSelectable_Bool(label, sel, 0, V2(0, 0))) app_texpaint_select_layer(app, li, mask, k);
        if (igBeginPopupContextItem("##fxctx", ImGuiPopupFlags_MouseButtonRight)) {
            if (ui_menu_item(ICON_TRIA_UP, TR("Subir"), -1, false, k < n - 1) && texlayer_move_effect(l, mask, k, k + 1)) {
                stale(app, t, l);
                undo_push(app, N_("Mover efeito"));
            }
            if (ui_menu_item(ICON_TRIA_DOWN, TR("Descer"), -1, false, k > 0) && texlayer_move_effect(l, mask, k, k - 1)) {
                stale(app, t, l);
                undo_push(app, N_("Mover efeito"));
            }
            if (ui_menu_item(ICON_TRASH, TR("Remover efeito"), -1, false, true)) app_texpaint_remove_effect(app, mask, k);
            igEndPopup();
        }
        igUnindent(indent);
        igPopID();
    }
}

static void add_effect_menu(App* app, bool mask) {
    static const int types[] = { TFX_FILL, TFX_PAINT, TFX_GENERATOR, TFX_FILTER, TFX_LEVELS, TFX_COLOR_SELECT, TFX_ANCHOR };
    for (size_t i = 0; i < sizeof types / sizeof types[0]; i++) {
        int ty = types[i];
        if (ty == TFX_GENERATOR || ty == TFX_FILTER) {
            if (ui_begin_menu(EFFECT_ICONS[ty], TR(texeffect_name(ty)), true)) {
                int want = ty == TFX_GENERATOR ? TEXGEN_GENERATOR : TEXGEN_FILTER;
                for (int g = 0; g < texgen_count(); g++) {
                    const TexGenDef* d = texgen_def(g);
                    if ((int)d->kind != want) continue;
                    if (ui_menu_item_text(ICON_NONE, TR(d->name_msgid), NULL, false, true)) app_texpaint_add_effect(app, mask, ty, d->id);
                }
                igEndMenu();
            }
            continue;
        }
        if (ty == TFX_COLOR_SELECT && !mask) continue;
        if (ui_menu_item(EFFECT_ICONS[ty], TR(texeffect_name(ty)), -1, false, true)) app_texpaint_add_effect(app, mask, ty, NULL);
    }
}

static void texture_set_list(App* app, TexProject* p) {
    igSeparatorText(TR("Texture sets"));
    for (int i = 0; i < p->set_count; i++) {
        TexSet* t = &p->sets[i];
        igPushID_Int(i);
        ui_icon(ICON_TP_TEXSET, g_theme.icon);
        igSameLine(0, 4 * ui_s());
        char lbl[128];
        snprintf(lbl, sizeof lbl, "%s  (%d px%s)", t->name, t->width, t->udim ? ", UDIM" : "");
        float right = igGetContentRegionAvail().x;
        if (igSelectable_Bool(lbl, p->active_set == i, ImGuiSelectableFlags_AllowOverlap, V2(right - icon_size() - 6 * ui_s(), 0)))
            app_texpaint_set_active_set(app, i);
        // the set's mesh maps at the end of its row: a check when baked, the orange warning when not (click: bake)
        igSameLine(0, 4 * ui_s());
        bool baked = baked_mask(t) != 0;
        if (ui_icon_button("##maps", baked ? ICON_CHECK : ICON_WARNING, false, NULL)) {
            app_texpaint_set_active_set(app, i);
            app->texpaint->show_bake = true;
        }
        bake_tooltip(app, t);
        igPopID();
    }
    TexSet* t = app_texpaint_set(app);
    if (t && !baked_mask(t)) { // the active set without maps: the button right under the list, as Substance's
        if (accent_button(TR("Assar os mapas da malha...##tplist"), ICON_TP_BAKE, igGetContentRegionAvail().x, true))
            app->texpaint->show_bake = true;
        bake_tooltip(app, t);
    }
}

void ui_texpaint_layers_draw(App* app, float x, float y, float w, float h) {
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoTitleBar;
    float sc = ui_s();
    if (!ui_area_begin(TR("Camadas de textura"), "texpaint_layers", x, y, w, h, wf)) {
        ui_area_end();
        return;
    }
    ui_area_header(app, TR("Camadas"));
    TexPaintApp* tp = app_texpaint(app);
    TexProject* p = app_texpaint_project(app);
    TexSet* t = app_texpaint_set(app);
    if (!tp || !p || !t) {
        igTextDisabled("%s", TR("Entre no Modo Pintura de textura com uma malha"));
        ui_area_end();
        return;
    }
    texture_set_list(app, p);
    igSeparatorText(TR("Camadas"));
    // tool row: new paint / fill / folder layer, mask, effect, duplicate, delete
    if (ui_icon_button("##addpaint", ICON_TP_LAYER_PAINT, false, NULL)) app_texpaint_add_layer(app, TLT_PAINT);
    ui_tooltip(TR("Nova camada de pintura"), KM_TP_ADD_PAINT_LAYER);
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##addfill", ICON_TP_LAYER_FILL, false, NULL)) app_texpaint_add_layer(app, TLT_FILL);
    ui_tooltip(TR("Nova camada de preenchimento"), KM_TP_ADD_FILL_LAYER);
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##addfolder", ICON_TP_FOLDER, false, NULL)) app_texpaint_add_layer(app, TLT_FOLDER);
    ui_tooltip(TR("Nova pasta"), -1);
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##addmask", ICON_TP_MASK, false, NULL)) igOpenPopup_Str("##maskmenu", 0);
    ui_tooltip(TR("Adicionar máscara à camada"), -1);
    if (igBeginPopup("##maskmenu", 0)) {
        if (ui_menu_item(ICON_TP_MASK, TR("Máscara preta"), -1, false, true)) app_texpaint_add_mask(app, 0);
        if (ui_menu_item(ICON_TP_MASK, TR("Máscara branca"), -1, false, true)) app_texpaint_add_mask(app, 1);
        if (ui_menu_item(ICON_TP_COLOR_SELECT, TR("Máscara com seleção de cor"), -1, false, true)) app_texpaint_add_color_select_mask(app);
        igSeparator();
        add_effect_menu(app, true);
        igEndPopup();
    }
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##addfx", ICON_TP_EFFECT, false, NULL)) igOpenPopup_Str("##fxmenu", 0);
    ui_tooltip(TR("Adicionar efeito ao conteúdo"), -1);
    if (igBeginPopup("##fxmenu", 0)) {
        add_effect_menu(app, false);
        igEndPopup();
    }
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##dup", ICON_DUPLICATE, false, NULL)) app_texpaint_duplicate_layer(app);
    ui_tooltip(TR("Duplicar camada"), KM_TP_DUPLICATE_LAYER);
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##del", ICON_TRASH, false, NULL)) app_texpaint_delete_layer(app);
    ui_tooltip(TR("Excluir camada"), KM_TP_DELETE_LAYER);

    // the stack, top first, folders with their children
    int fc = focus_channel(tp);
    igBeginChild_Str("##tplayers", V2(0, 0), ImGuiChildFlags_None, 0);
    int hide_below = -1; // a collapsed folder's depth: its children are skipped
    int move_from = -1, move_to = -1, move_depth = 0;
    for (int i = 0; i < t->layer_count; i++) {
        TexLayer* l = &t->layers[i];
        if (hide_below >= 0) {
            if (l->depth > hide_below) continue;
            hide_below = -1;
        }
        if (l->type == TLT_FOLDER && !l->expanded) hide_below = l->depth;
        igPushID_Int((int)l->uid);
        float indent = l->depth * 14.0f * sc;
        if (indent > 0) igIndent(indent);
        if (ui_icon_button("##vis", l->visible ? ICON_EYE_OPEN : ICON_EYE_CLOSED, false, NULL)) {
            l->visible = !l->visible;
            stale(app, t, l);
            undo_push(app, N_("Mostrar camada"));
        }
        igSameLine(0, 2 * sc);
        if (l->type == TLT_FOLDER) {
            if (ui_icon_button("##exp", l->expanded ? ICON_DISCLOSURE_DOWN : ICON_DISCLOSURE_RIGHT, false, NULL)) l->expanded = !l->expanded;
            igSameLine(0, 2 * sc);
        }
        ui_icon(LAYER_ICONS[l->type < TLT_COUNT ? l->type : 0], g_theme.icon);
        igSameLine(0, 4 * sc);
        bool sel = t->active == i && !t->active_mask && t->active_effect < 0;
        float right = 150 * sc;
        ImVec2_c rp = igGetCursorScreenPos();
        float row_w = igGetContentRegionAvail().x - right, row_end = igGetCursorPosX() + igGetContentRegionAvail().x;
        if (igSelectable_Bool(l->name, sel, ImGuiSelectableFlags_AllowOverlap, V2(row_w > 40 ? row_w : 40, 0)))
            app_texpaint_select_layer(app, i, false, -1);
        layer_context_menu(app, t, i);
        // drag to reorder; drop a layer above this one (on a folder's middle: into it) or an asset onto it
        if (igBeginDragDropSource(0)) {
            igSetDragDropPayload("TEXLAYER", &i, sizeof i, 0);
            igTextUnformatted(l->name, NULL);
            igEndDragDropSource();
        }
        if (igBeginDragDropTarget()) {
            const ImGuiPayload* pl = igAcceptDragDropPayload("TEXLAYER", 0);
            if (pl && pl->Data) {
                float rh = igGetFrameHeight();
                float rel = (igGetIO_Nil()->MousePos.y - rp.y) / (rh > 1 ? rh : 1);
                move_from = *(const int*)pl->Data;
                if (l->type == TLT_FOLDER && rel > 0.3f && rel < 0.7f) {
                    move_to = i + 1;
                    move_depth = l->depth + 1;
                } else if (rel >= 0.7f) {
                    move_to = texset_layer_end(t, i);
                    move_depth = l->depth;
                } else {
                    move_to = i;
                    move_depth = l->depth;
                }
            }
            igEndDragDropTarget();
        }
        int dropped = -1;
        if (asset_browser_drop_target(app, &dropped)) { // a shelf asset dropped on this layer
            app_texpaint_select_layer(app, i, false, -1);
            app_texpaint_apply_entry(app, dropped);
        }
        if (l->has_mask) { // the mask badge: selects the mask
            igSameLine(0, 4 * sc);
            if (!l->mask_on) igPushStyleVar_Float(ImGuiStyleVar_Alpha, 0.35f);
            bool press = ui_icon_button("##mask", ICON_TP_MASK, t->active == i && t->active_mask && t->active_effect < 0, NULL);
            if (!l->mask_on) igPopStyleVar(1);
            if (press) {
                ImGuiIO* io = igGetIO_Nil();
                if (io->KeyShift) { // Substance: Shift+click toggles the mask
                    l->mask_on = !l->mask_on;
                    stale(app, t, l);
                    undo_push(app, N_("Ligar a máscara"));
                } else {
                    app_texpaint_select_layer(app, i, true, -1);
                    if (io->KeyAlt) tp->display = tp->display == TDM_MASK ? TDM_MATERIAL : TDM_MASK; // Alt+click: the mask alone
                }
            }
            ui_tooltip(TR("Máscara (clique: pintar na máscara; Shift+clique liga/desliga; Alt+clique mostra só a máscara)"), -1);
        }
        if (l->type != TLT_FOLDER || true) { // blend and opacity of the channel in view
            igSameLine(row_end - right + 22 * sc, 0);
            bool ch = false;
            blend_combo("##blend", &l->blend[fc], false, &ch);
            if (ch) {
                stale(app, t, l);
                undo_push(app, N_("Modo de mistura"));
            }
            igSameLine(0, 2 * sc);
            igSetNextItemWidth(igGetContentRegionAvail().x);
            float op = l->opacity[fc] * 100.0f;
            if (igDragFloat("##op", &op, 0.5f, 0.0f, 100.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE)) {
                texlayer_set_opacity(l, fc, op / 100.0f);
                stale(app, t, l);
            }
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Opacidade da camada"));
        }
        if (indent > 0) igUnindent(indent);
        if (t->active == i) { // the active layer's effects under it (a folder: its mask's)
            if (l->type != TLT_FOLDER) effects_rows(app, t, i, false, indent + 22 * sc);
            if (l->has_mask) effects_rows(app, t, i, true, indent + 22 * sc);
        }
        igPopID();
    }
    // the empty space below: drop an asset (applied) or a layer (to the bottom)
    ImVec2_c rest = igGetContentRegionAvail();
    igInvisibleButton("##tplrest", V2(fmaxf(rest.x, 4), fmaxf(rest.y, 24 * sc)), 0);
    if (igBeginDragDropTarget()) {
        const ImGuiPayload* pl = igAcceptDragDropPayload("TEXLAYER", 0);
        if (pl && pl->Data) {
            move_from = *(const int*)pl->Data;
            move_to = t->layer_count;
            move_depth = 0;
        }
        igEndDragDropTarget();
    }
    int dropped = -1;
    if (asset_browser_drop_target(app, &dropped)) app_texpaint_apply_entry(app, dropped);
    igEndChild();
    if (move_from >= 0 && move_to >= 0) app_texpaint_move_layer(app, move_from, move_to, move_depth);
    ui_area_end();
}

// --- Properties -----------------------------------------------------------------------------------------------------

static const char* const SOURCE_KINDS[TSRC_COUNT] = { N_("Nenhum"), N_("Valor"), N_("Imagem"), N_("Procedural") };
static const char* const PROJECTIONS[TPROJ_COUNT] = { N_("UV"), N_("Triplanar"), N_("Planar"), N_("Esférica"), N_("Cilíndrica") };

// The parameters of a texgen definition (4 floats each)
static bool gen_params(const TexGenDef* d, float params[][4]) {
    bool changed = false;
    for (int i = 0; d && i < d->param_count && i < TEX_MAX_PARAMS; i++) {
        const TexGenParam* pr = &d->params[i];
        igPushID_Int(i);
        const char* label = TR(pr->label_msgid);
        switch (pr->type) {
        case TGP_FLOAT: changed |= ui_prop_slider_float(label, &params[i][0], pr->min, pr->max, "%.3f"); break;
        case TGP_INT: {
            int v = (int)lroundf(params[i][0]);
            if (ui_prop_int(label, &v, 0.2f, (int)pr->min, (int)pr->max, "%d")) {
                params[i][0] = (float)v;
                changed = true;
            }
            break;
        }
        case TGP_BOOL: {
            bool v = params[i][0] > 0.5f;
            if (ui_prop_check(label, &v)) {
                params[i][0] = v ? 1.0f : 0.0f;
                changed = true;
            }
            break;
        }
        case TGP_COLOR: changed |= ui_prop_color(label, params[i]); break;
        case TGP_ENUM: {
            const char* items[16];
            static char buf[512];
            snprintf(buf, sizeof buf, "%s", pr->items ? pr->items : "");
            int n = 0;
            for (char* s = buf; s && *s && n < 16;) {
                char* bar = strchr(s, '|');
                if (bar) *bar = '\0';
                items[n++] = TR(s);
                s = bar ? bar + 1 : NULL;
            }
            int v = (int)lroundf(params[i][0]);
            if (n && ui_prop_combo(label, &v, items, n)) {
                params[i][0] = (float)v;
                changed = true;
            }
            break;
        }
        case TGP_VEC2:
            changed |= ui_prop_float(label, &params[i][0], 0.01f, pr->min, pr->max, "X %.3f");
            changed |= ui_prop_float("##y", &params[i][1], 0.01f, pr->min, pr->max, "Y %.3f");
            break;
        }
        igPopID();
    }
    return changed;
}

static const TexGenDef* gen_combo(const char* label, char* id, size_t cap, int kind, bool* changed) {
    const TexGenDef* cur = texpaint_gen_find(id);
    ui_prop_label(label);
    igSetNextItemWidth(-1);
    if (igBeginCombo("##gen", cur ? TR(cur->name_msgid) : TR("(nenhum)"), ImGuiComboFlags_HeightLarge)) {
        for (int g = 0; g < texgen_count(); g++) {
            const TexGenDef* d = texgen_def(g);
            if ((int)d->kind != kind) continue;
            if (igSelectable_Bool(TR(d->name_msgid), cur == d, 0, V2(0, 0))) {
                snprintf(id, cap, "%s", d->id);
                cur = d;
                *changed = true;
            }
        }
        igEndCombo();
    }
    return cur;
}

static bool source_ui(App* app, TexSource* src, int ch) {
    bool changed = false;
    const TexChannelDef* d = texchannel_def(ch);
    int kind = src->kind;
    igPushID_Int(ch);
    if (ui_prop_combo(TR(d->name_msgid), &kind, (const char* const[]){ TR(SOURCE_KINDS[0]), TR(SOURCE_KINDS[1]), TR(SOURCE_KINDS[2]),
                                                                       TR(SOURCE_KINDS[3]) }, TSRC_COUNT)) {
        src->kind = (uint8_t)kind;
        if (kind == TSRC_PROCEDURAL && !src->gen[0]) {
            for (int g = 0; g < texgen_count(); g++)
                if (texgen_def(g)->kind == TEXGEN_PROCEDURAL) {
                    snprintf(src->gen, sizeof src->gen, "%s", texgen_def(g)->id);
                    texgen_params_default(texgen_def(g), &src->params[0][0]);
                    break;
                }
        }
        changed = true;
    }
    if (src->kind == TSRC_UNIFORM || src->kind == TSRC_IMAGE || src->kind == TSRC_PROCEDURAL) {
        if (d->kind == TCK_GRAY) {
            if (ui_prop_slider_float(src->kind == TSRC_UNIFORM ? TR("Valor") : TR("Tom"), &src->value[0], 0.0f, 1.0f, "%.3f")) {
                src->value[1] = src->value[2] = src->value[0];
                changed = true;
            }
        } else {
            changed |= ui_prop_color(src->kind == TSRC_UNIFORM ? TR("Cor") : TR("Tom"), src->value);
        }
    }
    if (src->kind == TSRC_IMAGE) {
        changed |= ui_prop_text(TR("Imagem"), src->image, (int)sizeof src->image);
        igSameLine(0, 2 * ui_s());
        if (igButton("...##img", V2(0, 0))) {
            char path[1024] = "";
            if (platform_file_dialog_ext(app->window, false, TR("Imagens"), image_extensions_filter(), path, sizeof path)) {
                snprintf(src->image, sizeof src->image, "%s", path);
                changed = true;
            }
        }
    }
    if (src->kind == TSRC_PROCEDURAL) {
        bool c = false;
        const TexGenDef* g = gen_combo(TR("Procedural"), src->gen, sizeof src->gen, TEXGEN_PROCEDURAL, &c);
        if (c && g) texgen_params_default(g, &src->params[0][0]);
        changed |= c;
        changed |= gen_params(g, src->params);
        changed |= ui_prop_check(TR("Rampa entre duas cores"), &src->ramp);
        if (src->ramp) changed |= d->kind == TCK_GRAY ? ui_prop_slider_float(TR("Valor 2"), &src->value2[0], 0, 1, "%.3f")
                                                      : ui_prop_color(TR("Cor 2"), src->value2);
    }
    if (src->kind != TSRC_NONE && src->kind != TSRC_UNIFORM) changed |= ui_prop_check(TR("Inverter"), &src->invert);
    igPopID();
    return changed;
}

static bool fill_ui(App* app, TexSet* t, TexFill* f, bool mask) {
    bool changed = false;
    int proj = f->projection;
    if (ui_prop_combo(TR("Projeção"), &proj, (const char* const[]){ TR(PROJECTIONS[0]), TR(PROJECTIONS[1]), TR(PROJECTIONS[2]),
                                                                     TR(PROJECTIONS[3]), TR(PROJECTIONS[4]) }, TPROJ_COUNT)) {
        f->projection = (uint8_t)proj;
        changed = true;
    }
    changed |= ui_prop_float(TR("Escala"), &f->scale[0], 0.01f, 0.01f, 1000.0f, "U %.2f");
    changed |= ui_prop_float("##sv", &f->scale[1], 0.01f, 0.01f, 1000.0f, "V %.2f");
    changed |= ui_prop_float(TR("Deslocamento"), &f->offset[0], 0.005f, -100.0f, 100.0f, "U %.3f");
    changed |= ui_prop_float("##ov", &f->offset[1], 0.005f, -100.0f, 100.0f, "V %.3f");
    float deg = f->rotation * 57.29578f;
    if (ui_prop_float(TR("Rotação"), &deg, 0.5f, -360.0f, 360.0f, "%.1f°")) {
        f->rotation = deg / 57.29578f;
        changed = true;
    }
    if (f->projection == TPROJ_TRIPLANAR) changed |= ui_prop_slider_float(TR("Dureza da mistura"), &f->tri_hardness, 0.0f, 1.0f, "%.2f");
    changed |= ui_prop_check(TR("Texel mais próximo"), &f->closest);
    igSeparatorText(TR("Canais"));
    if (mask) {
        changed |= source_ui(app, &f->src[0], TCH_HEIGHT);
    } else {
        for (int c = 0; c < TCH_COUNT; c++)
            if (t->ch[c].on) changed |= source_ui(app, &f->src[c], c);
    }
    return changed;
}

static void effect_ui(App* app, TexSet* t, TexLayer* l, TexEffect* e, bool mask) {
    bool changed = false;
    changed |= ui_prop_text(TR("Nome"), e->name, (int)sizeof e->name);
    int blend = e->blend;
    const char* items[TBM_COUNT];
    for (int m = 0; m < TBM_COUNT; m++) items[m] = TR(texblend_name(m));
    if (ui_prop_combo(TR("Mistura"), &blend, items, mask ? TBM_NORMAL_COMBINE : TBM_COUNT)) {
        e->blend = (uint8_t)blend;
        changed = true;
    }
    edited(app, t, l, changed, N_("Efeito"));
    changed = ui_prop_slider_float(TR("Opacidade"), &e->opacity, 0.0f, 1.0f, "%.3f");
    edited(app, t, l, changed, N_("Opacidade do efeito"));
    changed = false;
    switch (e->type) {
    case TFX_FILL: changed |= fill_ui(app, t, &e->fill, mask); break;
    case TFX_GENERATOR:
    case TFX_FILTER: {
        bool c = false;
        const TexGenDef* g = gen_combo(e->type == TFX_GENERATOR ? TR("Gerador") : TR("Filtro"), e->gen, sizeof e->gen,
                                       e->type == TFX_GENERATOR ? TEXGEN_GENERATOR : TEXGEN_FILTER, &c);
        if (c && g) texgen_params_default(g, &e->params[0][0]);
        changed |= c;
        changed |= gen_params(g, e->params);
        int seed = (int)e->seed;
        if (ui_prop_int(TR("Semente"), &seed, 0.2f, 0, 100000, "%d")) {
            e->seed = (unsigned)seed;
            changed = true;
        }
        if (g && g->needs_maps && !t->maps) igTextColored((ImVec4_c){ 1.0f, 0.75f, 0.3f, 1.0f }, "%s", TR("Sem mapas assados: o gerador usa valores neutros"));
        break;
    }
    case TFX_LEVELS: {
        static const char* const names[5] = { N_("Entrada mín."), N_("Entrada máx."), N_("Gama"), N_("Saída mín."), N_("Saída máx.") };
        for (int i = 0; i < 5; i++) {
            igPushID_Int(i);
            changed |= ui_prop_slider_float(TR(names[i]), &e->levels[i], 0.0f, i == 2 ? 10.0f : 1.0f, "%.3f");
            igPopID();
        }
        break;
    }
    case TFX_COLOR_SELECT: {
        changed |= ui_prop_slider_float(TR("Tolerância"), &e->pick_tolerance, 0.0f, 1.0f, "%.3f");
        // Substance's Pick color: the next click on the mesh takes the ID color there
        TexPaintApp* tp = app->texpaint;
        bool picking = tp && tp->pick_id_effect == e->uid;
        if (accent_button(TR("Escolher cor na malha##pickid"), ICON_TP_PICKER, igGetContentRegionAvail().x * 0.5f, picking))
            app_texpaint_pick_id_begin(app, picking ? 0 : e->uid, false);
        ui_tooltip(TR("Clique depois na malha: a cor de ID sob o mouse vira a seleção"), -1);
        igSameLine(0, 4 * ui_s());
        if (ui_button(TR("Somar cor##pickidadd"), ICON_ADD, 0) && e->pick_count < TEX_MAX_PICK) app_texpaint_pick_id_begin(app, e->uid, true);
        ui_tooltip(TR("Clique depois na malha: soma a cor de ID sob o mouse às escolhidas"), -1);
        int remove = -1;
        for (int i = 0; i < e->pick_count; i++) {
            igPushID_Int(i);
            changed |= ui_prop_color(TR("Cor de ID"), e->pick[i]);
            igSameLine(0, 2 * ui_s());
            if (ui_icon_button("##rmpick", ICON_CLOSE, false, NULL)) remove = i;
            igPopID();
        }
        if (remove >= 0) {
            memmove(e->pick[remove], e->pick[remove + 1], sizeof e->pick[0] * (size_t)(e->pick_count - remove - 1));
            e->pick_count--;
            changed = true;
        }
        if (!t->maps) igTextColored((ImVec4_c){ 1.0f, 0.75f, 0.3f, 1.0f }, "%s", TR("Asse o mapa de ID para usar a seleção por cor"));
        break;
    }
    case TFX_PAINT: igTextDisabled("%s", TR("Pinte na vista com as ferramentas da barra")); break;
    case TFX_ANCHOR: igTextDisabled("%s", TR("Os geradores acima podem ler a pilha até aqui")); break;
    default: break;
    }
    edited(app, t, l, changed, N_("Efeito"));
}

static void tool_panel(App* app, TexPaintApp* tp, TexSet* t) {
    TexBrush* b = app_texpaint_brush(app);
    char title[96];
    snprintf(title, sizeof title, "%s: %s", TR("Ferramenta"), TR(TOOL_NAMES[tp->tool]));
    if (ui_panel_begin("tp_tool", title, true, NULL)) {
        if (tp->tool == TT_PICKER) {
            igTextWrapped("%s", TR(TOOL_TIPS[TT_PICKER]));
        } else {
            ui_prop_float(TR("Tamanho"), &b->size, 0.5f, 1.0f, 1000.0f, "%.0f px");
            ui_prop_slider_float(TR("Fluxo"), &b->flow, 0.0f, 1.0f, "%.3f");
            ui_prop_slider_float(TR("Opacidade do traço"), &b->opacity, 0.0f, 1.0f, "%.3f");
            ui_prop_slider_float(TR("Dureza"), &b->hardness, 0.0f, 1.0f, "%.3f");
            ui_prop_slider_float(TR("Espaçamento"), &b->spacing, 0.01f, 2.0f, "%.2f");
            float deg = b->angle * 57.29578f;
            if (ui_prop_float(TR("Ângulo"), &deg, 0.5f, -360.0f, 360.0f, "%.0f°")) b->angle = deg / 57.29578f;
            ui_prop_check(TR("Seguir o caminho"), &b->follow_path);
            ui_prop_check(TR("Pressão no tamanho"), &b->pressure_size);
            ui_prop_check(TR("Pressão no fluxo"), &b->pressure_flow);
            ui_prop_check(TR("Só o que a vista vê"), &b->occlusion);
            ui_prop_check(TR("Pintar faces de costas"), &b->backface);
            ui_prop_slider_float(TR("Esmaecer pelo ângulo"), &b->angle_fade, 0.0f, 1.0f, "%.2f");
            bool sx = b->symmetry & 1, sy = b->symmetry & 2, sz = b->symmetry & 4;
            if (ui_prop_check(TR("Simetria X"), &sx) || ui_prop_check(TR("Simetria Y"), &sy) || ui_prop_check(TR("Simetria Z"), &sz))
                b->symmetry = (sx ? 1 : 0) | (sy ? 2 : 0) | (sz ? 4 : 0);
            if (ui_panel_begin("tp_jitter", TR("Variação"), false, NULL)) {
                ui_prop_slider_float(TR("Tamanho"), &b->size_jitter, 0.0f, 1.0f, "%.2f");
                ui_prop_slider_float(TR("Fluxo"), &b->flow_jitter, 0.0f, 1.0f, "%.2f");
                ui_prop_slider_float(TR("Ângulo"), &b->angle_jitter, 0.0f, 1.0f, "%.2f");
                ui_prop_slider_float(TR("Posição"), &b->pos_jitter, 0.0f, 2.0f, "%.2f");
            }
            ui_panel_end();
            // the alpha
            ui_prop_label(TR("Alpha"));
            const char* aname = texasset_alpha_name(app_assets(app), b->alpha);
            igTextUnformatted(aname ? aname : TR("Redondo"), NULL);
            if (b->alpha[0]) {
                igSameLine(0, 4 * ui_s());
                if (igSmallButton("x##alpha")) {
                    b->alpha[0] = '\0';
                    b->alpha_img = NULL;
                }
            }
            if (tp->tool == TT_PROJECTION) {
                igSeparatorText(TR("Estêncil"));
                ui_prop_text(TR("Imagem"), b->stencil, (int)sizeof b->stencil);
                igSameLine(0, 2 * ui_s());
                if (igButton("...##stencil", V2(0, 0))) {
                    char path[1024] = "";
                    if (platform_file_dialog_ext(app->window, false, TR("Imagens"), image_extensions_filter(), path, sizeof path))
                        snprintf(b->stencil, sizeof b->stencil, "%s", path);
                }
                ui_prop_float(TR("Escala"), &b->stencil_scale, 1.0f, 8.0f, 20000.0f, "%.0f px");
                float sd = b->stencil_angle * 57.29578f;
                if (ui_prop_float(TR("Rotação"), &sd, 0.5f, -360.0f, 360.0f, "%.0f°")) b->stencil_angle = sd / 57.29578f;
                ui_prop_check(TR("Repetir"), &b->stencil_tile);
                igTextDisabled("%s", TR("S + arrastar na vista move o estêncil"));
            }
            if (tp->tool == TT_POLYFILL) {
                static const char* modes[TFM_COUNT] = { N_("Triângulo"), N_("Polígono"), N_("Ilha UV"), N_("Parte da malha"), N_("Texture set inteiro") };
                const char* items[TFM_COUNT];
                for (int i = 0; i < TFM_COUNT; i++) items[i] = TR(modes[i]);
                ui_prop_combo(TR("Preencher"), &b->fill_mode, items, TFM_COUNT);
            }
            if (tp->tool == TT_SMUDGE) ui_prop_slider_float(TR("Arrasto"), &b->smudge, 0.0f, 1.0f, "%.2f");
            if (tp->tool == TT_CLONE) igTextDisabled("%s", TR("Ctrl+clique define a fonte"));
            TexLayer* l = app_texpaint_layer(app);
            if (l && t && t->active_mask && l->has_mask) {
                igSeparatorText(TR("Máscara"));
                ui_prop_slider_float(TR("Valor pintado"), &b->mask_value, 0.0f, 1.0f, "%.2f");
            } else if (t && (tp->tool == TT_PAINT || tp->tool == TT_POLYFILL)) {
                igSeparatorText(TR("Material do pincel"));
                for (int c = 0; c < TCH_COUNT; c++) {
                    if (!t->ch[c].on || texchannel_def(c)->kind == TCK_NORMAL) continue;
                    igPushID_Int(c);
                    igCheckbox("##on", &b->ch[c].on);
                    igSameLine(0, 4 * ui_s());
                    if (texchannel_def(c)->kind == TCK_COLOR) {
                        igColorEdit3(TR(texchannel_def(c)->name_msgid), b->ch[c].value, ImGuiColorEditFlags_NoInputs);
                    } else {
                        igSetNextItemWidth(igGetContentRegionAvail().x * 0.55f);
                        if (ui_slider_float("##v", &b->ch[c].value[0], 0.0f, 1.0f, "%.3f")) b->ch[c].value[1] = b->ch[c].value[2] = b->ch[c].value[0];
                        igSameLine(0, 4 * ui_s());
                        igTextUnformatted(TR(texchannel_def(c)->name_msgid), NULL);
                    }
                    igPopID();
                }
            }
            if (ui_button(TR("Salvar pincel na biblioteca..."), ICON_FILE_SAVE, 0)) {
                tp->show_save = true;
                tp->save_kind = 3;
                snprintf(tp->save_name, sizeof tp->save_name, "%s", TR(TOOL_NAMES[tp->tool]));
            }
        }
    }
    ui_panel_end();
}

static void layer_panel(App* app, TexPaintApp* tp, TexSet* t) {
    TexLayer* l = app_texpaint_layer(app);
    if (!l) return;
    static const char* const types[TLT_COUNT] = { N_("Camada de pintura"), N_("Camada de preenchimento"), N_("Pasta"), N_("Instância") };
    if (ui_panel_begin("tp_layer", TR(types[l->type < TLT_COUNT ? l->type : 0]), true, NULL)) {
        bool changed = ui_prop_text(TR("Nome"), l->name, (int)sizeof l->name);
        edited(app, t, l, changed, N_("Renomear camada"));
        if (l->type == TLT_INSTANCE) {
            TexSet* st = NULL;
            TexLayer* src = texset_layer_uid(app_texpaint_project(app), l->instance_of, &st);
            igText(TR("Instância de: %s"), src ? src->name : TR("(perdida)"));
        }
        if (l->source[0]) igTextDisabled(TR("De: %s"), l->source);
        igSeparatorText(TR("Canais e mistura"));
        for (int c = 0; c < TCH_COUNT; c++) {
            if (!t->ch[c].on) continue;
            igPushID_Int(c);
            bool on = (l->ch_on >> c) & 1;
            if (igCheckbox("##chon", &on)) {
                l->ch_on = on ? l->ch_on | (1u << c) : l->ch_on & ~(1u << c);
                stale(app, t, l);
                undo_push(app, N_("Canal da camada"));
            }
            igSameLine(0, 4 * ui_s());
            igTextUnformatted(TR(texchannel_def(c)->name_msgid), NULL);
            igSameLine(igGetContentRegionAvail().x * 0.42f, 0);
            bool ch = false;
            blend_combo("##bl", &l->blend[c], false, &ch);
            if (ch) {
                stale(app, t, l);
                undo_push(app, N_("Modo de mistura"));
            }
            igSameLine(0, 2 * ui_s());
            igSetNextItemWidth(igGetContentRegionAvail().x);
            float op = l->opacity[c];
            if (ui_slider_float("##op", &op, 0.0f, 1.0f, "%.2f")) {
                texlayer_set_opacity(l, c, op);
                stale(app, t, l);
            }
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Opacidade da camada"));
            igPopID();
        }
        if (l->has_mask) {
            bool mon = l->mask_on;
            if (ui_prop_check(TR("Máscara ligada"), &mon)) {
                l->mask_on = mon;
                stale(app, t, l);
                undo_push(app, N_("Máscara ligada"));
            }
        }
    }
    ui_panel_end();
    // the selected effect, or the fill layer's own fill
    TexEffect* e = NULL;
    bool mask = t->active_mask;
    if (t->active_effect >= 0) {
        int n = mask ? l->mask_count : l->content_count;
        if (t->active_effect < n) e = mask ? &l->mask[t->active_effect] : &l->content[t->active_effect];
    } else if (!mask && l->type == TLT_FILL) {
        for (int k = 0; k < l->content_count && !e; k++)
            if (l->content[k].type == TFX_FILL) e = &l->content[k];
    }
    if (e) {
        char title[96];
        snprintf(title, sizeof title, "%s%s", mask ? TR("Máscara: ") : "", e->name[0] ? e->name : TR(texeffect_name(e->type)));
        igPushID_Ptr(e);
        if (ui_panel_begin("tp_effect", title, true, NULL)) effect_ui(app, t, l, e, mask);
        ui_panel_end();
        igPopID();
    }
    (void)tp;
}

static void set_panel(App* app, TexPaintApp* tp, TexProject* p, TexSet* t) {
    char title[96];
    snprintf(title, sizeof title, "%s: %s", TR("Texture set"), t->name);
    if (ui_panel_begin("tp_set", title, false, NULL)) {
        static const int res[7] = { 128, 256, 512, 1024, 2048, 4096, 8192 };
        static const char* const rl[7] = { "128", "256", "512", "1024", "2048", "4096", "8192" };
        int cur = 4;
        for (int i = 0; i < 7; i++)
            if (res[i] == t->width) cur = i;
        if (ui_prop_combo(TR("Resolução"), &cur, rl, 7)) app_texpaint_set_resolution(app, res[cur]);
        bool c = ui_prop_slider_float(TR("Força da altura"), &t->height_strength, 0.0f, 10.0f, "%.2f");
        edited(app, t, NULL, c, N_("Força da altura"));
        if (t->udim) igText(TR("UDIM: %d tile(s)"), t->tile_count);
        // The Scattering channel paints the Subsurface Weight; the rest of the subsurface is the material's (Substance's
        // shader parameters): the Principled BSDF the set binds, edited here
        Node* pb = t->ch[TCH_SCATTERING].on ? texpaint_set_principled(&app->scene, p, t) : NULL;
        if (pb) {
            igSeparatorText(TR("Subsuperfície"));
            static const char* const methods[3] = { "Random Walk", "Random Walk (Skin)", "Christensen-Burley" };
            bool m = ui_prop_combo(TR("Método"), &pb->prop[1], methods, 3);
            if (m) undo_push(app, N_("Método da subsuperfície"));
            bool r = ui_prop_vec3(TR("Raio"), pb->in[8], 0.01f, "%.3f", 0);
            bool sc = ui_prop_float(TR("Escala"), &pb->in[9][0], 0.001f, 0.0f, 100.0f, "%.3f");
            bool ior = pb->prop[1] == SSS_RANDOM_WALK_SKIN && ui_prop_float(TR("IOR"), &pb->in[10][0], 0.01f, 1.01f, 3.8f, "%.3f");
            bool an = ui_prop_slider_float(TR("Anisotropia"), &pb->in[11][0], 0.0f, 1.0f, "%.3f");
            if (ui_prop_edited() || ((r || sc || ior || an) && !igIsItemActive())) undo_push(app, N_("Subsuperfície do material"));
        }
        igSeparatorText(TR("Canais"));
        const char* fmts[TCF_COUNT];
        for (int f = 0; f < TCF_COUNT; f++) fmts[f] = texformat_name(f);
        for (int ch = 0; ch < TCH_COUNT; ch++) {
            igPushID_Int(ch);
            bool on = t->ch[ch].on;
            if (igCheckbox("##on", &on)) {
                if (on) texset_channel_add(t, ch, texchannel_def(ch)->format);
                else texset_channel_remove(t, ch);
                texpaint_bind_all(&app->scene, p);
                app_texpaint_changed(app, on ? N_("Adicionar canal") : N_("Remover canal"));
            }
            igSameLine(0, 4 * ui_s());
            const char* name = ch >= TCH_USER0 && t->ch[ch].label[0] ? t->ch[ch].label : TR(texchannel_def(ch)->name_msgid);
            igTextUnformatted(name, NULL);
            if (t->ch[ch].on) {
                igSameLine(igGetContentRegionAvail().x * 0.55f, 0);
                igSetNextItemWidth(igGetContentRegionAvail().x);
                int f = t->ch[ch].format;
                if (igCombo_Str_arr("##fmt", &f, fmts, TCF_COUNT, -1) && f != t->ch[ch].format) {
                    texset_channel_format(t, ch, f);
                    app_texpaint_changed(app, N_("Formato do canal"));
                }
            }
            igPopID();
        }
        if (ui_button(TR("Novo projeto..."), ICON_TP_TEXSET, 0)) tp->show_new = true;
    }
    ui_panel_end();
}

// Bake Mesh Maps (Substance's texture set settings): what the set has, the button, open by default.
static void maps_panel(App* app, TexPaintApp* tp, TexSet* t) {
    unsigned m = baked_mask(t);
    char title[96];
    snprintf(title, sizeof title, "%s%s", TR("Mapas da malha"), m ? "" : "  (!)");
    if (ui_panel_begin("tp_maps", title, true, NULL)) {
        float sc = ui_s();
        char line[256];
        baked_summary(app, t, line, sizeof line);
        if (!m) {
            ui_icon(ICON_WARNING, BAKE_WARN);
            igSameLine(0, 6 * sc);
            igPushTextWrapPos(0.0f);
            igTextUnformatted(line, NULL);
            igPopTextWrapPos();
        } else {
            igTextUnformatted(line, NULL);
            if (t->maps->tile_count > 1) igTextDisabled(TR("%d tiles UDIM"), t->maps->tile_count);
            if (tp->bake_seconds > 0) igTextDisabled(TR("Último bake: %.1f s"), tp->bake_seconds);
        }
        // the ten maps in two columns: a check for the baked ones
        if (igBeginTable("##tpmaps", 2, 0, V2(0, 0), 0)) {
            for (int k = 0; k < MESHMAP_COUNT; k++) {
                igTableNextColumn();
                bool on = (m >> k) & 1u;
                ui_icon(on ? ICON_CHECKBOX_ON : ICON_CHECKBOX_OFF, on ? g_theme.icon : theme_with_alpha(g_theme.text_dim, 0.7f));
                igSameLine(0, 4 * sc);
                if (on) igTextUnformatted(TR(MAP_NAMES[k]), NULL);
                else igTextDisabled("%s", TR(MAP_NAMES[k]));
                ui_tooltip(TR(MAP_TIPS[k]), -1);
            }
            igEndTable();
        }
        float w = igGetContentRegionAvail().x;
        if (accent_button(m ? TR("Assar de novo...##tpmaps") : TR("Assar os mapas da malha...##tpmaps"), ICON_TP_BAKE, w, !m))
            tp->show_bake = true;
    }
    ui_panel_end();
}

void ui_texpaint_props_draw(App* app, float x, float y, float w, float h) {
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoTitleBar;
    if (!ui_area_begin(TR("Propriedades da textura"), "texpaint_props", x, y, w, h, wf)) {
        ui_area_end();
        return;
    }
    ui_area_header(app, TR("Propriedades"));
    TexPaintApp* tp = app_texpaint(app);
    TexProject* p = app_texpaint_project(app);
    TexSet* t = app_texpaint_set(app);
    if (!tp || !p || !t) {
        igTextDisabled("%s", TR("Entre no Modo Pintura de textura com uma malha"));
        ui_area_end();
        return;
    }
    bool missing = !baked_mask(t);
    if (missing) maps_panel(app, tp, t); // without maps it comes first: the step that is missing
    tool_panel(app, tp, t);
    layer_panel(app, tp, t);
    set_panel(app, tp, p, t);
    if (!missing) maps_panel(app, tp, t);
    if (ui_button(TR("Exportar texturas..."), ICON_TP_EXPORT, 0)) tp->show_export = true;
    ui_area_end();
}

void ui_texpaint_sidebar_body(App* app) {
    TexPaintApp* tp = app_texpaint(app);
    TexSet* t = app_texpaint_set(app);
    if (!tp || !t) {
        igTextDisabled("%s", TR("Entre no Modo Pintura de textura com uma malha"));
        return;
    }
    tool_panel(app, tp, t);
    layer_panel(app, tp, t);
}

// --- Shelf ----------------------------------------------------------------------------------------------------------

// A double click / Enter in the shelf: the texturing's own types and textures go onto the active texture set or brush
static bool shelf_activate(App* app, int entry, void* user) {
    (void)user;
    AssetDB* db = app_assets(app);
    if (entry < 0 || entry >= db->entry_count || texasset_lib_type(db->entries[entry].type) < 0) return false;
    app_texpaint_apply_entry(app, entry);
    return true;
}

// The Shelf: the asset database's browser in Substance Painter's style, with the texturing's categories and types
void ui_texpaint_shelf_draw(App* app, float x, float y, float w, float h) {
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoTitleBar |
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    float sc = ui_s();
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(4 * sc, 3 * sc));
    if (!ui_area_begin(TR("Prateleira"), "texpaint_shelf", x, y, w, h, wf)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    igTextUnformatted(TR("Prateleira"), NULL);
    igSameLine(0, 10 * sc);
    if (ui_button(TR("Importar alpha..."), ICON_TP_ALPHA, 0)) {
        char path[1024] = "";
        if (platform_file_dialog_ext(app->window, false, TR("Imagens"), "png", path, sizeof path)) {
            AssetDB* db = app_assets(app);
            const char* catalog = "";
            int lib = app_assets_target(app, &catalog);
            if (lib < 0 || !asset_library_writable(db, lib)) lib = asset_db_find_library(db, ASSET_LIB_USER), catalog = "";
            char err[256] = "";
            int e = lib >= 0 ? texasset_import_alpha(db, lib, path, catalog, err, sizeof err) : -1;
            if (e >= 0) app_assets_thumb_request(app, db->entries[e].id);
            app_set_status(app, e >= 0 ? TR("Imagem importada para a biblioteca") : TR("Não foi possível importar: %s"), err);
        }
    }
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Importar material..."), ICON_TP_LAYER_FILL, 0)) {
        char (*paths)[1024] = calloc(TEXPBR_MAX_FILES, sizeof *paths);
        int n = paths ? platform_file_dialog_multi(app->window, TR("Texturas PBR ou .zip"), "png;jpg;jpeg;tga;exr;tif;tiff;zip;sbsar;spsm",
                                                   paths, TEXPBR_MAX_FILES)
                      : 0;
        if (n > 0) {
            const char* list[TEXPBR_MAX_FILES];
            for (int i = 0; i < n; i++) list[i] = paths[i];
            app_texpaint_import_pbr(app, list, n);
        }
        free(paths);
    }
    ui_tooltip(TR("Um material PBR baixado (ambientCG, Poly Haven, Quixel, texturas exportadas do Substance): as imagens dos "
                  "canais (BaseColor, Roughness, Normal, Height, ORM...) ou o .zip. Vai para a biblioteca e para o texture set"), -1);
    static const char* const cats[] = { "materials", "smart-materials", "smart-masks", "brushes", "alphas",
                                        "textures",  "generators",      "procedurals", "filters" };
    AssetBrowserOpts o;
    memset(&o, 0, sizeof o);
    o.style = ASSET_STYLE_SHELF;
    o.categories = cats;
    o.category_count = (int)(sizeof cats / sizeof cats[0]);
    o.type_mask = texasset_type_mask();
    o.on_activate = shelf_activate;
    o.hide_header = true;
    ImVec2_c avail = igGetContentRegionAvail();
    if (avail.x > 10 && avail.y > 10) asset_browser_draw_ex(app, "texturing_shelf", avail.x, avail.y, &o);
    ui_area_end();
    igPopStyleVar(1);
}

// --- Dialogs --------------------------------------------------------------------------------------------------------

static void defer_export(App* app, void* user) {
    (void)user;
    app_texpaint_export(app);
}

static void defer_bake(App* app, void* user) {
    (void)user;
    app_texpaint_bake(app);
}

static bool dialog_begin(const char* title, bool* open, float width) {
    if (!*open) return false;
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(V2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.4f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    igSetNextWindowSize(V2(width * ui_s(), 0), ImGuiCond_Always);
    igBegin(title, open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
    return true; // igEnd follows (the window can't collapse)
}

void ui_texpaint_dialogs(App* app) {
    TexPaintApp* tp = app->texpaint;
    if (!tp) return;
    if (app->mode != MODE_TEXTURE_PAINT) tp->show_export = tp->show_new = tp->show_bake = tp->show_save = tp->show_transfer = false;
    float sc = ui_s();
    if (dialog_begin(TR_ID("Transferir para outro mapa UV"), &tp->show_transfer, 420)) { // I34
        Object* o = app_mode_object(app);
        const Mesh* m = o && o->type == OBJ_MESH ? &app->scene.meshes[o->mesh] : NULL;
        char names[16][64];
        int n = m ? textransfer_uv_maps(m, names, 16) : 0;
        igTextWrapped("%s", TR("Toda a pintura do projeto (camadas e máscaras pintadas) passa do mapa UV atual para o outro, que vira o mapa UV da malha; o atual fica no lugar dele."));
        if (n < 2) igTextColored(V4(1.0f, 0.6f, 0.2f, 1.0f), "%s", TR("A malha não tem outro mapa UV (um atributo de canto de 2 componentes)."));
        else {
            if (tp->transfer_uv < 1 || tp->transfer_uv >= n) tp->transfer_uv = 1;
            const char* items[16];
            for (int i = 1; i < n; i++) items[i - 1] = names[i];
            int cur = tp->transfer_uv - 1;
            if (ui_prop_combo(TR("Mapa UV de destino"), &cur, items, n - 1)) tp->transfer_uv = cur + 1;
            if (ui_button(TR("Transferir"), ICON_TP_TEXSET, 0) && app_texpaint_transfer_uv(app, names[tp->transfer_uv])) tp->show_transfer = false;
        }
        igEnd();
    }
    if (dialog_begin(TR_ID("Exportar texturas"), &tp->show_export, 460)) {
        int np = texexport_preset_count();
        const char* names[32];
        for (int i = 0; i < np && i < 32; i++) names[i] = TR(texexport_preset(i)->name);
        ui_prop_combo(TR("Predefinição"), &tp->export_preset, names, np < 32 ? np : 32);
        const TexExportPreset* pr = texexport_preset(tp->export_preset);
        if (pr) {
            for (int m = 0; m < pr->count; m++) igBulletText("%s", pr->maps[m].pattern);
        }
        if (!tp->export_dir[0]) {
            const char* tl = app->filepath[0] ? app->filepath : "";
            char dir[1024];
            io_dirname(tl, dir, sizeof dir);
            if (dir[0]) snprintf(tp->export_dir, sizeof tp->export_dir, "%s/textures", dir);
        }
        ui_prop_text(TR("Pasta"), tp->export_dir, (int)sizeof tp->export_dir);
        igSameLine(0, 2 * sc);
        if (igButton("...##exdir", V2(0, 0))) {
            char path[1024] = "";
            if (platform_file_dialog_ext(app->window, true, TR("Pasta (nome de qualquer arquivo)"), "png", path, sizeof path))
                io_dirname(path, tp->export_dir, sizeof tp->export_dir);
        }
        static const int pads[4] = { 0, 8, 16, -1 };
        static const char* const pl[4] = { N_("Nenhuma"), N_("8 texels"), N_("16 texels"), N_("Infinita") };
        int pi = 2;
        for (int i = 0; i < 4; i++)
            if (pads[i] == tp->export_opt.padding) pi = i;
        const char* pitems[4] = { TR(pl[0]), TR(pl[1]), TR(pl[2]), TR(pl[3]) };
        if (ui_prop_combo(TR("Dilatação"), &pi, pitems, 4)) tp->export_opt.padding = pads[pi];
        static const int ress[6] = { 0, 512, 1024, 2048, 4096, 8192 };
        static const char* const rl[6] = { N_("Do texture set"), "512", "1024", "2048", "4096", "8192" };
        int ri = 0;
        for (int i = 0; i < 6; i++)
            if (ress[i] == tp->export_opt.resolution) ri = i;
        const char* ritems[6] = { TR(rl[0]), rl[1], rl[2], rl[3], rl[4], rl[5] };
        if (ui_prop_combo(TR("Resolução"), &ri, ritems, 6)) tp->export_opt.resolution = ress[ri];
        if (ui_button(TR("Exportar"), ICON_TP_EXPORT, 0)) app_defer(app, defer_export, NULL);
        if (tp->report[0]) igTextWrapped("%s", tp->report);
        igEnd();
    }
    if (dialog_begin(TR_ID("Novo projeto de texturização"), &tp->show_new, 420)) {
        int nt = textemplate_count();
        const char* names[32];
        for (int i = 0; i < nt && i < 32; i++) names[i] = TR(textemplate_get(i)->name_msgid);
        ui_prop_combo(TR("Modelo do projeto"), &tp->new_template, names, nt < 32 ? nt : 32);
        static const int res[7] = { 128, 256, 512, 1024, 2048, 4096, 8192 };
        static const char* const rl[7] = { "128", "256", "512", "1024", "2048", "4096", "8192" };
        int cur = 4;
        for (int i = 0; i < 7; i++)
            if (res[i] == tp->new_res) cur = i;
        if (ui_prop_combo(TR("Resolução"), &cur, rl, 7)) tp->new_res = res[cur];
        ui_prop_check(TR("Tiles UDIM"), &tp->new_udim);
        igTextWrapped("%s", TR("O projeto atual do objeto é substituído (desfazer o traz de volta)."));
        if (ui_button(TR("Criar"), ICON_ADD, 0)) {
            app_texpaint_new_project(app, tp->new_template, tp->new_res, tp->new_udim);
            tp->show_new = false;
        }
        igEnd();
    }
    if (dialog_begin(TR_ID("Assar os mapas da malha"), &tp->show_bake, 460)) {
        Scene* s = &app->scene;
        TexProject* p = app_texpaint_project(app);
        TexSet* at = app_texpaint_set(app);
        unsigned have = baked_mask(at);
        igTextDisabled("%s", TR("Os mapas que os geradores, as máscaras e os materiais inteligentes leem"));
        if (igButton(TR("Todos##bakeall"), V2(0, 0))) tp->bake_mask = (1 << MESHMAP_COUNT) - 1;
        igSameLine(0, 4 * sc);
        if (igButton(TR("Nenhum##bakenone"), V2(0, 0))) tp->bake_mask = 0;
        if (igBeginTable("##bakemaps", 2, 0, V2(0, 0), 0)) {
            for (int m = 0; m < MESHMAP_COUNT; m++) {
                igTableNextColumn();
                igPushID_Int(m);
                bool on = (tp->bake_mask >> m) & 1;
                if (igCheckbox(TR(MAP_NAMES[m]), &on)) tp->bake_mask = on ? tp->bake_mask | (1 << m) : tp->bake_mask & ~(1 << m);
                ui_tooltip(TR(MAP_TIPS[m]), -1);
                if ((have >> m) & 1) {
                    igSameLine(0, 4 * sc);
                    ui_icon(ICON_CHECK, theme_with_alpha(g_theme.text_dim, 0.8f));
                    ui_tooltip(TR("Já assado neste texture set"), -1);
                }
                igPopID();
            }
            igEndTable();
        }
        igSeparator();
        static const int res[6] = { 0, 256, 512, 1024, 2048, 4096 };
        const char* rl[6] = { TR("Do texture set"), "256", "512", "1024", "2048", "4096" };
        int cur = 0;
        for (int i = 0; i < 6; i++)
            if (res[i] == tp->bake_res) cur = i;
        if (ui_prop_combo(TR("Resolução"), &cur, rl, 6)) tp->bake_res = res[cur];
        static const int aas[3] = { 1, 2, 4 };
        const char* al[3] = { TR("Nenhum"), "2x2", "4x4" };
        int ai = tp->bake_aa >= 4 ? 2 : tp->bake_aa >= 2 ? 1 : 0;
        if (ui_prop_combo(TR("Antialiasing"), &ai, al, 3)) tp->bake_aa = aas[ai];
        ui_prop_int(TR("Raios de AO"), &tp->bake_ao_rays, 1.0f, 8, 512, "%d");
        ui_prop_label(TR("High poly"));
        igSetNextItemWidth(-1);
        const char* hn = tp->bake_high >= 0 && tp->bake_high < s->object_count ? s->objects[tp->bake_high].name : TR("(a própria malha)");
        if (igBeginCombo("##high", hn, 0)) {
            if (igSelectable_Bool(TR("(a própria malha)"), tp->bake_high < 0, 0, V2(0, 0))) tp->bake_high = -1;
            for (int i = 0; i < s->object_count; i++) {
                if (s->objects[i].type != OBJ_MESH || i == app->edit_object) continue;
                igPushID_Int(i);
                if (igSelectable_Bool(s->objects[i].name, tp->bake_high == i, 0, V2(0, 0))) tp->bake_high = i;
                igPopID();
            }
            igEndCombo();
        }
        if (tp->bake_high >= 0) { // the cage: how far the rays look out of and into the low poly (Substance's Max Frontal / Rear)
            ui_prop_slider_float(TR("Distância frontal"), &tp->bake_frontal, 0.0005f, 0.2f, "%.4f");
            ui_prop_slider_float(TR("Distância traseira"), &tp->bake_rear, 0.0005f, 0.2f, "%.4f");
            // I34: the paintable cage, a vertex group of the low poly
            ui_prop_text(TR("Gaiola pintada (grupo)"), tp->bake_cage_group, (int)sizeof tp->bake_cage_group);
            ui_tooltip(TR("Um grupo de vértices da malha: onde ele tem peso os raios vão mais longe (peso 1: o alcance abaixo)"), -1);
            ui_prop_slider_float(TR("Alcance da gaiola"), &tp->bake_cage_reach, 1.0f, 16.0f, "%.1fx");
            if (ui_button(TR("Pintar a gaiola"), ICON_TP_BAKE, 0)) {
                tp->show_bake = false;
                app_texpaint_paint_cage(app);
            }
            ui_tooltip(TR("Cria o grupo se faltar e abre o Weight Paint nele"), -1);
        }
        {
            static const char* const ids[5] = { N_("Automático"), N_("Cor do material"), N_("Objeto"), N_("Face set"), N_("Parte solta") };
            const char* items[5] = { TR(ids[0]), TR(ids[1]), TR(ids[2]), TR(ids[3]), TR(ids[4]) };
            int is = tp->bake_id_source + 1;
            if (ui_prop_combo(TR("Cores do ID"), &is, items, 5)) tp->bake_id_source = is - 1;
            ui_tooltip(TR("De onde vêm as cores do mapa de ID (Automático: as cores dos materiais do high poly, ou as partes "
                          "soltas da própria malha)"), -1);
        }
        ui_prop_check(TR("Assar sozinho quando faltar"), &tp->auto_bake);
        ui_prop_check(TR("Assar de novo quando a malha mudar"), &tp->auto_rebake); // I34: Auto Rebake
        ui_tooltip(TR("Os mapas assados são refeitos um instante depois que o low poly, o high poly, os UVs ou a gaiola mudam"), -1);
        ui_tooltip(TR("Materiais inteligentes, máscaras inteligentes e geradores assam os mapas que faltam no texture set"), -1);
        if (p && p->set_count > 1) ui_prop_check(TR("Só o texture set ativo"), &tp->bake_active_only);
        int sets = p ? (tp->bake_active_only ? 1 : p->set_count) : 0;
        char line[160];
        snprintf(line, sizeof line, TR("%d mapa(s) em %d texture set(s), %d px · Esc cancela"), bit_count((unsigned)tp->bake_mask), sets,
                 tp->bake_res > 0 ? tp->bake_res : at && at->width < 4096 ? at->width : 4096);
        igTextDisabled("%s", line);
        bool can = tp->bake_mask != 0 && sets > 0;
        if (!can) igBeginDisabled(true);
        if (accent_button(TR("Assar##bakego"), ICON_TP_BAKE, igGetContentRegionAvail().x, !have)) {
            tp->show_bake = false;
            app_defer(app, defer_bake, NULL);
        }
        if (!can) igEndDisabled();
        igEnd();
    }
    if (dialog_begin(TR_ID("Salvar na biblioteca"), &tp->show_save, 380)) {
        static const char* const kinds[4] = { N_("Material inteligente"), N_("Máscara inteligente"), N_("Material"), N_("Pincel") };
        igText("%s", TR(kinds[tp->save_kind & 3]));
        ui_prop_text(TR("Nome"), tp->save_name, (int)sizeof tp->save_name);
        igTextDisabled("%s", TR("Na biblioteca de destino do Navegador de assets (ou na do usuário)"));
        if (ui_button(TR("Salvar"), ICON_FILE_SAVE, 0) && tp->save_name[0]) {
            app_texpaint_save_asset(app, tp->save_kind, tp->save_name);
            tp->show_save = false;
        }
        igEnd();
    }
}
