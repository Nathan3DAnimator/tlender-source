// Edit > Preferences: interface, viewport, navigation, keymap and save & load, laid out like Blender's window
// (sections on the left). Every change is saved to userpref.ini shortly after it is made.
#include <stdio.h>
#include <string.h>

#include "app_assets.h"
#include "interface_preset.h"
#include "mesh_undo.h"
#include "undo_guard.h"
#include "simcache.h"
#include "ui.h"
#include "app_playcache.h"
#include "app_update.h"

typedef enum PrefsSection {
    SEC_INTERFACE = 0, SEC_THEME, SEC_CUSTOMIZE, SEC_VIEWPORT, SEC_NAVIGATION, SEC_KEYMAP, SEC_FAVORITES, SEC_SAVE_LOAD, SEC_ANIMATION, SEC_AI, SEC_VCAM, SEC_EXTENSIONS, SEC_COUNT
} PrefsSection;

static int s_section;

void ui_prefs_open_animation(App* app) {
    s_section = SEC_ANIMATION;
    app->show_prefs = true;
}

void ui_prefs_open_ai(App* app) {
    s_section = SEC_AI;
    app->show_prefs = true;
}

void ui_prefs_open_customize(App* app) {
    s_section = SEC_CUSTOMIZE;
    app->show_prefs = true;
}
static int s_capture_action = -1, s_capture_slot; // keymap editor waiting for a key
static char s_filter[64];

static void changed(App* app) { app_prefs_changed(app); }

static void section_interface(App* app) {
    Prefs* p = &app->prefs;
    // Blender's Interface > Translation. Every text follows on the next frame.
    if (ui_panel_begin("translation", TR("Tradução"), true, NULL)) {
        const char* names[LANG_COUNT];
        for (int i = 0; i < LANG_COUNT; i++) names[i] = i18n_language_name(i);
        if (ui_prop_combo(TR("Idioma"), &p->language, names, LANG_COUNT)) {
            i18n_set_language(p->language);
            app_update_title(app);
            changed(app);
        }
    }
    ui_panel_end();
    if (ui_panel_begin("display", TR("Exibição"), true, NULL)) {
        float scale = p->resolution_scale;
        if (ui_prop_float(TR("Escala da resolução"), &scale, 0.01f, 0.5f, 3.0f, "%.2f")) p->resolution_scale = scale;
        // Applied when the drag ends: restyling while the slider moves under the mouse would make it jump.
        if (ui_prop_edited()) {
            app->scale_changed = true;
            changed(app);
        }
        igTextDisabled(TR("Escala do monitor: %.2f   |   escala final: %.2f"), app->dpi_scale, app->dpi_scale * p->resolution_scale);
        if (ui_prop_check(TR("Dicas de ferramenta"), &p->tooltips)) changed(app);
        igBeginDisabled(!p->tooltips);
        if (ui_prop_check(TR("Mostrar atalhos nas dicas"), &p->tooltip_shortcuts)) changed(app);
        igEndDisabled();
    }
    ui_panel_end();
    // Sizes: the screen of a phone, a tablet or a PC; touch targets and font apart from the scale (Tlender Mobile)
    if (ui_panel_begin("sizes", TR("Tamanhos"), true, NULL)) {
        static const PrefsSizePreset presets[3] = { PREFS_SIZE_PC, PREFS_SIZE_TABLET, PREFS_SIZE_PHONE };
        const char* preset_names[3] = { TR("Tamanho de PC"), TR("Tamanho de tablet"), TR("Tamanho de celular") };
        igTextDisabled("%s", TR("Predefinições de tamanho:"));
        for (int i = 0; i < 3; i++) {
            if (i) igSameLine(0.0f, -1.0f);
            if (ui_button(preset_names[i], ICON_NONE, 0)) {
                prefs_size_preset(p, presets[i]);
                app->scale_changed = true;
                changed(app);
            }
        }
        float touch = p->touch_size, font = p->font_size, bar = p->touchbar_size;
        if (ui_prop_float(TR("Alvos de toque"), &touch, 0.01f, 1.0f, 2.0f, "%.2f")) p->touch_size = touch;
        if (ui_prop_edited()) {
            app->scale_changed = true;
            changed(app);
        }
        if (ui_prop_float(TR("Tamanho da fonte"), &font, 0.01f, 0.7f, 1.6f, "%.2f")) p->font_size = font;
        if (ui_prop_edited()) {
            app->scale_changed = true;
            changed(app);
        }
        if (ui_prop_check(TR("Barra de toque"), &p->touchbar)) changed(app);
        igBeginDisabled(!p->touchbar);
        if (ui_prop_float(TR("Tamanho da barra de toque"), &bar, 0.01f, 0.6f, 2.0f, "%.2f")) p->touchbar_size = bar;
        if (ui_prop_edited()) changed(app);
        const char* sides[3] = { TR("Embaixo"), TR("Esquerda"), TR("Direita") };
        if (ui_prop_combo(TR("Posição da barra de toque"), &p->touchbar_side, sides, 3)) changed(app);
        igEndDisabled();
        const char* fingers[2] = { TR("Orbitar (três dedos movem a vista)"), TR("Mover a vista (três dedos orbitam)") };
        if (ui_prop_combo(TR("Dois dedos na Viewport 3D"), &p->touch_two_fingers, fingers, 2)) changed(app);
    }
    ui_panel_end();
    if (ui_panel_begin("theme", TR("Tema"), true, NULL)) {
        const char* names[THEME_COUNT];
        for (int i = 0; i < THEME_COUNT; i++) names[i] = TR(theme_preset_name(i));
        if (ui_prop_combo(TR("Predefinição"), &p->theme, names, THEME_COUNT)) {
            theme_overrides_clear(&p->theme_over); // a preset replaces every color, as Blender's
            p->theme_name[0] = '\0';
            app->scale_changed = true; // restyles before the next frame
            changed(app);
        }
        if (ui_button(TR("Editar as cores..."), ICON_PALETTE, 0)) s_section = SEC_THEME;
        igSameLine(0.0f, -1.0f);
        if (ui_button(TR("Predefinições de interface..."), ICON_EDIT_MODE, 0)) s_section = SEC_CUSTOMIZE;
        igSetItemTooltip(TR("Tema, atalhos, navegação e abas do Maya, Unreal Engine, Cinema 4D, Houdini ou Source Filmmaker"));
    }
    ui_panel_end();
    // The splash, the update check and the reports (session P1: app_state.ini, not userpref.ini)
    if (ui_panel_begin("app_services", TR("Abertura, atualizações e relatórios"), true, NULL)) ui_update_prefs(app);
    ui_panel_end();
}

