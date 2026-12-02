// In-app manual (docs.c): the parser, the three languages' manuals (same pages, every link and shortcut resolves),
// the F1 pages and search. Included by test_core.c.
#include "docs.h"
#include "examples.h"
#include "image.h"
#include "platform_files.h"
#include "screen.h"

#include "test_docs_nodes.c"

static void test_docs_parser(void) {
    const char* text = "\xEF\xBB\xBF# Cap {#c1}\r\n"
                       "Intro do capítulo.\r\n"
                       "\n"
                       "## Tópico um {#t1}\n"
                       "@tags extra palavra\n"
                       "Linha um\n"
                       "linha dois.\n"
                       "\n"
                       "- bala\n"
                       "  continua\n"
                       "- outra\n"
                       "| Tecla | Ação |\n"
                       "|---|---|\n"
                       "| {key:UNDO} | Desfaz |\n"
                       "> nota\n"
                       "> segue\n"
                       "### Sub\n"
                       "@see c1 t2\n"
                       "@keymap WINDOW\n"
                       "## Tópico dois {#t2}\n"
                       "Texto.\n";
    Doc d;
    bool ok = docs_parse(&d, text);
    CHECK(ok && d.chapter_count == 1 && d.topic_count == 2, "manual de teste: 1 capítulo, 2 tópicos (%s)", d.error);
    if (d.topic_count == 2) {
        const DocTopic* t = &d.topics[0];
        CHECK(!strcmp(t->id, "t1") && !strcmp(t->title, "Tópico um") && !strcmp(t->tags, "extra palavra"), "título, id e tags");
        CHECK(d.chapters[0].block_count == 1 && !strcmp(d.blocks[d.chapters[0].first_block].text, "Intro do capítulo."),
              "introdução do capítulo (sem \\r)");
        const DocBlock* b = &d.blocks[t->first_block];
        int n = t->block_count;
        CHECK(n == 9, "blocos do tópico: %d", n);
        if (n == 9) {
            CHECK(b[0].type == DOC_PARA && !strcmp(b[0].text, "Linha um linha dois."), "parágrafo junta as linhas");
            CHECK(b[1].type == DOC_BULLET && !strcmp(b[1].text, "bala continua"), "linha recuada continua o item");
            CHECK(b[2].type == DOC_BULLET && b[3].type == DOC_ROW_HEAD && b[4].type == DOC_ROW, "lista e tabela com cabeçalho");
            CHECK(!strcmp(b[4].text, "{key:UNDO}") && !strcmp(b[4].text2, "Desfaz"), "colunas da tabela");
            CHECK(b[5].type == DOC_NOTE && !strcmp(b[5].text, "nota segue"), "nota de duas linhas");
            CHECK(b[6].type == DOC_HEADING && b[7].type == DOC_SEE && b[8].type == DOC_KEYMAP, "subtítulo, veja também e atalhos");
        }
        CHECK(d.topics[1].block_count == 1 && d.chapters[0].topic_count == 2, "segundo tópico");
    }
    docs_free(&d);
    Doc bad;
    CHECK(!docs_parse(&bad, "## Solto {#x}\n") && bad.error[0], "tópico fora de capítulo é erro");
    docs_free(&bad);
    CHECK(!docs_parse(&bad, "# A {#a}\n## B\n") && bad.error[0], "tópico sem id é erro");
    docs_free(&bad);
    CHECK(!docs_parse(&bad, "# A {#a}\n## B {#b}\n## C {#b}\n") && bad.error[0], "id repetido é erro");
    docs_free(&bad);

    char out[256];
    docs_expand("Desfazer: {key:UNDO}.", NULL, out, sizeof out);
    CHECK(strstr(out, "Z") && !strstr(out, "{key:"), "{key:UNDO} vira o atalho (%s)", out);
    docs_expand("{key:NAO_EXISTE}", NULL, out, sizeof out);
    CHECK(strstr(out, "?NAO_EXISTE?") != NULL, "ação desconhecida aparece marcada");
    docs_fold("Ação Ç Ñ", out, sizeof out);
    CHECK(!strcmp(out, "acao c n"), "busca sem acento nem caixa (%s)", out);
    CHECK(docs_match("Animação por Camadas", "camadas animacao") && !docs_match("Animação", "camadas"), "todas as palavras");
    CHECK(docs_match_any("Tween: entre vizinhos", "tween buffer") && !docs_match_any("Tween", "x buffer"),
          "destaque: alguma palavra (de 2 letras ou mais)");
}

