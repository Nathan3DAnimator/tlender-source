// MCP tests of uv_unwrap and set_uv (tlender_tests mcp-uv). Included by test_core.c after test_mcp.c, test_mcp_mesh.c
// and test_mcp_meshop.c (the cube, state and hash helpers). The cube is create_object's: side 2, centered.

static uint8_t* mcp_t_view(McpHost* h, const char* args, int* w, int* hh, char* text, size_t cap); // test_mcp_view.c

// The UVs of face f: their bounds {umin, vmin, umax, vmax}.
static void mcp_t_uv_box(const Mesh* m, uint32_t f, float box[4]) {
    box[0] = box[1] = 1e9f;
    box[2] = box[3] = -1e9f;
    for (uint32_t i = 0; i < m->face_size[f]; i++) {
        const float* uv = m->uv[m->face_start[f] + i];
        box[0] = fminf(box[0], uv[0]);
        box[1] = fminf(box[1], uv[1]);
        box[2] = fmaxf(box[2], uv[0]);
        box[3] = fmaxf(box[3], uv[1]);
    }
}

// One face's UVs as one number.
static uint64_t mcp_t_uv_hash(const Mesh* m, uint32_t f) {
    uint64_t h = 1469598103934665603ull;
    const uint8_t* p = (const uint8_t*)(m->uv + m->face_start[f]);
    for (size_t k = 0; k < sizeof *m->uv * m->face_size[f]; k++) h = (h ^ p[k]) * 1099511628211ull;
    return h;
}

// A uv tool call that works: one undo step, same topology and selection, uv_revision raised, and undo / redo bring
// the very mesh back and forth. The answer (the caller frees it).
static char* mcp_t_uv_call(McpTOp* t, const char* tool, const char* args) {
    Mesh* m = mcp_t_op_mesh(t);
    uint32_t topo = m->topo_stamp, rev = m->uv_revision, sel = mesh_selected_vert_count(m);
    McpTState before = mcp_t_state(&t->s);
    uint64_t h0 = mcp_t_mesh_hash(m);
    int undos = g_mcp_undos;
    bool err = false;
    char* out = mcp_t_tool(&t->h, tool, args, &err);
    m = mcp_t_op_mesh(t);
    CHECK(!err && g_mcp_undos == undos + 1 && m->topo_stamp == topo && m->uv_revision > rev && mesh_has_uv(m) &&
              mesh_selected_vert_count(m) == sel,
          "%s %s: 1 passo (%d), topo %u/%u, uv_revision %u/%u: %.500s", tool, args, g_mcp_undos - undos, topo, m->topo_stamp, rev,
          m->uv_revision, out);
    McpTState after = mcp_t_state(&t->s);
    uint64_t h1 = mcp_t_mesh_hash(m);
    mcp_t_state_restore(&t->s, &before);
    uint64_t u = mcp_t_mesh_hash(mcp_t_op_mesh(t));
    mcp_t_state_restore(&t->s, &after);
    uint64_t r = mcp_t_mesh_hash(mcp_t_op_mesh(t));
    CHECK(u == h0 && r == h1 && h0 != h1, "%s %s: desfazer e refazer (%d, %d)", tool, args, u == h0, r == h1);
    mcp_t_state_free(&before);
    mcp_t_state_free(&after);
    return out;
}