static void section_viewport(App* app) {
    Prefs* p = &app->prefs;
    if (ui_panel_begin("vp_display", TR("Exibição"), true, NULL)) {
        if (ui_prop_check(TR("Mostrar grade"), &p->show_grid)) {
            app->view.show_grid = p->show_grid;
            changed(app);
        }
        if (ui_prop_check(TR("Mostrar FPS"), &p->show_fps)) changed(app);
        if (ui_prop_int(TR("Largura do contorno"), &p->outline_width, 0.05f, 1, 5, "%d px")) changed(app);
        igSetItemTooltip(TR("Largura do contorno dos objetos selecionados, em pixels de cada lado da silhueta."));
    }
    ui_panel_end();
    if (ui_panel_begin("vp_framerate", TR("Taxa de quadros"), true, NULL)) {
        if (ui_prop_check(TR("Sincronização vertical (V-Sync)"), &p->vsync)) {
            app->vk.vsync = p->vsync;
            app->vk.swapchain_dirty = true; // new present mode on the next frame
            changed(app);
        }
        igSetItemTooltip(TR("Desligado, o programa pode passar da taxa do monitor (até o limite de FPS)."));
        if (ui_prop_check(TR("Limitar FPS"), &p->fps_limit_on)) changed(app);
        igBeginDisabled(!p->fps_limit_on);
        if (ui_prop_int(TR("FPS máximo"), &p->fps_limit, 1.0f, 1, 5000, "%d")) changed(app);
        igEndDisabled();
        igSetItemTooltip(TR("Quadros por segundo da interface, de 1 a 5000. Com o V-Sync ligado, o monitor também limita."));
    }
    ui_panel_end();
    if (ui_panel_begin("vp_quality", TR("Qualidade"), true, NULL)) {
        // Blender's Preferences > Viewport > Quality > Pixel Size (the Rendered viewport's resolution)
        static const int sizes[5] = { 0, 1, 2, 4, 8 };
        // (each says what it does: a bare "8x" under "8x MSAA" read as quality, and the user got a viewport at 1/8, blurred)
        const char* names[5] = { TR("Auto (pela tela)"), TR("1x: cada pixel (nítido)"), TR("2x: 1/2 da resolução"),
                                 TR("4x: 1/4 da resolução"), TR("8x: 1/8 da resolução") };
        int cur = 0;
        for (int i = 0; i < 5; i++)
            if (sizes[i] == p->pixel_size) cur = i;
        ui_prop_label(TR("Tamanho do pixel"));
        if (igCombo_Str_arr("##pixel_size", &cur, names, 5, -1)) {
            p->pixel_size = sizes[cur];
            changed(app);
        }
        igSetItemTooltip("%s", TR("Resolução da viewport renderizada (Ray Tracing e Render X sem DLSS): 1x renderiza todo pixel (o mais nítido), 2x ou mais é mais rápido e mais borrado. Automático: 1x."));
        // the window's anti-aliasing (MSAA): the render pass is made with it, so it takes effect at the next start
        static const int aas[4] = { 1, 2, 4, 8 };
        const char* aa_names[4] = { TR("Desligado"), "2x MSAA", "4x MSAA", "8x MSAA" };
        int aa = 2;
        for (int i = 0; i < 4; i++)
            if (aas[i] == p->viewport_aa) aa = i;
        ui_prop_label(TR("Anti-aliasing"));
        if (igCombo_Str_arr("##viewport_aa", &aa, aa_names, 4, -1)) {
            p->viewport_aa = aas[aa];
            changed(app);
        }
        igSetItemTooltip("%s", TR("Suaviza as bordas serrilhadas de malhas, linhas e da interface na viewport (multisampling). "
                                  "Mais amostras, bordas mais lisas e um pouco mais de trabalho para a GPU. Vale ao abrir o "
                                  "Tlender de novo."));
        int active = app->vk.samples > VK_SAMPLE_COUNT_1_BIT ? (int)app->vk.samples : 1;
        if (active != p->viewport_aa) {
            ui_prop_label("");
            igTextDisabled(TR("Em uso agora: %s (reabra o Tlender para aplicar)"),
                           active > 1 ? (active == 2 ? "2x MSAA" : active == 4 ? "4x MSAA" : "8x MSAA") : TR("Desligado"));
        }
    }
    ui_panel_end();
    if (ui_panel_begin("vp_gizmos", TR("Gizmos"), true, NULL)) {
        if (ui_prop_float(TR("Tamanho do gizmo"), &p->gizmo_size, 0.5f, 10.0f, 200.0f, "%.0f px")) changed(app);
    }
    ui_panel_end();
    if (ui_panel_begin("vp_skinning", TR("Deformação por armature"), true, NULL)) {
        igBeginDisabled(!app->renderer.skin_ok);
        if (ui_prop_check(TR("Skinning na GPU"), &p->gpu_skinning)) {
            app_apply_skinning_prefs(app);
            changed(app);
        }
        igEndDisabled();
        igSetItemTooltip(app->renderer.skin_ok
                             ? TR("A viewport deforma as malhas na placa de vídeo; a cópia na CPU só é feita quando algo pede "
                                  "(seleção, render)")
                             : TR("A placa de vídeo não roda o skinning: a deformação fica na CPU"));
        static const char* const limits[3] = { "4", "8", N_("Todas") };
        int idx = p->skin_influences == 8 ? 1 : p->skin_influences == 0 ? 2 : 0;
        const char* items[3] = { limits[0], limits[1], TR(limits[2]) };
        igBeginDisabled(!p->gpu_skinning || !app->renderer.skin_ok);
        if (ui_prop_combo(TR("Influências por vértice"), &idx, items, 3)) {
            p->skin_influences = idx == 1 ? 8 : idx == 2 ? 0 : 4;
            app_apply_skinning_prefs(app);
            changed(app);
        }
        igEndDisabled();
        igSetItemTooltip(TR("Na GPU, cada vértice segue só os seus maiores pesos (renormalizados). O render e a seleção "
                            "usam todos; Verificar rig aponta os vértices acima do limite."));
    }
    ui_panel_end();
}

