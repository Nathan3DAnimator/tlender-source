// The modeling toolbars (edit_toolbar.h: one Edit Mode bar by categories below Select / Move / Rotate / Scale /
// Transform in the 3D view's toolbar of every workspace, view and floating window, and the Object Mode "Modelagem"
// group), the active tool's gizmos and its settings strip (Blender's tool header). Tools of one slot share a button,
// as Blender's flyouts: the button shows the last pick; a right click, or holding the button, lists the slot's tools.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_hs.h"
#include "app_merge.h"
#include "crashlog.h"
#include "app_meshtool.h"
#include "edit_toolbar.h"
#include "app_mrcut.h"
#include "icons.h"
#include "io_json.h"
#include "mesh_ops.h"
#include "ui.h"

// ---------------------------------------------------------------------------
// Toolbar (edit_toolbar.h: the categories, slots and tools are data)
// ---------------------------------------------------------------------------

static const EditToolEntry* table_entry(bool object, int i) { return object ? object_toolbar_entry(i) : edit_toolbar_entry(i); }
static int table_count(bool object) { return object ? object_toolbar_count() : edit_toolbar_count(); }

// The tool is on now: the active tool, the modal running, Auto Merge switched on.
static bool entry_on(App* app, const EditToolEntry* e) {
    switch (e->kind) {
    case ET_TOOL: return app->mesh_tool == e->what;
    case ET_MODAL: return app->hs && app->hs->modal == e->what;
    case ET_MERGE: return e->what == 3 && app->scene.auto_merge;
    default: return false;
    }
}

void ui_edit_toolbar_run(App* app, const EditToolEntry* e) {
    if (!e) return;
    tl_log_action("ferramenta: %s", edit_toolbar_label(e));
    switch (e->kind) {
    case ET_TOOL: app_mesh_tool_set(app, e->what); break;
    case ET_OP: app_hs_simple(app, e->what); break;
    case ET_MODAL: app_hs_modal_begin(app, e->what); break;
    case ET_MERGE:
        if (e->what == 0) app_merge_open_menu(app);
        else if (e->what == 1) app_merge_distance_modal(app);
        else if (e->what == 2) app_merge_target_weld(app);
        else app_auto_merge_toggle(app);
        break;
    case ET_BOOL: app_bool_tool(app, e->what, true); break; // the operands stay as cutters (modifiers)
    case ET_BOXCUT: app_boxcut_begin(app); break;
    case ET_MODIFIER: ui_modifier_add(app, e->what); break;
    case ET_OBJECTS:
        if (e->what == 0) app_join(app);
        else app_merge_meshes_modal(app);
        break;
    default: break;
    }
}

// The entry a slot shows: the active tool when it is one of the slot's, else the last pick, else the slot's first.
static int slot_shown(App* app, int slot) {
    bool object = edit_toolbar_slot_object(slot);
    for (int i = 0; i < table_count(object); i++) {
        const EditToolEntry* e = table_entry(object, i);
        if (e->slot == slot && e->kind == ET_TOOL && entry_on(app, e)) return i;
    }
    MeshToolState* s = app_mts(app);
    int pick = s ? s->slot_pick[slot] - 1 : -1;
    const EditToolEntry* p = table_entry(object, pick);
    return p && p->slot == slot ? pick : edit_toolbar_slot_first(slot);
}

static void entry_tooltip(const EditToolEntry* e) {
    ui_tooltip_rich(TR(edit_toolbar_label(e)), TR(edit_toolbar_category_name(edit_toolbar_slot_category(e->slot))), TR(e->tip),
                    TR(e->howto), NULL, e->action);
}

