// Preferences > Extensions (extension.h): install from a .zip or a folder, turn on (after the warning that it runs code),
// turn off and remove. This is the only place that turns an extension on. Also the start of the ones that are on.
#include <stdio.h>
#include <string.h>

#include "extension.h"
#include "op_registry.h"
#include "platform.h"
#include "platform_files.h"
#include "script.h"
#include "ui.h"

void app_extensions_start(App* app) {
    OpContext c;
    ui_op_context(app, &c);
    char err[400] = "";
    extension_load_enabled(&c, err, sizeof err);
    if (err[0]) app_set_status(app, TR("Erro na extensão %s"), err);
}

#ifndef __ANDROID__
static struct {
    int last_frame; // drawn then: a gap means the section was just opened, and the list is read again
    bool python;
    char why[300];
    char ask[49];    // the id waiting for the "it runs code" confirmation
    char remove[49]; // the id waiting for the "remove" confirmation
    bool open_ask, open_remove;
    char message[600];
} E = { .last_frame = -10 };

static void reread(void) {
    extension_refresh();
    E.python = script_available(E.why, sizeof E.why);
}

static void install(App* app, const char* path) {
    char id[49], err[400];
    if (extension_install(path, id, sizeof id, err, sizeof err)) {
        int at = extension_find(id);
        snprintf(E.message, sizeof E.message, TR("Extensão instalada, desligada: %s"), at >= 0 ? extension_at(at)->name : id);
    } else snprintf(E.message, sizeof E.message, "%s", err);
    app_set_status(app, "%s", E.message);
    reread();
}

static void one(App* app, const ExtensionInfo* x) {
    float s = ui_s();
    igPushID_Str(x->id);
    igSeparator();
    bool on = x->enabled;
    // without Python nothing can be turned on (what is on can still be turned off)
    igBeginDisabled(!on && (!E.python || !x->main[0]));
    if (igCheckbox("##on", &on)) {
        if (on) { // nothing runs yet: first the warning
            snprintf(E.ask, sizeof E.ask, "%s", x->id);
            E.open_ask = true;
        } else {
            OpContext c;
            ui_op_context(app, &c);
            char err[400];
            if (extension_disable(&c, x->id, err, sizeof err)) E.message[0] = '\0';
            else snprintf(E.message, sizeof E.message, "%s", err);
        }
    }
    igEndDisabled();
    ui_tooltip(x->enabled ? TR("Desligar a extensão") : TR("Ligar a extensão (pede confirmação)"), -1);
    igSameLine(0.0f, 6.0f * s);
    igText("%s %s", x->name, x->version);
    if (x->author[0]) {
        igSameLine(0.0f, 8.0f * s);
        igTextDisabled(TR("por %s"), x->author);
    }
    if (x->description[0]) igTextWrapped("%s", x->description);
    if (x->enabled && !x->running) igTextDisabled("%s", TR("Ligada, mas não carregada nesta sessão."));
    if (x->error[0]) {
        igPushStyleColor_Vec4(ImGuiCol_Text, V4(1.0f, 0.6f, 0.4f, 1.0f));
        igTextWrapped("%s", x->error);
        igPopStyleColor(1);
    }
    if (ui_button(TR("Excluir"), ICON_TRASH, 0)) {
        snprintf(E.remove, sizeof E.remove, "%s", x->id);
        E.open_remove = true;
    }
    igPopID();
}

