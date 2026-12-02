// S9: shaping of the gas (Disturbance, Shredding) and the look after the simulation (smoke.h, smoke_solver.c,
// shaders/smoke.comp, smoke_settings.c). Included by test_core.c after test_smoke.c (smoke_test_grid, smoke_test_input,
// smoke_test_scene, smoke_scene_goto, grids_total). `tlender_tests shaping`; `tlender_tests bench-shaping` prints the
// reference explosion's numbers at a higher resolution.
//
// The reference explosion is the "Explosão aérea" preset's own settings (domain and emitter) on a cube of cells: a ball
// of fuel for three frames, then the fireball grows. What is measured at the end:
//   - the detail at the front: over the outer shell of the gas (radius above 0.75 of the radius that holds 95% of it),
//     the energy of what a 3 x 3 x 3 mean takes away from the content (density + flame), over the content's energy
//     there: a smooth ball has little, a broken front has more;
//   - the same in the core (radius below half): the disturbance kept to the front must leave it nearly alone;
//   - how much gas there is, where its center is and its radius: the shaping must not change where the explosion goes.

typedef struct ShapeStats {
    double mass;       // content summed (density + flame)
    double cz;         // its center's height (cells)
    double r95;        // radius (cells) holding 95% of it
    double hf_front;   // detail at the front (see above)
    double hf_core;    // and in the core
    double flame_grad; // mean |grad flame| x h over the cells with flame, over the mean flame there (how sharp the flame is)
    double step_ms;
} ShapeStats;

static void shape_stats(const SmokeGrid* g, ShapeStats* out) {
    memset(out, 0, sizeof *out);
    int nx = g->n[0], ny = g->n[1], nz = g->n[2];
    size_t n = (size_t)nx * ny * nz;
    float* e = malloc(sizeof(float) * n);
    float* b = malloc(sizeof(float) * n);
    if (!e || !b) {
        free(e), free(b);
        return;
    }
    double cx = 0, cy = 0, cz = 0, m = 0;
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                size_t c = (size_t)i + (size_t)nx * ((size_t)j + (size_t)ny * k);
                float v = g->scal[c * 4] + g->scal[c * 4 + 3];
                e[c] = v;
                m += v, cx += v * i, cy += v * j, cz += v * k;
            }
    if (!(m > 0.0)) {
        free(e), free(b);
        return;
    }
    cx /= m, cy /= m, cz /= m;
    out->mass = m;
    out->cz = cz;
    // the radius holding 95% of the content: a histogram of the radius (half cells)
    enum { BINS = 512 };
    double hist[BINS] = { 0 };
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                size_t c = (size_t)i + (size_t)nx * ((size_t)j + (size_t)ny * k);
                double r = sqrt((i - cx) * (i - cx) + (j - cy) * (j - cy) + (k - cz) * (k - cz));
                int bin = (int)(r * 2.0);
                hist[bin < BINS ? bin : BINS - 1] += e[c];
            }
    double acc = 0.0;
    for (int q = 0; q < BINS; q++) {
        acc += hist[q];
        if (acc >= 0.95 * m) {
            out->r95 = (q + 1) * 0.5;
            break;
        }
    }
    // the 3 x 3 x 3 mean (clamped at the box)
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                double s = 0.0;
                for (int dk = -1; dk <= 1; dk++)
                    for (int dj = -1; dj <= 1; dj++)
                        for (int di = -1; di <= 1; di++) {
                            int a = i + di, bb = j + dj, cc = k + dk;
                            a = a < 0 ? 0 : a >= nx ? nx - 1 : a, bb = bb < 0 ? 0 : bb >= ny ? ny - 1 : bb, cc = cc < 0 ? 0 : cc >= nz ? nz - 1 : cc;
                            s += e[(size_t)a + (size_t)nx * ((size_t)bb + (size_t)ny * cc)];
                        }
                b[(size_t)i + (size_t)nx * ((size_t)j + (size_t)ny * k)] = (float)(s / 27.0);
            }
    double hf[2] = { 0, 0 }, en[2] = { 0, 0 }, fg = 0.0, fs = 0.0;
    int nf = 0;
    for (int k = 1; k < nz - 1; k++)
        for (int j = 1; j < ny - 1; j++)
            for (int i = 1; i < nx - 1; i++) {
                size_t c = (size_t)i + (size_t)nx * ((size_t)j + (size_t)ny * k);
                double r = sqrt((i - cx) * (i - cx) + (j - cy) * (j - cy) + (k - cz) * (k - cz));
                int zone = r > 0.75 * out->r95 ? 0 : r < 0.5 * out->r95 ? 1 : -1;
                if (zone >= 0) {
                    double d = e[c] - b[c];
                    hf[zone] += d * d;
                    en[zone] += (double)e[c] * e[c];
                }
                float fl = g->scal[c * 4 + 3];
                if (fl > 0.02f) {
                    float gx = 0.5f * (g->scal[(c + 1) * 4 + 3] - g->scal[(c - 1) * 4 + 3]);
                    float gy = 0.5f * (g->scal[(c + (size_t)nx) * 4 + 3] - g->scal[(c - (size_t)nx) * 4 + 3]);
                    float gz = 0.5f * (g->scal[(c + (size_t)nx * ny) * 4 + 3] - g->scal[(c - (size_t)nx * ny) * 4 + 3]);
                    fg += sqrtf(gx * gx + gy * gy + gz * gz);
                    fs += fl;
                    nf++;
                }
            }
    out->hf_front = en[0] > 0.0 ? hf[0] / en[0] : 0.0;
    out->hf_core = en[1] > 0.0 ? hf[1] / en[1] : 0.0;
    out->flame_grad = nf && fs > 0.0 ? fg / fs : 0.0;
    free(e), free(b);
}