static void test_mcp_uv_cube(void) {
    printf("MCP: uv_unwrap no cubo (costuras, projeção, só as faces pedidas)\n");
    static McpTOp t;
    if (!mcp_t_op_begin(&t)) return;
    Mesh* m = mcp_t_op_mesh(&t);
    // every edge a seam: six equal squares inside [0,1]
    free(mcp_t_tool(&t.h, "set_mesh_data", "{\"object\":\"Cubo\",\"seam\":{\"edges\":[0,1,2,3,4,5,6,7,8,9,10,11]}}", NULL));
    CHECK(mesh_seam_count(m) == 12, "12 costuras");
    char* out = mcp_t_uv_call(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"margin\":0.02}");
    CHECK(strstr(out, "\"islands\":6") && strstr(out, "\"faces\":6") && strstr(out, "\"flipped\":0") && strstr(out, "\"distortion\":") &&
              strstr(out, "\"uv_bounds\":["),
          "6 ilhas: %s", out);
    free(out);
    m = mcp_t_op_mesh(&t);
    float side = 0;
    bool inside = true, square = true;
    for (uint32_t f = 0; f < 6; f++) {
        float b[4];
        mcp_t_uv_box(m, f, b);
        if (!f) side = b[2] - b[0];
        inside &= b[0] >= -1e-5f && b[1] >= -1e-5f && b[2] <= 1.0f + 1e-5f && b[3] <= 1.0f + 1e-5f;
        square &= fabsf(b[2] - b[0] - side) < 1e-3f && fabsf(b[3] - b[1] - side) < 1e-3f && side > 0.2f;
        for (uint32_t g = 0; g < f; g++) {
            float o[4];
            mcp_t_uv_box(m, g, o);
            square &= b[0] >= o[2] - 1e-4f || o[0] >= b[2] - 1e-4f || b[1] >= o[3] - 1e-4f || o[1] >= b[3] - 1e-4f;
        }
    }
    CHECK(inside && square, "quadrados iguais, sem sobrepor, em [0,1] (lado %g)", side);
    CHECK(mesh_seam_count(m) == 12, "as costuras ficam");
    // cube projection, exact: on the top face uv = (x, y) / 2 + 0.5
    out = mcp_t_uv_call(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"method\":\"cube\",\"cube_size\":2}");
    CHECK(strstr(out, "\"faces\":6"), "projeção: %s", out);
    free(out);
    m = mcp_t_op_mesh(&t);
    uint32_t top = mcp_t_face_at(m, 0, 0, 1), bottom = mcp_t_face_at(m, 0, 0, -1);
    bool exact = true, ends = true;
    for (uint32_t i = 0; i < 4; i++) {
        uint32_t l = m->face_start[top] + i;
        vec3 p = m->co[m->loops[l]];
        exact &= fabsf(m->uv[l][0] - (p.x * 0.5f + 0.5f)) < 1e-6f && fabsf(m->uv[l][1] - (p.y * 0.5f + 0.5f)) < 1e-6f;
    }
    for (uint32_t l = 0; l < m->loop_count; l++)
        for (int k = 0; k < 2; k++) ends &= fabsf(m->uv[l][k]) < 1e-6f || fabsf(m->uv[l][k] - 1.0f) < 1e-6f;
    CHECK(exact && ends, "cubo de 2 m com cube_size 2: cantos exatos (%d, %d)", exact, ends);
    // two opposite faces select all 8 vertices: still only those two are unwrapped
    uint64_t keep[6];
    for (uint32_t f = 0; f < 6; f++) keep[f] = mcp_t_uv_hash(m, f);
    char args[200];
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"method\":\"cube\",\"cube_size\":4,\"faces\":[%u,%u]}", top, bottom);
    out = mcp_t_uv_call(&t, "uv_unwrap", args);
    CHECK(strstr(out, "\"faces\":2"), "duas faces: %s", out);
    free(out);
    m = mcp_t_op_mesh(&t);
    bool others = true;
    for (uint32_t f = 0; f < 6; f++)
        if (f != top && f != bottom) others &= keep[f] == mcp_t_uv_hash(m, f);
    float b[4];
    mcp_t_uv_box(m, top, b);
    CHECK(others && fabsf(b[0] - 0.25f) < 1e-6f && fabsf(b[2] - 0.75f) < 1e-6f && fabsf(b[1] - 0.25f) < 1e-6f && fabsf(b[3] - 0.75f) < 1e-6f,
          "só as pedidas mudam (%d); topo em %g..%g", others, b[0], b[2]);
    // the same again changes nothing: no step
    int undos = g_mcp_undos;
    bool err = false;
    out = mcp_t_tool(&t.h, "uv_unwrap", args, &err);
    CHECK(!err && g_mcp_undos == undos, "repetir não cria passo: %s", out);
    free(out);
    out = mcp_t_uv_call(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"method\":\"reset\"}");
    free(out);
    static const char* const methods[] = { "smart", "sphere", "min_stretch" };
    for (int i = 0; i < 3; i++) {
        snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"method\":\"%s\"}", methods[i]);
        out = mcp_t_uv_call(&t, "uv_unwrap", args);
        CHECK(strstr(out, "\"faces\":6") && strstr(out, "\"islands\":"), "%s: %s", methods[i], out);
        free(out);
    }
    // refusals: nothing changes, no step
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"faces\":[6]}", "from 0 to 5");
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"faces\":[1,1]}", "repeats");
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"faces\":[]}", "empty");
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"method\":\"magic\"}", "angle_based");
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"margin\":2}", "margin");
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"method\":\"cube\",\"cube_size\":0}", "cube_size");
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"method\":\"cube\",\"margin\":0.1}", "margin");
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"path\":\"a.png\"}", "path");
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Cubo\",\"topo\":999999}", "get_mesh");
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Nada\"}", "Nada");
    t.h.access = MCP_ACCESS_READ;
    mcp_t_op_refused(&t, "uv_unwrap", "{\"object\":\"Cubo\"}", "read only");
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Cubo\",\"uv\":[0,0]}", "read only");
    scene_clear(&t.s);
}

