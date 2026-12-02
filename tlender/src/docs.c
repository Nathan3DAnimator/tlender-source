#include "docs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "platform_files.h"
#include "screen.h"
#include "updater.h"
#include "view3d.h"

// The manuals, embedded by the build (tools/embed_text.cmake), NUL-terminated.
static const unsigned char k_manual_pt[] = {
#include "manual_pt.md.inc"
};
static const unsigned char k_manual_en[] = {
#include "manual_en.md.inc"
};
static const unsigned char k_manual_es[] = {
#include "manual_es.md.inc"
};

const char* docs_source(int lang) {
    switch (lang) {
    case LANG_EN: return (const char*)k_manual_en;
    case LANG_ES: return (const char*)k_manual_es;
    default: return (const char*)k_manual_pt;
    }
}

// --- Parser ---------------------------------------------------------------------------------------------------------

static char* dup_range(const char* a, const char* b) {
    while (a < b && (*a == ' ' || *a == '\t')) a++;
    while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r')) b--;
    size_t n = (size_t)(b - a);
    char* s = malloc(n + 1);
    if (!s) return NULL;
    memcpy(s, a, n);
    s[n] = '\0';
    return s;
}

// Appends " more" to *s (a paragraph or bullet continued on the next line).
static void append_text(char** s, const char* more) {
    size_t a = strlen(*s), b = strlen(more);
    char* n = realloc(*s, a + b + 2);
    if (!n) return;
    n[a] = ' ';
    memcpy(n + a + 1, more, b + 1);
    *s = n;
}

static DocBlock* block_push(Doc* d, int type, char* text, char* text2) {
    if (d->block_count == d->block_cap) {
        int cap = d->block_cap ? d->block_cap * 2 : 256;
        DocBlock* n = realloc(d->blocks, sizeof *n * (size_t)cap);
        if (!n) {
            free(text);
            free(text2);
            return NULL;
        }
        d->blocks = n;
        d->block_cap = cap;
    }
    DocBlock* b = &d->blocks[d->block_count++];
    b->type = type;
    b->text = text ? text : dup_range("", "");
    b->text2 = text2;
    return b;
}

// "Title {#id}": the title and the id (NULL when there is none).
static void split_title(const char* a, const char* b, char** title, char** id) {
    const char* open = NULL;
    for (const char* p = a; p + 1 < b; p++)
        if (p[0] == '{' && p[1] == '#') open = p;
    const char* close = open ? memchr(open, '}', (size_t)(b - open)) : NULL;
    if (open && close) {
        *title = dup_range(a, open);
        *id = dup_range(open + 2, close);
    } else {
        *title = dup_range(a, b);
        *id = NULL;
    }
}

// A bare file name (no folder) ending in .png, .jpg or .jpeg.
static bool image_name_ok(const char* f) {
    if (!f[0] || f[0] == '.' || strpbrk(f, "/\\: ")) return false;
    const char* dot = strrchr(f, '.');
    return dot && (!strcmp(dot, ".png") || !strcmp(dot, ".jpg") || !strcmp(dot, ".jpeg"));
}

static void set_error(Doc* d, int line, const char* what) {
    if (!d->error[0]) snprintf(d->error, sizeof d->error, "linha %d: %s", line, what);
}

// Closes the open topic or chapter introduction: its blocks end here.
static void close_section(Doc* d) {
    if (d->topic_count > 0 && d->topics[d->topic_count - 1].block_count < 0) {
        DocTopic* t = &d->topics[d->topic_count - 1];
        t->block_count = d->block_count - t->first_block;
    }
    if (d->chapter_count > 0 && d->chapters[d->chapter_count - 1].block_count < 0) {
        DocChapter* c = &d->chapters[d->chapter_count - 1];
        c->block_count = d->block_count - c->first_block;
    }
}

