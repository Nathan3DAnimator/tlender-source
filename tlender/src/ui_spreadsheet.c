// The Spreadsheet editor (ED_SPREADSHEET, plan item M2f; Blender's Spreadsheet): the evaluated geometry of the active
// object — the geometry its last Geometry Nodes modifier showed (the Viewer's while one is on), else its evaluated mesh —
// as a table per component and domain (spreadsheet.h). The left column lists the components and domains with their
// sizes; the table shows the index, the position and every attribute of the chosen domain.
#include <stdio.h>
#include <string.h>

#include "geometry.h"
#include "geonodes.h"
#include "icons.h"
#include "modifier_types.h"
#include "spreadsheet.h"
#include "ui.h"

static struct {
    int comp, domain;
    Sheet* sheet;
    const void* key_geo; // the geometry (or mesh) the table was read from
    uint32_t key_rev, key_frame;
    int key_comp, key_domain;
    int key_object;
} s_sp = { GEO_COMP_MESH, GEO_DOMAIN_POINT, NULL, NULL, 0, 0, -1, -1, -1 };

// The geometry the editor shows for the active object: what its last Geometry Nodes modifier (on in the viewport)
// showed, else its evaluated mesh as a geometry (*temp: the caller releases it). NULL without a mesh object.
const Geometry* app_spreadsheet_geometry(App* app, bool* viewer, bool* temp) {
    Scene* s = &app->scene;
    *viewer = false;
    *temp = false;
    if (s->active < 0 || s->active >= s->object_count) return NULL;
    Object* o = &s->objects[s->active];
    if (o->type != OBJ_MESH || o->mesh < 0) return NULL;
    int idx[TL_MOD_MAX_PER_OBJECT];
    int n = mods_of_object(s, s->active, idx, TL_MOD_MAX_PER_OBJECT);
    for (int k = n - 1; k >= 0; k--) {
        const Modifier* md = &s->mods.items[idx[k]];
        if (md->type != MOD_GEOMETRY_NODES || !(md->flags & MODF_VIEWPORT)) continue;
        Geometry* g = geonodes_shown(s, s->active, md->name, viewer);
        if (g) return g;
        break;
    }
    const Mesh* m = object_eval_mesh(s, o);
    if (!m) return NULL;
    *temp = true;
    return geometry_from_mesh(m);
}

static void rebuild_if_needed(App* app, const Geometry* g, bool temp) {
    Scene* s = &app->scene;
    const void* key = temp ? (const void*)g->mesh : (const void*)g;
    uint32_t rev = temp && g->mesh ? g->mesh->revision : 0;
    uint32_t frame = (uint32_t)igGetFrameCount();
    bool stale = !s_sp.sheet || key != s_sp.key_geo || rev != s_sp.key_rev || s_sp.key_comp != s_sp.comp || s_sp.key_domain != s_sp.domain ||
                 s_sp.key_object != s->active || (temp && frame - s_sp.key_frame > 15); // a deformed mesh: read again now and then
    if (stale) {
        sheet_free(s_sp.sheet);
        s_sp.sheet = g ? sheet_build(g, s_sp.comp, s_sp.domain) : NULL;
        s_sp.key_geo = key;
        s_sp.key_rev = rev;
        s_sp.key_frame = frame;
        s_sp.key_comp = s_sp.comp;
        s_sp.key_domain = s_sp.domain;
        s_sp.key_object = s->active;
    }
}

static void domain_list(App* app, const Geometry* g, float w) {
    float sc = ui_s();
    igBeginChild_Str("##sp_domains", V2(w, 0), ImGuiChildFlags_Borders, 0);
    for (int c = 0; c < GEO_COMP_COUNT; c++) {
        if (!g || !geometry_has(g, c)) continue;
        igTextDisabled("%s", TR(geometry_component_name(c)));
        if (c == GEO_COMP_VOLUME) {
            for (int i = 0; i < g->volume->grid_count; i++)
                igText("  %s  %dx%dx%d", g->volume->grids[i].name, g->volume->grids[i].res[0], g->volume->grids[i].res[1], g->volume->grids[i].res[2]);
            continue;
        }
        for (int d = 0; d < GEO_DOMAIN_COUNT; d++) {
            if (!geometry_comp_has_domain(c, d)) continue;
            char lab[96];
            snprintf(lab, sizeof lab, "   %s##sp%d_%d", TR(geometry_domain_name(d)), c, d);
            bool sel = s_sp.comp == c && s_sp.domain == d;
            float y = igGetCursorPosY();
            if (igSelectable_Bool(lab, sel, 0, V2(0, 0))) {
                s_sp.comp = c;
                s_sp.domain = d;
            }
            char num[24];
            snprintf(num, sizeof num, "%u", geometry_domain_size(g, c, d));
            float tw = igCalcTextSize(num, NULL, false, -1).x;
            igSetCursorPos(V2(w - tw - 12 * sc, y));
            igTextDisabled("%s", num);
        }
    }
    (void)app;
    igEndChild();
}

