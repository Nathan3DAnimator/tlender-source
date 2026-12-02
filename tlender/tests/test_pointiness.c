// Pointiness (the Geometry node, mesh_pointiness.h; tlender_tests pointiness): the values per vertex as Cycles, the
// compiled program, the render in each engine the tests cover without a window, and the MCP. Included by test_core.c.
#include "mesh_pointiness.h"

static void pt_mesh(Mesh* m, const float* co, int nv, const int* faces, int nf, int per_face) {
    memset(m, 0, sizeof *m);
    for (int i = 0; i < nv; i++) mesh_add_vert(m, v3(co[3 * i], co[3 * i + 1], co[3 * i + 2]));
    for (int f = 0; f < nf; f++) {
        uint32_t v[8];
        for (int k = 0; k < per_face; k++) v[k] = (uint32_t)faces[f * per_face + k];
        mesh_add_face(m, v, (uint32_t)per_face);
    }
    mesh_rebuild(m);
}

static const float k_pt_cube_co[24] = { -1, -1, -1, 1, -1, -1, 1, 1, -1, -1, 1, -1, -1, -1, 1, 1, -1, 1, 1, 1, 1, -1, 1, 1 };
static const int k_pt_cube_faces[24] = { 0, 3, 2, 1, 4, 5, 6, 7, 0, 1, 5, 4, 2, 3, 7, 6, 1, 2, 6, 5, 3, 0, 4, 7 };

// Every vertex of m within tol of want.
static void pt_all(const Mesh* m, float want, const char* what) {
    float* p = malloc(sizeof(float) * (m->vert_count + 1));
    bool ok = mesh_pointiness(m, p);
    float worst = want;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (fabsf(p[v] - want) > fabsf(worst - want)) worst = p[v];
    CHECK(ok && fabsf(worst - want) < 2e-4f, "pointiness: %s = %.5f (pior %.5f)", what, want, worst);
    free(p);
}

static void test_pointiness_values(void) {
    printf("Pointiness: valores por vértice (como o Cycles)\n");
    Mesh m;
    static const float plane_co[12] = { -1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0 };
    static const int quad[4] = { 0, 1, 2, 3 };
    pt_mesh(&m, plane_co, 4, quad, 1, 4);
    pt_all(&m, 0.5f, "plano");
    mesh_free(&m);

    pt_mesh(&m, k_pt_cube_co, 8, k_pt_cube_faces, 6, 4);
    pt_all(&m, 0.69591f, "cubo de 8 vértices");
    mesh_free(&m);

    // the same cube with split faces (24 vertices): welded by position
    float split_co[72];
    int split_faces[24];
    for (int i = 0; i < 24; i++) {
        memcpy(&split_co[3 * i], &k_pt_cube_co[3 * k_pt_cube_faces[i]], sizeof(float) * 3);
        split_faces[i] = i;
    }
    pt_mesh(&m, split_co, 24, split_faces, 6, 4);
    pt_all(&m, 0.69591f, "cubo de faces separadas (24 vértices)");
    mesh_free(&m);

    // inverted normals: a room's inner corners (concave)
    int inv[24];
    for (int f = 0; f < 6; f++)
        for (int k = 0; k < 4; k++) inv[f * 4 + k] = k_pt_cube_faces[f * 4 + 3 - k];
    pt_mesh(&m, k_pt_cube_co, 8, inv, 6, 4);
    pt_all(&m, 0.30409f, "canto côncavo (cubo de normais invertidas)");
    mesh_free(&m);

    // a valley: two slopes meeting along x = 0 read below 0.5 there, the ridge of the same folded the other way above
    static const int fold_faces[8] = { 0, 1, 4, 3, 1, 2, 5, 4 };
    for (int up = 0; up < 2; up++) {
        float z = up ? -1.0f : 1.0f;
        float co[18] = { -1, -1, z, 0, -1, 0, 1, -1, z, -1, 1, z, 0, 1, 0, 1, 1, z };
        pt_mesh(&m, co, 6, fold_faces, 2, 4);
        float p[6];
        mesh_pointiness(&m, p);
        CHECK(up ? p[1] > 0.55f && p[4] > 0.55f : p[1] < 0.45f && p[4] < 0.45f, "pointiness: %s: dobra %.4f %.4f",
              up ? "crista" : "vale", p[1], p[4]);
        mesh_free(&m);
    }

    // a vertex alone reads 0; a loose edge counts as one (its vertices' normal is their position's, as Blender)
    memset(&m, 0, sizeof m);
    mesh_add_vert(&m, v3(0, 0, 1));
    mesh_add_vert(&m, v3(0, 0, 2));
    mesh_add_vert(&m, v3(5, 0, 0));
    mesh_add_loose_edge(&m, 0, 1);
    mesh_rebuild(&m);
    float p3[3] = { -1, -1, -1 };
    CHECK(mesh_pointiness(&m, p3) && p3[2] == 0.0f && fabsf(p3[0] - 0.5f) < 1e-4f && fabsf(p3[1] - 0.5f) < 1e-4f,
          "pointiness: aresta solta e vértice sozinho (%.4f %.4f %.4f)", p3[0], p3[1], p3[2]);
    mesh_free(&m);

    memset(&m, 0, sizeof m);
    float none = 7.0f;
    CHECK(mesh_pointiness(&m, &none) && none == 7.0f, "pointiness: malha vazia não escreve nada");
}

