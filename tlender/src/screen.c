#include "screen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"

static const char* const k_names[ED_COUNT] = { N_("Viewport 3D"),  N_("Editor de shader"),  N_("Linha do tempo"),
                                                N_("Outliner"),     N_("Propriedades"),      N_("Editor de UV"),
                                                N_("Dope Sheet"),   N_("Editor de gráficos"), N_("AnimGraph"),
                                                N_("Camadas de animação"), N_("Seletor de personagem"), N_("Manual"),
                                                N_("Editor de imagem"), N_("Navegador de assets"), N_("Vista 2D da textura"),
                                                N_("Camadas de textura"), N_("Propriedades da textura"), N_("Prateleira"),
                                                N_("Editor de luzes"), N_("Compositor"), N_("Sequenciador"),
                                                N_("Controles faciais"), N_("Linha do tempo de animação"),
                                                N_("Nodes de simulação"), N_("Editor de clipe"), N_("Rotoscopia"),
                                                N_("Nodes de multidão"), N_("Prévia do sequenciador"),
                                                N_("Biblioteca de poses"), N_("Editor de texto"), N_("Console Python"),
                                                N_("NLA"), N_("Nodes de geometria"), N_("Planilha"), N_("Grafo de texturas"),
                                                N_("Mocap"), N_("Retarget") };
static const char* const k_codes[ED_COUNT] = { "VIEW_3D",          "NODE_EDITOR",  "TIMELINE",   "OUTLINER",
                                                "PROPERTIES",       "IMAGE_EDITOR", "DOPESHEET_EDITOR", "GRAPH_EDITOR",
                                                "ANIM_GRAPH",       "ANIM_LAYERS",  "PICKER",       "MANUAL",
                                                "IMAGE",            "ASSET_BROWSER", "TEXPAINT_2D",  "TEXPAINT_LAYERS",
                                                "TEXPAINT_PROPERTIES", "TEXPAINT_SHELF", "LIGHT_EDITOR", "COMPOSITOR",
                                                "SEQUENCE_EDITOR", "FACE_CONTROLS", "ANIM_TIMELINE", "SIMULATION_NODES", "CLIP_EDITOR", "ROTOSCOPE",
                                                "CROWD_NODES", "SEQUENCE_PREVIEW", "POSE_LIBRARY", "TEXT_EDITOR", "CONSOLE",
                                                "NLA_EDITOR", "GEOMETRY_NODES", "SPREADSHEET", "TEXTURE_GRAPH", "MOCAP", "RETARGET" };

const char* editor_type_name(int editor) { return editor >= 0 && editor < ED_COUNT ? k_names[editor] : "?"; }
const char* editor_type_code(int editor) { return editor >= 0 && editor < ED_COUNT ? k_codes[editor] : "?"; }

int editor_type_from_code(const char* code) {
    for (int e = 0; e < ED_COUNT && code; e++)
        if (strcmp(code, k_codes[e]) == 0) return e;
    return -1;
}

// Blender's order inside each column, in narrower groups than Blender's four so an editor is found faster (tlender-reports
// issue 10); editors Blender doesn't have (AnimGraph, layers, picker, texturing, manual) go where they fit.
static const int k_group_editors[EDG_COUNT][12] = {
    { ED_VIEW3D, ED_IMAGE, ED_UV, -1 },
    { ED_OUTLINER, ED_PROPERTIES, ED_SPREADSHEET, ED_ASSETS, ED_LIGHTS, -1 },
    { ED_SHADER, ED_GEONODES, ED_TEXGRAPH, ED_COMPOSITOR, ED_SIMNODES, ED_CROWDNODES, -1 },
    { ED_DOPESHEET, ED_TIMELINE, ED_ANIM_TIMELINE, ED_GRAPH, ED_ANIMGRAPH, ED_ANIMLAYERS, ED_NLA, ED_PICKER, ED_FACECTRL, ED_POSELIB,
      ED_RETARGET, -1 },
    { ED_SEQUENCER, ED_SEQ_PREVIEW, ED_CLIP, ED_ROTO, ED_MOCAP, -1 },
    { ED_TEX2D, ED_TEXLAYERS, ED_TEXPROPS, ED_TEXSHELF, -1 },
    { ED_MANUAL, ED_TEXT, ED_CONSOLE, -1 },
};

const char* editor_group_name(int group) {
    static const char* const names[EDG_COUNT] = { N_("Geral"), N_("Dados"), N_("Nodes"), N_("Animação"), N_("Vídeo"),
                                                  N_("Texturização"), N_("Ajuda") };
    return group >= 0 && group < EDG_COUNT ? names[group] : "?";
}

int editor_group_editors(int group, int* out, int cap) {
    if (group < 0 || group >= EDG_COUNT) return 0;
    int n = 0;
    for (int i = 0; i < 12 && k_group_editors[group][i] >= 0; i++)
        if (n < cap) out[n++] = k_group_editors[group][i];
    return n;
}

int editor_type_group(int editor) {
    for (int g = 0; g < EDG_COUNT; g++)
        for (int i = 0; i < 12 && k_group_editors[g][i] >= 0; i++)
            if (k_group_editors[g][i] == editor) return g;
    return -1;
}

