// The Texture Graph editor's own parts (ui_texgraph.h, plan item I33).
#include "ui_texgraph.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "icons.h"
#include "image.h"
#include "platform.h"
#include "tasks.h"
#include "texgraph.h"
#include "ui.h"
#include "viewtex.h"

#define THUMB 128
#define BIG 512

static struct {
    const NodeTree* tree;     // the tree the thumbnails were made of
    uint64_t hash;
    int count;
    TlImage img[NT_MAX_NODES];
    bool has[NT_MAX_NODES];
    char status[256];
    int big;                  // the node shown big, -1
    uint64_t big_hash;
    const NodeTree* big_tree;
    TlImage big_img;
    bool big_has;
    int revision;
} s_tg = { .big = -1 };

const char* ui_texgraph_status(void) { return s_tg.status; }

// A graph image as the viewport's texels: RGBA8, bottom row first, premultiplied (gray: the value in RGB).
static bool to_tlimage(const TexImage* im, TlImage* out, const char* path) {
    free(out->texels);
    out->texels = NULL;
    if (!im->data || im->width < 1) return false;
    size_t n = (size_t)im->width * im->height;
    out->texels = malloc(n * 4);
    if (!out->texels) return false;
    out->width = im->width, out->height = im->height;
    snprintf(out->path, sizeof out->path, "%s", path);
    out->revision = ++s_tg.revision;
    out->has_alpha = false;
    for (size_t i = 0; i < n; i++) {
        const float* p = im->data + i * (size_t)im->channels;
        float c[4] = { p[0], im->channels >= 3 ? p[1] : p[0], im->channels >= 3 ? p[2] : p[0], im->channels >= 4 ? p[3] : 1.0f };
        uint32_t v = 0;
        for (int k = 0; k < 4; k++) {
            float x = k < 3 ? c[k] * c[3] : c[3];
            x = x < 0 ? 0 : x > 1 ? 1 : x;
            v |= (uint32_t)(x * 255.0f + 0.5f) << (8 * k);
        }
        out->texels[i] = v;
        if (c[3] < 1.0f) out->has_alpha = true;
    }
    return true;
}

static void make_thumbs(const NodeTree* t) {
    uint64_t h = texgraph_hash(t);
    if (t == s_tg.tree && h == s_tg.hash && t->node_count == s_tg.count) return;
    s_tg.tree = t, s_tg.hash = h, s_tg.count = t->node_count;
    TexImage* imgs = calloc((size_t)t->node_count + 1, sizeof *imgs);
    if (!imgs) return;
    TexGraphCtx ctx = { THUMB, THUMB, NULL, 0 };
    char err[256] = "";
    texgraph_eval_all(t, &ctx, imgs, err, sizeof err);
    snprintf(s_tg.status, sizeof s_tg.status, "%s", err);
    for (int i = 0; i < t->node_count; i++) {
        char path[64];
        snprintf(path, sizeof path, "texgraph-thumb:%d", i);
        s_tg.has[i] = to_tlimage(&imgs[i], &s_tg.img[i], path);
        teximage_free(&imgs[i]);
    }
    free(imgs);
}

const TlImage* ui_texgraph_thumb(App* app, const NodeTree* t, int node) {
    (void)app;
    if (!t || node < 0 || node >= t->node_count) return NULL;
    make_thumbs(t);
    return s_tg.has[node] ? &s_tg.img[node] : NULL;
}

void ui_texgraph_preview(App* app, int node) {
    (void)app;
    s_tg.big = s_tg.big == node ? -1 : node;
    s_tg.big_tree = NULL;
}

