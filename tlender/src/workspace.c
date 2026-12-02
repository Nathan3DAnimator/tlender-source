#include "workspace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>



// The built-in workspaces, in the order of the "+" menu and of the factory tabs. A new one is a row here (and its id
// in app.h). Kinds without a row (reserved ids of another branch) can't be added and fall back to Layout's areas.
static const WorkspaceTemplate k_templates[] = {
    { WS_LAYOUT, "LAYOUT", "Layout", screen_init_layout, true },
    { WS_SHADING, "SHADING", "Shading", screen_init_shading, true },
    { WS_UV, "UV", "UV Editing", screen_init_uv, true },
    { WS_ANIMATION, "ANIMATION", "Animation", screen_init_animation, true },
    { WS_ANIM2D, "ANIMATION_2D", "2D Animation", screen_init_anim2d, true }, // Blender's 2D Animation template's tab
    { WS_ANIMGRAPH, "ANIMGRAPH", "AnimGraph", screen_init_animgraph, true },
    { WS_HARDSURFACE, "HARDSURFACE", "Hard Surface", screen_init_hardsurface, true },
    { WS_SCULPT, "SCULPT", "Sculpting", screen_init_sculpt, true },
    { WS_RETOPO, "RETOPO", "Retopology", screen_init_retopo, true },
    { WS_TEXTURING, "TEXTURING", "Texturing", screen_init_texturing, true },
    { WS_LIGHTING, "LIGHTING", "Lighting", screen_init_lighting, true },
    { WS_COMPOSITING, "COMPOSITING", "Compositing", screen_init_compositing, true },
    { WS_VIDEO, "VIDEO_EDITING", "Video Editing", screen_init_video, true },
    { WS_RIGGING, "RIGGING", "Rigging", screen_init_rigging, true },
    { WS_SIMULATION, "SIMULATION", "Simulation", screen_init_simulation, true },
    { WS_TRACKING, "MOTION_TRACKING", "Motion Tracking", screen_init_tracking, false }, // Blender: + > VFX
    { WS_ROTO, "ROTOSCOPING", "Rotoscoping", screen_init_roto, true },
    { WS_CROWD, "CROWD", "Crowd", screen_init_crowd, true },
    { WS_LOOKDEV, "LOOKDEV", "Lookdev", screen_init_lookdev, false }, // I43: from the + of the tabs
    { WS_MOCAP, "MOCAP", "Mocap", screen_init_mocap, true },          // MC11: the video mocap
};
#define TEMPLATE_COUNT ((int)(sizeof k_templates / sizeof k_templates[0]))

int workspace_template_count(void) { return TEMPLATE_COUNT; }

const WorkspaceTemplate* workspace_template(int i) { return i >= 0 && i < TEMPLATE_COUNT ? &k_templates[i] : NULL; }

const WorkspaceTemplate* workspace_template_find(int kind) {
    for (int i = 0; i < TEMPLATE_COUNT; i++)
        if (k_templates[i].kind == kind) return &k_templates[i];
    return NULL;
}

int workspace_kind_from_code(const char* code) {
    for (int i = 0; code && i < TEMPLATE_COUNT; i++)
        if (strcmp(code, k_templates[i].code) == 0) return k_templates[i].kind;
    return -1;
}

const char* workspace_kind_code(int kind) {
    const WorkspaceTemplate* t = workspace_template_find(kind);
    return t ? t->code : "?";
}

int workspace_new_base(WorkspaceList* l) { return ++l->next_base * 1000; }

static void init_screen(Screen* s, int kind, int base) {
    const WorkspaceTemplate* t = workspace_template_find(kind);
    if (t && t->init) t->init(s, base);
    else screen_init_layout(s, base);
}

void workspace_list_default(WorkspaceList* l) {
    int next = l->next_base; // keeps growing: the old areas' ids are never reused while the app runs
    memset(l, 0, sizeof *l);
    l->next_base = next;
    for (int i = 0; i < TEMPLATE_COUNT; i++)
        if (k_templates[i].default_tab) workspace_add(l, k_templates[i].kind, NULL, -1);
}

int workspace_find_kind(const WorkspaceList* l, int kind) {
    for (int i = 0; i < l->count; i++)
        if (l->tabs[i].kind == kind) return i;
    return -1;
}

int workspace_find_name(const WorkspaceList* l, const char* name) {
    for (int i = 0; name && i < l->count; i++)
        if (strcmp(l->tabs[i].name, name) == 0) return i;
    return -1;
}

static bool name_taken(const WorkspaceList* l, const char* name, int skip) {
    for (int i = 0; i < l->count; i++)
        if (i != skip && strcmp(l->tabs[i].name, name) == 0) return true;
    return false;
}

