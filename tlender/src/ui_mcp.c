// Preferences > AI (app_mcp.h, mcp.h): the MCP server for AI clients (on/off, port, token, what the AI may do, the
// local network), how to connect a client (the strings copied for Claude Code and for a client's JSON file), the
// reference of the API as files and the log of what the AI did.
#include <stdio.h>
#include <string.h>

#include "api_ref.h"
#include "app_mcp.h"
#include "crashlog.h"
#include "mcp.h"
#include "platform.h"
#include "ui.h"

static void changed(App* app) {
    app_prefs_changed(app);
    app_mcp_apply(app);
}

static void copy(App* app, const char* text, const char* what) {
    igSetClipboardText(text);
    app_set_status(app, TR("Copiado: %s"), what);
}

void ui_prefs_ai_section(App* app) {
    Prefs* p = &app->prefs;
    float s = ui_s();
    if (ui_panel_begin("mcp_server", TR("Servidor MCP para IA"), true, NULL)) {
        igTextWrapped("%s", TR("Deixa um programa de IA (Claude Code, Claude Desktop, um editor de código...) ler e editar a cena aberta pelo "
                               "MCP (Model Context Protocol). Fica só neste computador, pede um token e nada sai daqui sem você pedir."));
        igSpacing();
        if (ui_prop_check(TR("Ligar o servidor MCP"), &p->mcp_enabled)) changed(app);
        ui_prop_label(TR("Estado"));
        if (app_mcp_running()) {
            char url[96];
            mcp_client_url(app_mcp_port(), url, sizeof url);
            igTextColored(V4(0.45f, 0.85f, 0.45f, 1.0f), TR("Ligado em %s (%d ações da IA)"), url, app_mcp_requests());
        } else if (p->mcp_enabled && app_mcp_error()[0]) igTextColored(V4(0.95f, 0.45f, 0.4f, 1.0f), TR("Não ligou: %s"), app_mcp_error());
        else igTextDisabled("%s", TR("Desligado"));
        int port = p->mcp_port;
        if (ui_prop_int(TR("Porta"), &port, 1.0f, 1024, 65535, "%d")) p->mcp_port = port;
        if (igIsItemDeactivatedAfterEdit()) changed(app);
        ui_prop_label(TR("A IA pode"));
        if (igRadioButton_Bool(TR("Só ler a cena"), p->mcp_access == MCP_ACCESS_READ)) {
            p->mcp_access = MCP_ACCESS_READ;
            changed(app);
        }
        igSameLine(0, 12 * s);
        if (igRadioButton_Bool(TR("Ler e editar"), p->mcp_access == MCP_ACCESS_EDIT)) {
            p->mcp_access = MCP_ACCESS_EDIT;
            changed(app);
        }
        if (igIsItemHovered(0)) igSetTooltip("%s", TR("Cada ação da IA vira um passo do desfazer (\"AI: ...\"): Ctrl+Z desfaz o que ela fez."));
        igBeginDisabled(p->mcp_access != MCP_ACCESS_EDIT);
        if (ui_prop_check(TR("Permitir scripts Python"), &p->mcp_python)) changed(app);
        igEndDisabled();
        if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            igSetTooltip("%s", TR("A ferramenta run_python: a IA roda código Python dentro do Tlender. Só ligue se confiar no programa de IA."));
        if (ui_prop_check(TR("Aceitar conexões da rede local"), &p->mcp_lan)) changed(app);
        if (igIsItemHovered(0))
            igSetTooltip("%s", TR("Outro aparelho da sua rede (a IA em outro computador, ou o Tlender Mobile ligado ao PC) pode se conectar, "
                                  "sempre com o token. Desligado, só este aparelho conecta."));
        if (p->mcp_lan) igTextColored(V4(0.95f, 0.7f, 0.3f, 1.0f), "%s", TR("Aberto para a rede local: use só em redes de confiança."));
        // the token
        ui_prop_label(TR("Token"));
        if (p->mcp_token[0]) {
            igText("%.6s%s", p->mcp_token, "••••••••••••");
            igSameLine(0, 8 * s);
            if (ui_button(TR("Copiar token"), ICON_DUPLICATE, 0)) copy(app, p->mcp_token, TR("token"));
            igSameLine(0, 6 * s);
        } else igTextDisabled("%s", TR("(criado ao ligar)"));
        if (ui_button(TR("Gerar novo token"), ICON_LOOP, 0)) {
            mcp_token_new(p->mcp_token, sizeof p->mcp_token);
            changed(app);
            app_set_status(app, "%s", TR("Token novo: os clientes ligados antes precisam do novo"));
        }
    }
    ui_panel_end();
    if (ui_panel_begin("mcp_clients", TR("Ligar a um cliente de IA"), true, NULL)) {
        igBeginDisabled(!p->mcp_token[0]);
        char text[2048];
        igTextWrapped("%s", TR("Claude Code (terminal): cole o comando num terminal. Outros clientes: cole a configuração no arquivo deles."));
        if (ui_button(TR("Copiar comando do Claude Code"), ICON_DUPLICATE, 0)) {
            mcp_client_command(p->mcp_port, p->mcp_token, text, sizeof text);
            copy(app, text, TR("comando do Claude Code"));
        }
        igSameLine(0, 6 * s);
        if (ui_button(TR("Copiar configuração (HTTP)"), ICON_DUPLICATE, 0)) {
            mcp_client_json(p->mcp_port, p->mcp_token, NULL, text, sizeof text);
            copy(app, text, TR("configuração"));
        }
        const char* bridge = app_mcp_bridge_path();
        if (bridge[0]) {
            igSameLine(0, 6 * s);
            if (ui_button(TR("Copiar configuração (stdio)"), ICON_DUPLICATE, 0)) {
                mcp_client_json(p->mcp_port, p->mcp_token, bridge, text, sizeof text);
                copy(app, text, TR("configuração"));
            }
            if (igIsItemHovered(0))
                igSetTooltip("%s", TR("Para os clientes que só abrem um programa (Claude Desktop): o tlender_mcp.exe, ao lado do Tlender, liga o "
                                      "cliente ao servidor e lê a porta e o token das preferências."));
        }
        igEndDisabled();
        igSpacing();
        igTextWrapped("%s", TR("A referência da API (operadores, propriedades, nodes, modificadores, exemplos) vem do próprio programa: a IA "
                               "consulta pela ferramenta search_api. Também em arquivo, para ler ou dar a outra IA:"));
        if (ui_button(TR("Gravar a referência da API"), ICON_FILE_SAVE, 0)) {
            char dir[1024], err[300] = "";
            if (tl_config_dir(dir, sizeof dir)) {
                size_t n = strlen(dir);
                snprintf(dir + n, sizeof dir - n, "/api");
                if (api_ref_write_files(dir, err, sizeof err)) {
                    app_set_status(app, TR("Referência gravada em %s"), dir);
                    crash_open_file(dir);
                } else app_set_status(app, TR("Não gravou: %s"), err);
            }
        }
    }
    ui_panel_end();
    if (ui_panel_begin("mcp_log", TR("O que a IA fez"), true, NULL)) {
        if (ui_prop_check(TR("Gravar também em mcp_log.txt"), &p->mcp_log_file)) changed(app);
        if (ui_button(TR("Limpar"), ICON_TRASH, 0)) app_mcp_log_clear();
        if (igBeginChild_Str("##mcp_log_lines", V2(0, 200 * s), ImGuiChildFlags_Borders, 0)) {
            int n = app_mcp_log_count();
            if (!n) igTextDisabled("%s", TR("Nada ainda."));
            for (int i = 0; i < n; i++) igTextUnformatted(app_mcp_log_line(i), NULL);
        }
        igEndChild();
    }
    ui_panel_end();
}
