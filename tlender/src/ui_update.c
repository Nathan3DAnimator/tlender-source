// The update dialog (a release found at start or by Help > Check for Updates: Update / Close / Never remind; the
// download's progress; ready to install), the suggestion window (Help > Send a Suggestion) and the preferences of
// these services. The work itself: app_update.c.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

#include "app.h"
#include "app_update.h"
#include "crashlog.h"
#include "i18n.h"
#include "icons.h"
#include "platform.h"
#include "setup_wizard.h"
#include "ui.h"
#include "usage.h"

// The button that installs a downloaded update: the PC restarts into it, Android opens the system's installer
#ifdef TLENDER_MOBILE
#define UPD_RESTART_LABEL N_("Instalar agora")
#else
#define UPD_RESTART_LABEL N_("Reiniciar agora")
#endif

void ui_splash_shutdown(void); // ui_splash.c

static struct {
    bool dialog;
    bool sug_open, sug_focus;
    char name[96], title[256], text[8192];
    char sug_msg[400];
    bool sug_sent;
    bool usage_open;  // the anonymous usage window (by itself the first time, or from Preferences)
    bool usage_asked; // opened by itself in this run already
    int usage_frames; // frames since it opened: centered again while its auto size settles
    float usage_vw, usage_vh; // the window's size when it was centered (it opens while the window still grows)
} G;

void ui_usage_open(App* app) {
    (void)app;
    G.usage_open = true;
    tl_log_action("estatísticas de uso");
}

void ui_update_open_dialog(App* app) {
    (void)app;
    G.dialog = true;
    tl_log_action("atualização");
}

void ui_suggestion_open(App* app) {
    (void)app;
    G.sug_open = G.sug_focus = true;
    G.sug_msg[0] = 0;
    G.sug_sent = false;
    if (!G.name[0]) snprintf(G.name, sizeof G.name, "%s", app_state()->reporter_name);
    tl_log_action("enviar sugestão");
}

static void center_next(float w) {
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    igSetNextWindowSize(V2(w, 0), ImGuiCond_Appearing);
}

static void spinner(float r) {
    ImVec2_c p = igGetCursorScreenPos();
    ImDrawList* dl = igGetWindowDrawList();
    float t = (float)igGetTime() * 6.0f;
    for (int i = 0; i < 8; i++) {
        float a = t + i * 0.785f;
        ImU32 c = theme_with_alpha(g_theme.sel, 0.25f + 0.75f * (float)i / 8.0f);
        ImDrawList_AddCircleFilled(dl, V2(p.x + r + cosf(a) * r * 0.7f, p.y + r + sinf(a) * r * 0.7f), r * 0.18f, c, 8);
    }
    igDummy(V2(2 * r, 2 * r));
}

// The release text without Markdown's heading and bold marks (the dialog shows plain text).
static void notes_plain(const char* in, char* out, size_t cap) {
    size_t n = 0;
    bool line_start = true;
    while (*in && n + 1 < cap) {
        if (line_start) {
            const char* p = in;
            while (*p == '#') p++;
            if (p != in && *p == ' ') in = p + 1;
        }
        line_start = (*in == '\n');
        if (in[0] == '*' && in[1] == '*') { // bold marks
            in += 2;
            continue;
        }
        if (*in != '\r') out[n++] = *in;
        in++;
    }
    out[n] = 0;
}

// --- A new version, hard to miss: a card on the splash and a badge in the status bar ---------------------------------

static struct {
    char later[32];     // "Later" this session for that version: the card steps back (the badge stays)
    double badge_since; // when the badge first showed (it breathes a few seconds, then stays still)
} N;

// A version on offer the user has not skipped (or one downloaded, waiting for the restart)
static bool offer_live(void) {
    UpdateStatus st = app_update_status();
    if (st == UPD_READY) return true;
    return st == UPD_AVAILABLE && strcmp(app_state()->update_skip, app_update_info()->version) != 0;
}

// "Skip this version": no card, badge nor dialog until a newer one (Help > Update stays)
static void skip_version(App* app) {
    AppState* st = app_state();
    snprintf(st->update_skip, sizeof st->update_skip, "%s", app_update_info()->version);
    app_state_changed();
    app_set_status(app, TR("O Tlender %s não será mais oferecido (Ajuda > Procurar atualizações)."), app_update_info()->version);
}

