// MCP tests of weighted_normal (tlender_tests mcp-mesh): the mesh's Weighted Normal and the face strengths, their undo,
// save and open. Included by test_core.c after test_mcp_nodes.c and the other MCP files it takes helpers from.

// The render normals of every corner as one list (malloc'd).
static float* mcp_t_wn_normals(const Mesh* m) {
    float* n = malloc(sizeof(float) * 3 * (m->rvert_count + 1));
    for (uint32_t v = 0; v < m->rvert_count; v++) memcpy(n + 3 * v, m->rverts[v].nrm, sizeof(float) * 3);
    return n;
}

static float mcp_t_wn_diff(const Mesh* m, const float* n) {
    float d = 0.0f;
    for (uint32_t v = 0; v < m->rvert_count; v++)
        for (int k = 0; k < 3; k++) d = fmaxf(d, fabsf(m->rverts[v].nrm[k] - n[3 * v + k]));
    return d;
}

static void mcp_t_wn_ok(McpHost* h, const char* tool, const char* args, int steps, const char* words) {
    g_mcp_undos = 0;
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    CHECK(!e && g_mcp_undos == steps && strstr(t, words), "%s %s: %d passo(s), com %s: %s", tool, args, g_mcp_undos, words, t);
    free(t);
}

static void test_mcp_wnormal(void) {
    printf("MCP: weighted_normal\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    mcp_t_wn_ok(&h, "create_mesh",
                "{\"name\":\"Caixa\",\"verts\":[-2,-0.5,-0.5,2,-0.5,-0.5,2,0.5,-0.5,-2,0.5,-0.5,-2,-0.5,0.5,2,-0.5,0.5,2,0.5,0.5,-2,0.5,0.5],"
                "\"faces\":[[0,3,2,1],[0,1,5,4],[2,3,7,6],[1,2,6,5],[3,0,4,7],[4,5,6,7]],\"smooth\":true}",
                1, "\"f\":6");
    int obj = mcp_t_find(&s, "Caixa");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    Mesh* m = &s.meshes[s.objects[obj].mesh];
    float* plain = mcp_t_wn_normals(m);
    mcp_t_wn_ok(&h, "get_object", "{\"name\":\"Caixa\"}", 0, "\"weighted_normal\":{\"on\":false}");
    mcp_t_wn_ok(&h, "get_mesh", "{\"object\":\"Caixa\"}", 0, "\"weighted_normal\":{\"on\":false}");

    bool e = false;
    char* t = mcp_t_tool(&h, "add_modifier", "{\"object\":\"Caixa\",\"type\":\"WEIGHTED_NORMAL\"}", &e);
    CHECK(e && strstr(t, "weighted_normal tool"), "add_modifier aponta a ferramenta: %s", t);
    free(t);

    static const char* const bad[][2] = {
        { "{\"object\":\"Caixa\"}", "nothing to change" },
        { "{\"object\":\"Caixa\",\"weight\":0}", "weight" },
        { "{\"object\":\"Caixa\",\"weight\":101}", "weight" },
        { "{\"object\":\"Caixa\",\"weight\":2.5}", "weight" },
        { "{\"object\":\"Caixa\",\"thresh\":11}", "thresh" },
        { "{\"object\":\"Caixa\",\"thresh\":-1}", "thresh" },
        { "{\"object\":\"Caixa\",\"mode\":\"AREA\"}", "FACE_AREA" },
        { "{\"object\":\"Caixa\",\"keep_sharp\":1}", "keep_sharp" },
        { "{\"object\":\"Caixa\",\"enabled\":false,\"weight\":60}", "enabled" },
        { "{\"object\":\"Caixa\",\"wieght\":60}", "wieght" },
        { "{\"object\":\"Caixa\",\"face_strength\":{\"faces\":[6],\"strength\":\"STRONG\"}}", "faces" },
        { "{\"object\":\"Caixa\",\"face_strength\":{\"faces\":[0],\"strength\":\"BIG\"}}", "WEAK" },
        { "{\"object\":\"Caixa\",\"face_strength\":[{\"faces\":[0],\"strength\":\"STRONG\"},{\"strength\":\"WEAK\"}]}", "faces" },
        { "{\"object\":\"Caixa\",\"weight\":60,\"topo\":999999}", "get_mesh again" },
    };
    for (int i = 0; i < (int)(sizeof bad / sizeof bad[0]); i++) {
        g_mcp_undos = 0;
        t = mcp_t_tool(&h, "weighted_normal", bad[i][0], &e);
        CHECK(e && strstr(t, bad[i][1]) && g_mcp_undos == 0 && !m->wn.on && mesh_face_strength(m, 0) == MESH_STRENGTH_MEDIUM,
              "weighted_normal %s recusada: %s", bad[i][0], t);
        free(t);
    }

    // on, with every field and the strengths: one step
    McpTState off = mcp_t_state(&s);
    mcp_t_wn_ok(&h, "weighted_normal",
                "{\"object\":\"Caixa\",\"mode\":\"FACE_AREA_WITH_ANGLE\",\"weight\":80,\"thresh\":0.5,\"keep_sharp\":true,"
                "\"face_influence\":true,\"face_strength\":[{\"faces\":[0,5],\"strength\":\"STRONG\"},{\"faces\":[3],\"strength\":\"WEAK\"}]}",
                1, "\"on\":true");
    CHECK(m->wn.on && m->wn.mode == MESH_WN_FACE_AREA_ANGLE && m->wn.weight == 80 && fabsf(m->wn.thresh - 0.5f) < 1e-6f &&
              m->wn.keep_sharp && m->wn.face_influence,
          "os campos: %d %d %g %d %d", m->wn.mode, m->wn.weight, m->wn.thresh, m->wn.keep_sharp, m->wn.face_influence);
    CHECK(mesh_face_strength(m, 0) == MESH_STRENGTH_STRONG && mesh_face_strength(m, 5) == MESH_STRENGTH_STRONG &&
              mesh_face_strength(m, 3) == MESH_STRENGTH_WEAK && mesh_face_strength(m, 1) == MESH_STRENGTH_MEDIUM,
          "as forcas das faces");
    CHECK(mcp_t_wn_diff(m, plain) > 0.05f, "as normais mudam: %g", mcp_t_wn_diff(m, plain));
    float* weighted = mcp_t_wn_normals(m);
    static const char* const state[] = { "\"on\":true", "\"mode\":\"FACE_AREA_WITH_ANGLE\"", "\"weight\":80", "\"thresh\":0.5",
                                         "\"keep_sharp\":true", "\"face_influence\":true", "\"strong_faces\":2", "\"weak_faces\":1" };
    for (int i = 0; i < 8; i++) {
        mcp_t_wn_ok(&h, "get_object", "{\"name\":\"Caixa\"}", 0, state[i]);
        mcp_t_wn_ok(&h, "get_mesh", "{\"object\":\"Caixa\"}", 0, state[i]);
    }
    mcp_t_wn_ok(&h, "get_mesh", "{\"object\":\"Caixa\",\"what\":\"faces\",\"fields\":[\"strength\"]}", 0,
                "\"strong\":[0,5],\"weak\":[3]");

    // the undo of that step, and the redo
    McpTState on = mcp_t_state(&s);
    mcp_t_state_restore(&s, &off);
    CHECK(!m->wn.on && mesh_face_strength(m, 0) == MESH_STRENGTH_MEDIUM && mesh_face_strength(m, 3) == MESH_STRENGTH_MEDIUM &&
              mcp_t_wn_diff(m, plain) < 1e-5f,
          "desfazer: sem Weighted Normal, forcas medias, normais de antes (%g)", mcp_t_wn_diff(m, plain));
    mcp_t_state_restore(&s, &on);
    CHECK(m->wn.on && m->wn.weight == 80 && mesh_face_strength(m, 5) == MESH_STRENGTH_STRONG && mcp_t_wn_diff(m, weighted) < 1e-5f,
          "refazer");

    // only a setting changes (the undo restores in place)
    mcp_t_wn_ok(&h, "weighted_normal", "{\"object\":\"Caixa\",\"mode\":\"CORNER_ANGLE\",\"face_influence\":false}", 1,
                "\"mode\":\"CORNER_ANGLE\"");
    CHECK(m->wn.on && m->wn.weight == 80 && !m->wn.face_influence && mcp_t_wn_diff(m, weighted) > 0.01f, "o resto fica");
    mcp_t_state_restore(&s, &on);
    CHECK(m->wn.mode == MESH_WN_FACE_AREA_ANGLE && m->wn.face_influence && mcp_t_wn_diff(m, weighted) < 1e-5f,
          "desfazer um ajuste: %g", mcp_t_wn_diff(m, weighted));

    // saved and opened
    char tmp[1100], path[1300], err[256] = "";
    test_temp_folder("tlender_mcp_wn", tmp, sizeof tmp);
    snprintf(path, sizeof path, "%s/wn.tlend", tmp);
    View3D vw;
    view3d_init(&vw);
    static Scene s2;
    CHECK(scene_save_file(&s, &vw, path, err, sizeof err) && scene_load_file(&s2, &vw, path, err, sizeof err), "gravar e abrir (%s)", err);
    int o2 = mcp_t_find(&s2, "Caixa");
    const Mesh* m2 = o2 >= 0 ? &s2.meshes[s2.objects[o2].mesh] : NULL;
    CHECK(m2 && memcmp(&m2->wn, &m->wn, sizeof m->wn) == 0 && mesh_face_strength(m2, 0) == MESH_STRENGTH_STRONG &&
              mesh_face_strength(m2, 3) == MESH_STRENGTH_WEAK && mcp_t_wn_diff(m2, weighted) < 1e-4f,
          "volta igual do .tlend");
    scene_clear(&s2);
    test_remove_tree(tmp);

    // off: the strengths stay on the faces; on again with no settings: Blender's defaults
    mcp_t_wn_ok(&h, "weighted_normal", "{\"object\":\"Caixa\",\"enabled\":false}", 1, "\"on\":false");
    CHECK(!m->wn.on && mesh_face_strength(m, 0) == MESH_STRENGTH_STRONG && mcp_t_wn_diff(m, plain) < 1e-5f, "desligado");
    mcp_t_wn_ok(&h, "weighted_normal", "{\"object\":\"Caixa\",\"face_strength\":{\"all\":true,\"strength\":\"MEDIUM\"}}", 1,
                "\"on\":false");
    CHECK(!m->wn.on && mesh_face_strength(m, 0) == MESH_STRENGTH_MEDIUM && mesh_face_strength(m, 3) == MESH_STRENGTH_MEDIUM,
          "so a forca nao liga");
    mcp_t_wn_ok(&h, "weighted_normal", "{\"object\":\"Caixa\",\"enabled\":true}", 1, "\"mode\":\"FACE_AREA\"");
    CHECK(m->wn.on && m->wn.weight == 50 && fabsf(m->wn.thresh - 0.01f) < 1e-6f && !m->wn.keep_sharp && !m->wn.face_influence,
          "os padroes do Blender");
    CHECK(strstr(mcp_instructions(), "weighted_normal") && strstr(mcp_instructions(), "Pointiness") &&
              strstr(mcp_instructions(), "node groups") && strstr(mcp_instructions(), "Ambient Occlusion"),
          "o guia diz o que existe e o que falta");

    free(plain);
    free(weighted);
    mcp_t_state_free(&off);
    mcp_t_state_free(&on);
    scene_clear(&s);
}
