// MCP tests of the view tools (tlender_tests mcp-view). Included by test_core.c after test_mcp.c and
// test_mcp_mesh.c (the cube helpers).
#include "image_read.h"

// The call succeeds and the answer has every piece of text in `want` (NULL ends the list).
static void mcp_t_has(McpHost* h, const char* what, const char* tool, const char* args, const char* const* want) {
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    bool ok = !e;
    for (int i = 0; ok && want[i]; i++) ok = strstr(t, want[i]) != NULL;
    CHECK(ok, "%s: %s", what, t);
    free(t);
}

static void mcp_t_view_refused(McpHost* h, const char* tool, const char* args, const char* words) {
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    CHECK(e && strstr(t, words), "%s %s recusada: %s", tool, args, t);
    free(t);
}

static void test_mcp_measure(void) {
    printf("MCP: measure\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    int obj = mcp_t_cube_object(&h);
    bool e = false;
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"plane\",\"name\":\"Plano\"}", &e));
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"name\":\"Cam\"}", &e));
    // a cube with its first face walked the other way
    free(mcp_t_tool(&h, "create_mesh",
                    "{\"name\":\"Virado\",\"verts\":[-1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1],"
                    "\"faces\":[[0,3,2,1],[4,5,6,7],[0,1,5,4],[1,2,6,5],[2,3,7,6],[3,0,4,7]]}",
                    &e));
    free(mcp_t_tool(&h, "create_mesh",
                    "{\"name\":\"Virado2\",\"verts\":[-1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1],"
                    "\"faces\":[[0,1,2,3],[4,5,6,7],[0,1,5,4],[1,2,6,5],[2,3,7,6],[3,0,4,7]]}",
                    &e));
    CHECK(!e && obj >= 0, "os objetos do teste");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    Mesh* m = &s.meshes[s.objects[obj].mesh];
    uint32_t rev = m->revision, topo = m->topo_stamp;
    int count = s.object_count;
    h.access = MCP_ACCESS_READ;
    g_mcp_undos = 0;
    mcp_t_has(&h, "cubo de 2 m", "measure", "{\"object\":\"Cubo\"}",
              (const char* const[]){ "\"space\":\"world\"", "\"size\":[2,2,2]", "\"center\":[0,0,0]", "\"area\":24,", "\"volume\":8,",
                                     "\"closed\":true", "\"boundary_edges\":{\"n\":0,\"first\":[]}", "\"nonmanifold_edges\":0",
                                     "\"flipped_edges\":0", "\"loose\":{\"v\":0,\"e\":0}", "\"degenerate_faces\":0", "\"modifiers\":0", NULL });
    mcp_t_has(&h, "plano: 4 bordas abertas", "measure", "{\"object\":\"Plano\"}",
              (const char* const[]){ "\"area\":4,", "\"closed\":false", "\"boundary_edges\":{\"n\":4,\"first\":[0,1,2,3]}", NULL });
    mcp_t_has(&h, "uma face invertida: 4 arestas", "measure", "{\"object\":\"Virado2\"}",
              (const char* const[]){ "\"flipped_edges\":4,\"flipped_first\":[", "\"closed\":true", "\"volume\":5.33333", NULL });
    mcp_t_has(&h, "cubo por create_mesh, bem enrolado", "measure", "{\"object\":\"Virado\"}",
              (const char* const[]){ "\"area\":24,", "\"volume\":8,", "\"flipped_edges\":0", NULL });
    // the world matrix counts (far from the origin too), "local" ignores it
    s.objects[obj].scale = v3(2, 1, 1);
    s.objects[obj].loc = v3(1000, -500, 3);
    mcp_t_has(&h, "no mundo, com escala", "measure", "{\"object\":\"Cubo\"}",
              (const char* const[]){ "\"min\":[998,-501,2]", "\"size\":[4,2,2]", "\"area\":40,", "\"volume\":16,", NULL });
    mcp_t_has(&h, "no espaço da malha", "measure", "{\"object\":\"Cubo\",\"space\":\"local\"}",
              (const char* const[]){ "\"space\":\"local\"", "\"area\":24,", "\"volume\":8,", NULL });
    mcp_t_view_refused(&h, "measure", "{\"object\":\"Cam\"}", "not a mesh object");
    mcp_t_view_refused(&h, "measure", "{\"object\":\"Nada\"}", "no object named");
    mcp_t_view_refused(&h, "measure", "{\"object\":\"Cubo\",\"space\":\"mundo\"}", "world");
    CHECK(!g_mcp_undos && s.object_count == count && m->revision == rev && m->topo_stamp == topo, "measure só lê: %d passos", g_mcp_undos);
    scene_clear(&s);
}