static void test_mcp_set_uv(void) {
    printf("MCP: set_uv (ida e volta com get_mesh, malha sem UV, índices inválidos)\n");
    static McpTOp t;
    if (!mcp_t_op_begin(&t)) return;
    bool err = false;
    char* out = mcp_t_tool(&t.h, "create_mesh",
                           "{\"name\":\"Placa\",\"verts\":[0,0,0, 1,0,0, 1,1,0, 0,1,0, 2,0,0, 2,1,0],\"faces\":[[0,1,2,3],[1,4,5,2]]}", &err);
    CHECK(!err, "a placa sem UV: %s", out);
    free(out);
    t.obj = mcp_t_find(&t.s, "Placa");
    Mesh* m = mcp_t_op_mesh(&t);
    CHECK(!mesh_has_uv(m), "sem UV");
    // the second face's corners only (loops 4..7): the map is added, the first face gets the unit square
    out = mcp_t_uv_call(&t, "set_uv", "{\"object\":\"Placa\",\"start\":4,\"uv\":[0.125,0.25, 0.5,0.25, 0.5,0.75, 0.125,0.75]}");
    CHECK(strstr(out, "\"set\":4") && strstr(out, "\"topo\":"), "set: %s", out);
    free(out);
    out = mcp_t_tool(&t.h, "get_mesh", "{\"object\":\"Placa\",\"what\":\"faces\",\"fields\":[\"uv\"]}", &err);
    CHECK(!err && strstr(out, "\"uv\":[[0,0,1,0,1,1,0,1],[0.125,0.25,0.5,0.25,0.5,0.75,0.125,0.75]]"), "ida e volta: %s", out);
    free(out);
    out = mcp_t_uv_call(&t, "set_uv", "{\"object\":\"Placa\",\"uv\":[-1,2.5]}"); // start 0; outside [0,1] is valid UV
    free(out);
    m = mcp_t_op_mesh(&t);
    CHECK(m->uv[0][0] == -1.0f && m->uv[0][1] == 2.5f && m->uv[4][0] == 0.125f, "o canto 0");
    int undos = g_mcp_undos;
    out = mcp_t_tool(&t.h, "set_uv", "{\"object\":\"Placa\",\"uv\":[-1,2.5]}", &err);
    CHECK(!err && g_mcp_undos == undos, "o mesmo valor não cria passo: %s", out);
    free(out);
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Placa\"}", "uv");
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Placa\",\"uv\":[]}", "uv");
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Placa\",\"uv\":[0,0,1]}", "2 per element");
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Placa\",\"start\":8,\"uv\":[0,0]}", "from 0 to 7");
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Placa\",\"start\":-1,\"uv\":[0,0]}", "from 0 to 7");
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Placa\",\"start\":7,\"uv\":[0,0,1,1]}", "8 corners");
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Placa\",\"uv\":[0,2000000]}", "1e6");
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Placa\",\"uv\":[0,\"a\"]}", "not a number");
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Placa\",\"faces\":[0],\"uv\":[0,0]}", "faces");
    mcp_t_op_refused(&t, "set_uv", "{\"object\":\"Placa\",\"uv\":[0,0],\"topo\":999999}", "get_mesh");
    scene_clear(&t.s);
}

