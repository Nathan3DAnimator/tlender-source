// The release notes window (Help > Release Notes, the splash's notice): the versions on the left, the page of one on
// the right (release_notes.h), with its screenshots, before/after tables with the gain, and the badges of the items.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "app_update.h"
#include "i18n.h"
#include "crashlog.h"
#include "image.h"
#include "platform.h"
#include "release_notes.h"
#include "ui.h"
#include "viewtex.h"

#define RN_VERSIONS 64
#define RN_IMAGES 64

typedef struct RnImage {
    char path[1200];
    TlImage tex; // bottom row first, like every TlImage
    bool failed;
} RnImage;

static struct {
    bool open, focus;
    char dir[1100];
    char versions[RN_VERSIONS][48];
    int count;
    int current;
    int lang; // the language the page was read in
    RnDoc doc;
    bool loaded;
    char error[300];
    RnImage images[RN_IMAGES];
    int image_count;
    int zoom; // an image shown large (-1 none)
    bool scroll_top;
} R = { .current = -1, .zoom = -1 };

static int g_rev = 1;

static const char* lang_code(int lang) { return lang == LANG_EN ? "en" : lang == LANG_ES ? "es" : "pt"; }

static void free_images(void) {
    for (int i = 0; i < R.image_count; i++) image_data_free(&R.images[i].tex);
    memset(R.images, 0, sizeof R.images);
    R.image_count = 0;
}

static void load_page(int index) {
    if (R.loaded) rn_free(&R.doc);
    R.loaded = false;
    free_images();
    R.error[0] = 0;
    R.current = index;
    R.lang = i18n_language();
    R.zoom = -1;
    R.scroll_top = true;
    if (index < 0 || index >= R.count) return;
    char path[1200];
    char* text = rn_read(R.dir, R.versions[index], lang_code(R.lang), path, sizeof path);
    if (!text) {
        snprintf(R.error, sizeof R.error, TR("Não foi possível ler as notas da versão %s"), R.versions[index]);
        return;
    }
    R.loaded = rn_parse(&R.doc, text);
    if (!R.loaded) snprintf(R.error, sizeof R.error, "%s", R.doc.error);
    free(text);
}

static void scan(void) {
    R.count = 0;
    if (rn_notes_dir(R.dir, sizeof R.dir)) R.count = rn_list_versions(R.dir, R.versions, RN_VERSIONS);
}

void ui_release_notes_open(App* app, const char* version) {
    (void)app;
    scan();
    int index = R.count ? 0 : -1;
    for (int i = 0; version && i < R.count; i++)
        if (!strcmp(R.versions[i], version)) index = i;
    load_page(index);
    R.open = R.focus = true;
    tl_log_action("notas da versão %s", index >= 0 ? R.versions[index] : "-");
    // the newest notes opened: the splash's notice is done
    AppState* st = app_state();
    if (index >= 0 && appstate_notice_due(st, TLENDER_VERSION)) {
        snprintf(st->notes_seen, sizeof st->notes_seen, "%s", TLENDER_VERSION);
        app_state_changed();
    }
}

bool ui_release_notes_is_open(void) { return R.open; }

void ui_release_notes_shutdown(App* app) {
    (void)app;
    free_images();
    if (R.loaded) rn_free(&R.doc);
    R.loaded = false;
}

static RnImage* image_of(const char* file) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s/%s", R.dir, R.versions[R.current], file);
    for (int i = 0; i < R.image_count; i++)
        if (!strcmp(R.images[i].path, path)) return &R.images[i];
    if (R.image_count >= RN_IMAGES) return NULL;
    RnImage* im = &R.images[R.image_count++];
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
    im->tex.width = w;
    im->tex.height = h;
    im->tex.revision = ++g_rev;
    snprintf(im->tex.path, sizeof im->tex.path, "relnotes:%d", g_rev);
    return im;
}

// "**bold**" and "`code`" marks shown as plain text.
static const char* plain(const char* s) {
    static char buf[8192];
    size_t o = 0;
    for (const char* c = s; *c && o + 1 < sizeof buf; c++) {
        if ((c[0] == '*' && c[1] == '*') || (c[0] == '_' && c[1] == '_')) {
            c++;
            continue;
        }
        if (*c == '`') continue;
        buf[o++] = *c;
    }
    buf[o] = 0;
    return buf;
}

