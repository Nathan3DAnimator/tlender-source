// The bug report window (Help > Report a Bug, the status bar's button) and the notice of the last crash
// (app_report.h). The report is written by bugreport.c.
#include <time.h>

#include "recovery.h"
#include "app_report.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "app_update.h"
#include "bugreport.h"
#include "crashlog.h"
#include "i18n.h"
#include "image.h"
#include "platform.h"
#include "platform_files.h"
#include "ui.h"
#include "viewtex.h"

#define BR_MAX_IMAGES 16
#define BR_THUMB 256 // the texture's longer side (the PNG keeps the full image)

typedef struct BrImage {
    BugImage img;
    TlImage tex; // the thumbnail as an image of the viewtex cache (bottom row first)
} BrImage;

static struct {
    bool open, focus;
    int capture_frames; // frames with the window hidden before the capture (the menu closes, the frame is on screen)
    bool capture_replace;
    char title[256];
    char description[8192];
    char steps[4096];
    bool use_capture, use_context, use_upload;
    BrImage images[BR_MAX_IMAGES];
    int count;
    char error[300];
    bool show_saved;
    char saved_dir[1100], saved_file[1100];
    char upload_msg[400];
    bool crash_sent;
    char crash_msg[400];
    bool crash_checked, show_crash;
    char crash_report[1100], crash_scene[1200], crash_dmp[1200];
    bool with_dmp, with_scene; // what goes with the crash report (the scene only when ticked)
    bool defaults_set;
} g;

static int g_rev = 1;

static void image_free(BrImage* b) {
    free(b->img.rgba);
    free(b->tex.texels);
    memset(b, 0, sizeof *b);
}

static void clear_images(void) {
    for (int i = 0; i < g.count; i++) image_free(&g.images[i]);
    g.count = 0;
}

// Takes rgba (malloc'd, top row first). at = -1: appended; else replaces that slot.
static bool add_image(uint8_t* rgba, int w, int h, const char* label, int at) {
    if (!rgba) return false;
    if (at < 0 && g.count >= BR_MAX_IMAGES) {
        free(rgba);
        snprintf(g.error, sizeof g.error, TR("No máximo %d imagens por relatório"), BR_MAX_IMAGES);
        return false;
    }
    BrImage* b;
    if (at >= 0 && at < g.count) {
        image_free(&g.images[at]);
        b = &g.images[at];
    } else {
        b = &g.images[g.count++];
        memset(b, 0, sizeof *b);
    }
    b->img.rgba = rgba;
    b->img.width = w;
    b->img.height = h;
    snprintf(b->img.label, sizeof b->img.label, "%s", label ? label : "");
    int tw = 0, th = 0;
    uint8_t* thumb = bugreport_downscale(rgba, w, h, BR_THUMB, &tw, &th);
    if (thumb) {
        b->tex.texels = malloc((size_t)tw * th * 4);
        if (b->tex.texels)
            for (int y = 0; y < th; y++) // bottom row first, like every TlImage
                memcpy(b->tex.texels + (size_t)(th - 1 - y) * tw, thumb + (size_t)y * tw * 4, (size_t)tw * 4);
        free(thumb);
        b->tex.width = tw;
        b->tex.height = th;
        b->tex.revision = ++g_rev;
        snprintf(b->tex.path, sizeof b->tex.path, "bugreport:%d", g_rev);
    }
    return true;
}

static void remove_image(int i) {
    if (i < 0 || i >= g.count) return;
    image_free(&g.images[i]);
    memmove(&g.images[i], &g.images[i + 1], (size_t)(g.count - i - 1) * sizeof g.images[0]);
    g.count--;
    memset(&g.images[g.count], 0, sizeof g.images[0]);
}

static const char* file_name(const char* path) {
    const char* s = path;
    for (const char* c = path; *c; c++)
        if (*c == '/' || *c == '\\') s = c + 1;
    return s;
}

static bool add_image_file(const char* path) {
    int w = 0, h = 0;
    char err[200] = "";
    uint8_t* rgba = png_read_rgba(path, &w, &h, err, sizeof err);
    if (!rgba) {
        snprintf(g.error, sizeof g.error, TR("Não foi possível abrir %s: %s"), file_name(path), err);
        return false;
    }
    return add_image(rgba, w, h, file_name(path), -1);
}

