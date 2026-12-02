// The manual's node reference (the topic "node-reference" and the pages "node:<key>"): every node of every node tree,
// drawn as its editor draws it, grouped by tree (tabs) and category. A click on a node expands it in place: what it
// does, each input, output and property, tips, and an example tree with the preview of the node (shaders and
// textures, made by node_preview.c). The node list and texts come from docs_nodes.c; this file only draws.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "docs.h"
#include "docs_nodes.h"
#include "node_preview.h"
#include "nodes.h"
#include "ui.h"

#define ROW 22.0f    // the editors' row height and title bar (editor units)
#define HEADER 24.0f
#define SOCKET_R 5.0f
#define MAX_EXPANDED 32
#define EX_CACHE 12

static struct {
    int family;                             // the tab shown
    bool family_set;                        // a focus chose it this frame
    char filter[64];
    char expanded[MAX_EXPANDED][DOCN_KEY_LEN];
    int nexp;
    char focus[DOCN_KEY_LEN];               // the node a "node:<key>" page opened (scrolled to once)
    bool scroll;
    // The node under the mouse in a node editor (F1 opens its entry), with the frame it was seen.
    char hover[DOCN_KEY_LEN];
    int hover_frame;
} s_ref;

// The views of each family, made once (the node tables don't change while the program runs).
static DocNodeView* s_views[16];
static int s_nviews[16];

static const DocNodeView* family_views(int f, int* n) {
    if (f < 0 || f >= 16) {
        *n = 0;
        return NULL;
    }
    if (!s_views[f]) {
        const DocNodeFamily* fam = docs_node_family(f);
        int c = fam ? fam->count() : 0;
        s_views[f] = calloc((size_t)(c > 0 ? c : 1), sizeof **s_views);
        if (!s_views[f]) {
            *n = 0;
            return NULL;
        }
        int k = 0;
        for (int i = 0; i < c; i++)
            if (fam->get(i, &s_views[f][k])) k++;
        s_nviews[f] = k;
    }
    *n = s_nviews[f];
    return s_views[f];
}

static const DocNodeView* view_by_key(const char* key) {
    for (int f = 0; f < docs_node_family_count(); f++) {
        int n;
        const DocNodeView* v = family_views(f, &n);
        for (int i = 0; i < n; i++)
            if (!strcmp(v[i].key, key)) return &v[i];
    }
    return NULL;
}

// --- Hover in the editors (F1) ---------------------------------------------------------------------------------

void ui_docs_hover_node(const char* key) {
    if (!key) return;
    snprintf(s_ref.hover, sizeof s_ref.hover, "%s", key);
    s_ref.hover_frame = igGetFrameCount();
}

const char* ui_docs_hovered_node(void) {
    return s_ref.hover[0] && igGetFrameCount() - s_ref.hover_frame <= 1 ? s_ref.hover : NULL;
}

// --- Expanded set ----------------------------------------------------------------------------------------------

static int expanded_index(const char* key) {
    for (int i = 0; i < s_ref.nexp; i++)
        if (!strcmp(s_ref.expanded[i], key)) return i;
    return -1;
}

static void toggle_expanded(const char* key) {
    int i = expanded_index(key);
    if (i >= 0) {
        memmove(&s_ref.expanded[i], &s_ref.expanded[i + 1], sizeof s_ref.expanded[0] * (size_t)(s_ref.nexp - i - 1));
        s_ref.nexp--;
        return;
    }
    if (s_ref.nexp == MAX_EXPANDED) { // full: the oldest closes
        memmove(&s_ref.expanded[0], &s_ref.expanded[1], sizeof s_ref.expanded[0] * (MAX_EXPANDED - 1));
        s_ref.nexp--;
    }
    snprintf(s_ref.expanded[s_ref.nexp++], DOCN_KEY_LEN, "%s", key);
}

void ui_docs_node_focus(const char* key) {
    if (!key || !key[0]) { // no node page: the next "node:<key>" opens and scrolls again
        s_ref.focus[0] = '\0';
        return;
    }
    if (!strcmp(s_ref.focus, key)) return;
    snprintf(s_ref.focus, sizeof s_ref.focus, "%s", key);
    s_ref.scroll = true;
    if (expanded_index(key) < 0) toggle_expanded(key);
    int f = docs_node_family_of(key);
    if (f >= 0) {
        s_ref.family = f;
        s_ref.family_set = true;
    }
    s_ref.filter[0] = '\0';
}

