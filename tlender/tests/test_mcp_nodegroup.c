// Shader node groups through the MCP only (G4; modes mcp and shgroup): create, edit (interface and nodes), read, the
// same group in two materials and the World, cycles and the other refusals with what to do, one undo step per call,
// the file, and from nothing to the picture: one NG_Desgaste (Pointiness -> Color Ramp) in two materials, an edit of
// the group changing both in render_view. Included by test_core.c before test_mcp_all.c.
#include "shgroup.h"

static uint8_t* mcp_t_view(McpHost* h, const char* args, int* w, int* hh, char* text, size_t cap); // test_mcp_view.c

// A call that works: `steps` undo steps, `words` in the answer (NULL: any).
static void mcp_t_ng_ok(McpHost* h, const char* tool, const char* args, int steps, const char* words) {
    g_mcp_undos = 0;
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    CHECK(!e && g_mcp_undos == steps && (!words || strstr(t, words)), "%s %s: %d passo(s): %.600s", tool, args, g_mcp_undos, t);
    free(t);
}

// What the scene's shader trees and groups hold, to tell that a refused call changed nothing.
static uint64_t mcp_t_ng_hash(const Scene* s) {
    uint64_t h = (uint64_t)shgroup_count(s) + 1;
    for (int i = 0; i < shgroup_count(s); i++)
        h = h * 31 + shgroup_node_key(shgroup_node_type(shgroup_at(s, i), SHG_ROLE_INSTANCE));
    for (int i = 0; i <= s->material_count; i++) {
        const NodeTree* t = i < s->material_count ? s->materials[i].tree : s->world.tree;
        if (!t) continue;
        h = h * 31 + material_tree_key(t);
        h = h * 31 + (uint64_t)(t->node_count * 1000 + t->link_count);
    }
    return h;
}

// Refused: an error that says `words`, no undo step, nothing changed.
static void mcp_t_ng_refused(McpHost* h, const char* tool, const char* args, const char* words) {
    uint64_t before = mcp_t_ng_hash(h->scene);
    g_mcp_undos = 0;
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    CHECK(e && strstr(t, words) && g_mcp_undos == 0 && mcp_t_ng_hash(h->scene) == before,
          "%s %s: recusado com \"%s\" (%d passo(s)): %.600s", tool, args, words, g_mcp_undos, t);
    free(t);
}

static void mcp_t_ng_reads(McpHost* h, const char* tool, const char* args, const char* const* words) {
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    bool all = !e;
    for (int i = 0; words[i]; i++) all &= strstr(t, words[i]) != NULL;
    CHECK(all, "%s %s: %.1500s", tool, args, t);
    free(t);
}

#define NG_WORDS(...) ((const char* const[]){ __VA_ARGS__, NULL })