static void slot_popup(App* app, int slot) {
    if (!igBeginPopup("##etslot", 0)) return;
    bool object = edit_toolbar_slot_object(slot);
    igSeparatorText(TR(edit_toolbar_category_name(edit_toolbar_slot_category(slot))));
    for (int i = 0; i < table_count(object); i++) {
        const EditToolEntry* e = table_entry(object, i);
        if (e->slot != slot) continue;
        igPushID_Int(i);
        if (ui_menu_item((IconId)edit_toolbar_icon(e), TR(edit_toolbar_label(e)), e->action, entry_on(app, e), true)) {
            MeshToolState* s = app_mts(app);
            if (s) s->slot_pick[slot] = i + 1; // the button shows it from now on
            ui_edit_toolbar_run(app, e);
        }
        entry_tooltip(e);
        igPopID();
    }
    igEndPopup();
}

// The slots of one table (Edit Mode or Object Mode), a divider before each category.
static void draw_slots(App* app, bool object) {
    static int popup_slot = -1;
    int last_cat = -1;
    for (int slot = 0; slot < edit_toolbar_slot_count(); slot++) {
        if (edit_toolbar_slot_object(slot) != object) continue;
        int shown = slot_shown(app, slot);
        const EditToolEntry* e = table_entry(object, shown);
        if (!e) continue;
        int cat = edit_toolbar_slot_category(slot);
        if (cat != last_cat) { // Selecionar | Transformar | Extrudar e criar | Cortar | ...
            ui_toolbar_group();
            ui_toolbar_group_key(edit_toolbar_category_name(cat)); // its name on the grip, its key in the columns
        }
        last_cat = cat;
        int variants = 0;
        bool on = false;
        for (int i = 0; i < table_count(object); i++) {
            const EditToolEntry* k = table_entry(object, i);
            if (k->slot != slot) continue;
            variants++;
            on |= entry_on(app, k);
        }
        igPushID_Int(2000 + slot);
        ui_toolbar_next_rich(TR(edit_toolbar_category_name(cat)), TR(e->howto));
        if (ui_toolbar_button("##et", (IconId)edit_toolbar_icon(e), on, TR(edit_toolbar_label(e)), TR(e->tip), e->action,
                              variants > 1))
            ui_edit_toolbar_run(app, e);
        if (ui_toolbar_flyout()) { // right click or holding the button lists the slot's tools
            popup_slot = slot;
            igOpenPopup_Str("##etslot", 0);
        }
        if (popup_slot == slot) slot_popup(app, slot);
        igPopID();
    }
}

void ui_mesh_toolbar_items(App* app) {
    if (!app_mts(app)) return;
    draw_slots(app, false);
}

// --- Object Mode: the "Modelagem" group ---------------------------------------------------------------------------

bool ui_object_model_tools_shown(App* app) {
    int k = app->workspace >= 0 && app->workspace < 32 ? app->workspace : 0;
    signed char v = app->model_tools[k];
    return v ? v > 0 : edit_toolbar_object_default(app->workspace);
}

void ui_object_model_tools_set(App* app, bool shown) {
    int k = app->workspace >= 0 && app->workspace < 32 ? app->workspace : 0;
    app->model_tools[k] = shown ? 1 : -1;
}

void ui_object_toolbar_items(App* app) {
    if (app->mode != MODE_OBJECT || !app_mts(app)) return;
    if (!ui_object_model_tools_shown(app)) return; // the View menu shows it again
    draw_slots(app, true);
}

// ---------------------------------------------------------------------------
// The modeling pie (Shift+Q): a marking menu as data, run by ui_marking_menu.c
// ---------------------------------------------------------------------------

static const char PIE_JSON[] =
    "{ \"nome\": \"Modelagem\", \"radial\": {"
    " \"W\": { \"acao\": \"SELECT_VERTEX\", \"nome\": \"Vértice\" },"
    " \"N\": { \"acao\": \"SELECT_EDGE\", \"nome\": \"Aresta\" },"
    " \"E\": { \"acao\": \"SELECT_FACE\", \"nome\": \"Face\" },"
    " \"S\": { \"acao\": \"MERGE_MENU\", \"nome\": \"Mesclar...\" },"
    " \"SW\": { \"acao\": \"MESH_DISSOLVE\", \"nome\": \"Dissolver\" },"
    " \"SE\": { \"acao\": \"MESH_SEPARATE\", \"nome\": \"Separar...\" },"
    " \"NW\": { \"acao\": \"MESH_NORMALS_MENU\", \"nome\": \"Normais...\" },"
    " \"NE\": { \"acao\": \"MESH_NORMALS\", \"nome\": \"Recalcular normais\" } },"
    " \"lista\": [ { \"acao\": \"MESH_REDO_PANEL\", \"nome\": \"Ajustar última operação\" },"
    " { \"acao\": \"MESH_SELECT_SIMILAR\", \"nome\": \"Selecionar semelhantes...\" } ] }";
