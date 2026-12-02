// Areas on screen, like Blender's: every workspace is a tree of areas (screen.h). Dragging the gap between two areas
// resizes them, the editor button at the start of each header changes the area's editor or splits, maximizes and
// closes it, and a right click on a gap joins or swaps the areas beside it. 3D viewport areas each keep their own
// view; the one under the mouse is the active view (app->view).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_sculpt.h"
#include "app_texpaint.h"
#include "imagelib.h"
#include "node_preview.h"
#include "platform.h"
#include "image.h"
#include "ui.h"
#include "gpencil_draw.h"
#include "ui_drag.h"
#include "editor_menu.h"
#include "app_assets.h"
#include "app_merge.h"
#include "asset_browser.h"
#include "app_retopo.h"

#include <cimgui_impl.h>

static int s_area = -1;       // area being drawn (its id)
double g_ui_area_ms[ED_COUNT]; // ui.h
double g_ui_dbg_ms[8];         // ui.h
static int s_float = -1;      // floating window being drawn (index in app->floats), -1: a docked area
static int s_border_hot = -1; // split whose gap is under the mouse
static int s_border_menu = -1; // split of the open gap menu
static bool s_open_border_menu;

// An area operation chosen in a menu, applied after every area is drawn (the tree stays put during the frame).
enum { AOP_NONE, AOP_EDITOR, AOP_SPLIT, AOP_CLOSE, AOP_MAXIMIZE, AOP_JOIN, AOP_SWAP };
static struct {
    int op, area, arg;
} s_pending;

static const IconId k_editor_icons[ED_COUNT] = { ICON_OBJECT,           ICON_EDITOR_NODE,  ICON_EDITOR_TIMELINE,
                                                 ICON_EDITOR_OUTLINER,  ICON_EDITOR_PROPERTIES, ICON_EDITOR_IMAGE,
                                                 ICON_EDITOR_DOPESHEET, ICON_EDITOR_GRAPH, ICON_EDITOR_ANIMGRAPH,
                                                 ICON_ANIM_LAYERS,      ICON_PICKER,            ICON_HELP,
                                                 ICON_EDITOR_IMAGE,      ICON_AS_BROWSER,       ICON_TP_TEX2D,
                                                 ICON_TP_LAYER_PAINT,    ICON_TP_TEXTURING,     ICON_TP_SHELF,
                                                 ICON_LT_LIGHTING, ICON_COMPOSITOR, ICON_SEQUENCER,
                                                 ICON_FACE_CTRL,
                                                 ICON_ANIM_TIMELINE, ICON_SIMNODES, ICON_CLIP, ICON_ROTO,
                                                 [ED_SEQ_PREVIEW] = ICON_SEQUENCER, [ED_POSELIB] = ICON_POSE,
                                                 [ED_TEXT] = ICON_FILE_NEW, [ED_CONSOLE] = ICON_KEYBOARD,
                                                 [ED_NLA] = ICON_EDITOR_NLA, [ED_GEONODES] = ICON_MODIFIER, [ED_SPREADSHEET] = ICON_AS_LIST, [ED_TEXGRAPH] = ICON_TP_TEXTURING,
                                                 [ED_MOCAP] = ICON_MOCAP, [ED_RETARGET] = ICON_ARMATURE };

int ui_current_area(void) { return s_area; }

const char* ui_area_window(const char* title, const char* id) {
    static char bufs[8][192];
    static int next;
    char* b = bufs[next];
    next = (next + 1) % 8;
    snprintf(b, sizeof bufs[0], "%s###%s%d", title, id, s_area);
    return b;
}

static float gap_px(const App* app) { return fmaxf(2.0f, roundf(4.0f * app->ui_scale)); }
static float min_area_px(void) { return igGetFrameHeight() * 1.6f; }

static Screen* cur_screen(App* app) { return app_screen(app); }

// The tabs into the preferences (userpref.ini keeps them, like Blender's startup file).
void ui_tabs_to_prefs(App* app) {
    Prefs* p = &app->prefs;
    p->tab_count = 0;
    for (int t = 0; t < app->ws.count && p->tab_count < PREFS_TABS; t++)
        if (workspace_to_text(&app->ws.tabs[t], p->tabs[p->tab_count], PREFS_TAB_LEN)) p->tab_count++;
    p->tab_active = app->ws_active;
}

// A layout change stays on screen only: like Blender's startup file, the interface is kept when the preferences are
// saved (Save Preferences / Salvar padrão do usuário), and a restart or File > New brings the saved one back.
static void layout_changed(App* app) { app->layout_unsaved = true; }

void ui_layout_changed(App* app) { layout_changed(app); }

// The tabs from the preferences: the saved ones, else the factory ones (with the layouts of the old format).
void ui_tabs_from_prefs(App* app) {
    WorkspaceList* l = &app->ws;
    int next = l->next_base;
    memset(l, 0, sizeof *l);
    l->next_base = next;
    for (int t = 0; t < app->prefs.tab_count && l->count < TL_MAX_WORKSPACES; t++) {
        WorkspaceTab* w = &l->tabs[l->count];
        if (!workspace_from_text(w, app->prefs.tabs[t], workspace_new_base(l))) continue;
        char unique[TL_WORKSPACE_NAME_LEN]; // a hand-edited file may repeat names
        workspace_unique_name(l, w->name, -1, unique, sizeof unique);
        snprintf(w->name, sizeof w->name, "%s", unique);
        l->count++;
    }
    if (!l->count) {
        workspace_list_default(l);
        for (int t = 0; t < l->count; t++) {
            int k = l->tabs[t].kind;
            if (k < PREFS_LAYOUTS && app->prefs.layout[k][0])
                screen_from_text(&l->tabs[t].screen, app->prefs.layout[k], l->tabs[t].screen.id_base);
        }
    }
    int a = app->prefs.tab_active;
    app->ws_active = a >= 0 && a < l->count ? a : 0;
    app->workspace = l->tabs[app->ws_active].kind;
    app->maximized_area = -1;
}

void ui_screens_init(App* app) {
    if (app->safe_start) { // the factory tabs this time: the saved interface is what closed the last start
        int saved = app->prefs.tab_count;
        app->prefs.tab_count = 0;
        ui_tabs_from_prefs(app);
        app->prefs.tab_count = saved; // userpref.ini keeps the user's tabs
        app->layout_unsaved = true;
    } else {
        ui_tabs_from_prefs(app);
    }
    app->active_view = -1;
    app->maximized_area = -1;
    app->border_drag = -1;
    app->float_hover_area = -1;
    app->float_next_id = TL_FLOAT_ID_BASE;
    app->inject_action = -1;
}

void ui_reset_layout(App* app) {
    // fresh ids for every tab (the old areas' views are dropped); names and order stay
    for (int t = 0; t < app->ws.count; t++) workspace_reset(&app->ws, t);
    app->maximized_area = -1;
    layout_changed(app);
}

// --- 3D viewport areas and their views ------------------------------------------------------------------------------

static int slot_of_area(const App* app, int area_id) {
    for (int i = 0; i < TL_MAX_VIEW3D; i++)
        if (app->area3d[i].used && app->area3d[i].area_id == area_id) return i;
    return -1;
}

static FloatWindow* find_float(App* app, int area_id) {
    for (int i = 0; i < TL_MAX_FLOATS; i++)
        if (app->floats[i].used && app->floats[i].area_id == area_id) return &app->floats[i];
    return NULL;
}

bool app_area_is_float(const App* app, int area_id) { return find_float((App*)app, area_id) != NULL; }

static bool area_exists(const App* app, int area_id) {
    const FloatWindow* f = find_float((App*)app, area_id);
    if (f) return f->editor == ED_VIEW3D;
    for (int w = 0; w < app->ws.count; w++) {
        int n = screen_find_area(&app->ws.tabs[w].screen, area_id);
        if (n >= 0 && app->ws.tabs[w].screen.n[n].editor == ED_VIEW3D) return true;
    }
    return false;
}

bool app_area_rect(const App* app, int area_id, float* x, float* y, float* w, float* h) {
    const FloatWindow* f = find_float((App*)app, area_id);
    if (f) {
        *x = f->cx;
        *y = f->cy;
        *w = f->cw;
        *h = f->ch;
        return f->placed && f->cw >= 1.0f && f->ch >= 1.0f;
    }
    const Screen* s = &app->ws.tabs[app->ws_active].screen;
    int n = screen_find_area(s, area_id);
    if (n < 0 || s->n[n].w < 1.0f || s->n[n].h < 1.0f) return false;
    *x = s->n[n].x;
    *y = s->n[n].y;
    *w = s->n[n].w;
    *h = s->n[n].h;
    return true;
}

bool app_view_mouse_free(const App* app) {
    if (!igGetIO_Nil()->WantCaptureMouse) return true;
    // A floating 3D viewport is an ImGui window, so ImGui wants the mouse there: its content belongs to the view.
    return app->active_view >= 0 && app->float_hover_area >= 0 &&
           app->area3d[app->active_view].area_id == app->float_hover_area;
}

