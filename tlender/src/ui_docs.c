// The manual (Help > Manual, F1): chapters and topics on the left (or the search results), the page on the right.
// The text comes from docs.c (docs/manual_<lang>.md); this file only draws it and keeps the history.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "docs.h"
#include "docs_nodes.h"
#include "examples.h"
#include "image.h"
#include "ui.h"
#include "updater.h"
#include "viewtex.h"

static const ImGuiWindowFlags AREA_WINDOW = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

#define DOC_ID_LEN 80
#define DOC_HISTORY 64
#define DOC_MAX_HITS 64
#define DOC_TEXT 8192

// One manual state for every Manual editor (areas and floating windows show the same page).
static struct {
    char page[DOC_ID_LEN];               // topic id, chapter id or "index"
    char hist[DOC_HISTORY][DOC_ID_LEN];  // pages visited; hist[hist_pos] is the current one
    int hist_count, hist_pos;
    char query[128];
    char searched[128];                  // the query of hits[] (and its language)
    int searched_lang;
    DocHit hits[DOC_MAX_HITS];
    int hit_count;
    DocNodeHit node_hits[DOC_MAX_HITS];  // the nodes of the reference the query finds
    int node_hit_count;
    int jump_block;                      // scroll the page to this block when drawn (a search result), -1
    bool scroll_top, reveal;             // new page: scroll up, open its chapter in the tree
    bool focus_search;
    float text_scale;                    // A- / A+
    float nav_w;                         // left column width (UI pixels at scale 1)
} s_doc = { .page = "index", .searched_lang = -1, .jump_block = -1, .text_scale = 1.0f, .nav_w = 250.0f };

static void go(const char* id, int jump_block) {
    s_doc.jump_block = jump_block;
    s_doc.reveal = true;
    if (!strcmp(id, s_doc.page)) return;
    snprintf(s_doc.page, sizeof s_doc.page, "%s", id);
    s_doc.scroll_top = jump_block < 0;
    if (s_doc.hist_count == 0) { // the page the manual opened on
        snprintf(s_doc.hist[0], DOC_ID_LEN, "%s", "index");
        s_doc.hist_count = 1;
    }
    if (s_doc.hist_pos + 1 >= DOC_HISTORY) { // full: drop the oldest
        memmove(s_doc.hist[0], s_doc.hist[1], sizeof s_doc.hist[0] * (DOC_HISTORY - 1));
        s_doc.hist_pos--;
    }
    s_doc.hist_pos++;
    s_doc.hist_count = s_doc.hist_pos + 1; // going somewhere new drops the forward pages
    snprintf(s_doc.hist[s_doc.hist_pos], DOC_ID_LEN, "%s", id);
}

// A node page ("node:<key>") is the node reference's topic with that node opened.
static const char* page_topic(const char* page) { return strncmp(page, "node:", 5) ? page : "node-reference"; }

static void history_step(int dir) {
    int p = s_doc.hist_pos + dir;
    if (p < 0 || p >= s_doc.hist_count) return;
    s_doc.hist_pos = p;
    snprintf(s_doc.page, sizeof s_doc.page, "%s", s_doc.hist[p]);
    s_doc.scroll_top = true;
    s_doc.reveal = true;
    s_doc.jump_block = -1;
}

void app_manual_open(App* app, const char* page) {
    if (page && page[0]) {
        go(page, -1);
        s_doc.query[0] = '\0';
    }
    // Already shown: in an area of this workspace, or in a floating window (brought to the front).
    const Screen* sc = app_screen(app);
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (sc->n[i].used && sc->n[i].split == SPLIT_NONE && sc->n[i].editor == ED_MANUAL) return;
    for (int i = 0; i < TL_MAX_FLOATS; i++)
        if (app->floats[i].used && app->floats[i].editor == ED_MANUAL) {
            app->floats[i].raise = true;
            return;
        }
    ImGuiViewport* vp = igGetMainViewport();
    float r[4] = { 0, 0, vp->Size.x * 0.56f, vp->Size.y * 0.8f };
    r[0] = vp->Pos.x + (vp->Size.x - r[2]) * 0.5f;
    r[1] = vp->Pos.y + (vp->Size.y - r[3]) * 0.5f;
    app_float_open(app, ED_MANUAL, NULL, r);
}

// --- Text ----------------------------------------------------------------------------------------------------------

static float s_font; // page text size (unscaled)

static void push_size(float k) { igPushFont(NULL, s_font * k); }

// The block's text with the shortcuts filled in.
static const char* expand(App* app, const char* text) {
    static char buf[DOC_TEXT];
    docs_expand(text, &app->prefs.keymap, buf, sizeof buf);
    return buf;
}