// The names above, for the translation table (tlender_tests i18n finds the msgids in N_ calls).
static const char* const PIE_NAMES[] = { N_("Modelagem"), N_("Vértice"), N_("Aresta"), N_("Face"), N_("Mesclar..."),
                                         N_("Dissolver"), N_("Separar..."), N_("Normais..."), N_("Recalcular normais"),
                                         N_("Ajustar última operação"), N_("Selecionar semelhantes...") };

const JsonValue* ui_mesh_pie_menu(void) {
    static JsonDoc doc;
    static bool parsed, ok;
    if (!parsed) {
        char err[128];
        parsed = true;
        ok = json_parse(PIE_JSON, sizeof PIE_JSON - 1, &doc, err, sizeof err);
        (void)PIE_NAMES;
    }
    return ok ? &doc.root : NULL;
}

bool ui_mesh_pie_open(App* app, float x, float y, int key) {
    if (!app_edit_mesh(app) || app_hs_modal_active(app) || app->view.modal != MODAL_NONE) return false;
    return ui_marking_menu_open_key(app, ui_mesh_pie_menu(), key, x, y);
}

// ---------------------------------------------------------------------------
// Gizmos
// ---------------------------------------------------------------------------

static ImU32 hot_col(ImU32 c, bool hot) { return hot ? COL32(255, 255, 255, 255) : c; }

// A "+" button: a filled disc (Blender's backdrop) with a plus, and the help line from the center.
static void draw_plus(ImDrawList* dl, const MeshToolLayout* L, int p, float sc, bool line) {
    bool hot = L->hot == p;
    ImU32 c = L->col[p];
    ImU32 fill = (c & 0x00FFFFFFu) | ((ImU32)(hot ? 230 : 150) << 24);
    if (line) ImDrawList_AddLine(dl, V2(L->cx, L->cy), V2(L->x[p], L->y[p]), (c & 0x00FFFFFFu) | 0x99000000u, 1.5f * sc);
    ImDrawList_AddCircleFilled(dl, V2(L->x[p], L->y[p]), L->r[p], fill, 24);
    float k = L->r[p] * 0.55f;
    ImU32 ink = hot ? COL32(0, 0, 0, 255) : COL32(255, 255, 255, 255);
    ImDrawList_AddLine(dl, V2(L->x[p] - k, L->y[p]), V2(L->x[p] + k, L->y[p]), ink, 2.0f * sc);
    ImDrawList_AddLine(dl, V2(L->x[p], L->y[p] - k), V2(L->x[p], L->y[p] + k), ink, 2.0f * sc);
}

