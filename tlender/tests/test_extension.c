// Extensions and the script examples (extension.h, plan item F4): packages that try to write outside their folder or
// pass the limits are refused whole, installing runs nothing and leaves the extension off, only enabling runs it,
// disabling takes everything away, links are never followed, and the examples that ship do what they say. Included by
// test_core.c. With TLENDER_PYTHON=none the parts that run Python are checked as refused.
#include "extension.h"

static char ext_base[600]; // the work folder; the extensions' root is <ext_base>/root

static const char* ext_path(const char* rel) {
    static char out[4][900];
    static int at;
    at = (at + 1) % 4;
    snprintf(out[at], sizeof out[at], "%s/%s", ext_base, rel);
    return out[at];
}

static bool ext_exists(const char* path) { return tl_file_stat(path, NULL, NULL, NULL); }

static void ext_put(const char* path, const char* text) {
    char dir[900];
    snprintf(dir, sizeof dir, "%s", path);
    char* slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        tl_make_dirs(dir);
    }
    FILE* f = tl_fopen(path, "wb");
    if (f) {
        fwrite(text, 1, strlen(text), f);
        fclose(f);
    }
}

// A zip from names and texts (NULL ends).
static bool ext_zip(const char* path, const char* const* names, const char* const* texts, bool deflate) {
    const uint8_t* data[16];
    size_t sizes[16];
    int n = 0;
    while (names[n] && n < 16) {
        data[n] = (const uint8_t*)texts[n];
        sizes[n] = strlen(texts[n]);
        n++;
    }
    return zip_write(path, names, data, sizes, n, deflate);
}

#define EXT_MANIFEST_A "{\"name\": \"Alfa\", \"version\": \"1.0\", \"author\": \"Teste\", \"id\": \"alfa\"}"

// Installing it is refused with a reason, and nothing of it stays.
static void ext_refused(const char* zip, const char* what) {
    char err[400] = "", id[49] = "x";
    int before = extension_refresh();
    bool ok = extension_install(zip, id, sizeof id, err, sizeof err);
    CHECK(!ok && err[0] && !id[0] && extension_refresh() == before && !ext_exists(ext_path("root/.staging")) &&
              !ext_exists(ext_path("root/.staging.zip")),
          "recusado inteiro: %s (%s)", what, err);
}

static void test_extension_paths(void) {
    printf("extensões: caminhos\n");
    static const char* const good[] = { "main.py", "lib/a b.py", "dados/ícone.png", "a/b/c/d/e/f/g/h", "console.py", "com10.txt" };
    static const char* const bad[] = { "",      "..",         "../x",    "a/../../x", "a/..",     "./x",       "/etc/x",   "C:/x",
                                       "c:x",   "a\\..\\x",   "a//b",    "a/",        ".. /x",    "... /x",    "x.",       "x /y",
                                       "CON",   "nul.txt",    "a/Com1",  "lpt9.py",   "a.py:ads", "a*b",       "a?b",      "a|b",
                                       "a<b",   "a\"b",       "a\tb",    "aux .txt",  "a/b/c/d/e/f/g/h/i" };
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) CHECK(extension_path_safe(good[i]), "caminho aceito: %s", good[i]);
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(!extension_path_safe(bad[i]), "caminho recusado: [%s]", bad[i]);
    char longname[200];
    memset(longname, 'a', sizeof longname - 1);
    longname[sizeof longname - 1] = '\0';
    CHECK(!extension_path_safe(longname), "caminho longo demais recusado");
}

