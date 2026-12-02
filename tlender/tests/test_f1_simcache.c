// The simulations' one disk cache and the bake queue (plan items S3 and S6): the .tlsim file (simcache.h), bakes a
// frame at a time that are interrupted and go on (sim_bake.h), a scene that opens again showing its bake without
// simulating, the program's one memory budget, and `tlender --bake`. `tlender_tests simcache`.

static void sc_dir(char* out, size_t cap, const char* name) {
    const char* tmp = getenv("TEMP");
    snprintf(out, cap, "%s/%s", tmp ? tmp : ".", name);
    for (char* q = out; *q; q++)
        if (*q == '\\') *q = '/';
}

static uint64_t sc_file_size(const char* path) {
    uint64_t size = 0;
    return tl_file_stat(path, &size, NULL, NULL) ? size : 0;
}

static void test_simcache_file(void) {
    printf("-- cache único em disco: o arquivo .tlsim\n");
    char dir[900], path[1100];
    sc_dir(dir, sizeof dir, "tlender_simcache_teste");
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    snprintf(path, sizeof path, "%s/a/b/teste.tlsim", dir);
    float data[6][64];
    for (int f = 0; f < 6; f++)
        for (int k = 0; k < 64; k++) data[f][k] = (float)(f * 100 + k);
    SimCache* c = simcache_create(path, "TESTE", "Cubo > Tecido", 0x1234u, 0x5678u, 1, 8);
    CHECK(c != NULL, "arquivo novo criado (com as pastas)");
    bool ok = true;
    for (int f = 1; f <= 5; f++) ok &= simcache_write(c, f, 1000u + (uint64_t)f, data[f], 99, (const char*)data[f] + 99, 157); // parts of odd sizes
    CHECK(ok && !simcache_write(c, 9, 0, data[0], 8, NULL, 0), "5 quadros gravados em duas partes; quadro fora do intervalo recusado");
    simcache_close(c);
    SimCacheInfo info;
    CHECK(simcache_probe(path, &info) && !strcmp(info.type, "TESTE") && !strcmp(info.name, "Cubo > Tecido") && info.key == 0x1234u &&
              info.key2 == 0x5678u && info.start == 1 && info.end == 8 && info.frames == 5 && !info.complete,
          "cabeçalho lido de volta: tipo, nome, chaves, intervalo, 5 de 8 quadros");
    c = simcache_open(path, false);
    size_t size = 0;
    const float* p = c ? simcache_read(c, 3, &size) : NULL;
    CHECK(c && p && size == 256 && !memcmp(p, data[3], 256) && simcache_tag(c, 3) == 1003u && simcache_last_contiguous(c) == 5 &&
              !simcache_has(c, 6) && !simcache_read(c, 6, NULL),
          "quadro 3 lido igual ao gravado, com a etiqueta; o quadro 6 não existe");
    CHECK(!simcache_write(c, 6, 0, data[0], 8, NULL, 0), "aberto só para ler: não grava");
    simcache_close(c);

    // A bake cut in the middle of a frame: a record without its end
    uint64_t whole = sc_file_size(path);
    FILE* f = tl_fopen(path, "ab");
    if (f) {
        uint32_t h[2] = { 0x52464c54u, 6u };
        uint64_t rest[3] = { 77u, 256u, 0u };
        fwrite(h, sizeof h, 1, f);
        fwrite(rest, sizeof rest, 1, f);
        fwrite(data[0], 100, 1, f); // 100 of the 256 bytes, no end mark
        fclose(f);
    }
    CHECK(sc_file_size(path) == whole + 32 + 100 && simcache_probe(path, &info) && info.frames == 5,
          "registro pela metade no fim (programa fechado no meio do quadro): os 5 quadros inteiros continuam valendo");
    c = simcache_open(path, true);
    CHECK(c && sc_file_size(path) == whole && simcache_info(c)->frames == 5, "aberto para continuar: a cauda rasgada é cortada");
    ok = c && simcache_write(c, 6, 1006u, data[0], 256, NULL, 0) && simcache_write(c, 3, 2003u, data[5], 256, NULL, 0);
    p = c ? simcache_read(c, 3, &size) : NULL;
    CHECK(ok && p && !memcmp(p, data[5], 256) && simcache_tag(c, 3) == 2003u && simcache_info(c)->frames == 6,
          "continua gravando: quadro 6 novo e o quadro 3 regravado vale pelo último");
    simcache_close(c);
    c = simcache_open(path, true);
    p = c ? simcache_read(c, 3, &size) : NULL;
    CHECK(c && p && !memcmp(p, data[5], 256) && simcache_last_contiguous(c) == 6, "depois de fechar e abrir: 6 quadros, o 3 regravado");
    simcache_truncate(c, 4);
    CHECK(simcache_info(c)->frames == 2 && simcache_has(c, 2) && !simcache_has(c, 3) && !simcache_has(c, 4) && !simcache_has(c, 6),
          "cortar no quadro 4: ficam só os quadros gravados antes dele (o 3 regravado depois também sai)");
    for (int k = 3; k <= 8; k++) simcache_write(c, k, 0, data[k % 6], 256, NULL, 0);
    CHECK(simcache_info(c)->complete && simcache_info(c)->frames == 8, "os 8 quadros: completo");
    uint64_t bytes = simcache_info(c)->bytes;
    simcache_close(c);
    CHECK(sc_file_size(path) == bytes, "o tamanho do arquivo é o dos registros inteiros (%llu bytes)", (unsigned long long)bytes);

    // Damage inside a frame is seen when it is read
    f = tl_fopen(path, "r+b");
    if (f) {
        fseek(f, 256 + 32 + 40, SEEK_SET); // inside frame 1's bytes
        fputc(0x5a, f);
        fclose(f);
    }
    c = simcache_open(path, false);
    CHECK(c && simcache_has(c, 1) && !simcache_read(c, 1, NULL) && simcache_read(c, 2, NULL), "byte trocado dentro do quadro 1: a soma não confere e ele não é lido; o 2 é");
    simcache_close(c);
    char bad[1100];
    snprintf(bad, sizeof bad, "%s/nao_e.tlsim", dir);
    f = tl_fopen(bad, "wb");
    if (f) {
        fputs("isto não é um cache", f);
        fclose(f);
    }
    CHECK(!simcache_open(bad, false) && !simcache_open(bad, true) && !simcache_probe(bad, NULL) && !simcache_open(dir, false),
          "arquivo que não é .tlsim e arquivo que não existe: recusados");

    // The memory budget of the whole program
    size_t budget0 = simcache_budget();
    char pa[1100], pb[1100];
    snprintf(pa, sizeof pa, "%s/m_a.tlsim", dir);
    snprintf(pb, sizeof pb, "%s/m_b.tlsim", dir);
    SimCache* a = simcache_create(pa, "TESTE", "a", 1, 1, 1, 20);
    SimCache* b = simcache_create(pb, "TESTE", "b", 1, 1, 1, 20);
    char* blob = malloc(100000);
    for (int k = 1; k <= 20; k++) {
        memset(blob, k, 100000);
        simcache_write(a, k, 0, blob, 100000, NULL, 0);
        memset(blob, 100 + k, 100000);
        simcache_write(b, k, 0, blob, 100000, NULL, 0);
    }
    simcache_set_budget(450000); // 4 frames and a half
    size_t before = simcache_memory();
    size_t peak = 0;
    bool right = true;
    for (int k = 1; k <= 20; k++) {
        const unsigned char* x = simcache_read(a, k, &size);
        const unsigned char* y = simcache_read(b, k, &size);
        right &= x && y && x[0] == k && x[99999] == k && y[0] == 100 + k; // both pointers still good: the last read of each cache stays
        if (simcache_memory() > peak) peak = simcache_memory();
    }
    CHECK(right && before == 0 && peak <= 450000 && peak >= 400000 && simcache_memory_of(a) + simcache_memory_of(b) == simcache_memory(),
          "40 quadros de 100 KB em dois caches com orçamento de 450 KB: pico de %zu bytes, todos lidos certos", peak);
    uint64_t reads = simcache_disk_reads();
    simcache_read(a, 20, NULL);
    simcache_read(b, 20, NULL);
    uint64_t same = simcache_disk_reads() - reads;
    simcache_read(a, 1, NULL);
    CHECK(same == 0 && simcache_disk_reads() - reads == 1, "o que está na memória não é lido de novo do disco; o que saiu é");
    simcache_set_budget(1);
    CHECK(simcache_memory() <= 200000, "orçamento mínimo: sobra só o último quadro lido de cada cache (%zu bytes)", simcache_memory());
    simcache_close(a);
    simcache_delete(b);
    CHECK(simcache_memory() == 0 && sc_file_size(pa) > 0 && sc_file_size(pb) == 0, "fechar libera a memória; apagar tira o arquivo");
    simcache_set_budget(budget0);
    free(blob);

    // Where the files go
    char scene[1100], want[1300], got[1300];
    simcache_set_scene_file("");
    simcache_path("CLOTH", "Plano > Cloth", got, sizeof got);
    CHECK(strstr(got, "/tlender_sim/p") && strstr(got, "/CLOTH/Plano.Cloth.tlsim"), "cena sem arquivo: pasta temporária do processo (%s)", got);
    SimCache* t = simcache_create(got, "CLOTH", "Plano > Cloth", 1, 1, 1, 3);
    simcache_write(t, 1, 5, data[1], 256, NULL, 0);
    snprintf(scene, sizeof scene, "%s/minha cena.v2.tlend", dir);
    int gen = simcache_generation();
    simcache_set_scene_file(scene);
    snprintf(want, sizeof want, "%s/minha cena.v2_sim/CLOTH/Plano.Cloth.tlsim", dir);
    simcache_path("CLOTH", "Plano > Cloth", path, sizeof path);
    p = simcache_read(t, 1, &size);
    CHECK(!strcmp(path, want) && simcache_generation() != gen && !strcmp(simcache_file(t), want) && sc_file_size(want) > 0 && sc_file_size(got) == 0 && p &&
              !memcmp(p, data[1], 256) && simcache_write(t, 2, 0, data[2], 256, NULL, 0),
          "cena salva pela primeira vez: o bake da pasta temporária vai para <cena>_sim/ e continua aberto");
    simcache_close(t);
    CHECK(sc_file_size(want) > 0, "fechar um cache ao lado da cena não apaga o arquivo");
    simcache_set_scene_file("");
    char tdir[1300];
    simcache_folder(tdir, sizeof tdir);
    t = simcache_create(got, "CLOTH", "Plano > Cloth", 1, 1, 1, 3);
    bool made = t && sc_file_size(got) > 0 && tl_file_stat(tdir, NULL, NULL, NULL);
    simcache_close(t);
    CHECK(made && sc_file_size(got) == 0 && !tl_file_stat(tdir, NULL, NULL, NULL), "fechar um cache da pasta temporária apaga o arquivo e as pastas vazias dele");
    simcache_path("ROPE", "a/b:c*?", got, sizeof got);
    CHECK(strstr(got, "/ROPE/a_b_c__.tlsim") != NULL, "nome de instância com caracteres que um arquivo não aceita: trocados (%s)", strrchr(got, '/'));
    tl_remove_tree(dir);
}