static ImU32 kind_color(int kind) {
    switch (kind) {
    case RN_KIND_NEW: return COL32(70, 160, 90, 255);
    case RN_KIND_IMPROVED: return COL32(70, 120, 200, 255);
    case RN_KIND_PERF: return COL32(220, 140, 40, 255);
    case RN_KIND_FIX: return COL32(170, 90, 190, 255);
    default: return COL32(110, 110, 110, 255);
    }
}

static void badge(int kind) {
    if (kind <= RN_KIND_NONE || kind >= RN_KIND_COUNT) return;
    const char* t = TR(rn_kind_label((RnKind)kind));
    float s = ui_s();
    ImVec2_c sz = igCalcTextSize(t, NULL, false, 0);
    ImVec2_c p = igGetCursorScreenPos();
    float pad = 6 * s;
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, p, V2(p.x + sz.x + 2 * pad, p.y + sz.y + 2 * s), kind_color(kind), 4 * s, 0);
    ImDrawList_AddText_Vec2(dl, V2(p.x + pad, p.y + 1 * s), COL32(255, 255, 255, 255), t, NULL);
    igDummy(V2(sz.x + 2 * pad, sz.y + 2 * s));
}

static void note_box(const char* text) {
    float sc = ui_s();
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_ChannelsSplit(dl, 2);
    ImDrawList_ChannelsSetCurrent(dl, 1);
    igDummy(V2(0, 2 * sc));
    igBeginGroup();
    igIndent(12 * sc);
    igTextWrapped("%s", plain(text));
    igUnindent(12 * sc);
    igEndGroup();
    ImDrawList_ChannelsSetCurrent(dl, 0);
    ImVec2_c a = igGetItemRectMin(), e = igGetItemRectMax();
    float right = igGetWindowPos().x + igGetWindowWidth() - 4 * sc;
    ImDrawList_AddRectFilled(dl, V2(a.x, a.y - 4 * sc), V2(right, e.y + 4 * sc), theme_with_alpha(g_theme.sel, 0.14f), 4 * sc, 0);
    ImDrawList_AddRectFilled(dl, V2(a.x, a.y - 4 * sc), V2(a.x + 3 * sc, e.y + 4 * sc), g_theme.sel, 0, 0);
    ImDrawList_ChannelsMerge(dl);
    igDummy(V2(0, 6 * sc));
}

static bool is_before(const char* s) {
    return s && (!_stricmp(s, "Antes") || !_stricmp(s, "Before") || !_stricmp(s, "Anterior"));
}
static bool is_after(const char* s) {
    return s && (!_stricmp(s, "Agora") || !_stricmp(s, "Depois") || !_stricmp(s, "Now") || !_stricmp(s, "After") ||
                 !_stricmp(s, "Ahora") || !_stricmp(s, "Después") || !_stricmp(s, "Atual"));
}

static void draw_table(int first, int end) {
    const RnBlock* head = NULL;
    int cols = 0;
    for (int r = first; r < end; r++) {
        if (R.doc.blocks[r].type == RN_ROW_HEAD && !head) head = &R.doc.blocks[r];
        if (R.doc.blocks[r].cols > cols) cols = R.doc.blocks[r].cols;
    }
    // a before/after pair: one more column with the gain
    int before = -1, after = -1;
    for (int c = 0; head && c < head->cols; c++) {
        if (is_before(head->cells[c])) before = c;
        if (is_after(head->cells[c])) after = c;
    }
    bool gain = before >= 0 && after >= 0;
    char id[32];
    snprintf(id, sizeof id, "##rntbl%d", first);
    if (!igBeginTable(id, cols + (gain ? 1 : 0), ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp,
                      V2(0, 0), 0))
        return;
    for (int r = first; r < end; r++) {
        const RnBlock* b = &R.doc.blocks[r];
        bool h = b->type == RN_ROW_HEAD;
        igTableNextRow(h ? ImGuiTableRowFlags_Headers : 0, 0);
        for (int c = 0; c < cols; c++) {
            igTableNextColumn();
            const char* t = c < b->cols ? plain(b->cells[c]) : "";
            if (h) igTextDisabled("%s", t);
            else if (gain && c == after) igTextColored(V4(0.55f, 0.85f, 0.55f, 1.0f), "%s", t);
            else igTextWrapped("%s", t);
        }
        if (gain) {
            igTableNextColumn();
            if (h) {
                igTextDisabled("%s", TR("Ganho"));
            } else if (before < b->cols && after < b->cols) {
                double g = rn_gain(b->cells[before], b->cells[after]);
                if (g >= 1.005) igTextColored(V4(0.45f, 0.9f, 0.45f, 1.0f), "%.1f× %s", g, TR("melhor"));
                else if (g > 0.0 && g < 0.995) igTextColored(V4(0.95f, 0.6f, 0.35f, 1.0f), "%.1f× %s", 1.0 / g, TR("pior"));
                else if (g > 0.0) igTextDisabled("%s", TR("igual"));
            }
        }
    }
    igEndTable();
    igSpacing();
}

