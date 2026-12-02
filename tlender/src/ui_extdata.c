// File > External Data (Blender's) and the External Data window: every file the scene uses with its state (on disk,
// packed, missing), Pack / Unpack (#159), relative or absolute paths (#160) and the smart search for the missing files
// (assetfind.h), which starts by itself when an opened file has files this computer does not have.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "assetfind.h"
#include "crashlog.h"
#include "extdata.h"
#include "image.h"
#include "imagelib.h"
#include "io_common.h"
#include "packfile.h"
#include "platform.h"
#include "platform_files.h"
#include "ui.h"

typedef struct XResult {
    FindItem it;
    char pattern[PACKFILE_PATH_LEN]; // a tile's UDIM pattern ("" for a plain file)
    bool use;
} XResult;

static struct {
    bool open;
    bool focus;
    bool only_missing;
    ExtList list;
    double list_time;
    FindJob* job;
    double job_start;
    XResult* res;
    int res_n;
    char extra[8][PACKFILE_PATH_LEN]; // folders the user added to the search
    int extra_n;
    char status[320];
} g_x;

static void refresh(App* app) {
    extdata_list(&app->scene, &g_x.list);
    g_x.list_time = igGetTime();
}

static const char* base_name(const char* p) {
    const char* b = p;
    for (const char* c = p; *c; c++)
        if (*c == '/' || *c == '\\') b = c + 1;
    return b;
}

static void folder_of(const char* p, char* out, size_t cap) {
    snprintf(out, cap, "%s", p);
    char* b = (char*)base_name(out);
    if (b > out) b[-1] = '\0';
    else out[0] = '\0';
}

static IconId kind_icon(ExtKind k) {
    switch (k) {
    case EXT_VIDEO:
    case EXT_CLIP: return ICON_FILM;
    case EXT_SOUND: return ICON_SOUND;
    case EXT_VOLUME: return ICON_VOLUME;
    case EXT_FONT: return ICON_CURVE;
    case EXT_CACHE: return ICON_MESH;
    default: return ICON_EDITOR_IMAGE;
    }
}

static const char* kind_exts(ExtKind k) {
    switch (k) {
    case EXT_VIDEO:
    case EXT_CLIP: return "mp4;mov;mkv;avi;webm;m4v;wmv;mpg;mpeg;png;jpg;exr";
    case EXT_SOUND: return "wav;mp3;ogg;flac;m4a;aac;aif;aiff;opus;wma";
    case EXT_VOLUME: return "vdb;nvdb";
    case EXT_FONT: return "ttf;otf;ttc";
    case EXT_CACHE: return "abc;usd;usda;usdc;usdz";
    default: return "png;jpg;jpeg;tga;tif;tiff;exr;hdr;bmp;webp;psd;dds;gif";
    }
}

// --- The search -------------------------------------------------------------------------------------------------------

static void search_free(void) {
    if (g_x.job) assetfind_free(g_x.job);
    g_x.job = NULL;
}

static void start_search(App* app) {
    search_free();
    refresh(app);
    FindItem* items = calloc((size_t)(g_x.list.count > 0 ? g_x.list.count : 1), sizeof *items);
    if (!items) return;
    int n = 0;
    for (int i = 0; i < g_x.list.count; i++) {
        const ExtFile* f = &g_x.list.files[i];
        if (f->present) continue;
        FindItem* it = &items[n++];
        memset(it, 0, sizeof *it);
        snprintf(it->path, sizeof it->path, "%s", f->path);
        it->kind = f->kind;
        it->has_fp = assetfind_noted(f->path, &it->size, &it->qhash);
    }
    if (n == 0) {
        free(items);
        snprintf(g_x.status, sizeof g_x.status, "%s", TR("Nenhum arquivo faltando."));
        return;
    }
    char roots[ASSETFIND_MAX_ROOTS][PACKFILE_PATH_LEN];
    int rn = 0;
    for (int i = 0; i < g_x.extra_n && rn < ASSETFIND_MAX_ROOTS; i++) snprintf(roots[rn++], PACKFILE_PATH_LEN, "%s", g_x.extra[i]);
    rn += assetfind_default_roots(app->filepath, items, n, roots + rn, ASSETFIND_MAX_ROOTS - rn);
    const char* rp[ASSETFIND_MAX_ROOTS];
    for (int i = 0; i < rn; i++) rp[i] = roots[i];
    g_x.job = assetfind_start(items, n, rp, rn);
    g_x.job_start = igGetTime();
    free(items);
    snprintf(g_x.status, sizeof g_x.status, TR("Procurando %d arquivos faltando em %d pastas..."), n, rn);
}