// A material of `s` that emits what the Geometry node's output `sock` reads (-1: Pointiness' own, by its index).
static int pt_material(Scene* s, int sock) {
    int mi = scene_add_material(s, "Pontas");
    NodeTree* t = s->materials[mi].tree;
    int out = nodetree_output_node(t);
    int geo = nodetree_add_node(t, NODE_GEOMETRY, -400.0f, 0.0f);
    int em = nodetree_add_node(t, NODE_EMISSION, -150.0f, 0.0f);
    CHECK(out >= 0 && geo >= 0 && em >= 0 && nodetree_link(t, geo, sock, em, 0) && nodetree_link(t, em, 0, out, 0),
          "o material Geometria[%d] -> Emissão", sock);
    return mi;
}

typedef struct PtProgram {
    int* code;
    int len;
    unsigned groups;
    int asked; // times the resolver was asked for tl_pointiness
} PtProgram;

static int g_pt_asked;
static int pt_resolve(void* user, const char* name, bool color) {
    (void)user;
    if (!color && name && strcmp(name, "tl_pointiness") == 0) {
        g_pt_asked++;
        return 0;
    }
    return -1;
}

static PtProgram pt_compile(const NodeTree* t, bool resolver) {
    SvmCompiled c;
    g_pt_asked = 0;
    if (resolver) svm_set_attribute_resolver(pt_resolve, NULL);
    svm_compile_material_ex(t, &c, false, NULL, NULL);
    svm_set_attribute_resolver(NULL, NULL);
    PtProgram p = { malloc(sizeof(int) * (size_t)(c.code_len + 1)), c.code_len, c.node_groups, g_pt_asked };
    if (c.code_len) memcpy(p.code, c.code, sizeof(int) * (size_t)c.code_len);
    CHECK(c.ok, "compila: %s", c.error);
    svm_compiled_free(&c);
    return p;
}

static void test_pointiness_program(void) {
    printf("Pointiness: socket e programa do nó Geometria\n");
    const NodeDef* d = node_def(NODE_GEOMETRY);
    CHECK(d && d->nout == 7 && strcmp(d->out[6].name, "Pointiness") == 0 && d->out[6].type == SOCK_FLOAT,
          "a saída 6 do nó Geometria é Pointiness (%d saídas)", d ? d->nout : 0);
    if (!d || d->nout != 7) return;
    static Scene s;
    scene_init_empty(&s);
    // without it: the same program with or without the resolver, no attribute asked, no attribute group
    NodeTree* t = s.materials[pt_material(&s, 1)].tree; // Normal
    PtProgram a = pt_compile(t, false), b = pt_compile(t, true);
    CHECK(a.len == b.len && memcmp(a.code, b.code, sizeof(int) * (size_t)a.len) == 0 && !b.asked && !(b.groups & SVMG_ATTR),
          "sem Pointiness o programa não muda (%d x %d palavras, grupos 0x%x)", a.len, b.len, b.groups);
    free(a.code), free(b.code);
    t = s.materials[pt_material(&s, 6)].tree;
    PtProgram p = pt_compile(t, true), q = pt_compile(t, false);
    CHECK(p.asked == 1 && (p.groups & SVMG_ATTR), "com Pointiness: o atributo pedido (%d) e SVMG_ATTR (0x%x)", p.asked, p.groups);
    CHECK(!(q.groups & SVMG_ATTR), "sem quem resolva o nome, a Pointiness lê 0 (grupos 0x%x)", q.groups);
    free(p.code), free(q.code);
    scene_clear(&s);
}

