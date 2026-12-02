// UV Editor (Blender's UV Editor, UV Sync Selection off): the UVs of the edited mesh's selected faces over the [0, 1]
// square. Middle drag pans, the wheel zooms at the mouse; click selects (Shift adds or removes), drag selects a box;
// G / R / S move, rotate and scale the selected UVs (X / Y constrain, Ctrl snaps, click or Enter confirms, right
// click or Esc cancels); P / Alt+P pin; U opens the UV menu. Outside Edit Mode it shows the active mesh's UVs.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clipboard.h"
#include "imagelib.h"
#include "ui.h"
#include "uv_edit.h"

typedef struct UvView {
    int area;
    float cu, cv; // UV at the canvas center
    float zoom;   // pixels per UV unit
    SidePanelState side; // the side panel (N)
} UvView;

#define UV_MAX_VIEWS 32
static UvView s_views[UV_MAX_VIEWS];
static int s_view_count;

// Canvas of the area being drawn
static float s_ox, s_oy, s_w, s_h;

static struct {
    int mode;           // ModalMode; MODAL_NONE: no transform
    int area;
    Mesh* mesh;
    uint32_t* loops;
    float (*orig)[2];
    uint32_t n;
    float pivot[2];
    float (*centers)[2]; // per corner: its pivot (Individual Origins: its island's)
    float mx0, my0;
    int axis;           // -1 free, 0 U, 1 V
    char header[128];
    // Live Unwrap (App.uv_live_unwrap) with a pinned corner among the moved ones: every UV as it was when the transform
    // began (the islands flattened again change corners that are not selected; a cancel puts them all back)
    float (*backup)[2];
    uint32_t backup_n;
    int live_islands;   // the islands the last update flattened again
} s_xf;

static struct {
    bool pressed, box;
    int area;
    float x0, y0;
} s_click;

static bool* s_vis;
static uint32_t s_vis_cap;
static float* s_stretch;
static uint32_t s_stretch_cap;
static uint64_t s_stretch_key;

static UvView* view_for(int area) {
    for (int i = 0; i < s_view_count; i++)
        if (s_views[i].area == area) return &s_views[i];
    int i = s_view_count < UV_MAX_VIEWS ? s_view_count++ : UV_MAX_VIEWS - 1;
    s_views[i].area = area;
    s_views[i].cu = s_views[i].cv = 0.5f;
    s_views[i].zoom = 0.0f; // framed on first draw
    memset(&s_views[i].side, 0, sizeof s_views[i].side);
    return &s_views[i];
}

static float to_x(const UvView* v, float u) { return s_ox + s_w * 0.5f + (u - v->cu) * v->zoom; }
static float to_y(const UvView* v, float t) { return s_oy + s_h * 0.5f - (t - v->cv) * v->zoom; }
static float to_u(const UvView* v, float x) { return v->cu + (x - s_ox - s_w * 0.5f) / v->zoom; }
static float to_v(const UvView* v, float y) { return v->cv - (y - s_oy - s_h * 0.5f) / v->zoom; }

static void frame(UvView* v, const float lo[2], const float hi[2]) {
    float w = fmaxf(hi[0] - lo[0], 1e-3f), h = fmaxf(hi[1] - lo[1], 1e-3f);
    v->cu = (lo[0] + hi[0]) * 0.5f;
    v->cv = (lo[1] + hi[1]) * 0.5f;
    v->zoom = fminf(s_w / w, s_h / h) * 0.85f;
}

static void frame_unit(UvView* v) {
    float lo[2] = { 0, 0 }, hi[2] = { 1, 1 };
    frame(v, lo, hi);
}

// Blender's stretch colors: blue (none) through green and yellow to red (a lot).
static ImU32 stretch_color(float t) {
    t = clampf(t, 0.0f, 1.0f);
    float r = clampf(t * 2.0f, 0, 1), g = t < 0.5f ? clampf(t * 2.0f, 0, 1) : clampf(2.0f - t * 2.0f, 0, 1);
    float b = clampf(1.0f - t * 2.0f, 0, 1);
    return COL32(r * 255, g * 255, b * 255 + 40 * (1.0f - t), 150);
}

static void xf_free(void) {
    free(s_xf.loops);
    free(s_xf.orig);
    free(s_xf.centers);
    free(s_xf.backup);
    s_xf.backup = NULL;
    s_xf.backup_n = 0;
    s_xf.live_islands = 0;
    s_xf.loops = NULL;
    s_xf.orig = NULL;
    s_xf.centers = NULL;
    s_xf.n = 0;
    s_xf.mode = MODAL_NONE;
}

static void xf_begin(App* app, Mesh* m, int mode, float mx, float my) {
    xf_free();
    uint32_t* loops = NULL;
    uint32_t n = uvedit_selected_loops(m, s_vis, &loops);
    if (!n) {
        app_set_status(app, TR("Selecione UVs"));
        return;
    }
    s_xf.orig = malloc(sizeof *s_xf.orig * n);
    s_xf.centers = malloc(sizeof *s_xf.centers * n);
    if (!s_xf.orig || !s_xf.centers || !uvedit_pivots(m, loops, n, app->uv_pivot, s_xf.centers, s_xf.pivot)) {
        free(s_xf.orig);
        free(s_xf.centers);
        s_xf.orig = NULL;
        s_xf.centers = NULL;
        free(loops);
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        s_xf.orig[i][0] = m->uv[loops[i]][0];
        s_xf.orig[i][1] = m->uv[loops[i]][1];
    }
    s_xf.loops = loops;
    s_xf.n = n;
    s_xf.mesh = m;
    s_xf.mode = mode;
    if (app->uv_live_unwrap && m->lflag) { // Live Unwrap: only when a pin is being moved
        bool pin = false;
        for (uint32_t i = 0; i < n && !pin; i++) pin = (m->lflag[loops[i]] & MESH_LOOP_UV_PIN) != 0;
        s_xf.backup = pin ? malloc(sizeof *s_xf.backup * (m->loop_count ? m->loop_count : 1)) : NULL;
        if (s_xf.backup) {
            memcpy(s_xf.backup, m->uv, sizeof *s_xf.backup * m->loop_count);
            s_xf.backup_n = m->loop_count;
        }
    }
    s_xf.area = ui_current_area();
    s_xf.mx0 = mx;
    s_xf.my0 = my;
    s_xf.axis = -1;
}