// Text of a search result: the words around the first match (cut at character boundaries), "..." where cut.
static void snippet(const char* text, const char* query, char* out, size_t cap) {
    char first[64] = "";
    char q[128];
    docs_fold(query, q, sizeof q);
    sscanf(q, "%63s", first);
    // Folded text with the byte offset of each character, to cut the original.
    size_t len = strlen(text);
    char* f = malloc(len + 1);
    int* at = malloc(sizeof *at * (len + 1));
    if (!f || !at) {
        free(f);
        free(at);
        snprintf(out, cap, "%.*s", 120, text);
        return;
    }
    size_t n = 0;
    for (size_t i = 0; i < len;) {
        unsigned char c = (unsigned char)text[i];
        int bytes = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
        char one[8] = { 0 };
        memcpy(one, text + i, (size_t)bytes <= len - i ? (size_t)bytes : len - i);
        char folded[8];
        docs_fold(one, folded, sizeof folded);
        f[n] = folded[0] ? folded[0] : ' ';
        at[n++] = (int)i;
        i += (size_t)bytes;
    }
    f[n] = '\0';
    at[n] = (int)len;
    char* hit = first[0] ? strstr(f, first) : NULL;
    int c0 = hit ? (int)(hit - f) - 50 : 0, c1;
    if (c0 < 0) c0 = 0;
    while (c0 > 0 && f[c0 - 1] != ' ') c0--; // start at a word
    c1 = c0 + 150;
    if (c1 > (int)n) c1 = (int)n;
    snprintf(out, cap, "%s%.*s%s", c0 > 0 ? "..." : "", at[c1] - at[c0], text + at[c0], c1 < (int)n ? "..." : "");
    free(f);
    free(at);
}

// --- Page ----------------------------------------------------------------------------------------------------------

static const char* page_title(const Doc* d, const char* id) {
    int t = docs_find_topic(d, id);
    if (t >= 0) return d->topics[t].title;
    int c = docs_find_chapter(d, id);
    if (c >= 0) return d->chapters[c].title;
    return id;
}

static bool link(const char* label, const char* id) {
    igPushID_Str(id);
    bool hit = igTextLink(label);
    igPopID();
    return hit;
}

// Where a clicked link goes. Web addresses open in the system's browser; an example opens like File > Open (it asks
// about unsaved changes first).
static void follow_link(App* app, int kind, const char* target) {
    if (kind == DOC_LINK_PAGE) {
        go(target, -1);
    } else if (kind == DOC_LINK_WEB) {
        update_open_url(target);
    } else if (kind == DOC_LINK_EXAMPLE) {
        char path[TL_PATH_MAX];
        if (examples_path(target, path, sizeof path)) app_open_path_request(app, path);
        else app_set_status(app, "%s", TR("O projeto de exemplo não foi encontrado (pasta data/examples)"));
    }
}

// Wrapped text. With links, it is laid out word by word: each linked word is its own button, underlined.
static void rich_text(App* app, const char* text) {
    if (!docs_has_links(text)) {
        igTextWrapped("%s", text);
        return;
    }
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c origin = igGetCursorScreenPos();
    float width = fmaxf(40.0f, igGetContentRegionAvail().x), line = igGetTextLineHeight();
    float space = igCalcTextSize(" ", NULL, false, 0).x;
    float x = 0.0f, y = 0.0f;
    bool gap = false; // a space waits before the next word
    int n = 0, clicked_kind = DOC_LINK_NONE;
    static char clicked[DOC_TARGET_LEN];
    ImU32 text_col = igGetColorU32_Col(ImGuiCol_Text, 1.0f), link_col = igGetColorU32_Col(ImGuiCol_TextLink, 1.0f);
    DocSpan span;
    const char* cursor = text;
    while (docs_next_span(&cursor, &span)) {
        const char* p = span.text;
        const char* end = span.text + span.len;
        while (p < end) {
            if (*p == ' ') {
                gap = true;
                p++;
                continue;
            }
            const char* w = p;
            while (p < end && *p != ' ') p++;
            float ww = igCalcTextSize(w, p, false, 0).x;
            float before = gap && x > 0.0f ? space : 0.0f;
            bool wrapped = gap && x > 0.0f && x + before + ww > width;
            if (wrapped) {
                x = 0.0f;
                y += line;
                before = 0.0f;
            }
            ImVec2_c at = V2(origin.x + x + before, origin.y + y);
            bool is_link = span.kind != DOC_LINK_NONE;
            if (is_link) {
                // the space between two words of the same link belongs to it (no gap to miss)
                bool joined = before > 0.0f && w > span.text;
                float lead = joined ? before : 0.0f;
                igSetCursorScreenPos(V2(at.x - lead, at.y));
                igPushID_Int(n++);
                if (igInvisibleButton("##doclink", V2(ww + lead, line), 0)) {
                    clicked_kind = span.kind;
                    snprintf(clicked, sizeof clicked, "%s", span.target);
                }
                if (igIsItemHovered(0)) {
                    igSetMouseCursor(ImGuiMouseCursor_Hand);
                    if (span.kind == DOC_LINK_WEB) igSetTooltip("%s", span.target);
                }
                igPopID();
                ImDrawList_AddLine(dl, V2(at.x - lead, at.y + line - 1.0f), V2(at.x + ww, at.y + line - 1.0f), link_col, 1.0f);
            }
            ImDrawList_AddText_Vec2(dl, at, is_link ? link_col : text_col, w, p);
            if (span.bold) ImDrawList_AddText_Vec2(dl, V2(at.x + 1.0f, at.y), text_col, w, p); // faux bold: drawn twice
            x += before + ww;
            gap = false;
        }
    }
    igSetCursorScreenPos(origin);
    igDummy(V2(width, y + line));
    if (clicked_kind != DOC_LINK_NONE) follow_link(app, clicked_kind, clicked);
}

