// The Text Editor (ED_TEXT, plan item M1c): the scripts open in the program (text_doc.h), edited with the colors of
// Python's syntax, line numbers, automatic indentation and completion, and run with Alt+P (their output goes to the
// Python Console).
//
// The field that takes the typing is ImGui's multi-line input, as tall and wide as the whole text and with its own
// text transparent: this editor scrolls it and draws the colored text over it, line by line. The shortcuts are the
// field's own (as Ctrl+C in any text field), not keymap actions: Alt+N new, Alt+O open, Alt+S save, Alt+P run,
// Ctrl+Space complete.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "console_log.h"
#include "extension.h"
#include "op_registry.h"
#include "platform.h"
#include "py_syntax.h"
#include "script.h"
#include "text_doc.h"
#include "ui.h"

static const ImGuiWindowFlags AREA_WINDOW = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus;

static struct {
    // the lines of the text being shown: where each starts and the syntax state it starts in
    int slot;
    unsigned revision;
    int* line_start;
    unsigned char* line_state;
    int line_count, line_cap;
    float text_w; // the widest line, in pixels
    // the caret, as the field reported it last
    int cursor, cursor_prev;
    int text_len_prev;
    // waiting for the field's callback
    char insert[256];
    int replace_from; // the insert replaces from this byte to the caret; -1: plain insert
    // completion popup
    char candidates[4096];
    int candidate_count;
    int word_start;
    bool open_popup;
    bool focus_field;
    int error_line; // line of the last script error (1-based), 0: none
    int error_slot;
} g = { .slot = -1, .replace_from = -1 };

uint32_t ui_py_color(int kind) {
    const ImVec4_c* bg = igGetStyleColorVec4(ImGuiCol_WindowBg);
    bool dark = bg->x * 0.3f + bg->y * 0.6f + bg->z * 0.1f < 0.5f;
    switch (kind) {
    case PYS_KEYWORD: return dark ? COL32(232, 142, 86, 255) : COL32(170, 70, 10, 255);
    case PYS_BUILTIN: return dark ? COL32(126, 190, 232, 255) : COL32(20, 100, 160, 255);
    case PYS_STRING: return dark ? COL32(160, 208, 132, 255) : COL32(40, 120, 30, 255);
    case PYS_NUMBER: return dark ? COL32(200, 160, 232, 255) : COL32(110, 50, 160, 255);
    case PYS_COMMENT: return dark ? COL32(128, 136, 144, 255) : COL32(110, 116, 122, 255);
    case PYS_DEFNAME: return dark ? COL32(236, 208, 120, 255) : COL32(130, 96, 0, 255);
    case PYS_DECORATOR: return dark ? COL32(220, 150, 200, 255) : COL32(150, 50, 120, 255);
    default: return igGetColorU32_Col(ImGuiCol_Text, 1.0f);
    }
}

// One line of Python drawn with its colors at (x, y); *state as py_syntax_line takes it.
void ui_py_draw_line(ImDrawList* dl, float x, float y, const char* line, int len, int* state) {
    PySpan spans[96];
    int n = py_syntax_line(line, len, state, spans, 96);
    for (int i = 0; i < n; i++) {
        const char* b = line + spans[i].start;
        const char* e = b + spans[i].len;
        ImDrawList_AddText_Vec2(dl, V2(x, y), ui_py_color(spans[i].kind), b, e);
        x += igCalcTextSize(b, e, false, -1.0f).x;
    }
}

