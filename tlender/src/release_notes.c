#include "release_notes.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "platform_files.h"
#include "updater.h"

static char* dup_n(const char* s, size_t n) {
    char* d = malloc(n + 1);
    if (!d) return NULL;
    memcpy(d, s, n);
    d[n] = 0;
    return d;
}

static char* dup_trim(const char* s, const char* e) {
    while (s < e && (*s == ' ' || *s == '\t')) s++;
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
    return dup_n(s, (size_t)(e - s));
}

static RnBlock* add_block(RnDoc* d, int type) {
    if (d->block_count == d->block_cap) {
        int nc = d->block_cap ? d->block_cap * 2 : 64;
        RnBlock* nb = realloc(d->blocks, sizeof *nb * (size_t)nc);
        if (!nb) return NULL;
        d->blocks = nb;
        d->block_cap = nc;
    }
    RnBlock* b = &d->blocks[d->block_count++];
    memset(b, 0, sizeof *b);
    b->type = type;
    if (d->section_count) d->sections[d->section_count - 1].block_count++;
    else d->intro_count++;
    return b;
}

// Appends text to the last block (a paragraph or bullet going on over several lines).
static void append_text(RnBlock* b, const char* s, const char* e) {
    char* t = dup_trim(s, e);
    if (!t) return;
    size_t a = b->text ? strlen(b->text) : 0, n = strlen(t);
    char* nt = realloc(b->text, a + n + 2);
    if (nt) {
        if (a) nt[a++] = ' ';
        memcpy(nt + a, t, n + 1);
        b->text = nt;
    }
    free(t);
}

RnKind rn_kind_parse(const char* s) {
    if (!_stricmp(s, "novo") || !_stricmp(s, "new")) return RN_KIND_NEW;
    if (!_stricmp(s, "melhoria") || !_stricmp(s, "improved")) return RN_KIND_IMPROVED;
    if (!_stricmp(s, "desempenho") || !_stricmp(s, "otimizacao") || !_stricmp(s, "otimização") || !_stricmp(s, "perf"))
        return RN_KIND_PERF;
    if (!_stricmp(s, "correcao") || !_stricmp(s, "correção") || !_stricmp(s, "fix")) return RN_KIND_FIX;
    return RN_KIND_NONE;
}

const char* rn_kind_label(RnKind k) {
    switch (k) {
    case RN_KIND_NEW: return N_("Novo");
    case RN_KIND_IMPROVED: return N_("Melhoria");
    case RN_KIND_PERF: return N_("Desempenho");
    case RN_KIND_FIX: return N_("Correção");
    default: return "";
    }
}

static bool is_separator_row(const char* s, const char* e) {
    bool dash = false;
    for (const char* c = s; c < e; c++) {
        if (*c == '-') dash = true;
        else if (*c != '|' && *c != ':' && *c != ' ' && *c != '\t' && *c != '\r') return false;
    }
    return dash;
}

static void parse_row(RnBlock* b, const char* s, const char* e) {
    const char* c = s;
    if (c < e && *c == '|') c++;
    while (c < e && b->cols < RN_MAX_COLS) {
        const char* q = c;
        while (q < e && *q != '|') q++;
        if (q == e) { // text after the last '|' (a row without the closing bar) counts when not blank
            char* cell = dup_trim(c, e);
            if (cell && cell[0]) b->cells[b->cols++] = cell;
            else free(cell);
            break;
        }
        b->cells[b->cols++] = dup_trim(c, q);
        c = q + 1;
    }
}

