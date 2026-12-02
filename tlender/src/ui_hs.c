// Hard surface UI: Adjust Last Operation (bottom left of the 3D view, F9), the snapping popover (the magnet in the 3D view's header), the Loop Cut / Knife / snap previews and
// the menus (Mesh, Edge, context; Ctrl+V / Ctrl+F / Alt+E / P / Shift+G popups).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_hs.h"
#include "app_merge.h"
#include "app_meshtool.h"
#include "app_mrcut.h"
#include "modifier_types.h"
#include "icons.h"
#include "modeling_icons.h"
#include "ui.h"

// ---------------------------------------------------------------------------
// Adjust Last Operation
// ---------------------------------------------------------------------------


// Quad Chamfer (MR-D) in the Bevel's and the Rebevel's panels: only quads; Curvature = 1 - flat (the profile is then
// shown as the Tension)
static void quad_widgets(BevelParams* p, bool* changed, bool* done) {
    if (ui_prop_check(TR("Quad Chamfer (só quads)"), &p->quad)) *changed = *done = true;
    ui_tooltip(TR("Como o Quad Chamfer do 3ds Max: o chanfro e os cantos só com quads (cantos de 3 arestas em grade), "
                  "bom para subdivisão"), -1);
    float curv = 1.0f - p->flat;
    if (ui_prop_float(TR("Curvatura"), &curv, 0.005f, 0.0f, 1.0f, "%.3f")) {
        p->flat = 1.0f - clampf(curv, 0.0f, 1.0f);
        *changed = true;
    }
    *done |= ui_prop_edited();
}

