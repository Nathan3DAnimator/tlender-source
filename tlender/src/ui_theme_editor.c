// Preferences > Theme and Preferences > Customize: the theme editor (every color with an eyedropper, the presets and
// the user's themes, Blender's theme XML) and the interface editor (interface presets of other programs applied with a
// confirmation that goes back by itself, editing the interface in place: hidden menu items, shelf buttons and panels,
// the order of the shelves, the tabs, user presets). Everything stays a normal action: hiding only stops drawing an
// item, the keymap and the registered menus keep working (F3 still finds a hidden item).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <GLFW/glfw3.h>

#include "editor_menu.h"
#include "interface_preset.h"
#include "io_common.h"
#include "platform.h"
#include "ui.h"

static void changed(App* app) { app_prefs_changed(app); }
static void restyle(App* app) {
    app->scale_changed = true; // ui_setup_style before the next frame
    changed(app);
}

// --- The user's themes (%APPDATA%\Tlender\themes\*.xml) ---------------------------------------------------------

static bool themes_dir(char* out, size_t cap) {
    char dir[1024];
    if (!tl_config_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/themes", dir);
    return io_make_dir(out);
}

#define USER_THEMES 64
static char s_user_themes[USER_THEMES][64];
static int s_user_theme_count;

static void add_theme_name(void* user, const char* name) {
    (void)user;
    size_t n = strlen(name);
    if (n < 5 || n - 4 >= 64 || _stricmp(name + n - 4, ".xml") != 0 || s_user_theme_count >= USER_THEMES) return;
    snprintf(s_user_themes[s_user_theme_count++], 64, "%.*s", (int)(n - 4), name);
}

static void scan_user_themes(void) {
    char dir[1100];
    s_user_theme_count = 0;
    if (themes_dir(dir, sizeof dir)) tl_list_dir(dir, add_theme_name, NULL);
}

// A theme read from a file becomes the preferences' theme: Blender Dark + every color of the file as an edit.
static bool use_theme_file(App* app, const char* path, const char* name) {
    Theme t;
    if (!theme_import_xml(path, THEME_BLENDER_DARK, &t)) {
        app_set_status(app, TR("Não deu para ler o tema %s"), path);
        return false;
    }
    Prefs* p = &app->prefs;
    p->theme = THEME_BLENDER_DARK;
    theme_overrides_from(&p->theme_over, THEME_BLENDER_DARK, &t);
    snprintf(p->theme_name, sizeof p->theme_name, "%s", name);
    restyle(app);
    return true;
}

static void current_theme(const App* app, Theme* t) { theme_build(&app->prefs, t); }

static void save_theme_as(App* app, const char* name) {
    char dir[1100], path[1300];
    if (!name[0] || strpbrk(name, "\\/:*?\"<>|") || !themes_dir(dir, sizeof dir)) {
        app_set_status(app, "%s", TR("Nome de tema inválido"));
        return;
    }
    snprintf(path, sizeof path, "%s/%s.xml", dir, name);
    Theme t;
    current_theme(app, &t);
    if (theme_export_xml(&t, path)) {
        snprintf(app->prefs.theme_name, sizeof app->prefs.theme_name, "%s", name);
        changed(app);
        app_set_status(app, TR("Tema salvo em %s"), path);
    } else app_set_status(app, TR("Erro ao salvar o tema em %s"), path);
}

// --- The eyedropper ------------------------------------------------------------------------------------------------

static int s_eye_field = -1; // the color picked by the next click (-1: none)

static bool screen_color_under_mouse(App* app, uint32_t* rgba) {
    int wx = 0, wy = 0;
    glfwGetWindowPos(app->window, &wx, &wy);
    ImVec2_c m = igGetIO_Nil()->MousePos;
    unsigned rgb = 0;
    if (!tl_screen_pixel(wx + (int)m.x, wy + (int)m.y, &rgb)) return false;
    *rgba = THEME_RGBA(rgb & 255, (rgb >> 8) & 255, (rgb >> 16) & 255, 255);
    return true;
}

static void set_color(App* app, int field, uint32_t rgba) {
    Prefs* p = &app->prefs;
    if (field < 0 || field >= THEME_MAX_FIELDS) return;
    p->theme_over.color[field] = rgba;
    p->theme_over.set[field] = 1;
    restyle(app);
}

// While picking: a window over everything takes the click (nothing below runs), the color under the mouse is shown.
static void eyedropper_overlay(App* app) {
    if (s_eye_field < 0) return;
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(vp->Pos, ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(vp->Size, ImGuiCond_Always);
    igSetNextWindowFocus();
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav;
    if (igBegin("##eyedropper", NULL, fl)) {
        igSetCursorScreenPos(vp->Pos);
        igInvisibleButton("##eye_catch", vp->Size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        igSetMouseCursor(ImGuiMouseCursor_Hand);
        uint32_t c = 0;
        bool ok = screen_color_under_mouse(app, &c);
        igBeginTooltip();
        if (ok) {
            ImVec2_c p = igGetCursorScreenPos();
            float s = ui_s() * 28.0f;
            ImDrawList_AddRectFilled(igGetWindowDrawList(), p, V2(p.x + s, p.y + s), c, 3.0f, 0);
            igDummy(V2(s, s));
            igSameLine(0, 6);
            char h[16];
            theme_format_hex(c, h, sizeof h);
            h[7] = '\0';
            igText("%s\n%s", h, TR("Clique: pegar esta cor   Esc / botão direito: cancelar"));
        } else igTextUnformatted(TR("Esc / botão direito: cancelar"), NULL);
        igEndTooltip();
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) && ok) {
            uint32_t old = theme_get(&g_theme, s_eye_field);
            set_color(app, s_eye_field, (c & 0x00FFFFFFu) | (old & 0xFF000000u)); // keeps the color's alpha
            s_eye_field = -1;
        } else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
            s_eye_field = -1;
        }
    }
    igEnd();
}

