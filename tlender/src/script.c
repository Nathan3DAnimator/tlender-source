// Scripts in Python (script.h): finds an installed Python, loads its DLL at run time, gives it the module "tlender"
// and runs scripts so that their errors come back as text.
//
// Only functions of Python's stable ABI are used, each found by name in the DLL (no header and no import library of
// Python are needed to build Tlender, and one build works with Python 3.10 and later).
#include "script.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "data_api.h"
#include "i18n.h"
#include "op_registry.h"
#include "platform.h"

// ---------------------------------------------------------------------------
// What the scripts added to the interface
// ---------------------------------------------------------------------------

typedef struct ScriptMenu {
    char label[96];
    char owner[SCRIPT_OWNER_MAX];
    int callback;
} ScriptMenu;

static struct {
    ScriptMenu menus[SCRIPT_MENU_MAX];
    int menu_count;
    ScriptPanel panels[SCRIPT_PANEL_MAX];
    int panel_count;
    uint32_t revision;
    char* last_output;
    char owner[SCRIPT_OWNER_MAX]; // the extension whose code runs now, "" for the others
    int next_panel_id;
} g_ui;

int script_menu_count(void) { return g_ui.menu_count; }
const char* script_menu_label(int i) { return i >= 0 && i < g_ui.menu_count ? g_ui.menus[i].label : ""; }
const char* script_menu_owner(int i) { return i >= 0 && i < g_ui.menu_count ? g_ui.menus[i].owner : ""; }
int script_panel_count(void) { return g_ui.panel_count; }
const ScriptPanel* script_panel(int i) { return i >= 0 && i < g_ui.panel_count ? &g_ui.panels[i] : NULL; }
uint32_t script_ui_revision(void) { return g_ui.revision; }
const char* script_last_output(void) { return g_ui.last_output ? g_ui.last_output : ""; }

// The option at index of a CHOICE's lines into out; false past the last one.
static bool choice_at(const char* options, int index, char* out, size_t cap) {
    const char* p = options;
    for (int i = 0; *p; i++) {
        const char* e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (i == index) {
            snprintf(out, cap, "%.*s", (int)n, p);
            return true;
        }
        p += n + (e ? 1 : 0);
    }
    return false;
}

static bool row_set(ScriptRow* r, double number, const char* text) {
    switch (r->kind) {
    case SCRIPT_ROW_NUMBER:
        if (number != number) return false; // NaN
        if (r->max > r->min) number = number < r->min ? r->min : number > r->max ? r->max : number;
        r->number = number;
        return true;
    case SCRIPT_ROW_BOOL: r->number = number != 0; return true;
    case SCRIPT_ROW_TEXT: snprintf(r->value, sizeof r->value, "%s", text ? text : ""); return true;
    case SCRIPT_ROW_CHOICE: {
        char option[200];
        if (!(number >= 0 && number < 1000) || !choice_at(r->options, (int)number, option, sizeof option)) return false;
        r->number = (int)number;
        snprintf(r->value, sizeof r->value, "%s", option);
        return true;
    }
    default: return false;
    }
}

bool script_panel_set_value(int panel, int row, double number, const char* text) {
    if (panel < 0 || panel >= g_ui.panel_count || row < 0 || row >= g_ui.panels[panel].row_count) return false;
    return row_set(&g_ui.panels[panel].rows[row], number, text);
}

void script_result_free(ScriptResult* r) {
    if (!r) return;
    free(r->output);
    r->output = NULL;
}

static int g_changes; // operators that changed the scene and properties written, by the scripts

static void result_fail(ScriptResult* out, const char* why) {
    if (!out) return;
    out->ok = false;
    out->output = NULL;
    snprintf(out->error, sizeof out->error, "%s", why);
}

