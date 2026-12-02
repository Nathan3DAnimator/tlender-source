// TLENDER_SMOKE=maya2 (plan block F2-11 part A: MI7, MI7a, MI13, MI18, MI19): the Maya mode in the running program, by
// the functions the mouse and the keys call (no system input). Each item is a stepper that runs a few frames; the
// preferences of before are put back at the end (the profiles' memory goes to a folder of the test). The log's last
// line of the phase says "maya2: OK" or "maya2: FALHOU". Included at the end of app_smoke.c.
#include "icons.h"
#include "attr_editor.h"
#include "hotbox.h"

static struct {
    Prefs* before;
    int bad;
    int item, item_step;
    bool holding; // a screenshot was asked: the stepper stays on the same step
} g_m2;

// TLENDER_M2_SHOTS=<folder>: at a few moments the phase asks for a picture of the window (writes <name>.pedido there)
// and waits, drawing, until the script that took it removes the file (at most 600 frames). Without it: nothing.
static bool m2_shot(const char* name) {
    const char* dir = getenv("TLENDER_M2_SHOTS");
    static char pending[64];
    static int frames;
    if (!dir || !dir[0]) return false;
    char path[1100];
    snprintf(path, sizeof path, "%s/%s.pedido", dir, name);
    if (strcmp(pending, name) != 0) {
        FILE* f = fopen(path, "wb");
        if (!f) return false;
        fputs(name, f);
        fclose(f);
        snprintf(pending, sizeof pending, "%s", name);
        frames = 0;
        g_m2.holding = true;
        return true;
    }
    FILE* f = fopen(path, "rb");
    if (f && ++frames < 600) {
        fclose(f);
        g_m2.holding = true;
        return true;
    }
    if (f) fclose(f);
    g_m2.holding = false;
    return false; // taken (pending stays: the same name is not asked twice)
}