bool docs_parse(Doc* d, const char* text) {
    memset(d, 0, sizeof *d);
    if (!text) return false;
    int topic_cap = 0, chapter_cap = 0;
    int open = -1; // paragraph / bullet / note being continued (block index)
    bool in_table = false;
    int line_no = 0;
    const char* p = text;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3; // BOM
    while (*p) {
        const char* e = p;
        while (*e && *e != '\n') e++;
        const char* next = *e ? e + 1 : e;
        const char* end = e;
        if (end > p && end[-1] == '\r') end--;
        line_no++;
        const char* s = p;
        while (s < end && (*s == ' ' || *s == '\t')) s++;
        bool indented = s > p;
        bool blank = s == end;
        p = next;
        if (blank) {
            open = -1;
            in_table = false;
            continue;
        }
        bool outside = d->chapter_count == 0;
        if (s[0] == '#' && (s + 1 < end && s[1] == ' ')) { // chapter
            close_section(d);
            if (d->chapter_count == chapter_cap) {
                chapter_cap = chapter_cap ? chapter_cap * 2 : 16;
                DocChapter* n = realloc(d->chapters, sizeof *n * (size_t)chapter_cap);
                if (!n) return false;
                d->chapters = n;
            }
            DocChapter* c = &d->chapters[d->chapter_count++];
            memset(c, 0, sizeof *c);
            split_title(s + 2, end, &c->title, &c->id);
            if (!c->id) set_error(d, line_no, "capítulo sem {#id}");
            c->first_topic = d->topic_count;
            c->first_block = d->block_count;
            c->block_count = -1;
            open = -1;
            continue;
        }
        if (s[0] == '#' && s + 2 < end && s[1] == '#' && s[2] == ' ') { // topic
            close_section(d);
            if (outside) {
                set_error(d, line_no, "tópico fora de um capítulo");
                continue;
            }
            if (d->topic_count == topic_cap) {
                topic_cap = topic_cap ? topic_cap * 2 : 64;
                DocTopic* n = realloc(d->topics, sizeof *n * (size_t)topic_cap);
                if (!n) return false;
                d->topics = n;
            }
            DocTopic* t = &d->topics[d->topic_count++];
            memset(t, 0, sizeof *t);
            split_title(s + 3, end, &t->title, &t->id);
            if (!t->id) set_error(d, line_no, "tópico sem {#id}");
            t->tags = dup_range("", "");
            t->chapter = d->chapter_count - 1;
            t->first_block = d->block_count;
            t->block_count = -1;
            d->chapters[d->chapter_count - 1].topic_count++;
            open = -1;
            continue;
        }
        if (outside) {
            set_error(d, line_no, "texto antes do primeiro capítulo");
            continue;
        }
        if (s[0] == '#' && s + 3 < end && s[1] == '#' && s[2] == '#' && s[3] == ' ') {
            block_push(d, DOC_HEADING, dup_range(s + 4, end), NULL);
            open = -1;
            continue;
        }
        if (s[0] == '@') {
            open = -1;
            const char* w = s + 1;
            const char* we = w;
            while (we < end && *we != ' ') we++;
            size_t n = (size_t)(we - w);
            if (n == 4 && !strncmp(w, "tags", 4)) {
                if (d->topic_count > 0 && d->topics[d->topic_count - 1].block_count < 0) {
                    DocTopic* t = &d->topics[d->topic_count - 1];
                    free(t->tags);
                    t->tags = dup_range(we, end);
                }
            } else if (n == 3 && !strncmp(w, "see", 3)) {
                block_push(d, DOC_SEE, dup_range(we, end), NULL);
            } else if (n == 6 && !strncmp(w, "keymap", 6)) {
                block_push(d, DOC_KEYMAP, dup_range(we, end), NULL);
            } else {
                set_error(d, line_no, "@comando desconhecido");
            }
            continue;
        }
        if (s[0] == '|') {
            // Separator under the header: the previous row becomes the header.
            bool sep = true;
            for (const char* q = s; q < end; q++)
                if (*q != '|' && *q != '-' && *q != ':' && *q != ' ') sep = false;
            if (sep) {
                if (in_table && d->block_count > 0 && d->blocks[d->block_count - 1].type == DOC_ROW)
                    d->blocks[d->block_count - 1].type = DOC_ROW_HEAD;
                continue;
            }
            const char* c1 = s + 1;
            const char* bar = memchr(c1, '|', (size_t)(end - c1));
            if (!bar) bar = end;
            const char* c2 = bar < end ? bar + 1 : end;
            const char* bar2 = c2 < end ? memchr(c2, '|', (size_t)(end - c2)) : NULL;
            if (!bar2) bar2 = end;
            block_push(d, DOC_ROW, dup_range(c1, bar), dup_range(c2, bar2));
            in_table = true;
            open = -1;
            continue;
        }
        if (s[0] == '-' && s + 1 < end && s[1] == ' ') {
            DocBlock* b = block_push(d, DOC_BULLET, dup_range(s + 2, end), NULL);
            open = b ? d->block_count - 1 : -1;
            continue;
        }
        if (s[0] == '>') {
            char* t = dup_range(s + 1, end);
            if (open >= 0 && d->blocks[open].type == DOC_NOTE) {
                append_text(&d->blocks[open].text, t);
                free(t);
            } else {
                block_push(d, DOC_NOTE, t, NULL);
                open = d->block_count - 1;
            }
            continue;
        }
        if (s[0] == '!' && s + 1 < end && s[1] == '[') { // a screenshot, alone on its line
            const char* mid = NULL;
            for (const char* q = s + 2; q + 1 < end && !mid; q++)
                if (q[0] == ']' && q[1] == '(') mid = q;
            const char* last = end;
            while (last > s && (last[-1] == ' ' || last[-1] == '\t')) last--;
            char* file = mid && last[-1] == ')' ? dup_range(mid + 2, last - 1) : NULL;
            if (!file || !image_name_ok(file)) {
                free(file);
                set_error(d, line_no, "imagem inválida: ![legenda](arquivo.png)");
            } else {
                block_push(d, DOC_IMAGE, dup_range(s + 2, mid), file);
            }
            open = -1;
            continue;
        }
        // Text: continues the open paragraph (or an indented bullet), else starts a paragraph.
        char* t = dup_range(s, end);
        if (open >= 0 && (d->blocks[open].type == DOC_PARA || d->blocks[open].type == DOC_NOTE ||
                          (d->blocks[open].type == DOC_BULLET && indented))) {
            append_text(&d->blocks[open].text, t);
            free(t);
        } else {
            block_push(d, DOC_PARA, t, NULL);
            open = d->block_count - 1;
        }
    }
    close_section(d);
    // Ids are unique across chapters and topics (links name either).
    for (int i = 0; i < d->topic_count; i++)
        for (int j = 0; j < i; j++)
            if (d->topics[i].id && d->topics[j].id && !strcmp(d->topics[i].id, d->topics[j].id))
                set_error(d, 0, "id de tópico repetido");
    for (int i = 0; i < d->chapter_count; i++)
        if (d->chapters[i].id && docs_find_topic(d, d->chapters[i].id) >= 0) set_error(d, 0, "id de capítulo igual a um tópico");
    return d->error[0] == '\0';
}

