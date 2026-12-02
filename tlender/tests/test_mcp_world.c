// MCP tests of the world tools (tlender_tests mcp-world). Included by test_core.c after test_mcp.c, test_mcp_mesh.c and
// test_mcp_view.c (mcp_t_view, mcp_t_cube_object).
#include "image.h"
#include "sky.h"

// An environment image served from memory (no file): all blue.
static float* mcp_t_blue_env(const char* key, int* width, int* height, char* err, size_t cap) {
    (void)key;
    (void)err;
    (void)cap;
    float* px = malloc(sizeof *px * 16 * 8 * 4);
    for (int i = 0; px && i < 16 * 8; i++) {
        px[4 * i + 0] = 0.0f;
        px[4 * i + 1] = 0.0f;
        px[4 * i + 2] = 0.8f;
        px[4 * i + 3] = 1.0f;
    }
    *width = 16;
    *height = 8;
    return px;
}

// render_view from the front, 64 px: the picture (free it). The corner pixel sees only the World.
static uint8_t* mcp_t_world_shot(McpHost* h) {
    char text[1024];
    int w = 0, hh = 0;
    uint8_t* img = mcp_t_view(h, "{\"eye\":[0,-6,0],\"max_size\":64,\"samples\":1}", &w, &hh, text, sizeof text);
    if (img && (w != 64 || hh != 64)) {
        free(img);
        img = NULL;
    }
    if (!img) CHECK(false, "render_view do mundo: %s", text);
    return img;
}

static double mcp_t_shot_diff(const uint8_t* a, const uint8_t* b) {
    double d = 0;
    for (int i = 0; a && b && i < 64 * 64 * 4; i++) d += abs((int)a[i] - (int)b[i]);
    return d / (64.0 * 64.0 * 4.0);
}

// The corner pixel is mostly the channel `ch` (-1: black).
static bool mcp_t_corner_is(const uint8_t* img, int ch) {
    if (!img) return false;
    if (ch < 0) return img[0] < 8 && img[1] < 8 && img[2] < 8;
    return img[ch] > 80 && img[ch] > img[(ch + 1) % 3] + 40 && img[ch] > img[(ch + 2) % 3] + 40;
}

typedef struct McpWorldSnap {
    NodeTree* tree; // a copy (NULL: the scene had none)
    RenderSettings render;
    int objects;
} McpWorldSnap;

static McpWorldSnap mcp_t_world_snap(const Scene* s) {
    McpWorldSnap n;
    n.tree = NULL;
    memcpy(&n.render, &s->render, sizeof n.render);
    n.objects = s->object_count;
    if (s->world.tree && (n.tree = malloc(sizeof *n.tree)) != NULL) memcpy(n.tree, s->world.tree, sizeof *n.tree);
    return n;
}

static bool mcp_t_world_same(const Scene* s, const McpWorldSnap* n) {
    if (!n->tree != !s->world.tree) return false;
    if (n->tree && memcmp(n->tree, s->world.tree, sizeof *n->tree) != 0) return false;
    return memcmp(&n->render, &s->render, sizeof n->render) == 0 && n->objects == s->object_count;
}

static void mcp_t_world_refused(McpHost* h, const char* tool, const char* args, const char* words) {
    McpWorldSnap before = mcp_t_world_snap(h->scene);
    int undos = g_mcp_undos;
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    CHECK(e && strstr(t, words) && mcp_t_world_same(h->scene, &before) && g_mcp_undos == undos, "%s %s recusada, nada muda: %s", tool, args, t);
    free(t);
    free(before.tree);
}

// One call that must work, with `steps` undo steps.
static void mcp_t_world_ok(McpHost* h, const char* tool, const char* args, int steps, const char* words) {
    g_mcp_undos = 0;
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    CHECK(!e && g_mcp_undos == steps && strstr(t, words), "%s %s: %d passo(s): %s", tool, args, g_mcp_undos, t);
    free(t);
}