int editor_type_cycle(int editor, int current) {
    if (editor == ED_IMAGE && current == ED_IMAGE) return ED_UV; // Shift+F10: Image Editor <-> UV Editor
    if (editor == ED_IMAGE && current == ED_UV) return ED_IMAGE;
    if (editor == ED_DOPESHEET && current == ED_DOPESHEET) return ED_TIMELINE; // Shift+F12: Dope Sheet <-> Timeline
    if (editor == ED_DOPESHEET && current == ED_TIMELINE) return ED_DOPESHEET;
    if (editor == ED_SHADER && current == ED_SHADER) return ED_GEONODES; // Shift+F3: Shader Editor -> Geometry Nodes (Blender's order)
    if (editor == ED_SHADER && current == ED_GEONODES) return ED_COMPOSITOR; // -> Compositor
    if (editor == ED_SHADER && current == ED_COMPOSITOR) return ED_SIMNODES; // then the simulation nodes
    if (editor == ED_SHADER && current == ED_SIMNODES) return ED_CROWDNODES; // then the crowd nodes
    if (editor == ED_SHADER && current == ED_CROWDNODES) return ED_TEXGRAPH; // then the texture graph (I33)
    if (editor == ED_SHADER && current == ED_TEXGRAPH) return ED_SHADER;
    return editor;
}

static int node_alloc(Screen* s) {
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (!s->n[i].used) {
            memset(&s->n[i], 0, sizeof s->n[i]);
            s->n[i].used = true;
            s->n[i].parent = -1;
            s->n[i].child[0] = s->n[i].child[1] = -1;
            return i;
        }
    return -1;
}

static int new_area(Screen* s, int editor) {
    int i = node_alloc(s);
    if (i < 0) return -1;
    s->n[i].split = SPLIT_NONE;
    s->n[i].editor = editor;
    s->n[i].area_id = s->id_base + ++s->next_id;
    return i;
}

static int new_split(Screen* s, int kind, float ratio, int a, int b) {
    int i = node_alloc(s);
    if (i < 0) return -1;
    s->n[i].split = kind;
    s->n[i].ratio = ratio;
    s->n[i].child[0] = a;
    s->n[i].child[1] = b;
    s->n[a].parent = s->n[b].parent = i;
    return i;
}

void screen_init_empty(Screen* s, int id_base) {
    memset(s, 0, sizeof *s);
    s->id_base = id_base;
    s->root = new_area(s, ED_VIEW3D);
}

void screen_init_layout(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, tl = new_area(s, ED_TIMELINE), ol = new_area(s, ED_OUTLINER), pr = new_area(s, ED_PROPERTIES);
    int left = new_split(s, SPLIT_ROWS, 0.86f, view, tl), right = new_split(s, SPLIT_ROWS, 0.32f, ol, pr);
    s->root = new_split(s, SPLIT_COLS, 0.80f, left, right);
}

void screen_init_shading(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, ne = new_area(s, ED_SHADER), ol = new_area(s, ED_OUTLINER), pr = new_area(s, ED_PROPERTIES);
    // The Asset Browser beside the Shader Editor (Blender's Shading has its File Browser on the left; Unreal shows the
    // Content Browser along the bottom): materials and textures drag straight into the nodes
    int as = new_area(s, ED_ASSETS);
    int bottom = new_split(s, SPLIT_COLS, 0.62f, ne, as);
    int left = new_split(s, SPLIT_ROWS, 0.55f, view, bottom), right = new_split(s, SPLIT_ROWS, 0.32f, ol, pr);
    s->root = new_split(s, SPLIT_COLS, 0.80f, left, right);
}

void screen_init_uv(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, uv = new_area(s, ED_UV), ol = new_area(s, ED_OUTLINER), pr = new_area(s, ED_PROPERTIES);
    int left = new_split(s, SPLIT_COLS, 0.5f, uv, view), right = new_split(s, SPLIT_ROWS, 0.32f, ol, pr);
    s->root = new_split(s, SPLIT_COLS, 0.80f, left, right);
}

void screen_init_animation(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, ds = new_area(s, ED_DOPESHEET), ge = new_area(s, ED_GRAPH), tl = new_area(s, ED_ANIM_TIMELINE);
    int ly = new_area(s, ED_ANIMLAYERS), pk = new_area(s, ED_PICKER), pr = new_area(s, ED_PROPERTIES);
    int pl = new_area(s, ED_POSELIB); // the Pose Library next to the Graph Editor (sugestão #102)
    int editors = new_split(s, SPLIT_COLS, 0.42f, ds, new_split(s, SPLIT_COLS, 0.62f, ge, pl));
    int bottom = new_split(s, SPLIT_ROWS, 0.62f, editors, tl); // the Animation Timeline: toolbar, rows of keys
    int left = new_split(s, SPLIT_ROWS, 0.52f, view, bottom);
    int right_top = new_split(s, SPLIT_ROWS, 0.42f, ly, pk);
    int right = new_split(s, SPLIT_ROWS, 0.55f, right_top, pr);
    s->root = new_split(s, SPLIT_COLS, 0.78f, left, right);
}

void screen_init_animgraph(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, tl = new_area(s, ED_TIMELINE), ag = new_area(s, ED_ANIMGRAPH);
    int left = new_split(s, SPLIT_ROWS, 0.80f, view, tl);
    s->root = new_split(s, SPLIT_COLS, 0.38f, left, ag);
}

// Hard Surface: a big 3D viewport (its toolbar is the modeling one) | Outliner over Properties.
void screen_init_hardsurface(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, ol = new_area(s, ED_OUTLINER), pr = new_area(s, ED_PROPERTIES);
    int right = new_split(s, SPLIT_ROWS, 0.30f, ol, pr);
    s->root = new_split(s, SPLIT_COLS, 0.82f, view, right);
}