void docs_free(Doc* d) {
    for (int i = 0; i < d->block_count; i++) {
        free(d->blocks[i].text);
        free(d->blocks[i].text2);
    }
    for (int i = 0; i < d->topic_count; i++) {
        free(d->topics[i].id);
        free(d->topics[i].title);
        free(d->topics[i].tags);
    }
    for (int i = 0; i < d->chapter_count; i++) {
        free(d->chapters[i].id);
        free(d->chapters[i].title);
    }
    free(d->blocks);
    free(d->topics);
    free(d->chapters);
    memset(d, 0, sizeof *d);
}

const Doc* docs_get(int lang) {
    static Doc docs[LANG_COUNT];
    static bool parsed[LANG_COUNT];
    if (lang < 0 || lang >= LANG_COUNT) lang = LANG_PT_BR;
    if (!parsed[lang]) {
        docs_parse(&docs[lang], docs_source(lang));
        parsed[lang] = true;
    }
    return &docs[lang];
}

int docs_find_topic(const Doc* d, const char* id) {
    if (!id) return -1;
    for (int i = 0; i < d->topic_count; i++)
        if (d->topics[i].id && !strcmp(d->topics[i].id, id)) return i;
    return -1;
}

int docs_find_chapter(const Doc* d, const char* id) {
    if (!id) return -1;
    for (int i = 0; i < d->chapter_count; i++)
        if (d->chapters[i].id && !strcmp(d->chapters[i].id, id)) return i;
    return -1;
}

// --- Search -----------------------------------------------------------------------------------------------------------