// A cube (or the default plane) seen from above, filling the picture, that emits its Pointiness.
static void pt_scene(Scene* s, int prim) {
    empty_scene(s);
    int o = scene_add_primitive(s, prim, v3(0, 0, 0));
    rt_slot(s, o, pt_material(s, node_def(NODE_GEOMETRY)->nout - 1));
    add_camera(s, v3(0, 0, 6.0f), v3(0, 0, 0), 200.0f);
    s->render.res_x = s->render.res_y = 32;
    s->render.res_percent = 100;
    s->render.view_transform = VIEW_STANDARD;
    s->render.denoise = 0;
    s->render.rt.bloom = 0;
    scene_evaluate(s, -1);
}

static void test_pointiness_render(void) {
    printf("Pointiness: render (CPU, GPU, Tempo real)\n");
    if (node_def(NODE_GEOMETRY)->nout != 7) {
        CHECK(false, "sem a saída Pointiness não há o que renderizar");
        return;
    }
    static const struct {
        int prim;
        float want;
        const char* name;
    } k[2] = { { PRIM_CUBE, 0.69591f, "cubo" }, { PRIM_PLANE, 0.5f, "plano" } };
    for (int i = 0; i < 2; i++) {
        static Scene s;
        pt_scene(&s, k[i].prim);
        char err[256] = "";
        RenderScene rs;
        if (render_scene_build(&s, &rs, err, sizeof err)) {
            int tab = s1_kd_int(rs.kfloats + KD_OFFSET, KD_ATTR_OFFSET);
            CHECK(tab > 0 && s1_kd_int(rs.kfloats, tab) == 1 && (rs.node_groups & SVMG_ATTR), "%s: um atributo na cena", k[i].name);
            render_scene_free(&rs);
        } else {
            CHECK(false, "%s: montar a cena: %s", k[i].name, err);
        }
        RenderCamera cam;
        render_camera_from_scene(&s, render_find_camera(&s), 32, 32, &cam);
        check_both(&s, &cam, 8, k[i].want, 0.01f, k[i].name);
        s.render.engine = RENDER_ENGINE_X;
        s.render.samples = 8;
        for (int dev = 0; dev < (g_gpu_ok ? 2 : 1); dev++) {
            float mx = rx_render(&s, dev == 1, NULL, NULL);
            printf("  %s: Render X %s %.4f, esperado %.4f\n", k[i].name, dev ? "GPU" : "CPU", mx, k[i].want);
            CHECK(fabsf(mx - k[i].want) < 0.01f, "%s (Render X %s)", k[i].name, dev ? "GPU" : "CPU");
        }
        if (g_gpu_ok) {
            s.render.engine = RENDER_ENGINE_REALTIME;
            s.render.rt.final_frames = 16;
            s.render.res_x = s.render.res_y = 128; // the engine's targets want a few tiles (under 32 px: a mip count VUID)
            float* img = malloc(sizeof(float) * 3 * 128 * 128);
            double secs = 0;
            bool ok = rt_render_final(&s, img, &secs);
            float mean = ok ? image_mean(img, 128, 128) : -1.0f;
            printf("  %s: Tempo real %.4f, esperado %.4f\n", k[i].name, mean, k[i].want);
            CHECK(ok && fabsf(mean - k[i].want) < 0.02f, "%s (Tempo real)", k[i].name);
            free(img);
        }
        scene_clear(&s);
    }
    // nothing reads it: no attribute, no memory, no interpreter group
    static Scene s;
    empty_scene(&s);
    int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    rt_slot(&s, o, pt_material(&s, 1));
    char err[256] = "";
    RenderScene rs;
    if (render_scene_build(&s, &rs, err, sizeof err)) {
        int tab = s1_kd_int(rs.kfloats + KD_OFFSET, KD_ATTR_OFFSET);
        CHECK((tab == 0 || s1_kd_int(rs.kfloats, tab) == 0) && !(rs.node_groups & SVMG_ATTR),
              "sem Pointiness: nenhum atributo (grupos 0x%x)", rs.node_groups);
        render_scene_free(&rs);
    }
    scene_clear(&s);
}