// --- Drawing a node --------------------------------------------------------------------------------------------

typedef struct NodeGeo {
    float x0, y0, x1, y1;
    ImVec2_c in[DOCN_MAX_SOCKETS], out[DOCN_MAX_SOCKETS];
    bool in_shown[DOCN_MAX_SOCKETS];
} NodeGeo;

static void text_at(ImDrawList* dl, float size, ImVec2_c p, ImU32 col, const char* t) {
    ImDrawList_AddText_FontPtr(dl, igGetFont(), size, p, col, t, NULL, 0.0f, NULL);
}
static float text_w(const char* t, float size) { return igCalcTextSize(t, NULL, false, -1).x * size / igGetFontSize(); }

// Text cut to fit w (with "...").
static const char* fit(const char* t, float size, float w) {
    static char buf[160];
    if (text_w(t, size) <= w) return t;
    snprintf(buf, sizeof buf, "%s", t);
    size_t n = strlen(buf);
    while (n > 1) {
        n--;
        while (n > 0 && ((unsigned char)buf[n] & 0xC0) == 0x80) n--; // a UTF-8 boundary
        snprintf(buf + n, sizeof buf - n, "...");
        if (text_w(buf, size) <= w) break;
    }
    return buf;
}

// Height of the node (editor units). all_panels: every panel open (the expanded entry), else closed as the editor
// starts them; linked: inputs linked in an example (shown even inside a closed panel: their link goes to its header).
static float node_rows(const DocNodeView* v, bool all_panels) {
    float rows = (float)v->nout + (float)v->nprops;
    int panel = 0;
    for (int i = 0; i < v->nin; i++) {
        const DocNodeSocket* s = &v->in[i];
        if (s->panel != panel) {
            panel = s->panel;
            rows += 1;
        }
        if (s->panel == 0 || all_panels) rows += 1;
    }
    return HEADER + 6.0f + rows * ROW + 4.0f;
}