static void test_extension_zips(void) {
    printf("extensões: zips maliciosos e limites\n");
    char zip[900];
    snprintf(zip, sizeof zip, "%s", ext_path("mau.zip")); // kept: ext_path's buffers are reused
    static const char* const evil[] = { "../fora.py",      "a/../../fora.py", "..\\fora.py",  "/fora.py",
                                        "C:/fora.py",      ".. /fora.py",     "sub/.../x.py", "main.py:oculto",
                                        "CON",             "x/nul.py" };
    for (size_t i = 0; i < sizeof evil / sizeof evil[0]; i++) {
        // a good package with one bad entry: all of it is refused
        const char* names[] = { "tlender_extension.json", "main.py", evil[i], NULL };
        const char* texts[] = { EXT_MANIFEST_A, "x = 1\n", "mau\n" };
        ext_zip(zip, names, texts, false);
        ext_refused(zip, evil[i]);
    }
    CHECK(!ext_exists(ext_path("fora.py")) && !ext_exists(ext_path("root/fora.py")), "nada foi escrito fora da pasta");
    {
        const char* names[] = { "tlender_extension.json", "main.py", "Main.py", NULL };
        const char* texts[] = { EXT_MANIFEST_A, "x = 1\n", "x = 2\n" };
        ext_zip(zip, names, texts, false);
        ext_refused(zip, "dois nomes iguais para o Windows");
    }
    ext_put(zip, "isto nao e um zip, so um texto qualquer com mais de vinte e dois bytes");
    ext_refused(zip, "não é zip");

    // limits: one file too big, all of them too big, too many, the zip itself too big, a lying size
    size_t big = (size_t)EXTENSION_FILE_MAX + 1;
    uint8_t* zeros = calloc((size_t)EXTENSION_ZIP_MAX + 1024, 1);
    CHECK(zeros != NULL, "memória do teste de limites");
    if (zeros) {
        const char* names[8] = { "tlender_extension.json", "main.py", "a.bin", "b.bin", "c.bin", "d.bin" };
        const uint8_t* data[8] = { (const uint8_t*)EXT_MANIFEST_A, (const uint8_t*)"x = 1\n", zeros, zeros, zeros, zeros };
        size_t sizes[8] = { strlen(EXT_MANIFEST_A), 6, big, 0, 0, 0 };
        zip_write(zip, names, data, sizes, 3, true);
        ext_refused(zip, "um arquivo acima do limite (bomba de zip)");
        for (int i = 2; i < 6; i++) sizes[i] = (size_t)13 << 20;
        zip_write(zip, names, data, sizes, 6, true);
        ext_refused(zip, "soma desempacotada acima do limite");
        sizes[2] = (size_t)EXTENSION_ZIP_MAX + 100;
        zip_write(zip, names, data, sizes, 3, false);
        ext_refused(zip, "o próprio zip acima do limite");
        // a size that lies: the central directory says 10 bytes, the data inflates to 64 KB
        sizes[2] = 65536;
        zip_write(zip, names, data, sizes, 3, true);
        FILE* f = tl_fopen(zip, "rb");
        static uint8_t bytes[1 << 16];
        size_t n = f ? fread(bytes, 1, sizeof bytes, f) : 0;
        if (f) fclose(f);
        int entry = 0;
        for (size_t i = 0; i + 46 < n; i++)
            if (!memcmp(bytes + i, "PK\1\2", 4) && entry++ == 2) {
                bytes[i + 24] = 10;
                bytes[i + 25] = bytes[i + 26] = bytes[i + 27] = 0;
            }
        f = tl_fopen(zip, "wb");
        if (f) {
            fwrite(bytes, 1, n, f);
            fclose(f);
        }
        ext_refused(zip, "tamanho declarado menor que o real");
        free(zeros);
    }
    {
        static char many[EXTENSION_FILES_MAX + 1][24];
        static const char* names[EXTENSION_FILES_MAX + 1];
        static const uint8_t* data[EXTENSION_FILES_MAX + 1];
        static size_t sizes[EXTENSION_FILES_MAX + 1];
        for (int i = 0; i <= EXTENSION_FILES_MAX; i++) {
            snprintf(many[i], sizeof many[i], i ? "f%d.txt" : "tlender_extension.json", i);
            names[i] = many[i];
            data[i] = (const uint8_t*)(i ? "" : EXT_MANIFEST_A);
            sizes[i] = i ? 0 : strlen(EXT_MANIFEST_A);
        }
        zip_write(zip, names, data, sizes, EXTENSION_FILES_MAX + 1, false);
        ext_refused(zip, "arquivos demais");
    }

    // manifests
    static const char* const manifests[] = {
        "isto nao e json",
        "[1, 2]",
        "{\"version\": \"1\", \"author\": \"a\"}",
        "{\"name\": \"N\", \"author\": \"a\"}",
        "{\"name\": \"N\", \"version\": \"1\"}",
        "{\"name\": \"N\", \"version\": \"1\", \"author\": \"a\", \"id\": \"../fora\"}",
        "{\"name\": \"N\", \"version\": \"1\", \"author\": \"a\", \"id\": \".staging\"}",
        "{\"name\": \"N\", \"version\": \"1\", \"author\": \"a\", \"id\": \"con\"}",
        "{\"name\": \"???\", \"version\": \"1\", \"author\": \"a\"}",
        "{\"name\": \"N\", \"version\": \"1\", \"author\": \"a\", \"main\": \"../main.py\"}",
        "{\"name\": \"N\", \"version\": \"1\", \"author\": \"a\", \"main\": \"outro.py\"}",
        "{\"name\": \"N\", \"version\": \"1\", \"author\": \"a\", \"main\": \"tlender_extension.json\"}",
    };
    for (size_t i = 0; i < sizeof manifests / sizeof manifests[0]; i++) {
        const char* names[] = { "tlender_extension.json", "main.py", NULL };
        const char* texts[] = { manifests[i], "x = 1\n" };
        ext_zip(zip, names, texts, false);
        ext_refused(zip, manifests[i]);
    }
    {
        const char* names[] = { "main.py", NULL };
        const char* texts[] = { "x = 1\n" };
        ext_zip(zip, names, texts, false);
        ext_refused(zip, "sem manifesto");
    }
    CHECK(extension_refresh() == 0, "nada ficou instalado depois de todos os recusados");
}