// --- a cloth baked, interrupted, continued and opened again -------------------------------------------------------------

static int sc_cloth_scene(Scene* s, int frames, int* cloth_obj) {
    scene_init_empty(s);
    s->frame_start = 1;
    s->frame_end = frames;
    int sph = scene_add_uv_sphere(s, 24, 12, 0.5f, v3(0, 0, 0));
    s->objects[sph].collision.use = true;
    int cl = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0.8f));
    cloth_scene_grid(s, cl, 15, 1.6f);
    int mi = mods_add(s, cl, MOD_CLOTH);
    s->mods.items[mi].cloth.frame_end = frames;
    s->mods.items[mi].cloth.use_gpu = false;
    *cloth_obj = cl;
    return mi;
}

static int sc_find_mod(const Scene* s, int type) {
    for (int k = 0; k < s->mods.count; k++)
        if (s->mods.items[k].type == type) return k;
    return -1;
}

static void test_simcache_cloth(void) {
    printf("-- cache único em disco: bake interrompido que continua, cena que reabre sem resimular\n");
    enum { FR = 30, NV = 15 * 15 };
    char dir[900], scene[1000], file[1300], err[300] = "";
    sc_dir(dir, sizeof dir, "tlender_simcache_cena");
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    snprintf(scene, sizeof scene, "%s/pano.tlend", dir);
    static Scene s;
    int cl = -1;
    int mi = sc_cloth_scene(&s, FR, &cl);
    View3D v;
    view3d_init(&v);
    scene_add_camera(&s, v3(0, -5, 2), v3(1.2f, 0, 0));
    CHECK(scene_save_file(&s, &v, scene, err, sizeof err), "cena de teste gravada: %s", err);
    scene_clear(&s);
    CHECK(scene_load_file(&s, &v, scene, err, sizeof err), "e aberta: %s", err); // as every later session sees it
    mi = sc_find_mod(&s, MOD_CLOTH);
    cl = s.mods.items[mi].object;
    sim_set_scene_file(scene);
    simcache_path("CLOTH", "Plane > Cloth", file, sizeof file);

    // the reference: the simulation played
    vec3* played = malloc(sizeof *played * NV * (FR + 1));
    vec3* tmp = malloc(sizeof *tmp * NV);
    for (int f = 1; f <= FR; f++) {
        cloth_scene_frame(&s, f);
        cloth_scene_world(&s, cl, played + (size_t)NV * f, NV);
    }
    CHECK(sc_file_size(file) == 0, "tocar a simulação não grava nada no disco");

    // a bake stopped after 11 frames (the program closed)
    const SimType* t = sim_type_find("CLOTH");
    CHECK(sim_type_stepped(t), "o tecido faz bake um quadro por vez");
    SimBake* b = sim_bake_start(&s, t, 0, err, sizeof err);
    CHECK(b != NULL, "bake começa: %s", err);
    SimBakeState st = SIM_BAKE_RUNNING;
    for (int k = 0; k < 11 && st == SIM_BAKE_RUNNING; k++) st = sim_bake_step(b, 0.0, false, err, sizeof err);
    int next = 0, resumed = -1;
    sim_bake_progress(b, NULL, NULL, &next, &resumed);
    sim_bake_finish(b);
    SimCacheInfo info;
    CHECK(st == SIM_BAKE_RUNNING && next == 13 && resumed == 0 && !cloth_is_baked(&s, mi), "interrompido depois de 11 quadros simulados (o próximo seria o %d)", next);
    scene_clear(&s);
    CHECK(simcache_probe(file, &info) && info.frames == 12 && !info.complete && !strcmp(info.type, "CLOTH") && info.start == 1 && info.end == FR,
          "o arquivo fica com os 12 quadros inteiros (%s, %d quadros)", file, info.frames);

    // the program opened again: the scene shows no bake, and the bake goes on from frame 13
    CHECK(scene_load_file(&s, &v, scene, err, sizeof err), "cena aberta de novo: %s", err);
    mi = sc_find_mod(&s, MOD_CLOTH);
    cl = s.mods.items[mi].object;
    cloth_scene_frame(&s, 1);
    CHECK(!cloth_is_baked(&s, mi), "um bake pela metade não vale como bake");
    b = sim_bake_start(&s, t, 0, err, sizeof err);
    sim_bake_progress(b, NULL, NULL, &next, &resumed);
    CHECK(b && next == 13 && resumed == 11, "o bake continua do quadro %d (%d quadros já feitos, não simulados de novo)", next, resumed);
    int steps = 0;
    st = SIM_BAKE_RUNNING;
    while (st == SIM_BAKE_RUNNING && steps < 100) {
        st = sim_bake_step(b, 0.0, false, err, sizeof err);
        steps++;
    }
    sim_bake_finish(b);
    CHECK(st == SIM_BAKE_DONE && steps == FR - 12 && cloth_is_baked(&s, mi), "termina em %d quadros (30 - 12): %s", steps, err);
    float worst = 0.0f;
    for (int f = 1; f <= FR; f++) {
        cloth_scene_frame(&s, f);
        cloth_scene_world(&s, cl, tmp, NV);
        worst = fmaxf(worst, cloth_max_diff(tmp, played + (size_t)NV * f, NV));
    }
    CHECK(worst == 0.0f, "o bake retomado dá os mesmos 30 quadros de tocar sem parar (maior diferença %.3g m)", worst);
    ClothInfo ci;
    cloth_info(&s, mi, &ci);
    uint8_t states[FR];
    t->frame_states(&s, 0, 1, FR, states);
    CHECK(ci.baked && ci.frames_cached == FR && states[0] == SIM_FRAME_BAKED && states[FR - 1] == SIM_FRAME_BAKED, "a barra do cache mostra os 30 quadros do bake");
    scene_clear(&s);

    // the acceptance: the scene opens again and shows (and renders) its bake without simulating
    CHECK(scene_load_file(&s, &v, scene, err, sizeof err), "cena aberta outra vez: %s", err);
    mi = sc_find_mod(&s, MOD_CLOTH);
    cl = s.mods.items[mi].object;
    uint64_t reads = simcache_disk_reads();
    s.frame_current = 25; // straight to frame 25, as a render does: nothing played before it
    anim_evaluate_scene(&s, 25.0f);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    cloth_scene_world(&s, cl, tmp, NV);
    cloth_info(&s, mi, &ci);
    float d25 = cloth_max_diff(tmp, played + (size_t)NV * 25, NV);
    CHECK(cloth_is_baked(&s, mi) && d25 == 0.0f && ci.frame_simulated < 0 && ci.ms_step == 0.0 && simcache_disk_reads() - reads == 1,
          "reaberta: o quadro 25 é o do bake (diferença %.3g m), nenhum passo simulado, 1 quadro lido do disco", d25);
    cloth_bake(&s, mi, 0, err, sizeof err);
    CHECK(cloth_is_baked(&s, mi) && simcache_probe(file, &info) && info.complete, "pedir o bake de novo com o bake pronto não refaz nada");
    scene_clear(&s);

    // rendered from the command line, as the render farm does: the file's frame, no simulation. The scene's file is
    // forgotten first: the command line has to find the bake by itself, as a new process does.
    sim_set_scene_file("");
    s.render.res_percent = 10; // (only to build the job below; the scene on disk keeps its own settings)
    CliJob j;
    cli_job_default(&j);
    snprintf(j.scene, sizeof j.scene, "%s", scene);
    j.frames_given = true;
    j.frame_start = j.frame_end = 25;
    j.percent = 10;
    j.samples = 2;
    j.device = 0;
    snprintf(j.output, sizeof j.output, "%s/render/q_####", dir);
    CliStats cs;
    memset(&cs, 0, sizeof cs);
    char png[1200];
    snprintf(png, sizeof png, "%s/render/q_0025.png", dir);
    reads = simcache_disk_reads();
    int r = cli_render_job(&j, NULL, 0, &cs);
    CHECK(r == CLI_OK && cs.rendered == 1 && sc_file_size(png) > 100 && simcache_disk_reads() - reads == 1,
          "tlender --render da cena com bake: o quadro 25 sai lendo 1 quadro do .tlsim");
    cli_shutdown();
    sim_set_scene_file(scene);

    // in the background: slices between UI frames, the scene staying at the user's frame
    CHECK(scene_load_file(&s, &v, scene, err, sizeof err), "cena aberta: %s", err);
    mi = sc_find_mod(&s, MOD_CLOTH);
    cl = s.mods.items[mi].object;
    cloth_scene_frame(&s, 7);
    cloth_free_bake(&s, mi);
    CHECK(!cloth_is_baked(&s, mi) && sc_file_size(file) == 0, "liberar o bake apaga o arquivo");
    cloth_scene_frame(&s, 7);
    sim_queue_clear();
    CHECK(sim_queue_add(&s, "CLOTH", NULL) == 1 && sim_queue_add(&s, "CLOTH", "Plane > Cloth") == 0 && sim_queue_count() == 1 && sim_queue_active(),
          "fila de bakes: o tecido entra uma vez só");
    int ticks = 0;
    bool stayed = true;
    while (sim_queue_tick(&s, 0.0, true) && ticks < 200) {
        ticks++;
        stayed &= s.frame_current == 7;
        if (ticks == 5) cloth_scene_frame(&s, 7); // the UI evaluating the scene between slices changes nothing
    }
    const SimBakeItem* it = sim_queue_item(0);
    worst = 0.0f;
    for (int f = 1; f <= FR; f++) {
        cloth_scene_frame(&s, f);
        cloth_scene_world(&s, cl, tmp, NV);
        worst = fmaxf(worst, cloth_max_diff(tmp, played + (size_t)NV * f, NV));
    }
    CHECK(it && it->state == SIM_BAKE_DONE && stayed && ticks >= FR - 2 && cloth_is_baked(&s, mi) && worst == 0.0f,
          "bake em segundo plano em %d fatias: a cena fica no quadro 7 e o resultado é o de tocar (diferença %.3g m)", ticks, worst);

    // a setting changed while the bake runs: it fails saying so, and the next bake starts again
    cloth_free_bake(&s, mi);
    b = sim_bake_start(&s, t, 0, err, sizeof err);
    st = SIM_BAKE_RUNNING;
    for (int k = 0; k < 5 && st == SIM_BAKE_RUNNING; k++) st = sim_bake_step(b, 0.0, false, err, sizeof err);
    s.mods.items[mi].cloth.mass *= 2.0f;
    st = sim_bake_step(b, 0.0, false, err, sizeof err);
    sim_bake_finish(b);
    CHECK(st == SIM_BAKE_FAILED && err[0] && !cloth_is_baked(&s, mi), "ajuste mudado no meio do bake: falha dizendo por quê (%s)", err);
    b = sim_bake_start(&s, t, 0, err, sizeof err);
    sim_bake_progress(b, NULL, NULL, &next, &resumed);
    CHECK(b && resumed == 0 && next == 2, "o bake seguinte não aproveita os quadros das configurações antigas");
    sim_bake_finish(b);
    s.mods.items[mi].cloth.mass *= 0.5f;

    // the inputs changed between the interruption and the resume (a collider moved): from the start again
    cloth_free_bake(&s, mi);
    b = sim_bake_start(&s, t, 0, err, sizeof err);
    st = SIM_BAKE_RUNNING;
    for (int k = 0; k < 8 && st == SIM_BAKE_RUNNING; k++) st = sim_bake_step(b, 0.0, false, err, sizeof err);
    sim_bake_finish(b);
    for (int o = 0; o < s.object_count; o++)
        if (s.objects[o].collision.use) s.objects[o].loc.x += 0.2f;
    b = sim_bake_start(&s, t, 0, err, sizeof err);
    sim_bake_progress(b, NULL, NULL, &next, &resumed);
    CHECK(b && resumed == 0, "colisor movido entre a interrupção e a retomada: os quadros antigos não são aproveitados (retomados: %d)", resumed);
    sim_bake_finish(b);
    cloth_free_bake(&s, mi);
    scene_clear(&s);
    sim_set_scene_file("");
    free(played);
    free(tmp);
    if (!getenv("TLENDER_CLI_KEEP")) tl_remove_tree(dir);
}

