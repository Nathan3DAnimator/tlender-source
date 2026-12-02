// TLENDER_SMOKE=mrcorte (MR-C: the cut and topology tools of the market) in the running program. A cube in Edit Mode;
// each of the six tools is made active in turn and drawn for a step (toolbar, tool strip, status bar hints, previews);
// then the operators the tools run go through the app as the tools call them (app_hs_run: the region, one undo step,
// Adjust Last Operation): an inserted loop, Connect redone with 3 segments (the F9 panel's path), a face taken out and
// closed again as a fan, Smart Extrude outward and through the cube (the boolean hole), each undone and redone.
// Ends "mrcorte: OK" or "mrcorte: FALHOU".
#include "app_hs.h"
#include "app_meshtool.h"
#include "app_mrcut.h"
#include "mesh_ops.h"

static struct {
    int bad, base_pos, obj;
    uint32_t faces0;
} g_mrc;

static Mesh* mrc_mesh(App* app) { return app_edit_mesh(app); }

static uint32_t mrc_vert(const Mesh* m, vec3 p) {
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (fabsf(m->co[v].x - p.x) < 1e-4f && fabsf(m->co[v].y - p.y) < 1e-4f && fabsf(m->co[v].z - p.z) < 1e-4f) return v;
    return UINT32_MAX;
}

static void mrc_check(bool ok, const char* what, uint32_t faces) {
    if (!ok) g_mrc.bad++;
    sm_log("mrcorte: %s (%u faces)%s", what, faces, ok ? "" : "  ERRADO");
}

// Undo then redo the last step: the face count comes back each way.
static void mrc_undo_redo(App* app, uint32_t before, const char* what) {
    Mesh* m = mrc_mesh(app);
    uint32_t after = m ? m->face_count : 0;
    app_undo(app);
    m = mrc_mesh(app);
    uint32_t undone = m ? m->face_count : 0;
    app_redo(app);
    m = mrc_mesh(app);
    uint32_t redone = m ? m->face_count : 0;
    bool ok = undone == before && redone == after;
    if (!ok) g_mrc.bad++;
    sm_log("mrcorte: %s desfeito (%u faces) e refeito (%u)%s", what, undone, redone, ok ? "" : "  ERRADO");
}

