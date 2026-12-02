// Shader Editor (Blender's node editor for materials): nodes of the active object's active material,
// drawn on a pannable / zoomable canvas with ImGui widgets for the unconnected inputs.
//
// Mouse: left drag on a node moves it (selects first), on a socket makes or moves a link, on the empty canvas draws a
// selection box. Navigation as Blender's View2D: middle drag pans, Ctrl+middle drag zooms, the wheel zooms, Ctrl+wheel
// / Shift+wheel pan sideways / up and down, a touchpad's two-finger scroll pans and its pinch zooms, touch screens pan
// with two fingers and pinch; Alt+left is the middle button with Emulate 3 Button Mouse (pens). Node Wrangler:
// Ctrl+Shift+click previews a node, Alt+right drag links two nodes (Shift: choosing the sockets), Ctrl+Shift+right
// drag mixes them. Keys (canvas hovered) are the keymap's KMC_NODE actions.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "image_read.h"
#include "clipboard.h"
#include "comp_nodes.h"
#include "compositor.h"
#include "imagelib.h"
#include "app_assets.h"
#include "node_preview.h"
#include "node_search.h"
#include "node_wrangler.h"
#include "node_layout.h"
#include "simnodes.h"
#include "ui_simnodes.h"
#include "crowd.h"
#include "geonodes.h"
#include "app_geonodes.h"
#include "ui_geonodes.h"
#include "texgraph.h"
#include "ui_texgraph.h"
#include "ui_crowd.h"
#include "platform.h"
#include "ui.h"
#include "ui_node_tips.h"
#include "ui_matlib.h"
#include "material_instance.h"

#define ROW 22.0f    // row height (editor units)
#define HEADER 24.0f // title bar
#define SOCKET_R 5.0f
#define ZOOM_MIN 0.2f
#define ZOOM_MAX 3.0f

// --- Per-frame geometry, for hit testing and link drawing -------------------------------------

typedef struct NodeGeom {
    float x0, y0, x1, y1; // screen rectangle
    ImVec2_c in[NODE_MAX_IN], out[NODE_MAX_OUT];
    bool in_shown[NODE_MAX_IN], out_shown[NODE_MAX_OUT];
} NodeGeom;

static NodeGeom s_geom[NT_MAX_NODES];

typedef enum DragMode { DRAG_NONE, DRAG_NODES, DRAG_LINK, DRAG_BOX, DRAG_PAN, DRAG_ZOOM, DRAG_GRAB, DRAG_LAZY } DragMode;
typedef enum LazyKind { LAZY_CONNECT, LAZY_CONNECT_MENU, LAZY_MIX } LazyKind;

static struct {
    DragMode mode;
    float start_x, start_y; // mouse at drag start
    bool moved;
    // Link drag: from an output (from >= 0) or towards an output from an input (to >= 0).
    int from, from_sock, to, to_sock;
    bool relinking; // picked up an existing link
    float grab_ox[NT_MAX_NODES], grab_oy[NT_MAX_NODES];
    float add_x, add_y; // editor position of the Shift+A menu
    bool open_add, open_nw;
    int owner; // area whose editor started the drag (several Shader Editors may be open)
    int nav_button;              // pan / zoom drag: the button held (middle, or left emulating it)
    float zoom0, anchor_x, anchor_y; // zoom drag: zoom at the start, editor point kept in place
    int lazy_from;               // Lazy Connect / Mix: the node the drag started on
    LazyKind lazy;
    const char* grab_label;      // the grab's undo step (msgid); after Shift+D / Ctrl+V a cancel keeps the copies
    bool grab_push_on_cancel;
} s_ed = { DRAG_NONE };

static float s_zoom_px;          // pixels per editor unit
static float s_origin_x, s_origin_y; // screen position of the canvas' top-left corner
static bool s_comp; // the area being drawn edits the scene's compositing tree (the Compositor), not a material
static bool s_sim;  // the area being drawn edits the scene's simulation nodes (simnodes.h)
static bool s_crowd; // the area being drawn edits the scene's crowd nodes (crowd.h)
static bool s_geo;   // the area being drawn edits a geometry node group (geonodes.h, plan item M2a)
static bool s_tex;   // the area being drawn edits the active texture graph (texgraph.h, plan item I33)

static float sx(const NodeTree* t, float x) { return s_origin_x + (x - t->view_x) * s_zoom_px; }
static float sy(const NodeTree* t, float y) { return s_origin_y + (y - t->view_y) * s_zoom_px; }
static float ex(const NodeTree* t, float x) { return t->view_x + (x - s_origin_x) / s_zoom_px; }
static float ey(const NodeTree* t, float y) { return t->view_y + (y - s_origin_y) / s_zoom_px; }

// Blender's theme colors (nodes.c).
static ImU32 header_color(int category) { return node_category_color(category); }

static ImU32 socket_color(int type) { return node_socket_type_color(type); }

static ImU32 sock_color(const SocketDef* s) {
    if (s->kind == TEXF_IMAGE) return (ImU32)TEXG_SOCKET_COLOR;
    if (s->kind == GEOF_GEOMETRY) return (ImU32)geonode_flow_color(s->kind);
    if (s->kind >= CROWDF_AGENT) return (ImU32)crowdnode_flow_color(s->kind);
    return s->kind ? (ImU32)simnode_flow_color(s->kind) : socket_color(s->type);
}

static ImU32 col_of(const float* c, float alpha) {
    return COL32(clampf(c[0], 0, 1) * 255, clampf(c[1], 0, 1) * 255, clampf(c[2], 0, 1) * 255, clampf(alpha, 0, 1) * 255);
}

// --- Layout ------------------------------------------------------------------------------------

#define RAMP_ROWS 4.0f // Color Ramp: buttons and interpolation, band, index and position, color

static bool input_has_widget(const NodeTree* t, int n, int i) {
    const SocketDef* s = &node_def(t->nodes[n].type)->in[i];
    return !(s->flags & SOCKF_HIDE_VALUE) && s->type != SOCK_SHADER && (!socket_linkable(s) || nodetree_input_link(t, n, i) < 0);
}

static int input_rows(const NodeTree* t, int n, int i) {
    const SocketDef* s = &node_def(t->nodes[n].type)->in[i];
    if (s->type != SOCK_VECTOR || !input_has_widget(t, n, i)) return 1;
    return (s->flags & SOCKF_VEC2) ? 3 : 4; // label + X, Y (, Z)
}

static bool input_in_open_panel(const Node* n, const SocketDef* s) {
    return s->panel == 0 || (n->panels_open & (1u << (s->panel - 1)));
}

// Rows of the node body below the title, in order: outputs, properties, special widget, inputs.
static float node_height(const NodeTree* t, int n) {
    const Node* nd = &t->nodes[n];
    const NodeDef* d = node_def(nd->type);
    float h = HEADER + 6.0f;
    for (int o = 0; o < d->nout; o++)
        if (node_output_available(nd, o) || nd->type == NODE_ATTRIBUTE || nd->type == NODE_COLOR_ATTRIBUTE) h += ROW;
    if (nd->type == NODE_COLOR_RAMP) h += ROW * RAMP_ROWS; // its interpolation is inside the ramp widget
    else h += ROW * d->nprops;
    if (nd->type == NODE_RGB || nd->type == CMP_NODE_RGB) h += ROW * 6.0f;
    if (nd->type == NODE_VALUE || node_type_uses_image(nd->type) || nd->type == CMP_NODE_IMAGE || nd->type == CMP_NODE_FILE_OUTPUT ||
        nd->type == CMP_NODE_MASK || nd->type == CMP_NODE_CRYPTOMATTE)
        h += ROW;
    if (nd->type == GEO_NODE_NAMED_ATTRIBUTE || nd->type == GEO_NODE_STORE_ATTRIBUTE) h += ROW; // the attribute's name
    if (nd->type == GEO_NODE_WRANGLE) h += ROW; // the expression (P2)
    if (nd->type >= GEO_NODE_FIRST) h += 0.0f; // the geometry nodes and the shader groups': sockets and settings only
    else if (nd->type >= CROWD_NODE_FIRST) h += ROW * (float)ui_crowdnode_rows(nd); // object, graph, status, buttons
    else if (nd->type >= SIM_NODE_FIRST) h += ROW * (float)ui_simnode_rows(nd); // object, material, status, buttons
    int panel = 0;
    for (int i = 0; i < d->nin; i++) {
        const SocketDef* s = &d->in[i];
        if (!node_input_available(nd, i)) continue;
        if (s->panel != panel) {
            panel = s->panel;
            h += ROW; // panel header
        }
        if (input_in_open_panel(nd, s)) h += ROW * input_rows(t, n, i);
    }
    return h + 4.0f;
}

// --- Widgets for socket values (shared with the Material properties) --------------------------

// Row height of the node being drawn: a vector's X / Y / Z go on the node's rows. 0 (Properties): ImGui's own lines.
static float s_widget_row;

// "Expose as parameter" (material_instance.h) on a material's node input: in the field's right-click menu
typedef struct ParamCtx {
    NodeTree* t;
    int node, sock;
} ParamCtx;

static bool tree_is_material(const App* app, const NodeTree* t) {
    for (int i = 0; i < app->scene.material_count; i++)
        if (app->scene.materials[i].tree == t) return true;
    return false;
}

static void param_menu(App* app, const void* ctx) {
    const ParamCtx* c = ctx;
    if (tree_is_material(app, c->t) && c->node < c->t->node_count) ui_matparam_menu_items(app, c->t, c->node, c->sock);
}

static ParamCtx s_param_menu; // the input of the menu opened by a plain right click (fields that aren't animatable)

bool node_socket_value_widget(App* app, NodeTree* t, int n, int i, float width) {
    Node* nd = &t->nodes[n];
    const SocketDef* s = &node_def(nd->type)->in[i];
    float* v = nd->in[i];
    bool changed = false;
    bool can_param = nd->type < CMP_NODE_FIRST && (s->type == SOCK_FLOAT || s->type == SOCK_COLOR) && tree_is_material(app, t);
    ParamCtx pc = { t, n, i };
    if (can_param) ui_ap_menu_extra(param_menu, &pc, sizeof pc);
    igPushID_Int(n * 64 + i);
    igBeginGroup();
    if (s->flags & SOCKF_MENU) { // a menu input (Blender 5.x): the enum value of the chosen item
        const char* items[64];
        int count = s->nitems < 64 ? s->nitems : 64;
        for (int k = 0; k < count; k++) items[k] = TR(s->items[k]);
        int cur = cmp_menu_index(s, (int)lroundf(v[0]));
        igSetNextItemWidth(width);
        if (igCombo_Str_arr("##m", &cur, items, count, 16)) {
            v[0] = (float)cmp_menu_value(s, cur);
            changed = true;
            undo_push(app, N_("Valor do node"));
        }
    } else if (s->flags & SOCKF_BOOL) {
        bool b = v[0] != 0.0f;
        if (igCheckbox(TR(s->label), &b)) {
            v[0] = b ? 1.0f : 0.0f;
            changed = true;
            undo_push(app, N_("Valor do node"));
        }
    } else if (s->flags & SOCKF_INT) {
        char fmt[96];
        snprintf(fmt, sizeof fmt, "%s  %%d", TR(s->label));
        int iv = (int)lroundf(v[0]);
        igSetNextItemWidth(width);
        if (igDragInt("##i", &iv, 0.1f, (int)s->min, (int)s->max, fmt, ImGuiSliderFlags_AlwaysClamp)) {
            v[0] = (float)iv;
            changed = true;
        }
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Valor do node"));
    } else if (s->type == SOCK_COLOR) {
        changed = igColorEdit3("##c", v, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_Float);
        if (igIsItemDeactivatedAfterEdit() || (changed && !igIsItemActive())) undo_push(app, N_("Valor do node"));
        igSameLine(0.0f, 4.0f);
        igTextUnformatted(TR(s->label), NULL);
    } else if (s->type == SOCK_VECTOR) {
        // The label, then X, Y, Z below it, starting at the label's x: a new ImGui line starts at the window's left,
        // which on the node canvas is the canvas' edge (Mapping's fields ended up in the corner of the editor).
        ImVec2_c p0 = igGetCursorScreenPos();
        igTextUnformatted(TR(s->label), NULL);
        static const char* axes[3] = { "X", "Y", "Z" };
        int axes_n = (s->flags & SOCKF_VEC2) ? 2 : 3;
        for (int k = 0; k < axes_n; k++) {
            char fmt[48];
            float shown = (s->flags & SOCKF_ANGLE) ? v[k] * (180.0f / TL_PI) : v[k];
            snprintf(fmt, sizeof fmt, (s->flags & SOCKF_ANGLE) ? "%s  %%.1f°" : "%s  %%.3f", axes[k]);
            igPushID_Int(k);
            float y = s_widget_row > 0.0f ? p0.y + s_widget_row * (float)(k + 1) : igGetCursorScreenPos().y;
            igSetCursorScreenPos(V2(p0.x, y));
            igSetNextItemWidth(width);
            if (igDragFloat("##v", &shown, (s->flags & SOCKF_ANGLE) ? 0.5f : (s->max - s->min > 100.0f ? 0.1f : 0.01f), 0.0f, 0.0f, fmt, 0)) {
                v[k] = (s->flags & SOCKF_ANGLE) ? shown * (TL_PI / 180.0f) : shown;
                changed = true;
            }
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Valor do node"));
            igPopID();
        }
    } else {
        char fmt[96];
        snprintf(fmt, sizeof fmt, "%s  %%.3f", TR(s->label));
        igSetNextItemWidth(width);
        if (s->flags & SOCKF_FACTOR) {
            ui_next_limits(UI_HARD_RANGE); // a factor socket is hard, as Blender's PROP_FACTOR (anisotropy -1..1, HSV 0..2)
            changed = ui_slider_float("##f", &v[0], s->min, s->max, fmt);
        } else { // the other ranges are soft above (num_limits.h)
            changed = igDragFloat("##f", &v[0], s->max - s->min > 100.0f ? 0.1f : 0.01f, s->min, s->max, fmt, ImGuiSliderFlags_AlwaysClamp);
        }
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Valor do node"));
    }
    igEndGroup();
    ui_ap_menu_extra_clear();
    if (nd->type < SIM_NODE_FIRST) ui_node_tip_item(nd->type, NODE_TIP_IN, i); // what the input means (the manual)
    if (can_param && !ui_ap_menu_open() && igIsItemHovered(0) && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
        s_param_menu = pc; // not an animatable field: a menu of its own
        igOpenPopup_Str("##param_menu", 0);
    }
    if (igBeginPopup("##param_menu", 0)) {
        param_menu(app, &s_param_menu);
        igEndPopup();
    }
    igPopID();
    return changed;
}

bool node_prop_widget(App* app, Node* nd, int p, float width) {
    const PropDef* pd = &node_def(nd->type)->props[p];
    bool changed = false;
    igPushID_Int(1000 + p);
    if (!pd->items) {
        bool b = nd->prop[p] != 0;
        if (igCheckbox(TR(pd->label), &b)) {
            nd->prop[p] = b;
            changed = true;
        }
    } else {
        igSetNextItemWidth(width);
        const char* items[64];
        int count = pd->count < 64 ? pd->count : 64;
        for (int k = 0; k < count; k++) items[k] = TR(pd->items[k]);
        changed = igCombo_Str_arr("##p", &nd->prop[p], items, count, 16);
    }
    if (changed) undo_push(app, N_("Propriedade do node"));
    igPopID();
    return changed;
}

// The Attribute and Color Attribute nodes' attribute name (Node.image: a mesh attribute or a vertex group; "" with the
// Color Attribute node: the mesh's first color attribute).
bool node_attr_name_widget(App* app, Node* nd, float width) {
    igPushID_Str("attrname");
    if (width > 0.0f) igSetNextItemWidth(width);
    else igSetNextItemWidth(-1.0f);
    igInputTextWithHint("##name", TR("Nome do atributo"), nd->image, sizeof nd->image, 0, NULL, NULL);
    bool changed = igIsItemDeactivatedAfterEdit();
    if (changed) undo_push(app, N_("Nome do atributo"));
    igSetItemTooltip("%s", TR("Atributo da malha pelo nome (os das simulações: umidade, espuma, velocidade...) ou um grupo de vértices"));
    igPopID();
    return changed;
}