static void test_mcp_uv_cylinder(void) {
    printf("MCP: uv_unwrap num cilindro (projeção exata e desdobrar automático)\n");
    static McpTOp t;
    if (!mcp_t_op_begin(&t)) return;
    char args[2000] = "{\"name\":\"Tubo\",\"verts\":[";
    for (int i = 0; i < 16; i++) { // ring of 8: bottom (0..7) then top (8..15)
        float a = 2.0f * TL_PI * (float)(i % 8) / 8.0f + 0.1f;
        snprintf(args + strlen(args), sizeof args - strlen(args), "%s%.9g,%.9g,%d", i ? "," : "", cosf(a), sinf(a), i < 8 ? -1 : 1);
    }
    strcat(args, "],\"faces\":[");
    for (int i = 0; i < 8; i++)
        snprintf(args + strlen(args), sizeof args - strlen(args), "%s[%d,%d,%d,%d]", i ? "," : "", i, (i + 1) % 8, (i + 1) % 8 + 8, i + 8);
    strcat(args, "]}");
    bool err = false;
    char* out = mcp_t_tool(&t.h, "create_mesh", args, &err);
    CHECK(!err, "o tubo: %s", out);
    free(out);
    t.obj = mcp_t_find(&t.s, "Tubo");
    out = mcp_t_uv_call(&t, "uv_unwrap", "{\"object\":\"Tubo\",\"method\":\"cylinder\"}");
    CHECK(strstr(out, "\"faces\":8"), "cilindro: %s", out);
    free(out);
    Mesh* m = mcp_t_op_mesh(&t);
    // each face spans 1/8 of u, around the axis; v is one value per ring
    bool width = true, rings = true;
    float vlo = 0, vhi = 0;
    for (uint32_t f = 0; f < 8; f++) {
        float b[4];
        mcp_t_uv_box(m, f, b);
        if (!f) vlo = b[1], vhi = b[3];
        width &= fabsf(b[2] - b[0] - 0.125f) < 1e-5f;
        rings &= fabsf(b[1] - vlo) < 1e-5f && fabsf(b[3] - vhi) < 1e-5f && vhi - vlo > 0.1f;
        for (uint32_t i = 0; i < 4; i++) {
            uint32_t l = m->face_start[f] + i;
            rings &= fabsf(m->uv[l][1] - (m->co[m->loops[l]].z < 0 ? vlo : vhi)) < 1e-5f;
        }
    }
    CHECK(width && rings, "u de 1/8 por face (%d), v por anel %g..%g (%d)", width, vlo, vhi, rings);
    out = mcp_t_uv_call(&t, "uv_unwrap", "{\"object\":\"Tubo\",\"method\":\"auto\"}");
    m = mcp_t_op_mesh(&t);
    bool inside = true;
    for (uint32_t l = 0; l < m->loop_count; l++)
        inside &= m->uv[l][0] >= -1e-5f && m->uv[l][0] <= 1.0f + 1e-5f && m->uv[l][1] >= -1e-5f && m->uv[l][1] <= 1.0f + 1e-5f;
    CHECK(inside && strstr(out, "\"seams\":") && mesh_seam_count(m) > 0, "auto: costuras marcadas (%u) e em [0,1]: %s", mesh_seam_count(m), out);
    free(out);
    scene_clear(&t.s);
}