// The reference explosion's settings: the "Explosão aérea" preset's domain and emitter.
static void shape_explosion_settings(SmokeDomain* d, SmokeObject* em) {
    smoke_domain_defaults(d);
    smoke_object_defaults(em);
    const SmokePresetDef* p = smoke_preset_at(smoke_preset_find("aerial_explosion_1"));
    if (p) {
        smoke_domain_set_params(d, p->domain_params);
        smoke_object_set_params(em, p->emitter_params);
    }
    em->emit = true;
}

// The explosion on a cube of n cells of h meters for `frames` frames of 1/24 s: on the CPU, or on the GPU (sg) read back.
static bool shape_run(SmokeGpu* sg, const SmokeDomain* d, const SmokeObject* eset, int n, float h, int frames, SmokeGrid* out, double* ms) {
    SmokeGrid shape;
    smoke_test_grid(&shape, n, h);
    SmokeFrameEmitter em;
    smoke_emit_shape(&em, &shape, SMOKE_SHAPE_SPHERE, mat4_mul(mat4_translate(v3(0, 0, -0.15f * n * h)), mat4_scale(v3(0.6f, 0.6f, 0.6f))), 0.0f,
                     eset->velocity_normal != 0.0f);
    em.set = *eset;
    bool ok = true;
    double t0 = tl_time_seconds();
    if (sg) {
        SmokeGpuGrid* g = smoke_gpu_grid_create(sg, shape.vres, shape.h, shape.lo, true);
        int lo[3] = { 0, 0, 0 };
        for (int f = 0; ok && f < frames; f++) {
            SmokeStepInput in = smoke_test_input(&shape, &em, f < 3 ? 1 : 0, 1.0f / 24.0f, (float)f / 24.0f);
            ok = smoke_gpu_frame(sg, g, d, &in, 1, lo, shape.n, f == 0, NULL, 0);
            SmokePacked p;
            if (smoke_gpu_collect(sg, g, &p)) smoke_packed_free(&p);
        }
        if (ms) *ms = (tl_time_seconds() - t0) * 1000.0 / frames;
        ok = ok && smoke_gpu_read_state(sg, g, out);
        smoke_gpu_grid_destroy(sg, g);
    } else {
        smoke_test_grid(out, n, h);
        for (int f = 0; f < frames; f++) {
            SmokeStepInput in = smoke_test_input(out, &em, f < 3 ? 1 : 0, 1.0f / 24.0f, (float)f / 24.0f);
            smoke_grid_step(out, d, &in);
        }
        if (ms) *ms = (tl_time_seconds() - t0) * 1000.0 / frames;
    }
    smoke_emit_free(&em);
    smoke_grid_free(&shape);
    return ok;
}