// --- Screenshots -----------------------------------------------------------------------------------------------------

#define DOC_IMAGES 24

typedef struct DocShot {
    char path[1300];
    TlImage tex; // bottom row first, like every TlImage
    bool failed;
} DocShot;

static DocShot s_shots[DOC_IMAGES];
static int s_shot_count, s_shot_zoom = -1;

static DocShot* shot_of(const char* file) {
    char dir[1100], path[1300];
    if (!docs_data_dir(dir, sizeof dir) || !docs_image_path(dir, i18n_language(), file, path, sizeof path)) return NULL;
    for (int i = 0; i < s_shot_count; i++)
        if (!strcmp(s_shots[i].path, path)) return &s_shots[i];
    if (s_shot_count >= DOC_IMAGES) return NULL;
    DocShot* im = &s_shots[s_shot_count++];
    memset(im, 0, sizeof *im);
    snprintf(im->path, sizeof im->path, "%s", path);
    int w = 0, h = 0;
    char err[200];
    uint8_t* rgba = png_read_rgba(path, &w, &h, err, sizeof err);
    if (!rgba) {
        im->failed = true;
        return im;
    }
    im->tex.texels = malloc((size_t)w * h * 4);
    if (im->tex.texels)
        for (int y = 0; y < h; y++) memcpy(im->tex.texels + (size_t)(h - 1 - y) * w, rgba + (size_t)y * w * 4, (size_t)w * 4);
    free(rgba);
    static int revision = 1;
    im->tex.width = w;
    im->tex.height = h;
    im->tex.revision = ++revision;
    snprintf(im->tex.path, sizeof im->tex.path, "manual:%d", revision);
    return im;
}

static bool shot_texture(App* app, DocShot* im, ImTextureRef_c* ref) {
    int tw = 0, th = 0;
    VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &im->tex, &tw, &th);
    ref->_TexData = NULL;
    ref->_TexID = (ImTextureID)(uintptr_t)set;
    return set != VK_NULL_HANDLE;
}

// A screenshot, as wide as the page allows (never larger than the file), with its caption; a click shows it large.
static void draw_shot(App* app, const DocBlock* b, int index) {
    DocShot* im = b->text2 ? shot_of(b->text2) : NULL;
    float sc = ui_s();
    if (!im || im->failed || !im->tex.texels) {
        igTextDisabled(TR("(imagem não encontrada: %s)"), b->text2 ? b->text2 : "");
        return;
    }
    float w = (float)im->tex.width * sc, h = (float)im->tex.height * sc;
    float maxw = fmaxf(40.0f, igGetContentRegionAvail().x);
    if (w > maxw) {
        h *= maxw / w;
        w = maxw;
    }
    ImVec2_c p = igGetCursorScreenPos();
    igPushID_Int(index);
    if (igInvisibleButton("##docimg", V2(w, h), 0)) s_shot_zoom = (int)(im - s_shots);
    bool hovered = igIsItemHovered(0);
    igPopID();
    ImDrawList* dl = igGetWindowDrawList();
    ImTextureRef_c ref;
    if (shot_texture(app, im, &ref)) ImDrawList_AddImage(dl, ref, p, V2(p.x + w, p.y + h), V2(0, 1), V2(1, 0), 0xFFFFFFFF);
    ImDrawList_AddRect(dl, p, V2(p.x + w, p.y + h), hovered ? g_theme.sel : COL32(0, 0, 0, 120), 2 * sc, 1.0f, 0);
    if (hovered) igSetTooltip("%s", TR("Clique para ver no tamanho original"));
    if (b->text && b->text[0]) {
        igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
        igTextWrapped("%s", b->text);
        igPopStyleColor(1);
    }
    igSpacing();
}