// The sentinel says whether the code ran: main.py writes it.
static void ext_main_text(char* out, size_t cap) {
    snprintf(out, cap,
             "import tlender\n"
             "open(r'%s', 'a').write('rodou ')\n"
             "p = tlender.ui.panel('Da extensao')\n"
             "p.number('n', 'N', 5, 1, 10).checkbox('c', 'C', True).text_field('t', 'T', 'oi')\n"
             "p.choice('e', 'E', ['um', 'dois', 'tres'], 'dois').same_line()\n"
             "p.button('Vai', lambda: tlender.ops.object.add(type='cube', name='Ext%%d' %% p.value('n')))\n"
             "p.separator().slider('scene.frame_current', 1, 100, 'Q')\n"
             "def menu():\n"
             "    tlender.ui.menu_add('Depois', lambda: None)\n"
             "tlender.ui.menu_add('Menu da extensao', menu)\n"
             "tlender.handlers.frame_change.append(lambda: print('quadro da extensao'))\n"
             "def unregister():\n"
             "    open(r'%s', 'a').write('saiu ')\n",
             ext_path("sentinela.txt"), ext_path("sentinela.txt"));
}

static bool ext_sentinel(const char* want) {
    char text[200] = "";
    FILE* f = tl_fopen(ext_path("sentinela.txt"), "rb");
    if (f) {
        size_t n = fread(text, 1, sizeof text - 1, f);
        text[n] = '\0';
        fclose(f);
    }
    return !strcmp(text, want);
}

static const ExtensionInfo* ext_get(const char* id) {
    extension_refresh();
    return extension_at(extension_find(id));
}