// Draws a node at (x, y) on screen with pixels per editor unit zp. Returns its geometry.
static void draw_node_box(ImDrawList* dl, const DocNodeView* v, float x, float y, float zp, bool all_panels, bool selected,
                          bool hovered, NodeGeo* g) {
    float w = v->width * zp, h = node_rows(v, all_panels) * zp, r = 5.0f * zp;
    float fs = igGetFontSize() * fminf(1.0f, zp * 1.05f);
    memset(g, 0, sizeof *g);
    g->x0 = x;
    g->y0 = y;
    g->x1 = x + w;
    g->y1 = y + h;
    ImDrawList_AddRectFilled(dl, V2(x + 3 * zp, y + 4 * zp), V2(x + w + 3 * zp, y + h + 4 * zp), g_theme.node_shadow, r, 0);
    ImDrawList_AddRectFilled(dl, V2(x, y), V2(x + w, y + h), g_theme.node_body, r, 0);
    ImDrawList_AddRectFilled(dl, V2(x, y), V2(x + w, y + HEADER * zp), v->header, r, ImDrawFlags_RoundCornersTop);
    float pad = 8.0f * zp, cw = w - 2 * pad, row = ROW * zp, dy = (row - fs) * 0.5f;
    text_at(dl, fs, V2(x + pad, y + (HEADER * zp - fs) * 0.5f), COL32(235, 235, 235, 255), fit(TR(v->label), fs, cw));
    ImU32 border = selected ? COL32(255, 255, 255, 255) : (hovered ? COL32(237, 135, 37, 255) : g_theme.node_border);
    ImDrawList_AddRect(dl, V2(x, y), V2(x + w, y + h), border, r, selected || hovered ? 2.0f : 1.0f, 0);
    float yy = y + (HEADER + 4.0f) * zp;
    for (int o = 0; o < v->nout; o++) {
        const char* lab = fit(TR(v->out[o].label), fs, cw);
        text_at(dl, fs, V2(x + w - pad - text_w(lab, fs), yy + dy), g_theme.node_text, lab);
        g->out[o] = V2(x + w, yy + row * 0.5f);
        yy += row;
    }
    for (int p = 0; p < v->nprops; p++) { // a field with the default item (or a checkbox)
        const DocNodeProp* pr = &v->props[p];
        ImDrawList_AddRectFilled(dl, V2(x + pad, yy + 2 * zp), V2(x + w - pad, yy + row - 2 * zp), g_theme.widget, 3 * zp, 0);
        char t[160];
        if (pr->items) snprintf(t, sizeof t, "%s", TR(pr->items[pr->def >= 0 && pr->def < pr->count ? pr->def : 0]));
        else snprintf(t, sizeof t, "%s %s", pr->def ? "[x]" : "[ ]", TR(pr->label));
        text_at(dl, fs, V2(x + pad + 4 * zp, yy + dy), g_theme.node_text, fit(t, fs, cw - 8 * zp));
        yy += row;
    }
    int panel = 0;
    for (int i = 0; i < v->nin; i++) {
        const DocNodeSocket* s = &v->in[i];
        if (s->panel != panel) {
            panel = s->panel;
            char t[96];
            snprintf(t, sizeof t, "%s %s", all_panels ? "v" : ">", s->panel > 0 && v->panels[s->panel - 1] ? TR(v->panels[s->panel - 1]) : "");
            text_at(dl, fs, V2(x + pad, yy + dy), g_theme.text_dim, fit(t, fs, cw));
            yy += row;
        }
        if (s->panel != 0 && !all_panels) { // hidden in a closed panel: a link attaches to the panel's header
            g->in[i] = V2(x, yy - row * 0.5f);
            continue;
        }
        g->in[i] = V2(x, yy + row * 0.5f);
        g->in_shown[i] = s->linkable;
        const char* lab = TR(s->label);
        const char* val = s->def_msgid ? TR(s->def_msgid) : s->def;
        if (val[0]) {
            // a value field: "Label  value"
            ImDrawList_AddRectFilled(dl, V2(x + pad, yy + 2 * zp), V2(x + w - pad, yy + row - 2 * zp), g_theme.widget, 3 * zp, 0);
            float vw = text_w(val, fs);
            const char* fl = fit(lab, fs, fmaxf(10 * zp, cw - vw - 14 * zp));
            text_at(dl, fs, V2(x + pad + 4 * zp, yy + dy), g_theme.node_text, fl);
            if (vw < cw - 20 * zp) text_at(dl, fs, V2(x + w - pad - 4 * zp - vw, yy + dy), g_theme.node_text, val);
        } else {
            text_at(dl, fs, V2(x + pad, yy + dy), g_theme.node_text, fit(lab, fs, cw));
        }
        yy += row;
    }
    for (int o = 0; o < v->nout; o++) {
        ImDrawList_AddCircleFilled(dl, g->out[o], SOCKET_R * zp, v->out[o].color, 12);
        ImDrawList_AddCircle(dl, g->out[o], SOCKET_R * zp, COL32(0, 0, 0, 255), 12, 1.0f);
    }
    for (int i = 0; i < v->nin; i++)
        if (g->in_shown[i]) {
            ImDrawList_AddCircleFilled(dl, g->in[i], SOCKET_R * zp, v->in[i].color, 12);
            ImDrawList_AddCircle(dl, g->in[i], SOCKET_R * zp, COL32(0, 0, 0, 255), 12, 1.0f);
        }
}

static void draw_link(ImDrawList* dl, ImVec2_c a, ImVec2_c b, ImU32 col, float zp) {
    float dx = fmaxf(fabsf(b.x - a.x) * 0.5f, 30.0f * zp);
    ImDrawList_AddBezierCubic(dl, a, V2(a.x + dx, a.y), V2(b.x - dx, b.y), b, g_theme.node_shadow, 4.0f * zp, 0);
    ImDrawList_AddBezierCubic(dl, a, V2(a.x + dx, a.y), V2(b.x - dx, b.y), b, col, 2.0f * zp, 0);
}

// --- Examples --------------------------------------------------------------------------------------------------

// A parsed example, with the NodeTree built from it (shader, world and compositor nodes) for the previews.
typedef struct ExCache {
    char key[DOCN_KEY_LEN];
    int lang;
    bool ok;
    DocExample ex;
    NodeTree* tree;           // NULL for the other trees (AnimGraph)
    int tree_node[DOCN_EX_MAX_NODES];
    int seen;
} ExCache;
static ExCache s_ex[EX_CACHE];
static int s_ex_tick;

static void base_key(const char* key, char* out, size_t cap) {
    snprintf(out, cap, "%s", key);
    char* h = strchr(out, '#');
    if (h) *h = '\0';
}