static void draw_shot_zoom(App* app) {
    static int drawn_frame = -1; // two Manual editors on screen draw the one window once
    if (s_shot_zoom < 0 || s_shot_zoom >= s_shot_count || drawn_frame == igGetFrameCount()) return;
    drawn_frame = igGetFrameCount();
    DocShot* im = &s_shots[s_shot_zoom];
    float sc = ui_s();
    ImGuiViewport* vp = igGetMainViewport();
    // the whole picture, shrunk to the screen when it is larger
    float k = fminf(1.0f, fminf((vp->Size.x * 0.95f - 30 * sc) / (float)im->tex.width,
                                (vp->Size.y * 0.92f - 60 * sc) / (float)im->tex.height));
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    bool open = true;
    if (igBegin(TR_ID("Imagem do manual"), &open,
                ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImTextureRef_c ref;
        if (shot_texture(app, im, &ref)) igImage(ref, V2(im->tex.width * k, im->tex.height * k), V2(0, 1), V2(1, 0));
        if (igIsWindowFocused(0) && igIsKeyPressed_Bool(ImGuiKey_Escape, false)) open = false;
    }
    igEnd();
    if (!open) s_shot_zoom = -1;
}

// Wrapped text whose block matches the search gets a soft highlight behind it.
static void text_block(App* app, const char* text, bool highlight, float indent) {
    ImDrawList* dl = igGetWindowDrawList();
    if (highlight) {
        ImDrawList_ChannelsSplit(dl, 2);
        ImDrawList_ChannelsSetCurrent(dl, 1);
    }
    igBeginGroup();
    if (indent > 0) igIndent(indent);
    rich_text(app, text);
    if (indent > 0) igUnindent(indent);
    igEndGroup();
    if (highlight) {
        ImDrawList_ChannelsSetCurrent(dl, 0);
        ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
        float pad = 3.0f * ui_s();
        ImDrawList_AddRectFilled(dl, V2(a.x - pad, a.y - pad * 0.5f), V2(igGetWindowPos().x + igGetWindowWidth() - pad, b.y + pad * 0.5f),
                                 COL32(255, 200, 60, 40), 3.0f * ui_s(), 0);
        ImDrawList_ChannelsMerge(dl);
    }
}

// A key chord drawn as a rounded key cap ("Ctrl+Z", "G / Shift+G").
static void key_caps(const char* text) {
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c sz = igCalcTextSize(text, NULL, false, 0);
    ImVec2_c p = igGetCursorScreenPos();
    float px = 5.0f * ui_s(), py = 1.0f * ui_s();
    ImDrawList_AddRectFilled(dl, V2(p.x, p.y - py), V2(p.x + sz.x + px * 2, p.y + sz.y + py), g_theme.widget, 4.0f * ui_s(), 0);
    ImDrawList_AddRect(dl, V2(p.x, p.y - py), V2(p.x + sz.x + px * 2, p.y + sz.y + py), theme_with_alpha(g_theme.text, 0.25f),
                       4.0f * ui_s(), 1.0f, 0);
    igSetCursorScreenPos(V2(p.x + px, p.y));
    igTextUnformatted(text, NULL);
}

static void keymap_table(App* app, int ctx_filter) {
    bool searching = s_doc.query[0] != '\0';
    for (int c = 0; c < KMC_COUNT; c++) {
        if (ctx_filter != KMC_COUNT && c != ctx_filter) continue;
        if (ctx_filter == KMC_COUNT) {
            push_size(1.12f);
            igSeparatorText(keymap_context_label((KmContext)c));
            igPopFont();
        }
        char id[32];
        snprintf(id, sizeof id, "##km%d", c);
        if (!igBeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp, V2(0, 0), 0))
            continue;
        igTableSetupColumn("a", ImGuiTableColumnFlags_WidthStretch, 2.0f, 0);
        igTableSetupColumn("b", ImGuiTableColumnFlags_WidthStretch, 1.0f, 0);
        for (int a = 0; a < KM_ACTION_COUNT; a++) {
            if ((int)keymap_action_context((KmAction)a) != c) continue;
            char chord[96], row[256];
            keymap_display_action(&app->prefs.keymap, (KmAction)a, chord, sizeof chord);
            snprintf(row, sizeof row, "%s %s", keymap_action_label((KmAction)a), chord);
            igTableNextRow(0, 0);
            if (searching && docs_match_any(row, s_doc.query))
                igTableSetBgColor(ImGuiTableBgTarget_RowBg1, COL32(255, 200, 60, 50), -1);
            igTableNextColumn();
            igTextWrapped("%s", keymap_action_label((KmAction)a));
            igTableNextColumn();
            if (chord[0]) key_caps(chord);
            else igTextDisabled("%s", TR("(sem atalho)"));
        }
        igEndTable();
    }
    igSpacing();
    if (ui_button(TR("Editar atalhos nas Preferências"), ICON_KEYBOARD, 0)) app->show_prefs = true;
}

