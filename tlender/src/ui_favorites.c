// Quick Favorites (Q) and the command search (F3), like Blender's.
// - A right click on a menu item or on a button with a shortcut offers "Add to Quick Favorites" (or "Remove"); inside
//   a registered menu (ui.h, UiMenuId) also the whole menu. The lists are per editor, and per mode in the 3D viewport
//   (Blender's user menus), saved in userpref.ini (prefs.h).
// - Q opens the list of the editor under the mouse. A keymap action runs as if its key were pressed over that editor
//   (App.inject_action); a menu item is replayed (ui_menu_replay) the next frame; a whole menu opens as a submenu.
// - F3 lists every keymap action of the editor under the mouse and every item of the registered menus, with search.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_update.h"
#include "cmd_alias.h"
#include "cmd_line.h"
#include "op_registry.h"
#include "appstate.h"
#include "ui.h"

// --- Spaces -----------------------------------------------------------------------------------------------------------

void ui_fav_space(const App* app, int editor, char* out, size_t cap) {
    if (editor < 0 || editor >= ED_COUNT) editor = ED_VIEW3D;
    if (editor != ED_VIEW3D) {
        snprintf(out, cap, "%s", editor_type_code(editor));
        return;
    }
    // Blender's context names of the 3D viewport's modes.
    const char* mode = "objectmode";
    if (app->mode == MODE_EDIT) mode = app_edit_armature((App*)app) ? "armature_edit" : "mesh_edit";
    else if (app->mode == MODE_POSE) mode = "posemode";
    else if (app->mode == MODE_WEIGHT_PAINT) mode = "paint_weight";
    else if (app->mode == MODE_VERTEX_PAINT) mode = "paint_vertex";
    else if (app->mode == MODE_SCULPT) mode = "sculpt_mode";
    else if (app->mode == MODE_PAINT_GPENCIL) mode = "paint_grease_pencil";
    else if (app->mode == MODE_EDIT_GPENCIL) mode = "edit_grease_pencil";
    snprintf(out, cap, "%s:%s", editor_type_code(editor), mode);
}

// Label of a space for Preferences: "Viewport 3D (Modo Edição)".
static void space_label(const char* space, char* out, size_t cap) {
    char code[32];
    snprintf(code, sizeof code, "%s", space);
    char* colon = strchr(code, ':');
    const char* mode = colon ? colon + 1 : NULL;
    if (colon) *colon = '\0';
    int e = editor_type_from_code(code);
    const char* name = e >= 0 ? TR(editor_type_name(e)) : code;
    static const char* const modes[][2] = { { "objectmode", N_("Modo Objeto") },   { "mesh_edit", N_("Edição de malha") },
                                            { "armature_edit", N_("Edição de armature") }, { "posemode", N_("Modo Pose") },
                                            { "paint_weight", N_("Pintura de pesos") } };
    const char* m = mode;
    for (size_t i = 0; mode && i < sizeof modes / sizeof modes[0]; i++)
        if (strcmp(mode, modes[i][0]) == 0) m = TR(modes[i][1]);
    if (m) snprintf(out, cap, "%s (%s)", name, m);
    else snprintf(out, cap, "%s", name);
}

static int action_from_id(const char* id) {
    for (int a = 0; a < KM_ACTION_COUNT; a++)
        if (strcmp(keymap_action_id((KmAction)a), id) == 0) return a;
    return -1;
}

// The item's msgid (last part of "root|sub|item") and the menus on the way, translated: "Adicionar > Malha".
static const char* path_item(const char* data) {
    const char* bar = strrchr(data, '|');
    return bar ? bar + 1 : data;
}

static void path_display(const char* data, bool with_item, char* out, size_t cap) {
    char buf[320];
    snprintf(buf, sizeof buf, "%s", data);
    out[0] = '\0';
    size_t n = 0;
    char* p = buf;
    char* bar = strchr(p, '|');
    if (!bar) return;
    *bar = '\0';
    const UiMenuDef* d = ui_menu_def(ui_menu_find(p));
    n += (size_t)snprintf(out, cap, "%s", d ? TR(d->label) : p);
    for (p = bar + 1; p && n < cap;) {
        char* next = strchr(p, '|');
        if (next) *next = '\0';
        if (next || with_item) n += (size_t)snprintf(out + n, cap - n, " > %s", TR(p));
        p = next ? next + 1 : NULL;
    }
}