// The Material Preview asks for the Pointiness' attribute (its vertex stream then carries it: rnd_uv_buffer), and a
// .blend with Geometry.Pointiness comes back linked to the same socket.
static void test_pointiness_preview_and_blend(void) {
    printf("Pointiness: Prévia de material e .blend\n");
    static Scene s;
    pt_scene(&s, PRIM_CUBE);
    int mat = s.material_count - 1;
    MatPreviewBlock b;
    bool built = matpreview_build(&s, &b);
    CHECK(built && b.nattr == 1 && strcmp(b.attr_name[0], "tl_pointiness") == 0 && !b.attr_color[0] && (b.node_groups & SVMG_ATTR),
          "a Prévia lê a Pointiness (%d atributos, '%s', grupos 0x%x)", built ? b.nattr : -1, built && b.nattr ? b.attr_name[0] : "",
          built ? b.node_groups : 0);
    if (built) matpreview_free(&b);
    char name[TL_NAME_LEN], err[256] = "";
    snprintf(name, sizeof name, "%s", s.materials[mat].name);
    static const int versions[2] = { 405, 503 };
    for (int i = 0; i < 2; i++) {
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = versions[i];
        BlendExportReport rep;
        const char* path = "tlender_test_pointiness.blend";
        bool ok = blend_export_file(&s, path, &eo, &rep, err, sizeof err);
        CHECK(ok, "exportar %d: %s", versions[i], err);
        static Scene r;
        scene_init_empty(&r);
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        BlendImport imp;
        bool rd = ok && blend_import_file(&r, path, &opt, &imp, err, sizeof err);
        CHECK(rd, "ler %d: %s", versions[i], err);
        bool linked = false;
        for (int m = 0; rd && m < r.material_count; m++) {
            const NodeTree* t = r.materials[m].tree;
            if (!t || strcmp(r.materials[m].name, name) != 0) continue;
            for (int l = 0; l < t->link_count; l++)
                linked |= t->nodes[t->links[l].from].type == NODE_GEOMETRY && t->links[l].from_sock == 6 &&
                          t->nodes[t->links[l].to].type == NODE_EMISSION;
        }
        CHECK(linked, ".blend %d: Geometria.Pointiness -> Emissão na saída 6", versions[i]);
        if (rd) blend_import_free(&imp);
        scene_clear(&r);
        remove(path);
    }
    scene_clear(&s);
}

