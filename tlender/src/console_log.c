// The Python Console's memory (console_log.h).
#include "console_log.h"

#include <stdlib.h>
#include <string.h>

static ConsoleLine g_lines[CONSOLE_LINES_MAX];
static int g_first, g_count; // a ring
static unsigned g_revision;
static char* g_hist[CONSOLE_HISTORY_MAX];
static int g_hist_count;

int console_line_count(void) { return g_count; }
unsigned console_revision(void) { return g_revision; }

const ConsoleLine* console_line(int index) {
    return index >= 0 && index < g_count ? &g_lines[(g_first + index) % CONSOLE_LINES_MAX] : NULL;
}

static void add_one(int kind, const char* text, size_t len, bool more) {
    char* copy = malloc(len + 1);
    if (!copy) return;
    memcpy(copy, text, len);
    copy[len] = '\0';
    int at;
    if (g_count == CONSOLE_LINES_MAX) { // the oldest goes
        at = g_first;
        free(g_lines[at].text);
        g_first = (g_first + 1) % CONSOLE_LINES_MAX;
    } else {
        at = (g_first + g_count) % CONSOLE_LINES_MAX;
        g_count++;
    }
    g_lines[at].kind = kind;
    g_lines[at].more = more;
    g_lines[at].text = copy;
}

void console_add(int kind, const char* text, bool more) {
    if (!text) return;
    const char* p = text;
    for (;;) {
        const char* e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len && p[len - 1] == '\r') len--;
        if (e || len || p == text) add_one(kind, p, len, more);
        if (!e) break;
        p = e + 1;
        if (!*p) break; // a final line break
    }
    g_revision++;
}

void console_clear(void) {
    for (int i = 0; i < g_count; i++) free(g_lines[(g_first + i) % CONSOLE_LINES_MAX].text);
    g_first = g_count = 0;
    g_revision++;
}

void console_history_add(const char* line) {
    if (!line || !line[0]) return;
    if (g_hist_count && strcmp(g_hist[g_hist_count - 1], line) == 0) return;
    char* copy = malloc(strlen(line) + 1);
    if (!copy) return;
    strcpy(copy, line);
    if (g_hist_count == CONSOLE_HISTORY_MAX) {
        free(g_hist[0]);
        memmove(g_hist, g_hist + 1, sizeof *g_hist * (CONSOLE_HISTORY_MAX - 1));
        g_hist_count--;
    }
    g_hist[g_hist_count++] = copy;
}

int console_history_count(void) { return g_hist_count; }
const char* console_history(int back) { return back >= 1 && back <= g_hist_count ? g_hist[g_hist_count - back] : NULL; }