// The last line with text: an exception's "Type: message", or the last thing printed.
static void last_line(const char* text, char* out, size_t cap) {
    out[0] = '\0';
    if (!text) return;
    const char* end = text + strlen(text);
    while (end > text && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ')) end--;
    const char* start = end;
    while (start > text && start[-1] != '\n') start--;
    size_t n = (size_t)(end - start);
    if (n >= cap) n = cap - 1;
    memcpy(out, start, n);
    out[n] = '\0';
}

static void keep_output(const char* text) {
    if (!text || !text[0]) return;
    char* copy = malloc(strlen(text) + 1);
    if (!copy) return;
    strcpy(copy, text);
    free(g_ui.last_output);
    g_ui.last_output = copy;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define DriverType TlWinDriverType // winnt.h has an enum value of this name, rig.h a type
#include <windows.h>
#undef DriverType

// ---------------------------------------------------------------------------
// Python's stable ABI, by name
// ---------------------------------------------------------------------------

typedef struct PyObject PyObject;
typedef intptr_t Py_ssize_t;
typedef PyObject* (*PyCFunction)(PyObject* self, PyObject* args);
typedef struct PyMethodDef {
    const char* ml_name;
    PyCFunction ml_meth;
    int ml_flags;
    const char* ml_doc;
} PyMethodDef;
typedef struct PyModuleDef {
    struct {
        struct {
            Py_ssize_t ob_refcnt;
            void* ob_type;
        } ob_base;
        PyObject* (*m_init)(void);
        Py_ssize_t m_index;
        PyObject* m_copy;
    } m_base;
    const char* m_name;
    const char* m_doc;
    Py_ssize_t m_size;
    PyMethodDef* m_methods;
    void* m_slots;
    void* m_traverse;
    void* m_clear;
    void* m_free;
} PyModuleDef;
#define METH_VARARGS 0x0001
#define PY_FILE_INPUT 257
#define PY_ABI_VERSION 3

#define PY_FUNCS(X) \
    X(void, Py_InitializeEx, (int)) \
    X(int, Py_FinalizeEx, (void)) \
    X(const char*, Py_GetVersion, (void)) \
    X(PyObject*, Py_CompileString, (const char*, const char*, int)) \
    X(PyObject*, PyEval_EvalCode, (PyObject*, PyObject*, PyObject*)) \
    X(PyObject*, PyEval_GetBuiltins, (void)) \
    X(PyObject*, PyDict_New, (void)) \
    X(int, PyDict_SetItemString, (PyObject*, const char*, PyObject*)) \
    X(PyObject*, PyDict_GetItemString, (PyObject*, const char*)) \
    X(PyObject*, PyImport_GetModuleDict, (void)) \
    X(PyObject*, PyModule_Create2, (PyModuleDef*, int)) \
    X(PyObject*, PyObject_CallFunction, (PyObject*, const char*, ...)) \
    X(PyObject*, PyTuple_GetItem, (PyObject*, Py_ssize_t)) \
    X(Py_ssize_t, PyTuple_Size, (PyObject*)) \
    X(int, PyObject_IsTrue, (PyObject*)) \
    X(const char*, PyUnicode_AsUTF8AndSize, (PyObject*, Py_ssize_t*)) \
    X(PyObject*, PyUnicode_DecodeUTF8, (const char*, Py_ssize_t, const char*)) \
    X(PyObject*, PyBool_FromLong, (long)) \
    X(PyObject*, PyList_New, (Py_ssize_t)) \
    X(int, PyList_SetItem, (PyObject*, Py_ssize_t, PyObject*)) \
    X(int, PyArg_ParseTuple, (PyObject*, const char*, ...)) \
    X(PyObject*, Py_BuildValue, (const char*, ...)) \
    X(void, Py_DecRef, (PyObject*)) \
    X(void, PyErr_SetString, (PyObject*, const char*)) \
    X(void, PyErr_Clear, (void)) \
    X(void, PyErr_Print, (void)) \
    X(void, PyErr_SetInterrupt, (void)) \
    X(int, PyErr_CheckSignals, (void))

static struct {
#define X(ret, name, args) ret (*name) args;
    PY_FUNCS(X)
#undef X
    void (*Py_SetPythonHome)(const wchar_t*); // optional (deprecated in the newest versions)
    PyObject** PyExc_RuntimeError;
} P;

static struct {
    HMODULE dll;
    bool tried, ok;
    char why[300];
    char dir[1024];
    wchar_t home[1024];
    char version[32];
    PyObject* globals;
    PyObject* fn_run;
    PyObject* fn_fire;
    PyObject* fn_call;
    PyObject* fn_console;
    PyObject* fn_console_reset;
    PyObject* fn_complete;
    PyObject* fn_ext_run;
    PyObject* fn_ext_stop;
    OpContext* ctx;       // the context of the script running now
    int depth;
    // the watchdog: interrupts a script past its time limit, or while Esc is held in the program's window
    double limit;
    volatile LONG running;
    volatile LONG interrupted;
    double deadline;
    HANDLE watchdog;
} g;

static void widen(const char* s, wchar_t* w, int cap) {
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, w, cap)) w[0] = 0;
}
static void narrow(const wchar_t* w, char* s, int cap) {
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, s, cap, NULL, NULL)) s[0] = 0;
}

static bool path_exists(const char* dir, const char* name) {
    char p[1300];
    wchar_t w[1300];
    snprintf(p, sizeof p, "%s\\%s", dir, name);
    widen(p, w, 1300);
    return GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}