// --- soft bodies and ropes: the same bake, interrupted and continued ---------------------------------------------------

// Plays the scene's simulation (the reference), bakes it stopping after `stop` frames, opens the scene again, goes on
// with the bake and returns the largest difference between the baked frames and the played ones.
static float sc_resume_diff(const char* scene, const char* type_id, int mod_type, int frames, int stop, int* resumed, bool* baked) {
    static Scene s;
    View3D v;
    view3d_init(&v);
    char err[300] = "";
    *resumed = -1;
    *baked = false;
    if (!scene_load_file(&s, &v, scene, err, sizeof err)) return 1e9f;
    sim_set_scene_file(scene);
    int mi = sc_find_mod(&s, mod_type), obj = s.mods.items[mi].object;
    cloth_scene_frame(&s, 1);
    int nv = (int)object_eval_mesh(&s, &s.objects[obj])->vert_count;
    vec3* ref = malloc(sizeof *ref * (size_t)nv * (size_t)(frames + 1));
    vec3* tmp = malloc(sizeof *tmp * (size_t)nv);
    for (int f = 1; f <= frames; f++) {
        cloth_scene_frame(&s, f);
        cloth_scene_world(&s, obj, ref + (size_t)nv * f, nv);
    }
    const SimType* t = sim_type_find(type_id);
    SimBake* b = sim_bake_start(&s, t, 0, err, sizeof err);
    SimBakeState st = SIM_BAKE_RUNNING;
    for (int k = 0; b && k < stop && st == SIM_BAKE_RUNNING; k++) st = sim_bake_step(b, 0.0, false, err, sizeof err);
    sim_bake_finish(b);
    scene_clear(&s);
    float worst = 1e9f;
    if (scene_load_file(&s, &v, scene, err, sizeof err)) {
        mi = sc_find_mod(&s, mod_type), obj = s.mods.items[mi].object;
        b = sim_bake_start(&s, t, 0, err, sizeof err);
        if (b) sim_bake_progress(b, NULL, NULL, NULL, resumed);
        st = SIM_BAKE_RUNNING;
        while (b && st == SIM_BAKE_RUNNING) st = sim_bake_step(b, 0.0, false, err, sizeof err);
        sim_bake_finish(b);
        *baked = cloth_is_baked(&s, mi);
        worst = 0.0f;
        for (int f = 1; f <= frames; f++) {
            cloth_scene_frame(&s, f);
            if ((int)object_eval_mesh(&s, &s.objects[obj])->vert_count != nv) worst = 1e9f;
            cloth_scene_world(&s, obj, tmp, nv);
            worst = fmaxf(worst, cloth_max_diff(tmp, ref + (size_t)nv * f, nv));
        }
        cloth_free_bake(&s, mi);
        scene_clear(&s);
    }
    sim_set_scene_file("");
    free(ref);
    free(tmp);
    return worst;
}