// Running a favorite or a search result: an action goes to the editor it was picked over; a menu item next frame.
static char s_replay[320];

static void run_action(App* app, int action, int editor) {
    app->inject_action = action;
    app->inject_age = 0;
    app->inject_editor = editor;
}

void ui_action_run(App* app, int action, int editor) { run_action(app, action, editor); }

// --- The operator registry (op_registry.h) in the program -----------------------------------------------------------------


static OpActionQueue s_op_queue; // the actions called by name behind the pending one (op_registry.h)

static bool op_run_action(void* a, int action) {
    App* app = a;
    bool slotted = false;
    if (!op_action_post(&s_op_queue, &app->inject_action, action, &slotted)) return false;
    if (slotted) {
        app->inject_age = 0;
        app->inject_editor = ED_VIEW3D;
    }
    return true;
}

void ui_action_feed(App* app) {
    if (app->view.modal != MODAL_NONE) return; // a modal one before: the next waits for it to end
    if (!op_action_feed(&s_op_queue, &app->inject_action)) return;
    app->inject_age = 0;
    app->inject_editor = ED_VIEW3D;
}
static bool op_action_ok(void* app, int action) { return ui_keymap_context_applies(app, keymap_action_context((KmAction)action), ED_VIEW3D); }
static void op_undo_push(void* app, const char* label) { undo_push(app, label); }
static bool op_data_ok(void* app) {
    const App* a = app;
    return a->mode == MODE_OBJECT && a->view.modal == MODAL_NONE; // as the Object menu's own commands
}
static bool op_delete_selected(void* app) {
    app_delete_selected_objects(app);
    return true;
}

static bool op_open_path(void* app, const char* path) {
    app_open_path_request(app, path); // between frames, asking about unsaved changes first
    return true;
}

void ui_op_context(App* app, OpContext* c) {
    memset(c, 0, sizeof *c);
    c->scene = &app->scene;
    c->app = app;
    c->run_action = op_run_action;
    c->action_ok = op_action_ok;
    c->undo_push = op_undo_push;
    c->data_ok = op_data_ok;
    c->delete_selected = op_delete_selected;
    c->view = &app->view;
    c->open_path = op_open_path;
}

static char s_op_answer[240];
const char* ui_op_answer(void) { return s_op_answer; }

int ui_op_run(App* app, const char* line, char source) {
    OpContext c;
    ui_op_context(app, &c);
    char err[240] = "", id[96];
    snprintf(id, sizeof id, "%s", line ? line : "");
    char* space = strchr(id, ' ');
    if (space) *space = '\0';
    const OpDef* d = op_find(id);
    int r = op_call_line(&c, line, err, sizeof err);
    snprintf(s_op_answer, sizeof s_op_answer, "%s", r < 0 ? err : c.message);
    if (r < 0) {
        app_set_status(app, "%s", err);
        return r;
    }
    cmd_history_add(source, line, op_label(d));
    if (d && d->action < 0) snprintf(app->last_command, sizeof app->last_command, "o %s", line); // Repeat Last runs it again
    else if (d) ui_command_record(app, 'a', d->id);
    if (r == OP_DONE) {
        app->modified = true;
        app_update_title(app);
    }
    return r;
}
void ui_menu_replay_later(const char* path) { snprintf(s_replay, sizeof s_replay, "%s", path ? path : ""); }

// --- Right-click menu of an item -----------------------------------------------------------------------------------------

static struct {
    ImGuiID item;     // the item whose menu is open, 0
    char space[32];
    char kind;        // 'a' / 'i' / 0 (only the whole menu)
    char data[160];
    int root;         // registered menu around it, -1
    char hide_key[PREFS_HIDDEN_LEN]; // Preferences > Customize: the item can be hidden ("" when not)
} s_ctx;