#define SHAPE_DISTURBANCE 10.0f // m/s^2: the reference explosion's front moves at several m/s
#define SHAPE_SHREDDING 20.0f

// The reference explosion with and without the shaping: the numbers of the comparison. Returns false without results.
static bool shape_compare(SmokeGpu* sg, int n, int frames, const char* where, ShapeStats* base, ShapeStats* dist, ShapeStats* shred,
                          ShapeStats* everywhere) {
    SmokeDomain d;
    SmokeObject em;
    shape_explosion_settings(&d, &em);
    float h = 8.0f / (float)n; // the preset's domain is 8 m wide
    ShapeStats* outs[4] = { base, dist, shred, everywhere };
    for (int v = 0; v < 4; v++) {
        SmokeDomain dv = d;
        const char* ed = getenv("TLENDER_SHAPE_DIST"); // (tuning: other strengths)
        const char* es = getenv("TLENDER_SHAPE_SHRED");
        const char* ek = getenv("TLENDER_SHAPE_SCALE");
        if (v == 1 || v == 3) dv.disturbance = ed ? (float)atof(ed) : SHAPE_DISTURBANCE, dv.disturbance_scale = (ek ? (float)atof(ek) : 3.0f) * h;
        if (v == 3) dv.disturbance_front = 0.0f; // all over the gas
        if (v == 2) dv.shredding = es ? (float)atof(es) : SHAPE_SHREDDING;
        SmokeGrid g;
        memset(&g, 0, sizeof g);
        double ms = 0.0;
        if (!shape_run(sg, &dv, &em, n, h, frames, &g, &ms)) {
            smoke_grid_free(&g);
            return false;
        }
        shape_stats(&g, outs[v]);
        outs[v]->step_ms = ms;
        smoke_grid_free(&g);
    }
    printf("  explosão de referência (%s, %d^3 células de %.3f m, %d quadros):\n", where, n, h, frames);
    static const char* names[4] = { "sem modelagem", "com Perturbação (só na frente)", "com Retalhamento", "com Perturbação em todo o gás" };
    for (int v = 0; v < 4; v++)
        printf("    %s: detalhe na frente %.5f, no miolo %.5f; gás %.1f, raio de 95%% %.1f células, centro z %.1f; nitidez da chama %.4f; "
               "%.2f ms por quadro\n",
               names[v], outs[v]->hf_front, outs[v]->hf_core, outs[v]->mass, outs[v]->r95, outs[v]->cz, outs[v]->flame_grad, outs[v]->step_ms);
    return true;
}

static void shape_check(const char* where, const ShapeStats* base, const ShapeStats* dist, const ShapeStats* shred, const ShapeStats* everywhere) {
    CHECK(base->mass > 0.0 && base->r95 > 4.0, "%s: a explosão de referência encheu uma bola (raio %.1f células)", where, base->r95);
    double gain = base->hf_front > 0.0 ? dist->hf_front / base->hf_front : 0.0;
    printf("    %s: detalhe na frente com a Perturbação: %.2f vezes o de sem ela (%.5f x %.5f); no miolo fica em %.5f (em todo o gás: %.5f)\n",
           where, gain, dist->hf_front, base->hf_front, dist->hf_core, everywhere->hf_core);
    CHECK(gain > 1.5, "%s: a Perturbação põe detalhe na frente da explosão (%.2f vezes o de sem ela)", where, gain);
    CHECK(dist->hf_core < dist->hf_front, "%s: o detalhe fica na frente (%.5f) mais que no miolo (%.5f)", where, dist->hf_front, dist->hf_core);
    CHECK(everywhere->hf_core > dist->hf_core, "%s: \"Só na frente\" poupa o miolo (%.5f; em todo o gás %.5f)", where, dist->hf_core,
          everywhere->hf_core);
    // (the turbulent front mixes with the air around it: the ball of the test grows by 16 to 21%; the same amount of gas,
    // the same center)
    CHECK(fabs(dist->r95 - base->r95) < 0.3 * base->r95 && fabs(dist->mass - base->mass) < 0.2 * base->mass &&
              fabs(dist->cz - base->cz) < 0.15 * base->r95,
          "%s: a explosão vai para o mesmo lugar (raio %.1f x %.1f células, gás %.1f x %.1f, centro z %.1f x %.1f)", where, dist->r95,
          base->r95, dist->mass, base->mass, dist->cz, base->cz);
    double sharp = base->flame_grad > 0.0 ? shred->flame_grad / base->flame_grad : 0.0;
    printf("    %s: nitidez da chama com o Retalhamento: %.2f vezes\n", where, sharp);
    CHECK(sharp > 1.05, "%s: o Retalhamento deixa a chama mais recortada (gradiente %.2f vezes o de sem ele)", where, sharp);
    CHECK(fabs(shred->r95 - base->r95) < 0.2 * base->r95 && fabs(shred->cz - base->cz) < 0.15 * base->r95,
          "%s: e a bola segue do mesmo tamanho e no mesmo lugar (raio %.1f x %.1f células, centro z %.1f x %.1f)", where, shred->r95, base->r95,
          shred->cz, base->cz);
}