static XResult* result_of(const char* path) {
    for (int i = 0; i < g_x.res_n; i++)
        if (packfile_same_path(g_x.res[i].it.path, path)) return &g_x.res[i];
    return NULL;
}

static void poll_search(App* app) {
    if (!g_x.job || !assetfind_done(g_x.job)) return;
    int n = 0;
    const FindItem* items = assetfind_items(g_x.job, &n);
    free(g_x.res);
    g_x.res = n > 0 ? calloc((size_t)n, sizeof *g_x.res) : NULL;
    g_x.res_n = g_x.res ? n : 0;
    int found = 0, sure = 0;
    for (int i = 0; i < g_x.res_n; i++) {
        XResult* r = &g_x.res[i];
        r->it = items[i];
        for (int k = 0; k < g_x.list.count; k++)
            if (packfile_same_path(g_x.list.files[k].path, r->it.path) && g_x.list.files[k].tiled)
                snprintf(r->pattern, sizeof r->pattern, "%s", g_x.list.files[k].pattern);
        // checked: the ones the search is sure of (the same content, or the same name and place with nothing against)
        r->use = r->it.found[0] && (r->it.match == FIND_IDENTICAL ||
                                    (r->it.match >= FIND_SAME_NAME && !r->it.content_differs));
        found += r->it.found[0] != 0;
        sure += r->use;
    }
    search_free();
    snprintf(g_x.status, sizeof g_x.status, TR("Procura terminada: %d de %d encontrados (%d com certeza)."), found, g_x.res_n,
             sure);
    app_set_status(app, "%s", g_x.status);
    for (int i = 0; i < g_x.res_n; i++) // the log keeps what was found where (a report shows it)
        tl_log(TL_LOG_INFO, "dados externos: %s -> %s (%s%s)", g_x.res[i].it.path, g_x.res[i].it.found[0] ? g_x.res[i].it.found : "-",
               assetfind_match_name(g_x.res[i].it.match), g_x.res[i].it.content_differs ? ", conteúdo diferente" : "");
}

static int apply_one(App* app, const XResult* r) {
    if (!r->it.found[0]) return 0;
    if (r->pattern[0]) { // a UDIM tile: the pattern moves to the folder where its tile was found
        char dir[PACKFILE_PATH_LEN], np[PACKFILE_PATH_LEN];
        folder_of(r->it.found, dir, sizeof dir);
#ifdef _WIN32
        snprintf(np, sizeof np, "%s\\%s", dir, base_name(r->pattern));
#else
        snprintf(np, sizeof np, "%s/%s", dir, base_name(r->pattern));
#endif
        int n = extdata_rename(&app->scene, r->pattern, np);
        image_cache_reload_prefix(dir);
        return n;
    }
    return extdata_rename(&app->scene, r->it.path, r->it.found);
}

static void apply_found(App* app) {
    int files = 0;
    for (int i = 0; i < g_x.res_n; i++) {
        XResult* r = &g_x.res[i];
        if (!r->use || !r->it.found[0]) continue;
        if (apply_one(app, r) > 0) files++;
        r->use = false;
        r->it.found[0] = '\0';
        r->it.match = FIND_NONE;
    }
    if (files) {
        imagelib_sync(&app->scene);
        app->modified = true;
        undo_push(app, N_("Procurar arquivos faltando"));
    }
    refresh(app);
    snprintf(g_x.status, sizeof g_x.status, TR("%d arquivos reencontrados. Faltando agora: %d."), files, g_x.list.missing);
}

