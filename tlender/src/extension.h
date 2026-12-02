// Extensions (plan item F4): Python scripts that install from the interface (Preferences > Extensions) as a .zip or a
// folder with a manifest, and can be turned on, turned off and removed.
//
// The manifest, "tlender_extension.json" at the root of the package (a zip may hold everything in one folder):
//   { "name": "My Tool", "version": "1.0", "author": "Someone",        required
//     "description": "...", "id": "my_tool", "main": "main.py" }      optional
// id: lower case letters, digits, '_' and '-' (made from the name when missing): the folder it is installed in.
// main: the script run when the extension is on, a relative .py path inside the package. If it defines unregister(),
// that is called when the extension is turned off.
//
// The safety rules, which every caller keeps:
//   - installing never runs code: it checks, copies and leaves the extension off;
//   - only extension_enable turns one on, and only the interface calls it, after the user accepted the warning (no
//     operator, script, MCP tool or file reaches it: opening a .tlend never turns an extension on);
//   - a package is refused whole when a path could land outside its folder, when it has links, or over the limits;
//   - nothing is downloaded.
// What is on is kept in <root>/enabled.txt, outside the extensions' folders (a package can't turn itself on).
//
// Pure (no ImGui). Main thread only.
#pragma once
#include <stdbool.h>
#include <stddef.h>

struct OpContext;

#define EXTENSION_MANIFEST "tlender_extension.json"
#define EXTENSION_MAX 64
#define EXTENSION_ZIP_MAX (24u << 20)      // the .zip file itself
#define EXTENSION_FILES_MAX 500            // files and folders of a package
#define EXTENSION_FILE_MAX (16u << 20)     // one file, unpacked
#define EXTENSION_TOTAL_MAX (48u << 20)    // all of them, unpacked
#define EXTENSION_MANIFEST_MAX (64u << 10) // the manifest
#define EXTENSION_REL_MAX 160              // a relative path inside the package, in bytes
#define EXTENSION_DEPTH_MAX 8              // folders deep

typedef struct ExtensionInfo {
    char id[49];
    char name[96];
    char version[32];
    char author[96];
    char description[240];
    char main[EXTENSION_REL_MAX];
    bool enabled;    // the user turned it on (it runs when the program opens)
    bool running;    // its code is loaded in this session
    char error[400]; // why it could not be loaded, "" when it could
} ExtensionInfo;

// The folder the extensions are installed in. NULL or "" goes back to <settings folder>/extensions (the tests set
// their own). Forgets the list read before and what ran in this session (not what Python still has loaded).
void extension_set_root(const char* dir);
bool extension_root(char* out, size_t cap);

// Reads the installed extensions again (keeping what runs in this session). Returns how many.
int extension_refresh(void);
int extension_count(void);
const ExtensionInfo* extension_at(int index); // sorted by name; NULL out of range
int extension_find(const char* id);           // -1 when not installed

// A path inside a package that is safe to create: relative, '/' separated, no "." or ".." parts, no drive or ':', no
// control or reserved characters, no part ending in '.' or ' ', no device names of Windows (CON, NUL, COM1...).
bool extension_path_safe(const char* rel);

// A .zip or a folder into <root>/<id>, off. Runs nothing. Replaces an installed one of the same id (which stays off),
// unless it is running (turn it off first). id_out (optional) gets the id. False and why.
bool extension_install(const char* path, char* id_out, size_t id_cap, char* err, size_t err_cap);
// Turns it off (when running) and deletes its folder. A link inside is removed, never followed.
bool extension_remove(struct OpContext* c, const char* id, char* err, size_t err_cap);
// RUNS THE EXTENSION'S CODE, with the user's access to this computer: call it only after the user accepted that
// warning. Stays off when it fails (without Python, or its script raised).
bool extension_enable(struct OpContext* c, const char* id, char* err, size_t err_cap);
// Calls its unregister() and takes away its menus, panels and handlers. It is off even when unregister() raises (then
// false and why).
bool extension_disable(struct OpContext* c, const char* id, char* err, size_t err_cap);
// When the program opens: runs the ones that are on (TLENDER_EXTENSIONS=none: none). Python is not even loaded when
// none is. One that closed the program while loading is turned off. Returns how many run; err gets the first failure.
int extension_load_enabled(struct OpContext* c, char* err, size_t err_cap);

// --- The script examples that come with the program ------------------------------------------------------------------
#define SCRIPT_EXAMPLES_MAX 32
// <program folder>/data/script_examples, or TLENDER_DATA_DIR/script_examples. False when it is not there.
bool script_examples_dir(char* out, size_t cap);
// The .py files of that folder, sorted. Returns how many.
int script_examples_list(const char* dir, char (*names)[96], int max);