static void test_extension_life(void) {
    printf("extensões: instalar, ligar, desligar, excluir\n");
    static Scene s, back;
    scene_init_empty(&s);
    OpContext c;
    script_ctx(&c, &s);
    char err[400] = "", id[49] = "", code[2048];
    ext_main_text(code, sizeof code);
    char zip[900], tlend[900];
    snprintf(zip, sizeof zip, "%s", ext_path("alfa.zip"));
    // everything inside one folder, with files that try to turn it on
    const char* names[] = { "alfa-1.0/tlender_extension.json", "alfa-1.0/main.py", "alfa-1.0/enabled.txt", NULL };
    const char* texts[] = { EXT_MANIFEST_A, code, "alfa\n" };
    ext_zip(zip, names, texts, true);
    bool loaded_before = script_loaded();
    CHECK(extension_install(zip, id, sizeof id, err, sizeof err) && !strcmp(id, "alfa"), "o zip bom instala: %s", err);
    const ExtensionInfo* x = ext_get("alfa");
    CHECK(x && !strcmp(x->name, "Alfa") && !strcmp(x->version, "1.0") && !strcmp(x->author, "Teste") && !x->error[0],
          "listada com nome, versão e autor");
    CHECK(x && !x->enabled && !x->running, "nasce desligada (um enabled.txt dentro do pacote não liga)");
    CHECK(extension_load_enabled(&c, err, sizeof err) == 0 && ext_sentinel("") && script_loaded() == loaded_before,
          "instalar, listar e abrir o programa não executam nada nem carregam o Python");

    // opening a .tlend turns nothing on
    char lerr[200] = "";
    snprintf(tlend, sizeof tlend, "%s", ext_path("cena.tlend"));
    View3D view;
    view3d_init(&view);
    char save_line[1100];
    snprintf(save_line, sizeof save_line, "file.save path=\"%s\"", tlend);
    op_call_line(&c, save_line, lerr, sizeof lerr);
    CHECK(ext_exists(tlend), "cena de teste salva: %s", lerr);
    scene_init_empty(&back);
    CHECK(scene_load_file(&back, NULL, tlend, lerr, sizeof lerr), "abre: %s", lerr);
    scene_clear(&back);
    x = ext_get("alfa");
    CHECK(x && !x->enabled && ext_sentinel("") && script_loaded() == loaded_before, "abrir um .tlend não liga extensão");
    CHECK(!op_find("extension.enable") && !op_find("extension.install"), "nenhum operador liga ou instala extensão");

    // an id left on without its folder does not turn on what comes later
    ext_put(ext_path("root/enabled.txt"), "fantasma\nalfa\n");
    x = ext_get("alfa");
    CHECK(x && x->enabled, "enabled.txt do programa diz o que está ligado");
    CHECK(extension_install(zip, id, sizeof id, err, sizeof err), "instalar de novo por cima: %s", err);
    x = ext_get("alfa");
    char on[200] = "";
    FILE* f = tl_fopen(ext_path("root/enabled.txt"), "rb");
    if (f) {
        size_t n = fread(on, 1, sizeof on - 1, f);
        on[n] = '\0';
        fclose(f);
    }
    CHECK(x && !x->enabled && !on[0], "o que chega vem desligado, e o id sem pasta sai da lista: [%s]", on);

    char why[300] = "";
    if (!script_available(why, sizeof why)) {
        CHECK(!extension_enable(&c, "alfa", err, sizeof err) && err[0], "sem Python ligar é recusado com o motivo: %s", err);
        x = ext_get("alfa");
        CHECK(x && !x->enabled && !x->running && ext_sentinel(""), "e continua desligada");
        CHECK(extension_remove(&c, "alfa", err, sizeof err) && extension_refresh() == 0, "excluir funciona sem Python: %s", err);
        printf("  (sem Python: %s)\n", why);
        scene_clear(&s);
        return;
    }

    // a script of the user's own, whose panel and handler stay when the extension goes
    ScriptResult r;
    CHECK(script_run(&c, "import tlender\ntlender.ui.clear()\ntlender.ui.panel('Meu').label('a')\ntlender.ui.menu_add('Meu item', lambda: None)\n", "<meu>", &r),
          "script do usuário");
    script_result_free(&r);

    CHECK(extension_enable(&c, "alfa", err, sizeof err), "ligar roda: %s", err);
    x = ext_get("alfa");
    CHECK(x && x->enabled && x->running && ext_sentinel("rodou "), "ligada e carregada, uma vez");
    CHECK(script_panel_count() == 2 && script_menu_count() == 2 && !strcmp(script_panel(1)->owner, "alfa") &&
              !strcmp(script_menu_owner(1), "alfa") && !script_panel(0)->owner[0],
          "o painel e o menu dela têm o dono");
    CHECK(!extension_install(zip, id, sizeof id, err, sizeof err) && err[0], "instalar por cima de uma ligada é recusado: %s", err);

    // the new kinds of rows
    const ScriptPanel* p = script_panel(1);
    CHECK(p->row_count == 7 && p->rows[0].kind == SCRIPT_ROW_NUMBER && p->rows[1].kind == SCRIPT_ROW_BOOL &&
              p->rows[2].kind == SCRIPT_ROW_TEXT && p->rows[3].kind == SCRIPT_ROW_CHOICE && p->rows[4].kind == SCRIPT_ROW_BUTTON &&
              p->rows[5].kind == SCRIPT_ROW_SEPARATOR && p->rows[6].kind == SCRIPT_ROW_SLIDER,
          "número, sim/não, texto, escolha, botão, separador e deslizante");
    CHECK(p->rows[4].same_line && !p->rows[3].same_line && p->rows[0].number == 5 && p->rows[1].number == 1 &&
              !strcmp(p->rows[2].value, "oi") && p->rows[3].number == 1 && !strcmp(p->rows[3].value, "dois") &&
              p->rows[6].min == 1 && p->rows[6].max == 100,
          "valores iniciais, limites e mesma linha");
    CHECK(script_panel_set_value(1, 0, 50, NULL) && p->rows[0].number == 10, "o número fica dentro dos limites");
    CHECK(script_panel_set_value(1, 3, 2, NULL) && !strcmp(p->rows[3].value, "tres") && !script_panel_set_value(1, 3, 9, NULL) &&
              !script_panel_set_value(1, 4, 1, NULL) && !script_panel_set_value(1, 99, 1, NULL),
          "escolha pelo índice; opção que não existe, linha sem valor e índice fora são recusados");
    script_panel_set_value(1, 0, 7, NULL);
    CHECK(script_callback(&c, p->rows[4].callback, &r) && s.object_count == 1 && !strcmp(s.objects[0].name, "Ext7"),
          "o botão lê o valor que o usuário escreveu");
    script_result_free(&r);
    CHECK(script_menu_invoke(&c, 1, &r) && script_menu_count() == 3 && !strcmp(script_menu_owner(2), "alfa"),
          "o que uma função dela cria depois também é dela");
    script_result_free(&r);
    CHECK(script_event(&c, "frame_change", &r) && script_has(&r, "quadro da extensao"), "o evento dela roda");
    script_result_free(&r);

    CHECK(extension_disable(&c, "alfa", err, sizeof err), "desligar: %s", err);
    x = ext_get("alfa");
    CHECK(x && !x->enabled && !x->running && ext_sentinel("rodou saiu "), "unregister() chamado e desligada");
    CHECK(script_panel_count() == 1 && script_menu_count() == 1 && !strcmp(script_panel(0)->title, "Meu"),
          "saem os menus e painéis dela; os do usuário ficam");
    CHECK(script_event(&c, "frame_change", &r) && !script_has(&r, "quadro da extensao"), "o evento dela saiu");
    script_result_free(&r);

    // the next start runs what is on; a mark left by a crash turns it off
    CHECK(extension_enable(&c, "alfa", err, sizeof err), "ligar de novo: %s", err);
    ScriptResult stop;
    script_extension_stop(&c, "alfa", &stop);
    script_result_free(&stop);
    extension_set_root(ext_path("root")); // as a new session
    remove(ext_path("sentinela.txt"));
    CHECK(extension_load_enabled(&c, err, sizeof err) == 1 && ext_sentinel("rodou "), "ao abrir o programa a ligada roda: %s", err);
    script_extension_stop(&c, "alfa", &stop);
    script_result_free(&stop);
    extension_set_root(ext_path("root"));
    remove(ext_path("sentinela.txt"));
    ext_put(ext_path("root/loading.txt"), "alfa");
    CHECK(extension_load_enabled(&c, err, sizeof err) == 0 && err[0] && ext_sentinel(""),
          "a que fechou o programa ao carregar é desligada: %s", err);
    x = ext_get("alfa");
    CHECK(x && !x->enabled && x->error[0], "e a lista diz por quê");

    // one that raises stays off and leaves nothing behind
    const char* bad_names[] = { "tlender_extension.json", "main.py", NULL };
    const char* bad_texts[] = { "{\"name\": \"Ruim\", \"version\": \"1\", \"author\": \"t\"}",
                                "import tlender\n"
                                "tlender.ui.panel('Sobra').label('x')\n"
                                "tlender.handlers.frame_change.append(lambda: print('sobra'))\n"
                                "raise ValueError('quebrada')\n" };
    ext_zip(ext_path("ruim.zip"), bad_names, bad_texts, false);
    CHECK(extension_install(ext_path("ruim.zip"), id, sizeof id, err, sizeof err) && !strcmp(id, "ruim"), "instala (id pelo nome): %s", err);
    CHECK(!extension_enable(&c, "ruim", err, sizeof err) && strstr(err, "ValueError"), "ligar a que falha: %s", err);
    x = ext_get("ruim");
    bool left = script_event(&c, "frame_change", &r) && script_has(&r, "sobra");
    script_result_free(&r);
    CHECK(x && !x->enabled && !x->running && x->error[0] && script_panel_count() == 1 && !left, "fica desligada e não deixa nada");
    CHECK(extension_remove(&c, "ruim", err, sizeof err) && !ext_get("ruim"), "excluir: %s", err);
    CHECK(extension_enable(&c, "alfa", err, sizeof err), "ligar para excluir ligada: %s", err);
    CHECK(extension_remove(&c, "alfa", err, sizeof err) && !ext_exists(ext_path("root/alfa")) && script_panel_count() == 1 &&
              extension_refresh() == 0,
          "excluir uma ligada desliga e apaga: %s", err);
    CHECK(!extension_remove(&c, "../root", err, sizeof err) && ext_exists(ext_path("root")), "excluir com id estranho é recusado");
    script_run(&c, "import tlender\ntlender.ui.clear()\n", "<limpa>", &r);
    script_result_free(&r);
    scene_clear(&s);
}