static void paste(void) {
    int w = 0, h = 0;
    uint8_t* rgba = bugreport_clipboard_image(&w, &h);
    if (rgba) {
        add_image(rgba, w, h, TR("Imagem colada"), -1);
        return;
    }
    char paths[BR_MAX_IMAGES][1024];
    int n = bugreport_clipboard_files(paths, BR_MAX_IMAGES);
    for (int i = 0; i < n; i++) add_image_file(paths[i]);
    if (!n) snprintf(g.error, sizeof g.error, "%s", TR("A área de transferência não tem uma imagem"));
}

static void set_defaults(void) {
    if (g.defaults_set) return;
    g.use_capture = true;
    g.use_context = true;
    g.use_upload = true;
    g.defaults_set = true;
}

void ui_bugreport_open(App* app) {
    (void)app;
    set_defaults();
    tl_log_action("reportar um bug");
    g.error[0] = 0;
    if (g.open) {
        g.focus = true;
        return;
    }
    if (g.use_capture && g.count == 0) { // the capture first, with this window and the menu out of the way
        g.capture_frames = 2;
        g.capture_replace = false;
    } else {
        g.open = g.focus = true;
    }
}

void ui_bugreport_after_present(App* app) {
    if (g.capture_frames <= 0) return;
    if (--g.capture_frames > 0) return;
    int w = 0, h = 0;
    uint8_t* rgba = NULL;
    rgba = bugreport_capture_window(app->window, &w, &h);
    if (rgba) {
        if (g.capture_replace && g.count > 0) add_image(rgba, w, h, TR("Captura da janela"), 0);
        else {
            // the capture goes first
            if (add_image(rgba, w, h, TR("Captura da janela"), -1) && g.count > 1) {
                BrImage cap = g.images[g.count - 1];
                memmove(&g.images[1], &g.images[0], (size_t)(g.count - 1) * sizeof g.images[0]);
                g.images[0] = cap;
            }
        }
    }
    g.open = g.focus = true;
}

bool ui_bugreport_drop(App* app, int count, const char** paths) {
    (void)app;
    if (!g.open) return false;
    for (int i = 0; i < count; i++) add_image_file(paths[i]);
    g.focus = true;
    return true;
}

void ui_bugreport_shutdown(App* app) {
    (void)app;
    clear_images();
}

// The saved report to the developers: report.md as the text (the relay writes it as its report.md) and the images.
typedef struct SavedFiles {
    char (*paths)[1200];
    int n, cap;
    const char* dir;
} SavedFiles;

static void add_saved(void* user, const TlDirEntry* e) {
    SavedFiles* f = user;
    size_t n = strlen(e->name);
    if (e->is_dir || f->n >= f->cap) return;
    if (n > 4 && !_stricmp(e->name + n - 4, ".png")) snprintf(f->paths[f->n++], 1200, "%s/%s", f->dir, e->name);
}

static bool send_saved(App* app) {
    static char paths[BR_MAX_IMAGES][1200];
    SavedFiles sf = { paths, 0, BR_MAX_IMAGES, g.saved_dir };
    tl_dir_walk(g.saved_dir, add_saved, &sf);
    const char* files[BR_MAX_IMAGES];
    for (int i = 0; i < sf.n; i++) files[i] = paths[i];
    FILE* f = tl_fopen(g.saved_file, "rb");
    if (!f) return false;
    static char body[256 * 1024];
    size_t n = fread(body, 1, sizeof body - 1, f);
    body[n] = 0;
    fclose(f);
    UploadItem it = { UPLOAD_BUG, g.title[0] ? g.title : TR("Bug"), body, NULL, files, sf.n };
    return ui_upload_ask(app, &it, g.upload_msg, sizeof g.upload_msg);
}