// --- Preferences > Theme --------------------------------------------------------------------------------------------

static char s_theme_filter[64];
static char s_theme_save_name[64];

static bool filter_match(const char* text) {
    if (!s_theme_filter[0]) return true;
    return ui_search_match(text, s_theme_filter);
}

void ui_prefs_theme_section(App* app) {
    Prefs* p = &app->prefs;
    float s = ui_s();
    if (ui_panel_begin("uic_theme_preset", TR("Tema"), true, NULL)) {
        bool own = p->theme_metrics;
        if (ui_prop_check(TR("Medidas do tema (cantos, espaçamento, fonte)"), &own)) {
            p->theme_metrics = own;
            restyle(app);
        }
        ui_tooltip(TR("Os temas de outros programas trazem as próprias medidas (o Maya: cantos retos e fonte menor). "
                      "Desligado, valem as do Tlender."), -1);
        // The combo: the built-in themes, then the user's (.xml in the themes folder)
        char preview[96];
        if (p->theme_name[0]) snprintf(preview, sizeof preview, "%s", p->theme_name);
        else snprintf(preview, sizeof preview, "%s%s", TR(theme_preset_name(p->theme)), theme_overrides_count(&p->theme_over) ? " *" : "");
        ui_prop_label(TR("Predefinição"));
        igSetNextItemWidth(-1);
        if (igBeginCombo("##theme_preset", preview, 0)) {
            if (igIsWindowAppearing()) scan_user_themes();
            igSeparatorText(TR("Temas"));
            for (int i = 0; i < THEME_COUNT; i++) {
                if (i == THEME_MAYA) igSeparatorText(TR("Outros programas"));
                char label[96];
                snprintf(label, sizeof label, "%s##th%d", TR(theme_preset_name(i)), i);
                if (igSelectable_Bool(label, p->theme == i && !p->theme_name[0], 0, V2(0, 0))) {
                    p->theme = i;
                    theme_overrides_clear(&p->theme_over);
                    p->theme_name[0] = '\0';
                    restyle(app);
                }
            }
            if (s_user_theme_count) igSeparatorText(TR("Seus temas"));
            for (int i = 0; i < s_user_theme_count; i++) {
                char label[96], dir[1100], path[1300];
                snprintf(label, sizeof label, "%s##uth%d", s_user_themes[i], i);
                if (igSelectable_Bool(label, strcmp(p->theme_name, s_user_themes[i]) == 0, 0, V2(0, 0)) &&
                    themes_dir(dir, sizeof dir)) {
                    snprintf(path, sizeof path, "%s/%s.xml", dir, s_user_themes[i]);
                    use_theme_file(app, path, s_user_themes[i]);
                }
            }
            igEndCombo();
        }
        bool light = p->theme_over.light >= 0 ? p->theme_over.light != 0 : g_theme.light;
        if (ui_prop_check(TR("Tema claro (texto escuro)"), &light)) {
            p->theme_over.light = light;
            restyle(app);
        }
        igSetItemTooltip(TR("A base do estilo: texto escuro em fundos claros, ou o contrário."));
        if (ui_button(TR("Importar tema do Blender (.xml)..."), ICON_IMPORT, 0)) {
            char path[1024] = "";
            if (platform_file_dialog_ext(app->window, false, TR("Tema do Blender"), "xml", path, sizeof path)) {
                const char* base = strrchr(path, '/');
                const char* b2 = strrchr(path, '\\');
                if (!base || (b2 && b2 > base)) base = b2;
                char stem[64];
                snprintf(stem, sizeof stem, "%s", base ? base + 1 : path);
                char* dot = strrchr(stem, '.');
                if (dot) *dot = '\0';
                if (use_theme_file(app, path, stem)) save_theme_as(app, stem); // a copy in the themes folder (Install)
            }
        }
        igSameLine(0, 6 * s);
        if (ui_button(TR("Exportar tema (.xml)..."), ICON_EXPORT, 0)) {
            char path[1024];
            snprintf(path, sizeof path, "%s.xml", p->theme_name[0] ? p->theme_name : theme_preset_code(p->theme));
            if (platform_file_dialog_ext(app->window, true, TR("Tema do Blender"), "xml", path, sizeof path)) {
                Theme t;
                current_theme(app, &t);
                if (theme_export_xml(&t, path)) app_set_status(app, TR("Tema exportado para %s (o Blender também abre)"), path);
                else app_set_status(app, TR("Erro ao exportar o tema para %s"), path);
            }
        }
        igSetNextItemWidth(200 * s);
        igPushStyleColor_U32(ImGuiCol_FrameBg, g_theme.widget_dark);
        igInputTextWithHint("##theme_save_name", TR("Nome do tema"), s_theme_save_name, sizeof s_theme_save_name, 0, NULL, NULL);
        igPopStyleColor(1);
        igSameLine(0, 6 * s);
        igBeginDisabled(!s_theme_save_name[0]);
        if (ui_button(TR("Salvar como tema"), ICON_FILE_SAVE, 0)) save_theme_as(app, s_theme_save_name);
        igEndDisabled();
        igSameLine(0, 6 * s);
        igBeginDisabled(!theme_overrides_count(&p->theme_over));
        if (ui_button(TR("Restaurar as cores do tema"), ICON_UNDO, 0)) {
            theme_overrides_clear(&p->theme_over);
            p->theme_name[0] = '\0';
            restyle(app);
        }
        igEndDisabled();
        igTextDisabled(TR("%d cores editadas sobre \"%s\"."), theme_overrides_count(&p->theme_over), TR(theme_preset_name(p->theme)));
    }
    ui_panel_end();

    // The colors, by group, with a search
    igSetNextItemWidth(-1);
    igPushStyleColor_U32(ImGuiCol_FrameBg, g_theme.widget_dark);
    igInputTextWithHint("##theme_filter", TR("Buscar cor..."), s_theme_filter, sizeof s_theme_filter, 0, NULL, NULL);
    igPopStyleColor(1);
    for (int g = 0; g < TG_COUNT; g++) {
        bool any = false;
        for (int i = 0; i < theme_field_count() && !any; i++) any = theme_field(i)->group == g && filter_match(TR(theme_field(i)->label));
        if (!any) continue;
        char pid[32];
        snprintf(pid, sizeof pid, "uic_tg%d", g);
        if (ui_panel_begin(pid, TR(theme_group_name(g)), g == TG_INTERFACE || s_theme_filter[0], NULL)) {
            for (int i = 0; i < theme_field_count(); i++) {
                const ThemeField* f = theme_field(i);
                if (f->group != g || !filter_match(TR(f->label))) continue;
                igPushID_Int(i);
                uint32_t c = theme_get(&g_theme, i);
                float col[4] = { (float)(c & 255) / 255.0f, (float)((c >> 8) & 255) / 255.0f, (float)((c >> 16) & 255) / 255.0f,
                                 (float)((c >> 24) & 255) / 255.0f };
                igAlignTextToFramePadding();
                bool edited = i < THEME_MAX_FIELDS && p->theme_over.set[i];
                if (edited) igTextColored(V4((g_theme.sel & 255) / 255.0f, ((g_theme.sel >> 8) & 255) / 255.0f, ((g_theme.sel >> 16) & 255) / 255.0f, 1.0f), "%s", TR(f->label));
                else igTextUnformatted(TR(f->label), NULL);
                if (f->xml) igSetItemTooltip("%s\nBlender: %s", f->id, f->xml);
                else igSetItemTooltip("%s", f->id);
                float b = igGetFrameHeight();
                igSameLine(igGetContentRegionAvail().x * 0.45f + igGetCursorPosX() * 0.0f, -1);
                igSetNextItemWidth(igGetContentRegionAvail().x - 2 * (b + 4 * s));
                if (igColorEdit4("##c", col,
                                 ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_DisplayHex)) {
                    uint32_t v = THEME_RGBA((int)(col[0] * 255.0f + 0.5f), (int)(col[1] * 255.0f + 0.5f), (int)(col[2] * 255.0f + 0.5f),
                                            (int)(col[3] * 255.0f + 0.5f));
                    set_color(app, i, v);
                }
                igSameLine(0, 4 * s);
                if (ui_icon_button_ex("##eye", ICON_CAM_EYEDROPPER, s_eye_field == i, NULL, b, b, icon_size(), 0, 0)) s_eye_field = i;
                ui_tooltip(TR("Conta-gotas: clique em qualquer lugar da janela para pegar a cor"), -1);
                igSameLine(0, 4 * s);
                igBeginDisabled(!edited);
                if (ui_icon_button_ex("##reset", ICON_UNDO, false, NULL, b, b, icon_size(), 0, 0)) {
                    p->theme_over.set[i] = 0;
                    restyle(app);
                }
                igEndDisabled();
                ui_tooltip(TR("Voltar à cor da predefinição"), -1);
                igPopID();
            }
        }
        ui_panel_end();
    }
}