static void test_mcp_raycast(void) {
    printf("MCP: raycast\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    int obj = mcp_t_cube_object(&h);
    bool e = false;
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"plane\",\"name\":\"Chao\",\"location\":[0,0,-3]}", &e));
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"name\":\"Cam\"}", &e));
    CHECK(!e && obj >= 0, "os objetos do teste");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    const Mesh* m = &s.meshes[s.objects[obj].mesh];
    int top = -1, right = -1;
    for (uint32_t f = 0; f < m->face_count; f++) {
        vec3 n = mesh_face_normal(m, f);
        if (n.z > 0.9f) top = (int)f;
        if (n.x > 0.9f) right = (int)f;
    }
    h.access = MCP_ACCESS_READ;
    g_mcp_undos = 0;
    char face[32];
    snprintf(face, sizeof face, "\"face\":%d,", top);
    mcp_t_has(&h, "de cima: a face de cima", "raycast", "{\"origin\":[0.25,0.5,5],\"dir\":[0,0,-7]}",
              (const char* const[]){ "\"hit\":true,\"object\":\"Cubo\"", face, "\"point\":[0.25,0.5,1]", "\"normal\":[0,0,1]", "\"distance\":4}", NULL });
    mcp_t_has(&h, "além do alcance", "raycast", "{\"origin\":[0,0,5],\"dir\":[0,0,-1],\"max_dist\":3.5}", (const char* const[]){ "{\"hit\":false}", NULL });
    mcp_t_has(&h, "para o lado errado", "raycast", "{\"origin\":[0,0,5],\"dir\":[0,0,1]}", (const char* const[]){ "{\"hit\":false}", NULL });
    mcp_t_has(&h, "só no chão", "raycast", "{\"origin\":[0,0,5],\"dir\":[0,0,-1],\"objects\":[\"Chao\"]}",
              (const char* const[]){ "\"object\":\"Chao\"", "\"point\":[0,0,-3]", "\"distance\":8}", NULL });
    s.objects[obj].visible = false;
    mcp_t_has(&h, "escondido não conta", "raycast", "{\"origin\":[0,0,5],\"dir\":[0,0,-1]}", (const char* const[]){ "\"object\":\"Chao\"", NULL });
    mcp_t_has(&h, "escondido pedido pelo nome", "raycast", "{\"origin\":[0,0,5],\"dir\":[0,0,-1],\"objects\":\"Cubo\"}",
              (const char* const[]){ "\"object\":\"Cubo\"", NULL });
    s.objects[obj].visible = true;
    // placed, scaled and mirrored: the distance stays in world meters and the normal outward
    s.objects[obj].loc = v3(10, 0, 0);
    s.objects[obj].scale = v3(-3, 1, 1);
    mcp_t_has(&h, "escala 3 espelhada", "raycast", "{\"origin\":[20,0,0],\"dir\":[-1,0,0]}",
              (const char* const[]){ "\"object\":\"Cubo\"", "\"point\":[13,0,0]", "\"normal\":[1,0,0]", "\"distance\":7}", NULL });
    CHECK(right >= 0, "a face +X");
    mcp_t_view_refused(&h, "raycast", "{\"origin\":[0,0,5]}", "required");
    mcp_t_view_refused(&h, "raycast", "{\"origin\":[0,5],\"dir\":[0,0,-1]}", "3 finite numbers");
    mcp_t_view_refused(&h, "raycast", "{\"origin\":[0,0,1e9],\"dir\":[0,0,-1]}", "3 finite numbers");
    mcp_t_view_refused(&h, "raycast", "{\"origin\":[0,0,5],\"dir\":[0,0,0]}", "no length");
    mcp_t_view_refused(&h, "raycast", "{\"origin\":[0,0,5],\"dir\":[0,0,-1],\"max_dist\":-1}", "positive");
    mcp_t_view_refused(&h, "raycast", "{\"origin\":[0,0,5],\"dir\":[0,0,-1],\"objects\":[\"Nada\"]}", "objects[0]");
    mcp_t_view_refused(&h, "raycast", "{\"origin\":[0,0,5],\"dir\":[0,0,-1],\"objects\":[\"Cam\"]}", "not a mesh object");
    CHECK(!g_mcp_undos, "raycast só lê");
    scene_clear(&s);
}