// P2: the Wrangle node's expression (Node.image, one line: statements separated by ';').
static bool node_wrangle_widget(App* app, Node* nd, float width) {
    igPushID_Str("wrangle");
    igSetNextItemWidth(width > 0.0f ? width : -1.0f);
    igInputTextWithHint("##expr", "@P.z += noise(@P * 4) - 0.5", nd->image, sizeof nd->image, 0, NULL, NULL);
    bool changed = igIsItemDeactivatedAfterEdit();
    if (changed) undo_push(app, N_("Expressão do Wrangle"));
    igSetItemTooltip("%s", TR("Comandos separados por ';': @P (posição), @N (normal), @index, @count, @nome (atributo), A, B e V (entradas); "
                              "funções sin, cos, sqrt, abs, floor, fract, pow, min, max, clamp, mix, length, normalize, dot, cross, "
                              "distance, vec, noise, vnoise e rand"));
    igPopID();
    return changed;
}

// The compositor's File Output: the path of the images it saves ("//" = the .tlend's folder, #### = the frame).
bool node_file_output_widget(App* app, Node* nd, float width) {
    igPushID_Str("outpath");
    igSetNextItemWidth(width > 0.0f ? width : -1.0f);
    igInputTextWithHint("##path", "//compositor/frame_####", nd->image, sizeof nd->image, 0, NULL, NULL);
    bool changed = igIsItemDeactivatedAfterEdit();
    if (changed) undo_push(app, N_("Caminho da saída de arquivo"));
    igSetItemTooltip("%s", TR("// = a pasta do arquivo .tlend; cada # é um dígito do número do quadro"));
    igPopID();
    return changed;
}

// Image Texture's image: the image selector (Blender's template_ID: the list of the scene's images, the name, New,
// Open, X). Full width (width < 0, the Properties editor) adds Reload below.
bool node_image_widget(App* app, Node* nd, float width) {
    bool changed = false;
    igPushID_Str("image");
    bool full = width < 0.0f;
    int index = -1;
    int ev = ui_image_template(app, "tpl", nd->image, width, true, &index);
    if (ev != UIIMG_NONE) {
        imagelib_assign(&app->scene, nd, ev == UIIMG_CLEARED ? -1 : index);
        imagelib_sync(&app->scene);
        undo_push(app, ui_image_event_label(ev));
        changed = true;
    }
    if (full && nd->image[0]) {
        if (ui_button(TR("Recarregar"), ICON_LOOP, 0.0f)) {
            image_cache_reload(nd->image);
            changed = true;
        }
        igSetItemTooltip("%s", TR("Recarregar a imagem do disco"));
        // Blender's node panel: the image's Source and, for a movie or sequence, its frames
        int im = imagelib_find(&app->scene, nd->image);
        if (im >= 0) {
            if (ui_image_source_combo(app, im)) changed = true;
            ui_image_frames(app, im);
        }
    }
    igPopID();
    return changed;
}

// --- Color Ramp (Blender's template_color_ramp) -----------------------------------------------------------------

static struct {
    const Node* node; // the ramp whose stop is being dragged
    int stop;
    float start_pos, start_mx;
    bool moved, added;
} s_ramp;

void node_color_ramp_widget(App* app, Node* nd, float x, float y, float w, float row) {
    ImGuiIO* io = igGetIO_Nil();
    ImDrawList* dl = igGetWindowDrawList();
    float s = row / ROW;
    nd->prop[NODE_RAMP_ACTIVE] = node_ramp_active(nd);
    igPushID_Str("ramp");
    // Row 1: add, remove, the menu and the interpolation.
    float bh = row - 2.0f * s;
    igSetCursorScreenPos(V2(x, y + 1.0f));
    if (igButton("+", V2(bh, bh)) && node_ramp_add_button(nd) >= 0) undo_push(app, N_("Adicionar parada da rampa"));
    igSetItemTooltip("%s", TR("Adicionar uma parada entre a ativa e a vizinha"));
    igSameLine(0, 2.0f * s);
    igBeginDisabled(nd->ramp_count <= 1);
    if (igButton("-", V2(bh, bh)) && node_ramp_remove(nd, nd->prop[NODE_RAMP_ACTIVE]))
        undo_push(app, N_("Remover parada da rampa"));
    igSetItemTooltip("%s", TR("Remover a parada ativa"));
    igEndDisabled();
    igSameLine(0, 2.0f * s);
    if (igArrowButtonEx("##menu", ImGuiDir_Down, V2(bh, bh), 0)) igOpenPopup_Str("ramp_menu", ImGuiPopupFlags_None);
    if (igBeginPopup("ramp_menu", 0)) {
        if (igMenuItem_Bool(TR("Inverter rampa de cor"), NULL, false, true)) {
            node_ramp_flip(nd);
            undo_push(app, N_("Inverter rampa de cor"));
        }
        if (igMenuItem_Bool(TR("Distribuir paradas a partir da esquerda"), NULL, false, nd->ramp_count > 1)) {
            node_ramp_distribute(nd, false);
            undo_push(app, N_("Distribuir paradas"));
        }
        if (igMenuItem_Bool(TR("Distribuir paradas igualmente"), NULL, false, nd->ramp_count > 1)) {
            node_ramp_distribute(nd, true);
            undo_push(app, N_("Distribuir paradas"));
        }
        igSeparator();
        if (igMenuItem_Bool(TR("Restaurar rampa de cor"), NULL, false, true)) {
            node_ramp_reset(nd);
            undo_push(app, N_("Restaurar rampa de cor"));
        }
        igEndPopup();
    }
    igSameLine(0, 4.0f * s);
    node_prop_widget(app, nd, 0, fmaxf(x + w - igGetCursorScreenPos().x, 20.0f * s));

    // Row 2: the band over a checkerboard (alpha), with the stops below it.
    float bx0 = x, bx1 = x + w, by0 = y + row + 1.0f, by1 = by0 + row * 0.62f, mh = row * 0.3f;
    float cell = (by1 - by0) * 0.5f;
    ImDrawList_AddRectFilled(dl, V2(bx0, by0), V2(bx1, by1), COL32(150, 150, 150, 255), 0, 0);
    for (int cy = 0; cy < 2; cy++)
        for (float cx = bx0; cx < bx1; cx += cell) {
            int ix = (int)((cx - bx0) / cell);
            if ((ix + cy) & 1)
                ImDrawList_AddRectFilled(dl, V2(cx, by0 + cell * cy), V2(fminf(cx + cell, bx1), by0 + cell * (cy + 1)),
                                         COL32(100, 100, 100, 255), 0, 0);
        }
    int slices = (int)fmaxf(8.0f, (bx1 - bx0) / (2.0f * fmaxf(s, 0.5f)));
    for (int k = 0; k < slices; k++) {
        float c[4];
        node_ramp_eval(nd, ((float)k + 0.5f) / (float)slices, c);
        float xa = bx0 + (bx1 - bx0) * (float)k / (float)slices, xb = bx0 + (bx1 - bx0) * (float)(k + 1) / (float)slices;
        ImDrawList_AddRectFilled(dl, V2(xa, by0), V2(xb + 0.5f, by1), col_of(c, c[3]), 0, 0);
    }
    ImDrawList_AddRect(dl, V2(bx0, by0), V2(bx1, by1), g_theme.node_border, 0, 1.0f, 0);
    int act = nd->prop[NODE_RAMP_ACTIVE];
    for (int pass = 0; pass < 2; pass++) // the active stop on top
        for (int k = 0; k < nd->ramp_count; k++) {
            if ((k == act) != (pass == 1)) continue;
            float mx = bx0 + (bx1 - bx0) * nd->ramp[k][0];
            ImU32 edge = k == act ? COL32(255, 255, 255, 255) : COL32(0, 0, 0, 255);
            ImDrawList_AddLine(dl, V2(mx, by0), V2(mx, by1), edge, k == act ? 2.0f : 1.0f);
            ImDrawList_AddRectFilled(dl, V2(mx - 4.0f * s, by1 + 1.0f), V2(mx + 4.0f * s, by1 + mh), col_of(&nd->ramp[k][1], 1.0f), 0, 0);
            ImDrawList_AddRect(dl, V2(mx - 4.0f * s, by1 + 1.0f), V2(mx + 4.0f * s, by1 + mh), edge, 0.0f, 1.0f, 0);
        }
    // Click picks the nearest stop (within 50 px, Blender's), drag moves it, Ctrl+click adds a stop there.
    igSetCursorScreenPos(V2(bx0 - 5.0f * s, by0));
    igInvisibleButton("##band", V2(bx1 - bx0 + 10.0f * s, by1 - by0 + mh + 1.0f), 0);
    float width = fmaxf(bx1 - bx0, 1.0f);
    if (igIsItemActivated()) {
        float mx = io->MousePos.x, f = (mx - bx0) / width;
        s_ramp.added = false;
        if (io->KeyCtrl) {
            if (node_ramp_add(nd, f) >= 0) s_ramp.added = true;
        } else {
            float best = 50.0f * s;
            for (int k = 0; k < nd->ramp_count; k++) {
                float d = fabsf(bx0 + width * nd->ramp[k][0] - mx);
                if (d < best) {
                    best = d;
                    nd->prop[NODE_RAMP_ACTIVE] = k;
                }
            }
        }
        s_ramp.node = nd;
        s_ramp.stop = nd->prop[NODE_RAMP_ACTIVE];
        s_ramp.start_pos = nd->ramp[s_ramp.stop][0];
        s_ramp.start_mx = mx;
        s_ramp.moved = false;
    }
    if (igIsItemActive() && s_ramp.node == nd && io->MousePos.x != s_ramp.start_mx) {
        s_ramp.moved = true;
        s_ramp.stop = node_ramp_move(nd, s_ramp.stop, s_ramp.start_pos + (io->MousePos.x - s_ramp.start_mx) / width);
    }
    if (igIsItemDeactivated() && s_ramp.node == nd) {
        if (s_ramp.added) undo_push(app, N_("Adicionar parada da rampa"));
        else if (s_ramp.moved) undo_push(app, N_("Mover parada da rampa"));
        s_ramp.node = NULL;
    }
    igSetItemTooltip("%s", TR("Clique: escolher a parada; arrastar: mover; Ctrl+clique: adicionar"));

    // Row 3: the active stop's index and position.
    act = nd->prop[NODE_RAMP_ACTIVE];
    float* st = nd->ramp[act];
    igSetCursorScreenPos(V2(x, y + 2.0f * row + 1.0f));
    igSetNextItemWidth(w * 0.28f);
    int idx = act;
    if (igDragInt("##ri", &idx, 0.05f, 0, nd->ramp_count - 1, "%d", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE))
        nd->prop[NODE_RAMP_ACTIVE] = idx;
    igSetItemTooltip("%s", TR("Parada ativa"));
    igSameLine(0, 4.0f * s);
    igSetNextItemWidth(fmaxf(x + w - igGetCursorScreenPos().x, 20.0f * s));
    float pos = st[0];
    if (ui_slider_float("##rp", &pos, 0.0f, 1.0f, TR("Posição %.3f"))) node_ramp_move(nd, act, pos);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Posição da rampa"));

    // Row 4: the active stop's color (with alpha).
    act = nd->prop[NODE_RAMP_ACTIVE];
    st = nd->ramp[act];
    igSetCursorScreenPos(V2(x, y + 3.0f * row + 1.0f));
    ImVec4_c c = { st[1], st[2], st[3], st[4] };
    if (igColorButton("##rc", c, ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_Float, V2(w, bh)))
        igOpenPopup_Str("ramp_color", ImGuiPopupFlags_None);
    if (igBeginPopup("ramp_color", 0)) {
        igPushItemWidth(200.0f * app->ui_scale);
        igColorPicker4("##pick", &st[1], ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar, NULL);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Cor da rampa"));
        igPopItemWidth();
        igEndPopup();
    }
    igPopID();
}

// --- Drawing one node ---------------------------------------------------------------------------

static void draw_node(App* app, NodeTree* t, int n, ImDrawList* dl, float zp) {
    Node* nd = &t->nodes[n];
    const NodeDef* d = node_def(nd->type);
    NodeGeom* g = &s_geom[n];
    memset(g->in_shown, 0, sizeof g->in_shown);
    memset(g->out_shown, 0, sizeof g->out_shown);
    float x0 = sx(t, nd->x), y0 = sy(t, nd->y), w = d->width * zp, h = node_height(t, n) * zp;
    g->x0 = x0;
    g->y0 = y0;
    g->x1 = x0 + w;
    g->y1 = y0 + h;
    float r = 5.0f * zp;
    ImDrawList_AddRectFilled(dl, V2(x0 + 3 * zp, y0 + 4 * zp), V2(x0 + w + 3 * zp, y0 + h + 4 * zp), g_theme.node_shadow, r, 0);
    ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x0 + w, y0 + h), g_theme.node_body, r, 0);
    ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x0 + w, y0 + HEADER * zp), header_color(d->category), r,
                             ImDrawFlags_RoundCornersTop);
    ImDrawList_AddText_Vec2(dl, V2(x0 + 8 * zp, y0 + (HEADER * zp - igGetFontSize()) * 0.5f), COL32(235, 235, 235, 255),
                            nd->label[0] ? nd->label : TR(d->label), NULL);
    ImU32 border = t->active == n && nd->selected ? COL32(255, 255, 255, 255)
                                                  : (nd->selected ? COL32(237, 135, 37, 255) : g_theme.node_border);
    ImDrawList_AddRect(dl, V2(x0, y0), V2(x0 + w, y0 + h), border, r, nd->selected ? 2.0f : 1.0f, 0);
    if (nd->type >= SIM_NODE_FIRST && !node_type_is_shgroup(nd->type) && s_ed.mode == DRAG_NONE) { // what the node does, over its header
        ImVec2_c mp = igGetIO_Nil()->MousePos;
        const char* desc = nd->type >= TEX_NODE_FIRST     ? texnode_description(nd->type)
                           : nd->type >= GEO_NODE_FIRST     ? geonode_description(nd->type)
                           : nd->type >= CROWD_NODE_FIRST ? crowdnode_description(nd->type)
                                                          : simnode_description(nd->type);
        if (desc && desc[0] && mp.x >= x0 && mp.x < x0 + w && mp.y >= y0 && mp.y < y0 + HEADER * zp &&
            igIsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !igIsAnyItemHovered())
            igSetTooltip("%s", TR(desc));
    }
    bool canvas_hover = s_ed.mode == DRAG_NONE && igIsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    ImVec2_c tip_mp = igGetIO_Nil()->MousePos;