// The first lines of the release text (no headings, list marks or emphasis), cut at a word near max_chars
// The offer is a beta, or goes back from the beta in use to the release ("Use Tlender Beta Version" unticked).
static void channel_note(const UpdateInfo* u) {
    if (update_is_return(u, TLENDER_VERSION))
        igTextDisabled("%s", TR("Volta para a versão de Release (a versão Beta está desmarcada nas Preferências)."));
    else if (update_is_beta(u))
        igTextDisabled("%s", TR("Versão Beta: recursos novos, ainda em teste."));
}

static void notes_summary(const char* in, char* out, size_t cap, size_t max_chars) {
    size_t n = 0;
    out[0] = 0;
    while (in && *in && n + 8 < cap && n < max_chars) {
        const char* e = strchr(in, '\n');
        size_t len = e ? (size_t)(e - in) : strlen(in);
        const char* s = in;
        in = e ? e + 1 : in + len;
        while (len && (*s == ' ' || *s == '\t')) s++, len--;
        while (len && (s[len - 1] == '\r' || s[len - 1] == ' ')) len--;
        if (!len || *s == '#' || *s == '!' || *s == '|' || *s == '@') continue; // headings, images, tables
        if (len > 1 && (*s == '-' || *s == '*' || *s == '>') && s[1] == ' ') s += 2, len -= 2;
        if (n) n += (size_t)snprintf(out + n, cap - n, "  ·  ");
        for (size_t i = 0; i < len && n + 4 < cap; i++) {
            if (s[i] == '*' || s[i] == '`' || s[i] == '_') continue;
            out[n++] = s[i];
        }
        out[n] = 0;
    }
    if (n >= max_chars) { // at the last space before the limit
        size_t cut = max_chars;
        while (cut > max_chars / 2 && out[cut] != ' ') cut--;
        snprintf(out + cut, cap - cut, "...");
    }
}

static ImU32 mix_u32(ImU32 a, ImU32 b, float t) {
    ImU32 r = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        float x = (float)((a >> sh) & 255), y = (float)((b >> sh) & 255);
        r |= (ImU32)(x + (y - x) * t + 0.5f) << sh;
    }
    return r;
}

// The main action, in the theme's accent color
static bool accent_button(const char* label, IconId icon, float w) {
    float s = ui_s(), h = igGetFrameHeight(), isz = icon_size();
    ImVec2_c ts = igCalcTextSize(label, NULL, true, -1.0f);
    float content = ts.x + (icon ? isz + 4.0f * s : 0.0f);
    if (w <= 0.0f) w = content + igGetStyle()->FramePadding.x * 2.0f;
    ImVec2_c p = igGetCursorScreenPos();
    bool pressed = igInvisibleButton(label, V2(w, h), 0);
    bool hovered = igIsItemHovered(0), held = igIsItemActive();
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 bg = held ? mix_u32(g_theme.sel, COL32(0, 0, 0, 255), 0.18f)
                    : hovered ? mix_u32(g_theme.sel, COL32(255, 255, 255, 255), 0.16f) : g_theme.sel;
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), bg | 0xFF000000u, igGetStyle()->FrameRounding, 0);
    float x = p.x + (w - content) * 0.5f;
    if (icon) {
        icon_draw(dl, icon, x, p.y + (h - isz) * 0.5f, isz, g_theme.text_on_sel);
        x += isz + 4.0f * s;
    }
    const char* end = strstr(label, "##");
    ImDrawList_AddText_Vec2(dl, V2(x, p.y + (h - ts.y) * 0.5f), g_theme.text_on_sel, label, end);
    if (pressed) tl_log_action("botão: %.*s", (int)(end ? end - label : (ptrdiff_t)strlen(label)), label);
    return pressed;
}