static void draw_spin_dial(App* app, ImDrawList* dl, const MeshToolLayout* L, float sc) {
    MeshToolState* s = app_mts(app);
    int hot_axis = L->hot >= MTP_SPIN && L->hot < MTP_SHEAR ? (L->hot - MTP_SPIN) / 2 : -1;
    for (int i = 0; i < 3; i++) {
        if (!(s->spin_axes & (1 << i))) continue;
        // the ring leaves a gap around the buttons (Blender: 2 pi minus 0.92 of a quarter turn); hovered: whole
        float gap = hot_axis == i ? 0.0f : 0.5f * 0.92f * (TL_PI * 0.5f);
        const int n = 64;
        ImVec2_c pts[65];
        int k = 0;
        for (int j = 0; j <= n; j++) {
            float a = gap + (2.0f * TL_PI - 2.0f * gap) * (float)j / (float)n;
            vec3 p = v3_add(L->center, v3_scale(v3_add(v3_scale(L->spin_u[i], cosf(a)), v3_scale(L->spin_v[i], sinf(a))), L->spin_r));
            float x, y;
            if (!view3d_project(&app->view, p, &x, &y)) continue;
            pts[k++] = V2(x, y);
        }
        ImU32 c = L->col[MTP_SPIN + i * 2] ? L->col[MTP_SPIN + i * 2] : COL32(255, 255, 255, 255);
        ImU32 ring = (c & 0x00FFFFFFu) | ((ImU32)(hot_axis == i ? 255 : 153) << 24);
        if (k > 1) ImDrawList_AddPolyline(dl, pts, k, ring, 2.0f * sc, hot_axis == i ? ImDrawFlags_Closed : 0);
        for (int j = 0; j < 2; j++)
            if (L->on[MTP_SPIN + i * 2 + j]) draw_plus(dl, L, MTP_SPIN + i * 2 + j, sc, false);
    }
    ImDrawList_AddCircleFilled(dl, V2(L->cx, L->cy), 2.5f * sc, COL32(255, 255, 255, 200), 10);
}

static void draw_polybuild(App* app, ImDrawList* dl, float sc) {
    MeshToolState* s = app_mts(app);
    Mesh* m = app_edit_mesh(app);
    Object* o = app_mode_object(app);
    if (!s || !m || !o || s->pb_kind == POLYBUILD_NONE) return;
    mat4 M = object_matrix(o);
    ImU32 c = COL32(255, 210, 60, 255);
    float x0, y0, x1, y1;
    if (s->pb_kind == POLYBUILD_VERT && s->pb_idx < m->vert_count) {
        if (view3d_project(&app->view, mat4_mul_point(M, m->co[s->pb_idx]), &x0, &y0))
            ImDrawList_AddCircle(dl, V2(x0, y0), 6.0f * sc, c, 16, 2.5f * sc);
    } else if (s->pb_kind == POLYBUILD_EDGE && s->pb_idx < m->edge_count + m->loose_count) {
        const uint32_t* e = s->pb_idx < m->edge_count ? m->edges[s->pb_idx] : m->loose[s->pb_idx - m->edge_count];
        if (view3d_project(&app->view, mat4_mul_point(M, m->co[e[0]]), &x0, &y0) &&
            view3d_project(&app->view, mat4_mul_point(M, m->co[e[1]]), &x1, &y1))
            ImDrawList_AddLine(dl, V2(x0, y0), V2(x1, y1), c, 3.0f * sc);
    } else if (s->pb_kind == POLYBUILD_FACE && s->pb_idx < m->face_count) {
        uint32_t st = m->face_start[s->pb_idx], n = m->face_size[s->pb_idx];
        ImVec2_c pts[64];
        int k = 0;
        for (uint32_t i = 0; i < n && k < 64; i++)
            if (view3d_project(&app->view, mat4_mul_point(M, m->co[m->loops[st + i]]), &x0, &y0)) pts[k++] = V2(x0, y0);
        if (k > 2) {
            ImDrawList_AddConvexPolyFilled(dl, pts, k, COL32(255, 210, 60, 50));
            ImDrawList_AddPolyline(dl, pts, k, c, 2.0f * sc, ImDrawFlags_Closed);
        }
    }
}