static void xf_update(App* app, const UvView* v, float mx, float my, bool snap) {
    float delta[2] = { 0, 0 }, scale[2] = { 1, 1 }, rot = 0.0f;
    const char* ax = s_xf.axis == 0 ? " U" : (s_xf.axis == 1 ? " V" : "");
    if (s_xf.mode == MODAL_GRAB) {
        delta[0] = (mx - s_xf.mx0) / v->zoom;
        delta[1] = -(my - s_xf.my0) / v->zoom;
        for (int k = 0; k < 2; k++) {
            if (snap) delta[k] = roundf(delta[k] * 64.0f) / 64.0f;
            if (s_xf.axis >= 0 && s_xf.axis != k) delta[k] = 0.0f;
        }
        snprintf(s_xf.header, sizeof s_xf.header, TR("Mover%s   U: %.4f   V: %.4f"), ax, delta[0], delta[1]);
    } else {
        float px = to_x(v, s_xf.pivot[0]), py = to_y(v, s_xf.pivot[1]);
        float a0 = atan2f(s_xf.my0 - py, s_xf.mx0 - px), a1 = atan2f(my - py, mx - px);
        float d0 = hypotf(s_xf.mx0 - px, s_xf.my0 - py), d1 = hypotf(mx - px, my - py);
        if (s_xf.mode == MODAL_ROTATE) {
            rot = -(a1 - a0); // the screen's y points down
            if (snap) rot = roundf(rot / TL_DEG2RAD(5.0f)) * TL_DEG2RAD(5.0f);
            snprintf(s_xf.header, sizeof s_xf.header, TR("Rotacionar   %.1f°"), TL_RAD2DEG(rot));
        } else {
            float f = d0 > 1.0f ? d1 / d0 : 1.0f;
            if (snap) f = roundf(f * 10.0f) / 10.0f;
            for (int k = 0; k < 2; k++) scale[k] = s_xf.axis < 0 || s_xf.axis == k ? f : 1.0f;
            snprintf(s_xf.header, sizeof s_xf.header, TR("Escalar%s   %.3f"), ax, f);
        }
    }
    uvedit_transform_each(s_xf.mesh, s_xf.loops, (const float(*)[2])s_xf.orig, s_xf.n, (const float(*)[2])s_xf.centers, delta, rot,
                          scale);
    if (s_xf.backup && s_xf.backup_n == s_xf.mesh->loop_count) { // the islands of the moved pins, flattened again now
        s_xf.live_islands = uv_live_unwrap(s_xf.mesh, s_vis, s_xf.loops, s_xf.n, app->uv_unwrap.method, app->uv_unwrap.iterations);
        size_t used = strlen(s_xf.header);
        snprintf(s_xf.header + used, sizeof s_xf.header - used, TR("   Live Unwrap: %d ilha(s)"), s_xf.live_islands);
    }
}

static void xf_end(App* app, bool confirm) {
    if (s_xf.mode == MODAL_NONE) return;
    if (!confirm) {
        if (s_xf.backup && s_xf.backup_n == s_xf.mesh->loop_count) { // Live Unwrap moved other corners of the islands too
            memcpy(s_xf.mesh->uv, s_xf.backup, sizeof *s_xf.backup * s_xf.backup_n);
        } else {
            for (uint32_t i = 0; i < s_xf.n; i++) {
                s_xf.mesh->uv[s_xf.loops[i]][0] = s_xf.orig[i][0];
                s_xf.mesh->uv[s_xf.loops[i]][1] = s_xf.orig[i][1];
            }
        }
        mesh_uv_changed(s_xf.mesh);
    } else {
        static const char* labels[] = { "", N_("Mover UVs"), N_("Rotacionar UVs"), N_("Escalar UVs") };
        undo_push(app, labels[s_xf.mode]);
    }
    xf_free();
}

// A header button that opens a popup menu below it (Blender's editor menus).
static bool header_menu(const char* label, const char* popup) {
    igAlignTextToFramePadding();
    bool open = igIsPopupOpen_Str(popup, 0);
    if (igSelectable_Bool(label, open, ImGuiSelectableFlags_NoAutoClosePopups, V2(igCalcTextSize(label, NULL, true, -1).x, 0)))
        igOpenPopup_Str(popup, ImGuiPopupFlags_None);
    ImVec2_c mn = igGetItemRectMin();
    igSetNextWindowPos(V2(mn.x, igGetItemRectMax().y + 2), ImGuiCond_Appearing, V2(0, 0));
    igSameLine(0, 10 * ui_s());
    return igBeginPopup(popup, 0);
}

static void tool(App* app, Mesh* m, uint32_t changed, const char* label) {
    if (!m || !changed) return;
    mesh_uv_changed(m);
    undo_push(app, label);
}

// Ctrl+C / Ctrl+V (Blender's uv.copy / uv.paste): the UVs of the selected islands onto islands with the same faces.
static void uv_copy(App* app, Mesh* m) {
    uint32_t n = clipboard_uv_copy(m, s_vis);
    if (n) app_set_status(app, TR("UVs de %u face(s) copiadas"), n);
    else app_set_status(app, "%s", TR("Selecione faces para copiar as UVs"));
}

static void uv_paste(App* app, Mesh* m) {
    uint32_t n = clipboard_uv_paste(m, s_vis);
    if (!n) {
        app_set_status(app, "%s", TR("Nenhuma ilha selecionada tem as mesmas faces das UVs copiadas"));
        return;
    }
    undo_push(app, N_("Colar UVs"));
    app_set_status(app, TR("UVs coladas em %u face(s)"), n);
}

static const char* uv_background_path(App* app, const Object* o);

// The UDIM image under the UVs (the pinned one or the active material's), NULL when that image is not tiled; index: its
// place in the image list (-1 outside it).
static const TlImage* uv_udim_image(App* app, const Object* o, int* index) {
    *index = -1;
    if (app->uv_background != 1 && app->uv_background != 3) return NULL;
    const char* path = uv_background_path(app, o);
    if (!image_key_is_tiled(path)) return NULL;
    *index = imagelib_find(&app->scene, path);
    return *index >= 0 ? imagelib_cache_get(&app->scene, *index) : image_cache_get(path);
}

// Pack Islands into a UDIM tile (Blender's Pack to): the closest one (of the image, else of the UDIM grid) or the image's
// active tile.
static void pack_islands(App* app, Mesh* m, const Object* o) {
    int index = -1, tile = IMAGE_UDIM_FIRST;
    const TlImage* ti = uv_udim_image(app, o, &index);
    if (app->uv_pack_to == 1) {
        const SceneImage* si = index >= 0 ? &app->scene.images[index] : NULL;
        if (si && si->active_tile >= 0 && si->active_tile < si->tile_count) tile = si->tiles[si->active_tile].number;
    } else {
        tile = uv_closest_tile(m, s_vis, true, ti ? ti->tile_number : NULL, ti ? ti->tile_count : 0, app->uv_tile_grid[0],
                               app->uv_tile_grid[1]);
    }
    uv_pack_tile(m, s_vis, true, app->uv_unwrap.margin, app->uv_unwrap.rotate, (tile - IMAGE_UDIM_FIRST) % 10,
                 (tile - IMAGE_UDIM_FIRST) / 10);
    tool(app, m, 1, N_("Empacotar ilhas"));
}