// Set while drawing an entry whose favorite is known (Q list, F3 results), and the space of the open Q / F3 menu.
static char s_entry_kind;
static const char* s_entry_data;
static const char* s_space_override;

static void favorite_toggle(App* app, const char* space, char kind, const char* data, bool add) {
    Prefs* p = &app->prefs;
    int at = prefs_favorite_find(p, space, kind, data);
    if (add && at < 0) {
        if (!prefs_favorite_add(p, space, kind, data)) {
            app_set_status(app, TR("Não deu para adicionar aos favoritos (lista cheia?)"));
            return;
        }
        app_set_status(app, TR("Adicionado aos favoritos rápidos (Q)"));
    } else if (!add && at >= 0) {
        prefs_favorite_remove(p, at);
        app_set_status(app, TR("Removido dos favoritos rápidos"));
    }
    app_prefs_changed(app);
}

static void context_popup(App* app) {
    if (!igBeginPopup("##favctx", 0)) {
        s_ctx.item = 0;
        return;
    }
    const Prefs* p = &app->prefs;
    if (s_ctx.kind) {
        bool has = prefs_favorite_find(p, s_ctx.space, s_ctx.kind, s_ctx.data) >= 0;
        if (igMenuItem_Bool(has ? TR("Remover dos favoritos rápidos") : TR("Adicionar aos favoritos rápidos"), NULL, false, true))
            favorite_toggle(app, s_ctx.space, s_ctx.kind, s_ctx.data, !has);
    }
    const UiMenuDef* d = ui_menu_def(s_ctx.root);
    if (d) {
        bool has = prefs_favorite_find(p, s_ctx.space, 'm', d->id) >= 0;
        char text[160];
        snprintf(text, sizeof text, has ? TR("Remover o menu \"%s\" dos favoritos") : TR("Adicionar o menu \"%s\" aos favoritos"),
                 TR(d->label));
        if (igMenuItem_Bool(text, NULL, false, true)) favorite_toggle(app, s_ctx.space, 'm', d->id, !has);
    }
    if (s_ctx.kind == 'a') {
        igSeparator();
        if (igMenuItem_Bool(TR("Editar atalhos..."), NULL, false, true)) app->show_prefs = true;
    }
    if (s_ctx.hide_key[0]) { // Preferences > Customize: hide the item from its menu (shown again from there)
        igSeparator();
        bool hidden = prefs_ui_hidden(&app->prefs, s_ctx.hide_key);
        if (igMenuItem_Bool(hidden ? TR("Mostrar este item no menu") : TR("Ocultar este item do menu"), NULL, false, true)) {
            prefs_ui_set_hidden(&app->prefs, s_ctx.hide_key, !hidden);
            app_prefs_changed(app);
            app_set_status(app, "%s", hidden ? TR("Item de volta ao menu") : TR("Item oculto: Preferências > Personalizar o mostra de novo"));
        }
    }
    igEndPopup();
}

static bool s_hideable; // the item being asked about is a menu item (it can be hidden)
void ui_fav_hideable(bool on) { s_hideable = on; }

void ui_fav_item_context(App* app, int action, const char* label) {
    if (ui_menu_passing()) return;
    ImGuiID id = igGetItemID();
    if (!id) return;
    if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
        char kind = 0, data[160] = "";
        if (s_entry_kind) {
            kind = s_entry_kind;
            snprintf(data, sizeof data, "%s", s_entry_data);
        } else if (action >= 0) {
            kind = 'a';
            snprintf(data, sizeof data, "%s", keymap_action_id((KmAction)action));
        } else if (ui_menu_item_path(label, data, sizeof data)) {
            kind = 'i';
        }
        int root = s_entry_kind ? -1 : ui_menu_root();
        char hide_key[PREFS_HIDDEN_LEN] = "";
        if (!s_entry_kind && (!s_hideable || !ui_menu_custom_key(label, hide_key, sizeof hide_key))) hide_key[0] = 0;
        if (kind || root >= 0 || hide_key[0]) {
            snprintf(s_ctx.hide_key, sizeof s_ctx.hide_key, "%s", hide_key);
            s_ctx.item = id;
            s_ctx.kind = kind;
            s_ctx.root = root;
            snprintf(s_ctx.data, sizeof s_ctx.data, "%s", data);
            if (s_space_override) snprintf(s_ctx.space, sizeof s_ctx.space, "%s", s_space_override);
            else ui_fav_space(app, ui_current_editor(app), s_ctx.space, sizeof s_ctx.space);
            igOpenPopup_Str("##favctx", ImGuiPopupFlags_None);
        }
    }
    if (s_ctx.item == id) context_popup(app);
}

