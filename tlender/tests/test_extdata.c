// External data (2026-11-22, suggestions #159 and #160 and the search for missing files): the relative paths of the
// .tlend ("//"), Pack / Unpack (packfile.h: the readers sent to the packed copy) and the smart search (assetfind.h).
// Included by test_core.c after test_imagelib.c; "tlender_tests extdata" runs only these.
#include "assetfind.h"
#include "extdata.h"
#include "io_common.h"
#include "packfile.h"
#include "platform_files.h"

static char g_xd[1024]; // the tests' folder (absolute)

static bool xd_write(const char* path, const void* data, size_t n) {
    char dir[1024];
    io_dirname(path, dir, sizeof dir);
    tl_make_dirs(dir);
    FILE* f = tl_fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static size_t xd_read(const char* path, uint8_t* out, size_t cap) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(out, 1, cap, f);
    fclose(f);
    return n;
}

static bool xd_copy(const char* from, const char* to) {
    static uint8_t buf[1 << 20];
    size_t n = xd_read(from, buf, sizeof buf);
    return n > 0 && xd_write(to, buf, n);
}

static void xd_path(char* out, size_t cap, const char* rel) {
    snprintf(out, cap, "%s/%s", g_xd, rel);
    for (char* c = out; *c; c++)
        if (*c == '/') *c = '\\';
}

static bool xd_file_has(const char* path, const char* text) {
    static uint8_t buf[1 << 21];
    size_t n = xd_read(path, buf, sizeof buf - 1);
    buf[n] = 0;
    for (size_t i = 0; i + strlen(text) <= n; i++)
        if (memcmp(buf + i, text, strlen(text)) == 0) return true;
    return false;
}

// A scene with one material and an Image Texture per path.
static void xd_scene(Scene* s, const char* const* paths) {
    scene_init_empty(s);
    int mi = scene_add_material(s, "Mat");
    NodeTree* t = s->materials[mi].tree;
    for (int i = 0; paths[i]; i++) {
        int n = nodetree_add_node(t, NODE_TEX_IMAGE, -300.0f, 100.0f * i);
        snprintf(t->nodes[n].image, sizeof t->nodes[n].image, "%s", paths[i]);
    }
    imagelib_sync(s);
}

static const char* xd_node_image(const Scene* s, int k) {
    const NodeTree* t = s->materials[0].tree;
    int seen = 0;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == NODE_TEX_IMAGE && seen++ == k) return t->nodes[i].image;
    return "";
}

static void test_extdata_paths(void) {
    printf("\n[dados externos: caminhos relativos (//)]\n");
    CHECK(io_path_under("C:\\proj", "C:/Proj/tex/a.png") && strcmp(io_path_under("C:\\proj", "C:/Proj/tex/a.png"), "tex/a.png") == 0,
          "dentro da pasta, sem diferença de maiúsculas e barras");
    CHECK(!io_path_under("C:\\proj", "C:\\projeto\\a.png") && !io_path_under("C:\\proj", "D:\\proj\\a.png"),
          "outra pasta com o mesmo começo, outro disco: fora");
    IoPathBase prev = io_path_base_push("C:\\proj\\cena.tlend", true);
    char out[1024];
    io_path_store("C:\\proj\\tex\\a.png", out, sizeof out);
    CHECK(strcmp(out, "//tex/a.png") == 0, "gravado como //tex/a.png (%s)", out);
    io_path_store("D:\\outro\\b.png", out, sizeof out);
    CHECK(strcmp(out, "D:\\outro\\b.png") == 0, "fora da pasta: absoluto");
    io_path_base_pop(&prev);
    prev = io_path_base_push("E:\\copia\\cena.tlend", true);
    io_path_load("//tex/a.png", out, sizeof out);
    CHECK(strcmp(out, "E:\\copia\\tex\\a.png") == 0, "lido contra a pasta de onde abre (%s)", out);
    io_path_base_pop(&prev);
    prev = io_path_base_push("C:\\proj\\cena.tlend", false);
    io_path_store("C:\\proj\\tex\\a.png", out, sizeof out);
    CHECK(strcmp(out, "C:\\proj\\tex\\a.png") == 0, "caminhos absolutos: fica absoluto");
    io_path_base_pop(&prev);

    // a project folder, saved, then sent (copied) somewhere else
    char tex[1024], tex2[1024], outside[1024], file[1024], file2[1024];
    xd_path(tex, sizeof tex, "proj/tex/pele.png");
    xd_path(outside, sizeof outside, "fora/madeira.png");
    xd_path(file, sizeof file, "proj/cena.tlend");
    xd_write(tex, "PELE", 4);
    xd_write(outside, "MADEIRA", 7);
    const char* paths[] = { tex, outside, NULL };
    Scene s;
    xd_scene(&s, paths);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&s, &v, file, err, sizeof err), "salvar: %s", err);
    CHECK(xd_file_has(file, "image //tex/pele.png") && xd_file_has(file, "imgpath //tex/pele.png"),
          "a textura dentro da pasta foi gravada como //tex/pele.png");
    CHECK(!xd_file_has(file, "image //fora") && xd_file_has(file, "madeira.png"), "a de fora ficou absoluta");
    xd_path(file2, sizeof file2, "enviado/cena.tlend");
    xd_path(tex2, sizeof tex2, "enviado/tex/pele.png");
    xd_copy(file, file2);
    xd_copy(tex, tex2);
    Scene l;
    CHECK(scene_load_file(&l, &v, file2, err, sizeof err), "abrir a cópia: %s", err);
    CHECK(packfile_same_path(xd_node_image(&l, 0), tex2), "a textura aponta para a pasta da cópia (%s)", xd_node_image(&l, 0));
    CHECK(packfile_same_path(l.images[0].path, tex2) || packfile_same_path(l.images[1].path, tex2), "a lista de imagens também");
    CHECK(packfile_same_path(xd_node_image(&l, 1), outside), "a de fora segue absoluta");
    ExtList el = { 0 };
    extdata_list(&l, &el);
    CHECK(el.count == 2 && el.missing == 0, "nenhum arquivo faltando na cópia (%d, %d)", el.count, el.missing);
    extdata_list_free(&el);
    scene_clear(&l);
    // Make Paths Absolute
    s.absolute_paths = true;
    CHECK(scene_save_file(&s, &v, file, err, sizeof err), "salvar com caminhos absolutos");
    CHECK(!xd_file_has(file, "//tex/pele.png") && xd_file_has(file, "extpaths 1 0"), "absolutos: sem //, a opção gravada");
    CHECK(scene_load_file(&l, &v, file, err, sizeof err) && l.absolute_paths, "a opção volta ao abrir");
    scene_clear(&l);
    scene_clear(&s);
}

