// The operator registry (op_registry.h): the table, the arguments and the call. The operators on the scene's data are
// in op_scene.c.
#include "op_registry.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "keymap.h"

void op_scene_register(void); // op_scene.c
void op_material_register(void); // op_material.c (MI19)
void script_register_ops(void); // script.c
void text_doc_register_ops(void); // text_doc.c

#define OP_MAX (KM_ACTION_COUNT + 256)
static OpDef s_ops[OP_MAX];
static int s_count;
static bool s_ready;

bool op_action_post(OpActionQueue* q, int* slot, int action, bool* slotted) {
    *slotted = *slot < 0 && q->count == 0;
    if (*slotted) {
        *slot = action;
        return true;
    }
    if (q->count >= OP_ACTION_QUEUE_MAX) return false;
    q->items[q->count++] = action;
    return true;
}

bool op_action_feed(OpActionQueue* q, int* slot) {
    if (*slot >= 0 || q->count <= 0) return false;
    *slot = q->items[0];
    q->count--;
    memmove(q->items, q->items + 1, sizeof q->items[0] * (size_t)q->count);
    return true;
}

// --- the keymap actions as operators ----------------------------------------------------------------------------------

static int km_exec(OpContext* c, const OpDef* def, const OpArgs* args) {
    (void)args;
    if (!c->run_action) return OP_REFUSED; // without the program's window a key can't be pressed
    return c->run_action(c->app, def->action) ? OP_NOTHING : OP_REFUSED; // the action records its own undo step
}

static bool km_poll(const OpContext* c, const OpDef* def) {
    if (!c->run_action) return false;
    return !c->action_ok || c->action_ok(c->app, def->action);
}

static void ensure(void) {
    if (s_ready) return;
    s_ready = true;
    for (int a = 0; a < KM_ACTION_COUNT; a++) {
        OpDef d = { keymap_action_id((KmAction)a), NULL, km_exec, km_poll, NULL, 0, NULL, a };
        s_ops[s_count++] = d;
    }
    op_scene_register();
    op_material_register();
    script_register_ops();
    text_doc_register_ops();
}

int op_count(void) {
    ensure();
    return s_count;
}

const OpDef* op_at(int index) {
    ensure();
    return index >= 0 && index < s_count ? &s_ops[index] : NULL;
}

static bool same_id(const char* a, const char* b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return !*a && !*b;
}

const OpDef* op_find(const char* id) {
    ensure();
    for (int i = 0; id && i < s_count; i++)
        if (same_id(s_ops[i].id, id)) return &s_ops[i];
    return NULL;
}

const char* op_label(const OpDef* def) {
    if (!def) return "";
    if (def->label) return TR(def->label);
    return def->action >= 0 ? keymap_action_label((KmAction)def->action) : def->id;
}

bool op_register(const OpDef* def) {
    ensure();
    if (!def || !def->id || !def->id[0] || !def->exec || s_count >= OP_MAX || def->arg_count > OP_ARGS_MAX || op_find(def->id)) return false;
    s_ops[s_count] = *def;
    if (!def->label && def->action < 0) s_ops[s_count].label = def->id;
    s_count++;
    return true;
}

// --- the arguments -------------------------------------------------------------------------------------------------------

static const char* arg_value(const OpArgs* a, const char* name) {
    for (int i = 0; i < a->count; i++)
        if (strcmp(a->name[i], name) == 0) return a->value[i];
    return NULL;
}

double op_arg_num(const OpArgs* a, const char* name, double def) {
    const char* v = arg_value(a, name);
    return v && v[0] ? strtod(v, NULL) : def;
}

bool op_arg_bool(const OpArgs* a, const char* name, bool def) {
    const char* v = arg_value(a, name);
    if (!v || !v[0]) return def;
    return strcmp(v, "true") == 0 || strcmp(v, "True") == 0 || strcmp(v, "1") == 0;
}

const char* op_arg_text(const OpArgs* a, const char* name, const char* def) {
    const char* v = arg_value(a, name);
    return v ? v : def;
}

static bool value_ok(char type, const char* v) {
    if (type == 'n') {
        char* end;
        strtod(v, &end);
        return end != v && *end == '\0';
    }
    if (type == 'b') return strcmp(v, "true") == 0 || strcmp(v, "false") == 0 || strcmp(v, "True") == 0 || strcmp(v, "False") == 0 || strcmp(v, "1") == 0 || strcmp(v, "0") == 0;
    return true;
}