// --- Q: Quick Favorites -------------------------------------------------------------------------------------------------

static bool s_q_request;
static int s_q_editor;
static char s_q_space[32];

void ui_favorites_open(App* app) {
    s_q_request = true;
    s_q_editor = app->hover_editor;
    ui_fav_space(app, s_q_editor, s_q_space, sizeof s_q_space);
}

static void quick_favorites_popup(App* app) {
    if (s_q_request) {
        igOpenPopup_Str("##quick_favorites", ImGuiPopupFlags_None);
        s_q_request = false;
    }
    if (!igBeginPopup("##quick_favorites", 0)) return;
    igTextDisabled("%s", TR("Favoritos rápidos"));
    igSeparator();
    s_space_override = s_q_space;
    const Prefs* p = &app->prefs;
    int shown = 0;
    for (int i = 0; i < p->favorite_count; i++) {
        const PrefsFavorite* f = &p->favorites[i];
        if (strcmp(f->space, s_q_space) != 0) continue;
        igPushID_Int(i);
        s_entry_kind = f->kind;
        s_entry_data = f->data;
        if (f->kind == 'a') {
            int a = action_from_id(f->data);
            if (a >= 0 && ui_menu_item(ICON_NONE, keymap_action_label((KmAction)a), a, false, true)) run_action(app, a, s_q_editor);
        } else if (f->kind == 'i') {
            char where[200];
            path_display(f->data, false, where, sizeof where);
            if (ui_menu_item_text(ICON_NONE, TR(path_item(f->data)), where, false, true))
                snprintf(s_replay, sizeof s_replay, "%s", f->data);
        } else if (f->kind == 'm') {
            const UiMenuDef* d = ui_menu_def(ui_menu_find(f->data));
            s_entry_kind = 0;
            if (d && ui_begin_menu(d->icon, TR(d->label), true)) {
                s_space_override = s_q_space;
                ui_menu_run(app, ui_menu_find(f->data));
                igEndMenu();
            }
        }
        s_entry_kind = 0;
        s_entry_data = NULL;
        igPopID();
        shown++;
    }
    if (!shown) {
        igTextDisabled("%s", TR("Nenhum favorito neste editor ainda."));
        igTextDisabled("%s", TR("Botão direito num item de menu > Adicionar aos favoritos rápidos."));
    }
    s_space_override = NULL;
    igEndPopup();
}

// --- F3: search every command ------------------------------------------------------------------------------------------

typedef struct Found {
    char path[320];    // "root|sub|item" ('i'), or the action id ('a')
    char display[200];
    char detail[96];
    IconId icon;
    int action;        // 'a' entries
    bool enabled;
} Found;

#define FOUND_MAX 768
static Found* s_found;
static int s_found_n;
static bool s_f3_request;
static int s_f3_editor;
static char s_f3_space[32];

void ui_search_menu_open(App* app) {
    s_f3_request = true;
    s_f3_editor = app->hover_editor;
    ui_fav_space(app, s_f3_editor, s_f3_space, sizeof s_f3_space);
}

static void collect_visit(void* user, const char* path, const char* item, IconId icon, int action, bool enabled) {
    (void)user;
    if (action >= 0 || s_found_n >= FOUND_MAX) return; // actions are listed from the keymap
    Found* f = &s_found[s_found_n++];
    snprintf(f->path, sizeof f->path, "%s|%s", path, item);
    path_display(f->path, true, f->display, sizeof f->display);
    f->detail[0] = '\0';
    f->icon = icon;
    f->action = -1;
    f->enabled = enabled;
}

