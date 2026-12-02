// The splash screen, like Blender's: the image with the version, New File / Open / Recover on the left, the recent files
// on the right and the links below; a click outside or Esc closes it. After an update (the first run of a version
// whose notes were not seen) a bar above the image says so, with a button to the release notes and one to close it.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include <time.h>

#include "recovery.h"
#include "app.h"
#include "examples.h"
#include "app_report.h"
#include "app_update.h"
#include "crashlog.h"
#include "i18n.h"
#include "icons.h"
#include "image.h"
#include "platform.h"
#include "platform_files.h"
#include "release_notes.h"
#include "tasks.h"
#include "ui.h"
#include "viewtex.h"

static const unsigned char k_splash_png[] = {
#include "splash.png.inc"
};

static struct {
    bool open, opened_frame;
    bool notice;         // the "updated" bar
    char notice_text[300];
    TlImage tex;
    bool tex_tried;
    int frames;
    float below_h; // last frame's height of everything under the art (sizes the art so the whole splash fits)
} S;

bool ui_splash_is_open(void) { return S.open; }
void ui_splash_dismiss(void) { S.open = false; } // the in-app tests that are watched (app_smoke.c)

static void load_image(void) {
    if (S.tex_tried) return;
    S.tex_tried = true;
    int w = 0, h = 0;
    char err[200];
    uint8_t* rgba = sizeof k_splash_png > 8 ? png_decode_rgba(k_splash_png, sizeof k_splash_png - 1, &w, &h, err, sizeof err) : NULL;
    if (!rgba) return;
    S.tex.texels = malloc((size_t)w * h * 4);
    if (S.tex.texels)
        for (int y = 0; y < h; y++) memcpy(S.tex.texels + (size_t)(h - 1 - y) * w, rgba + (size_t)y * w * 4, (size_t)w * 4);
    free(rgba);
    S.tex.width = w;
    S.tex.height = h;
    S.tex.revision = 1;
    snprintf(S.tex.path, sizeof S.tex.path, "splash:%s", TLENDER_VERSION);
}

void ui_splash_open(App* app) {
    (void)app;
    S.open = true;
    S.opened_frame = true;
    S.frames = 0;
    // the notice: this version's notes exist and were not seen
    AppState* st = app_state();
    S.notice = false;
    char dir[1100];
    if (appstate_notice_due(st, TLENDER_VERSION) && rn_notes_dir(dir, sizeof dir)) {
        char path[1200];
        char* text = rn_read(dir, TLENDER_VERSION, "pt", path, sizeof path);
        if (text) {
            S.notice = true;
            free(text);
            // a fresh install has no earlier version: "what is new" instead of "updated"
            bool updated = st->notes_seen[0] != 0;
            snprintf(S.notice_text, sizeof S.notice_text,
                     updated ? TR("O Tlender foi atualizado para a versão %s. Veja o que mudou nas notas da versão.")
                             : TR("Bem-vindo ao Tlender %s. Veja as novidades desta versão nas notas."),
                     TLENDER_VERSION);
        }
    }
    tl_log_action("tela de abertura");
}

static void close_splash(void) {
    S.open = false;
    if (S.notice) { // seen: not shown again for this version
        AppState* st = app_state();
        snprintf(st->notes_seen, sizeof st->notes_seen, "%s", TLENDER_VERSION);
        app_state_changed();
        S.notice = false;
    }
}

static const char* file_name(const char* p) {
    const char* s = p;
    for (const char* c = p; *c; c++)
        if (*c == '/' || *c == '\\') s = c + 1;
    return s;
}

// A plain link-like row (icon + text), true when clicked.
static bool row(const char* id, int icon, const char* text, const char* tip, bool enabled) {
    float s = ui_s();
    igPushID_Str(id);
    ImVec2_c p = igGetCursorScreenPos();
    float w = igGetContentRegionAvail().x, h = igGetFrameHeight();
    if (!enabled) igBeginDisabled(true);
    bool clicked = igInvisibleButton("##row", V2(w, h), 0);
    bool hov = igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled); // a missing recent file still shows its path
    if (!enabled) igEndDisabled();
    ImDrawList* dl = igGetWindowDrawList();
    if (hov && enabled) ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), theme_with_alpha(g_theme.sel, 0.35f), 3 * s, 0);
    igSetCursorScreenPos(V2(p.x + 4 * s, p.y));
    igAlignTextToFramePadding(); // the text centered in the row like the icon
    if (icon != ICON_NONE) {
        ui_icon(icon, enabled ? 0 : COL32(130, 130, 130, 255));
        igSameLine(0, 6 * s);
    }
    if (enabled) igTextUnformatted(text, NULL);
    else igTextDisabled("%s", text);
    igSetCursorScreenPos(V2(p.x, p.y + h));
    igDummy(V2(0, 0));
    if (hov && tip) igSetTooltip("%s", tip);
    igPopID();
    return clicked && enabled;
}

