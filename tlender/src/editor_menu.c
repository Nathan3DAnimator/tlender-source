// The editor type menu's organization (editor_menu.h).
#include "editor_menu.h"

#include <stdio.h>
#include <string.h>

#include "i18n.h"

const char* editor_menu_style_name(int style) {
    static const char* names[EMS_COUNT] = { N_("Padrão"), N_("Por função"), N_("Personalizado") };
    return style >= 0 && style < EMS_COUNT ? names[style] : names[0];
}

static int group_add(EditorMenu* m, const char* name, bool msgid) {
    if (m->ngroups >= EM_MAX_GROUPS) return -1;
    int g = m->ngroups++;
    snprintf(m->name[g], EM_NAME_LEN, "%s", name);
    m->name_msgid[g] = msgid;
    m->count[g] = 0;
    return g;
}

static bool in_group(const EditorMenu* m, int g, int editor) {
    for (int k = 0; k < m->count[g]; k++)
        if (m->editors[g][k] == editor) return true;
    return false;
}

bool editor_menu_add_editor(EditorMenu* m, int g, int editor) {
    if (g < 0 || g >= m->ngroups || editor < 0 || editor >= ED_COUNT || in_group(m, g, editor) || m->count[g] >= ED_COUNT)
        return false;
    m->editors[g][m->count[g]++] = editor;
    return true;
}

// Every editor that no group has goes to "Others" (made when needed).
static void complete(EditorMenu* m) {
    bool seen[ED_COUNT] = { false };
    for (int g = 0; g < m->ngroups; g++)
        for (int k = 0; k < m->count[g]; k++) seen[m->editors[g][k]] = true;
    int others = -1;
    for (int e = 0; e < ED_COUNT; e++) {
        if (seen[e]) continue;
        if (others < 0) {
            others = group_add(m, N_("Outros"), true);
            if (others < 0) others = m->ngroups - 1; // full: the last group takes them
        }
        editor_menu_add_editor(m, others, e);
    }
}

static void build_default(EditorMenu* m) {
    memset(m, 0, sizeof *m);
    for (int g = 0; g < EDG_COUNT; g++) {
        int k = group_add(m, editor_group_name(g), true);
        int eds[ED_COUNT];
        int n = editor_group_editors(g, eds, ED_COUNT);
        for (int i = 0; i < n; i++) editor_menu_add_editor(m, k, eds[i]);
    }
}

static void build_by_function(EditorMenu* m) {
    memset(m, 0, sizeof *m);
    static const struct {
        const char* name;
        int eds[14];
    } k_groups[] = {
        { N_("Animadores"),
          { ED_VIEW3D, ED_ANIM_TIMELINE, ED_DOPESHEET, ED_GRAPH, ED_ANIMLAYERS, ED_NLA, ED_PICKER, ED_POSELIB, ED_FACECTRL,
            ED_ANIMGRAPH, ED_TIMELINE, ED_RETARGET, -1 } },
        { N_("Modelagem"), { ED_VIEW3D, ED_UV, ED_IMAGE, ED_GEONODES, ED_SPREADSHEET, ED_OUTLINER, ED_PROPERTIES, ED_ASSETS, -1 } },
        { N_("Texturização"), { ED_TEX2D, ED_TEXLAYERS, ED_TEXPROPS, ED_TEXSHELF, ED_TEXGRAPH, ED_SHADER, ED_IMAGE, ED_UV, -1 } },
        { N_("VFX"), { ED_COMPOSITOR, ED_CLIP, ED_ROTO, ED_SEQUENCER, ED_SEQ_PREVIEW, ED_LIGHTS, ED_MOCAP, ED_RETARGET, -1 } },
        { N_("Simulação"), { ED_SIMNODES, ED_CROWDNODES, ED_VIEW3D, ED_TIMELINE, ED_PROPERTIES, -1 } },
        { N_("Geral"), { ED_OUTLINER, ED_PROPERTIES, ED_ASSETS, ED_TEXT, ED_CONSOLE, ED_MANUAL, -1 } },
    };
    for (size_t g = 0; g < sizeof k_groups / sizeof *k_groups; g++) {
        int k = group_add(m, k_groups[g].name, true);
        for (int i = 0; k_groups[g].eds[i] >= 0; i++) editor_menu_add_editor(m, k, k_groups[g].eds[i]);
    }
}