// Keymap contexts that work over an editor (and the 3D viewport's mode): ui.h (also the status bar's modifier keys).
bool ui_keymap_context_applies(const App* app, int ctx, int editor) {
    if (ctx == KMC_WINDOW) return true;
    switch (editor) {
    case ED_VIEW3D:
        return ctx == KMC_VIEW3D || (ctx == KMC_OBJECT && app->mode == MODE_OBJECT) || (ctx == KMC_EDIT && app->mode == MODE_EDIT) ||
               (ctx == KMC_POSE && app->mode == MODE_POSE) || (ctx == KMC_PAINT && (app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_VERTEX_PAINT)) ||
               (ctx == KMC_MESH && app_edit_mesh((App*)app)) || (ctx == KMC_ARMATURE && app_edit_armature((App*)app)) ||
               (ctx == KMC_CURVE && app_edit_curve((App*)app)) || (ctx == KMC_SCULPT && app->mode == MODE_SCULPT) ||
               (ctx == KMC_TEXPAINT && app->mode == MODE_TEXTURE_PAINT) || (ctx == KMC_GPENCIL && app->mode == MODE_PAINT_GPENCIL) ||
               (ctx == KMC_GPENCIL_EDIT && app->mode == MODE_EDIT_GPENCIL);
    case ED_TIMELINE: return ctx == KMC_TIMELINE;
    case ED_OUTLINER: return ctx == KMC_OUTLINER;
    case ED_UV: return ctx == KMC_UV;
    case ED_DOPESHEET:
    case ED_GRAPH: return ctx == KMC_ANIM_EDITOR;
    case ED_ANIMGRAPH: return ctx == KMC_ANIMGRAPH;
    case ED_MANUAL: return ctx == KMC_MANUAL;
    case ED_IMAGE: return ctx == KMC_IMAGE;
    case ED_ASSETS: return ctx == KMC_ASSETS;
    case ED_SEQUENCER:
    case ED_SEQ_PREVIEW: return ctx == KMC_SEQUENCER;
    case ED_ANIM_TIMELINE: return ctx == KMC_TIMELINE;
    case ED_CLIP: return ctx == KMC_CLIP;
    case ED_ROTO: return ctx == KMC_ROTO;
    case ED_SHADER:
    case ED_SIMNODES:
    case ED_CROWDNODES:
    case ED_GEONODES:
    case ED_TEXGRAPH:
    case ED_COMPOSITOR: return ctx == KMC_NODE;
    case ED_PROPERTIES: return ctx == KMC_PROPERTIES;
    default: return false;
    }
}

static void collect_all(App* app) {
    if (!s_found) s_found = malloc(sizeof *s_found * FOUND_MAX);
    s_found_n = 0;
    if (!s_found) return;
    for (int a = 0; a < KM_ACTION_COUNT && s_found_n < FOUND_MAX; a++) {
        int ctx = keymap_action_context((KmAction)a);
        if (ctx == KMC_MODAL || !ui_keymap_context_applies(app, ctx, s_f3_editor) || a == KM_SEARCH_MENU) continue;
        Found* f = &s_found[s_found_n++];
        snprintf(f->path, sizeof f->path, "%s", keymap_action_id((KmAction)a));
        snprintf(f->display, sizeof f->display, "%s", keymap_action_label((KmAction)a));
        snprintf(f->detail, sizeof f->detail, "%s", ui_shortcut(app, a));
        f->icon = ICON_KEYBOARD;
        f->action = a;
        f->enabled = true;
    }
    // The operators of the registry that are not keymap actions (op_registry.h): by their name and id; the ones that
    // need an argument say so when picked (the command line takes them with arguments).
    for (int i = 0; i < op_count() && s_found_n < FOUND_MAX; i++) {
        const OpDef* d = op_at(i);
        if (d->action >= 0) continue;
        if (op_material_is(d->id) && !app->hypershade) continue; // MI19: only where the profile has the Hypershade tab
        Found* f = &s_found[s_found_n++];
        snprintf(f->path, sizeof f->path, "op:%s", d->id);
        snprintf(f->display, sizeof f->display, "%s", op_label(d));
        snprintf(f->detail, sizeof f->detail, "%s", d->id);
        f->icon = ICON_KEYBOARD;
        f->action = -1;
        f->enabled = true;
    }
    // The registered menus' items (the 3D viewport's menus; the UV menu also in the UV Editor).
    for (int m = 0; m < UIMENU_SEARCHED; m++) {
        if (s_f3_editor != ED_VIEW3D && !(s_f3_editor == ED_UV && m == UIMENU_UV)) continue;
        ui_menu_collect(app, m, collect_visit, NULL);
    }
}

