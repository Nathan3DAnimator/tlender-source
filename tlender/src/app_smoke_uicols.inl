// TLENDER_SMOKE=uicols (interface, 2026-11-13): in the running program, with the mouse and keys given to ImGui (never
// the system's): the 3D view's toolbar in Edit Mode shows its categories in 3 columns; dragging the "Cortar" category by
// its grip past the last column opens a 4th column with it; "restore the default" goes back to 3. Holding Alt over the
// 3D view, the status bar lists Alt shortcuts; over the Shader Editor, Node Wrangler's Alt+S. In the Shader Editor,
// the material's nodes piled up get arranged by Shift+O (the Output right of the Principled, nobody on top of another)
// and one undo puts the pile back. Ends "uicols: OK" or "uicols: FALHOU".

static int uic_bad;
static float uic_px[NT_MAX_NODES], uic_py[NT_MAX_NODES];

static void uic_expect(bool ok, const char* what) {
    if (!ok) uic_bad++;
    sm_log("uicols: %s%s", what, ok ? "" : "  ERRADO");
}

static int uic_area(App* app, int editor) {
    Screen* sc = app_screen(app);
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (sc->n[i].used && sc->n[i].split == SPLIT_NONE && sc->n[i].editor == editor) return i;
    return -1;
}

static void uic_hold_over(App* app, int editor) {
    int n = uic_area(app, editor);
    Screen* sc = app_screen(app);
    if (n >= 0) app_smoke_hold_mouse(true, sc->n[n].x + sc->n[n].w * 0.5f, sc->n[n].y + sc->n[n].h * 0.6f);
}