static void pick_file(App* app, const ExtFile* f) {
    char path[PACKFILE_PATH_LEN];
    snprintf(path, sizeof path, "%s", f->path);
    if (!platform_file_dialog_ext(app->window, false, TR(extdata_kind_name(f->kind)), kind_exts(f->kind), path, sizeof path))
        return;
    XResult r;
    memset(&r, 0, sizeof r);
    snprintf(r.it.path, sizeof r.it.path, "%s", f->path);
    snprintf(r.it.found, sizeof r.it.found, "%s", path);
    if (f->tiled) snprintf(r.pattern, sizeof r.pattern, "%s", f->pattern);
    if (apply_one(app, &r) > 0) {
        imagelib_sync(&app->scene);
        app->modified = true;
        undo_push(app, N_("Trocar arquivo"));
    }
    XResult* old = result_of(f->path);
    if (old) old->it.found[0] = '\0', old->use = false;
    refresh(app);
}

static void add_folder(App* app) {
    char dir[PACKFILE_PATH_LEN] = "";
    if (app->filepath[0]) folder_of(app->filepath, dir, sizeof dir);
    if (!platform_folder_dialog(app->window, TR("Procurar nesta pasta"), dir, sizeof dir) || !dir[0]) return;
    if (g_x.extra_n < 8) snprintf(g_x.extra[g_x.extra_n++], PACKFILE_PATH_LEN, "%s", dir);
    else snprintf(g_x.extra[7], PACKFILE_PATH_LEN, "%s", dir);
    start_search(app);
}

// --- Operations -------------------------------------------------------------------------------------------------------

static void pack_all(App* app) {
    int failed = 0, n = extdata_pack_all(&app->scene, &failed);
    if (n) app->modified = true;
    refresh(app);
    if (failed) snprintf(g_x.status, sizeof g_x.status, TR("%d arquivos empacotados; %d não puderam ser lidos (faltando?)."), n, failed);
    else snprintf(g_x.status, sizeof g_x.status, TR("%d arquivos empacotados no .tlend (salve para gravá-los)."), n);
    app_set_status(app, "%s", g_x.status);
}

static void unpack_all(App* app, UnpackMode m) {
    int failed = 0, n = extdata_unpack_all(&app->scene, m, app->filepath, &failed);
    if (n) app->modified = true;
    imagelib_sync(&app->scene);
    refresh(app);
    if (failed) snprintf(g_x.status, sizeof g_x.status, TR("%d arquivos desempacotados; %d não puderam ser gravados."), n, failed);
    else snprintf(g_x.status, sizeof g_x.status, TR("%d arquivos desempacotados."), n);
    app_set_status(app, "%s", g_x.status);
}

static void set_absolute(App* app, bool absolute) {
    app->scene.absolute_paths = absolute;
    app->modified = true;
    int n = extdata_count_under(&app->scene, app->filepath);
    if (absolute) snprintf(g_x.status, sizeof g_x.status, "%s", TR("Os caminhos ficam absolutos ao salvar."));
    else if (!app->filepath[0])
        snprintf(g_x.status, sizeof g_x.status, "%s", TR("Salve o arquivo: os caminhos dentro da pasta dele ficam relativos (//)."));
    else snprintf(g_x.status, sizeof g_x.status, TR("%d caminhos dentro da pasta do arquivo ficam relativos (//) ao salvar."), n);
    app_set_status(app, "%s", g_x.status);
}

static void unpack_menu_items(App* app) {
    for (int m = 0; m < UNPACK_MODE_COUNT; m++) {
        bool local = m == UNPACK_USE_LOCAL || m == UNPACK_WRITE_LOCAL;
        if (ui_menu_item(ICON_EXPORT, TR(extdata_unpack_mode_name((UnpackMode)m)), -1, false,
                         packfile_count() > 0 && (!local || app->filepath[0])))
            unpack_all(app, (UnpackMode)m);
        if (local && !app->filepath[0]) igSetItemTooltip("%s", TR("Salve o arquivo antes: as pastas ficam ao lado dele"));
    }
}

void ui_extdata_open(App* app, bool search) {
    g_x.open = true;
    g_x.focus = true;
    refresh(app);
    if (search) {
        g_x.only_missing = true;
        start_search(app);
    }
}