static void lines_update(const TextDoc* d, int slot) {
    if (g.slot == slot && g.revision == d->revision && g.line_count) return;
    int count = text_doc_line_count(d);
    if (count > g.line_cap) {
        int cap = count + 256;
        int* ls = realloc(g.line_start, sizeof *ls * (size_t)(cap + 1));
        unsigned char* st = realloc(g.line_state, (size_t)cap + 1);
        if (ls) g.line_start = ls;
        if (st) g.line_state = st;
        if (!ls || !st) {
            g.line_count = 0;
            return;
        }
        g.line_cap = cap;
    }
    int state = PYS_STATE_NONE, line = 0, start = 0;
    PySpan spans[96];
    for (int i = 0;; i++) {
        if (i == (int)d->len || d->buf[i] == '\n') {
            g.line_start[line] = start;
            g.line_state[line] = (unsigned char)state;
            py_syntax_line(d->buf + start, i - start, &state, spans, 96);
            line++;
            start = i + 1;
            if (i == (int)d->len) break;
        }
    }
    g.line_start[line] = (int)d->len + 1;
    g.line_count = line;
    g.text_w = d->len ? igCalcTextSize(d->buf, d->buf + d->len, false, -1.0f).x : 0.0f;
    g.slot = slot;
    g.revision = d->revision;
}

static int field_callback(ImGuiInputTextCallbackData* data) {
    TextDoc* d = data->UserData;
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        if (text_doc_reserve(d, (size_t)data->BufSize + 1)) data->Buf = d->buf;
        return 0;
    }
    if (g.insert[0]) { // a completion, chosen while the field was typing
        if (g.replace_from >= 0 && g.replace_from <= data->CursorPos) {
            int from = g.replace_from;
            ImGuiInputTextCallbackData_DeleteChars(data, from, data->CursorPos - from);
            data->CursorPos = from;
        }
        ImGuiInputTextCallbackData_InsertChars(data, data->CursorPos, g.insert, NULL);
        g.insert[0] = '\0';
        g.replace_from = -1;
    }
    int pos = data->CursorPos;
    bool typed = data->BufTextLen == g.text_len_prev + 1 && pos == g.cursor + 1 && pos > 0;
    if (typed && data->Buf[pos - 1] == '\t') { // a tab is four spaces
        ImGuiInputTextCallbackData_DeleteChars(data, pos - 1, 1);
        ImGuiInputTextCallbackData_InsertChars(data, pos - 1, "    ", NULL);
    } else if (typed && data->Buf[pos - 1] == '\n') { // a new line starts under the one before, deeper after a colon
        int b = pos - 1, e = pos - 1;
        while (b > 0 && data->Buf[b - 1] != '\n') b--;
        char indent[128];
        int n = 0;
        while (b + n < e && n < 100 && (data->Buf[b + n] == ' ' || data->Buf[b + n] == '\t')) {
            indent[n] = data->Buf[b + n];
            n++;
        }
        int last = e;
        while (last > b && data->Buf[last - 1] == ' ') last--;
        if (last > b && data->Buf[last - 1] == ':')
            for (int k = 0; k < 4; k++) indent[n++] = ' ';
        indent[n] = '\0';
        if (n) ImGuiInputTextCallbackData_InsertChars(data, pos, indent, NULL);
    }
    g.cursor = data->CursorPos;
    g.text_len_prev = data->BufTextLen;
    return 0;
}

// The script's output goes to the Console; an error also marks its line here.
static void report_run(App* app, int r, int slot) {
    const TextDoc* d = text_doc_at(slot);
    const char* out = script_last_output();
    char head[200];
    snprintf(head, sizeof head, TR("Executar: %s"), d ? d->name : "");
    console_add(CONSOLE_INFO, head, false);
    g.error_line = 0;
    if (r == OP_REFUSED) {
        console_add(CONSOLE_ERROR, out[0] ? out : ui_op_answer(), false);
        // the last "line N" of the traceback that is in this text
        char key[1200];
        snprintf(key, sizeof key, "File \"%s\", line ", d ? (d->path[0] ? d->path : d->name) : "");
        const char* at = NULL;
        for (const char* q = strstr(out, key); q; q = strstr(q + 1, key)) at = q;
        if (at) {
            g.error_line = atoi(at + strlen(key));
            g.error_slot = slot;
        }
        app_set_status(app, TR("Erro no script: %s"), ui_op_answer());
    } else {
        if (out[0]) console_add(CONSOLE_OUTPUT, out, false);
        app_set_status(app, TR("Script executado: %s"), d ? d->name : "");
    }
}