static void uv_tools_menu(App* app, Mesh* m, bool editing, const Object* o) {
    if (ui_begin_menu(ICON_EDITOR_IMAGE, TR("Desembrulhar"), editing)) {
        ui_uv_menu_items(app);
        igEndMenu();
    }
    igSeparator();
    bool any = editing && m;
    if (ui_menu_item(ICON_NONE, TR("Empacotar ilhas"), KM_UVE_PACK, false, any)) pack_islands(app, m, o);
    if (ui_begin_menu(ICON_NONE, TR("Empacotar em"), true)) {
        static const char* to[2] = { N_("UDIM mais próximo"), N_("UDIM ativo") };
        for (int i = 0; i < 2; i++)
            if (ui_menu_item(ICON_NONE, TR(to[i]), -1, app->uv_pack_to == i, true)) app->uv_pack_to = i;
        igEndMenu();
    }
    if (ui_menu_item(ICON_NONE, TR("Média de escala das ilhas"), KM_UVE_AVERAGE, false, any)) {
        uv_average_scale(m, s_vis, true);
        tool(app, m, 1, N_("Média de escala das ilhas"));
    }
    if (ui_menu_item(ICON_NONE, TR("Minimizar estique"), KM_UVE_MINIMIZE, false, any)) {
        uv_minimize_stretch(m, s_vis, 10);
        tool(app, m, 1, N_("Minimizar estique"));
    }
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Copiar UVs"), KM_UVE_COPY, false, any)) uv_copy(app, m);
    if (ui_menu_item(ICON_NONE, TR("Colar UVs"), KM_UVE_PASTE, false, any && !clipboard_uv_empty())) uv_paste(app, m);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Fixar (pin)"), KM_UVE_PIN, false, any)) tool(app, m, uvedit_set_pin(m, s_vis, true), N_("Fixar UVs"));
    if (ui_menu_item(ICON_NONE, TR("Soltar (pin)"), KM_UVE_UNPIN, false, any)) tool(app, m, uvedit_set_pin(m, s_vis, false), N_("Soltar UVs"));
    if (ui_menu_item(ICON_NONE, TR("Live Unwrap (desembrulhar ao mover um pino)"), KM_UVE_LIVE_UNWRAP, app->uv_live_unwrap, true))
        app->uv_live_unwrap = !app->uv_live_unwrap;
    ui_tooltip(TR("Com pinos na ilha, mover, girar ou escalar um UV fixado refaz o desembrulhar dela na hora, com os pinos onde estão"), -1);
    igSeparator();
    if (ui_begin_menu(ICON_NONE, TR("Espelhar"), any)) {
        if (ui_menu_item(ICON_NONE, TR("Espelhar em U"), -1, false, true)) tool(app, m, uvedit_mirror(m, s_vis, 0), N_("Espelhar UVs"));
        if (ui_menu_item(ICON_NONE, TR("Espelhar em V"), -1, false, true)) tool(app, m, uvedit_mirror(m, s_vis, 1), N_("Espelhar UVs"));
        igEndMenu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Girar 90°"), any)) {
        if (ui_menu_item(ICON_NONE, TR("Anti-horário"), -1, false, true)) tool(app, m, uvedit_rotate90(m, s_vis, true), N_("Girar UVs"));
        if (ui_menu_item(ICON_NONE, TR("Horário"), -1, false, true)) tool(app, m, uvedit_rotate90(m, s_vis, false), N_("Girar UVs"));
        igEndMenu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Alinhar"), any)) {
        if (ui_menu_item(ICON_NONE, TR("Alinhar em U (vertical)"), -1, false, true)) tool(app, m, uvedit_align(m, s_vis, 0), N_("Alinhar UVs"));
        if (ui_menu_item(ICON_NONE, TR("Alinhar em V (horizontal)"), -1, false, true)) tool(app, m, uvedit_align(m, s_vis, 1), N_("Alinhar UVs"));
        igEndMenu();
    }
    if (ui_menu_item(ICON_NONE, TR("Soldar"), -1, false, any)) tool(app, m, uvedit_weld(m, s_vis), N_("Soldar UVs"));
    igSeparator(); // Blender's UV > Mark Seam / Clear Seam / Seams from Islands
    if (ui_menu_item(ICON_EDGE_SEL, TR("Marcar seam"), -1, false, any) && m && uvedit_mark_seams(m, s_vis, true))
        undo_push(app, N_("Marcar seam"));
    if (ui_menu_item(ICON_EDGE_SEL, TR("Limpar seam"), -1, false, any) && m && uvedit_mark_seams(m, s_vis, false))
        undo_push(app, N_("Limpar seam"));
    if (ui_menu_item(ICON_NONE, TR(app_uv_op_label(UVOP_SEAMS_FROM_ISLANDS)), -1, false, any))
        app_uv_op(app, UVOP_SEAMS_FROM_ISLANDS);
}

// The image under the UVs: the pinned one (uv_image), the active material slot's, or none ("" for the grid too).
static const char* uv_background_path(App* app, const Object* o) {
    if (app->uv_background == 3) {
        if (imagelib_find(&app->scene, app->uv_image) >= 0) return app->uv_image;
        app->uv_background = 1; // deleted (or undone): back to the material's image
    }
    if (app->uv_background != 1 || !o || o->type != OBJ_MESH) return "";
    const char* p = ui_image_object_image(app, o);
    return p ? p : "";
}

