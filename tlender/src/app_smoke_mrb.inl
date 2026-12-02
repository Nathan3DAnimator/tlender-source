// TLENDER_SMOKE=mrb: the modeling bar of the revisão da modelagem (MR-B) in the running program. Object Mode of the
// Layout tab shows the "Modelagem" group (3 more buttons), the Animation tab hides it until the View menu's switch;
// Edit Mode has the one bar by categories; the modeling pie opens and its stroke runs an item (Face select mode); an
// Inset started from the bar takes a typed value (0.1) shown in the HUD and confirmed with Enter; with the 3D view split
// in two, the active tool's gizmo stays laid out in the active view (the other view no longer overwrites it). Ends
// "mrb: OK" or "mrb: FALHOU".
#include "app_hs.h"
#include "app_meshtool.h"
#include "edit_toolbar.h"

static struct {
    int bad, split_area, slots_edit, slots_obj;
} g_mrb;

static int mrb_view3d_node(App* app) {
    Screen* sc = app_screen(app);
    for (int i = 0; i < SCREEN_MAX_NODES; i++)
        if (sc->n[i].used && sc->n[i].split == SPLIT_NONE && sc->n[i].editor == ED_VIEW3D) return i;
    return -1;
}

static void mrb_check(bool ok, const char* what, int a, int b) {
    if (!ok) g_mrb.bad++;
    sm_log("mrb: %s (%d / %d)%s", what, a, b, ok ? "" : "  ERRADO");
}