static void draw_image(App* app, const RnBlock* b, int index) {
    RnImage* im = b->image ? image_of(b->image) : NULL;
    float s = ui_s();
    float avail = igGetContentRegionAvail().x;
    if (!im || im->failed || !im->tex.texels) {
        igTextColored(V4(1.0f, 0.5f, 0.4f, 1.0f), TR("(imagem não encontrada: %s)"), b->image ? b->image : "");
        return;
    }
    int tw = 0, th = 0;
    VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &im->tex, &tw, &th);
    float w = (float)im->tex.width * s, h = (float)im->tex.height * s;
    float maxw = fminf(avail, 900.0f * s);
    if (w > maxw) {
        h *= maxw / w;
        w = maxw;
    }
    ImVec2_c p = igGetCursorScreenPos();
    igPushID_Int(index);
    igInvisibleButton("##img", V2(w, h), 0);
    bool hovered = igIsItemHovered(0), clicked = igIsItemClicked(0);
    igPopID();
    ImDrawList* dl = igGetWindowDrawList();
    if (set) {
        ImTextureRef_c ref;
        ref._TexData = NULL;
        ref._TexID = (ImTextureID)(uintptr_t)set;
        ImDrawList_AddImage(dl, ref, p, V2(p.x + w, p.y + h), V2(0, 1), V2(1, 0), 0xFFFFFFFF);
    }
    ImDrawList_AddRect(dl, p, V2(p.x + w, p.y + h), hovered ? g_theme.sel : COL32(0, 0, 0, 120), 2 * s, 1.0f, 0);
    if (hovered) igSetTooltip("%s", TR("Clique para ver no tamanho original"));
    if (clicked) R.zoom = (int)(im - R.images);
    if (b->text && b->text[0]) igTextDisabled("%s", plain(b->text));
    igSpacing();
}

static void draw_blocks(App* app, int first, int count) {
    float sc = ui_s();
    for (int i = first; i < first + count; i++) {
        const RnBlock* b = &R.doc.blocks[i];
        switch (b->type) {
        case RN_PARA:
            igTextWrapped("%s", plain(b->text));
            igSpacing();
            break;
        case RN_HEADING:
            igDummy(V2(0, 4 * sc));
            igPushFont(NULL, 15.0f * 1.15f); // unscaled, like the manual (FontScaleDpi applies)
            igTextWrapped("%s", plain(b->text));
            igPopFont();
            break;
        case RN_BULLET:
            igBullet();
            igSameLine(0, 4 * sc);
            igTextWrapped("%s", plain(b->text));
            break;
        case RN_NOTE: note_box(b->text); break;
        case RN_IMAGE: draw_image(app, b, i); break;
        case RN_ROW:
        case RN_ROW_HEAD: {
            int j = i;
            while (j < first + count && (R.doc.blocks[j].type == RN_ROW || R.doc.blocks[j].type == RN_ROW_HEAD)) j++;
            draw_table(i, j);
            i = j - 1;
            break;
        }
        default: break;
        }
    }
}