#define TIP_IN_ROW(ya, yb) (canvas_hover && tip_mp.x >= x0 && tip_mp.x < x0 + w && tip_mp.y >= (ya) && tip_mp.y < (yb))
    if (nd->type < SIM_NODE_FIRST) ui_node_tip_rect(nd->type, NODE_TIP_SUMMARY, 0, TIP_IN_ROW(y0, y0 + HEADER * zp));

    float pad = 8.0f * zp, cw = w - 2 * pad, y = y0 + (HEADER + 4.0f) * zp, row = ROW * zp;
    float text_dy = (row - igGetFontSize()) * 0.5f;
    igPushID_Int(n);
    // Outputs: label on the right, socket on the right edge.
    for (int o = 0; o < d->nout; o++) {
        if (!node_output_available(nd, o)) continue;
        const char* lab = TR(d->out[o].label);
        ImVec2_c ts = igCalcTextSize(lab, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2(x0 + w - pad - ts.x, y + text_dy), g_theme.node_text, lab, NULL);
        g->out[o] = V2(x0 + w, y + row * 0.5f);
        g->out_shown[o] = true;
        if (nd->type < SIM_NODE_FIRST) ui_node_tip_rect(nd->type, NODE_TIP_OUT, o, TIP_IN_ROW(y, y + row));
        y += row;
    }
    if (node_type_uses_image(nd->type) || nd->type == CMP_NODE_IMAGE) { // the image comes first, as in Blender
        igSetCursorScreenPos(V2(x0 + pad, y + 1));
        node_image_widget(app, nd, cw);
        y += row;
    }
    if (nd->type == NODE_ATTRIBUTE || nd->type == NODE_COLOR_ATTRIBUTE || nd->type == GEO_NODE_NAMED_ATTRIBUTE ||
        nd->type == GEO_NODE_STORE_ATTRIBUTE) {
        igSetCursorScreenPos(V2(x0 + pad, y + 1));
        node_attr_name_widget(app, nd, cw);
        y += row;
    }
    if (nd->type == GEO_NODE_WRANGLE) {
        igSetCursorScreenPos(V2(x0 + pad, y + 1));
        node_wrangle_widget(app, nd, cw);
        y += row;
    }
    if (nd->type == CMP_NODE_MASK) { // the mask datablock (rotoscoping)
        igSetCursorScreenPos(V2(x0 + pad, y + 1));
        node_mask_widget(app, nd, cw);
        y += row;
    }
    if (nd->type == CMP_NODE_FILE_OUTPUT) {
        igSetCursorScreenPos(V2(x0 + pad, y + 1));
        node_file_output_widget(app, nd, cw);
        y += row;
    }
    if (nd->type == CMP_NODE_CRYPTOMATTE) { // the matte's names and the eyedropper
        igSetCursorScreenPos(V2(x0 + pad, y + 1));
        node_crypto_widget(app, nd, n, cw);
        y += row;
    }
    if (nd->type >= GEO_NODE_FIRST) { // the geometry nodes: nothing of their own here
    } else if (nd->type >= CROWD_NODE_FIRST) { // the crowd node's object or graph, status and buttons
        int rows = ui_crowdnode_rows(nd);
        if (rows > 0) ui_crowdnode_widgets(app, t, n, x0 + pad, y, cw, row);
        y += row * (float)rows;
    } else if (nd->type >= SIM_NODE_FIRST) { // the simulation node's object, material, status and buttons
        int rows = ui_simnode_rows(nd);
        if (rows > 0) ui_simnode_widgets(app, t, n, x0 + pad, y, cw, row);
        y += row * (float)rows;
    }
    if (nd->type == NODE_COLOR_RAMP) {
        node_color_ramp_widget(app, nd, x0 + pad, y, cw, row);
        y += row * RAMP_ROWS;
    } else {
        for (int p = 0; p < d->nprops; p++) {
            igSetCursorScreenPos(V2(x0 + pad, y + 1));
            node_prop_widget(app, nd, p, cw);
            y += row;
        }
    }
    if (nd->type == NODE_RGB || nd->type == CMP_NODE_RGB) {
        igSetCursorScreenPos(V2(x0 + pad, y + 1));
        igSetNextItemWidth(cw);
        if (igColorPicker3("##rgb", nd->value, ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_NoInputs |
                                                   ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoLabel))
            ;
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Cor RGB"));
        y += row * 6.0f;
    }
    if (nd->type == NODE_VALUE) {
        igSetCursorScreenPos(V2(x0 + pad, y + 1));
        igSetNextItemWidth(cw);
        igDragFloat("##val", &nd->value[0], 0.01f, 0.0f, 0.0f, "%.3f", 0);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Valor"));
        y += row;
    }
    // Inputs: socket on the left edge, value widget when unconnected; collapsible panels.
    int panel = 0;
    for (int i = 0; i < d->nin; i++) {
        const SocketDef* s = &d->in[i];
        if (!node_input_available(nd, i)) continue;
        if (s->panel != panel) {
            panel = s->panel;
            bool open = (nd->panels_open & (1u << (panel - 1))) != 0;
            char lab[64];
            snprintf(lab, sizeof lab, "%s %s", open ? "v" : ">", TR(d->panels[panel - 1]));
            igSetCursorScreenPos(V2(x0 + pad, y + 1));
            igPushID_Int(2000 + panel);
            if (igSelectable_Bool(lab, false, 0, V2(cw, row - 2))) nd->panels_open ^= 1u << (panel - 1);
            igPopID();
            y += row;
        }
        if (!input_in_open_panel(nd, s)) { // hidden in a closed panel: links attach to the panel header
            g->in[i] = V2(x0, y - row * 0.5f);
            g->in_shown[i] = nodetree_input_link(t, n, i) >= 0;
            continue;
        }
        g->in[i] = V2(x0, y + row * 0.5f);
        g->in_shown[i] = socket_linkable(s); // menus and booleans of the compositor have no socket
        if (input_has_widget(t, n, i)) {
            igSetCursorScreenPos(V2(x0 + pad, y + 1));
            s_widget_row = row;
            node_socket_value_widget(app, t, n, i, cw);
            s_widget_row = 0.0f;
        } else {
            ImDrawList_AddText_Vec2(dl, V2(x0 + pad, y + text_dy), g_theme.node_text, TR(s->label), NULL);
            if (nd->type < SIM_NODE_FIRST) ui_node_tip_rect(nd->type, NODE_TIP_IN, i, TIP_IN_ROW(y, y + row));
        }
        y += row * input_rows(t, n, i);
    }
#undef TIP_IN_ROW
    igPopID();
    // Sockets on top.
    for (int o = 0; o < d->nout; o++)
        if (g->out_shown[o]) {
            ImDrawList_AddCircleFilled(dl, g->out[o], SOCKET_R * zp, sock_color(&d->out[o]), 12);
            ImDrawList_AddCircle(dl, g->out[o], SOCKET_R * zp, COL32(0, 0, 0, 255), 12, 1.0f);
        }
    for (int i = 0; i < d->nin; i++)
        if (g->in_shown[i] && input_in_open_panel(nd, &d->in[i])) {
            if (d->in[i].flags & SOCKF_MULTI) { // many links: a tall pill, as Blender's multi-input sockets
                float rr = SOCKET_R * zp;
                ImVec2_c c = g->in[i];
                ImDrawList_AddRectFilled(dl, V2(c.x - rr, c.y - rr * 1.9f), V2(c.x + rr, c.y + rr * 1.9f), sock_color(&d->in[i]), rr, 0);
                ImDrawList_AddRect(dl, V2(c.x - rr, c.y - rr * 1.9f), V2(c.x + rr, c.y + rr * 1.9f), COL32(0, 0, 0, 255), rr, 1.0f, 0); // cimgui: rounding, thickness, flags
                continue;
            }
            ImDrawList_AddCircleFilled(dl, g->in[i], SOCKET_R * zp, sock_color(&d->in[i]), 12);
            ImDrawList_AddCircle(dl, g->in[i], SOCKET_R * zp, COL32(0, 0, 0, 255), 12, 1.0f);
        }
}

static void draw_link(ImDrawList* dl, ImVec2_c a, ImVec2_c b, ImU32 col, float zp) {
    float dx = fmaxf(fabsf(b.x - a.x) * 0.5f, 30.0f * zp);
    ImDrawList_AddBezierCubic(dl, a, V2(a.x + dx, a.y), V2(b.x - dx, b.y), b, g_theme.node_shadow, 4.0f * zp, 0);
    ImDrawList_AddBezierCubic(dl, a, V2(a.x + dx, a.y), V2(b.x - dx, b.y), b, col, 2.0f * zp, 0);
}

// --- Hit testing ------------------------------------------------------------------------------

// The link a drag picks up from an input: the last one (a multi-input keeps the others).
static int last_input_link(const NodeTree* t, int node, int sock) {
    int l = -1;
    for (int i = 0; i < t->link_count; i++)
        if (t->links[i].to == node && t->links[i].to_sock == sock) l = i;
    return l;
}

// Removes the link being dragged off its input (only that one: a multi-input keeps the others).
static void unlink_dragged(NodeTree* t) {
    for (int i = t->link_count - 1; i >= 0; i--) {
        const NodeLink* k = &t->links[i];
        if (k->to == s_ed.to && k->to_sock == s_ed.to_sock && k->from == s_ed.from && k->from_sock == s_ed.from_sock) {
            nodetree_remove_link(t, i);
            return;
        }
    }
}

static bool hit_socket(const NodeTree* t, float mx, float my, bool output, int* node, int* sock) {
    float best = (SOCKET_R + 4.0f) * s_zoom_px;
    best *= best;
    bool found = false;
    for (int n = 0; n < t->node_count; n++) {
        const NodeDef* d = node_def(t->nodes[n].type);
        int count = output ? d->nout : d->nin;
        for (int k = 0; k < count; k++) {
            bool shown = output ? s_geom[n].out_shown[k] : s_geom[n].in_shown[k];
            if (!shown) continue;
            ImVec2_c p = output ? s_geom[n].out[k] : s_geom[n].in[k];
            float d2 = (p.x - mx) * (p.x - mx) + (p.y - my) * (p.y - my);
            if (d2 < best) {
                best = d2;
                *node = n;
                *sock = k;
                found = true;
            }
        }
    }
    return found;
}

static int hit_node(const NodeTree* t, float mx, float my) {
    if (t->active >= 0 && t->active < t->node_count) { // drawn on top
        const NodeGeom* g = &s_geom[t->active];
        if (mx >= g->x0 && mx <= g->x1 && my >= g->y0 && my <= g->y1) return t->active;
    }
    for (int n = t->node_count - 1; n >= 0; n--)
        if (mx >= s_geom[n].x0 && mx <= s_geom[n].x1 && my >= s_geom[n].y0 && my <= s_geom[n].y1) return n;
    return -1;
}

// Node Wrangler's node_at_pos: the node under the mouse, else the one with a corner or edge middle nearest to it.
static int nearest_node(const NodeTree* t, float mx, float my) {
    int n = hit_node(t, mx, my);
    if (n >= 0) return n;
    float best = 1e30f;
    for (int i = 0; i < t->node_count; i++) {
        const NodeGeom* g = &s_geom[i];
        float xs[3] = { g->x0, 0.5f * (g->x0 + g->x1), g->x1 }, ys[3] = { g->y0, 0.5f * (g->y0 + g->y1), g->y1 };
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++) {
                if (a == 1 && b == 1) continue;
                float d = (xs[a] - mx) * (xs[a] - mx) + (ys[b] - my) * (ys[b] - my);
                if (d < best) {
                    best = d;
                    n = i;
                }
            }
    }
    return n;
}

static void select_only(NodeTree* t, int n) {
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = i == n;
    t->active = n;
}

// --- Navigation (Blender's View2D) ----------------------------------------------------------------------------

static void zoom_at(App* app, NodeTree* t, float zoom, float px, float py) {
    float before_x = ex(t, px), before_y = ey(t, py);
    t->zoom = clampf(zoom, ZOOM_MIN, ZOOM_MAX);
    s_zoom_px = t->zoom * app->ui_scale;
    t->view_x = before_x - (px - s_origin_x) / s_zoom_px;
    t->view_y = before_y - (py - s_origin_y) / s_zoom_px;
}

static void pan_px(NodeTree* t, float dx, float dy) { // the view follows the content moved by (dx, dy) pixels
    t->view_x -= dx / s_zoom_px;
    t->view_y -= dy / s_zoom_px;
}

// Frames the nodes (only the selected ones), like Blender's View All / View Selected.
static NodePreviewSettings* node_previews(int area);

static void frame_nodes(NodeTree* t, float w, float h, bool selected) {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    int count = 0;
    bool previews = node_previews(ui_current_area())->on;
    for (int i = 0; i < t->node_count; i++) {
        if (selected && !t->nodes[i].selected) continue;
        x0 = fminf(x0, t->nodes[i].x);
        y0 = fminf(y0, t->nodes[i].y);
        // its preview above it (a square as wide as the node): the framed view shows it whole
        if (previews && t->nodes[i].type < CMP_NODE_FIRST && node_preview_socket(&t->nodes[i]) >= 0)
            y0 = fminf(y0, t->nodes[i].y - node_def(t->nodes[i].type)->width - 6.0f);
        x1 = fmaxf(x1, t->nodes[i].x + node_def(t->nodes[i].type)->width);
        y1 = fmaxf(y1, t->nodes[i].y + node_height(t, i));
        count++;
    }
    if (!count) return;
    float ui = s_zoom_px / fmaxf(t->zoom, 1e-3f); // pixels per unit at zoom 1
    float z = fminf((w - 40.0f) / ((x1 - x0) * ui), (h - 40.0f) / ((y1 - y0) * ui));
    t->zoom = clampf(z, 0.25f, 1.5f);
    s_zoom_px = ui * t->zoom;
    float span_x = w / (ui * t->zoom), span_y = h / (ui * t->zoom);
    t->view_x = (x0 + x1) * 0.5f - span_x * 0.5f;
    t->view_y = (y0 + y1) * 0.5f - span_y * 0.5f;
}

// Wheel, touchpad and touch gestures while the canvas is hovered and nothing is dragged.
static void navigate_wheel(App* app, NodeTree* t, ImGuiIO* io, float mx, float my, float cx, float cy) {
    const Prefs* p = &app->prefs;
    float wy = io->MouseWheel, wx = io->MouseWheelH;
    float zs = p->invert_zoom ? -1.0f : 1.0f;
    // Zoom at the mouse with Zoom to Mouse Position, else at the middle of the editor (Blender's View2D).
    float zx = p->zoom_to_mouse ? mx : cx, zy = p->zoom_to_mouse ? my : cy;
    if (wy != 0.0f || wx != 0.0f) {
        PlatformWheel kind = platform_last_wheel();
        float step = 40.0f * app->ui_scale; // pixels per wheel notch
        if (kind == PLATFORM_WHEEL_PINCH) {
            zoom_at(app, t, t->zoom * powf(1.15f, wy * zs), mx, my);
        } else if (kind == PLATFORM_WHEEL_TOUCHPAD && !io->KeyCtrl) { // two fingers pan (Blender's TRACKPADPAN)
            pan_px(t, wx * step * 1.5f, wy * step * 1.5f);
        } else if (io->KeyCtrl) { // Ctrl+wheel: sideways (view2d.scroll_left / right)
            pan_px(t, (wy != 0.0f ? wy : wx) * step, 0.0f);
        } else if (io->KeyShift) { // Shift+wheel: up and down
            pan_px(t, 0.0f, (wy != 0.0f ? wy : wx) * step);
        } else if (wy == 0.0f) { // a horizontal wheel
            pan_px(t, wx * step, 0.0f);
        } else {
            zoom_at(app, t, t->zoom * powf(1.15f, wy * zs), zx, zy);
        }
    }
}

// --- Node operations ---------------------------------------------------------------------------------------------

static void delete_selected(App* app, NodeTree* t) {
    bool any = false;
    for (int i = t->node_count - 1; i >= 0; i--)
        if (t->nodes[i].selected) {
            nodetree_remove_node(t, i);
            any = true;
        }
    if (any) undo_push(app, N_("Excluir nodes"));
}

// Shift+D (Blender's node.duplicate_move): the copies sit on the originals and the move follows. keep_inputs
// (Ctrl+Shift+D, duplicate_move_keep_inputs): links from nodes left out into the copies are made too. Links between
// duplicated nodes are duplicated. The undo step comes with the move (begin_grab).
static bool duplicate_selected(NodeTree* t, bool keep_inputs) {
    int count = t->node_count;
    int map[NT_MAX_NODES];
    bool any = false;
    for (int i = 0; i < count; i++) {
        map[i] = -1;
        if (!t->nodes[i].selected || t->node_count >= NT_MAX_NODES) continue;
        t->nodes[t->node_count] = t->nodes[i];
        map[i] = t->node_count++;
        t->nodes[i].selected = false;
        any = true;
    }
    int nl = t->link_count;
    for (int l = 0; l < nl; l++) {
        NodeLink k = t->links[l];
        if (k.from >= count || k.to >= count || map[k.to] < 0) continue;
        if (map[k.from] >= 0) nodetree_link(t, map[k.from], k.from_sock, map[k.to], k.to_sock);
        else if (keep_inputs) nodetree_link(t, k.from, k.from_sock, map[k.to], k.to_sock);
    }
    for (int i = 0; i < count; i++)
        if (map[i] >= 0) t->active = map[i];
    return any;
}

static void begin_grab(NodeTree* t, float mx, float my) {
    s_ed.mode = DRAG_GRAB;
    s_ed.start_x = mx;
    s_ed.start_y = my;
    s_ed.moved = false;
    s_ed.grab_label = N_("Mover nodes");
    s_ed.grab_push_on_cancel = false;
    for (int i = 0; i < t->node_count; i++) {
        s_ed.grab_ox[i] = t->nodes[i].x;
        s_ed.grab_oy[i] = t->nodes[i].y;
    }
}

// Shift+D / Ctrl+Shift+D: the copies, then the move (Esc cancels the move only; one undo step either way).
static void duplicate_and_grab(App* app, NodeTree* t, bool keep_inputs, float mx, float my) {
    (void)app;
    if (!duplicate_selected(t, keep_inputs)) return;
    begin_grab(t, mx, my);
    s_ed.grab_label = N_("Duplicar nodes");
    s_ed.grab_push_on_cancel = true;
}