void ui_draw_spreadsheet(App* app, float x, float y, float w, float h) {
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoTitleBar;
    if (!ui_area_begin(TR("Planilha"), "spreadsheet", x, y, w, h, wf)) {
        ui_area_end();
        return;
    }
    float sc = ui_s();
    Scene* s = &app->scene;
    ui_editor_button(app);
    igSameLine(0, 10 * sc);
    bool viewer = false, temp = false;
    const Geometry* g = app_spreadsheet_geometry(app, &viewer, &temp);
    if (!g) {
        igTextDisabled("%s", TR("Selecione um objeto de malha: a planilha mostra a geometria avaliada dele."));
        ui_area_end();
        return;
    }
    igAlignTextToFramePadding();
    igText("%s", s->objects[s->active].name);
    igSameLine(0, 10 * sc);
    igTextDisabled("%s", viewer ? TR("Visualizador") : TR("Avaliado"));
    // the chosen domain must exist in what is shown now: else the first one that does
    if (!geometry_has(g, s_sp.comp) || !geometry_comp_has_domain(s_sp.comp, s_sp.domain)) {
        s_sp.comp = GEO_COMP_MESH, s_sp.domain = GEO_DOMAIN_POINT;
        for (int c = GEO_COMP_COUNT - 1; c >= 0; c--)
            if (geometry_has(g, c) && c != GEO_COMP_VOLUME) s_sp.comp = c, s_sp.domain = c == GEO_COMP_INSTANCES ? GEO_DOMAIN_INSTANCE : GEO_DOMAIN_POINT;
    }
    rebuild_if_needed(app, g, temp);
    domain_list(app, g, 190 * sc);
    if (temp) geometry_unref((Geometry*)g); // the evaluated mesh borrowed: nothing copied
    g = NULL;
    igSameLine(0, 4 * sc);
    const Sheet* sh = s_sp.sheet;
    int ncols = sh ? sh->ncols + 1 : 1;
    ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX |
                         ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    if (igBeginTable("##sheet", ncols, tf, V2(0, 0), 0)) {
        igTableSetupScrollFreeze(1, 1);
        igTableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 56 * sc, 0);
        for (int c = 0; sh && c < sh->ncols; c++)
            igTableSetupColumn(sh->cols[c].builtin ? TR("Posição") : sh->cols[c].name, ImGuiTableColumnFlags_WidthFixed,
                               (sh->cols[c].comps == 1 ? 80.0f : sh->cols[c].comps == 3 ? 190.0f : 250.0f) * sc, 0);
        igTableHeadersRow();
        if (sh && sh->rows) {
            ImGuiListClipper* clip = ImGuiListClipper_ImGuiListClipper();
            ImGuiListClipper_Begin(clip, (int)sh->rows, -1.0f);
            char buf[96];
            while (ImGuiListClipper_Step(clip)) {
                for (int r = clip->DisplayStart; r < clip->DisplayEnd; r++) {
                    igTableNextRow(0, 0);
                    igTableSetColumnIndex(0);
                    igTextDisabled("%d", r);
                    for (int c = 0; c < sh->ncols; c++) {
                        igTableSetColumnIndex(c + 1);
                        sheet_cell_text(sh, c, (uint32_t)r, buf, sizeof buf);
                        igTextUnformatted(buf, NULL);
                    }
                }
            }
            ImGuiListClipper_End(clip);
            ImGuiListClipper_destroy(clip);
        }
        igEndTable();
    }
    ui_area_end();
}
