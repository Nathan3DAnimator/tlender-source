// Texture display in the Solid viewport (2026-10-21): the UV Grid image, the image a material shows, what each slot
// draws and the textured vertex/index data (included by test_core.c, after test_uv.c).
#include "viewtex.h"

static uint32_t grid_px(const uint32_t* tx, int size, int x, int y) { return tx[(size_t)y * size + x]; }

static void test_viewtex_grid(void) {
    printf("\n[viewtex: grade UV]\n");
    int n = VIEWTEX_GRID_SIZE, cell = n / VIEWTEX_GRID_CELLS;
    uint32_t* tx = malloc(sizeof *tx * n * n);
    memset(tx, 0, sizeof *tx * n * n);
    viewtex_uv_grid(tx, n);
    bool opaque = true;
    for (int i = 0; i < n * n && opaque; i++) opaque = (tx[i] >> 24) == 0xFF;
    CHECK(opaque, "grade opaca");
    // A hue per column: the centers of the cells of row 0 are all different colors.
    int distinct = 0;
    for (int a = 0; a < VIEWTEX_GRID_CELLS; a++) {
        bool unique = true;
        for (int b = 0; b < VIEWTEX_GRID_CELLS; b++)
            if (a != b && grid_px(tx, n, a * cell + cell / 2 + 3, cell / 2) == grid_px(tx, n, b * cell + cell / 2 + 3, cell / 2))
                unique = false;
        distinct += unique;
    }
    CHECK(distinct == VIEWTEX_GRID_CELLS, "%d de %d colunas com cor própria", distinct, VIEWTEX_GRID_CELLS);
    // Neither mirror image nor the half turn equals the grid (flipped or rotated islands show).
    size_t diff_x = 0, diff_y = 0, diff_r = 0;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            uint32_t p = grid_px(tx, n, x, y);
            diff_x += p != grid_px(tx, n, n - 1 - x, y);
            diff_y += p != grid_px(tx, n, x, n - 1 - y);
            diff_r += p != grid_px(tx, n, n - 1 - x, n - 1 - y);
        }
    CHECK(diff_x > (size_t)n * n / 4 && diff_y > (size_t)n * n / 4 && diff_r > (size_t)n * n / 4,
          "espelhos e meia volta diferem (%zu, %zu, %zu texels)", diff_x, diff_y, diff_r);
    // Cell A1 (bottom left; row 0 is the bottom): its label box sits at the cell's top-left corner, with the top row
    // of the "A" (0x0E: columns 1-3) in ink.
    int px = cell / 32, line = n / 512, x0 = line + 2 * px, top = cell - line - 2 * px;
    uint32_t box = grid_px(tx, n, x0 + px / 2, top - px / 2), ink = grid_px(tx, n, x0 + (2 + 2) * px + px / 2, top - 2 * px - px / 2);
    uint32_t blank = grid_px(tx, n, x0 + 2 * px + px / 2, top - 2 * px - px / 2); // column 0 of the A's top row
    CHECK((box & 0xFF) > 230 && (ink & 0xFF) < 30 && blank == box, "rótulo A1 no canto superior esquerdo da célula de baixo "
          "(caixa %08X, tinta %08X, vazio %08X)", box, ink, blank);
    // Cell borders are dark.
    uint32_t border = grid_px(tx, n, cell, cell / 2 + 7);
    CHECK((border & 0xFF) < 60 && ((border >> 8) & 0xFF) < 60, "borda das células escura (%08X)", border);
    free(tx);
}