// --- Interface presets: apply with a confirmation ---------------------------------------------------------------

static Prefs* s_backup;      // the preferences before the preset (going back)
static double s_confirm_end; // the confirmation goes back by itself at this time
#define CONFIRM_SECONDS 20.0

static void apply_prefs_keeping_backup(App* app, Prefs* p) {
    ui_tabs_to_prefs(app);
    if (!s_backup) s_backup = malloc(sizeof *s_backup);
    if (!s_backup) return;
    *s_backup = app->prefs;
    app_prefs_apply(app, p);
    changed(app);
    app->open_ui_preset_confirm = 1;
    s_confirm_end = glfwGetTime() + CONFIRM_SECONDS;
}

void app_ui_preset_apply(App* app, int preset, int parts) {
    Prefs* p = malloc(sizeof *p);
    if (!p) return;
    ui_tabs_to_prefs(app);
    *p = app->prefs;
    interface_preset_apply(p, preset, parts);
    apply_prefs_keeping_backup(app, p);
    free(p);
    app_set_status(app, TR("Interface \"%s\" aplicada"), TR(interface_preset_name(preset)));
}

static void apply_user_preset(App* app, const char* name) {
    Prefs* p = malloc(sizeof *p);
    if (!p) return;
    ui_tabs_to_prefs(app);
    *p = app->prefs;
    if (interface_preset_load_user(p, name)) {
        apply_prefs_keeping_backup(app, p);
        app_set_status(app, TR("Predefinição \"%s\" aplicada"), name);
    } else app_set_status(app, TR("Não deu para ler a predefinição \"%s\""), name);
    free(p);
}

void app_ui_profile_switch(App* app, int preset) {
    Prefs* p = malloc(sizeof *p);
    if (!p) return;
    ui_tabs_to_prefs(app);
    *p = app->prefs;
    if (interface_preset_switch(p, preset)) {
        apply_prefs_keeping_backup(app, p);
        app_set_status(app, TR("Interface \"%s\" aplicada"), TR(interface_preset_name(preset)));
    }
    free(p);
}

void app_ui_profile_reset(App* app) {
    int preset = app->prefs.ui_preset;
    interface_preset_memory_clear(preset);
    app_ui_preset_apply(app, preset, UIP_PART_ALL);
    app_set_status(app, TR("Padrão de \"%s\" restaurado"), TR(interface_preset_name(preset)));
}

// The profile selector at the right end of the main menu bar: "<profile>  v".
static void selector_label(App* app, char* out, size_t cap) {
    snprintf(out, cap, "%s  v###uiprofile", TR(interface_preset_name(app->prefs.ui_preset)));
}

float ui_profile_selector_width(App* app) {
    char label[160];
    selector_label(app, label, sizeof label);
    return igCalcTextSize(label, NULL, true, -1).x + igGetStyle()->FramePadding.x * 2.0f;
}