// --- The texts over the art (data/branding/splash.png, made by tools/make_branding.ps1) ---
// The art has dark panels where its own texts were taken out; the program writes its texts there, translated, so the
// boxes below are in the art's pixels (1536 x 1024). Fonts are sized in the art's pixels too, so the layout scales.
#define ART_W 1536.0f
#define ART_H 1024.0f
#define ART_BLUE COL32(70, 150, 255, 255)
#define ART_ORANGE COL32(255, 140, 45, 255)

typedef struct {
    ImDrawList* dl;
    ImVec2_c p; // the art's top-left corner on screen
    float k;    // screen px per art px
    float s;    // the UI scale (fonts are pushed unscaled)
} Art;

static ImVec2_c art_at(const Art* a, float x, float y) { return V2(a->p.x + x * a->k, a->p.y + y * a->k); }
static void art_font(const Art* a, float art_px) { igPushFont(NULL, art_px * a->k / a->s); }

static void art_text(const Art* a, ImVec2_c at, ImU32 col, const char* t) {
    float o = fmaxf(1.0f, 1.2f * a->s);
    ImDrawList_AddText_Vec2(a->dl, V2(at.x + o, at.y + o), COL32(0, 0, 0, 180), t, NULL);
    ImDrawList_AddText_Vec2(a->dl, at, col, t, NULL);
}

// A label in one of the art's dark boxes: one line, or two (split at the space nearest the middle) when it doesn't fit,
// shrunk only if still too wide. center: centered, else left-aligned after the accent bar (accent 0 = none).
static void art_label(const Art* a, float x, float y, float w, float h, const char* text, float size, ImU32 col, ImU32 accent,
                      bool center) {
    float pad = accent ? 22.0f : 12.0f;
    float avail = (w - pad - 12.0f) * a->k;
    char l1[160], l2[160];
    snprintf(l1, sizeof l1, "%s", text);
    l2[0] = 0;
    art_font(a, size);
    float tw = igCalcTextSize(l1, NULL, false, 0).x;
    igPopFont();
    if (tw > avail) { // two lines
        const char* mid = text + strlen(text) / 2;
        const char* best = NULL;
        for (const char* c = text; *c; c++)
            if (*c == ' ' && (!best || fabsf((float)(c - mid)) < fabsf((float)(best - mid)))) best = c;
        if (best) {
            snprintf(l1, sizeof l1, "%.*s", (int)(best - text), text);
            snprintf(l2, sizeof l2, "%s", best + 1);
            size = fminf(size, h * 0.40f);
        }
    }
    art_font(a, size);
    float w1 = igCalcTextSize(l1, NULL, false, 0).x, w2 = l2[0] ? igCalcTextSize(l2, NULL, false, 0).x : 0;
    float wide = fmaxf(w1, w2);
    if (wide > avail) {
        igPopFont();
        size *= avail / wide;
        art_font(a, size);
        w1 = igCalcTextSize(l1, NULL, false, 0).x;
        w2 = l2[0] ? igCalcTextSize(l2, NULL, false, 0).x : 0;
    }
    float lh = igGetFontSize(), gap = l2[0] ? lh * 0.05f : 0;
    float block = l2[0] ? 2 * lh + gap : lh;
    ImVec2_c c = art_at(a, x, y + h * 0.5f);
    float top = c.y - block * 0.5f;
    if (accent) {
        ImVec2_c b0 = art_at(a, x + 9, y + h * 0.2f), b1 = art_at(a, x + 13, y + h * 0.8f);
        ImDrawList_AddRectFilled(a->dl, b0, b1, accent, 2 * a->k, 0);
    }
    float x0 = art_at(a, x + pad, 0).x, xc = art_at(a, x + w * 0.5f, 0).x;
    art_text(a, V2(center ? xc - w1 * 0.5f : x0, top), col, l1);
    if (l2[0]) art_text(a, V2(center ? xc - w2 * 0.5f : x0, top + lh + gap), col, l2);
    igPopFont();
}