static void header(App* app, UvView* v, Mesh* m, bool editing, Object* o) {
    const char* name = o ? o->name : NULL;
    ui_editor_button(app);
    igSameLine(0, 8 * ui_s());
    if (header_menu(TR("Exibir"), "uv_view_menu")) {
        if (ui_menu_item(ICON_NONE, TR("Enquadrar tudo"), KM_UVE_FRAME_ALL, false, true)) frame_unit(v);
        if (ui_menu_item(ICON_VIEW_SELECTED, TR("Enquadrar seleção"), KM_UVE_FRAME_SELECTED, false, m != NULL)) {
            float lo[2], hi[2];
            if (uvedit_selection_bounds(m, s_vis, lo, hi)) frame(v, lo, hi);
        }
        igSeparator();
        static const char* stretch[3] = { N_("Sem estique"), N_("Estique: área"), N_("Estique: ângulo") };
        for (int i = 0; i < 3; i++)
            if (ui_menu_item(ICON_NONE, TR(stretch[i]), -1, app->uv_stretch == i, true)) app->uv_stretch = i;
        igSeparator(); // Overlays > UDIM Grid (shown without a UDIM image)
        igTextDisabled("%s", TR("Grade UDIM"));
        igSetNextItemWidth(160 * ui_s());
        ui_next_limits(UI_HARD_RANGE); // UDIM: 10 columns
        ui_slider_int("##udimx", &app->uv_tile_grid[0], 1, 10, TR("Colunas: %d"));
        igSetNextItemWidth(160 * ui_s());
        ui_next_limits(UI_HARD_RANGE); // UDIM: tiles up to 1999
        ui_slider_int("##udimy", &app->uv_tile_grid[1], 1, 100, TR("Linhas: %d"));
        igEndPopup();
    }
    if (header_menu(TR("Selecionar"), "uv_select_menu")) {
        if (ui_menu_item(ICON_NONE, TR("Tudo"), KM_UVE_SELECT_ALL, false, m != NULL)) uvedit_select_all(m, s_vis, 0);
        if (ui_menu_item(ICON_NONE, TR("Nada"), KM_UVE_DESELECT_ALL, false, m != NULL)) uvedit_select_all(m, s_vis, 1);
        if (ui_menu_item(ICON_NONE, TR("Inverter"), KM_UVE_SELECT_INVERT, false, m != NULL)) uvedit_select_all(m, s_vis, 2);
        if (ui_menu_item(ICON_NONE, TR("Ilhas ligadas"), KM_UVE_SELECT_LINKED, false, m != NULL)) uvedit_select_linked(m, s_vis);
        if (ui_menu_item(ICON_NONE, TR("Fixados"), KM_UVE_SELECT_PINNED, false, m != NULL)) uvedit_select_pinned(m, s_vis);
        igEndPopup();
    }
    const char* shown = uv_background_path(app, o);
    if (header_menu(TR("Imagem"), "uv_image_menu")) {
        static const char* bgs[3] = { N_("Sem imagem"), N_("Imagem do material"), N_("Grade UV") };
        for (int i = 0; i < 3; i++)
            if (ui_menu_item(i == 2 ? ICON_GRID : ICON_EDITOR_IMAGE, TR(bgs[i]), -1, app->uv_background == i, true))
                app->uv_background = i;
        if (app->uv_image[0] && imagelib_find(&app->scene, app->uv_image) >= 0 &&
            ui_menu_item(ICON_EDITOR_IMAGE, imagelib_display_name(&app->scene, app->uv_image), -1, app->uv_background == 3, true))
            app->uv_background = 3;
        igSeparator();
        int cur = imagelib_find(&app->scene, shown);
        if (ui_menu_item(ICON_MATERIAL, TR("Usar no material do objeto ativo"), -1, false, cur >= 0 && o))
            ui_image_assign_to_object(app, o, cur);
        igEndPopup();
    }
    if (header_menu(TR("UV"), "uv_uv_menu")) {
        uv_tools_menu(app, editing ? m : NULL, editing, o);
        igEndPopup();
    }
    // The image selector (Blender's): picking an image pins it in the editor; the material keeps its own image
    int index = -1;
    int ev = ui_image_template(app, "uvimg", shown, 240 * ui_s(), true, &index);
    if (ev == UIIMG_CLEARED) {
        app->uv_background = 0;
    } else if (ev != UIIMG_NONE && index >= 0) {
        snprintf(app->uv_image, sizeof app->uv_image, "%s", app->scene.images[index].path);
        app->uv_background = 3;
        if (ev != UIIMG_PICKED) undo_push(app, ui_image_event_label(ev));
    }
    igSameLine(0, 12 * ui_s());
    // Selection modes (Blender's vertex / edge / face / island buttons)
    static const IconId icons[UVSEL_COUNT] = { ICON_VERTEX_SEL, ICON_EDGE_SEL, ICON_FACE_SEL, ICON_EDITOR_IMAGE };
    static const char* tips[UVSEL_COUNT] = { N_("Seleção de vértices"), N_("Seleção de arestas"), N_("Seleção de faces"),
                                             N_("Seleção de ilhas") };
    for (int i = 0; i < UVSEL_COUNT; i++) {
        char id[16];
        snprintf(id, sizeof id, "##uvsel%d", i);
        ui_set_next_corners(i == 0 ? ImDrawFlags_RoundCornersLeft
                                   : (i == UVSEL_COUNT - 1 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone));
        if (ui_icon_button(id, icons[i], app->uv_select_mode == i, TR(tips[i]))) app->uv_select_mode = i;
        igSameLine(0, i == UVSEL_COUNT - 1 ? 12 * ui_s() : 1);
    }
    // Pivot point (Blender's UV Editor: Bounding Box Center, Median Point, Individual Origins; no 2D cursor here)
    static const int pivots[3] = { PIVOT_BOUNDS, PIVOT_MEDIAN, PIVOT_INDIVIDUAL };
    static const IconId picons[3] = { ICON_PIVOT_BOUNDS, ICON_PIVOT_MEDIAN, ICON_PIVOT_INDIVIDUAL };
    int pk = app->uv_pivot == PIVOT_MEDIAN ? 1 : (app->uv_pivot == PIVOT_INDIVIDUAL ? 2 : 0);
    if (ui_icon_button("##uvpivot", picons[pk], false, NULL)) igOpenPopup_Str("##uvpivot_pop", 0);
    ui_tooltip(TR("Ponto de pivô: o centro das rotações e escalas"), -1);
    if (igBeginPopup("##uvpivot_pop", 0)) {
        igSeparatorText(TR("Ponto de pivô"));
        for (int i = 0; i < 3; i++)
            if (ui_menu_item(picons[i], TR(pivot_point_name(pivots[i])), -1, app->uv_pivot == pivots[i], true))
                app->uv_pivot = pivots[i];
        igEndPopup();
    }
    igSameLine(0, 12 * ui_s());
    igAlignTextToFramePadding();
    if (name) igTextDisabled("%s", name);
}

// The side panel (N, ui_sidebar.c): Image (the editor's image and its background) and UV Vertex (the median of the
// selected UVs, editable, as Blender's).
enum { UVSIDE_IMAGE = 0, UVSIDE_UV };

static void side_image_tab(App* app, const char* shown) {
    igSeparatorText(TR("Imagem"));
    int index = -1;
    int ev = ui_image_template(app, "uvsideimg", shown, -1, true, &index);
    if (ev == UIIMG_CLEARED) {
        app->uv_background = 0;
    } else if (ev != UIIMG_NONE && index >= 0) {
        snprintf(app->uv_image, sizeof app->uv_image, "%s", app->scene.images[index].path);
        app->uv_background = 3;
        if (ev != UIIMG_PICKED) undo_push(app, ui_image_event_label(ev));
    }
    igSeparatorText(TR("Exibição"));
    static const char* bgs[3] = { N_("Sem imagem"), N_("Imagem do material"), N_("Grade UV") };
    int bg = app->uv_background < 3 ? app->uv_background : 1;
    const char* bgn[3] = { TR(bgs[0]), TR(bgs[1]), TR(bgs[2]) };
    if (ui_prop_combo(TR("Fundo"), &bg, bgn, 3)) app->uv_background = bg;
    ui_next_limits(UI_HARD_RANGE); // UDIM: 10 columns
    ui_prop_int(TR("Colunas UDIM"), &app->uv_tile_grid[0], 0.05f, 1, 10, "%d");
    ui_next_limits(UI_HARD_RANGE); // UDIM: tiles up to 1999
    ui_prop_int(TR("Linhas UDIM"), &app->uv_tile_grid[1], 0.05f, 1, 100, "%d");
}

