// "Where is it?" (plan item MI49): from a command of the search, the menu it lives in opens with the way to it open
// and the item blinking, and a line on top says the place in words ("3D view header > Object > Apply > All
// Transforms"). A menu item is found by its own path; a keymap action by the item of a menu that runs it. A command
// that is in no menu says so, with its key.
#include <stdio.h>
#include <string.h>

#include "ui.h"

static struct {
    bool request;
    int root;
    char path[320];  // "root|sub|...|item"
    char crumb[480]; // the place in words
    double t0;
} s_w = { .root = -1 };

static struct {
    int action;
    bool found;
    char path[320];
} s_find;

static void find_visit(void* user, const char* path, const char* item, IconId icon, int action, bool enabled) {
    (void)user, (void)icon, (void)enabled;
    if (s_find.found || action != s_find.action) return;
    snprintf(s_find.path, sizeof s_find.path, "%s|%s", path, item);
    s_find.found = true;
}

// Where a registered menu is in the interface (msgid).
static const char* menu_place(int root) {
    if (root >= UIMENU_ADD_MESH) return N_("Menu Adicionar (cabeçalho da vista 3D)");
    if (root >= UIMENU_FILE) return N_("Barra de menus");
    if (root == UIMENU_SNAP || root == UIMENU_KEY || root == UIMENU_MERGE || root == UIMENU_SHADE) return N_("Menu aberto pela tecla, na vista 3D");
    return N_("Cabeçalho da vista 3D");
}

bool ui_where_find(App* app, char kind, const char* data, char* path, size_t cap) {
    if (!data || !data[0]) return false;
    if (kind == 'i') { // a menu item: its own path, when its menu is one of the table
        char root[32];
        const char* bar = strchr(data, '|');
        if (!bar || (size_t)(bar - data) >= sizeof root) return false;
        snprintf(root, sizeof root, "%.*s", (int)(bar - data), data);
        if (ui_menu_find(root) < 0) return false;
        snprintf(path, cap, "%s", data);
        return true;
    }
    if (kind != 'a') return false;
    s_find.action = -1;
    for (int a = 0; a < KM_ACTION_COUNT; a++)
        if (strcmp(keymap_action_id((KmAction)a), data) == 0) s_find.action = a;
    if (s_find.action < 0) return false;
    s_find.found = false;
    for (int m = 0; m < UIMENU_COUNT && !s_find.found; m++) ui_menu_collect(app, m, find_visit, NULL);
    if (!s_find.found) return false;
    snprintf(path, cap, "%s", s_find.path);
    return true;
}

// "place > Menu > Submenu > Item" from "root|sub|item".
static void crumb_of(const char* path, char* out, size_t cap) {
    char buf[320];
    snprintf(buf, sizeof buf, "%s", path);
    char* bar = strchr(buf, '|');
    if (bar) *bar = '\0';
    int root = ui_menu_find(buf);
    const UiMenuDef* d = ui_menu_def(root);
    size_t n = (size_t)snprintf(out, cap, "%s > %s", TR(menu_place(root)), d ? TR(d->label) : buf);
    for (char* p = bar ? bar + 1 : NULL; p && n < cap;) {
        char* next = strchr(p, '|');
        if (next) *next = '\0';
        n += (size_t)snprintf(out + n, cap - n, " > %s", TR(p));
        p = next ? next + 1 : NULL;
    }
}

bool ui_where_open(App* app, char kind, const char* data) {
    char path[320];
    if (!ui_where_find(app, kind, data, path, sizeof path)) {
        int action = -1;
        for (int a = 0; kind == 'a' && a < KM_ACTION_COUNT; a++)
            if (strcmp(keymap_action_id((KmAction)a), data) == 0) action = a;
        const char* key = action >= 0 ? ui_shortcut(app, action) : "";
        if (key[0]) app_set_status(app, TR("Este comando não está em nenhum menu; atalho: %s"), key);
        else app_set_status(app, "%s", TR("Este comando não está em nenhum menu (só pela busca)"));
        return false;
    }
    char root[32];
    snprintf(root, sizeof root, "%.*s", (int)(strchr(path, '|') - path), path);
    s_w.root = ui_menu_find(root);
    snprintf(s_w.path, sizeof s_w.path, "%s", path);
    crumb_of(path, s_w.crumb, sizeof s_w.crumb);
    s_w.request = true;
    s_w.t0 = igGetTime();
    ui_menu_locate(s_w.root, strchr(path, '|') + 1);
    app_set_status(app, "%s", s_w.crumb);
    return true;
}

const char* ui_where_crumb(void) { return s_w.crumb; }

void ui_where_draw(App* app) {
    if (s_w.request) {
        igOpenPopup_Str("##where_is_it", 0);
        s_w.request = false;
    }
    if (s_w.root < 0) return;
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.3f), ImGuiCond_Appearing, V2(0.5f, 0.0f));
    if (!igBeginPopup("##where_is_it", 0)) {
        s_w.root = -1; // closed: nothing left to point at
        ui_menu_locate(-1, NULL);
        return;
    }
    igTextUnformatted(TR("Onde fica:"), NULL);
    igSameLine(0.0f, 6.0f * app->ui_scale);
    igTextUnformatted(s_w.crumb, NULL);
    igSeparator();
    ui_menu_run(app, s_w.root); // the menu itself: the way opens and the item blinks (ui_theme.c)
    if (igGetTime() - s_w.t0 > 6.0) ui_menu_locate(-1, NULL); // the blinking stops; the menu stays to be used
    igEndPopup();
}