// A view for an area that has none: a copy of `from` (the area it was split from), else of the active view.
static int new_view_slot(App* app, int area_id, const View3D* from, int shading) {
    for (int i = 0; i < TL_MAX_VIEW3D; i++) {
        Area3D* a = &app->area3d[i];
        if (a->used) continue;
        memset(a, 0, sizeof *a);
        a->used = true;
        a->area_id = area_id;
        a->view = from ? *from : app->view;
        a->view.modal = MODAL_NONE;
        a->view.nav = NAV_NONE;
        if (shading >= 0) a->view.shading = shading;
        return i;
    }
    return -1;
}

static void sync_view_slots(App* app) {
    for (int i = 0; i < TL_MAX_VIEW3D; i++) {
        Area3D* a = &app->area3d[i];
        if (!a->used || area_exists(app, a->area_id)) continue;
        if (i == app->active_view) {
            if (app->view.modal != MODAL_NONE) app_transform_end(app, false);
            app->active_view = -1;
        }
        app_viewport_render_free(app, &a->vpr);
        a->used = false;
    }
    for (int w = 0; w < app->ws.count; w++) {
        const Screen* s = &app->ws.tabs[w].screen;
        for (int n = 0; n < SCREEN_MAX_NODES; n++)
            if (s->n[n].used && s->n[n].split == SPLIT_NONE && s->n[n].editor == ED_VIEW3D &&
                slot_of_area(app, s->n[n].area_id) < 0) // the Shading workspace previews materials (Material Preview), as
                // in Blender; the others keep the shading of the view they copy (a file's saved view)
                new_view_slot(app, s->n[n].area_id, NULL, app->ws.tabs[w].kind == WS_SHADING || app->ws.tabs[w].kind == WS_SIMULATION ? VP_MATERIAL : app->ws.tabs[w].kind == WS_LIGHTING ? VP_RENDERED : -1);
    }
    for (int i = 0; i < TL_MAX_FLOATS; i++) {
        const FloatWindow* f = &app->floats[i];
        if (f->used && f->editor == ED_VIEW3D && slot_of_area(app, f->area_id) < 0) new_view_slot(app, f->area_id, NULL, -1);
    }
}

View3D* app_area_view(App* app, int slot) { return slot == app->active_view ? &app->view : &app->area3d[slot].view; }

EditOverlay app_edit_overlay(App* app) {
    EditOverlay edit = { app->mode, app->edit_object, (int)app->select_mode, app->ui_scale, app_paint_armature(app) };
    edit.pick = app->mesh_pick;
    edit.pick_bone = app->mesh_pick ? app->pick_hover_bone : -1;
    edit.animating = app_animating(app);
    edit.merge = app_merge_preview(app);
    edit.curve_handles = app->curve_handles;
    edit.curve_normals = app->curve_normals;
    edit.curve_normal_size = app->curve_normal_size;
    edit.outline_width = (float)(app->prefs.outline_width > 0 ? app->prefs.outline_width : 1) * app->ui_scale;
    app_retopo_overlay(app, &edit); // the Retopology overlay (faces see-through, pulled toward the eye)
    edit.sculpt = app->mode == MODE_SCULPT ? app_sculpt_session(app) : NULL; // Sculpt Mode: the session in place of its mesh
    edit.sculpt_set = edit.sculpt ? app_sculpt_settings(app) : NULL;
    edit.sculpt_busy = edit.sculpt && app_sculpt_reshaping(app);
    if (app_gpencil_busy(app) && (app->gp_draw->phase == GPP_DRAW || app->gp_draw->phase == GPP_SHAPE))
        edit.gp_live = &app->gp_draw->live; // the stroke drawn
    edit.texpaint = app->mode == MODE_TEXTURE_PAINT ? app_texpaint_gpu_view(app) : NULL; // the texture sets on the GPU
    for (int i = -1; i < TL_MAX_VIEW3D && !edit.scene_world; i++) { // a view lit by the Scene World
        const View3D* v = i < 0 ? &app->view : app->area3d[i].used ? &app->area3d[i].view : NULL;
        edit.scene_world = v && v->shading == VP_MATERIAL && v->shade.scene_world;
    }
    for (int i = -1; i < TL_MAX_VIEW3D && !edit.material_preview; i++) {
        const View3D* v = i < 0 ? &app->view : app->area3d[i].used ? &app->area3d[i].view : NULL;
        edit.material_preview = v && v->shading == VP_MATERIAL;
    }
    for (int i = -1; i < TL_MAX_VIEW3D && !edit.material_channels; i++) {
        const View3D* v = i < 0 ? &app->view : app->area3d[i].used ? &app->area3d[i].view : NULL;
        edit.material_channels = v && v->shading == VP_SOLID && v->solid_color == SOLID_COLOR_TEXTURE && v->shade.tex_channel > 0;
    }
    for (int i = -1; i < TL_MAX_VIEW3D && !edit.gp_onion && !app->playing; i++) { // Grease Pencil's onion skins
        const View3D* v = i < 0 ? &app->view : app->area3d[i].used ? &app->area3d[i].view : NULL;
        edit.gp_onion = v && v->show_gp_onion;
    }
    return edit;
}

ViewImage app_view_image(App* app, int slot) {
    ViewImage img = { VK_NULL_HANDLE, 1.0f, 1.0f };
    if (slot < 0 || slot >= TL_MAX_VIEW3D || !app->area3d[slot].used) return img;
    const ViewportRender* r = &app->area3d[slot].vpr;
    if (r->rt) { // the Real-Time engine's display image, at the view's size
        if (r->shown && r->rt_set) img.set = r->rt_set;
        return img;
    }
    if (r->dlss) { // DLSS's display image (dlss_view.h), at the view's size
        if (r->shown && r->dlss_set) img.set = r->dlss_set;
        return img;
    }
    if (r->shown && r->tex.set && r->tex.width && r->tex.height) {
        img.set = r->tex.set;
        img.u = (float)r->w / (float)r->tex.width;
        img.v = (float)r->h / (float)r->tex.height;
    }
    return img;
}

// Shown now (docked in the workspace or floating), with its rectangle.
static bool slot_shown(App* app, int slot, float r[4]) {
    float t[4];
    if (!r) r = t;
    return app_area_rect(app, app->area3d[slot].area_id, &r[0], &r[1], &r[2], &r[3]);
}

// The active view follows the mouse, except while something is being dragged or a menu is open (a menu may reach
// over another area); without a 3D viewport under the mouse it stays, or goes to the first one of the workspace.
static void update_active_view(App* app) {
    const Screen* s = cur_screen(app);
    ImGuiIO* io = igGetIO_Nil();
    bool busy = app->view.modal != MODAL_NONE || app->view.nav != NAV_NONE || app->lmb_pending || app->box_active ||
                app->border_drag >= 0 || app->corner_drag || igIsMouseDown_Nil(ImGuiMouseButton_Left) ||
                igIsMouseDown_Nil(ImGuiMouseButton_Right) || igIsMouseDown_Nil(ImGuiMouseButton_Middle) ||
                igIsPopupOpen_Str("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    int want = app->active_view;
    if (want >= 0 && !slot_shown(app, want, NULL)) want = -1;
    if (!busy) {
        // A floating 3D viewport under the mouse wins over the areas below it.
        int slot = app->float_hover_area >= 0 ? slot_of_area(app, app->float_hover_area) : -1;
        if (slot < 0) {
            int n = screen_area_at(s, io->MousePos.x, io->MousePos.y);
            slot = n >= 0 && s->n[n].editor == ED_VIEW3D ? slot_of_area(app, s->n[n].area_id) : -1;
        }
        if (slot >= 0) want = slot;
    }
    for (int i = 0; i < TL_MAX_VIEW3D && want < 0; i++)
        if (app->area3d[i].used && slot_shown(app, i, NULL)) want = i;
    if (want == app->active_view) return;
    if (app->view.modal != MODAL_NONE) app_transform_end(app, false); // switching workspaces mid-transform
    if (app->active_view >= 0) app->area3d[app->active_view].view = app->view;
    if (want >= 0) app->view = app->area3d[want].view;
    app->active_view = want;
}

// --- Gaps between areas -----------------------------------------------------------------------------------------------

static void border_input(App* app) {
    Screen* s = cur_screen(app);
    ImGuiIO* io = igGetIO_Nil();
    float mx = io->MousePos.x, my = io->MousePos.y;
    if (app->border_drag >= 0) {
        s_border_hot = app->border_drag;
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            app->border_drag = -1;
            layout_changed(app);
        } else {
            screen_drag_border(s, app->border_drag, mx, my, min_area_px());
        }
        return;
    }
    s_border_hot = -1;
    // The gaps belong to no window: ImGui leaves the mouse alone there.
    if (io->WantCaptureMouse || app->maximized_area >= 0 || app->view.modal != MODAL_NONE || app->view.nav != NAV_NONE ||
        app->lmb_pending)
        return;
    int b = screen_border_at(s, mx, my, 1.0f);
    if (b < 0) return;
    s_border_hot = b;
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) app->border_drag = b;
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
        s_border_menu = b;
        s_open_border_menu = true;
    }
}

