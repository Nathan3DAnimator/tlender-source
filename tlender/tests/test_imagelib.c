// The scene's image list (2026-10-22): unique names, the list built from the Image Texture nodes, users, color
// space / replace / remove / purge, generated images and the .tlend v19 block (and older files). Included by
// test_core.c after test_viewtex.c.
#include "imagelib.h"

// A material with Image Texture nodes using the given files (NULL ends the list).
static int imagelib_test_material(Scene* s, const char* name, const char* const* paths, int colorspace) {
    int mi = scene_add_material(s, name);
    NodeTree* t = s->materials[mi].tree;
    for (int i = 0; paths[i]; i++) {
        int n = nodetree_add_node(t, NODE_TEX_IMAGE, -300.0f, 100.0f * i);
        snprintf(t->nodes[n].image, sizeof t->nodes[n].image, "%s", paths[i]);
        t->nodes[n].prop[2] = colorspace;
    }
    return mi;
}

static int imagelib_nodes_with(const Scene* s, const char* path) {
    int n = 0;
    for (int m = 0; m < s->material_count; m++)
        for (int k = 0; k < s->materials[m].tree->node_count; k++) {
            const Node* nd = &s->materials[m].tree->nodes[k];
            n += nd->type == NODE_TEX_IMAGE && strcmp(nd->image, path) == 0;
        }
    return n;
}

static void test_imagelib_names(void) {
    printf("\n[imagens: nomes únicos]\n");
    Scene s;
    scene_init_empty(&s);
    int a = imagelib_add(&s, "C:/tex/brick.png", NULL, IMAGE_COLORSPACE_SRGB);
    int b = imagelib_add(&s, "D:\\outra\\brick.png", NULL, IMAGE_COLORSPACE_SRGB);
    int c = imagelib_add(&s, "C:/tex/brick.png", NULL, IMAGE_COLORSPACE_NONCOLOR);
    CHECK(a == 0 && b == 1 && c == 0 && s.image_count == 2, "mesmo caminho = mesma imagem (%d %d %d, %d)", a, b, c,
          s.image_count);
    CHECK(strcmp(s.images[0].name, "brick.png") == 0 && strcmp(s.images[1].name, "brick.png.001") == 0,
          "nomes pelo arquivo, repetido ganha .001 (%s, %s)", s.images[0].name, s.images[1].name);
    CHECK(s.images[0].colorspace == IMAGE_COLORSPACE_SRGB, "o 2º add não muda a imagem existente");
    int d = imagelib_add(&s, "C:/tex/x.png", "brick.png", IMAGE_COLORSPACE_SRGB);
    CHECK(strcmp(s.images[d].name, "brick.png.002") == 0, "nome dado já usado: %s", s.images[d].name);
    imagelib_rename(&s, d, "brick.png");
    CHECK(strcmp(s.images[d].name, "brick.png.002") == 0, "renomear para o nome de outra: o menor livre (%s)",
          s.images[d].name);
    imagelib_rename(&s, 1, "Tijolo");
    imagelib_rename(&s, d, "brick.png.001");
    CHECK(strcmp(s.images[d].name, "brick.png.001") == 0 && imagelib_find_name(&s, "Tijolo") == 1,
          "nome livre fica como está (%s)", s.images[d].name);
    CHECK(imagelib_add(&s, "", NULL, 0) == -1 && imagelib_find(&s, "") == -1, "caminho vazio não entra");
    CHECK(strcmp(imagelib_display_name(&s, "C:/tex/brick.png"), "brick.png") == 0 &&
              strcmp(imagelib_display_name(&s, "E:/sem/lista.png"), "lista.png") == 0 &&
              imagelib_display_name(&s, "")[0] == '\0',
          "nome exibido: da imagem, senão do arquivo");
    scene_clear(&s);
}