static void section_navigation(App* app) {
    Prefs* p = &app->prefs;
    if (ui_panel_begin("nav_style", TR("Estilo de navegação"), true, NULL)) {
        const char* names[NAV_STYLE_COUNT];
        for (int i = 0; i < NAV_STYLE_COUNT; i++) names[i] = TR(nav_style_name(i));
        if (ui_prop_combo(TR("Mouse na viewport"), &p->nav_style, names, NAV_STYLE_COUNT)) changed(app);
        static const char* tips[NAV_STYLE_COUNT] = {
            N_("Botão do meio orbita, Shift desloca, Ctrl dá zoom (Alt + esquerdo com Emular 3 botões)."),
            N_("Alt + esquerdo orbita, Alt + meio desloca, Alt + direito dá zoom (como no Maya e no Cinema 4D)."),
            N_("Espaço ou Alt + esquerdo / meio / direito: girar, deslocar, aproximar (como no Houdini)."),
            N_("Segure o botão direito para olhar em volta e voar com W/A/S/D (E/Q sobe e desce); clique sem mover abre o "
               "menu. Alt + botões como no Maya."),
        };
        igTextWrapped("%s", TR(tips[p->nav_style]));
    }
    ui_panel_end();
    if (ui_panel_begin("orbit", TR("Órbita e deslocamento"), true, NULL)) {
        if (ui_prop_float(TR("Sensibilidade da órbita"), &p->orbit_sensitivity, 0.01f, 0.1f, 5.0f, "%.2f")) changed(app);
        if (ui_prop_check(TR("Orbitar em torno da seleção"), &p->orbit_selection)) changed(app);
    }
    ui_panel_end();
    if (ui_panel_begin("zoom", TR("Zoom"), true, NULL)) {
        if (ui_prop_float(TR("Sensibilidade do zoom"), &p->zoom_sensitivity, 0.01f, 0.1f, 5.0f, "%.2f")) changed(app);
        if (ui_prop_check(TR("Inverter direção do zoom"), &p->invert_zoom)) changed(app);
        if (ui_prop_check(TR("Zoom na posição do mouse"), &p->zoom_to_mouse)) changed(app);
    }
    ui_panel_end();
    if (ui_panel_begin("input", TR("Teclado e mouse"), true, NULL)) {
        if (ui_prop_check(TR("Emular teclado numérico"), &p->emulate_numpad)) changed(app);
        igTextDisabled(TR("A fileira de números faz as vistas do teclado numérico (1/2/3 deixam de trocar o modo de seleção)."));
        if (ui_prop_check(TR("Emular mouse de 3 botões"), &p->emulate_3button)) changed(app);
        igTextDisabled(TR("Alt + botão esquerdo navega como o botão do meio."));
        if (ui_prop_check(TR("Cursor contínuo"), &p->continuous_grab)) changed(app);
        igTextDisabled(TR("Arrastando (G / R / S, manipuladores, navegação, nodes), o mouse que chega na borda da área volta pelo lado oposto e continua."));
    }
    ui_panel_end();
}