static void side_uv_tab(App* app, Mesh* m, bool editing) {
    igSeparatorText(TR("Vértice UV"));
    if (!m || !editing) {
        igTextDisabled("%s", TR("Entre no Modo Edição de uma malha."));
        return;
    }
    uint32_t* l = NULL;
    uint32_t n = uvedit_selected_loops(m, s_vis, &l);
    if (!n) {
        igTextDisabled("%s", TR("Nada selecionado."));
        free(l);
        return;
    }
    float med[2] = { 0, 0 };
    for (uint32_t i = 0; i < n; i++) med[0] += m->uv[l[i]][0], med[1] += m->uv[l[i]][1];
    med[0] /= (float)n;
    med[1] /= (float)n;
    float edited[2] = { med[0], med[1] };
    ui_prop_label(TR("Mediana"));
    if (igDragFloat2("##uvmedian", edited, 0.001f, 0.0f, 0.0f, "%.4f", 0)) {
        for (uint32_t i = 0; i < n; i++) {
            m->uv[l[i]][0] += edited[0] - med[0];
            m->uv[l[i]][1] += edited[1] - med[1];
        }
        mesh_uv_changed(m);
    }
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Mover UVs"));
    igTextDisabled(TR("%u cantos selecionados"), n);
    free(l);
}