static bool uicols_step(App* app, int step) {
    ImGuiIO* io = igGetIO_Nil();
    static float gx, gy, lx, ly;
    static NodeTree* tree;
    switch (step) {
    case 0:
        uic_bad = 0;
        ui_toolbar_columns_reset("toolbar", 0);
        app_set_workspace(app, WS_LAYOUT);
        sm_back_to_object(app);
        sm_select_mesh(app);
        app_toggle_edit_mode(app);
        uic_hold_over(app, ED_VIEW3D);
        return true;
    case 1: return true; // the plan of the columns comes from the frame before
    case 2: {
        int n = ui_toolbar_columns_count("toolbar"), col = -1, pos = -1;
        char what[128];
        snprintf(what, sizeof what, "Modo Edição: as categorias em %d colunas (padrão 3)", n);
        uic_expect(app_edit_mesh(app) && n == 3, what);
        bool g1 = ui_toolbar_columns_grip("toolbar", "Cortar", &gx, &gy);
        bool g2 = ui_toolbar_columns_grip("toolbar", "Limpar e juntar", &lx, &ly);
        ui_toolbar_columns_group("toolbar", "Cortar", &col, &pos);
        snprintf(what, sizeof what, "alças desenhadas (Cortar na coluna %d, em %.0f, %.0f)", col, gx, gy);
        uic_expect(g1 && g2 && col >= 0 && col < 2, what);
        app_smoke_hold_mouse(true, gx, gy);
        return true;
    }
    case 3:
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, true); // grab the grip
        return true;
    case 4: app_smoke_hold_mouse(true, gx + 6.0f, gy + 4.0f); return true; // past the drag threshold
    case 5:
        sm_log("uicols: arrastando %d, mouse %.0f %.0f, captura %d", ui_toolbar_columns_dragging(), io->MousePos.x, io->MousePos.y, io->WantCaptureMouse);
        app_smoke_hold_mouse(true, lx + 40.0f * app->ui_scale, ly + 10.0f); // right of the last column
        return true;
    case 6: // the preview line drawn for a frame
        sm_log("uicols: arrastando %d, mouse %.0f %.0f", ui_toolbar_columns_dragging(), io->MousePos.x, io->MousePos.y);
        return true;
    case 7:
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false); // drop
        return true;
    case 8: { // TLENDER_SMOKE_HOLD=<frames>: the 4 columns stay on screen first (a screenshot)
        static int hold = -1;
        if (hold < 0) {
            const char* e = getenv("TLENDER_SMOKE_HOLD");
            hold = e ? atoi(e) / 9 : 0;
        }
        if (hold > 0) {
            hold--;
            g_sm.step--;
        }
        return true;
    }
    case 9: {
        int n = ui_toolbar_columns_count("toolbar"), col = -1, pos = -1;
        ui_toolbar_columns_group("toolbar", "Cortar", &col, &pos);
        char what[128];
        snprintf(what, sizeof what, "arrastar para o lado: coluna nova (%d colunas, Cortar na coluna %d)", n, col);
        uic_expect(n == 4 && col == 3 && pos == 0, what);
        ui_toolbar_columns_reset("toolbar", 0); // Restaurar o padrão
        uic_hold_over(app, ED_VIEW3D);
        return true;
    }
    case 10: return true;
    case 11: {
        int n = ui_toolbar_columns_count("toolbar");
        uic_expect(n == 3, "restaurar o padrão: 3 colunas de novo");
        app_toggle_edit_mode(app);
        ImGuiIO_AddKeyEvent(io, ImGuiMod_Alt, true);
        ImGuiIO_AddKeyEvent(io, ImGuiKey_LeftAlt, true);
        return true;
    }
    case 12: return true;
    case 13: {
        const char* st = ui_status_hints_text();
        sm_log("uicols: status com Alt na vista 3D: %s", st);
        uic_expect(strstr(st, "Alt+") != NULL, "Alt na vista 3D: a barra de status lista atalhos de Alt");
        app_set_workspace(app, WS_SHADING);
        return true;
    }
    case 14: uic_hold_over(app, ED_SHADER); return true; // the Shading screen is up now
    case 15: return true;
    case 16: {
        const char* st = ui_status_hints_text();
        sm_log("uicols: status com Alt no editor de shader: %s", st);
        uic_expect(strstr(st, "Alt+S") != NULL && strstr(st, "Alt+A") != NULL, "Alt no editor de shader: Alt+S e Alt+A na barra de status");
        ImGuiIO_AddKeyEvent(io, ImGuiMod_Alt, false);
        ImGuiIO_AddKeyEvent(io, ImGuiKey_LeftAlt, false);
        return true;
    }
    case 17: {
        int mat = -1;
        tree = node_editor_hovered_tree(app, &mat);
        uic_expect(tree && tree->node_count >= 2, "editor de shader com o material sob o mouse");
        if (!tree) return false;
        for (int i = 0; i < tree->node_count; i++) { // all piled up
            tree->nodes[i].x = 100.0f + (float)i * 5.0f;
            tree->nodes[i].y = 100.0f + (float)i * 5.0f;
            uic_px[i] = tree->nodes[i].x;
            uic_py[i] = tree->nodes[i].y;
        }
        undo_push(app, N_("Mover"));
        return true;
    }
    case 18:
        ImGuiIO_AddKeyEvent(io, ImGuiMod_Shift, true);
        ImGuiIO_AddKeyEvent(io, ImGuiKey_LeftShift, true);
        sm_key_tap(ImGuiKey_O);
        return true;
    case 19:
        ImGuiIO_AddKeyEvent(io, ImGuiMod_Shift, false);
        ImGuiIO_AddKeyEvent(io, ImGuiKey_LeftShift, false);
        return true;
    case 20: {
        int out = nodetree_output_node(tree);
        bool moved = false, apart = true, right = out >= 0;
        for (int i = 0; i < tree->node_count; i++) {
            moved |= tree->nodes[i].x != uic_px[i] || tree->nodes[i].y != uic_py[i];
            for (int j = i + 1; j < tree->node_count; j++) // nodes are at least 100 wide and 60 tall
                apart &= fabsf(tree->nodes[i].x - tree->nodes[j].x) >= 100.0f || fabsf(tree->nodes[i].y - tree->nodes[j].y) >= 60.0f;
            if (out >= 0 && i != out && nodetree_input_link(tree, out, 0) >= 0 && tree->links[nodetree_input_link(tree, out, 0)].from == i)
                right &= tree->nodes[out].x > tree->nodes[i].x;
        }
        char what[128];
        snprintf(what, sizeof what, "Shift+O organizou %d nodes: separados, a Saída à direita do que a alimenta", tree->node_count);
        uic_expect(moved && apart && right, what);
        app_undo(app);
        return true;
    }
    case 21: {
        int mat = -1;
        tree = node_editor_hovered_tree(app, &mat);
        bool back = tree != NULL;
        for (int i = 0; tree && i < tree->node_count; i++) back &= tree->nodes[i].x == uic_px[i] && tree->nodes[i].y == uic_py[i];
        uic_expect(back, "desfazer: a pilha volta");
        app_smoke_hold_mouse(false, 0, 0);
        app_set_workspace(app, WS_LAYOUT);
        sm_log(uic_bad ? "uicols: FALHOU (%d coisa(s) fora do esperado)" : "uicols: OK (%d coisa(s) fora do esperado)", uic_bad);
        return false;
    }
    }
    return false;
}
