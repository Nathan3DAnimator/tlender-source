// UDIM images (2026-10-22): tile paths and Blender's detection, the tile list of an image (open, add / remove / fill,
// generated tiles, save, Source Single <-> UDIM), the .tlend v28 lines, and the render (the tile under the UVs, a
// missing tile, CPU x GPU, against Cycles: tests/data/udim from tools/cycles_udim.py). Included by test_core.c after the
// other tests (uses the render helpers of test_shading.c and the JSON reader of test_blend_import.c).
#include "imagelib.h"
#include "io_common.h"

#define UDIM_DIR "udim_test"

// A size x size PNG of one color (RGBA bytes).
static bool udim_write_png(const char* path, int size, uint8_t r, uint8_t g, uint8_t b) {
    uint8_t* px = malloc((size_t)size * size * 4);
    if (!px) return false;
    for (int i = 0; i < size * size; i++) {
        px[i * 4] = r;
        px[i * 4 + 1] = g;
        px[i * 4 + 2] = b;
        px[i * 4 + 3] = 255;
    }
    bool ok = png_write_rgba(path, px, size, size);
    free(px);
    return ok;
}

static bool udim_exists(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static void test_udim_paths(void) {
    printf("\n[UDIM: caminhos e tokens]\n");
    char out[TL_IMAGE_PATH_LEN];
    CHECK(image_tile_tokenize("C:/tex/brick.1001.png", out, sizeof out) && strcmp(out, "C:/tex/brick.<UDIM>.png") == 0,
          "brick.1001.png -> %s", out);
    CHECK(image_tile_tokenize("C:\\a.1002\\tex_2048_1011.png", out, sizeof out) &&
              strcmp(out, "C:\\a.1002\\tex_2048_<UDIM>.png") == 0,
          "o último número de 4 dígitos do nome, não da pasta: %s", out);
    CHECK(image_tile_tokenize("photo_2024_01.png", out, sizeof out) && strcmp(out, "photo_<UDIM>_01.png") == 0,
          "1000-2999 entre separadores (o regex do Blender): %s", out);
    CHECK(image_tile_tokenize("a_u1_v1.png", out, sizeof out) && strcmp(out, "a_<UVTILE>.png") == 0, "u1_v1 -> %s", out);
    CHECK(image_tile_tokenize("x/b.<UDIM>.png", out, sizeof out) && strcmp(out, "x/b.<UDIM>.png") == 0, "já com token");
    CHECK(!image_tile_tokenize("brick.png", out, sizeof out) && !image_tile_tokenize("t1001.png", out, sizeof out) &&
              !image_tile_tokenize("a.3001.png", out, sizeof out),
          "sem número de tile: não vira UDIM");
    image_tile_key("C:/t/b.<UDIM>.png", 1012, out, sizeof out);
    CHECK(strcmp(out, "C:/t/b.1012.png") == 0, "tile 1012: %s", out);
    image_tile_key("b_<UVTILE>.png", 1012, out, sizeof out);
    CHECK(strcmp(out, "b_u2_v2.png") == 0, "UVTILE 1012 = u2_v2: %s", out);
    image_tile_key("b_<UVTILE>.png", 1001, out, sizeof out);
    CHECK(strcmp(out, "b_u1_v1.png") == 0, "UVTILE 1001 = u1_v1: %s", out);
    CHECK(image_key_is_tiled("a.<UDIM>.png") && image_key_is_tiled("a_<UVTILE>.png") && !image_key_is_tiled("a.1001.png"),
          "chave com token = UDIM");
}

static void test_udim_detect(void) {
    printf("\n[UDIM: detecção dos tiles na pasta]\n");
    io_make_dir(UDIM_DIR);
    io_make_dir(UDIM_DIR "/a");
    io_make_dir(UDIM_DIR "/bad");
    io_make_dir(UDIM_DIR "/uv");
    const int nums[4] = { 1001, 1002, 1011, 1012 };
    for (int i = 0; i < 4; i++) {
        char p[128];
        snprintf(p, sizeof p, UDIM_DIR "/a/brick.%d.png", nums[i]);
        CHECK(udim_write_png(p, 4 + 4 * (i & 1), (uint8_t)(60 * i), 100, 200), "PNG %s", p);
    }
    udim_write_png(UDIM_DIR "/a/brick.1001.jpg.png", 4, 0, 0, 0); // another suffix: not a tile of brick.<UDIM>.png
    udim_write_png(UDIM_DIR "/a/plain.png", 4, 0, 0, 0);
    udim_write_png(UDIM_DIR "/a/other.1003.png", 4, 0, 0, 0);
    int t[16];
    int n = image_detect_tiles(UDIM_DIR "/a/brick.<UDIM>.png", t, 16);
    CHECK(n == 4 && t[0] == 1001 && t[1] == 1002 && t[2] == 1011 && t[3] == 1012, "4 tiles achados, em ordem (%d)", n);
    udim_write_png(UDIM_DIR "/bad/x.1001.png", 4, 0, 0, 0);
    udim_write_png(UDIM_DIR "/bad/x.2500.png", 4, 0, 0, 0);
    CHECK(image_detect_tiles(UDIM_DIR "/bad/x.<UDIM>.png", t, 16) == -1, "um arquivo fora de 1001-2000: não é UDIM");
    udim_write_png(UDIM_DIR "/uv/c_u1_v1.png", 4, 0, 0, 0);
    udim_write_png(UDIM_DIR "/uv/c_u2_v1.png", 4, 0, 0, 0);
    udim_write_png(UDIM_DIR "/uv/c_u1_v3.png", 4, 0, 0, 0);
    n = image_detect_tiles(UDIM_DIR "/uv/c_<UVTILE>.png", t, 16);
    CHECK(n == 3 && t[0] == 1001 && t[1] == 1002 && t[2] == 1021, "UVTILE: u1_v1, u2_v1, u1_v3 = 1001, 1002, 1021 (%d)", n);
    CHECK(image_detect_tiles(UDIM_DIR "/a/none.<UDIM>.png", t, 16) == -1, "nenhum arquivo: -1");

    // The cache: a tiled key lists its tiles (each one an image of its own)
    image_cache_reload(UDIM_DIR "/a/brick.<UDIM>.png");
    const TlImage* im = image_cache_get(UDIM_DIR "/a/brick.<UDIM>.png");
    CHECK(im && !im->texels && im->tile_count == 4 && im->width == 4 && im->height == 4, "cache: 4 tiles, tamanho do 1º");
    const TlImage* t12 = image_tile_get(im, 1012);
    CHECK(t12 && t12->texels && t12->width == 8 && (t12->texels[0] & 0xFF) == 180, "tile 1012: 8 x 8, a cor dele");
    CHECK(image_tile_get(im, 1003) == NULL, "tile 1003 não existe");
    const TlImage* plain = image_cache_get(UDIM_DIR "/a/brick.1002.png");
    CHECK(image_tile_get(plain, 1001) == plain && image_tile_get(plain, 1002) == NULL, "imagem comum = tile 1001");
    int rev = im->revision;
    ImageTileSource src[2] = { { 1001, "" }, { 1003, "" } };
    image_tile_key(im->path, 1001, src[0].key, sizeof src[0].key);
    image_tile_key(im->path, 1003, src[1].key, sizeof src[1].key);
    image_cache_set_tiles(im->path, src, 2);
    CHECK(im->tile_count == 2 && im->revision != rev && im->tiles_given, "lista dada troca os tiles (revisão nova)");
    rev = im->revision;
    image_cache_set_tiles(im->path, src, 2);
    CHECK(im->revision == rev, "a mesma lista não muda nada");
    CHECK(image_tile_get(im, 1003) && !image_tile_get(im, 1003)->texels, "tile sem arquivo: sem pixels");
    image_cache_reload(UDIM_DIR "/a/brick.1001.png");
    CHECK(im->revision != rev, "recarregar um tile muda a revisão da imagem UDIM");
}

static void test_udim_library(void) {
    printf("\n[UDIM: lista de imagens e tiles]\n");
    Scene s;
    scene_init_empty(&s);
    int i = imagelib_open(&s, UDIM_DIR "/a/brick.1001.png", IMAGE_COLORSPACE_SRGB);
    CHECK(i == 0 && imagelib_is_tiled(&s.images[0]) && strcmp(s.images[0].path, UDIM_DIR "/a/brick.<UDIM>.png") == 0 &&
              strcmp(s.images[0].name, "brick.<UDIM>.png") == 0,
          "abrir brick.1001.png: imagem UDIM \"%s\"", i >= 0 ? s.images[i].name : "");
    CHECK(s.images[0].tile_count == 4 && s.images[0].tiles[3].number == 1012, "4 tiles detectados (%d)", s.images[0].tile_count);
    CHECK(imagelib_open(&s, UDIM_DIR "/a/brick.1012.png", 0) == 0, "abrir outro tile: a mesma imagem");
    int p = imagelib_open(&s, UDIM_DIR "/a/plain.png", 0);
    CHECK(p == 1 && !imagelib_is_tiled(&s.images[1]), "outro arquivo: imagem comum");
    int one = imagelib_open(&s, UDIM_DIR "/bad/x.1001.png", 0);
    CHECK(one >= 0 && !imagelib_is_tiled(&s.images[one]), "pasta com tile fora da faixa: imagem comum");

    SceneImage* im = &s.images[0];
    CHECK(imagelib_tile_next_free(im) == 1003, "próximo número livre: 1003 (%d)", imagelib_tile_next_free(im));
    ImageGen g;
    imagegen_default(&g);
    g.width = g.height = 16;
    g.color[0] = 1.0f;
    int made = imagelib_tile_add(&s, 0, 1003, 2, "Rosto", true, &g);
    im = &s.images[0];
    CHECK(made == 2 && im->tile_count == 6 && im->tiles[2].number == 1003 && im->tiles[3].number == 1004 &&
              im->tiles[2].generated && strcmp(im->tiles[3].label, "Rosto") == 0 && im->active_tile == 3,
          "Adicionar tile: 1003 e 1004 preenchidos, o último fica ativo (%d)", im->active_tile);
    CHECK(imagelib_tile_add(&s, 0, 1004, 1, NULL, false, NULL) == 0, "número já usado: nada");
    CHECK(im->tiles[2].gen.id != im->tiles[3].gen.id, "cada tile gerado tem a sua chave");
    imagelib_sync(&s); // nothing uses it: only an image something showed goes to the cache
    const TlImage* c = imagelib_cache_get(&s, 0);
    const TlImage* t3 = image_tile_get(c, 1003);
    CHECK(c && c->tile_count == 6 && t3 && t3->texels && t3->width == 16 && (t3->texels[0] & 0xFF) == 255,
          "cache: o tile preenchido tem os pixels gerados");
    CHECK(imagelib_tile_remove(&s, 0, 2) && s.images[0].tile_count == 5 && imagelib_tile_find(&s.images[0], 1003) < 0,
          "Remover tile");
    imagelib_sync(&s);
    CHECK(c->tile_count == 5 && !image_tile_get(c, 1003), "o cache segue a lista no sync");
    char lb[64];
    imagelib_tile_set_label(&s, 0, 0, "Corpo");
    CHECK(strcmp(imagelib_tile_label(&s.images[0].tiles[0], lb, sizeof lb), "Corpo") == 0 &&
              strcmp(imagelib_tile_label(&s.images[0].tiles[1], lb, sizeof lb), "1002") == 0,
          "rótulo, senão o número");
    imagelib_tile_fill(&s, 0, 1, &g);
    CHECK(s.images[0].tiles[1].generated && s.images[0].tiles[1].gen.width == 16, "Preencher tile");

    // Undo copies the tiles
    SceneImage* copy = NULL;
    int cn = 0;
    CHECK(imagelib_copy(&copy, &cn, s.images, s.image_count) && cn == s.image_count && copy[0].tiles != s.images[0].tiles &&
              copy[0].tile_count == 5 && memcmp(copy[0].tiles, s.images[0].tiles, sizeof *copy[0].tiles * 5) == 0,
          "cópia (desfazer) leva os tiles");
    imagelib_free_tiles(copy, cn);
    free(copy);

    // Generated UDIM image (New Image > Tiled), filled tiles, then saved as files
    float col[4] = { 0.0f, 1.0f, 0.0f, 1.0f };
    int gi = imagelib_new_generated_tiled(&s, "Pele", IMAGE_GEN_BLANK, 8, 8, col);
    CHECK(gi >= 0 && imagelib_is_tiled(&s.images[gi]) && imagelib_is_generated(s.images[gi].path) &&
              s.images[gi].tile_count == 1 && s.images[gi].tiles[0].generated,
          "Nova imagem com Tiled: tile 1001 gerado (%s)", gi >= 0 ? s.images[gi].path : "");
    g.color[0] = 0.0f;
    g.color[2] = 1.0f;
    imagelib_tile_add(&s, gi, 1002, 1, NULL, true, &g);
    imagelib_tile_add(&s, gi, 1011, 1, NULL, false, NULL); // a tile with nothing: no pixels until filled
    int mi = scene_add_material(&s, "M");
    int nn = nodetree_add_node(s.materials[mi].tree, NODE_TEX_IMAGE, 0, 0);
    imagelib_assign(&s, &s.materials[mi].tree->nodes[nn], gi);
    imagelib_sync(&s);
    const TlImage* gc = image_cache_get(s.images[gi].path);
    CHECK(gc && gc->tile_count == 3 && image_tile_get(gc, 1001)->texels && (image_tile_get(gc, 1001)->texels[0] >> 8 & 0xFF) == 255 &&
              image_tile_get(gc, 1011) == NULL,
          "usada por um node: no cache, tile vazio sem pixels");
    char err[256] = "";
    io_make_dir(UDIM_DIR "/out");
    CHECK(imagelib_save_tiles(&s, gi, UDIM_DIR "/out/pele.png", err, sizeof err), "Salvar tiles: %s", err);
    CHECK(udim_exists(UDIM_DIR "/out/pele.1001.png") && udim_exists(UDIM_DIR "/out/pele.1002.png") &&
              !udim_exists(UDIM_DIR "/out/pele.1011.png"),
          "um PNG por tile com pixels");
    CHECK(strcmp(s.images[gi].path, UDIM_DIR "/out/pele.<UDIM>.png") == 0 && !s.images[gi].tiles[0].generated &&
              strcmp(s.materials[mi].tree->nodes[nn].image, s.images[gi].path) == 0,
          "a imagem e o node apontam para os arquivos (%s)", s.images[gi].path);
    imagelib_sync(&s);
    gc = image_cache_get(s.images[gi].path);
    const TlImage* f2 = image_tile_get(gc, 1002);
    CHECK(f2 && f2->texels && (f2->texels[0] >> 16 & 0xFF) == 255 && (f2->texels[0] & 0xFF) == 0, "tile 1002 lido do arquivo");

    // Source: Single <-> UDIM Tiles
    CHECK(imagelib_set_tiled(&s, p, false) && !imagelib_set_tiled(&s, p, true), "nome sem número de tile: não vira UDIM");
    int q = imagelib_add(&s, UDIM_DIR "/uv/c_u1_v1.png", NULL, 0);
    CHECK(imagelib_set_tiled(&s, q, true) && strcmp(s.images[q].path, UDIM_DIR "/uv/c_<UVTILE>.png") == 0 &&
              s.images[q].tile_count == 3,
          "comum -> UDIM: token e tiles detectados (%d)", s.images[q].tile_count);
    CHECK(imagelib_set_tiled(&s, q, false) && strcmp(s.images[q].path, UDIM_DIR "/uv/c_u1_v1.png") == 0 &&
              s.images[q].tile_count == 0,
          "UDIM -> comum: o arquivo do tile 1001");
    int gp = imagelib_new_generated(&s, "G", IMAGE_GEN_UV_GRID, 8, 8, NULL);
    char before[TL_IMAGE_PATH_LEN];
    snprintf(before, sizeof before, "%s", s.images[gp].path);
    CHECK(imagelib_set_tiled(&s, gp, true) && s.images[gp].tile_count == 1 && imagelib_set_tiled(&s, gp, false) &&
              strcmp(s.images[gp].path, before) == 0,
          "gerada -> UDIM -> comum: a mesma imagem");
    imagelib_remove(&s, 0);
    CHECK(s.image_count > 0 && !imagelib_is_tiled(&s.images[0]), "excluir uma imagem UDIM");
    scene_clear(&s);
}

static void test_udim_file(void) {
    printf("\n[UDIM: .tlend v28]\n");
    Scene s;
    scene_init_default(&s);
    int i = imagelib_open(&s, UDIM_DIR "/a/brick.1001.png", IMAGE_COLORSPACE_NONCOLOR);
    ImageGen g;
    imagegen_default(&g);
    g.type = IMAGE_GEN_COLOR_GRID;
    g.width = 32;
    g.height = 16;
    imagelib_tile_add(&s, i, 1005, 1, "Mão esquerda", true, &g);
    s.images[i].active_tile = 2;
    float col[4] = { 0.5f, 0.25f, 0.125f, 1.0f };
    imagelib_new_generated_tiled(&s, "Gerada UDIM", IMAGE_GEN_BLANK, 8, 4, col);
    imagelib_sync(&s);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = UDIM_DIR "/udim.tlend";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar: %s", err);
    Scene l;
    scene_init_empty(&l);
    CHECK(scene_load_file(&l, &v, path, err, sizeof err), "abrir v28: %s", err);
    bool same = l.image_count == s.image_count;
    for (int k = 0; same && k < s.image_count; k++) {
        const SceneImage *a = &s.images[k], *b = &l.images[k];
        same = strcmp(a->path, b->path) == 0 && a->tile_count == b->tile_count && a->active_tile == b->active_tile;
        for (int t = 0; same && t < a->tile_count; t++)
            same = a->tiles[t].number == b->tiles[t].number && a->tiles[t].generated == b->tiles[t].generated &&
                   strcmp(a->tiles[t].label, b->tiles[t].label) == 0 && a->tiles[t].gen.type == b->tiles[t].gen.type &&
                   a->tiles[t].gen.width == b->tiles[t].gen.width && a->tiles[t].gen.id == b->tiles[t].gen.id &&
                   memcmp(a->tiles[t].gen.color, b->tiles[t].gen.color, sizeof a->tiles[t].gen.color) == 0;
    }
    CHECK(same, "tiles iguais depois de abrir (números, rótulos com espaço, gerados, ativo)");
    scene_clear(&l);

    // An older file has no tile lines: the tiles come from the folder again
    imagelib_free_tiles(s.images, s.image_count);
    for (int k = 0; k < s.image_count; k++) s.images[k].active_tile = 0;
    CHECK(scene_save_file(&s, &v, path, err, sizeof err) && imagelib_patch_version(path, 20), "gravar sem os tiles, como v20");
    scene_init_empty(&l);
    CHECK(scene_load_file(&l, &v, path, err, sizeof err), "abrir v20: %s", err);
    int b = imagelib_find(&l, UDIM_DIR "/a/brick.<UDIM>.png");
    CHECK(b >= 0 && l.images[b].tile_count == 4 && l.images[b].colorspace == IMAGE_COLORSPACE_NONCOLOR,
          "v20: os tiles detectados da pasta (%d)", b >= 0 ? l.images[b].tile_count : -1);
    scene_clear(&l);
    tl_remove_file(path);
    scene_clear(&s);
}

// --- Render ---

// Unit quads with UV = (x, y) at x in [x0, x1), y in [0, 2) (without x < 0 above y = 1), like tools/cycles_udim.py.
static int udim_grid_object(Scene* s, int x0, int x1) {
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    m->refcount = 1;
    for (int y = 0; y < 2; y++)
        for (int x = x0; x < x1; x++) {
            if (x < 0 && y > 0) continue;
            uint32_t b = mesh_add_vert(m, v3((float)x, (float)y, 0));
            mesh_add_vert(m, v3((float)x + 1, (float)y, 0));
            mesh_add_vert(m, v3((float)x + 1, (float)y + 1, 0));
            mesh_add_vert(m, v3((float)x, (float)y + 1, 0));
            uint32_t q[4] = { b, b + 1, b + 2, b + 3 };
            float uv[4][2] = { { (float)x, (float)y }, { (float)x + 1, (float)y }, { (float)x + 1, (float)y + 1 }, { (float)x, (float)y + 1 } };
            mesh_add_face_uv(m, q, (const float(*)[2])uv, 4);
        }
    mesh_rebuild(m);
    Object* o = scene_new_object(s, OBJ_MESH, "Grade", v3(0, 0, 0));
    o->mesh = mi;
    return (int)(o - s->objects);
}

// The grid with an Image Texture (the image at key) -> Emission material; returns the image node.
static int udim_scene(Scene* s, const char* key, int interp, int* material) {
    empty_scene(s);
    int ob = udim_grid_object(s, -1, 3);
    int m = mat_new(s, "Udim");
    NodeTree* t = s->materials[m].tree;
    int o = nadd(t, NODE_OUTPUT_MATERIAL), em = nadd(t, NODE_EMISSION), im = nadd(t, NODE_TEX_IMAGE);
    snprintf(t->nodes[im].image, sizeof t->nodes[im].image, "%s", key);
    t->nodes[im].prop[0] = interp;
    t->nodes[im].prop[1] = IMAGE_EXT_REPEAT;
    t->nodes[im].prop[2] = IMAGE_COLORSPACE_SRGB;
    nlink(t, im, 0, em, 0);
    nlink(t, em, 0, o, 0);
    object_set_material(&s->objects[ob], m);
    scene_update_world(s);
    imagelib_sync(s);
    if (material) *material = m;
    return im;
}

// Pixel (x, y) of a 64 x 32 render over u in [-1, 3], v in [0, 2] (row 0 at the top).
static const float* udim_px(const float* img, float u, float v) {
    int x = (int)((u + 1.0f) * 16.0f), y = 31 - (int)(v * 16.0f);
    return img + ((size_t)y * 64 + x) * 3;
}

static void test_udim_render(void) {
    printf("\n[UDIM: render (tile pela UV, tile faltando, CPU x GPU, Cycles)]\n");
    io_make_dir(UDIM_DIR);
    io_make_dir(UDIM_DIR "/r");
    // Closest: one color per tile; 1002 is 2 x 2 with a red texel at the bottom left
    udim_write_png(UDIM_DIR "/r/c.1001.png", 4, 255, 0, 0);
    {
        uint8_t px[16] = { 0, 255, 0, 255, 0, 255, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255 }; // top row first
        png_write_rgba(UDIM_DIR "/r/c.1002.png", px, 2, 2);
    }
    udim_write_png(UDIM_DIR "/r/c.1011.png", 8, 0, 0, 255);
    udim_write_png(UDIM_DIR "/r/c.1012.png", 4, 255, 255, 255);
    const char* key = UDIM_DIR "/r/c.<UDIM>.png";
    image_cache_reload(key);
    static Scene s;
    udim_scene(&s, key, IMAGE_INTERP_CLOSEST, NULL);
    RenderCamera cam = cam_down(v3(1, 1, 5), 2.0f, 64, 32);
    float* imgs[2] = { cpu_image(&s, &cam, 4), gpu_image(&s, &cam, 4, NULL) };
    for (int k = 0; k < 2; k++) {
        const float* a = imgs[k];
        if (!a) continue;
        const char* dev = k ? "GPU" : "CPU";
        const float* p;
        p = udim_px(a, 0.5f, 0.5f);
        CHECK(fabsf(p[0] - 1) < 1e-3f && p[1] < 1e-3f && p[2] < 1e-3f, "%s: tile 1001 vermelho (%.3f %.3f %.3f)", dev, p[0], p[1], p[2]);
        p = udim_px(a, 1.25f, 0.25f);
        CHECK(fabsf(p[0] - 1) < 1e-3f && p[1] < 1e-3f, "%s: tile 1002, texel de baixo à esquerda vermelho", dev);
        p = udim_px(a, 1.75f, 0.75f);
        CHECK(p[0] < 1e-3f && fabsf(p[1] - 1) < 1e-3f, "%s: tile 1002, o resto verde", dev);
        p = udim_px(a, 0.5f, 1.5f);
        CHECK(p[0] < 1e-3f && fabsf(p[2] - 1) < 1e-3f, "%s: tile 1011 azul", dev);
        p = udim_px(a, 1.5f, 1.5f);
        CHECK(fabsf(p[0] - 1) < 1e-3f && fabsf(p[1] - 1) < 1e-3f && fabsf(p[2] - 1) < 1e-3f, "%s: tile 1012 branco", dev);
        p = udim_px(a, 2.5f, 0.5f);
        CHECK(fabsf(p[0] - 1) < 1e-3f && p[1] < 1e-3f && fabsf(p[2] - 1) < 1e-3f, "%s: tile 1003 faltando = magenta", dev);
        p = udim_px(a, 2.5f, 1.5f);
        CHECK(fabsf(p[0] - 1) < 1e-3f && p[1] < 1e-3f && fabsf(p[2] - 1) < 1e-3f, "%s: tile 1013 faltando = magenta", dev);
        p = udim_px(a, -0.5f, 0.5f);
        CHECK(fabsf(p[0] - 1) < 1e-3f && p[1] < 1e-3f && p[2] < 1e-3f, "%s: u em (-1, 0) lê o tile 1001 (como o Cycles)", dev);
    }
    free(imgs[0]);
    free(imgs[1]);
    scene_clear(&s);

    // A tile listed but without a file reads magenta; Linear inside a tile repeats that tile at its borders
    // (checked against Cycles below)
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/udim/tex/udim.<UDIM>.png", TLENDER_SOURCE_DIR);
    image_cache_reload(path);
    int m = 0, node = udim_scene(&s, path, IMAGE_INTERP_LINEAR, &m);
    const TlImage* ci = image_cache_get(path);
    CHECK(ci && ci->tile_count == 4, "as 4 texturas do teste (%d tiles)", ci ? ci->tile_count : -1);
    float* a = cpu_image(&s, &cam, 64);
    float* b = gpu_image(&s, &cam, 64, NULL);
    snprintf(path, sizeof path, "%s/tests/data/udim/cycles_udim.json", TLENDER_SOURCE_DIR);
    JV* j = j_load(path);
    const JV* rgb = jget(j, "rgb");
    CHECK(j && jlen(rgb) == 64 * 32 * 3, "referência do Cycles %s", path);
    const float* imgs2[2] = { a, b };
    for (int k = 0; k < 2 && jlen(rgb) == 64 * 32 * 3; k++) {
        if (!imgs2[k]) continue;
        double sum = 0, worst = 0;
        int far = 0;
        for (int i = 0; i < 64 * 32 * 3; i++) {
            double d = fabs(imgs2[k][i] - jnum(jat(rgb, i), 0));
            sum += d;
            if (d > worst) worst = d;
            if (d > 0.02 && far < 4 && getenv("TLENDER_UDIM_VERBOSE"))
                printf("    pixel (%d, %d) canal %d: %.4f, Cycles %.4f\n", i / 3 % 64, i / 3 / 64, i % 3, imgs2[k][i],
                       jnum(jat(rgb, i), 0));
            far += d > 0.02;
        }
        if (getenv("TLENDER_UDIM_VERBOSE")) {
            const float probe[4][2] = { { 0.5f, 0.5f }, { 1.5f, 0.5f }, { 0.5f, 1.5f }, { -0.5f, 0.5f } };
            for (int q = 0; q < 4; q++) {
                const float* p = udim_px(imgs2[k], probe[q][0], probe[q][1]);
                size_t at = (size_t)(p - imgs2[k]);
                printf("    (%.1f, %.1f): %.4f %.4f %.4f, Cycles %.4f %.4f %.4f\n", probe[q][0], probe[q][1], p[0], p[1], p[2],
                       jnum(jat(rgb, (int)at), 0), jnum(jat(rgb, (int)at + 1), 0), jnum(jat(rgb, (int)at + 2), 0));
            }
        }
        printf("  %s x Cycles: diferença média %.5f, máxima %.4f, %d valores acima de 0,02\n", k ? "GPU" : "CPU",
               sum / (64 * 32 * 3), worst, far);
        CHECK(sum / (64 * 32 * 3) < 0.001 && worst < 0.01, "%s igual ao Cycles (média %.5f, máxima %.4f)", k ? "GPU" : "CPU",
              sum / (64 * 32 * 3), worst);
    }
    if (a && b) {
        double worst = 0;
        for (int i = 0; i < 64 * 32 * 3; i++) worst = fmax(worst, fabs(a[i] - b[i]));
        CHECK(worst < 0.01, "CPU x GPU pixel a pixel (máxima %.5f)", worst);
    }
    free(a);
    free(b);
    // The Image Texture through the image list: tiles changed in the list reach the render
    int ii = imagelib_find(&s, s.materials[m].tree->nodes[node].image);
    CHECK(ii >= 0 && s.images[ii].tile_count == 4, "a imagem UDIM entrou na lista pelos nodes");
    if (ii >= 0) {
        imagelib_tile_remove(&s, ii, imagelib_tile_find(&s.images[ii], 1012));
        imagelib_sync(&s);
        float* c = cpu_image(&s, &cam, 4);
        const float* p = c ? udim_px(c, 1.5f, 1.5f) : NULL;
        CHECK(p && fabsf(p[0] - 1) < 1e-3f && p[1] < 1e-3f && fabsf(p[2] - 1) < 1e-3f, "tile removido da lista = magenta");
        free(c);
    }
    j_free(j);
    scene_clear(&s);
}


// --- Formats ---

// The Image Texture of the first material with one, "" without.
static const char* udim_node_image(const Scene* s) {
    for (int m = 0; m < s->material_count; m++)
        for (int k = 0; k < s->materials[m].tree->node_count; k++)
            if (s->materials[m].tree->nodes[k].type == NODE_TEX_IMAGE) return s->materials[m].tree->nodes[k].image;
    return "";
}

// The image of the node is the UDIM image with tiles 1001, 1002, 1011 and 1012 (labels Corpo / Rosto when `labels`).
static void udim_check_import(Scene* s, const char* what, bool labels) {
    imagelib_sync(s);
    const char* key = udim_node_image(s);
    int i = imagelib_find(s, key);
    const SceneImage* si = i >= 0 ? &s->images[i] : NULL;
    CHECK(si && imagelib_is_tiled(si) && si->tile_count == 4 && si->tiles[0].number == 1001 && si->tiles[3].number == 1012,
          "%s: imagem UDIM com 4 tiles (%s, %d)", what, key, si ? si->tile_count : -1);
    if (si && labels)
        CHECK(strcmp(si->tiles[0].label, "Corpo") == 0 && strcmp(si->tiles[3].label, "Rosto") == 0 && si->tiles[1].label[0] == '\0' &&
                  si->active_tile == 2,
              "%s: rótulos e tile ativo (\"%s\", \"%s\", %d)", what, si->tiles[0].label, si->tiles[3].label, si->active_tile);
    const TlImage* c = si ? imagelib_cache_get(s, i) : NULL;
    const TlImage* t11 = image_tile_get(c, 1011);
    CHECK(t11 && t11->texels && t11->width == 16, "%s: o tile 1011 lido (16 x 16)", what);
}

static void test_udim_formats(void) {
    printf("\n[UDIM: .blend, USD e os outros formatos]\n");
    io_make_dir(UDIM_DIR "/x");
    static const int versions[2] = { 400, 501 };
    for (int v = 0; v < 2; v++) { // the .blend of each Blender: the image as files (a relative "//tex/udim.<UDIM>.png")
        char path[600], what[64];
        snprintf(path, sizeof path, "%s/tests/data/udim/udim_v%d.blend", TLENDER_SOURCE_DIR, versions[v]);
        snprintf(what, sizeof what, ".blend %d.%d", versions[v] / 100, versions[v] % 100);
        static Scene s;
        scene_init_empty(&s);
        BlendImportOptions o;
        blend_import_options_default(&o);
        o.textures_dir = UDIM_DIR "/x";
        BlendImport imp;
        char err[256] = "";
        bool ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
        CHECK(ok, "%s: importado (%s)", what, err);
        if (ok) {
            udim_check_import(&s, what, true);
            CHECK(imp.missing_images == 0 && imp.approx_nodes == 0, "%s: nada faltando nem aproximado", what);
            blend_import_free(&imp);
        }
        scene_clear(&s);
    }
    { // the tiles packed in the .blend: written next to each other with the pattern
        char path[600];
        snprintf(path, sizeof path, "%s/tests/data/udim/udim_packed_v501.blend", TLENDER_SOURCE_DIR);
        static Scene s;
        scene_init_empty(&s);
        BlendImportOptions o;
        blend_import_options_default(&o);
        o.textures_dir = UDIM_DIR "/x";
        BlendImport imp;
        char err[256] = "";
        bool ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
        CHECK(ok && imp.extracted_images == 4, "empacotado: 4 tiles extraídos (%d) %s", ok ? imp.extracted_images : -1, err);
        if (ok) {
            udim_check_import(&s, "empacotado", true);
            CHECK(strncmp(udim_node_image(&s), UDIM_DIR "/x/", strlen(UDIM_DIR "/x/")) == 0 && udim_exists(UDIM_DIR "/x/udim.1012.png"),
                  "empacotado: os arquivos na pasta de extração (%s)", udim_node_image(&s));
            blend_import_free(&imp);
        }
        scene_clear(&s);
        scene_init_empty(&s); // again: the same files are reused, not written as copies
        ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
        CHECK(ok && strcmp(udim_node_image(&s), UDIM_DIR "/x/udim.<UDIM>.png") == 0, "empacotado de novo: os mesmos arquivos");
        if (ok) blend_import_free(&imp);
        scene_clear(&s);
    }

    // A scene with the UDIM image (labels, active tile) exported to .blend and read back, in every target version
    char tex[600];
    snprintf(tex, sizeof tex, "%s/tests/data/udim/tex/udim.<UDIM>.png", TLENDER_SOURCE_DIR);
    static Scene src;
    udim_scene(&src, tex, IMAGE_INTERP_LINEAR, NULL);
    IoPbr base; // a Principled material with the image as Base Color (what the exchange formats carry)
    io_pbr_default(&base);
    snprintf(base.name, sizeof base.name, "UdimPBR");
    snprintf(base.base_color_tex.path, sizeof base.base_color_tex.path, "%s", tex);
    int pm = io_material_from_pbr(&src, &base);
    if (pm >= 0) object_set_material(&src.objects[0], pm);
    imagelib_sync(&src);
    int si = imagelib_find(&src, tex);
    if (si >= 0) {
        imagelib_tile_set_label(&src, si, 0, "Corpo");
        imagelib_tile_set_label(&src, si, 3, "Rosto");
        src.images[si].active_tile = 2;
    }
    for (int t = 0; t < blend_export_target_count(); t++) {
        const BlendTarget* bt = blend_export_target(t);
        char path[128], what[64];
        snprintf(path, sizeof path, UDIM_DIR "/x/export_%d.blend", bt->version);
        snprintf(what, sizeof what, "exportar .blend %d", bt->version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = bt->version;
        BlendExportReport rep;
        char err[256] = "";
        CHECK(blend_export_file(&src, path, &eo, &rep, err, sizeof err), "%s: %s", what, err);
        static Scene back;
        scene_init_empty(&back);
        BlendImportOptions o;
        blend_import_options_default(&o);
        BlendImport imp;
        if (blend_import_file(&back, path, &o, &imp, err, sizeof err)) {
            udim_check_import(&back, what, true);
            blend_import_free(&imp);
        } else {
            CHECK(false, "%s: lido de volta (%s)", what, err);
        }
        scene_clear(&back);
    }

    // USD: "<UDIM>" in the UsdUVTexture's file (text and package); the package holds a file per tile
    for (int variant = 1; variant <= 2; variant++) {
        char path[128], what[32];
        snprintf(path, sizeof path, UDIM_DIR "/x/udim.%s", variant == 1 ? "usda" : "usdz");
        snprintf(what, sizeof what, "USD %s", variant == 1 ? "usda" : "usdz");
        IoReport rep;
        CHECK(usd_export_variant(&src, path, variant, false, &rep), "%s: exportado", what);
        if (variant == 1) {
            FILE* f = tl_fopen(path, "rb");
            char text[65536] = "";
            size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
            if (f) fclose(f);
            text[n] = '\0';
            CHECK(strstr(text, "udim.<UDIM>.png") != NULL, "%s: o caminho com <UDIM>", what);
        }
        static Scene back;
        bool ok = usd_import_path(&back, path, &rep);
        CHECK(ok, "%s: importado de volta", what);
        if (ok) udim_check_import(&back, what, false);
        scene_clear(&back);
    }

    // Formats without tiles (glTF, FBX, OBJ...): the first tile's file
    IoPbr pbr;
    io_pbr_from_material(&src.materials[pm >= 0 ? pm : 0], &pbr);
    CHECK(strstr(pbr.base_color_tex.path, "udim.1001.png") && strcmp(pbr.base_color_tex.udim, tex) == 0,
          "PBR dos formatos de troca: o tile 1001 e o padrão (%s)", pbr.base_color_tex.path);
    scene_clear(&src);
}

static void test_udim_all(void) {
    test_udim_paths();
    test_udim_detect();
    test_udim_library();
    test_udim_file();
    test_udim_formats();
}

// `tlender_tests udim-scene <file.tlend>`: a scene to look at in the app: a plane and a cube whose UVs cover tiles 1001,
// 1002, 1011 and 1012 of a generated UDIM image (Color Grid, UV Grid and two colors) in a Principled material.
static int make_udim_scene(const char* path) {
    static Scene s;
    scene_init_default(&s);
    float black[4] = { 0, 0, 0, 1 };
    int gi = imagelib_new_generated_tiled(&s, "Tiles", IMAGE_GEN_COLOR_GRID, 512, 512, black);
    ImageGen g;
    imagegen_default(&g);
    g.width = g.height = 512;
    g.type = IMAGE_GEN_UV_GRID;
    imagelib_tile_add(&s, gi, 1002, 1, "Grade UV", true, &g);
    g.type = IMAGE_GEN_BLANK;
    g.color[0] = 0.9f, g.color[1] = 0.45f, g.color[2] = 0.1f;
    imagelib_tile_add(&s, gi, 1011, 1, "Laranja", true, &g);
    g.color[0] = 0.1f, g.color[1] = 0.6f, g.color[2] = 0.65f;
    imagelib_tile_add(&s, gi, 1012, 1, "Azul", true, &g);
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "UDIM");
    snprintf(p.base_color_tex.path, sizeof p.base_color_tex.path, "%s", s.images[gi].path);
    int mi = io_material_from_pbr(&s, &p);
    int plane = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[plane].scale = v3(3, 3, 1);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 1));
    s.objects[cube].scale = v3(0.6f, 0.6f, 0.6f);
    int objs[2] = { plane, cube };
    for (int k = 0; k < 2; k++) {
        Object* o = &s.objects[objs[k]];
        object_set_material(o, mi);
        Mesh* m = &s.meshes[o->mesh];
        for (uint32_t l = 0; m->uv && l < m->loop_count; l++) { // 2 x 2 tiles
            m->uv[l][0] *= 2.0f;
            m->uv[l][1] *= 2.0f;
        }
        mesh_uv_changed(m);
    }
    s.render.samples = 64;
    imagelib_sync(&s);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena gravada em %s\n" : "erro: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}