static void test_imagelib_sync(void) {
    printf("\n[imagens: lista montada pelos nodes]\n");
    Scene s;
    scene_init_empty(&s);
    const char* m1[] = { "C:/tex/a.png", "C:/tex/b.png", "C:/tex/a.png", NULL };
    const char* m2[] = { "C:/tex/n.png", "C:/tex/a.png", "", NULL };
    imagelib_test_material(&s, "M1", m1, IMAGE_COLORSPACE_SRGB);
    imagelib_test_material(&s, "M2", m2, IMAGE_COLORSPACE_NONCOLOR);
    imagelib_sync(&s);
    CHECK(s.image_count == 3, "3 imagens (%d)", s.image_count);
    int a = imagelib_find(&s, "C:/tex/a.png"), b = imagelib_find(&s, "C:/tex/b.png"), n = imagelib_find(&s, "C:/tex/n.png");
    CHECK(a == 0 && b == 1 && n == 2, "na ordem dos materiais e nodes (%d %d %d)", a, b, n);
    CHECK(s.images[a].users == 3 && s.images[b].users == 1 && s.images[n].users == 1, "usuários %d %d %d",
          s.images[a].users, s.images[b].users, s.images[n].users);
    CHECK(s.images[n].colorspace == IMAGE_COLORSPACE_NONCOLOR && s.images[a].colorspace == IMAGE_COLORSPACE_SRGB,
          "espaço de cor do primeiro node");
    imagelib_sync(&s);
    CHECK(s.image_count == 3 && s.images[a].users == 3, "sincronizar de novo não duplica");

    // Assign, color space, replace, remove, purge
    NodeTree* t = s.materials[1].tree;
    int img_node = -1;
    for (int k = 0; k < t->node_count; k++)
        if (t->nodes[k].type == NODE_TEX_IMAGE && !t->nodes[k].image[0]) img_node = k;
    imagelib_assign(&s, &t->nodes[img_node], b);
    CHECK(strcmp(t->nodes[img_node].image, "C:/tex/b.png") == 0 && t->nodes[img_node].prop[2] == IMAGE_COLORSPACE_SRGB,
          "atribuir põe o caminho e o espaço de cor da imagem");
    imagelib_set_colorspace(&s, b, IMAGE_COLORSPACE_NONCOLOR);
    bool all = true;
    for (int m = 0; m < s.material_count; m++)
        for (int k = 0; k < s.materials[m].tree->node_count; k++) {
            const Node* nd = &s.materials[m].tree->nodes[k];
            if (nd->type == NODE_TEX_IMAGE && strcmp(nd->image, "C:/tex/b.png") == 0)
                all &= nd->prop[2] == IMAGE_COLORSPACE_NONCOLOR;
        }
    CHECK(all, "espaço de cor vale para os nodes da imagem");
    CHECK(imagelib_replace(&s, b, "C:/tex/b2.png") && imagelib_nodes_with(&s, "C:/tex/b2.png") == 2 &&
              imagelib_nodes_with(&s, "C:/tex/b.png") == 0,
          "substituir leva os nodes junto");
    CHECK(!imagelib_replace(&s, b, "C:/tex/a.png"), "substituir pelo arquivo de outra imagem é recusado");
    imagelib_remove(&s, a);
    CHECK(s.image_count == 2 && imagelib_find(&s, "C:/tex/a.png") < 0 && imagelib_nodes_with(&s, "C:/tex/a.png") == 0,
          "excluir tira dos nodes");
    CHECK(imagelib_find(&s, "C:/tex/b2.png") == 0 && imagelib_find(&s, "C:/tex/n.png") == 1, "as outras ficam em ordem");
    imagelib_add(&s, "C:/tex/solta.png", NULL, 0);
    imagelib_new_generated(&s, NULL, IMAGE_GEN_UV_GRID, 64, 64, NULL);
    int removed = imagelib_purge(&s);
    CHECK(removed == 2 && s.image_count == 2, "limpar sem uso: %d excluídas, %d ficam", removed, s.image_count);
    imagelib_assign(&s, &t->nodes[img_node], -1);
    CHECK(!t->nodes[img_node].image[0], "atribuir -1 desliga a imagem do node");
    imagelib_sync(&s);
    CHECK(s.images[imagelib_find(&s, "C:/tex/b2.png")].users == 1, "usuários depois de desligar");

    // Copy (undo)
    SceneImage* copy = NULL;
    int count = 0;
    CHECK(imagelib_copy(&copy, &count, s.images, s.image_count) && count == s.image_count &&
              memcmp(copy, s.images, sizeof *copy * (size_t)count) == 0,
          "cópia da lista");
    free(copy);
    scene_clear(&s);
}