static void test_extdata_pack(void) {
    printf("\n[dados externos: empacotar e desempacotar]\n");
    packfile_clear();
    static uint8_t data[300000], back[400000];
    for (size_t i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 131u + (i >> 7));
    char tex[1024], file[1024];
    xd_path(tex, sizeof tex, "pack/tex/tijolo.png");
    xd_path(file, sizeof file, "pack/cena.tlend");
    CHECK(xd_write(tex, data, sizeof data), "textura de teste gravada");
    const char* paths[] = { tex, NULL };
    Scene s;
    xd_scene(&s, paths);
    int failed = -1;
    CHECK(extdata_pack_all(&s, &failed) == 1 && failed == 0, "1 arquivo empacotado");
    CHECK(packfile_is_packed(tex) && packfile_count() == 1, "na tabela dos empacotados");
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&s, &v, file, err, sizeof err), "salvar: %s", err);
    CHECK(xd_file_has(file, "tlpacked 1") && xd_file_has(file, "tlpacked_end"), "os bytes estão no .tlend");
    scene_clear(&s);
    // another computer: the texture is gone, nothing packed in memory
    tl_remove_file(tex);
    packfile_clear();
    Scene l;
    CHECK(scene_load_file(&l, &v, file, err, sizeof err), "abrir sem a textura no disco: %s", err);
    CHECK(packfile_is_packed(xd_node_image(&l, 0)), "a textura volta empacotada");
    size_t n = xd_read(xd_node_image(&l, 0), back, sizeof back);
    CHECK(n == sizeof data && memcmp(back, data, n) == 0, "quem abre o caminho lê a cópia empacotada (%zu bytes)", n);
    uint64_t sz = 0;
    bool isdir = false;
    CHECK(!tl_file_stat(tex, &sz, NULL, &isdir), "e o original continua sem existir");
    ExtList el = { 0 };
    extdata_list(&l, &el);
    CHECK(el.count == 1 && el.packed == 1 && el.missing == 0, "a lista mostra empacotado, nada faltando");
    extdata_list_free(&el);
    // packed again on save (the copy in the cache): the file keeps the bytes
    CHECK(scene_save_file(&l, &v, file, err, sizeof err) && xd_file_has(file, "tlpacked 1"), "salvar de novo mantém o empacotado");
    // Unpack: Use files in the file's folder
    CHECK(extdata_unpack_all(&l, UNPACK_USE_LOCAL, file, &failed) == 1 && failed == 0, "desempacotado");
    char local[1024];
    xd_path(local, sizeof local, "pack/textures/tijolo.png");
    CHECK(packfile_same_path(xd_node_image(&l, 0), local), "o caminho agora é //textures/tijolo.png (%s)", xd_node_image(&l, 0));
    CHECK(!packfile_is_packed(local) && packfile_count() == 0, "nada mais empacotado");
    n = xd_read(local, back, sizeof back);
    CHECK(n == sizeof data && memcmp(back, data, n) == 0, "o arquivo gravado tem os bytes da textura");
    CHECK(scene_save_file(&l, &v, file, err, sizeof err) && !xd_file_has(file, "tlpacked") &&
              xd_file_has(file, "image //textures/tijolo.png"), "salvo sem bytes, com o caminho relativo");
    scene_clear(&l);
    // Unpack to the original location and Remove
    xd_write(tex, data, sizeof data);
    xd_scene(&s, paths);
    extdata_pack_all(&s, NULL);
    tl_remove_file(tex);
    CHECK(extdata_unpack_one(&s, tex, UNPACK_USE_ORIGINAL, file, err, sizeof err), "desempacotar no local original");
    n = xd_read(tex, back, sizeof back);
    CHECK(n == sizeof data && !packfile_is_packed(tex), "o original foi recriado");
    extdata_pack_all(&s, NULL);
    CHECK(extdata_unpack_one(&s, tex, UNPACK_REMOVE, file, err, sizeof err) && !packfile_is_packed(tex) &&
              packfile_same_path(xd_node_image(&s, 0), tex), "descartar a cópia: o caminho fica");
    scene_clear(&s);
    // a later file's load keeps only its own packed files
    packfile_add_cached("C:\\velho\\x.png", tex, 4, 1);
    uint32_t st = packfile_stamp_begin();
    packfile_add_cached("C:\\novo\\y.png", tex, 4, 2);
    packfile_stamp_end();
    packfile_keep_stamp(st);
    CHECK(!packfile_is_packed("C:\\velho\\x.png") && packfile_is_packed("c:/NOVO/y.png"), "só os do arquivo aberto ficam");
    packfile_clear();
}

