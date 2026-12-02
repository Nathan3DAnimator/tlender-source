// S16 (plan part 14): the liquid's whitewater on the GPU and the foam shader. Included by test_core.c after
// test_liquid.c (lqt_gpu, lqt_goto). Modes: "whitewater" (this file's checks), "bench-ww [res] [frames]" (the health
// panel's line, tests/test_health.c k_vfx S16).
//
// The parity is measured on the same liquid: the GPU solver is deterministic, so two runs of the same scene give the
// same particles; one makes the whitewater on the CPU from the particles read back (the old path), the other on the
// GPU where they are. Both keep the whitewater in the same order (the dead dropped in order, the new ones by cell), so
// the i-th particle of one is the i-th of the other.

typedef struct WwRun {
    int frames;
    int count[64];          // whitewater per frame
    int types[64][3];       // spray, foam, bubbles
    float* pos[64];         // the cache's positions (dequantized), 3 per particle
    double ms[64], ms_read[64];
    bool gpu[64];
    uint64_t hash[64];
} WwRun;

static void ww_run_free(WwRun* r) {
    for (int f = 0; f < 64; f++) free(r->pos[f]);
    memset(r, 0, sizeof *r);
}

// The dam break (Liquid > Dam Break) at res cells, every whitewater kind on; frames 1..frames simulated in order on the
// GPU solver; `peek` frame: the exact state is asked for there (lq_domain_state_at: the GPU's whitewater comes back)
static bool ww_run(int res, int frames, bool ww_gpu, int peek, WwRun* out) {
    memset(out, 0, sizeof *out);
    LiquidGpu* gpu = lqt_gpu();
    if (!gpu) return false;
    LiquidGpu* keep = liquid_get_gpu();
    liquid_set_gpu(gpu);
    static Scene s;
    scene_init_default(&s);
    for (int i = s.object_count - 1; i >= 0; i--) s.objects[i].selected = s.objects[i].type == OBJ_MESH;
    int freed[8];
    scene_delete_selected(&s, freed, 8);
    s.frame_start = 1;
    s.frame_end = frames;
    int dom = liquid_preset_build(&s, LQP_DAM_BREAK, v3(0, 0, 0));
    LiquidSettings* ls = liquid_settings_of(&s, dom);
    ls->resolution = res;
    ls->frame_end = frames;
    ls->use_gpu = true;
    ls->mesh_on = false; // the whitewater alone (the surface's attributes read the particles back on their own)
    ls->ww_spray = ls->ww_foam = ls->ww_bubbles = true;
    ls->ww_gpu = ww_gpu;
    out->frames = frames;
    for (int f = 1; f <= frames && f < 64; f++) {
        lqt_goto(&s, f);
        if (f == peek) lq_domain_state_at(&s, dom, f);
        LiquidStats st;
        liquid_stats(&s, dom, &st);
        LiquidDisplayData dd;
        liquid_display(&s, dom, &dd);
        out->count[f] = dd.ww_count;
        out->pos[f] = malloc(sizeof(float) * 3 * (size_t)(dd.ww_count + 1));
        if (out->pos[f] && dd.ww_count) memcpy(out->pos[f], dd.ww_pos, sizeof(float) * 3 * (size_t)dd.ww_count);
        for (int i = 0; i < dd.ww_count; i++)
            if (dd.ww_type[i] < 3) out->types[f][dd.ww_type[i]]++;
        out->ms[f] = st.ms_ww, out->ms_read[f] = st.ms_ww_read;
        out->gpu[f] = st.ww_on_gpu;
        out->hash[f] = liquid_frame_hash(&s, dom, f);
    }
    scene_clear(&s);
    liquid_set_gpu(keep);
    return true;
}