static void test_simcache_family(void) {
    printf("-- cache único em disco: corpo macio e corda\n");
    char dir[900], scene[1000], err[300] = "";
    sc_dir(dir, sizeof dir, "tlender_simcache_familia");
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    View3D v;
    view3d_init(&v);
    static Scene s;
    // a jelly ball falling on a floor
    scene_init_empty(&s);
    s.frame_start = 1;
    s.frame_end = 24;
    int fl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[fl].scale = v3(5, 5, 1);
    mods_add(&s, fl, MOD_COLLISION);
    int ball = scene_add_uv_sphere(&s, 16, 8, 0.5f, v3(0, 0, 0.9f));
    int mi = mods_add(&s, ball, MOD_SOFTBODY);
    SoftBodySettings* sb = &s.mods.items[mi].softbody;
    softbody_apply_preset(sb, "JELLY");
    sb->use_goal = false;
    sb->use_gpu = false;
    sb->frame_end = 24;
    snprintf(scene, sizeof scene, "%s/geleia.tlend", dir);
    CHECK(scene_save_file(&s, &v, scene, err, sizeof err), "cena do corpo macio gravada: %s", err);
    scene_clear(&s);
    int resumed = -1;
    bool baked = false;
    float d = sc_resume_diff(scene, "SOFTBODY", MOD_SOFTBODY, 24, 9, &resumed, &baked);
    CHECK(baked && resumed == 9 && d == 0.0f, "corpo macio: bake parado depois de 9 quadros e continuado (%d aproveitados) = tocar sem parar (diferença %.3g m)", resumed, d);

    // a rope pinned at one end swinging down
    scene_init_empty(&s);
    s.frame_start = 1;
    s.frame_end = 24;
    int r = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 1.5f));
    vec3 pts[21];
    for (int k = 0; k < 21; k++) pts[k] = v3(2.0f * ((float)k / 20 - 0.5f), 0, 0);
    Mesh* m = &s.meshes[s.objects[r].mesh];
    rope_mesh_from_points(m, pts, 21);
    int g = mesh_vgroup_add(m, "Pin");
    m->vgroups[g].w[0] = 1.0f;
    m->weight_revision++;
    mi = mods_add(&s, r, MOD_ROPE);
    RopeSettings* rs = &s.mods.items[mi].rope;
    rope_apply_preset(rs, "ROPE");
    snprintf(rs->vertex_group_pin, TL_CLOTH_GROUP_LEN, "Pin");
    rs->frame_end = 24;
    snprintf(scene, sizeof scene, "%s/corda.tlend", dir);
    CHECK(scene_save_file(&s, &v, scene, err, sizeof err), "cena da corda gravada: %s", err);
    scene_clear(&s);
    d = sc_resume_diff(scene, "ROPE", MOD_ROPE, 24, 7, &resumed, &baked);
    CHECK(baked && resumed == 7 && d == 0.0f, "corda: bake parado depois de 7 quadros e continuado (%d aproveitados) = tocar sem parar (diferença %.3g m)", resumed, d);
    if (!getenv("TLENDER_CLI_KEEP")) tl_remove_tree(dir);
}