// Ctrl+V (Blender's node.clipboard_paste): the copied nodes centered at the mouse, selected.
static void paste_nodes(App* app, NodeTree* t, float mx, float my) {
    int n = clipboard_nodes_paste(t, ex(t, mx), ey(t, my));
    if (!n) {
        app_set_status(app, "%s", clipboard_nodes_empty() ? TR("Nada copiado") : TR("O material está cheio"));
        return;
    }
    imagelib_sync(&app->scene);
    undo_push(app, N_("Colar nodes"));
    app_set_status(app, TR("%d node(s) colado(s)"), n);
}

// A node added from a search: selected, active, remembered in the search history (userpref.ini).
static int add_from_search(App* app, NodeTree* t, int type, float x, float y) {
    int ni = nodetree_add_node(t, type, x, y);
    if (ni < 0) {
        app_set_status(app, TR("Limite de %d nodes por material"), NT_MAX_NODES);
        return -1;
    }
    if (s_geo) geonode_after_add(t, ni); // a zone's Input brings its Output (M2d)
    select_only(t, ni);
    node_recent_push(app->prefs.node_recent, sizeof app->prefs.node_recent, type);
    app_prefs_changed(app);
    return ni;
}

static UiSearch s_search; // the Add menu's and the link search's field (one popup is open at a time)

// The tree drawn is the World's: its Add menu and searches offer the world's node types (world.h), else a material's.
static bool s_world;
static bool type_in_tree(int type) {
    if (s_tex) return texnode_type_supported(type);
    if (s_geo) return geonode_type_supported(type);
    if (s_crowd) return crowdnode_type_supported(type);
    return s_sim ? simnode_type_supported(type) : s_comp ? cmp_node_type_supported(type) : s_world ? node_type_in_world(type) : node_type_in_material(type);
}
// The node types this editor adds: the shader nodes, or the compositor's (its own and the shared shader ones).
#define EDITOR_DEFS_CAP (NODE_TYPE_COUNT + CMP_NODE_TYPE_COUNT + SIM_NODE_TYPE_COUNT + CROWD_NODE_TYPE_COUNT + 200)
static int editor_defs(const NodeDef** defs) {
    int n = s_tex     ? texnode_add_list(defs, EDITOR_DEFS_CAP)
            : s_geo     ? geonode_add_list(defs, EDITOR_DEFS_CAP)
            : s_crowd ? crowdnode_add_list(defs, EDITOR_DEFS_CAP)
            : s_sim ? simnode_add_list(defs, EDITOR_DEFS_CAP) : s_comp ? cmp_node_add_list(defs, EDITOR_DEFS_CAP) : node_def_list(defs, NODE_TYPE_COUNT),
        k = 0;
    for (int i = 0; i < n; i++)
        if (type_in_tree(defs[i]->type)) defs[k++] = defs[i];
    return k;
}
static bool editor_type_ok(int type) {
    if (s_tex) return texnode_type_supported(type);
    if (s_geo) return geonode_type_supported(type);
    if (s_crowd) return crowdnode_type_supported(type);
    return s_sim ? simnode_type_supported(type) : s_comp ? cmp_node_type_supported(type) : type < CMP_NODE_FIRST && type_in_tree(type);
}

// Search suggestions of the other editor's types left out (the history is shared).
static int editor_suggest(App* app, int end_type, bool from_output, const char* end_name, NodeSuggestion* sug) {
    NodeSuggestion all[NODE_SUGGESTIONS];
    int n = node_search_suggest(app->prefs.node_recent, end_type, from_output, end_name, all, NODE_SUGGESTIONS), k = 0;
    for (int i = 0; i < n; i++)
        if (editor_type_ok(all[i].type) && (!from_output || socket_linkable(&node_def(all[i].type)->in[all[i].sock])))
            sug[k++] = all[i];
    return k;
}

static void add_menu(App* app, NodeTree* t) {
    const NodeDef* defs[EDITOR_DEFS_CAP];
    int n = editor_defs(defs);
    // Typing searches every node type at once, as in Blender's Add menu; the recent ones come first.
    if (ui_search_begin(&s_search, TR("Buscar..."))) {
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < n; i++) {
                if ((node_recent_rank(app->prefs.node_recent, defs[i]->type) >= 0) != (pass == 0)) continue;
                char text[160];
                snprintf(text, sizeof text, "%s %s", TR(defs[i]->label), TR(node_category_label(defs[i]->category)));
                if (!ui_search_match(text, s_search.query) ||
                    !ui_search_item(&s_search, pass == 0 ? ICON_LOOP : ICON_NONE, TR(defs[i]->label),
                                    TR(node_category_label(defs[i]->category))))
                    continue;
                if (add_from_search(app, t, defs[i]->type, s_ed.add_x, s_ed.add_y) >= 0) undo_push(app, N_("Adicionar node"));
                igCloseCurrentPopup();
            }
        ui_search_end(&s_search);
        return;
    }
    ui_search_end(&s_search);
    // Nothing typed: the most recent nodes on top (Blender keeps its recent searches too), then the categories.
    NodeSuggestion sug[NODE_SUGGESTIONS];
    int ns = editor_suggest(app, -1, false, NULL, sug);
    for (int k = 0; k < ns; k++) {
        const NodeDef* d = node_def(sug[k].type);
        if (!type_in_tree(d->type)) continue;
        igPushID_Int(9000 + k);
        if (ui_menu_item_text(ICON_LOOP, TR(d->label), TR(node_category_label(d->category)), false,
                              t->node_count < NT_MAX_NODES) &&
            add_from_search(app, t, d->type, s_ed.add_x, s_ed.add_y) >= 0)
            undo_push(app, N_("Adicionar node"));
        igPopID();
    }
    if (ns) igSeparator();
    for (int c = 0; c < NODECAT_ALL_COUNT; c++) {
        bool any = false;
        for (int i = 0; i < n && !any; i++) any = defs[i]->category == c;
        if (!any || !igBeginMenu(TR(node_category_label(c)), true)) continue;
        for (int i = 0; i < n; i++) {
            if (defs[i]->category != c) continue;
            if (igMenuItem_Bool(TR(defs[i]->label), NULL, false, t->node_count < NT_MAX_NODES) &&
                add_from_search(app, t, defs[i]->type, s_ed.add_x, s_ed.add_y) >= 0)
                undo_push(app, N_("Adicionar node"));
        }
        igEndMenu();
    }
}

// --- Link drag search: a link dropped on empty canvas lists the sockets it can connect to ----------------------
// (Blender's link drag search). The chosen node is added at the drop point, already linked.

static struct {
    int from, from_sock; // dragged from an output (to < 0)
    int to, to_sock;     // or from an input, towards an output (from < 0)
    float x, y;          // editor position of the drop
    bool open;           // open the popup this frame
} s_link = { -1, 0, -1, 0, 0.0f, 0.0f, false };

// A value goes into any value input (converted); a shader only into a shader input.
static bool link_types_fit(int out_type, int in_type) { return (out_type == SOCK_SHADER) == (in_type == SOCK_SHADER); }

static void link_search_add(App* app, NodeTree* t, const NodeDef* d, int k) {
    bool from_output = s_link.from >= 0;
    float x = from_output ? s_link.x + 30.0f : s_link.x - d->width - 30.0f;
    int ni = add_from_search(app, t, d->type, x, s_link.y - HEADER - ROW);
    if (ni < 0) return;
    bool ok = from_output ? nodetree_link(t, s_link.from, s_link.from_sock, ni, k) : nodetree_link(t, ni, k, s_link.to, s_link.to_sock);
    if (!ok) app_set_status(app, "%s", TR("Ligação inválida"));
    undo_push(app, N_("Adicionar node"));
}

static void link_search_popup(App* app, NodeTree* t) {
    if (s_link.open && s_ed.owner == ui_current_area()) {
        igOpenPopup_Str("node_link_search", ImGuiPopupFlags_None);
        s_link.open = false;
    }
    if (!igBeginPopup("node_link_search", 0)) return;
    bool from_output = s_link.from >= 0;
    // The dragged end may have gone away (undo while the popup was open).
    int end = from_output ? s_link.from : s_link.to, end_sock = from_output ? s_link.from_sock : s_link.to_sock;
    const NodeDef* ed = end < t->node_count ? node_def(t->nodes[end].type) : NULL;
    if (!ed || end_sock >= (from_output ? ed->nout : ed->nin)) {
        igCloseCurrentPopup();
        igEndPopup();
        return;
    }
    const SocketDef* end_def = from_output ? &ed->out[end_sock] : &ed->in[end_sock];
    int end_type = end_def->type;
    bool typing = ui_search_begin(&s_search, TR("Buscar node e entrada..."));
    const NodeDef* defs[EDITOR_DEFS_CAP];
    int n = editor_defs(defs);
    // A long list (a value fits hundreds of inputs) scrolls; the field stays on top.
    igSetNextWindowSizeConstraints(V2(0, 0), V2(1e9f, igGetTextLineHeightWithSpacing() * 18.0f), NULL, NULL);
    igBeginChild_Str("##results", V2(igGetFontSize() * 20.0f, 0), ImGuiChildFlags_AutoResizeY, 0);
    if (!typing) { // nothing typed: 3 recent nodes that fit the link and 3 that fit it best
        NodeSuggestion sug[NODE_SUGGESTIONS];
        int ns = editor_suggest(app, end_type, from_output, end_def->name, sug);
        for (int k = 0; k < ns; k++) {
            const NodeDef* d = node_def(sug[k].type);
            if (!type_in_tree(d->type)) continue;
            const SocketDef* sd = from_output ? &d->in[sug[k].sock] : &d->out[sug[k].sock];
            if (sd->kind && end_def->kind && sd->kind != end_def->kind) continue;
            char label[160];
            snprintf(label, sizeof label, "%s > %s", TR(d->label), TR(sd->label));
            igPushID_Int(90000 + k);
            bool picked = ui_search_item(&s_search, sug[k].recent ? ICON_LOOP : ICON_EDITOR_NODE, label, NULL);
            igPopID();
            if (picked) {
                link_search_add(app, t, d, sug[k].sock);
                igCloseCurrentPopup();
            }
        }
        if (ns) igSeparator();
    }
    for (int pass = 0; pass < 2; pass++) // with a query, the recent nodes first
        for (int i = 0; i < n; i++) {
            const NodeDef* d = defs[i];
            if (typing && (node_recent_rank(app->prefs.node_recent, d->type) >= 0) != (pass == 0)) continue;
            if (!typing && pass == 0) continue;
            Node probe; // default state of the type: sockets a property hides (Mix data type) are not offered
            node_init(&probe, d->type);
            int count = from_output ? d->nin : d->nout;
            for (int k = 0; k < count; k++) {
                const SocketDef* sd = from_output ? &d->in[k] : &d->out[k];
                if (from_output ? !node_input_available(&probe, k) : !node_output_available(&probe, k)) continue;
                if (from_output && !socket_linkable(sd)) continue;
                if (!(from_output ? link_types_fit(end_type, sd->type) : link_types_fit(sd->type, end_type))) continue;
                if (sd->kind && end_def->kind && sd->kind != end_def->kind) continue; // simulation flows: the same kind
                char label[160];
                snprintf(label, sizeof label, "%s > %s", TR(d->label), TR(sd->label));
                if (typing && !ui_search_match(label, s_search.query)) continue;
                igPushID_Int(i * 64 + k);
                bool picked = ui_search_item(&s_search, ICON_NONE, label, NULL);
                igPopID();
                if (!picked) continue;
                link_search_add(app, t, d, k);
                igCloseCurrentPopup();
            }
        }
    igEndChild();
    ui_search_end(&s_search);
    igEndPopup();
}

// --- Node Wrangler -----------------------------------------------------------------------------------------------

static void nw_done(App* app, int count, const char* undo_label, const char* none_msg) {
    if (count > 0) undo_push(app, undo_label);
    else if (none_msg) app_set_status(app, "%s", TR(none_msg));
}

static void nw_merge_op(App* app, NodeTree* t, NwMergeMode mode, NwMergeType type) {
    nw_done(app, nw_merge(t, mode, type), N_("Juntar nodes"), N_("Nada para juntar: selecione nodes com saídas compatíveis"));
}

static void nw_principled_textures(App* app, NodeTree* t) {
    if (t->active < 0 || t->active >= t->node_count || t->nodes[t->active].type != NODE_BSDF_PRINCIPLED) {
        app_set_status(app, "%s", TR("Selecione um BSDF Principled (node ativo)"));
        return;
    }
    static char files[64][1024];
    int n = platform_file_dialog_multi(app->window, TR("Imagens"), image_extensions_filter(), files, 64);
    if (n <= 0) return;
    const char* paths[64];
    for (int i = 0; i < n; i++) paths[i] = files[i];
    int used = nw_principled_setup(t, paths, n);
    if (used <= 0) {
        app_set_status(app, "%s", TR("Nenhuma imagem combinou com as entradas pelo nome"));
        return;
    }
    imagelib_sync(&app->scene);
    undo_push(app, N_("Texturas do Principled"));
    app_set_status(app, TR("%d imagens ligadas ao BSDF Principled"), used);
}

// The side panel (N) of each Shader Editor area (ui_sidebar.c): the active node's name, label and settings.
static struct {
    int area;
    SidePanelState side;
    NodePreviewSettings previews; // the Options tab: node previews
} s_sides[32];

static int node_side_index(int area) {
    for (int i = 0; i < 32; i++)
        if (s_sides[i].area == area + 1) return i;
    for (int i = 0; i < 32; i++)
        if (!s_sides[i].area) {
            s_sides[i].area = area + 1;
            node_preview_settings_default(&s_sides[i].previews);
            return i;
        }
    return 31;
}

static SidePanelState* node_side(int area) { return &s_sides[node_side_index(area)].side; }
static NodePreviewSettings* node_previews(int area) { return &s_sides[node_side_index(area)].previews; }

// The Options tab: the node previews (Blender keeps them in the editor's overlays).
static void side_options_tab(App* app) {
    NodePreviewSettings* p = node_previews(ui_current_area());
    igSeparatorText(TR("Prévias dos nodes"));
    igCheckbox(TR("Mostrar prévias"), &p->on);
    igSetItemTooltip(TR("Cada node mostra uma miniatura da sua saída acima dele (feita em segundo plano)"));
    igBeginDisabled(!p->on);
    static const char* const shapes[] = { N_("Esfera"), N_("Plano") };
    igSetNextItemWidth(-1);
    if (igBeginCombo("##pvshape", TR(shapes[p->shape == NODE_PREVIEW_PLANE]), 0)) {
        for (int i = 0; i < 2; i++)
            if (igSelectable_Bool(TR(shapes[i]), p->shape == i, 0, V2(0, 0))) p->shape = i;
        igEndCombo();
    }
    igSetItemTooltip(TR("Forma das prévias dos shaders de superfície. Texturas, cores e valores são imagens planas, os shaders de volume uma caixa e os nodes do Mundo um panorama"));
    igSetNextItemWidth(-1);
    ui_next_limits(UI_HARD_RANGE); // the preview's image
    ui_slider_int("##pvsize", &p->size, NODE_PREVIEW_MIN, NODE_PREVIEW_MAX, TR("Tamanho %d px"));
    int running = node_preview_jobs_running();
    if (running) igTextDisabled(TR("Fazendo %d prévia(s)..."), running);
    igEndDisabled();
    (void)app;
}

static void side_node_tab(App* app, NodeTree* t) {
    if (!t || t->active < 0 || t->active >= t->node_count) {
        igTextDisabled("%s", TR("Nenhum node ativo: clique num node."));
        return;
    }
    Node* nd = &t->nodes[t->active];
    const NodeDef* d = node_def(nd->type);
    igSeparatorText(TR(d->label));
    char label[NODE_LABEL_LEN];
    snprintf(label, sizeof label, "%s", nd->label);
    if (ui_prop_text(TR("Rótulo"), label, sizeof label)) {
        snprintf(nd->label, sizeof nd->label, "%s", label);
        undo_push(app, N_("Renomear node"));
    }
    igSeparatorText(TR("Propriedades"));
    ui_node_settings(app, t, t->active);
}

// Keys of the KMC_NODE context (the mouse is over this canvas).
static void arrange_nodes(App* app, NodeTree* t, bool selected);
static void tidy_nodes(App* app, NodeTree* t, NodeTidy op);