void ui_layout(App* app, float* vx, float* vy, float* vw, float* vh) {
    ImGuiViewport* vp = igGetMainViewport();
    ImGuiIO* io = igGetIO_Nil();
    float top, bottom; // the menu bar and the status bar: the two fixed strips (ui_strips_draw.c)
    ui_strips_bars(app, &top, &bottom);
    float x = vp->Pos.x, w = vp->Size.x;
    float bar = ui_touchbar_extent(app); // the touch bar's strip: above the status bar, or along a side
    if (bar > 0.0f) {
        if (app->prefs.touchbar_side == 0) bottom += bar;
        else if (app->prefs.touchbar_side == 1) { x += bar; w -= bar; }
        else w -= bar;
    }
    float y = vp->Pos.y + top, h = fmaxf(1.0f, vp->Size.y - top - bottom);
    ui_strips_reserve(app, &x, &y, &w, &h); // the profile's strips, between the two bars and the areas (none: unchanged)
    Screen* s = cur_screen(app);
    if (app->maximized_area >= 0 && screen_find_area(s, app->maximized_area) < 0) app->maximized_area = -1;
    // a side column narrower than a usable editor on a screen held upright goes under the rest (screen.h)
    screen_set_stack_width(300.0f * ui_s());
#ifdef TLENDER_MOBILE
    screen_set_min_side(true);
#endif
    screen_layout(s, x, y, w, h, gap_px(app), min_area_px(), app->maximized_area);
    border_input(app);
    if (app->border_drag >= 0) screen_layout(s, x, y, w, h, gap_px(app), min_area_px(), app->maximized_area);
    sync_view_slots(app);
    update_active_view(app);
    for (int i = 0; i < TL_MAX_VIEW3D; i++) {
        float r[4];
        if (!app->area3d[i].used || !slot_shown(app, i, r)) continue;
        View3D* v = app_area_view(app, i);
        view3d_set_rect(v, r[0], r[1], r[2], r[3], io->DisplayFramebufferScale.x, io->DisplayFramebufferScale.y);
        if (i != app->active_view) view3d_update(v);
    }
    float ar[4];
    if (app->active_view >= 0 && slot_shown(app, app->active_view, ar)) {
        *vx = ar[0];
        *vy = ar[1];
        *vw = ar[2];
        *vh = ar[3];
    } else { // no 3D viewport here: the view is parked outside the window, so clicks and keys never reach it
        *vx = *vy = -100000.0f;
        *vw = *vh = 1.0f;
    }
}

void ui_toggle_maximize_area(App* app) {
    if (app->maximized_area >= 0) {
        app->maximized_area = -1;
        return;
    }
    const Screen* s = cur_screen(app);
    ImGuiIO* io = igGetIO_Nil();
    int n = screen_area_at(s, io->MousePos.x, io->MousePos.y);
    if (n < 0 && app->active_view >= 0) n = screen_find_area(s, app->area3d[app->active_view].area_id);
    if (n >= 0 && screen_area_count(s) > 1) app->maximized_area = s->n[n].area_id;
}

// --- Editor button and area menu --------------------------------------------------------------------------------------

IconId ui_editor_icon(int editor) { return editor >= 0 && editor < ED_COUNT ? k_editor_icons[editor] : ICON_NONE; }

// The Shift+F-key that switches an area to the editor (its shortcut column in the menu), -1.
static int editor_key_action(int editor) {
    switch (editor) {
    case ED_VIEW3D: return KM_AREA_TYPE_VIEW3D;
    case ED_SHADER: return KM_AREA_TYPE_SHADER;
    case ED_GRAPH: return KM_AREA_TYPE_GRAPH;
    case ED_PROPERTIES: return KM_AREA_TYPE_PROPERTIES;
    case ED_OUTLINER: return KM_AREA_TYPE_OUTLINER;
    case ED_IMAGE: return KM_AREA_TYPE_IMAGE;
    case ED_DOPESHEET: return KM_AREA_TYPE_DOPESHEET;
    case ED_ASSETS: return KM_AREA_TYPE_ASSETS;
    case ED_SEQUENCER: return KM_AREA_TYPE_SEQUENCER;
    case ED_CLIP: return KM_AREA_TYPE_CLIP;
    default: return -1;
    }
}

// A popup placed at its button grows on its first frames (the table measures its columns): keeps it inside the
// window, else the last column of the editor menu opened from an area on the right ended off screen (issue 10).
static void keep_popup_on_screen(void) {
    ImGuiViewport* vp = igGetMainViewport();
    ImVec2_c pos = igGetWindowPos(), size = igGetWindowSize();
    float x = fminf(pos.x, vp->WorkPos.x + vp->WorkSize.x - size.x);
    float y = fminf(pos.y, vp->WorkPos.y + vp->WorkSize.y - size.y);
    x = fmaxf(x, vp->WorkPos.x);
    y = fmaxf(y, vp->WorkPos.y);
    if (x != pos.x || y != pos.y) igSetWindowPos_Vec2(V2(x, y), ImGuiCond_Always);
}

int ui_editor_type_menu(int current) {
    // Blender's editor type menu: a column per group with its title, every editor with its icon and Shift+F-key; the
    // groups go row by row in EDG_MENU_COLUMNS columns.
    // The groups come from Preferences > Customize > Editor menu (editor_menu.h: the default, by function, the user's)
    int picked = -1;
    static EditorMenu m;
    App* app = ui_app();
    editor_menu_build(app ? app->prefs.editor_menu_style : EMS_DEFAULT, app ? app->prefs.editor_menu_custom : NULL, &m);
    if (!igBeginTable("##editor_types", EDG_MENU_COLUMNS, ImGuiTableFlags_SizingFixedFit, V2(0, 0), 0.0f)) return -1;
    for (int g = 0; g < m.ngroups; g++) {
        if (g % EDG_MENU_COLUMNS == 0) {
            igTableNextRow(0, 0.0f);
            if (g) igDummy(V2(0, igGetStyle()->ItemSpacing.y * 2.0f));
        }
        igTableNextColumn();
        igPushID_Int(g);
        igTextDisabled("%s", m.name_msgid[g] ? TR(m.name[g]) : m.name[g]);
        for (int k = 0; k < m.count[g]; k++) {
            int e = m.editors[g][k];
            igPushID_Int(k);
            if (ui_menu_item(k_editor_icons[e], TR(editor_type_name(e)), editor_key_action(e), current == e, true)) picked = e;
            igPopID();
        }
        igPopID();
    }
    igEndTable();
    return picked;
}

int ui_current_editor(App* app) {
    if (s_float >= 0) return app->floats[s_float].editor;
    const Screen* s = cur_screen(app);
    int n = s_area >= 0 ? screen_find_area(s, s_area) : -1;
    return n >= 0 ? s->n[n].editor : ED_VIEW3D; // the main menus belong to the 3D viewport, as Blender's header menus
}

static void area_menu_items(App* app, const ScreenNode* n) {
    const Screen* s = cur_screen(app);
    int e = ui_editor_type_menu(n->editor);
    if (e >= 0 && e != n->editor) {
        s_pending.op = AOP_EDITOR;
        s_pending.area = n->area_id;
        s_pending.arg = e;
    }
    igSeparatorText(TR("Área"));
    bool max = app->maximized_area == n->area_id;
    if (ui_menu_item(ICON_NONE, TR("Divisão vertical"), -1, false, !max)) {
        s_pending.op = AOP_SPLIT;
        s_pending.area = n->area_id;
        s_pending.arg = SPLIT_COLS;
    }
    ui_tooltip(TR("Divide a área em duas, lado a lado"), -1);
    if (ui_menu_item(ICON_NONE, TR("Divisão horizontal"), -1, false, !max)) {
        s_pending.op = AOP_SPLIT;
        s_pending.area = n->area_id;
        s_pending.arg = SPLIT_ROWS;
    }
    ui_tooltip(TR("Divide a área em duas, uma sobre a outra"), -1);
    if (ui_menu_item(ICON_FULLSCREEN, TR("Maximizar área"), KM_AREA_MAXIMIZE, max, screen_area_count(s) > 1)) {
        s_pending.op = AOP_MAXIMIZE;
        s_pending.area = n->area_id;
    }
    if (ui_menu_item(ICON_CLOSE, TR("Fechar área"), -1, false, screen_area_count(s) > 1 && !max)) {
        s_pending.op = AOP_CLOSE;
        s_pending.area = n->area_id;
    }
    if (ui_menu_item(ICON_WINDOW, TR("Duplicar área em nova janela"), -1, false, true)) {
        int slot = n->editor == ED_VIEW3D ? slot_of_area(app, n->area_id) : -1;
        float r[4] = { n->x + 40.0f * app->ui_scale, n->y + 40.0f * app->ui_scale, fmaxf(n->w * 0.6f, 320.0f * app->ui_scale),
                       fmaxf(n->h * 0.6f, 240.0f * app->ui_scale) };
        app_float_open(app, n->editor, slot >= 0 ? app_area_view(app, slot) : NULL, r);
    }
    igSeparator();
    if (ui_menu_item(ICON_UNDO, TR("Restaurar layout padrão"), -1, false, true)) {
        s_pending.op = AOP_NONE;
        ui_reset_layout(app);
    }
}