static void m2_check(bool ok, const char* fmt, ...) {
    char text[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (!ok) g_m2.bad++;
    sm_log("maya2: %s%s", text, ok ? "" : "  ERRADO");
}

static void m2_profile(App* app, int preset) {
    if (app->prefs.ui_preset != preset) app_ui_profile_switch(app, preset);
    app->open_ui_preset_confirm = 0; // no "Keep this interface?" in the way
}

// MI7: switching the profile switches the icons; an icon without a drawing keeps the program's
static bool m2_icons(App* app, int k) {
    switch (k) {
    case 0: m2_profile(app, UIP_BLENDER); return true;
    case 1: // a frame drew the Blender profile
        m2_check(icons_profile() < 0 && !icon_from_pack(ICON_TOOL_MOVE), "perfil Blender: os ícones do Tlender (perfil dos ícones %d)", icons_profile());
        m2_profile(app, UIP_MAYA);
        return true;
    case 2:
        m2_check(icons_profile() == UIP_MAYA && icon_from_pack(ICON_TOOL_MOVE) && icon_from_pack(ICON_TOOL_ROTATE) && !icon_from_pack(ICON_BUG) &&
                     icons_pack_errors() == 0,
                 "perfil Maya: %d ícones do pacote (Mover e Girar do pacote, BUG do Tlender), %d com erro", icons_pack_count(), icons_pack_errors());
        app->prefs.profile_icons = false;
        return true;
    case 3:
        m2_check(icons_profile() < 0 && !icon_from_pack(ICON_TOOL_MOVE), "\"Usar os ícones do perfil\" desligado: os do Tlender");
        app->prefs.profile_icons = true;
        return true;
    case 4:
        m2_check(icons_profile() == UIP_MAYA && icon_from_pack(ICON_TOOL_MOVE), "religado: os do perfil de novo");
        m2_profile(app, UIP_BLENDER);
        return true;
    case 5:
        m2_check(icons_profile() < 0, "de volta ao Blender: os ícones do Tlender");
        return false;
    }
    return false;
}

// The buttons a toolbar listed the last time it was drawn whose icon is not a drawing of the pack
static int m2_toolbar_without_pack(const char* id, int* count) {
    UiToolbarInfo info;
    *count = 0;
    for (int i = 0; i < ui_toolbar_registry_count(); i++) {
        if (!ui_toolbar_registry_get(i, &info) || strcmp(info.id, id) != 0) continue;
        int without = 0;
        for (int k = 0; k < info.count; k++) {
            if (icon_from_pack(info.icons[k])) continue;
            without++;
            sm_log("maya2:   %s sem desenho do pacote: %s", id, icon_name(info.icons[k]));
        }
        *count = info.count;
        return without;
    }
    return -1;
}

// MI7a: the Shelf's buttons with the pack's drawings, every tab; the Tool Box's buttons in Object and Edit Mode
static bool m2_pack(App* app, int k) {
    static int icons0, tab0;
    static char tab_name[32];
    const Strip* shelf = ui_strips_find(STRIP_SHELF);
    int tabs = shelf ? ui_shelf_tab_count(shelf) - 1 : 0; // without Custom
    if (k == 0) {
        m2_profile(app, UIP_MAYA);
        sm_back_to_object(app);
        sm_select_mesh(app);
        snprintf(tab_name, sizeof tab_name, "%s", app->prefs.shelf_tab);
        tab0 = 0;
        return true;
    }
    if (k >= 1 && k <= 2 * tabs) { // each tab of the profile drawn a frame: its buttons are icon buttons
        int t = (k - 1) / 2;
        if ((k - 1) % 2 == 0) {
            ui_shelf_tab_pick(app, shelf, t);
            icons0 = ui_shelf_icon_buttons();
            return true;
        }
        int items = 0;
        const JsonValue* list = ui_shelf_tab_items(shelf, t);
        for (size_t j = 0; j < json_len(list); j++) {
            MenuItem it;
            if (menus_item_read(json_at(list, j), &it) && it.kind != MENU_ITEM_SEPARATOR && ui_shelf_item_icon(app, shelf, json_at(list, j)) != ICON_NONE) items++;
        }
        int drawn = ui_shelf_icon_buttons() - icons0;
        if (drawn > 0 && items > 0) tab0++;
        else m2_check(false, "Shelf, aba %s: %d botões com desenho (%d no perfil)", ui_shelf_tab_name(shelf, t), drawn, items);
        return true;
    }
    if (k == 2 * tabs + 1) {
        if (m2_shot("mi7a_shelf_toolbox")) return true;
        m2_check(tabs == 8 && tab0 == tabs, "Shelf: %d de %d abas desenhadas com os botões de ícone do pacote", tab0, tabs);
        snprintf(app->prefs.shelf_tab, sizeof app->prefs.shelf_tab, "%s", tab_name);
        int n = 0, without = m2_toolbar_without_pack("toolbar", &n);
        m2_check(n >= 5 && without == 0, "Tool Box no Modo Objeto: %d botões, %d sem desenho do pacote", n, without);
        sm_select_mesh(app);
        app_toggle_edit_mode(app); // the modeling tools
        return true;
    }
    if (k == 2 * tabs + 2) return true;
    if (k == 2 * tabs + 3) {
        int n = 0, without = m2_toolbar_without_pack("toolbar", &n);
        m2_check(app->mode == MODE_EDIT && n > 10 && without == 0, "Tool Box no Modo Edição: %d botões, %d sem desenho do pacote", n, without);
        sm_back_to_object(app);
        m2_profile(app, UIP_BLENDER);
        return true;
    }
    if (k == 2 * tabs + 4) {
        int n = 0, without = m2_toolbar_without_pack("toolbar", &n);
        m2_check(icons_profile() < 0 && n >= 5 && without == n, "perfil Blender: a barra de ferramentas com os ícones do Tlender (%d de %d)", without, n);
        return false;
    }
    return false;
}

// MI13: the Attribute Editor in a Properties area of the Maya profile: each node's tab drawn by its pick (what the
// tab's click does); the Tlender tabs and back; the Blender profile keeps its Properties
static bool m2_attr(App* app, int k) {
    static int obj, mat, mod, d0[AE_KIND_COUNT], kinds[AE_NODES_MAX], idx[AE_NODES_MAX], n, at, undo0;
    Scene* s = &app->scene;
    if (k == 0) {
        m2_profile(app, UIP_MAYA);
        sm_back_to_object(app);
        obj = sm_select_mesh(app);
        s->active = obj;
        undo0 = app->undo_pos;
        mod = obj >= 0 ? mods_add(s, obj, MOD_BEVEL) : -1;
        mat = scene_add_material(s, "smoke_ae");
        if (obj >= 0 && mat >= 0) {
            object_add_slot(&s->objects[obj]);
            object_set_material(&s->objects[obj], mat);
        }
        app_evaluate(app);
        undo_push(app, "smoke");
        AeNode nodes[AE_NODES_MAX];
        n = ui_attr_editor_nodes(app, nodes, AE_NODES_MAX);
        for (int i = 0; i < n; i++) kinds[i] = nodes[i].kind, idx[i] = nodes[i].index;
        bool all = n >= 4 && kinds[0] == AE_TRANSFORM && kinds[1] == AE_SHAPE;
        int inputs = 0, mats = 0;
        for (int i = 0; i < n; i++) inputs += kinds[i] == AE_INPUT, mats += kinds[i] == AE_MATERIAL;
        m2_check(app->attr_editor && all && inputs >= 1 && mats >= 1, "perfil Maya: Attribute Editor ligado; %d nós (%d inputs, %d materiais)", n, inputs,
                 mats);
        at = 0;
        return true;
    }
    int step = k - 1;
    if (step < 2 * n) {
        int i = step / 2;
        if (step % 2 == 0) {
            for (int c = 0; c < AE_KIND_COUNT; c++) d0[c] = ui_attr_editor_drawn(c);
            if (!ui_attr_editor_pick(app, -1, kinds[i], idx[i])) m2_check(false, "aba do nó %d não escolhida", i);
            return true;
        }
        if (kinds[i] == AE_INPUT && m2_shot("mi13_attribute_editor")) return true;
        bool drawn = ui_attr_editor_drawn(kinds[i]) > d0[kinds[i]];
        bool slot = kinds[i] != AE_MATERIAL || s->objects[obj].active_slot == idx[i];
        if (drawn && slot) at++;
        else m2_check(false, "aba %s (%d) não desenhada%s", ae_kind_label(kinds[i]), i, slot ? "" : " ou o slot não ficou ativo");
        return true;
    }
    step -= 2 * n;
    if (step == 0) {
        m2_check(at == n, "as %d abas (transform, shape, inputs, material) desenhadas pelo clique da aba", at);
        for (int c = 0; c < AE_KIND_COUNT; c++) d0[c] = ui_attr_editor_drawn(c);
        ui_attr_editor_classic(-1, true); // "Abas do Tlender"
        return true;
    }
    if (step == 1) return true;
    if (step == 2) {
        int more = 0;
        for (int c = 0; c < AE_KIND_COUNT; c++) more += ui_attr_editor_drawn(c) - d0[c];
        m2_check(more == 0, "\"Abas do Tlender\": o painel mostra as abas das Propriedades (%d quadros do Attribute Editor)", more);
        ui_attr_editor_classic(-1, false);
        for (int c = 0; c < AE_KIND_COUNT; c++) d0[c] = ui_attr_editor_drawn(c);
        return true;
    }
    if (step == 3) {
        int more = 0;
        for (int c = 0; c < AE_KIND_COUNT; c++) more += ui_attr_editor_drawn(c) - d0[c];
        m2_check(more > 0, "\"Voltar ao Attribute Editor\": as abas por nó de novo");
        m2_profile(app, UIP_BLENDER);
        return true;
    }
    if (step == 4) {
        for (int c = 0; c < AE_KIND_COUNT; c++) d0[c] = ui_attr_editor_drawn(c);
        return true;
    }
    if (step == 5) {
        int more = 0;
        for (int c = 0; c < AE_KIND_COUNT; c++) more += ui_attr_editor_drawn(c) - d0[c];
        m2_check(!app->attr_editor && more == 0, "perfil Blender: as Propriedades de sempre (%d quadros do Attribute Editor)", more);
        while (app->undo_pos > undo0) app_undo(app); // the modifier and the material go
        m2_check(mod >= 0 && s->mods.count <= mod, "desfeito: o modificador e o material do teste saem");
        return false;
    }
    return false;
}

// MI18: the Hotbox. Space held (key events inside the program) opens it with the rows of menus; the mouse goes to
// Display > the first item (Wireframe) and Space is let go: the item runs and the Hotbox closes. A zone's marking menu
// opens with the left button in it, and a stroke in the West zone runs its item.
static bool m2_hotbox(App* app, int k) {
    static int stage, wait, runs0, shading0, rows, menus;
    static float r[4];
    ImGuiIO* io = igGetIO_Nil();
    const View3D* v = &app->view;
    if (k == 0) {
        m2_profile(app, UIP_MAYA);
        sm_back_to_object(app);
        sm_select_mesh(app);
        shading0 = app->view.shading;
        app->view.shading = VP_SOLID;
        stage = wait = 0;
        runs0 = ui_hotbox_runs();
        ImGuiIO_AddMousePosEvent(io, v->x + v->w * 0.5f, v->y + v->h * 0.55f); // over the 3D view
        return true;
    }
    switch (stage) {
    case 0: // Space goes down and stays: after the hold time the Hotbox opens
        ImGuiIO_AddKeyEvent(io, ImGuiKey_Space, true);
        stage = 1;
        wait = 0;
        return true;
    case 1:
        if (!ui_hotbox_active() && ++wait < 120) return true;
        m2_check(ui_hotbox_active() && app->maximized_area < 0, "Espaço segurado abre o Hotbox (%d quadros), sem maximizar o painel", wait);
        stage = 2;
        return true;
    case 2:
        if (m2_shot("mi18_hotbox_aberto")) return true;
        rows = ui_hotbox_rows(app, &menus);
        m2_check(rows == 3 && menus >= 14, "Hotbox: %d fileiras com %d menus (barra, conjunto ativo, outros conjuntos)", rows, menus);
        if (ui_hotbox_menu_rect("Display", r)) { // a click on Display opens it
            ImGuiIO_AddMousePosEvent(io, (r[0] + r[2]) * 0.5f, (r[1] + r[3]) * 0.5f);
            ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, true);
            ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false);
        } else {
            m2_check(false, "Hotbox: o menu Display não foi desenhado");
        }
        stage = 3;
        wait = 0;
        return true;
    case 3:
        if (++wait < 4) return true;
        ImGuiIO_AddMousePosEvent(io, r[0] + 30.0f * app->ui_scale, r[3] + igGetStyle()->WindowPadding.y + igGetFrameHeight() * 0.5f); // the first item
        stage = 4;
        wait = 0;
        return true;
    case 4:
        if (++wait < 3) return true;
        if (m2_shot("mi18_hotbox")) return true;
        ImGuiIO_AddKeyEvent(io, ImGuiKey_Space, false); // let go: runs the item under the mouse
        stage = 5;
        wait = 0;
        return true;
    case 5:
        if (ui_hotbox_active() && ++wait < 60) return true;
        m2_check(!ui_hotbox_active() && ui_hotbox_runs() == runs0 + 1 && app->view.shading == VP_WIREFRAME,
                 "soltar o Espaço sobre Display > Wireframe: o item rodou (sombreamento %d) e o Hotbox fechou", app->view.shading);
        app->view.shading = VP_SOLID;
        // a zone: opened without a key (it stays), the left button in the West zone opens its marking menu
        ImGuiIO_AddMousePosEvent(io, v->x + v->w * 0.5f, v->y + v->h * 0.55f);
        stage = 6;
        return true;
    case 6:
        ui_hotbox_open(app, 0);
        stage = 7;
        return true;
    case 7: {
        float cx = v->x + v->w * 0.5f, cy = v->y + v->h * 0.55f;
        bool opened = ui_hotbox_zone_press(app, cx - 200.0f * app->ui_scale, cy);
        m2_check(opened && ui_marking_menu_active(), "botão esquerdo na zona oeste: o marking menu dela abre");
        ImGuiIO_AddKeyEvent(io, ImGuiKey_Escape, true);
        ImGuiIO_AddKeyEvent(io, ImGuiKey_Escape, false);
        stage = 8;
        wait = 0;
        return true;
    }
    case 8:
        if (++wait < 3) return true;
        if (ui_hotbox_active()) ui_hotbox_close(app, false);
        { // a stroke up in the West zone's menu: Edge (the zone's N)
            const JsonValue* menu = hotbox_zone_menu(interface_preset_menus(UIP_MAYA, "hotbox"), HB_W);
            static const float up[5][2] = { { 500, 400 }, { 500, 385 }, { 501, 370 }, { 500, 352 }, { 499, 335 } };
            sm_select_mesh(app);
            bool ran = menu && ui_marking_menu_stroke(app, menu, up, 5);
            if (!ran) m2_check(false, "o traço na zona oeste não rodou");
        }
        stage = 9;
        wait = 0;
        return true;
    case 9:
        if (++wait < 3) return true;
        m2_check(app->mode == MODE_EDIT && app->select_mode == SELECT_EDGE && !ui_hotbox_active(),
                 "o traço para cima na zona oeste (Selection) entrou no modo de aresta; Esc fechou o Hotbox");
        sm_back_to_object(app);
        app->view.shading = shading0;
        m2_profile(app, UIP_BLENDER);
        stage = 10;
        return true;
    case 10: // the Blender profile: Space held does not open it
        ImGuiIO_AddKeyEvent(io, ImGuiKey_Space, true);
        stage = 11;
        wait = 0;
        return true;
    case 11:
        if (++wait < 30) return true;
        ImGuiIO_AddKeyEvent(io, ImGuiKey_Space, false);
        m2_check(!ui_hotbox_active(), "perfil Blender: Espaço segurado não abre Hotbox");
        if (app->playing) app_toggle_play(app); // Blender's Space plays
        return false;
    }
    return false;
}