static void node_keys(App* app, NodeTree* t, float mx, float my, float cw, float ch) {
    if (input_action(app, KM_NODE_SIDEBAR)) {
        SidePanelState* sp = node_side(ui_current_area());
        sp->open = !sp->open;
    }
    if (input_action(app, KM_NODE_ADD)) {
        s_ed.add_x = ex(t, mx);
        s_ed.add_y = ey(t, my);
        s_ed.open_add = true;
    }
    if (input_action(app, KM_NODE_SELECT_ALL)) {
        bool all = true;
        for (int i = 0; i < t->node_count; i++) all = all && t->nodes[i].selected;
        for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = !all;
    }
    if (input_action(app, KM_NODE_DESELECT_ALL))
        for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = false;
    if (input_action(app, KM_NODE_DELETE)) delete_selected(app, t);
    if (input_action(app, KM_NODE_DELETE_RECONNECT)) nw_done(app, nw_delete_reconnect(t), N_("Excluir e religar"), NULL);
    if (input_action(app, KM_NODE_DUPLICATE)) duplicate_and_grab(app, t, false, mx, my);
    if (input_action(app, KM_NODE_DUPLICATE_KEEP_INPUTS)) duplicate_and_grab(app, t, true, mx, my);
    if (input_action(app, KM_NODE_COPY)) {
        int n = clipboard_nodes_copy(t);
        if (n) app_set_status(app, TR("%d node(s) copiado(s)"), n);
    }
    if (input_action(app, KM_NODE_PASTE)) paste_nodes(app, t, mx, my);
    if (input_action(app, KM_NODE_GRAB)) begin_grab(t, mx, my);
    if (input_action(app, KM_NODE_FRAME_ALL)) frame_nodes(t, cw, ch, false);
    if (input_action(app, KM_NODE_FRAME_SELECTED)) frame_nodes(t, cw, ch, true);
    if (input_action(app, KM_NODE_ZOOM_IN)) zoom_at(app, t, t->zoom * 1.25f, s_origin_x + cw * 0.5f, s_origin_y + ch * 0.5f);
    if (input_action(app, KM_NODE_ZOOM_OUT)) zoom_at(app, t, t->zoom / 1.25f, s_origin_x + cw * 0.5f, s_origin_y + ch * 0.5f);
    // Organizing (node_layout.h)
    if (input_action(app, KM_NODE_ARRANGE_ALL)) arrange_nodes(app, t, false);
    if (input_action(app, KM_NODE_ARRANGE_SELECTED)) arrange_nodes(app, t, true);
    if (input_action(app, KM_NODE_ALIGN_ROW)) tidy_nodes(app, t, NODE_TIDY_ROW);
    if (input_action(app, KM_NODE_ALIGN_COLUMN)) tidy_nodes(app, t, NODE_TIDY_COLUMN);
    if (input_action(app, KM_NODE_DISTRIBUTE_X)) tidy_nodes(app, t, NODE_TIDY_DISTRIBUTE_X);
    if (input_action(app, KM_NODE_DISTRIBUTE_Y)) tidy_nodes(app, t, NODE_TIDY_DISTRIBUTE_Y);
    if (input_action(app, KM_NODE_STACK)) tidy_nodes(app, t, NODE_TIDY_STACK);
    // Node Wrangler
    if (input_action(app, KM_NW_MENU)) s_ed.open_nw = true;
    if (!s_comp && !s_sim && !s_crowd && !s_geo && !s_tex && input_action(app, KM_NW_TEXTURE_SETUP))
        nw_done(app, nw_add_texture_setup(t), N_("Textura com mapeamento"), N_("Selecione nodes com uma entrada livre"));
    if (!s_comp && !s_sim && !s_crowd && !s_geo && !s_tex && input_action(app, KM_NW_PRINCIPLED_SETUP)) nw_principled_textures(app, t);
    static const struct {
        int action;
        NwMergeMode mode;
        NwMergeType type;
    } merges[] = {
        { KM_NW_MERGE_MIX, NW_MERGE_MIX, NW_MERGE_AUTO },
        { KM_NW_MERGE_ADD, NW_MERGE_ADD, NW_MERGE_AUTO },
        { KM_NW_MERGE_MULTIPLY, NW_MERGE_MULTIPLY, NW_MERGE_AUTO },
        { KM_NW_MERGE_SUBTRACT, NW_MERGE_SUBTRACT, NW_MERGE_AUTO },
        { KM_NW_MERGE_DIVIDE, NW_MERGE_DIVIDE, NW_MERGE_AUTO },
        { KM_NW_MERGE_LESS, NW_MERGE_LESS_THAN, NW_MERGE_MATH },
        { KM_NW_MERGE_GREATER, NW_MERGE_GREATER_THAN, NW_MERGE_MATH },
        { KM_NW_MERGE_COLOR_MIX, NW_MERGE_MIX, NW_MERGE_COLOR },
        { KM_NW_MERGE_COLOR_ADD, NW_MERGE_ADD, NW_MERGE_COLOR },
        { KM_NW_MERGE_COLOR_MULTIPLY, NW_MERGE_MULTIPLY, NW_MERGE_COLOR },
        { KM_NW_MERGE_COLOR_SUBTRACT, NW_MERGE_SUBTRACT, NW_MERGE_COLOR },
        { KM_NW_MERGE_COLOR_DIVIDE, NW_MERGE_DIVIDE, NW_MERGE_COLOR },
        { KM_NW_MERGE_MATH_ADD, NW_MERGE_ADD, NW_MERGE_MATH },
        { KM_NW_MERGE_MATH_MULTIPLY, NW_MERGE_MULTIPLY, NW_MERGE_MATH },
        { KM_NW_MERGE_MATH_SUBTRACT, NW_MERGE_SUBTRACT, NW_MERGE_MATH },
        { KM_NW_MERGE_MATH_DIVIDE, NW_MERGE_DIVIDE, NW_MERGE_MATH },
        { KM_NW_MERGE_MATH_LESS, NW_MERGE_LESS_THAN, NW_MERGE_MATH },
        { KM_NW_MERGE_MATH_GREATER, NW_MERGE_GREATER_THAN, NW_MERGE_MATH },
    };
    for (size_t k = 0; k < sizeof merges / sizeof merges[0]; k++)
        if (input_action(app, merges[k].action)) nw_merge_op(app, t, merges[k].mode, merges[k].type);
    if (input_action(app, KM_NW_SWAP_LINKS))
        nw_done(app, nw_swap_links(t), N_("Trocar ligações"), N_("Nada para trocar"));
    if (input_action(app, KM_NW_DETACH_OUTPUTS) && nw_detach_outputs(t) > 0) {
        undo_push(app, N_("Separar saídas"));
        begin_grab(t, mx, my);
    }
    if (input_action(app, KM_NW_DELETE_UNUSED)) nw_done(app, nw_delete_unused(t), N_("Excluir nodes sem uso"), N_("Nenhum node sem uso"));
    if (input_action(app, KM_NW_LINK_ACTIVE)) nw_done(app, nw_link_active_to_selected(t, false), N_("Ligar ativo aos selecionados"), NULL);
    if (input_action(app, KM_NW_LINK_ACTIVE_REPLACE))
        nw_done(app, nw_link_active_to_selected(t, true), N_("Ligar ativo aos selecionados"), NULL);
    if (input_action(app, KM_NW_FACTOR_DOWN)) nw_done(app, nw_change_factor(t, -0.1f, false, 0), N_("Fator da mistura"), NULL);
    if (input_action(app, KM_NW_FACTOR_UP)) nw_done(app, nw_change_factor(t, 0.1f, false, 0), N_("Fator da mistura"), NULL);
    if (input_action(app, KM_NW_FACTOR_DOWN_FINE)) nw_done(app, nw_change_factor(t, -0.01f, false, 0), N_("Fator da mistura"), NULL);
    if (input_action(app, KM_NW_FACTOR_UP_FINE)) nw_done(app, nw_change_factor(t, 0.01f, false, 0), N_("Fator da mistura"), NULL);
    if (input_action(app, KM_NW_FACTOR_ZERO)) nw_done(app, nw_change_factor(t, 0, true, 0.0f), N_("Fator da mistura"), NULL);
    if (input_action(app, KM_NW_FACTOR_ONE)) nw_done(app, nw_change_factor(t, 0, true, 1.0f), N_("Fator da mistura"), NULL);
    if (input_action(app, KM_NW_CLEAR_LABEL)) nw_done(app, nw_clear_labels(t), N_("Limpar rótulos"), NULL);
    if (input_action(app, KM_NW_RESET_NODES)) nw_done(app, nw_reset_nodes(t), N_("Restaurar nodes"), NULL);
}

// The Node Wrangler menu (Shift+W, and the header's Node menu): every operator with its shortcut.
static void nw_menu_items(App* app, NodeTree* t, float mx, float my) {
    if (!s_comp && !s_geo && !s_tex && ui_menu_item(ICON_NONE, TR("Textura com mapeamento"), KM_NW_TEXTURE_SETUP, false, true))
        nw_done(app, nw_add_texture_setup(t), N_("Textura com mapeamento"), N_("Selecione nodes com uma entrada livre"));
    if (!s_comp && !s_geo && !s_tex && ui_menu_item(ICON_NONE, TR("Texturas do Principled..."), KM_NW_PRINCIPLED_SETUP, false, true))
        nw_principled_textures(app, t);
    if (igBeginMenu(TR("Juntar nodes"), true)) {
        if (ui_menu_item(ICON_NONE, TR("Automático (mistura)"), KM_NW_MERGE_MIX, false, true)) nw_merge_op(app, t, NW_MERGE_MIX, NW_MERGE_AUTO);
        if (ui_menu_item(ICON_NONE, TR("Somar"), KM_NW_MERGE_ADD, false, true)) nw_merge_op(app, t, NW_MERGE_ADD, NW_MERGE_AUTO);
        if (ui_menu_item(ICON_NONE, TR("Multiplicar"), KM_NW_MERGE_MULTIPLY, false, true)) nw_merge_op(app, t, NW_MERGE_MULTIPLY, NW_MERGE_AUTO);
        if (ui_menu_item(ICON_NONE, TR("Subtrair"), KM_NW_MERGE_SUBTRACT, false, true)) nw_merge_op(app, t, NW_MERGE_SUBTRACT, NW_MERGE_AUTO);
        if (ui_menu_item(ICON_NONE, TR("Dividir"), KM_NW_MERGE_DIVIDE, false, true)) nw_merge_op(app, t, NW_MERGE_DIVIDE, NW_MERGE_AUTO);
        if (ui_menu_item(ICON_NONE, TR("Menor que"), KM_NW_MERGE_MATH_LESS, false, true)) nw_merge_op(app, t, NW_MERGE_LESS_THAN, NW_MERGE_MATH);
        if (ui_menu_item(ICON_NONE, TR("Maior que"), KM_NW_MERGE_MATH_GREATER, false, true)) nw_merge_op(app, t, NW_MERGE_GREATER_THAN, NW_MERGE_MATH);
        igEndMenu();
    }
    if (ui_menu_item(ICON_NONE, TR("Trocar ligações"), KM_NW_SWAP_LINKS, false, true))
        nw_done(app, nw_swap_links(t), N_("Trocar ligações"), N_("Nada para trocar"));
    if (ui_menu_item(ICON_NONE, TR("Separar saídas"), KM_NW_DETACH_OUTPUTS, false, true) && nw_detach_outputs(t) > 0) {
        undo_push(app, N_("Separar saídas"));
        begin_grab(t, mx, my);
    }
    if (ui_menu_item(ICON_NONE, TR("Ligar ativo aos selecionados"), KM_NW_LINK_ACTIVE, false, true))
        nw_done(app, nw_link_active_to_selected(t, false), N_("Ligar ativo aos selecionados"), NULL);
    if (ui_menu_item(ICON_NONE, TR("Excluir nodes sem uso"), KM_NW_DELETE_UNUSED, false, true))
        nw_done(app, nw_delete_unused(t), N_("Excluir nodes sem uso"), N_("Nenhum node sem uso"));
    if (ui_menu_item(ICON_NONE, TR("Limpar rótulos"), KM_NW_CLEAR_LABEL, false, true)) nw_done(app, nw_clear_labels(t), N_("Limpar rótulos"), NULL);
    if (ui_menu_item(ICON_NONE, TR("Restaurar nodes"), KM_NW_RESET_NODES, false, true)) nw_done(app, nw_reset_nodes(t), N_("Restaurar nodes"), NULL);
    igSeparator();
    igTextDisabled("%s", TR("Ctrl+Shift+clique: pré-visualizar o node"));
    igTextDisabled("%s", TR("Alt+arrastar com o direito: ligar dois nodes"));
    igTextDisabled("%s", TR("Ctrl+Shift+arrastar com o direito: misturar dois nodes"));
}

// Lazy Connect with the socket menu: the output of the first node, then the input of the second.
static struct {
    int a, b, out; // out < 0: choosing the output
    bool open;
} s_lazy = { -1, -1, -1, false };

static void lazy_menu_popup(App* app, NodeTree* t) {
    if (s_lazy.open && s_ed.owner == ui_current_area()) {
        igOpenPopup_Str("nw_lazy_sockets", ImGuiPopupFlags_None);
        s_lazy.open = false;
    }
    if (!igBeginPopup("nw_lazy_sockets", 0)) return;
    if (s_lazy.a < 0 || s_lazy.b < 0 || s_lazy.a >= t->node_count || s_lazy.b >= t->node_count) {
        igCloseCurrentPopup();
        igEndPopup();
        return;
    }
    const Node *na = &t->nodes[s_lazy.a], *nb = &t->nodes[s_lazy.b];
    const NodeDef *da = node_def(na->type), *db = node_def(nb->type);
    if (s_lazy.out < 0) {
        igSeparatorText(TR("Da saída"));
        for (int o = 0; o < da->nout; o++) {
            if (!node_output_available(na, o)) continue;
            igPushID_Int(o);
            if (igSelectable_Bool(TR(da->out[o].label), false, ImGuiSelectableFlags_NoAutoClosePopups, V2(0, 0))) s_lazy.out = o;
            igPopID();
        }
    } else {
        igSeparatorText(TR("Para a entrada"));
        for (int i = 0; i < db->nin; i++) {
            if (!node_input_available(nb, i)) continue;
            igPushID_Int(100 + i);
            if (igSelectable_Bool(TR(db->in[i].label), false, 0, V2(0, 0))) {
                if (nodetree_link(t, s_lazy.a, s_lazy.out, s_lazy.b, i)) undo_push(app, N_("Ligar nodes"));
                else app_set_status(app, "%s", TR("Ligação inválida"));
            }
            igPopID();
        }
    }
    igEndPopup();
}

static void lazy_finish(App* app, NodeTree* t, int b) {
    int a = s_ed.lazy_from;
    if (a < 0 || b < 0 || a == b || a >= t->node_count) return;
    if (s_ed.lazy == LAZY_MIX) {
        nw_done(app, nw_lazy_mix(t, a, b), N_("Misturar nodes"), N_("Nada para misturar"));
    } else if (s_ed.lazy == LAZY_CONNECT) {
        nw_done(app, nw_lazy_connect(t, a, b), N_("Ligar nodes"), N_("Ligação inválida"));
    } else { // the menu: the output first when there are several, then the input
        const Node* na = &t->nodes[a];
        int outs = 0, only = -1;
        for (int o = 0; o < node_def(na->type)->nout; o++)
            if (node_output_available(na, o)) {
                outs++;
                only = o;
            }
        if (!outs || !node_def(t->nodes[b].type)->nin) return;
        s_lazy.a = a;
        s_lazy.b = b;
        s_lazy.out = outs == 1 ? only : -1;
        s_lazy.open = true;
    }
}

// --- Organizing the nodes (node_layout.h): the whole graph or the selection, and the keys that tidy the selection ----

static float s_canvas_w, s_canvas_h; // the canvas of the area being drawn (header menus frame it)

static void layout_sizes(NodeTree* t, NodeLayoutSizes* ls) {
    bool previews = node_previews(ui_current_area())->on;
    for (int i = 0; i < t->node_count; i++) {
        const NodeDef* d = node_def(t->nodes[i].type);
        ls->w[i] = d ? d->width : 140.0f;
        ls->h[i] = node_height(t, i);
        // its preview above it (a square as wide as the node), as frame_nodes counts it
        ls->top[i] = previews && t->nodes[i].type < CMP_NODE_FIRST && node_preview_socket(&t->nodes[i]) >= 0 ? ls->w[i] + 6.0f : 0.0f;
    }
}

static NodeLayoutSizes s_layout_sizes; // big: not on the stack