bool ui_update_splash_card(App* app, float w, bool* close) {
    if (!offer_live()) return false;
    const UpdateInfo* u = app_update_info();
    UpdateStatus us = app_update_status();
    if (us == UPD_AVAILABLE && !strcmp(N.later, u->version)) return false; // "Later": the splash's plain line
    app_update_dialog_done(); // the card asks; no dialog after the splash
    float s = app->ui_scale;
    float breathe = 0.5f + 0.5f * sinf((float)igGetTime() * 2.4f);
    igPushStyleColor_U32(ImGuiCol_ChildBg, theme_with_alpha(g_theme.sel | 0xFF000000u, g_theme.light ? 0.12f : 0.17f));
    igPushStyleColor_U32(ImGuiCol_Border, theme_with_alpha(g_theme.sel | 0xFF000000u, 0.55f + 0.35f * breathe));
    igPushStyleVar_Float(ImGuiStyleVar_ChildRounding, 5 * s);
    igPushStyleVar_Float(ImGuiStyleVar_ChildBorderSize, fmaxf(1.0f, 1.5f * s));
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(16 * s, 10 * s));
    if (igBeginChild_Str("##update_card", V2(w, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                         ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar)) {
        ImDrawList* dl = igGetWindowDrawList();
        ImVec2_c wp = igGetWindowPos(), ws = igGetWindowSize();
        ImDrawList_AddRectFilled(dl, V2(wp.x + 1 * s, wp.y + 1 * s), V2(wp.x + 6 * s, wp.y + ws.y - 1 * s), g_theme.sel | 0xFF000000u,
                                 4 * s, ImDrawFlags_RoundCornersLeft); // the accent bar
        // the kind, the version and the one in use
        ui_icon(ICON_IMPORT, g_theme.sel | 0xFF000000u);
        igSameLine(0, 6 * s);
        // the accent, lifted toward the text color so it reads on the tinted card
        igPushStyleColor_U32(ImGuiCol_Text, mix_u32(g_theme.sel | 0xFF000000u, g_theme.text | 0xFF000000u, 0.45f));
        igTextUnformatted(us == UPD_READY ? TR("Atualização pronta para instalar") : TR("Nova versão disponível"), NULL);
        igPopStyleColor(1);
        igPushFont(NULL, 15.0f * 1.45f);
        igText("Tlender %s", u->version);
        igPopFont();
        igSameLine(0, 12 * s);
        igAlignTextToFramePadding();
        igTextDisabled(TR("Você está usando a versão %s."), TLENDER_VERSION);
        channel_note(u);
        // what is new, in a few lines
        char sum[420];
        notes_summary(u->notes, sum, sizeof sum, 260);
        if (us == UPD_READY) snprintf(sum, sizeof sum, "%s", TR("Ele é instalado quando o Tlender fechar, e abre de novo na versão nova. Salve o seu trabalho antes."));
        if (sum[0]) {
            igPushTextWrapPos(0.0f);
            igTextUnformatted(sum, NULL);
            igPopTextWrapPos();
        }
        igSpacing();
        float bw = 140 * s;
        if (us == UPD_READY) {
            if (accent_button(TR(UPD_RESTART_LABEL), ICON_REFRESH, bw)) {
                app_update_restart(app);
                *close = true;
            }
        } else if (accent_button(TR("Atualizar"), ICON_IMPORT, bw)) {
            tl_log_action("atualizar para %s", u->version);
            app_update_download(app);
            if (app_update_can_install()) ui_update_open_dialog(app); // its progress
            *close = true;
        }
        igSameLine(0, -1);
        if (us != UPD_READY && ui_button(TR("Ver as notas"), ICON_INFO, bw)) {
            ui_update_open_dialog(app);
            *close = true;
        }
        if (us != UPD_READY) igSameLine(0, -1);
        if (ui_button(TR("Depois"), ICON_NONE, bw * 0.8f)) snprintf(N.later, sizeof N.later, "%s", u->version);
    }
    igEndChild();
    igPopStyleVar(3);
    igPopStyleColor(2);
    return true;
}