static void test_extension_folders(void) {
    printf("extensões: pastas e junções\n");
    static Scene s;
    scene_init_empty(&s);
    OpContext c;
    script_ctx(&c, &s);
    char err[400] = "", id[49] = "";
    ext_put(ext_path("dev/tlender_extension.json"), "{\"name\": \"Minha Pasta\", \"version\": \"2\", \"author\": \"t\"}");
    ext_put(ext_path("dev/main.py"), "x = 1\n");
    ext_put(ext_path("dev/lib/util.py"), "y = 2\n");
    ext_put(ext_path("dev/.git/config"), "z\n");
    ext_put(ext_path("dev/__pycache__/a.pyc"), "z\n");
    CHECK(extension_install(ext_path("dev"), id, sizeof id, err, sizeof err) && !strcmp(id, "minha_pasta"), "instalar pasta: %s", err);
    CHECK(ext_exists(ext_path("root/minha_pasta/lib/util.py")) && !ext_exists(ext_path("root/minha_pasta/.git")) &&
              !ext_exists(ext_path("root/minha_pasta/__pycache__")),
          "copia as subpastas, sem .git nem __pycache__");
    const ExtensionInfo* x = ext_get("minha_pasta");
    CHECK(x && !x->enabled, "pasta também chega desligada");
    tl_make_dirs(ext_path("sem_manifesto/sub"));
    CHECK(!extension_install(ext_path("sem_manifesto"), id, sizeof id, err, sizeof err) && err[0], "pasta sem manifesto: %s", err);
#ifdef _WIN32
    ext_put(ext_path("guardar/precioso.txt"), "nao apague\n");
    char cmd[2200], from[900], to[900];
    snprintf(from, sizeof from, "%s", ext_path("dev/atalho"));
    snprintf(to, sizeof to, "%s", ext_path("guardar"));
    for (char* q = from; *q; q++)
        if (*q == '/') *q = '\\';
    for (char* q = to; *q; q++)
        if (*q == '/') *q = '\\';
    snprintf(cmd, sizeof cmd, "mklink /J \"%s\" \"%s\" >nul", from, to);
    if (system(cmd) == 0) {
        CHECK(!extension_install(ext_path("dev"), id, sizeof id, err, sizeof err) && err[0], "pasta com junção é recusada: %s", err);
        // a junction that appears inside an installed one: removing takes the link, never what it points to
        snprintf(from, sizeof from, "%s", ext_path("root/minha_pasta/atalho"));
        for (char* q = from; *q; q++)
            if (*q == '/') *q = '\\';
        snprintf(cmd, sizeof cmd, "mklink /J \"%s\" \"%s\" >nul", from, to);
        CHECK(system(cmd) == 0, "junção dentro da instalada");
    } else printf("  (sem mklink: os casos de junção foram pulados)\n");
#endif
    CHECK(extension_remove(&c, "minha_pasta", err, sizeof err) && !ext_exists(ext_path("root/minha_pasta")), "excluir: %s", err);
#ifdef _WIN32
    CHECK(ext_exists(ext_path("guardar/precioso.txt")), "o que a junção apontava continua lá");
    tl_remove_empty_dir(ext_path("dev/atalho"));
#endif
    scene_clear(&s);
}