void ui_extdata_file_menu(App* app) {
    if (!ui_begin_menu(ICON_AS_FOLDER, TR("Dados externos"), true)) return;
    if (ui_menu_item(ICON_IMPORT, TR("Empacotar recursos"), -1, false, true)) pack_all(app);
    igSetItemTooltip("%s", TR("Guarda dentro do .tlend uma cópia de cada textura, som, vídeo, volume e fonte usados: o arquivo abre "
                              "em outro computador sem as pastas"));
    if (ui_begin_menu(ICON_EXPORT, TR("Desempacotar recursos"), packfile_count() > 0)) {
        unpack_menu_items(app);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_CHECK, TR("Empacotar automaticamente"), -1, app->scene.autopack, true)) {
        app->scene.autopack = !app->scene.autopack;
        app->modified = true;
    }
    igSetItemTooltip("%s", TR("Empacota tudo a cada vez que o arquivo é salvo"));
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Tornar caminhos relativos"), -1, !app->scene.absolute_paths, true)) set_absolute(app, false);
    igSetItemTooltip("%s", TR("Os arquivos dentro da pasta do .tlend são gravados como //pasta/arquivo: a pasta inteira pode ser "
                              "mandada ou movida (o padrão)"));
    if (ui_menu_item(ICON_NONE, TR("Tornar caminhos absolutos"), -1, app->scene.absolute_paths, true)) set_absolute(app, true);
    igSeparator();
    if (ui_menu_item(ICON_WARNING, TR("Relatar arquivos faltando"), -1, false, true)) {
        refresh(app);
        if (g_x.list.missing) {
            snprintf(g_x.status, sizeof g_x.status, TR("%d arquivos faltando."), g_x.list.missing);
            g_x.only_missing = true;
            g_x.open = g_x.focus = true;
        } else {
            snprintf(g_x.status, sizeof g_x.status, "%s", TR("Nenhum arquivo faltando."));
        }
        app_set_status(app, "%s", g_x.status);
    }
    if (ui_menu_item(ICON_ZOOM, TR("Procurar arquivos faltando..."), -1, false, true)) ui_extdata_open(app, true);
    igSetItemTooltip("%s", TR("Procura as texturas, sons e vídeos que não estão neste computador: pelo conteúdo, pelo nome, pelas "
                              "pastas do projeto e por nomes parecidos"));
    if (ui_menu_item(ICON_AS_FOLDER, TR("Gerenciar dados externos..."), -1, g_x.open, true)) ui_extdata_open(app, false);
    ui_end_menu();
}

void ui_extdata_after_open(App* app) {
    search_free();
    free(g_x.res);
    g_x.res = NULL;
    g_x.res_n = 0;
    g_x.status[0] = '\0';
    refresh(app);
    if (g_x.list.missing > 0) {
        ui_extdata_open(app, true);
        app_set_status(app, TR("%d arquivos da cena não estão neste computador: procurando..."), g_x.list.missing);
    } else {
        g_x.open = false;
    }
}

void ui_extdata_file_new(App* app) {
    (void)app;
    search_free();
    free(g_x.res);
    g_x.res = NULL;
    g_x.res_n = 0;
    g_x.status[0] = '\0';
    g_x.open = false;
    packfile_clear();
    assetfind_clear_notes();
}

// --- The window -------------------------------------------------------------------------------------------------------

static void size_text(uint64_t b, char* out, size_t cap) {
    if (b >= 1024ull * 1024 * 1024) snprintf(out, cap, "%.2f GB", (double)b / (1024.0 * 1024 * 1024));
    else if (b >= 1024 * 1024) snprintf(out, cap, "%.1f MB", (double)b / (1024.0 * 1024));
    else snprintf(out, cap, "%.0f KB", (double)b / 1024.0);
}