static void save(App* app) {
    (void)app;
    g.error[0] = 0;
    if (!g.title[0] && !g.description[0]) {
        snprintf(g.error, sizeof g.error, "%s", TR("Escreva ao menos um título ou uma descrição"));
        return;
    }
    BugImage imgs[BR_MAX_IMAGES];
    for (int i = 0; i < g.count; i++) imgs[i] = g.images[i].img;
    BugReportData r = { g.title, g.description, g.steps, imgs, g.count, g.use_context };
    char err[300] = "";
    if (!bugreport_save(&r, NULL, g.saved_dir, sizeof g.saved_dir, g.saved_file, sizeof g.saved_file, err, sizeof err)) {
        snprintf(g.error, sizeof g.error, TR("Não foi possível salvar: %s"), err);
        return;
    }
    tl_log(TL_LOG_INFO, "relatório de bug salvo em %s", g.saved_dir);
    g.upload_msg[0] = 0;
    bool asked = g.use_upload && app_upload_enabled() && send_saved(app);
    g.open = false;
    g.show_saved = !asked; // asked: the confirmation window is in front (the folder is in the log and the status)
    if (asked) app_set_status(app, TR("Relatório salvo em %s"), g.saved_dir);
    g.title[0] = g.description[0] = g.steps[0] = 0;
    clear_images();
}

static void draw_thumbnails(App* app) {
    float s = app->ui_scale, side = 140.0f * s, tall = side * 0.625f; // a 16:10 frame
    ImGuiStyle* st = igGetStyle();
    float avail = igGetContentRegionAvail().x, x = 0.0f;
    int remove = -1;
    for (int i = 0; i < g.count; i++) {
        BrImage* b = &g.images[i];
        if (i > 0) {
            if (x + side + st->ItemSpacing.x <= avail) igSameLine(0, -1);
            else x = 0.0f;
        }
        igPushID_Int(i);
        igBeginGroup();
        ImVec2_c p = igGetCursorScreenPos();
        int tw = 0, th = 0;
        VkDescriptorSet set = b->tex.texels ? viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &b->tex, &tw, &th)
                                            : VK_NULL_HANDLE;
        igDummy(V2(side, tall));
        ImDrawList* dl = igGetWindowDrawList();
        ImDrawList_AddRectFilled(dl, p, V2(p.x + side, p.y + tall), igGetColorU32_Col(ImGuiCol_FrameBg, 1.0f), 4.0f * s, 0);
        if (set && tw > 0 && th > 0) {
            float k = (float)tw / th > side / tall ? side / tw : tall / th, dw = tw * k, dh = th * k;
            float ox = p.x + (side - dw) * 0.5f, oy = p.y + (tall - dh) * 0.5f;
            ImTextureRef_c ref;
            ref._TexData = NULL;
            ref._TexID = (ImTextureID)(uintptr_t)set;
            ImDrawList_AddImage(dl, ref, V2(ox, oy), V2(ox + dw, oy + dh), V2(0, 1), V2(1, 0), 0xFFFFFFFF);
        }
        if (igIsItemHovered(0))
            igSetTooltip("%s\n%d x %d", b->img.label, b->img.width, b->img.height);
        // The remove button over the corner
        ImVec2_c after = igGetCursorScreenPos();
        float bs = igGetFrameHeight();
        igSetCursorScreenPos(V2(p.x + side - bs - 2.0f * s, p.y + 2.0f * s));
        if (ui_icon_button("##rm", ICON_CLOSE, false, TR("Remover a imagem"))) remove = i;
        igSetCursorScreenPos(after);
        char label[80];
        snprintf(label, sizeof label, "%.18s", b->img.label);
        igTextDisabled("%s", label);
        igEndGroup();
        igPopID();
        x += side + st->ItemSpacing.x;
    }
    if (remove >= 0) remove_image(remove);
    if (!g.count) igTextDisabled("%s", TR("Nenhuma imagem. Cole (Ctrl+V), arraste arquivos para a janela ou adicione."));
}