// Every 3D view draws the gizmo of its own projection; only the active one (under the mouse) lights the part under it,
// draws the Bisect line being dragged (screen points of that view) and sets the hand cursor.
void ui_mesh_tool_draw(App* app, ImDrawList* dl, bool active) {
    MeshToolState* s = app->mts;
    if (!s || !app_mesh_tool_active(app)) return;
    HsState* h = app->hs;
    if (app->view.modal != MODAL_NONE || (h && h->modal != HSM_NONE)) return; // the operator runs: its own preview
    float sc = app->ui_scale;
    ImGuiIO* io = igGetIO_Nil();
    if (s->bisect_drag) {
        if (!active) return;
        ImDrawList_AddLine(dl, V2(s->bx0, s->by0), V2(s->bx1, s->by1), COL32(255, 255, 255, 230), 2.0f * sc);
        ImDrawList_AddCircleFilled(dl, V2(s->bx0, s->by0), 3.0f * sc, COL32(255, 255, 255, 230), 10);
        return;
    }
    if (app->mesh_tool == MTOOL_POLYBUILD) draw_polybuild(app, dl, sc);
    app_mrcut_draw(app, dl);
    MeshToolLayout* L = &s->lay;
    // the inactive views: a mouse far away (nothing hot), and their layout must not stay in s->lay for the next press
    MeshToolLayout other;
    if (!active) L = &other;
    if (!app_mtool_layout(app, L, active ? io->MousePos.x : -1e6f, active ? io->MousePos.y : -1e6f)) return;
    switch (L->kind) {
    case MTG_HANDLE_NORMAL: {
        bool hot = L->hot == MTP_HANDLE;
        ImU32 c = hot_col(L->col[MTP_HANDLE], hot);
        ImDrawList_AddLine(dl, V2(L->cx, L->cy), V2(L->x[0], L->y[0]), (c & 0x00FFFFFFu) | 0x99000000u, 1.5f * sc);
        ImDrawList_AddCircleFilled(dl, V2(L->x[0], L->y[0]), L->r[0], (c & 0x00FFFFFFu) | (hot ? 0xE6000000u : 0x80000000u), 20);
        ImDrawList_AddCircle(dl, V2(L->x[0], L->y[0]), L->r[0], c, 20, 1.5f * sc);
        if (app->mesh_tool == MTOOL_PRESS_PULL) { // MR-D: the action the handle runs, by the selection
            const char* what = TR(app_hs_press_pull_label(app_hs_press_pull_kind(app)));
            ImVec2_c p = V2(L->x[0] + L->r[0] + 6.0f * sc, L->y[0] - 8.0f * sc);
            ImVec2_c ts = igCalcTextSize(what, NULL, false, -1.0f);
            ImDrawList_AddRectFilled(dl, V2(p.x - 3 * sc, p.y - 1 * sc), V2(p.x + ts.x + 3 * sc, p.y + ts.y + 1 * sc),
                                     COL32(20, 20, 20, hot ? 230 : 170), 3.0f * sc, 0);
            ImDrawList_AddText_Vec2(dl, p, COL32(255, 255, 255, 255), what, NULL);
        }
        break;
    }
    case MTG_HANDLE_FREE: {
        bool hot = L->hot == MTP_HANDLE;
        ImU32 c = hot_col(L->col[MTP_HANDLE], hot);
        ImDrawList_AddCircleFilled(dl, V2(L->x[0], L->y[0]), L->r[0], (c & 0x00FFFFFFu) | (hot ? 0x40000000u : 0x20000000u), 40);
        ImDrawList_AddCircle(dl, V2(L->x[0], L->y[0]), L->r[0], c, 40, 2.0f * sc);
        break;
    }
    case MTG_EXTRUDE:
        for (int p = MTP_PLUS; p < MTP_PLUS + 4; p++)
            if (L->on[p]) draw_plus(dl, L, p, sc, true);
        break;
    case MTG_SPIN: draw_spin_dial(app, dl, L, sc); break;
    case MTG_SHEAR:
        for (int k = 0; k < 4; k++) {
            int p = MTP_SHEAR + k;
            ImU32 c = L->hot == p ? COL32(255, 255, 255, 255) : L->col[p];
            float hx = L->bar_dx[k] * L->r[p], hy = L->bar_dy[k] * L->r[p], w = 3.0f * sc;
            ImDrawList_AddRectFilled(dl, V2(L->x[p] - hx - L->bar_dy[k] * w, L->y[p] - hy - L->bar_dx[k] * w),
                                     V2(L->x[p] + hx + L->bar_dy[k] * w, L->y[p] + hy + L->bar_dx[k] * w), c, 1.0f * sc, 0);
        }
        break;
    default: break;
    }
    if (active && L->hot != MTP_NONE && app_view_mouse_free(app)) igSetMouseCursor(ImGuiMouseCursor_Hand);
}