void ui_profile_selector_draw(App* app, float width) {
    float s = ui_s();
    float x = igGetWindowWidth() - width - 6.0f * s;
    igSameLine(0.0f, 8.0f * s);
    if (igGetCursorPosX() > x) return; // no room (a phone held upright): Preferences > Customize has the same choices
    igSetCursorPosX(x);
    char label[160];
    selector_label(app, label, sizeof label);
    igPushStyleColor_U32(ImGuiCol_Button, g_theme.topbar_bg);
    if (igButton(label, V2(0, 0))) igOpenPopup_Str("##uiprofile_menu", 0);
    igPopStyleColor(1);
    ui_tooltip(TR("Interface: troque o perfil. O que você mudou em cada um fica guardado."), -1);
    if (!igBeginPopup("##uiprofile_menu", 0)) return;
    for (int i = 0; i < UIP_COUNT; i++)
        if (igMenuItem_Bool(TR(interface_preset_name(i)), NULL, app->prefs.ui_preset == i, true) && app->prefs.ui_preset != i)
            app_ui_profile_switch(app, i);
    static char names[32][64];
    static int count;
    if (igIsWindowAppearing()) count = interface_preset_user_list(names, 32);
    if (count && igBeginMenu(TR("Suas predefinições"), true)) {
        for (int i = 0; i < count; i++)
            if (igMenuItem_Bool(names[i], NULL, false, true)) apply_user_preset(app, names[i]);
        igEndMenu();
    }
    igSeparator();
    if (igMenuItem_Bool(TR("Restaurar o padrão deste perfil"), NULL, false, true)) app_ui_profile_reset(app);
    if (igMenuItem_Bool(TR("Personalizar a interface..."), NULL, false, true)) ui_prefs_open_customize(app);
    igEndPopup();
}

static void revert_preset(App* app) {
    if (!s_backup) return;
    Prefs* p = s_backup;
    s_backup = NULL;
    app_prefs_apply(app, p);
    changed(app);
    free(p);
    app_set_status(app, "%s", TR("Interface anterior de volta"));
}

static void keep_preset(App* app) {
    (void)app;
    free(s_backup);
    s_backup = NULL;
}