// tlender_tests viewtex-png: in the current folder, the UV grid as uv_grid.png (top row first) and a scene to look at
// the Texture color in the app (viewtex_demo.tlend): the startup cube with an image (viewtex_demo.png, 256 x 128, top
// half white with a black arrow up) on its Base Color and a second red slot on two faces, and a UV sphere whose image
// file is missing (magenta).
static int dump_viewtex_png(void) {
    int n = VIEWTEX_GRID_SIZE;
    uint32_t* tx = malloc(sizeof *tx * n * n);
    uint32_t* flip = malloc(sizeof *flip * n * n);
    viewtex_uv_grid(tx, n);
    for (int y = 0; y < n; y++) memcpy(flip + (size_t)y * n, tx + (size_t)(n - 1 - y) * n, sizeof *tx * n);
    bool ok = png_write_rgba("uv_grid.png", (const uint8_t*)flip, n, n);
    printf("uv_grid.png: %s\n", ok ? "gravado" : "falhou");
    free(tx);
    free(flip);

    enum { W = 256, H = 128 };
    static uint8_t img[W * H * 4];
    for (int y = 0; y < H; y++) // PNG rows top first
        for (int x = 0; x < W; x++) {
            uint8_t* p = img + ((size_t)y * W + x) * 4;
            bool top = y < H / 2;
            int ax = abs(x - W / 2);
            bool arrow = (y >= 8 && y < 40 && ax <= (y - 8)) || (y >= 40 && y < 120 && ax < 10);
            p[0] = arrow ? 0 : (top ? 255 : (uint8_t)(x * 255 / W));
            p[1] = arrow ? 0 : (top ? 255 : 90);
            p[2] = arrow ? 0 : (top ? 255 : (uint8_t)(255 - x * 255 / W));
            p[3] = 255;
        }
    char demo_png[TL_IMAGE_PATH_LEN] = "viewtex_demo.png", missing[TL_IMAGE_PATH_LEN] = "viewtex_missing.png";
#ifdef _WIN32
    _fullpath(demo_png, "viewtex_demo.png", sizeof demo_png);
    _fullpath(missing, "viewtex_missing.png", sizeof missing);
#endif
    ok &= png_write_rgba(demo_png, img, W, H);
    Scene s;
    scene_init_default(&s);
    Object* cube = &s.objects[0];
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) cube = &s.objects[i];
    NodeTree* t = s.materials[object_material(cube, 0)].tree;
    int node = nodetree_add_node(t, NODE_TEX_IMAGE, -300, 0);
    snprintf(t->nodes[node].image, sizeof t->nodes[node].image, "%s", demo_png);
    nodetree_link(t, node, 0, nodetree_surface_principled(t), 0);
    int red = scene_add_material(&s, "Vermelho");
    s.materials[red].tree->nodes[nodetree_surface_principled(s.materials[red].tree)].in[0][1] = 0.05f;
    s.materials[red].tree->nodes[nodetree_surface_principled(s.materials[red].tree)].in[0][2] = 0.05f;
    object_add_slot(cube);
    cube->mat_slots[1] = red;
    Mesh* cm = &s.meshes[cube->mesh];
    cm->face_mat[0] = cm->face_mat[1] = 1;
    int sphere = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(3, 0, 0));
    int mat = scene_add_material(&s, "Sem arquivo");
    NodeTree* st = s.materials[mat].tree;
    node = nodetree_add_node(st, NODE_TEX_IMAGE, -300, 0);
    snprintf(st->nodes[node].image, sizeof st->nodes[node].image, "%s", missing);
    object_set_material(&s.objects[sphere], mat);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool saved = scene_save_file(&s, &v, "viewtex_demo.tlend", err, sizeof err);
    printf("viewtex_demo.tlend: %s %s\n", saved ? "gravado" : "falhou", err);
    scene_clear(&s);
    return ok && saved ? 0 : 1;
}

static void test_viewtex_material(void) {
    printf("\n[viewtex: imagem do material e slots]\n");
    Scene s;
    scene_init_empty(&s);
    int oi = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Object* o = &s.objects[oi];
    o->color[0] = 0.25f;
    o->color[1] = 0.5f;
    o->color[2] = 0.75f;
    ViewTexSlot ts = viewtex_slot(&s, o, 0, SOLID_COLOR_TEXTURE);
    CHECK(!ts.image && !ts.grid && ts.color[0] == 0.25f && ts.color[2] == 0.75f, "sem material: cor do objeto");
    ts = viewtex_slot(&s, o, 0, SOLID_COLOR_UV_GRID);
    CHECK(ts.grid && ts.color[0] == 1.0f && ts.color[1] == 1.0f, "Grade UV: grade em branco");

    int mi = scene_add_material(&s, "Mat");
    object_set_material(o, mi);
    Material* m = &s.materials[mi];
    CHECK(viewtex_material_image(m) == NULL, "material padrão sem imagem");
    float base[3];
    material_viewport_color(m, base);
    ts = viewtex_slot(&s, o, 0, SOLID_COLOR_TEXTURE);
    CHECK(!ts.image && fabsf(ts.color[0] - base[0]) < 1e-6f && fabsf(ts.color[1] - base[1]) < 1e-6f,
          "sem imagem: cor do material (%.2f %.2f %.2f)", ts.color[0], ts.color[1], ts.color[2]);

    NodeTree* t = m->tree;
    int principled = nodetree_surface_principled(t);
    int a = nodetree_add_node(t, NODE_TEX_IMAGE, -300, 0);
    int b = nodetree_add_node(t, NODE_TEX_IMAGE, -300, 300);
    CHECK(a >= 0 && b >= 0, "nós de imagem adicionados");
    snprintf(t->nodes[a].image, sizeof t->nodes[a].image, "tlender_test_viewtex_a.png");
    snprintf(t->nodes[b].image, sizeof t->nodes[b].image, "tlender_test_viewtex_missing.png");
    t->active = principled;
    const char* p = viewtex_material_image(m);
    CHECK(p && strcmp(p, "tlender_test_viewtex_a.png") == 0, "ativo não é imagem: a primeira (%s)", p ? p : "NULL");
    t->active = b;
    p = viewtex_material_image(m);
    CHECK(p && strcmp(p, "tlender_test_viewtex_missing.png") == 0, "nó de imagem ativo (%s)", p ? p : "NULL");
    t->nodes[b].image[0] = '\0';
    p = viewtex_material_image(m);
    CHECK(p && strcmp(p, "tlender_test_viewtex_a.png") == 0, "ativo sem arquivo: a primeira com arquivo");

    // A real image (2 x 2) and a missing file.
    uint8_t rgba[16] = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255 };
    CHECK(png_write_rgba("tlender_test_viewtex_a.png", rgba, 2, 2), "PNG de teste gravado");
    image_cache_reload("tlender_test_viewtex_a.png");
    ts = viewtex_slot(&s, o, 0, SOLID_COLOR_TEXTURE);
    CHECK(ts.image && ts.image->width == 2 && ts.color[0] == 1.0f && ts.color[1] == 1.0f && ts.color[2] == 1.0f,
          "com imagem: a imagem em branco");
    ts = viewtex_slot(&s, o, 0, SOLID_COLOR_OBJECT);
    CHECK(!ts.image, "cor Objeto não carrega imagem");
    t->active = b;
    snprintf(t->nodes[b].image, sizeof t->nodes[b].image, "tlender_test_viewtex_missing.png");
    ts = viewtex_slot(&s, o, 0, SOLID_COLOR_TEXTURE);
    CHECK(!ts.image && ts.color[0] == 1.0f && ts.color[1] == 0.0f && ts.color[2] == 1.0f, "arquivo que falha: magenta");

    // Slots past the last use the last one; an empty slot uses the object color.
    t->nodes[b].image[0] = '\0';
    object_add_slot(o); // slot 1, empty
    ts = viewtex_slot(&s, o, 1, SOLID_COLOR_TEXTURE);
    CHECK(!ts.image && ts.color[0] == 0.25f, "slot vazio: cor do objeto");
    ts = viewtex_slot(&s, o, 9, SOLID_COLOR_TEXTURE);
    CHECK(!ts.image && ts.color[0] == 0.25f, "slot além do último: o último");
    ts = viewtex_slot(&s, o, 0, SOLID_COLOR_TEXTURE);
    CHECK(ts.image != NULL, "slot 0 continua com a imagem");
    image_cache_clear();
    remove("tlender_test_viewtex_a.png");
    scene_clear(&s);
}