// One UTF-8 character folded to lower-case ASCII (Latin-1 letters lose the accent); returns the bytes read.
static int fold_char(const unsigned char* p, char* out) {
    if (p[0] < 0x80) {
        *out = (char)(p[0] >= 'A' && p[0] <= 'Z' ? p[0] + 32 : p[0]);
        return 1;
    }
    if (p[0] == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) {
        static const char latin[65] = "aaaaaaaceeeeiiiidnooooo*ouuuuyts" "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
        *out = latin[p[1] - 0x80];
        return 2;
    }
    int n = (p[0] & 0xE0) == 0xC0 ? 2 : ((p[0] & 0xF0) == 0xE0 ? 3 : 4);
    for (int i = 1; i < n; i++)
        if (!p[i]) return i;
    *out = ' ';
    return n;
}

void docs_fold(const char* s, char* out, size_t cap) {
    size_t n = 0;
    const unsigned char* p = (const unsigned char*)s;
    while (*p && n + 1 < cap) p += fold_char(p, &out[n++]);
    out[n] = '\0';
}

// The query split into folded words (at most 8).
typedef struct Words {
    char buf[128];
    const char* w[8];
    int n;
} Words;

static void words_split(const char* query, Words* q) {
    docs_fold(query, q->buf, sizeof q->buf);
    q->n = 0;
    for (char* t = strtok(q->buf, " \t"); t && q->n < 8; t = strtok(NULL, " \t")) q->w[q->n++] = t;
}

static int count_in(const char* folded, const char* w) {
    int n = 0;
    size_t len = strlen(w);
    for (const char* p = strstr(folded, w); p; p = strstr(p + len, w)) n++;
    return n;
}

bool docs_match(const char* text, const char* query) {
    Words q;
    words_split(query, &q);
    if (q.n == 0) return false;
    size_t cap = strlen(text) * 2 + 1;
    char* t = malloc(cap);
    if (!t) return false;
    docs_fold(text, t, cap);
    bool all = true;
    for (int i = 0; i < q.n && all; i++) all = strstr(t, q.w[i]) != NULL;
    free(t);
    return all;
}

bool docs_match_any(const char* text, const char* query) {
    Words q;
    words_split(query, &q);
    if (q.n == 0) return false;
    size_t cap = strlen(text) * 2 + 1;
    char* t = malloc(cap);
    if (!t) return false;
    docs_fold(text, t, cap);
    bool any = false;
    for (int i = 0; i < q.n && !any; i++) any = strlen(q.w[i]) >= 2 && strstr(t, q.w[i]) != NULL;
    free(t);
    return any;
}

static const char* const k_ctx_names[KMC_COUNT] = { "WINDOW", "VIEW3D",      "OBJECT",    "EDIT",  "POSE",  "PAINT",
                                                    "TIMELINE", "OUTLINER", "UV", "ANIM_EDITOR", "ANIMGRAPH", "MANUAL", "IMAGE", "NODE", "PROPERTIES",
                                                    "PICKER", "MESH", "ARMATURE", "CURVE", "SCULPT", "ASSETS", "TEXPAINT", "MODAL",
                                                    "SEQUENCER", "CLIP", "ROTO", "GPENCIL", "GPENCIL_EDIT" };

int docs_context_from_name(const char* name) {
    if (!name) return -1;
    if (!strcmp(name, "ALL")) return KMC_COUNT;
    for (int c = 0; c < KMC_COUNT; c++)
        if (!strcmp(name, k_ctx_names[c])) return c;
    return -1;
}

int docs_action_from_id(const char* id) {
    for (int a = 0; a < KM_ACTION_COUNT; a++)
        if (!strcmp(keymap_action_id((KmAction)a), id)) return a;
    return -1;
}

static const Keymap* keymap_or_default(const Keymap* km) {
    static Keymap defaults;
    static bool have_defaults;
    if (km) return km;
    if (!have_defaults) {
        keymap_default(&defaults);
        have_defaults = true;
    }
    return &defaults;
}