static void test_mcp_set_world(void) {
    printf("MCP: set_world (F4)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    CHECK(mcp_t_cube_object(&h) >= 0 && !s.world.tree, "cubo numa cena sem árvore do World");
    uint8_t* gray = mcp_t_world_shot(&h);
    // refused on a treeless scene: not even the tree is made
    mcp_t_world_refused(&h, "set_world", "{}", "color, strength, sky_preset or transparent");
    mcp_t_world_refused(&h, "set_world", "{\"color\":[1,0]}", "\"color\"");
    mcp_t_world_refused(&h, "set_world", "{\"color\":[-1,0,0]}", "\"color\"");
    mcp_t_world_refused(&h, "set_world", "{\"color\":\"red\"}", "\"color\"");
    mcp_t_world_refused(&h, "set_world", "{\"color\":[1,0,0],\"strength\":-1}", "\"strength\"");
    mcp_t_world_refused(&h, "set_world", "{\"strength\":\"2\"}", "\"strength\"");
    mcp_t_world_refused(&h, "set_world", "{\"sky_preset\":\"MEIODIA\"}", "NOON");
    mcp_t_world_refused(&h, "set_world", "{\"sky_preset\":\"NOON\",\"color\":[1,0,0]}", "not both");
    mcp_t_world_refused(&h, "set_world", "{\"transparent\":1}", "true or false");
    mcp_t_world_refused(&h, "set_world", "{\"studio_hdri\":\"x\"}", "has no");
    mcp_t_world_refused(&h, "set_world", "{\"color\":[1,0,0],\"path\":\"C:/a.hdr\"}", "has no");

    mcp_t_world_ok(&h, "set_world", "{\"color\":[0.8,0,0],\"strength\":1}", 1, "\"constant\":true");
    uint8_t* red = mcp_t_world_shot(&h);
    CHECK(mcp_t_corner_is(red, 0) && mcp_t_shot_diff(gray, red) > 5.0, "render_view muda: vermelho (%.1f)", mcp_t_shot_diff(gray, red));
    mcp_t_world_ok(&h, "set_world", "{\"color\":[0.8,0,0],\"strength\":1}", 0, "\"color\":[0.8,0,0]");
    mcp_t_world_ok(&h, "set_world", "{\"strength\":0}", 1, "\"strength\":0");
    uint8_t* black = mcp_t_world_shot(&h);
    CHECK(mcp_t_corner_is(black, -1) && s.render.world_strength == 0.0f, "força 0: preto");

    mcp_t_world_ok(&h, "set_world", "{\"sky_preset\":\"noon\"}", 1, "\"constant\":false");
    CHECK(s.world.tree && sky_world_node(s.world.tree) >= 0, "o céu entrou na árvore");
    uint8_t* noon = mcp_t_world_shot(&h);
    CHECK(mcp_t_shot_diff(noon, red) > 5.0 && mcp_t_shot_diff(noon, black) > 5.0, "NOON muda o render_view (%.1f %.1f)",
          mcp_t_shot_diff(noon, red), mcp_t_shot_diff(noon, black));
    // the preset's exposure stays (the answer says it): back to 0 to compare colors
    CHECK(s.render.exposure < -1.0f, "NOON muda a exposição: %g", s.render.exposure);
    mcp_t_world_ok(&h, "set_world", "{\"strength\":1}", 1, "\"exposure\":-3");
    s.render.exposure = 0.0f;
    // a color over a sky: the link goes, or the color would change nothing
    mcp_t_world_ok(&h, "set_world", "{\"color\":[0,0,0.8],\"strength\":1}", 1, "\"constant\":true");
    uint8_t* blue = mcp_t_world_shot(&h);
    CHECK(mcp_t_corner_is(blue, 2), "cor sobre o céu: azul");
    // no Background feeding the output: a color makes one, a strength alone is refused
    int bg = s.world.tree ? world_background_node(s.world.tree) : -1;
    CHECK(bg >= 0, "há um Background");
    if (bg >= 0) nodetree_remove_node(s.world.tree, bg);
    mcp_t_world_refused(&h, "set_world", "{\"strength\":2}", "no Background");
    mcp_t_world_ok(&h, "set_world", "{\"color\":[0,0.8,0]}", 1, "\"strength\":1");
    uint8_t* green = mcp_t_world_shot(&h);
    CHECK(mcp_t_corner_is(green, 1) && s.world.tree && world_background_node(s.world.tree) >= 0, "Background refeito: verde");

    CHECK(!s.render.film_transparent, "começa opaco");
    mcp_t_world_ok(&h, "set_world", "{\"transparent\":true}", 1, "\"transparent\":true");
    CHECK(s.render.film_transparent, "transparent liga o film_transparent");
    h.access = MCP_ACCESS_READ;
    mcp_t_world_refused(&h, "set_world", "{\"strength\":2}", "read only");
    free(gray);
    free(red);
    free(black);
    free(noon);
    free(blue);
    free(green);
    scene_clear(&s);
}

static void test_mcp_edit_world(void) {
    printf("MCP: edit_world (F4)\n");
    image_set_float_provider("mcpw:", mcp_t_blue_env);
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false, e2 = false;
    CHECK(mcp_t_cube_object(&h) >= 0 && !s.world.tree, "cubo numa cena sem árvore do World");
    mcp_t_world_refused(&h, "edit_world", "{\"inputs\":{\"Nada.Color\":[1,0,0]}}", "nothing was changed");
    mcp_t_world_refused(&h, "edit_world", "{}", "nothing to change");
    mcp_t_world_ok(&h, "edit_world", "{\"inputs\":{\"Background.Color\":[0,0.8,0]}}", 1, "1 change");
    uint8_t* green = mcp_t_world_shot(&h);
    CHECK(mcp_t_corner_is(green, 1), "render_view muda: verde");

    // the HDRI: only an image a node of the scene already uses, never a path
    free(mcp_t_tool(&h, "create_material", "{\"name\":\"Guarda\"}", &e));
    free(mcp_t_tool(&h, "edit_material",
                    "{\"material\":\"Guarda\",\"add_nodes\":[{\"type\":\"ShaderNodeTexImage\",\"image\":\"mcpw:estudio\"}]}", &e2));
    CHECK(!e && !e2, "um material que já usa a imagem");
    // every refusal comes with a good edit in the same call: nothing of it may stay
#define GOOD "\"inputs\":{\"Background.Strength\":3},"
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"add_nodes\":[{\"type\":\"ShaderNodeTexEnvironment\",\"image\":\"C:/segredo/a.hdr\"}]}", "image");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"add_nodes\":[{\"type\":\"ShaderNodeTexEnvironment\",\"image\":\"mcpw:outra\"}]}", "image");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"add_nodes\":[{\"type\":\"ShaderNodeTexEnvironment\",\"image\":7}]}", "image");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"add_nodes\":[{\"type\":\"ShaderNodeBackground\",\"image\":\"mcpw:estudio\"}]}", "image");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"add_nodes\":[{\"type\":\"ShaderNodeTexEnvironment\",\"path\":\"C:/a.hdr\"}]}", "path");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"add_nodes\":[{\"type\":\"ShaderNodeBsdfPrincipled\"}]}", "World");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"add_nodes\":[{\"type\":\"ShaderNodeNada\"}]}", "unknown node type");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"add_nodes\":{\"type\":\"ShaderNodeTexNoise\"}}", "list");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"links\":[[\"Nada.Color\",\"Background.Color\"]]}", "Nada.Color");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"unlinks\":[\"Background.Nada\"]}", "Background.Nada");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"remove_nodes\":[\"Nada\"]}", "Nada");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"props\":{\"Background.Nada\":1}}", "nothing was changed");
    mcp_t_world_refused(&h, "edit_world", "{\"inputs\":{\"Background.Strength\":1e300}}", "finite");
    mcp_t_world_refused(&h, "edit_world", "{" GOOD "\"image\":\"C:/a.hdr\"}", "has no");