// --- tlender --bake and the queue of bakes (S6) ------------------------------------------------------------------------

static void test_simcache_cli(void) {
    printf("-- fila de bakes pela linha de comando (tlender --bake)\n");
    enum { FR = 12, NV = 9 * 9 };
    char buf[400], err[300] = "";
    char* argv[32];
    CliJob j;
    snprintf(buf, sizeof buf, "--bake \"minha cena.tlend\" --sim cloth --name \"Pano B > Cloth\"");
    int argc = cli_split_line(buf, argv, 32);
    CHECK(cli_job_parse(argc, argv, &j, err, sizeof err) && j.bake && !j.bake_free && !strcmp(j.scene, "minha cena.tlend") && !strcmp(j.sim, "CLOTH") &&
              !strcmp(j.name, "Pano B > Cloth"),
          "--bake cena --sim cloth --name \"...\" vira o trabalho de bake (o tipo em maiúsculas): %s", err);
    char* f1[] = { "--bake", "a.tlend", "--free" };
    CHECK(cli_job_parse(3, f1, &j, err, sizeof err) && j.bake && j.bake_free && !j.sim[0] && !j.name[0], "--bake cena --free");
    char* e1[] = { "--render", "a.tlend", "--sim", "CLOTH" };
    char* e2[] = { "--bake", "a.tlend", "--sim", "NADA" };
    char* e3[] = { "--bake" };
    char* e4[] = { "--render", "a.tlend", "--free" };
    bool b1 = !cli_job_parse(4, e1, &j, err, sizeof err) && err[0];
    bool b2 = !cli_job_parse(4, e2, &j, err, sizeof err) && strstr(err, "NADA");
    bool b3 = !cli_job_parse(1, e3, &j, err, sizeof err) && err[0];
    bool b4 = !cli_job_parse(3, e4, &j, err, sizeof err) && err[0];
    char* w1[] = { "tlender.exe", "--bake", "a.tlend" };
    CHECK(b1 && b2 && b3 && b4 && cli_wanted(3, w1), "--sim sem --bake, tipo que não existe, --bake sem cena e --free sem --bake: recusados; --bake não abre a janela");

    // a scene with three cloths and one sphere they fall on
    char dir[900], scene[1000], queue[1100], path[1300];
    sc_dir(dir, sizeof dir, "tlender_bake_fila");
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    snprintf(scene, sizeof scene, "%s/panos.tlend", dir);
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1;
    s.frame_end = FR;
    int sph = scene_add_uv_sphere(&s, 16, 8, 0.4f, v3(0, 0, 0));
    s.objects[sph].collision.use = true;
    static const char* const names[3] = { "Pano A", "Pano B", "Pano C" };
    for (int k = 0; k < 3; k++) {
        int cl = scene_add_primitive(&s, PRIM_PLANE, v3(0.1f * (float)k, 0, 0.6f + 0.2f * (float)k));
        snprintf(s.objects[cl].name, sizeof s.objects[cl].name, "%s", names[k]);
        cloth_scene_grid(&s, cl, 9, 1.2f);
        int mi = mods_add(&s, cl, MOD_CLOTH);
        s.mods.items[mi].cloth.frame_end = FR;
        s.mods.items[mi].cloth.use_gpu = false;
    }
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, scene, err, sizeof err), "cena com três tecidos gravada: %s", err);
    scene_clear(&s);
    // the reference: the scene as it opens, played
    CHECK(scene_load_file(&s, &v, scene, err, sizeof err), "e aberta: %s", err);
    vec3 want[3][NV], got[NV];
    for (int f = 1; f <= FR; f++) cloth_scene_frame(&s, f);
    for (int k = 0; k < 3; k++)
        for (int o = 0; o < s.object_count; o++)
            if (!strcmp(s.objects[o].name, names[k])) cloth_scene_world(&s, o, want[k], NV);
    scene_clear(&s);

    snprintf(queue, sizeof queue, "%s/fila.txt", dir);
    FILE* f = tl_fopen(queue, "w");
    if (f) {
        fprintf(f, "# três bakes\n");
        for (int k = 0; k < 3; k++) fprintf(f, "--bake \"%s\" --name \"%s > Cloth\"\n", scene, names[k]);
        fclose(f);
    }
    // interrupted after 15 simulated frames: the first bake whole (11 frames after the start), the second with 4
    CliStats st;
    memset(&st, 0, sizeof st);
    cli_stop_after(15);
    int r = cli_queue_run(queue, &st);
    SimCacheInfo ia, ib, ic;
    memset(&ia, 0, sizeof ia), memset(&ib, 0, sizeof ib), memset(&ic, 0, sizeof ic);
    sim_set_scene_file(scene);
    simcache_path("CLOTH", "Pano A > Cloth", path, sizeof path);
    bool ha = simcache_probe(path, &ia);
    simcache_path("CLOTH", "Pano B > Cloth", path, sizeof path);
    bool hb = simcache_probe(path, &ib);
    simcache_path("CLOTH", "Pano C > Cloth", path, sizeof path);
    bool hc = simcache_probe(path, &ic);
    sim_set_scene_file("");
    CHECK(r == CLI_STOPPED && st.stopped && st.baked == 15 && st.bakes_done == 1 && st.failed == 0 && ha && ia.complete && hb && ib.frames == 5 && !ib.complete && !hc,
          "fila de 3 bakes interrompida depois de 15 quadros: o 1º inteiro, o 2º com %d de 12 quadros no disco, o 3º nem começou", ib.frames);
    // run again: nothing of what is on disk is simulated again
    cli_stop_after(-1);
    memset(&st, 0, sizeof st);
    r = cli_queue_run(queue, &st);
    sim_set_scene_file(scene);
    simcache_path("CLOTH", "Pano B > Cloth", path, sizeof path);
    hb = simcache_probe(path, &ib);
    simcache_path("CLOTH", "Pano C > Cloth", path, sizeof path);
    hc = simcache_probe(path, &ic);
    sim_set_scene_file("");
    CHECK(r == CLI_OK && st.baked == 3 * (FR - 1) - 15 && st.resumed == 15 && st.skipped == 0 && st.bakes_done == 3 && st.failed == 0 && hb && ib.complete && hc && ic.complete,
          "rodada de novo: continua de onde parou (%d quadros simulados, %d aproveitados), os três bakes inteiros", st.baked, st.resumed);
    memset(&st, 0, sizeof st);
    r = cli_queue_run(queue, &st);
    CHECK(r == CLI_OK && st.baked == 0 && st.bakes_done == 3, "fila terminada: rodar de novo não simula nada");

    // the scene opened after the queue: the three cloths baked, the interrupted one equal to playing without stopping
    CHECK(scene_load_file(&s, &v, scene, err, sizeof err), "cena aberta depois da fila: %s", err);
    sim_set_scene_file(scene);
    s.frame_current = FR;
    anim_evaluate_scene(&s, (float)FR);
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    float worst = 0.0f;
    int baked = 0;
    for (int k = 0; k < 3; k++)
        for (int o = 0; o < s.object_count; o++)
            if (!strcmp(s.objects[o].name, names[k])) {
                cloth_scene_world(&s, o, got, NV);
                worst = fmaxf(worst, cloth_max_diff(got, want[k], NV));
            }
    for (int k = 0; k < s.mods.count; k++) baked += s.mods.items[k].type == MOD_CLOTH && cloth_is_baked(&s, k);
    CHECK(baked == 3 && worst == 0.0f, "os três tecidos abrem com bake e o quadro 12 é o de tocar sem parar (maior diferença %.3g m)", worst);
    scene_clear(&s);
    sim_set_scene_file("");

    // --free of one, a name that does not exist, a scene that does not exist
    cli_job_default(&j);
    snprintf(j.scene, sizeof j.scene, "%s", scene);
    j.bake = j.bake_free = true;
    snprintf(j.name, sizeof j.name, "Pano B > Cloth");
    memset(&st, 0, sizeof st);
    r = cli_bake_job(&j, &st);
    sim_set_scene_file(scene);
    simcache_path("CLOTH", "Pano B > Cloth", path, sizeof path);
    hb = simcache_probe(path, NULL);
    simcache_path("CLOTH", "Pano A > Cloth", path, sizeof path);
    ha = simcache_probe(path, NULL);
    sim_set_scene_file("");
    CHECK(r == CLI_OK && !hb && ha, "--bake --free --name: só o bake pedido é apagado");
    j.bake_free = false;
    snprintf(j.name, sizeof j.name, "Não existe > Cloth");
    memset(&st, 0, sizeof st);
    CHECK(cli_bake_job(&j, &st) == CLI_FAILED && st.failed == 1 && st.baked == 0, "nome que não existe: falha dita, nada simulado");
    j.name[0] = '\0';
    snprintf(j.sim, sizeof j.sim, "CLOTH");
    memset(&st, 0, sizeof st);
    r = cli_bake_job(&j, &st);
    CHECK(r == CLI_OK && st.bakes_done == 3 && st.baked == FR - 1 && st.resumed == 2 * (FR - 1), "--bake --sim CLOTH: só o que foi apagado é simulado de novo (%d quadros)", st.baked);
    snprintf(j.scene, sizeof j.scene, "%s/nao_existe.tlend", dir);
    memset(&st, 0, sizeof st);
    CHECK(cli_bake_job(&j, &st) == CLI_FAILED && st.failed == 1, "cena que não existe: falha dita, sem derrubar");
    cli_shutdown();
    if (!getenv("TLENDER_CLI_KEEP")) tl_remove_tree(dir);
    else printf("  (arquivos mantidos em %s)\n", dir);
}

static void test_f1_simcache_all(void) {
    test_simcache_file();
    test_simcache_cloth();
    test_simcache_family();
    test_simcache_cli();
}
