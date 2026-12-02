// The Python Console (ED_CONSOLE, plan item M1c): a line of Python at a time in a namespace that stays (with
// "tlender" in it); the value of an expression is shown; Up / Down walk the history and Tab completes. The scripts run
// from the Text Editor print here too (console_log.h holds the lines).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "console_log.h"
#include "op_registry.h"
#include "py_syntax.h"
#include "script.h"
#include "ui.h"

static const ImGuiWindowFlags AREA_WINDOW = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus;

uint32_t ui_py_color(int kind);                                                                       // ui_text_editor.c
void ui_py_draw_line(ImDrawList* dl, float x, float y, const char* line, int len, int* state);

static struct {
    char input[1024];
    bool more;          // in the middle of a block: the prompt is "..."
    int hist_back;      // 0: the line being typed
    unsigned seen;      // console_revision() the view last scrolled for
    bool focus;
    App* app;           // for the callback
    bool greeted;
} g;

// Runs a line as the console does (the tests of the program call it too). True when it ran without an error.
bool ui_console_run(App* app, const char* line) {
    console_add(CONSOLE_INPUT, line, g.more);
    console_history_add(line);
    OpContext c;
    ui_op_context(app, &c);
    ScriptResult r;
    int changes = script_change_count();
    bool more = false;
    bool ok = script_console(&c, line, &r, &more);
    if (r.output && r.output[0]) console_add(ok ? CONSOLE_OUTPUT : CONSOLE_ERROR, r.output, false);
    else if (!ok) console_add(CONSOLE_ERROR, r.error, false);
    script_result_free(&r);
    g.more = ok && more;
    if (script_change_count() != changes) { // the line changed the scene
        app->modified = true;
        app_update_title(app);
    }
    return ok;
}

static int input_callback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        int back = g.hist_back + (data->EventKey == ImGuiKey_UpArrow ? 1 : -1);
        if (back < 0) back = 0;
        if (back > console_history_count()) back = console_history_count();
        if (back != g.hist_back) {
            g.hist_back = back;
            const char* h = back ? console_history(back) : "";
            ImGuiInputTextCallbackData_DeleteChars(data, 0, data->BufTextLen);
            ImGuiInputTextCallbackData_InsertChars(data, 0, h ? h : "", NULL);
        }
    } else if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
        int ws = py_word_start(data->Buf, data->CursorPos);
        char word[256], cands[4096];
        int n = data->CursorPos - ws;
        if (n <= 0 || n >= (int)sizeof word) return 0;
        memcpy(word, data->Buf + ws, (size_t)n);
        word[n] = '\0';
        char err[300];
        if (!script_loaded() && !script_init(err, sizeof err)) return 0;
        OpContext c;
        ui_op_context(g.app, &c);
        int count = script_complete(&c, word, cands, sizeof cands);
        if (count == 0) return 0;
        // what every candidate starts with goes in; several are listed
        size_t common = strcspn(cands, "\n");
        for (const char* p = cands; p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
            size_t k = 0;
            while (k < common && p[k] && p[k] != '\n' && p[k] == cands[k]) k++;
            common = k;
        }
        if (common > (size_t)n) {
            ImGuiInputTextCallbackData_DeleteChars(data, ws, n);
            ImGuiInputTextCallbackData_InsertChars(data, ws, cands, cands + common);
        }
        if (count > 1) console_add(CONSOLE_INFO, cands, false);
    }
    return 0;
}

void ui_draw_console(App* app, float x, float y, float w, float h) {
    if (!ui_area_begin(TR("Console Python"), "pyconsole", x, y, w, h, AREA_WINDOW | ImGuiWindowFlags_NoScrollbar)) {
        ui_area_end();
        return;
    }
    float sc = app->ui_scale;
    g.app = app;
    ui_area_header(app, TR("Console Python"));
    char why[300] = "";
    bool usable = script_loaded() || script_available(why, sizeof why);
    if (!g.greeted) {
        g.greeted = true;
        console_add(CONSOLE_INFO, usable ? TR("Console Python: o módulo tlender já está aqui (tlender.ops, tlender.data). Tab completa, as setas trazem o histórico.") : why, false);
    }
    if (ui_button(TR("Limpar"), ICON_TRASH, 0)) console_clear();
    igSameLine(0.0f, 4.0f * sc);
    if (ui_button(TR("Reiniciar"), ICON_REFRESH, 0)) {
        script_console_reset();
        g.more = false;
        console_add(CONSOLE_INFO, TR("Console reiniciado: as variáveis de antes foram esquecidas."), false);
    }
    ui_tooltip(TR("Esquece as variáveis criadas no console"), -1);
    igSameLine(0.0f, 12.0f * sc);
    if (script_loaded()) igTextDisabled("Python %s", script_python_version());
    else if (!usable) igTextColored(V4(1.0f, 0.6f, 0.4f, 1.0f), "%s", TR("Sem Python"));

    float line_h = igGetTextLineHeight();
    float input_h = igGetFrameHeightWithSpacing();
    igBeginChild_Str("##conlog", V2(0, -input_h), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    int count = console_line_count();
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c origin = igGetCursorScreenPos();
    float scroll_y = igGetScrollY(), view_h = igGetWindowSize().y;
    int first = (int)(scroll_y / line_h) - 1, last = (int)((scroll_y + view_h) / line_h) + 1;
    if (first < 0) first = 0;
    if (last > count) last = count;
    float prompt_w = igCalcTextSize(">>> ", NULL, false, -1.0f).x, widest = 0;
    ImU32 col_text = igGetColorU32_Col(ImGuiCol_Text, 1.0f), col_dim = igGetColorU32_Col(ImGuiCol_TextDisabled, 1.0f);
    for (int i = first; i < last; i++) {
        const ConsoleLine* l = console_line(i);
        float ly = origin.y + (float)i * line_h;
        float lw = igCalcTextSize(l->text, NULL, false, -1.0f).x;
        if (l->kind == CONSOLE_INPUT) {
            ImDrawList_AddText_Vec2(dl, V2(origin.x, ly), col_dim, l->more ? "... " : ">>> ", NULL);
            int state = PYS_STATE_NONE;
            ui_py_draw_line(dl, origin.x + prompt_w, ly, l->text, (int)strlen(l->text), &state);
            lw += prompt_w;
        } else {
            ImU32 col = l->kind == CONSOLE_ERROR ? COL32(240, 110, 96, 255) : l->kind == CONSOLE_INFO ? col_dim : col_text;
            ImDrawList_AddText_Vec2(dl, V2(origin.x, ly), col, l->text, NULL);
        }
        if (lw > widest) widest = lw;
    }
    igDummy(V2(widest, (float)count * line_h)); // the room of every line (only the ones in view are drawn)
    if (g.seen != console_revision()) { // something new: down to the end
        g.seen = console_revision();
        igSetScrollY_Float((float)count * line_h);
    }
    igEndChild();

    igAlignTextToFramePadding();
    igTextDisabled("%s", g.more ? "..." : ">>>");
    igSameLine(0.0f, 6.0f * sc);
    igSetNextItemWidth(-1.0f);
    if (g.focus) {
        igSetKeyboardFocusHere(0);
        g.focus = false;
    }
    igBeginDisabled(!usable);
    if (igInputText("##conin", g.input, sizeof g.input,
                    ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackCompletion,
                    input_callback, NULL)) {
        char line[1024];
        snprintf(line, sizeof line, "%s", g.input);
        g.input[0] = '\0';
        g.hist_back = 0;
        ui_console_run(app, line);
        g.focus = true; // Enter takes the keyboard away: back to the line
    }
    igEndDisabled();
    ui_area_end();
}