static bool mrcorte_step(App* app, int step) {
    Scene* s = &app->scene;
    static const int tools[6] = { MTOOL_MULTICUT, MTOOL_CONNECT, MTOOL_SMART_EXTRUDE, MTOOL_CLOSE_HOLE, MTOOL_STITCH, MTOOL_TARGET_WELD };
    if (step == 0) {
        memset(&g_mrc, 0, sizeof g_mrc);
        sm_back_to_object(app);
        g_mrc.base_pos = app->undo_pos;
        ui_op_run(app, "object.add type=cube name=MRCube", 'm');
        g_mrc.obj = s->object_count - 1;
        app_set_object_selection(app, g_mrc.obj, false);
        bool ok = app_set_mode(app, MODE_EDIT) && mrc_mesh(app);
        Mesh* m = mrc_mesh(app);
        g_mrc.faces0 = m ? m->face_count : 0;
        mrc_check(ok && g_mrc.faces0 == 6, "cubo no Modo Edição", g_mrc.faces0);
        return true;
    }
    if (step >= 1 && step <= 6) { // each tool active for a step: the toolbar, the strip, the hints and the previews draw
        app_mesh_tool_set(app, tools[step - 1]);
        const MeshToolInfo* ti = mesh_tool_info(tools[step - 1]);
        MrHint h[10];
        int nh = app_mrcut_hints(app, h, 10);
        bool ok = app->mesh_tool == tools[step - 1] && ti && nh > 0;
        if (!ok) g_mrc.bad++;
        sm_log("mrcorte: ferramenta %s ativa, %d dica(s) na barra de status%s", ti ? TR(ti->label) : "?", nh, ok ? "" : "  ERRADO");
        return true;
    }
    Mesh* m = mrc_mesh(app);
    if (!m) {
        g_mrc.bad++;
        sm_log("mrcorte: saiu do Modo Edição  ERRADO");
        step = 99;
    }
    if (step == 7) { // the loop Multi-Cut inserts with Ctrl+click: a vertical edge of the cube, at 25%
        app_mesh_tool_set(app, MTOOL_MULTICUT);
        uint32_t before = m->face_count;
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_INSERT_LOOP;
        c.p.iloop.a = v3(-1, -1, -1);
        c.p.iloop.b = v3(-1, -1, 1);
        c.p.iloop.t = 0.25f;
        mesh_select_all(m, false);
        uint32_t r = app_hs_run(app, &c);
        m = mrc_mesh(app);
        mrc_check(r && m->face_count == before + 4, "Multi-Cut: loop inserido com Ctrl (25%)", m->face_count);
        mrc_undo_redo(app, before, "o loop");
        return true;
    }
    if (step == 8) { // Connect between the vertical edges of the ring, then 3 segments (Adjust Last Operation)
        app_mesh_tool_set(app, MTOOL_CONNECT);
        uint32_t before = m->face_count;
        mesh_select_all(m, true);
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_MT_CONNECT;
        connect_params_default(&c.p.connect.cp);
        c.p.connect.cp.mode = CONNECT_EDGES;
        c.p.connect.a = v3(-1, -1, -0.5f); // the loop of step 7 is at z = -0,5
        c.p.connect.b = v3(-1, -1, 1);
        c.p.connect.has_active = true;
        uint32_t r = app_hs_run(app, &c);
        m = mrc_mesh(app);
        uint32_t one = m->face_count;
        bool redo = app_hs_last_valid(app);
        if (redo) {
            app->hs->last.p.connect.cp.segments = 3;
            app_hs_redo(app, true);
        }
        m = mrc_mesh(app);
        mrc_check(r && one == before + 4 && redo && m->face_count == before + 12,
                  "Connect no anel e refeito com 3 segmentos pelo Ajustar última operação", m->face_count);
        mrc_undo_redo(app, before, "o Connect");
        return true;
    }
    if (step == 9) { // Close Hole: the top face out, then closed as a fan of triangles
        app_mesh_tool_set(app, MTOOL_CLOSE_HOLE);
        uint32_t top = UINT32_MAX;
        float best = -9.0f;
        for (uint32_t f = 0; f < m->face_count; f++) {
            vec3 c = mesh_face_center(m, f);
            if (mesh_face_normal(m, f).z > 0.9f && c.z > best) best = c.z, top = f;
        }
        uint32_t a = top != UINT32_MAX ? m->loops[m->face_start[top]] : 0, b = top != UINT32_MAX ? m->loops[m->face_start[top] + 1] : 0;
        vec3 pa = m->co[a], pb = m->co[b];
        bool del = top != UINT32_MAX && mesh_polybuild_delete_at(m, POLYBUILD_FACE, top);
        if (del) undo_push(app, "mrcorte: face tirada");
        m = mrc_mesh(app);
        uint32_t before = m->face_count;
        uint32_t e = UINT32_MAX;
        for (uint32_t i = 0; i < m->edge_count && e == UINT32_MAX; i++) {
            vec3 p = m->co[m->edges[i][0]], q = m->co[m->edges[i][1]];
            if ((v3_len(v3_sub(p, pa)) < 1e-5f && v3_len(v3_sub(q, pb)) < 1e-5f) || (v3_len(v3_sub(p, pb)) < 1e-5f && v3_len(v3_sub(q, pa)) < 1e-5f))
                e = i;
        }
        uint32_t loop[64];
        uint32_t n = e != UINT32_MAX ? mesh_hole_loop(m, NULL, e, loop, 64) : 0;
        mesh_select_all(m, false);
        for (uint32_t i = 0; i < n; i++) m->vsel[loop[i]] = true;
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_CLOSE_HOLE;
        c.p.hole.a = pa;
        c.p.hole.b = pb;
        c.p.hole.fill = HOLE_FAN;
        uint32_t r = app_hs_run(app, &c);
        m = mrc_mesh(app);
        mrc_check(del && n >= 4 && r == n && m->face_count == before + n, "Fechar furo em leque (o topo tirado e fechado)", m->face_count);
        mrc_undo_redo(app, before, "o furo fechado");
        return true;
    }
    if (step == 10) { // Smart Extrude: a bottom face outward (plain), then through the cube (the boolean)
        app_mesh_tool_set(app, MTOOL_SMART_EXTRUDE);
        uint32_t before = m->face_count;
        mesh_select_all(m, false);
        uint32_t bottom = UINT32_MAX;
        for (uint32_t f = 0; f < m->face_count && bottom == UINT32_MAX; f++)
            if (mesh_face_normal(m, f).z < -0.9f) bottom = f;
        if (bottom != UINT32_MAX) mesh_select_face(m, bottom, true);
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_SMART_EXTRUDE;
        c.p.smart.sx.distance = 0.5f;
        c.p.smart.sx.fuse = true;
        c.p.smart.wide = true;
        uint32_t r = app_hs_run(app, &c);
        m = mrc_mesh(app);
        mrc_check(r && m->face_count == before + 4, "Smart Extrude para fora (nada atravessado: extrusão comum)", m->face_count);
        mrc_undo_redo(app, before, "o Smart Extrude");
        // through: a triangle of the top fan extruded inward past the bottom (the boolean): a ray through it passes
        m = mrc_mesh(app);
        mesh_select_all(m, false);
        uint32_t tri = UINT32_MAX;
        for (uint32_t f = 0; f < m->face_count && tri == UINT32_MAX; f++)
            if (m->face_size[f] == 3 && mesh_face_normal(m, f).z > 0.9f) tri = f;
        vec3 tc = tri != UINT32_MAX ? mesh_face_center(m, tri) : v3(0, 0, 0);
        if (tri != UINT32_MAX) mesh_select_face(m, tri, true);
        c.p.smart.sx.distance = -4.0f;
        r = tri != UINT32_MAX ? app_hs_run(app, &c) : 0;
        m = mrc_mesh(app);
        uint32_t hf = 0;
        float hit = m ? mesh_ray_hit(m, v3(tc.x, tc.y, 9), v3(0, 0, -1), &hf) : 0.0f;
        mrc_check(r && hit < 0.0f, "Smart Extrude através do cubo: o furo do booleano (o raio passa)", m ? m->face_count : 0);
        return true;
    }
    // Close Hole through the real input (synthetic mouse inside the program): the top of a fresh cube taken out, the
    // mouse over the hole (the preview shows), a click, the cube closed again
    static float hx, hy;
    static uint32_t hole_faces;
    if (step == 11) {
        sm_back_to_object(app);
        ui_op_run(app, "object.add type=cube name=MRHole", 'm');
        app_set_object_selection(app, s->object_count - 1, false);
        app_set_mode(app, MODE_EDIT);
        m = mrc_mesh(app);
        uint32_t top = UINT32_MAX;
        for (uint32_t f = 0; m && f < m->face_count && top == UINT32_MAX; f++)
            if (mesh_face_normal(m, f).z > 0.9f) top = f;
        bool ok = top != UINT32_MAX;
        vec3 c = ok ? mesh_face_center(m, top) : v3(0, 0, 0);
        if (ok) ok = mesh_polybuild_delete_at(m, POLYBUILD_FACE, top) != 0;
        if (ok) undo_push(app, "mrcorte: topo tirado");
        mat4 M = object_matrix(&s->objects[s->object_count - 1]);
        ok = ok && view3d_project(&app->view, mat4_mul_point(M, c), &hx, &hy);
        hole_faces = m ? m->face_count : 0;
        app_mesh_tool_set(app, MTOOL_CLOSE_HOLE);
        ImGuiIO_AddMousePosEvent(igGetIO_Nil(), hx, hy);
        mrc_check(ok && hole_faces == 5, "cubo sem o topo; o mouse sobre o furo", hole_faces);
        return true;
    }
    if (step == 12) { // the hover (input.c's call with the mouse there): the hole found, its cap previewed
        app_mtool_input(app, hx, hy, true, false);
        MrHint h[10];
        int nh = app_mrcut_hints(app, h, 10);
        bool hot = nh > 0 && strcmp(h[0].label, "Fechar este furo") == 0;
        if (!hot) g_mrc.bad++;
        sm_log("mrcorte: o furo sob o mouse em %.0f,%.0f (prévia da tampa; dica \"%s\")%s", hx, hy, nh > 0 ? h[0].label : "-",
               hot ? "" : "  ERRADO");
        return true;
    }
    if (step == 13) { // undo the taken face: the hole is gone, the hover finds nothing there
        app_undo(app);
        app_mtool_input(app, hx, hy, true, false);
        MrHint h[10];
        int nh = app_mrcut_hints(app, h, 10);
        m = mrc_mesh(app);
        bool ok = m && m->face_count == 6 && nh > 0 && strcmp(h[0].label, "Passe o mouse sobre um furo") == 0;
        mrc_check(ok, "desfeito: sem furo, nada sob o mouse", m ? m->face_count : 0);
        return true;
    }
    // back: the tools off, Object Mode, everything undone
    app_mesh_tool_set(app, MTOOL_NONE);
    sm_back_to_object(app);
    app_undo_goto(app, g_mrc.base_pos);
    bool gone = s->object_count == g_mrc.obj;
    if (!gone) g_mrc.bad++;
    sm_log("mrcorte: tudo desfeito (%d objeto(s))%s", s->object_count, gone ? "" : "  ERRADO");
    sm_log(g_mrc.bad ? "mrcorte: FALHOU (%d coisa(s) fora do esperado)" : "mrcorte: OK (%d coisa(s) fora do esperado)", g_mrc.bad);
    return false;
}