static void test_extdata_find(void) {
    printf("\n[dados externos: procura de arquivos faltando]\n");
    char a[1024], b[1024], c[1024], d[1024], e[1024], f2[1024], root[1024];
    xd_path(root, sizeof root, "achar");
    xd_path(a, sizeof a, "achar/backup/Projeto/tex/pele.png");       // the project folder moved
    xd_path(b, sizeof b, "achar/outro/renomeado_final.png");          // a renamed copy (fingerprint)
    xd_path(c, sizeof c, "achar/fotos/olho.jpg");                     // another extension
    xd_path(d, sizeof d, "achar/coisas/pele_final (2).png");          // a similar name
    xd_path(e, sizeof e, "achar/x/som.wav");                          // the same name, other content
    xd_path(f2, sizeof f2, "achar/y/som.mp3");
    static uint8_t data[200000];
    for (size_t i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 7u + 3u);
    xd_write(a, "PELE", 4);
    xd_write(b, data, sizeof data);
    xd_write(c, "OLHO", 4);
    xd_write(d, "PF", 2);
    xd_write(e, "OUTRO", 5);
    xd_write(f2, "MP3", 3);
    FindItem it[5];
    memset(it, 0, sizeof it);
    snprintf(it[0].path, sizeof it[0].path, "Q:\\Trabalho\\Projeto\\tex\\pele.png");
    snprintf(it[1].path, sizeof it[1].path, "Q:\\Trabalho\\Projeto\\tex\\cabelo.png");
    it[1].has_fp = assetfind_fingerprint(b, &it[1].size, &it[1].qhash); // what the .tlend recorded
    snprintf(it[2].path, sizeof it[2].path, "Q:\\Trabalho\\olho.png");
    snprintf(it[3].path, sizeof it[3].path, "Q:\\Trabalho\\Pele Final.png");
    snprintf(it[4].path, sizeof it[4].path, "Q:\\Trabalho\\som.wav");
    it[4].has_fp = true;
    it[4].size = 999;
    it[4].qhash = 12345;
    it[4].kind = EXT_SOUND;
    const char* roots[] = { root };
    volatile int32_t scanned = 0;
    double t0 = tl_time_seconds();
    assetfind_run(it, 5, roots, 1, NULL, &scanned);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    CHECK(it[0].match == FIND_SAME_PLACE && packfile_same_path(it[0].found, a), "pasta do projeto movida: Mesmo lugar (%d, %s)",
          it[0].match, it[0].found);
    CHECK(it[1].match == FIND_IDENTICAL && packfile_same_path(it[1].found, b), "renomeada: Idêntico pela assinatura (%d, %s)",
          it[1].match, it[1].found);
    CHECK(it[2].match == FIND_OTHER_EXT && packfile_same_path(it[2].found, c), "outra extensão: .png -> .jpg (%d)", it[2].match);
    CHECK(it[3].match == FIND_SIMILAR && packfile_same_path(it[3].found, d), "nome parecido: 'Pele Final' ~ 'pele_final (2)' (%d)",
          it[3].match);
    CHECK(it[4].match >= FIND_SAME_NAME && it[4].content_differs && packfile_same_path(it[4].found, e),
          "mesmo nome, conteúdo diferente do salvo: marcado (%d, %d)", it[4].match, it[4].content_differs);
    CHECK(scanned >= 6, "arquivos vistos: %d", (int)scanned);
    printf("    procura: %.1f ms\n", ms);
    // the job on its thread gives the same
    FindItem j2[1];
    memset(j2, 0, sizeof j2);
    snprintf(j2[0].path, sizeof j2[0].path, "Q:\\Trabalho\\Projeto\\tex\\pele.png");
    FindJob* job = assetfind_start(j2, 1, roots, 1);
    for (int w = 0; w < 2000 && !assetfind_done(job); w++) tl_sleep_seconds(0.005);
    int cnt = 0;
    const FindItem* res = assetfind_items(job, &cnt);
    CHECK(res && cnt == 1 && res[0].match == FIND_SAME_PLACE, "a procura em segundo plano acha o mesmo");
    assetfind_free(job);
    // a scene with a missing texture finds it and renames every user
    char gone[1024];
    xd_path(gone, sizeof gone, "sumiu/Projeto/tex/pele.png");
    const char* paths[] = { gone, NULL };
    Scene s;
    xd_scene(&s, paths);
    ExtList el = { 0 };
    extdata_list(&s, &el);
    CHECK(el.missing == 1, "a textura aparece como faltando");
    extdata_list_free(&el);
    FindItem one;
    memset(&one, 0, sizeof one);
    snprintf(one.path, sizeof one.path, "%s", gone);
    assetfind_run(&one, 1, roots, 1, NULL, NULL);
    CHECK(one.found[0] && extdata_rename(&s, gone, one.found) >= 2, "usar o encontrado troca o node e a lista de imagens");
    extdata_list(&s, &el);
    CHECK(el.missing == 0, "nada mais faltando");
    extdata_list_free(&el);
    scene_clear(&s);
    // the fingerprints go with the file
    char tex[1024], file[1024];
    xd_path(tex, sizeof tex, "fp/tex/a.png");
    xd_path(file, sizeof file, "fp/cena.tlend");
    xd_write(tex, data, 1000);
    const char* p2[] = { tex, NULL };
    xd_scene(&s, p2);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&s, &v, file, err, sizeof err) && xd_file_has(file, "tlassets 1"), "assinaturas gravadas");
    assetfind_clear_notes();
    Scene l;
    uint64_t nsz = 0, nqh = 0;
    CHECK(scene_load_file(&l, &v, file, err, sizeof err) && assetfind_noted(tex, &nsz, &nqh) && nsz == 1000,
          "e lidas ao abrir (%llu)", (unsigned long long)nsz);
    scene_clear(&l);
    scene_clear(&s);
}