// Sculpting (Blender's workspace): a big 3D viewport with the sculpt toolbar | Outliner over Properties.
void screen_init_sculpt(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, ol = new_area(s, ED_OUTLINER), pr = new_area(s, ED_PROPERTIES);
    int right = new_split(s, SPLIT_ROWS, 0.25f, ol, pr);
    s->root = new_split(s, SPLIT_COLS, 0.80f, view, right);
}

// --- Layout -------------------------------------------------------------------------------------------------------

static void hide(Screen* s, int i) {
    ScreenNode* n = &s->n[i];
    n->w = n->h = 0.0f;
    if (n->split != SPLIT_NONE) {
        hide(s, n->child[0]);
        hide(s, n->child[1]);
    }
}

static float g_stack_w; // screen_set_stack_width
static bool g_widen;    // screen_set_min_side

void screen_set_stack_width(float stack_w) { g_stack_w = stack_w > 0.0f ? stack_w : 0.0f; }
void screen_set_min_side(bool on) { g_widen = on; }

// The direction a split is laid out in: a column split stacked as rows on a tall, narrow screen (layout_node).
bool screen_split_cols(const ScreenNode* n) { return n->split == SPLIT_COLS && !n->stacked; }
static bool lays_cols(const ScreenNode* n) { return screen_split_cols(n); }

static void layout_node(Screen* s, int i, float x, float y, float w, float h, float gap, float min_size) {
    ScreenNode* n = &s->n[i];
    n->x = x;
    n->y = y;
    n->w = w;
    n->h = h;
    n->stacked = false;
    if (n->split == SPLIT_NONE) return;
    float ratio = n->ratio;
    if (n->split == SPLIT_COLS && g_stack_w > 0.0f && h > w * 1.1f) {
        float tw = w - gap, narrow = fminf(tw * ratio, tw * (1.0f - ratio));
        if (narrow < g_stack_w) { // too narrow side by side: one over the other, the smaller one at least a third
            n->stacked = true;
            ratio = fminf(fmaxf(ratio, 0.33f), 0.67f);
        }
    }
    bool cols = lays_cols(n);
    float total = (cols ? w : h) - gap;
    if (total < 0.0f) total = 0.0f;
    float first = floorf(total * ratio + 0.5f);
    // Keep both sides usable when there is room (a small window shrinks them proportionally instead).
    if (total >= 2.0f * min_size) first = fminf(fmaxf(first, min_size), total - min_size);
    // Phone held sideways (screen_set_min_side): a side column gets a bit more than the stacking width, so the
    // Properties' three fields show their numbers, while the other side stays the larger one.
    float side = 1.3f * g_stack_w;
    if (cols && g_widen && g_stack_w > 0.0f && total >= 2.5f * side) {
        if (first < side && first <= total - first) first = side;
        else if (total - first < side && total - first < first) first = total - side;
    }
    float second = total - first;
    if (cols) {
        layout_node(s, n->child[0], x, y, first, h, gap, min_size);
        layout_node(s, n->child[1], x + first + gap, y, second, h, gap, min_size);
    } else {
        layout_node(s, n->child[0], x, y, w, first, gap, min_size);
        layout_node(s, n->child[1], x, y + first + gap, w, second, gap, min_size);
    }
}

void screen_layout(Screen* s, float x, float y, float w, float h, float gap, float min_size, int maximized_area) {
    int m = maximized_area >= 0 ? screen_find_area(s, maximized_area) : -1;
    if (m >= 0) {
        hide(s, s->root);
        ScreenNode* n = &s->n[m];
        n->x = x;
        n->y = y;
        n->w = w;
        n->h = h;
        return;
    }
    layout_node(s, s->root, x, y, w, h, gap, min_size);
}

int screen_area_at(const Screen* s, float px, float py) {
    for (int i = 0; i < SCREEN_MAX_NODES; i++) {
        const ScreenNode* n = &s->n[i];
        if (n->used && n->split == SPLIT_NONE && n->w > 0.0f && n->h > 0.0f && px >= n->x && py >= n->y &&
            px < n->x + n->w && py < n->y + n->h)
            return i;
    }
    return -1;
}

int screen_find_area(const Screen* s, int area_id) {
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (s->n[i].used && s->n[i].split == SPLIT_NONE && s->n[i].area_id == area_id) return i;
    return -1;
}

int screen_first_editor(const Screen* s, int editor) {
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (s->n[i].used && s->n[i].split == SPLIT_NONE && s->n[i].editor == editor) return i;
    return -1;
}

int screen_area_count(const Screen* s) {
    int c = 0;
    for (int i = 0; i < SCREEN_MAX_NODES; i++) c += s->n[i].used && s->n[i].split == SPLIT_NONE;
    return c;
}

// The gap between a split's children, as a rectangle.
static void border_rect(const Screen* s, int i, float* x0, float* y0, float* x1, float* y1) {
    const ScreenNode* n = &s->n[i];
    const ScreenNode* a = &s->n[n->child[0]];
    const ScreenNode* b = &s->n[n->child[1]];
    if (lays_cols(n)) {
        *x0 = a->x + a->w;
        *x1 = b->x;
        *y0 = n->y;
        *y1 = n->y + n->h;
    } else {
        *y0 = a->y + a->h;
        *y1 = b->y;
        *x0 = n->x;
        *x1 = n->x + n->w;
    }
}