static void arrange_nodes(App* app, NodeTree* t, bool selected) {
    layout_sizes(t, &s_layout_sizes);
    int n = node_layout_arrange(t, &s_layout_sizes, selected);
    if (n > 0) {
        undo_push(app, selected ? N_("Organizar os nodes selecionados") : N_("Organizar o gráfico"));
        app_set_status(app, TR("%d node(s) organizado(s)"), n);
        if (s_canvas_w > 0.0f && !selected) frame_nodes(t, s_canvas_w, s_canvas_h, false);
    } else {
        app_set_status(app, "%s", selected ? TR("Selecione os nodes para organizar") : TR("O gráfico já está organizado"));
    }
}

static void tidy_nodes(App* app, NodeTree* t, NodeTidy op) {
    static const char* const labels[] = { N_("Alinhar nodes em linha"), N_("Alinhar nodes em coluna"), N_("Distribuir nodes na horizontal"),
                                          N_("Distribuir nodes na vertical"), N_("Encostar nodes") };
    layout_sizes(t, &s_layout_sizes);
    int n = node_layout_tidy(t, &s_layout_sizes, op);
    nw_done(app, n, labels[op], N_("Selecione dois nodes ou mais"));
}

// The Organize menu (the header button's arrow and Node > Organizar): every operator with its shortcut.
static void arrange_menu_items(App* app, NodeTree* t) {
    int sel = 0;
    for (int i = 0; i < t->node_count; i++) sel += t->nodes[i].selected;
    if (ui_menu_item(ICON_EDITOR_NODE, TR("Organizar o gráfico"), KM_NODE_ARRANGE_ALL, false, t->node_count > 1)) arrange_nodes(app, t, false);
    if (ui_menu_item(ICON_NONE, TR("Organizar os selecionados"), KM_NODE_ARRANGE_SELECTED, false, sel > 1)) arrange_nodes(app, t, true);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Alinhar em linha"), KM_NODE_ALIGN_ROW, false, sel > 1)) tidy_nodes(app, t, NODE_TIDY_ROW);
    if (ui_menu_item(ICON_NONE, TR("Alinhar em coluna"), KM_NODE_ALIGN_COLUMN, false, sel > 1)) tidy_nodes(app, t, NODE_TIDY_COLUMN);
    if (ui_menu_item(ICON_NONE, TR("Distribuir na horizontal"), KM_NODE_DISTRIBUTE_X, false, sel > 2)) tidy_nodes(app, t, NODE_TIDY_DISTRIBUTE_X);
    if (ui_menu_item(ICON_NONE, TR("Distribuir na vertical"), KM_NODE_DISTRIBUTE_Y, false, sel > 2)) tidy_nodes(app, t, NODE_TIDY_DISTRIBUTE_Y);
    if (ui_menu_item(ICON_NONE, TR("Encostar uns nos outros"), KM_NODE_STACK, false, sel > 1)) tidy_nodes(app, t, NODE_TIDY_STACK);
}

// --- Header: menus, object, slot and material, like Blender's Shader Editor header ----------------------------------

static bool header_menu(const char* label, const char* id, bool enabled) {
    igAlignTextToFramePadding();
    igBeginDisabled(!enabled);
    bool open = igIsPopupOpen_Str(id, 0);
    if (igSelectable_Bool(label, open, ImGuiSelectableFlags_NoAutoClosePopups, V2(igCalcTextSize(label, NULL, true, -1).x, 0)))
        igOpenPopup_Str(id, ImGuiPopupFlags_None);
    igEndDisabled();
    igSetNextWindowPos(V2(igGetItemRectMin().x, igGetItemRectMax().y + 2), ImGuiCond_Appearing, V2(0, 0));
    bool shown = igBeginPopup(id, 0);
    return shown;
}


// Each Shader Editor area shows the active object's material or the World (Blender's shader_type Object / World).
static int s_mode_area[16], s_mode_count;
static bool s_mode_world[16];
static bool* world_mode_of_area(int area) {
    for (int i = 0; i < s_mode_count; i++)
        if (s_mode_area[i] == area) return &s_mode_world[i];
    int i = s_mode_count < 16 ? s_mode_count++ : 15;
    s_mode_area[i] = area;
    s_mode_world[i] = false;
    return &s_mode_world[i];
}
static bool s_hover_world; // the hovered Shader Editor shows the World (F2 renames its nodes)

// The editor button, the Shader Editor's Object / World type (world != NULL), then View, Add and Node.
static void header_menus(App* app, NodeTree* t, bool* world) {
    ui_editor_button(app);
    igSameLine(0, 8 * app->ui_scale);
    if (world) { // Object / World, as Blender's shader type
        igSetNextItemWidth(110 * app->ui_scale);
        if (igBeginCombo("##shtype", *world ? TR("Mundo") : TR("Objeto"), 0)) {
            if (igSelectable_Bool(TR("Objeto"), !*world, 0, V2(0, 0))) *world = false;
            if (igSelectable_Bool(TR("Mundo"), *world, 0, V2(0, 0))) *world = true;
            igEndCombo();
        }
        igSetItemTooltip(TR("Tipo de shader: o material do objeto ativo ou o mundo da cena"));
        igSameLine(0, 8 * app->ui_scale);
    }
    // View, Add and Node as header menus (igBeginMenu outside a menu bar spans the whole line).
    if (header_menu(TR("Exibir"), "node_header_view", t != NULL)) {
        if (t) {
            if (ui_menu_item(ICON_NONE, TR("Enquadrar tudo"), KM_NODE_FRAME_ALL, false, t->node_count > 0))
                frame_nodes(t, s_canvas_w, s_canvas_h, false);
            if (ui_menu_item(ICON_NONE, TR("Enquadrar seleção"), KM_NODE_FRAME_SELECTED, false, t->node_count > 0))
                frame_nodes(t, s_canvas_w, s_canvas_h, true);
            igSeparator();
            if (ui_menu_item(ICON_NONE, TR("Aproximar"), KM_NODE_ZOOM_IN, false, true))
                zoom_at(app, t, t->zoom * 1.25f, s_origin_x + s_canvas_w * 0.5f, s_origin_y + s_canvas_h * 0.5f);
            if (ui_menu_item(ICON_NONE, TR("Afastar"), KM_NODE_ZOOM_OUT, false, true))
                zoom_at(app, t, t->zoom / 1.25f, s_origin_x + s_canvas_w * 0.5f, s_origin_y + s_canvas_h * 0.5f);
        }
        igEndPopup();
    }
    igSameLine(0, 12 * app->ui_scale);
    if (header_menu(TR("Adicionar"), "node_header_add", t != NULL)) {
        if (t) {
            s_ed.add_x = t->view_x + 60.0f;
            s_ed.add_y = t->view_y + 60.0f;
            add_menu(app, t);
        }
        igEndPopup();
    }
    igSameLine(0, 12 * app->ui_scale);
    if (header_menu(TR("Node"), "node_header_node", t != NULL)) {
        if (t) {
            ImVec2_c mp = igGetIO_Nil()->MousePos;
            if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_NODE_DUPLICATE, false, true))
                duplicate_and_grab(app, t, false, mp.x, mp.y);
            if (ui_menu_item(ICON_NONE, TR("Duplicar mantendo as entradas"), KM_NODE_DUPLICATE_KEEP_INPUTS, false, true))
                duplicate_and_grab(app, t, true, mp.x, mp.y);
            if (ui_menu_item(ICON_NONE, TR("Copiar"), KM_NODE_COPY, false, true)) clipboard_nodes_copy(t);
            if (ui_menu_item(ICON_NONE, TR("Colar"), KM_NODE_PASTE, false, !clipboard_nodes_empty()))
                paste_nodes(app, t, s_origin_x + s_canvas_w * 0.5f, s_origin_y + s_canvas_h * 0.5f);
            if (ui_menu_item(ICON_NONE, TR("Excluir"), KM_NODE_DELETE, false, true)) delete_selected(app, t);
            if (ui_menu_item(ICON_NONE, TR("Excluir e religar"), KM_NODE_DELETE_RECONNECT, false, true))
                nw_done(app, nw_delete_reconnect(t), N_("Excluir e religar"), NULL);
            igSeparator();
            if (igBeginMenu(TR("Organizar"), t->node_count > 1)) {
                arrange_menu_items(app, t);
                igEndMenu();
            }
            if (igBeginMenu("Node Wrangler", true)) {
                nw_menu_items(app, t, s_origin_x + s_canvas_w * 0.5f, s_origin_y + s_canvas_h * 0.5f);
                igEndMenu();
            }
        }
        igEndPopup();
    }
    // Organize: one click arranges the whole graph legibly; the arrow beside it lists the tidying of the selection
    igSameLine(0, 12 * app->ui_scale);
    igBeginDisabled(!t || t->node_count < 2);
    if (ui_button(TR("Organizar"), ICON_EDITOR_NODE, 0) && t) arrange_nodes(app, t, false);
    igSetItemTooltip("%s (%s)", TR("Organiza o gráfico inteiro de forma legível: colunas pelas ligações, menos cruzamentos, sem nodes sobrepostos"),
                     ui_shortcut(app, KM_NODE_ARRANGE_ALL));
    igEndDisabled();
    igSameLine(0, 2 * app->ui_scale);
    if (header_menu("v##arrange", "node_header_arrange", t != NULL && t->node_count > 1)) {
        if (t) arrange_menu_items(app, t);
        igEndPopup();
    }
    igSameLine(0, 16);
}

static void editor_header(App* app, Object* o, int mat, bool* world) {
    Scene* s = &app->scene;
    if (*world) world_ensure_tree(&s->world, &s->render);
    header_menus(app, *world ? s->world.tree : mat >= 0 ? s->materials[mat].tree : NULL, world);
    // The menus stay on the left; object, slot and material are centered.
    static UiRow row;
    ui_row_center_begin(&row);
    if (*world) { // the World: its name
        ui_icon(ICON_WORLD, g_theme.icon_world);
        igSameLine(0, 4 * app->ui_scale);
        igSetNextItemWidth(180 * app->ui_scale);
        igInputText("##ne_wname", s->world.name, sizeof s->world.name, 0, NULL, NULL);
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Renomear mundo"));
        ui_row_center_end(&row);
        return;
    }
    if (!o || !object_has_material_slots(o)) {
        igTextDisabled(TR("Selecione um objeto de malha para editar o material."));
        ui_row_center_end(&row);
        return;
    }
    ui_icon(o->type == OBJ_CURVE ? ICON_CURVE : o->type == OBJ_HAIR ? ICON_HAIR : o->type == OBJ_VOLUME ? ICON_VOLUME : ICON_MESH, g_theme.icon);
    igSameLine(0, 4 * app->ui_scale);
    igAlignTextToFramePadding();
    igTextDisabled("%s", o->name);
    if (o->slot_count > 1) {
        igSameLine(0, 10);
        char items[TL_MAX_SLOTS][16];
        const char* ptrs[TL_MAX_SLOTS];
        for (int k = 0; k < o->slot_count; k++) {
            snprintf(items[k], sizeof items[k], TR("Slot %d"), k + 1);
            ptrs[k] = items[k];
        }
        igSetNextItemWidth(90 * app->ui_scale);
        igCombo_Str_arr("##slot", &o->active_slot, ptrs, o->slot_count, -1);
    }
    igSameLine(0, 10);
    ui_icon(ICON_MATERIAL, g_theme.icon);
    igSameLine(0, 4 * app->ui_scale);
    igSetNextItemWidth(180 * app->ui_scale);
    const char* cur = mat >= 0 ? s->materials[mat].name : TR("(nenhum)");
    if (igBeginCombo("##mat", cur, 0)) {
        for (int i = 0; i < s->material_count; i++)
            if (igSelectable_Bool(s->materials[i].name, i == mat, 0, V2(0, 0))) app_material_assign(app, i);
        igEndCombo();
    }
    igSameLine(0, 6);
    if (ui_button(mat >= 0 ? TR("Duplicar") : TR("Novo"), mat >= 0 ? ICON_DUPLICATE : ICON_ADD, 0)) app_material_new(app);
    igSameLine(0, 6);
    if (ui_button(TR("Biblioteca"), ICON_MATERIAL, 0)) ui_matlib_open(app, MATLIB_APPLY);
    igSetItemTooltip(TR("Materiais prontos com miniaturas e busca (metal, vidro, pele, toon...)"));
    ui_row_center_end(&row);
}

// --- Compositor: header, backdrop, Viewer ------------------------------------------------------------------------

static bool s_backdrop = true;      // the Viewer behind the nodes (Blender's Backdrop)
static float s_backdrop_zoom = 1.0f; // of the fitted size

// Ctrl+Shift+click in the compositor (Blender's node.link_viewer): the node's output to the Viewer (added when there is
// none); clicking the same node again goes to its next output.
static bool comp_link_viewer(NodeTree* t, int node) {
    const Node* nd = &t->nodes[node];
    if (nd->type == CMP_NODE_VIEWER || cmp_node_is_output(nd->type)) return false;
    const NodeDef* d = node_def(nd->type);
    if (d->nout <= 0) return false;
    int v = comp_active_viewer(t);
    if (v < 0) {
        v = nodetree_add_node(t, CMP_NODE_VIEWER, nd->x + d->width + 60.0f, nd->y);
        if (v < 0) return false;
    }
    int out = 0, l = nodetree_input_link(t, v, 0);
    if (l >= 0 && t->links[l].from == node) out = (t->links[l].from_sock + 1) % d->nout;
    for (int k = 0; k < d->nout && !node_output_available(&t->nodes[node], out); k++) out = (out + 1) % d->nout;
    nodetree_unlink_input(t, v, 0);
    return nodetree_link(t, node, out, v, 0);
}

static void draw_backdrop(App* app, ImDrawList* dl, float x0, float y0, float x1, float y1) {
    void* tex;
    int w, h;
    if (!s_backdrop || !app_comp_viewer(app, &tex, &w, &h) || w <= 0 || h <= 0) return;
    float k = fminf((x1 - x0) / (float)w, (y1 - y0) / (float)h) * s_backdrop_zoom;
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f, hw = (float)w * k * 0.5f, hh = (float)h * k * 0.5f;
    ImTextureRef_c ref;
    ref._TexData = NULL;
    ref._TexID = (ImTextureID)(uintptr_t)tex;
    ImDrawList_PushClipRect(dl, V2(x0, y0), V2(x1, y1), true);
    ImDrawList_AddImage(dl, ref, V2(cx - hw, cy - hh), V2(cx + hw, cy + hh), V2(0, 0), V2(1, 1), COL32(255, 255, 255, 255));
    ImDrawList_PopClipRect(dl);
}

// Blender's Compositor header: the menus, then Backdrop, Use Compositing and the evaluation's time.
static void comp_header(App* app, NodeTree* t) {
    Scene* s = &app->scene;
    header_menus(app, t, NULL);
    igSameLine(0, 16);
    static UiRow row;
    ui_row_center_begin(&row);
    if (!t) {
        if (ui_button(TR("Usar nodes"), ICON_COMPOSITOR, 0)) app_comp_new_tree(app);
        ui_row_center_end(&row);
        return;
    }
    if (igCheckbox(TR("Composição"), &s->use_compositing)) undo_push(app, N_("Usar composição"));
    igSetItemTooltip("%s", TR("O render (F12 e Ctrl+F12) passa pelos nodes de composição"));
    igSameLine(0, 12 * app->ui_scale);
    igCheckbox(TR("Fundo"), &s_backdrop);
    igSetItemTooltip("%s", TR("Mostrar o Visualizador atrás dos nodes"));
    if (s_backdrop) {
        igSameLine(0, 6 * app->ui_scale);
        igSetNextItemWidth(90 * app->ui_scale);
        ui_slider_float("##bdzoom", &s_backdrop_zoom, 0.1f, 4.0f, TR("Zoom %.2f"));
    }
    igSameLine(0, 12 * app->ui_scale);
    igAlignTextToFramePadding();
    if (app_comp_busy(app)) igTextDisabled("%s", TR("Calculando..."));
    else igTextDisabled(TR("%.1f ms"), app_comp_last_ms(app));
    ui_row_center_end(&row);
}

// --- Simulation nodes: header (the menus, Templates, Import from scene, the sync's state) -------------------------

static void sim_header(App* app, NodeTree* t) {
    header_menus(app, t, NULL);
    igSameLine(0, 12 * app->ui_scale);
    if (header_menu(TR("Templates"), "sim_header_templates", t != NULL)) {
        ui_simnodes_template_menu(app);
        igEndPopup();
    }
    igSameLine(0, 16);
    static UiRow row;
    ui_row_center_begin(&row);
    ui_simnodes_header_tools(app, t);
    ui_row_center_end(&row);
}

