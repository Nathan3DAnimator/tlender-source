// Tlender without a window (cli.h, plan item I48): the command line read, a frame rendered to its file, the queue that
// continues where it stopped, and exporting. `tlender_tests cli` (the CPU renders are small: seconds).

static int cli_count_lines(const char* path) {
    FILE* f = tl_fopen(path, "r");
    if (!f) return 0;
    int n = 0, c;
    while ((c = fgetc(f)) != EOF) n += c == '\n';
    fclose(f);
    return n;
}

static bool cli_exists(const char* path) { return tl_file_stat(path, NULL, NULL, NULL); }

static void test_cli_parse(void) {
    printf("linha de comando: opções\n");
    char buf[400];
    char* argv[32];
    snprintf(buf, sizeof buf, "--render \"minha cena.tlend\" --frames 3-12  --output \"//saida/q_####\" --samples 8 --percent 25 --device cpu --keep # resto");
    int argc = cli_split_line(buf, argv, 32);
    CHECK(argc == 13 && !strcmp(argv[1], "minha cena.tlend") && !strcmp(argv[5], "//saida/q_####") && !strcmp(argv[12], "--keep"),
          "a linha é separada como uma linha de comando (aspas guardam espaços, # é comentário): %d partes", argc);
    CliJob j;
    char err[300] = "";
    CHECK(cli_job_parse(argc, argv, &j, err, sizeof err) && !strcmp(j.scene, "minha cena.tlend") && j.frames_given && j.frame_start == 3 &&
          j.frame_end == 12 && j.samples == 8 && j.percent == 25 && j.device == 0 && j.overwrite == 0 && !j.anim,
          "as opções viram o trabalho: %s", err);
    char* a1[] = { "--render", "a.tlend" };
    CHECK(cli_job_parse(2, a1, &j, err, sizeof err) && !j.frames_given && j.device == -1 && j.overwrite == -1 && j.samples == 0,
          "só --render: o quadro atual e as configurações da cena");
    char* a2[] = { "--render", "a.tlend", "--anim", "--overwrite", "--device", "gpu" };
    CHECK(cli_job_parse(6, a2, &j, err, sizeof err) && j.anim && j.overwrite == 1 && j.device == 1, "--anim, --overwrite, --device gpu");
    char* b1[] = { "--frames", "1-3" };
    char* b2[] = { "--render", "a.tlend", "--frames", "9-2" };
    char* b3[] = { "--render", "a.tlend", "--samples", "0" };
    char* b4[] = { "--render", "a.tlend", "--device", "tpu" };
    char* b5[] = { "--render", "a.tlend", "--nao-existe" };
    char* b6[] = { "--render" };
    bool e1 = !cli_job_parse(2, b1, &j, err, sizeof err) && err[0];
    bool e2 = !cli_job_parse(4, b2, &j, err, sizeof err) && err[0];
    bool e3 = !cli_job_parse(4, b3, &j, err, sizeof err) && err[0];
    bool e4 = !cli_job_parse(4, b4, &j, err, sizeof err) && err[0];
    bool e5 = !cli_job_parse(3, b5, &j, err, sizeof err) && strstr(err, "--nao-existe");
    bool e6 = !cli_job_parse(1, b6, &j, err, sizeof err) && err[0];
    CHECK(e1 && e2 && e3 && e4 && e5 && e6, "sem cena, intervalo invertido, amostras 0, device errado, opção desconhecida e valor faltando: recusados com o motivo");
    char* w1[] = { "tlender.exe", "cena.tlend" };
    char* w2[] = { "tlender.exe", "--queue", "f.txt" };
    CHECK(!cli_wanted(2, w1) && cli_wanted(3, w2), "abrir um arquivo continua abrindo a janela; --queue não");
}