static void test_shaping_settings(void) {
    printf("-- S9: ajustes (desligados por padrão, por nome, só gravados quando usados)\n");
    SmokeDomain d, r;
    smoke_domain_defaults(&d);
    CHECK(d.disturbance == 0.0f && d.shredding == 0.0f && !smoke_look_active(&d), "Perturbação, Retalhamento e look nascem desligados");
    char list[4096];
    smoke_domain_params(&d, list, sizeof list);
    CHECK(!strstr(list, "disturbance") && !strstr(list, "shredding") && !strstr(list, "look_"),
          "domínio com os padrões: nenhum nome novo na lista gravada (cena antiga grava igual)");
    d.disturbance = 40.0f, d.disturbance_scale = 0.2f, d.disturbance_front = 0.5f, d.shredding = 12.0f;
    d.look_density = 1.5f, d.look_contrast = 1.3f, d.look_flame = 2.0f, d.look_erosion = 0.3f, d.look_erosion_scale = 0.5f;
    smoke_domain_params(&d, list, sizeof list);
    smoke_domain_defaults(&r);
    smoke_domain_set_params(&r, list);
    CHECK(r.disturbance == 40.0f && r.disturbance_scale == 0.2f && r.disturbance_front == 0.5f && r.shredding == 12.0f &&
              r.look_density == 1.5f && r.look_contrast == 1.3f && r.look_flame == 2.0f && r.look_erosion == 0.3f && r.look_erosion_scale == 0.5f,
          "ida e volta dos nove ajustes pela lista de parâmetros");
    CHECK(smoke_look_active(&r), "com o look mexido: ativo");
}

