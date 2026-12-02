// Scripts in Python (plan item M1b). The interpreter is optional: Tlender looks for a Python 3.10+ already installed
// on the machine and loads its DLL at run time (nothing is linked and nothing of Python goes in the package). Without
// it the program opens and works as always, and the script operators say why they can't run.
//
// A script sees the module "tlender":
//   tlender.ops.object.add(type="cube", x=1)     every operator of the registry (op_registry.h), by name
//   tlender.ops.call("GROUP")                    a line as the command line takes it
//   tlender.data.objects["Cube"].location        the Data API (data_api.h): read, and written by assignment
//   tlender.handlers.frame_change.append(fn)     also load_post and save_post
//   tlender.ui.menu_add("Name", fn)              an item in the Scripts menu
//   tlender.ui.panel("Title").label("...").operator("object.add type=cube", "Cube").prop("scene.fps").button("Go", fn)
//     also .separator(), .same_line() (the next row beside the last one), .slider(path, min, max, text), and fields
//     whose value the panel keeps and the script reads with .value(key) (.set_value(key, v) writes it):
//     .number(key, text, default, min, max), .checkbox(key, text, default), .text_field(key, text, default),
//     .choice(key, text, options, default)
//   tlender.ui.language()                        "pt_BR", "en_US" or "es": the interface's, for the script's own texts
// A script's error (or an endless loop: Esc held, or the time limit) ends the script, never the program: the
// traceback comes back as text.
//
// Only the main thread runs scripts. Pure (no ImGui).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct OpContext;

// Where Python was found (no DLL is loaded by asking). False and why: none installed, too old, turned off
// (TLENDER_PYTHON=none), or this system has no support yet. TLENDER_PYTHON=<folder> picks an installation.
bool script_available(char* why, size_t cap);
// Loads and starts the interpreter (once; later calls answer the same). False and why.
bool script_init(char* err, size_t cap);
bool script_loaded(void);
const char* script_python_version(void); // "3.12.10", "" before script_init
const char* script_python_dir(void);     // the installation in use, "" when none
void script_shutdown(void);

typedef struct ScriptResult {
    bool ok;          // ran to the end without an exception
    char* output;     // what it printed, and the traceback of an error (UTF-8, malloc: script_result_free); may be NULL
    char error[400];  // the last line of the traceback ("NameError: ..."), or why it didn't start
} ScriptResult;
void script_result_free(ScriptResult* r);

// Runs a script. name is what tracebacks show (a file's path, "<console>"). The operators and the data the script
// reaches are the context's (the program's, or a test's scene).
bool script_run(struct OpContext* c, const char* source, const char* name, ScriptResult* out);
bool script_run_file(struct OpContext* c, const char* path, ScriptResult* out);
// A script running longer than this is interrupted (KeyboardInterrupt). 0 (the default): no limit; in the program,
// holding Esc for a second interrupts it.
void script_set_time_limit(double seconds);

// Handlers: "load_post", "save_post", "frame_change". Nothing happens (and nothing is loaded) while no script ran.
// Returns false when a handler raised (out, when given, has the traceback).
bool script_event(struct OpContext* c, const char* name, ScriptResult* out);

// --- The console and the completion (ui_console.c, ui_text_editor.c) ------------------------------------------------
// One line in a namespace that stays between lines (with "tlender" in it). An expression shows its value. *more:
// the statement is not finished (a block): the next lines continue it and an empty line ends it.
bool script_console(struct OpContext* c, const char* line, ScriptResult* out, bool* more);
void script_console_reset(void); // a new namespace
// What can follow the last word of text ("tlender.ops.obj" -> "tlender.ops.object"): names of the console, attributes,
// operators and data properties, one per line in out. Returns how many (0 without Python: nothing is loaded for it).
int script_complete(struct OpContext* c, const char* text, char* out, size_t cap);
// Operators that changed the scene plus properties written by scripts, since the program started.
int script_change_count(void);

// --- What the scripts added to the interface (drawn by ui_script.c) -------------------------------------------------
enum {
    SCRIPT_ROW_LABEL = 0,
    SCRIPT_ROW_OPERATOR,
    SCRIPT_ROW_PROP,
    SCRIPT_ROW_BUTTON,
    SCRIPT_ROW_SEPARATOR,
    SCRIPT_ROW_SLIDER, // a data property (a number) dragged between min and max
    SCRIPT_ROW_NUMBER, // from here to CHOICE: fields whose value the panel keeps (not the scene: no undo step)
    SCRIPT_ROW_BOOL,
    SCRIPT_ROW_TEXT,
    SCRIPT_ROW_CHOICE,
    SCRIPT_ROW_KIND_COUNT
};
#define SCRIPT_MENU_MAX 64
#define SCRIPT_PANEL_MAX 32
#define SCRIPT_ROW_MAX 64
#define SCRIPT_OWNER_MAX 49 // the id of the extension that added a menu item or a panel; "": a script run by hand
typedef struct ScriptRow {
    int kind;          // SCRIPT_ROW_*
    char label[96];
    char text[200];    // OPERATOR: the operator's line; PROP, SLIDER: the data path; the fields: their key
    char value[200];   // TEXT: what is written; CHOICE: the chosen option
    char options[400]; // CHOICE: one per line
    double number;     // NUMBER: the value; BOOL: 0 or 1; CHOICE: the chosen index
    double min, max;   // SLIDER, NUMBER: the limits (none when max <= min)
    bool same_line;    // drawn beside the row before it
    int callback;      // BUTTON
} ScriptRow;
typedef struct ScriptPanel {
    char title[96];
    char owner[SCRIPT_OWNER_MAX];
    int id; // stays the same while the panel exists (the script's handle; indexes move when others go away)
    ScriptRow rows[SCRIPT_ROW_MAX];
    int row_count;
} ScriptPanel;
int script_menu_count(void);
const char* script_menu_label(int index);
const char* script_menu_owner(int index);
// What the user wrote in a panel's field (NUMBER, BOOL, TEXT, CHOICE): a number is kept inside the limits, a choice
// takes the option's index. False when the row is no field or the index is out of range.
bool script_panel_set_value(int panel, int row, double number, const char* text);
bool script_menu_invoke(struct OpContext* c, int index, ScriptResult* out);
int script_panel_count(void);
const ScriptPanel* script_panel(int index);
bool script_callback(struct OpContext* c, int callback, ScriptResult* out); // a panel's button
uint32_t script_ui_revision(void); // bumped when menus or panels change

// --- Extensions (extension.h decides which run and keeps the rules; these only run and take away) --------------------
// Runs the extension's main script as the module "tlender_ext_<owner>", with its folder in sys.path. The menu items,
// panels, buttons and handlers it adds (now or later, from its own functions) carry its owner. At an error all of them
// go away.
bool script_extension_run(struct OpContext* c, const char* owner, const char* main_path, ScriptResult* out);
// Calls the module's unregister() when it has one, then takes away everything of the owner, its folder in sys.path and
// the modules loaded from it. Everything goes away even when unregister() raises (then false).
bool script_extension_stop(struct OpContext* c, const char* owner, ScriptResult* out);

// The output of the last script, handler or callback that printed something or failed (for the status bar, and the
// console when it comes); "" when none.
const char* script_last_output(void);

void script_register_ops(void); // script.run and script.exec (op_registry.c calls it)