// Key capture for the keymap editor: the first non-modifier key pressed, with the modifiers held.
static void capture_key(App* app) {
    if (s_capture_action < 0) return;
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
        s_capture_action = -1;
        return;
    }
    ImGuiIO* io = igGetIO_Nil();
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; k++) {
        if (keymap_is_modifier_key(k) || !igIsKeyPressed_Bool((ImGuiKey)k, false)) continue;
        KmChord c = { k, (uint8_t)((io->KeyCtrl ? KM_MOD_CTRL : 0) | (io->KeyShift ? KM_MOD_SHIFT : 0) |
                                   (io->KeyAlt ? KM_MOD_ALT : 0)) };
        // Only keys the config file can name (keyboard keys, not mouse or gamepad buttons).
        char text[64];
        KmChord back;
        keymap_format_chord(c, text, sizeof text);
        if (!keymap_parse_chord(text, &back) || back.key != c.key) continue;
        app->prefs.keymap.chord[s_capture_action][s_capture_slot] = c;
        s_capture_action = -1;
        changed(app);
        return;
    }
}

static bool matches_filter(KmAction a) {
    if (!s_filter[0]) return true;
    // Case-insensitive ASCII search in the label and the stable id
    const char* hay[2] = { keymap_action_label(a), keymap_action_id(a) };
    for (int h = 0; h < 2; h++) {
        for (const char* s = hay[h]; *s; s++) {
            const char *x = s, *f = s_filter;
            while (*x && *f) {
                char cx = *x, cf = *f;
                if (cx >= 'A' && cx <= 'Z') cx += 32;
                if (cf >= 'A' && cf <= 'Z') cf += 32;
                if (cx != cf) break;
                x++;
                f++;
            }
            if (!*f) return true;
        }
    }
    return false;
}

static void keymap_row(App* app, KmAction a) {
    Keymap* km = &app->prefs.keymap;
    float s = ui_s();
    igPushID_Int(a);
    igAlignTextToFramePadding();
    igTextUnformatted(keymap_action_label(a), NULL);
    float avail = igGetContentRegionAvail().x;
    float slot_w = 150.0f * s, small = igGetFrameHeight();
    for (int slot = 0; slot < KM_SLOTS; slot++) {
        igSameLine(avail - (slot_w + small + 4.0f * s) * (KM_SLOTS - slot) - small, 0.0f);
        igPushID_Int(slot);
        bool capturing = s_capture_action == (int)a && s_capture_slot == slot;
        char label[80];
        if (capturing) snprintf(label, sizeof label, "%s", TR("Pressione uma tecla..."));
        else keymap_display_chord(km->chord[a][slot], label, sizeof label);
        int other_slot = 0;
        int other = keymap_conflict(km, a, slot, &other_slot);
        if (other >= 0) igPushStyleColor_U32(ImGuiCol_Text, COL32(255, 110, 90, 255));
        igPushStyleColor_U32(ImGuiCol_Button, capturing ? g_theme.sel : g_theme.widget_dark);
        char id[96];
        snprintf(id, sizeof id, "%s##chord", label);
        if (igButton(id, V2(slot_w, 0))) {
            s_capture_action = capturing ? -1 : (int)a;
            s_capture_slot = slot;
        }
        igPopStyleColor(other >= 0 ? 2 : 1);
        if (other >= 0) igSetItemTooltip(TR("Conflito com \"%s\" (%s)"), keymap_action_label((KmAction)other),
                                         keymap_context_label(keymap_action_context((KmAction)other)));
        else if (!capturing) igSetItemTooltip(TR("Clique e pressione a nova tecla (Esc cancela)"));
        igSameLine(0.0f, 2.0f * s);
        igBeginDisabled(!km->chord[a][slot].key);
        if (ui_icon_button_ex("##clear", ICON_CLOSE, false, NULL, small, small, icon_size(), 0, 0)) {
            km->chord[a][slot].key = 0;
            km->chord[a][slot].mods = 0;
            changed(app);
        }
        igEndDisabled();
        ui_tooltip(TR("Remover este atalho"), -1);
        igPopID();
    }
    igSameLine(avail - small, 0.0f);
    igBeginDisabled(keymap_is_default(km, a));
    if (ui_icon_button_ex("##reset", ICON_UNDO, false, NULL, small, small, icon_size(), 0, 0)) {
        keymap_reset_action(km, a);
        changed(app);
    }
    igEndDisabled();
    ui_tooltip(TR("Restaurar o atalho padrão"), -1);
    igPopID();
}