static void confirm_popup(App* app) {
    if (app->open_ui_preset_confirm == 1) {
        igOpenPopup_Str(TR_ID("Manter esta interface?"), ImGuiPopupFlags_None);
        app->open_ui_preset_confirm = 2;
    }
    if (!igBeginPopupModal(TR_ID("Manter esta interface?"), NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (app->open_ui_preset_confirm == 2 && s_backup) keep_preset(app); // closed some other way: kept
        if (app->open_ui_preset_confirm == 2) app->open_ui_preset_confirm = 0;
        return;
    }
    float s = ui_s();
    double left = s_confirm_end - glfwGetTime();
    igTextUnformatted(TR("A interface mudou (tema, atalhos, navegação ou abas)."), NULL);
    igTextDisabled(TR("Volta sozinha à anterior em %.0f s se nada for escolhido."), left > 0 ? left : 0.0);
    igSpacing();
    if (igButton(TR("Manter"), V2(160 * s, 0)) || igIsKeyPressed_Bool(ImGuiKey_Enter, false)) {
        keep_preset(app);
        app->open_ui_preset_confirm = 0;
        igCloseCurrentPopup();
    }
    igSameLine(0, -1);
    if (igButton(TR("Voltar à anterior"), V2(160 * s, 0)) || igIsKeyPressed_Bool(ImGuiKey_Escape, false) || left <= 0) {
        revert_preset(app);
        app->open_ui_preset_confirm = 0;
        igCloseCurrentPopup();
    }
    igEndPopup();
}

// --- Preferences > Customize -----------------------------------------------------------------------------------

static bool s_parts[4] = { true, true, true, true }; // theme, keymap, navigation, tabs
static char s_user_save_name[64];

static int parts_mask(void) {
    return (s_parts[0] ? UIP_PART_THEME : 0) | (s_parts[1] ? UIP_PART_KEYMAP : 0) | (s_parts[2] ? UIP_PART_NAV : 0) |
           (s_parts[3] ? UIP_PART_TABS : 0);
}

// "m:VIEW3D_ADD|Malha|Cubo" -> "Menu: Malha > Cubo" (translated)
static void hidden_display(const char* key, char* out, size_t cap) {
    char buf[PREFS_HIDDEN_LEN];
    snprintf(buf, sizeof buf, "%s", key + (strlen(key) > 2 ? 2 : 0));
    const char* kind = key[0] == 'm' ? TR("Menu") : key[0] == 't' ? TR("Barra de ferramentas") : TR("Painel");
    size_t n = (size_t)snprintf(out, cap, "%s: ", kind);
    // the parts after the first separator, translated
    char* parts[16];
    int np = 0;
    for (char* s = buf; s && np < 16;) {
        parts[np++] = s;
        char* sep = strpbrk(s, key[0] == 't' ? "/" : "|");
        if (sep) *sep++ = '\0';
        s = sep;
    }
    int first = key[0] == 'p' ? 1 : 1; // the root (menu id, shelf id) / the panel id stay out
    if (key[0] == 'p' && np > 1) first = 1;
    for (int i = first; i < np && n < cap; i++) n += (size_t)snprintf(out + n, cap - n, "%s%s", i > first ? " > " : "", TR(parts[i]));
    if (np <= first && n < cap) snprintf(out + n, cap - n, "%s", buf);
}

static void section_presets(App* app) {
    float s = ui_s();
    if (ui_panel_begin("uic_presets", TR("Predefinições de interface"), true, NULL)) {
        igTextWrapped("%s", TR("Deixa o Tlender parecido com outro programa: o tema, os atalhos, a navegação do mouse e as abas. "
                               "Depois de aplicar, você confirma; sem resposta, volta sozinho."));
        igTextUnformatted(TR("Aplicar:"), NULL);
        static const char* part_names[4] = { N_("Tema"), N_("Atalhos"), N_("Navegação"), N_("Abas e áreas") };
        for (int i = 0; i < 4; i++) {
            igSameLine(0, 10 * s);
            igCheckbox(TR(part_names[i]), &s_parts[i]);
        }
        igSpacing();
        float w = (igGetContentRegionAvail().x - 2 * 6 * s) / 3.0f;
        for (int i = 0; i < UIP_COUNT; i++) {
            if (i % 3) igSameLine(0, 6 * s);
            igPushID_Int(i);
            igBeginGroup();
            ImVec2_c p0 = igGetCursorScreenPos();
            float h = igGetTextLineHeightWithSpacing() * 4.2f;
            bool current = app->prefs.ui_preset == i;
            ImDrawList* dl = igGetWindowDrawList();
            // a small swatch of the preset's theme
            Theme t;
            theme_fill(interface_preset_theme(i), &t);
            ImDrawList_AddRectFilled(dl, p0, V2(p0.x + w, p0.y + h), t.region_bg, 5 * s, 0);
            ImDrawList_AddRectFilled(dl, p0, V2(p0.x + w, p0.y + 5 * s), t.sel, 5 * s, ImDrawFlags_RoundCornersTop);
            ImDrawList_AddRect(dl, p0, V2(p0.x + w, p0.y + h), current ? g_theme.sel : theme_with_alpha(g_theme.text, 0.15f), 5 * s, current ? 2.0f : 1.0f,
                               0);
            ImDrawList_AddText_Vec2(dl, V2(p0.x + 8 * s, p0.y + 9 * s), t.text, TR(interface_preset_name(i)), NULL);
            igSetCursorScreenPos(V2(p0.x + 8 * s, p0.y + 9 * s + igGetTextLineHeightWithSpacing()));
            igPushStyleColor_U32(ImGuiCol_Text, t.text_dim);
            igPushTextWrapPos(p0.x + w - 8 * s - igGetWindowPos().x);
            igTextWrapped("%s", TR(interface_preset_about(i)));
            igPopTextWrapPos();
            igPopStyleColor(1);
            igSetCursorScreenPos(V2(p0.x, p0.y + h + 3 * s));
            igBeginDisabled(!parts_mask());
            if (igButton(TR("Aplicar"), V2(w, 0))) app_ui_preset_apply(app, i, parts_mask());
            igEndDisabled();
            igEndGroup();
            igPopID();
        }
        igTextDisabled("%s", TR("Blender (padrão) volta ao original. Os atalhos de cada predefinição estão no manual (Personalizar a interface)."));
    }
    ui_panel_end();

    if (ui_panel_begin("uic_menus", TR("Menus do perfil"), true, NULL)) {
        bool on = app->prefs.profile_menus;
        if (ui_prop_check(TR("Usar os menus do perfil"), &on)) {
            app->prefs.profile_menus = on;
            changed(app);
        }
        ui_tooltip(TR("A barra de menus e os menus do cabeçalho da vista 3D que o perfil traz (no Maya: File, Edit, Create, Select, "
                      "Modify, Display, Windows e os conjuntos de menus). Desligado: os menus do Tlender."), -1);
    }
    ui_panel_end();

    if (ui_panel_begin("uic_icons", TR("Ícones do perfil"), true, NULL)) {
        bool on = app->prefs.profile_icons;
        if (ui_prop_check(TR("Usar os ícones do perfil"), &on)) {
            app->prefs.profile_icons = on;
            changed(app);
        }
        ui_tooltip(TR("Os desenhos próprios que o perfil traz para os ícones (no Maya: o Shelf, a Tool Box e as ferramentas). "
                      "Um ícone sem desenho no perfil fica com o do Tlender. Desligado: todos os do Tlender."), -1);
        if (on && icons_profile() >= 0)
            igTextDisabled(TR("%d ícones vêm do perfil \"%s\"."), icons_pack_count(), TR(interface_preset_name(app->prefs.ui_preset)));
    }
    ui_panel_end();

    if (ui_panel_begin("uic_strips", TR("Faixas da janela"), true, NULL)) {
        bool on = app->prefs.profile_strips;
        if (ui_prop_check(TR("Mostrar as faixas do perfil"), &on)) {
            app->prefs.profile_strips = on;
            changed(app);
        }
        ui_tooltip(TR("Barras fixas em volta das áreas que o perfil traz (no Maya: botões de arquivo em cima, dicas embaixo). "
                      "O pontilhado no começo de cada faixa a recolhe."), -1);
        if (on) ui_strips_prefs(app);
    }
    ui_panel_end();

    if (ui_panel_begin("uic_terms", TR("Nomes dos comandos"), true, NULL)) {
        const char* modes[UIP_TERMS_COUNT] = { TR("Como o perfil pede"), TR("Os do programa do perfil, em inglês"),
                                               TR("Os do perfil no idioma da interface"), TR("Os do Tlender") };
        int mode = app->prefs.profile_terms;
        if (ui_prop_combo(TR("Nomes"), &mode, modes, UIP_TERMS_COUNT)) {
            app->prefs.profile_terms = mode;
            interface_preset_glossary(app->prefs.ui_preset, mode);
            changed(app);
        }
        igTextDisabled(TR("%d nomes trocados pelo perfil \"%s\". A dica de cada um mostra o nome do Tlender."), i18n_glossary_count(),
                       TR(interface_preset_name(app->prefs.ui_preset)));
    }
    ui_panel_end();

    if (ui_panel_begin("uic_user_presets", TR("Suas predefinições"), true, NULL)) {
        static char names[32][64];
        static int count = -1;
        if (count < 0 || igIsWindowAppearing()) count = interface_preset_user_list(names, 32);
        if (!count) igTextDisabled("%s", TR("Nenhuma ainda: salve a interface atual abaixo."));
        for (int i = 0; i < count; i++) {
            igPushID_Int(i);
            igAlignTextToFramePadding();
            igTextUnformatted(names[i], NULL);
            igSameLine(igGetContentRegionAvail().x * 0.6f, -1);
            if (ui_button(TR("Aplicar"), ICON_CHECK, 0)) apply_user_preset(app, names[i]);
            igSameLine(0, 4 * s);
            if (ui_icon_button("##rm", ICON_TRASH, false, TR("Excluir esta predefinição"))) {
                interface_preset_delete_user(names[i]);
                count = -1;
            }
            igPopID();
            if (count < 0) break;
        }
        igSetNextItemWidth(220 * s);
        igPushStyleColor_U32(ImGuiCol_FrameBg, g_theme.widget_dark);
        igInputTextWithHint("##user_preset_name", TR("Nome da predefinição"), s_user_save_name, sizeof s_user_save_name, 0, NULL, NULL);
        igPopStyleColor(1);
        igSameLine(0, 6 * s);
        igBeginDisabled(!s_user_save_name[0]);
        if (ui_button(TR("Salvar a interface atual"), ICON_FILE_SAVE, 0)) {
            ui_tabs_to_prefs(app);
            if (interface_preset_save_user(&app->prefs, s_user_save_name)) {
                app_set_status(app, TR("Predefinição \"%s\" salva (tema, atalhos, navegação, abas e personalização)"), s_user_save_name);
                count = -1;
            } else app_set_status(app, "%s", TR("Nome de predefinição inválido"));
        }
        igEndDisabled();
    }
    ui_panel_end();
}

static void section_edit(App* app) {
    Prefs* p = &app->prefs;
    float s = ui_s();
    if (ui_panel_begin("uic_edit", TR("Editar a interface"), true, NULL)) {
        if (ui_prop_check(TR("Modo de edição da interface"), &app->ui_edit_mode)) {}
        igTextWrapped("%s", TR("Com o modo ligado, os itens ocultos aparecem apagados: o botão direito num item de menu, num botão "
                               "das barras de ferramentas ou o olho no cabeçalho de um painel os oculta ou mostra; nas barras, "
                               "o botão direito também move o botão. Fora do modo, o botão direito num item de menu ainda oculta. "
                               "Tudo continua funcionando pelos atalhos e pela busca (F3). As áreas mudam pelos cantos e pelas "
                               "frestas; as abas, abaixo ou arrastando."));
    }
    ui_panel_end();

    if (ui_panel_begin("uic_hidden", TR("Itens ocultos"), true, NULL)) {
        if (!p->ui_hidden_count) igTextDisabled("%s", TR("Nenhum item oculto."));
        for (int i = 0; i < p->ui_hidden_count; i++) {
            igPushID_Int(i);
            char text[256];
            hidden_display(p->ui_hidden[i], text, sizeof text);
            igAlignTextToFramePadding();
            igTextUnformatted(text, NULL);
            igSetItemTooltip("%s", p->ui_hidden[i]);
            igSameLine(igGetContentRegionAvail().x + igGetCursorPosX() - 90 * s, -1);
            if (ui_button(TR("Mostrar"), ICON_EYE_OPEN, 86 * s)) {
                prefs_ui_set_hidden(p, p->ui_hidden[i], false);
                changed(app);
                igPopID();
                break;
            }
            igPopID();
        }
        igBeginDisabled(!p->ui_hidden_count);
        if (ui_button(TR("Mostrar tudo"), ICON_EYE_OPEN, 0)) {
            p->ui_hidden_count = 0;
            changed(app);
        }
        igEndDisabled();
    }
    ui_panel_end();

    if (ui_panel_begin("uic_toolbars", TR("Barras de ferramentas"), false, NULL)) {
        igTextDisabled("%s", TR("As barras que já apareceram nesta sessão (abra o modo de cada uma para listá-la)."));
        int n = ui_toolbar_registry_count();
        for (int t = 0; t < n; t++) {
            UiToolbarInfo tb;
            if (!ui_toolbar_registry_get(t, &tb) || !tb.count) continue;
            igPushID_Str(tb.id);
            igSeparatorText(tb.id);
            int idx[96];
            int m = ui_toolbar_arranged(tb.id, prefs_ui_order(p, tb.id), tb.keys, tb.groups, tb.count, idx);
            for (int k = 0; k < m; k++) {
                int i = idx[k];
                igPushID_Int(k);
                char hide_key[PREFS_HIDDEN_LEN];
                snprintf(hide_key, sizeof hide_key, "t:%s/%s", tb.id, tb.keys[i]);
                bool hidden = prefs_ui_hidden(p, hide_key);
                float b = igGetFrameHeight();
                if (ui_icon_button_ex("##vis", hidden ? ICON_EYE_CLOSED : ICON_EYE_OPEN, false, NULL, b, b, icon_size(), 0, 0)) {
                    prefs_ui_set_hidden(p, hide_key, !hidden);
                    changed(app);
                }
                igSameLine(0, 4 * s);
                ImVec2_c ip = igGetCursorScreenPos();
                icon_draw(igGetWindowDrawList(), tb.icons[i], ip.x, ip.y + (b - icon_size()) * 0.5f, icon_size(),
                          hidden ? theme_with_alpha(g_theme.icon, 0.4f) : g_theme.icon);
                igDummy(V2(icon_size(), b));
                igSameLine(0, 6 * s);
                igAlignTextToFramePadding();
                if (hidden) igTextDisabled("%s", tb.labels[i][0] ? TR(tb.labels[i]) : tb.keys[i]);
                else igTextUnformatted(tb.labels[i][0] ? TR(tb.labels[i]) : tb.keys[i], NULL);
                igSameLine(igGetContentRegionAvail().x + igGetCursorPosX() - 2 * (b + 4 * s), -1);
                bool up_ok = k > 0 && tb.groups[idx[k - 1]] == tb.groups[i];
                bool down_ok = k + 1 < m && tb.groups[idx[k + 1]] == tb.groups[i];
                igBeginDisabled(!up_ok);
                if (ui_icon_button_ex("##up", ICON_TRIA_UP, false, NULL, b, b, icon_size(), 0, 0)) ui_toolbar_move_button(tb.id, tb.keys[i], -1);
                igEndDisabled();
                igSameLine(0, 4 * s);
                igBeginDisabled(!down_ok);
                if (ui_icon_button_ex("##down", ICON_TRIA_DOWN, false, NULL, b, b, icon_size(), 0, 0)) ui_toolbar_move_button(tb.id, tb.keys[i], 1);
                igEndDisabled();
                igPopID();
            }
            igBeginDisabled(!prefs_ui_order(p, tb.id));
            if (ui_button(TR("Restaurar a ordem da barra"), ICON_UNDO, 0)) {
                prefs_ui_set_order(p, tb.id, NULL);
                changed(app);
            }
            igEndDisabled();
            igPopID();
        }
    }
    ui_panel_end();

    if (ui_panel_begin("uic_tabs", TR("Abas"), true, NULL)) {
        WorkspaceList* l = &app->ws;
        for (int i = 0; i < l->count; i++) {
            igPushID_Int(i);
            float b = igGetFrameHeight();
            char name[TL_WORKSPACE_NAME_LEN];
            snprintf(name, sizeof name, "%s", l->tabs[i].name);
            igSetNextItemWidth(igGetContentRegionAvail().x - 3 * (b + 4 * s) - 140 * s);
            igPushStyleColor_U32(ImGuiCol_FrameBg, g_theme.widget_dark);
            if (igInputText("##name", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && name[0]) {
                workspace_rename(l, i, name);
                changed(app);
            }
            igPopStyleColor(1);
            igSameLine(0, 6 * s);
            igAlignTextToFramePadding();
            const WorkspaceTemplate* wt = workspace_template_find(l->tabs[i].kind);
            igTextDisabled("%s", wt ? wt->name : "?");
            igSameLine(igGetContentRegionAvail().x + igGetCursorPosX() - 3 * (b + 4 * s), -1);
            igBeginDisabled(i == 0);
            if (ui_icon_button_ex("##up", ICON_TRIA_UP, false, NULL, b, b, icon_size(), 0, 0) &&
                workspace_move(l, i, i - 1, &app->ws_active))
                changed(app);
            igEndDisabled();
            igSameLine(0, 4 * s);
            igBeginDisabled(i + 1 >= l->count);
            if (ui_icon_button_ex("##down", ICON_TRIA_DOWN, false, NULL, b, b, icon_size(), 0, 0) &&
                workspace_move(l, i, i + 1, &app->ws_active))
                changed(app);
            igEndDisabled();
            igSameLine(0, 4 * s);
            igBeginDisabled(l->count <= 1);
            if (ui_icon_button("##rm", ICON_TRASH, false, TR("Excluir esta aba"))) {
                int active = app->ws_active;
                if (workspace_remove(l, i, &active)) {
                    app_set_workspace_tab(app, active);
                    changed(app);
                }
                igEndDisabled();
                igPopID();
                break;
            }
            igEndDisabled();
            igPopID();
        }
        if (ui_dropdown_button("##add_tab", ICON_ADD, TR("Adicionar aba"), 0.0f)) igOpenPopup_Str("##add_tab_pop", 0);
        if (igBeginPopup("##add_tab_pop", 0)) {
            for (int i = 0; i < workspace_template_count(); i++) {
                const WorkspaceTemplate* wt = workspace_template(i);
                if (igMenuItem_Bool(wt->name, NULL, false, true)) {
                    int at = workspace_add(l, wt->kind, NULL, -1);
                    if (at >= 0) {
                        app_set_workspace_tab(app, at);
                        changed(app);
                    }
                }
            }
            igEndPopup();
        }
        igSameLine(0, 6 * s);
        if (ui_button(TR("Abas de fábrica"), ICON_LOOP, 0)) {
            workspace_list_default(l);
            app_set_workspace_tab(app, 0);
            changed(app);
        }
    }
    ui_panel_end();
}

// The editor type menu's organization (editor_menu.h, sugestão #81): the default groups, by function, or the user's own
// (groups with a name and their editors, in order; an editor left out shows under Others).
static EditorMenu s_em;          // the custom menu being edited
static char s_em_src[1024];      // the text it was read from (Prefs.editor_menu_custom)
static bool s_em_loaded;

static void section_editor_menu(App* app) {
    Prefs* p = &app->prefs;
    float sc = ui_s();
    if (!ui_panel_begin("uic_editor_menu", TR("Menu de editores"), true, NULL)) {
        ui_panel_end();
        return;
    }
    const char* styles[EMS_COUNT];
    for (int i = 0; i < EMS_COUNT; i++) styles[i] = TR(editor_menu_style_name(i));
    ui_prop_label(TR("Organização"));
    int style = p->editor_menu_style;
    if (igCombo_Str_arr("##emstyle", &style, styles, EMS_COUNT, -1)) {
        p->editor_menu_style = style;
        if (style == EMS_CUSTOM && !p->editor_menu_custom[0]) { // a start: the default groups to edit
            EditorMenu d;
            editor_menu_build(EMS_DEFAULT, NULL, &d);
            editor_menu_format(&d, p->editor_menu_custom, sizeof p->editor_menu_custom);
        }
        changed(app);
    }
    igSetItemTooltip("%s", TR("Como o menu de tipos de editor (o botão no canto de cada área) agrupa os editores: os grupos de "
                              "sempre, por função (Animadores, Modelagem, Texturização, VFX, Simulação) ou os seus"));
    if (p->editor_menu_style != EMS_CUSTOM) {
        ui_panel_end();
        return;
    }
    if (!s_em_loaded || strcmp(s_em_src, p->editor_menu_custom) != 0) {
        editor_menu_build(EMS_CUSTOM, p->editor_menu_custom, &s_em);
        snprintf(s_em_src, sizeof s_em_src, "%s", p->editor_menu_custom);
        s_em_loaded = true;
    }
    bool dirty = false;
    igTextDisabled("%s", TR("Começar de:"));
    igSameLine(0, 6 * sc);
    if (igSmallButton(TR("Padrão"))) editor_menu_build(EMS_DEFAULT, NULL, &s_em), dirty = true;
    igSameLine(0, 4 * sc);
    if (igSmallButton(TR("Por função"))) editor_menu_build(EMS_BY_FUNCTION, NULL, &s_em), dirty = true;
    int remove_group = -1, move_group = -1, move_dir = 0;
    for (int g = 0; g < s_em.ngroups; g++) {
        igPushID_Int(g);
        igSeparator();
        if (s_em.name_msgid[g]) { // a built-in name becomes the user's text (in the interface's language)
            char tmp[EM_NAME_LEN];
            snprintf(tmp, sizeof tmp, "%s", TR(s_em.name[g]));
            snprintf(s_em.name[g], EM_NAME_LEN, "%s", tmp);
            s_em.name_msgid[g] = false;
        }
        igSetNextItemWidth(160 * sc);
        if (igInputText("##gname", s_em.name[g], EM_NAME_LEN, 0, NULL, NULL)) dirty = true;
        igSameLine(0, 4 * sc);
        if (igArrowButton("##gup", ImGuiDir_Up)) move_group = g, move_dir = -1;
        igSameLine(0, 2 * sc);
        if (igArrowButton("##gdn", ImGuiDir_Down)) move_group = g, move_dir = 1;
        igSameLine(0, 2 * sc);
        if (igSmallButton(TR("Remover grupo"))) remove_group = g;
        int rm = -1, mv = -1, mdir = 0;
        for (int k = 0; k < s_em.count[g]; k++) {
            int e = s_em.editors[g][k];
            igPushID_Int(k);
            igIndent(16 * sc);
            ImVec2_c c = igGetCursorScreenPos();
            float is = igGetTextLineHeight();
            icon_draw(igGetWindowDrawList(), ui_editor_icon(e), c.x, c.y + (igGetFrameHeight() - is) * 0.5f, is, g_theme.icon);
            igDummy(V2(is, igGetFrameHeight()));
            igSameLine(0, 4 * sc);
            igAlignTextToFramePadding();
            igTextUnformatted(TR(editor_type_name(e)), NULL);
            igSameLine(240 * sc, 0);
            if (igArrowButton("##eup", ImGuiDir_Up)) mv = k, mdir = -1;
            igSameLine(0, 2 * sc);
            if (igArrowButton("##edn", ImGuiDir_Down)) mv = k, mdir = 1;
            igSameLine(0, 2 * sc);
            if (igSmallButton("x")) rm = k;
            igUnindent(16 * sc);
            igPopID();
        }
        if (rm >= 0) editor_menu_remove_editor(&s_em, g, rm), dirty = true;
        if (mv >= 0) editor_menu_move_editor(&s_em, g, mv, mdir), dirty = true;
        // add an editor to the group
        igIndent(16 * sc);
        igSetNextItemWidth(200 * sc);
        if (igBeginCombo("##addeditor", TR("Adicionar editor..."), 0)) {
            for (int e = 0; e < ED_COUNT; e++) {
                bool there = false;
                for (int k = 0; k < s_em.count[g]; k++) there = there || s_em.editors[g][k] == e;
                if (there) continue;
                igPushID_Int(e);
                if (igSelectable_Bool(TR(editor_type_name(e)), false, 0, V2(0, 0))) dirty = editor_menu_add_editor(&s_em, g, e) || dirty;
                igPopID();
            }
            igEndCombo();
        }
        igUnindent(16 * sc);
        igPopID();
    }
    if (move_group >= 0) editor_menu_move_group(&s_em, move_group, move_dir), dirty = true;
    if (remove_group >= 0) editor_menu_remove_group(&s_em, remove_group), dirty = true;
    igSeparator();
    if (s_em.ngroups < EM_MAX_GROUPS && ui_button(TR("Adicionar grupo"), ICON_ADD, 0)) {
        editor_menu_add_group(&s_em, TR("Novo grupo"));
        dirty = true;
    }
    igTextDisabled("%s", TR("Um editor que não estiver em nenhum grupo aparece em Outros."));
    if (dirty && editor_menu_format(&s_em, p->editor_menu_custom, sizeof p->editor_menu_custom)) changed(app);
    ui_panel_end();
}

void ui_prefs_customize_section(App* app) {
    section_presets(app);
    section_editor_menu(app);
    section_edit(app);
}

// The banner while the interface is edited, the eyedropper and the preset's confirmation (every frame).
void ui_custom_popups(App* app) {
    eyedropper_overlay(app);
    confirm_popup(app);
    if (!app->ui_edit_mode) return;
    float s = ui_s();
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y - 70 * s), ImGuiCond_Always, V2(0.5f, 1.0f));
    igSetNextWindowBgAlpha(0.92f);
    ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (igBegin("##ui_edit_banner", NULL, fl)) {
        icon_draw(igGetWindowDrawList(), ICON_EDIT_MODE, igGetCursorScreenPos().x, igGetCursorScreenPos().y, icon_size(), g_theme.sel);
        igDummy(V2(icon_size(), icon_size()));
        igSameLine(0, 6 * s);
        igAlignTextToFramePadding();
        igTextUnformatted(TR("Editando a interface: botão direito oculta ou mostra itens de menu e botões, o olho oculta painéis"), NULL);
        igSameLine(0, 10 * s);
        if (igButton(TR("Concluir"), V2(0, 0))) app->ui_edit_mode = false;
    }
    igEnd();
}
