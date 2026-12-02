// The menus of the Blender profile, frozen (plan item MI44). The menus are drawn in immediate mode, so they are listed
// only with the program running: ui_menus_snapshot walks every menu (ui_menu_collect) and writes one line per item,
// "menu|path|item|action", sorted. data/interface_profiles/blender/menus.txt holds the frozen list, embedded here; the
// watched in-app test (TLENDER_SMOKE=mi44) compares the two, and TLENDER_MI44_EXPORT=<file> writes the list again when
// a menu changes on purpose. The Recent Files menu is left out (it changes with the files opened).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "keymap.h"
#include "ui.h"

static const unsigned char MENUS_FROZEN[] = {
#include "profile_blender_menus.txt.inc"
};

const char* ui_menus_frozen_text(void) { return (const char*)MENUS_FROZEN; }

typedef struct Lines {
    char** v;
    int n, cap;
    int menu;
} Lines;

static const char* const MENU_NAMES[UIMENU_COUNT] = { "add", "snap", "uv", "edge", "shade", "key", "pose", "merge", "view", "select", "object", "mesh",
                                                      "vertex", "face", "armature", "file", "recent", "file_io", "edit", "window", "render", "help",
                                                      "add_mesh", "add_curve", "add_light", "add_armature", "add_hair", "add_field", "add_particles", "add_sim" };

static void visit(void* user, const char* path, const char* item, IconId icon, int action, bool enabled) {
    (void)icon, (void)enabled;
    Lines* l = user;
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 512;
        char** g = realloc(l->v, sizeof *g * (size_t)cap);
        if (!g) return;
        l->v = g, l->cap = cap;
    }
    char line[512];
    snprintf(line, sizeof line, "%s|%s|%s|%s", MENU_NAMES[l->menu], path ? path : "", item ? item : "", action >= 0 ? keymap_action_id((KmAction)action) : "");
    l->v[l->n] = malloc(strlen(line) + 1);
    if (l->v[l->n]) strcpy(l->v[l->n++], line);
}

static int str_cmp(const void* a, const void* b) { return strcmp(*(char* const*)a, *(char* const*)b); }

char* ui_menus_snapshot(App* app, int* count) {
    Lines l = { 0 };
    for (int id = 0; id < UIMENU_COUNT; id++) {
        if (id == UIMENU_RECENT) continue;
        l.menu = id;
        ui_menu_collect(app, id, visit, &l);
    }
    qsort(l.v, (size_t)l.n, sizeof *l.v, str_cmp);
    size_t len = 1;
    for (int i = 0; i < l.n; i++) len += strlen(l.v[i]) + 1;
    char* out = malloc(len);
    size_t at = 0;
    for (int i = 0; i < l.n; i++) {
        size_t k = strlen(l.v[i]);
        if (out) memcpy(out + at, l.v[i], k), out[at + k] = '\n', at += k + 1;
        free(l.v[i]);
    }
    if (out) out[at] = '\0';
    free(l.v);
    if (count) *count = l.n;
    return out;
}