static const ExCache* example_of(const char* key, const char* text, int tree_kind) {
    int lang = i18n_language();
    s_ex_tick++;
    ExCache* slot = NULL;
    for (int i = 0; i < EX_CACHE && !slot; i++)
        if (s_ex[i].key[0] && !strcmp(s_ex[i].key, key) && s_ex[i].lang == lang) slot = &s_ex[i];
    if (slot) {
        slot->seen = s_ex_tick;
        return slot;
    }
    slot = &s_ex[0];
    for (int i = 1; i < EX_CACHE; i++)
        if (s_ex[i].seen < slot->seen) slot = &s_ex[i];
    free(slot->tree);
    memset(slot, 0, sizeof *slot);
    snprintf(slot->key, sizeof slot->key, "%s", key);
    slot->lang = lang;
    slot->seen = s_ex_tick;
    slot->ok = docs_example_parse(text, &slot->ex);
    if (slot->ok && tree_kind != DOCN_TREE_OTHER) {
        slot->tree = malloc(sizeof *slot->tree);
        if (slot->tree) {
            nodetree_init(slot->tree);
            for (int i = 0; i < slot->ex.node_count; i++) {
                char k[DOCN_KEY_LEN];
                base_key(slot->ex.nodes[i].key, k, sizeof k);
                const NodeDef* d = node_def_by_idname(k);
                slot->tree_node[i] = d ? nodetree_add_node(slot->tree, d->type, (float)slot->ex.nodes[i].column * 250.0f,
                                                           (float)slot->ex.nodes[i].row * 200.0f)
                                       : -1;
            }
            for (int l = 0; l < slot->ex.link_count; l++) {
                const DocExampleLink* k = &slot->ex.links[l];
                if (slot->tree_node[k->from] >= 0 && slot->tree_node[k->to] >= 0)
                    nodetree_link(slot->tree, slot->tree_node[k->from], k->from_sock, slot->tree_node[k->to], k->to_sock);
            }
        }
    }
    return slot;
}

// A preview image of a node of an example tree (NULL while it is being made).
static void preview_image(App* app, const ExCache* c, int node, float side) {
    if (!c->tree || node < 0) return;
    int tn = c->tree_node[node];
    if (tn < 0 || node_preview_socket(&c->tree->nodes[tn]) < 0) return;
    bool done;
    int tree_id = 0x40000000 + (int)(c - s_ex);
    const TlImage* im = node_preview_get(c->tree, tree_id, tn, NODE_PREVIEW_SPHERE, 160, &done);
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c a = igGetCursorScreenPos(), b = V2(a.x + side, a.y + side);
    ImDrawList_AddRectFilled(dl, a, b, COL32(30, 30, 30, 220), 5.0f * ui_s(), 0);
    VkDescriptorSet set = im ? viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, im, NULL, NULL) : VK_NULL_HANDLE;
    if (set) {
        ImTextureRef_c ref;
        ref._TexData = NULL;
        ref._TexID = (ImTextureID)(uintptr_t)set;
        ImDrawList_AddImage(dl, ref, a, b, V2(0, 1), V2(1, 0), COL32(255, 255, 255, 255));
    }
    if (!done) {
        float r = 6.0f * ui_s(), ang = (float)igGetTime() * 6.0f;
        ImVec2_c cc = V2(b.x - r * 2, a.y + r * 2);
        ImDrawList_PathArcTo(dl, cc, r, ang, ang + 4.0f, 12);
        ImDrawList_PathStroke(dl, g_theme.text_dim, 1.5f * ui_s(), 0);
    }
    igDummy(V2(side, side));
}