void ui_text_run(App* app) {
    int slot = text_doc_active();
    if (slot < 0) return;
    int r = ui_op_run(app, "text.run", 't');
    report_run(app, r, slot);
}

// The examples that come with the program, opened as copies: saving asks where, and the program's files stay as shipped.
static void examples_button(void) {
    static char dir[1100], names[SCRIPT_EXAMPLES_MAX][96];
    static int count;
    if (ui_button(TR("Exemplos"), ICON_NONE, 0)) {
        count = script_examples_dir(dir, sizeof dir) ? script_examples_list(dir, names, SCRIPT_EXAMPLES_MAX) : 0;
        igOpenPopup_Str("##textexamples", 0);
    }
    ui_tooltip(TR("Scripts de exemplo que vêm com o Tlender: abrem como cópia"), -1);
    if (igBeginPopup("##textexamples", 0)) {
        if (!count) igTextDisabled("%s", TR("Os exemplos não foram encontrados."));
        for (int i = 0; i < count; i++)
            if (igSelectable_Bool(names[i], false, 0, V2(0, 0))) {
                char path[1200], err[400];
                snprintf(path, sizeof path, "%s/%s", dir, names[i]);
                int slot = text_doc_open(path, err, sizeof err);
                TextDoc* d = slot >= 0 ? text_doc_at(slot) : NULL;
                if (d) {
                    d->path[0] = '\0';
                    d->dirty = true;
                }
            }
        igEndPopup();
    }
}

static void text_open_dialog(App* app) {
    char path[1024] = "";
    if (!platform_file_dialog_ext(app->window, false, TR("Scripts em Python"), "py;txt", path, sizeof path)) return;
    char err[400];
    if (text_doc_open(path, err, sizeof err) < 0) app_set_status(app, "%s", err);
}

static void text_save(App* app, bool save_as) {
    int slot = text_doc_active();
    TextDoc* d = text_doc_at(slot);
    if (!d) return;
    char path[1024];
    snprintf(path, sizeof path, "%s", d->path);
    if (save_as || !path[0]) {
        if (!path[0]) snprintf(path, sizeof path, "%s.py", d->name);
        if (!platform_file_dialog_ext(app->window, true, TR("Scripts em Python"), "py;txt", path, sizeof path)) return;
    }
    char err[400];
    if (text_doc_save(slot, path, err, sizeof err)) app_set_status(app, TR("Salvo: %s"), d->path);
    else app_set_status(app, "%s", err);
}

// What can come after the word before the caret: one candidate goes in at once, several open the list.
static void complete(App* app, TextDoc* d) {
    int cur = g.cursor > (int)d->len ? (int)d->len : g.cursor;
    int ws = py_word_start(d->buf, cur);
    char word[256];
    int n = cur - ws;
    if (n <= 0 || n >= (int)sizeof word) return;
    memcpy(word, d->buf + ws, (size_t)n);
    word[n] = '\0';
    char err[300];
    if (!script_loaded() && !script_init(err, sizeof err)) {
        app_set_status(app, "%s", err);
        return;
    }
    OpContext c;
    ui_op_context(app, &c);
    g.candidate_count = script_complete(&c, word, g.candidates, sizeof g.candidates);
    g.word_start = ws;
    if (g.candidate_count == 1) {
        snprintf(g.insert, sizeof g.insert, "%s", g.candidates);
        g.replace_from = ws;
    } else if (g.candidate_count > 1) g.open_popup = true;
}

