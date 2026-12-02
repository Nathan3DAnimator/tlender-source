// The quick setup window (setup_wizard.h; plan item MI47): the question "which program do you come from?" and the
// tour of five steps, with the keys and the mouse of the profile that was picked.
#include <stdio.h>
#include <string.h>

#include "app_update.h"
#include "crashlog.h"
#include "interface_preset.h"
#include "platform.h"
#include "setup_wizard.h"
#include "shortcut_sheet.h"
#include "test_log.h"
#include "ui.h"

static SetupWizard s_w;
static bool s_request; // open the popup on the next frame

const SetupWizard* ui_setup_state(void) { return &s_w; }

void ui_setup_open(App* app) {
    setup_open(&s_w, app->prefs.ui_preset);
    s_request = true;
}

static void seen(void) { // it doesn't open by itself again
    AppState* st = app_state();
    if (st->setup_done) return;
    st->setup_done = true;
    app_state_changed();
}

void ui_setup_choose(App* app, int program) {
    int preset = setup_choose(&s_w, program);
    if (preset != app->prefs.ui_preset) app_ui_profile_switch(app, preset);
    seen();
}

void ui_setup_skip(App* app) {
    (void)app;
    setup_skip(&s_w);
    seen();
}

bool ui_setup_next(App* app) {
    (void)app;
    return setup_next(&s_w);
}

// The text of a step, with the mouse and the keys of the profile in use.
void ui_setup_step_text(App* app, int step, char* out, size_t cap) {
    char a[48], b[48], c[48];
    switch (step) {
    case 0:
        switch (app->prefs.nav_style) {
        case NAV_STYLE_ALT: snprintf(out, cap, "%s", TR("Alt + botão esquerdo gira a vista, Alt + botão do meio desloca e Alt + botão direito (ou a roda) aproxima.")); break;
        case NAV_STYLE_HOUDINI:
            snprintf(out, cap, "%s", TR("Espaço (ou Alt) + botão esquerdo gira a vista, com o botão do meio desloca e com o direito aproxima."));
            break;
        case NAV_STYLE_FLY: snprintf(out, cap, "%s", TR("Segure o botão direito sobre a vista para olhar em volta e voe com W, A, S e D; a roda muda a velocidade.")); break;
        default: snprintf(out, cap, "%s", TR("O botão do meio gira a vista, Shift + botão do meio desloca e a roda aproxima.")); break;
        }
        break;
    case 1:
        snprintf(a, sizeof a, "%s", ui_shortcut(app, KM_TOOL_MOVE));
        snprintf(b, sizeof b, "%s", ui_shortcut(app, KM_TOOL_ROTATE));
        snprintf(c, sizeof c, "%s", ui_shortcut(app, KM_TOOL_SCALE));
        snprintf(out, cap, TR("Um clique seleciona; arrastar no vazio desenha uma caixa. As ferramentas de mover, girar e escalar ficam em %s, %s e %s, "
                              "e também na barra de ferramentas."),
                 a[0] ? a : "-", b[0] ? b : "-", c[0] ? c : "-");
        break;
    case 2:
        snprintf(a, sizeof a, "%s", ui_shortcut(app, KM_SEARCH_MENU));
        snprintf(out, cap, TR("%s abre a busca de comandos. Digite o nome que você já conhece, mesmo o de outro programa (\"Freeze\", \"Extrude\", "
                              "\"Null\"): a busca mostra o comando do Tlender."),
                 a[0] ? a : TR("Editar > Pesquisar comandos"));
        break;
    case 3:
        if (app->prefs.ui_preset == UIP_MAYA)
            snprintf(out, cap, "%s", TR("O Outliner fica à esquerda e as propriedades à direita, com o Channel Box ao lado. Em cima estão a Status Line e o "
                                        "Shelf; embaixo, o Time Slider, a linha de comando e a linha de ajuda."));
        else
            snprintf(out, cap, "%s", TR("Cada área da janela é um editor: a vista 3D, o Outliner (a lista da cena), as Propriedades e a linha do tempo. O "
                                        "botão no canto de cada área troca o editor dela."));
        break;
    default:
        snprintf(out, cap, "%s", TR("O seletor de perfil fica no alto, à direita: troca o programa de origem a qualquer hora, sem mexer na cena. Ajuda > "
                                    "Configuração rápida abre esta janela de novo, e Preferências > Personalizar muda teclas, tema e menus."));
        break;
    }
}

// Help > Shortcut Sheet (plan item MI48): the keymap in use as an A4 PDF, where the user says.
bool ui_shortcut_sheet_write(App* app, const char* path) {
    Keymap base;
    keymap_default(&base);
    bool own = app->prefs.ui_preset == UIP_BLENDER; // Tlender's own profile: one column of keys
    char err[160];
    if (!shortcut_sheet_pdf(path, TR(interface_preset_name(app->prefs.ui_preset)), &app->prefs.keymap, own ? NULL : &base, err, sizeof err)) {
        app_set_status(app, TR("Folha de atalhos: %s"), err);
        return false;
    }
    app_set_status(app, TR("Folha de atalhos gravada em %s"), path);
    return true;
}