static void draw_window(App* app) {
    if (!g.open || g.capture_frames > 0) return;
    float s = app->ui_scale;
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowSize(V2(660.0f * s, 700.0f * s), ImGuiCond_Appearing);
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    if (g.focus) {
        igSetNextWindowFocus();
        g.focus = false;
    }
    bool open = true;
    if (igBegin(TR_ID("Reportar um bug"), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        igTextWrapped("%s", TR("Descreva o problema. O relatório vai para a pasta bugReport, ao lado do programa, com as "
                               "imagens, o estado do programa, as últimas ações e o log."));
        igSpacing();
        igTextUnformatted(TR("Título"), NULL);
        igSetNextItemWidth(-1.0f);
        igInputText("##title", g.title, sizeof g.title, 0, NULL, NULL);
        igTextUnformatted(TR("O que aconteceu"), NULL);
        igInputTextMultiline("##desc", g.description, sizeof g.description, V2(-1.0f, 130.0f * s), 0, NULL, NULL);
        igTextUnformatted(TR("Passos para reproduzir"), NULL);
        igInputTextMultiline("##steps", g.steps, sizeof g.steps, V2(-1.0f, 90.0f * s), 0, NULL, NULL);
        igSpacing();
        igSeparatorText(TR("Imagens"));
        draw_thumbnails(app);
        if (ui_button(TR("Adicionar imagens..."), ICON_ADD, 0)) {
            char files[BR_MAX_IMAGES][1024];
            int n = platform_file_dialog_multi(app->window, TR("Imagens"), "png;jpg;jpeg", files, BR_MAX_IMAGES);
            for (int i = 0; i < n; i++) add_image_file(files[i]);
        }
        igSameLine(0, -1);
        if (ui_button(TR("Colar (Ctrl+V)"), ICON_DUPLICATE, 0)) paste();
        igSameLine(0, -1);
        if (ui_button(TR("Capturar a janela de novo"), ICON_RENDER, 0)) {
            g.capture_frames = 2;
            g.capture_replace = g.count > 0 && !strcmp(g.images[0].img.label, TR("Captura da janela"));
        }
        // Ctrl+V with no text field active pastes an image
        ImGuiIO* io = igGetIO_Nil();
        if (igIsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io->WantTextInput && io->KeyCtrl &&
            igIsKeyPressed_Bool(ImGuiKey_V, false))
            paste();
        igSpacing();
        igCheckbox(TR("Incluir o sistema, o estado do programa, as últimas ações e o log"), &g.use_context);
        igCheckbox(TR("Capturar a janela ao abrir"), &g.use_capture);
        if (!app_upload_enabled()) igBeginDisabled(true);
        igCheckbox(TR("Enviar também aos desenvolvedores (GitHub)"), &g.use_upload);
        if (!app_upload_enabled()) {
            igEndDisabled();
            if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                igSetTooltip("%s", TR("O envio ainda não foi configurado nesta build: o relatório fica só na pasta local"));
        } else if (igIsItemHovered(0)) {
            igSetTooltip("%s", TR("O texto, as imagens e o relatório, sem o seu nome de usuário, a pasta pessoal, o nome do "
                                  "computador e e-mails"));
        }
        if (g.error[0]) igTextColored(V4(1.0f, 0.45f, 0.35f, 1.0f), "%s", g.error);
        igSpacing();
        if (ui_button(TR("Salvar relatório"), ICON_FILE_SAVE, 160.0f * s)) save(app);
        igSameLine(0, -1);
        if (ui_button(TR("Cancelar"), ICON_NONE, 100.0f * s)) open = false;
    }
    igEnd();
    if (!open) g.open = false;
}

static void draw_saved(App* app) {
    if (!g.show_saved) return;
    float s = app->ui_scale;
    igOpenPopup_Str(TR_ID("Relatório salvo"), 0);
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    igSetNextWindowSize(V2(560.0f * s, 0), ImGuiCond_Appearing);
    if (igBeginPopupModal(TR_ID("Relatório salvo"), NULL, ImGuiWindowFlags_NoSavedSettings)) {
        igTextWrapped("%s", TR("O relatório do bug foi salvo em:"));
        igTextWrapped("%s", g.saved_dir);
        if (g.upload_msg[0]) {
            igSpacing();
            igTextWrapped("%s", g.upload_msg);
        }
        igSpacing();
        if (ui_button(TR("Abrir a pasta"), ICON_FILE_OPEN, 0)) crash_open_folder(g.saved_dir, g.saved_file);
        igSameLine(0, -1);
        if (ui_button(TR("Fechar"), ICON_NONE, 100.0f * s)) {
            g.show_saved = false;
            igCloseCurrentPopup();
        }
        igEndPopup();
    }
}

// The crash report to the developers: its text as the body, the minidump when it fits the relay's 3 MB (and the user
// keeps it ticked), the emergency save only when ticked. ask: the confirmation window; else straight to the outbox
// ("Always send": the text and the minidump, never the scene).
static void send_crash(App* app, bool ask) {
    FILE* f = tl_fopen(g.crash_report, "rb");
    if (!f) return;
    static char text[UPLOAD_MAX_BODY];
    size_t n = fread(text, 1, sizeof text - 1, f);
    text[n] = 0;
    fclose(f);
    char title[300] = "Crash";
    const char* tipo = strstr(text, "**Tipo**: ");
    const char* onde = strstr(text, "**Onde**: ");
    if (tipo) {
        const char* e = strchr(tipo, '\n');
        snprintf(title, sizeof title, "%.*s", (int)((e ? e : tipo + 80) - (tipo + 10)), tipo + 10);
    }
    if (onde) {
        const char* e = strchr(onde, '\n');
        size_t l = strlen(title);
        snprintf(title + l, sizeof title - l, " em %.*s", (int)((e ? e : onde + 80) - (onde + 10)), onde + 10);
    }
    const char* files[2];
    int nf = 0;
    if (g.crash_dmp[0] && (g.with_dmp || !ask)) files[nf++] = g.crash_dmp;
    if (ask && g.with_scene && g.crash_scene[0]) files[nf++] = g.crash_scene;
    UploadItem it = { UPLOAD_CRASH, title, text, NULL, files, nf };
    if (ask) g.crash_sent = ui_upload_ask(app, &it, g.crash_msg, sizeof g.crash_msg);
    else g.crash_sent = app_upload_send(app, &it, g.crash_msg, sizeof g.crash_msg);
}

static RecoveryOffer g_offer; // what the last crash left to recover (recovery.h)

// A button that brings back one of the two (the scene saved at the crash, the autosave) as an unsaved scene.
static bool recover_button(App* app, int which) {
    char text[260], label[320];
    recovery_describe(&g_offer, which, (int64_t)time(NULL), text, sizeof text);
    if (!text[0]) return false;
    bool both = g_offer.crash_scene[0] && g_offer.autosave[0];
    snprintf(label, sizeof label, "%s%s", text, both && which == g_offer.best ? TR(" (a mais recente)") : "");
    if (!ui_button(label, ICON_FILE_OPEN, 0)) return false;
    g.show_crash = false;
    igCloseCurrentPopup();
    app_recover_file(app, recovery_path(&g_offer, which, NULL));
    return true;
}

static void draw_crash_notice(App* app) {
    if (!g.crash_checked) {
        g.crash_checked = true;
        if (crash_take_pending(g.crash_report, sizeof g.crash_report)) {
            g.show_crash = true;
            size_t n = strlen(g.crash_report);
            if (n > 4) { // the emergency save next to it (<report>_cena.tlend)
                snprintf(g.crash_scene, sizeof g.crash_scene, "%.*s_cena.tlend", (int)(n - 4), g.crash_report);
                FILE* f = tl_fopen(g.crash_scene, "rb");
                if (f) fclose(f);
                else g.crash_scene[0] = 0;
                // the minidump of the same name, only when it fits the relay's 3 MB
                snprintf(g.crash_dmp, sizeof g.crash_dmp, "%.*s.dmp", (int)(n - 4), g.crash_report);
                uint64_t size = 0;
                if (!tl_file_stat(g.crash_dmp, &size, NULL, NULL) || size > UPLOAD_MAX_FILE) g.crash_dmp[0] = 0;
                g.with_dmp = g.crash_dmp[0] != 0;
                g.with_scene = false; // the scene only with the user's explicit tick
            }
            recovery_offer_build(g.crash_report, app->autosave_path, &g_offer);
            tl_log(TL_LOG_WARN, "o programa travou na última vez: %s", g.crash_report);
            if (app_state()->crash_upload_auto && app_upload_enabled()) send_crash(app, false);
        }
    }
    if (!g.show_crash) return;
    float s = app->ui_scale;
    igOpenPopup_Str(TR_ID("O Tlender travou na última vez"), 0);
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    igSetNextWindowSize(V2(600.0f * s, 0), ImGuiCond_Appearing);
    if (igBeginPopupModal(TR_ID("O Tlender travou na última vez"), NULL, ImGuiWindowFlags_NoSavedSettings)) {
        char headline[200];
        recovery_crash_headline(&g_offer, headline, sizeof headline);
        igTextWrapped("%s", headline);
        if (g_offer.best != RECOVERY_NONE) { // the offer of this crash: what can come back, the newest first
            igSpacing();
            igTextUnformatted(TR("Recuperar o trabalho (volta como uma cena sem nome, para salvar):"), NULL);
            bool done = recover_button(app, g_offer.best);
            if (!done) recover_button(app, g_offer.best == RECOVERY_CRASH_SCENE ? RECOVERY_AUTOSAVE : RECOVERY_CRASH_SCENE);
            igSeparator();
        } else {
            igTextDisabled("%s", TR("Não há cena salva nem autossalvamento para recuperar."));
        }
        igTextWrapped("%s", TR("Um relatório do crash foi salvo em:"));
        igTextWrapped("%s", g.crash_report);
        if (g.crash_scene[0]) {
            igSpacing();
            igTextWrapped("%s", TR("A cena foi salva no momento do crash (pode estar incompleta):"));
            igTextWrapped("%s", g.crash_scene);
        }
        igSpacing();
        char folder[1100];
        snprintf(folder, sizeof folder, "%s", g.crash_report);
        char* slash = strrchr(folder, '\\');
        if (!slash) slash = strrchr(folder, '/');
        if (slash) *slash = 0;
        igSpacing();
        if (g.crash_sent || g.crash_msg[0]) {
            igTextWrapped("%s", g.crash_msg);
        } else if (app_upload_enabled()) {
            if (g.crash_dmp[0]) igCheckbox(TR("Incluir o minidump (.dmp)"), &g.with_dmp);
            else igTextDisabled("%s", TR("O minidump passa de 3 MB: fica só aqui"));
            if (g.crash_scene[0]) {
                igCheckbox(TR("Incluir a cena salva no crash"), &g.with_scene);
                if (igIsItemHovered(0)) igSetTooltip("%s", TR("A sua cena vai junto: marque só se puder compartilhá-la"));
            }
            if (ui_button(TR("Enviar o relatório aos desenvolvedores"), ICON_EXPORT, 0)) {
                g.show_crash = false; // the confirmation window comes next (this one is modal)
                igCloseCurrentPopup();
                send_crash(app, true);
            }
            if (igIsItemHovered(0))
                igSetTooltip("%s", TR("Mostra antes o que vai: o texto do relatório, sem o seu nome de usuário, a pasta pessoal, "
                                      "o nome do computador e e-mails, e os arquivos marcados."));
            igSameLine(0, -1);
            AppState* st = app_state();
            if (igCheckbox(TR("Sempre enviar"), &st->crash_upload_auto)) app_state_changed();
            if (igIsItemHovered(0)) igSetTooltip("%s", TR("Das próximas vezes, o texto e o minidump vão sem perguntar (nunca a cena)"));
        }
        if (ui_button(TR("Abrir a pasta"), ICON_FILE_OPEN, 0)) crash_open_folder(folder, g.crash_report);
        igSameLine(0, -1);
        if (ui_button(TR("Abrir o relatório"), ICON_FILE_NEW, 0)) crash_open_file(g.crash_report);
        igSameLine(0, -1);
        if (ui_button(TR("Fechar"), ICON_NONE, 100.0f * s)) {
            g.show_crash = false;
            igCloseCurrentPopup();
        }
        igEndPopup();
    }
}

void ui_bugreport_draw(App* app) {
    set_defaults();
    draw_crash_notice(app);
    draw_window(app);
    draw_saved(app);
}