void workspace_unique_name(const WorkspaceList* l, const char* base, int skip, char* out, size_t cap) {
    if (!cap) return;
    char stem[TL_WORKSPACE_NAME_LEN];
    snprintf(stem, sizeof stem, "%s", base && base[0] ? base : "Workspace");
    // "Layout.003" -> stem "Layout", as Blender's BLI_uniquename strips the number before counting up
    size_t n = strlen(stem);
    if (n > 4 && stem[n - 4] == '.' && stem[n - 3] >= '0' && stem[n - 3] <= '9' && stem[n - 2] >= '0' &&
        stem[n - 2] <= '9' && stem[n - 1] >= '0' && stem[n - 1] <= '9' && name_taken(l, stem, skip))
        stem[n - 4] = '\0';
    if (!name_taken(l, stem, skip)) {
        snprintf(out, cap, "%s", stem);
        return;
    }
    for (int k = 1; k < 1000; k++) {
        char cand[TL_WORKSPACE_NAME_LEN + 8];
        // keep room for the suffix inside the name length
        snprintf(cand, sizeof cand, "%.*s.%03d", TL_WORKSPACE_NAME_LEN - 6, stem, k);
        if (!name_taken(l, cand, skip)) {
            snprintf(out, cap, "%s", cand);
            return;
        }
    }
    snprintf(out, cap, "%s", stem);
}

static int insert_slot(WorkspaceList* l, int at) {
    if (l->count >= TL_MAX_WORKSPACES) return -1;
    if (at < 0 || at > l->count) at = l->count;
    memmove(&l->tabs[at + 1], &l->tabs[at], (size_t)(l->count - at) * sizeof l->tabs[0]);
    l->count++;
    memset(&l->tabs[at], 0, sizeof l->tabs[at]);
    return at;
}

int workspace_add(WorkspaceList* l, int kind, const char* name, int at) {
    const WorkspaceTemplate* t = workspace_template_find(kind);
    if (!t) return -1;
    char unique[TL_WORKSPACE_NAME_LEN];
    workspace_unique_name(l, name && name[0] ? name : t->name, -1, unique, sizeof unique);
    int i = insert_slot(l, at);
    if (i < 0) return -1;
    WorkspaceTab* w = &l->tabs[i];
    snprintf(w->name, sizeof w->name, "%s", unique);
    w->kind = kind;
    init_screen(&w->screen, kind, workspace_new_base(l));
    return i;
}

// New area ids for a copied screen (the copy's areas must not share ids with the original's: per-area state).
static void renumber(Screen* s, int base) {
    s->id_base = base;
    s->next_id = 0;
    for (int n = 0; n < SCREEN_MAX_NODES; n++)
        if (s->n[n].used && s->n[n].split == SPLIT_NONE) s->n[n].area_id = base + ++s->next_id;
}

int workspace_duplicate(WorkspaceList* l, int i) {
    if (i < 0 || i >= l->count || l->count >= TL_MAX_WORKSPACES) return -1;
    WorkspaceTab src = l->tabs[i];
    char unique[TL_WORKSPACE_NAME_LEN];
    workspace_unique_name(l, src.name, -1, unique, sizeof unique);
    int j = insert_slot(l, i + 1);
    if (j < 0) return -1;
    l->tabs[j] = src;
    snprintf(l->tabs[j].name, sizeof l->tabs[j].name, "%s", unique);
    renumber(&l->tabs[j].screen, workspace_new_base(l));
    return j;
}

bool workspace_remove(WorkspaceList* l, int i, int* active) {
    if (i < 0 || i >= l->count || l->count <= 1) return false;
    memmove(&l->tabs[i], &l->tabs[i + 1], (size_t)(l->count - i - 1) * sizeof l->tabs[0]);
    l->count--;
    if (active) {
        if (*active > i) (*active)--;
        else if (*active == i) *active = i > 0 ? i - 1 : 0; // Blender shows the tab before the removed one
        if (*active >= l->count) *active = l->count - 1;
    }
    return true;
}

bool workspace_move(WorkspaceList* l, int from, int to, int* active) {
    if (from < 0 || from >= l->count || to < 0 || to >= l->count) return false;
    if (from == to) return true;
    WorkspaceTab t = l->tabs[from];
    if (from < to) memmove(&l->tabs[from], &l->tabs[from + 1], (size_t)(to - from) * sizeof l->tabs[0]);
    else memmove(&l->tabs[to + 1], &l->tabs[to], (size_t)(from - to) * sizeof l->tabs[0]);
    l->tabs[to] = t;
    if (active) {
        int a = *active;
        if (a == from) a = to;
        else if (from < to && a > from && a <= to) a--;
        else if (from > to && a >= to && a < from) a++;
        *active = a;
    }
    return true;
}

bool workspace_rename(WorkspaceList* l, int i, const char* name) {
    if (i < 0 || i >= l->count || !name) return false;
    char t[TL_WORKSPACE_NAME_LEN];
    while (*name == ' ' || *name == '\t') name++;
    snprintf(t, sizeof t, "%s", name);
    size_t n = strlen(t);
    while (n && (t[n - 1] == ' ' || t[n - 1] == '\t')) t[--n] = '\0';
    for (char* c = t; *c; c++) // the text form uses '|' between fields and one line per tab
        if (*c == '|' || *c == '\n' || *c == '\r') *c = ' ';
    if (!t[0]) return false;
    if (strcmp(l->tabs[i].name, t) == 0) return true;
    workspace_unique_name(l, t, i, l->tabs[i].name, sizeof l->tabs[i].name);
    return true;
}