void docs_expand(const char* text, const Keymap* km, char* out, size_t cap) {
    km = keymap_or_default(km);
    size_t n = 0;
    const char* p = text;
    while (*p && n + 1 < cap) {
        if (!strncmp(p, "{key:", 5)) {
            const char* close = strchr(p, '}');
            char id[64];
            size_t len = close ? (size_t)(close - p - 5) : 0;
            if (close && len < sizeof id) {
                memcpy(id, p + 5, len);
                id[len] = '\0';
                int a = docs_action_from_id(id);
                char chord[96];
                if (a >= 0) keymap_display_action(km, (KmAction)a, chord, sizeof chord);
                else snprintf(chord, sizeof chord, "?%s?", id);
                if (!chord[0]) snprintf(chord, sizeof chord, "%s", TR("(sem atalho)"));
                for (const char* c = chord; *c && n + 1 < cap; c++) out[n++] = *c;
                p = close + 1;
                continue;
            }
        }
        out[n++] = *p++;
    }
    out[n] = '\0';
}

// --- Links ------------------------------------------------------------------------------------------------------------

// The kind of a link's target and what it names (into out), DOC_LINK_NONE when it is no link.
static int link_target(const char* a, const char* b, char* out, size_t cap) {
    size_t n = (size_t)(b - a);
    if (n == 0 || n >= cap || memchr(a, ' ', n)) return DOC_LINK_NONE;
    int kind = DOC_LINK_NONE;
    if (a[0] == '#') {
        kind = DOC_LINK_PAGE;
        a++, n--;
    } else if ((n > 8 && !strncmp(a, "https://", 8)) || (n > 7 && !strncmp(a, "http://", 7))) {
        kind = DOC_LINK_WEB;
    } else if (n > 8 && !strncmp(a, "example:", 8)) {
        kind = DOC_LINK_EXAMPLE;
        a += 8, n -= 8;
    }
    if (kind == DOC_LINK_NONE || n == 0) return DOC_LINK_NONE;
    memcpy(out, a, n);
    out[n] = '\0';
    return kind;
}

// A "[label](target)" starting at p: its parts and where it ends, DOC_LINK_NONE when p starts none.
static int link_at(const char* p, const char** label, int* label_len, const char** after, char* target, size_t cap) {
    if (*p != '[') return DOC_LINK_NONE;
    const char* close = p + 1;
    while (*close && *close != ']' && *close != '[') close++;
    if (close[0] != ']' || close[1] != '(' || close == p + 1) return DOC_LINK_NONE;
    const char* end = strchr(close + 2, ')');
    if (!end) return DOC_LINK_NONE;
    int kind = link_target(close + 2, end, target, cap);
    if (kind != DOC_LINK_NONE) {
        *label = p + 1;
        *label_len = (int)(close - p - 1);
        *after = end + 1;
    }
    return kind;
}

// A "**bold**" starting at p (no space inside next to the marks, closed on the same text): its inner part and its end.
static bool bold_at(const char* p, const char** inner, int* inner_len, const char** after) {
    if (p[0] != '*' || p[1] != '*' || !p[2] || p[2] == ' ' || p[2] == '*') return false;
    const char* e = strstr(p + 2, "**");
    if (!e || e[-1] == ' ') return false;
    *inner = p + 2;
    *inner_len = (int)(e - p - 2);
    *after = e + 2;
    return true;
}

bool docs_next_span(const char** cursor, DocSpan* out) {
    const char* p = *cursor;
    if (!*p) return false;
    out->bold = false;
    const char* binner;
    int blen;
    const char* bafter;
    if (bold_at(p, &binner, &blen, &bafter)) {
        out->text = binner;
        out->len = blen;
        out->kind = DOC_LINK_NONE;
        out->bold = true;
        out->target[0] = 0;
        *cursor = bafter;
        return true;
    }
    const char* label;
    const char* after;
    int len;
    int kind = link_at(p, &label, &len, &after, out->target, sizeof out->target);
    if (kind != DOC_LINK_NONE) {
        out->text = label;
        out->len = len;
        out->kind = kind;
        *cursor = after;
        return true;
    }
    const char* q = p + 1;
    char skip[DOC_TARGET_LEN];
    while (*q && !(*q == '[' && link_at(q, &label, &len, &after, skip, sizeof skip) != DOC_LINK_NONE) &&
           !bold_at(q, &binner, &blen, &bafter))
        q++;
    out->text = p;
    out->len = (int)(q - p);
    out->kind = DOC_LINK_NONE;
    out->target[0] = '\0';
    *cursor = q;
    return true;
}

