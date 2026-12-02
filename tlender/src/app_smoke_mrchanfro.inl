// TLENDER_SMOKE=mrchanfro (modeling review MR-D) in the running program, by the functions the interface calls: Quad
// Chamfer on a cube (only quads), Unbevel back to the cube, Chamfer <-> Fillet, Press Pull's action by the selection
// and its faces case, the radial falloff (O) and Twist with the linear one (begun and cancelled), the click action
// center. Ends "mrchanfro: OK" or "mrchanfro: FALHOU"; undo takes everything away.

#include "app_meshtool.h"

static int mrc_non_quads(const Mesh* m) {
    int n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) n += m->face_size[f] != 4;
    return n;
}

static bool mrchanfro_step(App* app, int step) {
    static int bad, base_pos, cube;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_CUBE);
        cube = s->object_count - 1;
        app_set_mode(app, MODE_EDIT);
        Mesh* m = app_edit_mesh(app);
        for (uint32_t v = 0; m && v < m->vert_count; v++) m->vsel[v] = true;
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_BEVEL;
        bevel_params_default(&c.p.bevel);
        c.p.bevel.offset = 0.2f;
        c.p.bevel.segments = 3;
        c.p.bevel.quad = true;
        uint32_t made = app_hs_run(app, &c);
        m = app_edit_mesh(app);
        bool ok = made && m && m->face_count == 150 && mrc_non_quads(m) == 0;
        if (!ok) bad++;
        sm_log("mrchanfro: Quad Chamfer de 3 segmentos no cubo: %u faces, %d não-quads%s", m ? m->face_count : 0,
               m ? mrc_non_quads(m) : -1, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 4) return true; // drawn for a few frames
    if (step == 4) {
        app_hs_unbevel(app);
        Mesh* m = app_edit_mesh(app);
        bool ok = m && m->vert_count == 8 && m->face_count == 6;
        if (!ok) bad++;
        sm_log("mrchanfro: Desfazer bevel: %u vértices, %u faces (o cubo)%s", m ? m->vert_count : 0, m ? m->face_count : 0,
               ok ? "" : "  ERRADO");
        // a chamfer of every edge, then Chamfer -> Fillet and back
        for (uint32_t v = 0; m && v < m->vert_count; v++) m->vsel[v] = true;
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_BEVEL;
        bevel_params_default(&c.p.bevel);
        c.p.bevel.offset = 0.2f;
        app_hs_run(app, &c);
        app_hs_chamfer_fillet(app);
        m = app_edit_mesh(app);
        float w = 0.0f;
        int seg = 0;
        ok = m && mesh_bevel_measure(m, &w, &seg) && seg >= 2 && fabsf(w - 0.2f * sqrtf(2.0f)) < 1e-3f;
        if (!ok) bad++;
        sm_log("mrchanfro: Chanfro -> filete: %d segmentos, largura %.4f%s", seg, w, ok ? "" : "  ERRADO");
        app_hs_chamfer_fillet(app);
        m = app_edit_mesh(app);
        ok = m && mesh_bevel_measure(m, &w, &seg) && seg == 1 && m->face_count == 26;
        if (!ok) bad++;
        sm_log("mrchanfro: Filete -> chanfro: %d segmento, %u faces%s", seg, m ? m->face_count : 0, ok ? "" : "  ERRADO");
        app_hs_unbevel(app);
        return true;
    }
    if (step < 8) return true;
    if (step == 8) {
        // Press Pull: the action follows the select mode; faces extrude along their normal
        Mesh* m = app_edit_mesh(app);
        for (uint32_t v = 0; m && v < m->vert_count; v++) m->vsel[v] = m->co[v].z > 0.0f; // the top face
        int prev = app->select_mode;
        app->select_mode = SELECT_FACE;
        int kf = app_hs_press_pull_kind(app);
        app->select_mode = SELECT_EDGE;
        int ke = app_hs_press_pull_kind(app);
        app->select_mode = SELECT_VERTEX;
        int kv = app_hs_press_pull_kind(app);
        app->select_mode = SELECT_FACE;
        bool ok = kf == PP_FACES && ke == PP_EDGES && kv == PP_VERTS;
        if (!ok) bad++;
        sm_log("mrchanfro: Press Pull pela seleção: faces %d, arestas %d, vértices %d%s", kf, ke, kv, ok ? "" : "  ERRADO");
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_EXTRUDE_NORMALS;
        c.p.shrink.value = 0.5f;
        c.p.shrink.even = true;
        app_hs_run(app, &c);
        m = app_edit_mesh(app);
        float top = -1e30f;
        for (uint32_t v = 0; m && v < m->vert_count; v++) top = fmaxf(top, m->co[v].z);
        ok = m && m->face_count == 10 && fabsf(top - 1.5f) < 1e-4f;
        if (!ok) bad++;
        sm_log("mrchanfro: Press Pull nas faces: %u faces, topo em %.3f%s", m ? m->face_count : 0, top, ok ? "" : "  ERRADO");
        app->select_mode = prev;
        return true;
    }
    if (step < 12) return true;
    if (step == 12) {
        // the radial falloff (O) reaches the vertices near the selection; Twist with the linear one, then cancelled
        MeshToolState* mt = app_mts(app);
        Mesh* m = app_edit_mesh(app);
        for (uint32_t v = 0; m && v < m->vert_count; v++) m->vsel[v] = m->co[v].z > 1.4f;
        mt->falloff.type = FALLOFF_NONE;
        app_mtool_toggle_falloff(app);
        mt->falloff.radius = 1.0f;
        XformCtx c = app_xform_ctx(app);
        bool ok = c.falloff && c.falloff->type == FALLOFF_RADIAL;
        float* w = m ? malloc(sizeof *w * m->vert_count) : NULL;
        uint32_t reach = w && c.falloff ? xform_falloff_weights(c.falloff, m, object_matrix(&s->objects[cube]), w) : 0;
        ok = ok && reach == 8; // the top 4 and the 4 at z = 1 (0.5 m away)
        free(w);
        if (!ok) bad++;
        sm_log("mrchanfro: falloff radial (O): %u vértices alcançados%s", reach, ok ? "" : "  ERRADO");
        app_mtool_toggle_falloff(app);
        for (uint32_t v = 0; m && v < m->vert_count; v++) m->vsel[v] = true;
        vec3 before = m ? m->co[0] : v3(0, 0, 0);
        mt->falloff.start = mt->falloff.end = v3(0, 0, 0);
        bool began = app_mtool_deform_begin(app, true, false);
        ok = began && app->view.modal == MODAL_ROTATE && app->view.axis == AXIS_CUSTOM && fabsf(app->view.custom_axis.z) > 0.99f;
        app_transform_end(app, false);
        m = app_edit_mesh(app);
        ok = ok && m && v3_len(v3_sub(m->co[0], before)) < 1e-6f && app->view.modal == MODAL_NONE;
        if (!ok) bad++;
        sm_log("mrchanfro: Twist pelo eixo do falloff linear (Z, o lado mais comprido), cancelado volta%s", ok ? "" : "  ERRADO");
        // the click action center: the pivot takes the clicked point
        s->pivot_point = PIVOT_CLICK;
        vec3 ro = v3(0.2f, -5.0f, 0.3f), rd = v3(0, 1, 0);
        ok = m && xform_click_center(m, object_matrix(&s->objects[cube]), ro, rd, &mt->click_co, mt->click_axes);
        mt->click_ok = ok;
        mt->click_object = app->edit_object;
        vec3 pv;
        ok = ok && app_transform_pivot(app, &pv) && v3_len(v3_sub(pv, mt->click_co)) < 1e-5f && fabsf(pv.y + 1.0f) < 1e-4f;
        if (!ok) bad++;
        sm_log("mrchanfro: centro da ação pelo clique em (%.2f %.2f %.2f)%s", pv.x, pv.y, pv.z, ok ? "" : "  ERRADO");
        s->pivot_point = PIVOT_MEDIAN;
        mt->click_ok = false;
        return true;
    }
    if (step < 16) return true;
    if (step == 16) {
        sm_back_to_object(app);
        app_undo_goto(app, base_pos);
        bool back = s->object_count <= cube;
        if (!back) bad++;
        sm_log(bad ? "mrchanfro: FALHOU (%d coisa(s) fora do esperado)" : "mrchanfro: OK (%d coisa(s) fora do esperado)", bad);
        return false;
    }
    return false;
}