// "tlender_tests extdata keep": also leaves extdata_tmp/demo/cena.tlend for a look in the app: its texture renamed and
// moved after the save (the External Data window opens on it and finds it as Identical).
static void test_extdata_demo(void) {
    char tex[1024], moved[1024], file[1024];
    xd_path(tex, sizeof tex, "demo/tex/tijolo.png");
    xd_path(moved, sizeof moved, "demo/backup/textura_renomeada.png");
    xd_path(file, sizeof file, "demo/cena.tlend");
    static uint8_t data[50000];
    for (size_t i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 13u + 5u);
    xd_write(tex, data, sizeof data);
    const char* paths[] = { tex, NULL };
    Scene s;
    xd_scene(&s, paths);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, file, err, sizeof err);
    scene_clear(&s);
    xd_copy(tex, moved);
    tl_remove_file(tex);
    printf("    demo: %s (%s)\n", file, ok ? "ok" : err);
}

static void test_extdata_all(bool keep) {
    char rel[] = "extdata_tmp";
    tl_remove_tree(rel);
    tl_make_dirs(rel);
    if (!_fullpath(g_xd, rel, sizeof g_xd)) snprintf(g_xd, sizeof g_xd, "%s", rel);
    test_extdata_paths();
    test_extdata_pack();
    test_extdata_find();
    if (keep) test_extdata_demo();
    else tl_remove_tree(rel);
}