// The text of the code a result is named after: an action's label, a menu item's last segment.
static const char* found_msgid(const Found* f) {
    if (f->action >= 0) return i18n_msgid(f->display);
    const char* bar = strrchr(f->path, '|');
    return bar ? bar + 1 : f->path;
}

static void found_entry(const Found* f, char* out, size_t cap) { snprintf(out, cap, "%c %s", f->action >= 0 ? 'a' : 'i', f->path); }

static char s_op_pick[96]; // an operator picked in the search: run after it closes
static char s_where_kind, s_where_data[320]; // a result asked "where is it?": opened after the search closes

static void search_popup(App* app) {
    static char miss[64]; // the query that found nothing, noted when the search closes or changes
    static bool open;
    if (s_f3_request) {
        collect_all(app);
        igOpenPopup_Str("##search_menu", ImGuiPopupFlags_None);
        s_f3_request = false;
        miss[0] = '\0';
    }
    igSetNextWindowSizeConstraints(V2(380.0f * app->ui_scale, 0.0f), V2(620.0f * app->ui_scale, 460.0f * app->ui_scale), NULL,
                                   NULL);
    if (!igBeginPopup("##search_menu", 0)) {
        if (open && miss[0]) { // closed with a search that found nothing: kept to become an alias (cmd_alias.h)
            char path[1100];
            if (cmd_miss_path(path, sizeof path)) cmd_miss_record(path, miss);
        }
        open = false;
        miss[0] = '\0';
        return;
    }
    open = true;
    static UiSearch search;
    bool searching = ui_search_begin(&search, TR("Pesquisar comandos..."));
    s_space_override = s_f3_space;
    if (!searching) igTextDisabled("%s", TR("Digite para pesquisar (aceita o nome de outros programas); botão direito: favoritos"));
    if (!searching) igTextDisabled("%s", TR("Ctrl + Enter ou Ctrl + clique num resultado: onde fica no menu"));
    AppState* st = app_state();
    // Without a query: the last commands picked come first
    int order[FOUND_MAX], n_order = 0;
    if (!searching) {
        for (int r = 0; r < st->search_count; r++)
            for (int i = 0; i < s_found_n; i++) {
                char entry[340];
                found_entry(&s_found[i], entry, sizeof entry);
                if (strcmp(entry, st->searches[r]) == 0) order[n_order++] = i;
            }
        if (n_order) igTextDisabled("%s", TR("Usados por último"));
    }
    int recent = n_order, shown = 0;
    for (int i = 0; i < s_found_n; i++) {
        bool dup = false;
        for (int k = 0; k < recent && !dup; k++) dup = order[k] == i;
        if (!dup) order[n_order++] = i;
    }
    for (int k = 0; k < n_order; k++) {
        if (k == recent && recent) igSeparator();
        Found* f = &s_found[order[k]];
        if (!f->enabled) continue;
        char label[400];
        snprintf(label, sizeof label, "%s", f->display);
        if (searching) {
            char text[320];
            snprintf(text, sizeof text, "%s %s", f->display, f->detail);
            if (!ui_search_match(text, search.query)) {
                // another program's name for it: "Freeze Transformations (Maya) -> Aplicar transformação"
                const char *alias, *source;
                if (!cmd_alias_find(found_msgid(f), search.query, &alias, &source)) continue;
                if (source[0]) snprintf(label, sizeof label, "%s (%s) -> %s", alias, source, f->display);
                else snprintf(label, sizeof label, "%s -> %s", alias, f->display);
            }
        }
        shown++;
        bool is_op = strncmp(f->path, "op:", 3) == 0; // no favorite of an operator with arguments (yet)
        s_entry_kind = is_op ? 0 : f->action >= 0 ? 'a' : 'i';
        s_entry_data = is_op ? NULL : f->path;
        bool picked = ui_search_item(&search, f->icon, label, f->detail[0] ? f->detail : NULL);
        if (igBeginDragDropSource(ImGuiDragDropFlags_None)) { // onto the Shelf's Custom tab (ui_shelf.c)
            char entry[340];
            found_entry(f, entry, sizeof entry);
            igSetDragDropPayload("TL_CMD", entry, strlen(entry) + 1, ImGuiCond_Once);
            igTextUnformatted(f->display, NULL);
            igEndDragDropSource();
        }
        ui_fav_item_context(app, f->action, f->display);
        s_entry_kind = 0;
        s_entry_data = NULL;
        if (picked && igGetIO_Nil()->KeyCtrl && !is_op) { // "Where is it?": the menu opens there, nothing runs
            s_where_kind = f->action >= 0 ? 'a' : 'i';
            snprintf(s_where_data, sizeof s_where_data, "%s", f->path);
            igCloseCurrentPopup();
            picked = false;
        }
        if (picked && strncmp(f->path, "op:", 3) == 0) { // an operator of the registry: runs with its default arguments
            snprintf(s_op_pick, sizeof s_op_pick, "%s", f->path + 3);
            igCloseCurrentPopup();
            picked = false;
        }
        if (picked) {
            char entry[340];
            found_entry(f, entry, sizeof entry);
            appstate_search_add(st, entry);
            app_state_changed();
            ui_command_record(app, f->action >= 0 ? 'a' : 'i', f->path);
            if (f->action >= 0) run_action(app, f->action, s_f3_editor);
            else snprintf(s_replay, sizeof s_replay, "%s", f->path);
            igCloseCurrentPopup();
        }
    }
    if (searching && !shown) { // ui_search_end says "Nada encontrado"; the term is noted when the search closes
        snprintf(miss, sizeof miss, "%s", search.query);
    } else {
        miss[0] = '\0';
    }
    ui_search_end(&search);
    s_space_override = NULL;
    igEndPopup();
}