static void draw_blocks(App* app, const Doc* d, int first, int count) {
    bool searching = s_doc.query[0] != '\0';
    float sc = ui_s();
    for (int i = first; i < first + count; i++) {
        const DocBlock* b = &d->blocks[i];
        if (i == s_doc.jump_block) {
            igSetScrollHereY(0.15f);
            s_doc.jump_block = -1;
        }
        switch (b->type) {
        case DOC_PARA: {
            const char* t = expand(app, b->text);
            text_block(app, t, searching && docs_match_any(t, s_doc.query), 0);
            igSpacing();
            break;
        }
        case DOC_HEADING:
            igDummy(V2(0, 6 * sc));
            push_size(1.3f);
            igTextWrapped("%s", b->text);
            igPopFont();
            igSpacing();
            break;
        case DOC_BULLET: {
            const char* t = expand(app, b->text);
            igBullet();
            igSameLine(0, 4 * sc);
            text_block(app, t, searching && docs_match_any(t, s_doc.query), 0);
            break;
        }
        case DOC_ROW:
        case DOC_ROW_HEAD: { // the whole table: this row and the ones after it
            int j = i;
            while (j < first + count && (d->blocks[j].type == DOC_ROW || d->blocks[j].type == DOC_ROW_HEAD)) j++;
            char id[32];
            snprintf(id, sizeof id, "##tbl%d", i);
            if (igBeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp,
                             V2(0, 0), 0)) {
                igTableSetupColumn("k", ImGuiTableColumnFlags_WidthStretch, 1.0f, 0);
                igTableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch, 2.4f, 0);
                for (int r = i; r < j; r++) {
                    const DocBlock* rb = &d->blocks[r];
                    bool head = rb->type == DOC_ROW_HEAD;
                    char k[512];
                    snprintf(k, sizeof k, "%s", expand(app, rb->text));
                    const char* v = expand(app, rb->text2 ? rb->text2 : "");
                    igTableNextRow(head ? ImGuiTableRowFlags_Headers : 0, 0);
                    if (!head && searching) {
                        char both[DOC_TEXT + 512];
                        snprintf(both, sizeof both, "%s %s", k, v);
                        if (docs_match_any(both, s_doc.query)) igTableSetBgColor(ImGuiTableBgTarget_RowBg1, COL32(255, 200, 60, 50), -1);
                    }
                    igTableNextColumn();
                    if (head) igTextDisabled("%s", k);
                    else key_caps(k);
                    igTableNextColumn();
                    if (head) igTextDisabled("%s", v);
                    else rich_text(app, v);
                }
                igEndTable();
            }
            igSpacing();
            i = j - 1;
            break;
        }
        case DOC_NOTE: {
            const char* t = expand(app, b->text);
            ImDrawList* dl = igGetWindowDrawList();
            ImDrawList_ChannelsSplit(dl, 2);
            ImDrawList_ChannelsSetCurrent(dl, 1);
            igDummy(V2(0, 2 * sc));
            igBeginGroup();
            igIndent(12 * sc);
            rich_text(app, t);
            igUnindent(12 * sc);
            igEndGroup();
            ImDrawList_ChannelsSetCurrent(dl, 0);
            ImVec2_c a = igGetItemRectMin(), e = igGetItemRectMax();
            float right = igGetWindowPos().x + igGetWindowWidth() - 4 * sc;
            bool hl = searching && docs_match_any(t, s_doc.query);
            ImDrawList_AddRectFilled(dl, V2(a.x, a.y - 4 * sc), V2(right, e.y + 4 * sc),
                                     hl ? COL32(255, 200, 60, 45) : theme_with_alpha(g_theme.sel, 0.14f), 4 * sc, 0);
            ImDrawList_AddRectFilled(dl, V2(a.x, a.y - 4 * sc), V2(a.x + 3 * sc, e.y + 4 * sc), g_theme.sel, 0, 0);
            ImDrawList_ChannelsMerge(dl);
            igDummy(V2(0, 6 * sc));
            break;
        }
        case DOC_SEE: {
            igTextDisabled("%s", TR("Veja também:"));
            char ids[512];
            snprintf(ids, sizeof ids, "%s", b->text);
            for (char* w = strtok(ids, " "); w; w = strtok(NULL, " ")) {
                const char* title = page_title(d, w);
                float tw = igCalcTextSize(title, NULL, false, 0).x;
                igSameLine(0, 10 * sc);
                if (tw > igGetContentRegionAvail().x) igNewLine();
                if (link(title, w)) {
                    go(w, -1);
                    break; // the ids buffer is still fine, but the page changes: stop here
                }
            }
            igSpacing();
            break;
        }
        case DOC_KEYMAP: {
            int ctx = docs_context_from_name(b->text);
            if (ctx >= 0) keymap_table(app, ctx);
            break;
        }
        case DOC_IMAGE: draw_shot(app, b, i); break;
        default: break;
        }
    }
}

// First sentence of a topic (for the chapter page), shortened.
static void topic_summary(App* app, const Doc* d, int t, char* out, size_t cap) {
    out[0] = '\0';
    const DocTopic* tp = &d->topics[t];
    for (int b = tp->first_block; b < tp->first_block + tp->block_count; b++) {
        if (d->blocks[b].type != DOC_PARA) continue;
        static char s[DOC_TEXT];
        docs_plain(expand(app, d->blocks[b].text), s, sizeof s);
        const char* end = strstr(s, ". ");
        size_t n = end ? (size_t)(end - s) + 1 : strlen(s);
        if (n > 200) n = 200;
        snprintf(out, cap, "%.*s%s", (int)n, s, n < strlen(s) && !end ? "..." : "");
        return;
    }
}

