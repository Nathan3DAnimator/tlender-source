// The command line strip (cmd_line.h; plan item MI16): a field where a command is typed by its id, its name or the
// name another program gives it (Enter runs it over the 3D view), what the last command answered next to it, and the
// command history in a popup ("echo all": the commands run by keys too).
#include <stdio.h>
#include <string.h>

#include "cmd_alias.h"
#include "cmd_line.h"
#include "op_registry.h"
#include "ui.h"

static char s_text[160];
static char s_answer[320];
static bool s_answer_bad;
static char s_typed[16][160]; // the last texts typed (Up / Down in the field)
static int s_typed_n, s_typed_at = -1;
static int s_drawn;

int ui_cmd_line_drawn(void) { return s_drawn; }
const char* ui_cmd_line_answer(void) { return s_answer; }

int ui_cmd_line_run(App* app, const char* text) {
    // an operator of the registry by its id, with arguments: "object.translate x=2", "data.get path=scene.fps"
    char id[96];
    const char* t = text ? text : "";
    while (*t == ' ') t++;
    snprintf(id, sizeof id, "%s", t);
    char* space = strchr(id, ' ');
    if (space) *space = '\0';
    const OpDef* op = strchr(id, '.') ? op_find(id) : NULL;
    if (op && op->action < 0) {
        int r = ui_op_run(app, t, 'c');
        s_answer_bad = r < 0;
        const char* said = ui_op_answer();
        if (said[0]) snprintf(s_answer, sizeof s_answer, "%s", said);
        else snprintf(s_answer, sizeof s_answer, "%s  (%s)", op_label(op), op->id);
        return r < 0 ? CMD_RESOLVE_NONE : KM_ACTION_COUNT; // not a keymap action: past the last one
    }
    CmdMatch m;
    int action = cmd_line_resolve(text, &m);
    s_answer_bad = action < 0;
    if (action >= 0) {
        const char* id = keymap_action_id((KmAction)action);
        ui_command_record_from(app, 'a', id, 'c');
        ui_action_run(app, action, ED_VIEW3D);
        snprintf(s_answer, sizeof s_answer, "%s  (%s)", keymap_action_label((KmAction)action), id);
    } else if (action == CMD_RESOLVE_AMBIGUOUS) {
        size_t n = (size_t)snprintf(s_answer, sizeof s_answer, TR("%d comandos com esse nome:"), m.count);
        for (int i = 0; i < m.count && i < CMD_MATCH_MAX && n < sizeof s_answer; i++)
            n += (size_t)snprintf(s_answer + n, sizeof s_answer - n, "%s %s", i ? "," : "", keymap_action_id((KmAction)m.candidates[i]));
        if (m.count > CMD_MATCH_MAX && n < sizeof s_answer) snprintf(s_answer + n, sizeof s_answer - n, "...");
    } else {
        snprintf(s_answer, sizeof s_answer, TR("Comando desconhecido: %s"), text ? text : "");
        char path[1100]; // kept with the searches that found nothing, to become an alias (cmd_alias.h)
        if (text && cmd_miss_path(path, sizeof path)) cmd_miss_record(path, text);
    }
    return action;
}

static void typed_add(const char* text) {
    if (s_typed_n > 0 && strcmp(s_typed[s_typed_n - 1], text) == 0) return;
    if (s_typed_n == 16) {
        memmove(s_typed[0], s_typed[1], sizeof s_typed[0] * 15);
        s_typed_n--;
    }
    snprintf(s_typed[s_typed_n++], sizeof s_typed[0], "%s", text);
}

static int typed_callback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag != ImGuiInputTextFlags_CallbackHistory || s_typed_n == 0) return 0;
    if (data->EventKey == ImGuiKey_UpArrow) s_typed_at = s_typed_at < 0 ? s_typed_n - 1 : (s_typed_at > 0 ? s_typed_at - 1 : 0);
    else if (data->EventKey == ImGuiKey_DownArrow && s_typed_at >= 0) s_typed_at = s_typed_at + 1 < s_typed_n ? s_typed_at + 1 : -1;
    ImGuiInputTextCallbackData_DeleteChars(data, 0, data->BufTextLen);
    if (s_typed_at >= 0) ImGuiInputTextCallbackData_InsertChars(data, 0, s_typed[s_typed_at], NULL);
    return 0;
}