static void test_mcp_ng_tools(void) {
    printf("MCP: grupos de nós (criar, interface, usar, recusas, ler)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    const char* const tools[] = { "create_node_group", "edit_node_group", "get_node_group", "list_node_groups", "remove_node_group" };
    for (int i = 0; i < 5; i++) CHECK(mcp_tool_find(tools[i]) != NULL, "a ferramenta %s existe", tools[i]);
    if (!mcp_tool_find("create_node_group")) {
        scene_clear(&s);
        return;
    }
    CHECK(!mcp_tool_find("get_node_group")->edits && !mcp_tool_find("list_node_groups")->edits &&
              mcp_tool_find("edit_node_group")->edits && mcp_tool_find("remove_node_group")->destructive,
          "ler é só leitura, editar edita, apagar é destrutivo");
    mcp_t_ng_ok(&h, "create_node_group",
                "{\"name\":\"NG_Tinta\",\"inputs\":[{\"name\":\"Cor\",\"type\":\"color\",\"default\":[0.1,0.2,0.3]},"
                "{\"name\":\"Brilho\",\"type\":\"float\",\"default\":0.25,\"min\":0,\"max\":1}],"
                "\"outputs\":[{\"name\":\"BSDF\",\"type\":\"shader\"}]}",
                1, "NG_Tinta");
    CHECK(shgroup_count(&s) == 1 && shgroup_at(&s, 0)->nin == 2 && shgroup_at(&s, 0)->nout == 1 &&
              shgroup_at(&s, 0)->in[1].max == 1.0f && fabsf(shgroup_at(&s, 0)->in[0].def[2] - 0.3f) < 1e-6f,
          "o grupo com a interface");
    mcp_t_ng_refused(&h, "create_node_group", "{\"name\":\"NG_Tinta\"}", "already");
    mcp_t_ng_refused(&h, "create_node_group", "{\"name\":\"ng_tinta\"}", "already");
    mcp_t_ng_refused(&h, "create_node_group", "{}", "\"name\"");
    mcp_t_ng_refused(&h, "create_node_group", "{\"name\":\"X\",\"inputs\":[{\"name\":\"a\",\"type\":\"int\"}]}", "float");
    mcp_t_ng_refused(&h, "create_node_group", "{\"name\":\"X\",\"inputs\":[{\"name\":\"a\",\"type\":\"float\"},{\"name\":\"A\",\"type\":\"float\"}]}",
                     "twice");
    mcp_t_ng_refused(&h, "create_node_group", "{\"name\":\"X\",\"inputs\":[{\"name\":\"a\",\"type\":\"float\",\"default\":[1,2]}]}", "default");
    mcp_t_ng_refused(&h, "create_node_group", "{\"name\":\"X\",\"interface\":[]}", "inputs");
    { // 17 inputs
        char args[1600];
        int n = snprintf(args, sizeof args, "{\"name\":\"X\",\"inputs\":[");
        for (int i = 0; i < 17; i++)
            n += snprintf(args + n, sizeof args - (size_t)n, "%s{\"name\":\"v%d\",\"type\":\"float\"}", i ? "," : "", i);
        snprintf(args + n, sizeof args - (size_t)n, "]}");
        mcp_t_ng_refused(&h, "create_node_group", args, "16");
    }
    // the group's contents, by the names get_node_group shows
    mcp_t_ng_ok(&h, "edit_node_group",
                "{\"group\":\"NG_Tinta\",\"add_nodes\":[{\"type\":\"ShaderNodeBsdfPrincipled\",\"name\":\"Base\"}],"
                "\"links\":[[\"Group Input.Cor\",\"Base.Base Color\"],[\"Group Input.Brilho\",\"Base.Roughness\"],"
                "[\"Base.BSDF\",\"Group Output.BSDF\"]]}",
                1, "added \"Base\"");
    // two materials and the same group
    mcp_t_ng_ok(&h, "create_material", "{\"name\":\"A\"}", 1, NULL);
    mcp_t_ng_ok(&h, "create_material", "{\"name\":\"B\"}", 1, NULL);
    for (int k = 0; k < 2; k++) {
        char args[400];
        snprintf(args, sizeof args,
                 "{\"material\":\"%s\",\"remove_nodes\":[\"Principled BSDF\"],\"add_nodes\":[{\"type\":\"ShaderNodeGroup\","
                 "\"group\":\"NG_Tinta\",\"inputs\":{\"Brilho\":0.7}}],\"links\":[[\"NG_Tinta.BSDF\",\"Material Output.Surface\"]]}",
                 k ? "B" : "A");
        mcp_t_ng_ok(&h, "edit_material", args, 1, "added \"NG_Tinta\"");
    }
    mcp_t_ng_reads(&h, "get_material", "{\"name\":\"A\"}",
                   NG_WORDS("\"type\":\"ShaderNodeGroup\"", "\"group\":\"NG_Tinta\"", "\"Brilho\":0.7",
                            "[\"NG_Tinta.BSDF\",\"Material Output.Surface\"]"));
    mcp_t_ng_refused(&h, "edit_material", "{\"material\":\"A\",\"add_nodes\":[{\"type\":\"ShaderNodeGroup\"}]}", "list_node_groups");
    mcp_t_ng_refused(&h, "edit_material", "{\"material\":\"A\",\"add_nodes\":[{\"type\":\"ShaderNodeGroup\",\"group\":\"NG_nada\"}]}",
                     "create_node_group");
    mcp_t_ng_refused(&h, "edit_material", "{\"material\":\"A\",\"add_nodes\":[{\"type\":\"NodeGroupInput\"}]}", "edit_node_group");
    mcp_t_ng_refused(&h, "edit_material", "{\"material\":\"A\",\"add_nodes\":[{\"type\":\"ShaderNodeValue\",\"group\":\"NG_Tinta\"}]}",
                     "ShaderNodeGroup");
    mcp_t_ng_refused(&h, "edit_node_group", "{\"group\":\"NG_Tinta\",\"add_nodes\":[{\"type\":\"ShaderNodeOutputMaterial\"}]}",
                     "Group Output");
    mcp_t_ng_refused(&h, "edit_node_group", "{\"group\":\"NG_Tinta\",\"add_nodes\":[{\"type\":\"NodeGroupOutput\"}]}", "already has");
    mcp_t_ng_refused(&h, "edit_node_group",
                     "{\"group\":\"NG_Tinta\",\"add_nodes\":[{\"type\":\"ShaderNodeTexImage\",\"image\":\"C:/segredo.png\"}]}",
                     "never open a file");
    mcp_t_ng_refused(&h, "edit_node_group", "{\"group\":\"NG_nada\"}", "list_node_groups");
    mcp_t_ng_refused(&h, "edit_node_group", "{\"group\":\"NG_Tinta\"}", "nothing to change");
    mcp_t_ng_refused(&h, "edit_node_group", "{\"group\":\"NG_Tinta\",\"nodes\":[]}", "interface");

    // cycles: Fora uses NG_Tinta, so NG_Tinta can't use Fora, nor itself
    mcp_t_ng_ok(&h, "create_node_group", "{\"name\":\"NG_Fora\",\"outputs\":[{\"name\":\"BSDF\",\"type\":\"shader\"}]}", 1, NULL);
    mcp_t_ng_ok(&h, "edit_node_group",
                "{\"group\":\"NG_Fora\",\"add_nodes\":[{\"type\":\"ShaderNodeGroup\",\"group\":\"NG_Tinta\"}],"
                "\"links\":[[\"NG_Tinta.BSDF\",\"Group Output.BSDF\"]]}",
                1, NULL);
    mcp_t_ng_refused(&h, "edit_node_group", "{\"group\":\"NG_Tinta\",\"add_nodes\":[{\"type\":\"ShaderNodeGroup\",\"group\":\"NG_Fora\"}]}",
                     "inside itself");
    mcp_t_ng_refused(&h, "edit_node_group", "{\"group\":\"NG_Tinta\",\"add_nodes\":[{\"type\":\"ShaderNodeGroup\",\"group\":\"NG_Tinta\"}]}",
                     "inside itself");

    // interface edits follow into every material; all or nothing with the node edits of the same call
    mcp_t_ng_refused(&h, "edit_node_group",
                     "{\"group\":\"NG_Tinta\",\"interface\":[{\"op\":\"remove\",\"side\":\"input\",\"name\":\"Cor\"}],"
                     "\"links\":[[\"Base.Nada\",\"Group Output.BSDF\"]]}",
                     "nothing was changed");
    mcp_t_ng_refused(&h, "edit_node_group",
                     "{\"group\":\"NG_Tinta\",\"interface\":[{\"op\":\"add\",\"side\":\"input\",\"name\":\"Metal\",\"type\":\"float\"},"
                     "{\"op\":\"remove\",\"side\":\"input\",\"name\":\"Nada\"}]}",
                     "Cor, Brilho, Metal");
    mcp_t_ng_ok(&h, "edit_node_group",
                "{\"group\":\"NG_Tinta\",\"interface\":[{\"op\":\"add\",\"side\":\"input\",\"name\":\"Metal\",\"type\":\"float\",\"default\":0.5},"
                "{\"op\":\"set\",\"side\":\"input\",\"name\":\"Brilho\",\"new_name\":\"Rugosidade\"},"
                "{\"op\":\"move\",\"side\":\"input\",\"name\":\"Metal\",\"index\":0}],"
                "\"links\":[[\"Group Input.Metal\",\"Base.Metallic\"]]}",
                1, NULL);
    mcp_t_ng_reads(&h, "get_node_group", "{\"group\":\"NG_Tinta\"}",
                   NG_WORDS("\"group\":\"NG_Tinta\"", "{\"name\":\"Metal\",\"type\":\"float\",\"default\":0.5",
                            "\"name\":\"Rugosidade\",\"type\":\"float\",\"default\":0.25,\"min\":0,\"max\":1",
                            "[\"Group Input.Rugosidade\",\"Base.Roughness\"]", "\"materials\":[\"A\",\"B\"]",
                            "\"groups\":[\"NG_Fora\"]", "\"type\":\"NodeGroupInput\""));
    mcp_t_ng_reads(&h, "get_material", "{\"name\":\"B\"}", NG_WORDS("\"Rugosidade\":0.7", "[\"NG_Tinta.BSDF\",\"Material Output.Surface\"]"));
    mcp_t_ng_reads(&h, "list_node_groups", "{}", NG_WORDS("\"name\":\"NG_Tinta\"", "\"name\":\"NG_Fora\"", "\"users\""));

    // the World takes a group of World nodes only, also after the group is edited
    mcp_t_ng_ok(&h, "create_node_group", "{\"name\":\"NG_Ceu\",\"outputs\":[{\"name\":\"Cor\",\"type\":\"color\"}]}", 1, NULL);
    mcp_t_ng_ok(&h, "edit_node_group",
                "{\"group\":\"NG_Ceu\",\"add_nodes\":[{\"type\":\"ShaderNodeRGB\",\"name\":\"Azul\",\"value\":[0,0,1]}],"
                "\"links\":[[\"Azul.Color\",\"Group Output.Cor\"]]}",
                1, NULL);
    mcp_t_ng_refused(&h, "edit_world", "{\"add_nodes\":[{\"type\":\"ShaderNodeGroup\",\"group\":\"NG_Tinta\"}]}", "Principled BSDF");
    mcp_t_ng_refused(&h, "edit_world", "{\"add_nodes\":[{\"type\":\"ShaderNodeGroup\",\"group\":\"NG_Fora\"}]}", "Principled BSDF");
    mcp_t_ng_ok(&h, "edit_world",
                "{\"add_nodes\":[{\"type\":\"ShaderNodeGroup\",\"group\":\"NG_Ceu\"}],\"links\":[[\"NG_Ceu.Cor\",\"Background.Color\"]]}",
                1, "added \"NG_Ceu\"");
    mcp_t_ng_reads(&h, "get_material", "{\"world\":true}", NG_WORDS("\"group\":\"NG_Ceu\""));
    CHECK(s.world.tree && node_type_in_world(shgroup_node_type(shgroup_at(&s, 2), SHG_ROLE_INSTANCE)) &&
              !node_type_in_world(shgroup_node_type(shgroup_at(&s, 0), SHG_ROLE_INSTANCE)) &&
              !node_type_in_world(shgroup_node_type(shgroup_at(&s, 1), SHG_ROLE_INSTANCE)),
          "node_type_in_world olha o conteúdo do grupo, em qualquer nível");
    mcp_t_ng_refused(&h, "edit_node_group", "{\"group\":\"NG_Ceu\",\"add_nodes\":[{\"type\":\"ShaderNodeBsdfDiffuse\"}]}", "World");
    mcp_t_ng_reads(&h, "get_node_group", "{\"group\":\"NG_Ceu\"}", NG_WORDS("\"world\":true"));

    // a World group's node in a material is refused too (Background only lives in the World)
    mcp_t_ng_ok(&h, "create_node_group", "{\"name\":\"NG_Fundo\",\"outputs\":[{\"name\":\"S\",\"type\":\"shader\"}]}", 1, NULL);
    mcp_t_ng_ok(&h, "edit_node_group",
                "{\"group\":\"NG_Fundo\",\"add_nodes\":[{\"type\":\"ShaderNodeBackground\"}],\"links\":[[\"Background.Background\",\"Group Output.S\"]]}",
                1, NULL);
    mcp_t_ng_refused(&h, "edit_material", "{\"material\":\"A\",\"add_nodes\":[{\"type\":\"ShaderNodeGroup\",\"group\":\"NG_Fundo\"}]}", "World");

    // rename and remove
    mcp_t_ng_refused(&h, "edit_node_group", "{\"group\":\"NG_Ceu\",\"rename\":\"NG_Tinta\"}", "already");
    mcp_t_ng_ok(&h, "edit_node_group", "{\"group\":\"NG_Ceu\",\"rename\":\"NG_Azul\"}", 1, NULL);
    CHECK(shgroup_find(&s, "NG_Azul") >= 0 && shgroup_find(&s, "NG_Ceu") < 0, "renomear");
    mcp_t_ng_refused(&h, "remove_node_group", "{\"group\":\"NG_Tinta\"}", "force");
    mcp_t_ng_refused(&h, "remove_node_group", "{\"group\":\"NG_Azul\"}", "World");
    mcp_t_ng_ok(&h, "remove_node_group", "{\"group\":\"NG_Fundo\"}", 1, NULL);
    mcp_t_ng_ok(&h, "remove_node_group", "{\"group\":\"NG_Tinta\",\"force\":true}", 1, NULL);
    int nodes_a = s.materials[0].tree->node_count;
    CHECK(shgroup_find(&s, "NG_Tinta") < 0 && nodes_a == 1 && !shgroup_tree_has_group(s.materials[1].tree),
          "force tira as instâncias (%d nós)", nodes_a);

    // saved and opened: the same groups, readable by the same tools
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&s, &v, "tlender_test_mcp_ng.tlend", err, sizeof err), "salvar: %s", err);
    static Scene b;
    bool ok = scene_load_file(&b, NULL, "tlender_test_mcp_ng.tlend", err, sizeof err);
    CHECK(ok, "abrir: %s", err);
    if (ok) {
        McpHost hb = mcp_t_host(&b, MCP_ACCESS_READ);
        mcp_t_ng_reads(&hb, "get_node_group", "{\"group\":\"NG_Azul\"}", NG_WORDS("\"world\":true", "[\"Azul.Color\",\"Group Output.Cor\"]"));
        mcp_t_ng_reads(&hb, "get_material", "{\"world\":true}", NG_WORDS("\"group\":\"NG_Azul\""));
        scene_clear(&b);
    }
    tl_remove_file("tlender_test_mcp_ng.tlend");
    scene_clear(&s);
}