// Edge wear made by the MCP tools alone: a subdivided cube whose material is Pointiness -> Color Ramp -> color. Seen
// from the front: red in the middle of the face (flat, 0.5), green along its edges and on its corners.
static void test_pointiness_mcp(void) {
    printf("Pointiness: desgaste nas quinas só pelo MCP\n");
    static Scene s;
    empty_scene(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    static const char* const steps[][2] = {
        { "create_mesh",
          "{\"name\":\"Caixa\",\"verts\":[-1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1],"
          "\"faces\":[[0,3,2,1],[4,5,6,7],[0,1,5,4],[2,3,7,6],[1,2,6,5],[3,0,4,7]]}" },
        { "mesh_op", "{\"object\":\"Caixa\",\"op\":\"subdivide\",\"faces\":[0,1,2,3,4,5],\"params\":{\"cuts\":7}}" },
        { "create_material", "{\"name\":\"Desgaste\",\"assign_to\":\"Caixa\"}" },
        { "edit_material",
          "{\"material\":\"Desgaste\",\"add_nodes\":[{\"type\":\"ShaderNodeNewGeometry\",\"name\":\"Geo\"},"
          "{\"type\":\"ShaderNodeValToRGB\",\"name\":\"Rampa\",\"props\":{\"Interpolation\":\"Constant\"},"
          "\"ramp\":[[0,1,0,0],[0.54,0,1,0]]},{\"type\":\"ShaderNodeEmission\",\"name\":\"Luz\"}],"
          "\"links\":[[\"Geo.Pointiness\",\"Rampa.Fac\"],[\"Rampa.Color\",\"Luz.Color\"],"
          "[\"Luz.Emission\",\"Material Output.Surface\"]]}" },
        { "set_data", "{\"values\":{\"scene.render.view_transform\":\"Standard\"}}" },
    };
    bool all = true;
    for (int i = 0; i < (int)(sizeof steps / sizeof steps[0]); i++) {
        bool e = false;
        char* t = mcp_t_tool(&h, steps[i][0], steps[i][1], &e);
        CHECK(!e, "%s: %.400s", steps[i][0], t);
        all &= !e;
        free(t);
    }
    int w = 0, hh = 0;
    char text[600] = "";
    uint8_t* img = all ? mcp_t_view(&h, "{\"views\":[\"front\"],\"max_size\":256,\"samples\":8}", &w, &hh, text, sizeof text) : NULL;
    CHECK(img && w == 256 && hh == 256, "render_view: %d x %d %s", w, hh, text);
    if (img && w == 256 && hh == 256) {
        // the face's bounds in the picture: the pixels that are the material's (mostly red or mostly green)
        int x0 = w, x1 = 0, y0 = hh, y1 = 0;
        for (int y = 0; y < hh; y++)
            for (int x = 0; x < w; x++) {
                const uint8_t* p = img + 4 * ((size_t)y * w + x);
                if ((p[0] > 200 && p[1] < 60 && p[2] < 60) || (p[1] > 200 && p[0] < 60 && p[2] < 60))
                    x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
            }
        int side = x1 - x0;
        CHECK(side > 100, "a face de frente na foto (%d a %d)", x0, x1);
        if (side > 100) {
            const uint8_t* mid = img + 4 * ((size_t)((y0 + y1) / 2) * w + (x0 + x1) / 2);
            const uint8_t* rim = img + 4 * ((size_t)((y0 + y1) / 2) * w + x0 + 2);
            const uint8_t* corner = img + 4 * ((size_t)(y0 + 3) * w + x0 + 3);
            CHECK(mid[0] > 200 && mid[1] < 60, "o meio da face é vermelho (%d %d %d)", mid[0], mid[1], mid[2]);
            CHECK(rim[1] > 200 && rim[0] < 60, "a quina de lado é verde (%d %d %d)", rim[0], rim[1], rim[2]);
            CHECK(corner[1] > 200 && corner[0] < 60, "o canto é verde (%d %d %d)", corner[0], corner[1], corner[2]);
            int red = 0, green = 0;
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    const uint8_t* p = img + 4 * ((size_t)y * w + x);
                    red += p[0] > 150 && p[1] < 100;
                    green += p[1] > 150 && p[0] < 100;
                }
            double share = (double)green / (red + green + 1);
            printf("  verde %.1f%% da face\n", share * 100.0);
            CHECK(share > 0.05 && share < 0.35, "o desgaste é uma borda, não a face (%.3f)", share);
        }
        if (getenv("TLENDER_POINTINESS_PNG")) png_write_rgba("pointiness_mcp.png", img, w, hh);
    }
    free(img);
    // the same scene in the GPU path tracer and the CPU's: the same picture
    if (g_gpu_ok && all) {
        add_camera(&s, v3(0, -8.0f, 0), v3(TL_DEG2RAD(90.0f), 0, 0), 100.0f);
        s.render.res_x = s.render.res_y = 64;
        s.render.res_percent = 100;
        scene_evaluate(&s, -1);
        RenderCamera cam;
        render_camera_from_scene(&s, render_find_camera(&s), 64, 64, &cam);
        float *a = cpu_image(&s, &cam, 64), *b = gpu_image(&s, &cam, 64, NULL);
        for (int k = 0; a && b && k < 2; k++) {
            float ca[3] = { 0 }, cb[3] = { 0 };
            for (int i = 0; i < 64 * 64; i++) ca[k] += a[i * 3 + k] / 4096.0f, cb[k] += b[i * 3 + k] / 4096.0f;
            printf("  canal %d: CPU %.4f, GPU %.4f\n", k, ca[k], cb[k]);
            CHECK(ca[k] > 0.01f && fabsf(ca[k] - cb[k]) < 0.02f * ca[k] + 0.002f, "CPU e GPU iguais no canal %d", k);
        }
        free(a), free(b);
    }
    CHECK(strstr(mcp_instructions(), "Pointiness") && strstr(mcp_instructions(), "Ambient Occlusion, Bevel and Wireframe") &&
              strstr(mcp_instructions(), "no effect") && !strstr(mcp_instructions(), "NOT YET: material node groups, Pointiness"),
          "o guia diz que a Pointiness existe e que AO, Bevel e Wireframe não têm efeito");
    scene_clear(&s);
}

static void test_pointiness_all(void) {
    test_pointiness_values();
    test_pointiness_program();
    test_pointiness_render();
    test_pointiness_preview_and_blend();
    test_pointiness_mcp();
}

static int test_pointiness_main(void) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_pointiness_all();
    if (g_gpu_ok) {
        rt_device_release(&g_gpu);
        dlss_shutdown(g_gpu.device);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