static void draw_row(App* app, int i, bool* changed) {
    const ExtFile* f = &g_x.list.files[i];
    float sc = app->ui_scale;
    igPushID_Int(i);
    igTableNextRow(0, 0.0f);
    igTableNextColumn();
    ImVec2_c p = igGetCursorScreenPos();
    float fs = igGetFontSize();
    uint32_t col = igGetColorU32_Vec4(f->present ? V4(0.75f, 0.78f, 0.82f, 1) : V4(0.95f, 0.45f, 0.35f, 1));
    icon_draw(igGetWindowDrawList(), kind_icon(f->kind), p.x, p.y, fs, col);
    igDummy(V2(fs + 4 * sc, fs));
    igSameLine(0, -1);
    igTextUnformatted(TR(extdata_kind_name(f->kind)), NULL);
    igTableNextColumn();
    igTextUnformatted(base_name(f->path), NULL);
    if (igIsItemHovered(0)) igSetTooltip("%s", f->path);
    igTableNextColumn();
    if (f->packed) igTextColored(V4(0.45f, 0.75f, 1.0f, 1), "%s", TR("Empacotado"));
    else if (f->present) igTextColored(V4(0.45f, 0.85f, 0.5f, 1), "%s", TR("No disco"));
    else igTextColored(V4(0.95f, 0.45f, 0.35f, 1), "%s", TR("Faltando"));
    igTableNextColumn();
    if (f->present) {
        if (extdata_packable(f) && !f->packed) {
            if (igSmallButton(TR("Empacotar"))) {
                if (extdata_pack_one(&app->scene, f->path)) app->modified = true;
                *changed = true;
            }
        } else if (f->packed) {
            if (igSmallButton(TR("Desempacotar"))) igOpenPopup_Str("##unpack1", 0);
            if (igBeginPopup("##unpack1", 0)) {
                for (int m = 0; m < UNPACK_MODE_COUNT; m++) {
                    bool local = m == UNPACK_USE_LOCAL || m == UNPACK_WRITE_LOCAL;
                    if (igMenuItem_Bool(TR(extdata_unpack_mode_name((UnpackMode)m)), NULL, false, !local || app->filepath[0])) {
                        char err[160] = "";
                        if (!extdata_unpack_one(&app->scene, f->path, (UnpackMode)m, app->filepath, err, sizeof err))
                            snprintf(g_x.status, sizeof g_x.status, "%s", TR(err));
                        imagelib_sync(&app->scene);
                        app->modified = true;
                        *changed = true;
                    }
                }
                igEndPopup();
            }
        }
#ifndef __ANDROID__
        igSameLine(0, -1);
        if (igSmallButton(TR("Pasta"))) {
            char dir[PACKFILE_PATH_LEN];
            folder_of(f->path, dir, sizeof dir);
            tl_open_folder(dir);
        }
        igSetItemTooltip("%s", TR("Abre a pasta do arquivo"));
#endif
    } else {
        XResult* r = result_of(f->path);
        if (r && r->it.found[0]) {
            igCheckbox("##use", &r->use);
            igSameLine(0, -1);
            ImVec4_c mc = r->it.match == FIND_IDENTICAL       ? V4(0.45f, 0.85f, 0.5f, 1)
                          : r->it.match >= FIND_SAME_NAME && !r->it.content_differs ? V4(0.75f, 0.85f, 0.45f, 1)
                                                                                     : V4(0.95f, 0.75f, 0.35f, 1);
            igTextColored(mc, "%s", TR(assetfind_match_name(r->it.match)));
            if (igIsItemHovered(0)) {
                igBeginTooltip();
                igTextUnformatted(TR(assetfind_match_tip(r->it.match)), NULL);
                if (r->it.content_differs) igTextColored(V4(0.95f, 0.75f, 0.35f, 1), "%s", TR("Atenção: o conteúdo não é o mesmo de quando a cena foi salva"));
                igSeparator();
                igText("%s", r->it.found);
                if (r->it.candidates > 1) igTextDisabled(TR("%d arquivos parecidos achados"), r->it.candidates);
                igEndTooltip();
            }
            igSameLine(0, -1);
            igTextDisabled("%s", base_name(r->it.found));
        } else if (r) {
            igTextDisabled("%s", TR("Não encontrado"));
        } else if (g_x.job) {
            igTextDisabled("%s", TR("Procurando..."));
        }
        igSameLine(0, -1);
        if (igSmallButton(TR("Escolher..."))) {
            pick_file(app, f);
            *changed = true;
        }
        igSetItemTooltip("%s", TR("Escolhe o arquivo à mão"));
    }
    igTableNextColumn();
    char dir[PACKFILE_PATH_LEN];
    folder_of(f->path, dir, sizeof dir);
    igTextDisabled("%s", dir);
    if (igIsItemHovered(0)) igSetTooltip("%s", dir);
    igPopID();
}