// The share of the pixels of the picture's left and right halves that are mostly the channel `ch`.
static void mcp_t_ng_halves(const uint8_t* img, int w, int hh, int ch, int out[2]) {
    out[0] = out[1] = 0;
    for (int y = 0; y < hh; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t* p = img + 4 * ((size_t)y * w + x);
            if (p[ch] > 200 && p[(ch + 1) % 3] < 60 && p[(ch + 2) % 3] < 60) out[x >= w / 2]++;
        }
}

// The undo step an app keeps (app.c: the groups packed, then the materials' trees), here of what the group edit touches.
static void test_mcp_ng_wear(void) {
    printf("MCP: um NG_Desgaste (Pointiness -> Color Ramp) em dois materiais, de ponta a ponta\n");
    static Scene s;
    empty_scene(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    if (!mcp_tool_find("create_node_group")) {
        CHECK(false, "a ferramenta create_node_group existe");
        scene_clear(&s);
        return;
    }
    for (int k = 0; k < 2; k++) {
        char args[600];
        const char* name = k ? "Direita" : "Esquerda";
        float cx = k ? 1.5f : -1.5f;
        snprintf(args, sizeof args,
                 "{\"name\":\"%s\",\"location\":[%g,0,0],\"verts\":[-1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1],"
                 "\"faces\":[[0,3,2,1],[4,5,6,7],[0,1,5,4],[2,3,7,6],[1,2,6,5],[3,0,4,7]]}",
                 name, cx);
        mcp_t_ng_ok(&h, "create_mesh", args, 1, NULL);
        snprintf(args, sizeof args, "{\"object\":\"%s\",\"op\":\"subdivide\",\"faces\":[0,1,2,3,4,5],\"params\":{\"cuts\":7}}", name);
        mcp_t_ng_ok(&h, "mesh_op", args, 1, NULL);
        snprintf(args, sizeof args, "{\"name\":\"Mat%s\",\"assign_to\":[\"%s\"]}", name, name);
        mcp_t_ng_ok(&h, "create_material", args, 1, NULL);
    }
    mcp_t_ng_ok(&h, "create_node_group", "{\"name\":\"NG_Desgaste\",\"outputs\":[{\"name\":\"Cor\",\"type\":\"color\"}]}", 1, NULL);
    mcp_t_ng_ok(&h, "edit_node_group",
                "{\"group\":\"NG_Desgaste\",\"add_nodes\":[{\"type\":\"ShaderNodeNewGeometry\",\"name\":\"Geo\"},"
                "{\"type\":\"ShaderNodeValToRGB\",\"name\":\"Rampa\",\"props\":{\"Interpolation\":\"Constant\"},"
                "\"ramp\":[[0,1,0,0],[0.54,0,1,0]]}],"
                "\"links\":[[\"Geo.Pointiness\",\"Rampa.Fac\"],[\"Rampa.Color\",\"Group Output.Cor\"]]}",
                1, NULL);
    for (int k = 0; k < 2; k++) {
        char args[600];
        snprintf(args, sizeof args,
                 "{\"material\":\"Mat%s\",\"add_nodes\":[{\"type\":\"ShaderNodeGroup\",\"group\":\"NG_Desgaste\"},"
                 "{\"type\":\"ShaderNodeEmission\",\"name\":\"Luz\"}],"
                 "\"links\":[[\"NG_Desgaste.Cor\",\"Luz.Color\"],[\"Luz.Emission\",\"Material Output.Surface\"]]}",
                 k ? "Direita" : "Esquerda");
        mcp_t_ng_ok(&h, "edit_material", args, 1, NULL);
    }
    mcp_t_ng_ok(&h, "set_data", "{\"values\":{\"scene.render.view_transform\":\"Standard\"}}", 1, NULL);
    const char* view = "{\"views\":[\"front\"],\"max_size\":256,\"samples\":8}";
    int w = 0, hh = 0;
    char text[600] = "";
    uint8_t* img = mcp_t_view(&h, view, &w, &hh, text, sizeof text);
    CHECK(img && w == 256 && hh == 256, "render_view: %d x %d %s", w, hh, text);
    int red[2] = { 0 }, green[2] = { 0 }, blue[2] = { 0 };
    if (img) {
        mcp_t_ng_halves(img, w, hh, 0, red);
        mcp_t_ng_halves(img, w, hh, 1, green);
        mcp_t_ng_halves(img, w, hh, 2, blue);
        if (getenv("TLENDER_POINTINESS_PNG")) png_write_rgba("nodegroup_wear_a.png", img, w, hh);
    }
    free(img);
    for (int side = 0; side < 2; side++)
        CHECK(red[side] > 500 && green[side] > 100 && green[side] < red[side] && blue[side] == 0,
              "cubo %s: meio vermelho (%d), quinas verdes (%d), nada azul (%d)", side ? "direito" : "esquerdo", red[side],
              green[side], blue[side]);
    // one edit of the group: the middle turns blue on both
    NodeTree* before_a = malloc(sizeof *before_a);
    if (before_a) *before_a = *s.materials[0].tree;
    uint64_t pa = pipe_material_hash(&s.materials[0]), pb = pipe_material_hash(&s.materials[1]);
    bool packed_ok = false;
    void* undo = shgroups_pack(&s, &packed_ok);
    mcp_t_ng_ok(&h, "edit_node_group", "{\"group\":\"NG_Desgaste\",\"ramp\":{\"Rampa\":[[0,0,0,1],[0.54,0,1,0]]}}", 1, "1 change");
    CHECK(pipe_material_hash(&s.materials[0]) != pa && pipe_material_hash(&s.materials[1]) != pb, "os dois materiais mudaram");
    CHECK(before_a && memcmp(before_a, s.materials[0].tree, sizeof *before_a) == 0, "a árvore do material não foi tocada");
    img = mcp_t_view(&h, view, &w, &hh, text, sizeof text);
    int red2[2] = { 0 }, green2[2] = { 0 }, blue2[2] = { 0 };
    if (img) {
        mcp_t_ng_halves(img, w, hh, 0, red2);
        mcp_t_ng_halves(img, w, hh, 1, green2);
        mcp_t_ng_halves(img, w, hh, 2, blue2);
        if (getenv("TLENDER_POINTINESS_PNG")) png_write_rgba("nodegroup_wear_b.png", img, w, hh);
    }
    free(img);
    for (int side = 0; side < 2; side++)
        CHECK(red2[side] == 0 && blue2[side] > 500 && abs(blue2[side] - red[side]) < red[side] / 20 &&
                  abs(green2[side] - green[side]) < 40,
              "cubo %s depois de editar o grupo: azul %d (era vermelho %d), verde %d", side ? "direito" : "esquerdo",
              blue2[side], red[side], green2[side]);
    // the step undone as the app does it: both are red again
    CHECK(packed_ok && shgroups_unpack(&s, undo), "desfazer o passo");
    shgroups_pack_free(undo);
    CHECK(pipe_material_hash(&s.materials[0]) == pa && pipe_material_hash(&s.materials[1]) == pb, "os dois voltam");
    free(before_a);
    scene_clear(&s);
}

static void test_mcp_nodegroup_all(void) {
    test_mcp_ng_tools();
    test_mcp_ng_wear();
}
