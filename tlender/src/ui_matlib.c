// The material library (the materials wave of 2026-11-14; Substance's and Quixel's material browsers, Blender's Asset
// Browser for materials): a window with every ready-made material (material_presets.h) as a rendered sphere, grouped by
// kind on the left and found by a search (name, explanation, group and extra words, accents ignored). A click puts the
// material on the active slot (a new material, the window stays open to try others) or, opened from the Layers panel,
// adds it as a layer of the active material. The spheres are the node previews' (node_preview.h, on the CPU in the
// background), copied into images of their own once made, so they are rendered once per session.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <math.h>

#include "imagelib.h"
#include "material_layers.h"
#include "material_presets.h"
#include "node_preview.h"
#include "ui.h"
#include "ui_matlib.h"
#include "viewtex.h"

#define THUMB 112 // pixels of a sphere (the preview's size)

static struct {
    bool open, focus;
    int mode;     // MATLIB_*
    int category; // -1: all
    char query[96];
    int shown;    // cells drawn in the last frame (tests)
    int last_pick;
} s_lib = { false, false, MATLIB_APPLY, -1, "", 0, -1 };

static TlImage s_thumb[MATPRESET_COUNT];
static float s_cell_x[MATPRESET_COUNT], s_cell_y[MATPRESET_COUNT];
static int s_cell_frame[MATPRESET_COUNT];
static bool s_done[MATPRESET_COUNT];
static NodeTree* s_scratch; // one preset built at a time (a NodeTree is large)

bool ui_matlib_is_open(void) { return s_lib.open; }
int ui_matlib_shown(void) { return s_lib.shown; }
int ui_matlib_last_pick(void) { return s_lib.last_pick; }
static bool s_query_set; // the text came from outside: the field lets go of it (an active field keeps its own copy)
void ui_matlib_set_query(const char* q) {
    snprintf(s_lib.query, sizeof s_lib.query, "%s", q ? q : "");
    s_query_set = true;
    s_lib.focus = false;
}

bool ui_matlib_cell_center(int p, float* x, float* y) {
    if (p < 0 || p >= MATPRESET_COUNT || s_cell_frame[p] < igGetFrameCount() - 2) return false;
    *x = s_cell_x[p];
    *y = s_cell_y[p];
    return true;
}

bool ui_matlib_thumb_ready(int p) { return p >= 0 && p < MATPRESET_COUNT && s_done[p]; }

int ui_matlib_thumbs_done(void) {
    int n = 0;
    for (int i = 0; i < MATPRESET_COUNT; i++) n += s_done[i];
    return n;
}

void ui_matlib_open(App* app, int mode) {
    (void)app;
    s_lib.open = true;
    s_lib.focus = true;
    s_lib.mode = mode;
}

void ui_matlib_close(void) { s_lib.open = false; }

bool ui_matlib_matches(int p, const char* query) {
    if (!query || !query[0]) return true;
    char text[1024];
    snprintf(text, sizeof text, "%s %s %s %s", TR(material_preset_name(p)), TR(material_preset_tip(p)),
             TR(material_preset_category_name(material_preset_category(p))), material_preset_tags(p)[0] ? TR(material_preset_tags(p)) : "");
    return ui_search_match(text, query);
}

// The surface shader of the scratch tree (the volume's for a volume-only preset), -1
static int shown_node(const NodeTree* t) {
    int o = nodetree_output_node(t);
    if (o < 0) return -1;
    int l = nodetree_input_link(t, o, 0);
    if (l < 0) l = nodetree_input_link(t, o, 1);
    return l >= 0 ? t->links[l].from : -1;
}