bool rn_parse(RnDoc* d, const char* text) {
    memset(d, 0, sizeof *d);
    const char* p = text ? text : "";
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
    RnBlock* open = NULL; // a paragraph, bullet or note that continues on the next line
    while (*p) {
        const char* e = p;
        while (*e && *e != '\n') e++;
        const char* s = p;
        const char* next = *e ? e + 1 : e;
        const char* t = e;
        while (t > s && (t[-1] == '\r' || t[-1] == ' ' || t[-1] == '\t')) t--;
        int indent = 0;
        while (s < t && (*s == ' ' || *s == '\t')) {
            s++;
            indent++;
        }
        if (s == t) { // a blank line closes the open block
            open = NULL;
            p = next;
            continue;
        }
        if (s[0] == '#' && s[1] == '#' && s[2] == '#' && s[3] == ' ') {
            RnBlock* b = add_block(d, RN_HEADING);
            if (b) b->text = dup_trim(s + 4, t);
            open = NULL;
        } else if (s[0] == '#' && s[1] == '#' && s[2] == ' ') {
            RnSection* ns = realloc(d->sections, sizeof *ns * (size_t)(d->section_count + 1));
            if (!ns) return false;
            d->sections = ns;
            RnSection* sec = &d->sections[d->section_count++];
            memset(sec, 0, sizeof *sec);
            const char* a = s + 3;
            const char* id = NULL;
            for (const char* c = a; c + 1 < t; c++)
                if (c[0] == '{' && c[1] == '#') id = c;
            if (id) {
                const char* ie = memchr(id, '}', (size_t)(t - id));
                sec->id = dup_trim(id + 2, ie ? ie : t);
                sec->title = dup_trim(a, id);
            } else {
                sec->title = dup_trim(a, t);
                char buf[32];
                snprintf(buf, sizeof buf, "s%d", d->section_count);
                sec->id = dup_n(buf, strlen(buf));
            }
            sec->first_block = d->block_count;
            open = NULL;
        } else if (s[0] == '#' && s[1] == ' ') {
            free(d->title);
            d->title = dup_trim(s + 2, t);
            open = NULL;
        } else if (s[0] == '@') {
            const char* k = s + 1;
            const char* ke = k;
            while (ke < t && !isspace((unsigned char)*ke)) ke++;
            char* v = dup_trim(ke, t);
            if (ke - k == 4 && !strncmp(k, "date", 4)) {
                free(d->date);
                d->date = v;
            } else if (ke - k == 7 && !strncmp(k, "summary", 7)) {
                free(d->summary);
                d->summary = v;
            } else if (ke - k == 4 && !strncmp(k, "kind", 4)) {
                if (d->section_count) d->sections[d->section_count - 1].kind = rn_kind_parse(v ? v : "");
                free(v);
            } else {
                free(v); // unknown keys are ignored (newer notes in an older program)
            }
            open = NULL;
        } else if (s[0] == '!' && s[1] == '[') {
            const char* cb = memchr(s, ']', (size_t)(t - s));
            const char* po = cb && cb + 1 < t && cb[1] == '(' ? cb + 1 : NULL;
            const char* pc = po ? memchr(po, ')', (size_t)(t - po)) : NULL;
            RnBlock* b = add_block(d, RN_IMAGE);
            if (b && cb && po && pc) {
                b->text = dup_trim(s + 2, cb);
                b->image = dup_trim(po + 1, pc);
            } else if (b) {
                b->type = RN_PARA;
                b->text = dup_trim(s, t);
            }
            open = NULL;
        } else if (s[0] == '|') {
            if (is_separator_row(s, t)) {
                if (d->block_count && d->blocks[d->block_count - 1].type == RN_ROW)
                    d->blocks[d->block_count - 1].type = RN_ROW_HEAD;
            } else {
                RnBlock* b = add_block(d, RN_ROW);
                if (b) parse_row(b, s, t);
            }
            open = NULL;
        } else if ((s[0] == '-' || s[0] == '*') && s[1] == ' ') {
            open = add_block(d, RN_BULLET);
            if (open) append_text(open, s + 2, t);
        } else if (s[0] == '>' && (s[1] == ' ' || s + 1 == t)) {
            if (open && open->type == RN_NOTE) append_text(open, s + 1, t);
            else {
                open = add_block(d, RN_NOTE);
                if (open) append_text(open, s + 1, t);
            }
        } else if (open && (open->type == RN_PARA || (open->type == RN_BULLET && indent > 0))) {
            append_text(open, s, t);
        } else {
            open = add_block(d, RN_PARA);
            if (open) append_text(open, s, t);
        }
        p = next;
    }
    if (!d->title) snprintf(d->error, sizeof d->error, "as notas não têm título (# Tlender <versão>)");
    return d->title != NULL;
}

void rn_free(RnDoc* d) {
    for (int i = 0; i < d->block_count; i++) {
        free(d->blocks[i].text);
        free(d->blocks[i].image);
        for (int c = 0; c < d->blocks[i].cols; c++) free(d->blocks[i].cells[c]);
    }
    for (int i = 0; i < d->section_count; i++) {
        free(d->sections[i].id);
        free(d->sections[i].title);
    }
    free(d->blocks);
    free(d->sections);
    free(d->title);
    free(d->date);
    free(d->summary);
    memset(d, 0, sizeof *d);
}

