// Every MCP test (tlender_tests mcp): test_mcp.c and the modules' files. Included by test_core.c after them.
#include "mcp_tool_util.h"
static void test_mcp_guide(void);
static void test_mcp_conrest_all(void);
static void test_mcp_all(void) {
    char tmp[1100];
    test_temp_folder("tlender_mcp", tmp, sizeof tmp);
    test_mcp_tool_list();
    test_mcp_reference(tmp);
    test_mcp_protocol();
    test_mcp_tools();
    test_mcp_s1_create();
    test_mcp_s1_scene();
    test_mcp_s2_nodes();
    test_mcp_world_color();
    test_mcp_batch();
    test_mcp_object_mesh();
    test_mcp_f3();
    test_mcp_network();
    test_mcp_mesh_all();
    test_mcp_meshop_all();
    test_mcp_uv_all();
    test_mcp_view_all();
    test_mcp_world_all();
    test_mcp_anim_all();
    test_mcp_rig_all();
    test_mcp_rigctl_all();
    test_mcp_conrest_all();
    test_mcp_sculpt_all();
    test_mcp_paint_all();
    test_mcp_object_all();
    test_mcp_nodegroup_all();
    test_mcp_guide();
    test_remove_tree(tmp);
}

// The instructions an AI gets at initialize name the modeling tools in the order of work and their traps; and a house
// with a recessed door, UVs, a sky color and a picture made by those tools alone.
static void test_mcp_guide(void) {
    printf("MCP: o guia do initialize e uma casa de ponta a ponta (F-fim)\n");
    const char* g = mcp_instructions();
    static const char* const order[] = { "create_mesh", "mesh_op", "uv_unwrap", "set_world", "render_view" };
    const char* at = g;
    for (int i = 0; i < 5; i++) {
        char step[48];
        snprintf(step, sizeof step, ") %s", order[i]);
        const char* next = at ? strstr(at, step) : NULL;
        CHECK(next != NULL, "o guia tem o passo %s na ordem", order[i]);
        at = next;
    }
    // every tool there is, as a word of its own ("paint" alone, not inside "paint.weight_set")
    for (int i = 0; i < mcp_tool_count(); i++) {
        const char* name = mcp_tool_info(i)->name;
        size_t len = strlen(name);
        bool cited = false;
        for (const char* p = strstr(g, name); p && !cited; p = strstr(p + 1, name)) {
            char before = p > g ? p[-1] : ' ', after = p[len];
            cited = !isalnum((unsigned char)before) && before != '_' && before != '.' && !isalnum((unsigned char)after) && after != '_' &&
                    !(after == '.' && isalpha((unsigned char)p[len + 1]));
        }
        CHECK(cited, "o guia cita %s", name);
    }
    // rig/animation and shading, each in its order of work
    static const char* const rig[] = { "RIG AND ANIMATION", ") create_bones", ") bind_mesh", ") set_weights", ") set_pose", ") set_keys",
                                       ") render_view" };
    static const char* const shading[] = { "SHADING", ") create_material", ") edit_material", ") uv_unwrap", ") texture_create", ") paint",
                                           ") render_" };
    for (int part = 0; part < 2; part++) {
        const char* const* steps = part ? shading : rig;
        const char* from = g;
        for (int i = 0; i < 7; i++) {
            const char* next = from ? strstr(from, steps[i]) : NULL;
            CHECK(next != NULL, "o guia (%s) tem o passo %s na ordem", steps[0], steps[i]);
            from = next;
        }
    }
    static const char* const traps[] = { "counter-clockwise", "\"topo\"", "\"stable\"", "implied_faces", "\"start\" is a face corner",
                                         "edge indices", "base mesh", "exposure", "shared_with", "never a file path", "look_at", "scene.camera",
                                         "view_transform", "pairs", "key:true", "object_op by names", "evaluated:true",
                                         "symmetrize", "roll_to", "mirror_all", "active:true",
                                         "pole_bone", "dependency cycle" };
    for (int i = 0; i < 23; i++) CHECK(strstr(g, traps[i]) != NULL, "o guia avisa: %s", traps[i]);
    CHECK(strlen(g) < 6800, "o guia é curto: %zu", strlen(g));

    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    g_mcp_undos = 0;
    double t0 = tl_time_seconds();
    mcp_t_world_ok(&h, "create_mesh",
                   "{\"name\":\"Casa\",\"verts\":[-2,-1.5,0,2,-1.5,0,2,1.5,0,-2,1.5,0,-2,-1.5,2.5,2,-1.5,2.5,2,1.5,2.5,-2,1.5,2.5,0,-1.5,3.5,0,1.5,3.5],"
                   "\"faces\":[[0,3,2,1],[0,1,5,8,4],[2,3,7,9,6],[1,2,6,5],[3,0,4,7],[5,6,9,8],[7,4,8,9]]}",
                   1, "\"f\":7");
    mcp_t_has(&h, "a casa fechada, 36 m3", "measure", "{\"object\":\"Casa\"}",
              (const char* const[]){ "\"closed\":true", "\"volume\":36,", "\"flipped_edges\":0", NULL });
    mcp_t_world_ok(&h, "mesh_op", "{\"object\":\"Casa\",\"op\":\"inset\",\"faces\":[1],\"params\":{\"thickness\":0.6}}", 1, "\"f\":12");
    // the inset leaves its inner face selected: the door goes in
    mcp_t_world_ok(&h, "mesh_op", "{\"object\":\"Casa\",\"op\":\"extrude\",\"params\":{\"offset\":-0.2}}", 1, "\"f\":17");
    mcp_t_has(&h, "a porta para dentro", "measure", "{\"object\":\"Casa\"}",
              (const char* const[]){ "\"closed\":true", "\"flipped_edges\":0", "\"nonmanifold_edges\":0", NULL });
    mcp_t_has(&h, "um raio na porta bate no fundo dela", "raycast", "{\"origin\":[0,-5,1.7],\"dir\":[0,1,0]}",
              (const char* const[]){ "\"point\":[0,-1.3,1.7]", NULL });
    mcp_t_world_ok(&h, "uv_unwrap", "{\"object\":\"Casa\",\"method\":\"smart\"}", 1, "\"islands\"");
    mcp_t_world_ok(&h, "set_world", "{\"color\":[0.4,0.6,0.9],\"strength\":1}", 1, "\"constant\":true");
    char text[2048];
    int w = 0, hh = 0;
    uint8_t* img = mcp_t_view(&h, "{}", &w, &hh, text, sizeof text);
    double secs = tl_time_seconds() - t0;
    printf("  casa pelo MCP (malha, porta, UV, mundo e foto): %.3f s\n", secs);
    CHECK(img && w == 512 && hh == 512 && secs < 30.0, "a foto da casa em %.1f s: %s", secs, text);
    free(img);
    scene_clear(&s);
}