static void page_title_line(const char* title) {
    push_size(1.75f);
    igTextWrapped("%s", title);
    igPopFont();
    igSeparator();
    igSpacing();
}

static void draw_index(App* app, const Doc* d) {
    float sc = ui_s();
    page_title_line(TR("Manual do Tlender"));
    igTextWrapped("%s", TR("Escolha um capítulo ou um tópico, ou pesquise acima. F1 sobre qualquer editor abre a página dele."));
    igSpacing();
    for (int c = 0; c < d->chapter_count; c++) {
        const DocChapter* ch = &d->chapters[c];
        igDummy(V2(0, 6 * sc));
        push_size(1.3f);
        if (link(ch->title, ch->id)) go(ch->id, -1);
        igPopFont();
        // Its topics flow in lines.
        for (int t = ch->first_topic; t < ch->first_topic + ch->topic_count; t++) {
            const DocTopic* tp = &d->topics[t];
            float tw = igCalcTextSize(tp->title, NULL, false, 0).x;
            if (t > ch->first_topic) {
                igSameLine(0, 0);
                igTextDisabled("  ·  ");
                igSameLine(0, 0);
                if (tw > igGetContentRegionAvail().x) igNewLine();
            }
            if (link(tp->title, tp->id)) go(tp->id, -1);
        }
    }
}

static void draw_chapter(App* app, const Doc* d, int c) {
    float sc = ui_s();
    const DocChapter* ch = &d->chapters[c];
    if (link(TR("Índice"), "index")) go("index", -1);
    page_title_line(ch->title);
    draw_blocks(app, d, ch->first_block, ch->block_count);
    igSpacing();
    for (int t = ch->first_topic; t < ch->first_topic + ch->topic_count; t++) {
        const DocTopic* tp = &d->topics[t];
        push_size(1.12f);
        if (link(tp->title, tp->id)) go(tp->id, -1);
        igPopFont();
        char sum[300];
        topic_summary(app, d, t, sum, sizeof sum);
        if (sum[0]) {
            igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
            igTextWrapped("%s", sum);
            igPopStyleColor(1);
        }
        igDummy(V2(0, 4 * sc));
    }
}

static void draw_topic(App* app, const Doc* d, int t) {
    float sc = ui_s();
    const DocTopic* tp = &d->topics[t];
    const DocChapter* ch = &d->chapters[tp->chapter];
    // Path: Index > Chapter
    if (link(TR("Índice"), "index")) go("index", -1);
    igSameLine(0, 6 * sc);
    igTextDisabled(">");
    igSameLine(0, 6 * sc);
    if (link(ch->title, ch->id)) go(ch->id, -1);
    page_title_line(tp->title);
    draw_blocks(app, d, tp->first_block, tp->block_count);
    if (!strcmp(tp->id, "node-reference")) ui_docs_node_reference(app, s_font);
    // Previous / next topic, in the manual's order.
    igDummy(V2(0, 10 * sc));
    igSeparator();
    if (t > 0) {
        char lbl[200];
        snprintf(lbl, sizeof lbl, "< %s", d->topics[t - 1].title);
        if (link(lbl, d->topics[t - 1].id)) go(d->topics[t - 1].id, -1);
    }
    if (t + 1 < d->topic_count) {
        char lbl[200];
        snprintf(lbl, sizeof lbl, "%s >", d->topics[t + 1].title);
        float tw = igCalcTextSize(lbl, NULL, false, 0).x;
        if (t > 0) igSameLine(0, 0);
        igSetCursorPosX(igGetCursorPosX() + fmaxf(0.0f, igGetContentRegionAvail().x - tw));
        if (link(lbl, d->topics[t + 1].id)) go(d->topics[t + 1].id, -1);
    }
    igDummy(V2(0, 20 * sc));
}

// --- Navigation column -----------------------------------------------------------------------------------------------