// A render_view call: the picture decoded (RGBA8, free it; NULL when the answer has none), its size, the text.
static uint8_t* mcp_t_picture(McpHost* h, const char* tool, const char* args, int* w, int* hh, char* text, size_t cap) {
    char body[1024];
    snprintf(body, sizeof body, "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":%s}}", tool,
             args);
    int st = 0;
    char* out = mcp_t_call(h, body, &st);
    *w = *hh = 0;
    text[0] = 0;
    uint8_t* rgba = NULL;
    JsonDoc d;
    char err[200] = "";
    if (out && json_parse(out, strlen(out), &d, err, sizeof err)) {
        const JsonValue* content = json_get(json_get(&d.root, "result"), "content");
        snprintf(text, cap, "%s", json_get_str(json_at(content, 0), "text", ""));
        const char* b = json_get_str(json_at(content, 1), "data", NULL);
        if (b) {
            size_t n = strlen(b), len = 0;
            uint8_t* bytes = malloc(n * 3 / 4 + 4);
            uint32_t acc = 0;
            int bits = 0;
            for (size_t i = 0; bytes && i < n && b[i] != '='; i++) {
                char k = b[i];
                int v = k >= 'A' && k <= 'Z' ? k - 'A' : k >= 'a' && k <= 'z' ? k - 'a' + 26 : k >= '0' && k <= '9' ? k - '0' + 52 : k == '+' ? 62 : 63;
                acc = acc << 6 | (uint32_t)v;
                bits += 6;
                if (bits >= 8) bytes[len++] = (uint8_t)(acc >> (bits -= 8));
            }
            ImageDecoded img;
            if (bytes && image_decode_bytes(bytes, len, "v.png", &img, err, sizeof err)) {
                rgba = image_decoded_to_rgba8(&img);
                *w = img.w;
                *hh = img.h;
                image_decoded_free(&img);
            }
            free(bytes);
        }
        json_free(&d);
    }
    free(out);
    return rgba;
}

static uint8_t* mcp_t_view(McpHost* h, const char* args, int* w, int* hh, char* text, size_t cap) {
    return mcp_t_picture(h, "render_view", args, w, hh, text, cap);
}

// The red (or green) pixels of the cell of side `cell` at (col, row): their share, and their mean position -1..1 (y up).
static double mcp_t_cover(const uint8_t* img, int w, int cell, int col, int row, bool green, double* cx, double* cy) {
    int n = 0;
    double sx = 0, sy = 0;
    for (int y = 0; y < cell; y++)
        for (int x = 0; x < cell; x++) {
            const uint8_t* p = img + 4 * ((size_t)(row * cell + y) * w + col * cell + x);
            int mine = p[green ? 1 : 0], other = p[green ? 0 : 1];
            if (mine > 60 && mine > other + 40) {
                n++;
                sx += (x + 0.5) / cell * 2.0 - 1.0;
                sy += 1.0 - (y + 0.5) / cell * 2.0;
            }
        }
    if (cx) *cx = n ? sx / n : 0;
    if (cy) *cy = n ? sy / n : 0;
    return (double)n / ((double)cell * cell);
}