// The example tree drawn: nodes in columns by depth, the links, the documented node highlighted.
static void draw_example(App* app, const DocNodeView* v, const ExCache* c) {
    float sc = ui_s(), zp = 0.72f * sc;
    const DocExample* ex = &c->ex;
    const DocNodeView* views[DOCN_EX_MAX_NODES] = { 0 };
    float colw[DOCN_EX_MAX_NODES + 1] = { 0 };
    for (int i = 0; i < ex->node_count; i++) {
        char k[DOCN_KEY_LEN];
        base_key(ex->nodes[i].key, k, sizeof k);
        views[i] = view_by_key(k);
        if (views[i] && views[i]->width > colw[ex->nodes[i].column]) colw[ex->nodes[i].column] = views[i]->width;
    }
    float gap = 60.0f, colx[DOCN_EX_MAX_NODES + 1] = { 0 }, total_w = 0, total_h = 0;
    for (int col = 0; col < ex->columns; col++) {
        colx[col] = total_w;
        total_w += colw[col] + gap;
    }
    // Rows: each node under the previous one of its column.
    float coly[DOCN_EX_MAX_NODES + 1] = { 0 }, ny[DOCN_EX_MAX_NODES] = { 0 };
    for (int i = 0; i < ex->node_count; i++) {
        int col = ex->nodes[i].column;
        ny[i] = coly[col];
        if (views[i]) coly[col] += node_rows(views[i], false) + 24.0f;
        if (coly[col] > total_h) total_h = coly[col];
    }
    ImVec2_c o = igGetCursorScreenPos();
    float w = (total_w - gap) * zp + 16 * sc, h = total_h * zp + 8 * sc;
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, V2(o.x - 6 * sc, o.y - 6 * sc), V2(o.x + fmaxf(w, igGetContentRegionAvail().x) + 2 * sc, o.y + h + 4 * sc),
                             g_theme.region_bg, 6 * sc, 0);
    NodeGeo geo[DOCN_EX_MAX_NODES];
    char vk[DOCN_KEY_LEN];
    for (int i = 0; i < ex->node_count; i++) {
        if (!views[i]) continue;
        base_key(ex->nodes[i].key, vk, sizeof vk);
        draw_node_box(dl, views[i], o.x + colx[ex->nodes[i].column] * zp, o.y + ny[i] * zp, zp, false, !strcmp(vk, v->key), false,
                      &geo[i]);
    }
    for (int l = 0; l < ex->link_count; l++) {
        const DocExampleLink* k = &ex->links[l];
        if (!views[k->from] || !views[k->to]) continue;
        draw_link(dl, geo[k->from].out[k->from_sock], geo[k->to].in[k->to_sock], views[k->from]->out[k->from_sock].color, zp);
    }
    igDummy(V2(w, h));
    (void)app;
}

// --- The expanded entry ----------------------------------------------------------------------------------------

static void socket_dot(ImU32 col) {
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c p = igGetCursorScreenPos();
    float r = 5.0f * ui_s(), fh = igGetFontSize();
    if (col) {
        ImDrawList_AddCircleFilled(dl, V2(p.x + r + 1, p.y + fh * 0.5f), r, col, 12);
        ImDrawList_AddCircle(dl, V2(p.x + r + 1, p.y + fh * 0.5f), r, COL32(0, 0, 0, 255), 12, 1.0f);
    }
    igDummy(V2(r * 2 + 4, fh));
}

static void socket_table(const char* id, const DocNodes* d, int entry, const DocNodeView* v, int type) {
    int n = type == DNL_IN ? v->nin : type == DNL_OUT ? v->nout : v->nprops;
    if (n == 0) return;
    float sc = ui_s();
    if (!igBeginTable(id, 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp, V2(0, 0), 0))
        return;
    igTableSetupColumn("a", ImGuiTableColumnFlags_WidthFixed, 170 * sc, 0);
    igTableSetupColumn("b", ImGuiTableColumnFlags_WidthFixed, 110 * sc, 0);
    igTableSetupColumn("c", ImGuiTableColumnFlags_WidthStretch, 1.0f, 0);
    int panel = 0;
    for (int i = 0; i < n; i++) {
        const char* text = docs_node_socket_text(d, entry, v, type, i);
        if (type == DNL_IN && v->in[i].panel != panel) { // the panel's name as a row
            panel = v->in[i].panel;
            igTableNextRow(0, 0);
            igTableNextColumn();
            if (panel > 0 && v->panels[panel - 1]) igTextDisabled("%s", TR(v->panels[panel - 1]));
            igTableNextColumn();
            igTableNextColumn();
        }
        igTableNextRow(0, 0);
        igTableNextColumn();
        if (type == DNL_PROP) {
            igTextWrapped("%s", TR(v->props[i].label));
            igTableNextColumn();
            const DocNodeProp* p = &v->props[i];
            if (p->items) igTextWrapped("%s", TR(p->items[p->def >= 0 && p->def < p->count ? p->def : 0]));
            else igTextDisabled("%s", p->def ? TR("Ligado") : TR("Desligado"));
            igTableNextColumn();
            igTextWrapped("%s", text ? text : "");
            if (p->items && p->count > 1) { // the options
                char all[1024] = "";
                for (int k = 0; k < p->count; k++) {
                    size_t len = strlen(all);
                    snprintf(all + len, sizeof all - len, "%s%s", k ? ", " : "", TR(p->items[k]));
                }
                igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
                igTextWrapped("%s: %s", TR("Opções"), all);
                igPopStyleColor(1);
            }
            continue;
        }
        const DocNodeSocket* s = type == DNL_IN ? &v->in[i] : &v->out[i];
        socket_dot(s->color);
        igSameLine(0, 2 * sc);
        igTextWrapped("%s", TR(s->label));
        igTableNextColumn();
        const char* val = s->def_msgid ? TR(s->def_msgid) : s->def;
        if (val[0]) igTextDisabled("%s", val);
        igTableNextColumn();
        igTextWrapped("%s", text ? text : "");
        if (s->items && s->nitems > 1) { // a menu socket: its options
            char all[1024] = "";
            for (int k = 0; k < s->nitems; k++) {
                size_t len = strlen(all);
                snprintf(all + len, sizeof all - len, "%s%s", k ? ", " : "", TR(s->items[k]));
            }
            igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
            igTextWrapped("%s: %s", TR("Opções"), all);
            igPopStyleColor(1);
        }
    }
    igEndTable();
}