static void draw_tree(const Doc* d) {
    int cur_topic = docs_find_topic(d, page_topic(s_doc.page)), cur_chapter = docs_find_chapter(d, s_doc.page);
    int open_chapter = cur_topic >= 0 ? d->topics[cur_topic].chapter : cur_chapter;
    if (igSelectable_Bool(TR("Índice"), !strcmp(s_doc.page, "index"), 0, V2(0, 0))) go("index", -1);
    for (int c = 0; c < d->chapter_count; c++) {
        const DocChapter* ch = &d->chapters[c];
        igPushID_Int(c);
        if (s_doc.reveal && c == open_chapter) igSetNextItemOpen(true, ImGuiCond_Always);
        ImGuiTreeNodeFlags fl = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
        if (c == cur_chapter) fl |= ImGuiTreeNodeFlags_Selected;
        bool open = igTreeNodeEx_Str(ch->title, fl);
        if (igIsItemClicked(ImGuiMouseButton_Left) && !igIsItemToggledOpen()) go(ch->id, -1);
        if (open) {
            for (int t = ch->first_topic; t < ch->first_topic + ch->topic_count; t++) {
                igPushID_Int(t);
                if (igSelectable_Bool(d->topics[t].title, t == cur_topic, 0, V2(0, 0))) go(d->topics[t].id, -1);
                if (t == cur_topic && s_doc.reveal) igSetScrollHereY(0.3f);
                igPopID();
            }
            igTreePop();
        }
        igPopID();
    }
    s_doc.reveal = false;
}

// The nodes the query finds (the node reference), under the topics.
static void draw_node_results(void) {
    float sc = ui_s();
    if (s_doc.node_hit_count == 0) return;
    igDummy(V2(0, 6 * sc));
    igSeparatorText(TR("Nodes"));
    for (int i = 0; i < s_doc.node_hit_count; i++) {
        const DocNodeHit* h = &s_doc.node_hits[i];
        DocNodeView v;
        if (!docs_node_view(h->key, &v)) continue;
        const DocNodeFamily* fam = docs_node_family(h->family);
        char page[DOC_ID_LEN];
        snprintf(page, sizeof page, "node:%s", h->key);
        igPushID_Int(1000 + i);
        ImDrawList* dl = igGetWindowDrawList();
        ImVec2_c p = igGetCursorScreenPos();
        float fh = igGetFontSize();
        ImDrawList_AddRectFilled(dl, V2(p.x, p.y + 2 * sc), V2(p.x + 5 * sc, p.y + fh - 1 * sc), v.header, 2 * sc, 0);
        igSetCursorScreenPos(V2(p.x + 9 * sc, p.y));
        if (igSelectable_Bool(TR(v.label), !strcmp(s_doc.page, page), 0, V2(0, 0))) go(page, -1);
        igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
        igIndent(9 * sc);
        igTextWrapped("%s · %s", fam ? TR(fam->label) : "", TR(v.category));
        igUnindent(9 * sc);
        igPopStyleColor(1);
        igPopID();
    }
}

static void draw_results(App* app, const Doc* d) {
    float sc = ui_s();
    if (s_doc.hit_count == 0 && s_doc.node_hit_count == 0) {
        igTextWrapped("%s", TR("Nada encontrado. Tente outras palavras (a busca ignora acentos e maiúsculas)."));
        return;
    }
    igTextDisabled(TR("%d tópico(s)"), s_doc.hit_count);
    for (int i = 0; i < s_doc.hit_count; i++) {
        const DocHit* h = &s_doc.hits[i];
        const DocTopic* tp = &d->topics[h->topic];
        igPushID_Int(i);
        igSpacing();
        if (igSelectable_Bool(tp->title, !strcmp(s_doc.page, tp->id), 0, V2(0, 0))) go(tp->id, h->block);
        igPushStyleColor_U32(ImGuiCol_Text, g_theme.text_dim);
        igIndent(8 * sc);
        igTextWrapped("%s", d->chapters[tp->chapter].title);
        if (h->block >= 0) {
            char snip[400];
            static char bare[DOC_TEXT];
            docs_plain(expand(app, d->blocks[h->block].text), bare, sizeof bare);
            snippet(bare, s_doc.query, snip, sizeof snip);
            igTextWrapped("%s", snip);
        }
        igUnindent(8 * sc);
        igPopStyleColor(1);
        igPopID();
    }
    draw_node_results();
}

// --- Editor ----------------------------------------------------------------------------------------------------------