static void redo_widgets(App* app, HsCall* c, bool* changed, bool* done) {
    switch (c->op) {
    case HSOP_BEVEL: {
        BevelParams* p = &c->p.bevel;
        static const char* types[5] = { N_("Deslocamento"), N_("Largura"), N_("Profundidade"), N_("Porcentagem"), N_("Absoluto") };
        const char* tn[5];
        for (int i = 0; i < 5; i++) tn[i] = TR(types[i]);
        *changed |= ui_prop_combo(TR("Tipo de largura"), &p->offset_type, tn, 5);
        *done |= ui_prop_edited();
        if (p->offset_type == BEVEL_PERCENT) {
            ui_next_limits(UI_HARD_RANGE); // a percentage
            *changed |= ui_prop_float(TR("Porcentagem"), &p->offset_pct, 0.1f, 0.0f, 100.0f, "%.2f%%");
        }
        else *changed |= ui_prop_float(TR("Largura"), &p->offset, 0.001f, 0.0f, 1e6f, "%.4f m");
        *done |= ui_prop_edited();
        *changed |= ui_prop_int(TR("Segmentos"), &p->segments, 0.1f, 1, 1000, "%d");
        *done |= ui_prop_edited();
        *changed |= ui_prop_float(TR("Perfil"), &p->profile, 0.005f, 0.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        int aff = p->vertices ? 1 : 0;
        const char* aff_n[2] = { TR("Arestas"), TR("Vértices") };
        if (ui_prop_combo(TR("Afetar"), &aff, aff_n, 2)) p->vertices = aff == 1, *changed = *done = true;
        if (ui_prop_check(TR("Limitar sobreposição"), &p->clamp_overlap)) *changed = *done = true;
        if (ui_prop_check(TR("Deslizar no loop"), &p->loop_slide)) *changed = *done = true;
        if (ui_prop_check(TR("Marcar seams"), &p->mark_seam)) *changed = *done = true;
        if (ui_prop_check(TR("Marcar arestas vivas"), &p->mark_sharp)) *changed = *done = true;
        if (ui_prop_check(TR("Endurecer normais"), &p->harden_normals)) *changed = *done = true;
        static const char* fs[4] = { N_("Nenhuma"), N_("Novas"), N_("Afetadas"), N_("Todas") };
        const char* fsn[4];
        for (int i = 0; i < 4; i++) fsn[i] = TR(fs[i]);
        *changed |= ui_prop_combo(TR("Força das faces"), &p->face_strength, fsn, 4);
        *done |= ui_prop_edited();
        ui_next_limits(UI_HARD_RANGE); // a material slot
        *changed |= ui_prop_int(TR("Slot de material"), &p->material, 0.05f, -1, 127, "%d");
        *done |= ui_prop_edited();
        quad_widgets(p, changed, done);
        break;
    }
    case HSOP_REBEVEL: { // MR-D: the bevel made again (chamfer <-> fillet, a new width)
        BevelParams* p = &c->p.bevel;
        *changed |= ui_prop_float(TR("Largura"), &p->offset, 0.001f, 0.0f, 1e6f, "%.4f m");
        *done |= ui_prop_edited();
        *changed |= ui_prop_int(TR("Segmentos"), &p->segments, 0.1f, 1, 1000, "%d");
        *done |= ui_prop_edited();
        *changed |= ui_prop_float(p->quad ? TR("Tensão") : TR("Perfil"), &p->profile, 0.005f, 0.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Limitar sobreposição"), &p->clamp_overlap)) *changed = *done = true;
        if (ui_prop_check(TR("Endurecer normais"), &p->harden_normals)) *changed = *done = true;
        quad_widgets(p, changed, done);
        break;
    }
    case HSOP_INSET: {
        InsetParams* p = &c->p.inset;
        *changed |= ui_prop_float(TR("Espessura"), &p->thickness, 0.001f, 0.0f, 1e6f, "%.4f m");
        *done |= ui_prop_edited();
        *changed |= ui_prop_float(TR("Profundidade"), &p->depth, 0.001f, -1e6f, 1e6f, "%.4f m");
        *done |= ui_prop_edited();
        bool* checks[] = { &p->use_boundary, &p->use_even_offset, &p->use_relative_offset, &p->use_edge_rail, &p->use_outset,
                           &p->use_select_inset, &p->use_individual, &p->use_interpolate };
        static const char* names[] = { N_("Borda"), N_("Espessura uniforme"), N_("Espessura relativa"), N_("Trilho nas arestas"),
                                       N_("Para fora"), N_("Selecionar o novo anel"), N_("Individual"), N_("Interpolar") };
        for (int i = 0; i < 8; i++)
            if (ui_prop_check(TR(names[i]), checks[i])) *changed = *done = true;
        break;
    }
    case HSOP_LOOPCUT: {
        LoopCutParams* p = &c->p.loopcut.lp;
        *changed |= ui_prop_int(TR("Número de cortes"), &p->cuts, 0.05f, 1, 1000, "%d");
        *done |= ui_prop_edited();
        *changed |= ui_prop_float(TR("Suavidade"), &p->smoothness, 0.005f, -4.0f, 4.0f, "%.3f");
        *done |= ui_prop_edited();
        if (p->cuts == 1) {
            *changed |= ui_prop_float(TR("Deslizar"), &p->slide, 0.005f, -1.0f, 1.0f, "%.3f");
            *done |= ui_prop_edited();
            if (ui_prop_check(TR("Uniforme"), &p->even)) *changed = *done = true;
            if (ui_prop_check(TR("Inverter"), &p->flip)) *changed = *done = true;
        }
        break;
    }
    case HSOP_BRIDGE: {
        BridgeParams* p = &c->p.bridge;
        *changed |= ui_prop_int(TR("Número de cortes"), &p->cuts, 0.05f, 0, 1000, "%d");
        *done |= ui_prop_edited();
        *changed |= ui_prop_int(TR("Torção"), &p->twist, 0.05f, -1000, 1000, "%d");
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Juntar"), &p->merge)) *changed = *done = true;
        if (p->merge) {
            *changed |= ui_prop_float(TR("Fator da junção"), &p->merge_factor, 0.005f, 0.0f, 1.0f, "%.3f");
            *done |= ui_prop_edited();
        }
        break;
    }
    case HSOP_GRID_FILL:
        *changed |= ui_prop_int(TR("Colunas"), &c->p.grid.span, 0.05f, 0, 1000, "%d");
        *done |= ui_prop_edited();
        *changed |= ui_prop_int(TR("Deslocamento"), &c->p.grid.offset, 0.05f, -1000, 1000, "%d");
        *done |= ui_prop_edited();
        break;
    case HSOP_SUBDIVIDE:
        *changed |= ui_prop_int(TR("Número de cortes"), &c->p.subdiv.cuts, 0.05f, 1, 100, "%d");
        *done |= ui_prop_edited();
        *changed |= ui_prop_float(TR("Suavidade"), &c->p.subdiv.smooth, 0.005f, 0.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        break;
    case HSOP_RING_CONNECT:
        *changed |= ui_prop_int(TR("Número de cortes"), &c->p.ring.cuts, 0.05f, 1, 100, "%d");
        *done |= ui_prop_edited();
        break;
    case HSOP_SPIN: {
        *changed |= ui_prop_int(TR("Passos"), &c->p.spin.steps, 0.05f, 1, 1000, "%d");
        *done |= ui_prop_edited();
        float deg = TL_RAD2DEG(c->p.spin.angle);
        if (ui_prop_float(TR("Ângulo"), &deg, 0.5f, -3600.0f, 3600.0f, "%.1f°")) c->p.spin.angle = TL_DEG2RAD(deg), *changed = true;
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Só cópias"), &c->p.spin.dupli)) *changed = *done = true;
        break;
    }
    case HSOP_POKE:
        *changed |= ui_prop_float(TR("Deslocamento"), &c->p.poke.offset, 0.001f, -1e6f, 1e6f, "%.4f m");
        *done |= ui_prop_edited();
        break;
    case HSOP_EXTRUDE_NORMALS:
    case HSOP_EXTRUDE_INDIV:
    case HSOP_SHRINK_FATTEN:
        *changed |= ui_prop_float(TR("Deslocamento"), &c->p.shrink.value, 0.001f, -1e6f, 1e6f, "%.4f m");
        *done |= ui_prop_edited();
        if (c->op != HSOP_EXTRUDE_INDIV && ui_prop_check(TR("Espessura uniforme"), &c->p.shrink.even)) *changed = *done = true;
        break;
    case HSOP_CREASE:
    case HSOP_BWEIGHT:
        *changed |= ui_prop_float(TR("Fator"), &c->p.edge.value, 0.005f, -1.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Somar ao valor de cada aresta"), &c->p.edge.relative)) *changed = *done = true;
        break;
    case HSOP_TRIS_TO_QUADS: {
        float a = TL_RAD2DEG(c->p.tq.face), b = TL_RAD2DEG(c->p.tq.shape);
        if (ui_prop_float(TR("Limite das faces"), &a, 0.5f, 0.0f, 180.0f, "%.1f°")) c->p.tq.face = TL_DEG2RAD(a), *changed = true;
        *done |= ui_prop_edited();
        if (ui_prop_float(TR("Limite da forma"), &b, 0.5f, 0.0f, 180.0f, "%.1f°")) c->p.tq.shape = TL_DEG2RAD(b), *changed = true;
        *done |= ui_prop_edited();
        break;
    }
    case HSOP_DISSOLVE_LIMITED: {
        float a = TL_RAD2DEG(c->p.limited.angle);
        if (ui_prop_float(TR("Ângulo máximo"), &a, 0.2f, 0.0f, 180.0f, "%.1f°")) c->p.limited.angle = TL_DEG2RAD(a), *changed = true;
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Dissolver bordas"), &c->p.limited.boundaries)) *changed = *done = true;
        break;
    }
    case HSOP_DISSOLVE_EDGES:
    case HSOP_DISSOLVE_FACES:
        if (ui_prop_check(TR("Dissolver vértices"), &c->p.dissolve.use_verts)) *changed = *done = true;
        break;
    case HSOP_LT_CIRCLE:
        *changed |= ui_prop_float(TR("Influência"), &c->p.lt.influence, 0.005f, 0.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        *changed |= ui_prop_float(TR("Raio (0: ajustado)"), &c->p.lt.radius, 0.005f, 0.0f, 1e6f, "%.4f m");
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Regular"), &c->p.lt.regular)) *changed = *done = true;
        if (ui_prop_check(TR("Achatar"), &c->p.lt.flatten)) *changed = *done = true;
        break;
    case HSOP_LT_RELAX:
        *changed |= ui_prop_int(TR("Iterações"), &c->p.lt.iterations, 0.05f, 1, 100, "%d");
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Regular"), &c->p.lt.regular)) *changed = *done = true;
        break;
    case HSOP_LT_SPACE:
    case HSOP_LT_FLATTEN:
        *changed |= ui_prop_float(TR("Influência"), &c->p.lt.influence, 0.005f, 0.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        break;
    case HSOP_EDGE_FLOW:
        *changed |= ui_prop_float(TR("Tensão"), &c->p.flow.tension, 1.0f, -500.0f, 500.0f, "%.0f");
        *done |= ui_prop_edited();
        *changed |= ui_prop_int(TR("Iterações"), &c->p.flow.iterations, 0.05f, 1, 32, "%d");
        *done |= ui_prop_edited();
        break;
    case HSOP_EDGE_SLIDE:
        *changed |= ui_prop_float(TR("Fator"), &c->p.slide.factor, 0.005f, -1.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Uniforme"), &c->p.slide.even)) *changed = *done = true;
        if (ui_prop_check(TR("Inverter"), &c->p.slide.flip)) *changed = *done = true;
        break;
    case HSOP_VERT_SLIDE:
        *changed |= ui_prop_float(TR("Fator"), &c->p.vslide.factor, 0.005f, -1.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        break;
    case HSOP_NORMALS:
        if (ui_prop_check(TR("Para dentro"), &c->p.normals.inside)) *changed = *done = true;
        break;
    case HSOP_OFFSET_LOOP:
        *changed |= ui_prop_float(TR("Fator"), &c->p.offset.factor, 0.005f, 0.001f, 0.999f, "%.3f");
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Fechar as pontas"), &c->p.offset.cap)) *changed = *done = true;
        break;
    case HSOP_SMOOTH:
        *changed |= ui_prop_float(TR("Suavização"), &c->p.vxf.value, 0.005f, -10.0f, 10.0f, "%.3f");
        *done |= ui_prop_edited();
        *changed |= ui_prop_int(TR("Repetir"), &c->p.vxf.repeat, 0.05f, 1, 1000, "%d");
        *done |= ui_prop_edited();
        if (ui_prop_check(TR("Eixo X"), &c->p.vxf.axis[0])) *changed = *done = true;
        if (ui_prop_check(TR("Eixo Y"), &c->p.vxf.axis[1])) *changed = *done = true;
        if (ui_prop_check(TR("Eixo Z"), &c->p.vxf.axis[2])) *changed = *done = true;
        break;
    case HSOP_RANDOMIZE: {
        *changed |= ui_prop_float(TR("Quantidade"), &c->p.vxf.value, 0.001f, -1e6f, 1e6f, "%.4f m");
        *done |= ui_prop_edited();
        *changed |= ui_prop_float(TR("Uniforme"), &c->p.vxf.uniform, 0.005f, 0.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        *changed |= ui_prop_float(TR("Normal"), &c->p.vxf.normal, 0.005f, 0.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        int seed = (int)c->p.vxf.seed;
        if (ui_prop_int(TR("Semente"), &seed, 0.1f, 0, 10000, "%d")) c->p.vxf.seed = (uint32_t)seed, *changed = true;
        *done |= ui_prop_edited();
        break;
    }
    case HSOP_PUSH_PULL:
        *changed |= ui_prop_float(TR("Distância"), &c->p.vxf.value, 0.001f, -1e6f, 1e6f, "%.4f m");
        *done |= ui_prop_edited();
        break;
    case HSOP_TO_SPHERE:
        *changed |= ui_prop_float(TR("Fator"), &c->p.vxf.value, 0.005f, 0.0f, 1.0f, "%.3f");
        *done |= ui_prop_edited();
        break;
    case HSOP_SHEAR:
        *changed |= ui_prop_float(TR("Fator"), &c->p.vxf.value, 0.005f, -1e6f, 1e6f, "%.3f");
        *done |= ui_prop_edited();
        break;
    default:
        if (!app_mrcut_redo_widgets(app, c, changed, done)) igTextDisabled("%s", TR("Sem ajustes"));
        break;
    }
    (void)app;
}

static void draw_redo_panel(App* app) {
    HsState* h = app->hs;
    if (!h || !app_hs_last_valid(app)) return;
    View3D* v = &app->view;
    float sc = app->ui_scale;
    igSetNextWindowBgAlpha(0.92f);
    igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 5.0f * sc);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing;
    float w = 290.0f * sc;
    igSetNextWindowSizeConstraints(V2(w, 0), V2(w, v->h * 0.8f), NULL, NULL);
    // anchored at the bottom left: the window's height from the last frame
    static float last_h = 30.0f;
    if (ui_overlay_begin("hs_redo", ui_toolbar_dock_x(), // right of the tool shelves, as Blender's HUD
                                     v->y + v->h - last_h - 8.0f * sc, flags)) {
        char head[128];
        snprintf(head, sizeof head, "%s %s##hsredo", h->redo_open ? "v" : ">", TR(hs_op_label(h->last.op)));
        if (igSelectable_Bool(head, false, 0, V2(0, 0))) h->redo_open = !h->redo_open;
        ui_tooltip(TR("Ajustar última operação: mude os valores e a operação é refeita na hora"), KM_MESH_REDO_PANEL);
        if (h->redo_open) {
            bool changed = false, done = false;
            HsCall c = h->last;
            redo_widgets(app, &c, &changed, &done);
            if (changed || done) {
                h->last = c;
                // a widget dragged: redo live; released or toggled: also the undo step
                app_hs_redo(app, done || !igIsAnyItemActive());
            }
        }
        last_h = igGetWindowHeight();
    }
    ui_overlay_end();
    igPopStyleVar(1);
}

// ---------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------

static bool project(App* app, vec3 local, float* x, float* y) {
    Object* o = app_mode_object(app);
    vec3 w = o ? mat4_mul_point(object_matrix(o), local) : local;
    return view3d_project(&app->view, w, x, y);
}

static void draw_previews(App* app, ImDrawList* dl) {
    HsState* h = app->hs;
    float sc = app->ui_scale;
    Mesh* m = app_edit_mesh(app);
    if (!h) return;
    // Loop Cut: the cut lines across the ring's quads, in yellow
    if (m && (h->modal == HSM_LOOPCUT || (h->modal == HSM_NONE && app->mesh_tool == MTOOL_LOOPCUT)) && h->ring_count && h->topo.le) {
        const MeshTopo* t = &h->topo;
        int cuts = h->loopcut_cuts;
        ImU32 col = COL32(255, 220, 40, 255);
        for (uint32_t i = 0; i < h->ring_count; i++) {
            uint32_t e = h->ring[i];
            if (e >= m->edge_count) continue;
            for (uint32_t k = 0; k < mt_ecount(t, e); k++) {
                uint32_t l = mt_eloop(t, e, k), f = t->lf[l];
                if (m->face_size[f] != 4) continue;
                uint32_t l2 = mt_lnext(t, mt_lnext(t, l));
                uint32_t e2 = t->le[l2];
                bool in = false;
                for (uint32_t j = 0; j < h->ring_count && !in; j++) in = h->ring[j] == e2;
                if (!in || e2 < e) continue; // each quad once
                vec3 a0 = m->co[mt_lv(t, l)], a1 = m->co[mt_lv(t, mt_lnext(t, l))];
                vec3 b0 = m->co[mt_lv(t, mt_lnext(t, l2))], b1 = m->co[mt_lv(t, l2)];
                for (int c = 1; c <= cuts; c++) {
                    float tt = (float)c / (float)(cuts + 1);
                    vec3 p = v3_add(a0, v3_scale(v3_sub(a1, a0), tt)), q = v3_add(b0, v3_scale(v3_sub(b1, b0), tt));
                    float px, py, qx, qy;
                    if (project(app, p, &px, &py) && project(app, q, &qx, &qy))
                        ImDrawList_AddLine(dl, V2(px, py), V2(qx, qy), col, 2.0f * sc);
                }
            }
        }
    }
    // Knife: the points, the segments and the one under the mouse (vertex green, edge middle cyan, edge red, face)
    if (m && h->modal == HSM_KNIFE) {
        ImU32 line = COL32(80, 255, 80, 255), pt = COL32(255, 255, 255, 255);
        float lx = 0, ly = 0;
        bool have = false;
        for (int i = 0; i < h->kcount; i++) {
            float x, y;
            if (!project(app, h->kpts[i].co, &x, &y)) continue;
            if (have) ImDrawList_AddLine(dl, V2(lx, ly), V2(x, y), line, 2.0f * sc);
            ImDrawList_AddCircleFilled(dl, V2(x, y), 3.5f * sc, pt, 12);
            lx = x;
            ly = y;
            have = true;
        }
        if (h->khover_ok) {
            float x, y;
            if (project(app, h->khover.co, &x, &y)) {
                if (have) ImDrawList_AddLine(dl, V2(lx, ly), V2(x, y), COL32(80, 255, 80, 140), 1.5f * sc);
                ImU32 c = h->khover.kind == KNIFE_HIT_VERT ? COL32(60, 255, 60, 255)
                          : h->khover.kind == KNIFE_HIT_EDGE ? (h->kmid ? COL32(60, 220, 255, 255) : COL32(255, 70, 70, 255))
                                                             : COL32(255, 255, 255, 200);
                ImDrawList_AddCircle(dl, V2(x, y), 6.0f * sc, c, 16, 2.0f * sc);
            }
        }
    }
    // Snapping target during a move
    if (h->snap_shown && app->view.modal == MODAL_GRAB) {
        float x, y;
        if (view3d_project(&app->view, h->snap_hit.co, &x, &y)) {
            ImU32 c = COL32(255, 160, 40, 255);
            ImDrawList_AddCircle(dl, V2(x, y), 7.0f * sc, c, 20, 2.0f * sc);
            ImDrawList_AddCircleFilled(dl, V2(x, y), 2.5f * sc, c, 10);
        }
    }
}

// ---------------------------------------------------------------------------
// Menus
// ---------------------------------------------------------------------------

// Every operator shows its own icon (modeling_icons.c), whatever the caller passed.
static void op_item(App* app, IconId icon, int op, int action) {
    IconId own = icon_hs_op(op);
    if (ui_menu_item(own != ICON_NONE ? own : icon, TR(hs_op_label(op)), action, false, true)) app_hs_simple(app, op);
}

static void modal_item(App* app, IconId icon, const char* label, int modal, int action) {
    if (ui_menu_item(icon, TR(label), action, false, true)) app_hs_modal_begin(app, modal);
}

static void extrude_items(App* app) {
    op_item(app, ICON_TOOL_EXTRUDE, HSOP_EXTRUDE_NORMALS, -1);
    op_item(app, ICON_TOOL_EXTRUDE, HSOP_EXTRUDE_INDIV, -1);
}

static void dissolve_items(App* app) {
    op_item(app, ICON_HS_DISSOLVE, HSOP_DISSOLVE_VERTS, -1);
    op_item(app, ICON_HS_DISSOLVE, HSOP_DISSOLVE_EDGES, -1);
    op_item(app, ICON_HS_DISSOLVE, HSOP_DISSOLVE_FACES, -1);
    op_item(app, ICON_HS_DISSOLVE, HSOP_DISSOLVE_LIMITED, -1);
}

static void separate_items(App* app) {
    if (ui_menu_item(ICON_MT_SEP_SELECTED, TR("Seleção"), -1, false, true)) app_hs_separate(app, SEPARATE_SELECTED);
    if (ui_menu_item(ICON_MT_SEP_MATERIAL, TR("Por material"), -1, false, true)) app_hs_separate(app, SEPARATE_MATERIAL);
    if (ui_menu_item(ICON_MT_SEP_LOOSE, TR("Por partes soltas"), -1, false, true)) app_hs_separate(app, SEPARATE_LOOSE);
}

void ui_hs_select_items(App* app) {
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    if (ui_menu_item(ICON_MT_SEL_MORE, TR("Aumentar seleção"), KM_MESH_SELECT_MORE, false, true)) mesh_select_grow(m, true);
    if (ui_menu_item(ICON_MT_SEL_LESS, TR("Diminuir seleção"), KM_MESH_SELECT_LESS, false, true)) mesh_select_shrink(m, true);
    if (ui_menu_item(ICON_MT_SEL_LINKED, TR("Selecionar ligados"), KM_SELECT_LINKED, false, true)) app_select_linked(app, false, false);
    if (ui_menu_item(ICON_MT_SEL_SHARP, TR("Selecionar arestas vivas"), -1, false, true)) mesh_select_sharp_edges(m, TL_DEG2RAD(30.0f));
    if (ui_menu_item(ICON_MT_SEL_FLAT, TR("Faces planas ligadas"), -1, false, true)) mesh_select_linked_flat(m, TL_DEG2RAD(1.0f));
    if (ui_menu_item(ICON_MT_SEL_CHECKER, TR("Desmarcar alternados"), -1, false, true)) mesh_select_checker(m, app->select_mode, 1, 1, 0);
}

static void similar_items(App* app) {
    Mesh* m = app_edit_mesh(app);
    if (!m) return;
    if (app->select_mode == SELECT_FACE) {
        static const char* n[] = { N_("Normal"), N_("Área"), N_("Perímetro"), N_("Coplanar"), N_("Número de lados"),
                                   N_("Material"), N_("Suave") };
        for (int i = 0; i < 7; i++)
            if (ui_menu_item(ICON_FACE_SEL, TR(n[i]), -1, false, true)) mesh_select_similar(m, SELECT_FACE, SIMILAR_NORMAL + i, 0.01f);
    } else if (app->select_mode == SELECT_EDGE) {
        static const char* n[] = { N_("Comprimento"), N_("Direção"), N_("Número de faces"), N_("Seam"), N_("Aresta viva"),
                                   N_("Crease"), N_("Peso de bevel") };
        for (int i = 0; i < 7; i++)
            if (ui_menu_item(ICON_EDGE_SEL, TR(n[i]), -1, false, true)) mesh_select_similar(m, SELECT_EDGE, SIMILAR_LENGTH + i, 0.01f);
    } else {
        static const char* n[] = { N_("Normal"), N_("Número de arestas"), N_("Número de faces") };
        for (int i = 0; i < 3; i++)
            if (ui_menu_item(ICON_VERTEX_SEL, TR(n[i]), -1, false, true))
                mesh_select_similar(m, SELECT_VERTEX, SIMILAR_VERT_NORMAL + i, 0.01f);
    }
}

void ui_hs_similar_menu(App* app) {
    if (ui_begin_menu(ICON_MT_SEL_SIMILAR, TR("Selecionar semelhantes"), app_edit_mesh(app) != NULL)) {
        similar_items(app);
        ui_end_menu();
    }
}

// Mesh > Normals (Blender's order; Alt+N opens it too)
static void normals_items(App* app) {
    op_item(app, ICON_FACE_SEL, HSOP_FLIP, -1);
    if (ui_menu_item(ICON_MT_RECALC_OUT, TR("Recalcular normais para fora"), KM_MESH_NORMALS, false, true)) app_hs_recalc_normals(app, false);
    if (ui_menu_item(ICON_MT_RECALC_IN, TR("Recalcular normais para dentro"), KM_MESH_NORMALS_INSIDE, false, true))
        app_hs_recalc_normals(app, true);
}

static void ui_hs_normals_menu(App* app) {
    if (ui_begin_menu(ICON_MT_NORMALS, TR("Normais"), true)) {
        normals_items(app);
        ui_end_menu();
    }
}

static void looptools_items(App* app) {
    op_item(app, ICON_HS_CIRCLE, HSOP_LT_CIRCLE, -1);
    op_item(app, ICON_LOOP, HSOP_LT_RELAX, -1);
    op_item(app, ICON_LOOP, HSOP_LT_SPACE, -1);
    op_item(app, ICON_LOOP, HSOP_LT_FLATTEN, -1);
    op_item(app, ICON_LOOP, HSOP_EDGE_FLOW, -1);
}

// MR-D: chamfers (Unbevel, Chamfer <-> Fillet, Rebevel) and Press Pull
static void chamfer_items(App* app) {
    if (ui_menu_item(ICON_MT_PRESS_PULL, TR("Press Pull"), KM_MESH_PRESS_PULL, false, true)) app_hs_press_pull(app, false);
    ui_tooltip(TR("Muda pela seleção: faces = extrudar pela normal, arestas = filete, vértices = chanfro de vértice"), -1);
    if (ui_menu_item(ICON_MT_UNBEVEL, TR("Desfazer bevel (Unchamfer)"), KM_MESH_UNBEVEL, false, true)) app_hs_unbevel(app);
    ui_tooltip(TR("Selecione as faces de um chanfro ou bevel: voltam à aresta viva"), -1);
    if (ui_menu_item(ICON_MT_FILLET, TR("Chanfro <-> filete"), -1, false, true)) app_hs_chamfer_fillet(app);
    ui_tooltip(TR("Um chanfro reto vira filete arredondado (os segmentos do Bevel, ou 3), um filete vira chanfro"), -1);
    if (ui_menu_item(ICON_MT_FILLET, TR("Mudar bevel (largura)"), KM_MESH_REBEVEL, false, true)) app_hs_rebevel_begin(app, false);
    ui_tooltip(TR("Arraste para mudar a largura de um bevel já feito; a roda muda os segmentos"), -1);
}

void ui_hs_edge_menu_items(App* app) {
    igSeparator();
    modal_item(app, ICON_HS_BEVEL, N_("Bevel das arestas"), HSM_BEVEL, KM_MESH_BEVEL);
    chamfer_items(app);
    modal_item(app, ICON_HS_LOOPCUT, N_("Loop Cut e deslizar"), HSM_LOOPCUT, KM_MESH_LOOPCUT);
    op_item(app, ICON_HS_BRIDGE, HSOP_BRIDGE, -1);
    op_item(app, ICON_HS_SUBDIV, HSOP_SUBDIVIDE, -1);
    op_item(app, ICON_HS_LOOPCUT, HSOP_RING_CONNECT, -1);
    modal_item(app, ICON_HS_SLIDE, N_("Deslizar arestas"), HSM_EDGE_SLIDE, -1);
    modal_item(app, ICON_HS_CREASE, N_("Crease das arestas"), HSM_CREASE, KM_MESH_CREASE);
    modal_item(app, ICON_MT_BEVEL_WEIGHT, N_("Peso de bevel das arestas"), HSM_BWEIGHT, KM_MESH_BWEIGHT);
    op_item(app, ICON_LOOP, HSOP_EDGE_FLOW, -1);
}

void ui_hs_mesh_menu(App* app) {
    if (!app_edit_mesh(app)) return;
    if (ui_begin_menu(ICON_HS_BEVEL, TR("Hard surface"), true)) {
        modal_item(app, ICON_HS_BEVEL, N_("Bevel"), HSM_BEVEL, KM_MESH_BEVEL);
        modal_item(app, ICON_MT_BEVEL_VERTS, N_("Bevel dos vértices"), HSM_BEVEL, KM_MESH_BEVEL_VERTS);
        chamfer_items(app);
        modal_item(app, ICON_HS_INSET, N_("Inset"), HSM_INSET, KM_MESH_INSET);
        modal_item(app, ICON_HS_LOOPCUT, N_("Loop Cut e deslizar"), HSM_LOOPCUT, KM_MESH_LOOPCUT);
        modal_item(app, ICON_HS_KNIFE, N_("Faca"), HSM_KNIFE, KM_MESH_KNIFE);
        igSeparator();
        if (ui_begin_menu(ICON_TOOL_EXTRUDE, TR("Extrudar"), true)) {
            extrude_items(app);
            ui_end_menu();
        }
        modal_item(app, ICON_HS_SHRINK, N_("Encolher / inflar"), HSM_SHRINK, KM_MESH_SHRINK_FATTEN);
        op_item(app, ICON_HS_BRIDGE, HSOP_BRIDGE, -1);
        op_item(app, ICON_FACE_SEL, HSOP_FILL, KM_MESH_FILL);
        op_item(app, ICON_HS_GRIDFILL, HSOP_GRID_FILL, -1);
        op_item(app, ICON_HS_SPIN, HSOP_SPIN, -1);
        op_item(app, ICON_HS_POKE, HSOP_POKE, -1);
        op_item(app, ICON_HS_SUBDIV, HSOP_SUBDIVIDE, -1);
        op_item(app, ICON_FACE_SEL, HSOP_TRIANGULATE, KM_MESH_TRIANGULATE);
        op_item(app, ICON_FACE_SEL, HSOP_TRIS_TO_QUADS, KM_MESH_TRIS_TO_QUADS);
        op_item(app, ICON_VERTEX_SEL, HSOP_CONNECT, KM_MESH_CONNECT);
        if (ui_menu_item(ICON_HS_RIP, TR("Rasgar (Rip)"), KM_MESH_RIP, false, true)) {
            ImGuiIO* io = igGetIO_Nil();
            app_hs_rip(app, io->MousePos.x, io->MousePos.y);
        }
        op_item(app, ICON_FACE_SEL, HSOP_SPLIT, KM_MESH_SPLIT);
        op_item(app, ICON_DUPLICATE, HSOP_DUPLICATE, KM_EDIT_DUPLICATE);
        if (ui_begin_menu(ICON_MT_SEP_SELECTED, TR("Separar"), true)) {
            separate_items(app);
            ui_end_menu();
        }
        if (ui_begin_menu(ICON_HS_DISSOLVE, TR("Dissolver"), true)) {
            dissolve_items(app);
            ui_end_menu();
        }
        if (ui_begin_menu(ICON_HS_CIRCLE, TR("LoopTools"), true)) {
            looptools_items(app);
            ui_end_menu();
        }
        igSeparator();
        if (ui_begin_menu(ICON_TOOL_SELECT, TR("Selecionar"), true)) {
            ui_hs_select_items(app);
            if (ui_begin_menu(ICON_MT_SEL_SIMILAR, TR("Selecionar semelhantes"), true)) {
                similar_items(app);
                ui_end_menu();
            }
            ui_end_menu();
        }
        ui_end_menu();
    }
    ui_hs_normals_menu(app); // Mesh > Normals, as in Blender (not under Hard surface)
}

void ui_hs_context_items(App* app) {
    if (!app_edit_mesh(app)) return;
    igSeparator();
    modal_item(app, ICON_HS_BEVEL, N_("Bevel"), HSM_BEVEL, KM_MESH_BEVEL);
    modal_item(app, ICON_HS_INSET, N_("Inset"), HSM_INSET, KM_MESH_INSET);
    modal_item(app, ICON_HS_LOOPCUT, N_("Loop Cut e deslizar"), HSM_LOOPCUT, KM_MESH_LOOPCUT);
    modal_item(app, ICON_HS_KNIFE, N_("Faca"), HSM_KNIFE, KM_MESH_KNIFE);
    op_item(app, ICON_HS_BRIDGE, HSOP_BRIDGE, -1);
    op_item(app, ICON_HS_SUBDIV, HSOP_SUBDIVIDE, -1);
    if (ui_begin_menu(ICON_HS_DISSOLVE, TR("Dissolver"), true)) {
        dissolve_items(app);
        igEndMenu();
    }
}

void ui_hs_vertex_items(App* app) {
    if (!app_edit_mesh(app)) return;
    op_item(app, ICON_VERTEX_SEL, HSOP_CONNECT, KM_MESH_CONNECT);
    modal_item(app, ICON_MT_BEVEL_VERTS, N_("Bevel dos vértices"), HSM_BEVEL, KM_MESH_BEVEL_VERTS);
    op_item(app, ICON_HS_DISSOLVE, HSOP_DISSOLVE_VERTS, -1);
    op_item(app, ICON_FACE_SEL, HSOP_SPLIT, KM_MESH_SPLIT);
}

void ui_hs_face_items(App* app) {
    if (!app_edit_mesh(app)) return;
    extrude_items(app);
    modal_item(app, ICON_HS_INSET, N_("Inset"), HSM_INSET, KM_MESH_INSET);
    op_item(app, ICON_HS_POKE, HSOP_POKE, -1);
    op_item(app, ICON_FACE_SEL, HSOP_TRIANGULATE, KM_MESH_TRIANGULATE);
    op_item(app, ICON_FACE_SEL, HSOP_TRIS_TO_QUADS, KM_MESH_TRIS_TO_QUADS);
    op_item(app, ICON_HS_GRIDFILL, HSOP_GRID_FILL, -1);
    op_item(app, ICON_HS_DISSOLVE, HSOP_DISSOLVE_FACES, -1);
}

// The popups the shortcuts open (Ctrl+V, Ctrl+F, Alt+E, P, Shift+G).
static void popups(App* app) {
    if (!app_edit_mesh(app)) return;
    ImGuiIO* io = igGetIO_Nil();
    bool keys = !io->WantTextInput && !ui_menu_open() && app->view.modal == MODAL_NONE && !app_hs_modal_active(app) &&
                view3d_contains(&app->view, io->MousePos.x, io->MousePos.y);
    if (keys) {
        if (input_action(app, KM_MESH_VERTEX_MENU)) igOpenPopup_Str("hs_vertex_menu", 0);
        if (input_action(app, KM_MESH_FACE_MENU)) igOpenPopup_Str("hs_face_menu", 0);
        if (input_action(app, KM_MESH_EXTRUDE_MENU)) igOpenPopup_Str("hs_extrude_menu", 0);
        if (input_action(app, KM_MESH_SEPARATE)) igOpenPopup_Str("hs_separate_menu", 0);
        if (input_action(app, KM_MESH_SELECT_SIMILAR)) igOpenPopup_Str("hs_similar_menu", 0);
        if (input_action(app, KM_MESH_NORMALS_MENU)) igOpenPopup_Str("hs_normals_menu", 0);
        if (input_action(app, KM_MESH_PIE)) { // the modeling pie under the mouse while its key is held
            int held = 0;
            for (int k = 0; k < KM_SLOTS && !held; k++) {
                int key = app->prefs.keymap.chord[KM_MESH_PIE][k].key;
                if (key && igIsKeyDown_Nil((ImGuiKey)key)) held = key;
            }
            ui_mesh_pie_open(app, io->MousePos.x, io->MousePos.y, held);
        }
    }
    if (igBeginPopup("hs_vertex_menu", 0)) {
        igSeparatorText(TR("Vértice"));
        ui_hs_vertex_items(app);
        igEndPopup();
    }
    if (igBeginPopup("hs_face_menu", 0)) {
        igSeparatorText(TR("Face"));
        ui_hs_face_items(app);
        igEndPopup();
    }
    if (igBeginPopup("hs_extrude_menu", 0)) {
        igSeparatorText(TR("Extrudar"));
        extrude_items(app);
        igEndPopup();
    }
    if (igBeginPopup("hs_separate_menu", 0)) {
        igSeparatorText(TR("Separar"));
        separate_items(app);
        igEndPopup();
    }
    if (igBeginPopup("hs_similar_menu", 0)) {
        igSeparatorText(TR("Selecionar semelhantes"));
        similar_items(app);
        igEndPopup();
    }
    if (igBeginPopup("hs_normals_menu", 0)) {
        igSeparatorText(TR("Normais"));
        normals_items(app);
        igEndPopup();
    }
}

// ---------------------------------------------------------------------------
// Snapping popover (the magnet in the header)
// ---------------------------------------------------------------------------

void ui_hs_header(App* app, float left, float y, ImGuiWindowFlags flags) {
    float sc = app->ui_scale, h = igGetFrameHeight();
    SnapSettings* s = &app->scene.snap;
    igSetNextWindowBgAlpha(0.88f);
    float w = h * 2.2f + 10.0f * sc;
    View3D* v = &app->view;
    float x = v->x + v->w * 0.5f - w * 0.5f; // in the middle, as Blender's snapping in the header
    if (x < left + 8.0f * sc) x = left + 8.0f * sc; // never over the menus and buttons on the left
    if (ui_overlay_begin("hs_snap", x, y, flags)) {
        if (ui_icon_button_ex("##snapon", ICON_HS_SNAP, s->on, NULL, h, h, icon_size(), 0, g_theme.sel)) s->on = !s->on;
        ui_tooltip(TR("Snapping (encaixe): ligado/desligado; Ctrl durante a transformação inverte"), KM_SNAP_TOGGLE);
        igSameLine(0.0f, 2.0f * sc);
        if (ui_icon_button_ex("##snapmenu", ICON_DROPDOWN, false, NULL, h * 0.9f, h, icon_size(), 0, 0))
            igOpenPopup_Str("hs_snap_pop", 0);
        ui_tooltip(TR("Encaixar em: vértice, aresta, meio da aresta, face, perpendicular, incremento"), -1);
        if (igBeginPopup("hs_snap_pop", 0)) {
            igSeparatorText(TR("Encaixar em"));
            static const char* el[] = { N_("Incremento"), N_("Vértice"), N_("Aresta"), N_("Meio da aresta"), N_("Face"),
                                        N_("Perpendicular") };
            for (int i = 0; i < 6; i++) {
                bool on = (s->elements >> i) & 1;
                if (igCheckbox(TR(el[i]), &on)) s->elements = (uint8_t)(on ? s->elements | (1 << i) : s->elements & ~(1 << i));
            }
            igSeparatorText(TR("Ponto da seleção que encaixa"));
            static const char* tg[] = { N_("Mais próximo"), N_("Centro"), N_("Mediana"), N_("Ativo") };
            for (int i = 0; i < 4; i++)
                if (igRadioButton_Bool(TR(tg[i]), s->target == i)) s->target = (uint8_t)i;
            igSeparator();
            igCheckbox(TR("Alinhar a rotação ao alvo"), &s->align_rot);
            igCheckbox(TR("Ignorar faces de costas"), &s->backface);
            igSetNextItemWidth(120.0f * sc);
            igDragFloat(TR("Passo do incremento"), &s->increment, 0.01f, 0.001f, 100.0f, "%.3f m", 0);
            igEndPopup();
        }
    }
    ui_overlay_end();
}

// ---------------------------------------------------------------------------

void ui_hs_draw_viewport(App* app, ImDrawList* dl, float top, bool active) {
    (void)top; // the modeling tools are in the main toolbar now (edit_toolbar.h, ui_meshtool.c)
    if (!app_edit_mesh(app) && !(app->hs && app->hs->snap_shown)) return;
    draw_previews(app, dl);
    if (!active) return;
    draw_redo_panel(app);
    popups(app);
}