bool workspace_reset(WorkspaceList* l, int i) {
    if (i < 0 || i >= l->count) return false;
    init_screen(&l->tabs[i].screen, l->tabs[i].kind, workspace_new_base(l));
    return true;
}

bool workspace_to_text(const WorkspaceTab* w, char* out, size_t cap) {
    char layout[600];
    if (!screen_to_text(&w->screen, layout, sizeof layout)) return false;
    int n = snprintf(out, cap, "%s|%s|%s", workspace_kind_code(w->kind), w->name, layout);
    return n > 0 && (size_t)n < cap;
}

bool workspace_from_text(WorkspaceTab* w, const char* text, int id_base) {
    if (!text) return false;
    const char* a = strchr(text, '|');
    const char* b = a ? strchr(a + 1, '|') : NULL;
    if (!a || !b || b == a + 1) return false;
    char code[32];
    if ((size_t)(a - text) >= sizeof code) return false;
    memcpy(code, text, (size_t)(a - text));
    code[a - text] = '\0';
    int kind = workspace_kind_from_code(code);
    if (kind < 0) return false;
    char name[TL_WORKSPACE_NAME_LEN];
    size_t nl = (size_t)(b - a - 1);
    if (nl >= sizeof name) nl = sizeof name - 1;
    memcpy(name, a + 1, nl);
    name[nl] = '\0';
    Screen* s = malloc(sizeof *s);
    if (!s) return false;
    bool ok = screen_from_text(s, b + 1, id_base);
    if (ok) {
        w->screen = *s;
        w->kind = kind;
        snprintf(w->name, sizeof w->name, "%s", name);
    }
    free(s);
    return ok;
}

// --- Saved tabs of an older version ------------------------------------------------------------------------------------------

// The kind of a tab's text ("CODE|name|layout"), -1.
static int text_kind(const char* t) {
    char code[48];
    size_t n = 0;
    while (t[n] && t[n] != '|' && n + 1 < sizeof code) {
        code[n] = t[n];
        n++;
    }
    code[n] = 0;
    return t[n] == '|' ? workspace_kind_from_code(code) : -1;
}

static bool text_name_is(const char* t, const char* name) {
    const char* a = strchr(t, '|');
    if (!a) return false;
    size_t n = strlen(name);
    return strncmp(a + 1, name, n) == 0 && a[1 + n] == '|';
}

// Index of `kind` among the factory tabs (where workspace_list_default puts it), -1 when it is not one of them.
static int factory_index(int kind) {
    int at = 0;
    for (int i = 0; i < TEMPLATE_COUNT; i++) {
        if (k_templates[i].kind == kind) return k_templates[i].default_tab ? at : -1;
        at += k_templates[i].default_tab;
    }
    return -1;
}

static bool migrate_add(char* tabs, size_t stride, int* count, int cap, int* active, int kind, int after) {
    if (*count <= 0) { // the factory tabs: the new one is among them, the shown tab keeps its place
        int at = factory_index(kind);
        if (at < 0 || !active || *active < at) return false;
        (*active)++;
        return true;
    }
    for (int i = 0; i < *count; i++)
        if (text_kind(tabs + (size_t)i * stride) == kind) return false;
    const WorkspaceTemplate* t = workspace_template_find(kind);
    if (!t || *count >= cap) return false;
    int at = *count;
    for (int i = 0; i < *count; i++)
        if (text_kind(tabs + (size_t)i * stride) == after) {
            at = i + 1;
            break;
        }
    WorkspaceTab* w = calloc(1, sizeof *w);
    char* text = malloc(stride);
    bool ok = w && text;
    if (ok) {
        w->kind = kind;
        snprintf(w->name, sizeof w->name, "%s", t->name);
        for (int k = 1; k < 1000; k++) { // a tab of the user's with that name keeps it
            bool taken = false;
            for (int i = 0; i < *count && !taken; i++) taken = text_name_is(tabs + (size_t)i * stride, w->name);
            if (!taken) break;
            snprintf(w->name, sizeof w->name, "%.*s.%03d", TL_WORKSPACE_NAME_LEN - 6, t->name, k);
        }
        init_screen(&w->screen, kind, 1000);
        ok = workspace_to_text(w, text, stride);
    }
    if (ok) {
        memmove(tabs + (size_t)(at + 1) * stride, tabs + (size_t)at * stride, (size_t)(*count - at) * stride);
        memcpy(tabs + (size_t)at * stride, text, stride);
        (*count)++;
        if (active && *active >= at) (*active)++;
    }
    free(text);
    free(w);
    return ok;
}

bool workspace_tabs_migrate(char* tabs, size_t stride, int* count, int cap, int* active, int rev) {
    bool changed = false;
    if (rev < 1) changed |= migrate_add(tabs, stride, count, cap, active, WS_ANIM2D, WS_ANIMATION);
    return changed;
}
