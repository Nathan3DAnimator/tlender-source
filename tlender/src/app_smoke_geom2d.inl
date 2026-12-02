// TLENDER_SMOKE=geom2d (plan item M2d: the initial set of geometry nodes) in the running program, by the functions the
// interface calls: a cube gets a Geometry Nodes modifier whose group scatters points on a grid, puts cubes on them and
// realizes them, joined with a torus made by Curve to Mesh and an ico sphere extruded; the Geometry Node Editor draws
// the tree for a few frames; a repeat zone (added as the Add menu does: its Output comes along) lifts the grid three
// times; a simulation zone lifts a cube one unit per frame as the timeline moves (app_set_frame) and the Simulation
// tab's "Scene simulations" lists it; Clear caches starts it again; undo takes everything away. Ends "geom2d: OK" or
// "geom2d: FALHOU".

static int g2d_node(NodeTree* t, int type) {
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}

static bool geom2d_step(App* app, int step) {
    static int bad, base_pos, cube, flt, mod, start_frame, frame0;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        frame0 = s->frame_current;
        start_frame = s->frame_start;
        app_add_primitive(app, PRIM_CUBE);
        cube = s->object_count - 1;
        mod = app_geonodes_add(app);
        NodeTree* t = app_geonodes_tree(app, NULL);
        int out = g2d_node(t, GEO_NODE_GROUP_OUTPUT);
        if (t && out >= 0) nodetree_unlink_input(t, out, 0);
        int grid = t ? nodetree_add_node(t, GEO_NODE_MESH_GRID, -900, 0) : -1;
        int dp = t ? nodetree_add_node(t, GEO_NODE_DISTRIBUTE_POINTS, -650, 0) : -1;
        int ic = t ? nodetree_add_node(t, GEO_NODE_MESH_CUBE, -650, 250) : -1;
        int iop = t ? nodetree_add_node(t, GEO_NODE_INSTANCE_ON_POINTS, -400, 0) : -1;
        int re = t ? nodetree_add_node(t, GEO_NODE_REALIZE_INSTANCES, -150, 0) : -1;
        int c1 = t ? nodetree_add_node(t, GEO_NODE_CURVE_CIRCLE, -650, 500) : -1;
        int c2 = t ? nodetree_add_node(t, GEO_NODE_CURVE_CIRCLE, -650, 700) : -1;
        int cm = t ? nodetree_add_node(t, GEO_NODE_CURVE_TO_MESH, -400, 500) : -1;
        int ico = t ? nodetree_add_node(t, GEO_NODE_MESH_ICO_SPHERE, -650, 900) : -1;
        int ex = t ? nodetree_add_node(t, GEO_NODE_EXTRUDE_MESH, -400, 900) : -1;
        int jn = t ? nodetree_add_node(t, GEO_NODE_JOIN, 100, 0) : -1;
        bool ok = mod >= 0 && grid >= 0 && dp >= 0 && ic >= 0 && iop >= 0 && re >= 0 && c1 >= 0 && c2 >= 0 && cm >= 0 && ico >= 0 && ex >= 0 && jn >= 0;
        if (ok) {
            t->nodes[dp].in[2][0] = 20.0f;
            t->nodes[ic].in[0][0] = t->nodes[ic].in[0][1] = t->nodes[ic].in[0][2] = 0.05f;
            t->nodes[c2].in[1][0] = 0.2f;
            t->nodes[ex].in[3][0] = 0.3f;
            ok = nodetree_link(t, grid, 0, dp, 0) && nodetree_link(t, dp, 0, iop, 0) && nodetree_link(t, ic, 0, iop, 2) && nodetree_link(t, iop, 0, re, 0) &&
                 nodetree_link(t, c1, 0, cm, 0) && nodetree_link(t, c2, 0, cm, 1) && nodetree_link(t, ico, 0, ex, 0) && nodetree_link(t, re, 0, jn, 0) &&
                 nodetree_link(t, cm, 0, jn, 0) && nodetree_link(t, ex, 0, jn, 0) && nodetree_link(t, jn, 0, out, 0);
        }
        app_geonodes_tick(app);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        const char* err = geonodes_last_error(s, cube, s->mods.items[mod].name);
        ok = ok && m && m->vert_count > 32 * 8 && !err[0];
        if (!ok) bad++;
        sm_log("geom2d: pontos na grade com cubos, um toro de Curva para malha e uma icoesfera extrudada: %u vértices, %u faces%s%s", m ? m->vert_count : 0,
               m ? m->face_count : 0, err[0] ? " " : "", ok ? "" : "  ERRADO");
        float r[4] = { 60, 90, 1200, 520 };
        flt = app_float_open(app, ED_GEONODES, NULL, r);
        if (flt < 0) bad++;
        undo_push(app, "geom2d: nodes");
        return true;
    }
    if (step < 6) return true; // the editor draws the new nodes (their settings and checkboxes) for a few frames
    if (step == 6) { // a repeat zone as the Add menu makes it (the Output comes along, linked and paired)
        NodeTree* t = app_geonodes_tree(app, NULL);
        int out = g2d_node(t, GEO_NODE_GROUP_OUTPUT);
        int grid = t ? nodetree_add_node(t, GEO_NODE_MESH_GRID, -600, 1200) : -1;
        int ri = t ? nodetree_add_node(t, GEO_NODE_REPEAT_INPUT, -350, 1200) : -1;
        int ro = t && ri >= 0 ? geonode_after_add(t, ri) : -1;
        int tr = t ? nodetree_add_node(t, GEO_NODE_TRANSFORM, -150, 1300) : -1;
        bool ok = ro >= 0 && tr >= 0 && geonode_zone_partner(t, ri) == ro && nodetree_input_link(t, ro, 0) >= 0;
        if (ok) {
            t->nodes[ri].in[0][0] = 3;
            t->nodes[tr].in[1][2] = 1.0f;
            nodetree_unlink_input(t, ro, 0);
            ok = nodetree_link(t, grid, 0, ri, 1) && nodetree_link(t, ri, 1, tr, 0) && nodetree_link(t, tr, 0, ro, 0) && nodetree_link(t, ro, 0, out, 0);
        }
        app_geonodes_tick(app);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        ok = ok && m && m->vert_count == 9 && fabsf(m->co[0].z - 3.0f) < 1e-5f;
        if (!ok) bad++;
        sm_log("geom2d: zona de repetição (a Saída veio junto): 3 voltas levantam a grade a z %.2f%s", m && m->vert_count ? m->co[0].z : -1.0f, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 9) return true;
    static float z1, z3;
    if (step == 9) { // a simulation zone: the cube goes up 1 per frame
        NodeTree* t = app_geonodes_tree(app, NULL);
        int gi = g2d_node(t, GEO_NODE_GROUP_INPUT), out = g2d_node(t, GEO_NODE_GROUP_OUTPUT);
        int si = t ? nodetree_add_node(t, GEO_NODE_SIM_INPUT, -350, 1600) : -1;
        int so = t && si >= 0 ? geonode_after_add(t, si) : -1;
        int tr = t ? nodetree_add_node(t, GEO_NODE_TRANSFORM, -100, 1700) : -1;
        bool ok = so >= 0 && tr >= 0;
        if (ok) {
            t->nodes[tr].in[1][2] = 1.0f;
            nodetree_unlink_input(t, so, 1);
            ok = nodetree_link(t, gi, 0, si, 0) && nodetree_link(t, si, 1, tr, 0) && nodetree_link(t, tr, 0, so, 1) && nodetree_link(t, so, 0, out, 0);
        }
        app_geonodes_tick(app);
        app_set_frame(app, start_frame);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        z1 = m && m->vert_count ? m->co[0].z - s->meshes[s->objects[cube].mesh].co[0].z : -9.0f;
        app_set_frame(app, start_frame + 2);
        app_evaluate(app);
        m = object_eval_mesh(s, &s->objects[cube]);
        z3 = m && m->vert_count ? m->co[0].z - s->meshes[s->objects[cube].mesh].co[0].z : -9.0f;
        int frames = 0, zones = geonodes_sim_info(s, &frames), listed = 0;
        for (int k = 0; k < sim_type_count(); k++) // what the Simulation tab's "Scene simulations" lists
            if (strcmp(sim_type_at(k)->id, "GEONODES") == 0 && sim_type_at(k)->count) listed = sim_type_at(k)->count(s);
        ok = ok && fabsf(z1 - 1.0f) < 1e-5f && fabsf(z3 - 3.0f) < 1e-5f && zones == 1 && frames == 3 && listed == 1;
        if (!ok) bad++;
        sm_log("geom2d: zona de simulação: sobe %.2f no quadro inicial e %.2f dois quadros depois; %d zona com %d quadros na aba Simulação%s", z1, z3, zones,
               frames, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 13) return true;
    if (step == 13) { // Clear caches (the Simulation tab's button): the zone starts again
        app_sim_reset_all(app);
        int frames = 0, zones = geonodes_sim_info(s, &frames);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        float z = m && m->vert_count ? m->co[0].z - s->meshes[s->objects[cube].mesh].co[0].z : -9.0f;
        bool ok = zones <= 1 && fabsf(z - 3.0f) < 1e-5f;
        if (!ok) bad++;
        sm_log("geom2d: Limpar caches: a zona recalcula do quadro inicial até o atual (z %.2f)%s", z, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 16) return true;
    if (flt >= 0 && flt < TL_MAX_FLOATS) app->floats[flt].used = false;
    app_set_frame(app, frame0);
    app_undo_goto(app, base_pos);
    bool gone = geogroup_count(s) == 0 && mods_find(s, cube < s->object_count ? cube : 0, MOD_GEOMETRY_NODES) < 0;
    if (!gone) bad++;
    sm_log("geom2d: desfazer tira o modificador e o grupo%s", gone ? "" : "  ERRADO");
    sm_log(bad ? "geom2d: FALHOU (%d coisa(s) fora do esperado)" : "geom2d: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