// The editor button of a floating window: its editor type, a copy in another window, or closing it.
static void float_editor_button(App* app, FloatWindow* f) {
    float h = igGetFrameHeight();
    igPushID_Str("editor_type");
    bool open = igIsPopupOpen_Str("##float_menu", 0);
    bool clicked = ui_icon_button_ex("##editor", k_editor_icons[f->editor], open, NULL, h * 1.55f, h, icon_size(),
                                     g_theme.widget_dark, g_theme.sel);
    ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
    float isz = icon_size() * 0.75f;
    icon_draw(igGetWindowDrawList(), ICON_DROPDOWN, b.x - isz - 1.0f, (a.y + b.y - isz) * 0.5f, isz,
              theme_with_alpha(g_theme.icon, 0.7f));
    ui_tooltip(TR("Tipo de editor e opções da janela"), -1);
    if (clicked || igIsItemClicked(ImGuiMouseButton_Right)) igOpenPopup_Str("##float_menu", ImGuiPopupFlags_None);
    igSetNextWindowPos(V2(a.x, b.y + 2.0f), ImGuiCond_Appearing, V2(0, 0));
    if (igBeginPopup("##float_menu", 0)) {
        keep_popup_on_screen();
        int e = ui_editor_type_menu(f->editor);
        if (e >= 0) f->editor = e;
        igSeparatorText(TR("Janela"));
        if (ui_menu_item(ICON_WINDOW, TR("Duplicar em nova janela"), -1, false, true)) {
            int slot = f->editor == ED_VIEW3D ? slot_of_area(app, f->area_id) : -1;
            float r[4] = { f->x + 30.0f * app->ui_scale, f->y + 30.0f * app->ui_scale, f->w, f->h };
            app_float_open(app, f->editor, slot >= 0 ? app_area_view(app, slot) : NULL, r);
        }
        if (ui_menu_item(ICON_CLOSE, TR("Fechar janela"), -1, false, true)) f->used = false;
        igEndPopup();
    }
    igPopID();
}

// A header wider than its area (a small monitor; relatório #105: "functions hidden, scroll the header like Blender"):
// the wheel or the middle button over the header row scrolls it sideways. Per area: the scroll, and how far its content
// went last frame (ui_area_end measures it), which bounds the scroll.
static struct {
    int id;
    float scroll, width;
} s_hscroll[64];
static int s_hdr_slot = -1; // the area whose header began this frame (ui_area_end measures it)
static float s_hdr_x0;

static int hscroll_slot(int id) {
    int free_slot = -1;
    for (int i = 0; i < 64; i++) {
        if (s_hscroll[i].id == id + 1) return i;
        if (free_slot < 0 && s_hscroll[i].id == 0) free_slot = i;
    }
    if (free_slot < 0) free_slot = id & 63;
    s_hscroll[free_slot].id = id + 1;
    s_hscroll[free_slot].scroll = s_hscroll[free_slot].width = 0.0f;
    return free_slot;
}

static void header_scroll_begin(App* app) {
    int k = hscroll_slot(s_area);
    ImGuiIO* io = igGetIO_Nil();
    ImVec2_c p = igGetCursorScreenPos();
    float wx = igGetWindowPos().x, ww = igGetWindowWidth(), h = igGetFrameHeight();
    bool over = io->MousePos.x >= wx && io->MousePos.x < wx + ww && io->MousePos.y >= p.y && io->MousePos.y < p.y + h &&
                igIsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !igIsAnyItemActive();
    float room = fmaxf(s_hscroll[k].width - (ww - 2.0f * igGetStyle()->WindowPadding.x), 0.0f);
    if (over && room > 0.0f) {
        float wheel = io->MouseWheelH != 0.0f ? io->MouseWheelH : io->MouseWheel;
        if (wheel != 0.0f) {
            s_hscroll[k].scroll -= wheel * 60.0f * app->ui_scale;
            io->MouseWheel = io->MouseWheelH = 0.0f; // the header took it (not the editor below)
        }
        if (igIsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) s_hscroll[k].scroll -= io->MouseDelta.x;
    }
    s_hscroll[k].scroll = fminf(fmaxf(s_hscroll[k].scroll, 0.0f), room);
    s_hdr_slot = k;
    s_hdr_x0 = p.x;
    igSetCursorScreenPos(V2(p.x - s_hscroll[k].scroll, p.y));
}

void ui_editor_button(App* app) {
    FloatWindow* f = s_float >= 0 ? &app->floats[s_float] : NULL;
    if (f) {
        float_editor_button(app, f);
        return;
    }
    const Screen* s = cur_screen(app);
    int ni = screen_find_area(s, s_area);
    if (ni < 0) return;
    const ScreenNode* n = &s->n[ni];
    header_scroll_begin(app);
    float h = igGetFrameHeight();
    igPushID_Str("editor_type");
    bool open = igIsPopupOpen_Str("##area_menu", 0);
    bool clicked = ui_icon_button_ex("##editor", k_editor_icons[n->editor], open, NULL, h * 1.55f, h, icon_size(),
                                     g_theme.widget_dark, g_theme.sel);
    // The chevron of Blender's editor type selector.
    ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
    float isz = icon_size() * 0.75f;
    icon_draw(igGetWindowDrawList(), ICON_DROPDOWN, b.x - isz - 1.0f, (a.y + b.y - isz) * 0.5f, isz,
              theme_with_alpha(g_theme.icon, 0.7f));
    ui_tooltip(TR("Tipo de editor e opções da área (dividir, maximizar, fechar)"), -1);
    if (clicked || igIsItemClicked(ImGuiMouseButton_Right)) igOpenPopup_Str("##area_menu", ImGuiPopupFlags_None);
    igSetNextWindowPos(V2(a.x, b.y + 2.0f), ImGuiCond_Appearing, V2(0, 0));
    if (igBeginPopup("##area_menu", 0)) {
        keep_popup_on_screen();
        area_menu_items(app, n);
        igEndPopup();
    }
    igPopID();
}

// Header row of the editors without one of their own (Outliner, Properties): the editor button and the name.
void ui_area_header(App* app, const char* title) {
    ui_editor_button(app);
    igSameLine(0.0f, 8.0f * app->ui_scale);
    igAlignTextToFramePadding();
    igTextUnformatted(title, NULL);
}

static void apply_pending(App* app) {
    Screen* s = cur_screen(app);
    int op = s_pending.op;
    s_pending.op = AOP_NONE;
    if (op == AOP_NONE) return;
    int n = op == AOP_JOIN || op == AOP_SWAP ? s_pending.area : screen_find_area(s, s_pending.area);
    if (n < 0 || n >= SCREEN_MAX_NODES || !s->n[n].used) return;
    switch (op) {
    case AOP_EDITOR:
        s->n[n].editor = s_pending.arg; // a new 3D viewport gets its view next frame
        break;
    case AOP_SPLIT: {
        int src_slot = s->n[n].editor == ED_VIEW3D ? slot_of_area(app, s->n[n].area_id) : -1;
        int b = screen_split(s, n, s_pending.arg);
        if (b < 0) {
            app_set_status(app, TR("Áreas demais nesta área de trabalho"));
            return;
        }
        if (src_slot >= 0) { // the new view starts where the split one looks, with its shading
            View3D from = *app_area_view(app, src_slot);
            new_view_slot(app, s->n[b].area_id, &from, from.shading);
        }
        break;
    }
    case AOP_CLOSE:
        if (app->maximized_area == s->n[n].area_id) app->maximized_area = -1;
        screen_close(s, n);
        break;
    case AOP_MAXIMIZE:
        app->maximized_area = app->maximized_area == s->n[n].area_id ? -1 : s->n[n].area_id;
        return; // not saved: Ctrl+Space is temporary
    case AOP_JOIN:
        if (app->maximized_area >= 0) app->maximized_area = -1;
        screen_join(s, n, s_pending.arg);
        break;
    case AOP_SWAP: screen_swap_children(s, n); break;
    default: return;
    }
    layout_changed(app);
}