int screen_border_at(const Screen* s, float px, float py, float tol) {
    int best = -1;
    float best_d = 1e30f;
    for (int i = 0; i < SCREEN_MAX_NODES; i++) {
        const ScreenNode* n = &s->n[i];
        if (!n->used || n->split == SPLIT_NONE || n->w <= 0.0f || n->h <= 0.0f) continue;
        float x0, y0, x1, y1;
        border_rect(s, i, &x0, &y0, &x1, &y1);
        bool cols = lays_cols(n);
        float along = cols ? py : px, lo = cols ? y0 : x0, hi = cols ? y1 : x1;
        if (along < lo || along > hi) continue;
        float c = cols ? (x0 + x1) * 0.5f : (y0 + y1) * 0.5f, d = fabsf((cols ? px : py) - c);
        float half = (cols ? x1 - x0 : y1 - y0) * 0.5f + tol;
        if (d <= half && d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

void screen_drag_border(Screen* s, int split, float px, float py, float min_size) {
    if (split < 0 || split >= SCREEN_MAX_NODES || !s->n[split].used || s->n[split].split == SPLIT_NONE) return;
    ScreenNode* n = &s->n[split];
    bool cols = lays_cols(n);
    float x0, y0, x1, y1;
    border_rect(s, split, &x0, &y0, &x1, &y1);
    float gap = cols ? x1 - x0 : y1 - y0;
    float total = (cols ? n->w : n->h) - gap;
    if (total <= 1.0f) return;
    float first = (cols ? px - n->x : py - n->y) - gap * 0.5f;
    if (total >= 2.0f * min_size) first = fminf(fmaxf(first, min_size), total - min_size);
    n->ratio = fminf(fmaxf(first / total, 0.02f), 0.98f);
}

// --- Editing the tree ---------------------------------------------------------------------------------------------

int screen_split(Screen* s, int area, int kind) {
    if (area < 0 || area >= SCREEN_MAX_NODES || !s->n[area].used || s->n[area].split != SPLIT_NONE) return -1;
    if (kind != SPLIT_COLS && kind != SPLIT_ROWS) return -1;
    int b = new_area(s, s->n[area].editor);
    if (b < 0) return -1;
    int parent = s->n[area].parent;
    int sp = new_split(s, kind, 0.5f, area, b);
    if (sp < 0) {
        s->n[b].used = false;
        return -1;
    }
    s->n[sp].parent = parent;
    if (parent < 0) s->root = sp;
    else s->n[parent].child[s->n[parent].child[0] == area ? 0 : 1] = sp;
    return b;
}

bool screen_close(Screen* s, int area) {
    if (area < 0 || area >= SCREEN_MAX_NODES || !s->n[area].used || s->n[area].split != SPLIT_NONE) return false;
    int parent = s->n[area].parent;
    if (parent < 0) return false; // the last area stays
    int sibling = s->n[parent].child[s->n[parent].child[0] == area ? 1 : 0];
    int grand = s->n[parent].parent;
    s->n[sibling].parent = grand;
    if (grand < 0) s->root = sibling;
    else s->n[grand].child[s->n[grand].child[0] == parent ? 0 : 1] = sibling;
    s->n[area].used = false;
    s->n[parent].used = false;
    return true;
}

static void free_subtree(Screen* s, int i) {
    if (s->n[i].split != SPLIT_NONE) {
        free_subtree(s, s->n[i].child[0]);
        free_subtree(s, s->n[i].child[1]);
    }
    s->n[i].used = false;
}

bool screen_join(Screen* s, int split, int keep) {
    if (split < 0 || split >= SCREEN_MAX_NODES || !s->n[split].used || s->n[split].split == SPLIT_NONE) return false;
    keep = keep ? 1 : 0;
    int kept = s->n[split].child[keep], dropped = s->n[split].child[1 - keep], parent = s->n[split].parent;
    free_subtree(s, dropped);
    s->n[kept].parent = parent;
    if (parent < 0) s->root = kept;
    else s->n[parent].child[s->n[parent].child[0] == split ? 0 : 1] = kept;
    s->n[split].used = false;
    return true;
}

void screen_swap_children(Screen* s, int split) {
    if (split < 0 || split >= SCREEN_MAX_NODES || !s->n[split].used || s->n[split].split == SPLIT_NONE) return;
    ScreenNode* n = &s->n[split];
    int t = n->child[0];
    n->child[0] = n->child[1];
    n->child[1] = t;
    n->ratio = 1.0f - n->ratio;
}

// --- Corner action zones --------------------------------------------------------------------------------------------

int screen_corner_at(const Screen* s, float px, float py, float size, int* corner) {
    for (int i = 0; i < SCREEN_MAX_NODES; i++) {
        const ScreenNode* n = &s->n[i];
        if (!n->used || n->split != SPLIT_NONE || n->w <= 0.0f || n->h <= 0.0f) continue;
        if (px < n->x || py < n->y || px >= n->x + n->w || py >= n->y + n->h) continue;
        // Areas don't overlap, so only this one can hold the point; in a small area two zones may overlap: the
        // nearest corner wins.
        int best = -1;
        float best_d = size * size;
        for (int c = 0; c < 4; c++) {
            float dx = (c & 1) ? n->x + n->w - px : px - n->x, dy = (c & 2) ? n->y + n->h - py : py - n->y;
            float d = dx * dx + dy * dy;
            if (d <= best_d) {
                best_d = d;
                best = c;
            }
        }
        if (best < 0) return -1;
        if (corner) *corner = best;
        return i;
    }
    return -1;
}

int screen_split_at(Screen* s, int area, int kind, float px, float py, float gap, float min_size, int corner) {
    if (area < 0 || area >= SCREEN_MAX_NODES || !s->n[area].used || s->n[area].split != SPLIT_NONE) return -1;
    const ScreenNode* n = &s->n[area];
    bool cols = kind == SPLIT_COLS;
    float total = (cols ? n->w : n->h) - gap, first = (cols ? px - n->x : py - n->y) - gap * 0.5f;
    if (total < 2.0f * min_size || first < min_size || first > total - min_size) return -1;
    float ratio = first / total;
    int b = screen_split(s, area, kind);
    if (b < 0) return -1;
    int sp = s->n[b].parent;
    s->n[sp].ratio = ratio;
    // The corner's side is the new area: left for a left corner (cols), top for a top corner (rows).
    bool new_first = cols ? !(corner & 1) : !(corner & 2);
    if (new_first) {
        s->n[sp].child[0] = b;
        s->n[sp].child[1] = area;
    }
    return b;
}

#define JOIN_TOL 1.5f

int screen_join_dir(const Screen* s, int area, int target, float gap) {
    if (area == target || area < 0 || target < 0 || area >= SCREEN_MAX_NODES || target >= SCREEN_MAX_NODES) return -1;
    const ScreenNode *a = &s->n[area], *t = &s->n[target];
    if (!a->used || !t->used || a->split != SPLIT_NONE || t->split != SPLIT_NONE || a->w <= 0.0f || t->w <= 0.0f) return -1;
    float tol = gap + JOIN_TOL;
    // Along the shared edge, area's span must lie within target's (target may be longer: it gets split).
    bool vfit = a->y >= t->y - JOIN_TOL && a->y + a->h <= t->y + t->h + JOIN_TOL;
    bool hfit = a->x >= t->x - JOIN_TOL && a->x + a->w <= t->x + t->w + JOIN_TOL;
    if (vfit && fabsf(t->x + t->w + gap - a->x) <= tol) return 0;
    if (vfit && fabsf(a->x + a->w + gap - t->x) <= tol) return 1;
    if (hfit && fabsf(t->y + t->h + gap - a->y) <= tol) return 2;
    if (hfit && fabsf(a->y + a->h + gap - t->y) <= tol) return 3;
    return -1;
}

typedef struct LeafRect {
    int editor, area_id;
    float x, y, w, h;
} LeafRect;

static void collect_leaves(const Screen* s, int i, LeafRect* out, int* n) {
    const ScreenNode* nd = &s->n[i];
    if (nd->split == SPLIT_NONE) {
        if (*n < SCREEN_MAX_NODES) out[(*n)++] = (LeafRect){ nd->editor, nd->area_id, nd->x, nd->y, nd->w, nd->h };
        return;
    }
    collect_leaves(s, nd->child[0], out, n);
    collect_leaves(s, nd->child[1], out, n);
}

static bool is_ancestor(const Screen* s, int anc, int i) {
    for (; i >= 0; i = s->n[i].parent)
        if (i == anc) return true;
    return false;
}

// A guillotine tree over leaves[idx[0..n)] (rectangles that tile their bounding box): find a gap crossing the whole
// box without cutting a rectangle, split there, recurse. Returns the node, -1 when no such cut exists or no room.
static int build_guillotine(Screen* s, const LeafRect* L, int* idx, int n, int depth) {
    if (n <= 0 || depth > 40) return -1;
    if (n == 1) {
        int i = node_alloc(s);
        if (i < 0) return -1;
        s->n[i].split = SPLIT_NONE;
        s->n[i].editor = L[idx[0]].editor;
        s->n[i].area_id = L[idx[0]].area_id;
        return i;
    }
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int k = 0; k < n; k++) {
        const LeafRect* r = &L[idx[k]];
        x0 = fminf(x0, r->x);
        y0 = fminf(y0, r->y);
        x1 = fmaxf(x1, r->x + r->w);
        y1 = fmaxf(y1, r->y + r->h);
    }
    for (int kind = SPLIT_COLS; kind <= SPLIT_ROWS; kind++) {
        bool cols = kind == SPLIT_COLS;
        for (int c = 0; c < n; c++) {
            float cut = cols ? L[idx[c]].x + L[idx[c]].w : L[idx[c]].y + L[idx[c]].h;
            if (cut >= (cols ? x1 : y1) - JOIN_TOL) continue;
            int first[SCREEN_MAX_NODES], second[SCREEN_MAX_NODES], nf = 0, ns = 0;
            float next = 1e30f;
            bool ok = true;
            for (int k = 0; k < n && ok; k++) {
                const LeafRect* r = &L[idx[k]];
                float lo = cols ? r->x : r->y, hi = lo + (cols ? r->w : r->h);
                if (hi <= cut + JOIN_TOL) first[nf++] = idx[k];
                else if (lo >= cut - JOIN_TOL) {
                    second[ns++] = idx[k];
                    next = fminf(next, lo);
                } else ok = false;
            }
            if (!ok || nf == 0 || ns == 0) continue;
            float total = (cols ? x1 - x0 : y1 - y0) - fmaxf(next - cut, 0.0f);
            float ratio = total > 1.0f ? (cut - (cols ? x0 : y0)) / total : 0.5f;
            int a = build_guillotine(s, L, first, nf, depth + 1);
            int b = a >= 0 ? build_guillotine(s, L, second, ns, depth + 1) : -1;
            if (b < 0) return -1;
            return new_split(s, kind, fminf(fmaxf(ratio, 0.02f), 0.98f), a, b);
        }
    }
    return -1;
}

bool screen_join_areas(Screen* s, int area, int target, float gap) {
    int dir = screen_join_dir(s, area, target, gap);
    if (dir < 0) return false;
    int parent = s->n[area].parent;
    if (parent >= 0 && parent == s->n[target].parent) { // plain siblings: the split simply goes
        const ScreenNode* p = &s->n[parent];
        return screen_join(s, parent, p->child[0] == area ? 0 : 1);
    }
    // The common ancestor: its leaves get new rectangles, then its subtree is rebuilt in a copy.
    int lca = parent;
    while (lca >= 0 && !is_ancestor(s, lca, target)) lca = s->n[lca].parent;
    if (lca < 0) return false;
    LeafRect L[SCREEN_MAX_NODES + 2];
    int n = 0;
    collect_leaves(s, lca, L, &n);
    int ai = -1, ti = -1;
    for (int k = 0; k < n; k++) {
        if (L[k].area_id == s->n[area].area_id) ai = k;
        if (L[k].area_id == s->n[target].area_id) ti = k;
    }
    if (ai < 0 || ti < 0) return false;
    LeafRect a = L[ai], t = L[ti];
    LeafRect grown = a, rest[2];
    int nrest = 0;
    bool horizontal = dir <= 1; // target beside area: the remainders sit above and below area's span
    if (horizontal) {
        grown.x = fminf(a.x, t.x);
        grown.w = fmaxf(a.x + a.w, t.x + t.w) - grown.x;
        if (a.y - t.y > gap + JOIN_TOL) rest[nrest++] = (LeafRect){ t.editor, t.area_id, t.x, t.y, t.w, a.y - gap - t.y };
        else grown.y = t.y, grown.h = a.y + a.h - t.y;
        if (t.y + t.h - (a.y + a.h) > gap + JOIN_TOL)
            rest[nrest++] = (LeafRect){ t.editor, t.area_id, t.x, a.y + a.h + gap, t.w, t.y + t.h - (a.y + a.h + gap) };
        else grown.h = t.y + t.h - grown.y;
    } else {
        grown.y = fminf(a.y, t.y);
        grown.h = fmaxf(a.y + a.h, t.y + t.h) - grown.y;
        if (a.x - t.x > gap + JOIN_TOL) rest[nrest++] = (LeafRect){ t.editor, t.area_id, t.x, t.y, a.x - gap - t.x, t.h };
        else grown.x = t.x, grown.w = a.x + a.w - t.x;
        if (t.x + t.w - (a.x + a.w) > gap + JOIN_TOL)
            rest[nrest++] = (LeafRect){ t.editor, t.area_id, a.x + a.w + gap, t.y, t.x + t.w - (a.x + a.w + gap), t.h };
        else grown.w = t.x + t.w - grown.x;
    }
    Screen* c = malloc(sizeof *c);
    if (!c) return false;
    *c = *s;
    if (nrest == 2) rest[1].area_id = c->id_base + ++c->next_id; // the second remainder is a new area
    L[ai] = grown;
    if (nrest > 0) L[ti] = rest[0];
    else L[ti] = L[--n];
    if (nrest == 2) L[n++] = rest[1];
    // Free the old subtree in the copy (the root of it is reused by the rebuild's allocation order: fine either way).
    int lca_parent = s->n[lca].parent;
    free_subtree(c, lca);
    int idx[SCREEN_MAX_NODES + 2];
    for (int k = 0; k < n; k++) idx[k] = k;
    int built = build_guillotine(c, L, idx, n, 0);
    if (built < 0) {
        free(c);
        return false;
    }
    c->n[built].parent = lca_parent;
    if (lca_parent < 0) c->root = built;
    else c->n[lca_parent].child[c->n[lca_parent].child[0] == lca ? 0 : 1] = built;
    *s = *c;
    free(c);
    return true;
}

bool screen_swap_areas(Screen* s, int a, int b) {
    if (a == b || a < 0 || b < 0 || a >= SCREEN_MAX_NODES || b >= SCREEN_MAX_NODES) return false;
    ScreenNode *x = &s->n[a], *y = &s->n[b];
    if (!x->used || !y->used || x->split != SPLIT_NONE || y->split != SPLIT_NONE) return false;
    int e = x->editor, id = x->area_id;
    x->editor = y->editor;
    x->area_id = y->area_id;
    y->editor = e;
    y->area_id = id;
    return true;
}

// --- Text form ----------------------------------------------------------------------------------------------------

static bool write_node(const Screen* s, int i, char* out, size_t cap, size_t* len) {
    const ScreenNode* n = &s->n[i];
    int w;
    if (n->split == SPLIT_NONE) w = snprintf(out + *len, cap - *len, "%s", editor_type_code(n->editor));
    else w = snprintf(out + *len, cap - *len, "%c%.4f", n->split == SPLIT_COLS ? 'C' : 'R', n->ratio);
    if (w < 0 || (size_t)w >= cap - *len) return false;
    *len += (size_t)w;
    if (n->split == SPLIT_NONE) return true;
    if (*len + 2 >= cap) return false;
    out[(*len)++] = '(';
    out[*len] = '\0';
    if (!write_node(s, n->child[0], out, cap, len)) return false;
    if (*len + 3 >= cap) return false;
    out[(*len)++] = ')';
    out[(*len)++] = '(';
    out[*len] = '\0';
    if (!write_node(s, n->child[1], out, cap, len)) return false;
    if (*len + 2 >= cap) return false;
    out[(*len)++] = ')';
    out[*len] = '\0';
    return true;
}

bool screen_to_text(const Screen* s, char* out, size_t cap) {
    if (cap < 2) return false;
    size_t len = 0;
    out[0] = '\0';
    // A single area is written in parentheses, "(VIEW_3D)", so the text never starts with a bare code.
    if (s->n[s->root].split == SPLIT_NONE) {
        int w = snprintf(out, cap, "(%s)", editor_type_code(s->n[s->root].editor));
        return w > 0 && (size_t)w < cap;
    }
    return write_node(s, s->root, out, cap, &len);
}

// Recursive descent over "C0.5(child)(child)" / "R0.5(...)(...)" / "(CODE)".
static int parse_node(Screen* s, const char** p, int depth) {
    if (depth > 32) return -1;
    const char* q = *p;
    // a split is the letter and its ratio ("C0.5"); an area code may start with C or R too ("COMPOSITOR")
    if ((*q == 'C' || *q == 'R') && ((q[1] >= '0' && q[1] <= '9') || q[1] == '.')) {
        int kind = *q == 'C' ? SPLIT_COLS : SPLIT_ROWS;
        char* end = NULL;
        float ratio = strtof(q + 1, &end);
        if (end == q + 1 || !(ratio > 0.0f && ratio < 1.0f) || *end != '(') return -1;
        q = end + 1;
        int a = parse_node(s, &q, depth + 1);
        if (a < 0 || *q != ')' || q[1] != '(') return -1;
        q += 2;
        int b = parse_node(s, &q, depth + 1);
        if (b < 0 || *q != ')') return -1;
        q++;
        *p = q;
        return new_split(s, kind, ratio, a, b);
    }
    if (*q != '(') { // an area: "CODE" (the parentheses belong to the parent, or to the root's "(CODE)")
        for (int e = 0; e < ED_COUNT; e++) {
            size_t n = strlen(k_codes[e]);
            if (strncmp(q, k_codes[e], n) == 0 && (q[n] == ')' || q[n] == '\0')) {
                *p = q + n;
                return new_area(s, e);
            }
        }
        return -1;
    }
    q++; // "(CODE)" at the root
    int a = parse_node(s, &q, depth + 1);
    if (a < 0 || *q != ')') return -1;
    *p = q + 1;
    return a;
}

bool screen_from_text(Screen* s, const char* text, int id_base) {
    if (!text || !text[0]) return false;
    Screen* t = malloc(sizeof *t);
    if (!t) return false;
    memset(t, 0, sizeof *t);
    t->id_base = id_base;
    const char* p = text;
    int root = parse_node(t, &p, 0);
    bool ok = root >= 0 && *p == '\0';
    if (ok) {
        t->root = root;
        t->n[root].parent = -1;
        *s = *t;
    }
    free(t);
    return ok;
}

void screen_init_retopo(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, ol = new_area(s, ED_OUTLINER), pr = new_area(s, ED_PROPERTIES);
    int right = new_split(s, SPLIT_ROWS, 0.30f, ol, pr);
    s->root = new_split(s, SPLIT_COLS, 0.80f, view, right);
}

// Texturing, like Substance Painter's default layout: the 3D viewport (its toolbar is the painting one) beside the 2D
// view, the shelf under them; the Layers (with the texture set list) over the texturing Properties on the right.
void screen_init_texturing(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, v2 = new_area(s, ED_TEX2D), sh = new_area(s, ED_TEXSHELF);
    int ly = new_area(s, ED_TEXLAYERS), pr = new_area(s, ED_TEXPROPS);
    int views = new_split(s, SPLIT_COLS, 0.58f, view, v2);
    int left = new_split(s, SPLIT_ROWS, 0.76f, views, sh);
    int right = new_split(s, SPLIT_ROWS, 0.48f, ly, pr);
    s->root = new_split(s, SPLIT_COLS, 0.76f, left, right);
}

// Lighting: a big 3D view (Rendered) over the Light Editor | Outliner over Properties
void screen_init_lighting(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, lights = new_area(s, ED_LIGHTS);
    int ol = new_area(s, ED_OUTLINER), pr = new_area(s, ED_PROPERTIES);
    int left = new_split(s, SPLIT_ROWS, 0.70f, view, lights);
    int right = new_split(s, SPLIT_ROWS, 0.36f, ol, pr);
    s->root = new_split(s, SPLIT_COLS, 0.76f, left, right);
}

// Compositing (Blender's workspace): the Compositor, showing the Viewer as its backdrop, over the timeline; on the right
// the Image Editor (the Viewer and the render result) over Properties.
void screen_init_compositing(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int ne = s->root;
    s->n[ne].editor = ED_COMPOSITOR;
    int tl = new_area(s, ED_TIMELINE), im = new_area(s, ED_IMAGE), pr = new_area(s, ED_PROPERTIES);
    int left = new_split(s, SPLIT_ROWS, 0.86f, ne, tl);
    int right = new_split(s, SPLIT_ROWS, 0.48f, im, pr);
    s->root = new_split(s, SPLIT_COLS, 0.70f, left, right);
}

// Rigging: a big 3D view (its sidebar opens on the rig panel) over the timeline | the Outliner, the face controls
// board and Properties.
void screen_init_rigging(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, tl = new_area(s, ED_TIMELINE), ol = new_area(s, ED_OUTLINER), fc = new_area(s, ED_FACECTRL);
    int pr = new_area(s, ED_PROPERTIES);
    int left = new_split(s, SPLIT_ROWS, 0.86f, view, tl);
    int lower = new_split(s, SPLIT_ROWS, 0.42f, fc, pr);
    int right = new_split(s, SPLIT_ROWS, 0.24f, ol, lower);
    s->root = new_split(s, SPLIT_COLS, 0.74f, left, right);
}

void screen_init_video(Screen* s, int id_base) {
    // Blender's Video Editing: the Sequencer's Preview beside Properties, the Sequencer below with the timeline under it
    screen_init_empty(s, id_base);
    int view = s->root, pr = new_area(s, ED_PROPERTIES), sq = new_area(s, ED_SEQUENCER), tl = new_area(s, ED_TIMELINE);
    s->n[view].editor = ED_SEQ_PREVIEW;
    int top = new_split(s, SPLIT_COLS, 0.76f, view, pr);
    int bottom = new_split(s, SPLIT_ROWS, 0.82f, sq, tl);
    s->root = new_split(s, SPLIT_ROWS, 0.48f, top, bottom);
}

// Simulation (EmberGen / LiquiGen): the 3D view (Material Preview: the gas and the liquid with their materials, live)
// over the simulation nodes and the timeline with the cache; on the right the Outliner over Properties (Physics).
void screen_init_simulation(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, ne = new_area(s, ED_SIMNODES), tl = new_area(s, ED_TIMELINE);
    int ol = new_area(s, ED_OUTLINER), pr = new_area(s, ED_PROPERTIES);
    int bottom = new_split(s, SPLIT_ROWS, 0.86f, ne, tl);
    int left = new_split(s, SPLIT_ROWS, 0.52f, view, bottom);
    int right = new_split(s, SPLIT_ROWS, 0.34f, ol, pr);
    s->root = new_split(s, SPLIT_COLS, 0.76f, left, right);
}

// Motion Tracking (Blender's workspace): the Movie Clip Editor on the left over the timeline (the Dope Sheet of the
// tracks in Blender), the 3D view looking through the solved camera over Properties on the right.
void screen_init_tracking(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int cl = s->root;
    s->n[cl].editor = ED_CLIP;
    int tl = new_area(s, ED_TIMELINE), view = new_area(s, ED_VIEW3D), pr = new_area(s, ED_PROPERTIES);
    int left = new_split(s, SPLIT_ROWS, 0.86f, cl, tl);
    int right = new_split(s, SPLIT_ROWS, 0.55f, view, pr);
    s->root = new_split(s, SPLIT_COLS, 0.60f, left, right);
}

// Rotoscoping (T2): the Rotoscoping editor (the clip with its masks) over the timeline; on the right the Compositor
// (the Mask node) over the Image Editor (the Viewer)
void screen_init_roto(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int ro = s->root;
    s->n[ro].editor = ED_ROTO;
    int tl = new_area(s, ED_TIMELINE), ne = new_area(s, ED_COMPOSITOR), im = new_area(s, ED_IMAGE);
    int left = new_split(s, SPLIT_ROWS, 0.88f, ro, tl);
    int right = new_split(s, SPLIT_ROWS, 0.5f, ne, im);
    s->root = new_split(s, SPLIT_COLS, 0.68f, left, right);
}

// Lookdev (plan item I43): the 3D view (its side panel opens on the Lookdev tab) over the timeline (the turntable's
// frames), the Image Editor (the render and the A/B comparison) over Properties on the right.
void screen_init_lookdev(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, tl = new_area(s, ED_TIMELINE), im = new_area(s, ED_IMAGE), pr = new_area(s, ED_PROPERTIES);
    int left = new_split(s, SPLIT_ROWS, 0.86f, view, tl);
    int right = new_split(s, SPLIT_ROWS, 0.5f, im, pr);
    s->root = new_split(s, SPLIT_COLS, 0.68f, left, right);
}

// Mocap (MC11): the assistant of the video mocap (its own videos, timeline and 3D views) beside the 3D viewport, where the
// result lands on the character, over the Outliner.
void screen_init_anim2d(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, ds = new_area(s, ED_DOPESHEET), tl = new_area(s, ED_TIMELINE);
    int ol = new_area(s, ED_OUTLINER), pr = new_area(s, ED_PROPERTIES);
    int bottom = new_split(s, SPLIT_ROWS, 0.72f, ds, tl);
    int left = new_split(s, SPLIT_ROWS, 0.68f, view, bottom);
    int right = new_split(s, SPLIT_ROWS, 0.30f, ol, pr);
    s->root = new_split(s, SPLIT_COLS, 0.78f, left, right);
}

void screen_init_mocap(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root;
    int mo = new_area(s, ED_MOCAP), ol = new_area(s, ED_OUTLINER);
    int right = new_split(s, SPLIT_ROWS, 0.62f, view, ol);
    s->root = new_split(s, SPLIT_COLS, 0.66f, mo, right);
}

// Crowd (wave 0.10): the 3D view over the crowd nodes beside the AnimGraph editor (the agent types' crowd graphs) and
// the timeline with the crowds' cache; on the right the Outliner over Properties.
void screen_init_crowd(Screen* s, int id_base) {
    screen_init_empty(s, id_base);
    int view = s->root, ne = new_area(s, ED_CROWDNODES), ag = new_area(s, ED_ANIMGRAPH), tl = new_area(s, ED_TIMELINE);
    int ol = new_area(s, ED_OUTLINER), pr = new_area(s, ED_PROPERTIES);
    int editors = new_split(s, SPLIT_COLS, 0.62f, ne, ag);
    int bottom = new_split(s, SPLIT_ROWS, 0.86f, editors, tl);
    int left = new_split(s, SPLIT_ROWS, 0.5f, view, bottom);
    int right = new_split(s, SPLIT_ROWS, 0.34f, ol, pr);
    s->root = new_split(s, SPLIT_COLS, 0.8f, left, right);
}