bool rn_cell_number(const char* cell, double* value, char* unit, size_t unit_cap) {
    if (unit_cap) unit[0] = 0;
    const char* s = cell;
    while (*s && !isdigit((unsigned char)*s) && *s != '-') s++;
    if (!*s) return false;
    char num[64];
    size_t n = 0;
    while (*s && n + 1 < sizeof num && (isdigit((unsigned char)*s) || *s == ',' || *s == '.' || *s == '-')) {
        num[n++] = *s == ',' ? '.' : *s;
        s++;
    }
    num[n] = 0;
    // "1.590.000" (thousands): more than one dot means thousands separators
    int dots = 0;
    for (size_t i = 0; i < n; i++) dots += num[i] == '.';
    if (dots > 1) {
        size_t o = 0;
        for (size_t i = 0; i < n; i++)
            if (num[i] != '.') num[o++] = num[i];
        num[o] = 0;
    }
    char* end = NULL;
    double v = strtod(num, &end);
    if (end == num) return false;
    while (*s == ' ') s++;
    size_t u = 0;
    while (*s && u + 1 < unit_cap && !isspace((unsigned char)*s) && *s != '(' && *s != ',') unit[u++] = (char)tolower((unsigned char)*s++);
    if (unit_cap) unit[u] = 0;
    *value = v;
    return true;
}

// Units where more is better (rates); the rest (times, sizes) is better smaller.
static bool higher_is_better(const char* unit) {
    return !strcmp(unit, "fps") || !strcmp(unit, "qps") || !strcmp(unit, "x") || !strcmp(unit, "×") ||
           strstr(unit, "/s") != NULL || !strcmp(unit, "spp");
}

// The same quantity in one scale (ms and s, KB/MB/GB).
static double to_base(double v, const char* unit, char* kind, size_t cap) {
    struct {
        const char* u;
        const char* kind;
        double k;
    } t[] = {
        { "ms", "s", 1e-3 }, { "s", "s", 1.0 },     { "min", "s", 60.0 }, { "µs", "s", 1e-6 }, { "us", "s", 1e-6 },
        { "kb", "b", 1e3 },  { "mb", "b", 1e6 },    { "gb", "b", 1e9 },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        if (!strcmp(unit, t[i].u)) {
            snprintf(kind, cap, "%s", t[i].kind);
            return v * t[i].k;
        }
    snprintf(kind, cap, "%s", unit);
    return v;
}

double rn_gain(const char* before, const char* after) {
    double a, b;
    char ua[32], ub[32];
    if (!rn_cell_number(before, &a, ua, sizeof ua) || !rn_cell_number(after, &b, ub, sizeof ub)) return 0.0;
    if (!ub[0]) snprintf(ub, sizeof ub, "%s", ua); // "2,63 s" vs "0,60": the same unit
    if (!ua[0]) snprintf(ua, sizeof ua, "%s", ub);
    char ka[32], kb[32];
    a = to_base(a, ua, ka, sizeof ka);
    b = to_base(b, ub, kb, sizeof kb);
    if (strcmp(ka, kb) != 0 || a <= 0.0 || b <= 0.0) return 0.0;
    return higher_is_better(ka) ? b / a : a / b;
}

// --- Files ------------------------------------------------------------------------------------------------------------

typedef struct VerList {
    char (*out)[48];
    int n, max;
    const char* dir;
} VerList;

static void add_version(void* user, const TlDirEntry* e) {
    VerList* l = user;
    if (!e->is_dir || l->n >= l->max || !isdigit((unsigned char)e->name[0])) return;
    snprintf(l->out[l->n++], 48, "%s", e->name);
}

static int cmp_desc(const void* a, const void* b) { return tl_version_compare((const char*)b, (const char*)a); }

int rn_list_versions(const char* dir, char (*out)[48], int max) {
    VerList l = { out, 0, max, dir };
    tl_dir_walk(dir, add_version, &l);
    qsort(out, (size_t)l.n, 48, cmp_desc);
    return l.n;
}

bool rn_notes_dir(char* out, size_t cap) {
    const char* env = getenv("TLENDER_DATA_DIR");
    if (env && env[0]) {
        snprintf(out, cap, "%s/release_notes", env);
        if (tl_file_stat(out, NULL, NULL, NULL)) return true;
    }
    char exe[1024];
    if (update_exe_dir(exe, sizeof exe)) {
        snprintf(out, cap, "%s/data/release_notes", exe);
        if (tl_file_stat(out, NULL, NULL, NULL)) return true;
    }
    return false;
}

char* rn_read(const char* dir, const char* version, const char* lang, char* path_out, size_t path_cap) {
    const char* tries[2] = { lang, "pt" };
    for (int i = 0; i < 2; i++) {
        char path[1200];
        snprintf(path, sizeof path, "%s/%s/%s.md", dir, version, tries[i]);
        FILE* f = tl_fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        char* t = n >= 0 ? malloc((size_t)n + 1) : NULL;
        if (t) t[fread(t, 1, (size_t)n, f)] = 0;
        fclose(f);
        if (t && path_out) snprintf(path_out, path_cap, "%s", path);
        return t;
    }
    return NULL;
}