void ui_extdata_draw(App* app) {
    poll_search(app);
    if (!g_x.open) return;
    float sc = app->ui_scale;
    if (igGetTime() - g_x.list_time > 1.0) refresh(app); // files appear or go while it is open
    igSetNextWindowSize(V2(860 * sc, 480 * sc), ImGuiCond_FirstUseEver);
    if (g_x.focus) {
        igSetNextWindowFocus();
        g_x.focus = false;
    }
    bool open = true;
    if (igBegin(TR("Dados externos"), &open, ImGuiWindowFlags_NoCollapse)) {
        uint64_t packed_bytes = 0;
        for (int i = 0; i < packfile_count(); i++) {
            PackedInfo pi;
            if (packfile_get(i, &pi)) packed_bytes += pi.size;
        }
        char pb[32];
        size_text(packed_bytes, pb, sizeof pb);
        igText(TR("%d arquivos  |  %d empacotados (%s)  |  %d faltando"), g_x.list.count, g_x.list.packed, pb, g_x.list.missing);
        if (ui_button(TR("Empacotar tudo"), ICON_IMPORT, 0)) pack_all(app);
        igSameLine(0, -1);
        if (ui_button(TR("Desempacotar tudo"), ICON_EXPORT, 0)) igOpenPopup_Str("##unpackall", 0);
        if (igBeginPopup("##unpackall", 0)) {
            unpack_menu_items(app);
            igEndPopup();
        }
        igSameLine(0, -1);
        bool autop = app->scene.autopack;
        if (igCheckbox(TR("Empacotar ao salvar"), &autop)) {
            app->scene.autopack = autop;
            app->modified = true;
        }
        igSameLine(0, -1);
        bool rel = !app->scene.absolute_paths;
        if (igCheckbox(TR("Caminhos relativos (//)"), &rel)) set_absolute(app, !rel);
        igSetItemTooltip("%s", TR("Os arquivos dentro da pasta do .tlend são gravados como //pasta/arquivo"));
        igSeparator();
        // the search
        if (g_x.job) {
            igProgressBar(-1.0f * (float)igGetTime(), V2(200 * sc, 0), "");
            igSameLine(0, -1);
            igText(TR("Procurando... %d arquivos vistos (%.0f s)"), assetfind_scanned(g_x.job), igGetTime() - g_x.job_start);
            igSameLine(0, -1);
            if (ui_button(TR("Cancelar"), ICON_CLOSE, 0)) assetfind_cancel(g_x.job);
        } else {
            if (ui_button(TR("Procurar arquivos faltando"), ICON_ZOOM, 0)) start_search(app);
            igSameLine(0, -1);
            if (ui_button(TR("Procurar em outra pasta..."), ICON_AS_FOLDER, 0)) add_folder(app);
            int checked = 0;
            for (int i = 0; i < g_x.res_n; i++) checked += g_x.res[i].use && g_x.res[i].it.found[0];
            igSameLine(0, -1);
            igBeginDisabled(checked == 0);
            char lab[96];
            snprintf(lab, sizeof lab, TR("Usar os encontrados (%d)"), checked);
            if (ui_button(lab, ICON_CHECK, 0)) apply_found(app);
            igEndDisabled();
        }
        igSameLine(0, -1);
        igCheckbox(TR("Só os faltando"), &g_x.only_missing);
        if (g_x.status[0]) igTextWrapped("%s", g_x.status);
        bool changed = false;
        if (igBeginTable("##extfiles", 5,
                         ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp |
                             ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
                         V2(0, 0), 0.0f)) {
            igTableSetupScrollFreeze(0, 1);
            igTableSetupColumn(TR("Tipo"), 0, 0.9f, 0);
            igTableSetupColumn(TR("Arquivo"), 0, 2.0f, 0);
            igTableSetupColumn(TR("Estado"), 0, 0.9f, 0);
            igTableSetupColumn(TR("Ações / encontrado"), 0, 2.6f, 0);
            igTableSetupColumn(TR("Pasta"), 0, 2.4f, 0);
            igTableHeadersRow();
            for (int i = 0; i < g_x.list.count && !changed; i++) {
                if (g_x.only_missing && g_x.list.files[i].present) continue;
                draw_row(app, i, &changed);
            }
            igEndTable();
        }
        if (changed) refresh(app);
    }
    igEnd();
    if (!open) g_x.open = false;
}