// --- Crowd nodes: header (the menus, Templates, the crowds' state) ----------------------------------------------

static void crowd_header(App* app, NodeTree* t) {
    header_menus(app, t, NULL);
    igSameLine(0, 12 * app->ui_scale);
    if (header_menu(TR("Templates"), "crowd_header_templates", t != NULL)) {
        ui_crowdnodes_template_menu(app);
        igEndPopup();
    }
    igSameLine(0, 16);
    static UiRow row;
    ui_row_center_begin(&row);
    ui_crowdnodes_header_tools(app, t);
    ui_row_center_end(&row);
}

// --- Geometry nodes: header (the menus, the object's modifier and its group) and the canvas without a group ----------

static void geo_header(App* app, NodeTree* t) {
    header_menus(app, t, NULL);
    igSameLine(0, 12 * app->ui_scale);
    ui_geonodes_header(app, t);
}

static void geo_empty(App* app, ImDrawList* dl, float x0, float y0, float x1, float y1) { ui_geonodes_empty(app, dl, x0, y0, x1, y1); }

// --- Texture graph (I33): header (the menus, the graph, its size, seed and export) and the canvas without a graph ----

static void tex_header(App* app, NodeTree* t) {
    header_menus(app, t, NULL);
    igSameLine(0, 12 * app->ui_scale);
    ui_texgraph_header(app, t);
}

// --- The editor ---------------------------------------------------------------------------------

// kind: 0 shader, 1 compositor, 2 simulation, 3 crowd (the crowd nodes go the simulation nodes' way: a scene tree),
// 4 geometry (the active object's Geometry Nodes modifier's group, geonodes.h), 5 the scene's active texture graph (texgraph.h)
static void editor_draw(App* app, float x, float y, float w, float h, int kind) {
    Scene* s = &app->scene;
    bool comp = kind == 1, crowd = kind == 3, geo = kind == 4, tex = kind == 5, sim = kind == 2 || crowd || geo || tex;
    s_comp = comp;
    s_sim = kind == 2;
    s_crowd = crowd;
    s_geo = geo;
    s_tex = tex;
    if (crowd) crowdtree_ensure(s); // the Crowd workspace always has its tree (empty: a hint on the canvas)
    else if (kind == 2) simtree_ensure(s); // the Simulation workspace always has its tree (empty: a hint on the canvas)
    NodeTree* own_tree = tex ? (texgraph_active(s) ? texgraph_active(s)->tree : NULL) : geo ? app_geonodes_tree(app, NULL) : crowd ? s->crowd_tree : s->sim_tree;
    ImGuiIO* io = igGetIO_Nil();
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                          ImGuiWindowFlags_NoBringToFrontOnFocus;
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * app->ui_scale, 4 * app->ui_scale));
    if (!ui_area_begin(tex ? TR("Grafo de texturas") : geo ? TR("Nodes de geometria") : crowd ? TR("Nodes de multidão") : sim ? TR("Nodes de simulação") : comp ? TR("Compositor") : TR("Editor de shader"),
                       tex ? "tex_graph_editor" : geo ? "geo_editor" : crowd ? "crowd_editor" : sim ? "sim_editor" : comp ? "comp_editor" : "node_editor", x, y, w, h,
                       wf | ImGuiWindowFlags_NoTitleBar)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
    int mat = o ? object_active_material(s, o) : -1;
    static bool no_world; // the Compositor never shows the World
    bool* world = comp || sim ? &no_world : world_mode_of_area(ui_current_area());
    if (!comp && !sim && app->shader_world_request) { // the World tab's "Edit in Shader Editor"
        *world = true;
        app->shader_world_request = false;
    }
    s_world = *world;
    if (tex) tex_header(app, own_tree);
    else if (geo) geo_header(app, own_tree);
    else if (crowd) crowd_header(app, own_tree);
    else if (sim) sim_header(app, own_tree);
    else if (comp) comp_header(app, s->comp_tree);
    else editor_header(app, o, mat, world);
    s_world = *world;

    ImVec2_c c0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 10 || avail.y < 10) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    s_canvas_w = avail.x;
    s_canvas_h = avail.y;
    igBeginChild_Str("##canvas", avail, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImDrawList* dl = igGetWindowDrawList();
    float cx0 = c0.x, cy0 = c0.y, cx1 = c0.x + avail.x, cy1 = c0.y + avail.y;
    ImDrawList_AddRectFilled(dl, V2(cx0, cy0), V2(cx1, cy1), g_theme.node_bg, 0, 0);
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                   io->MousePos.x >= cx0 && io->MousePos.x < cx1 && io->MousePos.y >= cy0 && io->MousePos.y < cy1;
    app->node_editor_hovered |= hovered;
    if (hovered) s_hover_world = *world;
    bool mine = s_ed.mode == DRAG_NONE || s_ed.owner == ui_current_area(); // the drag belongs to this area

    if (comp && !s->comp_tree) { // no compositing tree yet: Blender's Use Nodes
        const char* msg = TR("A cena não tem nodes de composição.");
        ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2((cx0 + cx1 - ts.x) * 0.5f, (cy0 + cy1) * 0.5f - ts.y * 2.0f), g_theme.text_dim, msg, NULL);
        const char* lab = TR("Usar nodes");
        float bw = igCalcTextSize(lab, NULL, false, -1).x + 40.0f * app->ui_scale;
        igSetCursorScreenPos(V2((cx0 + cx1 - bw) * 0.5f, (cy0 + cy1) * 0.5f));
        if (ui_button(lab, ICON_COMPOSITOR, bw)) app_comp_new_tree(app);
        igEndChild();
        ui_area_end();
        igPopStyleVar(1);
        s_ed.mode = DRAG_NONE;
        return;
    }
    if (tex && !own_tree) { // no graph yet: New
        ui_texgraph_empty(app, dl, cx0, cy0, cx1, cy1);
        igEndChild();
        ui_area_end();
        igPopStyleVar(1);
        s_ed.mode = DRAG_NONE;
        return;
    }
    if (geo && !own_tree) { // no group to edit: Blender's New of the Geometry Node Editor
        geo_empty(app, dl, cx0, cy0, cx1, cy1);
        igEndChild();
        ui_area_end();
        igPopStyleVar(1);
        s_ed.mode = DRAG_NONE;
        return;
    }
    if (sim && !own_tree) {
        igEndChild();
        ui_area_end();
        igPopStyleVar(1);
        s_ed.mode = DRAG_NONE;
        return;
    }
    if (!comp && !sim && (*world ? !s->world.tree : mat < 0)) {
        const char* msg = *world ? TR("Memória insuficiente.") : o && object_has_material_slots(o) ? TR("O objeto não tem material: clique em Novo.") : TR("Nenhum material.");
        ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2((cx0 + cx1 - ts.x) * 0.5f, (cy0 + cy1) * 0.5f), g_theme.text_dim, msg, NULL);
        igEndChild();
        ui_area_end();
        igPopStyleVar(1);
        s_ed.mode = DRAG_NONE;
        return;
    }
    NodeTree* t = sim ? own_tree : comp ? s->comp_tree : *world ? s->world.tree : s->materials[mat].tree;
    if (t->zoom <= 0.0f) t->zoom = 1.0f;
    s_origin_x = cx0;
    s_origin_y = cy0;
    s_zoom_px = t->zoom * app->ui_scale;
    float zp = s_zoom_px;
    float mx = io->MousePos.x, my = io->MousePos.y;
    if (!comp && !sim && !*world && hovered) { // image files dropped from Windows: Image Texture nodes (nw_drop_images)
        const char** dropped;
        int nd = app_assets_os_drop_peek(app, &dropped), images = 0;
        for (int i = 0; i < nd; i++) images += nw_is_image_file(dropped[i]);
        if (images > 0) {
            app_assets_os_drop_take(app, &dropped);
            int used = nw_drop_images(t, dropped, nd, ex(t, mx), ey(t, my));
            if (used > 0) {
                imagelib_sync(s);
                undo_push(app, N_("Soltar texturas"));
                app_set_status(app, TR("%d textura(s) no material"), used);
            }
        }
    }

    // Grid
    float step = 40.0f * zp;
    if (step > 6.0f) {
        float gx = fmodf((t->view_x * zp), step), gy = fmodf((t->view_y * zp), step);
        for (float gxx = cx0 - gx; gxx < cx1; gxx += step)
            ImDrawList_AddLine(dl, V2(gxx, cy0), V2(gxx, cy1), g_theme.node_grid, 1.0f);
        for (float gyy = cy0 - gy; gyy < cy1; gyy += step)
            ImDrawList_AddLine(dl, V2(cx0, gyy), V2(cx1, gyy), g_theme.node_grid, 1.0f);
    }
    if (comp) draw_backdrop(app, dl, cx0, cy0, cx1, cy1);
    if (comp && ui_crypto_pick_armed(app)) { // the Cryptomatte eyedropper: a click on the backdrop picks what is under it
        void* btex;
        int bw = 0, bh = 0;
        igSetMouseCursor(ImGuiMouseCursor_Hand);
        if (igIsKeyPressed_Bool(ImGuiKey_Escape, false) || igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
            ui_crypto_pick_cancel();
        } else if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && igIsWindowHovered(0) && !igIsAnyItemHovered() &&
                   s_backdrop && app_comp_viewer(app, &btex, &bw, &bh) && bw > 0 && bh > 0) {
            float k = fminf((cx1 - cx0) / (float)bw, (cy1 - cy0) / (float)bh) * s_backdrop_zoom;
            float bx = (cx0 + cx1) * 0.5f - (float)bw * k * 0.5f, by = (cy0 + cy1) * 0.5f - (float)bh * k * 0.5f;
            ImVec2_c mp = igGetIO_Nil()->MousePos;
            float u = (mp.x - bx) / ((float)bw * k), v = (mp.y - by) / ((float)bh * k);
            if (u >= 0.0f && u < 1.0f && v >= 0.0f && v < 1.0f) ui_crypto_pick_at(app, u, v, igGetIO_Nil()->KeyCtrl);
        }
    }
    if (crowd && t->node_count == 0) ui_crowdnodes_empty_hint(app, dl, cx0, cy0, cx1, cy1);
    else if (kind == 2 && t->node_count == 0) ui_simnodes_empty_hint(app, dl, cx0, cy0, cx1, cy1);
    int active_before = t->active;

    // Nodes (channel 1) above links (channel 0).
    igPushFont(NULL, ui_font_px(15.0f * zp)); // the nodes' text with their boxes (zp already has the UI scale)
    igPushStyleVar_Vec2(ImGuiStyleVar_FramePadding, V2(5.0f * zp, fmaxf((ROW * zp - igGetFontSize()) * 0.5f - 2.0f, 0.0f)));
    igPushStyleVar_Vec2(ImGuiStyleVar_ItemSpacing, V2(4.0f * zp, 2.0f * zp));
    igPushStyleVar_Float(ImGuiStyleVar_FrameRounding, 3.0f * zp);
    ImDrawList_ChannelsSplit(dl, 2);
    ImDrawList_ChannelsSetCurrent(dl, 1);
    for (int n = 0; n < t->node_count; n++)
        if (!(t->active == n)) draw_node(app, t, n, dl, zp);
    if (t->active >= 0 && t->active < t->node_count) draw_node(app, t, t->active, dl, zp); // active on top
    // Node previews (the Options tab): each node's image above it, as wide as the node, made in the background
    const NodePreviewSettings* pvs = node_previews(ui_current_area());
    if (pvs->on && !comp && !sim) { // shader trees only (the Compositor has its backdrop and Viewer)
        ImDrawList_ChannelsSetCurrent(dl, 0); // under the nodes (and the links): a preview never hides a node or its sockets
        int tree_id = *world ? -1 : mat;
        for (int n = 0; n < t->node_count; n++) {
            if (node_preview_socket(&t->nodes[n]) < 0) continue;
            const NodeGeom* g = &s_geom[n];
            float side = g->x1 - g->x0, gap = 4.0f * zp;
            if (g->x1 < cx0 || g->x0 > cx1 || g->y0 < cy0 || g->y0 - side - gap > cy1) continue; // off the canvas
            bool done;
            const TlImage* pim = node_preview_get(t, tree_id, n, pvs->shape, pvs->size, &done);
            ImVec2_c a = V2(g->x0, g->y0 - side - gap), b = V2(g->x1, g->y0 - gap);
            ImDrawList_AddRectFilled(dl, a, b, COL32(30, 30, 30, 200), 4.0f * zp, 0);
            VkDescriptorSet set = pim ? viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, pim, NULL, NULL) : VK_NULL_HANDLE;
            if (set) {
                ImTextureRef_c ref;
                ref._TexData = NULL;
                ref._TexID = (ImTextureID)(uintptr_t)set;
                ImDrawList_AddImage(dl, ref, a, b, V2(0, 1), V2(1, 0), COL32(255, 255, 255, 255)); // row 0 at the bottom
            }
            if (!done) { // being made: a small spinner in the corner
                float r = 5.0f * zp, ang = (float)igGetTime() * 6.0f;
                ImVec2_c c = V2(b.x - r * 1.8f, a.y + r * 1.8f);
                ImDrawList_PathArcTo(dl, c, r, ang, ang + 4.0f, 12);
                ImDrawList_PathStroke(dl, g_theme.text_dim, 1.5f * zp, 0);
            }
        }
        ImDrawList_ChannelsSetCurrent(dl, 1);
    }
    if (tex) { // I33: every node's image above it (as the material authoring tools show), and the big preview
        ImDrawList_ChannelsSetCurrent(dl, 0);
        for (int n = 0; n < t->node_count; n++) {
            const TlImage* pim = ui_texgraph_thumb(app, t, n);
            if (!pim) continue;
            const NodeGeom* g = &s_geom[n];
            float side = fminf(g->x1 - g->x0, 110.0f * zp), gap = 4.0f * zp;
            if (g->x1 < cx0 || g->x0 > cx1 || g->y0 < cy0 || g->y0 - side - gap > cy1) continue; // off the canvas
            ImVec2_c a = V2(g->x0, g->y0 - side - gap), b = V2(g->x0 + side, g->y0 - gap);
            ImDrawList_AddRectFilled(dl, a, b, COL32(30, 30, 30, 200), 4.0f * zp, 0);
            VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, pim, NULL, NULL);
            if (set) {
                ImTextureRef_c ref;
                ref._TexData = NULL;
                ref._TexID = (ImTextureID)(uintptr_t)set;
                ImDrawList_AddImage(dl, ref, a, b, V2(0, 1), V2(1, 0), COL32(255, 255, 255, 255)); // row 0 at the bottom
            }
        }
        ImDrawList_ChannelsSetCurrent(dl, 1);
        ui_texgraph_overlay(app, t, dl, cx0, cy0, cx1, cy1);
    }
    if (hovered && mine) { // F1 over a node opens its entry in the manual's node reference
        int hn = hit_node(t, mx, my);
        if (hn >= 0) ui_docs_hover_node(node_def(t->nodes[hn].type)->idname);
    }
    // A double-click on a node's header renames it (its label; F2 does the same for the active node).
    static int s_rename_node = -1;
    ImGuiID rename_key = igGetID_Str("##node_rename");
    if (hovered && mine && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left)) {
        for (int k = t->node_count; k >= 0; k--) {
            int n = k == t->node_count ? t->active : k; // the active node is on top
            if (n < 0 || n >= t->node_count) continue;
            const NodeGeom* g = &s_geom[n];
            if (mx < g->x0 || mx >= g->x1 || my < g->y0 || my >= g->y0 + HEADER * zp) continue;
            s_rename_node = n;
            const Node* nd = &t->nodes[n];
            ui_rename_start(rename_key, nd->label[0] ? nd->label : TR(node_def(nd->type)->label), g->x0, g->y0, g->x1 - g->x0);
            break;
        }
    }
    char new_label[NODE_LABEL_LEN];
    if (s_rename_node >= 0 && s_rename_node < t->node_count && ui_rename_field(rename_key, new_label, sizeof new_label)) {
        RenameTarget rt = { RENAME_NODE, s_rename_node, NULL,
                            tex ? RENAME_TEX_TREE : geo ? RENAME_GEO_TREE : crowd ? RENAME_CROWD_TREE : sim ? RENAME_SIM_TREE : comp ? RENAME_COMP_TREE : *world ? RENAME_WORLD_TREE : mat, "" };
        app_rename_apply(app, &rt, new_label);
    }
    ImDrawList_ChannelsSetCurrent(dl, 0);
    for (int l = 0; l < t->link_count; l++) {
        const NodeLink* k = &t->links[l];
        if (s_ed.mode == DRAG_LINK && s_ed.relinking && k->to == s_ed.to && k->to_sock == s_ed.to_sock && k->from == s_ed.from &&
            k->from_sock == s_ed.from_sock)
            continue;
        const NodeDef* fd = node_def(t->nodes[k->from].type);
        bool valid = node_output_available(&t->nodes[k->from], k->from_sock) && node_input_available(&t->nodes[k->to], k->to_sock);
        ImU32 col = valid ? sock_color(&fd->out[k->from_sock]) : COL32(200, 40, 40, 255);
        draw_link(dl, s_geom[k->from].out[k->from_sock], s_geom[k->to].in[k->to_sock], col, zp);
    }
    if (s_ed.mode == DRAG_LINK && mine) {
        ImVec2_c a = s_ed.from >= 0 ? s_geom[s_ed.from].out[s_ed.from_sock] : V2(mx, my);
        ImVec2_c b = s_ed.from >= 0 ? V2(mx, my) : s_geom[s_ed.to].in[s_ed.to_sock];
        draw_link(dl, a, b, g_theme.node_drag_link, zp);
    }
    ImDrawList_ChannelsMerge(dl);
    igPopStyleVar(3);
    igPopFont();

    // --- Interaction ---
    bool widget = igIsAnyItemActive() || igIsAnyItemHovered();
    const Prefs* pr = &app->prefs;
    float pan_x, pan_y, tzoom, tcx, tcy; // touch screen gestures: two fingers pan, a pinch zooms
    if (platform_touch_take(&pan_x, &pan_y, &tzoom, &tcx, &tcy) && tcx >= cx0 && tcx < cx1 && tcy >= cy0 && tcy < cy1) {
        pan_px(t, pan_x, pan_y);
        if (tzoom != 1.0f) zoom_at(app, t, t->zoom * tzoom, tcx, tcy);
    }
    if (hovered && s_ed.mode == DRAG_NONE) {
        s_ed.owner = ui_current_area();
        navigate_wheel(app, t, io, mx, my, (cx0 + cx1) * 0.5f, (cy0 + cy1) * 0.5f);
        // Middle drag pans, Ctrl+middle zooms; Alt+left is the middle button with Emulate 3 Button Mouse.
        bool mmb = igIsMouseClicked_Bool(ImGuiMouseButton_Middle, false);
        bool alt_lmb = pr->emulate_3button && io->KeyAlt && !widget && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false);
        if (mmb || alt_lmb) {
            s_ed.nav_button = mmb ? ImGuiMouseButton_Middle : ImGuiMouseButton_Left;
            s_ed.start_x = mx;
            s_ed.start_y = my;
            s_ed.zoom0 = t->zoom;
            float ax = pr->zoom_to_mouse ? mx : (cx0 + cx1) * 0.5f, ay = pr->zoom_to_mouse ? my : (cy0 + cy1) * 0.5f;
            s_ed.anchor_x = ax;
            s_ed.anchor_y = ay;
            s_ed.mode = io->KeyCtrl ? DRAG_ZOOM : DRAG_PAN;
        }
        // Node Wrangler's mouse operators: Ctrl+Shift+click previews, Alt / Shift+Alt / Ctrl+Shift+right drag link.
        int node, sock;
        bool ctrl_shift = io->KeyCtrl && io->KeyShift && !io->KeyAlt;
        if (s_ed.mode == DRAG_NONE && ctrl_shift && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) &&
            (node = hit_node(t, mx, my)) >= 0) {
            igClearActiveID(); // a field under the mouse doesn't start editing
            select_only(t, node);
            if (tex) ui_texgraph_preview(app, node); // I33: the node's image in the Image Editor
            else if (geo) { // M2f: the node's geometry in the Viewer (the viewport and the Spreadsheet show it)
                if (geonodes_link_viewer(t, node)) {
                    mods_touch(&app->scene);
                    app_evaluate(app);
                    undo_push(app, N_("Pré-visualizar node"));
                }
            } else if (crowd) ui_crowdnodes_focus(app, t, node); // the node's object, selected in the 3D view
            else if (sim) ui_simnodes_focus(app, t, node); // the node's object, selected in the 3D view
            else if (comp ? comp_link_viewer(t, node) : nw_preview(t, node)) undo_push(app, N_("Pré-visualizar node"));
            widget = true;
        }
        if (s_ed.mode == DRAG_NONE && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) &&
            ((io->KeyAlt && !io->KeyCtrl) || ctrl_shift) && t->node_count > 0) {
            s_ed.mode = DRAG_LAZY;
            s_ed.lazy = ctrl_shift ? LAZY_MIX : (io->KeyShift ? LAZY_CONNECT_MENU : LAZY_CONNECT);
            s_ed.lazy_from = nearest_node(t, mx, my);
            s_ed.start_x = mx;
            s_ed.start_y = my;
        }
        if (s_ed.mode == DRAG_NONE && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && !widget) {
            s_ed.start_x = mx;
            s_ed.start_y = my;
            s_ed.moved = false;
            s_ed.relinking = false;
            if (hit_socket(t, mx, my, true, &node, &sock)) {
                s_ed.mode = DRAG_LINK;
                s_ed.from = node;
                s_ed.from_sock = sock;
                s_ed.to = -1;
            } else if (hit_socket(t, mx, my, false, &node, &sock)) {
                int l = last_input_link(t, node, sock); // a multi-input: the last link comes off first
                s_ed.mode = DRAG_LINK;
                if (l >= 0) { // pick up the existing link by its end
                    s_ed.from = t->links[l].from;
                    s_ed.from_sock = t->links[l].from_sock;
                    s_ed.to = node;
                    s_ed.to_sock = sock;
                    s_ed.relinking = true;
                } else {
                    s_ed.from = -1;
                    s_ed.to = node;
                    s_ed.to_sock = sock;
                }
            } else {
                int hn = hit_node(t, mx, my);
                if (hn >= 0) {
                    if (io->KeyShift) {
                        t->nodes[hn].selected = !t->nodes[hn].selected;
                        if (t->nodes[hn].selected) t->active = hn;
                    } else if (!t->nodes[hn].selected) {
                        select_only(t, hn);
                    } else {
                        t->active = hn;
                    }
                    begin_grab(t, mx, my);
                    s_ed.mode = DRAG_NODES;
                } else {
                    s_ed.mode = DRAG_BOX;
                }
            }
        }
        if (s_ed.mode == DRAG_NONE && !io->WantTextInput && !igIsAnyItemActive()) node_keys(app, t, mx, my, avail.x, avail.y);
    }

    switch (mine ? s_ed.mode : DRAG_NONE) {
    case DRAG_PAN:
        ui_nav_claim(); // the middle button is this editor's (no list scroll under it)
        ui_wrap_request_window(); // continuous grab
        if (!igIsMouseDown_Nil(s_ed.nav_button)) s_ed.mode = DRAG_NONE;
        pan_px(t, io->MouseDelta.x, io->MouseDelta.y);
        break;
    case DRAG_ZOOM: { // right / up zooms in, around the start point (or the middle), from the zoom at the start
        ui_nav_claim();
        ui_wrap_request_window();
        if (!igIsMouseDown_Nil(s_ed.nav_button)) s_ed.mode = DRAG_NONE;
        float d = (mx - s_ed.start_x) - (my - s_ed.start_y);
        float k = expf(d * 0.005f * pr->zoom_sensitivity * (pr->invert_zoom ? -1.0f : 1.0f));
        zoom_at(app, t, s_ed.zoom0 * k, s_ed.anchor_x, s_ed.anchor_y);
        break;
    }
    case DRAG_LAZY: {
        int target = nearest_node(t, mx, my);
        ImDrawList* fg = igGetWindowDrawList();
        ImU32 col = s_ed.lazy == LAZY_MIX ? COL32(230, 120, 40, 255) : COL32(120, 200, 255, 255);
        for (int k = 0; k < 2; k++) { // outlines of the two nodes and the line between (the add-on's drawing)
            int n = k == 0 ? s_ed.lazy_from : target;
            if (n < 0 || n >= t->node_count) continue;
            ImDrawList_AddRect(fg, V2(s_geom[n].x0 - 3, s_geom[n].y0 - 3), V2(s_geom[n].x1 + 3, s_geom[n].y1 + 3), col, 6.0f, 2.0f, 0);
        }
        ImDrawList_AddLine(fg, V2(s_ed.start_x, s_ed.start_y), V2(mx, my), col, 2.0f);
        if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) s_ed.mode = DRAG_NONE;
        else if (!igIsMouseDown_Nil(ImGuiMouseButton_Right)) {
            s_ed.mode = DRAG_NONE;
            lazy_finish(app, t, target);
        }
        break;
    }
    case DRAG_NODES:
    case DRAG_GRAB: {
        if (s_ed.mode == DRAG_GRAB) ui_precision_modal(); // G: Shift slows it (the drag of a node does by itself)
        ui_wrap_request_window(); // continuous grab: the drag goes on past the editor's edge
        float dx = (mx - s_ed.start_x) / s_zoom_px, dy = (my - s_ed.start_y) / s_zoom_px;
        if (fabsf(mx - s_ed.start_x) + fabsf(my - s_ed.start_y) > 3.0f) s_ed.moved = true;
        if (s_ed.moved || s_ed.mode == DRAG_GRAB)
            for (int i = 0; i < t->node_count; i++)
                if (t->nodes[i].selected) {
                    t->nodes[i].x = s_ed.grab_ox[i] + dx;
                    t->nodes[i].y = s_ed.grab_oy[i] + dy;
                }
        bool done = s_ed.mode == DRAG_NODES ? !igIsMouseDown_Nil(ImGuiMouseButton_Left)
                                            : (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) ||
                                               igIsKeyPressed_Bool(ImGuiKey_Enter, false));
        bool cancel = s_ed.mode == DRAG_GRAB && (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) ||
                                                 igIsKeyPressed_Bool(ImGuiKey_Escape, false));
        if (cancel) {
            for (int i = 0; i < t->node_count; i++) {
                t->nodes[i].x = s_ed.grab_ox[i];
                t->nodes[i].y = s_ed.grab_oy[i];
            }
            if (s_ed.grab_push_on_cancel) undo_push(app, s_ed.grab_label);
            s_ed.mode = DRAG_NONE;
        } else if (done) {
            bool grab = s_ed.mode == DRAG_GRAB;
            if (s_ed.moved || (grab && s_ed.grab_push_on_cancel)) undo_push(app, grab ? s_ed.grab_label : N_("Mover nodes"));
            s_ed.mode = DRAG_NONE;
        }
        break;
    }
    case DRAG_LINK:
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            int node, sock;
            bool changed = false;
            if (s_ed.from >= 0 && hit_socket(t, mx, my, false, &node, &sock)) {
                if (s_ed.relinking) unlink_dragged(t);
                changed = nodetree_link(t, s_ed.from, s_ed.from_sock, node, sock) || s_ed.relinking;
            } else if (s_ed.from < 0 && hit_socket(t, mx, my, true, &node, &sock)) {
                changed = nodetree_link(t, node, sock, s_ed.to, s_ed.to_sock);
            } else if (s_ed.relinking) { // dropped on nothing: disconnect
                unlink_dragged(t);
                changed = true;
            } else if (fabsf(mx - s_ed.start_x) + fabsf(my - s_ed.start_y) > 8.0f && hit_node(t, mx, my) < 0) {
                // A new link dropped on empty canvas: search what it can connect to (Blender's link drag search).
                s_link.from = s_ed.from;
                s_link.from_sock = s_ed.from_sock;
                s_link.to = s_ed.from >= 0 ? -1 : s_ed.to;
                s_link.to_sock = s_ed.to_sock;
                s_link.x = ex(t, mx);
                s_link.y = ey(t, my);
                s_link.open = true;
            }
            if (changed) undo_push(app, N_("Ligar nodes"));
            s_ed.mode = DRAG_NONE;
        }
        break;
    case DRAG_BOX: {
        float bx0 = fminf(s_ed.start_x, mx), by0 = fminf(s_ed.start_y, my), bx1 = fmaxf(s_ed.start_x, mx), by1 = fmaxf(s_ed.start_y, my);
        // On top of the nodes, clipped to the canvas. (The _ViewportPtr variant of the foreground list doesn't
        // accept NULL in ImGui 1.92: it crashed on every click on empty canvas.)
        ui_select_box(dl, V2(bx0, by0), V2(bx1, by1));
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            bool click = bx1 - bx0 < 4.0f && by1 - by0 < 4.0f;
            if (!io->KeyShift) for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = false;
            if (click) t->active = -1;
            else
                for (int i = 0; i < t->node_count; i++)
                    if (s_geom[i].x1 >= bx0 && s_geom[i].x0 <= bx1 && s_geom[i].y1 >= by0 && s_geom[i].y0 <= by1) {
                        t->nodes[i].selected = true;
                        t->active = i;
                    }
            s_ed.mode = DRAG_NONE;
        }
        break;
    }
    default: break;
    }

    if (s_ed.open_add && s_ed.owner == ui_current_area()) {
        igOpenPopup_Str("node_add", ImGuiPopupFlags_None);
        s_ed.open_add = false;
    }
    if (igBeginPopup("node_add", 0)) {
        igSeparatorText(TR("Adicionar"));
        add_menu(app, t);
        igEndPopup();
    }
    if (s_ed.open_nw && s_ed.owner == ui_current_area()) {
        igOpenPopup_Str("node_wrangler", ImGuiPopupFlags_None);
        s_ed.open_nw = false;
    }
    if (igBeginPopup("node_wrangler", 0)) {
        igSeparatorText("Node Wrangler");
        nw_menu_items(app, t, mx, my);
        igEndPopup();
    }
    if (sim && !geo && !tex && t->active != active_before && t->active >= 0 && t->active < t->node_count) {
        if (crowd) ui_crowdnodes_focus(app, t, t->active);
        else ui_simnodes_focus(app, t, t->active); // a node made active: its object selected (and the other way round)
    }
    link_search_popup(app, t);
    lazy_menu_popup(app, t);
    igEndChild();
    const UiSidebarTab tabs[2] = { { 0, TR("Node") }, { 1, TR("Opções") } };
    SidePanelState* side = node_side(ui_current_area());
    if (ui_sidebar_begin("node_side", side, cx0, cy0, cx1, cy1, tabs, 2, KM_NODE_SIDEBAR)) {
        if (side->tab == 1) side_options_tab(app);
        else side_node_tab(app, t);
    }
    ui_sidebar_end();
    ui_area_end();
    igPopStyleVar(1);
}