static void test_f2_ww_parity(void) {
    printf("-- S16: whitewater na GPU contra a CPU (as mesmas partículas)\n");
    WwRun a, b;
    int res = 48, frames = 40;
    if (!ww_run(res, frames, false, 0, &a) || !ww_run(res, frames, true, 0, &b)) {
        printf("   sem GPU: pulado\n");
        return;
    }
    int first = 0, gpu_frames = 0;
    double sa = 0, sb = 0, sr = 0;
    int n = 0;
    long ca = 0, cb = 0, ta[3] = { 0 }, tb[3] = { 0 };
    double dsum = 0;
    long dn = 0, within = 0;
    float h = 4.0f / (float)res; // the domain's longest side is 4 m
    for (int f = 2; f <= frames; f++) {
        gpu_frames += b.gpu[f];
        if (!first && a.count[f] > 0) first = f;
        if (a.count[f] > 0) sa += a.ms[f], sb += b.ms[f], sr += b.ms_read[f], n++;
        ca += a.count[f], cb += b.count[f];
        for (int t = 0; t < 3; t++) ta[t] += a.types[f][t], tb[t] += b.types[f][t];
        // each GPU particle against the nearest CPU one of the frame (one emission more or less shifts the order)
        for (int i = 0; i < b.count[f]; i++) {
            float best = 1e30f;
            for (int k = 0; k < a.count[f]; k++) {
                float dx = a.pos[f][3 * k] - b.pos[f][3 * i], dy = a.pos[f][3 * k + 1] - b.pos[f][3 * i + 1], dz = a.pos[f][3 * k + 2] - b.pos[f][3 * i + 2];
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 < best) best = d2;
            }
            float d = sqrtf(best);
            dsum += d, dn++;
            within += d < 0.5f * h;
        }
    }
    printf("   represa %d células, %d quadros: whitewater desde o quadro %d; total nos quadros: CPU %ld, GPU %ld (spray %ld/%ld, espuma %ld/%ld, bolhas %ld/%ld)\n",
           res, frames, first, ca, cb, ta[0], tb[0], ta[1], tb[1], ta[2], tb[2]);
    printf("   cada partícula da GPU contra a mais perto da CPU no mesmo quadro: %ld pares, distância média %.5f m, %.1f%% a menos de meia célula\n", dn, dn ? dsum / (double)dn : 0.0,
           dn ? 100.0 * (double)within / (double)dn : 0.0);
    printf("   tempo médio por quadro com whitewater (%d quadros): CPU (ler a GPU + fazer) %.2f ms; GPU %.2f ms + %.2f ms a cópia do resultado\n", n,
           n ? sa / n : 0.0, n ? sb / n : 0.0, n ? sr / n : 0.0);
    CHECK(first > 0 && ca > 1000, "a represa faz whitewater (%ld nos quadros, desde o quadro %d)", ca, first);
    CHECK(gpu_frames == frames - 1, "com a opção, todo quadro simulado fez o whitewater na GPU (%d de %d)", gpu_frames, frames - 1);
    double rel = ca ? fabs((double)cb - (double)ca) / (double)ca : 1.0;
    CHECK(rel < 0.02, "mesma quantidade (GPU %ld, CPU %ld: %.2f%%)", cb, ca, 100.0 * rel);
    for (int t = 0; t < 3; t++) {
        double rt = ta[t] > 100 ? fabs((double)tb[t] - (double)ta[t]) / (double)ta[t] : 0.0;
        CHECK(rt < 0.05, "mesma quantidade por tipo %d (GPU %ld, CPU %ld)", t, tb[t], ta[t]);
    }
    CHECK(dn > 0 && (double)within / (double)dn > 0.95, "as mesmas partículas nos mesmos lugares (%.1f%% a menos de meia célula)",
          dn ? 100.0 * (double)within / (double)dn : 0.0);
    // (the times at this small size are printed above; bench-ww measures them at 96 and 128 cells)
    // determinism: the same run again
    WwRun c;
    ww_run(res, frames, true, 0, &c);
    int same = 0;
    for (int f = 1; f <= frames; f++) same += c.hash[f] == b.hash[f];
    CHECK(same == frames, "GPU determinística (%d de %d quadros iguais)", same, frames);
    ww_run_free(&c);
    // the exact state read back in the middle (a checkpoint, the export): the GPU's whitewater comes along and the run
    // goes on the same
    ww_run(res, frames, true, 24, &c);
    same = 0;
    for (int f = 1; f <= frames; f++) same += c.hash[f] == b.hash[f];
    CHECK(same == frames, "ler o estado exato no quadro 24 não muda os quadros seguintes (%d de %d iguais)", same, frames);
    ww_run_free(&c);
    ww_run_free(&a), ww_run_free(&b);
}