static void test_imagelib_generated(void) {
    printf("\n[imagens: geradas]\n");
    Scene s;
    scene_init_empty(&s);
    float red[4] = { 1.0f, 0.0f, 0.0f, 0.5f };
    int a = imagelib_new_generated(&s, NULL, IMAGE_GEN_BLANK, 40, 24, red);
    int b = imagelib_new_generated(&s, NULL, IMAGE_GEN_BLANK, 40, 24, red);
    int g = imagelib_new_generated(&s, "Grade", IMAGE_GEN_UV_GRID, 128, 96, NULL);
    int c = imagelib_new_generated(&s, "Cores", IMAGE_GEN_COLOR_GRID, 100, 300, NULL);
    CHECK(strcmp(s.images[a].name, "Untitled") == 0 && strcmp(s.images[b].name, "Untitled.001") == 0,
          "nomes Untitled, Untitled.001 (%s, %s)", s.images[a].name, s.images[b].name);
    CHECK(strcmp(s.images[a].path, s.images[b].path) != 0, "mesmos parâmetros, imagens diferentes");
    ImageGen pa, pg;
    CHECK(imagelib_generated_params(s.images[a].path, &pa) && pa.type == IMAGE_GEN_BLANK && pa.width == 40 &&
              pa.height == 24 && fabsf(pa.color[3] - 0.5f) < 1e-4f,
          "parâmetros na chave (%s)", s.images[a].path);
    CHECK(imagelib_generated_params(s.images[g].path, &pg) && pg.type == IMAGE_GEN_UV_GRID && pg.id != pa.id,
          "chave da grade");
    CHECK(!imagelib_generated_params("C:/tex/a.png", &pg) && !imagelib_generated_params("generated:1:9:4:4:0:0:0:1", &pg) &&
              !imagelib_generated_params("generated:x", &pg),
          "chaves inválidas recusadas");
    CHECK(!imagelib_is_generated("C:/generated:1") && imagelib_is_generated(s.images[c].path), "reconhece a chave");

    const TlImage* ia = image_cache_get(s.images[a].path);
    CHECK(ia && ia->texels && ia->width == 40 && ia->height == 24 && ia->has_alpha, "vazia: 40 x 24 com alfa");
    if (ia && ia->texels) {
        uint32_t p = ia->texels[5], r = p & 0xFF, al = p >> 24;
        CHECK(al == 128 && r == 128 && ((p >> 8) & 0xFF) == 0, "cor vermelha com alfa 0,5 (associada: %08x)", p);
    }
    const TlImage* ig = image_cache_get(s.images[g].path);
    CHECK(ig && ig->texels && ig->width == 128 && ig->height == 96 && !ig->has_alpha, "grade UV 128 x 96 opaca");
    if (ig && ig->texels) {
        // Blender's checker: 64 at (0, 0) (bottom-left cell dark), 150 next door, a colored cross at the cell center
        uint32_t c00 = ig->texels[0] & 0xFF, c10 = ig->texels[40] & 0xFF, mid = ig->texels[16 * 128 + 16];
        bool colored = (mid & 0xFF) != ((mid >> 8) & 0xFF) || ((mid >> 8) & 0xFF) != ((mid >> 16) & 0xFF);
        CHECK(c00 == 64 && c10 == 150 && colored, "xadrez 64/150 com cruz colorida (%u %u %08x)", c00, c10, mid);
    }
    const TlImage* ic = image_cache_get(s.images[c].path);
    CHECK(ic && ic->texels && ic->width == 100 && ic->height == 300, "grade de cores 100 x 300");

    // Saved as PNG, the file reads back the same pixels; the image then comes from the file
    char err[160] = "";
    const char* png = "imagelib_test_blank.png";
    CHECK(imagelib_save_png(s.images[g].path, png, err, sizeof err), "salvar PNG: %s", err);
    char key[TL_IMAGE_PATH_LEN];
    snprintf(key, sizeof key, "%s", s.images[g].path);
    image_cache_reload(png);
    const TlImage* fi = image_cache_get(png);
    ig = image_cache_get(key);
    CHECK(fi && fi->texels && ig && fi->width == ig->width && fi->height == ig->height &&
              memcmp(fi->texels, ig->texels, sizeof(uint32_t) * (size_t)fi->width * fi->height) == 0,
          "PNG igual à imagem gerada");
    CHECK(imagelib_replace(&s, g, png) && !imagelib_is_generated(s.images[g].path), "vira imagem de arquivo");
    tl_remove_file(png);
    scene_clear(&s);
}

static bool imagelib_patch_version(const char* path, int version) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buf = malloc((size_t)n + 1);
    bool ok = buf && fread(buf, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok) {
        free(buf);
        return false;
    }
    char* nl = memchr(buf, '\n', (size_t)n);
    f = fopen(path, "wb");
    if (!f || !nl) {
        free(buf);
        if (f) fclose(f);
        return false;
    }
    fprintf(f, "TLENDER %d", version);
    fwrite(nl, 1, (size_t)(buf + n - nl), f);
    fclose(f);
    free(buf);
    return true;
}