void uv_editor_draw(App* app, float x, float y, float w, float h) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
    float sc = ui_s();
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Editor de UV"), "uv_editor", x, y, w, h, wf | ImGuiWindowFlags_NoTitleBar)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    int area = ui_current_area();
    UvView* v = view_for(area);
    Scene* s = &app->scene;
    Mesh* em = app_edit_mesh(app);
    Object* o = em ? app_mode_object(app) : (s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL);
    Mesh* m = em ? em : (o && o->type == OBJ_MESH && o->mesh >= 0 ? &s->meshes[o->mesh] : NULL);
    bool editing = em != NULL;
    if (m && m->face_count > s_vis_cap) {
        bool* nv = realloc(s_vis, sizeof *nv * m->face_count);
        if (nv) {
            s_vis = nv;
            s_vis_cap = m->face_count;
        }
    }
    if (m && m->face_count > s_vis_cap) m = NULL;
    if (m) uvedit_visible_faces(m, !editing, s_vis);
    bool no_uv = m && !mesh_has_uv(m); // nothing to show or edit until a UV map is added (or unwrapped)
    if (no_uv) memset(s_vis, 0, sizeof *s_vis * m->face_count);
    if (s_xf.mode != MODAL_NONE && (s_xf.mesh != m || !editing)) xf_free(); // the mesh went away (undo, mode change)

    header(app, v, m, editing, o);

    ImVec2_c c0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 10 || avail.y < 10) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    igBeginChild_Str("##uvcanvas", avail, ImGuiChildFlags_None,
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    ImDrawList* dl = igGetWindowDrawList();
    s_ox = c0.x;
    s_oy = c0.y;
    s_w = avail.x;
    s_h = avail.y;
    if (v->zoom <= 0.0f) frame_unit(v);
    float x1 = s_ox + s_w, y1 = s_oy + s_h, mx = io->MousePos.x, my = io->MousePos.y;
    bool hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                   mx >= s_ox && mx < x1 && my >= s_oy && my < y1;
    app->uv_editor_hovered |= hovered;

    // Background, the [0, 1] square and its grid (eighths, and finer when zoomed in)
    ImDrawList_AddRectFilled(dl, V2(s_ox, s_oy), V2(x1, y1), g_theme.node_bg, 0, 0);
    // A UDIM image: each tile's image in its square, its border and its label; else the UDIM grid's squares
    int udim_index = -1;
    const TlImage* udim = uv_udim_image(app, o, &udim_index);
    int gx = app->uv_tile_grid[0] < 1 ? 1 : (app->uv_tile_grid[0] > 10 ? 10 : app->uv_tile_grid[0]);
    int gy = app->uv_tile_grid[1] < 1 ? 1 : (app->uv_tile_grid[1] > 100 ? 100 : app->uv_tile_grid[1]);
    int ntiles = udim ? udim->tile_count : gx * gy;
    for (int i = 0; i < ntiles; i++) {
        int n = udim ? udim->tile_number[i] : IMAGE_UDIM_FIRST + i % gx + 10 * (i / gx);
        float tu = (float)((n - IMAGE_UDIM_FIRST) % 10), tv = (float)((n - IMAGE_UDIM_FIRST) / 10);
        ImDrawList_AddRectFilled(dl, V2(to_x(v, tu), to_y(v, tv + 1)), V2(to_x(v, tu + 1), to_y(v, tv)),
                                 theme_with_alpha(g_theme.widget, 0.35f), 0, 0);
    }
    // The image under the UVs: the active material slot's (Image Texture) or the UV grid, over [0, 1]
    bool has_image = false;
    if (udim) {
        for (int i = 0; i < udim->tile_count; i++) {
            const TlImage* ti = udim->tile[i];
            VkDescriptorSet set = ti && ti->texels ? viewtex_imgui_tlimage(&app->renderer.viewtex, &app->vk, ti, NULL, NULL)
                                                   : VK_NULL_HANDLE;
            if (!set) continue;
            has_image = true;
            float tu = (float)((udim->tile_number[i] - IMAGE_UDIM_FIRST) % 10);
            float tv = (float)((udim->tile_number[i] - IMAGE_UDIM_FIRST) / 10);
            ImTextureRef_c ref;
            ref._TexData = NULL;
            ref._TexID = (ImTextureID)(uintptr_t)set;
            ImDrawList_AddImage(dl, ref, V2(to_x(v, tu), to_y(v, tv + 1)), V2(to_x(v, tu + 1), to_y(v, tv)), V2(0, 1),
                                V2(1, 0), COL32(255, 255, 255, 255));
        }
    } else if (app->uv_background == 3 || (app->uv_background && o && o->type == OBJ_MESH)) {
        int slot = o && o->active_slot >= 0 ? o->active_slot : 0;
        VkDescriptorSet set = app->uv_background == 3
                                  ? viewtex_imgui_image(&app->renderer.viewtex, &app->vk, uv_background_path(app, o), NULL, NULL)
                                  : viewtex_imgui_id(&app->renderer.viewtex, &app->vk, s, o, slot, app->uv_background == 2, NULL, NULL);
        has_image = set != VK_NULL_HANDLE;
        if (set) {
            ImTextureRef_c ref;
            ref._TexData = NULL;
            ref._TexID = (ImTextureID)(uintptr_t)set;
            // Row 0 of the texture is v = 0 (Blender's convention): flipped on screen.
            ImDrawList_AddImage(dl, ref, V2(to_x(v, 0), to_y(v, 1)), V2(to_x(v, 1), to_y(v, 0)), V2(0, 1), V2(1, 0),
                                COL32(255, 255, 255, 255));
        }
    }
    int div = v->zoom > 3000.0f ? 64 : (v->zoom > 1200.0f ? 32 : (v->zoom > 500.0f ? 16 : 8));
    for (int i = 0; i <= div && !has_image; i++) { // no grid over an image, as in Blender
        float t = (float)i / (float)div;
        ImU32 c = i % (div / 2) == 0 ? theme_with_alpha(g_theme.node_grid, 1.0f) : g_theme.node_grid;
        ImDrawList_AddLine(dl, V2(to_x(v, t), to_y(v, 0)), V2(to_x(v, t), to_y(v, 1)), c, 1.0f);
        ImDrawList_AddLine(dl, V2(to_x(v, 0), to_y(v, t)), V2(to_x(v, 1), to_y(v, t)), c, 1.0f);
    }
    if (udim || ntiles > 1) { // tile borders (the active tile brighter) and the UDIM image's labels
        const SceneImage* si = udim && udim_index >= 0 ? &s->images[udim_index] : NULL;
        for (int i = 0; i < ntiles; i++) {
            int n = udim ? udim->tile_number[i] : IMAGE_UDIM_FIRST + i % gx + 10 * (i / gx);
            float tu = (float)((n - IMAGE_UDIM_FIRST) % 10), tv = (float)((n - IMAGE_UDIM_FIRST) / 10);
            bool active = si && si->active_tile >= 0 && si->active_tile < si->tile_count && si->tiles[si->active_tile].number == n;
            ImDrawList_AddRect(dl, V2(to_x(v, tu), to_y(v, tv + 1)), V2(to_x(v, tu + 1), to_y(v, tv)),
                               active ? COL32(255, 255, 255, 200) : COL32(0, 0, 0, 140), 0.0f, active ? 2.0f : 1.0f, 0);
            if (!udim) continue;
            char label[IMAGE_TILE_LABEL_LEN];
            int k = si ? imagelib_tile_find(si, n) : -1;
            if (k >= 0) imagelib_tile_label(&si->tiles[k], label, sizeof label);
            else snprintf(label, sizeof label, "%d", n);
            ImVec2_c at = V2(to_x(v, tu) + 4 * sc, to_y(v, tv + 1) + 2 * sc);
            ImDrawList_AddText_Vec2(dl, V2(at.x + 1, at.y + 1), COL32(0, 0, 0, 200), label, NULL);
            ImDrawList_AddText_Vec2(dl, at, COL32(255, 255, 255, 230), label, NULL);
        }
    }

    if (!m || no_uv) {
        const char* msg = !m ? TR("Selecione uma malha e entre no Modo Edição (Tab) para editar as UVs.")
                             : TR("A malha não tem mapa UV: desembrulhe (U) ou adicione um em Dados > Mapas UV.");
        ImVec2_c ts = igCalcTextSize(msg, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2(s_ox + (s_w - ts.x) * 0.5f, s_oy + 12 * sc), g_theme.text_dim, msg, NULL);
    } else {
        // Stretch colors, cached per UV / geometry change
        uint64_t key = ((uint64_t)m->uv_revision << 32) ^ m->revision ^ (uint64_t)(uintptr_t)m ^ (uint64_t)app->uv_stretch << 62;
        if (app->uv_stretch && (key != s_stretch_key || s_stretch_cap < m->face_count)) {
            if (s_stretch_cap < m->face_count) {
                float* ns = realloc(s_stretch, sizeof *ns * m->face_count);
                if (ns) {
                    s_stretch = ns;
                    s_stretch_cap = m->face_count;
                }
            }
            if (s_stretch_cap >= m->face_count) uv_face_stretch(m, app->uv_stretch == 1, s_stretch);
            s_stretch_key = key;
        }
        bool stretch = app->uv_stretch && s_stretch_cap >= m->face_count;
        ImU32 face_sel = COL32(255, 140, 25, 60), edge = editing ? COL32(200, 200, 200, 230) : COL32(150, 150, 150, 120);
        ImU32 edge_sel = COL32(255, 160, 40, 255), vert = COL32(20, 20, 20, 255), vert_sel = COL32(255, 160, 40, 255);
        float vr = 2.5f * sc;
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (!s_vis[f]) continue;
            uint32_t st = m->face_start[f], n = m->face_size[f];
            float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
            for (uint32_t k = 0; k < n; k++) {
                float px = to_x(v, m->uv[st + k][0]), py = to_y(v, m->uv[st + k][1]);
                bx0 = fminf(bx0, px);
                bx1 = fmaxf(bx1, px);
                by0 = fminf(by0, py);
                by1 = fmaxf(by1, py);
            }
            if (bx1 < s_ox || bx0 > x1 || by1 < s_oy || by0 > y1) continue; // off the canvas
            bool fsel = editing && uvedit_face_selected(m, f);
            if (stretch || fsel) {
                ImU32 fc = stretch ? stretch_color(s_stretch[f]) : face_sel;
                ImVec2_c poly[64]; // one polygon: no seams along the triangles' diagonals
                uint32_t np = n < 64 ? n : 64;
                for (uint32_t k = 0; k < np; k++) poly[k] = V2(to_x(v, m->uv[st + k][0]), to_y(v, m->uv[st + k][1]));
                ImDrawList_AddConvexPolyFilled(dl, poly, (int)np, fc);
            }
            for (uint32_t k = 0; k < n; k++) {
                uint32_t a = st + k, b = st + (k + 1) % n;
                bool esel = editing && uvedit_loop_selected(m, a) && uvedit_loop_selected(m, b);
                ImVec2_c pa = V2(to_x(v, m->uv[a][0]), to_y(v, m->uv[a][1])), pb = V2(to_x(v, m->uv[b][0]), to_y(v, m->uv[b][1]));
                ImDrawList_AddLine(dl, pa, pb, COL32(0, 0, 0, 160), 3.0f * sc); // dark outline: readable over any image
                ImDrawList_AddLine(dl, pa, pb, esel ? edge_sel : edge, 1.0f * sc);
            }
            if (!editing) continue;
            if (app->uv_select_mode == UVSEL_FACE || app->uv_select_mode == UVSEL_ISLAND) {
                float cx = 0, cy = 0;
                for (uint32_t k = 0; k < n; k++) {
                    cx += to_x(v, m->uv[st + k][0]) / (float)n;
                    cy += to_y(v, m->uv[st + k][1]) / (float)n;
                }
                ImDrawList_AddRectFilled(dl, V2(cx - 1.5f * sc, cy - 1.5f * sc), V2(cx + 1.5f * sc, cy + 1.5f * sc),
                                         fsel ? vert_sel : vert, 0, 0);
            }
            for (uint32_t k = 0; k < n; k++) {
                uint32_t l = st + k;
                float px = to_x(v, m->uv[l][0]), py = to_y(v, m->uv[l][1]);
                if (m->lflag[l] & MESH_LOOP_UV_PIN) {
                    ImDrawList_AddRectFilled(dl, V2(px - 3.5f * sc, py - 3.5f * sc), V2(px + 3.5f * sc, py + 3.5f * sc),
                                             COL32(230, 40, 40, 255), 0, 0);
                } else if (app->uv_select_mode == UVSEL_VERTEX) {
                    bool sel = uvedit_loop_selected(m, l);
                    ImDrawList_AddRectFilled(dl, V2(px - vr, py - vr), V2(px + vr, py + vr), sel ? vert_sel : vert, 0, 0);
                }
            }
        }
    }

    // Input
    bool keys = hovered && !io->WantTextInput && !ui_menu_open() && !app->keymap_capturing;
    static UiNav2D s_nav; // the middle button pans, Ctrl+middle zooms (also during G / R / S, as in Blender)
    float ndx, ndy, nzoom, nax, nay;
    int nav = ui_nav2d(&s_nav, hovered, true, &ndx, &ndy, &nzoom, &nax, &nay);
    if (nav == UI_NAV_PAN) {
        v->cu -= ndx / v->zoom;
        v->cv += ndy / v->zoom;
    } else if (nav == UI_NAV_ZOOM) {
        float u = to_u(v, nax), t = to_v(v, nay);
        v->zoom = clampf(v->zoom * nzoom, 20.0f, 200000.0f);
        v->cu += u - to_u(v, nax);
        v->cv += t - to_v(v, nay);
    }
    if (s_xf.mode != MODAL_NONE && s_xf.area == area) {
        ui_precision_modal(); // G / R / S: Shift slows them
        ui_wrap_request_window(); // continuous grab
        if (input_action(app, KM_MODAL_AXIS_X)) s_xf.axis = s_xf.axis == 0 ? -1 : 0;
        if (input_action(app, KM_MODAL_AXIS_Y)) s_xf.axis = s_xf.axis == 1 ? -1 : 1;
        xf_update(app, v, mx, my, io->KeyCtrl);
        igSetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || input_action(app, KM_MODAL_CONFIRM)) xf_end(app, true);
        else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || input_action(app, KM_MODAL_CANCEL)) xf_end(app, false);
    } else if (hovered) {
        if (io->MouseWheel != 0.0f) { // zoom at the mouse
            float u = to_u(v, mx), t = to_v(v, my);
            v->zoom = clampf(v->zoom * powf(1.2f, io->MouseWheel), 20.0f, 200000.0f);
            v->cu += u - to_u(v, mx);
            v->cv += t - to_v(v, my);
        }
        if (m && editing && !ui_nav2d_active(&s_nav)) {
            if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
                s_click.pressed = true;
                s_click.box = false;
                s_click.area = area;
                s_click.x0 = mx;
                s_click.y0 = my;
            }
            if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) igOpenPopup_Str("uv_context", ImGuiPopupFlags_None);
        }
        if (keys && m) {
            if (input_action(app, KM_UVE_FRAME_ALL)) frame_unit(v);
            if (input_action(app, KM_UVE_SIDEBAR)) v->side.open = !v->side.open;
            if (input_action(app, KM_UVE_FRAME_SELECTED)) {
                float lo[2], hi[2];
                if (uvedit_selection_bounds(m, s_vis, lo, hi)) frame(v, lo, hi);
            }
        }
        if (keys && m && editing) {
            if (input_action(app, KM_UVE_SELECT_ALL)) uvedit_select_all(m, s_vis, 0);
            if (input_action(app, KM_UVE_DESELECT_ALL)) uvedit_select_all(m, s_vis, 1);
            if (input_action(app, KM_UVE_SELECT_INVERT)) uvedit_select_all(m, s_vis, 2);
            if (input_action(app, KM_UVE_SELECT_LINKED)) uvedit_select_linked(m, s_vis);
            if (input_action(app, KM_UVE_SELECT_LINKED_PICK)) {
                uint32_t f = uvedit_face_at(m, s_vis, to_u(v, mx), to_v(v, my));
                if (f == UINT32_MAX) {
                    uint32_t l = uvedit_nearest_loop(m, s_vis, to_u(v, mx), to_v(v, my), 12.0f * sc / v->zoom);
                    for (uint32_t g = 0; l != UINT32_MAX && g < m->face_count; g++)
                        if (l >= m->face_start[g] && l < m->face_start[g] + m->face_size[g]) f = g;
                }
                if (f != UINT32_MAX) uvedit_select_island(m, s_vis, f, !io->KeyShift);
            }
            // Blender's UV Editor keys that were missing (plan item M7d): Ctrl+E, Shift+P, Shift+L, 1 2 3 4, M, Shift+W, Ctrl+M
            if (input_action(app, KM_UVE_MARK_SEAM) && uvedit_mark_seams(m, s_vis, true)) undo_push(app, N_("Marcar seam"));
            if (input_action(app, KM_UVE_SELECT_PINNED)) uvedit_select_pinned(m, s_vis);
            if (input_action(app, KM_UVE_DESELECT_LINKED_PICK)) {
                uint32_t f = uvedit_face_at(m, s_vis, to_u(v, mx), to_v(v, my));
                if (f != UINT32_MAX) uvedit_select_island(m, s_vis, f, false);
            }
            static const int mode_keys[UVSEL_COUNT] = { KM_UVE_MODE_VERTEX, KM_UVE_MODE_EDGE, KM_UVE_MODE_FACE, KM_UVE_MODE_ISLAND };
            for (int k = 0; k < UVSEL_COUNT; k++)
                if (input_action(app, mode_keys[k])) app->uv_select_mode = k;
            if (input_action(app, KM_UVE_MERGE_MENU)) igOpenPopup_Str("uv_merge_popup", ImGuiPopupFlags_None);
            if (input_action(app, KM_UVE_ALIGN_MENU)) igOpenPopup_Str("uv_align_popup", ImGuiPopupFlags_None);
            if (input_action(app, KM_UVE_MIRROR_MENU)) igOpenPopup_Str("uv_mirror_popup", ImGuiPopupFlags_None);
            if (input_action(app, KM_UVE_LIVE_UNWRAP)) {
                app->uv_live_unwrap = !app->uv_live_unwrap;
                app_set_status(app, "%s", app->uv_live_unwrap ? TR("Live Unwrap ligado") : TR("Live Unwrap desligado"));
            }
            if (input_action(app, KM_UVE_GRAB)) xf_begin(app, m, MODAL_GRAB, mx, my);
            if (input_action(app, KM_UVE_ROTATE)) xf_begin(app, m, MODAL_ROTATE, mx, my);
            if (input_action(app, KM_UVE_SCALE)) xf_begin(app, m, MODAL_SCALE, mx, my);
            if (input_action(app, KM_UVE_PIN)) tool(app, m, uvedit_set_pin(m, s_vis, true), N_("Fixar UVs"));
            if (input_action(app, KM_UVE_UNPIN)) tool(app, m, uvedit_set_pin(m, s_vis, false), N_("Soltar UVs"));
            if (input_action(app, KM_UVE_PACK)) pack_islands(app, m, o);
            if (input_action(app, KM_UVE_AVERAGE)) {
                uv_average_scale(m, s_vis, true);
                tool(app, m, 1, N_("Média de escala das ilhas"));
            }
            if (input_action(app, KM_UVE_MINIMIZE)) {
                uv_minimize_stretch(m, s_vis, 10);
                tool(app, m, 1, N_("Minimizar estique"));
            }
            if (input_action(app, KM_UVE_UNWRAP_MENU)) igOpenPopup_Str("uv_unwrap_popup", ImGuiPopupFlags_None);
            if (input_action(app, KM_UVE_COPY)) uv_copy(app, m);
            if (input_action(app, KM_UVE_PASTE)) uv_paste(app, m);
        }
    }
    // Click or box selection (the press started in this area)
    if (s_click.pressed && s_click.area == area && m && editing) {
        float dx = mx - s_click.x0, dy = my - s_click.y0;
        if (!s_click.box && dx * dx + dy * dy > 25.0f * sc * sc) s_click.box = true;
        if (s_click.box) {
            ui_select_box(dl, V2(s_click.x0, s_click.y0), V2(mx, my));
        }
        if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            s_click.pressed = false;
            bool extend = io->KeyShift, subtract = io->KeyCtrl;
            float u = to_u(v, mx), t = to_v(v, my);
            if (s_click.box) {
                if (!extend && !subtract) uvedit_select_all(m, s_vis, 1);
                uvedit_select_box(m, s_vis, app->uv_select_mode, to_u(v, s_click.x0), to_v(v, s_click.y0), u, t, !subtract);
            } else {
                float r = 10.0f * sc / v->zoom;
                int mode = app->uv_select_mode;
                uint32_t l = UINT32_MAX, f = UINT32_MAX;
                if (mode == UVSEL_VERTEX) l = uvedit_nearest_loop(m, s_vis, u, t, r);
                else if (mode == UVSEL_EDGE) l = uvedit_nearest_edge(m, s_vis, u, t, r);
                else f = uvedit_face_at(m, s_vis, u, t);
                bool was = l != UINT32_MAX ? uvedit_loop_selected(m, l) : (f != UINT32_MAX && uvedit_face_selected(m, f));
                if (!extend) uvedit_select_all(m, s_vis, 1);
                bool sel = !(extend && was);
                if (mode == UVSEL_VERTEX && l != UINT32_MAX) uvedit_select_loop(m, s_vis, l, sel);
                else if (mode == UVSEL_EDGE && l != UINT32_MAX) uvedit_select_edge(m, s_vis, l, sel);
                else if (mode == UVSEL_FACE && f != UINT32_MAX) uvedit_select_face(m, s_vis, f, sel);
                else if (mode == UVSEL_ISLAND && f != UINT32_MAX) uvedit_select_island(m, s_vis, f, sel);
            }
        }
    }
    if (igBeginPopup("uv_context", 0)) {
        igSeparatorText(TR("UV"));
        uv_tools_menu(app, editing ? m : NULL, editing, o);
        igEndPopup();
    }
    if (igBeginPopup("uv_unwrap_popup", 0)) {
        igSeparatorText(TR("Desembrulhar"));
        ui_uv_menu_items(app);
        igEndPopup();
    }
    // Blender's M (Merge), Shift+W (Align) and Ctrl+M (Mirror) in the UV Editor, with the tools this editor has
    Mesh* tm = editing ? m : NULL;
    if (igBeginPopup("uv_merge_popup", 0)) {
        igSeparatorText(TR("Mesclar"));
        if (ui_menu_item(ICON_NONE, TR("No centro"), -1, false, tm != NULL)) tool(app, tm, uvedit_weld(tm, s_vis), N_("Soldar UVs"));
        igEndPopup();
    }
    if (igBeginPopup("uv_align_popup", 0)) {
        igSeparatorText(TR("Alinhar"));
        if (ui_menu_item(ICON_NONE, TR("Alinhar em U (vertical)"), -1, false, tm != NULL)) tool(app, tm, uvedit_align(tm, s_vis, 0), N_("Alinhar UVs"));
        if (ui_menu_item(ICON_NONE, TR("Alinhar em V (horizontal)"), -1, false, tm != NULL)) tool(app, tm, uvedit_align(tm, s_vis, 1), N_("Alinhar UVs"));
        igEndPopup();
    }
    if (igBeginPopup("uv_mirror_popup", 0)) {
        igSeparatorText(TR("Espelhar"));
        if (ui_menu_item(ICON_NONE, TR("Espelhar em U"), -1, false, tm != NULL)) tool(app, tm, uvedit_mirror(tm, s_vis, 0), N_("Espelhar UVs"));
        if (ui_menu_item(ICON_NONE, TR("Espelhar em V"), -1, false, tm != NULL)) tool(app, tm, uvedit_mirror(tm, s_vis, 1), N_("Espelhar UVs"));
        igEndPopup();
    }
    // Transform header, like the 3D viewport's
    if (s_xf.mode != MODAL_NONE && s_xf.area == area && s_xf.header[0]) {
        ImVec2_c ts = igCalcTextSize(s_xf.header, NULL, false, -1);
        float hx = s_ox + (s_w - ts.x) * 0.5f, hy = s_oy + 10 * sc;
        ImDrawList_AddRectFilled(dl, V2(hx - 10 * sc, hy - 5 * sc), V2(hx + ts.x + 10 * sc, hy + ts.y + 5 * sc),
                                 COL32(20, 20, 20, 210), 5.0f * sc, 0);
        ImDrawList_AddText_Vec2(dl, V2(hx, hy), COL32(255, 255, 255, 255), s_xf.header, NULL);
    }
    igEndChild();
    {
        const UiSidebarTab tabs[2] = { { UVSIDE_IMAGE, TR("Imagem") }, { UVSIDE_UV, TR("UV") } };
        if (ui_sidebar_begin("uv_side", &v->side, s_ox, s_oy, s_ox + s_w, s_oy + s_h, tabs, 2, KM_UVE_SIDEBAR)) {
            if (v->side.tab == UVSIDE_UV) side_uv_tab(app, m, editing);
            else side_image_tab(app, uv_background_path(app, o));
        }
        ui_sidebar_end();
    }
    ui_area_end();
    igPopStyleVar(1);
}

// The program's own test (app_smoke.c, phase f2model): the UV Editor's modal Move of the selected UVs by (du, dv), by
// the same functions the G key and the mouse drive (no window needed), confirmed (one undo step) or cancelled. Returns
// the islands Live Unwrap flattened again on the move, -1 when there was nothing selected to move.
int ui_uv_editor_test_move(App* app, Mesh* m, float du, float dv, bool confirm) {
    if (!m || !m->face_count) return -1;
    if (m->face_count > s_vis_cap) {
        bool* nv = realloc(s_vis, sizeof *nv * m->face_count);
        if (!nv) return -1;
        s_vis = nv;
        s_vis_cap = m->face_count;
    }
    uvedit_visible_faces(m, false, s_vis);
    xf_begin(app, m, MODAL_GRAB, 0.0f, 0.0f);
    if (s_xf.mode != MODAL_GRAB) return -1;
    UvView view;
    memset(&view, 0, sizeof view);
    view.zoom = 256.0f;
    view.cu = view.cv = 0.5f;
    xf_update(app, &view, du * view.zoom, -dv * view.zoom, false);
    int islands = s_xf.live_islands;
    xf_end(app, confirm);
    return islands;
}