// MI19: the Hypershade tab: its materials browser drawn beside the Shader Editor, a material created by its button and
// assigned to the selected cube by its marking menu (a stroke up: Assign Material To Selection), all without leaving
// the tab; the right button on a swatch opens the menu; the Blender profile keeps the Shader Editor alone
static bool m2_hypershade(App* app, int k) {
    static int tab0, tab, obj, mat, drawn0, undo0, count0;
    Scene* s = &app->scene;
    if (k == 0) {
        m2_profile(app, UIP_MAYA);
        sm_back_to_object(app);
        obj = sm_select_mesh(app);
        s->active = obj;
        tab0 = app->ws_active;
        tab = -1;
        for (int i = 0; i < app->ws.count && tab < 0; i++)
            if (app->ws.tabs[i].kind == WS_SHADING) tab = i;
        if (tab >= 0) app_set_workspace_tab(app, tab);
        undo0 = app->undo_pos;
        drawn0 = ui_hypershade_drawn();
        return true;
    }
    if (k == 1 || k == 2) return true;
    if (k == 3) {
        m2_check(tab >= 0 && app->hypershade && ui_hypershade_drawn() > drawn0 && ui_hypershade_swatches() == s->material_count,
                 "aba %s: o navegador de materiais ao lado do Shader Editor, %d amostras (%d materiais na cena)",
                 tab >= 0 ? app->ws.tabs[tab].name : "?", ui_hypershade_swatches(), s->material_count);
        count0 = s->material_count;
        mat = ui_hypershade_create(app, "lambert"); // the Lambert button
        return true;
    }
    if (k == 4) {
        m2_check(mat >= 0 && s->material_count == count0 + 1 && ui_hypershade_selected() == mat, "o botão Lambert criou \"%s\" e o deixou escolhido",
                 mat >= 0 ? s->materials[mat].name : "?");
        // the marking menu of the swatch: a stroke up is Assign Material To Selection
        app_set_object_selection(app, obj, false);
        static const float up[5][2] = { { 500, 400 }, { 500, 385 }, { 501, 370 }, { 500, 352 }, { 499, 335 } };
        const JsonValue* menu = ui_hypershade_menu(app, mat);
        bool ran = menu && ui_marking_menu_stroke(app, menu, up, 5);
        if (!ran) m2_check(false, "o traço no marking menu do material não rodou");
        return true;
    }
    if (k == 5 || k == 6) return true;
    if (k == 7) {
        if (m2_shot("mi19_hypershade")) return true;
        bool assigned = obj >= 0 && object_active_material(s, &s->objects[obj]) == mat;
        m2_check(assigned && app->ws_active == tab, "o traço para cima (Assign Material To Selection) pôs \"%s\" no cubo, sem sair da aba",
                 mat >= 0 ? s->materials[mat].name : "?");
        // the right button on a swatch: the menu opens at the mouse; Esc closes it
        ImGuiIO* io = igGetIO_Nil();
        bool open = ui_hypershade_marking(app, mat, io->MousePos.x, io->MousePos.y) && ui_marking_menu_active();
        m2_check(open, "o botão direito numa amostra abre o marking menu do material");
        ImGuiIO_AddKeyEvent(io, ImGuiKey_Escape, true);
        ImGuiIO_AddKeyEvent(io, ImGuiKey_Escape, false);
        return true;
    }
    if (k == 8 || k == 9) return true;
    if (k == 10) {
        m2_check(!ui_marking_menu_active(), "Esc fecha o marking menu");
        m2_profile(app, UIP_BLENDER);
        for (int i = 0; i < app->ws.count; i++) // the Blender profile's Shading tab
            if (app->ws.tabs[i].kind == WS_SHADING) app_set_workspace_tab(app, i);
        drawn0 = ui_hypershade_drawn();
        return true;
    }
    if (k == 11 || k == 12) return true;
    if (k == 13) {
        m2_check(!app->hypershade && ui_hypershade_drawn() == drawn0, "perfil Blender: o Shader Editor sem o navegador (%d quadros dele)",
                 ui_hypershade_drawn() - drawn0);
        while (app->undo_pos > undo0) app_undo(app); // the material and the assignment go
        m2_check(s->material_count == count0, "desfeito: o material do teste sai");
        if (tab0 >= 0 && tab0 < app->ws.count) app_set_workspace_tab(app, tab0);
        return false;
    }
    return false;
}