bool docs_has_links(const char* text) {
    DocSpan s;
    while (docs_next_span(&text, &s))
        if (s.kind != DOC_LINK_NONE || s.bold) return true;
    return false;
}

void docs_plain(const char* text, char* out, size_t cap) {
    size_t n = 0;
    DocSpan s;
    if (!cap) return;
    while (docs_next_span(&text, &s))
        for (int i = 0; i < s.len && n + 1 < cap; i++) out[n++] = s.text[i];
    out[n] = '\0';
}

// --- Screenshots --------------------------------------------------------------------------------------------------------

bool docs_data_dir(char* out, size_t cap) {
    const char* env = getenv("TLENDER_DATA_DIR");
    if (env && env[0]) {
        snprintf(out, cap, "%s/manual", env);
        if (tl_file_stat(out, NULL, NULL, NULL)) return true;
    }
    char exe[1024];
    if (update_exe_dir(exe, sizeof exe)) {
        snprintf(out, cap, "%s/data/manual", exe);
        if (tl_file_stat(out, NULL, NULL, NULL)) return true;
    }
    return false;
}

bool docs_image_path(const char* dir, int lang, const char* file, char* out, size_t cap) {
    const char* code = lang == LANG_EN ? "en" : lang == LANG_ES ? "es" : "pt";
    snprintf(out, cap, "%s/img/%s/%s", dir, code, file);
    if (tl_file_stat(out, NULL, NULL, NULL)) return true;
    snprintf(out, cap, "%s/img/%s", dir, file);
    return tl_file_stat(out, NULL, NULL, NULL);
}

// A block's searchable text: its text with the shortcuts filled in (a keymap table: its actions and shortcuts).
static char* block_search_text(const DocBlock* b, const Keymap* km) {
    size_t cap = strlen(b->text) + (b->text2 ? strlen(b->text2) : 0) + 512;
    if (b->type == DOC_KEYMAP) cap += (size_t)KM_ACTION_COUNT * 160;
    char* t = malloc(cap);
    if (!t) return NULL;
    docs_expand(b->text, km, t, cap);
    if (b->text2 && b->type != DOC_IMAGE) {
        size_t n = strlen(t);
        t[n++] = ' ';
        docs_expand(b->text2, km, t + n, cap - n);
    }
    if (b->type == DOC_KEYMAP) {
        int ctx = docs_context_from_name(b->text);
        for (int a = 0; a < KM_ACTION_COUNT; a++) {
            if (ctx != KMC_COUNT && (int)keymap_action_context((KmAction)a) != ctx) continue;
            char chord[96];
            keymap_display_action(keymap_or_default(km), (KmAction)a, chord, sizeof chord);
            size_t n = strlen(t);
            snprintf(t + n, cap - n, " %s %s", keymap_action_label((KmAction)a), chord);
        }
    }
    size_t fcap = strlen(t) * 2 + 1;
    char* f = malloc(fcap);
    char* bare = malloc(cap); // the links' addresses are not searched
    if (bare) docs_plain(t, bare, cap);
    if (f) docs_fold(bare ? bare : t, f, fcap);
    free(bare);
    free(t);
    return f;
}