// ---------------------------------------------------------------------------
// Tool settings (Blender's tool header)
// ---------------------------------------------------------------------------

void ui_mesh_tool_settings(App* app, float y) {
    if (!app_mesh_tool_active(app)) return;
    MeshToolState* s = app_mts(app);
    HsState* h = app_hs(app);
    View3D* v = &app->view;
    float sc = app->ui_scale;
    const MeshToolInfo* ti = mesh_tool_info(app->mesh_tool);
    if (!s || !h || !ti) return;
    igSetNextWindowBgAlpha(0.88f);
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 3 * sc));
    igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 5.0f * sc);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing;
    // its width from the frame before, per view (each 3D view centers its own strip: quad view, side by side, floating)
    static struct { float x, y, w; } widths[8];
    static int next_width;
    int wi = -1;
    for (int i = 0; i < 8 && wi < 0; i++)
        if (widths[i].w > 0.0f && widths[i].x == v->x && widths[i].y == v->y) wi = i;
    if (wi < 0) { // a view seen the first time (or moved): a guess until it is drawn once
        wi = next_width++ % 8;
        widths[wi].x = v->x, widths[wi].y = v->y, widths[wi].w = 200.0f * sc;
    }
    float last_w = widths[wi].w;
    if (ui_overlay_begin("mt_settings", v->x + (v->w - last_w) * 0.5f, y, flags)) {
        ui_icon((IconId)ti->icon, COL32(230, 230, 230, 255));
        igSameLine(0, 4 * sc);
        igTextUnformatted(TR(ti->label), NULL);
        float fw = 70.0f * sc;
        switch (app->mesh_tool) {
        case MTOOL_EXTRUDE: {
            igSameLine(0, 12 * sc);
            const char* items[2] = { TR("Normal"), TR("XYZ") };
            igSetNextItemWidth(fw);
            if (igBeginCombo("##mtaxis", items[s->extrude_axis], 0)) {
                for (int i = 0; i < 2; i++)
                    if (igSelectable_Bool(items[i], s->extrude_axis == i, 0, V2(0, 0))) s->extrude_axis = i;
                igEndCombo();
            }
            ui_tooltip(TR("Eixos dos botões +: a normal da seleção ou X / Y / Z da orientação"), -1);
            break;
        }
        case MTOOL_LOOPCUT:
            igSameLine(0, 12 * sc);
            igSetNextItemWidth(fw);
            igDragInt(TR("Cortes##mtcuts"), &h->loopcut_cuts, 0.05f, 1, 64, "%d", 0);
            break;
        case MTOOL_OFFSET_LOOP:
            igSameLine(0, 12 * sc);
            igCheckbox(TR("Fechar as pontas"), &s->offset_cap);
            break;
        case MTOOL_POLYBUILD:
            igSameLine(0, 12 * sc);
            igCheckbox(TR("Criar quads"), &s->polybuild_quads);
            break;
        case MTOOL_SPIN: {
            igSameLine(0, 12 * sc);
            igSetNextItemWidth(fw);
            igDragInt(TR("Passos##mtsteps"), &s->spin_steps, 0.05f, 1, 1000, "%d", 0);
            static const char* ax[3] = { "X", "Y", "Z" };
            for (int i = 0; i < 3; i++) {
                igSameLine(0, 6 * sc);
                bool b = (s->spin_axes >> i) & 1;
                char id[16];
                snprintf(id, sizeof id, "%s##spa%d", ax[i], i);
                if (igCheckbox(id, &b)) s->spin_axes = b ? (s->spin_axes | (1 << i)) : (s->spin_axes & ~(1 << i));
            }
            break;
        }
        case MTOOL_SMOOTH:
            igSameLine(0, 12 * sc);
            igSetNextItemWidth(fw);
            igDragInt(TR("Repetir##mtrep"), &s->smooth_repeat, 0.05f, 1, 100, "%d", 0);
            break;
        case MTOOL_RANDOMIZE:
            igSameLine(0, 12 * sc);
            igSetNextItemWidth(fw);
            igDragFloat(TR("Uniforme##mtuni"), &s->rand_uniform, 0.005f, 0.0f, 1.0f, "%.2f", 0);
            igSameLine(0, 8 * sc);
            igSetNextItemWidth(fw);
            igDragFloat(TR("Normal##mtnor"), &s->rand_normal, 0.005f, 0.0f, 1.0f, "%.2f", 0);
            igSameLine(0, 8 * sc);
            igSetNextItemWidth(fw);
            igDragInt(TR("Semente##mtseed"), &s->rand_seed, 0.1f, 0, 10000, "%d", 0);
            break;
        case MTOOL_BEVEL:
        case MTOOL_REBEVEL:
            igSameLine(0, 12 * sc);
            igSetNextItemWidth(fw);
            igDragInt(TR("Segmentos##mtseg"), &h->bevel.segments, 0.05f, 1, 100, "%d", 0);
            igSameLine(0, 8 * sc);
            igCheckbox(TR("Quad Chamfer##mtquad"), &h->bevel.quad);
            ui_tooltip(TR("Só quads no chanfro e nos cantos (como o 3ds Max)"), -1);
            if (h->bevel.quad) {
                float curv = 1.0f - h->bevel.flat;
                igSameLine(0, 8 * sc);
                igSetNextItemWidth(fw);
                if (igSliderFloat(TR("Curvatura##mtcurv"), &curv, 0.0f, 1.0f, "%.2f", 0)) h->bevel.flat = 1.0f - curv;
            }
            break;
        case MTOOL_PRESS_PULL:
            igSameLine(0, 12 * sc);
            igTextDisabled("%s", TR(app_hs_press_pull_label(app_hs_press_pull_kind(app))));
            break;
        case MTOOL_FALLOFF_LINEAR:
        case MTOOL_TWIST:
        case MTOOL_TAPER: {
            igSameLine(0, 12 * sc);
            const char* shapes[FALLOFF_SHAPE_COUNT];
            for (int i = 0; i < FALLOFF_SHAPE_COUNT; i++) shapes[i] = TR(falloff_shape_name(i));
            igSetNextItemWidth(fw * 1.2f);
            igCombo_Str_arr(TR("Curva##mtfoshape"), &s->falloff.shape, shapes, FALLOFF_SHAPE_COUNT, -1);
            igSameLine(0, 8 * sc);
            if (igSmallButton(TR("Ajustar à seleção"))) app_mtool_falloff_fit(app);
            ui_tooltip(TR("O falloff linear de uma ponta à outra do lado mais comprido da seleção"), -1);
            if (app->mesh_tool == MTOOL_FALLOFF_LINEAR) {
                igSameLine(0, 8 * sc);
                if (igSmallButton(TR("Desligar##mtfooff"))) s->falloff.type = FALLOFF_NONE;
            }
            break;
        }
        default: app_mrcut_settings(app); break;
        }
        widths[wi].w = igGetWindowWidth();
    }
    ui_overlay_end();
    igPopStyleVar(2);
}