// The version DLL of an installation ("python312.dll"): not python3.dll (it only forwards) and not a free-threaded
// build (python313t.dll: another object layout). minor gets the 12.
static bool python_dll(const char* dir, char* name, size_t cap, int* minor) {
    char pat[1300];
    wchar_t w[1300];
    snprintf(pat, sizeof pat, "%s\\python3*.dll", dir);
    widen(pat, w, 1300);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(w, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        char n[260];
        narrow(fd.cFileName, n, sizeof n);
        int mn = 0, used = 0;
        if (sscanf(n, "python3%d.dll%n", &mn, &used) == 1 && used == (int)strlen(n) && mn > 0) {
            snprintf(name, cap, "%s", n);
            *minor = mn;
            found = true;
        }
    } while (!found && FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

static bool dir_is_python(const char* dir, int* minor) {
    char name[64];
    return dir[0] && python_dll(dir, name, sizeof name, minor) && path_exists(dir, "Lib\\os.py");
}

static void trim_slash(char* dir) {
    size_t n = strlen(dir);
    while (n && (dir[n - 1] == '\\' || dir[n - 1] == '/')) dir[--n] = '\0';
}

// The newest Python of a registry root (PEP 514: Software\Python\PythonCore\<version>\InstallPath).
static void registry_python(HKEY root, char* best, size_t cap, int* best_minor) {
    HKEY core;
    if (RegOpenKeyExW(root, L"Software\\Python\\PythonCore", 0, KEY_READ, &core) != ERROR_SUCCESS) return;
    for (DWORD i = 0;; i++) {
        wchar_t ver[64];
        DWORD n = 64;
        if (RegEnumKeyExW(core, i, ver, &n, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        if (wcschr(ver, L'-')) continue; // "3.12-32": another architecture
        wchar_t sub[160], path[1024];
        _snwprintf(sub, 160, L"%ls\\InstallPath", ver);
        sub[159] = 0;
        DWORD size = sizeof path;
        if (RegGetValueW(core, sub, NULL, RRF_RT_REG_SZ, NULL, path, &size) != ERROR_SUCCESS) continue;
        char dir[1024];
        narrow(path, dir, sizeof dir);
        trim_slash(dir);
        int minor = 0;
        if (dir_is_python(dir, &minor) && minor > *best_minor) {
            *best_minor = minor;
            snprintf(best, cap, "%s", dir);
        }
    }
    RegCloseKey(core);
}

static bool find_python(char* dir, size_t cap, int* minor, char* why, size_t wcap) {
    dir[0] = '\0';
    *minor = 0;
    const char* env = getenv("TLENDER_PYTHON");
    if (env && env[0]) {
        if (!strcmp(env, "none") || !strcmp(env, "off") || !strcmp(env, "0")) {
            snprintf(why, wcap, "%s", TR("O Python foi desligado (TLENDER_PYTHON)."));
            return false;
        }
        snprintf(dir, cap, "%s", env);
        trim_slash(dir);
        if (!dir_is_python(dir, minor)) {
            snprintf(why, wcap, TR("A pasta de TLENDER_PYTHON não tem um Python: %s"), dir);
            return false;
        }
    } else {
        registry_python(HKEY_CURRENT_USER, dir, cap, minor);
        registry_python(HKEY_LOCAL_MACHINE, dir, cap, minor);
        const char* local = getenv("LOCALAPPDATA");
        for (int mn = 20; !dir[0] && local && mn >= 10; mn--) { // the installer's usual place
            char d[1024];
            int found = 0;
            snprintf(d, sizeof d, "%s\\Programs\\Python\\Python3%d", local, mn);
            if (dir_is_python(d, &found)) {
                snprintf(dir, cap, "%s", d);
                *minor = found;
            }
        }
        if (!dir[0]) {
            snprintf(why, wcap, "%s", TR("Nenhum Python instalado foi encontrado (precisa do Python 3.10 ou mais novo, de 64 bits)."));
            return false;
        }
    }
    if (*minor < 10) {
        snprintf(why, wcap, TR("O Python encontrado é o 3.%d; precisa do 3.10 ou mais novo."), *minor);
        return false;
    }
    return true;
}

bool script_available(char* why, size_t cap) {
    char dir[1024], w[300] = "";
    int minor;
    if (g.ok) return true;
    bool ok = find_python(dir, sizeof dir, &minor, w, sizeof w);
    if (why && cap) snprintf(why, cap, "%s", ok ? "" : w);
    return ok;
}

// ---------------------------------------------------------------------------
// The module _tlender (the Python side wraps it as "tlender": k_boot)
// ---------------------------------------------------------------------------

static PyObject* py_raise(const char* text) {
    P.PyErr_SetString(*P.PyExc_RuntimeError, text);
    return NULL;
}

static PyObject* text_object(const char* s) {
    PyObject* o = P.PyUnicode_DecodeUTF8(s, (Py_ssize_t)strlen(s), "replace");
    return o;
}

// op(line) -> (code, message)
static PyObject* m_op(PyObject* self, PyObject* args) {
    (void)self;
    const char* line;
    if (!P.PyArg_ParseTuple(args, "s", &line)) return NULL;
    if (!g.ctx) return py_raise("no context");
    char err[300] = "";
    int r = op_call_line(g.ctx, line, err, sizeof err);
    if (r == OP_DONE) g_changes++;
    PyObject* msg = text_object(r < 0 ? err : g.ctx->message);
    if (!msg) return NULL;
    PyObject* t = P.Py_BuildValue("(iO)", r, msg);
    P.Py_DecRef(msg);
    return t;
}

// ops() -> [(id, label, argument count)]
static PyObject* m_ops(PyObject* self, PyObject* args) {
    (void)self;
    (void)args;
    int n = op_count();
    PyObject* list = P.PyList_New(n);
    if (!list) return NULL;
    for (int i = 0; i < n; i++) {
        const OpDef* d = op_at(i);
        PyObject* id = text_object(d->id);
        PyObject* label = text_object(op_label(d));
        PyObject* t = id && label ? P.Py_BuildValue("(OOi)", id, label, d->arg_count) : NULL;
        if (id) P.Py_DecRef(id);
        if (label) P.Py_DecRef(label);
        if (!t) {
            P.Py_DecRef(list);
            return NULL;
        }
        P.PyList_SetItem(list, i, t); // takes the reference
    }
    return list;
}

static PyObject* m_data_get(PyObject* self, PyObject* args) {
    (void)self;
    const char* path;
    if (!P.PyArg_ParseTuple(args, "s", &path)) return NULL;
    if (!g.ctx || !g.ctx->scene) return py_raise("no scene");
    DataValue v;
    char err[240] = "";
    if (!data_get(g.ctx->scene, path, &v, err, sizeof err)) return py_raise(err);
    switch (v.type) {
    case 'b': return P.PyBool_FromLong(v.num[0] != 0);
    case 's': return text_object(v.text);
    case 'v':
        if (v.n == 2) return P.Py_BuildValue("(dd)", v.num[0], v.num[1]);
        if (v.n == 3) return P.Py_BuildValue("(ddd)", v.num[0], v.num[1], v.num[2]);
        return P.Py_BuildValue("(dddd)", v.num[0], v.num[1], v.num[2], v.num[3]);
    default: return P.Py_BuildValue("d", v.num[0]);
    }
}

// data_set(path, value as text)
static PyObject* m_data_set(PyObject* self, PyObject* args) {
    (void)self;
    const char* path;
    const char* text;
    if (!P.PyArg_ParseTuple(args, "ss", &path, &text)) return NULL;
    OpContext* c = g.ctx;
    if (!c || !c->scene) return py_raise("no scene");
    if (c->data_ok && !c->data_ok(c->app)) return py_raise(TR("os dados não podem ser alterados agora (saia do modo de edição)"));
    DataValue v = data_parse(text);
    char err[240] = "";
    if (!data_set(c->scene, path, &v, err, sizeof err)) return py_raise(err);
    if (c->undo_push) c->undo_push(c->app, N_("Alterar propriedade"));
    g_changes++;
    return P.Py_BuildValue("");
}

// props(kind) -> [name]
static PyObject* m_props(PyObject* self, PyObject* args) {
    (void)self;
    const char* kind;
    if (!P.PyArg_ParseTuple(args, "s", &kind)) return NULL;
    const char* names[96];
    int n = data_properties(kind, names, 96);
    if (n > 96) n = 96;
    PyObject* list = P.PyList_New(n);
    for (int i = 0; list && i < n; i++) {
        PyObject* o = text_object(names[i]);
        if (!o) {
            P.Py_DecRef(list);
            return NULL;
        }
        P.PyList_SetItem(list, i, o);
    }
    return list;
}

static PyObject* m_ui_menu(PyObject* self, PyObject* args) {
    (void)self;
    const char* label;
    int cb;
    if (!P.PyArg_ParseTuple(args, "si", &label, &cb)) return NULL;
    if (g_ui.menu_count >= SCRIPT_MENU_MAX) return py_raise("too many menu items");
    ScriptMenu* m = &g_ui.menus[g_ui.menu_count++];
    snprintf(m->label, sizeof m->label, "%s", label);
    snprintf(m->owner, sizeof m->owner, "%s", g_ui.owner);
    m->callback = cb;
    g_ui.revision++;
    return P.Py_BuildValue("");
}

static ScriptPanel* panel_by_id(int id) {
    for (int i = 0; i < g_ui.panel_count; i++)
        if (g_ui.panels[i].id == id) return &g_ui.panels[i];
    return NULL;
}

// ui_panel(title) -> id
static PyObject* m_ui_panel(PyObject* self, PyObject* args) {
    (void)self;
    const char* title;
    if (!P.PyArg_ParseTuple(args, "s", &title)) return NULL;
    char cut[96];
    snprintf(cut, sizeof cut, "%s", title);
    ScriptPanel* p = NULL;
    for (int i = 0; i < g_ui.panel_count && !p; i++) // the same title of the same owner: the same panel, filled again
        if (!strcmp(g_ui.panels[i].title, cut) && !strcmp(g_ui.panels[i].owner, g_ui.owner)) p = &g_ui.panels[i];
    if (!p) {
        if (g_ui.panel_count >= SCRIPT_PANEL_MAX) return py_raise("too many panels");
        p = &g_ui.panels[g_ui.panel_count++];
        snprintf(p->title, sizeof p->title, "%s", cut);
        snprintf(p->owner, sizeof p->owner, "%s", g_ui.owner);
        p->id = ++g_ui.next_panel_id;
    }
    p->row_count = 0;
    g_ui.revision++;
    return P.Py_BuildValue("i", p->id);
}

static ScriptRow* field_by_key(ScriptPanel* p, const char* key) {
    for (int i = 0; p && i < p->row_count; i++)
        if (p->rows[i].kind >= SCRIPT_ROW_NUMBER && !strcmp(p->rows[i].text, key)) return &p->rows[i];
    return NULL;
}

// ui_row(panel, kind, label, text, callback, min, max, number, value or options, same_line)
static PyObject* m_ui_row(PyObject* self, PyObject* args) {
    (void)self;
    int panel, kind, cb, same;
    const char* label;
    const char* text;
    const char* value;
    double lo, hi, number;
    if (!P.PyArg_ParseTuple(args, "iissidddsi", &panel, &kind, &label, &text, &cb, &lo, &hi, &number, &value, &same)) return NULL;
    ScriptPanel* p = panel_by_id(panel);
    if (!p) return py_raise("no such panel");
    if (p->row_count >= SCRIPT_ROW_MAX) return py_raise("too many rows");
    if (kind < 0 || kind >= SCRIPT_ROW_KIND_COUNT) return py_raise("row kind");
    if (kind == SCRIPT_ROW_OPERATOR) { // a line of an operator that exists
        char id[96];
        size_t n = 0;
        const char* q = text;
        while (*q == ' ') q++;
        while (*q && *q != ' ' && n + 1 < sizeof id) id[n++] = *q++;
        id[n] = '\0';
        if (!op_find(id)) return py_raise(TR("operador desconhecido no painel"));
    }
    if (strlen(text) >= sizeof p->rows[0].text) return py_raise("row text too long");
    if (kind >= SCRIPT_ROW_NUMBER && (!text[0] || field_by_key(p, text))) return py_raise("the field's key is empty or used");
    ScriptRow* r = &p->rows[p->row_count];
    memset(r, 0, sizeof *r);
    r->kind = kind;
    snprintf(r->label, sizeof r->label, "%s", label);
    snprintf(r->text, sizeof r->text, "%s", text);
    r->callback = cb;
    r->min = lo;
    r->max = hi;
    r->same_line = same != 0 && p->row_count > 0;
    if (kind == SCRIPT_ROW_CHOICE) {
        if (strlen(value) >= sizeof r->options) return py_raise("too many options");
        snprintf(r->options, sizeof r->options, "%s", value);
        if (!row_set(r, number, NULL)) return py_raise("no such option");
    } else if (kind >= SCRIPT_ROW_NUMBER) row_set(r, number, value);
    p->row_count++;
    g_ui.revision++;
    return P.Py_BuildValue("");
}

// ui_value(panel, key) -> (kind, number, text)
static PyObject* m_ui_value(PyObject* self, PyObject* args) {
    (void)self;
    int panel;
    const char* key;
    if (!P.PyArg_ParseTuple(args, "is", &panel, &key)) return NULL;
    ScriptRow* r = field_by_key(panel_by_id(panel), key);
    if (!r) return py_raise("no such field");
    PyObject* text = text_object(r->value);
    if (!text) return NULL;
    PyObject* t = P.Py_BuildValue("(idO)", r->kind, r->number, text);
    P.Py_DecRef(text);
    return t;
}

// ui_set_value(panel, key, number, text)
static PyObject* m_ui_set_value(PyObject* self, PyObject* args) {
    (void)self;
    int panel;
    const char* key;
    const char* text;
    double number;
    if (!P.PyArg_ParseTuple(args, "isds", &panel, &key, &number, &text)) return NULL;
    ScriptRow* r = field_by_key(panel_by_id(panel), key);
    if (!r) return py_raise("no such field");
    if (!row_set(r, number, text)) return py_raise("no such option");
    g_ui.revision++;
    return P.Py_BuildValue("");
}

// ui_clear(panel): the panel's rows; -1: the menu items and panels of the owner running now
static PyObject* m_ui_clear(PyObject* self, PyObject* args) {
    (void)self;
    int panel;
    if (!P.PyArg_ParseTuple(args, "i", &panel)) return NULL;
    if (panel < 0) {
        int n = 0;
        for (int i = 0; i < g_ui.menu_count; i++)
            if (strcmp(g_ui.menus[i].owner, g_ui.owner) != 0) g_ui.menus[n++] = g_ui.menus[i];
        g_ui.menu_count = n;
        n = 0;
        for (int i = 0; i < g_ui.panel_count; i++)
            if (strcmp(g_ui.panels[i].owner, g_ui.owner) != 0) {
                if (n != i) g_ui.panels[n] = g_ui.panels[i];
                n++;
            }
        g_ui.panel_count = n;
    } else {
        ScriptPanel* p = panel_by_id(panel);
        if (p) p->row_count = 0;
    }
    g_ui.revision++;
    return P.Py_BuildValue("");
}

static PyObject* m_ui_owner(PyObject* self, PyObject* args) {
    (void)self;
    const char* owner;
    if (!P.PyArg_ParseTuple(args, "s", &owner)) return NULL;
    snprintf(g_ui.owner, sizeof g_ui.owner, "%s", owner);
    return P.Py_BuildValue("");
}

static PyObject* m_language(PyObject* self, PyObject* args) {
    (void)self;
    (void)args;
    return text_object(i18n_language_code(i18n_language()));
}

static PyMethodDef k_methods[] = {
    { "op", m_op, METH_VARARGS, NULL },
    { "ops", m_ops, METH_VARARGS, NULL },
    { "data_get", m_data_get, METH_VARARGS, NULL },
    { "data_set", m_data_set, METH_VARARGS, NULL },
    { "props", m_props, METH_VARARGS, NULL },
    { "ui_menu", m_ui_menu, METH_VARARGS, NULL },
    { "ui_panel", m_ui_panel, METH_VARARGS, NULL },
    { "ui_row", m_ui_row, METH_VARARGS, NULL },
    { "ui_clear", m_ui_clear, METH_VARARGS, NULL },
    { "ui_value", m_ui_value, METH_VARARGS, NULL },
    { "ui_set_value", m_ui_set_value, METH_VARARGS, NULL },
    { "ui_owner", m_ui_owner, METH_VARARGS, NULL },
    { "language", m_language, METH_VARARGS, NULL },
    { NULL, NULL, 0, NULL },
};
static PyModuleDef k_module = { { { 1, NULL }, NULL, 0, NULL }, "_tlender", NULL, -1, k_methods, NULL, NULL, NULL, NULL };

// The module "tlender", in Python over _tlender, and the three functions the program calls: _tl_run (a script),
// _tl_fire (the handlers of an event) and _tl_call (a menu item's or a button's function). Each answers
// (ok, text): what was printed and, at an error, the traceback.
static const char* const k_boot[] = {
#include "script_boot.inc"
};

// ---------------------------------------------------------------------------
// Start
// ---------------------------------------------------------------------------

static bool own_window_in_front(void) {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (!w) return false;
    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

static DWORD WINAPI watchdog_thread(LPVOID arg) {
    (void)arg;
    double esc_since = 0;
    for (;;) {
        Sleep(20);
        if (!g.running) {
            esc_since = 0;
            continue;
        }
        double now = tl_time_seconds();
        bool esc = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) && own_window_in_front();
        if (!esc) esc_since = 0;
        else if (esc_since == 0) esc_since = now;
        bool stop = (g.limit > 0 && now > g.deadline) || (esc_since > 0 && now - esc_since > 1.0);
        if (stop && InterlockedCompareExchange(&g.interrupted, 1, 0) == 0) P.PyErr_SetInterrupt();
    }
}

static bool load_symbols(char* err, size_t cap) {
#define X(ret, name, args) \
    P.name = (ret (*) args)(void*)GetProcAddress(g.dll, #name); \
    if (!P.name) { \
        snprintf(err, cap, TR("Este Python não serve: falta %s."), #name); \
        return false; \
    }
    PY_FUNCS(X)
#undef X
    P.Py_SetPythonHome = (void (*)(const wchar_t*))(void*)GetProcAddress(g.dll, "Py_SetPythonHome");
    P.PyExc_RuntimeError = (PyObject**)(void*)GetProcAddress(g.dll, "PyExc_RuntimeError");
    if (!P.PyExc_RuntimeError) {
        snprintf(err, cap, TR("Este Python não serve: falta %s."), "PyExc_RuntimeError");
        return false;
    }
    return true;
}

static bool start_python(char* err, size_t cap) {
    int minor;
    if (!find_python(g.dir, sizeof g.dir, &minor, err, cap)) return false;
    char name[64], p[1300];
    wchar_t w[1300];
    python_dll(g.dir, name, sizeof name, &minor);
    snprintf(p, sizeof p, "%s\\%s", g.dir, name);
    widen(p, w, 1300);
    g.dll = LoadLibraryExW(w, NULL, LOAD_WITH_ALTERED_SEARCH_PATH); // its own vcruntime from its folder
    if (!g.dll) {
        snprintf(err, cap, TR("Não foi possível carregar %s (erro %lu)."), p, (unsigned long)GetLastError());
        return false;
    }
    if (!load_symbols(err, cap)) return false;
    // Python looks for its library beside the program that runs it: it has to be told where its own folder is, or it
    // ends the process at start.
    widen(g.dir, g.home, 1024);
    if (P.Py_SetPythonHome) P.Py_SetPythonHome(g.home);
    else {
        SetEnvironmentVariableW(L"PYTHONHOME", g.home);
        HMODULE crt = GetModuleHandleW(L"ucrtbase.dll");
        int (*put)(const wchar_t*, const wchar_t*) = crt ? (int (*)(const wchar_t*, const wchar_t*))(void*)GetProcAddress(crt, "_wputenv_s") : NULL;
        if (put) put(L"PYTHONHOME", g.home);
    }
    P.Py_InitializeEx(0);
    const char* v = P.Py_GetVersion();
    size_t n = 0;
    while (v && v[n] && v[n] != ' ' && n + 1 < sizeof g.version) {
        g.version[n] = v[n];
        n++;
    }
    g.version[n] = '\0';
    PyObject* mod = P.PyModule_Create2(&k_module, PY_ABI_VERSION);
    if (!mod || P.PyDict_SetItemString(P.PyImport_GetModuleDict(), "_tlender", mod) != 0) {
        P.PyErr_Clear();
        snprintf(err, cap, "%s", TR("O módulo tlender não pôde ser criado."));
        return false;
    }
    size_t total = 1;
    int lines = (int)(sizeof k_boot / sizeof k_boot[0]);
    for (int i = 0; i < lines; i++) total += strlen(k_boot[i]) + 1;
    char* src = malloc(total);
    if (!src) return false;
    src[0] = '\0';
    char* at = src;
    for (int i = 0; i < lines; i++) {
        size_t l = strlen(k_boot[i]);
        memcpy(at, k_boot[i], l);
        at[l] = '\n';
        at += l + 1;
    }
    *at = '\0';
    g.globals = P.PyDict_New();
    PyObject* code = P.Py_CompileString(src, "<tlender>", PY_FILE_INPUT);
    free(src);
    PyObject* r = NULL;
    if (code && g.globals) {
        P.PyDict_SetItemString(g.globals, "__builtins__", P.PyEval_GetBuiltins());
        r = P.PyEval_EvalCode(code, g.globals, g.globals);
    }
    if (code) P.Py_DecRef(code);
    if (!r) {
        P.PyErr_Print();
        snprintf(err, cap, "%s", TR("O módulo tlender não pôde ser criado."));
        return false;
    }
    P.Py_DecRef(r);
    g.fn_run = P.PyDict_GetItemString(g.globals, "_tl_run");
    g.fn_fire = P.PyDict_GetItemString(g.globals, "_tl_fire");
    g.fn_call = P.PyDict_GetItemString(g.globals, "_tl_call");
    g.fn_console = P.PyDict_GetItemString(g.globals, "_tl_console");
    g.fn_console_reset = P.PyDict_GetItemString(g.globals, "_tl_console_reset");
    g.fn_complete = P.PyDict_GetItemString(g.globals, "_tl_complete");
    g.fn_ext_run = P.PyDict_GetItemString(g.globals, "_tl_ext_run");
    g.fn_ext_stop = P.PyDict_GetItemString(g.globals, "_tl_ext_stop");
    if (!g.fn_run || !g.fn_fire || !g.fn_call || !g.fn_console || !g.fn_console_reset || !g.fn_complete || !g.fn_ext_run ||
        !g.fn_ext_stop) {
        snprintf(err, cap, "%s", TR("O módulo tlender não pôde ser criado."));
        return false;
    }
    g.watchdog = CreateThread(NULL, 0, watchdog_thread, NULL, 0, NULL);
    return true;
}

bool script_init(char* err, size_t cap) {
    if (!g.tried) {
        g.tried = true;
        g.why[0] = '\0';
        g.ok = start_python(g.why, sizeof g.why);
    }
    if (err && cap) snprintf(err, cap, "%s", g.ok ? "" : g.why);
    return g.ok;
}

bool script_loaded(void) { return g.ok; }
const char* script_python_version(void) { return g.ok ? g.version : ""; }
const char* script_python_dir(void) { return g.ok ? g.dir : ""; }
void script_set_time_limit(double seconds) { g.limit = seconds > 0 ? seconds : 0; }

void script_shutdown(void) {
    // The interpreter stays until the process ends: finalizing it with the watchdog thread alive, and loading it again
    // later, are both things Python does not promise. What the scripts added to the interface goes away.
    g_ui.menu_count = g_ui.panel_count = 0;
    g_ui.revision++;
    free(g_ui.last_output);
    g_ui.last_output = NULL;
}

// Calls one of the Python functions of k_boot and reads its (ok, text) or (ok, text, flag).
static bool call_guarded_ex(OpContext* c, PyObject* fn, const char* fmt, const char* a, const char* b, int i, ScriptResult* out,
                            bool* flag) {
    if (flag) *flag = false;
    ScriptResult local;
    if (!out) out = &local;
    out->ok = false;
    out->output = NULL;
    out->error[0] = '\0';
    if (g.depth >= 8) {
        result_fail(out, TR("scripts chamando scripts: fundo demais"));
        return false;
    }
    OpContext* before = g.ctx;
    g.ctx = c;
    if (g.depth++ == 0) {
        g.deadline = tl_time_seconds() + g.limit;
        InterlockedExchange(&g.interrupted, 0);
        InterlockedExchange(&g.running, 1);
    }
    PyObject* r = fmt[0] == 'i' ? P.PyObject_CallFunction(fn, fmt, i) : P.PyObject_CallFunction(fn, fmt, a, b);
    if (--g.depth == 0) {
        InterlockedExchange(&g.running, 0);
        // an interrupt that arrived as the script ended must not fall on the next one
        if (g.interrupted && P.PyErr_CheckSignals() != 0) P.PyErr_Clear();
    }
    g.ctx = before;
    if (!r) { // the guard itself failed (text that is not UTF-8, an interrupt between the guard's lines)
        P.PyErr_Clear();
        result_fail(out, TR("o script não pôde rodar"));
        return false;
    }
    Py_ssize_t items = P.PyTuple_Size(r);
    if (items < 0) P.PyErr_Clear();
    PyObject* ok = items >= 2 ? P.PyTuple_GetItem(r, 0) : NULL;
    if (flag && items >= 3) *flag = P.PyObject_IsTrue(P.PyTuple_GetItem(r, 2)) == 1;
    PyObject* text = ok ? P.PyTuple_GetItem(r, 1) : NULL;
    Py_ssize_t len = 0;
    const char* s = text ? P.PyUnicode_AsUTF8AndSize(text, &len) : NULL;
    if (!s) P.PyErr_Clear();
    out->ok = ok && P.PyObject_IsTrue(ok) == 1;
    if (s && len > 0) {
        out->output = malloc((size_t)len + 1);
        if (out->output) {
            memcpy(out->output, s, (size_t)len);
            out->output[len] = '\0';
        }
    }
    P.Py_DecRef(r);
    if (!out->ok) last_line(out->output, out->error, sizeof out->error);
    if (!out->ok && !out->error[0]) snprintf(out->error, sizeof out->error, "%s", TR("o script falhou"));
    keep_output(out->output);
    bool result = out->ok;
    if (out == &local) script_result_free(&local);
    return result;
}

static bool call_guarded(OpContext* c, PyObject* fn, const char* fmt, const char* a, const char* b, int i, ScriptResult* out) {
    return call_guarded_ex(c, fn, fmt, a, b, i, out, NULL);
}

bool script_console(OpContext* c, const char* line, ScriptResult* out, bool* more) {
    char err[300];
    if (more) *more = false;
    if (!script_init(err, sizeof err)) {
        result_fail(out, err);
        return false;
    }
    return call_guarded_ex(c, g.fn_console, "ss", line, "", 0, out, more);
}

void script_console_reset(void) {
    if (g.ok) call_guarded(NULL, g.fn_console_reset, "ss", "", "", 0, NULL);
}

int script_complete(OpContext* c, const char* text, char* out, size_t cap) {
    if (out && cap) out[0] = '\0';
    if (!g.ok || !out || !cap) return 0; // completing never loads the interpreter
    char* keep = g_ui.last_output; // a completion is not "the last output"
    g_ui.last_output = NULL;
    ScriptResult r;
    bool ok = call_guarded(c, g.fn_complete, "ss", text, "", 0, &r);
    free(g_ui.last_output);
    g_ui.last_output = keep;
    int n = 0;
    if (ok && r.output) {
        snprintf(out, cap, "%s", r.output);
        size_t l = strlen(out);
        while (l && (out[l - 1] == '\n' || out[l - 1] == '\r')) out[--l] = '\0';
        for (const char* q = out; *q; q++) n += *q == '\n' ? 1 : 0;
        if (l) n++;
    }
    script_result_free(&r);
    return n;
}

bool script_run(OpContext* c, const char* source, const char* name, ScriptResult* out) {
    char err[300];
    if (!script_init(err, sizeof err)) {
        result_fail(out, err);
        return false;
    }
    return call_guarded(c, g.fn_run, "ss", source, name && name[0] ? name : "<script>", 0, out);
}

bool script_extension_run(OpContext* c, const char* owner, const char* main_path, ScriptResult* out) {
    char err[300];
    if (!script_init(err, sizeof err)) {
        result_fail(out, err);
        return false;
    }
    return call_guarded(c, g.fn_ext_run, "ss", owner, main_path, 0, out);
}

bool script_extension_stop(OpContext* c, const char* owner, ScriptResult* out) {
    if (!g.ok) { // nothing was loaded: nothing to take away
        if (out) {
            memset(out, 0, sizeof *out);
            out->ok = true;
        }
        return true;
    }
    return call_guarded(c, g.fn_ext_stop, "ss", owner, "", 0, out);
}

bool script_event(OpContext* c, const char* name, ScriptResult* out) {
    if (!g.ok) { // no script ran: no handler exists
        if (out) {
            out->ok = true;
            out->output = NULL;
            out->error[0] = '\0';
        }
        return true;
    }
    return call_guarded(c, g.fn_fire, "ss", name, "", 0, out);
}

bool script_callback(OpContext* c, int callback, ScriptResult* out) {
    if (!g.ok) {
        result_fail(out, TR("o Python não está carregado"));
        return false;
    }
    return call_guarded(c, g.fn_call, "i", NULL, NULL, callback, out);
}

#else // not Windows: no loader yet (the plan leaves Python out of Android in this phase)

bool script_available(char* why, size_t cap) {
    if (why && cap) snprintf(why, cap, "%s", TR("Neste sistema os scripts em Python ainda não estão disponíveis."));
    return false;
}
bool script_init(char* err, size_t cap) { return script_available(err, cap); }
bool script_loaded(void) { return false; }
const char* script_python_version(void) { return ""; }
const char* script_python_dir(void) { return ""; }
void script_set_time_limit(double seconds) { (void)seconds; }
void script_shutdown(void) {}

bool script_run(OpContext* c, const char* source, const char* name, ScriptResult* out) {
    (void)c;
    (void)source;
    (void)name;
    char why[300];
    script_available(why, sizeof why);
    result_fail(out, why);
    return false;
}

bool script_event(OpContext* c, const char* name, ScriptResult* out) {
    (void)c;
    (void)name;
    if (out) {
        out->ok = true;
        out->output = NULL;
        out->error[0] = '\0';
    }
    return true;
}

bool script_extension_run(OpContext* c, const char* owner, const char* main_path, ScriptResult* out) {
    (void)c;
    (void)owner;
    (void)main_path;
    return script_run(NULL, "", "", out);
}

bool script_extension_stop(OpContext* c, const char* owner, ScriptResult* out) {
    (void)c;
    (void)owner;
    if (out) {
        memset(out, 0, sizeof *out);
        out->ok = true;
    }
    return true;
}

bool script_callback(OpContext* c, int callback, ScriptResult* out) {
    (void)c;
    (void)callback;
    return script_run(NULL, "", "", out);
}

bool script_console(OpContext* c, const char* line, ScriptResult* out, bool* more) {
    (void)line;
    if (more) *more = false;
    return script_run(c, "", "", out);
}
void script_console_reset(void) {}
int script_complete(OpContext* c, const char* text, char* out, size_t cap) {
    (void)c;
    (void)text;
    if (out && cap) out[0] = '\0';
    return 0;
}

#endif

int script_change_count(void) { return g_changes; }

bool script_menu_invoke(OpContext* c, int index, ScriptResult* out) {
    if (index < 0 || index >= g_ui.menu_count) {
        result_fail(out, "menu");
        return false;
    }
    return script_callback(c, g_ui.menus[index].callback, out);
}

bool script_run_file(OpContext* c, const char* path, ScriptResult* out) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        char why[400];
        snprintf(why, sizeof why, TR("Não foi possível abrir o script: %s"), path);
        result_fail(out, why);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* src = size >= 0 ? malloc((size_t)size + 1) : NULL;
    size_t got = src ? fread(src, 1, (size_t)size, f) : 0;
    fclose(f);
    if (!src) {
        result_fail(out, TR("sem memória"));
        return false;
    }
    src[got] = '\0';
    const char* text = src;
    if (got >= 3 && (unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF) text += 3; // BOM
    bool ok = script_run(c, text, path, out);
    free(src);
    return ok;
}

// ---------------------------------------------------------------------------
// Operators
// ---------------------------------------------------------------------------

static int op_finish(OpContext* c, bool ok, ScriptResult* r, int changes_before) {
    if (ok) last_line(r->output, c->message, sizeof c->message); // the last thing it printed
    else snprintf(c->message, sizeof c->message, "%s", r->error);
    script_result_free(r);
    // the operators the script called made their own undo steps; OP_DONE tells the program the scene changed
    return !ok ? OP_REFUSED : g_changes != changes_before ? OP_DONE : OP_NOTHING;
}

static int op_script_run(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    ScriptResult r;
    int before = g_changes;
    bool ok = script_run_file(c, op_arg_text(a, "path", ""), &r);
    return op_finish(c, ok, &r, before);
}

static int op_script_exec(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    ScriptResult r;
    int before = g_changes;
    bool ok = script_run(c, op_arg_text(a, "code", ""), "<exec>", &r);
    return op_finish(c, ok, &r, before);
}

void script_register_ops(void) {
    static const OpArgDef args_run[] = { { "path", 's', NULL } };
    static const OpArgDef args_exec[] = { { "code", 's', NULL } };
    static const OpDef ops[] = {
        { "script.run", N_("Executar script"), op_script_run, NULL, args_run, 1, NULL, -1 },
        { "script.exec", N_("Executar linha de Python"), op_script_exec, NULL, args_exec, 1, NULL, -1 },
    };
    for (size_t i = 0; i < sizeof ops / sizeof ops[0]; i++) op_register(&ops[i]);
}