static void test_imagelib_file(void) {
    printf("\n[imagens: .tlend v19]\n");
    Scene s;
    scene_init_default(&s);
    const char* m1[] = { "C:/tex/a b.png", "C:/tex/n.png", NULL };
    imagelib_test_material(&s, "Mat", m1, IMAGE_COLORSPACE_SRGB);
    imagelib_sync(&s);
    imagelib_set_colorspace(&s, imagelib_find(&s, "C:/tex/n.png"), IMAGE_COLORSPACE_NONCOLOR);
    imagelib_rename(&s, 0, "Tijolo com espaço");
    imagelib_add(&s, "C:/tex/só na lista.jpg", NULL, IMAGE_COLORSPACE_SRGB);
    float col[4] = { 0.2f, 0.4f, 0.6f, 1.0f };
    imagelib_new_generated(&s, "Gerada", IMAGE_GEN_BLANK, 16, 8, col);
    imagelib_sync(&s);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "imagelib_test.tlend";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err), "salvar: %s", err);
    Scene l;
    scene_init_empty(&l);
    CHECK(scene_load_file(&l, &v, path, err, sizeof err), "abrir v19: %s", err);
    bool same = l.image_count == s.image_count;
    for (int i = 0; same && i < s.image_count; i++)
        same = strcmp(l.images[i].name, s.images[i].name) == 0 && strcmp(l.images[i].path, s.images[i].path) == 0 &&
               l.images[i].colorspace == s.images[i].colorspace && l.images[i].users == s.images[i].users;
    CHECK(same, "lista igual depois de abrir (%d de %d imagens)", l.image_count, s.image_count);
    int gi = imagelib_find_name(&l, "Gerada");
    const TlImage* gim = gi >= 0 ? image_cache_get(l.images[gi].path) : NULL;
    CHECK(gim && gim->texels && gim->width == 16 && (gim->texels[0] & 0xFF) == 51, "imagem gerada refeita da chave");
    scene_clear(&l);

    // An older file (no image block): the list comes from the nodes, with their color spaces
    s.image_count = 0; // nothing in the list: the file has no "images" block, like a v17 file
    CHECK(scene_save_file(&s, &v, path, err, sizeof err) && imagelib_patch_version(path, 17), "gravar como v17");
    scene_init_empty(&l);
    CHECK(scene_load_file(&l, &v, path, err, sizeof err), "abrir v17: %s", err);
    int a = imagelib_find(&l, "C:/tex/a b.png"), n = imagelib_find(&l, "C:/tex/n.png");
    CHECK(l.image_count == 2 && a == 0 && n == 1 && strcmp(l.images[a].name, "a b.png") == 0 &&
              l.images[n].colorspace == IMAGE_COLORSPACE_NONCOLOR && l.images[a].users == 1,
          "v17: %d imagens montadas pelos nodes", l.image_count);
    scene_clear(&l);
    tl_remove_file(path);
    scene_clear(&s);
}

// Bug #140: a texture another program writes again is read again by itself (image_cache_watch), no reopening
static void test_imagelib_watch(void) {
    printf("\n[imagens: arquivo regravado por outro programa]\n");
    const char* path = "imagelib_watch_test.png";
    uint8_t px[8 * 8 * 4];
    for (int i = 0; i < 4 * 4; i++) px[i * 4] = 255, px[i * 4 + 1] = 0, px[i * 4 + 2] = 0, px[i * 4 + 3] = 255; // red 4 x 4
    CHECK(png_write_rgba(path, px, 4, 4), "gravar a textura vermelha");
    const TlImage* im = image_cache_get(path);
    int rev = im ? im->revision : -1;
    CHECK(im && im->texels && im->width == 4 && (im->texels[0] & 0xFF) == 255, "lida a vermelha");
    double t = 1e6;
    int got = 0;
    for (int k = 0; k < 8; k++) got += image_cache_watch(t += 0.5); // nothing changed: nothing read again
    CHECK(got == 0 && im->revision == rev, "sem mudança no disco, nada é relido (%d)", got);
    for (int i = 0; i < 8 * 8; i++) px[i * 4] = 0, px[i * 4 + 1] = 0, px[i * 4 + 2] = 255, px[i * 4 + 3] = 255; // blue 8 x 8
    CHECK(png_write_rgba(path, px, 8, 8), "regravar azul (outro programa exportou de novo)");
    for (int k = 0; k < 8 && !got; k++) got += image_cache_watch(t += 0.5);
    CHECK(got == 1 && im->revision > rev && im->width == 8 && ((im->texels[0] >> 16) & 0xFF) == 255,
          "a textura volta sozinha do disco: %dx%d, revisão %d -> %d", im->width, im->height, rev, im->revision);
    tl_remove_file(path);
}

static void test_imagelib_all(void) {
    test_imagelib_names();
    test_imagelib_sync();
    test_imagelib_generated();
    test_imagelib_file();
    test_imagelib_watch();
}