static void test_mcp_render_view(void) {
    printf("MCP: render_view (a IA olha o próprio trabalho)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    mcp_t_view_refused(&h, "render_view", "{}", "nothing to frame");
    mcp_t_view_refused(&h, "render_view", "{\"eye\":[0,-5,0]}", "target");
    int obj = mcp_t_cube_object(&h);
    bool e = false, e2 = false, e3 = false;
    free(mcp_t_tool(&h, "create_material",
                    "{\"name\":\"Vermelho\",\"base_color\":[0,0,0],\"emission_color\":[1,0,0],\"emission_strength\":1,\"assign_to\":[\"Cubo\"]}", &e));
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_strength\":0}}", &e2));
    CHECK(obj >= 0 && !e && !e2, "o cubo vermelho no escuro");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    const Mesh* m = &s.meshes[s.objects[obj].mesh];
    uint32_t rev = m->revision, topo = m->topo_stamp;
    int objects = s.object_count, samples = s.render.samples, percent = s.render.res_percent;
    char camera[TL_NAME_LEN];
    memcpy(camera, s.camera, sizeof camera);
    h.access = MCP_ACCESS_READ;
    g_mcp_undos = 0;
    char text[2048];
    int w = 0, hh = 0;
    // orthographic, 4 m wide: the 2 m cube covers a quarter of every axis view
    uint8_t* img = mcp_t_view(&h, "{\"views\":[\"front\",\"back\",\"left\",\"right\",\"top\",\"bottom\"],\"ortho_size\":4,\"max_size\":384,\"samples\":2}",
                              &w, &hh, text, sizeof text);
    CHECK(img && w == 384 && hh == 256 && strstr(text, "\"grid\":[3,2]") && strstr(text, "\"name\":\"bottom\""), "6 vistas em 3x2: %d x %d %s", w, hh, text);
    for (int i = 0; img && w == 384 && hh == 256 && i < 6; i++) {
        double c = mcp_t_cover(img, w, 128, i % 3, i / 3, false, NULL, NULL);
        CHECK(fabs(c - 0.25) < 0.01, "vista %d (orto): cobertura %.4f (esperada 0,25)", i, c);
    }
    free(img);
    // perspective, 50 mm, the box's sphere with a 10% margin: the near face fills 36.1% (from the framing's geometry)
    double t0 = tl_time_seconds();
    img = mcp_t_view(&h, "{}", &w, &hh, text, sizeof text);
    double secs = tl_time_seconds() - t0;
    printf("  render_view: 4 vistas, 512 px, 8 amostras: %.3f s\n", secs);
    CHECK(img && w == 512 && hh == 512 && strstr(text, "\"grid\":[2,2]") && strstr(text, "\"lens_mm\":50") && strstr(text, "\"name\":\"persp\"") &&
              secs < 10.0,
          "padrão: front right top persp: %s", text);
    for (int i = 0; img && w == 512 && hh == 512 && i < 4; i++) {
        double cx, cy, c = mcp_t_cover(img, w, 256, i % 2, i / 2, false, &cx, &cy);
        CHECK((i < 3 ? fabs(c - 0.361) < 0.012 : c > 0.25 && c < 0.55) && fabs(cx) < 0.06 && fabs(cy) < 0.08,
              "vista %d: cobertura %.4f no centro (%.3f %.3f)", i, c, cx, cy);
    }
    free(img);
    // a free view: at the cube it is red in the middle; looking away, nothing
    img = mcp_t_view(&h, "{\"eye\":[0,-6,0],\"max_size\":64,\"samples\":1}", &w, &hh, text, sizeof text);
    CHECK(img && w == 64 && hh == 64 && strstr(text, "\"name\":\"custom\",\"eye\":[0,-6,0],\"target\":[0,0,0]") && img[4 * (32 * 64 + 32)] > 60 &&
              img[4 * (32 * 64 + 32) + 1] < 90 && img[0] < 20,
          "de frente: o centro é vermelho: %s", text);
    free(img);
    img = mcp_t_view(&h, "{\"eye\":[0,-6,0],\"target\":[0,-12,0],\"max_size\":64,\"samples\":1}", &w, &hh, text, sizeof text);
    CHECK(img && w == 64 && mcp_t_cover(img, w, 64, 0, 0, false, NULL, NULL) == 0.0, "de costas: nada");
    free(img);
    img = mcp_t_view(&h, "{\"eye\":[0,0,6],\"max_size\":64,\"samples\":1}", &w, &hh, text, sizeof text);
    CHECK(img && w == 64 && mcp_t_cover(img, w, 64, 0, 0, false, NULL, NULL) > 0.2, "de cima, sem up: %s", text);
    free(img);
    CHECK(!g_mcp_undos && s.object_count == objects && !memcmp(s.camera, camera, sizeof camera) && s.render.samples == samples && s.render.res_percent == percent &&
              m->revision == rev && m->topo_stamp == topo,
          "render_view só lê: sem câmera nova, sem passo (%d)", g_mcp_undos);
    // which way each view looks: green marks at +X and +Z
    h.access = MCP_ACCESS_EDIT;
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"MarcaX\",\"location\":[2,0,0],\"scale\":0.3}", &e));
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"MarcaZ\",\"location\":[0,0,2],\"scale\":0.3}", &e2));
    free(mcp_t_tool(&h, "create_material",
                    "{\"name\":\"Verde\",\"base_color\":[0,0,0],\"emission_color\":[0,1,0],\"emission_strength\":1,\"assign_to\":[\"MarcaX\",\"MarcaZ\"]}",
                    &e3));
    CHECK(!e && !e2 && !e3, "as marcas");
    img = mcp_t_view(&h, "{\"views\":[\"front\",\"back\",\"top\",\"bottom\"],\"object\":\"Cubo\",\"ortho_size\":6,\"max_size\":256,\"samples\":1}", &w, &hh,
                     text, sizeof text);
    // the mean of the visible marks: front (X right, Z up: the mean is up and right), back (X left: up and left), top and
    // bottom (X right; the Z mark is straight along the view: in the middle on top, hidden from below)
    static const int want_x[4] = { 1, -1, 1, 1 }, want_y[4] = { 1, 1, 0, 0 };
    CHECK(img && w == 256 && hh == 256, "a grade das marcas: %s", text);
    for (int i = 0; img && w == 256 && hh == 256 && i < 4; i++) {
        double cx, cy, c = mcp_t_cover(img, w, 128, i % 2, i / 2, true, &cx, &cy);
        CHECK(c > 0.005 && cx * want_x[i] > 0.15 && (want_y[i] ? cy > 0.15 : fabs(cy) < 0.05), "orientação %d: %.4f em (%.2f %.2f)", i, c, cx, cy);
    }
    free(img);
    // limits and arguments that don't go together
    static const char* const bad[][2] = {
        { "{\"samples\":0}", "from 1 to 256" },
        { "{\"samples\":257}", "from 1 to 256" },
        { "{\"samples\":2.5}", "whole number" },
        { "{\"max_size\":63}", "from 64 to 1024" },
        { "{\"max_size\":1025}", "from 64 to 1024" },
        { "{\"lens_mm\":0}", "from 1 to 1000" },
        { "{\"ortho_size\":-1}", "ortho_size" },
        { "{\"time_limit\":0}", "from 1 to 600" },
        { "{\"lens_mm\":35,\"ortho_size\":2}", "not both" },
        { "{\"views\":[]}", "1 to 6" },
        { "{\"views\":[\"top\",\"top\",\"top\",\"top\",\"top\",\"top\",\"top\"]}", "1 to 6" },
        { "{\"views\":[\"front\",\"lado\"]}", "views[1]" },
        { "{\"eye\":[0,-5,0],\"views\":[\"top\"]}", "not both" },
        { "{\"target\":[0,0,0]}", "go with" },
        { "{\"eye\":[0,0,0],\"target\":[0,0,0]}", "no direction" },
        { "{\"eye\":[0,0,5],\"target\":[0,0,0],\"up\":[0,0,1]}", "no direction" },
        { "{\"eye\":[0,0]}", "3 finite numbers" },
        { "{\"object\":\"Nada\"}", "no object named" },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) mcp_t_view_refused(&h, "render_view", bad[i][0], bad[i][1]);
    // an object hidden from the render is said so
    s.objects[obj].hide_render = true;
    img = mcp_t_view(&h, "{\"object\":\"Cubo\",\"views\":\"front\",\"max_size\":64,\"samples\":1}", &w, &hh, text, sizeof text);
    CHECK(img && strstr(text, "hidden from the render"), "escondido do render: %s", text);
    free(img);
    s.objects[obj].hide_render = false;
    // cancelled midway (the server stops): the job is freed and the next call works
    McpHttpReq r = mcp_t_req("POST", NULL,
                             "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"render_view\",\"arguments\":"
                             "{\"samples\":256,\"max_size\":1024}}}");
    McpAnswer a;
    int state = mcp_handle(&h, &r, &a);
    CHECK(state == MCP_PENDING && mcp_pending(), "o render leva quadros");
    if (state == MCP_PENDING) mcp_cancel_pending();
    else free(a.body);
    img = mcp_t_view(&h, "{\"views\":\"front\",\"max_size\":64,\"samples\":1}", &w, &hh, text, sizeof text);
    CHECK(!mcp_pending() && img, "depois de cancelar, a próxima chamada: %s", text);
    free(img);
    scene_clear(&s);
}

static void test_mcp_evaluated(void); // below the rig helpers (test_mcp_object.c)

static void test_mcp_view_all(void) {
    test_mcp_measure();
    test_mcp_raycast();
    test_mcp_render_view();
    test_mcp_evaluated();
}