typedef bool (*M2Stepper)(App* app, int k);
static const struct {
    const char* name;
    M2Stepper fn;
} M2_ITEMS[] = { { "MI7", m2_icons }, { "MI7a", m2_pack }, { "MI13", m2_attr }, { "MI18", m2_hotbox }, { "MI19", m2_hypershade } };

static bool maya2_step(App* app, int step) {
    if (step == 0) {
        if (ui_splash_is_open()) ui_splash_dismiss(); // the opening screen would cover the Hotbox and the menus
        interface_preset_set_user_root("tlender_smoke_perfis");
        for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
        ui_tabs_to_prefs(app);
        g_m2.before = malloc(sizeof *g_m2.before);
        if (!g_m2.before) return false;
        *g_m2.before = app->prefs;
        g_m2.bad = 0;
        g_m2.item = 0;
        g_m2.item_step = 0;
        sm_back_to_object(app);
        sm_log("maya2: começo no perfil %s", interface_preset_code(app->prefs.ui_preset));
        return true;
    }
    if (g_m2.item < (int)(sizeof M2_ITEMS / sizeof M2_ITEMS[0])) {
        if (g_m2.item_step == 0) sm_log("maya2: --- %s ---", M2_ITEMS[g_m2.item].name);
        bool more = M2_ITEMS[g_m2.item].fn(app, g_m2.item_step);
        if (!g_m2.holding) g_m2.item_step++;
        if (!more) {
            g_m2.item++;
            g_m2.item_step = 0;
        }
        return true;
    }
    for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
    tl_remove_empty_dir("tlender_smoke_perfis/presets/interface_memoria");
    tl_remove_empty_dir("tlender_smoke_perfis/presets");
    tl_remove_empty_dir("tlender_smoke_perfis");
    interface_preset_set_user_root(NULL);
    app_prefs_apply(app, g_m2.before);
    ui_tabs_to_prefs(app);
    bool back = interface_preset_same(&app->prefs, g_m2.before);
    free(g_m2.before);
    g_m2.before = NULL;
    if (!back) g_m2.bad++;
    sm_log("maya2: %s (%d coisa(s) fora do esperado; interface de antes %s)", g_m2.bad ? "FALHOU" : "OK", g_m2.bad, back ? "de volta" : "DIFERENTE");
    return false;
}
