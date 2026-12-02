// The command line and the command history (cmd_line.h).
#include "cmd_line.h"

#include <stdio.h>
#include <string.h>

#include "cmd_alias.h"
#include "i18n.h"
#include "keymap.h"
#include "test_log.h"

bool cmd_line_action_ok(int action) {
    if (action < 0 || action >= KM_ACTION_COUNT) return false;
    switch (keymap_action_context((KmAction)action)) {
    case KMC_WINDOW:
    case KMC_VIEW3D:
    case KMC_OBJECT:
    case KMC_EDIT:
    case KMC_MESH:
    case KMC_ARMATURE:
    case KMC_POSE:
    case KMC_CURVE:
    case KMC_SCULPT:
    case KMC_TEXPAINT: return true;
    default: return false;
    }
}

// Folded, with "_" as a space and the spaces at the ends cut.
static void fold_words(const char* text, char* out, size_t cap) {
    cmd_fold(text, out, cap);
    size_t n = strlen(out), a = 0;
    for (size_t i = 0; i < n; i++)
        if (out[i] == '_') out[i] = ' ';
    while (n > 0 && out[n - 1] == ' ') out[--n] = '\0';
    while (out[a] == ' ') a++;
    if (a) memmove(out, out + a, n - a + 1);
}

static void add(CmdMatch* m, int action) {
    for (int i = 0; i < m->count && i < CMD_MATCH_MAX; i++)
        if (m->candidates[i] == action) return;
    if (m->count < CMD_MATCH_MAX) m->candidates[m->count] = action;
    m->count++;
}

int cmd_line_resolve(const char* text, CmdMatch* out) {
    CmdMatch local;
    CmdMatch* m = out ? out : &local;
    memset(m, 0, sizeof *m);
    char q[160], name[200];
    fold_words(text ? text : "", q, sizeof q);
    if (!q[0]) return CMD_RESOLVE_NONE;
    for (int a = 0; a < KM_ACTION_COUNT; a++) { // the id
        if (!cmd_line_action_ok(a)) continue;
        fold_words(keymap_action_id((KmAction)a), name, sizeof name);
        if (strcmp(name, q) == 0) {
            add(m, a);
            return a;
        }
    }
    for (int pass = 0; pass < 2; pass++) { // the whole name or alias, then every word of the text
        for (int a = 0; a < KM_ACTION_COUNT; a++) {
            if (!cmd_line_action_ok(a)) continue;
            const char* label = keymap_action_label((KmAction)a);
            const char *alias = NULL, *source = NULL;
            fold_words(label, name, sizeof name);
            if (pass == 0 ? strcmp(name, q) == 0 : cmd_words_match(label, q)) {
                add(m, a);
                continue;
            }
            if (!cmd_alias_find(i18n_msgid(label), q, &alias, &source)) continue;
            fold_words(alias, name, sizeof name);
            if (pass == 1 || strcmp(name, q) == 0) add(m, a);
        }
        if (m->count == 1) return m->candidates[0];
        if (m->count > 1) return CMD_RESOLVE_AMBIGUOUS;
    }
    return CMD_RESOLVE_NONE;
}

// --- the history --------------------------------------------------------------------------------------------------------

static char s_lines[CMD_HISTORY_MAX][192];
static int s_first, s_count;
static unsigned s_serial;

void cmd_history_add(char source, const char* id, const char* label) {
    if (!id || !id[0]) return;
    test_log_command(source, id, label); // the test record, when it is on (test_log.h)
    int at = (s_first + s_count) % CMD_HISTORY_MAX;
    if (s_count == CMD_HISTORY_MAX) s_first = (s_first + 1) % CMD_HISTORY_MAX; // the oldest leaves
    else s_count++;
    const char* from = source == 'c' ? TR("comando") : source == 'k' ? TR("tecla") : TR("menu");
    if (label && label[0]) snprintf(s_lines[at], sizeof s_lines[0], "[%s] %s  (%s)", from, id, label);
    else snprintf(s_lines[at], sizeof s_lines[0], "[%s] %s", from, id);
    s_serial++;
}

int cmd_history_count(void) { return s_count; }

const char* cmd_history_line(int index) {
    if (index < 0 || index >= s_count) return "";
    return s_lines[(s_first + index) % CMD_HISTORY_MAX];
}

unsigned cmd_history_serial(void) { return s_serial; }

void cmd_history_clear(void) {
    s_first = s_count = 0;
    s_serial++;
}