void ui_texgraph_overlay(App* app, const NodeTree* t, ImDrawList* dl, float x0, float y0, float x1, float y1) {
    if (s_tg.big < 0 || !t || s_tg.big >= t->node_count) return;
    uint64_t h = texgraph_hash(t);
    if (s_tg.big_tree != t || s_tg.big_hash != h) {
        s_tg.big_tree = t, s_tg.big_hash = h;
        TexImage im;
        TexGraphCtx ctx = { BIG, BIG, NULL, 0 };
        char err[256];
        s_tg.big_has = texgraph_eval_node(t, s_tg.big, &ctx, &im, err, sizeof err) && to_tlimage(&im, &s_tg.big_img, "texgraph-big");
        teximage_free(&im);
    }
    if (!s_tg.big_has) return;
    float side = fminf(fminf(x1 - x0, y1 - y0) * 0.45f, 360.0f * app->ui_scale);
    ImVec2_c a = V2(x1 - side - 10 * app->ui_scale, y0 + 10 * app->ui_scale), b = V2(a.x + side, a.y + side);
    ImDrawList_AddRectFilled(dl, V2(a.x - 3, a.y - 3), V2(b.x + 3, b.y + 3), COL32(20, 20, 20, 230), 4.0f, 0);
    VkDescriptorSet set = viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &s_tg.big_img, NULL, NULL);
    if (set) {
        ImTextureRef_c ref;
        ref._TexData = NULL;
        ref._TexID = (ImTextureID)(uintptr_t)set;
        ImDrawList_AddImage(dl, ref, a, b, V2(0, 1), V2(1, 0), COL32(255, 255, 255, 255)); // row 0 at the bottom
    }
}

bool ui_texgraph_export(App* app, const char* folder, char* msg, int cap) {
    TexGraph* g = texgraph_active(&app->scene);
    if (!g) return false;
    TexGraphCtx ctx = { g->size, g->size, NULL, (unsigned)g->seed };
    int files = 0;
    char err[256] = "";
    double t0 = tl_time_seconds();
    bool ok = texgraph_export(g->tree, g->name, &ctx, folder, g->format, &files, err, sizeof err);
    if (ok) {
        snprintf(g->folder, sizeof g->folder, "%s", folder);
        snprintf(msg, (size_t)cap, TR("%d mapas exportados em %.1f s"), files, tl_time_seconds() - t0);
    } else snprintf(msg, (size_t)cap, "%s", err);
    return ok;
}

static const char* const SIZES[] = { "256", "512", "1024", "2048", "4096" };
static const char* const FORMATS[] = { N_("PNG 8 bits"), N_("PNG 16 bits"), N_("OpenEXR half"), N_("OpenEXR float") };

// --- Bake -----------------------------------------------------------------------------------------------------------------
typedef struct BakeCall {
    int graph;
    TexGraphBake b;
    TexGraphBakeResult r;
    bool ok;
    char err[256];
} BakeCall;

static void bake_busy(App* app, void* user) {
    BakeCall* c = user;
    c->ok = texgraph_bake(&app->scene, c->graph, &c->b, &c->r, c->err, sizeof c->err);
}

static void ui_texgraph_bake_popup(App* app, char* msg, int cap) {
    if (!igBeginPopup("##tgbake", 0)) return;
    Scene* s = &app->scene;
    TexGraph* g = texgraph_active(s);
    static bool animated;
    static int f0 = -1, f1 = -1, fmt = TEXG_FORMAT_PNG16;
    if (igIsWindowAppearing() || f0 < 0) f0 = s->frame_start, f1 = s->frame_end;
    igTextUnformatted(TR("Bake do grafo de texturas"), NULL);
    igSeparator();
    if (igRadioButton_Bool(TR("Estática (o quadro atual)"), !animated)) animated = false;
    if (igRadioButton_Bool(TR("Animada (sequência em loop)"), animated)) animated = true;
    if (animated) {
        igSetNextItemWidth(90 * app->ui_scale);
        igDragInt(TR("Início"), &f0, 0.2f, -100000, 100000, "%d", 0);
        igSetNextItemWidth(90 * app->ui_scale);
        igDragInt(TR("Fim"), &f1, 0.2f, -100000, 100000, "%d", 0);
        igTextDisabled(TR("%d quadros; a imagem volta ao primeiro depois do último"), f1 >= f0 ? f1 - f0 + 1 : 0);
    }
    const char* fmts[4];
    for (int i = 0; i < 4; i++) fmts[i] = TR(FORMATS[i]);
    igSetNextItemWidth(160 * app->ui_scale);
    igCombo_Str_arr(TR("Formato"), &fmt, fmts, 4, -1);
    if (g) igTextDisabled(TR("%d x %d pixels, %d saída(s)"), g->size, g->size, texgraph_output_count(g->tree));
    if (ui_button(TR("Fazer bake"), ICON_RENDER, 0) && g) {
        char folder[1024];
        snprintf(folder, sizeof folder, "%s", g->folder);
        if (platform_folder_dialog(app->window, TR("Pasta do bake"), folder, sizeof folder)) {
            static BakeCall c;
            memset(&c, 0, sizeof c);
            c.graph = s->tex_graphs->active;
            texgraph_bake_default(s, &c.b);
            c.b.folder = folder;
            c.b.animated = animated;
            c.b.frame_start = f0, c.b.frame_end = f1, c.b.format = fmt;
            double t0 = tl_time_seconds();
            app_busy_run(app, N_("Bake do grafo de texturas"), g->name, TASK_CANCELLABLE, bake_busy, &c);
            if (c.ok) {
                g = texgraph_active(s);
                if (g) snprintf(g->folder, sizeof g->folder, "%s", folder);
                app_anim_changed(app);
                undo_push(app, N_("Bake do grafo de texturas"));
                snprintf(msg, (size_t)cap, TR("Bake: %d arquivos (%d quadros) em %.1f s, %d nodes ligados"), c.r.files, c.r.frames,
                         tl_time_seconds() - t0, c.r.relinked);
            } else {
                snprintf(msg, (size_t)cap, "%s", c.err);
            }
            igCloseCurrentPopup();
        }
    }
    igEndPopup();
}