static void toolbar(App* app) {
    int active = text_doc_active();
    TextDoc* d = text_doc_at(active);
    float sc = app->ui_scale;
    char label[128];
    snprintf(label, sizeof label, "%s%s", d ? d->name : TR("(nenhum texto)"), d && d->dirty ? " *" : "");
    igSetNextItemWidth(180.0f * sc);
    if (igBeginCombo("##textdoc", label, 0)) {
        for (int i = 0; i < TEXT_DOC_MAX; i++) {
            const TextDoc* t = text_doc_at(i);
            if (!t) continue;
            igPushID_Int(i);
            snprintf(label, sizeof label, "%s%s", t->name, t->dirty ? " *" : "");
            if (igSelectable_Bool(label, i == active, 0, V2(0, 0))) text_doc_set_active(i);
            igPopID();
        }
        igEndCombo();
    }
    igSameLine(0.0f, 6.0f * sc);
    if (ui_button(TR("Novo"), ICON_FILE_NEW, 0)) text_doc_new(NULL);
    ui_tooltip(TR("Novo texto (Alt+N)"), -1);
    igSameLine(0.0f, 4.0f * sc);
    if (ui_button(TR("Abrir"), ICON_FILE_OPEN, 0)) text_open_dialog(app);
    ui_tooltip(TR("Abrir um script do disco (Alt+O)"), -1);
    igSameLine(0.0f, 4.0f * sc);
    examples_button();
    igSameLine(0.0f, 4.0f * sc);
    igBeginDisabled(!d);
    if (ui_button(TR("Salvar"), ICON_FILE_SAVE, 0)) text_save(app, false);
    ui_tooltip(TR("Salvar o texto (Alt+S)"), -1);
    igSameLine(0.0f, 4.0f * sc);
    if (ui_button(TR("Salvar como"), ICON_NONE, 0)) text_save(app, true);
    igSameLine(0.0f, 4.0f * sc);
    if (ui_button(TR("Executar script"), ICON_PLAY, 0)) ui_text_run(app);
    ui_tooltip(TR("Executa o texto como script em Python (Alt+P). O que ele imprimir vai para o Console."), -1);
    igSameLine(0.0f, 4.0f * sc);
    if (ui_button(TR("Fechar"), ICON_CLOSE, 0)) {
        if (d->dirty) igOpenPopup_Str("##textclose", 0);
        else text_doc_close(active);
    }
    igEndDisabled();
    if (igBeginPopup("##textclose", 0)) {
        igTextUnformatted(TR("O texto tem mudanças não salvas."), NULL);
        if (ui_button(TR("Fechar sem salvar"), ICON_NONE, 0)) {
            text_doc_close(active);
            igCloseCurrentPopup();
        }
        igSameLine(0.0f, 6.0f * sc);
        if (ui_button(TR("Cancelar"), ICON_NONE, 0)) igCloseCurrentPopup();
        igEndPopup();
    }
    if (d) {
        int line, col;
        text_doc_line_col(d, (size_t)(g.cursor < 0 ? 0 : g.cursor), &line, &col);
        igSameLine(0.0f, 12.0f * sc);
        igTextDisabled(TR("Linha %d, coluna %d"), line + 1, col + 1);
    }
    char why[300] = "";
    igSameLine(0.0f, 12.0f * sc);
    if (script_loaded()) igTextDisabled("Python %s", script_python_version());
    else if (!script_available(why, sizeof why)) {
        igTextColored(V4(1.0f, 0.6f, 0.4f, 1.0f), "%s", TR("Sem Python"));
        ui_tooltip(why, -1);
    }
}