// The loading state: the oldest running task (the GPU kernels compiling at start-up...), or ready.
static void art_progress(const Art* a) {
    TaskInfo tk[8];
    int n = task_snapshot(tk, 8);
    char line[300];
    float prog = 1.0f;
    if (n > 0) {
        prog = tk[0].progress;
        int len = snprintf(line, sizeof line, "%s", TR(tk[0].name));
        if (tk[0].detail[0] && len < (int)sizeof line) len += snprintf(line + len, sizeof line - len, " · %s", tk[0].detail);
        if (n > 1 && len < (int)sizeof line) snprintf(line + len, sizeof line - len, "  (+%d)", n - 1);
    } else {
        snprintf(line, sizeof line, "%s", TR("Pronto para criar"));
    }
    float x0 = 70, x1 = ART_W - 70, ty = 930, by = 968, bh = 9;
    art_font(a, 25);
    art_text(a, art_at(a, x0, ty), COL32(225, 230, 240, 235), line);
    if (prog >= 0) {
        char pct[16];
        snprintf(pct, sizeof pct, "%d%%", (int)(prog * 100.0f + 0.5f));
        ImVec2_c ps = igCalcTextSize(pct, NULL, false, 0);
        art_text(a, V2(art_at(a, x1, 0).x - ps.x, art_at(a, 0, ty).y), COL32(225, 230, 240, 235), pct);
    }
    igPopFont();
    ImVec2_c b0 = art_at(a, x0, by), b1 = art_at(a, x1, by + bh);
    float r = bh * 0.5f * a->k;
    ImDrawList_AddRectFilled(a->dl, b0, b1, COL32(255, 255, 255, 30), r, 0);
    float f0 = 0, f1 = prog;
    if (prog < 0) { // unknown: a segment sweeping across
        float t = (float)fmod(tl_time_seconds() * 0.55, 1.0);
        f0 = fmaxf(0, t * 1.3f - 0.3f);
        f1 = fminf(1, t * 1.3f);
    }
    if (f1 > f0) {
        float xa = b0.x + (b1.x - b0.x) * f0, xb = b0.x + (b1.x - b0.x) * f1;
        ImDrawList_AddRectFilledMultiColor(a->dl, V2(xa, b0.y), V2(xb, b1.y), ART_BLUE, ART_ORANGE, ART_ORANGE, ART_BLUE);
    }
}