#undef GOOD
    mcp_t_world_ok(&h, "edit_world",
                   "{\"add_nodes\":[{\"type\":\"ShaderNodeTexEnvironment\",\"name\":\"Hdri\",\"image\":\"mcpw:estudio\"}],"
                   "\"links\":[[\"Hdri.Color\",\"Background.Color\"]]}",
                   1, "2 change");
    uint8_t* hdri = mcp_t_world_shot(&h);
    CHECK(mcp_t_corner_is(hdri, 2) && mcp_t_shot_diff(green, hdri) > 5.0, "o HDRI muda o render_view (%.1f)", mcp_t_shot_diff(green, hdri));
    // edit_material too: a bad entry changes nothing
    char* t = mcp_t_tool(&h, "edit_material",
                         "{\"material\":\"Guarda\",\"inputs\":{\"Principled BSDF.Roughness\":0.7,\"Nada.X\":1}}", &e);
    CHECK(e && strstr(t, "Nada.X") && strstr(t, "nothing was changed"), "edit_material por inteiro: %s", t);
    free(t);
    h.access = MCP_ACCESS_READ;
    mcp_t_world_refused(&h, "edit_world", "{\"inputs\":{\"Background.Strength\":2}}", "read only");
    free(green);
    free(hdri);
    scene_clear(&s);
}

