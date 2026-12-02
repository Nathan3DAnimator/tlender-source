// TLENDER_SMOKE=geop2 (plan item P2: the Wrangle node) in the running program, by the functions the interface calls: a
// cube gets a Geometry Nodes modifier, the Geometry Node Editor opens in a floating window with a Wrangle node between
// the Group Input and Output (its expression field drawn for a few frames); the expression moves the vertices by the
// noise; a face attribute by the domain menu reaches the mesh; a broken expression lets the mesh pass and the panel's
// message says the column; the expression changed alone recomputes only the Wrangle; undo takes everything away. Ends
// "geop2: OK" or "geop2: FALHOU".

static bool geop2_step(App* app, int step) {
    static int bad, base_pos, cube, flt, mod, wr;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        app_add_primitive(app, PRIM_CUBE);
        cube = s->object_count - 1;
        mod = app_geonodes_add(app);
        NodeTree* t = app_geonodes_tree(app, NULL);
        int in = -1, out = -1;
        for (int i = 0; t && i < t->node_count; i++) {
            if (t->nodes[i].type == GEO_NODE_GROUP_INPUT) in = i;
            if (t->nodes[i].type == GEO_NODE_GROUP_OUTPUT) out = i;
        }
        wr = t ? nodetree_add_node(t, GEO_NODE_WRANGLE, -100, 0) : -1;
        bool ok = mod >= 0 && wr >= 0 && nodetree_link(t, in, 0, wr, 0) && nodetree_link(t, wr, 0, out, 0);
        if (ok) snprintf(t->nodes[wr].image, sizeof t->nodes[wr].image, "%s", "@P.z += noise(@P * 1.37) - 0.5");
        app_geonodes_tick(app);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        const Mesh* base = &s->meshes[s->objects[cube].mesh];
        // every vertex moved only in z, by the noise there minus 0.5 (between -0.5 and 0.5), not all by the same amount
        bool moved = m && m->vert_count == 8;
        float lo = 1.0f, hi = -1.0f;
        for (uint32_t v = 0; moved && v < 8; v++) {
            float dz = m->co[v].z - base->co[v].z;
            moved = m->co[v].x == base->co[v].x && m->co[v].y == base->co[v].y && fabsf(dz) < 0.5f;
            lo = fminf(lo, dz), hi = fmaxf(hi, dz);
        }
        ok = ok && moved && hi - lo > 1e-4f;
        if (!ok) bad++;
        sm_log("geop2: Wrangle \"@P.z += noise(@P * 1.37) - 0.5\" no cubo: cada vértice subiu ou desceu pelo ruído (de %.3f a %.3f)%s", lo, hi,
               ok ? "" : "  ERRADO");
        float r[4] = { 60, 90, 1100, 460 };
        flt = app_float_open(app, ED_GEONODES, NULL, r);
        if (flt < 0) bad++;
        undo_push(app, "geop2: wrangle");
        return true;
    }
    if (step < 6) return true; // the editor draws the Wrangle (its expression field) for a few frames
    if (step == 6) { // a face attribute by the domain menu
        NodeTree* t = app_geonodes_tree(app, NULL);
        if (t && wr >= 0) {
            snprintf(t->nodes[wr].image, sizeof t->nodes[wr].image, "%s", "@lado = @index * 2");
            t->nodes[wr].prop[0] = GEO_DOMAIN_FACE;
        }
        app_geonodes_tick(app);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        const MeshAttr* a = m ? mesh_attr_find(m, "lado") : NULL;
        bool ok = a && a->count == 6;
        if (!ok) bad++;
        sm_log("geop2: \"@lado = @index * 2\" no domínio Face: atributo de face na malha (%u valores)%s", a ? a->count : 0, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 7) { // a broken expression: the mesh passes, the panel says where
        NodeTree* t = app_geonodes_tree(app, NULL);
        if (t && wr >= 0) {
            snprintf(t->nodes[wr].image, sizeof t->nodes[wr].image, "%s", "@P.z += sen(@P.x)");
            t->nodes[wr].prop[0] = GEO_DOMAIN_POINT;
        }
        app_geonodes_tick(app);
        app_evaluate(app);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        const char* msg = geonodes_last_error(s, cube, s->mods.items[mod].name);
        bool ok = m && m->vert_count == 8 && strstr(msg, TR("coluna")) != NULL;
        for (uint32_t v = 0; ok && v < 8; v++) ok = m->co[v].z == s->meshes[s->objects[cube].mesh].co[v].z;
        if (!ok) bad++;
        sm_log("geop2: expressão errada: a malha passa e o painel diz \"%s\"%s", msg, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 8) { // a Transform before the Wrangle: changing only the expression keeps the Transform from the cache
        NodeTree* t = app_geonodes_tree(app, NULL);
        int in = -1;
        for (int i = 0; t && i < t->node_count; i++)
            if (t->nodes[i].type == GEO_NODE_GROUP_INPUT) in = i;
        int tr = t ? nodetree_add_node(t, GEO_NODE_TRANSFORM, -300, 0) : -1;
        bool ok = tr >= 0 && nodetree_link(t, in, 0, tr, 0) && nodetree_link(t, tr, 0, wr, 0);
        if (ok) {
            t->nodes[tr].in[1][2] = 1.0f;
            snprintf(t->nodes[wr].image, sizeof t->nodes[wr].image, "%s", "@P.x *= 2");
        }
        app_geonodes_tick(app);
        app_evaluate(app);
        if (ok) snprintf(t->nodes[wr].image, sizeof t->nodes[wr].image, "%s", "@P.x *= 3");
        app_geonodes_tick(app);
        app_evaluate(app);
        GeoNodesStats st = { 0 };
        geonodes_last_stats(s, cube, s->mods.items[mod].name, &st);
        const Mesh* m = object_eval_mesh(s, &s->objects[cube]);
        const Mesh* base = &s->meshes[s->objects[cube].mesh];
        ok = ok && st.ran == 1 && st.reused == 1 && m && m->vert_count == 8 && fabsf(m->co[0].x - 3.0f * base->co[0].x) < 1e-6f &&
             fabsf(m->co[0].z - base->co[0].z - 1.0f) < 1e-6f;
        if (!ok) bad++;
        sm_log("geop2: só a expressão mudou: %d node rodou, %d do cache%s", st.ran, st.reused, ok ? "" : "  ERRADO");
        return true;
    }
    if (step < 12) return true;
    if (flt >= 0 && flt < TL_MAX_FLOATS) app->floats[flt].used = false;
    app_undo_goto(app, base_pos);
    bool gone = geogroup_count(s) == 0 && mods_find(s, cube < s->object_count ? cube : 0, MOD_GEOMETRY_NODES) < 0;
    if (!gone) bad++;
    sm_log("geop2: desfazer tira o modificador e o grupo%s", gone ? "" : "  ERRADO");
    sm_log(bad ? "geop2: FALHOU (%d coisa(s) fora do esperado)" : "geop2: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}