static void draw_page(App* app) {
    float sc = ui_s();
    if (R.error[0]) {
        igTextColored(V4(1.0f, 0.5f, 0.4f, 1.0f), "%s", R.error);
        return;
    }
    if (!R.loaded) {
        igTextWrapped("%s", TR("Nenhuma nota de versão encontrada (pasta data/release_notes ao lado do programa)."));
        return;
    }
    igPushFont(NULL, 15.0f * 1.7f); // unscaled, like the manual (FontScaleDpi applies)
    igTextColored(V4(0.95f, 0.55f, 0.20f, 1.0f), "%s", R.doc.title);
    igPopFont();
    if (R.doc.date) igTextDisabled("%s", R.doc.date);
    if (!strcmp(R.versions[R.current], TLENDER_VERSION)) {
        igSameLine(0, 10 * sc);
        igTextDisabled("%s", TR("(a versão que você está usando)"));
    }
    igSpacing();
    if (R.doc.summary) {
        igPushFont(NULL, 15.0f * 1.1f); // unscaled, like the manual (FontScaleDpi applies)
        igTextWrapped("%s", plain(R.doc.summary));
        igPopFont();
        igSpacing();
    }
    draw_blocks(app, 0, R.doc.intro_count);
    // a summary of the items by kind
    int per[RN_KIND_COUNT] = { 0 };
    for (int s = 0; s < R.doc.section_count; s++) per[R.doc.sections[s].kind]++;
    for (int k = RN_KIND_NEW; k < RN_KIND_COUNT; k++) {
        if (!per[k]) continue;
        badge(k);
        igSameLine(0, 4 * sc);
        igText("%d", per[k]);
        igSameLine(0, 14 * sc);
    }
    igNewLine();
    for (int s = 0; s < R.doc.section_count; s++) {
        const RnSection* sec = &R.doc.sections[s];
        igDummy(V2(0, 10 * sc));
        igSeparator();
        igDummy(V2(0, 4 * sc));
        badge(sec->kind);
        if (sec->kind > RN_KIND_NONE) igSameLine(0, 8 * sc);
        igPushFont(NULL, 15.0f * 1.3f); // unscaled, like the manual (FontScaleDpi applies)
        igTextWrapped("%s", plain(sec->title));
        igPopFont();
        igSpacing();
        draw_blocks(app, sec->first_block, sec->block_count);
    }
    igDummy(V2(0, 20 * sc));
}

static void draw_zoom(App* app) {
    if (R.zoom < 0 || R.zoom >= R.image_count) return;
    RnImage* im = &R.images[R.zoom];
    float s = ui_s();
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Always, V2(0.5f, 0.5f));
    igSetNextWindowSize(V2(fminf(im->tex.width + 30.0f * s, vp->Size.x * 0.95f), fminf(im->tex.height + 60.0f * s, vp->Size.y * 0.92f)),
                        ImGuiCond_Always);
    bool open = true;
    if (igBegin(TR_ID("Imagem das notas"), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                                     ImGuiWindowFlags_HorizontalScrollbar)) {
        int tw = 0, th = 0;
        VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &im->tex, &tw, &th);
        if (set) {
            ImTextureRef_c ref;
            ref._TexData = NULL;
            ref._TexID = (ImTextureID)(uintptr_t)set;
            igImage(ref, V2((float)im->tex.width, (float)im->tex.height), V2(0, 1), V2(1, 0));
        }
        if (igIsWindowFocused(0) && igIsKeyPressed_Bool(ImGuiKey_Escape, false)) open = false;
    }
    igEnd();
    if (!open) R.zoom = -1;
}

void ui_release_notes_draw(App* app) {
    if (!R.open) return;
    if (R.current >= 0 && R.lang != i18n_language()) load_page(R.current); // the language changed
    float s = app->ui_scale;
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowSize(V2(fminf(1100.0f * s, vp->Size.x * 0.9f), vp->Size.y * 0.82f), ImGuiCond_Appearing);
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    if (R.focus) {
        igSetNextWindowFocus();
        R.focus = false;
    }
    bool open = true;
    if (igBegin(TR_ID("Notas da versão"), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        float list_w = 150.0f * s;
        if (igBeginChild_Str("##rnlist", V2(list_w, 0), ImGuiChildFlags_Borders, 0)) {
            igTextDisabled("%s", TR("Versões"));
            for (int i = 0; i < R.count; i++) {
                char label[96];
                snprintf(label, sizeof label, "Tlender %s%s", R.versions[i], !strcmp(R.versions[i], TLENDER_VERSION) ? "  •" : "");
                if (igSelectable_Bool(label, i == R.current, 0, V2(0, 0))) load_page(i);
            }
            if (!R.count) igTextDisabled("%s", TR("(nenhuma)"));
        }
        igEndChild();
        igSameLine(0, -1);
        if (igBeginChild_Str("##rnpage", V2(0, 0), 0, 0)) {
            if (R.scroll_top) {
                igSetScrollY_Float(0);
                R.scroll_top = false;
            }
            igPushTextWrapPos(0.0f);
            draw_page(app);
            igPopTextWrapPos();
        }
        igEndChild();
    }
    igEnd();
    draw_zoom(app);
    if (!open) {
        R.open = false;
        free_images(); // the textures go back to the cache's garbage collection
    }
}