static void test_shaping_explosion(void) {
    printf("-- S9: explosão de referência com e sem modelagem (detalhe na frente), CPU e GPU\n");
    ShapeStats b, di, sh, ev;
    if (shape_compare(NULL, 40, 20, "CPU", &b, &di, &sh, &ev)) shape_check("CPU", &b, &di, &sh, &ev);
    else CHECK(false, "explosão de referência na CPU");
    char err[256] = "";
    SmokeGpu* sg = g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err) : NULL;
    if (!sg) {
        printf("  (sem GPU: %s)\n", err);
        return;
    }
    ShapeStats gb, gd, gs, ge;
    if (shape_compare(sg, 40, 20, "GPU, a mesma grade", &gb, &gd, &gs, &ge)) {
        shape_check("GPU", &gb, &gd, &gs, &ge);
        // the same explosion on both solvers: the same ball, the same kind of front
        CHECK(fabs(gd.r95 - di.r95) < 0.15 * di.r95 && fabs(gd.mass - di.mass) < 0.25 * di.mass,
              "CPU x GPU com a Perturbação: raio %.1f x %.1f células, gás %.1f x %.1f", di.r95, gd.r95, di.mass, gd.mass);
        CHECK(fabs(gd.hf_front - di.hf_front) < 0.5 * di.hf_front, "CPU x GPU: detalhe na frente %.5f x %.5f", di.hf_front, gd.hf_front);
    } else {
        CHECK(false, "explosão de referência na GPU");
    }
    // one step from the same state: the new forces are the same on both
    {
        SmokeDomain d;
        SmokeObject eset;
        shape_explosion_settings(&d, &eset);
        d.disturbance = SHAPE_DISTURBANCE, d.disturbance_scale = 0.6f, d.disturbance_front = 0.5f, d.shredding = SHAPE_SHREDDING;
        d.noise_strength = 0.0f;
        d.pressure_iterations = 8;
        SmokeGrid shape;
        smoke_test_grid(&shape, 32, 0.2f);
        SmokeFrameEmitter em;
        smoke_emit_shape(&em, &shape, SMOKE_SHAPE_SPHERE, mat4_scale(v3(0.8f, 0.8f, 0.8f)), 0.0f, true);
        em.set = eset;
        SmokeGpuGrid* g = smoke_gpu_grid_create(sg, shape.vres, shape.h, shape.lo, true);
        int lo[3] = { 0, 0, 0 };
        SmokeGrid cpu, back;
        smoke_test_grid(&cpu, 32, 0.2f);
        bool ok = true;
        for (int f = 0; ok && f < 3; f++) {
            SmokeStepInput in = smoke_test_input(&shape, &em, 1, 1.0f / 24.0f, (float)f / 24.0f);
            ok = smoke_gpu_frame(sg, g, &d, &in, 1, lo, shape.n, f == 0, NULL, 0);
            SmokePacked p;
            if (smoke_gpu_collect(sg, g, &p)) smoke_packed_free(&p);
            smoke_grid_step(&cpu, &d, &in);
        }
        ok = ok && smoke_gpu_read_state(sg, g, &back);
        float worst = 0, ref = 0;
        size_t nf = (size_t)33 * 33 * 33 * 3;
        for (size_t f = 0; ok && f < nf; f++) {
            worst = fmaxf(worst, fabsf(back.vel[f] - cpu.vel[f]));
            ref = fmaxf(ref, fabsf(cpu.vel[f]));
        }
        printf("  três passos do mesmo começo com Perturbação e Retalhamento: maior diferença de velocidade GPU x CPU %.3g de %.3g m/s\n", worst, ref);
        CHECK(ok && ref > 1.0f && worst < 0.05f * ref, "GPU x CPU: três passos com a modelagem, velocidade (diferença %.3g de %.3g m/s)", worst, ref);
        if (ok) smoke_grid_free(&back);
        smoke_grid_free(&cpu);
        smoke_gpu_grid_destroy(sg, g);
        smoke_emit_free(&em);
        smoke_grid_free(&shape);
    }
    smoke_gpu_destroy(sg);
}