static void section_keymap(App* app) {
    capture_key(app);
    float s = ui_s();
    igSetNextItemWidth(igGetContentRegionAvail().x - 320.0f * s);
    igPushStyleColor_U32(ImGuiCol_FrameBg, g_theme.widget_dark);
    igInputTextWithHint("##filter", TR("Buscar ação..."), s_filter, sizeof s_filter, 0, NULL, NULL);
    igPopStyleColor(1);
    igSameLine(0.0f, -1.0f);
    if (ui_dropdown_button("##km_preset", ICON_KEYBOARD, TR("Keymap de..."), 0.0f)) igOpenPopup_Str("##km_preset_pop", 0);
    ui_tooltip(TR("Os atalhos de outro programa (só os atalhos; o tema e as abas ficam)"), -1);
    if (igBeginPopup("##km_preset_pop", 0)) {
        for (int i = 0; i < UIP_COUNT; i++)
            if (igMenuItem_Bool(TR(interface_preset_name(i)), NULL, app->prefs.keymap_preset == i, true))
                app_ui_preset_apply(app, i, UIP_PART_KEYMAP | UIP_PART_NAV);
        igEndPopup();
    }
    igSameLine(0.0f, -1.0f);
    if (ui_button(TR("Restaurar todos"), ICON_UNDO, -1.0f)) igOpenPopup_Str("reset_keymap", ImGuiPopupFlags_None);
    if (igBeginPopup("reset_keymap", 0)) {
        igTextUnformatted(TR("Voltar todos os atalhos ao padrão do Blender?"), NULL);
        if (igButton(TR("Restaurar"), V2(120 * s, 0))) {
            keymap_default(&app->prefs.keymap);
            changed(app);
            igCloseCurrentPopup();
        }
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Cancelar"), V2(120 * s, 0))) igCloseCurrentPopup();
        igEndPopup();
    }
    igSpacing();
    if (igBeginChild_Str("##keymap_list", V2(0, 0), 0, 0)) {
        for (int c = 0; c < KMC_COUNT; c++) {
            bool any = false;
            for (int a = 0; a < KM_ACTION_COUNT && !any; a++)
                any = keymap_action_context((KmAction)a) == (KmContext)c && matches_filter((KmAction)a);
            if (!any) continue;
            char id[48];
            snprintf(id, sizeof id, "km_ctx%d", c);
            if (ui_panel_begin(id, keymap_context_label((KmContext)c), true, NULL)) {
                for (int a = 0; a < KM_ACTION_COUNT; a++)
                    if (keymap_action_context((KmAction)a) == (KmContext)c && matches_filter((KmAction)a))
                        keymap_row(app, (KmAction)a);
            }
            ui_panel_end();
        }
    }
    igEndChild();
}