// End to end, as an AI does it: a board, a region chosen by faces, a second material with a texture computed from the
// UV (no file), the region unwrapped, then the picture from the top shows the texture there and only there.
static void test_mcp_uv_sticker(void) {
    printf("MCP: um adesivo numa região da placa, conferido pelo render_view\n");
    static McpTOp t;
    scene_init_empty(&t.s);
    t.h = mcp_t_host(&t.s, MCP_ACCESS_EDIT);
    g_mcp_undos = 0;
    char args[2000] = "{\"name\":\"Placa\",\"verts\":[";
    for (int y = 0; y < 5; y++)
        for (int x = 0; x < 5; x++) snprintf(args + strlen(args), sizeof args - strlen(args), "%s%d,%d,0", x || y ? "," : "", x - 2, y - 2);
    strcat(args, "],\"faces\":[");
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            snprintf(args + strlen(args), sizeof args - strlen(args), "%s[%d,%d,%d,%d]", x || y ? "," : "", y * 5 + x, y * 5 + x + 1,
                     y * 5 + x + 6, y * 5 + x + 5);
    strcat(args, "]}");
    static const char* const calls[][2] = {
        { "create_material", "{\"name\":\"Fundo\",\"base_color\":[0,0,0],\"emission_color\":[0,0,1],\"emission_strength\":1,\"assign_to\":[\"Placa\"]}" },
        { "create_material", "{\"name\":\"Adesivo\",\"base_color\":[0,0,0],\"emission_strength\":1}" },
        { "edit_material", "{\"material\":\"Adesivo\",\"add_nodes\":[{\"type\":\"ShaderNodeTexCoord\",\"name\":\"Coord\"},"
                           "{\"type\":\"ShaderNodeTexChecker\",\"name\":\"Xadrez\",\"inputs\":{\"Scale\":2,\"Color1\":[1,0,0],\"Color2\":[0,1,0]}}],"
                           "\"links\":[[\"Coord.UV\",\"Xadrez.Vector\"],[\"Xadrez.Color\",\"Principled BSDF.Emission Color\"]]}" },
        { "assign_material", "{\"objects\":[\"Placa\"],\"material\":\"Adesivo\",\"slot\":1}" },
        { "set_mesh_data", "{\"object\":\"Placa\",\"materials\":{\"faces\":[5,6,9,10],\"slot\":1}}" },
        { "set_data", "{\"values\":{\"scene.render.world_strength\":0}}" },
    };
    bool err = false;
    char* out = mcp_t_tool(&t.h, "create_mesh", args, &err);
    CHECK(!err, "a placa: %s", out);
    free(out);
    for (int i = 0; i < (int)(sizeof calls / sizeof calls[0]); i++) {
        out = mcp_t_tool(&t.h, calls[i][0], calls[i][1], &err);
        CHECK(!err && !strstr(out, "failed"), "%s: %s", calls[i][0], out);
        free(out);
    }
    t.obj = mcp_t_find(&t.s, "Placa");
    if (t.obj < 0) {
        scene_clear(&t.s);
        return;
    }
    // the region's UVs: the middle 2 m square of the board fills [0,1]
    out = mcp_t_uv_call(&t, "uv_unwrap", "{\"object\":\"Placa\",\"method\":\"cube\",\"cube_size\":2,\"faces\":[5,6,9,10]}");
    CHECK(strstr(out, "\"uv_bounds\":[0,0,1,1]"), "a região em [0,1]: %s", out);
    free(out);
    // top view 4 m wide: the quadrants of the region, then a point outside it
    static const float at[5][2] = { { -0.5f, -0.5f }, { 0.5f, -0.5f }, { 0.5f, 0.5f }, { -0.5f, 0.5f }, { 1.5f, 1.5f } };
    uint8_t px[2][5][3] = { 0 };
    for (int pass = 0; pass < 2; pass++) {
        char text[2048];
        int w = 0, h = 0;
        uint8_t* img = mcp_t_view(&t.h, "{\"views\":[\"top\"],\"ortho_size\":4,\"max_size\":256,\"samples\":4}", &w, &h, text, sizeof text);
        CHECK(img && w == 256 && h == 256, "a foto %dx%d: %s", w, h, text);
        for (int i = 0; img && w == 256 && h == 256 && i < 5; i++) {
            int x = (int)((at[i][0] / 4.0f + 0.5f) * 256), y = (int)((0.5f - at[i][1] / 4.0f) * 256);
            memcpy(px[pass][i], img + 4 * (y * 256 + x), 3);
        }
        free(img);
        if (pass) break;
        // then, corner by corner, the same region as a strip u 0..1, v 0..0.5: two cells side by side
        static const uint32_t faces[4] = { 5, 6, 9, 10 };
        for (int k = 0; k < 4; k++) {
            const Mesh* m = mcp_t_op_mesh(&t);
            uint32_t first = m->face_start[faces[k]];
            char uv[500];
            snprintf(uv, sizeof uv, "{\"object\":\"Placa\",\"start\":%u,\"uv\":[", first);
            for (uint32_t i = 0; i < 4; i++) {
                vec3 p = m->co[m->loops[first + i]];
                snprintf(uv + strlen(uv), sizeof uv - strlen(uv), "%s%g,%g", i ? "," : "", (p.x + 1) / 2, (p.y + 1) / 4);
            }
            snprintf(uv + strlen(uv), sizeof uv - strlen(uv), "]}");
            free(mcp_t_uv_call(&t, "set_uv", uv));
        }
    }
    bool red[2][5], colored = true;
    for (int p = 0; p < 2; p++)
        for (int i = 0; i < 5; i++) {
            red[p][i] = px[p][i][0] > px[p][i][1] + 40;
            if (i < 4) colored &= (red[p][i] && px[p][i][0] > 60) || (px[p][i][1] > 60 && px[p][i][1] > px[p][i][0] + 40);
        }
    CHECK(colored, "os 4 quadrantes da região mostram o xadrez");
    CHECK(red[0][0] == red[0][2] && red[0][1] == red[0][3] && red[0][0] != red[0][1], "[0,1]: xadrez 2x2");
    CHECK(red[1][0] == red[1][3] && red[1][1] == red[1][2] && red[1][0] != red[1][1], "faixa v 0..0,5: duas colunas");
    for (int p = 0; p < 2; p++)
        CHECK(px[p][4][2] > 60 && px[p][4][2] > px[p][4][0] + 40 && px[p][4][2] > px[p][4][1] + 40, "fora da região: o fundo azul");
    scene_clear(&t.s);
}

static void test_mcp_uv_all(void) {
    test_mcp_uv_cube();
    test_mcp_set_uv();
    test_mcp_uv_cylinder();
    test_mcp_uv_sticker();
}