// Every {key:...} of a text names a keymap action.
static bool keys_resolve(const char* s, char* bad, size_t cap) {
    for (const char* p = strstr(s, "{key:"); p; p = strstr(p + 5, "{key:")) {
        const char* e = strchr(p, '}');
        char id[64] = "";
        if (e && (size_t)(e - p - 5) < sizeof id) {
            memcpy(id, p + 5, (size_t)(e - p - 5));
            id[e - p - 5] = '\0';
        }
        if (!e || docs_action_from_id(id) < 0) {
            snprintf(bad, cap, "%s", id[0] ? id : p);
            return false;
        }
    }
    return true;
}

static void test_docs_manuals(void) {
    static const char* langs[LANG_COUNT] = { "pt", "en", "es" };
    const Doc* pt = docs_get(LANG_PT_BR);
    for (int l = 0; l < LANG_COUNT; l++) {
        Doc d;
        bool ok = docs_parse(&d, docs_source(l));
        CHECK(ok, "manual_%s.md lido sem erros (%s)", langs[l], d.error);
        CHECK(d.chapter_count >= 8 && d.topic_count >= 50, "manual_%s: %d capítulos, %d tópicos", langs[l], d.chapter_count,
              d.topic_count);
        // The same pages, in the same order, as the Portuguese one.
        bool same = d.chapter_count == pt->chapter_count && d.topic_count == pt->topic_count;
        for (int i = 0; same && i < d.chapter_count; i++) same = !strcmp(d.chapters[i].id, pt->chapters[i].id);
        for (int i = 0; same && i < d.topic_count; i++)
            same = !strcmp(d.topics[i].id, pt->topics[i].id) && d.topics[i].chapter == pt->topics[i].chapter;
        CHECK(same, "manual_%s tem os mesmos capítulos e tópicos que o pt", langs[l]);
        int empty = 0, bad_keys = 0, bad_links = 0, bad_ctx = 0;
        char bad[96] = "";
        for (int t = 0; t < d.topic_count; t++)
            if (d.topics[t].block_count <= 0 || !d.topics[t].title[0]) empty++;
        for (int b = 0; b < d.block_count; b++) {
            const DocBlock* k = &d.blocks[b];
            if (!keys_resolve(k->text, bad, sizeof bad) || (k->text2 && !keys_resolve(k->text2, bad, sizeof bad))) bad_keys++;
            if (k->type == DOC_SEE) {
                char ids[512];
                snprintf(ids, sizeof ids, "%s", k->text);
                for (char* w = strtok(ids, " "); w; w = strtok(NULL, " "))
                    if (docs_find_topic(&d, w) < 0 && docs_find_chapter(&d, w) < 0) {
                        bad_links++;
                        snprintf(bad, sizeof bad, "%s", w);
                    }
            }
            if (k->type == DOC_KEYMAP && docs_context_from_name(k->text) < 0) bad_ctx++;
        }
        CHECK(empty == 0, "manual_%s: todo tópico tem título e texto (%d vazios)", langs[l], empty);
        CHECK(bad_keys == 0, "manual_%s: todo {key:} é uma ação do keymap (%d, ex. %s)", langs[l], bad_keys, bad);
        CHECK(bad_links == 0, "manual_%s: todo @see leva a uma página (%d, ex. %s)", langs[l], bad_links, bad);
        CHECK(bad_ctx == 0, "manual_%s: todo @keymap é um contexto", langs[l]);
        // F1 pages: every editor in every mode.
        int missing = 0;
        for (int e = 0; e < ED_COUNT; e++)
            for (int m = 0; m < MODE_COUNT; m++)
                for (int ob = 0; ob < DOCS_OB_COUNT; ob++)
                    if (docs_find_topic(&d, docs_topic_for_editor(e, m, ob)) < 0) {
                        missing++;
                        snprintf(bad, sizeof bad, "%s", docs_topic_for_editor(e, m, ob));
                    }
        CHECK(missing == 0, "manual_%s: F1 de todo editor abre uma página (%d faltando, ex. %s)", langs[l], missing, bad);
        docs_free(&d);
    }
    // The shortcuts page lists every keymap context.
    int sc = docs_find_topic(pt, "shortcuts");
    bool all = false;
    for (int b = 0; sc >= 0 && b < pt->topics[sc].block_count; b++) {
        const DocBlock* k = &pt->blocks[pt->topics[sc].first_block + b];
        if (k->type == DOC_KEYMAP && docs_context_from_name(k->text) == KMC_COUNT) all = true;
    }
    CHECK(all, "a página de atalhos mostra o keymap inteiro");
}