static void history_popup(App* app) {
    float sc = app->ui_scale;
    igSetNextWindowSize(V2(520.0f * sc, 320.0f * sc), ImGuiCond_Appearing);
    if (!igBeginPopup("##cmd_history", 0)) return;
    igTextUnformatted(TR("Histórico de comandos"), NULL);
    igSameLine(0.0f, 16.0f * sc);
    bool all = app->prefs.echo_all_commands;
    if (igCheckbox(TR("Mostrar todos os comandos"), &all)) {
        app->prefs.echo_all_commands = all;
        app_prefs_changed(app);
    }
    igSetItemTooltip("%s", TR("Também os comandos feitos pelas teclas (o Echo All Commands do Maya). Desligado: os dos menus, botões, busca e "
                              "linha de comando."));
    igSameLine(0.0f, 16.0f * sc);
    if (igSmallButton(TR("Limpar"))) cmd_history_clear();
    igSeparator();
    static unsigned seen;
    if (igBeginChild_Str("##cmd_history_list", V2(0, 0), ImGuiChildFlags_None, 0)) {
        int n = cmd_history_count();
        if (!n) igTextDisabled("%s", TR("Nenhum comando ainda"));
        for (int i = 0; i < n; i++) igTextUnformatted(cmd_history_line(i), NULL);
        if (seen != cmd_history_serial() || igIsWindowAppearing()) igSetScrollHereY(1.0f); // the newest, at the end
        seen = cmd_history_serial();
    }
    igEndChild();
    igEndPopup();
}

void ui_cmd_line_draw(App* app, float right) {
    float sc = app->ui_scale;
    s_drawn++;
    const char* hist = TR("Histórico");
    float hist_w = igCalcTextSize(hist, NULL, true, -1.0f).x + igGetStyle()->FramePadding.x * 2.0f;
    float avail = right - igGetCursorScreenPos().x - hist_w - 16.0f * sc;
    if (avail < 80.0f * sc) return;
    float field = avail * 0.42f;
    igSetNextItemWidth(field);
    ImGuiInputTextFlags flags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory;
    if (igInputTextWithHint("##cmd_line", TR("Comando (nome, id ou o nome em outro programa) e Enter"), s_text, sizeof s_text, flags, typed_callback, NULL)) {
        if (s_text[0]) {
            typed_add(s_text);
            ui_cmd_line_run(app, s_text);
        }
        s_text[0] = '\0';
        s_typed_at = -1;
        igSetKeyboardFocusHere(-1); // the next command right away
    }
    igSameLine(0.0f, 8.0f * sc);
    igAlignTextToFramePadding();
    ImVec2_c p = igGetCursorScreenPos();
    igPushClipRect(V2(p.x, p.y), V2(p.x + avail - field - 8.0f * sc, p.y + igGetFrameHeight()), true);
    if (s_answer[0]) {
        igPushStyleColor_U32(ImGuiCol_Text, s_answer_bad ? COL32(230, 110, 90, 255) : g_theme.text_dim);
        igTextUnformatted(s_answer, NULL);
        igPopStyleColor(1);
    } else {
        igTextDisabled("%s", TR("O que o último comando respondeu aparece aqui"));
    }
    igPopClipRect();
    igSameLine(right - hist_w - igGetWindowPos().x, -1.0f);
    if (igButton(hist, V2(0, 0))) igOpenPopup_Str("##cmd_history", 0);
    ui_tooltip(TR("Os últimos comandos feitos, por menu, botão, busca, linha de comando ou tecla"), -1);
    history_popup(app);
}