static void draw_art_texts(ImDrawList* dl, ImVec2_c p, float k, float s) {
    Art a = { dl, p, k, s };
    const ImU32 white = COL32(240, 243, 248, 245), dim = COL32(175, 185, 200, 235);
    char ver[64];
    snprintf(ver, sizeof ver, "Tlender %s", TLENDER_VERSION);
    art_label(&a, 30, 18, 300, 56, ver, 34, white, ART_ORANGE, false);
    art_label(&a, 1236, 28, 268, 58, TR("Modelagem, animação e render"), 26, dim, 0, true);
    art_label(&a, 48, 388, 228, 64, TR("Motor em tempo real"), 28, white, ART_BLUE, false);
    art_label(&a, 48, 692, 258, 56, TR("Câmera e profundidade de campo"), 28, white, ART_BLUE, false);
    art_label(&a, 1242, 242, 162, 66, TR("Animação e rigging"), 28, white, ART_ORANGE, false);
    art_label(&a, 1262, 398, 248, 56, TR("Fogo, fumaça e explosões"), 28, white, ART_ORANGE, false);
    art_label(&a, 1312, 532, 172, 52, TR("Líquidos e partículas"), 28, white, ART_BLUE, false);
    art_label(&a, 1058, 690, 426, 44, TR("Três motores de render"), 24, dim, 0, false);
    char engines[96];
    snprintf(engines, sizeof engines, "Ray Tracing · Render X · %s", TR("Tempo real"));
    art_label(&a, 1058, 734, 426, 52, engines, 30, white, ART_ORANGE, false);
    art_label(&a, 506, 664, 520, 38, TR("Modelar · Animar · Simular · Renderizar"), 26, dim, 0, true);

    // The strip of the program's areas
    static const struct { int icon; const char* name; } areas[] = {
        { ICON_MESH, N_("Modelagem") },          { ICON_SC_SCULPT, N_("Sculpt") },
        { ICON_TP_TEXTURING, N_("Texturização") }, { ICON_ARMATURE, N_("Rigging") },
        { ICON_EDITOR_DOPESHEET, N_("Animação") }, { ICON_SIM_FIRE, N_("Simulações") },
        { ICON_SHADING_RENDERED, N_("Render") },   { ICON_COMPOSITOR, N_("Composição") },
        { ICON_SEQUENCER, N_("Edição de vídeo") },
    };
    int na = (int)(sizeof areas / sizeof areas[0]);
    float slot = (ART_W - 140) / na;
    for (int i = 0; i < na; i++) {
        float cx = 70 + slot * (i + 0.5f);
        float isz = 40 * k;
        ImVec2_c ic = art_at(&a, cx, 852);
        icon_draw(dl, (IconId)areas[i].icon, ic.x - isz * 0.5f, ic.y - isz * 0.5f, isz, i % 2 ? ART_ORANGE : ART_BLUE);
        art_label(&a, cx - slot * 0.5f, 878, slot, 36, TR(areas[i].name), 22, dim, 0, true);
    }
    ImDrawList_AddLine(dl, art_at(&a, 70, 916), art_at(&a, ART_W - 70, 916), COL32(255, 255, 255, 22), fmaxf(1, k));
    art_progress(&a);
}