static void heading(const char* t, float font) {
    igDummy(V2(0, 4 * ui_s()));
    igPushFont(NULL, font * 1.12f);
    igTextUnformatted(t, NULL);
    igPopFont();
}

static void draw_entry(App* app, const DocNodeView* v, float font) {
    float sc = ui_s();
    const DocNodes* d = docs_nodes_get(i18n_language());
    int entry = docs_nodes_find(d, v->key);
    ImDrawList* dl = igGetWindowDrawList();
    if (s_ref.scroll && !strcmp(s_ref.focus, v->key)) {
        igSetScrollHereY(0.05f);
        s_ref.scroll = false;
    }
    // A frame behind the whole entry.
    ImDrawList_ChannelsSplit(dl, 2);
    ImDrawList_ChannelsSetCurrent(dl, 1);
    ImVec2_c top = igGetCursorScreenPos();
    igDummy(V2(0, 6 * sc));
    igIndent(10 * sc);
    // Left: the node with every panel open, and its preview; right: the text.
    float node_w = v->width * sc + 20 * sc;
    if (igBeginTable("##nent", 2, ImGuiTableFlags_SizingFixedFit, V2(0, 0), 0)) {
        igTableSetupColumn("n", ImGuiTableColumnFlags_WidthFixed, node_w, 0);
        igTableSetupColumn("t", ImGuiTableColumnFlags_WidthStretch, 1.0f, 0);
        igTableNextRow(0, 0);
        igTableNextColumn();
        const ExCache* ex = entry >= 0 ? example_of(v->key, d->entries[entry].example, v->tree_kind) : NULL;
        int self = -1;
        if (ex && ex->ok)
            for (int i = 0; i < ex->ex.node_count && self < 0; i++) {
                char k[DOCN_KEY_LEN];
                base_key(ex->ex.nodes[i].key, k, sizeof k);
                if (!strcmp(k, v->key)) self = i;
            }
        if (ex && ex->tree && v->tree_kind != DOCN_TREE_COMPOSITOR && self >= 0 && ex->tree_node[self] >= 0 && node_preview_socket(&ex->tree->nodes[ex->tree_node[self]]) >= 0) {
            preview_image(app, ex, self, fminf(160 * sc, v->width * sc));
            igDummy(V2(0, 6 * sc));
        }
        NodeGeo g;
        ImVec2_c p = igGetCursorScreenPos();
        draw_node_box(dl, v, p.x + 4 * sc, p.y, sc, true, true, false, &g);
        igDummy(V2(v->width * sc + 10 * sc, g.y1 - g.y0 + 8 * sc));
        igTableNextColumn();
        igPushFont(NULL, font * 1.5f);
        igTextWrapped("%s", TR(v->label));
        igPopFont();
        igTextDisabled("%s  ·  %s", TR(v->category), v->key);
        igSpacing();
        if (entry < 0) {
            igTextWrapped("%s", TR("Este node ainda não tem descrição no manual."));
        } else {
            const DocNodeEntry* e = &d->entries[entry];
            for (int l = e->first_line; l < e->first_line + e->line_count; l++)
                if (d->lines[l].type == DNL_PARA) {
                    igTextWrapped("%s", d->lines[l].text);
                    igSpacing();
                }
        }
        if (v->nin) {
            heading(TR("Entradas"), font);
            socket_table("##nin", d, entry, v, DNL_IN);
        }
        if (v->nout) {
            heading(TR("Saídas"), font);
            socket_table("##nout", d, entry, v, DNL_OUT);
        }
        if (v->nprops) {
            heading(TR("Propriedades"), font);
            socket_table("##nprop", d, entry, v, DNL_PROP);
        }
        if (entry >= 0) {
            const DocNodeEntry* e = &d->entries[entry];
            bool tips = false;
            for (int l = e->first_line; l < e->first_line + e->line_count; l++) {
                const DocNodeLine* ln = &d->lines[l];
                if (ln->type != DNL_TIP && ln->type != DNL_NOTE) continue;
                if (!tips) heading(TR("Dicas"), font);
                tips = true;
                if (ln->type == DNL_TIP) {
                    igBullet();
                    igSameLine(0, 4 * sc);
                    igTextWrapped("%s", ln->text);
                } else {
                    igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
                    igTextWrapped("%s", ln->text);
                    igPopStyleColor(1);
                }
            }
        }
        igEndTable();
        if (ex && ex->ok && ex->ex.node_count > 0) {
            heading(TR("Exemplo"), font);
            draw_example(app, v, ex);
            // The preview of the example's result (the last node with one: what the tree makes).
            if (ex->tree && v->tree_kind != DOCN_TREE_COMPOSITOR) {
                int last = -1;
                for (int i = 0; i < ex->ex.node_count; i++)
                    if (ex->tree_node[i] >= 0 && node_preview_socket(&ex->tree->nodes[ex->tree_node[i]]) >= 0 &&
                        (last < 0 || ex->ex.nodes[i].column >= ex->ex.nodes[last].column))
                        last = i;
                if (last >= 0 && last != self) {
                    igTextDisabled("%s", TR("Resultado do exemplo:"));
                    preview_image(app, ex, last, 128 * sc);
                }
            }
        }
    }
    igUnindent(10 * sc);
    igDummy(V2(0, 8 * sc));
    ImVec2_c bot = igGetCursorScreenPos();
    ImDrawList_ChannelsSetCurrent(dl, 0);
    float right = igGetWindowPos().x + igGetWindowWidth() - igGetStyle()->ScrollbarSize - 4 * sc;
    ImDrawList_AddRectFilled(dl, V2(top.x, top.y), V2(right, bot.y), theme_with_alpha(g_theme.sel, 0.08f), 6 * sc, 0);
    ImDrawList_AddRectFilled(dl, V2(top.x, top.y), V2(top.x + 3 * sc, bot.y), v->header, 0, 0);
    ImDrawList_ChannelsMerge(dl);
    igDummy(V2(0, 6 * sc));
}