bool op_args_parse(const OpDef* def, const char* text, OpArgs* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    if (err && err_cap) err[0] = '\0';
    bool given[OP_ARGS_MAX] = { false };
    out->count = def->arg_count;
    for (int i = 0; i < def->arg_count; i++) {
        out->name[i] = def->args[i].name;
        snprintf(out->value[i], sizeof out->value[i], "%s", def->args[i].def ? def->args[i].def : "");
    }
    const char* p = text ? text : "";
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        char name[48];
        size_t n = 0;
        while (*p && *p != '=' && *p != ' ') {
            if (n + 1 < sizeof name) name[n++] = *p;
            p++;
        }
        name[n] = '\0';
        if (*p != '=') {
            if (err) snprintf(err, err_cap, TR("argumento \"%s\": falta o valor (nome=valor)"), name);
            return false;
        }
        p++;
        char value[160];
        size_t k = 0;
        bool cut = false;
        if (*p == '"' || *p == '\'') { // a value in quotes may have spaces
            char q = *p++;
            while (*p && *p != q) {
                if (*p == '\\' && p[1] == q) p++;
                if (k + 1 < sizeof value) value[k++] = *p;
                else cut = true;
                p++;
            }
            if (*p == q) p++;
        } else {
            int depth = 0; // a data path may have brackets with quotes: objects["A B"].location
            char q = 0;
            while (*p && (q || depth > 0 || *p != ' ')) {
                if (q) {
                    if (*p == q) q = 0;
                } else if (*p == '"' || *p == '\'') q = *p;
                else if (*p == '[' || *p == '(') depth++;
                else if ((*p == ']' || *p == ')') && depth > 0) depth--;
                if (k + 1 < sizeof value) value[k++] = *p;
                else cut = true;
                p++;
            }
        }
        value[k] = '\0';
        if (cut) { // a cut value would run as another one (a shorter vertex list, another path)
            if (err) snprintf(err, err_cap, TR("argumento \"%s\": valor longo demais (até 159 caracteres)"), name);
            return false;
        }
        int at = -1;
        for (int i = 0; i < def->arg_count; i++)
            if (strcmp(def->args[i].name, name) == 0) at = i;
        if (at < 0) {
            if (err) snprintf(err, err_cap, TR("\"%s\" não tem o argumento \"%s\""), def->id, name);
            return false;
        }
        if (!value_ok(def->args[at].type, value)) {
            if (err) snprintf(err, err_cap, TR("argumento \"%s\": valor inválido (\"%s\")"), name, value);
            return false;
        }
        snprintf(out->value[at], sizeof out->value[at], "%s", value);
        given[at] = true;
    }
    for (int i = 0; i < def->arg_count; i++)
        if (!def->args[i].def && !given[i]) {
            if (err) snprintf(err, err_cap, TR("\"%s\" precisa do argumento \"%s\""), def->id, def->args[i].name);
            return false;
        }
    return true;
}

// --- the call ------------------------------------------------------------------------------------------------------------

bool op_can_run(const OpContext* c, const char* id) {
    const OpDef* d = op_find(id);
    return d && (!d->poll || d->poll(c, d));
}

int op_call(OpContext* c, const char* id, const char* args_text, char* err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    c->message[0] = '\0';
    const OpDef* d = op_find(id);
    if (!d) {
        if (err) snprintf(err, err_cap, TR("operador desconhecido: %s"), id ? id : "");
        return OP_UNKNOWN;
    }
    OpArgs args;
    if (!op_args_parse(d, args_text, &args, err, err_cap)) return OP_BAD_ARGS;
    if (d->poll && !d->poll(c, d)) {
        if (err) snprintf(err, err_cap, TR("\"%s\" não pode rodar agora"), d->id);
        return OP_REFUSED;
    }
    int r = d->exec(c, d, &args);
    if (r == OP_REFUSED && err && !err[0]) snprintf(err, err_cap, "%s", c->message[0] ? c->message : TR("o operador não pôde rodar"));
    if (r == OP_DONE && d->undo && c->undo_push) c->undo_push(c->app, d->undo);
    return r;
}

int op_call_line(OpContext* c, const char* line, char* err, size_t err_cap) {
    char id[96];
    const char* p = line ? line : "";
    while (*p == ' ') p++;
    size_t n = 0;
    while (*p && *p != ' ') {
        if (n + 1 < sizeof id) id[n++] = *p;
        p++;
    }
    id[n] = '\0';
    return op_call(c, id, p, err, err_cap);
}
