// Scripts in the interface (script.h): the Scripts menu of the top bar and the Scripts tab of the 3D view's side
// panel, both shown only when a script added something to them, and the handlers the program fires (file opened,
// file saved, frame changed).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crashlog.h"
#include "data_api.h"
#include "op_registry.h"
#include "script.h"
#include "ui.h"

static void report(App* app, bool ok, ScriptResult* r) {
    if (!ok) app_set_status(app, TR("Erro no script: %s"), r->error);
    if (r->output && r->output[0]) tl_log_action("script: %s", ok ? "ok" : r->error);
    script_result_free(r);
}

void app_script_event(App* app, const char* name) {
    if (!script_loaded()) return; // no script ran: nobody is listening
    OpContext c;
    ui_op_context(app, &c);
    ScriptResult r;
    bool ok = script_event(&c, name, &r);
    report(app, ok, &r);
}

void ui_script_tick(App* app) {
    static int last_frame = -1;
    static const Scene* last_scene;
    // the extensions that are on, once, on the first frame: not in the in-app tests (their runs must not depend on the
    // user's extensions) nor after a start that closed early
    static bool started;
    if (!started) {
        started = true;
        const char* smoke = getenv("TLENDER_SMOKE");
        if (!(smoke && smoke[0]) && !app->safe_start) app_extensions_start(app);
    }
    if (!script_loaded()) return;
    int f = app->scene.frame_current;
    if (last_scene == &app->scene && f == last_frame) return;
    bool first = last_frame < 0;
    last_frame = f;
    last_scene = &app->scene;
    if (!first) app_script_event(app, "frame_change");
}

void ui_script_menu(App* app) {
    int n = script_menu_count();
    if (n == 0 || !igBeginMenu(TR("Scripts"), true)) return;
    for (int i = 0; i < n; i++) {
        igPushID_Int(i);
        if (igMenuItem_Bool(script_menu_label(i), NULL, false, true)) {
            OpContext c;
            ui_op_context(app, &c);
            ScriptResult r;
            bool ok = script_menu_invoke(&c, i, &r);
            report(app, ok, &r);
        }
        igPopID();
    }
    igEndMenu();
}

bool ui_script_has_panels(void) { return script_panel_count() > 0; }

// A property row: the value read by its path, changed through the data.set operator (one undo step per change).
static void prop_row(App* app, const ScriptRow* row) {
    DataValue v;
    char err[160] = "";
    if (!data_get(&app->scene, row->text, &v, err, sizeof err)) {
        igTextDisabled("%s: %s", row->label, err);
        return;
    }
    char line[420], val[200] = "";
    bool changed = false;
    if (v.type == 'b') {
        bool on = v.num[0] != 0;
        if (igCheckbox(row->label, &on)) {
            snprintf(val, sizeof val, "%s", on ? "true" : "false");
            changed = true;
        }
    } else if (v.type == 'n') {
        float f = (float)v.num[0];
        if (igInputFloat(row->label, &f, 0.0f, 0.0f, "%.4g", ImGuiInputTextFlags_EnterReturnsTrue)) {
            snprintf(val, sizeof val, "%.9g", f);
            changed = true;
        }
    } else if (v.type == 'v' && v.n == 3) {
        float f[3] = { (float)v.num[0], (float)v.num[1], (float)v.num[2] };
        if (igInputFloat3(row->label, f, "%.4g", ImGuiInputTextFlags_EnterReturnsTrue)) {
            snprintf(val, sizeof val, "\"(%.9g, %.9g, %.9g)\"", f[0], f[1], f[2]);
            changed = true;
        }
    } else {
        char text[200];
        data_format(&v, text, sizeof text);
        igText("%s: %s", row->label, text);
    }
    if (changed) {
        snprintf(line, sizeof line, "data.set path=\"%s\" value=%s", row->text, val);
        ui_op_run(app, line, 'p');
    }
}

// A slider over a number of the scene: the value is written when the drag ends (one undo step per change).
static void slider_row(App* app, const ScriptRow* row) {
    static ImGuiID held_id;
    static float held;
    DataValue v;
    char err[160] = "";
    if (!(row->max > row->min) || !data_get(&app->scene, row->text, &v, err, sizeof err) || v.type != 'n') {
        prop_row(app, row);
        return;
    }
    ImGuiID id = igGetID_Str(row->label);
    float f = held_id == id ? held : (float)v.num[0];
    if (igSliderFloat(row->label, &f, (float)row->min, (float)row->max, "%.4g", 0)) {
        held_id = id;
        held = f;
    }
    if (igIsItemDeactivatedAfterEdit()) {
        char line[420];
        snprintf(line, sizeof line, "data.set path=\"%s\" value=%.9g", row->text, f);
        ui_op_run(app, line, 'p');
    }
    if (held_id == id && !igIsItemActive()) held_id = 0;
}