static void test_f2_ww_settings(void) {
    printf("-- S16: ajuste, arquivo e shader de espuma\n");
    LiquidSettings ls;
    liquid_settings_defaults(&ls, LIQ_DOMAIN);
    char buf[8192];
    liquid_params(&ls, buf, sizeof buf);
    CHECK(!strstr(buf, "ww_gpu") && !strstr(buf, "ww_material_slot"), "desligado por padrão e fora da linha gravada (arquivo antigo igual)");
    ls.ww_gpu = true;
    ls.ww_material_slot = 1;
    liquid_params(&ls, buf, sizeof buf);
    LiquidSettings back;
    liquid_settings_defaults(&back, LIQ_DOMAIN);
    CHECK(strstr(buf, "ww_gpu=1") && liquid_set_param(&back, "ww_gpu", "1") && back.ww_gpu, "gravado quando ligado e lido de volta");
    CHECK(strstr(buf, "ww_material_slot=1") != NULL, "o slot do material da espuma é gravado quando usado");
    // the presets compile
    for (int p = MATPRESET_FOAM; p <= MATPRESET_WATER_FOAM; p++) {
        NodeTree* t = malloc(sizeof *t);
        material_preset_build(t, p);
        SvmCompiled c;
        svm_compile_material(t, &c, true);
        bool attr = false;
        for (int i = 0; i < t->node_count; i++) attr |= t->nodes[i].type == NODE_ATTRIBUTE && strcmp(t->nodes[i].image, "foam") == 0;
        CHECK(c.ok && c.surface_entry >= 0, "%s compila", material_preset_name(p));
        if (p == MATPRESET_WATER_FOAM) CHECK(attr && c.volume_entry >= 0, "Água com espuma lê o atributo foam e mantém o volume da água");
        svm_compiled_free(&c);
        free(t);
    }
    // the button: the domain's water turns to foam by the attribute, the whitewater renders with the foam
    static Scene s;
    int dom = lqt_scene(&s, 20);
    LiquidSettings* set = liquid_settings_of(&s, dom);
    set->ww_spray = set->ww_foam = set->ww_bubbles = true;
    int foam = liquid_foam_shader(&s, dom);
    const Object* o = &s.objects[dom];
    CHECK(foam >= 0 && set->ww_material_slot == o->slot_count - 1 && o->mat_slots[set->ww_material_slot] == foam,
          "Shader de espuma: a espuma num slot novo do domínio (%d)", set->ww_material_slot);
    CHECK(strcmp(s.materials[o->mat_slots[0]].name, TR(material_preset_name(MATPRESET_WATER_FOAM))) == 0, "o primeiro slot com a Água com espuma");
    int again = liquid_foam_shader(&s, dom);
    CHECK(again == foam && s.objects[dom].slot_count == o->slot_count, "de novo: reaproveita os materiais e o slot");
    for (int f = 1; f <= 14; f++) lqt_goto(&s, f);
    ParticleSpheres sp;
    memset(&sp, 0, sizeof sp);
    bool ok = liquid_render_spheres(&s, &sp);
    bool all_foam = ok && sp.count > 0;
    for (int i = 0; ok && i < sp.count; i++) all_foam &= sp.material[i] == foam;
    CHECK(all_foam, "as esferas do whitewater renderizam com a Espuma (%d esferas)", sp.count);
    particles_spheres_free(&sp);
    RenderScene rs;
    char err[256] = "";
    ok = render_scene_build(&s, &rs, err, sizeof err);
    CHECK(ok && rs.nspheres > 0, "a cena com o shader de espuma monta para o render (%u esferas)", ok ? rs.nspheres : 0);
    if (ok) render_scene_free(&rs);
    scene_clear(&s);
}

static void test_f2_whitewater_all(void) {
    test_f2_ww_settings();
    test_f2_ww_parity();
}

// bench-ww [res] [frames]: the dam break with whitewater, the old path (read back + CPU) against the GPU
static int bench_ww(int argc, char** argv) {
    int res = argc > 2 ? atoi(argv[2]) : 96;
    int frames = argc > 3 ? atoi(argv[3]) : 48;
    if (frames > 63) frames = 63;
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("bench-ww: sem GPU (%s)\n", err);
        return 1;
    }
    printf("bench-ww: %s, represa de %d células, %d quadros\n", g_gpu.name, res, frames);
    WwRun a, b;
    if (!ww_run(res, frames, false, 0, &a) || !ww_run(res, frames, true, 0, &b)) return 1;
    double sa = 0, sb = 0, sr = 0;
    int n = 0, maxc = 0;
    for (int f = 2; f <= frames; f++)
        if (a.count[f] > 0) sa += a.ms[f], sb += b.ms[f], sr += b.ms_read[f], n++, maxc = maxc > b.count[f] ? maxc : b.count[f];
    printf("  quadros com whitewater: %d, até %d partículas de whitewater\n", n, maxc);
    printf("  CPU (ler as partículas da GPU + fazer): %.2f ms por quadro\n", n ? sa / n : 0.0);
    printf("  S16: whitewater na GPU = %.2f ms por quadro (mais %.2f ms a cópia do resultado para o cache)\n", n ? sb / n : 0.0, n ? sr / n : 0.0);
    ww_run_free(&a), ww_run_free(&b);
    return 0;
}