static void section_save_load(App* app) {
    Prefs* p = &app->prefs;
    // Blender's hamburger as a panel: Auto-Save Preferences and the defaults (the interface is saved with them)
    if (ui_panel_begin("prefs_saving", TR("Preferências e interface"), true, NULL)) {
        if (ui_prop_check(TR("Salvar preferências automaticamente"), &p->autosave_prefs)) {
            if (!p->autosave_prefs) app_prefs_write(app);
            else changed(app);
        }
        igTextDisabled("%s", TR("As abas, as áreas, o tema e os atalhos fazem parte das preferências."));
        igTextDisabled("%s", TR("Mudanças nas abas e áreas só ficam ao salvar as preferências: ao abrir o Tlender e em Arquivo > Novo volta a interface salva."));
        if (ui_button(TR("Salvar padrão do usuário"), ICON_FILE_SAVE, 0)) app_prefs_save_user_default(app);
        igSameLine(0.0f, -1.0f);
        if (ui_button(TR("Carregar padrão do usuário"), ICON_FILE_OPEN, 0)) app_prefs_load_user_default(app);
        igSameLine(0.0f, -1.0f);
        if (ui_button(TR("Carregar padrão de fábrica..."), ICON_LOOP, 0)) app->open_factory_confirm = true;
    }
    ui_panel_end();
    if (ui_panel_begin("autosave", TR("Autossalvamento"), true, NULL)) {
        if (ui_prop_check(TR("Salvar automaticamente"), &p->autosave)) changed(app);
        igBeginDisabled(!p->autosave);
        if (ui_prop_int(TR("Intervalo de tempo"), &p->autosave_minutes, 0.1f, 1, 60, "%d min")) changed(app);
        igEndDisabled();
        igTextDisabled(TR("Arquivo: %s"), app->autosave_path[0] ? app->autosave_path : TR("(pasta de configuração indisponível)"));
        igBeginDisabled(!app->autosave_path[0]);
        if (ui_button(TR("Salvar agora"), ICON_FILE_SAVE, 0) && app_autosave_now(app)) app_set_status(app, TR("Autossalvo"));
        igSameLine(0.0f, -1.0f);
        if (ui_button(TR("Recuperar autossalvamento"), ICON_FILE_OPEN, 0)) app_request(app, PENDING_RECOVER);
        igEndDisabled();
    }
    ui_panel_end();
    // Blender's System > Memory & Limits: Undo Steps (32) and Undo Memory Limit (here -1 automatic: a quarter of the
    // RAM up to 4 GB; 0 none)
    if (ui_panel_begin("undo_limits", TR("Desfazer"), true, NULL)) {
        if (ui_prop_int(TR("Passos de desfazer"), &p->undo_steps, 0.2f, 1, 256, "%d")) changed(app);
        char auto_fmt[64];
        snprintf(auto_fmt, sizeof auto_fmt, TR("Automático (%d MB)"), undo_memory_default_mb(undo_physical_ram()));
        if (ui_prop_int(TR("Limite de memória"), &p->undo_memory_mb, 4.0f, -1, 1 << 20,
                        p->undo_memory_mb < 0 ? auto_fmt : p->undo_memory_mb ? "%d MB" : TR("Sem limite")))
            changed(app);
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("-1: automático (um quarto da RAM, até 4 GB); 0: sem limite. Os passos mais antigos saem "
                                  "quando o desfazer passa do limite (ficam sempre pelo menos 3)."));
        igTextDisabled(TR("Em uso pelo desfazer: %.0f MB (malhas %.0f MB)"), (double)app_undo_memory(app) / (1024.0 * 1024.0),
                       (double)mesh_snap_memory() / (1024.0 * 1024.0));
    }
    ui_panel_end();
    // The simulations' baked frames (the .tlsim files) shown from memory: one budget for the whole program
    if (ui_panel_begin("sim_cache_limits", TR("Bakes de simulação"), true, NULL)) {
        if (ui_prop_int(TR("Memória dos bakes"), &p->sim_cache_mb, 16.0f, 64, 1 << 20, "%d MB")) changed(app);
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("Quanto os quadros dos bakes lidos do disco podem ocupar na memória, somando todas as simulações. Os mostrados há mais tempo saem primeiro."));
        igTextDisabled(TR("Em uso pelos bakes: %.0f MB"), (double)simcache_memory() / (1024.0 * 1024.0));
    }
    ui_panel_end();
    // Blender's File Paths > Asset Libraries: the user library, the project's, more folders
    if (ui_panel_begin("asset_libs", TR("Bibliotecas de assets"), true, NULL)) {
        bool reload = false;
        char ph[96];
        snprintf(ph, sizeof ph, "%s", TR("(padrão: a pasta Library das configurações do Tlender)"));
        ui_prop_label(TR("Biblioteca do usuário"));
        igSetNextItemWidth(-1);
        if (igInputTextWithHint("##userlib", ph, p->asset_user_library, sizeof p->asset_user_library, 0, NULL, NULL)) changed(app);
        if (igIsItemDeactivatedAfterEdit()) reload = true;
        if (ui_prop_check(TR("Biblioteca do projeto (pasta Assets ao lado do .tlend)"), &p->asset_project_library)) {
            changed(app);
            reload = true;
        }
        for (int i = 0; i < p->asset_lib_count; i++) {
            struct PrefsAssetLib* l = &p->asset_libs[i];
            igPushID_Int(i);
            if (igCheckbox("##on", &l->enabled)) {
                changed(app);
                reload = true;
            }
            igSameLine(0, 4 * ui_s());
            igSetNextItemWidth(130 * ui_s());
            if (igInputText("##name", l->name, sizeof l->name, 0, NULL, NULL)) changed(app);
            if (igIsItemDeactivatedAfterEdit()) reload = true;
            igSameLine(0, 4 * ui_s());
            igSetNextItemWidth(igGetContentRegionAvail().x - igGetFrameHeight() - 4 * ui_s());
            if (igInputTextWithHint("##path", TR("Pasta"), l->path, sizeof l->path, 0, NULL, NULL)) changed(app);
            if (igIsItemDeactivatedAfterEdit()) reload = true;
            igSameLine(0, 4 * ui_s());
            if (ui_icon_button("##rm", ICON_TRASH, false, TR("Remover biblioteca"))) {
                memmove(l, l + 1, sizeof *l * (size_t)(p->asset_lib_count - i - 1));
                p->asset_lib_count--;
                changed(app);
                reload = true;
                igPopID();
                break;
            }
            igPopID();
        }
        if (p->asset_lib_count < PREFS_ASSET_LIBS && ui_button(TR("Adicionar biblioteca"), ICON_ADD, 0)) {
            struct PrefsAssetLib* l = &p->asset_libs[p->asset_lib_count++];
            memset(l, 0, sizeof *l);
            snprintf(l->name, sizeof l->name, "%s", TR("Biblioteca"));
            l->enabled = true;
            changed(app);
        }
        igSameLine(0, 6 * ui_s());
        if (ui_button(TR("Recarregar bibliotecas"), ICON_LOOP, 0)) reload = true;
        if (reload) app_assets_reload(app);
    }
    ui_panel_end();
}