static void test_docs_search(void) {
    const Doc* pt = docs_get(LANG_PT_BR);
    const Doc* en = docs_get(LANG_EN);
    DocHit hits[64];
    int n = docs_search(pt, NULL, "camadas maya", hits, 64);
    CHECK(n > 0 && !strcmp(pt->topics[hits[0].topic].id, "anim-layers"), "\"camadas maya\" acha as camadas de animação primeiro (%s)",
          n > 0 ? pt->topics[hits[0].topic].id : "nada");
    n = docs_search(pt, NULL, "ANIMACAO grafico", hits, 64);
    bool graph = false;
    for (int i = 0; i < n; i++) graph |= !strcmp(pt->topics[hits[i].topic].id, "graph-editor");
    CHECK(graph, "busca sem acento e sem caixa acha o Editor de gráficos");
    n = docs_search(en, NULL, "tween buffer", hits, 64);
    CHECK(n > 0 && !strcmp(en->topics[hits[0].topic].id, "graph-editor") && hits[0].block >= 0,
          "\"tween buffer\" acha o Graph Editor, com o bloco do trecho");
    // Shortcuts are searchable by key: the undo page names {key:UNDO}, and the shortcuts page lists every action.
    Keymap km;
    keymap_default(&km);
    char chord[64];
    keymap_display_action(&km, KM_UNDO, chord, sizeof chord);
    n = docs_search(pt, &km, chord, hits, 64);
    bool undo = false, shortcuts = false;
    for (int i = 0; i < n; i++) {
        undo |= !strcmp(pt->topics[hits[i].topic].id, "undo");
        shortcuts |= !strcmp(pt->topics[hits[i].topic].id, "shortcuts");
    }
    CHECK(undo && shortcuts, "buscar \"%s\" acha Desfazer e a página de atalhos", chord);
    CHECK(docs_search(pt, NULL, "xyzzyplugh", hits, 64) == 0, "busca sem resultado");
    CHECK(docs_search(pt, NULL, "   ", hits, 64) == 0, "busca vazia");
    n = docs_search(pt, NULL, "a", hits, 3);
    CHECK(n == 3 && hits[0].score >= hits[1].score && hits[1].score >= hits[2].score, "resultados limitados e ordenados");
}