// ---------------------------------------------------------------------------
// MR-D: the falloff and the click action center in the view
// ---------------------------------------------------------------------------

void ui_falloff_draw(App* app, ImDrawList* dl) {
    MeshToolState* s = app->mts;
    if (!s || app->mode != MODE_EDIT || !app_edit_mesh(app)) return;
    View3D* v = &app->view;
    float sc = app->ui_scale;
    if (s->fo_drag) { // the line being drawn
        ImDrawList_AddLine(dl, V2(s->fo_x0, s->fo_y0), V2(s->fo_x1, s->fo_y1), COL32(255, 170, 40, 230), 2.0f * sc);
        ImDrawList_AddCircleFilled(dl, V2(s->fo_x0, s->fo_y0), 5.0f * sc, COL32(255, 170, 40, 255), 16);
        ImDrawList_AddCircle(dl, V2(s->fo_x1, s->fo_y1), 5.0f * sc, COL32(255, 170, 40, 255), 16, 2.0f * sc);
    }
    const XformFalloff* f = app_mtool_falloff(app);
    if (f && f->type == FALLOFF_LINEAR && !s->fo_drag) {
        // start (full effect) to end (none): a line fading out, ticks of the weight along it
        float x0, y0, x1, y1;
        if (view3d_project(v, f->start, &x0, &y0) && view3d_project(v, f->end, &x1, &y1)) {
            const int N = 16;
            for (int i = 0; i < N; i++) {
                float t0 = (float)i / N, t1 = (float)(i + 1) / N;
                float w = falloff_shape_weight(f->shape, 1.0f - 0.5f * (t0 + t1));
                ImDrawList_AddLine(dl, V2(x0 + (x1 - x0) * t0, y0 + (y1 - y0) * t0), V2(x0 + (x1 - x0) * t1, y0 + (y1 - y0) * t1),
                                   COL32(255, 170, 40, (int)(60 + 195 * w)), 3.0f * sc);
            }
            float dx = x1 - x0, dy = y1 - y0, l = hypotf(dx, dy);
            if (l > 1.0f) {
                float nx = -dy / l, ny = dx / l;
                for (int i = 0; i <= 4; i++) {
                    float t = i / 4.0f, w = falloff_shape_weight(f->shape, 1.0f - t), h = (3.0f + 9.0f * w) * sc;
                    float px = x0 + dx * t, py = y0 + dy * t;
                    ImDrawList_AddLine(dl, V2(px - nx * h, py - ny * h), V2(px + nx * h, py + ny * h), COL32(255, 170, 40, 200), 1.5f * sc);
                }
            }
            ImDrawList_AddCircleFilled(dl, V2(x0, y0), 5.0f * sc, COL32(255, 170, 40, 255), 16);
            ImDrawList_AddCircle(dl, V2(x1, y1), 5.0f * sc, COL32(255, 170, 40, 255), 16, 2.0f * sc);
            ImDrawList_AddText_Vec2(dl, V2(x0 + 8 * sc, y0 - 18 * sc), COL32(255, 200, 120, 255), "100%", NULL);
            ImDrawList_AddText_Vec2(dl, V2(x1 + 8 * sc, y1 - 18 * sc), COL32(255, 200, 120, 255), "0%", NULL);
        }
    }
    if (f && f->type == FALLOFF_RADIAL && v->modal != MODAL_NONE) { // its size around the pivot (Blender's circle)
        float cx, cy;
        if (view3d_project(v, v->pivot, &cx, &cy)) {
            float px = view3d_pixel_size(v, v->pivot);
            float r = px > 0.0f ? f->radius / px : 0.0f;
            if (r > 2.0f && r < 20000.0f) {
                ImDrawList_AddCircle(dl, V2(cx, cy), r, COL32(255, 255, 255, 140), 64, 1.5f * sc);
                ImDrawList_AddCircle(dl, V2(cx, cy), r * 0.5f, COL32(255, 255, 255, 50), 64, 1.0f * sc);
            }
        }
    }
    vec3 co, ax[3];
    if (app->scene.pivot_point == PIVOT_CLICK && app_mtool_click_center(app, &co, ax)) { // the action center
        float cx, cy;
        if (view3d_project(v, co, &cx, &cy)) {
            float len = 40.0f * sc * view3d_pixel_size(v, co);
            static const ImU32 cols[3] = { COL32(255, 51, 82, 255), COL32(139, 220, 0, 255), COL32(40, 144, 255, 255) };
            for (int i = 0; i < 3; i++) {
                float ex, ey;
                if (view3d_project(v, v3_add(co, v3_scale(ax[i], len)), &ex, &ey))
                    ImDrawList_AddLine(dl, V2(cx, cy), V2(ex, ey), cols[i], 2.0f * sc);
            }
            ImDrawList_AddCircle(dl, V2(cx, cy), 6.0f * sc, COL32(255, 255, 255, 230), 16, 2.0f * sc);
        }
    }
}