static void body(App* app, TextDoc* d, int slot) {
    float sc = app->ui_scale;
    lines_update(d, slot);
    const ImGuiStyle* st = igGetStyle();
    float line_h = igGetTextLineHeight();
    char num[16];
    snprintf(num, sizeof num, "%d", g.line_count > 99 ? g.line_count : 99);
    float gutter = igCalcTextSize(num, NULL, false, -1.0f).x + 14.0f * sc;
    igBeginChild_Str("##textbody", V2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    ImVec2_c avail = igGetContentRegionAvail();
    float w = g.text_w + st->FramePadding.x * 2 + 60.0f * sc, h = (float)(g.line_count + 2) * line_h + st->FramePadding.y * 2;
    if (w < avail.x - gutter) w = avail.x - gutter;
    if (h < avail.y) h = avail.y;
    // shortcuts of the editor (the field has the keyboard, or the editor's window has the focus)
    bool focused = igIsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (focused && !igIsPopupOpen_Str("##textcomplete", 0)) {
        if (igIsKeyChordPressed_Nil(ImGuiMod_Alt | ImGuiKey_P)) ui_text_run(app);
        else if (igIsKeyChordPressed_Nil(ImGuiMod_Alt | ImGuiKey_S)) text_save(app, false);
        else if (igIsKeyChordPressed_Nil(ImGuiMod_Alt | ImGuiKey_O)) text_open_dialog(app);
        else if (igIsKeyChordPressed_Nil(ImGuiMod_Alt | ImGuiKey_N)) text_doc_new(NULL);
        else if (igIsKeyChordPressed_Nil(ImGuiMod_Ctrl | ImGuiKey_Space)) complete(app, d);
    }
    d = text_doc_at(text_doc_active()); // a shortcut may have opened another text
    if (!d) {
        igEndChild();
        return;
    }
    slot = text_doc_active();
    lines_update(d, slot);
    igSetCursorPosX(igGetCursorPosX() + gutter);
    if (g.focus_field) {
        igSetKeyboardFocusHere(0);
        g.focus_field = false;
    }
    igPushStyleColor_Vec4(ImGuiCol_Text, V4(0, 0, 0, 0)); // the colored lines are drawn below
    igPushStyleColor_U32(ImGuiCol_InputTextCursor, igGetColorU32_Col(ImGuiCol_Text, 1.0f));
    igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0, 0, 0, 0));
    igPushID_Int(slot);
    // a text without a buffer (tlender-reports issue 126: the field was given none after Run Script) gets one again;
    // when there is no memory for it the field is not drawn this frame
    if (!d->buf) d->cap = 0;
    if (d->len >= d->cap && d->buf) d->len = strlen(d->buf);
    if (!text_doc_reserve(d, d->len + 64) || !d->buf) {
        igPopID();
        igPopStyleColor(3);
        igEndChild();
        return;
    }
    unsigned len_before = (unsigned)d->len;
    bool edited = igInputTextMultiline("##src", d->buf, d->cap, V2(w, h),
                                       ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_CallbackResize |
                                           ImGuiInputTextFlags_CallbackAlways,
                                       field_callback, d);
    bool active = igIsItemActive();
    igPopID();
    igPopStyleColor(3);
    size_t now = strlen(d->buf);
    if (edited || now != len_before) {
        text_doc_touched(d, now);
        if (g.error_slot == slot) g.error_line = 0;
        lines_update(d, slot);
    }
    ImVec2_c min = igGetItemRectMin();
    float tx = min.x + st->FramePadding.x, ty = min.y + st->FramePadding.y;
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c wpos = igGetWindowPos();
    float scroll_y = igGetScrollY(), view_h = igGetWindowSize().y;
    int first = (int)(scroll_y / line_h) - 1, last = (int)((scroll_y + view_h) / line_h) + 1;
    if (first < 0) first = 0;
    if (last > g.line_count) last = g.line_count;
    ImU32 dim = igGetColorU32_Col(ImGuiCol_TextDisabled, 1.0f);
    int cur_line, cur_col;
    text_doc_line_col(d, (size_t)(g.cursor < 0 ? 0 : g.cursor), &cur_line, &cur_col);
    for (int i = first; i < last; i++) {
        float y = ty + (float)i * line_h;
        if (g.error_line == i + 1 && g.error_slot == slot)
            ImDrawList_AddRectFilled(dl, V2(min.x - gutter, y), V2(min.x + w, y + line_h), COL32(200, 60, 50, 70), 0.0f, 0);
        else if (active && i == cur_line)
            ImDrawList_AddRectFilled(dl, V2(min.x, y), V2(min.x + w, y + line_h), igGetColorU32_Col(ImGuiCol_FrameBgHovered, 0.5f), 0.0f, 0);
        snprintf(num, sizeof num, "%d", i + 1);
        float nw = igCalcTextSize(num, NULL, false, -1.0f).x;
        ImDrawList_AddText_Vec2(dl, V2(min.x - 8.0f * sc - nw, y), dim, num, NULL);
        int state = g.line_state[i];
        int b = g.line_start[i], e = g.line_start[i + 1] - 1;
        if (e > b) ui_py_draw_line(dl, tx, y, d->buf + b, e - b, &state);
    }
    // the view follows the caret
    if (active && g.cursor != g.cursor_prev) {
        float cy = st->FramePadding.y + (float)cur_line * line_h;
        if (cy < scroll_y) igSetScrollY_Float(cy);
        else if (cy + line_h * 2 > scroll_y + view_h) igSetScrollY_Float(cy + line_h * 2 - view_h);
        int b = g.line_start[cur_line < g.line_count ? cur_line : 0];
        float cx = gutter + igCalcTextSize(d->buf + b, d->buf + b + cur_col, false, -1.0f).x;
        float scroll_x = igGetScrollX(), view_w = igGetWindowSize().x;
        if (cx - gutter < scroll_x) igSetScrollX_Float(cx - gutter);
        else if (cx + 40.0f * sc > scroll_x + view_w) igSetScrollX_Float(cx + 40.0f * sc - view_w);
        g.cursor_prev = g.cursor;
    }
    // the completion list, under the caret's line
    if (g.open_popup) {
        igSetNextWindowPos(V2(tx + 20.0f * sc, wpos.y + st->FramePadding.y + (float)(cur_line + 1) * line_h - scroll_y + 4.0f * sc), ImGuiCond_Always,
                           V2(0, 0));
        igOpenPopup_Str("##textcomplete", 0);
        g.open_popup = false;
    }
    if (igBeginPopup("##textcomplete", 0)) {
        const char* p = g.candidates;
        for (int i = 0; i < g.candidate_count && *p; i++) {
            const char* e = strchr(p, '\n');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            char item[256];
            snprintf(item, sizeof item, "%.*s", (int)(n < 255 ? n : 255), p);
            if (igSelectable_Bool(item, false, 0, V2(0, 0))) {
                // the field is not typing while the list is open: the text itself gets the word
                int cur = g.cursor > (int)d->len ? (int)d->len : g.cursor;
                int ws = g.word_start <= cur ? g.word_start : cur;
                size_t il = strlen(item), tail = d->len - (size_t)cur;
                if (text_doc_reserve(d, d->len + il + 1)) {
                    memmove(d->buf + ws + il, d->buf + cur, tail + 1);
                    memcpy(d->buf + ws, item, il);
                    text_doc_touched(d, (size_t)ws + il + tail);
                    g.cursor = ws + (int)il;
                }
                g.focus_field = true;
                igCloseCurrentPopup();
            }
            if (!e) break;
            p = e + 1;
        }
        igEndPopup();
    }
    igEndChild();
}

void ui_draw_text_editor(App* app, float x, float y, float w, float h) {
    if (!ui_area_begin(TR("Editor de texto"), "texteditor", x, y, w, h, AREA_WINDOW | ImGuiWindowFlags_NoScrollbar)) {
        ui_area_end();
        return;
    }
    ui_area_header(app, TR("Editor de texto"));
    toolbar(app);
    int slot = text_doc_active();
    TextDoc* d = text_doc_at(slot);
    if (!d) {
        igSpacing();
        igTextDisabled(TR("Nenhum texto aberto. Novo (Alt+N) cria um; Abrir (Alt+O) traz um script do disco."));
        if (igIsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
            if (igIsKeyChordPressed_Nil(ImGuiMod_Alt | ImGuiKey_N)) text_doc_new(NULL);
            else if (igIsKeyChordPressed_Nil(ImGuiMod_Alt | ImGuiKey_O)) text_open_dialog(app);
        }
    } else body(app, d, slot);
    ui_area_end();
}