void node_editor_draw(App* app, float x, float y, float w, float h) { editor_draw(app, x, y, w, h, 0); }
void node_editor_draw_compositor(App* app, float x, float y, float w, float h) { editor_draw(app, x, y, w, h, 1); }
void node_editor_draw_simnodes(App* app, float x, float y, float w, float h) { editor_draw(app, x, y, w, h, 2); }
void node_editor_draw_crowd(App* app, float x, float y, float w, float h) { editor_draw(app, x, y, w, h, 3); }
void node_editor_draw_geonodes(App* app, float x, float y, float w, float h) { editor_draw(app, x, y, w, h, 4); }
void node_editor_draw_texgraph(App* app, float x, float y, float w, float h) { editor_draw(app, x, y, w, h, 5); }

// Where node n's header was drawn in the last frame (the smoke tests hover it), false when it wasn't.
bool node_editor_node_header(int n, float* x, float* y) {
    if (n < 0 || n >= NT_MAX_NODES || s_geom[n].x1 <= s_geom[n].x0) return false;
    *x = 0.5f * (s_geom[n].x0 + s_geom[n].x1);
    *y = s_geom[n].y0 + HEADER * 0.5f * s_zoom_px;
    return true;
}

bool node_editor_point(App* app, float px, float py, float* x, float* y) {
    int mat;
    const NodeTree* t = node_editor_hovered_tree(app, &mat);
    if (!t || s_zoom_px <= 0.0f) return false;
    *x = ex(t, px);
    *y = ey(t, py);
    return true;
}

NodeTree* node_editor_hovered_tree(App* app, int* material) {
    Scene* s = &app->scene;
    if (s_hover_world) {
        *material = RENAME_WORLD_TREE;
        return s->world.tree;
    }
    Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
    int mat = o ? object_active_material(s, o) : -1;
    *material = mat;
    return mat >= 0 ? s->materials[mat].tree : NULL;
}