float ui_update_status_badge(App* app, float right_x) {
    if (!offer_live()) {
        N.badge_since = 0;
        return right_x;
    }
    const UpdateInfo* u = app_update_info();
    bool ready = app_update_status() == UPD_READY;
    float s = app->ui_scale, h = igGetFrameHeight() - 2 * s, isz = icon_size(), pad = 8 * s;
    char label[96];
    snprintf(label, sizeof label, ready ? TR("Reinicie para atualizar (%s)") : TR("Tlender %s disponível"), u->version);
    ImVec2_c ts = igCalcTextSize(label, NULL, false, -1.0f);
    float close_w = ready ? 0 : h, pill_w = pad * 2 + isz + 5 * s + ts.x + close_w;
    float x = right_x - pill_w - 8 * s;
    if (N.badge_since <= 0) N.badge_since = igGetTime();
    float age = (float)(igGetTime() - N.badge_since);
    float glow = age < 8.0f ? (0.5f + 0.5f * sinf(age * 3.0f)) * (1 - age / 8.0f) : 0.0f; // breathes, then still
    igSameLine(x, -1.0f);
    ImVec2_c p = igGetCursorScreenPos();
    p.y += 1 * s;
    igSetCursorScreenPos(p);
    bool clicked = igInvisibleButton("##update_badge", V2(pill_w - close_w, h), 0);
    bool hov = igIsItemHovered(0);
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 bg = hov ? mix_u32(g_theme.sel, COL32(255, 255, 255, 255), 0.16f) : g_theme.sel;
    if (glow > 0.01f)
        ImDrawList_AddRectFilled(dl, V2(p.x - 3 * s, p.y - 2 * s), V2(p.x + pill_w + 3 * s, p.y + h + 2 * s),
                                 theme_with_alpha(g_theme.sel | 0xFF000000u, 0.45f * glow), h, 0);
    ImDrawList_AddRectFilled(dl, p, V2(p.x + pill_w, p.y + h), bg | 0xFF000000u, h * 0.5f, 0);
    icon_draw(dl, ready ? ICON_REFRESH : ICON_IMPORT, p.x + pad, p.y + (h - isz) * 0.5f, isz, g_theme.text_on_sel);
    ImDrawList_AddText_Vec2(dl, V2(p.x + pad + isz + 5 * s, p.y + (h - ts.y) * 0.5f), g_theme.text_on_sel, label, NULL);
    if (hov) igSetTooltip("%s", ready ? TR("O Tlender instala a versão nova quando fechar")
                                      : TR("Clique para ver o que mudou e atualizar"));
    if (clicked) ui_update_open_dialog(app);
    if (!ready) { // the x: not this version
        igSameLine(0, 0);
        ImVec2_c c = igGetCursorScreenPos();
        bool x_clicked = igInvisibleButton("##update_badge_skip", V2(close_w, h), 0);
        bool x_hov = igIsItemHovered(0);
        float r = h * 0.18f, cx = c.x + close_w * 0.5f - 2 * s, cy = c.y + h * 0.5f;
        ImU32 xc = theme_with_alpha(g_theme.text_on_sel, x_hov ? 1.0f : 0.7f);
        ImDrawList_AddLine(dl, V2(cx - r, cy - r), V2(cx + r, cy + r), xc, 1.5f * s);
        ImDrawList_AddLine(dl, V2(cx - r, cy + r), V2(cx + r, cy - r), xc, 1.5f * s);
        if (x_hov) igSetTooltip("%s", TR("Não avisar sobre esta versão"));
        if (x_clicked) skip_version(app);
    }
    return x;
}