void ui_area_set_editor_under_mouse(App* app, int editor) {
    ImGuiIO* io = igGetIO_Nil();
    float mx = io->MousePos.x, my = io->MousePos.y;
    // A floating window under the mouse first (the last drawn is on top).
    for (int i = TL_MAX_FLOATS - 1; i >= 0; i--) {
        FloatWindow* f = &app->floats[i];
        if (f->used && mx >= f->x && my >= f->y && mx < f->x + f->w && my < f->y + f->h) {
            f->editor = editor_type_cycle(editor, f->editor);
            return;
        }
    }
    const Screen* s = cur_screen(app);
    int n = screen_area_at(s, mx, my);
    if (n < 0) return;
    int e = editor_type_cycle(editor, s->n[n].editor);
    if (e == s->n[n].editor) return;
    s_pending.op = AOP_EDITOR; // after this frame's areas are drawn, like the menu
    s_pending.area = s->n[n].area_id;
    s_pending.arg = e;
}

// --- Corner action zones ----------------------------------------------------------------------------------------------
// Blender's area corners: over one, the cursor becomes a crosshair; dragging into the area splits it (the line follows
// the mouse, its direction from the first motion), dragging into a neighbor joins them (the neighbor darkens under an
// arrow; it goes away), Ctrl+drag swaps the two areas' contents and Shift+drag copies the area into a new floating
// window. Right click or Esc cancels. A small window over the corner takes the click from the area's own widgets.

static struct {
    int hot_area, hot_corner; // area id and corner under the mouse (not dragging), -1
    bool dragging;
    int area_id, corner;
    float x0, y0;             // where the drag started
    int mode;                 // 0 split / join, 1 duplicate (Shift), 2 swap (Ctrl)
    int kind;                 // the split's direction once chosen (SPLIT_COLS / SPLIT_ROWS), 0
} s_cz = { -1, -1 };

static bool s_cz_blocked; // the area under the mouse can't be joined: the not-allowed cursor, not the crosshair

static float corner_size(const App* app) { return ui_corner_zone_radius(app->ui_scale); }

static void corner_cancel(void) {
    s_cz.dragging = false;
    igClearActiveID(); // the left button may still be down: the corner's button lets go now
}

static bool mouse_over_float(const App* app, float mx, float my) {
    for (int i = 0; i < TL_MAX_FLOATS; i++) {
        const FloatWindow* f = &app->floats[i];
        if (f->used && mx >= f->x && my >= f->y && mx < f->x + f->w && my < f->y + f->h) return true;
    }
    return false;
}

static int split_view_copy(App* app, Screen* s, int src, int b) {
    int src_slot = s->n[src].editor == ED_VIEW3D ? slot_of_area(app, s->n[src].area_id) : -1;
    if (src_slot >= 0) { // the new view starts where the split one looks, with its shading
        View3D from = *app_area_view(app, src_slot);
        new_view_slot(app, s->n[b].area_id, &from, from.shading);
    }
    return b;
}

// The split line the drag would make now (clamped so both sides keep their minimum size); false when the area is too
// small that way.
static bool corner_split_line(App* app, const ScreenNode* n, int kind, float mx, float my, float* pos) {
    float gap = gap_px(app), m = min_area_px();
    bool cols = kind == SPLIT_COLS;
    float lo = (cols ? n->x : n->y) + m + gap * 0.5f, hi = (cols ? n->x + n->w : n->y + n->h) - m - gap * 0.5f;
    if (hi < lo) return false;
    *pos = fminf(fmaxf(cols ? mx : my, lo), hi);
    return true;
}

static void corner_drag_update(App* app, ImDrawList* dl) {
    Screen* s = cur_screen(app);
    ImGuiIO* io = igGetIO_Nil();
    float mx = io->MousePos.x, my = io->MousePos.y, sc = app->ui_scale;
    int src = screen_find_area(s, s_cz.area_id);
    if (src < 0) {
        s_cz.dragging = false;
        return;
    }
    float dx = mx - s_cz.x0, dy = my - s_cz.y0, thr = 8.0f * sc;
    bool moved = dx * dx + dy * dy > thr * thr;
    if (s_cz.mode == 1) { // Shift: a copy of the area in a floating window, made once the drag starts
        if (moved) {
            const ScreenNode* n = &s->n[src];
            int slot = n->editor == ED_VIEW3D ? slot_of_area(app, n->area_id) : -1;
            float r[4] = { mx - 20.0f * sc, my - 10.0f * sc, fmaxf(n->w * 0.6f, 320.0f * sc), fmaxf(n->h * 0.6f, 240.0f * sc) };
            app_float_open(app, n->editor, slot >= 0 ? app_area_view(app, slot) : NULL, r);
            s_cz.dragging = false;
            igClearActiveID();
        }
        return;
    }
    if (!moved) s_cz.kind = 0; // back at the corner: the direction is chosen again
    else if (!s_cz.kind) s_cz.kind = fabsf(dx) >= fabsf(dy) ? SPLIT_COLS : SPLIT_ROWS;
    int target = mouse_over_float(app, mx, my) ? -1 : screen_area_at(s, mx, my);
    bool released = !io->MouseDown[ImGuiMouseButton_Left]; // raw: the click frame locks the button to the corner
    bool cancel = igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false);
    const ScreenNode* n = &s->n[src];
    float gap = gap_px(app);
    ImU32 dark = COL32(0, 0, 0, 110), line = g_theme.light ? COL32(20, 20, 20, 230) : COL32(255, 255, 255, 220);
    if (s_cz.mode == 2) { // Ctrl: swap with the area under the mouse
        bool ok = moved && target >= 0 && target != src;
        if (ok) {
            const ScreenNode* t = &s->n[target];
            ImDrawList_AddRectFilled(dl, V2(t->x, t->y), V2(t->x + t->w, t->y + t->h), theme_with_alpha(g_theme.sel, 0.25f), 0, 0);
            ImDrawList_AddRect(dl, V2(t->x, t->y), V2(t->x + t->w, t->y + t->h), g_theme.sel, 0.0f, 2.0f * sc, 0);
            ImDrawList_AddRect(dl, V2(n->x, n->y), V2(n->x + n->w, n->y + n->h), g_theme.sel, 0.0f, 2.0f * sc, 0);
            ImDrawList_AddLine(dl, V2(n->x + n->w * 0.5f, n->y + n->h * 0.5f), V2(t->x + t->w * 0.5f, t->y + t->h * 0.5f), line,
                               2.0f * sc);
        }
        if (cancel) corner_cancel();
        else if (released) {
            s_cz.dragging = false;
            if (ok && screen_swap_areas(s, src, target)) layout_changed(app);
        }
        return;
    }
    if (target == src || target < 0) { // split: the line across the area at the mouse
        float pos = 0.0f;
        bool ok = moved && target == src && s_cz.kind && app->maximized_area < 0 && corner_split_line(app, n, s_cz.kind, mx, my, &pos);
        if (ok) {
            float t = 2.0f * sc;
            if (s_cz.kind == SPLIT_COLS)
                ImDrawList_AddRectFilled(dl, V2(pos - t * 0.5f, n->y), V2(pos + t * 0.5f, n->y + n->h), line, 0, 0);
            else ImDrawList_AddRectFilled(dl, V2(n->x, pos - t * 0.5f), V2(n->x + n->w, pos + t * 0.5f), line, 0, 0);
        }
        if (cancel) corner_cancel();
        else if (released) {
            s_cz.dragging = false;
            if (ok) {
                int b = screen_split_at(s, src, s_cz.kind, pos, pos, gap, min_area_px(), s_cz.corner);
                if (b < 0) app_set_status(app, TR("Áreas demais nesta área de trabalho"));
                else {
                    split_view_copy(app, s, src, b);
                    layout_changed(app);
                }
            }
        }
        return;
    }
    // Join: the neighbor under the mouse goes away and this area grows over it (it darkens, with an arrow toward it).
    const ScreenNode* t = &s->n[target];
    int dir = app->maximized_area < 0 ? screen_join_dir(s, src, target, gap) : -1;
    if (dir >= 0) {
        ImDrawList_AddRectFilled(dl, V2(t->x, t->y), V2(t->x + t->w, t->y + t->h), dark, 0, 0);
        float cx = t->x + t->w * 0.5f, cy = t->y + t->h * 0.5f, len = fminf(fminf(t->w, t->h) * 0.45f, 180.0f * sc);
        float ux = dir == 0 ? -1.0f : (dir == 1 ? 1.0f : 0.0f), uy = dir == 2 ? -1.0f : (dir == 3 ? 1.0f : 0.0f);
        float px = -uy, py = ux, w = len * 0.28f, head = len * 0.45f;
        ImVec2_c tip = V2(cx + ux * len * 0.5f, cy + uy * len * 0.5f), back = V2(cx - ux * len * 0.5f, cy - uy * len * 0.5f);
        ImVec2_c neck = V2(tip.x - ux * head, tip.y - uy * head);
        ImU32 arrow = COL32(0, 0, 0, 150);
        ImDrawList_AddRectFilled(dl, V2(fminf(back.x, neck.x) - fabsf(px) * w * 0.5f, fminf(back.y, neck.y) - fabsf(py) * w * 0.5f),
                                 V2(fmaxf(back.x, neck.x) + fabsf(px) * w * 0.5f, fmaxf(back.y, neck.y) + fabsf(py) * w * 0.5f),
                                 arrow, 0, 0);
        ImDrawList_AddTriangleFilled(dl, tip, V2(neck.x + px * w, neck.y + py * w), V2(neck.x - px * w, neck.y - py * w), arrow);
    } else {
        ImDrawList_AddRectFilled(dl, V2(t->x, t->y), V2(t->x + t->w, t->y + t->h), COL32(120, 20, 20, 70), 0, 0);
        igSetMouseCursor(ImGuiMouseCursor_NotAllowed);
        s_cz_blocked = true;
    }
    if (cancel) corner_cancel();
    else if (released) {
        s_cz.dragging = false;
        if (dir >= 0 && screen_join_areas(s, src, target, gap)) layout_changed(app);
        else if (dir < 0) app_set_status(app, TR("Só dá para juntar áreas vizinhas, com a borda inteira encostada"));
    }
}