// A field of the panel's own: what is written stays in the panel, for the script to read.
static void field_row(int panel, int index, const ScriptRow* row) {
    switch (row->kind) {
    case SCRIPT_ROW_NUMBER: {
        double v = row->number;
        if (igInputDouble(row->label, &v, 0.0, 0.0, "%.6g", 0)) script_panel_set_value(panel, index, v, NULL);
        break;
    }
    case SCRIPT_ROW_BOOL: {
        bool on = row->number != 0;
        if (igCheckbox(row->label, &on)) script_panel_set_value(panel, index, on, NULL);
        break;
    }
    case SCRIPT_ROW_TEXT: {
        char text[sizeof row->value];
        snprintf(text, sizeof text, "%s", row->value);
        if (igInputText(row->label, text, sizeof text, 0, NULL, NULL)) script_panel_set_value(panel, index, 0, text);
        break;
    }
    default:
        if (igBeginCombo(row->label, row->value, 0)) {
            const char* o = row->options;
            for (int i = 0; *o; i++) {
                const char* e = strchr(o, '\n');
                int n = e ? (int)(e - o) : (int)strlen(o);
                char name[200];
                snprintf(name, sizeof name, "%.*s", n, o);
                igPushID_Int(i);
                if (igSelectable_Bool(name, i == (int)row->number, 0, V2(0, 0))) script_panel_set_value(panel, index, i, NULL);
                igPopID();
                o += n + (e ? 1 : 0);
            }
            igEndCombo();
        }
        break;
    }
}

void ui_script_sidebar_body(App* app) {
    for (int p = 0; p < script_panel_count(); p++) {
        const ScriptPanel* pn = script_panel(p);
        int id = pn->id;
        igPushID_Int(id);
        if (igCollapsingHeader_TreeNodeFlags(pn->title, ImGuiTreeNodeFlags_DefaultOpen)) {
            float width = 0.0f;
            int line_items = 1;
            // a button may change the panels (a script fills or removes them): looked up again every row
            for (int i = 0; (pn = script_panel(p)) != NULL && pn->id == id && i < pn->row_count; i++) {
                const ScriptRow* row = &pn->rows[i];
                if (!row->same_line) { // the width of each row of the line that starts here
                    line_items = 1;
                    while (i + line_items < pn->row_count && pn->rows[i + line_items].same_line) line_items++;
                    float gap = igGetStyle()->ItemSpacing.x;
                    width = (igGetContentRegionAvail().x - gap * (float)(line_items - 1)) / (float)line_items;
                } else igSameLine(0.0f, -1.0f);
                float button_w = line_items > 1 ? width : -1.0f;
                if (line_items > 1) igPushItemWidth(width * 0.55f);
                igPushID_Int(i);
                switch (row->kind) {
                case SCRIPT_ROW_OPERATOR:
                    if (ui_button(row->label, ICON_NONE, button_w)) ui_op_run(app, row->text, 'p');
                    break;
                case SCRIPT_ROW_PROP: prop_row(app, row); break;
                case SCRIPT_ROW_SLIDER: slider_row(app, row); break;
                case SCRIPT_ROW_SEPARATOR: igSeparator(); break;
                case SCRIPT_ROW_NUMBER:
                case SCRIPT_ROW_BOOL:
                case SCRIPT_ROW_TEXT:
                case SCRIPT_ROW_CHOICE: field_row(p, i, row); break;
                case SCRIPT_ROW_BUTTON:
                    if (ui_button(row->label, ICON_NONE, button_w)) {
                        OpContext c;
                        ui_op_context(app, &c);
                        ScriptResult r;
                        bool ok = script_callback(&c, row->callback, &r);
                        report(app, ok, &r);
                    }
                    break;
                default:
                    if (line_items > 1) igTextUnformatted(row->label, NULL);
                    else igTextWrapped("%s", row->label);
                    break;
                }
                igPopID();
                if (line_items > 1) igPopItemWidth();
            }
        }
        igPopID();
    }
}
