// The texts of the Text Editor (text_doc.h).
#include "text_doc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "op_registry.h"
#include "platform.h"
#include "script.h"

static TextDoc g_docs[TEXT_DOC_MAX];
static int g_active = -1;

int text_doc_count(void) {
    int n = 0;
    for (int i = 0; i < TEXT_DOC_MAX; i++) n += g_docs[i].used ? 1 : 0;
    return n;
}

TextDoc* text_doc_at(int slot) { return slot >= 0 && slot < TEXT_DOC_MAX && g_docs[slot].used ? &g_docs[slot] : NULL; }
int text_doc_active(void) { return text_doc_at(g_active) ? g_active : -1; }
void text_doc_set_active(int slot) {
    if (text_doc_at(slot)) g_active = slot;
}

bool text_doc_reserve(TextDoc* d, size_t cap) {
    if (cap <= d->cap) return true;
    size_t want = d->cap ? d->cap : 256;
    while (want < cap) want *= 2;
    char* b = realloc(d->buf, want);
    if (!b) return false;
    if (!d->buf) b[0] = '\0';
    d->buf = b;
    d->cap = want;
    return true;
}

void text_doc_touched(TextDoc* d, size_t len) {
    d->len = len;
    d->dirty = true;
    d->revision++;
}

static bool name_taken(const char* name) {
    for (int i = 0; i < TEXT_DOC_MAX; i++)
        if (g_docs[i].used && strcmp(g_docs[i].name, name) == 0) return true;
    return false;
}

static int free_slot(void) {
    for (int i = 0; i < TEXT_DOC_MAX; i++)
        if (!g_docs[i].used) return i;
    return -1;
}

int text_doc_new(const char* name) {
    int slot = free_slot();
    if (slot < 0) return -1;
    TextDoc* d = &g_docs[slot];
    memset(d, 0, sizeof *d);
    if (!text_doc_reserve(d, 256)) return -1;
    const char* base = name && name[0] ? name : TR("Texto");
    snprintf(d->name, sizeof d->name, "%s", base);
    for (int k = 1; name_taken(d->name) && k < 1000; k++) snprintf(d->name, sizeof d->name, "%.80s.%03d", base, k);
    d->used = true;
    g_active = slot;
    return slot;
}

static const char* base_name(const char* path) {
    const char* a = strrchr(path, '\\');
    const char* b = strrchr(path, '/');
    return a > b ? a + 1 : (b ? b + 1 : path);
}