// --- The examples that ship ------------------------------------------------------------------------------------------

static const ScriptRow* ext_button(int panel) {
    const ScriptPanel* p = script_panel(panel);
    for (int i = 0; p && i < p->row_count; i++)
        if (p->rows[i].kind == SCRIPT_ROW_BUTTON) return &p->rows[i];
    return NULL;
}

static bool ext_set(int panel, const char* key, double number, const char* text) {
    const ScriptPanel* p = script_panel(panel);
    for (int i = 0; p && i < p->row_count; i++)
        if (p->rows[i].kind >= SCRIPT_ROW_NUMBER && !strcmp(p->rows[i].text, key)) return script_panel_set_value(panel, i, number, text);
    return false;
}

static bool ext_press(OpContext* c) {
    const ScriptRow* b = ext_button(0);
    ScriptResult r;
    bool ok = b && script_callback(c, b->callback, &r);
    if (b && !ok) printf("  %s\n", r.output ? r.output : r.error);
    if (b) script_result_free(&r);
    return ok;
}

static bool ext_example(OpContext* c, const char* dir, const char* name) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    ScriptResult r;
    bool ok = script_run(c, "import tlender\ntlender.ui.clear()\n", "<limpa>", &r);
    script_result_free(&r);
    ok = script_run_file(c, path, &r);
    CHECK(ok, "o exemplo %s roda: %s", name, r.output ? r.output : r.error);
    script_result_free(&r);
    return ok;
}