static void popups(App* app) {
    float s = ui_s();
    if (E.open_ask) {
        igOpenPopup_Str(TR_ID("Ligar extensão"), ImGuiPopupFlags_None);
        E.open_ask = false;
    }
    if (igBeginPopupModal(TR_ID("Ligar extensão"), NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        int at = extension_find(E.ask);
        const ExtensionInfo* x = extension_at(at);
        if (x) igText(TR("%s %s, por %s"), x->name, x->version, x->author);
        igSpacing();
        igTextColored(V4(1.0f, 0.75f, 0.35f, 1.0f), "%s", TR("Ligar roda o código desta extensão no seu computador."));
        igTextUnformatted(TR("Ela pode ler, mudar e apagar os seus arquivos, usar a rede e abrir outros programas."), NULL);
        igTextUnformatted(TR("O Tlender não confere o que o código faz. Só ligue o que vem de quem você confia."), NULL);
        igTextDisabled("%s", TR("Ligada, ela roda de novo sempre que o Tlender abrir, até ser desligada."));
        igSpacing();
        if (igButton(TR("Cancelar"), V2(120 * s, 0)) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) igCloseCurrentPopup();
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Confio nela: ligar"), V2(200 * s, 0)) && x) {
            igCloseCurrentPopup();
            OpContext c;
            ui_op_context(app, &c);
            char err[400];
            if (extension_enable(&c, E.ask, err, sizeof err)) E.message[0] = '\0';
            else snprintf(E.message, sizeof E.message, TR("Erro na extensão %s"), err);
            reread();
        }
        igEndPopup();
    }
    if (E.open_remove) {
        igOpenPopup_Str(TR_ID("Excluir extensão"), ImGuiPopupFlags_None);
        E.open_remove = false;
    }
    if (igBeginPopupModal(TR_ID("Excluir extensão"), NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        int at = extension_find(E.remove);
        const ExtensionInfo* x = extension_at(at);
        if (x) igText(TR("Excluir a extensão %s?"), x->name);
        igTextDisabled("%s", TR("A pasta instalada é apagada. O arquivo ou a pasta de onde ela veio não muda."));
        igSpacing();
        if (igButton(TR("Excluir"), V2(120 * s, 0)) && x) {
            igCloseCurrentPopup();
            OpContext c;
            ui_op_context(app, &c);
            char err[400];
            if (extension_remove(&c, E.remove, err, sizeof err)) E.message[0] = '\0';
            else snprintf(E.message, sizeof E.message, "%s", err);
            reread();
        }
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Cancelar"), V2(120 * s, 0)) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) igCloseCurrentPopup();
        igEndPopup();
    }
}

#endif

void ui_prefs_extensions_section(App* app) {
#ifdef __ANDROID__
    (void)app;
    igTextWrapped("%s", TR("As extensões são scripts em Python e ainda não rodam no Tlender Mobile. Use-as no Tlender para PC; as cenas feitas com elas abrem aqui normalmente."));
#else
    float s = ui_s();
    int frame = igGetFrameCount();
    if (frame - E.last_frame > 1) reread();
    E.last_frame = frame;
    igTextWrapped("%s", TR("Extensões são scripts em Python instalados de um .zip ou de uma pasta do seu computador. Instalar não executa nada: a extensão chega desligada. Nada é baixado da internet e abrir um arquivo de cena não liga extensões."));
    if (!E.python) {
        igPushStyleColor_Vec4(ImGuiCol_Text, V4(1.0f, 0.6f, 0.4f, 1.0f));
        igTextWrapped("%s", E.why);
        igPopStyleColor(1);
    }
    if (ui_button(TR("Instalar .zip..."), ICON_FILE_OPEN, 0)) {
        char path[1024] = "";
        if (platform_file_dialog_ext(app->window, false, TR("Extensão (.zip)"), "zip", path, sizeof path)) install(app, path);
    }
    igSameLine(0.0f, 6.0f * s);
    if (ui_button(TR("Instalar pasta..."), ICON_FILE_OPEN, 0)) {
        char path[1024] = "";
        if (platform_folder_dialog(app->window, TR("Pasta da extensão"), path, sizeof path)) install(app, path);
    }
    igSameLine(0.0f, 6.0f * s);
    if (ui_button(TR("Atualizar"), ICON_REFRESH, 0)) reread();
    if (E.message[0]) igTextWrapped("%s", E.message);
    if (extension_count() == 0) {
        igSpacing();
        igTextDisabled("%s", TR("Nenhuma extensão instalada. Há uma de exemplo na pasta data/script_examples, ao lado do programa."));
    }
    for (int i = 0; i < extension_count(); i++) {
        const ExtensionInfo* x = extension_at(i);
        if (x) one(app, x);
    }
    popups(app);
#endif
}