int text_doc_open(const char* path, char* err, size_t cap) {
    if (err && cap) err[0] = '\0';
    for (int i = 0; i < TEXT_DOC_MAX; i++)
        if (g_docs[i].used && g_docs[i].path[0] && strcmp(g_docs[i].path, path) == 0) { // already open: that one
            g_active = i;
            return i;
        }
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        if (err) snprintf(err, cap, TR("Não foi possível abrir o texto: %s"), path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    int slot = size >= 0 ? free_slot() : -1;
    TextDoc* d = slot >= 0 ? &g_docs[slot] : NULL;
    if (d) memset(d, 0, sizeof *d);
    if (!d || !text_doc_reserve(d, (size_t)size + 1)) {
        fclose(f);
        if (err) snprintf(err, cap, "%s", TR("Textos demais abertos, ou sem memória."));
        return -1;
    }
    size_t got = fread(d->buf, 1, (size_t)size, f);
    fclose(f);
    // the BOM and the carriage returns stay out of the text in memory
    size_t r = got >= 3 && !memcmp(d->buf, "\xEF\xBB\xBF", 3) ? 3 : 0, w = 0;
    for (; r < got; r++)
        if (d->buf[r] != '\r' && d->buf[r] != '\0') d->buf[w++] = d->buf[r];
    d->buf[w] = '\0';
    d->len = w;
    snprintf(d->path, sizeof d->path, "%s", path);
    snprintf(d->name, sizeof d->name, "%s", base_name(path));
    d->used = true;
    g_active = slot;
    return slot;
}

bool text_doc_save(int slot, const char* path, char* err, size_t cap) {
    TextDoc* d = text_doc_at(slot);
    if (err && cap) err[0] = '\0';
    if (!d) return false;
    if (!path || !path[0]) path = d->path;
    if (!path[0]) {
        if (err) snprintf(err, cap, "%s", TR("O texto ainda não tem arquivo: salve com um caminho."));
        return false;
    }
    FILE* f = tl_fopen(path, "wb");
    if (!f || fwrite(d->buf, 1, d->len, f) != d->len) {
        if (f) fclose(f);
        if (err) snprintf(err, cap, TR("Não foi possível gravar o texto: %s"), path);
        return false;
    }
    fclose(f);
    if (path != d->path) snprintf(d->path, sizeof d->path, "%s", path);
    snprintf(d->name, sizeof d->name, "%s", base_name(d->path));
    d->dirty = false;
    return true;
}

void text_doc_close(int slot) {
    TextDoc* d = text_doc_at(slot);
    if (!d) return;
    free(d->buf);
    memset(d, 0, sizeof *d);
    if (g_active == slot) {
        g_active = -1;
        for (int i = 0; i < TEXT_DOC_MAX && g_active < 0; i++)
            if (g_docs[i].used) g_active = i;
    }
}

void text_doc_close_all(void) {
    for (int i = 0; i < TEXT_DOC_MAX; i++) text_doc_close(i);
}

bool text_doc_set(int slot, const char* text) {
    TextDoc* d = text_doc_at(slot);
    size_t n = text ? strlen(text) : 0;
    if (!d || !text_doc_reserve(d, n + 1)) return false;
    memcpy(d->buf, text ? text : "", n);
    d->buf[n] = '\0';
    text_doc_touched(d, n);
    return true;
}

int text_doc_line_count(const TextDoc* d) {
    int n = 1;
    for (size_t i = 0; i < d->len; i++) n += d->buf[i] == '\n' ? 1 : 0;
    return n;
}

void text_doc_line_col(const TextDoc* d, size_t offset, int* line, int* col) {
    int l = 0;
    size_t start = 0;
    if (offset > d->len) offset = d->len;
    for (size_t i = 0; i < offset; i++)
        if (d->buf[i] == '\n') {
            l++;
            start = i + 1;
        }
    *line = l;
    *col = (int)(offset - start);
}

// ---------------------------------------------------------------------------
// Operators
// ---------------------------------------------------------------------------

static int op_text_new(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    int slot = text_doc_new(op_arg_text(a, "name", ""));
    if (slot < 0) {
        snprintf(c->message, sizeof c->message, "%s", TR("Textos demais abertos, ou sem memória."));
        return OP_REFUSED;
    }
    snprintf(c->message, sizeof c->message, "%s", g_docs[slot].name);
    return OP_NOTHING; // texts are not part of the scene: nothing to undo
}

static int op_text_open(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    char err[400];
    int slot = text_doc_open(op_arg_text(a, "path", ""), err, sizeof err);
    snprintf(c->message, sizeof c->message, "%s", slot < 0 ? err : g_docs[slot].name);
    return slot < 0 ? OP_REFUSED : OP_NOTHING;
}

static int op_text_save(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    char err[400];
    int slot = text_doc_active();
    if (slot < 0) {
        snprintf(c->message, sizeof c->message, "%s", TR("Nenhum texto aberto."));
        return OP_REFUSED;
    }
    bool ok = text_doc_save(slot, op_arg_text(a, "path", ""), err, sizeof err);
    if (ok) snprintf(c->message, sizeof c->message, TR("Salvo: %s"), g_docs[slot].path);
    else snprintf(c->message, sizeof c->message, "%s", err);
    return ok ? OP_NOTHING : OP_REFUSED;
}

static int op_text_run(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def, (void)a;
    TextDoc* d = text_doc_at(text_doc_active());
    if (!d) {
        snprintf(c->message, sizeof c->message, "%s", TR("Nenhum texto aberto."));
        return OP_REFUSED;
    }
    char line[1100];
    snprintf(line, sizeof line, "%s", d->path[0] ? d->path : d->name);
    ScriptResult r;
    int changes = script_change_count();
    bool ok = script_run(c, d->buf, line, &r);
    if (ok) {
        const char* out = r.output ? r.output : "";
        size_t n = strlen(out);
        while (n && (out[n - 1] == '\n' || out[n - 1] == ' ')) n--;
        size_t b = n;
        while (b && out[b - 1] != '\n') b--;
        snprintf(c->message, sizeof c->message, "%.*s", (int)(n - b), out + b);
    } else snprintf(c->message, sizeof c->message, "%s", r.error);
    script_result_free(&r);
    // the operators the script called made their own undo steps; OP_DONE tells the program the scene changed
    return !ok ? OP_REFUSED : script_change_count() != changes ? OP_DONE : OP_NOTHING;
}

void text_doc_register_ops(void) {
    static const OpArgDef args_new[] = { { "name", 's', "" } };
    static const OpArgDef args_open[] = { { "path", 's', NULL } };
    static const OpArgDef args_save[] = { { "path", 's', "" } };
    static const OpDef ops[] = {
        { "text.new", N_("Novo texto"), op_text_new, NULL, args_new, 1, NULL, -1 },
        { "text.open", N_("Abrir texto"), op_text_open, NULL, args_open, 1, NULL, -1 },
        { "text.save", N_("Salvar texto"), op_text_save, NULL, args_save, 1, NULL, -1 },
        { "text.run", N_("Executar o texto como script"), op_text_run, NULL, NULL, 0, NULL, -1 },
    };
    for (size_t i = 0; i < sizeof ops / sizeof ops[0]; i++) op_register(&ops[i]);
}
