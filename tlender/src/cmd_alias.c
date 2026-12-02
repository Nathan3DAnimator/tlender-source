// The command search by other programs' names (cmd_alias.h).
#include "cmd_alias.h"
#include "test_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "ui_profile.h"

// Names the profiles don't have: 3ds Max (no profile of it yet) and plain synonyms. Generic function names only.
static const CmdAlias EXTRA[] = {
    { "Aplicar transformação", "Reset XForm", "3ds Max" },
    { "Empty", "Dummy", "3ds Max" },
    { "Empty", "Point Helper", "3ds Max" },
    { "Mesclar", "Weld", "3ds Max" },
    { "Unir", "Attach", "3ds Max" },
    { "Osso", "Bone", "3ds Max" },
    { "Empty", "Vazio", "" },
    { "Empty", "Nulo", "" },
    { "Excluir", "Apagar", "" },
    { "Excluir", "Remover", "" },
    { "Duplicar", "Copiar", "" },
    { "Unir", "Juntar objetos", "" },
    { "Ocultar", "Esconder", "" },
    { "Inserir keyframe", "Chave", "" },
};
#define EXTRA_COUNT ((int)(sizeof EXTRA / sizeof EXTRA[0]))

#define ALIAS_MAX 2048

int cmd_aliases(const CmdAlias** out) {
    static CmdAlias list[ALIAS_MAX];
    static int count = -1;
    if (count < 0) {
        count = 0;
        const UiProfileSet* set = ui_profiles_builtin(NULL);
        for (int p = 0; p < set->count; p++) {
            const UiProfile* u = &set->items[p];
            const JsonValue* terms = u->layer[UIPL_TERMS];
            for (uint32_t i = 0; terms && i < terms->count && count < ALIAS_MAX; i++) {
                const char* id = terms->members[i].key;
                const JsonValue* v = &terms->members[i].value;
                if (id[0] == '@') continue;
                const char* name = v->type == JSON_STRING ? v->str : json_get_str(v, "en", NULL);
                if (!name || !name[0]) continue;
                list[count++] = (CmdAlias){ id, name, u->name };
            }
        }
        for (int i = 0; i < EXTRA_COUNT && count < ALIAS_MAX; i++) list[count++] = EXTRA[i];
    }
    if (out) *out = list;
    return count;
}

// One character folded: ASCII lower case; the Latin-1 letters with accents (UTF-8 C3 xx) as their base letter.
static size_t fold_char(const unsigned char* p, char* out) {
    if (p[0] == 0xC3 && p[1] >= 0x80) {
        unsigned char b = p[1];
        if (b >= 0xA0) b = (unsigned char)(b - 0x20); // the lower-case half onto the upper-case one
        char c = '?';
        if (b <= 0x85) c = 'a';
        else if (b == 0x87) c = 'c';
        else if (b >= 0x88 && b <= 0x8B) c = 'e';
        else if (b >= 0x8C && b <= 0x8F) c = 'i';
        else if (b == 0x91) c = 'n';
        else if (b >= 0x92 && b <= 0x96) c = 'o';
        else if (b >= 0x99 && b <= 0x9C) c = 'u';
        *out = c;
        return 2;
    }
    *out = p[0] >= 'A' && p[0] <= 'Z' ? (char)(p[0] - 'A' + 'a') : (char)p[0];
    return 1;
}

void cmd_fold(const char* text, char* out, size_t cap) {
    size_t n = 0;
    const unsigned char* p = (const unsigned char*)(text ? text : "");
    while (*p && n + 1 < cap) {
        if (p[0] == '#' && p[1] == '#') break;
        p += fold_char(p, &out[n++]);
    }
    if (cap) out[n] = '\0';
}

bool cmd_words_match(const char* text, const char* query) {
    char t[320], q[128];
    cmd_fold(text, t, sizeof t);
    cmd_fold(query, q, sizeof q);
    bool any = false;
    for (char* w = strtok(q, " "); w; w = strtok(NULL, " ")) {
        if (!strstr(t, w)) return false;
        any = true;
    }
    return any;
}

bool cmd_alias_find(const char* msgid, const char* query, const char** alias, const char** source) {
    if (!msgid || !msgid[0] || !query || !query[0]) return false;
    const char* shown = tr(msgid);
    const CmdAlias* list;
    int n = cmd_aliases(&list);
    for (int i = 0; i < n; i++) {
        if (strcmp(list[i].msgid, msgid) != 0 || strcmp(list[i].alias, shown) == 0) continue;
        if (!cmd_words_match(list[i].alias, query)) continue;
        *alias = list[i].alias;
        *source = list[i].source;
        return true;
    }
    // renamed by the profile's glossary: Tlender's own name finds it too
    const char* plain = tr_plain(msgid);
    if (strcmp(plain, shown) != 0 && cmd_words_match(plain, query)) {
        *alias = plain;
        *source = "Tlender";
        return true;
    }
    // the English of the interface, for who knows the command by its English name (Blender's, mostly)
    const char* en = i18n_text(msgid, LANG_EN);
    if (en && strcmp(en, shown) != 0 && cmd_words_match(en, query)) {
        *alias = en;
        *source = "English";
        return true;
    }
    return false;
}

// --- The searches that found nothing -----------------------------------------------------------------------------------

bool cmd_miss_path(char* out, size_t cap) {
    char dir[1024];
    if (!tl_config_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/busca_sem_resultado.txt", dir);
    return true;
}

bool cmd_miss_record(const char* path, const char* term) {
    test_log_search_miss(term); // the test record, when it is on (test_log.h)
    char folded[96];
    cmd_fold(term, folded, sizeof folded);
    size_t n = strlen(folded);
    while (n && folded[n - 1] == ' ') folded[--n] = '\0';
    const char* t = folded;
    while (*t == ' ') t++;
    if (strlen(t) < 3 || strchr(t, '\n') || strchr(t, '\r')) return false;

    static char lines[CMD_MISS_MAX + 1][96];
    int count = 0;
    FILE* f = tl_fopen(path, "rb");
    if (f) {
        char line[200];
        while (fgets(line, sizeof line, f)) {
            size_t k = strlen(line);
            while (k && (line[k - 1] == '\n' || line[k - 1] == '\r')) line[--k] = '\0';
            if (!k || strcmp(line, t) == 0) continue; // the term goes to the end, once
            if (count == CMD_MISS_MAX) { // full: the oldest leaves
                memmove(lines[0], lines[1], sizeof lines[0] * (CMD_MISS_MAX - 1));
                count--;
            }
            snprintf(lines[count++], sizeof lines[0], "%s", line);
        }
        fclose(f);
    }
    if (count == CMD_MISS_MAX) {
        memmove(lines[0], lines[1], sizeof lines[0] * (CMD_MISS_MAX - 1));
        count--;
    }
    snprintf(lines[count++], sizeof lines[0], "%s", t);
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = tl_fopen(tmp, "wb");
    if (!f) return false;
    for (int i = 0; i < count; i++) fprintf(f, "%s\n", lines[i]);
    if (fclose(f) != 0) {
        tl_remove_file(tmp);
        return false;
    }
    return tl_replace_file(tmp, path);
}