void ui_shortcut_sheet_save(App* app) {
    char path[1024];
    snprintf(path, sizeof path, "Tlender-atalhos-%s.pdf", interface_preset_code(app->prefs.ui_preset));
    if (!platform_file_dialog_ext(app->window, true, TR("Folha de atalhos (PDF)"), "pdf", path, sizeof path)) return;
    ui_shortcut_sheet_write(app, path);
}

// Help > Test Record (plan item MI50): the record on or off, a task begun and ended, the file's folder.
void ui_test_log_set(App* app, bool on) {
    char path[1100];
    if (on && test_log_default_path(path, sizeof path) && test_log_start(path)) {
        app_set_status(app, TR("Registro de teste ligado: %s"), path);
    } else {
        test_log_stop();
        if (on) app_set_status(app, "%s", TR("Registro de teste: não foi possível gravar o arquivo"));
        on = false;
    }
    if (app->prefs.test_log != on) {
        app->prefs.test_log = on;
        app_prefs_changed(app);
    }
}

void ui_test_log_task(App* app) {
    if (!test_log_on()) return;
    if (test_log_task_open()) {
        double seconds = test_log_task_end();
        app_set_status(app, TR("Tarefa %d terminou: %.1f s"), test_log_tasks_done(), seconds);
    } else {
        char name[32];
        snprintf(name, sizeof name, "%d", test_log_tasks_done() + 1);
        test_log_task_begin(name);
        app_set_status(app, TR("Tarefa %s começou"), name);
    }
}

void ui_test_log_menu(App* app) {
    if (app->prefs.test_log != test_log_on()) ui_test_log_set(app, app->prefs.test_log); // the preference of the last session
    if (!ui_begin_menu(ICON_NONE, TR("Registro de teste"), true)) return;
    bool on = test_log_on();
    if (ui_menu_item(ICON_NONE, TR("Gravar o registro (arquivo local)"), -1, on, true)) ui_test_log_set(app, !on);
    ui_tooltip(TR("Anota num arquivo deste computador os comandos usados, as teclas que não fizeram nada, as buscas sem resultado e o tempo de cada "
                  "tarefa. Nada é enviado."), -1);
    if (ui_menu_item(ICON_NONE, test_log_task_open() ? TR("Terminar a tarefa") : TR("Começar uma tarefa"), -1, false, on)) ui_test_log_task(app);
    if (ui_menu_item(ICON_FILE_OPEN, TR("Abrir a pasta do registro"), -1, false, true)) {
        char dir[1024];
        if (tl_config_dir(dir, sizeof dir)) crash_open_folder(dir, "registro_de_teste.txt");
    }
    ui_end_menu();
}

void ui_setup_draw(App* app) {
    if (s_request) {
        igOpenPopup_Str("##quick_setup", 0);
        s_request = false;
    }
    if (s_w.stage == SETUP_CLOSED) return;
    float sc = app->ui_scale;
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    igSetNextWindowSize(V2(460.0f * sc, 0.0f), ImGuiCond_Always);
    if (!igBeginPopupModal("##quick_setup", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize)) {
        if (s_w.stage != SETUP_CLOSED) s_request = true; // closed from outside (Esc): it comes back until answered
        return;
    }
    if (s_w.stage == SETUP_CHOOSE) {
        igTextUnformatted(TR("Configuração rápida"), NULL);
        igSeparator();
        igTextWrapped("%s", TR("De qual programa você vem? O Tlender fica com as teclas, o mouse, os nomes e os painéis dele. Dá para trocar depois."));
        igSpacing();
        for (int i = 0; i < setup_program_count(); i++)
            if (igRadioButton_Bool(TR(setup_program_name(i)), s_w.program == i)) s_w.program = i;
        igSpacing();
        igSeparator();
        if (igButton(TR("Continuar"), V2(120.0f * sc, 0.0f))) ui_setup_choose(app, s_w.program);
        igSameLine(0.0f, 8.0f * sc);
        if (igButton(TR("Pular"), V2(90.0f * sc, 0.0f))) ui_setup_skip(app);
        ui_tooltip(TR("Fecha sem mudar nada"), -1);
    } else {
        char title[160], text[640];
        snprintf(title, sizeof title, TR("Passo %d de %d: %s"), s_w.step + 1, SETUP_TOUR_STEPS, TR(setup_step_title(s_w.step)));
        igTextUnformatted(title, NULL);
        igSeparator();
        ui_setup_step_text(app, s_w.step, text, sizeof text);
        igTextWrapped("%s", text);
        igSpacing();
        igSeparator();
        igBeginDisabled(s_w.step == 0);
        if (igButton(TR("Voltar"), V2(90.0f * sc, 0.0f))) setup_back(&s_w);
        igEndDisabled();
        igSameLine(0.0f, 8.0f * sc);
        bool last = s_w.step + 1 == SETUP_TOUR_STEPS;
        if (igButton(last ? TR("Concluir") : TR("Próximo"), V2(120.0f * sc, 0.0f))) ui_setup_next(app);
        igSameLine(0.0f, 8.0f * sc);
        if (igButton(TR("Fechar"), V2(90.0f * sc, 0.0f))) ui_setup_skip(app);
    }
    if (s_w.stage == SETUP_CLOSED) igCloseCurrentPopup();
    igEndPopup();
}