// --- Repeat Last -------------------------------------------------------------------------------------------------------

void ui_command_record(App* app, char kind, const char* data) { ui_command_record_from(app, kind, data, 'm'); }

void ui_command_record_from(App* app, char kind, const char* data, char source) {
    if (!data || !data[0] || (kind != 'a' && kind != 'i')) return;
    { // the command history (cmd_line.h): every command, the ones about the history too
        const char* label = "";
        if (kind == 'a') {
            for (int a = 0; a < KM_ACTION_COUNT; a++)
                if (strcmp(keymap_action_id((KmAction)a), data) == 0) label = keymap_action_label((KmAction)a);
        } else {
            const char* bar = strrchr(data, '|');
            label = TR(bar ? bar + 1 : data);
        }
        cmd_history_add(source, data, label);
    }
    if (kind == 'a') { // not the commands that are about the history itself, nor the search
        static const int skip[] = { KM_REPEAT_LAST, KM_UNDO, KM_REDO, KM_SEARCH_MENU, KM_QUICK_FAVORITES, KM_VIEW_UNDO, KM_VIEW_REDO };
        for (size_t i = 0; i < sizeof skip / sizeof skip[0]; i++)
            if (strcmp(data, keymap_action_id((KmAction)skip[i])) == 0) return;
    }
    snprintf(app->last_command, sizeof app->last_command, "%c %s", kind, data);
}

void ui_command_repeat(App* app) {
    const char* c = app->last_command;
    if (!c[0] || c[1] != ' ') {
        app_set_status(app, "%s", TR("Nenhum comando para repetir ainda"));
        return;
    }
    if (c[0] == 'a') {
        for (int a = 0; a < KM_ACTION_COUNT; a++)
            if (strcmp(keymap_action_id((KmAction)a), c + 2) == 0) {
                run_action(app, a, app->hover_editor);
                return;
            }
    } else if (c[0] == 'o') { // an operator with its arguments
        char line[340];
        snprintf(line, sizeof line, "%s", c + 2);
        ui_op_run(app, line, 'm');
    } else {
        snprintf(s_replay, sizeof s_replay, "%s", c + 2); // run next frame, outside every popup
    }
}