static void draw_dialog(App* app) {
    // while the splash is open it shows the new version on a line of its own, and the release notes the user opened are read
    // first: the dialog waits for both to close
    if (app_update_dialog_wanted() && !ui_splash_is_open() && !ui_release_notes_is_open()) {
        G.dialog = true;
        app_update_dialog_done();
    }
    if (!G.dialog) return;
    float s = app->ui_scale;
    center_next(560.0f * s);
    bool open = true;
    if (!igBegin(TR_ID("Atualização do Tlender"), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                                           ImGuiWindowFlags_AlwaysAutoResize)) {
        igEnd();
        if (!open) G.dialog = false;
        return;
    }
    const UpdateInfo* u = app_update_info();
    AppState* st = app_state();
    float bw = 150.0f * s;
    switch (app_update_status()) {
    case UPD_IDLE:
    case UPD_CHECKING:
        spinner(10 * s);
        igSameLine(0, 10 * s);
        igTextUnformatted(TR("Procurando atualizações no GitHub..."), NULL);
        break;
    case UPD_NONE:
        igText(TR("Você está na versão mais nova (Tlender %s)."), TLENDER_VERSION);
        if (ui_button(TR("Fechar"), ICON_NONE, bw)) open = false;
        break;
    case UPD_ERROR:
        igTextWrapped(TR("Não foi possível procurar atualizações: %s"), app_update_message());
        if (ui_button(TR("Tentar de novo"), ICON_NONE, bw)) app_update_check(app, true);
        igSameLine(0, -1);
        if (ui_button(TR("Fechar"), ICON_NONE, bw)) open = false;
        break;
    case UPD_AVAILABLE: {
        ui_icon(ICON_IMPORT, g_theme.sel | 0xFF000000u);
        igSameLine(0, 6 * s);
        igPushFont(NULL, 15.0f * 1.3f);
        igTextColored(igColorConvertU32ToFloat4(g_theme.sel | 0xFF000000u), TR("Tlender %s disponível"), u->version);
        igPopFont();
        igTextDisabled(TR("Você está usando a versão %s."), TLENDER_VERSION);
        channel_note(u);
        if (u->notes && u->notes[0]) {
            igSpacing();
            if (igBeginChild_Str("##relnotes", V2(540 * s, 180 * s), ImGuiChildFlags_Borders, 0)) {
                static char plain[8192];
                notes_plain(u->notes, plain, sizeof plain);
                igPushTextWrapPos(0.0f);
                igTextUnformatted(plain, NULL);
                igPopTextWrapPos();
            }
            igEndChild();
        }
        if (!app_update_can_install())
            igTextWrapped("%s", TR("Esta build não confere pacotes sozinha: Atualizar abre a página da release para baixar."));
        igSpacing();
        bw = 128.0f * s;
        if (accent_button(TR("Atualizar"), ICON_IMPORT, bw)) {
            tl_log_action("atualizar para %s", u->version);
            app_update_download(app);
            if (!app_update_can_install()) open = false;
        }
        igSameLine(0, -1);
        if (ui_button(TR("Depois"), ICON_NONE, bw)) { // this session: the status bar's badge stays
            snprintf(N.later, sizeof N.later, "%s", u->version);
            open = false;
        }
        igSameLine(0, -1);
        if (ui_button(TR("Pular esta versão"), ICON_NONE, bw)) { // asked again only for a newer one (Help > Update stays)
            skip_version(app);
            open = false;
        }
        igSameLine(0, -1);
        if (ui_button(TR("Nunca avisar"), ICON_NONE, bw)) {
            st->update_check = false;
            app_state_changed();
            app_set_status(app, "%s", TR("O Tlender não vai mais procurar atualizações ao abrir (Ajuda > Procurar atualizações)."));
            open = false;
        }
        break;
    }
    case UPD_DOWNLOADING: {
        igText(TR("Baixando o Tlender %s..."), u->version);
        float p = app_update_progress();
        char over[64];
        double mb = app_update_download_mb(); // the real size: only the changed files when the release lists them
        if (p >= 0.0f && mb > 0.0) snprintf(over, sizeof over, TR("%.0f%% de %.1f MB"), p * 100.0f, mb);
        else snprintf(over, sizeof over, "%s", TR("Conferindo o que mudou..."));
        igProgressBar(p >= 0.0f ? p : -1.0f * (float)igGetTime(), V2(540 * s, 0), over);
        if (ui_button(TR("Cancelar"), ICON_NONE, bw)) app_update_cancel();
        break;
    }
    case UPD_READY:
        igText(TR("O Tlender %s foi baixado e conferido."), u->version);
        igTextWrapped("%s", TR("Ele é instalado quando o Tlender fechar, e abre de novo na versão nova. Salve o seu trabalho antes."));
        if (ui_button(TR(UPD_RESTART_LABEL), ICON_NONE, bw)) {
            open = false;
            app_update_restart(app);
        }
        igSameLine(0, -1);
        if (ui_button(TR("Depois"), ICON_NONE, bw)) open = false;
        break;
    case UPD_FAILED:
        igTextWrapped(TR("A atualização não foi baixada: %s"), app_update_message());
        if (ui_button(TR("Tentar de novo"), ICON_NONE, bw)) app_update_download(app);
        igSameLine(0, -1);
        if (ui_button(TR("Abrir a página"), ICON_NONE, bw)) app_update_open_page();
        igSameLine(0, -1);
        if (ui_button(TR("Fechar"), ICON_NONE, bw)) open = false;
        break;
    }
    igEnd();
    if (!open) G.dialog = false;
}

