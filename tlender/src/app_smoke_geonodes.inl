// TLENDER_SMOKE=geonodes (plan item M2: Geometry Nodes) in the running program, by the functions the interface calls.
// M2a: a cube gets a Geometry Nodes modifier with a new group (the editor's New), the Geometry Node Editor opens in a
// floating window and draws the group for a few frames; the evaluated mesh is the cube as it was; the output unlinked
// gives an empty mesh; M2b: Bake keeps the group's result and deleting it goes back; M2f: Transform and Join in the
// tree, the Viewer linked to the Join (Ctrl+Shift+click's function) and then to the Transform, the Spreadsheet open in
// a floating window showing the viewport's positions; M2c: Set Position by a noise field and Store Named Attribute after
// the Transform (which comes from the per-node cache); undo takes everything away. Ends "geonodes: OK" or
// "geonodes: FALHOU".
#include "app_geonodes.h"
#include "geonodes.h"
#include "geometry.h"
#include "spreadsheet.h"
#include "mesh_attr.h"

static bool gns_same_mesh(const Mesh* a, const Mesh* b) {
    if (!a || !b || a->vert_count != b->vert_count || a->face_count != b->face_count) return false;
    for (uint32_t v = 0; v < a->vert_count; v++)
        if (v3_len(v3_sub(a->co[v], b->co[v])) > 1e-6f) return false;
    return true;
}