// The corner zone under the mouse, when nothing else holds the mouse (s_cz.hot_area / hot_corner, -1 if none).
static void corner_find_hot(App* app) {
    Screen* s = cur_screen(app);
    ImGuiIO* io = igGetIO_Nil();
    float mx = io->MousePos.x, my = io->MousePos.y;
    s_cz.hot_area = -1;
    bool free = app->view.modal == MODAL_NONE && app->view.nav == NAV_NONE && !app->lmb_pending && app->border_drag < 0 &&
                !igIsAnyItemActive() && !ui_menu_open() && !mouse_over_float(app, mx, my) && !app->walking &&
                !ui_number_drag_active() && s_border_hot < 0;
    int c = 0, n = free ? screen_corner_at(s, mx, my, corner_size(app), &c) : -1;
    if (n >= 0) {
        s_cz.hot_area = s->n[n].area_id;
        s_cz.hot_corner = c;
    }
}

static void corner_start(App* app, int area, int corner) {
    ImGuiIO* io = igGetIO_Nil();
    s_cz.dragging = true;
    s_cz.area_id = area;
    s_cz.corner = corner;
    s_cz.x0 = io->MousePos.x;
    s_cz.y0 = io->MousePos.y;
    s_cz.kind = 0;
    s_cz.mode = io->KeyShift ? 1 : (io->KeyCtrl ? 2 : 0);
    app->corner_drag = true;
}

// Called at the start of ui_draw_areas, before the editors: a click in a corner zone the corner window doesn't cover
// yet (the mouse reached the corner and clicked in the same frame, so ImGui still found the area's window under it)
// starts the drag here, and the click is taken from everyone else for this frame: the editor under it doesn't start
// a box or a node drag, and ImGui doesn't activate the window's move id.
static void corner_zones_pre(App* app) {
    if (s_cz.dragging || !igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) return;
    ImGuiWindow* cw = igFindWindowByName("##area_corner");
    ImGuiContext* g = igGetCurrentContext();
    if (cw && g->HoveredWindow == cw) return; // its button takes the click
    corner_find_hot(app);
    if (s_cz.hot_area < 0) return;
    corner_start(app, s_cz.hot_area, s_cz.hot_corner);
    igSetKeyOwner(ImGuiKey_MouseLeft, igGetID_Str("##area_corner_owner"), ImGuiInputFlags_LockThisFrame);
}

// Called at the end of ui_draw_areas: the hot corner, the window taking its click, the drag and its preview.
static void corner_zones(App* app) {
    Screen* s = cur_screen(app);
    if (!s_cz.dragging) corner_find_hot(app);
    app->corner_drag = s_cz.dragging;
    int area = s_cz.dragging ? s_cz.area_id : s_cz.hot_area;
    int ni = area >= 0 ? screen_find_area(s, area) : -1;
    if (ni < 0) {
        s_cz.dragging = false;
        return;
    }
    const ScreenNode* n = &s->n[ni];
    int corner = s_cz.dragging ? s_cz.corner : s_cz.hot_corner;
    float z = corner_size(app);
    float cx = (corner & 1) ? n->x + n->w - z : n->x, cy = (corner & 2) ? n->y + n->h - z : n->y;
    igSetNextWindowPos(V2(cx, cy), ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(V2(z, z), ImGuiCond_Always);
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(0, 0));
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowMinSize, V2(1.0f, 1.0f));
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    if (igBegin("##area_corner", NULL, flags)) {
        igBringWindowToDisplayFront(igGetCurrentWindow());
        igSetCursorScreenPos(V2(cx, cy));
        igInvisibleButton("##corner", V2(z, z), ImGuiButtonFlags_MouseButtonLeft);
        if (igIsItemActivated() && !s_cz.dragging) corner_start(app, area, corner);
    }
    igEnd();
    igPopStyleVar(2);
    s_cz_blocked = false;
    if (s_cz.dragging) corner_drag_update(app, igGetForegroundDrawList_ViewportPtr(igGetMainViewport()));
    app->corner_drag = s_cz.dragging;
    if ((s_cz.dragging && !s_cz_blocked) || (!s_cz.dragging && s_cz.hot_area >= 0)) ui_request_os_cursor(UI_OSCURSOR_CROSSHAIR);
}

// Right click on a gap: join the areas beside it (keeping one side) or swap them.
static void border_menu(App* app) {
    Screen* s = cur_screen(app);
    if (s_open_border_menu) {
        igOpenPopup_Str("##border_menu", ImGuiPopupFlags_None);
        s_open_border_menu = false;
    }
    if (!igBeginPopup("##border_menu", 0)) return;
    int b = s_border_menu;
    if (b >= 0 && b < SCREEN_MAX_NODES && s->n[b].used && s->n[b].split != SPLIT_NONE) {
        bool cols = screen_split_cols(&s->n[b]);
        igSeparatorText(TR("Juntar áreas"));
        if (ui_menu_item(ICON_NONE, cols ? TR("Manter a da esquerda") : TR("Manter a de cima"), -1, false, true)) {
            s_pending.op = AOP_JOIN;
            s_pending.area = b;
            s_pending.arg = 0;
        }
        if (ui_menu_item(ICON_NONE, cols ? TR("Manter a da direita") : TR("Manter a de baixo"), -1, false, true)) {
            s_pending.op = AOP_JOIN;
            s_pending.area = b;
            s_pending.arg = 1;
        }
        igSeparator();
        if (ui_menu_item(ICON_NONE, TR("Trocar as áreas de lado"), -1, false, true)) {
            s_pending.op = AOP_SWAP;
            s_pending.area = b;
        }
    }
    igEndPopup();
}

// --- Editor windows: in an area, or inside a floating window -----------------------------------------------------------

bool ui_in_float(void) { return s_float >= 0; }

bool ui_area_begin(const char* title, const char* id, float x, float y, float w, float h, ImGuiWindowFlags flags) {
    if (s_float < 0) {
        igSetNextWindowPos(V2(x, y), ImGuiCond_Always, V2(0, 0));
        igSetNextWindowSize(V2(w, h), ImGuiCond_Always);
        return igBegin(ui_area_window(title, id), NULL, flags);
    }
    // A child filling the floating window, with the padding and background of an area window.
    igSetCursorScreenPos(V2(x, y));
    igPushStyleColor_U32(ImGuiCol_ChildBg, igGetColorU32_Col(ImGuiCol_WindowBg, 1.0f));
    bool open = igBeginChild_Str(ui_area_window(title, id), V2(w, h), ImGuiChildFlags_AlwaysUseWindowPadding,
                                 flags & (ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse));
    igPopStyleColor(1);
    return open;
}

void ui_area_end(void) {
    if (s_hdr_slot >= 0 && s_float < 0) { // how wide the header went (unscrolled): the room the scroll has next frame
        ImGuiWindow* w = igGetCurrentWindow();
        s_hscroll[s_hdr_slot].width = w->DC.CursorMaxPos.x + s_hscroll[s_hdr_slot].scroll - s_hdr_x0;
    }
    s_hdr_slot = -1;
    if (s_float < 0) igEnd();
    else igEndChild();
}