static void draw_suggestion(App* app) {
    if (!G.sug_open) return;
    float s = app->ui_scale;
    center_next(560.0f * s);
    if (G.sug_focus) {
        igSetNextWindowFocus();
        G.sug_focus = false;
    }
    bool open = true;
    if (igBegin(TR_ID("Enviar sugestão"), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        if (G.sug_sent) {
            igTextWrapped("%s", G.sug_msg);
            if (ui_button(TR("Fechar"), ICON_NONE, 120 * s)) open = false;
        } else {
            igTextWrapped("%s", TR("Uma ideia, um recurso que falta, algo que podia ser mais fácil? A sugestão vai para os "
                                   "desenvolvedores com o nome que você escrever."));
            igSpacing();
            igTextUnformatted(TR("Seu nome"), NULL);
            igSetNextItemWidth(-1);
            igInputTextWithHint("##sname", TR("como quer ser chamado"), G.name, sizeof G.name, 0, NULL, NULL);
            igTextUnformatted(TR("Título"), NULL);
            igSetNextItemWidth(-1);
            igInputText("##stitle", G.title, sizeof G.title, 0, NULL, NULL);
            igTextUnformatted(TR("Sugestão"), NULL);
            igInputTextMultiline("##stext", G.text, sizeof G.text, V2(-1, 200 * s), 0, NULL, NULL);
            if (!app_upload_enabled())
                igTextColored(V4(0.95f, 0.65f, 0.35f, 1.0f), "%s", TR("O envio de sugestões ainda não foi configurado nesta build."));
            igTextDisabled("%s", TR("Vai só o que está aqui e a versão do Tlender; nada do seu computador."));
            igTextDisabled("%s", TR("Junto com o envio vão o estado e o país de onde você está (aproximados, sem o IP nem a cidade)."));
            if (G.sug_msg[0]) igTextColored(V4(1, 0.45f, 0.35f, 1), "%s", G.sug_msg);
            igSpacing();
            bool ready = G.name[0] && G.text[0];
            if (!ready) igBeginDisabled(true);
            if (ui_button(TR("Enviar"), ICON_NONE, 140 * s)) {
                AppState* st = app_state();
                snprintf(st->reporter_name, sizeof st->reporter_name, "%s", G.name);
                app_state_changed();
                UploadItem it = { UPLOAD_SUGGESTION, G.title[0] ? G.title : TR("Sugestão"), G.text, G.name, NULL, 0 };
                if (ui_upload_ask(app, &it, G.sug_msg, sizeof G.sug_msg)) { // the confirmation window takes over
                    G.title[0] = G.text[0] = 0;
                    open = false;
                }
            }
            if (!ready) {
                igEndDisabled();
                if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) igSetTooltip("%s", TR("Escreva seu nome e a sugestão"));
            }
            igSameLine(0, -1);
            if (ui_button(TR("Cancelar"), ICON_NONE, 120 * s)) open = false;
        }
    }
    igEnd();
    if (!open) G.sug_open = false;
}

// --- The confirmation before anything is sent: exactly the text and the files that go ----------------------------------

static struct {
    bool open, focus, done;
    char draft[1200];
    UploadPreview p;
    char msg[400];
} C;

bool ui_upload_ask(App* app, const UploadItem* item, char* msg, size_t cap) {
    if (C.open && !C.done) { // one at a time: the earlier draft is dropped
        app_upload_discard(C.draft);
        upload_preview_free(&C.p);
    }
    memset(&C, 0, sizeof C);
    if (!app_upload_prepare(app, item, C.draft, sizeof C.draft, msg, cap)) return false;
    if (!upload_preview_load(C.draft, &C.p)) {
        app_upload_discard(C.draft);
        snprintf(msg, cap, TR("Não foi possível preparar o envio: %s"), C.draft);
        return false;
    }
    C.open = C.focus = true;
    return true;
}