// --- Frame -----------------------------------------------------------------------------------------------------------

void ui_favorites_draw(App* app) {
    if (s_replay[0]) { // a menu item picked last frame: run it now, outside every popup
        char path[320];
        snprintf(path, sizeof path, "%s", s_replay);
        s_replay[0] = '\0';
        if (!ui_menu_replay(app, path)) app_set_status(app, TR("Este comando não está disponível agora"));
    }
    quick_favorites_popup(app);
    search_popup(app);
    if (s_op_pick[0] && !igIsPopupOpen_Str("##search_menu", 0)) {
        ui_op_run(app, s_op_pick, 'm');
        s_op_pick[0] = '\0';
    }
    if (s_where_kind && !igIsPopupOpen_Str("##search_menu", 0)) { // outside every popup
        ui_where_open(app, s_where_kind, s_where_data);
        s_where_kind = 0;
    }
}

// --- Preferences > Favorites ----------------------------------------------------------------------------------------------

void ui_favorites_prefs(App* app) {
    Prefs* p = &app->prefs;
    float s = ui_s(), small = igGetFrameHeight();
    igTextWrapped("%s", TR("Os favoritos rápidos abrem com Q sobre cada editor (no Viewport 3D, um por modo). Adicione com "
                           "o botão direito num item de menu, num botão com atalho ou num resultado da busca (F3)."));
    igSpacing();
    if (p->favorite_count == 0) {
        igTextDisabled("%s", TR("Nenhum favorito ainda."));
        return;
    }
    char done[PREFS_FAVORITES][32];
    int ndone = 0;
    for (int i = 0; i < p->favorite_count; i++) {
        bool seen = false;
        for (int k = 0; k < ndone; k++) seen |= strcmp(done[k], p->favorites[i].space) == 0;
        if (seen) continue;
        snprintf(done[ndone++], sizeof done[0], "%s", p->favorites[i].space);
        char title[96];
        space_label(p->favorites[i].space, title, sizeof title);
        igPushID_Str(p->favorites[i].space);
        if (ui_panel_begin(p->favorites[i].space, title, true, NULL)) {
            for (int j = 0; j < p->favorite_count; j++) {
                const PrefsFavorite* f = &p->favorites[j];
                if (strcmp(f->space, p->favorites[i].space) != 0) continue;
                igPushID_Int(j);
                char text[240];
                if (f->kind == 'a') {
                    int a = action_from_id(f->data);
                    snprintf(text, sizeof text, "%s", a >= 0 ? keymap_action_label((KmAction)a) : f->data);
                } else if (f->kind == 'm') {
                    const UiMenuDef* d = ui_menu_def(ui_menu_find(f->data));
                    snprintf(text, sizeof text, TR("Menu: %s"), d ? TR(d->label) : f->data);
                } else {
                    path_display(f->data, true, text, sizeof text);
                }
                igAlignTextToFramePadding();
                igTextUnformatted(text, NULL);
                float avail = igGetContentRegionAvail().x;
                igSameLine(avail - small * 3.0f - 4.0f * s, 0.0f);
                bool moved = false;
                if (igArrowButton("##up", ImGuiDir_Up)) moved = prefs_favorite_move(p, j, -1);
                ui_tooltip(TR("Subir"), -1);
                igSameLine(0.0f, 2.0f * s);
                if (!moved && igArrowButton("##down", ImGuiDir_Down)) moved = prefs_favorite_move(p, j, 1);
                ui_tooltip(TR("Descer"), -1);
                igSameLine(0.0f, 2.0f * s);
                bool removed = !moved && ui_icon_button_ex("##remove", ICON_CLOSE, false, NULL, small, small, icon_size(), 0, 0) &&
                               prefs_favorite_remove(p, j);
                ui_tooltip(TR("Remover dos favoritos rápidos"), -1);
                igPopID();
                if (moved || removed) {
                    app_prefs_changed(app);
                    break; // the list changed under the loop
                }
            }
        }
        ui_panel_end();
        igPopID();
    }
}