// File > Defaults and the hamburger of the Preferences window (Blender's): save and restore the interface and the
// preferences. Load Factory Settings asks first (ui_prefs_popups).
void ui_prefs_defaults_menu(App* app) {
    bool unsaved = app->prefs_unsaved || app->layout_unsaved;
    if (ui_menu_item(ICON_FILE_SAVE, unsaved ? TR("Salvar preferências *") : TR("Salvar preferências"), -1, false, true) &&
        app_prefs_save_now(app))
        app_set_status(app, TR("Preferências salvas em %s"), app->prefs_path);
    ui_tooltip(TR("Grava agora as preferências e a interface (abas, áreas, tema) no userpref.ini: é a interface que volta ao abrir o Tlender e em Arquivo > Novo"), -1);
    if (ui_menu_item(ICON_UNDO, TR("Restaurar preferências salvas"), -1, false, unsaved)) app_prefs_revert(app);
    ui_tooltip(TR("Descarta as mudanças não salvas e volta ao userpref.ini"), -1);
    if (ui_menu_item(ICON_NONE, TR("Salvar preferências automaticamente"), -1, app->prefs.autosave_prefs, true)) {
        app->prefs.autosave_prefs = !app->prefs.autosave_prefs;
        // turning it off is a change too: written now, so the file remembers it
        if (!app->prefs.autosave_prefs) app_prefs_write(app);
        else app_prefs_changed(app);
    }
    igSeparator();
    if (ui_menu_item(ICON_FILE_SAVE, TR("Salvar padrão do usuário"), -1, false, true)) app_prefs_save_user_default(app);
    ui_tooltip(TR("A interface atual (abas, áreas, tema, atalhos, preferências) vira o seu padrão: o que Carregar padrão do usuário traz de volta. O .tlend não muda."), -1);
    if (ui_menu_item(ICON_FILE_OPEN, TR("Carregar padrão do usuário"), -1, false, true)) app_prefs_load_user_default(app);
    igSeparator();
    if (ui_menu_item(ICON_LOOP, TR("Carregar padrão de fábrica..."), -1, false, true)) app->open_factory_confirm = true;
    ui_tooltip(TR("Volta às abas, ao tema e às preferências originais do Tlender (pede confirmação)"), -1);
}