// --- The reference ---------------------------------------------------------------------------------------------

static bool node_matches(const DocNodeView* v, const DocNodes* d, const char* q) {
    if (!q[0]) return true;
    int e = docs_nodes_find(d, v->key);
    char t[2048];
    snprintf(t, sizeof t, "%s %s %s %s %s", TR(v->label), v->key, TR(v->category), e >= 0 ? d->entries[e].tags : "",
             e >= 0 ? docs_node_summary(d, e) : "");
    return docs_match(t, q);
}

void ui_docs_node_reference(App* app, float font) {
    float sc = ui_s();
    const DocNodes* d = docs_nodes_get(i18n_language());
    int nfam = docs_node_family_count();
    // Tabs: one per tree.
    if (igBeginTabBar("##nfam", 0)) {
        for (int f = 0; f < nfam; f++) {
            const DocNodeFamily* fam = docs_node_family(f);
            int n;
            family_views(f, &n);
            char lab[128];
            snprintf(lab, sizeof lab, "%s (%d)###nfam%s", TR(fam->label), n, fam->id);
            ImGuiTabItemFlags fl = s_ref.family_set && s_ref.family == f ? ImGuiTabItemFlags_SetSelected : 0;
            if (igBeginTabItem(lab, NULL, fl)) {
                if (!s_ref.family_set) s_ref.family = f;
                igEndTabItem();
            }
        }
        igEndTabBar();
    }
    s_ref.family_set = false;
    igSetNextItemWidth(fminf(320 * sc, igGetContentRegionAvail().x));
    igInputTextWithHint("##nfilter", TR("Filtrar nodes"), s_ref.filter, sizeof s_ref.filter, 0, NULL, NULL);
    igSameLine(0, 10 * sc);
    if (ui_button(TR("Recolher todos"), ICON_CLOSE, 0)) s_ref.nexp = 0;
    igSameLine(0, 10 * sc);
    igTextDisabled("%s", TR("Clique num node para ver a explicação e um exemplo."));
    if (d->error[0]) igTextColored(V4(1, 0.4f, 0.3f, 1), "%s", d->error);
    int n;
    const DocNodeView* views = family_views(s_ref.family, &n);
    // Categories in order.
    float zp = 0.8f * sc, gap = 14 * sc;
    // The filter (it folds the texts): only when the filter, the tab or the language change.
    static bool shown[512];
    static char shown_filter[64] = "";
    static int shown_family = -1, shown_lang = -1;
    if (strcmp(shown_filter, s_ref.filter) || shown_family != s_ref.family || shown_lang != i18n_language()) {
        for (int i = 0; i < n && i < 512; i++) shown[i] = node_matches(&views[i], d, s_ref.filter);
        snprintf(shown_filter, sizeof shown_filter, "%s", s_ref.filter);
        shown_family = s_ref.family;
        shown_lang = i18n_language();
    }
    if (n > 512) n = 512;
    for (int cat = 0; cat < 64; cat++) {
        int first = -1, count = 0;
        for (int i = 0; i < n; i++)
            if (views[i].category_index == cat && shown[i]) {
                if (first < 0) first = i;
                count++;
            }
        if (first < 0) continue;
        igDummy(V2(0, 6 * sc));
        {
            ImDrawList* dl = igGetWindowDrawList();
            ImVec2_c p = igGetCursorScreenPos();
            float fh = font * 1.2f;
            ImDrawList_AddRectFilled(dl, V2(p.x, p.y + 2 * sc), V2(p.x + 6 * sc, p.y + fh), views[first].header, 2 * sc, 0);
            igSetCursorScreenPos(V2(p.x + 12 * sc, p.y));
            igPushFont(NULL, fh);
            igText("%s", TR(views[first].category));
            igPopFont();
            igSameLine(0, 8 * sc);
            igTextDisabled("%d", count);
        }
        igSpacing();
        // The cards flow in rows; an expanded node opens under its row.
        int idx[256], k = 0;
        for (int i = 0; i < n && k < 256; i++)
            if (views[i].category_index == cat && shown[i]) idx[k++] = i;
        float avail = igGetContentRegionAvail().x;
        int at = 0;
        while (at < k) {
            int end = at;
            float x = 0, row_h = 0;
            while (end < k) {
                float w = views[idx[end]].width * zp;
                if (end > at && x + w > avail) break;
                x += w + gap;
                float h = node_rows(&views[idx[end]], false) * zp;
                if (h > row_h) row_h = h;
                end++;
            }
            ImVec2_c o = igGetCursorScreenPos();
            ImDrawList* dl = igGetWindowDrawList();
            x = 0;
            for (int j = at; j < end; j++) {
                const DocNodeView* v = &views[idx[j]];
                float w = v->width * zp, h = node_rows(v, false) * zp;
                igSetCursorScreenPos(V2(o.x + x, o.y));
                igPushID_Str(v->key);
                bool click = igInvisibleButton("##card", V2(w, h), 0);
                bool hov = igIsItemHovered(0);
                igPopID();
                if (click) toggle_expanded(v->key);
                if (hov) {
                    int e = docs_nodes_find(d, v->key);
                    const char* sum = e >= 0 ? docs_node_summary(d, e) : "";
                    if (sum[0] && igBeginTooltip()) {
                        igPushTextWrapPos(380 * sc);
                        igTextUnformatted(sum, NULL);
                        igPopTextWrapPos();
                        igEndTooltip();
                    }
                }
                NodeGeo g;
                draw_node_box(dl, v, o.x + x, o.y, zp, false, expanded_index(v->key) >= 0, hov, &g);
                x += w + gap;
            }
            igSetCursorScreenPos(V2(o.x, o.y + row_h + gap));
            igDummy(V2(0, 0));
            for (int j = at; j < end; j++) {
                const DocNodeView* v = &views[idx[j]];
                if (expanded_index(v->key) < 0) continue;
                igPushID_Str(v->key);
                draw_entry(app, v, font);
                igPopID();
            }
            at = end;
        }
    }
}