static bool geonodes_step(App* app, int step) {
    static int bad, base_pos, cube, flt, mod;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_CUBE);
        cube = s->object_count - 1;
        mod = app_geonodes_add(app);
        int mi = -1;
        NodeTree* t = app_geonodes_tree(app, &mi);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        bool ok = mod >= 0 && mi == mod && t && t->node_count == 2 && t->link_count == 1 &&
                  gns_same_mesh(m, &s->meshes[s->objects[cube].mesh]);
        if (!ok) bad++;
        sm_log("geonodes: cubo com Geometry Nodes e grupo novo (%d nodes, %d ligação): malha avaliada igual à do cubo%s",
               t ? t->node_count : 0, t ? t->link_count : 0, ok ? "" : "  ERRADO");
        float r[4] = { 60, 90, 1100, 460 };
        flt = app_float_open(app, ED_GEONODES, NULL, r);
        if (flt < 0) bad++;
        return true;
    }
    if (step < 6) return true; // the editor draws the group for a few frames
    if (step == 6) {
        NodeTree* t = app_geonodes_tree(app, NULL);
        int out = -1;
        for (int i = 0; t && i < t->node_count; i++)
            if (t->nodes[i].type == GEO_NODE_GROUP_OUTPUT) out = i;
        if (t && out >= 0) nodetree_unlink_input(t, out, 0);
        mods_touch(s);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        bool ok = t && out >= 0 && m && m->vert_count == 0;
        if (!ok) bad++;
        sm_log("geonodes: saída desligada no editor: malha vazia (%u vértices)%s", m ? m->vert_count : 0, ok ? "" : "  ERRADO");
        undo_push(app, "geonodes: saída desligada");
        return true;
    }
    if (step == 7) { // M2b: Bake from the panel's function keeps the result; deleting the bake goes back to the tree
        NodeTree* t = app_geonodes_tree(app, NULL);
        int in = -1, out = -1;
        for (int i = 0; t && i < t->node_count; i++) {
            if (t->nodes[i].type == GEO_NODE_GROUP_INPUT) in = i;
            if (t->nodes[i].type == GEO_NODE_GROUP_OUTPUT) out = i;
        }
        if (t && in >= 0 && out >= 0) nodetree_link(t, in, 0, out, 0);
        mods_touch(s);
        bool baked = app_geonodes_bake(app, mod);
        const Geometry* bk = geobake_get(s, s->mods.items[mod].nodes.bake);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        bool ok = baked && bk && bk->mesh && m && m->vert_count == 8;
        app_geonodes_bake_clear(app, mod);
        ok = ok && s->mods.items[mod].nodes.bake == 0 && geobake_get(s, s->geo_groups->bake_next - 1) == NULL;
        if (!ok) bad++;
        sm_log("geonodes: Assar guarda a geometria do grupo (%u vértices) e Apagar o bake volta à árvore%s", m ? m->vert_count : 0, ok ? "" : "  ERRADO");
        return true;
    }
    static int sheet_flt = -1, tr = -1, jn = -1;
    if (step == 8) { // M2f: Transform and Join in the tree, the Viewer on the Join, the Spreadsheet open
        NodeTree* t = app_geonodes_tree(app, NULL);
        int in = -1, out = -1;
        for (int i = 0; t && i < t->node_count; i++) {
            if (t->nodes[i].type == GEO_NODE_GROUP_INPUT) in = i;
            if (t->nodes[i].type == GEO_NODE_GROUP_OUTPUT) out = i;
        }
        tr = t ? nodetree_add_node(t, GEO_NODE_TRANSFORM, -100, 0) : -1;
        jn = t ? nodetree_add_node(t, GEO_NODE_JOIN, -100, 220) : -1;
        bool ok = tr >= 0 && jn >= 0;
        if (ok) {
            t->nodes[tr].in[1][2] = 2.0f;
            ok = nodetree_link(t, in, 0, tr, 0) && nodetree_link(t, tr, 0, out, 0) && nodetree_link(t, in, 0, jn, 0) && nodetree_link(t, tr, 0, jn, 0) &&
                 geonodes_link_viewer(t, jn);
        }
        app_geonodes_tick(app); // the tree changed: the modifier evaluates again (as every frame)
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        ok = ok && m && m->vert_count == 16;
        if (!ok) bad++;
        sm_log("geonodes: Transformar e Juntar; Visualizador no Juntar: a viewport mostra %u vértices%s", m ? m->vert_count : 0, ok ? "" : "  ERRADO");
        float r[4] = { 80, 520, 1000, 300 };
        sheet_flt = app_float_open(app, ED_SPREADSHEET, NULL, r);
        if (sheet_flt < 0) bad++;
        return true;
    }
    if (step < 14) return true; // the Spreadsheet and the node editor drawn for a few frames
    if (step == 14) {
        NodeTree* t = app_geonodes_tree(app, NULL);
        bool ok = t && tr >= 0 && geonodes_link_viewer(t, tr);
        app_geonodes_tick(app);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        bool viewer = false;
        Geometry* g = geonodes_shown(s, cube, s->mods.items[mod].name, &viewer);
        Sheet* sh = g ? sheet_build(g, GEO_COMP_MESH, GEO_DOMAIN_POINT) : NULL;
        ok = ok && m && m->vert_count == 8 && viewer && sh && sh->rows == 8;
        for (uint32_t v = 0; ok && v < 8; v++) ok = sheet_value(sh, 0, v, 2) == m->co[v].z;
        sheet_free(sh);
        if (!ok) bad++;
        sm_log("geonodes: Visualizador trocado para o Transformar: %u vértices, a planilha com as posições da viewport%s", m ? m->vert_count : 0,
               ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 15) { // M2c: Set Position by a noise field (Noise -> Combine XYZ -> Offset) and Store Named Attribute after it
        NodeTree* t = app_geonodes_tree(app, NULL);
        int out = -1, vw = -1;
        for (int i = 0; t && i < t->node_count; i++) {
            if (t->nodes[i].type == GEO_NODE_GROUP_OUTPUT) out = i;
            if (t->nodes[i].type == GEO_NODE_VIEWER) vw = i;
        }
        if (vw >= 0) t->nodes[vw].prop[0] = 0; // the Viewer off: the viewport shows the output
        int sp = t ? nodetree_add_node(t, GEO_NODE_SET_POSITION, 120, 0) : -1;
        int nz = t ? nodetree_add_node(t, NODE_TEX_NOISE, -200, 420) : -1;
        int cb = t ? nodetree_add_node(t, NODE_COMBINE_XYZ, -20, 420) : -1;
        int st = t ? nodetree_add_node(t, GEO_NODE_STORE_ATTRIBUTE, 300, 0) : -1;
        bool ok = sp >= 0 && nz >= 0 && cb >= 0 && st >= 0 && tr >= 0 && out >= 0;
        if (ok) {
            snprintf(t->nodes[st].image, sizeof t->nodes[st].image, "ruido");
            ok = nodetree_link(t, tr, 0, sp, 0) && nodetree_link(t, nz, 0, cb, 2) && nodetree_link(t, cb, 0, sp, 3) && nodetree_link(t, sp, 0, st, 0) &&
                 nodetree_link(t, nz, 0, st, 2) && nodetree_link(t, st, 0, out, 0);
        }
        app_geonodes_tick(app);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        const MeshAttr* ra = m ? mesh_attr_find(m, "ruido") : NULL;
        GeoNodesStats st1 = { 0 };
        geonodes_last_stats(s, cube, s->mods.items[mod].name, &st1);
        // every vertex went up by the noise at its own place (2 + the noise in z), and the noise was stored
        bool moved = m && m->vert_count == 8;
        for (uint32_t v = 0; moved && v < 8; v++) moved = m->co[v].z > s->meshes[s->objects[cube].mesh].co[v].z + 2.0f;
        ok = ok && moved && ra && ra->count == 8;
        if (!ok) bad++;
        sm_log("geonodes: Definir posição pelo campo de ruído e Guardar atributo \"ruido\" (%d nodes de geometria rodaram, %.2f ms)%s", st1.ran,
               st1.ms, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 20) return true; // the editor draws the field nodes (the attribute's name field) for a few frames
    if (sheet_flt >= 0 && sheet_flt < TL_MAX_FLOATS) app->floats[sheet_flt].used = false;
    if (flt >= 0 && flt < TL_MAX_FLOATS) app->floats[flt].used = false;
    app_undo_goto(app, base_pos);
    bool gone = geogroup_count(s) == 0 && mods_find(s, cube < s->object_count ? cube : 0, MOD_GEOMETRY_NODES) < 0;
    if (!gone) bad++;
    sm_log("geonodes: desfazer tira o modificador e o grupo%s", gone ? "" : "  ERRADO");
    sm_log(bad ? "geonodes: FALHOU (%d coisa(s) fora do esperado)" : "geonodes: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