bool editor_menu_parse(const char* text, EditorMenu* out) {
    memset(out, 0, sizeof *out);
    if (!text) return false;
    const char* p = text;
    while (*p) {
        const char* end = strchr(p, ';');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        const char* eq = memchr(p, '=', len);
        if (eq) {
            char name[EM_NAME_LEN];
            size_t nl = (size_t)(eq - p) < sizeof name - 1 ? (size_t)(eq - p) : sizeof name - 1;
            memcpy(name, p, nl);
            name[nl] = '\0';
            int g = group_add(out, name[0] ? name : "?", false);
            if (g < 0) break;
            const char* q = eq + 1;
            while (q < p + len) {
                const char* c = memchr(q, ',', (size_t)(p + len - q));
                size_t cl = c ? (size_t)(c - q) : (size_t)(p + len - q);
                char code[64];
                if (cl < sizeof code) {
                    memcpy(code, q, cl);
                    code[cl] = '\0';
                    int e = editor_type_from_code(code);
                    if (e >= 0) editor_menu_add_editor(out, g, e);
                }
                q += cl + (c ? 1 : 0);
            }
        }
        p += len + (end ? 1 : 0);
    }
    if (!out->ngroups) return false;
    complete(out);
    return true;
}

bool editor_menu_format(const EditorMenu* m, char* out, size_t cap) {
    size_t n = 0;
    if (cap) out[0] = '\0';
    for (int g = 0; g < m->ngroups; g++) {
        char name[EM_NAME_LEN];
        snprintf(name, sizeof name, "%s", m->name_msgid[g] ? TR(m->name[g]) : m->name[g]);
        for (char* c = name; *c; c++) // the separators can't be part of a name
            if (*c == ';' || *c == '=' || *c == ',') *c = ' ';
        int w = snprintf(out + n, cap > n ? cap - n : 0, "%s%s=", g ? ";" : "", name);
        if (w < 0 || n + (size_t)w >= cap) return false;
        n += (size_t)w;
        for (int k = 0; k < m->count[g]; k++) {
            w = snprintf(out + n, cap - n, "%s%s", k ? "," : "", editor_type_code(m->editors[g][k]));
            if (w < 0 || n + (size_t)w >= cap) return false;
            n += (size_t)w;
        }
    }
    return true;
}

void editor_menu_build(int style, const char* custom, EditorMenu* out) {
    if (style == EMS_BY_FUNCTION) build_by_function(out);
    else if (style == EMS_CUSTOM && editor_menu_parse(custom, out)) return;
    else build_default(out);
    complete(out);
}

int editor_menu_add_group(EditorMenu* m, const char* name) { return group_add(m, name, false); }

void editor_menu_remove_group(EditorMenu* m, int g) {
    if (g < 0 || g >= m->ngroups) return;
    for (int i = g; i + 1 < m->ngroups; i++) {
        memcpy(m->name[i], m->name[i + 1], EM_NAME_LEN);
        m->name_msgid[i] = m->name_msgid[i + 1];
        m->count[i] = m->count[i + 1];
        memcpy(m->editors[i], m->editors[i + 1], sizeof m->editors[i]);
    }
    m->ngroups--;
}

void editor_menu_move_group(EditorMenu* m, int g, int dir) {
    int h = g + dir;
    if (g < 0 || g >= m->ngroups || h < 0 || h >= m->ngroups) return;
    char name[EM_NAME_LEN];
    memcpy(name, m->name[g], EM_NAME_LEN);
    memcpy(m->name[g], m->name[h], EM_NAME_LEN);
    memcpy(m->name[h], name, EM_NAME_LEN);
    bool ms = m->name_msgid[g];
    m->name_msgid[g] = m->name_msgid[h];
    m->name_msgid[h] = ms;
    int c = m->count[g];
    m->count[g] = m->count[h];
    m->count[h] = c;
    int tmp[ED_COUNT];
    memcpy(tmp, m->editors[g], sizeof tmp);
    memcpy(m->editors[g], m->editors[h], sizeof tmp);
    memcpy(m->editors[h], tmp, sizeof tmp);
}

void editor_menu_remove_editor(EditorMenu* m, int g, int k) {
    if (g < 0 || g >= m->ngroups || k < 0 || k >= m->count[g]) return;
    for (int i = k; i + 1 < m->count[g]; i++) m->editors[g][i] = m->editors[g][i + 1];
    m->count[g]--;
}

void editor_menu_move_editor(EditorMenu* m, int g, int k, int dir) {
    if (g < 0 || g >= m->ngroups) return;
    int j = k + dir;
    if (k < 0 || k >= m->count[g] || j < 0 || j >= m->count[g]) return;
    int t = m->editors[g][k];
    m->editors[g][k] = m->editors[g][j];
    m->editors[g][j] = t;
}
