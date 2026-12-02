// The crowd runs from fire and water (plan item S28a): the hazard grid read from the gas and liquid simulations
// through the sim.h registry, the extra cost in the navmesh, the running away, and the two presets. `tlender_tests
// crowdflee`; `tlender_tests bench-crowdflee` is the reference scene's measure (the health panel's k_vfx, S28).

static void cf_goto(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static void test_crowdflee_grid(void) {
    printf("-- multidão foge: a grade de perigo\n");
    float lo[2] = { -10, -10 }, hi[2] = { 10, 10 };
    CrowdHazard* h = crowd_hazard_create(lo, hi, 0.5f);
    CHECK(h != NULL && crowd_hazard_stats(h).cells >= 40 * 40, "grade de 20 x 20 m com células de 0,5 m");
    if (!h) return;
    CHECK(crowd_hazard_at(h, 0, 0, NULL, NULL) == 0.0f, "sem perigo: zero");
    unsigned s0 = crowd_hazard_serial(h);
    crowd_hazard_set_test(h, 2.0f, 1.0f, 1.0f, 2.0f, 4.0f); // a fire of 1 m radius at (2, 1), twice the threshold, seen from 4 m
    float gx, gy;
    float in = crowd_hazard_at(h, 2.0f, 1.0f, NULL, NULL);
    float near = crowd_hazard_at(h, 4.5f, 1.0f, &gx, &gy), far = crowd_hazard_at(h, 9.5f, 1.0f, NULL, NULL);
    float edge = crowd_hazard_at(h, 2.9f, 1.0f, NULL, NULL);
    CHECK(in > 1.1f && in > edge && edge >= 0.9f && near > 0.3f && near < 0.8f && far == 0.0f,
          "perigo %.2f no meio do fogo, %.2f na borda, %.2f a 2,5 m (a 1,5 m da borda), %.2f a 7,5 m", in, edge, near, far);
    CHECK(gx < -0.05f && fabsf(gy) < 0.1f, "o gradiente aponta para o fogo (%.2f, %.2f)", gx, gy);
    CHECK(crowd_hazard_serial(h) != s0, "o conjunto de células perigosas mudou: o número de série muda");
    unsigned s1 = crowd_hazard_serial(h);
    crowd_hazard_set_test(h, 2.0f, 1.0f, 1.0f, 2.0f, 4.0f);
    CHECK(crowd_hazard_serial(h) == s1, "o mesmo perigo de novo: o número de série fica");
    crowd_hazard_free(h);
}

// A fire in a smoke domain of 4 m at (cx, 0): the emitter burns fuel at the ground.
static int cf_fire(Scene* s, float cx) { return crowd_flee_add_fire(s, v3(cx, 0, 0)); } // (the preset's own fire)

static void test_crowdflee_read_fire(void) {
    printf("-- multidão foge: o fogo lido do domínio de fumaça (tipo SMOKE do sim.h)\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    cf_fire(&s, 2.0f);
    for (int f = 1; f <= 24; f++) cf_goto(&s, f);
    float lo[2] = { -6, -6 }, hi[2] = { 8, 6 }, blo[2], bhi[2];
    bool boxed = crowd_hazard_domains_box(&s, true, true, blo, bhi);
    CHECK(boxed && fabsf(blo[0]) < 1e-4f && fabsf(bhi[0] - 4.0f) < 1e-4f && fabsf(blo[1] + 2.0f) < 1e-4f && fabsf(bhi[1] - 2.0f) < 1e-4f,
          "a caixa do domínio no chão: x de 0 a 4, y de -2 a 2");
    CrowdHazard* h = crowd_hazard_create(lo, hi, 0.5f);
    CrowdHazardSettings hs;
    crowd_hazard_defaults(&hs);
    crowd_hazard_update(h, &s, &hs, NULL, NULL);
    CrowdHazardStats st = crowd_hazard_stats(h);
    float at_fire = crowd_hazard_at(h, 2.0f, 0.0f, NULL, NULL), away = crowd_hazard_at(h, -5.0f, 4.0f, NULL, NULL);
    printf("  quadro 24: %d domínio(s) de gás, %d células quentes, temperatura máx. %.2f, perigo %.2f na fogueira e %.2f a 8 m; leitura %.2f ms\n",
           st.gas_domains, st.fire_cells, st.max_temperature, at_fire, away, st.ms);
    CHECK(st.gas_domains == 1 && st.fire_cells > 0 && st.max_temperature > hs.temperature, "o domínio foi lido e há células acima da temperatura perigosa");
    CHECK(at_fire >= 1.0f && away == 0.0f, "perigo na fogueira (%.2f), nenhum longe dela (%.2f)", at_fire, away);
    hs.fire = false;
    crowd_hazard_update(h, &s, &hs, NULL, NULL);
    CHECK(crowd_hazard_stats(h).fire_cells == 0 && crowd_hazard_at(h, 2.0f, 0.0f, NULL, NULL) == 0.0f, "com o fogo desligado no ajuste, nada é lido");
    crowd_hazard_free(h);
    scene_clear(&s);
}

// A wave: a liquid domain of 10 x 6 x 2 m on the ground with a block of water held at its -x end (it falls and runs
// along +x when the simulation starts).
static int cf_wave(Scene* s) { return crowd_flee_add_wave(s, v3(0, 0, 0)); } // (the preset's own wave)

static void test_crowdflee_read_water(void) {
    printf("-- multidão foge: a água lida do domínio de líquido (tipo LIQUID do sim.h)\n");
    static Scene s;
    scene_init_default(&s);
    s.fps = 24.0f;
    s.frame_start = 1, s.frame_end = 100;
    cf_wave(&s);
    float lo[2] = { -6, -4 }, hi[2] = { 6, 4 };
    CrowdHazard* h = crowd_hazard_create(lo, hi, 0.5f);
    CrowdHazardSettings hs;
    crowd_hazard_defaults(&hs);
    hs.depth = 0.1f;
    cf_goto(&s, 1);
    crowd_hazard_update(h, &s, &hs, NULL, NULL);
    CrowdHazardStats st0 = crowd_hazard_stats(h);
    float block0 = crowd_hazard_at(h, -4.0f, 0.0f, NULL, NULL), front0 = crowd_hazard_at(h, 2.0f, 0.0f, NULL, NULL);
    for (int f = 2; f <= 40; f++) cf_goto(&s, f);
    crowd_hazard_update(h, &s, &hs, NULL, NULL);
    CrowdHazardStats st1 = crowd_hazard_stats(h);
    float front1 = crowd_hazard_at(h, 2.0f, 0.0f, NULL, NULL);
    printf("  quadro 1: %d células com água, profundidade máx. %.2f m; quadro 40: %d células, %.2f m; perigo em x = 2 m: %.2f -> %.2f; leitura %.2f ms\n",
           st0.water_cells, st0.max_depth, st1.water_cells, st1.max_depth, front0, front1, st1.ms);
    CHECK(st0.liquid_domains == 1 && st0.water_cells > 0 && block0 >= 1.0f && st0.max_depth > 1.0f, "no começo a água é o bloco (perigo %.2f nele, %.2f m)",
          block0, st0.max_depth);
    CHECK(st1.water_cells > 2 * st0.water_cells && front1 >= 1.0f && front1 > front0, "a onda correu: mais células com água e perigo onde antes estava seco");
    crowd_hazard_free(h);
    scene_clear(&s);
}

typedef struct CfRun {
    int agents;
    int burnt;       // agent-frames inside the hot core of the fire (or in the water)
    int fled_frames; // frames in which some agent was running away
    int max_fleeing;
    int passed;      // agents past the fire at the end
    float mean_x_end, min_gap;
    double ms_step, ms_hazard;
} CfRun;

// 36 people (g_cf_count, in an area of g_cf_area) walk along +x from x = -7 toward a goal at x = +9, through a
// navmesh; a fire burns in the way at x = 2.
static int g_cf_count = 36;
static vec3 g_cf_area = { 3, 8, 0 };
static void cf_fire_run(bool flee, CfRun* out) {
    memset(out, 0, sizeof *out);
    static Scene s;
    CwRig r = cw_scene(&s, g_cf_count, v3(-5.5f - 0.5f * g_cf_area.x, 0, 0), g_cf_area);
    NodeTree* t = s.crowd_tree;
    cw_set(t, r.dist, "spacing", 0.5f);
    cf_fire(&s, 2.0f);
    Object* goal = scene_new_object(&s, OBJ_EMPTY, "Saída", v3(9, 0, 0));
    (void)goal;
    cw_move(&s, &r, CROWD_MOVE_TARGET, "Saída", 1.4f);
    int nav = cw_add(t, CROWD_NODE_NAVMESH, NULL);
    cw_set(t, nav, "cell", 0.4f);
    cw_link(t, nav, r.sim, "Behaviors");
    int ng = cw_add(t, CROWD_NODE_NAVGOAL, "Saída");
    cw_set(t, ng, "radius", 2.5f);
    cw_link(t, ng, r.sim, "Behaviors");
    int av = cw_add(t, CROWD_NODE_AVOID, NULL);
    cw_link(t, av, r.sim, "Behaviors");
    if (flee) {
        int fl = cw_add(t, CROWD_NODE_FLEE, NULL);
        cw_set(t, fl, "distance", 3.0f);
        cw_link(t, fl, r.sim, "Behaviors");
    }
    scene_update_world(&s);
    out->min_gap = 1e9f;
    double ms = 0.0, mh = 0.0;
    const int last = 300;
    for (int f = 1; f <= last; f++) {
        cf_goto(&s, f);
        int n = 0;
        const CrowdAgentFrame* a = crowd_frame(&s, 0, f, &n);
        if (!a) break;
        out->agents = n;
        CrowdStats st;
        crowd_stats(&s, 0, &st);
        ms += st.ms_step, mh += st.ms_hazard;
        if (st.fleeing > 0) out->fled_frames++;
        if (st.fleeing > out->max_fleeing) out->max_fleeing = st.fleeing;
        float mx = 0.0f;
        int passed = 0;
        for (int i = 0; i < n; i++) {
            float d = sqrtf((a[i].pos.x - 2.0f) * (a[i].pos.x - 2.0f) + a[i].pos.y * a[i].pos.y);
            if (f > 30) { // (the fire needs a second to light)
                if (d < 0.7f) out->burnt++;
                if (d < out->min_gap) out->min_gap = d;
            }
            mx += a[i].pos.x;
            if (a[i].pos.x > 4.5f) passed++;
        }
        out->mean_x_end = n ? mx / (float)n : 0.0f;
        out->passed = passed;
    }
    out->ms_step = ms / last, out->ms_hazard = mh / last;
    scene_clear(&s);
}

static void test_crowdflee_fire(void) {
    printf("-- multidão foge do fogo: 36 pessoas vão para a saída com uma fogueira no caminho\n");
    CfRun plain, flee;
    cf_fire_run(false, &plain);
    cf_fire_run(true, &flee);
    printf("  sem o node: %d passagens de agente por dentro do fogo, mais perto %.2f m, %d de %d passaram\n", plain.burnt, plain.min_gap, plain.passed,
           plain.agents);
    printf("  com Fugir do perigo: %d por dentro do fogo, mais perto %.2f m, %d de %d passaram; até %d fugindo ao mesmo tempo; passo %.2f ms por quadro (leitura do fogo %.2f ms)\n",
           flee.burnt, flee.min_gap, flee.passed, flee.agents, flee.max_fleeing, flee.ms_step, flee.ms_hazard);
    CHECK(plain.agents == 36 && plain.burnt > 20, "sem o node a multidão (%d agentes) atravessa a fogueira (%d passagens por dentro)", plain.agents,
          plain.burnt);
    CHECK(flee.burnt == 0 && flee.min_gap > 0.9f, "com o node ninguém entra no fogo (mais perto: %.2f m)", flee.min_gap);
    CHECK(flee.agents == plain.agents && flee.passed == flee.agents, "e a multidão desvia e chega do outro lado (%d de %d)", flee.passed, flee.agents);
    CHECK(flee.ms_step < 1000.0 / 24.0, "em tempo real: %.2f ms por quadro (um quadro de 24 qps tem 41,7 ms)", flee.ms_step);
}

// People standing around the place where a fire lights: they run from it (the trigger, without any navmesh).
static void test_crowdflee_fire_trigger(void) {
    printf("-- multidão foge do fogo: pessoas paradas em volta de onde a fogueira acende\n");
    float min_end[2] = { 0, 0 }, moved[2] = { 0, 0 };
    int max_fleeing = 0, agents = 0;
    for (int flee = 0; flee < 2; flee++) {
        static Scene s;
        CwRig r = cw_scene(&s, 14, v3(2, 0, 0), v3(5, 5, 0));
        NodeTree* t = s.crowd_tree;
        cf_fire(&s, 2.0f);
        if (flee) {
            int fl = cw_add(t, CROWD_NODE_FLEE, NULL);
            cw_set(t, fl, "distance", 3.0f);
            cw_link(t, fl, r.sim, "Behaviors");
        }
        scene_update_world(&s);
        vec3 first[64];
        float mn = 1e9f, mv = 0.0f;
        for (int f = 1; f <= 120; f++) {
            cf_goto(&s, f);
            int n = 0;
            const CrowdAgentFrame* a = crowd_frame(&s, 0, f, &n);
            if (!a) break;
            agents = n;
            CrowdStats st;
            crowd_stats(&s, 0, &st);
            if (st.fleeing > max_fleeing) max_fleeing = st.fleeing;
            if (f == 1)
                for (int i = 0; i < n && i < 64; i++) first[i] = a[i].pos;
            if (f == 120) {
                mn = 1e9f, mv = 0.0f;
                for (int i = 0; i < n && i < 64; i++) {
                    mn = fminf(mn, sqrtf((a[i].pos.x - 2.0f) * (a[i].pos.x - 2.0f) + a[i].pos.y * a[i].pos.y));
                    mv += v3_len(v3_sub(a[i].pos, first[i])) / (float)n;
                }
            }
        }
        min_end[flee] = mn, moved[flee] = mv;
        scene_clear(&s);
    }
    printf("  %d pessoas; no quadro 120 a mais perto do fogo está a %.2f m sem o node e a %.2f m com ele; andaram em média %.2f m e %.2f m; até %d fugindo\n", agents,
           min_end[0], min_end[1], moved[0], moved[1], max_fleeing);
    CHECK(moved[0] < 0.2f && min_end[0] < 1.5f, "sem o node ficam onde estão, uma delas a %.2f m do fogo", min_end[0]);
    CHECK(max_fleeing > 0 && min_end[1] > 2.5f && moved[1] > 1.0f, "com o node correm do fogo: a mais perto fica a %.2f m (reação a 3 m)", min_end[1]);
}

// 30 people stand on the dry end of the wave's floor; the wave comes.
static void cf_wave_run(bool flee, CfRun* out) {
    memset(out, 0, sizeof *out);
    static Scene s;
    CwRig r = cw_scene(&s, 30, v3(1.5f, 0, 0), v3(3, 4, 0));
    NodeTree* t = s.crowd_tree;
    cw_set(t, r.dist, "spacing", 0.5f);
    int dom = cf_wave(&s);
    (void)dom;
    if (flee) {
        int fl = cw_add(t, CROWD_NODE_FLEE, NULL);
        cw_set(t, fl, "depth", 0.1f);
        cw_set(t, fl, "distance", 6.0f);
        cw_link(t, fl, r.sim, "Behaviors");
    }
    scene_update_world(&s);
    float lo[2] = { -6, -4 }, hi[2] = { 12, 4 };
    float* level = malloc(sizeof *level * 36 * 16);
    double ms = 0.0, mh = 0.0;
    float x0 = 0.0f;
    const int last = 110;
    for (int f = 1; f <= last; f++) {
        cf_goto(&s, f);
        int n = 0;
        const CrowdAgentFrame* a = crowd_frame(&s, 0, f, &n);
        if (!a) break;
        out->agents = n;
        CrowdStats st;
        crowd_stats(&s, 0, &st);
        ms += st.ms_step, mh += st.ms_hazard;
        if (st.fleeing > 0) out->fled_frames++;
        if (st.fleeing > out->max_fleeing) out->max_fleeing = st.fleeing;
        // who stands in more than 10 cm of water (measured here, apart from the crowd's own grid)
        for (int c = 0; c < 36 * 16; c++) level[c] = -1e30f;
        liquid_level_columns(&s, dom, lo, 0.5f, 36, 16, level);
        float mx = 0.0f;
        for (int i = 0; i < n; i++) {
            int cx = (int)floorf((a[i].pos.x - lo[0]) / 0.5f), cy = (int)floorf((a[i].pos.y - lo[1]) / 0.5f);
            if (cx >= 0 && cy >= 0 && cx < 36 && cy < 16 && level[cy * 36 + cx] > 0.1f) out->burnt++;
            mx += a[i].pos.x;
        }
        mx = n ? mx / (float)n : 0.0f;
        if (f == 1) x0 = mx;
        out->mean_x_end = mx - x0;
    }
    out->ms_step = ms / last, out->ms_hazard = mh / last;
    free(level);
    scene_clear(&s);
}

static void test_crowdflee_wave(void) {
    printf("-- multidão foge da onda: 30 pessoas paradas no seco, a onda vem\n");
    CfRun plain, flee;
    cf_wave_run(false, &plain);
    cf_wave_run(true, &flee);
    printf("  sem o node: %d passagens de agente com água acima de 10 cm; andaram %.2f m\n", plain.burnt, plain.mean_x_end);
    printf("  com Fugir do perigo: %d com água acima de 10 cm; andaram %.2f m para longe; até %d fugindo ao mesmo tempo, em %d quadros; passo %.2f ms por quadro (leitura da água %.2f ms)\n",
           flee.burnt, flee.mean_x_end, flee.max_fleeing, flee.fled_frames, flee.ms_step, flee.ms_hazard);
    CHECK(plain.agents == 30 && plain.burnt > 10 * plain.agents && fabsf(plain.mean_x_end) < 0.5f,
          "sem o node a multidão (%d agentes) fica parada e a onda passa por ela (%d passagens na água)", plain.agents, plain.burnt);
    CHECK(flee.max_fleeing >= flee.agents * 3 / 4 && flee.mean_x_end > 2.0f, "com o node a multidão corre da onda (%d de %d fugindo, %.2f m para longe)",
          flee.max_fleeing, flee.agents, flee.mean_x_end);
    CHECK(flee.burnt * 3 < plain.burnt, "e a água alcança muito menos gente (%d passagens na água contra %d; a onda é mais rápida que a corrida no começo)",
          flee.burnt, plain.burnt);
    CHECK(flee.ms_step < 1000.0 / 24.0, "em tempo real: %.2f ms por quadro", flee.ms_step);
}

static void test_crowdflee_nodes(void) {
    printf("-- multidão foge: o node e as predefinições\n");
    static Scene s;
    CwRig r = cw_scene(&s, 8, v3(0, 0, 0), v3(4, 4, 0));
    NodeTree* t = s.crowd_tree;
    CrowdDesc d;
    bool ok = crowd_compile(&s, t, r.sim, &d);
    CHECK(ok && !d.has_flee, "sem o node a multidão não lê as simulações");
    int fl = cw_add(t, CROWD_NODE_FLEE, NULL);
    cw_set(t, fl, "water", 0.0f);
    cw_set(t, fl, "temperature", 0.5f);
    cw_set(t, fl, "sense", 0.8f);
    cw_link(t, fl, r.sim, "Behaviors");
    ok = crowd_compile(&s, t, r.sim, &d);
    CHECK(ok && d.has_flee && d.flee_fire && !d.flee_water && d.flee_temperature == 0.5f && fabsf(d.flee_sense - 0.2f) < 1e-5f && d.flee_speed == 3.5f &&
              d.flee_distance == 4.0f && d.flee_cost == 8.0f,
          "node Fugir do perigo lido: só fogo, temperatura 0,5, sensibilidade 0,8, o resto no padrão");
    scene_clear(&s);
    // the presets build a scene that runs: a crowd, the danger and the node
    for (int which = 0; which < 2; which++) {
        static Scene p;
        scene_init_empty(&p);
        p.fps = 24.0f;
        bool built = crowd_flee_preset(&p, which == 0 ? CROWD_FLEE_FIRE : CROWD_FLEE_WAVE);
        int sims[4];
        int ns = built && p.crowd_tree ? crowd_sim_nodes(p.crowd_tree, sims, 4) : 0;
        bool has = false;
        for (int i = 0; built && i < p.crowd_tree->node_count; i++) has = has || p.crowd_tree->nodes[i].type == CROWD_NODE_FLEE;
        int fled = 0, agents = 0, read = 0;
        for (int f = 1; built && f <= 120; f++) {
            cf_goto(&p, f);
            CrowdStats st;
            crowd_stats(&p, 0, &st);
            agents = st.agents;
            if (st.fleeing > fled) fled = st.fleeing;
            if (st.fire_cells + st.water_cells > read) read = st.fire_cells + st.water_cells;
        }
        // (the fire's crowd goes around by the navmesh's cost, far enough not to have to run; the wave's runs)
        CHECK(built && ns == 1 && has && agents > 0 && read > 0 && (which == 0 || fled > 0),
              "predefinição \"%s\": uma multidão de %d agentes com o node, que lê o perigo da simulação (%d células) e %d fogem em 120 quadros",
              which == 0 ? "Multidão foge do fogo" : "Multidão foge da onda", agents, read, fled);
        scene_clear(&p);
    }
}

// tlender_tests bench-crowdflee: S28a's reference scene measured (the fire and the wave).
static int bench_crowdflee(void) {
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    SmokeGpu* sg = g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err) : NULL;
    smoke_gpu_set_default(sg);
    smoke_sim_force_cpu(sg == NULL);
    LiquidGpu* lg = g_gpu_ok ? lqt_gpu() : NULL;
    liquid_set_gpu(lg);
    printf("bench-crowdflee: fumaça na %s, líquido na %s\n", sg ? "GPU" : "CPU", lg ? "GPU" : "CPU");
    CfRun fire, wave, fire_plain, wave_plain;
    cf_fire_run(false, &fire_plain);
    cf_fire_run(true, &fire);
    cf_wave_run(false, &wave_plain);
    cf_wave_run(true, &wave);
    smoke_gpu_set_default(NULL);
    if (sg) smoke_gpu_destroy(sg);
    liquid_set_gpu(NULL);
    printf("foge do fogo: %d agentes, %d passagens por dentro do fogo (sem o node %d), %d de %d passam, passo %.2f ms por quadro\n", fire.agents, fire.burnt,
           fire_plain.burnt, fire.passed, fire.agents, fire.ms_step);
    printf("foge da onda: %d agentes, %d passagens na água (sem o node %d), passo %.2f ms por quadro\n", wave.agents, wave.burnt, wave_plain.burnt,
           wave.ms_step);
    // a larger crowd through the same fire: the step with the number of agents
    CfRun big;
    g_cf_count = 400, g_cf_area = v3(12, 20, 0);
    cf_fire_run(true, &big);
    g_cf_count = 36, g_cf_area = v3(3, 8, 0);
    printf("foge do fogo com %d agentes: %d passagens por dentro do fogo, passo %.2f ms por quadro (leitura do fogo %.2f ms)\n", big.agents, big.burnt,
           big.ms_step, big.ms_hazard);
    printf("multidão foge do fogo e da onda, pior passo = %.2f ms por quadro\n", fmax(big.ms_step, fmax(fire.ms_step, wave.ms_step)));
    return 0;
}

static void test_f2_crowdflee_all(void) {
    printf("\n== Multidão foge do fogo e da água (S28a) ==\n");
    test_crowdflee_grid();
    char err[256] = "";
    bool own = !g_gpu_ok;
    if (own) g_gpu_ok = test_gpu_device(err, sizeof err);
    SmokeGpu* sg = g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err) : NULL;
    smoke_gpu_set_default(sg);
    smoke_sim_force_cpu(sg == NULL);
    LiquidGpu* lg = g_gpu_ok ? lqt_gpu() : NULL;
    liquid_set_gpu(lg);
    printf("  (fumaça na %s, líquido na %s)\n", sg ? "GPU" : "CPU", lg ? "GPU" : "CPU");
    test_crowdflee_read_fire();
    test_crowdflee_read_water();
    test_crowdflee_fire();
    test_crowdflee_fire_trigger();
    test_crowdflee_wave();
    test_crowdflee_nodes();
    smoke_gpu_set_default(NULL);
    if (sg) smoke_gpu_destroy(sg);
    liquid_set_gpu(NULL);
    smoke_sim_force_cpu(false);
    (void)own; // (the device stays for the tests after this one: the liquid's GPU solver lives on it)
}