static void test_shaping_look(void) {
    printf("-- S9: look pós-simulação (nas grades do render, sem simular de novo)\n");
    smoke_gpu_set_default(NULL);
    smoke_sim_force_cpu(true);
    static Scene s;
    int dom = smoke_test_scene(&s, true);
    VolumeData* v = object_volume(&s, &s.objects[dom]);
    for (int f = 1; f <= 16; f++) smoke_scene_goto(&s, f);
    uint64_t key0 = smoke_sim_key(&s, dom);
    SimStats st0;
    smoke_sim_domain_stats(&s, dom, &st0);
    double d0 = grids_total(volume_object_grids(&s, dom), "density"), f0 = grids_total(volume_object_grids(&s, dom), "flame");
    CHECK(d0 > 0.0 && f0 > 0.0, "fogo simulado: fumaça %.3f e chama %.3f nas grades", d0, f0);
    v->smoke.look_density = 2.0f;
    v->smoke.look_flame = 0.5f;
    double d1 = grids_total(volume_object_grids(&s, dom), "density"), f1 = grids_total(volume_object_grids(&s, dom), "flame");
    CHECK(fabs(d1 - 2.0 * d0) < 1e-3 * d0 && fabs(f1 - 0.5 * f0) < 1e-3 * f0, "ganhos: fumaça x 2 (%.3f) e chama x 0,5 (%.3f)", d1, f1);
    v->smoke.look_density = 1.0f, v->smoke.look_flame = 1.0f;
    v->smoke.look_contrast = 2.0f;
    double d2 = grids_total(volume_object_grids(&s, dom), "density");
    CHECK(d2 < d0, "contraste 2: a fumaça rala some primeiro (total %.3f de %.3f)", d2, d0);
    v->smoke.look_contrast = 1.0f;
    v->smoke.look_erosion = 0.5f;
    v->smoke.look_erosion_scale = 0.2f;
    const VolumeGridSet* set = volume_object_grids(&s, dom);
    double d3 = grids_total(set, "density");
    const VolumeGrid* dg = set ? volume_set_find(set, "density") : NULL;
    int zero = 0, all = 0;
    for (int l = 0; dg && l < dg->leaf_count; l++)
        for (int c = 0; c < VG_LEAF_VOXELS; c++)
            if (dg->leaves[l].active[c >> 6] >> (c & 63) & 1ull) all++, zero += dg->leaves[l].values[c] == 0.0f;
    printf("  erosão 0,5 (ruído de 0,2 m): total %.3f de %.3f; %d de %d voxels com fumaça ficaram vazios\n", d3, d0, zero, all);
    CHECK(d3 < 0.95 * d0 && zero > 0, "erosão: o ruído come a fumaça (total %.3f de %.3f, %d voxels vazios)", d3, d0, zero);
    v->smoke.look_erosion = 0.0f;
    double d4 = grids_total(volume_object_grids(&s, dom), "density");
    CHECK(fabs(d4 - d0) < 1e-6 * d0, "look de volta ao padrão: as grades de antes (%.3f)", d4);
    CHECK(smoke_sim_key(&s, dom) == key0, "com o look no padrão a chave do quadro é a de antes");
    SimStats st1;
    v->smoke.look_density = 3.0f;
    smoke_scene_goto(&s, 16);
    smoke_sim_domain_stats(&s, dom, &st1);
    CHECK(smoke_sim_key(&s, dom) != key0, "com o look mexido a chave do quadro muda (as vistas e os renders refazem)");
    CHECK(st1.frames_cached == st0.frames_cached && st1.frames_cached >= 16, "mexer no look não desatualiza a simulação (%d quadros no cache, eram %d)",
          st1.frames_cached, st0.frames_cached);
    scene_clear(&s);
    smoke_sim_force_cpu(false);
}

// The explosion preset in a scene (as Add > Simulation makes it), `frames` frames on the GPU solver (or the CPU's):
// the totals of its grids and the box of its smoke (cells).
static bool shape_scene_run(const char* params, int max_res, int frames, double* dens, double* flame, int box[3]) {
    static Scene s;
    scene_init_empty(&s);
    int dom = smoke_preset_apply(&s, smoke_preset_find("aerial_explosion_1"), v3(0, 0, 0), NULL);
    if (dom < 0) return false;
    VolumeData* v = object_volume(&s, &s.objects[dom]);
    if (max_res > 0) v->smoke.max_resolution = max_res, v->smoke.voxel_size = 1e-4f;
    if (params) smoke_domain_set_params(&v->smoke, params);
    for (int f = 1; f <= frames; f++) smoke_scene_goto(&s, f);
    const VolumeGridSet* set = volume_object_grids(&s, dom);
    *dens = grids_total(set, "density");
    *flame = grids_total(set, "flame");
    const VolumeGrid* g = set ? volume_set_find(set, "density") : NULL;
    int lo[3] = { 0, 0, 0 }, hi[3] = { 0, 0, 0 };
    if (g) volume_grid_index_bounds(g, lo, hi);
    for (int a = 0; a < 3; a++) box[a] = hi[a] - lo[a] + 1;
    scene_clear(&s);
    return g != NULL;
}