// F5: screenshots and links.
static void test_docs_images_links(void) {
    Doc d;
    bool ok = docs_parse(&d, "# A {#a}\n## B {#b}\nTexto.\n![Uma legenda (com parênteses)](tela.png)\nDepois.\n");
    CHECK(ok && d.block_count == 3 && d.blocks[1].type == DOC_IMAGE && !strcmp(d.blocks[1].text, "Uma legenda (com parênteses)") &&
              !strcmp(d.blocks[1].text2, "tela.png") && d.blocks[2].type == DOC_PARA,
          "![legenda](arquivo.png) é um bloco de imagem (%s)", d.error);
    docs_free(&d);
    static const char* const bad_images[] = { "![x](../fora.png)", "![x](pasta/a.png)", "![x](C:a.png)", "![x](a.exe)",
                                              "![x](https://a.com/a.png)", "![sem arquivo]" };
    for (int i = 0; i < (int)(sizeof bad_images / sizeof bad_images[0]); i++) {
        char text[200];
        snprintf(text, sizeof text, "# A {#a}\n## B {#b}\n%s\n", bad_images[i]);
        CHECK(!docs_parse(&d, text) && d.error[0], "imagem recusada: %s", bad_images[i]);
        docs_free(&d);
    }

    const char* c = "Veja [desfazer](#undo), o [site](https://exemplo.org/a) ou [abra](example:mug). [N] e [x](nada) ficam.";
    DocSpan s;
    int kinds[4] = { 0 };
    char targets[256] = "", plain[256];
    const char* cur = c;
    while (docs_next_span(&cur, &s)) {
        kinds[s.kind]++;
        if (s.kind != DOC_LINK_NONE) {
            strncat(targets, s.target, sizeof targets - strlen(targets) - 2);
            strcat(targets, " ");
        }
    }
    CHECK(kinds[DOC_LINK_PAGE] == 1 && kinds[DOC_LINK_WEB] == 1 && kinds[DOC_LINK_EXAMPLE] == 1 &&
              !strcmp(targets, "undo https://exemplo.org/a mug "),
          "links de página, de endereço e de exemplo (%s)", targets);
    docs_plain(c, plain, sizeof plain);
    CHECK(!strcmp(plain, "Veja desfazer, o site ou abra. [N] e [x](nada) ficam."), "texto sem a marcação dos links (%s)", plain);
    CHECK(docs_has_links(c) && !docs_has_links("[N] e [x](nada), [y](file:c) e [z](javascript:1)"),
          "só os três tipos de destino viram link");

    // The addresses are not searched; the labels and the captions are.
    docs_parse(&d, "# A {#a}\n## B {#b}\nO [rotulo](https://segredo.example/zzz).\n![legenda](arquivoraro.png)\n");
    DocHit hit[4];
    CHECK(docs_search(&d, NULL, "rotulo legenda", hit, 4) == 1 && docs_search(&d, NULL, "segredo", hit, 4) == 0 &&
              docs_search(&d, NULL, "arquivoraro", hit, 4) == 0,
          "a busca acha rótulos e legendas, não endereços nem nomes de arquivo");
    docs_free(&d);
}

