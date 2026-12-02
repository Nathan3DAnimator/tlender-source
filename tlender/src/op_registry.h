// The operator registry (plan items M1a and MI5b): every command of the program callable by name with arguments,
// from one table: the id, the name shown, the arguments, the function, "can it run now?" and the undo step. Who
// calls: the command line, the search, the menus of the interface profiles, the tests, and the scripts when they
// come (M1b).
//   - every keymap action is an operator under its id ("GROUP", "FILE_SAVE"): it runs as if its key were pressed
//     (needs the program's window: the context's run_action);
//   - the operators on the scene's data take arguments and run at once, with or without a window:
//       object.add type=cube x=1    object.translate x=2 z=0.5    object.apply what=all    data.set path=... value=...
// An operator that changes something gets one undo step (the context's undo_push), so a call by name is undone like a
// click. Pure (no ImGui).
#pragma once
#include <stdbool.h>
#include <stddef.h>

struct Scene;
struct View3D;

#define OP_ARGS_MAX 8
typedef struct OpArgDef {
    const char* name;
    char type;       // 'n' number, 'b' true / false, 's' text
    const char* def; // the default as text; NULL: the argument is required
} OpArgDef;

typedef struct OpArgs {
    int count;
    const char* name[OP_ARGS_MAX];
    char value[OP_ARGS_MAX][160];
} OpArgs;
double op_arg_num(const OpArgs* a, const char* name, double def);
bool op_arg_bool(const OpArgs* a, const char* name, bool def);
const char* op_arg_text(const OpArgs* a, const char* name, const char* def);

typedef struct OpContext {
    struct Scene* scene;
    void* app;                                          // the program (NULL without a window: the tests)
    bool (*run_action)(void* app, int action);          // a keymap action as if its key were pressed
    bool (*action_ok)(void* app, int action);           // it can run now (its editor and mode)
    void (*undo_push)(void* app, const char* label);    // one undo step
    char message[240];                                  // what the operator answered (a value read, a count)
    // The program's own say on the operators that change the scene's data (NULL without a window: always allowed):
    bool (*data_ok)(void* app);                         // they may run now (Object Mode, nothing being dragged)
    bool (*delete_selected)(void* app);                 // deleting goes through the program (it frees what it drew)
    // Files (file.save, file.open): the view saved with the scene (NULL: a default one) and the program's own way of
    // opening a file (NULL without a window: the scene is replaced on the spot).
    const struct View3D* view;
    bool (*open_path)(void* app, const char* path);
} OpContext;

enum { OP_DONE = 1, OP_NOTHING = 0, OP_REFUSED = -1, OP_UNKNOWN = -2, OP_BAD_ARGS = -3 };

struct OpDef;
typedef int (*OpExec)(OpContext* c, const struct OpDef* def, const OpArgs* args); // OP_DONE, OP_NOTHING or OP_REFUSED
typedef bool (*OpPoll)(const OpContext* c, const struct OpDef* def);
typedef struct OpDef {
    const char* id;       // stable: what profiles, scripts and the history say
    const char* label;    // msgid of the name shown; NULL: the keymap action's own
    OpExec exec;
    OpPoll poll;          // NULL: always
    const OpArgDef* args;
    int arg_count;
    const char* undo;     // msgid of the undo step after OP_DONE; NULL: none (it changes no data, or pushes its own)
    int action;           // the keymap action it wraps, -1
} OpDef;

// The keymap actions called by name wait in order behind the program's one pending slot (App.inject_action, -1 free):
// two in the same script or run_operator call both run, one per frame.
#define OP_ACTION_QUEUE_MAX 64
typedef struct OpActionQueue {
    int items[OP_ACTION_QUEUE_MAX];
    int count;
} OpActionQueue;
// Into the slot when it is free and nothing waits (*slotted true), else behind the others. False when full.
bool op_action_post(OpActionQueue* q, int* slot, int action, bool* slotted);
// Each frame: a free slot takes the oldest waiting action. True when it did.
bool op_action_feed(OpActionQueue* q, int* slot);

int op_count(void);
const OpDef* op_at(int index);
const OpDef* op_find(const char* id);  // any case
const char* op_label(const OpDef* def); // in the interface's language
// The material operators of the Hypershade tab (op_material.c, MI19): the search lists them only in a profile with that tab.
bool op_material_is(const char* id);
// One more operator (a script's, an extension's). False when the id is taken or the table is full.
bool op_register(const OpDef* def);

// "name=value name2=\"two words\"" into the operator's arguments, the defaults filled in. False (why in err) at an
// unknown name, a missing required argument or a value of the wrong kind.
bool op_args_parse(const OpDef* def, const char* text, OpArgs* out, char* err, size_t err_cap);
bool op_can_run(const OpContext* c, const char* id);
// Runs the operator. OP_DONE (changed something: one undo step), OP_NOTHING, OP_REFUSED (it can't run now),
// OP_UNKNOWN (no such id), OP_BAD_ARGS. err says why when negative.
int op_call(OpContext* c, const char* id, const char* args_text, char* err, size_t err_cap);
// "id name=value ..." in one line (the command line, a script's line).
int op_call_line(OpContext* c, const char* line, char* err, size_t err_cap);