void ui_draw_manual(App* app, float x, float y, float w, float h) {
    float sc = app->ui_scale;
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Manual"), "manual", x, y, w, h, AREA_WINDOW)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    const Doc* d = docs_get(i18n_language());
    ImGuiIO* io = igGetIO_Nil();
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    if (hovered && !io->WantTextInput) {
        if (input_action(app, KM_DOC_BACK) || igIsMouseClicked_Bool(3, false)) history_step(-1);
        if (input_action(app, KM_DOC_FORWARD) || igIsMouseClicked_Bool(4, false)) history_step(1);
    }
    if (hovered && input_action(app, KM_DOC_SEARCH)) s_doc.focus_search = true;

    // Header: editor, back / forward, index, search, text size.
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    igBeginDisabled(s_doc.hist_pos <= 0);
    if (igArrowButton("##dback", ImGuiDir_Left)) history_step(-1);
    igEndDisabled();
    ui_tooltip(TR("Voltar"), KM_DOC_BACK);
    igSameLine(0, 2 * sc);
    igBeginDisabled(s_doc.hist_pos + 1 >= s_doc.hist_count);
    if (igArrowButton("##dfwd", ImGuiDir_Right)) history_step(1);
    igEndDisabled();
    ui_tooltip(TR("Avançar"), KM_DOC_FORWARD);
    igSameLine(0, 6 * sc);
    if (ui_button(TR("Índice"), ICON_HELP, 0)) go("index", -1);
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Nodes"), ICON_EDITOR_NODE, 0)) go("node-reference", -1);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("Referência de nodes: todos os nodes de todos os editores, com explicação e exemplo"));
    igSameLine(0, 10 * sc);
    float tools_w = igGetFrameHeight() * 2 + 4 * sc;
    float search_w = fmaxf(80 * sc, fminf(360 * sc, igGetContentRegionAvail().x - tools_w - 30 * sc));
    igSetNextItemWidth(search_w);
    if (s_doc.focus_search) {
        igSetKeyboardFocusHere(0);
        s_doc.focus_search = false;
    }
    igInputTextWithHint("##docsearch", TR("Pesquisar no manual"), s_doc.query, sizeof s_doc.query, 0, NULL, NULL);
    ui_tooltip(TR("Procura em títulos, textos e atalhos (sem acentos nem maiúsculas)"), KM_DOC_SEARCH);
    if (s_doc.query[0]) {
        igSameLine(0, 2 * sc);
        if (ui_icon_button("##dclear", ICON_CLOSE, false, TR("Limpar a pesquisa"))) s_doc.query[0] = '\0';
    }
    igSameLine(0, 0);
    igSetCursorPosX(igGetCursorPosX() + fmaxf(4 * sc, igGetContentRegionAvail().x - tools_w));
    if (igButton("A-##dsz", V2(igGetFrameHeight(), 0))) s_doc.text_scale = fmaxf(0.8f, s_doc.text_scale - 0.1f);
    ui_tooltip(TR("Texto menor"), -1);
    igSameLine(0, 4 * sc);
    if (igButton("A+##dsz", V2(igGetFrameHeight(), 0))) s_doc.text_scale = fminf(1.8f, s_doc.text_scale + 0.1f);
    ui_tooltip(TR("Texto maior"), -1);

    // Search results follow the query (and the language).
    int lang = i18n_language();
    if (strcmp(s_doc.searched, s_doc.query) || s_doc.searched_lang != lang) {
        snprintf(s_doc.searched, sizeof s_doc.searched, "%s", s_doc.query);
        s_doc.searched_lang = lang;
        s_doc.hit_count = docs_search(d, &app->prefs.keymap, s_doc.query, s_doc.hits, DOC_MAX_HITS);
        s_doc.node_hit_count = docs_node_search(lang, s_doc.query, s_doc.node_hits, DOC_MAX_HITS);
    }

    ImVec2_c avail = igGetContentRegionAvail();
    if (avail.x < 60 * sc || avail.y < 40 * sc) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    if (d->chapter_count == 0) {
        igTextWrapped("%s %s", TR("O manual não pôde ser lido."), d->error);
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    // Left column: the tree, or the results while searching. A splitter resizes it.
    float nav_w = fminf(fmaxf(s_doc.nav_w * sc, 140 * sc), avail.x * 0.6f);
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 6 * sc));
    igPushStyleColor_U32(ImGuiCol_ChildBg, g_theme.region_bg);
    if (igBeginChild_Str("##docnav", V2(nav_w, avail.y), ImGuiChildFlags_AlwaysUseWindowPadding, 0)) {
        if (s_doc.query[0]) draw_results(app, d);
        else draw_tree(d);
    }
    igEndChild();
    igPopStyleColor(1);
    igSameLine(0, 0);
    igInvisibleButton("##docsplit", V2(6 * sc, avail.y), 0);
    if (igIsItemHovered(0) || igIsItemActive()) igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (igIsItemActive()) s_doc.nav_w = fmaxf(140.0f, s_doc.nav_w + io->MouseDelta.x / sc);
    igSameLine(0, 0);
    // The page.
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(16 * sc, 12 * sc));
    if (igBeginChild_Str("##docpage", V2(0, avail.y), ImGuiChildFlags_AlwaysUseWindowPadding, 0)) {
        if (s_doc.scroll_top) {
            igSetScrollY_Float(0.0f);
            s_doc.scroll_top = false;
        }
        s_font = 15.0f * s_doc.text_scale;
        push_size(1.0f);
        ui_docs_node_focus(strncmp(s_doc.page, "node:", 5) ? NULL : s_doc.page + 5);
        int t = docs_find_topic(d, page_topic(s_doc.page)), c = docs_find_chapter(d, s_doc.page);
        if (t >= 0) draw_topic(app, d, t);
        else if (c >= 0) draw_chapter(app, d, c);
        else draw_index(app, d);
        igPopFont();
    }
    igEndChild();
    igPopStyleVar(2);
    ui_area_end();
    igPopStyleVar(1);
    draw_shot_zoom(app);
}