int docs_search(const Doc* d, const Keymap* km, const char* query, DocHit* out, int max) {
    Words q;
    words_split(query, &q);
    if (q.n == 0) return 0;
    int count = 0;
    for (int ti = 0; ti < d->topic_count; ti++) {
        const DocTopic* t = &d->topics[ti];
        char title[256], tags[512];
        docs_fold(t->title, title, sizeof title);
        docs_fold(t->tags, tags, sizeof tags);
        // Each word must be somewhere in the topic; the score favors the title, then the tags, then the text.
        int score = 0, first = -1;
        bool all = true;
        char** texts = calloc((size_t)(t->block_count > 0 ? t->block_count : 1), sizeof *texts);
        if (!texts) continue;
        for (int b = 0; b < t->block_count; b++) texts[b] = block_search_text(&d->blocks[t->first_block + b], km);
        for (int i = 0; i < q.n && all; i++) {
            int in_title = count_in(title, q.w[i]), in_tags = count_in(tags, q.w[i]), in_text = 0;
            for (int b = 0; b < t->block_count; b++) {
                int c = texts[b] ? count_in(texts[b], q.w[i]) : 0;
                in_text += c;
            }
            if (in_title + in_tags + in_text == 0) all = false;
            score += in_title * 40 + in_tags * 15 + (in_text < 10 ? in_text : 10) * 3;
            if (!strncmp(title, q.w[i], strlen(q.w[i]))) score += 30; // the title starts with the word
        }
        // The block to jump to: the first one with the most words of the query.
        if (all)
            for (int b = 0, most = 0; b < t->block_count; b++) {
                int words = 0;
                for (int i = 0; i < q.n && texts[b]; i++) words += strstr(texts[b], q.w[i]) != NULL;
                if (words > most) {
                    most = words;
                    first = b;
                }
            }
        for (int b = 0; b < t->block_count; b++) free(texts[b]);
        free(texts);
        if (!all) continue;
        DocHit h = { ti, score, first >= 0 ? t->first_block + first : -1 };
        // Insertion into the sorted list (best first; the manual's order breaks ties).
        int at = count < max ? count : max;
        while (at > 0 && out[at - 1].score < h.score) at--;
        if (at >= max) continue;
        int last = count < max ? count : max - 1;
        memmove(&out[at + 1], &out[at], sizeof *out * (size_t)(last - at));
        out[at] = h;
        if (count < max) count++;
    }
    return count;
}

// --- Context help ------------------------------------------------------------------------------------------------------

const char* docs_topic_for_editor(int editor, int mode, int object) {
    switch (editor) {
    case ED_VIEW3D:
        if (mode == MODE_EDIT) return object == DOCS_OB_ARMATURE ? "bones-edit" : (object == DOCS_OB_CURVE ? "curve-edit" : "edit-mode");
        if (mode == MODE_POSE) return "pose-mode";
        if (mode == MODE_WEIGHT_PAINT) return "weight-paint";
        if (mode == MODE_SCULPT) return "sculpt-mode";
        if (mode == MODE_SCULPT_CURVES) return "hair-sculpt";
        if (mode == MODE_TEXTURE_PAINT) return "texture-paint";
        if (mode == MODE_VERTEX_PAINT) return "vertex-paint";
        if (mode == MODE_PAINT_GPENCIL || mode == MODE_EDIT_GPENCIL) return "grease-pencil";
        return "viewport-navigation";
    case ED_SHADER: return "shader-editor";
    case ED_COMPOSITOR: return "compositor";
    case ED_SIMNODES: return "simulation-nodes";
    case ED_CROWDNODES: return "crowd-nodes";
    case ED_TIMELINE: return "timeline";
    case ED_OUTLINER: return "outliner";
    case ED_PROPERTIES: return "properties";
    case ED_UV: return "uv-editor";
    case ED_DOPESHEET: return "dope-sheet";
    case ED_GRAPH: return "graph-editor";
    case ED_ANIMGRAPH: return "animgraph-editor";
    case ED_ANIMLAYERS: return "anim-layers";
    case ED_PICKER: return "picker";
    case ED_MANUAL: return "manual";
    case ED_IMAGE: return "image-editor";
    case ED_ASSETS: return "asset-browser";
    case ED_TEX2D: return "texture-2d-view";
    case ED_TEXLAYERS: return "texture-layers";
    case ED_TEXPROPS: return "texture-paint";
    case ED_TEXSHELF: return "texture-shelf";
    case ED_LIGHTS: return "light-editor";
    case ED_SEQUENCER: return "sequencer";
    case ED_SEQ_PREVIEW: return "video-editing";
    case ED_FACECTRL: return "face-controls";
    case ED_POSELIB: return "pose-library";
    case ED_TEXT: return "text-editor";
    case ED_CONSOLE: return "python-console";
    case ED_NLA: return "nla-editor";
    case ED_GEONODES: return "geometry-nodes";
    case ED_SPREADSHEET: return "geometry-nodes";
    case ED_TEXGRAPH: return "texture-graph";
    case ED_MOCAP: return "mocap";
    case ED_RETARGET: return "retarget";
    case ED_ANIM_TIMELINE: return "anim-timeline";
    case ED_CLIP: return "motion-tracking";
    case ED_ROTO: return "rotoscoping";
    default: return "welcome";
    }
}