// Asks for the sphere of preset p (at most a few builds a frame); true once it is ready
static bool thumb_tick(int p, int* builds) {
    if (s_done[p]) return true;
    if (*builds <= 0) return false;
    (*builds)--;
    if (!s_scratch) s_scratch = malloc(sizeof *s_scratch);
    if (!s_scratch) return false;
    material_preset_build(s_scratch, p);
    int n = shown_node(s_scratch);
    if (n < 0) return false;
    bool done = false;
    const TlImage* img = node_preview_get(s_scratch, 900000 + p, n, NODE_PREVIEW_SPHERE, THUMB, &done);
    if (!done || !img || !img->texels) return false;
    size_t bytes = sizeof(uint32_t) * (size_t)img->width * (size_t)img->height;
    uint32_t* tx = malloc(bytes);
    if (!tx) return false;
    memcpy(tx, img->texels, bytes);
    TlImage* t = &s_thumb[p];
    free(t->texels);
    t->texels = tx;
    t->width = img->width;
    t->height = img->height;
    t->has_alpha = true;
    t->revision++;
    snprintf(t->path, sizeof t->path, "matlib:%d", p);
    s_done[p] = true;
    return true;
}

static void pick(App* app, int p) {
    s_lib.last_pick = p;
    if (s_lib.mode == MATLIB_LAYER) {
        Scene* s = &app->scene;
        Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
        int mat = o ? object_active_material(s, o) : -1;
        if (mat < 0) {
            app_set_status(app, "%s", TR("O objeto não tem material: clique em Novo."));
            return;
        }
        if (!s_scratch) s_scratch = malloc(sizeof *s_scratch);
        if (!s_scratch) return;
        material_preset_build(s_scratch, p);
        NodeTree* t = s->materials[mat].tree;
        int layer = matlayer_add_tree(t, s_scratch);
        if (layer < 0) {
            app_set_status(app, "%s", TR("Não coube: a árvore do material está cheia"));
            return;
        }
        MatLayer ls[MATLAYER_MAX];
        if (layer >= 1 && matlayer_list(t, ls, MATLAYER_MAX) > layer)
            snprintf(t->nodes[ls[layer].mix].label, sizeof t->nodes[0].label, "%s", TR(material_preset_name(p)));
        imagelib_sync(s);
        undo_push(app, N_("Adicionar camada"));
        app_set_status(app, TR("Camada: %s"), TR(material_preset_name(p)));
        s_lib.open = false;
        return;
    }
    app_material_preset(app, p);
}