static void test_cli_render(void) {
    printf("linha de comando: render, fila que continua, exportação\n");
    char dir[900], scene[1000], path[1200], err[300] = "";
    const char* tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s/tlender_cli_teste", tmp ? tmp : ".");
    for (char* q = dir; *q; q++)
        if (*q == '\\') *q = '/';
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    snprintf(scene, sizeof scene, "%s/cena.tlend", dir);
    static Scene s;
    scene_init_default(&s);
    s.render.res_percent = 10;
    s.render.samples = 4;
    s.render.device = RENDER_CPU;
    s.render.denoise = false;
    s.frame_start = 1;
    s.frame_end = 5;
    s.frame_current = 2;
    snprintf(s.render.out.filepath, sizeof s.render.out.filepath, "//quadros/f_####");
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, scene, err, sizeof err), "cena de teste gravada: %s", err);
    scene_clear(&s);
    cli_stop_after(-1);

    // --render: the scene's current frame into its output path, beside the .tlend
    CliJob j;
    cli_job_default(&j);
    snprintf(j.scene, sizeof j.scene, "%s", scene);
    CliStats st;
    memset(&st, 0, sizeof st);
    int r = cli_render_job(&j, NULL, 0, &st);
    snprintf(path, sizeof path, "%s/quadros/f_0002.png", dir);
    uint64_t size = 0;
    CHECK(r == CLI_OK && st.rendered == 1 && st.failed == 0 && tl_file_stat(path, &size, NULL, NULL) && size > 100,
          "--render: o quadro atual sai no caminho de saída da cena (%s, %llu bytes)", path, (unsigned long long)size);
    j.overwrite = 0;
    memset(&st, 0, sizeof st);
    r = cli_render_job(&j, NULL, 0, &st);
    CHECK(r == CLI_OK && st.rendered == 0 && st.skipped == 1, "--keep: o quadro que já tem arquivo é pulado");
    j.overwrite = 1;
    j.percent = 20;
    snprintf(j.output, sizeof j.output, "%s/outro/x_##", dir);
    j.frames_given = true;
    j.frame_start = 4;
    j.frame_end = 5;
    memset(&st, 0, sizeof st);
    r = cli_render_job(&j, NULL, 0, &st);
    snprintf(path, sizeof path, "%s/outro/x_05.png", dir);
    uint64_t size20 = 0;
    CHECK(r == CLI_OK && st.rendered == 2 && tl_file_stat(path, &size20, NULL, NULL) && size20 > size,
          "--frames 4-5 --output --percent 20: dois quadros no caminho dado, maiores que a 10 %%");
    snprintf(j.scene, sizeof j.scene, "%s/nao_existe.tlend", dir);
    memset(&st, 0, sizeof st);
    CHECK(cli_render_job(&j, NULL, 0, &st) == CLI_FAILED && st.failed == 1, "cena que não existe: falha dita, sem derrubar");

    // the queue: two jobs, interrupted after two frames, then continued
    char queue[1100], done[1200];
    snprintf(queue, sizeof queue, "%s/fila.txt", dir);
    snprintf(done, sizeof done, "%s.feito", queue);
    FILE* f = tl_fopen(queue, "w");
    if (f) {
        fprintf(f, "# fila de teste\n--render \"%s\" --frames 1-3 --output \"//fila/a_####\"\n\n--render \"%s\" --frames 4-5 --output \"//fila/b_####\" --samples 2\n", scene,
                scene);
        fclose(f);
    }
    cli_stop_after(2);
    memset(&st, 0, sizeof st);
    r = cli_queue_run(queue, &st);
    snprintf(path, sizeof path, "%s/fila/a_0003.png", dir);
    CHECK(r == CLI_STOPPED && st.stopped && st.rendered == 2 && cli_count_lines(done) == 2 && !cli_exists(path),
          "fila interrompida depois de 2 quadros: 2 feitos e anotados, o terceiro não existe");
    cli_stop_after(-1);
    memset(&st, 0, sizeof st);
    r = cli_queue_run(queue, &st);
    char pb[1200];
    snprintf(pb, sizeof pb, "%s/fila/b_0005.png", dir);
    CHECK(r == CLI_OK && st.rendered == 3 && st.skipped == 2 && cli_exists(path) && cli_exists(pb) && cli_count_lines(done) == 5,
          "rodada de novo: continua de onde parou (3 renderizados, 2 pulados), nenhum quadro refeito");
    memset(&st, 0, sizeof st);
    r = cli_queue_run(queue, &st);
    CHECK(r == CLI_OK && st.rendered == 0 && st.skipped == 5, "fila terminada: rodar de novo não faz nada");
    tl_remove_file(pb); // a frame's file went missing: that one is made again
    memset(&st, 0, sizeof st);
    r = cli_queue_run(queue, &st);
    CHECK(r == CLI_OK && st.rendered == 1 && st.skipped == 4 && cli_exists(pb), "um arquivo apagado: só esse quadro é refeito");
    f = tl_fopen(queue, "a");
    if (f) {
        fprintf(f, "--render \"%s\" --frames 9-2\n--render \"%s\" --frame 1 --output \"//fila/c_####\"\n", scene, scene);
        fclose(f);
    }
    memset(&st, 0, sizeof st);
    r = cli_queue_run(queue, &st);
    snprintf(path, sizeof path, "%s/fila/c_0001.png", dir);
    CHECK(r == CLI_FAILED && st.failed == 1 && st.rendered == 1 && cli_exists(path), "uma linha errada na fila falha, e as outras rodam");
    CHECK(cli_queue_run("nao/existe.txt", &st) == CLI_FAILED, "fila que não existe: falha dita");
    char qbom[1100];
    snprintf(qbom, sizeof qbom, "%s/fila_bom.txt", dir);
    f = tl_fopen(qbom, "wb");
    if (f) {
        fprintf(f, "\xEF\xBB\xBF--render \"%s\" --frame 1 --output \"//fila/bom_####\"\r\n", scene);
        fclose(f);
    }
    memset(&st, 0, sizeof st);
    snprintf(path, sizeof path, "%s/fila/bom_0001.png", dir);
    CHECK(cli_queue_run(qbom, &st) == CLI_OK && st.rendered == 1 && cli_exists(path), "fila gravada com BOM e fim de linha do Windows (Bloco de Notas): lida");

    // exporting
    snprintf(path, sizeof path, "%s/cena.glb", dir);
    CHECK(cli_export(scene, path) == CLI_OK && tl_file_stat(path, &size, NULL, NULL) && size > 200, "--export .glb (%llu bytes)", (unsigned long long)size);
    snprintf(path, sizeof path, "%s/cena.obj", dir);
    CHECK(cli_export(scene, path) == CLI_OK && cli_exists(path), "--export .obj");
    snprintf(path, sizeof path, "%s/cena.xyz", dir);
    CHECK(cli_export(scene, path) == CLI_USAGE && !cli_exists(path), "formato desconhecido: recusado");

    // F3-7: a Python script without a window
    char why[300] = "";
    if (script_available(why, sizeof why)) {
        char py[1200], made[1200];
        snprintf(py, sizeof py, "%s/faz.py", dir);
        snprintf(made, sizeof made, "%s/feito.tlend", dir);
        f = tl_fopen(py, "wb");
        if (f) {
            fprintf(f, "import tlender\ntlender.ops.object.add(type='cube', name='DoScript')\ntlender.ops.call('file.save path=\"%s\"')\n", made);
            fclose(f);
        }
        char* w3[] = { "tlender.exe", "--python", py };
        CHECK(cli_wanted(3, w3) && cli_python(py, scene) == CLI_OK && cli_exists(made), "--python: o script roda sem janela e salva a cena");
        CHECK(cli_python("nao/existe.py", NULL) == CLI_FAILED, "--python com um script que não existe: falha dita");
        script_shutdown();
    } else printf("  (sem Python: --python não testado: %s)\n", why);

    // on the GPU, when there is one (its own device, without a window)
    cli_job_default(&j);
    snprintf(j.scene, sizeof j.scene, "%s", scene);
    j.device = 1;
    j.overwrite = 1;
    snprintf(j.output, sizeof j.output, "%s/gpu/g_####", dir);
    memset(&st, 0, sizeof st);
    r = cli_render_job(&j, NULL, 0, &st);
    snprintf(path, sizeof path, "%s/gpu/g_0002.png", dir);
    CHECK(r == CLI_OK && st.rendered == 1 && cli_exists(path), "--device gpu: o quadro sai (na GPU, ou na CPU quando não há GPU)");
    cli_shutdown();
    if (!getenv("TLENDER_CLI_KEEP")) tl_remove_tree(dir);
    else printf("  (arquivos mantidos em %s)\n", dir);
}

static void test_cli_all(void) {
    test_cli_parse();
    test_cli_render();
}