void ui_splash_draw(App* app) {
    if (!S.open) return;
    load_image();
    float s = app->ui_scale;
    ImGuiViewport* vp = igGetMainViewport();
    // the art is 3:2; leave room for the part below (measured last frame: the phone's larger text makes it taller) and
    // the notice above, so the whole splash fits on a short landscape screen
    // the notice sits above the centred splash: its room counts twice, above and below
    float below = (S.below_h > 0.0f ? S.below_h + 40.0f * s : 400.0f * s) + (S.notice ? 48.0f * s : 0.0f);
    float aw = fminf(780.0f * s, fminf(vp->Size.x * 0.92f, (vp->Size.y - below) * 1.5f));
    float iw_min = fminf(220.0f * s, vp->Size.x * 0.92f);
    if (aw < iw_min) aw = iw_min;
    // the links and the two columns keep a usable width even when the art gets small (a phone held sideways)
    float win_min = fminf(560.0f * s, vp->Size.x * 0.92f);
    float ih = aw * ART_H / ART_W;
    if (S.tex.texels && S.tex.width > 0) ih = aw * (float)S.tex.height / (float)S.tex.width;
    float pad = 10.0f * s;
    float iw = fmaxf(aw, win_min - 2 * pad); // the content width; the art is centered in it
    float win_w = iw + 2 * pad;
    ImVec2_c center = V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f);
    bool close = false;

    igSetNextWindowPos(V2(center.x, center.y), ImGuiCond_Always, V2(0.5f, 0.5f));
    igSetNextWindowSize(V2(win_w, 0), ImGuiCond_Always);
    // never taller than the screen: what does not fit scrolls (a phone held sideways)
    igSetNextWindowSizeConstraints(V2(0, 0), V2(1e9f, fmaxf(100.0f, vp->Size.y - 8.0f * s)), NULL, NULL);
    if (S.opened_frame) {
        igSetNextWindowFocus();
        S.opened_frame = false;
    }
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(pad, pad));
    igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 6 * s);
    bool hovered = false;
    ImVec2_c splash_pos = V2(center.x - win_w * 0.5f, center.y - ih);
    if (igBegin("##splash", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                      ImGuiWindowFlags_AlwaysAutoResize)) {
        ImVec2_c p = igGetCursorScreenPos();
        p.x += (iw - aw) * 0.5f;
        ImDrawList* dl = igGetWindowDrawList();
        int tw = 0, th = 0;
        VkDescriptorSet set = S.tex.texels ? viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, &S.tex, &tw, &th) : VK_NULL_HANDLE;
        igDummy(V2(iw, ih));
        if (set) {
            ImTextureRef_c ref;
            ref._TexData = NULL;
            ref._TexID = (ImTextureID)(uintptr_t)set;
            ImDrawList_AddImageRounded(dl, ref, p, V2(p.x + aw, p.y + ih), V2(0, 1), V2(1, 0), 0xFFFFFFFF, 4 * s,
                                       ImDrawFlags_RoundCornersTop);
        } else {
            ImDrawList_AddRectFilledMultiColor(dl, p, V2(p.x + aw, p.y + ih), COL32(20, 28, 60, 255), COL32(60, 30, 70, 255),
                                               COL32(200, 100, 40, 255), COL32(30, 40, 80, 255));
        }
        draw_art_texts(dl, p, aw / ART_W, s);
        igDummy(V2(0, 6 * s));

        // update available: a card in the accent color (Update / Release notes / Later); later or skipped, one line
        UpdateStatus us = app_update_status();
        if (ui_update_splash_card(app, iw, &close)) {
            igDummy(V2(0, 2 * s));
        } else if (us == UPD_AVAILABLE || us == UPD_READY) {
            char line[200];
            snprintf(line, sizeof line, us == UPD_READY ? TR("Atualização %s baixada: instala ao fechar") : TR("Nova versão disponível: Tlender %s"),
                     app_update_info()->version);
            if (row("upd", ICON_INFO, line, NULL, true)) {
                ui_update_open_dialog(app);
                close = true;
            }
            igSeparator();
        }

        float col_w = (iw - 16 * s) * 0.5f;
        if (igBeginTable("##splash_cols", 2, ImGuiTableFlags_None, V2(iw, 0), 0)) {
            igTableSetupColumn("a", ImGuiTableColumnFlags_WidthFixed, col_w, 0);
            igTableSetupColumn("b", ImGuiTableColumnFlags_WidthFixed, col_w, 0);
            igTableNextRow(0, 0);
            igTableNextColumn();
            igTextDisabled("%s", TR("Novo arquivo"));
            if (row("new", ICON_FILE_NEW, TR("Geral"), TR("Uma cena nova (o cubo, a câmera e a luz)"), true)) {
                app_request(app, PENDING_NEW);
                close = true;
            }
            if (row("new2d", ICON_BRUSH, TR("Animação 2D"), TR("Grease Pencil: fundo branco, câmera de frente, já desenhando"),
                    true)) {
                app_request(app, PENDING_NEW_2D);
                close = true;
            }
            igSpacing();
            igTextDisabled("%s", TR("Abrir"));
            if (row("open", ICON_FILE_OPEN, TR("Abrir..."), NULL, true)) {
                app_request(app, PENDING_OPEN);
                close = true;
            }
            // with its date and time, so it is clear what comes back
            RecoveryOffer ro;
            char rdesc[200];
            recovery_offer_build(NULL, app->autosave_path, &ro);
            recovery_describe(&ro, RECOVERY_AUTOSAVE, (int64_t)time(NULL), rdesc, sizeof rdesc);
            if (row("recover", ICON_FILE_OPEN, TR("Recuperar a última sessão"), rdesc[0] ? rdesc : TR("Nenhum autossalvamento encontrado"),
                    ro.autosave[0] != 0)) {
                app_request(app, PENDING_RECOVER);
                close = true;
            }
            igSpacing();
            igTextDisabled("%s", TR("Aprender"));
            if (row("learn", ICON_HELP, TR("Primeiros passos"), TR("O tutorial do manual: modelar, material, rig, animação e vídeo"),
                    true)) {
                app_manual_open(app, "start-here");
                close = true;
            }
            for (int i = 0; i < examples_count(); i++) {
                const ExampleProject* e = examples_get(i);
                char path[TL_PATH_MAX];
                bool there = examples_path(e->id, path, sizeof path);
                if (row(e->id, ICON_FILE_NEW, TR(e->title), TR(e->tip), there)) {
                    app_open_path_request(app, path);
                    close = true;
                }
            }
            igTableNextColumn();
            igTextDisabled("%s", TR("Recentes"));
            AppState* st = app_state();
            int shown = 0;
            for (int i = 0; i < st->recent_count && shown < 7; i++, shown++) {
                char id[16];
                snprintf(id, sizeof id, "r%d", i);
                bool exists = tl_file_stat(st->recent[i], NULL, NULL, NULL);
                if (row(id, ICON_FILE_NEW, file_name(st->recent[i]), st->recent[i], exists)) {
                    app_open_path_request(app, st->recent[i]);
                    close = true;
                }
            }
            if (!st->recent_count) igTextDisabled("%s", TR("(nenhum arquivo ainda)"));
            igEndTable();
        }
        igSeparator();
        // the links (Blender's bottom row); two rows of two when four don't fit their labels (a phone)
        const char* links[4] = { TR("Notas da versão"), TR("Manual"), TR("Reportar um bug"), TR("Enviar sugestão") };
        float need = 0.0f;
        for (int i = 0; i < 4; i++) need = fmaxf(need, igCalcTextSize(links[i], NULL, true, -1.0f).x);
        need += icon_size() + 4.0f * s + 2.0f * igGetStyle()->FramePadding.x;
        float sp = igGetStyle()->ItemSpacing.x;
        int per_row = (iw - 3 * sp) / 4.0f >= need ? 4 : 2;
        float bw = (iw - (per_row - 1) * sp) / (float)per_row;
        if (ui_button(links[0], ICON_INFO, bw)) {
            ui_release_notes_open(app, NULL);
            close = true;
        }
        igSameLine(0, -1);
        if (ui_button(links[1], ICON_HELP, bw)) {
            app_manual_open(app, "index");
            close = true;
        }
        if (per_row == 4) igSameLine(0, -1);
        if (ui_button(links[2], ICON_BUG, bw)) {
            ui_bugreport_open(app);
            close = true;
        }
        igSameLine(0, -1);
        if (ui_button(links[3], ICON_ADD, bw)) {
            ui_suggestion_open(app);
            close = true;
        }
        AppState* st = app_state();
        if (igCheckbox(TR("Mostrar ao abrir o Tlender"), &st->show_splash)) app_state_changed();
        hovered = igIsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        splash_pos = igGetWindowPos();
        S.below_h = igGetCursorPosY() + pad - ih; // the content, not the window (clamped to the screen)
    }
    igEnd();
    igPopStyleVar(2);
    // The "updated" bar, its own little window above the splash (it does not cover the image)
    if (S.notice) {
        igSetNextWindowPos(V2(splash_pos.x, splash_pos.y - 8.0f * s), ImGuiCond_Always, V2(0.0f, 1.0f));
        igSetNextWindowSize(V2(win_w, 0), ImGuiCond_Always);
        igPushStyleColor_U32(ImGuiCol_WindowBg, COL32(46, 70, 112, 245));
        igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 6 * s);
        if (igBegin("##splash_notice", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing)) {
            ui_icon(ICON_INFO, COL32(255, 255, 255, 255));
            igSameLine(0, 8 * s);
            igPushTextWrapPos(win_w - 230 * s);
            igTextWrapped("%s", S.notice_text);
            igPopTextWrapPos();
            igSameLine(win_w - 215 * s, -1);
            if (ui_button(TR("Ver as notas"), ICON_NONE, 130 * s)) {
                ui_release_notes_open(app, TLENDER_VERSION);
                close = true;
            }
            igSameLine(0, -1);
            if (ui_icon_button("##notice_close", ICON_CLOSE, false, TR("Fechar o aviso"))) {
                AppState* st = app_state();
                snprintf(st->notes_seen, sizeof st->notes_seen, "%s", TLENDER_VERSION);
                app_state_changed();
                S.notice = false;
            }
        }
        // (the button pressed this frame is the active item: without the flag the bar is not "hovered" and the click closed the
        // splash before the button's release)
        bool notice_hovered = igIsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        igEnd();
        igPopStyleVar(1);
        igPopStyleColor(1);
        if (notice_hovered) S.frames = -1; // a click on the bar is not "outside"
    }
    // A click outside closes it (after the frame it opened in), and Esc
    if (S.frames >= 1 && !hovered && (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)))
        close = true;
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) close = true;
    S.frames = S.frames < 0 ? 1 : S.frames + 1;
    if (close) close_splash();
}

void ui_splash_shutdown(void) {
    image_data_free(&S.tex);
}