void ui_matlib_draw(App* app) {
    if (!s_lib.open) {
        s_lib.shown = 0;
        return;
    }
    float sc = app->ui_scale;
    igSetNextWindowSize(V2(780 * sc, 560 * sc), ImGuiCond_FirstUseEver);
    if (s_lib.focus) igSetNextWindowFocus();
    char title[128];
    snprintf(title, sizeof title, "%s###matlib", s_lib.mode == MATLIB_LAYER ? TR("Adicionar camada da biblioteca") : TR("Biblioteca de materiais"));
    if (!igBegin(title, &s_lib.open, ImGuiWindowFlags_NoCollapse)) {
        igEnd();
        return;
    }
    // the groups
    igBeginChild_Str("##matlib_cats", V2(170 * sc, 0), ImGuiChildFlags_Borders, 0);
    if (igSelectable_Bool(TR("Todos"), s_lib.category < 0, 0, V2(0, 0))) s_lib.category = -1;
    for (int pos = 0; pos < MATPRESET_CATEGORIES; pos++) {
        int c = material_preset_category_at(pos);
        if (igSelectable_Bool(TR(material_preset_category_name(c)), s_lib.category == c, 0, V2(0, 0))) s_lib.category = c;
    }
    igEndChild();
    igSameLine(0, 6 * sc);
    igBeginGroup();
    igSetNextItemWidth(-1);
    if (s_query_set && igGetActiveID() == igGetID_Str("##matlib_q")) igClearActiveID();
    s_query_set = false;
    if (s_lib.focus) igSetKeyboardFocusHere(0);
    s_lib.focus = false;
    igInputTextWithHint("##matlib_q", TR("Buscar (metal, vidro, pele, toon...)"), s_lib.query, sizeof s_lib.query, 0, NULL, NULL);
    igTextDisabled("%s", s_lib.mode == MATLIB_LAYER ? TR("Clique para pôr o material como uma camada por cima do material ativo.")
                                                    : TR("Clique para pôr o material no slot ativo (um material novo)."));
    igBeginChild_Str("##matlib_grid", V2(0, 0), ImGuiChildFlags_None, 0);
    float cell = (THUMB + 18) * sc, avail = igGetContentRegionAvail().x;
    int cols = (int)(avail / cell);
    if (cols < 1) cols = 1;
    int col = 0, builds = 3, shown = 0;
    ImDrawList* dl = igGetWindowDrawList();
    bool any_group = false;
    for (int pos = 0; pos < MATPRESET_CATEGORIES; pos++) {
        int c = material_preset_category_at(pos);
        if (s_lib.category >= 0 && c != s_lib.category) continue;
        bool header = false;
        for (int p = 0; p < MATPRESET_COUNT; p++) {
            if (material_preset_category(p) != c || !ui_matlib_matches(p, s_lib.query)) continue;
            if (!header) { // the group's name over its cells (only with matches)
                if (col) igNewLine();
                col = 0;
                igSeparatorText(TR(material_preset_category_name(c)));
                header = any_group = true;
            }
            if (col) igSameLine(0, 6 * sc);
            igPushID_Int(p);
            ImVec2_c a = igGetCursorScreenPos();
            float th = THUMB * sc, name_h = igGetTextLineHeightWithSpacing() * 2.0f;
            bool clicked = igInvisibleButton("##cell", V2(cell - 6 * sc, th + name_h), 0);
            bool hovered = igIsItemHovered(0);
            bool visible = igIsItemVisible();
            ImVec2_c b = V2(a.x + cell - 6 * sc, a.y + th + name_h);
            s_cell_x[p] = 0.5f * (a.x + b.x);
            s_cell_y[p] = 0.5f * (a.y + b.y);
            s_cell_frame[p] = igGetFrameCount();
            ImDrawList_AddRectFilled(dl, a, b, hovered ? COL32(70, 90, 120, 255) : COL32(40, 40, 44, 255), 6 * sc, 0);
            if (visible && thumb_tick(p, &builds)) {
                VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &s_thumb[p], NULL, NULL);
                if (set) {
                    ImTextureRef_c ref;
                    ref._TexData = NULL;
                    ref._TexID = (ImTextureID)(uintptr_t)set;
                    float ox = a.x + (cell - 6 * sc - th) * 0.5f;
                    ImDrawList_AddImage(dl, ref, V2(ox, a.y + 2 * sc), V2(ox + th, a.y + 2 * sc + th), V2(0, 1), V2(1, 0),
                                        COL32(255, 255, 255, 255)); // row 0 at the bottom
                }
            } else if (visible) { // being rendered
                const char* dots = TR("...");
                ImVec2_c ts = igCalcTextSize(dots, NULL, false, -1);
                ImDrawList_AddText_Vec2(dl, V2(a.x + (cell - 6 * sc - ts.x) * 0.5f, a.y + th * 0.5f), g_theme.text_dim, dots, NULL);
            }
            const char* name = TR(material_preset_name(p));
            ImVec4_c clip = { a.x + 4 * sc, a.y, b.x - 4 * sc, b.y };
            ImVec2_c ts = igCalcTextSize(name, NULL, false, cell - 14 * sc);
            ImDrawList_AddText_FontPtr(dl, NULL, 0.0f, V2(a.x + fmaxf(4 * sc, (cell - 6 * sc - ts.x) * 0.5f), a.y + th + 4 * sc),
                                       g_theme.text, name, NULL, cell - 14 * sc, &clip);
            if (hovered) {
                igBeginTooltip();
                igPushTextWrapPos(igGetFontSize() * 24.0f);
                igTextUnformatted(name, NULL);
                igTextDisabled("%s", TR(material_preset_tip(p)));
                igPopTextWrapPos();
                igEndTooltip();
            }
            if (clicked) pick(app, p);
            igPopID();
            shown++;
            if (++col >= cols) col = 0;
        }
    }
    if (!any_group) igTextDisabled("%s", TR("Nenhum material encontrado."));
    s_lib.shown = shown;
    igEndChild();
    igEndGroup();
    igEnd();
}