// The preset in a scene, as the program runs it (the settings by name, the scene's solver): the shaping keeps the amount
// of smoke and the size of the cloud. The whole domain (adaptive off): with the adaptive one this preset loses its
// smoke around frame 15 with or without shaping (found here, older than S9), which is not what is measured.
static void test_shaping_scene(void) {
    printf("-- S9: a predefinição Explosão aérea numa cena, sem e com Perturbação (solver da cena)\n");
    char err[256] = "";
    SmokeGpu* sg = g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err) : NULL;
    smoke_gpu_set_default(sg);
    smoke_sim_force_cpu(sg == NULL);
    double d0 = 0, f0 = 0, d1 = 0, f1 = 0;
    int b0[3] = { 0, 0, 0 }, b1[3] = { 0, 0, 0 };
    int res = sg ? 64 : 32, frames = sg ? 20 : 12;
    bool ok = shape_scene_run("adaptive=0", res, frames, &d0, &f0, b0) &&
              shape_scene_run("adaptive=0;disturbance=10;disturbance_scale=0.4", res, frames, &d1, &f1, b1);
    printf("  %s, %d células no maior lado, quadro %d: fumaça %.0f sem e %.0f com; caixa da fumaça %d x %d x %d e %d x %d x %d células\n",
           sg ? "GPU" : "CPU", res, frames, d0, d1, b0[0], b0[1], b0[2], b1[0], b1[1], b1[2]);
    CHECK(ok && d0 > 0.0 && fabs(d1 - d0) < 0.15 * d0, "na cena a Perturbação mantém a quantidade de fumaça (%.0f x %.0f)", d1, d0);
    CHECK(ok && abs(b1[0] - b0[0]) <= b0[0] / 3 + 8 && abs(b1[2] - b0[2]) <= b0[2] / 3 + 8, "e o tamanho da nuvem (%d x %d x %d e %d x %d x %d células)",
          b0[0], b0[1], b0[2], b1[0], b1[1], b1[2]);
    smoke_gpu_set_default(NULL);
    smoke_sim_force_cpu(false);
    if (sg) smoke_gpu_destroy(sg);
}

static void test_f2_shaping_all(void) {
    test_shaping_settings();
    test_shaping_explosion();
    test_shaping_scene();
    test_shaping_look();
}

// tlender_tests bench-shaping: the reference explosion at 64^3 on the GPU (the numbers of the note).
static int bench_shaping(int argc, char** argv) {
    int n = argc > 2 ? atoi(argv[2]) : 64, frames = argc > 3 ? atoi(argv[3]) : 24; // bench-shaping [cells] [frames]
    if (argc > 4) { // bench-shaping <cells> <frames> "<domain params>": the preset in a scene with other settings
        char gerr[256] = "";
        if (!g_gpu_ok) g_gpu_ok = test_gpu_device(gerr, sizeof gerr);
        SmokeGpu* sgs = g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, gerr, sizeof gerr) : NULL;
        smoke_gpu_set_default(sgs);
        smoke_sim_force_cpu(sgs == NULL);
        double de = 0, fl = 0;
        int box[3] = { 0, 0, 0 };
        bool ok = shape_scene_run(argv[4][0] ? argv[4] : NULL, n, frames, &de, &fl, box);
        printf("cena (%s, %d células no maior lado, %d quadros, \"%s\"): fumaça %.1f, chama %.1f, caixa da fumaça %d x %d x %d células\n",
               sgs ? "GPU" : "CPU", n, frames, argv[4], de, fl, box[0], box[1], box[2]);
        smoke_gpu_set_default(NULL);
        if (sgs) smoke_gpu_destroy(sgs);
        return ok ? 0 : 1;
    }
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    SmokeGpu* sg = g_gpu_ok ? smoke_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err) : NULL;
    if (!sg) {
        printf("bench-shaping: sem GPU (%s)\n", err);
        return 1;
    }
    printf("bench-shaping: %s\n", g_gpu.name);
    ShapeStats b, d, s, e;
    bool ok = shape_compare(sg, n, frames, "GPU", &b, &d, &s, &e);
    if (ok) // (the health panel's line: tests/test_health.c, k_vfx, S9)
        printf("  S9: detalhe na frente da explosão com a Perturbação = %.2f vezes o de sem ela; nitidez da chama com o Retalhamento = %.2f vezes\n",
               b.hf_front > 0 ? d.hf_front / b.hf_front : 0.0, b.flame_grad > 0 ? s.flame_grad / b.flame_grad : 0.0);
    smoke_gpu_destroy(sg);
    return ok ? 0 : 1;
}