static bool mrb_step(App* app, int step) {
    View3D* v = &app->view;
    float cx = v->x + v->w * 0.5f, cy = v->y + v->h * 0.5f;
    switch (step) {
    case 0:
        memset(&g_mrb, 0, sizeof g_mrb);
        g_mrb.split_area = -1;
        for (int k = 0; k < edit_toolbar_slot_count(); k++) {
            if (edit_toolbar_slot_object(k)) g_mrb.slots_obj++;
            else g_mrb.slots_edit++;
        }
        app_set_workspace(app, WS_LAYOUT);
        sm_back_to_object(app);
        sm_select_mesh(app);
        return true;
    case 1:
        mrb_check(ui_toolbar_count("toolbar") == TOOL_COUNT + g_mrb.slots_obj, "Layout, Modo Objeto: grupo Modelagem na barra",
                  ui_toolbar_count("toolbar"), TOOL_COUNT + g_mrb.slots_obj);
        app_set_workspace(app, WS_ANIMATION);
        return true;
    case 2:
        mrb_check(ui_toolbar_count("toolbar") == TOOL_COUNT, "Animation: sem o grupo por padrão", ui_toolbar_count("toolbar"), TOOL_COUNT);
        ui_object_model_tools_set(app, true); // Vista > Ferramentas de modelagem na barra
        return true;
    case 3:
        mrb_check(ui_toolbar_count("toolbar") == TOOL_COUNT + g_mrb.slots_obj, "Animation: o menu Vista liga o grupo",
                  ui_toolbar_count("toolbar"), TOOL_COUNT + g_mrb.slots_obj);
        app->model_tools[WS_ANIMATION] = 0;
        app_set_workspace(app, WS_LAYOUT);
        sm_select_mesh(app);
        app_toggle_edit_mode(app);
        return true;
    case 4:
        mrb_check(app_edit_mesh(app) && ui_toolbar_count("toolbar") == TOOL_COUNT + g_mrb.slots_edit,
                  "Modo Edição: uma barra só por categorias", ui_toolbar_count("toolbar"), TOOL_COUNT + g_mrb.slots_edit);
        app_set_select_mode(app, SELECT_VERTEX);
        app_smoke_hold_mouse(true, cx, cy);
        mrb_check(ui_mesh_pie_open(app, cx, cy, 0) && ui_marking_menu_active(), "pizza de modelagem aberta", 1, 1);
        return true;
    case 5: {
        float pts[6][2];
        for (int i = 0; i < 6; i++) pts[i][0] = cx + (float)i * 15.0f, pts[i][1] = cy; // a stroke to the east: Face
        bool ran = ui_marking_menu_stroke(app, ui_mesh_pie_menu(), (const float (*)[2])pts, 6);
        mrb_check(ran, "pizza: o gesto para o leste roda um item", ran, 1);
        sm_key_tap(ImGuiKey_Escape); // the pie waiting for a tap closes
        return true;
    }
    case 6:
        mrb_check(app->select_mode == SELECT_FACE && !ui_marking_menu_active(), "pizza: modo de seleção Face", (int)app->select_mode,
                  SELECT_FACE);
        app_select_all(app, 0);
        app_hs_modal_begin(app, HSM_INSET);
        if (app->hs) app->hs->call.p.inset.use_individual = true; // all faces of a closed cube: a region inset has no border
        {
            ImGuiIO* io = igGetIO_Nil();
            ImGuiIO_AddInputCharacter(io, '0');
            ImGuiIO_AddInputCharacter(io, '.');
            ImGuiIO_AddInputCharacter(io, '1');
        }
        return true;
    case 7: {
        HsState* h = app->hs;
        char hud[96] = "";
        bool hud_ok = app_hs_hud(app, hud, sizeof hud) && strstr(hud, "0.1");
        float t = h ? h->call.p.inset.thickness : -1.0f;
        mrb_check(h && h->modal == HSM_INSET && fabsf(t - 0.1f) < 1e-5f && hud_ok, "Inset: 0.1 digitado e no HUD", (int)(t * 1000.0f), 100);
        sm_log("mrb: HUD \"%s\"", hud);
        sm_key_tap(ImGuiKey_Enter);
        return true;
    }
    case 8: {
        HsState* h = app->hs;
        bool ok = h && h->modal == HSM_NONE && h->last_valid && h->last.op == HSOP_INSET && fabsf(h->last.p.inset.thickness - 0.1f) < 1e-5f;
        mrb_check(ok, "Inset confirmado com 0.1 (Enter)", ok, 1);
        if (!ok && h) sm_log("mrb: modal %d, last_valid %d, op %d, espessura %.4f", h->modal, h->last_valid, h->last.op, h->last.p.inset.thickness);
        app_undo(app);
        // two 3D views side by side, the mouse over the left one
        int n = mrb_view3d_node(app);
        Screen* sc = app_screen(app);
        int b = n >= 0 ? screen_split(sc, n, SPLIT_COLS) : -1;
        g_mrb.split_area = b >= 0 ? sc->n[b].area_id : -1;
        ui_layout_changed(app);
        return true;
    }
    case 9: {
        int n = mrb_view3d_node(app);
        Screen* sc = app_screen(app);
        if (n >= 0) app_smoke_hold_mouse(true, sc->n[n].x + sc->n[n].w * 0.5f, sc->n[n].y + sc->n[n].h * 0.5f);
        app_select_all(app, 0);
        app_mesh_tool_set(app, MTOOL_INSET); // a gizmo (the free ring) in both views
        return true;
    }
    case 10: {
        MeshToolState* s = app->mts;
        int views = 0;
        Screen* sv = app_screen(app); // the 3D views of this tab
        for (int i = 0; i < SCREEN_MAX_NODES; i++) views += sv->n[i].used && sv->n[i].split == SPLIT_NONE && sv->n[i].editor == ED_VIEW3D;
        bool in_active = s && s->lay.cx >= v->x && s->lay.cx <= v->x + v->w && s->lay.cy >= v->y && s->lay.cy <= v->y + v->h;
        mrb_check(views == 2 && in_active, "duas vistas: o gizmo fica na vista ativa", views, 2);
        sm_log("mrb: gizmo em %.0f,%.0f; vista ativa %.0f..%.0f", s ? s->lay.cx : -1.0f, s ? s->lay.cy : -1.0f, v->x, v->x + v->w);
        app_mesh_tool_set(app, MTOOL_NONE);
        app_smoke_hold_mouse(false, 0, 0);
        Screen* sc = app_screen(app);
        for (int i = 0; g_mrb.split_area >= 0 && i < SCREEN_MAX_NODES; i++)
            if (sc->n[i].used && sc->n[i].split == SPLIT_NONE && sc->n[i].area_id == g_mrb.split_area) {
                screen_close(sc, i);
                ui_layout_changed(app);
                break;
            }
        sm_back_to_object(app);
        return true;
    }
    case 11: sm_log(g_mrb.bad ? "mrb: FALHOU (%d)" : "mrb: OK", g_mrb.bad); return false;
    default: return false;
    }
}