// Every link of every manual leads somewhere and every screenshot is there, in the three languages.
static void test_docs_manual_links(void) {
    static const char* langs[LANG_COUNT] = { "pt", "en", "es" };
    int shots0 = -1, examples0 = -1;
    for (int l = 0; l < LANG_COUNT; l++) {
        Doc d;
        docs_parse(&d, docs_source(l));
        int bad_pages = 0, bad_examples = 0, missing = 0, shots = 0, examples = 0;
        char bad[300] = "";
        for (int b = 0; b < d.block_count; b++) {
            const DocBlock* k = &d.blocks[b];
            if (k->type == DOC_IMAGE) {
                shots++;
                char path[1300];
                if (!docs_image_path(TLENDER_SOURCE_DIR "/data/manual", l, k->text2, path, sizeof path)) {
                    missing++;
                    snprintf(bad, sizeof bad, "%s", k->text2);
                } else {
                    int w = 0, h = 0;
                    char err[200];
                    uint8_t* rgba = png_read_rgba(path, &w, &h, err, sizeof err);
                    if (!rgba || w < 320 || h < 180 || w > 1920) {
                        missing++;
                        snprintf(bad, sizeof bad, "%s %dx%d", k->text2, w, h);
                    }
                    free(rgba);
                }
                continue;
            }
            for (int col = 0; col < 2; col++) {
                const char* cur = col == 0 ? k->text : k->text2;
                DocSpan s;
                while (cur && docs_next_span(&cur, &s)) {
                    if (s.kind == DOC_LINK_PAGE && docs_find_topic(&d, s.target) < 0 && docs_find_chapter(&d, s.target) < 0) {
                        bad_pages++;
                        snprintf(bad, sizeof bad, "%s", s.target);
                    }
                    if (s.kind == DOC_LINK_EXAMPLE) {
                        examples++;
                        if (!examples_find(s.target)) bad_examples++;
                    }
                }
            }
        }
        CHECK(bad_pages == 0 && bad_examples == 0, "manual_%s: todo link leva a uma página ou exemplo (%d, %d, ex. %s)", langs[l],
              bad_pages, bad_examples, bad);
        CHECK(missing == 0 && shots >= 6, "manual_%s: %d imagens, todas presentes e legíveis (%d faltando, ex. %s)", langs[l], shots,
              missing, bad);
        if (shots0 < 0) shots0 = shots, examples0 = examples;
        CHECK(shots == shots0 && examples == examples0 && examples >= 2, "manual_%s: as mesmas imagens e links de exemplo (%d, %d)",
              langs[l], shots, examples);
        static const char* const tasks[] = { "start-here", "start-model", "start-material", "start-rig", "start-animate",
                                             "start-render" };
        int found = 0;
        for (int i = 0; i < 6; i++) {
            int tp = docs_find_topic(&d, tasks[i]);
            bool shot = false;
            for (int b = 0; tp >= 0 && b < d.topics[tp].block_count; b++) shot |= d.blocks[d.topics[tp].first_block + b].type == DOC_IMAGE;
            found += shot;
        }
        CHECK(found == 6, "manual_%s: o tutorial e as 5 tarefas, cada página com uma imagem (%d de 6)", langs[l], found);
        docs_free(&d);
    }
}

// A file's bytes have no folder of the machine that made it.
static bool file_is_clean(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    static char buf[1 << 20];
    size_t n = fread(buf, 1, sizeof buf, f);
    bool whole = feof(f) != 0;
    fclose(f);
    static const char* const marks[] = { "Users\\", "Users/", "AppData", ":\\", "/home/" };
    for (int m = 0; m < (int)(sizeof marks / sizeof marks[0]); m++) {
        size_t len = strlen(marks[m]);
        for (size_t i = 0; i + len <= n; i++)
            if (!memcmp(buf + i, marks[m], len)) return false;
    }
    return whole;
}

// The example projects open, have what the tutorial says, and carry no personal path.
static void test_docs_examples(void) {
    CHECK(examples_count() >= 1 && examples_find("mug") && !examples_find("nao-existe") && !examples_get(examples_count()),
          "a lista de exemplos");
    CHECK(examples_inside("C:\\App\\data\\examples", "C:/App/data/examples/caneca.tlend") &&
              !examples_inside("C:/App/data/examples", "C:/App/data/examples2/a.tlend") &&
              !examples_inside("C:/App/data/examples", "C:/App/data/examples/") && !examples_inside("", "a.tlend"),
          "o que está dentro da pasta dos exemplos (abre sem nome)");
    uint64_t total = 0;
    for (int i = 0; i < examples_count(); i++) {
        const ExampleProject* e = examples_get(i);
        char path[1300], err[256] = "";
        snprintf(path, sizeof path, "%s/data/examples/%s", TLENDER_SOURCE_DIR, e->file);
        Scene* s = calloc(1, sizeof *s);
        View3D v;
        view3d_init(&v);
        bool ok = s && scene_load_file(s, &v, path, err, sizeof err);
        CHECK(ok && !err[0], "o exemplo %s abre sem aviso (%s)", e->id, err);
        if (ok) {
            int meshes = 0, cameras = 0, lights = 0, keyed = 0;
            for (int o = 0; o < s->object_count; o++) {
                meshes += s->objects[o].type == OBJ_MESH;
                cameras += s->objects[o].type == OBJ_CAMERA;
                lights += s->objects[o].type == OBJ_LIGHT;
            }
            CHECK(meshes >= 2 && cameras == 1 && lights >= 1 && s->material_count >= 2, "%s: malhas %d, câmera %d, luz %d, materiais %d",
                  e->id, meshes, cameras, lights, s->material_count);
            CHECK(!strncmp(s->render.out.filepath, "//", 2), "%s: a saída do render é relativa (%s)", e->id, s->render.out.filepath);
            if (!strcmp(e->id, "bounce")) {
                float z[3] = { 0 };
                static const float at[3] = { 1.0f, 13.0f, 37.0f }; // 37 = 13 one cycle later
                for (int o = 0; o < s->object_count; o++)
                    if (!strcmp(s->objects[o].name, "Bola")) {
                        for (int k = 0; k < 3; k++) {
                            anim_evaluate_scene(s, at[k]);
                            z[k] = s->objects[o].loc.z;
                        }
                        keyed = 1;
                    }
                CHECK(keyed && z[0] - z[1] > 1.0f && fabsf(z[2] - z[1]) < 0.01f && s->frame_start == 1 && s->frame_end == 24,
                      "bola quicando: sobe e desce e o ciclo repete (z %.2f, %.2f, %.2f)", z[0], z[1], z[2]);
            }
            scene_clear(s);
        }
        free(s);
        CHECK(file_is_clean(path), "%s sem caminho desta máquina nos bytes", e->file);
        uint64_t size = 0;
        tl_file_stat(path, &size, NULL, NULL);
        total += size;
    }
    CHECK(total > 0 && total < 1024 * 1024, "exemplos leves: %u KB", (unsigned)(total / 1024));
}