static void draw_confirm(App* app) {
    if (!C.open) return;
    float s = app->ui_scale;
    center_next(640.0f * s);
    if (C.focus) {
        igSetNextWindowFocus();
        C.focus = false;
    }
    bool open = true;
    if (igBegin(TR_ID("Enviar aos desenvolvedores"), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        if (C.done) {
            igTextWrapped("%s", C.msg);
            if (ui_button(TR("Fechar"), ICON_NONE, 120 * s)) open = false;
        } else {
            igTextWrapped("%s", TR("Isto é exatamente o que vai para o repositório de relatórios do projeto. O seu nome de "
                                   "usuário, a pasta pessoal, o nome do computador e e-mails já foram tirados do texto."));
            igSpacing();
            igText("%s: %s", TR("Título"), C.p.title);
            if (C.p.name[0]) igText("%s: %s", TR("Seu nome"), C.p.name);
            igTextDisabled(TR("Versão: Tlender %s"), TLENDER_VERSION);
            igInputTextMultiline("##preview", C.p.body ? C.p.body : (char*)"", C.p.body ? strlen(C.p.body) + 1 : 1,
                                 V2(-1, 220 * s), ImGuiInputTextFlags_ReadOnly, NULL, NULL);
            if (C.p.file_count) {
                igTextUnformatted(TR("Arquivos"), NULL);
                for (int i = 0; i < C.p.file_count; i++)
                    igBulletText("%s (%.1f KB)", C.p.files[i], (double)C.p.sizes[i] / 1024.0);
            }
            if (C.p.skipped[0]) {
                igTextColored(V4(0.95f, 0.65f, 0.35f, 1.0f), "%s", TR("Ficam de fora (limites do servidor):"));
                igTextWrapped("%s", C.p.skipped);
            }
            // the relay records where the report came from (state and country, ~100 km; notas-dev/visualizador-de-reports.md)
            igTextWrapped("%s", TR("Junto com o envio vão o estado e o país de onde você está (aproximados, sem o IP nem a cidade)."));
            igSpacing();
            if (ui_button(TR("Enviar"), ICON_NONE, 140 * s)) {
                app_upload_confirm(app, C.draft, C.msg, sizeof C.msg);
                C.done = true;
            }
            igSameLine(0, -1);
            if (ui_button(TR("Cancelar"), ICON_NONE, 120 * s)) open = false;
        }
    }
    igEnd();
    if (!open) {
        if (!C.done) app_upload_discard(C.draft);
        upload_preview_free(&C.p);
        C.open = false;
    }
}

// Anonymous usage statistics (usage.h): what is sent and why, Allow / Not now (the same weight: saying no is as easy as
// saying yes; the title bar's X is "Not now" too). By itself only the first time, after the opening screens.
static void draw_usage(App* app) {
    if (!G.usage_open && !G.usage_asked && app_usage_window_due() && !ui_splash_is_open() && !ui_release_notes_is_open() &&
        ui_setup_state()->stage == SETUP_CLOSED && !G.dialog) {
        G.usage_open = G.usage_asked = true;
        tl_log_action("estatísticas de uso: janela da primeira abertura");
    }
    if (!G.usage_open) {
        G.usage_frames = 0;
        return;
    }
    float s = app->ui_scale;
    center_next(420.0f * s);
    ImGuiViewport* vp = igGetMainViewport();
    // the auto-resized height is known only after a frame (the pivot needs it), and on the first start the program's
    // window is still being sized: centered again until both settle
    if (G.usage_frames++ < 4 || vp->Size.x != G.usage_vw || vp->Size.y != G.usage_vh) {
        if (vp->Size.x != G.usage_vw || vp->Size.y != G.usage_vh) G.usage_frames = 0;
        G.usage_vw = vp->Size.x;
        G.usage_vh = vp->Size.y;
        igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Always, V2(0.5f, 0.5f));
    }
    bool open = true;
    int answer = -1;
    if (igBegin(TR_ID("Coleta de dados sobre o programa"), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                                            ImGuiWindowFlags_AlwaysAutoResize)) {
        igPushTextWrapPos(400.0f * s);
        igTextUnformatted(TR("Para melhorar o Tlender, coletamos dados anônimos sobre o uso do programa. Nenhum IP ou dado "
                             "pessoal é guardado e a sua privacidade é respeitada."), NULL);
        igSpacing();
        igTextDisabled("%s", TR("Você pode mudar isso quando quiser em Preferências > Interface."));
        igPopTextWrapPos();
        igSpacing();
        AppState* st = app_state();
        if (st->usage_consent != USAGE_UNASKED)
            igTextDisabled("%s", st->usage_consent == USAGE_ALLOWED ? TR("Agora: permitido") : TR("Agora: não permitido"));
        float bw = 130.0f * s;
        if (ui_button(TR("Permitir"), ICON_NONE, bw)) answer = USAGE_ALLOWED;
        igSameLine(0, -1);
        if (ui_button(TR("Agora não"), ICON_NONE, bw)) answer = USAGE_DECLINED;
    }
    igEnd();
    if (!open && answer < 0 && app_state()->usage_consent == USAGE_UNASKED) answer = USAGE_DECLINED; // the X
    if (answer >= 0) {
        app_usage_set_consent(answer);
        if (answer == USAGE_ALLOWED) app_set_status(app, "%s", TR("Obrigado! A coleta de dados sobre o programa está ligada."));
        open = false;
    }
    if (!open) G.usage_open = false;
}