static void test_viewtex_buffers(void) {
    printf("\n[viewtex: vértices e triângulos por slot]\n");
    Scene s;
    scene_init_empty(&s);
    int oi = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[oi].mesh];
    for (uint32_t f = 0; f < m->face_count; f++) m->face_mat[f] = (uint16_t)(f % 2);
    m->face_mat[5] = TL_MAX_SLOTS + 24; // past the last slot: clamped to TL_MAX_SLOTS - 1
    uint32_t* idx = malloc(sizeof *idx * m->rindex_count);
    uint32_t first[TL_MAX_SLOTS], count[TL_MAX_SLOTS];
    viewtex_group_triangles(m, idx, first, count);
    CHECK(count[0] == 18 && count[1] == 12 && count[TL_MAX_SLOTS - 1] == 6, "índices por slot %u/%u/%u", count[0], count[1],
          count[TL_MAX_SLOTS - 1]);
    uint32_t total = 0;
    bool ordered = true, right_slot = true;
    for (int k = 0; k < TL_MAX_SLOTS; k++) {
        if (count[k] && first[k] != total) ordered = false;
        total += count[k];
        for (uint32_t i = first[k]; i < first[k] + count[k]; i++) {
            // render vertex -> its face: render vertices are the corners in face order
            uint32_t v = idx[i], f = 0;
            while (f + 1 < m->face_count && m->face_start[f + 1] <= v) f++;
            int slot = m->face_mat[f] < TL_MAX_SLOTS ? m->face_mat[f] : TL_MAX_SLOTS - 1;
            if (slot != k) right_slot = false;
        }
    }
    CHECK(total == m->rindex_count && ordered, "grupos contíguos cobrindo os %u índices", m->rindex_count);
    CHECK(right_slot, "cada triângulo no grupo do slot da sua face");
    // Same triangles: the sum of the indices is kept.
    uint64_t s0 = 0, s1 = 0;
    for (uint32_t i = 0; i < m->rindex_count; i++) {
        s0 += m->rindices[i];
        s1 += idx[i];
    }
    CHECK(s0 == s1, "mesmos triângulos");
    free(idx);

    float* vb = malloc(sizeof(float) * VIEWTEX_VERTEX_FLOATS * m->rvert_count);
    viewtex_vertices(m, vb);
    bool same = m->rvert_count == m->loop_count;
    for (uint32_t i = 0; i < m->rvert_count && same; i++) {
        const float* o = vb + (size_t)i * VIEWTEX_VERTEX_FLOATS;
        same = memcmp(o, m->rverts[i].pos, sizeof(float) * 3) == 0 && memcmp(o + 3, m->rverts[i].nrm, sizeof(float) * 3) == 0 &&
               o[6] == m->uv[i][0] && o[7] == m->uv[i][1];
    }
    bool any_uv = false;
    for (uint32_t i = 0; i < m->loop_count; i++) any_uv |= m->uv[i][0] != 0.0f || m->uv[i][1] != 0.0f;
    CHECK(same && any_uv, "vértice i = canto i: posição, normal e UV do loop");
    free(vb);
    scene_clear(&s);
}

static void test_viewtex_all(void) {
    test_viewtex_grid();
    test_viewtex_material();
    test_viewtex_buffers();
}