// Ctrl+Z of set_world and of the interface's sky buttons: a step keeps the World and its WorldRenderState (app.c's
// UndoState captures and restores them with these same calls).
typedef struct McpWorldStep {
    WorldRenderState render;
    World world; // a deep copy
} McpWorldStep;

static void mcp_t_world_step(McpWorldStep* u, const Scene* s) {
    world_render_capture(&u->render, &s->render);
    CHECK(world_copy(&u->world, &s->world), "cópia do World");
}

static void mcp_t_world_step_apply(Scene* s, const McpWorldStep* u) {
    world_free(&s->world);
    CHECK(world_copy(&s->world, &u->world), "volta do World");
    world_render_restore(&s->render, &u->render);
}

static void mcp_t_world_is(const Scene* s, const RenderSettings* want, const char* what) {
    const RenderSettings* r = &s->render;
    CHECK(r->exposure == want->exposure, "%s: exposição %g, esperada %g", what, r->exposure, want->exposure);
    CHECK(r->film_transparent == want->film_transparent, "%s: transparent %d, esperado %d", what, r->film_transparent, want->film_transparent);
    CHECK(memcmp(r->world_color, want->world_color, sizeof r->world_color) == 0, "%s: cor %g %g %g", what, r->world_color[0], r->world_color[1],
          r->world_color[2]);
    CHECK(r->world_strength == want->world_strength, "%s: força %g, esperada %g", what, r->world_strength, want->world_strength);
    CHECK(r->world_volume == want->world_volume, "%s: volume %d, esperado %d", what, r->world_volume, want->world_volume);
}

static void test_mcp_world_undo(void) {
    printf("MCP: desfazer do World (exposição, transparent, cor de exibição)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    s.render.exposure = 0.25f;
    McpWorldStep a, b;
    static RenderSettings first, second;
    mcp_t_world_step(&a, &s);
    first = s.render;
    mcp_t_world_ok(&h, "set_world", "{\"color\":[0.8,0,0],\"strength\":2,\"transparent\":true}", 1, "\"transparent\":true");
    CHECK(sky_preset_apply(&s, SKY_PRESET_NOON), "o botão de céu da interface");
    s.render.world_volume = 0;
    mcp_t_world_step(&b, &s);
    second = s.render;
    CHECK(first.exposure != second.exposure && first.world_strength != second.world_strength, "o passo muda a exposição e a força");
    s.render.samples = 77; // not the World's: stays
    mcp_t_world_step_apply(&s, &a);
    mcp_t_world_is(&s, &first, "desfeito");
    CHECK(!s.world.tree && s.render.samples == 77, "a árvore sai e o resto do render fica");
    mcp_t_world_step_apply(&s, &b);
    mcp_t_world_is(&s, &second, "refeito");
    CHECK(s.world.tree && sky_world_node(s.world.tree) >= 0, "o céu volta");
    world_free(&a.world);
    world_free(&b.world);
    scene_clear(&s);
}

static void test_mcp_world_all(void) {
    test_mcp_world_undo();
    test_mcp_set_world();
    test_mcp_edit_world();
}