void ui_prefs_popups(App* app) {
    ui_custom_popups(app); // the eyedropper, an interface preset's confirmation, the banner of the interface being edited
    if (app->open_factory_confirm) {
        igOpenPopup_Str(TR_ID("Carregar padrão de fábrica"), ImGuiPopupFlags_None);
        app->open_factory_confirm = false;
    }
    if (igBeginPopupModal(TR_ID("Carregar padrão de fábrica"), NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        float s = ui_s();
        igTextUnformatted(TR("Voltar ao padrão de fábrica do Tlender?"), NULL);
        igTextDisabled("%s", TR("Abas, áreas, tema, atalhos e preferências voltam ao original. A cena e o .tlend não mudam."));
        igTextDisabled("%s", TR("O userpref.ini só muda quando você salvar as preferências."));
        igSpacing();
        if (igButton(TR("Carregar padrão de fábrica"), V2(220 * s, 0))) {
            app_prefs_load_factory(app);
            igCloseCurrentPopup();
        }
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Cancelar"), V2(120 * s, 0)) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) igCloseCurrentPopup();
        igEndPopup();
    }
}

void ui_draw_preferences(App* app) {
    app->keymap_capturing = false;
    if (!app->show_prefs) {
        s_capture_action = -1;
        return;
    }
    float s = ui_s();
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowSize(V2(820 * s, 600 * s), ImGuiCond_FirstUseEver);
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_FirstUseEver,
                       V2(0.5f, 0.5f));
    bool open = true;
    if (igBegin(TR("Preferências do Tlender###prefs"), &open, ImGuiWindowFlags_NoCollapse)) {
        static const char* names[SEC_COUNT] = { N_("Interface"), N_("Tema"), N_("Personalizar"), N_("Viewport"), N_("Navegação"), N_("Atalhos"), N_("Favoritos"),
                                                N_("Salvar e carregar"), N_("Animação"), N_("IA"), N_("Câmera virtual"), N_("Extensões") };
        static const IconId icons[SEC_COUNT] = { ICON_WINDOW, ICON_PALETTE, ICON_EDIT_MODE, ICON_MONITOR, ICON_MOUSE, ICON_KEYBOARD, ICON_STAR, ICON_FILE_SAVE, ICON_KEYFRAME_FILLED, ICON_LT_LINK, ICON_CAMERA, ICON_FILE_NEW };
        // Sections on the left, like Blender's Preferences window.
        float body_h = -igGetFrameHeightWithSpacing() - 4 * s; // leaves the footer line below both columns
        if (igBeginChild_Str("##sections", V2(170 * s, body_h), 0, 0)) {
            for (int i = 0; i < SEC_COUNT; i++) {
                ImVec2_c p = igGetCursorScreenPos();
                char id[48];
                snprintf(id, sizeof id, "##sec%d", i);
                if (igSelectable_Bool(id, s_section == i, 0, V2(0, igGetFrameHeight()))) {
                    s_section = i;
                    s_capture_action = -1;
                }
                float isz = icon_size(), fh = igGetFrameHeight();
                ImDrawList* dl = igGetWindowDrawList();
                icon_draw(dl, icons[i], p.x + 4 * s, p.y + (fh - isz) * 0.5f, isz, s_section == i ? g_theme.text_on_sel : g_theme.icon);
                ImDrawList_AddText_Vec2(dl, V2(p.x + isz + 10 * s, p.y + (fh - igGetTextLineHeight()) * 0.5f),
                                        s_section == i ? g_theme.text_on_sel : g_theme.text, TR(names[i]), NULL);
            }
        }
        igEndChild();
        igSameLine(0.0f, -1.0f);
        igPushStyleColor_U32(ImGuiCol_ChildBg, g_theme.region_bg);
        if (igBeginChild_Str("##section_body", V2(0, body_h), 0, 0)) {
            switch (s_section) {
            case SEC_INTERFACE: section_interface(app); break;
            case SEC_THEME: ui_prefs_theme_section(app); break;
            case SEC_CUSTOMIZE: ui_prefs_customize_section(app); break;
            case SEC_VIEWPORT: section_viewport(app); break;
            case SEC_NAVIGATION: section_navigation(app); break;
            case SEC_KEYMAP: section_keymap(app); break;
            case SEC_FAVORITES: ui_favorites_prefs(app); break;
            case SEC_AI:
                ui_prefs_ai_section(app);
                ui_prefs_mocap_section(app); // the mocap engine: RGB MoCap's installation and models (RG3)
#ifdef __ANDROID__
                ui_mocap_models_panel(app); // the video mocap's networks (MC3)
#endif
                ui_matte_models_panel(app); // the key's matting (PC; the phone keeps the own path) and PBR maps (A5)
                break;
            case SEC_EXTENSIONS: ui_prefs_extensions_section(app); break;
            case SEC_VCAM: ui_vcam_prefs(app); break; // the phone as a virtual camera: its controls (ui_vcam.c)
            case SEC_ANIMATION:
                if (ui_panel_begin("playcache", TR("Reprodução"), true, NULL)) { // I9
                    if (ui_prop_check(TR("Cache de reprodução"), &app->prefs.cached_playback)) changed(app);
                    igSetItemTooltip("%s", TR("Guarda o resultado dos rigs (as matrizes dos ossos) de cada quadro: tocar de novo não recalcula IK nem "
                                              "constraints, e a linha de tempo é calculada em segundo plano enquanto o programa está parado. Mudar "
                                              "uma key só refaz os quadros que ela alcança."));
                    int done = 0, total = 0;
                    app_playcache_progress(app, &done, &total);
                    if (app->prefs.cached_playback && total > 0) igTextDisabled(TR("%d de %d quadros prontos"), done, total);
                }
                ui_panel_end();
                ui_posemotion_prefs(app);
                break;
            default: section_save_load(app); break;
            }
        }
        igEndChild();
        igPopStyleColor(1);
        // The footer: Blender's hamburger (save, revert, defaults) and where they go
        if (ui_dropdown_button("##prefs_menu", ICON_PREFERENCES, "", 0.0f)) igOpenPopup_Str("##prefs_menu_pop", 0);
        if (igBeginPopup("##prefs_menu_pop", 0)) {
            ui_prefs_defaults_menu(app);
            igEndPopup();
        }
        igSameLine(0.0f, 6.0f * s);
        if (!app->prefs.autosave_prefs || app->prefs_factory || app->layout_unsaved) {
            if (ui_button(app->prefs_unsaved || app->layout_unsaved ? TR("Salvar preferências *") : TR("Salvar preferências"), ICON_FILE_SAVE, 0.0f) &&
                app_prefs_save_now(app))
                app_set_status(app, TR("Preferências salvas em %s"), app->prefs_path);
            igSameLine(0.0f, 8.0f * s);
        }
        igAlignTextToFramePadding();
        if (app->prefs.autosave_prefs && !app->prefs_factory)
            igTextDisabled(TR("Salvas automaticamente em %s"), app->prefs_path[0] ? app->prefs_path : TR("(indisponível)"));
        else igTextDisabled(TR("Arquivo: %s"), app->prefs_path[0] ? app->prefs_path : TR("(indisponível)"));
    }
    igEnd();
    if (!open) {
        app->show_prefs = false;
        s_capture_action = -1;
    }
    app->keymap_capturing = s_capture_action >= 0;
}