// "**bold**": the renderer makes a bold run of it and no mark is left in what is shown, in the three languages.
static void test_docs_bold(void) {
    static const char* langs[LANG_COUNT] = { "pt", "en", "es" };
    const char* c = "a **Point** mode, 2**3 e **dois  **";
    DocSpan s;
    int bolds = 0;
    char plain[200];
    while (docs_next_span(&c, &s))
        if (s.bold) bolds++;
    CHECK(bolds == 1, "negrito: uma corrida em negrito no texto de prova (%d)", bolds);
    docs_plain("**File > New: 2D Animation** e **Point** mode, 2**3", plain, sizeof plain);
    CHECK(!strcmp(plain, "File > New: 2D Animation e Point mode, 2**3"), "negrito: docs_plain tira as marcas (%s)", plain);
    CHECK(docs_has_links("a **b** c"), "negrito: pede o desenho span a span");
    for (int l = 0; l < LANG_COUNT; l++) {
        Doc d;
        docs_parse(&d, docs_source(l));
        int stray = 0;
        char bad[120] = "";
        for (int b = 0; b < d.block_count; b++) {
            const DocBlock* k = &d.blocks[b];
            for (int col = 0; col < 2; col++) {
                const char* t = col == 0 ? k->text : k->text2;
                if (!t || (col == 1 && k->type == DOC_IMAGE) || strstr(t, "2**3") || strstr(t, "2 ** 2")) continue;
                char* out = malloc(strlen(t) + 1);
                docs_plain(t, out, strlen(t) + 1);
                bool shown_plain = col == 0 && (k->type == DOC_HEADING || k->type == DOC_ROW || k->type == DOC_ROW_HEAD);
                if (strstr(out, "**") || (shown_plain && strstr(t, "**")) || strstr(t, "**") != NULL) {
                    int n = 0;
                    for (const char* q = t; (q = strstr(q, "**")); q += 2) n++;
                    if (strstr(out, "**") || (shown_plain && n) || (n & 1)) {
                        stray++;
                        snprintf(bad, sizeof bad, "%.100s", t);
                    }
                }
                free(out);
            }
        }
        CHECK(stray == 0, "negrito: manual_%s sem '**' solto no que aparece (%d, ex.: %s)", langs[l], stray, bad);
    }
}

static void test_docs_all(void) {
    printf("\n== Manual ==\n");
    test_docs_parser();
    test_docs_manuals();
    test_docs_images_links();
    test_docs_manual_links();
    test_docs_bold();
    test_docs_examples();
    test_docs_search();
    test_docs_nodes_all();
}