void ui_texgraph_header(App* app, NodeTree* t) {
    (void)t;
    Scene* s = &app->scene;
    TexGraph* g = texgraph_active(s);
    static UiRow row;
    ui_row_center_begin(&row);
    ui_icon(ICON_TP_TEXTURING, g_theme.icon);
    igSameLine(0, 4 * app->ui_scale);
    igSetNextItemWidth(150 * app->ui_scale);
    if (igBeginCombo("##texgraph", g ? g->name : TR("(nenhum)"), 0)) {
        for (int i = 0; i < texgraph_count(s); i++) {
            igPushID_Int(i);
            if (igSelectable_Bool(s->tex_graphs->items[i].name, s->tex_graphs->active == i, 0, V2(0, 0))) {
                s->tex_graphs->active = i;
                undo_push(app, N_("Escolher o grafo de texturas"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSameLine(0, 6);
    if (ui_button(TR("Novo"), ICON_ADD, 0) && texgraph_new(s, "Textura") >= 0) undo_push(app, N_("Novo grafo de texturas"));
    igSetItemTooltip("%s", TR("Um grafo novo: uma cor uniforme ligada a uma Saída de cor base"));
    if (!g) {
        ui_row_center_end(&row);
        return;
    }
    igSameLine(0, 6);
    if (ui_button(TR("Duplicar"), ICON_DUPLICATE, 0) && texgraph_duplicate(s, s->tex_graphs->active) >= 0)
        undo_push(app, N_("Duplicar o grafo de texturas"));
    g = texgraph_active(s);
    igSameLine(0, 10);
    static char name[TEXG_NAME_LEN];
    static const TexGraph* named;
    if (named != g || !igIsAnyItemActive()) snprintf(name, sizeof name, "%s", g->name), named = g;
    igSetNextItemWidth(110 * app->ui_scale);
    igInputText("##tgname", name, sizeof name, 0, NULL, NULL);
    if (igIsItemDeactivatedAfterEdit() && name[0] && strcmp(name, g->name) != 0) {
        texgraph_rename(s, s->tex_graphs->active, name);
        undo_push(app, N_("Renomear o grafo de texturas"));
    }
    igSetItemTooltip("%s", TR("O nome do grafo (o começo dos nomes dos arquivos)"));
    igSameLine(0, 10);
    int si = 0;
    for (int i = 0; i < 5; i++)
        if (atoi(SIZES[i]) == g->size) si = i;
    igSetNextItemWidth(70 * app->ui_scale);
    if (igCombo_Str_arr("##tgsize", &si, SIZES, 5, -1)) {
        g->size = atoi(SIZES[si]);
        undo_push(app, N_("Tamanho do grafo de texturas"));
    }
    igSetItemTooltip("%s", TR("O tamanho dos mapas exportados (pixels)"));
    igSameLine(0, 6);
    igSetNextItemWidth(70 * app->ui_scale);
    int seed = g->seed;
    if (igDragInt("##tgseed", &seed, 0.2f, 0, 100000, TR("Semente %d"), 0)) g->seed = seed;
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Semente do grafo de texturas"));
    igSetItemTooltip("%s", TR("Somada à semente de cada node na exportação"));
    igSameLine(0, 6);
    const char* fmt_items[4];
    for (int i = 0; i < 4; i++) fmt_items[i] = TR(FORMATS[i]);
    int fmt = g->format;
    igSetNextItemWidth(110 * app->ui_scale);
    if (igCombo_Str_arr("##tgfmt", &fmt, fmt_items, 4, -1)) {
        g->format = fmt;
        undo_push(app, N_("Formato do grafo de texturas"));
    }
    igSameLine(0, 6);
    static char msg[256];
    if (ui_button(TR("Exportar..."), ICON_EXPORT, 0)) {
        char folder[1024];
        snprintf(folder, sizeof folder, "%s", g->folder);
        if (platform_folder_dialog(app->window, TR("Pasta dos mapas"), folder, sizeof folder)) ui_texgraph_export(app, folder, msg, sizeof msg);
    }
    igSetItemTooltip("%s", TR("Grava cada Saída do grafo como um arquivo na pasta escolhida"));
    // The live images' size while editing and playing (renders and the bake use the graph's size)
    igSameLine(0, 10);
    static const char* const VSIZES[] = { N_("Viewport: automático"), N_("Viewport: igual"), "512", "1024", "2048", "4096", "8192" };
    const char* vitems[7];
    for (int i = 0; i < 7; i++) vitems[i] = i < 2 ? TR(VSIZES[i]) : VSIZES[i];
    int vi = g->view_size < 0 ? 1 : 0;
    for (int i = 2; i < 7; i++)
        if (atoi(VSIZES[i]) == g->view_size) vi = i;
    igSetNextItemWidth(150 * app->ui_scale);
    if (igCombo_Str_arr("##tgview", &vi, vitems, 7, -1)) {
        g->view_size = vi == 0 ? 0 : vi == 1 ? -1 : atoi(VSIZES[vi]);
        undo_push(app, N_("Tamanho do grafo de texturas na viewport"));
    }
    igSetItemTooltip("%s", TR("O tamanho das texturas ao vivo enquanto edita e toca a animação (o render e o bake usam o tamanho do grafo; "
                              "automático: até 2048). Elas são feitas em segundo plano: a viewport não espera o grafo"));
    igSameLine(0, 6);
    if (ui_button(TR("Bake..."), ICON_RENDER, 0)) igOpenPopup_Str("##tgbake", 0);
    igSetItemTooltip("%s", TR("Grava as Saídas em arquivos (uma imagem, ou uma sequência em loop para a textura animada) e liga os materiais a elas"));
    ui_texgraph_bake_popup(app, msg, sizeof msg);
    if (texgraph_live_busy()) {
        igSameLine(0, 10);
        igTextDisabled("%s", TR("Atualizando a textura..."));
    }
    const char* st = s_tg.status[0] ? s_tg.status : msg;
    if (st[0]) {
        igSameLine(0, 10);
        igAlignTextToFramePadding();
        if (s_tg.status[0]) igTextColored(V4(1.0f, 0.6f, 0.2f, 1.0f), "%s", st);
        else igTextDisabled("%s", st);
    }
    ui_row_center_end(&row);
}

void ui_texgraph_empty(App* app, ImDrawList* dl, float x0, float y0, float x1, float y1) {
    const char* msg = TR("Grafo de texturas: texturas procedurais feitas por nodes, exportadas em PNG ou EXR.");
    ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
    float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    ImDrawList_AddText_Vec2(dl, V2(cx - ts.x * 0.5f, cy - ts.y * 2.0f), g_theme.text_dim, msg, NULL);
    const char* lab = TR("Novo");
    float bw = igCalcTextSize(lab, NULL, false, -1).x + 40.0f * app->ui_scale;
    igSetCursorScreenPos(V2(cx - bw * 0.5f, cy));
    if (ui_button(lab, ICON_ADD, bw) && texgraph_new(&app->scene, "Textura") >= 0) undo_push(app, N_("Novo grafo de texturas"));
}