static void test_extension_examples(void) {
    printf("exemplos de script que vêm com o programa\n");
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/data/script_examples", TLENDER_SOURCE_DIR);
    static char names[SCRIPT_EXAMPLES_MAX][96];
    int n = script_examples_list(dir, names, SCRIPT_EXAMPLES_MAX);
    static const char* const known[] = { "bola_quicando.py", "distribuir.py", "escada.py", "relatorio_da_cena.py", "renomear_em_lote.py" };
    CHECK(n == 5, "5 exemplos (um novo precisa do seu teste aqui): %d", n);
    for (int i = 0; i < n && i < 5; i++) CHECK(!strcmp(names[i], known[i]), "exemplo %s", names[i]);

    char err[400] = "", id[49] = "", why[300] = "", folder[1200];
    snprintf(folder, sizeof folder, "%s/extensao_exemplo", dir);
    CHECK(extension_install(folder, id, sizeof id, err, sizeof err) && !strcmp(id, "exemplo_chao"), "a extensão de exemplo instala: %s", err);
    static Scene s;
    scene_init_empty(&s);
    OpContext c;
    script_ctx(&c, &s);
    if (!script_available(why, sizeof why)) {
        extension_remove(&c, id, err, sizeof err);
        scene_clear(&s);
        return;
    }
    CHECK(extension_enable(&c, id, err, sizeof err), "a extensão de exemplo liga: %s", err);
    op_call_line(&c, "object.add type=cube z=5", err, sizeof err);
    ext_set(0, "altura", 2.0, NULL);
    CHECK(ext_press(&c) && fabsf(s.objects[0].loc.z - 2.0f) < 1e-6f, "e o botão dela assenta o objeto");
    CHECK(extension_remove(&c, id, err, sizeof err) && script_panel_count() == 0 && script_menu_count() == 0, "e sai inteira: %s", err);
    scene_clear(&s);

    scene_init_empty(&s);
    if (ext_example(&c, dir, "escada.py")) {
        CHECK(s.object_count == 0, "rodar o exemplo só cria o painel");
        ext_set(0, "degraus", 5, NULL);
        CHECK(ext_press(&c) && s.object_count == 5 && fabsf(s.objects[4].loc.y - 1.2f) < 1e-5f &&
                  fabsf(s.objects[4].scale.z - 0.45f) < 1e-5f && s.objects[0].selected && s.objects[4].selected,
              "escada: 5 degraus nas medidas, todos selecionados");
    }
    if (ext_example(&c, dir, "renomear_em_lote.py")) {
        ext_set(0, "base", 0, "Bloco");
        ext_set(0, "inicio", 3, NULL);
        CHECK(ext_press(&c) && !strcmp(s.objects[0].name, "Bloco_03") && !strcmp(s.objects[4].name, "Bloco_07"), "renomear em lote");
    }
    if (ext_example(&c, dir, "distribuir.py")) {
        ext_set(0, "passo", 4.0, NULL);
        CHECK(ext_press(&c) && fabsf(s.objects[0].loc.x + 8.0f) < 1e-5f && fabsf(s.objects[4].loc.x - 8.0f) < 1e-5f &&
                  fabsf(s.objects[2].loc.y) < 1e-5f,
              "distribuir em linha");
        ext_set(0, "forma", 1, NULL);
        CHECK(ext_press(&c) && fabsf(s.objects[3].loc.y - 4.0f) < 1e-5f && fabsf(s.objects[3].loc.x) < 1e-5f, "distribuir em grade");
        ext_set(0, "forma", 2, NULL);
        CHECK(ext_press(&c) && fabsf(hypotf(s.objects[0].loc.x - s.objects[1].loc.x, s.objects[0].loc.y - s.objects[1].loc.y) - 4.0f) < 1e-4f,
              "distribuir em círculo: vizinhos à distância pedida");
    }
    if (ext_example(&c, dir, "bola_quicando.py")) {
        int before = s.object_count;
        bool ok = ext_press(&c) && s.object_count == before + 1;
        CHECK(ok, "bola quicando cria a esfera");
        if (ok) {
            char line[200];
            op_call_line(&c, "scene.frame_set frame=13", err, sizeof err);
            float low = s.objects[before].loc.z;
            snprintf(line, sizeof line, "scene.frame_set frame=25");
            op_call_line(&c, line, err, sizeof err);
            float high = s.objects[before].loc.z;
            op_call_line(&c, "scene.frame_set frame=37", err, sizeof err);
            CHECK(fabsf(low - 1.0f) < 1e-4f && fabsf(high - 4.0f) < 1e-4f && fabsf(s.objects[before].loc.z - 1.0f) < 1e-3f,
                  "no chão, no alto e o ciclo se repete (%.3f %.3f %.3f)", low, high, s.objects[before].loc.z);
        }
    }
    if (ext_example(&c, dir, "relatorio_da_cena.py")) {
        ScriptResult r;
        CHECK(script_menu_count() == 1 && script_menu_invoke(&c, 0, &r) && script_has(&r, "MESH: 6"), "relatório no menu Scripts: %s",
              r.output ? r.output : "");
        script_result_free(&r);
    }
    ScriptResult r;
    script_run(&c, "import tlender\ntlender.ui.clear()\n", "<limpa>", &r);
    script_result_free(&r);
    scene_clear(&s);
}

static void test_extension_all(void) {
    const char* tmp = getenv("TEMP");
    snprintf(ext_base, sizeof ext_base, "%s/tlender_extensions_test", tmp ? tmp : ".");
    for (char* q = ext_base; *q; q++)
        if (*q == '\\') *q = '/';
    tl_remove_tree(ext_base);
    tl_make_dirs(ext_base);
    extension_set_root(ext_path("root"));
    test_extension_paths();
    test_extension_zips();
    test_extension_life();
    test_extension_folders();
    test_extension_examples();
    extension_set_root(NULL);
    tl_remove_tree(ext_base);
}