void ui_update_draw(App* app) {
    ui_splash_draw(app);
    ui_release_notes_draw(app);
    draw_dialog(app);
    draw_suggestion(app);
    draw_confirm(app);
    draw_usage(app);
    const char* last = app_upload_last();
    static char shown[400];
    if (last[0] && strcmp(last, shown) != 0) { // what the background work said, once, in the status bar
        snprintf(shown, sizeof shown, "%s", last);
        app_set_status(app, "%s", last);
    }
}

void ui_update_shutdown(App* app) {
    ui_release_notes_shutdown(app);
    ui_splash_shutdown();
}

// Preferences > Interface: the splash, the update check and the reports.
void ui_update_prefs(App* app) {
    (void)app;
    AppState* st = app_state();
    bool changed = false;
    changed |= igCheckbox(TR("Mostrar a tela de abertura"), &st->show_splash);
    changed |= igCheckbox(TR("Animação de abertura"), &st->show_intro);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("O símbolo do Tlender se formando enquanto o programa carrega"));
    changed |= igCheckbox(TR("Procurar atualizações ao abrir"), &st->update_check);
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("Procura no GitHub a versão mais nova do seu canal (Release ou Beta)"));
    if (igCheckbox(TR("Usar a versão Beta do Tlender"), &st->update_beta)) {
        // the other channel at once: the newest beta when ahead, or back to the release when unticked on a beta
        app_state_changed();
        app_update_check(app, true);
    }
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("Recebe também as versões Beta, quando forem mais novas que a sua. Desmarcado: só as versões de "
                              "Release (se você estiver numa Beta, volta para a Release)."));
    changed |= igCheckbox(TR("Enviar os relatórios de crash sem perguntar"), &st->crash_upload_auto);
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("O texto do relatório, sem o seu nome de usuário, a pasta pessoal, o nome do computador e e-mails"));
    if (changed) app_state_changed();
    bool usage = st->usage_consent == USAGE_ALLOWED;
    if (igCheckbox(TR("Permitir a coleta de dados sobre o programa"), &usage))
        app_usage_set_consent(usage ? USAGE_ALLOWED : USAGE_DECLINED);
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("Um aviso curto ao abrir e a cada 5 minutos, com a versão, o sistema e um código aleatório deste "
                              "aparelho. Só o país e o estado são guardados; nunca o IP ou dados pessoais."));
    igSameLine(0, -1);
    if (igSmallButton(TR("O que é enviado?"))) ui_usage_open(app);
    int n = app_upload_pending();
    if (n) igTextDisabled(TR("%d relatório(s) esperando para ser enviados"), n);
}