bool ui_overlay_begin(const char* id, float x, float y, ImGuiWindowFlags flags) {
    if (s_float < 0) {
        igSetNextWindowPos(V2(x, y), ImGuiCond_Always, V2(0, 0));
        return igBegin(ui_area_window("", id), NULL, flags);
    }
    igSetCursorScreenPos(V2(x, y));
    igPushStyleColor_U32(ImGuiCol_ChildBg, igGetColorU32_Col(ImGuiCol_WindowBg, 1.0f));
    igPushStyleVar_Float(ImGuiStyleVar_ChildRounding, igGetStyle()->WindowRounding); // like the docked panels
    bool open = igBeginChild_Str(ui_area_window("", id), V2(0, 0),
                                 ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeX |
                                     ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysAutoResize,
                                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    igPopStyleVar(1);
    igPopStyleColor(1);
    return open;
}

// Not ui_area_end: an overlay (a sidebar, a handle) opened inside an area must leave that area's header measure alone.
void ui_overlay_end(void) {
    if (s_float < 0) igEnd();
    else igEndChild();
}

ImDrawList* ui_area_draw_list(void) { return s_float < 0 ? igGetBackgroundDrawList_Nil() : igGetWindowDrawList(); }

// --- Floating windows -------------------------------------------------------------------------------------------------

int app_float_open(App* app, int editor, const View3D* from, const float* rect) {
    FloatWindow* f = NULL;
    for (int i = 0; i < TL_MAX_FLOATS && !f; i++)
        if (!app->floats[i].used) f = &app->floats[i];
    if (!f || editor < 0 || editor >= ED_COUNT) {
        app_set_status(app, TR("Janelas flutuantes demais"));
        return -1;
    }
    ImGuiViewport* vp = igGetMainViewport();
    memset(f, 0, sizeof *f);
    f->used = true;
    f->editor = editor;
    if (app->float_next_id < TL_FLOAT_ID_BASE) app->float_next_id = TL_FLOAT_ID_BASE;
    f->area_id = app->float_next_id++;
    if (rect) {
        f->x = rect[0];
        f->y = rect[1];
        f->w = rect[2];
        f->h = rect[3];
    } else {
        f->w = vp->Size.x * 0.4f;
        f->h = vp->Size.y * 0.45f;
        f->x = vp->Pos.x + (vp->Size.x - f->w) * 0.5f;
        f->y = vp->Pos.y + (vp->Size.y - f->h) * 0.5f;
    }
    if (editor == ED_VIEW3D) {
        int slot = new_view_slot(app, f->area_id, from, from ? from->shading : -1);
        if (slot < 0) {
            f->used = false;
            app_set_status(app, TR("Vistas 3D demais"));
            return -1;
        }
    }
    return f->area_id;
}

// Draws a floating 3D viewport: its scene in the window's place in the draw order (an ImGui callback records the
// viewport renderer into the command buffer), then the overlays like any viewport.
typedef struct FloatViewDraw {
    App* app;
    int slot;
} FloatViewDraw;

static void float_view_callback(const ImDrawList* parent, const ImDrawCmd* cmd) {
    (void)parent;
    const FloatViewDraw* d = cmd->UserCallbackData;
    App* app = d->app;
    if (d->slot < 0 || d->slot >= TL_MAX_VIEW3D || !app->area3d[d->slot].used) return;
    ImGui_ImplVulkan_RenderState* rs = igGetPlatformIO_Nil()->Renderer_RenderState;
    const View3D* v = app_area_view(app, d->slot);
    // The window's content clears to the viewport background (color and depth), clipped to the screen.
    float x0 = fmaxf(v->x, cmd->ClipRect.x) * v->fb_scale_x, y0 = fmaxf(v->y, cmd->ClipRect.y) * v->fb_scale_y;
    float x1 = fminf(v->x + v->w, cmd->ClipRect.z) * v->fb_scale_x, y1 = fminf(v->y + v->h, cmd->ClipRect.w) * v->fb_scale_y;
    x0 = fmaxf(x0, 0.0f);
    y0 = fmaxf(y0, 0.0f);
    x1 = fminf(x1, (float)app->vk.extent.width);
    y1 = fminf(y1, (float)app->vk.extent.height);
    if (x1 - x0 < 1.0f || y1 - y0 < 1.0f) return;
    VkClearAttachment att[2] = { 0 };
    att[0].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    att[0].colorAttachment = 0;
    for (int i = 0; i < 3; i++) att[0].clearValue.color.float32[i] = app->vk.clear_color[i];
    att[0].clearValue.color.float32[3] = 1.0f;
    att[1].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    att[1].clearValue.depthStencil.depth = 1.0f;
    VkClearRect cr = { { { (int32_t)x0, (int32_t)y0 }, { (uint32_t)(x1 - x0), (uint32_t)(y1 - y0) } }, 0, 1 };
    vkCmdClearAttachments(rs->CommandBuffer, 2, att, 1, &cr);
    EditOverlay edit = app_edit_overlay(app);
    ViewImage img = app_view_image(app, d->slot);
    renderer_draw(&app->renderer, &app->vk, rs->CommandBuffer, &app->scene, v, &edit, d->slot, &img);
}

static void draw_float_view3d(App* app, FloatWindow* f) {
    int slot = slot_of_area(app, f->area_id);
    if (slot < 0) {
        igTextDisabled("%s", TR("Vistas 3D demais: troque o editor desta janela."));
        ui_editor_button(app);
        return;
    }
    ImDrawList* dl = igGetWindowDrawList();
    FloatViewDraw d = { app, slot };
    ImDrawList_AddCallback(dl, float_view_callback, &d, sizeof d);
    ImDrawList_AddCallback(dl, igGetPlatformIO_Nil()->DrawCallback_ResetRenderState, NULL, 0);
    // The content is one big button: ImGui doesn't move the window from it, and the view gets the mouse there.
    igSetCursorScreenPos(V2(f->cx, f->cy));
    igInvisibleButton("##view3d", V2(f->cw, f->ch),
                      ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    if (igIsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) || igIsItemActive()) app->float_hover_area = f->area_id;
    if (slot == app->active_view) {
        ui_draw_viewport(app, &app->area3d[slot].vpr, true);
        return;
    }
    View3D saved = app->view;
    app->view = app->area3d[slot].view;
    ui_draw_viewport(app, &app->area3d[slot].vpr, false);
    app->area3d[slot].view = app->view;
    app->view = saved;
}

static void draw_float(App* app, int index) {
    FloatWindow* f = &app->floats[index];
    float sc = app->ui_scale;
    if (!f->placed) {
        igSetNextWindowPos(V2(f->x, f->y), ImGuiCond_Always, V2(0, 0));
        igSetNextWindowSize(V2(f->w, f->h), ImGuiCond_Always);
        igSetNextWindowFocus();
    }
    if (f->raise) igSetNextWindowFocus();
    f->raise = false;
    igSetNextWindowSizeConstraints(V2(220.0f * sc, 160.0f * sc), V2(1e9f, 1e9f), NULL, NULL);
    char title[128];
    snprintf(title, sizeof title, "%s###float%d", TR(editor_type_name(f->editor)), f->area_id);
    bool open = true;
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(0, 0));
    bool visible = igBegin(title, &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    igPopStyleVar(1);
    ImVec2_c pos = igGetWindowPos(), size = igGetWindowSize();
    if (visible && igIsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows)) app->hover_editor = f->editor;
    f->x = pos.x;
    f->y = pos.y;
    f->w = size.x;
    f->h = size.y;
    if (visible) {
        ImVec2_c c0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
        bool had_rect = f->placed;
        f->cx = c0.x;
        f->cy = c0.y;
        f->cw = fmaxf(avail.x, 1.0f);
        f->ch = fmaxf(avail.y, 1.0f);
        f->placed = true;
        s_float = index;
        s_area = f->area_id;
        switch (f->editor) {
        case ED_VIEW3D:
            if (had_rect) draw_float_view3d(app, f); // the view gets its rectangle from the frame before
            break;
        case ED_SHADER: ui_shader_area(app, f->cx, f->cy, f->cw, f->ch); break; // MI19: with the profile's Hypershade browser
        case ED_COMPOSITOR: node_editor_draw_compositor(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_SIMNODES: node_editor_draw_simnodes(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_CROWDNODES: node_editor_draw_crowd(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_GEONODES: node_editor_draw_geonodes(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_SPREADSHEET: ui_draw_spreadsheet(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_TEXGRAPH: node_editor_draw_texgraph(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_MOCAP: UI_DRAW_MOCAP(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_RETARGET: ui_draw_retarget_editor(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_TIMELINE: ui_draw_timeline(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_OUTLINER: ui_draw_outliner(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_PROPERTIES: ui_draw_properties(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_UV: uv_editor_draw(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_DOPESHEET: ui_draw_dopesheet(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_GRAPH: ui_draw_graph_editor(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_ANIMGRAPH: animgraph_editor_draw(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_ANIMLAYERS: ui_draw_anim_layers(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_PICKER: ui_draw_picker(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_MANUAL: ui_draw_manual(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_IMAGE: image_editor_draw(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_ASSETS: asset_browser_draw(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_TEX2D: ui_texpaint_2d_draw(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_TEXLAYERS: ui_texpaint_layers_draw(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_TEXPROPS: ui_texpaint_props_draw(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_TEXSHELF: ui_texpaint_shelf_draw(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_LIGHTS: ui_draw_lights_editor(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_SEQUENCER: ui_draw_sequencer(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_SEQ_PREVIEW: ui_draw_seq_preview(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_FACECTRL: ui_draw_face_controls(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_ANIM_TIMELINE: ui_draw_anim_timeline(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_POSELIB: ui_draw_pose_library(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_TEXT: ui_draw_text_editor(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_CONSOLE: ui_draw_console(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_NLA: ui_draw_nla(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_CLIP: clip_editor_draw(app, f->cx, f->cy, f->cw, f->ch); break;
        case ED_ROTO: ui_draw_roto(app, f->cx, f->cy, f->cw, f->ch); break;
        default: break;
        }
        s_float = -1;
        s_area = -1;
    }
    igEnd();
    if (!open) f->used = false; // its 3D view (if any) goes with the next sync
}

// --- Drawing ----------------------------------------------------------------------------------------------------------

static void draw_view3d_area(App* app, const ScreenNode* n) {
    int slot = slot_of_area(app, n->area_id);
    if (slot < 0) {
        ImDrawList* dl = igGetBackgroundDrawList_Nil();
        ImDrawList_AddRectFilled(dl, V2(n->x, n->y), V2(n->x + n->w, n->y + n->h), g_theme.region_bg, 0.0f, 0);
        const char* msg = TR("Vistas 3D demais: troque o editor desta área.");
        ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1.0f);
        ImDrawList_AddText_Vec2(dl, V2(n->x + (n->w - ts.x) * 0.5f, n->y + n->h * 0.5f), g_theme.text_dim, msg, NULL);
        // Still needs a header to change the editor.
        igSetNextWindowPos(V2(n->x + 6.0f, n->y + 6.0f), ImGuiCond_Always, V2(0, 0));
        if (igBegin(ui_area_window("", "noview"), NULL,
                    ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
            ui_editor_button(app);
        igEnd();
        return;
    }
    if (slot == app->active_view) {
        ui_draw_viewport(app, &app->area3d[slot].vpr, true);
        return;
    }
    // Overlays of another 3D viewport: its view is swapped in for the drawing (its header buttons may change it).
    View3D saved = app->view;
    app->view = app->area3d[slot].view;
    ui_draw_viewport(app, &app->area3d[slot].vpr, false);
    app->area3d[slot].view = app->view;
    app->view = saved;
}

void ui_draw_areas(App* app) {
    Screen* s = cur_screen(app);
    imagelib_sync(&app->scene); // the image list follows the nodes (importers, the file dialog, undo)
    corner_zones_pre(app); // a click in a corner zone goes to the corner before any editor sees it
    app->timeline_hovered = false;
    app->uv_editor_hovered = false;
    app->node_editor_hovered = false;
    node_preview_tick(); // the Shader Editors' finished previews (node_preview.h)
    image_cache_watch(tl_time_seconds()); // textures written again by another program are read again (bug #140)
    app->dopesheet_hovered = app->graph_hovered = app->animgraph_hovered = app->layers_hovered = app->picker_hovered = false;
    // Gaps in the screen color; the one under the mouse (or being dragged) lights up.
    ImDrawList* bg = igGetBackgroundDrawList_Nil();
    for (int i = 0; i < SCREEN_MAX_NODES; i++) {
        const ScreenNode* n = &s->n[i];
        if (!n->used || n->split == SPLIT_NONE || n->w <= 0.0f || n->h <= 0.0f) continue;
        const ScreenNode* a = &s->n[n->child[0]];
        ImVec2_c p0, p1;
        if (screen_split_cols(n)) {
            p0 = V2(a->x + a->w, n->y);
            p1 = V2(s->n[n->child[1]].x, n->y + n->h);
        } else {
            p0 = V2(n->x, a->y + a->h);
            p1 = V2(n->x + n->w, s->n[n->child[1]].y);
        }
        ImDrawList_AddRectFilled(bg, p0, p1, i == s_border_hot ? g_theme.corner : g_theme.screen_bg, 0.0f, 0);
    }
    for (int i = 0; i < SCREEN_MAX_NODES; i++) {
        const ScreenNode* n = &s->n[i];
        if (!n->used || n->split != SPLIT_NONE || n->w < 1.0f || n->h < 1.0f) continue;
        s_area = n->area_id;
        ImVec2_c mp = igGetIO_Nil()->MousePos;
        if (mp.x >= n->x && mp.x < n->x + n->w && mp.y >= n->y && mp.y < n->y + n->h) app->hover_editor = n->editor;
        double area_t0 = tl_time_seconds();
        switch (n->editor) {
        case ED_VIEW3D: draw_view3d_area(app, n); break;
        case ED_SHADER: ui_shader_area(app, n->x, n->y, n->w, n->h); break; // MI19: with the profile's Hypershade browser
        case ED_COMPOSITOR: node_editor_draw_compositor(app, n->x, n->y, n->w, n->h); break;
        case ED_SIMNODES: node_editor_draw_simnodes(app, n->x, n->y, n->w, n->h); break;
        case ED_CROWDNODES: node_editor_draw_crowd(app, n->x, n->y, n->w, n->h); break;
        case ED_GEONODES: node_editor_draw_geonodes(app, n->x, n->y, n->w, n->h); break;
        case ED_SPREADSHEET: ui_draw_spreadsheet(app, n->x, n->y, n->w, n->h); break;
        case ED_TEXGRAPH: node_editor_draw_texgraph(app, n->x, n->y, n->w, n->h); break;
        case ED_MOCAP: UI_DRAW_MOCAP(app, n->x, n->y, n->w, n->h); break;
        case ED_RETARGET: ui_draw_retarget_editor(app, n->x, n->y, n->w, n->h); break;
        case ED_TIMELINE: ui_draw_timeline(app, n->x, n->y, n->w, n->h); break;
        case ED_OUTLINER: ui_draw_outliner(app, n->x, n->y, n->w, n->h); break;
        case ED_PROPERTIES: ui_draw_properties(app, n->x, n->y, n->w, n->h); break;
        case ED_UV: uv_editor_draw(app, n->x, n->y, n->w, n->h); break;
        case ED_DOPESHEET: ui_draw_dopesheet(app, n->x, n->y, n->w, n->h); break;
        case ED_GRAPH: ui_draw_graph_editor(app, n->x, n->y, n->w, n->h); break;
        case ED_ANIMGRAPH: animgraph_editor_draw(app, n->x, n->y, n->w, n->h); break;
        case ED_ANIMLAYERS: ui_draw_anim_layers(app, n->x, n->y, n->w, n->h); break;
        case ED_PICKER: ui_draw_picker(app, n->x, n->y, n->w, n->h); break;
        case ED_MANUAL: ui_draw_manual(app, n->x, n->y, n->w, n->h); break;
        case ED_IMAGE: image_editor_draw(app, n->x, n->y, n->w, n->h); break;
        case ED_ASSETS: asset_browser_draw(app, n->x, n->y, n->w, n->h); break;
        case ED_TEX2D: ui_texpaint_2d_draw(app, n->x, n->y, n->w, n->h); break;
        case ED_TEXLAYERS: ui_texpaint_layers_draw(app, n->x, n->y, n->w, n->h); break;
        case ED_TEXPROPS: ui_texpaint_props_draw(app, n->x, n->y, n->w, n->h); break;
        case ED_TEXSHELF: ui_texpaint_shelf_draw(app, n->x, n->y, n->w, n->h); break;
        case ED_LIGHTS: ui_draw_lights_editor(app, n->x, n->y, n->w, n->h); break;
        case ED_SEQUENCER: ui_draw_sequencer(app, n->x, n->y, n->w, n->h); break;
        case ED_SEQ_PREVIEW: ui_draw_seq_preview(app, n->x, n->y, n->w, n->h); break;
        case ED_FACECTRL: ui_draw_face_controls(app, n->x, n->y, n->w, n->h); break;
        case ED_ANIM_TIMELINE: ui_draw_anim_timeline(app, n->x, n->y, n->w, n->h); break;
        case ED_POSELIB: ui_draw_pose_library(app, n->x, n->y, n->w, n->h); break;
        case ED_TEXT: ui_draw_text_editor(app, n->x, n->y, n->w, n->h); break;
        case ED_CONSOLE: ui_draw_console(app, n->x, n->y, n->w, n->h); break;
        case ED_NLA: ui_draw_nla(app, n->x, n->y, n->w, n->h); break;
        case ED_CLIP: clip_editor_draw(app, n->x, n->y, n->w, n->h); break;
        case ED_ROTO: ui_draw_roto(app, n->x, n->y, n->w, n->h); break;
        default: break;
        }
        if (n->editor >= 0 && n->editor < ED_COUNT) g_ui_area_ms[n->editor] += (tl_time_seconds() - area_t0) * 1000.0;
    }
    s_area = -1;
    // Floating windows over the areas (each one's 3D view sets float_hover_area for the next frame's input).
    app->float_hover_area = -1;
    for (int i = 0; i < TL_MAX_FLOATS; i++)
        if (app->floats[i].used) draw_float(app, i);
    corner_zones(app); // over every area and floating window
    border_menu(app);
    if (s_border_hot >= 0 && s_border_hot < SCREEN_MAX_NODES && s->n[s_border_hot].used)
        igSetMouseCursor(screen_split_cols(&s->n[s_border_hot]) ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
    apply_pending(app);
}

int ui_area_gesture(int* mode) {
    if (mode) *mode = s_cz.mode;
    if (s_cz.dragging) return 2;
    if (s_cz.hot_area >= 0) return 1;
    if (s_border_hot >= 0) return 3;
    return 0;
}
